/*
 * libmod_3d_entity.c - Entity Management Implementation
 */

#include "libmod_3d_entity.h"
#include "libmod_3d_log.h"
#include "libmod_3d_handle.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_material.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_sprite.h"
#include "libmod_3d_fire.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define G3D_MAX_ENTITIES 16384
static G3DEntity g_entities[G3D_MAX_ENTITIES];
static int g_entity_count = 0;

/* Todo lo que se cree mientras hay un 'padre de creacion' cuelga de el: asi un mapa 2.5D se construye con SUS coordenadas y se coloca
   en el mundo moviendo una entidad raiz (los sprites, que no son entidades, reciben su posicion como origen). -1 = nada. */
static int g_spawn_parent = -1;
/* set_alpha/color/blend copian el valor a todo el arbol buscando hijos entre TODAS las entidades, y la sincronizacion de
   los procesos C_3D llama a las tres cada fotograma por proceso (con un circuito cargado eran miles de entidades por
   llamada: ms enteros por fotograma). tree_ok recuerda que el arbol ya esta al dia: solo se recorre si cambia el valor,
   si llega un hijo nuevo o si alguien cambia un hijo por su cuenta. */
#define TREE_ALPHA 1
#define TREE_COLOR 2
#define TREE_BLEND 4
static int g_tree_walk = 0;   /* >0: estamos copiando desde un padre */
static void tree_dirty(int id, unsigned char bits) {   /* a id y sus antepasados les toca volver a copiar */
    for (int n = 0; id >= 0 && id < g_entity_count && n < 16; n++) { g_entities[id].tree_ok &= (unsigned char)~bits; id = g_entities[id].parent_id; }
}

int g3d_entity_impl_spawn(int scene_id, int model_id, float x, float y, float z) {
    /* Reuse a freed slot first (long-running games spawn/despawn constantly:
       projectiles, fracture chunks, particles). */
    int entity_id = -1;
    for (int i = 0; i < g_entity_count; i++) {
        if (!g_entities[i].active) { entity_id = i; break; }
    }
    if (entity_id < 0) {
        if (g_entity_count >= G3D_MAX_ENTITIES) {
            g3d_log(G3D_LOG_ERROR, "Max entities reached\n");
            return -1;
        }
        entity_id = g_entity_count++;
    }
    G3DEntity *entity = &g_entities[entity_id];

    memset(entity, 0, sizeof(G3DEntity));
    entity->id = entity_id;
    entity->scene_id = scene_id;
    entity->model_id = model_id;
    entity->material_id = -1;
    entity->parent_id = (g_spawn_parent >= 0 && g_spawn_parent != entity_id) ? g_spawn_parent : -1;
    tree_dirty(entity->parent_id, TREE_ALPHA | TREE_COLOR | TREE_BLEND);
    if (entity->parent_id >= 0) g_entities[entity->parent_id].has_child = 1;
    entity->active = 1;
    entity->world_matrix_dirty = 1;
    entity->occ_visible = 1;  /* drawn until a query proves it's hidden */
    entity->opacity = 1.0f;   /* opaque by default */
    entity->tint[0] = entity->tint[1] = entity->tint[2] = 1.0f;   /* no tint */
    entity->blend_mode = G3D_BLEND_NORMAL;
    /* default custom factors = standard alpha (GL enums) */
    entity->blend_custom[0] = 0x0302; entity->blend_custom[1] = 0x0303;  /* SRC_ALPHA, ONE_MINUS_SRC_ALPHA */
    entity->blend_custom[2] = 0x0302; entity->blend_custom[3] = 0x0303;
    entity->blend_custom[4] = 0x8006; entity->blend_custom[5] = 0x8006;  /* FUNC_ADD */

    /* Default transform */
    entity->position = vec3_make(x, y, z);
    entity->rotation = quat_identity();
    entity->scale = vec3_make(1, 1, 1);

    /* Add to scene */
    g3d_scene_impl_add_entity(scene_id, entity_id);

    snprintf(entity->name, 63, "Entity_%d", entity_id);

    return entity_id;
}

int g3d_entity_impl_destroy(int entity_id) {
    if (entity_id < 0 || entity_id >= g_entity_count)
        return 0;

    G3DEntity *entity = &g_entities[entity_id];

    if (!entity->active)
        return 0;

    /* Remove from scene */
    g3d_scene_impl_remove_entity(entity->scene_id, entity_id);

    entity->active = 0;
    g3d_fire_owner_gone(entity_id);
    return 1;
}

/* Desactiva TODAS las entidades que pertenecen a una escena (la usa g3d_scene_destroy). Recorre toda la reserva en vez de ir
   quitando las de la lista de la escena: esa lista se corta en cuanto una ya estaba inactiva (p. ej. un hijo borrado junto a su
   padre) y el resto se quedaba vivo, con el indice de una escena que ya no existe. */
void g3d_entity_impl_destroy_all_in_scene(int scene_id) {
    for (int i = 0; i < g_entity_count; i++)
        if (g_entities[i].active && g_entities[i].scene_id == scene_id) {
            /* Los materiales que creo g3d_model_spawn son privados de ese modelo: si no se devuelven aqui, la reserva
               se agota tras unos cuantos cambios de escena y los modelos nuevos salen sin textura. */
            G3DMaterial *m = g3d_material_impl_get(g_entities[i].material_id);
            if (m && m->from_spawn)
                g3d_material_impl_destroy(g_entities[i].material_id);
            g_entities[i].active = 0;
            g3d_fire_owner_gone(i);
        }
}

/* Floating origin: shift every root entity (children move with their parent) by
   (-dx,-dy,-dz). The game calls this when the camera drifts far from the origin
   so world coordinates stay small (float precision). Physics is rebased
   separately (g3d_world_rebase). */
void g3d_entity_impl_rebase(float dx, float dy, float dz) {
    for (int i = 0; i < g_entity_count; i++) {
        G3DEntity *e = &g_entities[i];
        if (!e->active || e->parent_id >= 0) continue;   /* children follow roots */
        e->position.x -= dx; e->position.y -= dy; e->position.z -= dz;
        e->world_matrix_dirty = 1;
    }
}

/* Destroy an entity and everything parented under it (recursively). If
   free_materials != 0 each destroyed entity's material is also released - use
   this for models spawned by g3d_model_spawn, whose per-submesh materials are
   private to that spawn. */
int g3d_entity_impl_destroy_tree(int root_id, int free_materials) {
    if (root_id < 0 || root_id >= g_entity_count)
        return 0;
    if (!g_entities[root_id].active)
        return 0;

    /* Children first (scan the whole live range; parenting is shallow here). */
    for (int i = 0; i < g_entity_count; i++) {
        if (g_entities[i].active && g_entities[i].parent_id == root_id)
            g3d_entity_impl_destroy_tree(i, free_materials);
    }

    G3DEntity *entity = &g_entities[root_id];
    if (free_materials && entity->material_id >= 0)
        g3d_material_impl_destroy(entity->material_id);
    g3d_scene_impl_remove_entity(entity->scene_id, root_id);
    entity->active = 0;
    g3d_fire_owner_gone(root_id);
    return 1;
}

G3DEntity *g3d_entity_impl_get(int entity_id) {
    if (entity_id < 0 || entity_id >= g_entity_count)
        return NULL;

    G3DEntity *entity = &g_entities[entity_id];
    if (!entity->active)
        return NULL;

    return entity;
}

int g3d_entity_impl_set_position(int entity_id, float x, float y, float z) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;

    entity->position = vec3_make(x, y, z);
    entity->world_matrix_dirty = 1;
    return 1;
}

/* Rotacion actual de la entidad en angulos de Euler (radianes), la inversa de
   g3d_entity_impl_set_rotation. Permite a un anfitrion (o al main de un juego)
   saber hacia donde mira un objeto sin tener que llevar la cuenta por su lado:
   util, por ejemplo, para colgar un arma del hueso de un personaje al que mueve
   otro codigo. */
int g3d_entity_impl_get_rotation(int entity_id, float *pitch, float *yaw, float *roll) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;
    float p, y, r;
    quat_to_euler(entity->rotation, &p, &y, &r);
    if (pitch) *pitch = p;
    if (yaw)   *yaw   = y;
    if (roll)  *roll  = r;
    return 1;
}

int g3d_entity_impl_set_rotation(int entity_id, float pitch, float yaw, float roll) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;

    entity->rotation = quat_from_euler(pitch, yaw, roll);
    entity->world_matrix_dirty = 1;
    return 1;
}

int g3d_entity_impl_set_collider(int entity_id, int solid) {
    G3DEntity *e = g3d_entity_impl_get(entity_id);
    if (!e) return 0;
    e->collider = solid ? 1 : 0;
    return 1;
}

int g3d_entity_impl_set_scale(int entity_id, float sx, float sy, float sz) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;

    entity->scale = vec3_make(sx, sy, sz);
    entity->world_matrix_dirty = 1;
    return 1;
}

int g3d_entity_impl_get_position(int entity_id, float *x, float *y, float *z) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;

    if (x)
        *x = entity->position.x;
    if (y)
        *y = entity->position.y;
    if (z)
        *z = entity->position.z;

    return 1;
}

int g3d_entity_impl_set_parent(int entity_id, int parent_id) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;

    entity->parent_id = parent_id;
    tree_dirty(parent_id, TREE_ALPHA | TREE_COLOR | TREE_BLEND);
    if (parent_id >= 0 && parent_id < g_entity_count) g_entities[parent_id].has_child = 1;
    entity->world_matrix_dirty = 1;
    return 1;
}

int g3d_entity_impl_set_material(int entity_id, int material_id) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;

    entity->material_id = material_id;
    return 1;
}

/* Cuanta nieve cuaja en la entidad (y sus piezas): por cuanto se multiplica la de G3D_WEATHER_SNOW (0 = nada). */
int g3d_entity_impl_set_snow(int entity_id, float mul) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity) return 0;
    entity->snow_set = 1; entity->snow_mul = mul < 0.0f ? 0.0f : mul;
    for (int i = 0; entity->has_child && i < g_entity_count; i++)
        if (g_entities[i].active && g_entities[i].parent_id == entity_id && i != entity_id)
            g3d_entity_impl_set_snow(i, mul);
    return 1;
}

int g3d_entity_impl_set_alpha(int entity_id, float opacity) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;
    if (opacity < 0.0f) opacity = 0.0f; else if (opacity > 1.0f) opacity = 1.0f;
    if ((entity->tree_ok & TREE_ALPHA) && entity->opacity == opacity) return 1;
    entity->opacity = opacity;
    if (!g_tree_walk) tree_dirty(entity->parent_id, TREE_ALPHA);
    /* Apply to the whole tree so it works on a g3d_model_spawn root (empty root
       + submesh children). Parenting here is shallow (root -> children). */
    g_tree_walk++;
    for (int i = 0; entity->has_child && i < g_entity_count; i++)
        if (g_entities[i].active && g_entities[i].parent_id == entity_id)
            g3d_entity_impl_set_alpha(i, opacity);
    g_tree_walk--;
    entity->tree_ok |= TREE_ALPHA;
    return 1;
}

int g3d_entity_impl_set_color(int entity_id, float r, float g, float b) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;
    if (r < 0.0f) r = 0.0f; else if (r > 1.0f) r = 1.0f;
    if (g < 0.0f) g = 0.0f; else if (g > 1.0f) g = 1.0f;
    if (b < 0.0f) b = 0.0f; else if (b > 1.0f) b = 1.0f;
    if ((entity->tree_ok & TREE_COLOR) && entity->tint[0] == r && entity->tint[1] == g && entity->tint[2] == b) return 1;
    entity->tint[0] = r; entity->tint[1] = g; entity->tint[2] = b;
    if (!g_tree_walk) tree_dirty(entity->parent_id, TREE_COLOR);
    g_tree_walk++;
    for (int i = 0; entity->has_child && i < g_entity_count; i++)
        if (g_entities[i].active && g_entities[i].parent_id == entity_id)
            g3d_entity_impl_set_color(i, r, g, b);
    g_tree_walk--;
    entity->tree_ok |= TREE_COLOR;
    return 1;
}

int g3d_entity_impl_set_blend(int entity_id, int mode) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;
    if ((entity->tree_ok & TREE_BLEND) && entity->blend_mode == mode) return 1;
    entity->blend_mode = mode;
    if (!g_tree_walk) tree_dirty(entity->parent_id, TREE_BLEND);
    g_tree_walk++;
    for (int i = 0; entity->has_child && i < g_entity_count; i++)
        if (g_entities[i].active && g_entities[i].parent_id == entity_id)
            g3d_entity_impl_set_blend(i, mode);
    g_tree_walk--;
    entity->tree_ok |= TREE_BLEND;
    return 1;
}

int g3d_entity_impl_set_blend_custom(int entity_id, int src_rgb, int dst_rgb,
                                     int src_alpha, int dst_alpha,
                                     int eq_rgb, int eq_alpha) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;
    entity->blend_custom[0] = src_rgb;   entity->blend_custom[1] = dst_rgb;
    entity->blend_custom[2] = src_alpha; entity->blend_custom[3] = dst_alpha;
    entity->blend_custom[4] = eq_rgb;    entity->blend_custom[5] = eq_alpha;
    for (int i = 0; i < g_entity_count; i++)
        if (g_entities[i].active && g_entities[i].parent_id == entity_id)
            g3d_entity_impl_set_blend_custom(i, src_rgb, dst_rgb, src_alpha, dst_alpha, eq_rgb, eq_alpha);
    return 1;
}

#ifdef __vita__
unsigned int g3d_entity_world_stamp = 0;   /* != 0 mientras se dibuja el fotograma */
#endif
Mat4 g3d_entity_impl_get_world_matrix(int entity_id) {
    static Mat4 identity;
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return mat4_identity();

    /* Parented entities must recompute every frame: a moving parent does not mark
       its children dirty, so the cache is only safe for root (unparented) nodes. */
    if (!entity->world_matrix_dirty && entity->parent_id < 0)
        return entity->world_matrix;
#ifdef __vita__
    if (g3d_entity_world_stamp && entity->world_stamp == g3d_entity_world_stamp) return entity->world_matrix;
    entity->world_stamp = g3d_entity_world_stamp;
#endif

    /* Build TRS matrix */
    Mat4 world = mat4_trs(entity->position, entity->rotation, entity->scale);

    /* Apply parent transform if exists */
    if (entity->parent_id >= 0) {
        Mat4 parent_world = g3d_entity_impl_get_world_matrix(entity->parent_id);
        world = mat4_multiply(parent_world, world);
    }

    entity->world_matrix = world;
    entity->world_matrix_dirty = 0;

    return world;
}

void g3d_entity_impl_shutdown(void) {
    for (int i = 0; i < g_entity_count; i++) {
        g_entities[i].active = 0;
    }
    g_entity_count = 0;
    g3d_log(G3D_LOG_INFO, "Entity system shut down\n");
}


/* ---------------------------------------------------------------------------
 *  X-ray: muros (o lo que sea) que se vuelven translucidos al taparle la camara al personaje
 * ------------------------------------------------------------------------- */
int g3d_entity_impl_set_xray(int entity_id, int on) {
    G3DEntity *e = g3d_entity_impl_get(entity_id);
    if (!e) return 0;
    if (on && !e->xray) { e->xray_base = e->opacity; e->xray_fade = 1.0f; }
    if (!on && e->xray) e->opacity = e->xray_base;
    e->xray = on ? 1 : 0;
    return 1;
}

/* el segmento a->b (t en 0..1) corta la caja [mn,mx]? (metodo de las losas) */
static int seg_hits_box(const float *a, const float *b, const float *mn, const float *mx) {
    float t0 = 0.0f, t1 = 1.0f;
    for (int k = 0; k < 3; k++) {
        float d = b[k] - a[k];
        if (fabsf(d) < 1e-6f) {
            if (a[k] < mn[k] || a[k] > mx[k]) return 0;
        } else {
            float ta = (mn[k] - a[k]) / d, tb = (mx[k] - a[k]) / d;
            if (ta > tb) { float t = ta; ta = tb; tb = t; }
            if (ta > t0) t0 = ta;
            if (tb < t1) t1 = tb;
            if (t0 > t1) return 0;
        }
    }
    return 1;
}

void g3d_xray_update(float cx, float cy, float cz, float tx, float ty, float tz,
                     float radius, float min_alpha, float speed) {
    float a[3] = { cx, cy, cz }, b[3] = { tx, ty, tz };
    {   // el segmento acaba 'radius' antes del objetivo: un muro justo DELANTE del objetivo (que no tapa nada) no debe hacerse translucido
        float d[3] = { b[0]-a[0], b[1]-a[1], b[2]-a[2] };
        float len = sqrtf(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]);
        float cut = (len > radius * 2.0f) ? radius : len * 0.5f;
        if (len > 1e-4f) for (int k = 0; k < 3; k++) b[k] -= d[k] / len * cut;
        // y empieza 'radius' despues de la camara: un muro pegado a la camara (a su lado) tampoco tapa nada
        if (len > radius * 3.0f) for (int k = 0; k < 3; k++) a[k] += d[k] / len * radius;
    }
    if (min_alpha < 0.0f) min_alpha = 0.0f; else if (min_alpha > 1.0f) min_alpha = 1.0f;
    if (speed < 0.01f) speed = 0.01f; else if (speed > 1.0f) speed = 1.0f;
    for (int i = 0; i < g_entity_count; i++) {
        G3DEntity *e = &g_entities[i];
        if (!e->active || !e->xray || !e->mesh) continue;
        G3DMesh *m = (G3DMesh *)e->mesh;
        Mat4 w = g3d_entity_impl_get_world_matrix(i);
        float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
        for (int c = 0; c < 8; c++) {
            Vec3 corner = vec3_make((c & 1) ? m->aabb_max[0] : m->aabb_min[0],
                                    (c & 2) ? m->aabb_max[1] : m->aabb_min[1],
                                    (c & 4) ? m->aabb_max[2] : m->aabb_min[2]);
            Vec3 p = mat4_transform_point(w, corner);
            float pp[3] = { p.x, p.y, p.z };
            for (int k = 0; k < 3; k++) { if (pp[k] < mn[k]) mn[k] = pp[k]; if (pp[k] > mx[k]) mx[k] = pp[k]; }
        }
        for (int k = 0; k < 3; k++) { mn[k] -= radius; mx[k] += radius; }
        float goal = seg_hits_box(a, b, mn, mx) ? min_alpha : 1.0f;
        e->xray_fade += (goal - e->xray_fade) * speed;
        if (fabsf(e->xray_fade - goal) < 0.004f) e->xray_fade = goal;
        e->opacity = (e->xray_fade >= 0.999f) ? e->xray_base : e->xray_base * e->xray_fade;
    }
}

void g3d_entity_impl_set_spawn_parent(int parent_id) {
    g_spawn_parent = parent_id;
    if (parent_id >= 0) {
        Mat4 w = g3d_entity_impl_get_world_matrix(parent_id);
        /* giro del grupo en Y a partir de la matriz del mundo (columna X = (cos, 0, -sin)) */
        g3d_sprite_set_origin(w.m[12], w.m[13], w.m[14], atan2f(-w.m[2], w.m[0]));
    } else {
        g3d_sprite_set_origin(0.0f, 0.0f, 0.0f, 0.0f);
    }
}

/* Luz propia de las PIEZAS de un modelo puesto con g3d_model_spawn: las submallas hijas de `root` cuyo material
   empieza por `name` (sin mayusculas; "" = todas; acabado en $ = nombre exacto) brillan con (r,g,b) lineal, multiplicado por su color. La primera
   vez cada pieza recibe una copia propia de su material, asi que cada coche enciende sus faros o sus luces de freno
   sin tocar a los demas que comparten modelo. Devuelve cuantas piezas cambio. */
#include "libmod_3d_material.h"
#include "libmod_3d_mesh.h"
static int ent_name_ci(const char *s, const char *pre) {
    if (!pre || !*pre) return 1;
    if (!s) return 0;
    for (; *pre; s++, pre++) {
        if (*pre == '$' && !pre[1]) return !*s;          /* "nombre$" = exactamente ese nombre */
        if (!*s) return 0; char a = *s, b = *pre; if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; if (a != b) return 0; }
    return 1;
}
/* Cache de piezas por (raiz, nombre): un coche pide sus ruedas y sus luces cada fotograma, y recorrer todas las
   entidades de la escena para cada una costaba milisegundos. Se comprueba que las piezas guardadas sigan siendo
   hijas de esa raiz; si no, se vuelve a buscar. */
#define PART_CACHE 1024
#define PART_MAX 512
typedef struct { int root; char name[48]; int n; int ids[PART_MAX]; float c[3]; } PartCache;
static PartCache g_part_cache[PART_CACHE];
static PartCache *part_find(int root, const char *name) {
    unsigned h = (unsigned)root * 2654435761u;
    for (const char *q = name; *q; q++) h = h * 31u + (unsigned char)*q;
    PartCache *pc = &g_part_cache[h % PART_CACHE];
    if (pc->n > 0 && pc->root == root && strncmp(pc->name, name, sizeof(pc->name)) == 0) {
        int ok = 1;
        for (int k = 0; k < pc->n && ok; k++) {
            int i = pc->ids[k];
            ok = i < g_entity_count && g_entities[i].active && g_entities[i].parent_id == root && g_entities[i].mesh &&
                 ent_name_ci(((G3DMesh *)g_entities[i].mesh)->name, name);
        }
        if (ok) return pc;
    }
    pc->root = root; strncpy(pc->name, name, sizeof(pc->name) - 1); pc->name[sizeof(pc->name) - 1] = 0; pc->n = 0;
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < g_entity_count && pc->n < PART_MAX; i++) {
        G3DEntity *e = &g_entities[i];
        if (!e->active || e->parent_id != root || !e->mesh) continue;
        G3DMesh *m = (G3DMesh *)e->mesh;
        if (!ent_name_ci(m->name, name)) continue;
        for (int k = 0; k < 3; k++) { if (m->aabb_min[k] < mn[k]) mn[k] = m->aabb_min[k]; if (m->aabb_max[k] > mx[k]) mx[k] = m->aabb_max[k]; }
        pc->ids[pc->n++] = i;
    }
    for (int k = 0; k < 3; k++) pc->c[k] = pc->n ? (mn[k] + mx[k]) * 0.5f : 0.0f;
    if (strlen(name) >= sizeof(pc->name)) pc->n = -pc->n;   /* nombre demasiado largo: no se guarda */
    return pc;
}

int g3d_entity_impl_set_part_emissive(int root, const char *name, float r, float g, float b) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active) return 0;
    int n = 0;
    PartCache *pc = part_find(root, name ? name : "");
    int cnt = pc->n < 0 ? -pc->n : pc->n;
    for (int k = 0; k < cnt; k++) {
        G3DEntity *e = &g_entities[pc->ids[k]];
        G3DMaterial *m = g3d_material_impl_get(e->material_id);
        if (!m || !m->emis_own) {               /* copia propia del material (una vez) */
            int nm = g3d_material_impl_create();
            G3DMaterial *c = g3d_material_impl_get(nm);
            if (!c) continue;
            m = g3d_material_impl_get(e->material_id);   /* (el pool no se mueve, pero por si acaso) */
            if (m) { *c = *m; c->id = nm; c->active = 1; }
            c->from_spawn = 1; c->emis_own = 1;
            e->material_id = nm;
            m = c;
        }
        m->emissive[0] = r > 0.0f ? r : 0.0f; m->emissive[1] = g > 0.0f ? g : 0.0f; m->emissive[2] = b > 0.0f ? b : 0.0f;
        n++;
    }
    return n;
}

/* Giro de las PIEZAS de un modelo puesto (las ruedas de un coche): las hijas de `root` cuyo material empieza por `name`
   ("nombre$" = exacto) giran juntas alrededor del centro de su caja comun: `spin` sobre el eje X del modelo (rodar) y
   despues `steer` sobre el vertical (la direccion), en radianes. Para que cada rueda gire sobre si misma tiene que ser
   una pieza aparte (p. ej. materiales "rueda_DI_...", "rueda_DD_..."). Devuelve cuantas piezas movio. */
/* Gira las piezas 'name' un angulo (radianes) sobre el eje (ax,ay,az) que pasa por el centro de su caja mas
 * (ox,oy,oz), todo en coordenadas del modelo: un volante inclinado, la aguja de un reloj (que gira sobre el eje
 * de la esfera, no sobre su propio centro), una puerta sobre su bisagra... */
int g3d_entity_impl_set_part_axis(int root, const char *name, float ox, float oy, float oz,
                                  float ax, float ay, float az, float ang) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active) return 0;
    PartCache *pc = part_find(root, name ? name : "");
    int cnt = pc->n < 0 ? -pc->n : pc->n;
    if (!cnt) return 0;
    float l = sqrtf(ax * ax + ay * ay + az * az);
    if (l < 1e-6f) return 0;
    Quat q = quat_from_axis_angle(vec3_make(ax / l, ay / l, az / l), ang);
    for (int k = 0; k < cnt; k++) {
        G3DEntity *e = &g_entities[pc->ids[k]];
        Vec3 c = vec3_make((pc->c[0] + ox) * e->scale.x, (pc->c[1] + oy) * e->scale.y, (pc->c[2] + oz) * e->scale.z);
        Vec3 r = quat_rotate_vec3(q, c);
        e->position = vec3_make(c.x - r.x, c.y - r.y, c.z - r.z);   /* el pivote se queda donde estaba */
        e->rotation = q;
        e->world_matrix_dirty = 1;
    }
    return cnt;
}

int g3d_entity_impl_set_part_turn(int root, const char *name, float spin, float steer) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active) return 0;
    PartCache *pc = part_find(root, name ? name : "");
    int cnt = pc->n < 0 ? -pc->n : pc->n;
    if (!cnt) return 0;
    Quat q = quat_multiply(quat_from_axis_angle(vec3_make(0.0f, 1.0f, 0.0f), steer), quat_from_axis_angle(vec3_make(1.0f, 0.0f, 0.0f), spin));
    for (int k = 0; k < cnt; k++) {
        G3DEntity *e = &g_entities[pc->ids[k]];
        Vec3 c = vec3_make(pc->c[0] * e->scale.x, pc->c[1] * e->scale.y, pc->c[2] * e->scale.z);
        Vec3 r = quat_rotate_vec3(q, c);
        e->position = vec3_make(c.x - r.x, c.y - r.y, c.z - r.z);   /* el centro de la rueda se queda donde estaba */
        e->rotation = q;
        e->world_matrix_dirty = 1;
    }
    return cnt;
}

/* ============================================================================================================================
   ABOLLADURAS (deformacion real de la carroceria): G3D_ENTITY_DENT hunde los vertices de las piezas de un modelo puesto con
   g3d_model_spawn alrededor de un punto del mundo, en una direccion, con caida suave y unas arrugas de chapa.

   - La primera abolladura da a cada pieza tocada una COPIA PROPIA de su malla: los demas coches del mismo modelo no cambian.
     Las copias no se liberan nunca (en Vulkan la GPU puede estar dibujandolas aun): cuando su entidad desaparece o se
     restaura (G3D_ENTITY_DENT_RESET) quedan libres y la siguiente pieza de esa misma malla las reutiliza.
   - El desplazamiento depende solo de la POSICION del vertice, asi que los vertices duplicados en costuras de UV o aristas
     vivas se mueven igual y la malla no se abre.
   - Las normales no se recalculan promediando caras (eso borraria las aristas vivas y marcaria las costuras): se giran con
     la inversa traspuesta del jacobiano de la deformacion, n' = n - g (a.n) / (1 + a.g), con a la direccion y g el
     gradiente del hundimiento (calculado por diferencias centradas). Cada lado de una arista sigue con su normal.
   - Nada en mallas con piel o con animacion de nodos (sus vertices no estan en el espacio de la pieza).
   ============================================================================================================================ */
extern void g3d_rt_mesh_free(G3DMesh *m);
/* vcap/icap: lo que caben los arrays de la copia y sus buffers de la GPU (la subdivision la hace crecer sin recrearlos) */
typedef struct { G3DMesh *orig; G3DMesh *clone; int ent; uint32_t vcap, icap;
                 int sucia; uint32_t dmin, dmax, dimin; } DentSlot;   /* sucia: abollada; d*: lo tocado (para restaurar solo eso) */
static DentSlot *g_dent = NULL;
static int g_dent_n = 0, g_dent_cap = 0;

#include <time.h>
static double dent_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }
static int dent_match(const char *name, const char *filtro) {
    if (filtro && filtro[0] == '!') return !ent_name_ci(name, filtro + 1);   /* "!rueda" = todas menos las ruedas */
    return ent_name_ci(name, filtro);
}
static int dent_slot_de(int ent, const G3DMesh *m) {
    for (int k = 0; k < g_dent_n; k++) if (g_dent[k].clone == m && g_dent[k].ent == ent) return k;
    return -1;
}
static int dent_slot_libre(int k) {
    int e = g_dent[k].ent;
    return e < 0 || e >= g_entity_count || !g_entities[e].active || g_entities[e].mesh != g_dent[k].clone;
}
/* la copia vuelve a ser exactamente la malla original (sus buffers de la GPU se reescriben, no se recrean) */
static void dent_restaurar(int k) {
    DentSlot *d = &g_dent[k];
    if (!d->sucia) return;
    G3DMesh *c = d->clone, *m = d->orig;
    uint32_t v0 = d->dmin, v1 = d->dmax + 1 < m->vertex_count ? d->dmax + 1 : m->vertex_count;
    if (v0 < v1) memcpy(&c->vertices[v0], &m->vertices[v0], (size_t)(v1 - v0) * sizeof(G3DVertex));
    uint32_t i0 = d->dimin;
    if (i0 < m->index_count) memcpy(&c->indices[i0], &m->indices[i0], (size_t)(m->index_count - i0) * sizeof(uint32_t));
    c->vertex_count = m->vertex_count; c->index_count = m->index_count;
    memcpy(c->aabb_min, m->aabb_min, sizeof(c->aabb_min)); memcpy(c->aabb_max, m->aabb_max, sizeof(c->aabb_max));
#ifndef VITA
    if (v0 < v1) rhi_buffer_update(c->rhi_vb, (size_t)v0 * sizeof(G3DVertex), (size_t)(v1 - v0) * sizeof(G3DVertex), &c->vertices[v0]);
    if (i0 < m->index_count) rhi_buffer_update(c->rhi_ib, (size_t)i0 * sizeof(uint32_t), (size_t)(m->index_count - i0) * sizeof(uint32_t), &c->indices[i0]);
#else
    g3d_mesh_update_gpu(c); g3d_mesh_update_indices_gpu(c);
#endif
    g3d_rt_mesh_free(c);
    d->sucia = 0; d->dmin = 0xFFFFFFFFu; d->dmax = 0; d->dimin = 0xFFFFFFFFu;
}

/* Subdivide los triangulos con aristas de mas de L (espacio de la pieza) cerca del golpe (a menos de R de (cx,cy,cz)):
   una chapa de cuatro triangulos grandes no se puede abollar (solo se mueven sus esquinas, y el tapizado de detras,
   mas fino, la atraviesa). Se decide POR ARISTA (la misma para los dos triangulos que la comparten: sin grietas en T) y
   se repite hasta que no quede ninguna larga. Los vertices duplicados de las costuras dan puntos medios en el mismo
   sitio, y la abolladura los mueve igual. Solo se recorren los triangulos candidatos (cerca y con alguna arista
   larga): el primer hijo ocupa el sitio del padre y el resto va al final. Escribe en los arrays de la copia mientras
   quepa (vcap, icap). *imin = primera posicion de indice tocada (para subir solo eso). */
typedef struct { uint32_t a, b, m; } DentArista;
static int dent_arista_larga(const G3DVertex *V, uint32_t a, uint32_t b, float L2, float cx, float cy, float cz, float R) {
    const float *pa = V[a].position, *pb = V[b].position;
    float dx = pa[0] - pb[0], dy = pa[1] - pb[1], dz = pa[2] - pb[2];
    float l2 = dx * dx + dy * dy + dz * dz;
    if (l2 <= L2) return 0;
    float mx = (pa[0] + pb[0]) * 0.5f - cx, my = (pa[1] + pb[1]) * 0.5f - cy, mz = (pa[2] + pb[2]) * 0.5f - cz;
    float rr = R + sqrtf(l2) * 0.5f;
    return mx * mx + my * my + mz * mz <= rr * rr;
}
static uint32_t dent_buscar(const DentArista *H, uint32_t cap, uint32_t a, uint32_t b) {
    uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
    uint32_t h = (lo * 2654435761u ^ hi * 40503u) & (cap - 1);
    while (H[h].m != 0xFFFFFFFFu) { if (H[h].a == lo && H[h].b == hi) return H[h].m; h = (h + 1) & (cap - 1); }
    return 0xFFFFFFFFu;
}
static void dent_subdividir(G3DMesh *c, uint32_t vcap, uint32_t icap, float L, float cx, float cy, float cz, float R, uint32_t *imin) {
    float L2 = L * L;
    G3DVertex *V = c->vertices; uint32_t *I = c->indices;
    uint32_t nt = c->index_count / 3;
    /* candidatos: triangulos con alguna arista larga dentro de la zona */
    uint32_t ncand = 0, capc = 256;
    uint32_t *T = (uint32_t *)malloc(capc * sizeof(uint32_t));
    if (!T) return;
    for (uint32_t t = 0; t < nt; t++) {
        uint32_t a = I[t * 3], b = I[t * 3 + 1], d = I[t * 3 + 2];
        if (a >= c->vertex_count || b >= c->vertex_count || d >= c->vertex_count) continue;
        if (!dent_arista_larga(V, a, b, L2, cx, cy, cz, R) && !dent_arista_larga(V, b, d, L2, cx, cy, cz, R) &&
            !dent_arista_larga(V, d, a, L2, cx, cy, cz, R)) continue;
        if (ncand == capc) { uint32_t *nt2 = (uint32_t *)realloc(T, capc * 2 * sizeof(uint32_t)); if (!nt2) break; T = nt2; capc *= 2; }
        T[ncand++] = t;
    }
    for (int pasada = 0; pasada < 8 && ncand; pasada++) {
        uint32_t vc = c->vertex_count, ic = c->index_count;
        uint32_t cap = 1024; while (cap < ncand * 4 + 64) cap <<= 1;
        DentArista *H = (DentArista *)malloc((size_t)cap * sizeof(DentArista));
        if (!H) break;
        for (uint32_t k = 0; k < cap; k++) H[k].m = 0xFFFFFFFFu;
        uint32_t nuevos = 0, extra = 0;
        for (uint32_t q = 0; q < ncand; q++) {
            uint32_t t = T[q];
            for (int e = 0; e < 3; e++) {
                uint32_t a = I[t * 3 + e], b = I[t * 3 + (e + 1) % 3];
                if (!dent_arista_larga(V, a, b, L2, cx, cy, cz, R)) continue;
                uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
                uint32_t h = (lo * 2654435761u ^ hi * 40503u) & (cap - 1);
                while (H[h].m != 0xFFFFFFFFu && !(H[h].a == lo && H[h].b == hi)) h = (h + 1) & (cap - 1);
                if (H[h].m == 0xFFFFFFFFu) { H[h].a = lo; H[h].b = hi; H[h].m = vc + nuevos++; }
                extra += 3;                                   /* cada arista partida de un triangulo le da un hijo mas */
            }
        }
        if (!nuevos || vc + nuevos > vcap || ic + extra > icap) { free(H); break; }   /* no cabe: se queda como esta */
        for (uint32_t k = 0; k < cap; k++) {
            if (H[k].m == 0xFFFFFFFFu) continue;
            G3DVertex *A = &V[H[k].a], *B = &V[H[k].b], *M = &V[H[k].m];
            for (int j = 0; j < 3; j++) M->position[j] = (A->position[j] + B->position[j]) * 0.5f;
            float nl = 0.0f;
            for (int j = 0; j < 3; j++) { M->normal[j] = A->normal[j] + B->normal[j]; nl += M->normal[j] * M->normal[j]; }
            nl = sqrtf(nl); if (nl > 1e-8f) for (int j = 0; j < 3; j++) M->normal[j] /= nl; else memcpy(M->normal, A->normal, sizeof(M->normal));
            for (int j = 0; j < 2; j++) M->texcoord[j] = (A->texcoord[j] + B->texcoord[j]) * 0.5f;
        }
        c->vertex_count = vc + nuevos;
        /* los hijos: el primero en el sitio del padre, el resto al final; los que aun tengan aristas largas, a la lista nueva */
        uint32_t *T2 = (uint32_t *)malloc(((size_t)ncand * 4 + 16) * sizeof(uint32_t));
        if (!T2) { free(H); break; }
        uint32_t n2 = 0, fin = ic;
        for (uint32_t q = 0; q < ncand; q++) {
            uint32_t t = T[q];
            uint32_t v[3] = { I[t * 3], I[t * 3 + 1], I[t * 3 + 2] }, m[3];
            int k = 0;
            for (int e = 0; e < 3; e++) { m[e] = dent_buscar(H, cap, v[e], v[(e + 1) % 3]); if (m[e] != 0xFFFFFFFFu) k++; }
            uint32_t hijos[12]; int nh = 0;
            #define TRI(x, y, z) do { hijos[nh++] = (x); hijos[nh++] = (y); hijos[nh++] = (z); } while (0)
            if (k == 0) continue;
            if (k == 3) { TRI(v[0], m[0], m[2]); TRI(m[0], v[1], m[1]); TRI(m[2], m[1], v[2]); TRI(m[0], m[1], m[2]); }
            else {
                for (int r = 0; r < 3; r++) { /* girar (mismo sentido) hasta dejar la(s) partida(s) donde esperan los casos */
                    int ok = (k == 1) ? (m[0] != 0xFFFFFFFFu) : (m[2] == 0xFFFFFFFFu);
                    if (ok) break;
                    uint32_t tv = v[0], tm = m[0];
                    v[0] = v[1]; v[1] = v[2]; v[2] = tv; m[0] = m[1]; m[1] = m[2]; m[2] = tm;
                }
                if (k == 1) { TRI(v[0], m[0], v[2]); TRI(m[0], v[1], v[2]); }
                else        { TRI(m[0], v[1], m[1]); TRI(v[0], m[0], m[1]); TRI(v[0], m[1], v[2]); }
            }
            #undef TRI
            for (int h = 0; h < nh; h += 3) {
                uint32_t slot = (h == 0) ? t : (fin / 3);
                if (h > 0) fin += 3;
                I[slot * 3] = hijos[h]; I[slot * 3 + 1] = hijos[h + 1]; I[slot * 3 + 2] = hijos[h + 2];
                if (slot * 3 < *imin) *imin = slot * 3;
                if (dent_arista_larga(V, hijos[h], hijos[h + 1], L2, cx, cy, cz, R) || dent_arista_larga(V, hijos[h + 1], hijos[h + 2], L2, cx, cy, cz, R) ||
                    dent_arista_larga(V, hijos[h + 2], hijos[h], L2, cx, cy, cz, R)) T2[n2++] = slot;
            }
        }
        c->index_count = fin;
        free(H); free(T); T = T2; ncand = n2;
    }
    free(T);
}

static G3DMesh *dent_copia(int ent, G3DEntity *e, int *slot) {
    G3DMesh *m = (G3DMesh *)e->mesh;
    int k = dent_slot_de(ent, m);
    if (k >= 0) { *slot = k; return m; }
    if (m->skinned || m->anim_node >= 0 || !m->vertices || !m->indices || !m->vertex_count) return NULL;
    for (k = 0; k < g_dent_n; k++) {                         /* una copia libre de esta misma malla */
        if (!dent_slot_libre(k) || g_dent[k].orig != m || strcmp(g_dent[k].clone->name, m->name) != 0) continue;
        dent_restaurar(k);
        g_dent[k].ent = ent; e->mesh = g_dent[k].clone; *slot = k;
        return g_dent[k].clone;
    }
    /* copia nueva con sitio para crecer: el doble (y un poco mas en las piezas pequenas) */
    uint32_t vcap = m->vertex_count * 2 + 3000, icap = m->index_count * 2 + 18000;
    G3DMesh *c = (G3DMesh *)malloc(sizeof(G3DMesh));
    if (!c) return NULL;
    *c = *m;                                                  /* nombre, material, brillo, pulido... los mismos */
    c->vertices = (G3DVertex *)calloc(vcap, sizeof(G3DVertex));
    c->indices = (uint32_t *)calloc(icap, sizeof(uint32_t));   /* el relleno (0,0,0) son triangulos nulos: no se ven */
    if (!c->vertices || !c->indices) { free(c->vertices); free(c->indices); free(c); return NULL; }
    memcpy(c->vertices, m->vertices, (size_t)m->vertex_count * sizeof(G3DVertex));
    memcpy(c->indices, m->indices, (size_t)m->index_count * sizeof(uint32_t));
    c->vao = c->vbo = c->ebo = 0; c->gpu_uploaded = 0;        /* lo de la GPU y lo que se calcula solo: propio */
    c->rhi_vb = c->rhi_ib = NULL; c->rhi_geo = NULL;
    c->terrain_holes = NULL; c->lod = NULL; c->rt_blas = NULL; c->rt_stamp = 0;
    c->auto_n = 0; c->auto_l = NULL; c->phys_pos = NULL;
    c->skin_model = NULL; c->skin_vb = NULL; c->skin_geo = c->skin_geo_pos = NULL; c->skin_jrad = NULL;
    c->vertex_count = vcap; c->index_count = icap;            /* los buffers de la GPU se crean ya con toda la capacidad */
    int ok = g3d_mesh_upload_gpu(c);
    c->vertex_count = m->vertex_count; c->index_count = m->index_count;
    if (!ok) { free(c->vertices); free(c->indices); free(c); return NULL; }
    if (g_dent_n == g_dent_cap) {
        int nc = g_dent_cap ? g_dent_cap * 2 : 64;
        DentSlot *ns = (DentSlot *)realloc(g_dent, (size_t)nc * sizeof(DentSlot));
        if (!ns) return NULL;                                 /* (la copia se pierde: rarisimo) */
        g_dent = ns; g_dent_cap = nc;
    }
    k = g_dent_n++;
    g_dent[k].orig = m; g_dent[k].clone = c; g_dent[k].ent = ent; g_dent[k].vcap = vcap; g_dent[k].icap = icap;
    g_dent[k].sucia = 0; g_dent[k].dmin = 0xFFFFFFFFu; g_dent[k].dmax = 0; g_dent[k].dimin = 0xFFFFFFFFu;
    g3d_handle_add(G3D_HT_G3DMesh, c);          /* G3D_ENTITY_MESH la devuelve al programa */
    e->mesh = c; *slot = k;
    return c;
}

/* El hundimiento h en el punto q (espacio de la pieza, relativo al centro del golpe) y su gradiente g (exacto).
   La zona es un elipsoide algo alargado en la direccion del golpe (a): lo que hay detras de la chapa se hunde casi lo
   mismo y no la atraviesa. Caida (1-t^2)^2 por unos pliegues que dependen solo de la posicion SOBRE la chapa (ejes
   u,v perpendiculares a a): si cambiasen con la profundidad, dos superficies a pocos mm se moverian distinto. */
typedef struct { float ax, ay, az, ux, uy, uz, vx, vy, vz, r2, prof, arr, w, fase; } DentCfg;
#define DENT_EJE 0.6f        /* t^2 = (dist. al eje^2 + DENT_EJE * prof.^2) / r^2: llega a r / sqrt(DENT_EJE) por el eje */
static float dent_hg(const DentCfg *k, float qx, float qy, float qz, float *g) {
    float al = qx * k->ax + qy * k->ay + qz * k->az;
    float t2 = (qx * qx + qy * qy + qz * qz + (DENT_EJE - 1.0f) * al * al) / k->r2;
    if (t2 >= 1.0f) { g[0] = g[1] = g[2] = 0.0f; return 0.0f; }
    float o = 1.0f - t2, F = o * o;
    /* dF = -2 o dt2,  dt2 = 2 (q + (c-1) al a) / r2 */
    float s = -4.0f * o / k->r2, ca = (DENT_EJE - 1.0f) * al;
    float Fx = s * (qx + ca * k->ax), Fy = s * (qy + ca * k->ay), Fz = s * (qz + ca * k->az);
    float W = 1.0f, Wu = 0.0f, Wv = 0.0f;
    if (k->arr > 0.0f) {
        /* pliegues ondulados (no una huevera): uno largo que serpentea y otro cruzado mas corto; fase propia de cada golpe */
        float u = qx * k->ux + qy * k->uy + qz * k->uz, v = qx * k->vx + qy * k->vy + qz * k->vz, w = k->w, f = k->fase;
        float S = sinf(v * w * 0.53f + f * 1.7f);
        float A = u * w + f + 0.8f * S, B = v * w * 0.31f + f, C = (u * 0.6f + v * 0.8f) * w * 1.3f + f * 2.3f;
        float sA = sinf(A), cA = cosf(A), sB = sinf(B), cB = cosf(B), cC = cosf(C);
        float X = 0.65f * sA * cB + 0.35f * sinf(C);
        float dA_dv = 0.8f * cosf(v * w * 0.53f + f * 1.7f) * w * 0.53f;
        float Xu = 0.65f * cA * w * cB + 0.35f * cC * 0.6f * w * 1.3f;
        float Xv = 0.65f * (cA * dA_dv * cB - sA * sB * w * 0.31f) + 0.35f * cC * 0.8f * w * 1.3f;
        W = 1.0f + k->arr * X; Wu = k->arr * Xu; Wv = k->arr * Xv;
    }
    g[0] = k->prof * (Fx * W + F * (Wu * k->ux + Wv * k->vx));
    g[1] = k->prof * (Fy * W + F * (Wu * k->uy + Wv * k->vy));
    g[2] = k->prof * (Fz * W + F * (Wu * k->uz + Wv * k->vz));
    return k->prof * F * W;
}

/* (wx,wy,wz) punto del golpe en el mundo; (dx,dy,dz) hacia donde se hunde la chapa (normalmente la del golpe);
   radio y prof en metros del mundo; arrugas 0..1 (chapa lisa .. muy arrugada). nombre filtra las piezas como
   G3D_ENTITY_SET_PART_EMISSIVE ("" todas, "!rueda" todas menos las que empiezan por rueda).
   Devuelve cuantas piezas se abollaron. */
int g3d_entity_impl_dent(int root, const char *nombre, float wx, float wy, float wz, float dx, float dy, float dz,
                         float radio, float prof, float arrugas) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active || radio <= 0.0f || prof == 0.0f) return 0;
    float dl = sqrtf(dx * dx + dy * dy + dz * dz);
    if (dl < 1e-6f) return 0;
    if (prof > radio * 0.6f) prof = radio * 0.6f;              /* mas hondo que esto la chapa se doblaria sobre si misma */
    if (prof < -radio * 0.6f) prof = -radio * 0.6f;
    if (arrugas < 0.0f) arrugas = 0.0f; if (arrugas > 1.0f) arrugas = 1.0f;
    int piezas = 0;
    int prof_on = getenv("G3D_DENT_LOG") != NULL;
    double t_ini = prof_on ? dent_ms() : 0.0, tc = 0, ts = 0, td = 0, tu = 0, t0;
    const float alcance2 = 1.0f / DENT_EJE;                    /* (hasta donde llega, en r^2) */
    for (int i = 0; i < g_entity_count; i++) {
        G3DEntity *e = &g_entities[i];
        if (!e->active || e->parent_id != root || !e->mesh) continue;
        G3DMesh *m = (G3DMesh *)e->mesh;
        if (!dent_match(m->name, nombre ? nombre : "")) continue;
        Mat4 W = g3d_entity_impl_get_world_matrix(i);
        float s = sqrtf(W.m[0] * W.m[0] + W.m[1] * W.m[1] + W.m[2] * W.m[2]);
        if (s < 1e-6f) continue;
        Mat4 Wi = mat4_inverse(W);
        Vec3 c = mat4_transform_point(Wi, (Vec3){ wx, wy, wz });
        Vec4 a4 = mat4_mul_vec4(Wi, (Vec4){ dx / dl, dy / dl, dz / dl, 0.0f });
        float al = sqrtf(a4.x * a4.x + a4.y * a4.y + a4.z * a4.z);
        if (al < 1e-6f) continue;
        float ax = a4.x / al, ay = a4.y / al, az = a4.z / al;
        float r = radio / s, r2 = r * r, p = prof / s;
        /* lejos de la pieza: ni copia */
        float ex = fmaxf(fmaxf(m->aabb_min[0] - c.x, c.x - m->aabb_max[0]), 0.0f);
        float ey = fmaxf(fmaxf(m->aabb_min[1] - c.y, c.y - m->aabb_max[1]), 0.0f);
        float ez = fmaxf(fmaxf(m->aabb_min[2] - c.z, c.z - m->aabb_max[2]), 0.0f);
        if (ex * ex + ey * ey + ez * ez >= alcance2 * r2) continue;
        int slot = -1;
        if (prof_on) t0 = dent_ms();
        G3DMesh *cm = dent_copia(i, e, &slot);
        if (prof_on) tc += dent_ms() - t0;
        if (getenv("G3D_DENT_LOG") && getenv("G3D_DENT_LOG")[0] == '2') printf("G3D: DENT %s vertices=%u %s\n", m->name, cm ? cm->vertex_count : m->vertex_count,
                                           cm ? "" : (m->skinned ? "SALTADA (piel)" : m->anim_node >= 0 ? "SALTADA (nodo animado)" : "SALTADA"));
        if (!cm) continue;
        /* triangulos de mas de ~7 cm del mundo en la zona del golpe, partidos */
        if (prof_on) t0 = dent_ms();
        uint32_t ic_antes = cm->index_count, vc_antes = cm->vertex_count, imin = 0xFFFFFFFFu, vmin = 0xFFFFFFFFu, vmax = 0;
        dent_subdividir(cm, g_dent[slot].vcap, g_dent[slot].icap, 0.07f / s, c.x, c.y, c.z, r * sqrtf(alcance2), &imin);
        if (cm->vertex_count > vc_antes) { vmin = vc_antes; vmax = cm->vertex_count - 1; }
        if (prof_on) { ts += dent_ms() - t0; t0 = dent_ms(); }
        DentCfg K;
        K.fase = wx * 3.1f + wy * 5.3f + wz * 1.7f;
        K.ax = ax; K.ay = ay; K.az = az; K.r2 = r2; K.prof = p; K.arr = arrugas; K.w = 6.2832f / (0.45f / s);   /* pliegues de ~45 cm */
        {   /* u, v: dos ejes sobre la chapa */
            float tx = fabsf(ax) < 0.9f ? 1.0f : 0.0f, ty = fabsf(ax) < 0.9f ? 0.0f : 1.0f, tz = 0.0f;
            K.ux = ay * tz - az * ty; K.uy = az * tx - ax * tz; K.uz = ax * ty - ay * tx;
            float ul = sqrtf(K.ux * K.ux + K.uy * K.uy + K.uz * K.uz); K.ux /= ul; K.uy /= ul; K.uz /= ul;
            K.vx = ay * K.uz - az * K.uy; K.vy = az * K.ux - ax * K.uz; K.vz = ax * K.uy - ay * K.ux;
        }
        float lim = alcance2 * r2;
        int tocados = 0;
        uint32_t ts0 = 1, ts1 = 0;                                 /* tramo de vertices viejos tocados aun sin subir */
        #define DENT_SUBIR_TRAMO() do { if (ts0 <= ts1) rhi_buffer_update(cm->rhi_vb, (size_t)ts0 * sizeof(G3DVertex), (size_t)(ts1 - ts0 + 1) * sizeof(G3DVertex), &cm->vertices[ts0]); } while (0)
        for (uint32_t v = 0; v < cm->vertex_count; v++) {
            G3DVertex *vx = &cm->vertices[v];
            float qx = vx->position[0] - c.x, qy = vx->position[1] - c.y, qz = vx->position[2] - c.z;
            if (qx * qx + qy * qy + qz * qz >= lim) continue;
            float g[3];
            float h = dent_hg(&K, qx, qy, qz, g);
            if (h == 0.0f) continue;
            float gx = g[0], gy = g[1], gz = g[2];
            float ag = ax * gx + ay * gy + az * gz;
            if (1.0f + ag < 0.25f) {                          /* no dejar que se pliegue (normal invertida) */
                float k = -0.75f / ag; gx *= k; gy *= k; gz *= k; ag = -0.75f;
            }
            vx->position[0] += ax * h; vx->position[1] += ay * h; vx->position[2] += az * h;
            /* normal: inversa traspuesta del jacobiano (I + a g^T): n' = n - g (a.n) / (1 + a.g) */
            float *n = vx->normal;
            float an = (ax * n[0] + ay * n[1] + az * n[2]) / (1.0f + ag);
            float nx = n[0] - gx * an, ny = n[1] - gy * an, nz = n[2] - gz * an;
            float nl = sqrtf(nx * nx + ny * ny + nz * nz);
            if (nl > 1e-8f) { n[0] = nx / nl; n[1] = ny / nl; n[2] = nz / nl; }
            if (v < vmin) vmin = v;
            if (v > vmax) vmax = v;
#ifndef VITA
            if (v < vc_antes) {                                    /* los nuevos se suben juntos al final */
                if (ts0 <= ts1 && v > ts1 + 2048) { DENT_SUBIR_TRAMO(); ts0 = 1; ts1 = 0; }   /* huecos de mas de 64 KB: otra subida */
                if (ts0 > ts1) ts0 = v;
                ts1 = v;
            }
#endif
            tocados++;
        }
        if (prof_on) { td += dent_ms() - t0; t0 = dent_ms(); }
        if (vmin <= vmax || imin != 0xFFFFFFFFu) {            /* a la GPU solo los tramos que cambiaron */
            DentSlot *ds = &g_dent[slot];
            ds->sucia = 1;
            if (vmin < ds->dmin) ds->dmin = vmin;
            if (vmin <= vmax && vmax > ds->dmax) ds->dmax = vmax;
            if (imin < ds->dimin) ds->dimin = imin;
            g3d_mesh_calculate_bounds(cm);
#ifndef VITA
            DENT_SUBIR_TRAMO();
            if (cm->vertex_count > vc_antes) rhi_buffer_update(cm->rhi_vb, (size_t)vc_antes * sizeof(G3DVertex), (size_t)(cm->vertex_count - vc_antes) * sizeof(G3DVertex), &cm->vertices[vc_antes]);
            if (imin < cm->index_count) rhi_buffer_update(cm->rhi_ib, (size_t)imin * sizeof(uint32_t), (size_t)(cm->index_count - imin) * sizeof(uint32_t), &cm->indices[imin]);
#else
            g3d_mesh_update_gpu(cm); g3d_mesh_update_indices_gpu(cm);
#endif
            g3d_rt_mesh_free(cm);                              /* el trazado de rayos la vuelve a construir abollada */
        }
        #undef DENT_SUBIR_TRAMO
        (void)ic_antes;
        if (prof_on) tu += dent_ms() - t0;
        if (tocados) piezas++;
    }
    if (prof_on) printf("G3D: DENT root %d: %d pieces in %.2f ms (copy %.1f, subdivide %.1f, dent %.1f, upload %.1f)\n", root, piezas, dent_ms() - t_ini, tc, ts, td, tu);
    return piezas;
}

/* Prepara de antemano las copias de todas las piezas (al cargar): el primer golpe ya no tiene que crearlas. */
int g3d_entity_impl_dent_prepare(int root, const char *nombre) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active) return 0;
    int n = 0;
    for (int i = 0; i < g_entity_count; i++) {
        G3DEntity *e = &g_entities[i];
        if (!e->active || e->parent_id != root || !e->mesh) continue;
        if (!dent_match(((G3DMesh *)e->mesh)->name, nombre ? nombre : "")) continue;
        int slot;
        if (dent_copia(i, e, &slot)) n++;
    }
    return n;
}

/* Deja las piezas como salieron de fabrica (su copia vuelve a ser la malla original, sin abolladuras). Devuelve cuantas. */
int g3d_entity_impl_dent_reset(int root) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active) return 0;
    int n = 0;
    for (int k = 0; k < g_dent_n; k++) {      /* se restauran en el sitio (y solo lo tocado): la copia sigue preparada */
        int i = g_dent[k].ent;
        if (dent_slot_libre(k) || g_entities[i].parent_id != root || !g_dent[k].sucia) continue;
        dent_restaurar(k);
        n++;
    }
    return n;
}
/* cuantas copias abolladas hay (en uso o libres): para depurar */
int g3d_entity_impl_dent_copies(void) { return g_dent_n; }
