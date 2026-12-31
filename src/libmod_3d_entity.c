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
#include "libmod_3d_jobs.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define G3D_MAX_ENTITIES 16384
static G3DEntity g_entities[G3D_MAX_ENTITIES];
static int g_entity_count = 0;

/* Everything created while there is a 'spawn parent' hangs from it: so a 2.5D map is built with ITS OWN coordinates and
   placed in the world by moving a root entity (sprites, which are not entities, get its position as their origin). -1 = none. */
static int g_spawn_parent = -1;
/* set_alpha/color/blend copy the value to the whole tree, looking for children among ALL the entities, and the sync of
   the C_3D processes calls the three of them every frame per process (with a track loaded that was thousands of entities
   per call: whole ms per frame). tree_ok remembers that the tree is already up to date: it is only walked if the value
   changes, if a new child arrives or if someone changes a child on its own. */
#define TREE_ALPHA 1
#define TREE_COLOR 2
#define TREE_BLEND 4
static int g_tree_walk = 0;   /* >0: we are copying from a parent */
static void tree_dirty(int id, unsigned char bits) {   /* id and its ancestors must copy again */
    for (int n = 0; id >= 0 && id < g_entity_count && n < 16; n++) { g_entities[id].tree_ok &= (unsigned char)~bits; id = g_entities[id].parent_id; }
}

int g3d_entity_impl_spawn(int scene_id, int model_id, float x, float y, float z) {
    if (!g3d_scene_impl_get(scene_id))
        return -1;                                 /* the scene does not exist */

    /* Reuse a freed slot first (long-running games spawn/despawn constantly:
       projectiles, fracture chunks, particles). */
    int entity_id = -1;
    for (int i = 1; i < g_entity_count; i++) {
        if (!g_entities[i].active) { entity_id = i; break; }
    }
    if (entity_id < 0) {
        if (g_entity_count >= G3D_MAX_ENTITIES) {
            g3d_log(G3D_LOG_ERROR, "Max entities reached\n");
            return -1;
        }
        if (g_entity_count == 0) g_entity_count = 1;   /* id 0 is never handed out: it means all / none */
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
    entity->world_matrix_dirty = 1; entity->world_stamp = 0; entity->box_stamp = 0;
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

/* Deactivates ALL the entities that belong to a scene (used by g3d_scene_destroy). Walks the whole pool instead of
   removing those in the scene's list: that list is cut as soon as one was already inactive (e.g. a child deleted with its
   parent) and the rest stayed alive, with the index of a scene that no longer exists. */
void g3d_entity_impl_destroy_all_in_scene(int scene_id) {
    for (int i = 0; i < g_entity_count; i++)
        if (g_entities[i].active && g_entities[i].scene_id == scene_id) {
            /* The materials g3d_model_spawn created are private to that model: if they are not returned here, the pool
               runs out after a few scene changes and new models come out without texture. */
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
        e->world_matrix_dirty = 1; e->world_stamp = 0; e->box_stamp = 0;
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
    entity->world_matrix_dirty = 1; entity->world_stamp = 0; entity->box_stamp = 0;
    return 1;
}

/* Current rotation of the entity in Euler angles (radians), the inverse of
   g3d_entity_impl_set_rotation. Lets a host (or a game's main) know where an
   object faces without keeping track on its own side: useful, for example, to
   hang a weapon from the bone of a character moved by other code. */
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
    entity->world_matrix_dirty = 1; entity->world_stamp = 0; entity->box_stamp = 0;
    return 1;
}

/* Rotation straight from a quaternion (x, y, z, w): what a physics body gives, without going through Euler angles. */
int g3d_entity_impl_set_rotation_quat(int entity_id, float x, float y, float z, float w) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;
    Quat q; q.x = x; q.y = y; q.z = z; q.w = w;
    entity->rotation = quat_normalize(q);
    entity->world_matrix_dirty = 1; entity->world_stamp = 0; entity->box_stamp = 0;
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
    entity->world_matrix_dirty = 1; entity->world_stamp = 0; entity->box_stamp = 0;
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
    entity->world_matrix_dirty = 1; entity->world_stamp = 0; entity->box_stamp = 0;
    return 1;
}

int g3d_entity_impl_set_material(int entity_id, int material_id) {
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return 0;

    entity->material_id = material_id;
    return 1;
}

/* How much snow settles on the entity (and its pieces): the factor applied to G3D_WEATHER_SNOW (0 = none). */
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

unsigned int g3d_entity_world_stamp = 0;   /* != 0 while the frame is being drawn */
Mat4 g3d_entity_impl_get_world_matrix(int entity_id) {
    static Mat4 identity;
    G3DEntity *entity = g3d_entity_impl_get(entity_id);
    if (!entity)
        return mat4_identity();

    /* Parented entities must recompute every frame: a moving parent does not mark
       its children dirty, so the cache is only safe for root (unparented) nodes. */
    if (!entity->world_matrix_dirty && entity->parent_id < 0)
        return entity->world_matrix;
    /* while a frame is drawn (stamp != 0) nothing moves the scene: a parented entity is computed once per frame, not once
       per pass (camera, each shadow cascade, RT, occlusion...). Setters clear the stamp of what they move. */
    if (g3d_entity_world_stamp && entity->world_stamp == g3d_entity_world_stamp) return entity->world_matrix;
    entity->world_stamp = g3d_entity_world_stamp;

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

/* ---- per-frame preparation on the job threads ---- */
static unsigned char *g_prep_depth; static int g_prep_cap;
static int g_prep_level;
static void prep_depth(void *ud, int b, int e) {
    (void)ud;
    for (int i = b; i < e; i++) {
        G3DEntity *en = &g_entities[i];
        int d = 255;
        if (en->active) {
            d = 0;
            for (int p = en->parent_id; p >= 0 && p < g_entity_count && d < 250; p = g_entities[p].parent_id) d++;
        }
        g_prep_depth[i] = (unsigned char)d;
    }
}
static void prep_level(void *ud, int b, int e) {
    (void)ud;
    for (int i = b; i < e; i++) {
        if (g_prep_depth[i] != g_prep_level) continue;
        G3DEntity *en = &g_entities[i];
        Mat4 w = g3d_entity_impl_get_world_matrix(i);
        G3DMesh *m = (G3DMesh *)en->mesh;
        if (!m) continue;
        /* box of the 8 transformed corners = center transformed +- |M| * half extent (Arvo); the sphere as the shadow passes
           always measured it: center of the box and distance to its transformed max corner = |M * half extent| */
        float h[3], c[3];
        for (int a = 0; a < 3; a++) { h[a] = 0.5f * (m->aabb_max[a] - m->aabb_min[a]); c[a] = 0.5f * (m->aabb_max[a] + m->aabb_min[a]); }
        float r2 = 0.0f;
        for (int a = 0; a < 3; a++) {
            float wc = w.m[a] * c[0] + w.m[4 + a] * c[1] + w.m[8 + a] * c[2] + w.m[12 + a];
            float ext = fabsf(w.m[a]) * h[0] + fabsf(w.m[4 + a]) * h[1] + fabsf(w.m[8 + a]) * h[2];
            float d = w.m[a] * h[0] + w.m[4 + a] * h[1] + w.m[8 + a] * h[2];
            en->wbox[a] = wc - ext; en->wbox[3 + a] = wc + ext;
            en->wsph[a] = wc; r2 += d * d;
        }
        en->wsph[3] = sqrtf(r2);
        en->box_stamp = g3d_entity_world_stamp;
    }
}
void g3d_entity_impl_prepare_frame(void) {
    int n = g_entity_count;
    if (!g3d_entity_world_stamp || n <= 0) return;
    if (n > g_prep_cap) {
        unsigned char *d = realloc(g_prep_depth, (size_t)n);
        if (!d) return;
        g_prep_depth = d; g_prep_cap = n;
    }
    g3d_jobs_parallel_for(n, 512, prep_depth, NULL);
    int maxd = 0;
    for (int i = 0; i < n; i++) if (g_prep_depth[i] != 255 && g_prep_depth[i] > maxd) maxd = g_prep_depth[i];
    for (g_prep_level = 0; g_prep_level <= maxd; g_prep_level++)
        g3d_jobs_parallel_for(n, 256, prep_level, NULL);
}

void g3d_entity_impl_shutdown(void) {
    for (int i = 0; i < g_entity_count; i++) {
        g_entities[i].active = 0;
    }
    g_entity_count = 0;
    g3d_log(G3D_LOG_INFO, "Entity system shut down\n");
}


/* ---------------------------------------------------------------------------
 *  X-ray: walls (or anything) that turn translucent when they hide the character from the camera
 * ------------------------------------------------------------------------- */
int g3d_entity_impl_set_xray(int entity_id, int on) {
    G3DEntity *e = g3d_entity_impl_get(entity_id);
    if (!e) return 0;
    if (on && !e->xray) { e->xray_base = e->opacity; e->xray_fade = 1.0f; }
    if (!on && e->xray) e->opacity = e->xray_base;
    e->xray = on ? 1 : 0;
    return 1;
}

/* does segment a->b (t in 0..1) cut the box [mn,mx]? (slab method) */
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
    {   // the segment ends 'radius' before the target: a wall right IN FRONT of the target (hiding nothing) must not turn translucent
        float d[3] = { b[0]-a[0], b[1]-a[1], b[2]-a[2] };
        float len = sqrtf(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]);
        float cut = (len > radius * 2.0f) ? radius : len * 0.5f;
        if (len > 1e-4f) for (int k = 0; k < 3; k++) b[k] -= d[k] / len * cut;
        // and starts 'radius' after the camera: a wall right next to the camera hides nothing either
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
        /* rotation of the group around Y from the world matrix (column X = (cos, 0, -sin)) */
        g3d_sprite_set_origin(w.m[12], w.m[13], w.m[14], atan2f(-w.m[2], w.m[0]));
    } else {
        g3d_sprite_set_origin(0.0f, 0.0f, 0.0f, 0.0f);
    }
}

/* Emissive light of the PIECES of a model spawned with g3d_model_spawn: the child submeshes of `root` whose material
   starts with `name` (case-insensitive; "" = all; ending in $ = exact name) glow with linear (r,g,b), multiplied by their
   color. The first time each piece gets its own copy of its material, so each car turns on its headlights or brake lights
   without touching the others sharing the model. Returns how many pieces changed. */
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
/* Cache of pieces by (root, name): a car asks for its wheels and lights every frame, and walking all the entities of
   the scene for each one cost milliseconds. The stored pieces are checked to still be children of that root; if not,
   they are searched again. */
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
    if (strlen(name) >= sizeof(pc->name)) pc->n = -pc->n;   /* name too long: not cached */
    return pc;
}

/* The piece's own copy of its material (made once; shared materials are not touched). */
static G3DMaterial *part_own_material(G3DEntity *e) {
    G3DMaterial *m = g3d_material_impl_get(e->material_id);
    if (m && m->emis_own) return m;
    int nm = g3d_material_impl_create();
    G3DMaterial *c = g3d_material_impl_get(nm);
    if (!c) return NULL;
    m = g3d_material_impl_get(e->material_id);   /* (the pool does not move, but just in case) */
    if (m) { *c = *m; c->id = nm; c->active = 1; }
    c->from_spawn = 1; c->emis_own = 1;
    c->orig_color[0] = c->color[0]; c->orig_color[1] = c->color[1]; c->orig_color[2] = c->color[2];
    c->orig_metallic = c->metallic; c->orig_roughness = c->roughness;
    e->material_id = nm;
    return c;
}

int g3d_entity_impl_set_part_emissive(int root, const char *name, float r, float g, float b) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active) return 0;
    int n = 0;
    PartCache *pc = part_find(root, name ? name : "");
    int cnt = pc->n < 0 ? -pc->n : pc->n;
    for (int k = 0; k < cnt; k++) {
        G3DMaterial *m = part_own_material(&g_entities[pc->ids[k]]);
        if (!m) continue;
        m->emissive[0] = r > 0.0f ? r : 0.0f; m->emissive[1] = g > 0.0f ? g : 0.0f; m->emissive[2] = b > 0.0f ? b : 0.0f;
        n++;
    }
    return n;
}

/* Burns the pieces 'name' of a spawned model: 0 = as they were ... 1 = charred (almost black soot, rough, no shine).
   Works from the original values, so it can go up little by little or back to 0. */
int g3d_entity_impl_set_part_burnt(int root, const char *name, float amount) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active) return 0;
    float a = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
    static const float soot[3] = { 0.035f, 0.030f, 0.026f };
    int n = 0;
    PartCache *pc = part_find(root, name ? name : "");
    int cnt = pc->n < 0 ? -pc->n : pc->n;
    for (int k = 0; k < cnt; k++) {
        G3DMaterial *m = part_own_material(&g_entities[pc->ids[k]]);
        if (!m) continue;
        for (int c = 0; c < 3; c++) m->color[c] = m->orig_color[c] + (soot[c] - m->orig_color[c]) * a;
        m->metallic = m->orig_metallic * (1.0f - a);
        m->roughness = m->orig_roughness + (0.95f - m->orig_roughness) * a;
        n++;
    }
    return n;
}

/* Rotation of the PIECES of a spawned model (the wheels of a car): the children of `root` whose material starts with
   `name` ("name$" = exact) rotate together around the center of their common box: `spin` around the model's X axis
   (rolling) and then `steer` around the vertical (steering), in radians. For each wheel to spin on itself it must be a
   separate piece (e.g. materials "rueda_DI_...", "rueda_DD_..."). Returns how many pieces it moved. */
/* Rotates the pieces 'name' by an angle (radians) around the axis (ax,ay,az) through the center of their box plus
 * (ox,oy,oz), all in model coordinates: a tilted steering wheel, the hand of a clock (which turns around the dial's
 * axis, not its own center), a door on its hinge... */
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
        e->position = vec3_make(c.x - r.x, c.y - r.y, c.z - r.z);   /* the pivot stays where it was */
        e->rotation = q;
        e->world_matrix_dirty = 1; e->world_stamp = 0; e->box_stamp = 0;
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
        e->position = vec3_make(c.x - r.x, c.y - r.y, c.z - r.z);   /* the center of the wheel stays where it was */
        e->rotation = q;
        e->world_matrix_dirty = 1; e->world_stamp = 0; e->box_stamp = 0;
    }
    return cnt;
}

/* ============================================================================================================================
   DENTS (real deformation of the bodywork): G3D_ENTITY_DENT pushes in the vertices of the pieces of a model spawned with
   g3d_model_spawn around a world point, in a direction, with a smooth falloff and some sheet-metal creases.

   - The first dent gives each touched piece its OWN COPY of its mesh: the other cars of the same model do not change.
     The copies are never freed (on Vulkan the GPU may still be drawing them): when their entity disappears or is
     restored (G3D_ENTITY_DENT_RESET) they become free and the next piece of that same mesh reuses them.
   - The displacement depends only on the vertex POSITION, so vertices duplicated at UV seams or hard edges move
     the same and the mesh does not open.
   - Normals are not recomputed by averaging faces (that would erase hard edges and mark the seams): they are rotated
     with the inverse transpose of the deformation Jacobian, n' = n - g (a.n) / (1 + a.g), with a the direction and g the
     gradient of the dent (computed with central differences). Each side of an edge keeps its normal.
   - Nothing on skinned meshes or meshes with node animation (their vertices are not in the piece's space).
   ============================================================================================================================ */
extern void g3d_rt_mesh_free(G3DMesh *m);
/* vcap/icap: what the copy's arrays and their GPU buffers can hold (subdivision grows them without recreating them) */
typedef struct { G3DMesh *orig; G3DMesh *clone; int ent; uint32_t vcap, icap;
                 int sucia; uint32_t dmin, dmax, dimin; } DentSlot;   /* dirty: dented; d*: what was touched (to restore only that) */
static DentSlot *g_dent = NULL;
static int g_dent_n = 0, g_dent_cap = 0;

#include <time.h>
static double dent_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }
static int dent_match(const char *name, const char *filtro) {
    if (filtro && filtro[0] == '!') return !ent_name_ci(name, filtro + 1);   /* "!rueda" = all except the wheels */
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
/* the copy becomes exactly the original mesh again (its GPU buffers are rewritten, not recreated) */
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
    c->rt_dirty = 2;                                          /* ray tracing: rebuilt as it came (spread over frames) */
    d->sucia = 0; d->dmin = 0xFFFFFFFFu; d->dmax = 0; d->dimin = 0xFFFFFFFFu;
}

/* Subdivides the triangles with edges longer than L (piece space) near the hit (closer than R to (cx,cy,cz)):
   a panel of four big triangles cannot be dented (only its corners move, and the finer upholstery behind it goes
   through). It is decided PER EDGE (the same for both triangles sharing it: no T cracks) and repeated until no long edge
   is left. The duplicated vertices of the seams give midpoints at the same place, and the dent moves them the same.
   Only the candidate triangles (near and with some long edge) are walked: the first child takes the parent's place and
   the rest go to the end. Writes into the copy's arrays while they fit (vcap, icap). *imin = first index position
   touched (to upload only that). */
typedef struct { uint32_t a, b, m, next; } DentArista;   /* edge a-b -> its midpoint vertex m */
static int dent_arista_larga(const G3DVertex *V, uint32_t a, uint32_t b, float L2, float cx, float cy, float cz, float R) {
    const float *pa = V[a].position, *pb = V[b].position;
    float dx = pa[0] - pb[0], dy = pa[1] - pb[1], dz = pa[2] - pb[2];
    float l2 = dx * dx + dy * dy + dz * dz;
    if (l2 <= L2) return 0;
    float mx = (pa[0] + pb[0]) * 0.5f - cx, my = (pa[1] + pb[1]) * 0.5f - cy, mz = (pa[2] + pb[2]) * 0.5f - cz;
    float rr = R + sqrtf(l2) * 0.5f;
    return mx * mx + my * my + mz * mz <= rr * rr;
}
/* Edges already split, in a table with a list per bucket: the link (head of a bucket or `next` of an entry) that
   points to the edge lo-hi, or to the 0xFFFFFFFF at the end of its list */
static uint32_t *dent_enlace(uint32_t *head, DentArista *H, uint32_t cap, uint32_t lo, uint32_t hi) {
    uint32_t *link = &head[(lo * 2654435761u ^ hi * 40503u) & (cap - 1)];
    while (*link != 0xFFFFFFFFu && !(H[*link].a == lo && H[*link].b == hi)) link = &H[*link].next;
    return link;
}
static uint32_t dent_buscar(uint32_t *head, DentArista *H, uint32_t cap, uint32_t a, uint32_t b) {
    uint32_t k = *dent_enlace(head, H, cap, a < b ? a : b, a < b ? b : a);
    return k != 0xFFFFFFFFu ? H[k].m : 0xFFFFFFFFu;
}
static void dent_subdividir(G3DMesh *c, uint32_t vcap, uint32_t icap, float L, float cx, float cy, float cz, float R, uint32_t *imin) {
    float L2 = L * L;
    G3DVertex *V = c->vertices; uint32_t *I = c->indices;
    uint32_t nt = c->index_count / 3;
    /* candidates: triangles with some long edge inside the zone */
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
        /* one block: the edges (three per candidate at most) and after them the head of each bucket */
        DentArista *H = (DentArista *)malloc((size_t)ncand * 3 * sizeof(DentArista) + (size_t)cap * sizeof(uint32_t));
        if (!H) break;
        uint32_t *head = (uint32_t *)(H + (size_t)ncand * 3);
        for (uint32_t k = 0; k < cap; k++) head[k] = 0xFFFFFFFFu;
        uint32_t nuevos = 0, extra = 0;
        for (uint32_t q = 0; q < ncand; q++) {
            uint32_t t = T[q];
            for (int e = 0; e < 3; e++) {
                uint32_t a = I[t * 3 + e], b = I[t * 3 + (e + 1) % 3];
                if (!dent_arista_larga(V, a, b, L2, cx, cy, cz, R)) continue;
                uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
                uint32_t *link = dent_enlace(head, H, cap, lo, hi);
                if (*link == 0xFFFFFFFFu) {
                    H[nuevos] = (DentArista){ lo, hi, vc + nuevos, 0xFFFFFFFFu };
                    *link = nuevos++;
                }
                extra += 3;                                   /* each split edge of a triangle gives it one more child */
            }
        }
        if (!nuevos || vc + nuevos > vcap || ic + extra > icap) { free(H); break; }   /* does not fit: stays as it is */
        for (uint32_t k = 0; k < nuevos; k++) {
            G3DVertex *A = &V[H[k].a], *B = &V[H[k].b], *M = &V[H[k].m];
            for (int j = 0; j < 3; j++) M->position[j] = (A->position[j] + B->position[j]) * 0.5f;
            float nl = 0.0f;
            for (int j = 0; j < 3; j++) { M->normal[j] = A->normal[j] + B->normal[j]; nl += M->normal[j] * M->normal[j]; }
            nl = sqrtf(nl); if (nl > 1e-8f) for (int j = 0; j < 3; j++) M->normal[j] /= nl; else memcpy(M->normal, A->normal, sizeof(M->normal));
            for (int j = 0; j < 2; j++) M->texcoord[j] = (A->texcoord[j] + B->texcoord[j]) * 0.5f;
        }
        c->vertex_count = vc + nuevos;
        /* the children: the first in the parent's place, the rest at the end; those that still have long edges, to the new list */
        uint32_t *T2 = (uint32_t *)malloc(((size_t)ncand * 4 + 16) * sizeof(uint32_t));
        if (!T2) { free(H); break; }
        uint32_t n2 = 0, fin = ic;
        for (uint32_t q = 0; q < ncand; q++) {
            uint32_t t = T[q];
            uint32_t v[3] = { I[t * 3], I[t * 3 + 1], I[t * 3 + 2] }, m[3];
            int k = 0;
            for (int e = 0; e < 3; e++) { m[e] = dent_buscar(head, H, cap, v[e], v[(e + 1) % 3]); if (m[e] != 0xFFFFFFFFu) k++; }
            uint32_t hijos[12]; int nh = 0;
            #define TRI(x, y, z) do { hijos[nh++] = (x); hijos[nh++] = (y); hijos[nh++] = (z); } while (0)
            if (k == 0) continue;
            if (k == 3) { TRI(v[0], m[0], m[2]); TRI(m[0], v[1], m[1]); TRI(m[2], m[1], v[2]); TRI(m[0], m[1], m[2]); }
            else {
                for (int r = 0; r < 3; r++) { /* rotate (same winding) until the split edge(s) are where the cases expect them */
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
    for (k = 0; k < g_dent_n; k++) {                         /* a free copy of this same mesh */
        if (!dent_slot_libre(k) || g_dent[k].orig != m || strcmp(g_dent[k].clone->name, m->name) != 0) continue;
        dent_restaurar(k);
        g_dent[k].ent = ent; e->mesh = g_dent[k].clone; *slot = k;
        return g_dent[k].clone;
    }
    /* new copy with room to grow: twice the size (and a bit more for small pieces) */
    uint32_t vcap = m->vertex_count * 2 + 3000, icap = m->index_count * 2 + 18000;
    G3DMesh *c = (G3DMesh *)malloc(sizeof(G3DMesh));
    if (!c) return NULL;
    *c = *m;                                                  /* name, material, shininess, gloss... the same */
    c->vertices = (G3DVertex *)calloc(vcap, sizeof(G3DVertex));
    c->indices = (uint32_t *)calloc(icap, sizeof(uint32_t));   /* the (0,0,0) padding is degenerate triangles: not visible */
    if (!c->vertices || !c->indices) { free(c->vertices); free(c->indices); free(c); return NULL; }
    memcpy(c->vertices, m->vertices, (size_t)m->vertex_count * sizeof(G3DVertex));
    memcpy(c->indices, m->indices, (size_t)m->index_count * sizeof(uint32_t));
    c->vao = c->vbo = c->ebo = 0; c->gpu_uploaded = 0;        /* the GPU data and what is computed: its own */
    c->rhi_vb = c->rhi_ib = NULL; c->rhi_geo = NULL;
    c->terrain_holes = NULL; c->lod = NULL; c->rt_blas = NULL; c->rt_stamp = 0;
    c->auto_n = 0; c->auto_l = NULL; c->phys_pos = NULL;
    c->rt_deform = 1; c->rt_dirty = 0;                       /* ray tracing: refitted or rebuilt when dented (libmod_3d_rt.c) */
    c->skin_model = NULL; c->skin_vb = NULL; c->skin_geo = c->skin_geo_pos = NULL; c->skin_jrad = NULL;
    c->vertex_count = vcap; c->index_count = icap;            /* the GPU buffers are created with the full capacity already */
    int ok = g3d_mesh_upload_gpu(c);
    c->vertex_count = m->vertex_count; c->index_count = m->index_count;
    if (!ok) { free(c->vertices); free(c->indices); free(c); return NULL; }
    if (g_dent_n == g_dent_cap) {
        int nc = g_dent_cap ? g_dent_cap * 2 : 64;
        DentSlot *ns = (DentSlot *)realloc(g_dent, (size_t)nc * sizeof(DentSlot));
        if (!ns) return NULL;                                 /* (the copy is lost: very rare) */
        g_dent = ns; g_dent_cap = nc;
    }
    k = g_dent_n++;
    g_dent[k].orig = m; g_dent[k].clone = c; g_dent[k].ent = ent; g_dent[k].vcap = vcap; g_dent[k].icap = icap;
    g_dent[k].sucia = 0; g_dent[k].dmin = 0xFFFFFFFFu; g_dent[k].dmax = 0; g_dent[k].dimin = 0xFFFFFFFFu;
    g3d_handle_add(G3D_HT_G3DMesh, c);          /* G3D_ENTITY_MESH returns it to the program */
    e->mesh = c; *slot = k;
    return c;
}

/* The depth h at point q (piece space, relative to the hit center) and its gradient g (exact).
   The zone is an ellipsoid somewhat elongated in the hit direction (a): what is behind the panel sinks almost the
   same and does not go through it. Falloff (1-t^2)^2 times some creases that depend only on the position ON the panel
   (axes u,v perpendicular to a): if they changed with depth, two surfaces a few mm apart would move differently. */
typedef struct { float ax, ay, az, ux, uy, uz, vx, vy, vz, r2, prof, arr, w, fase; } DentCfg;
#define DENT_EJE 0.6f        /* t^2 = (dist. to the axis^2 + DENT_EJE * depth^2) / r^2: reaches r / sqrt(DENT_EJE) along the axis */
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
        /* wavy creases (not an egg box): a long winding one and a shorter cross one; each hit has its own phase */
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

/* One piece of a dent: prepared on the calling thread; split on a worker (only its own copy is written); its vertices
   dented in chunks on any worker (DentChunk); uploaded on the calling thread. */
typedef struct {
    G3DMesh *cm; int slot; uint32_t vcap, icap;
    float cx, cy, cz, s, r; DentCfg K;
    uint32_t vc_antes, imin, vmin, vmax; int tocados;
    double ms_split, ms_dent;                                  /* (G3D_DENT_LOG) */
} DentJob;
/* vertices [v0, v1) of a piece: what was touched and the spans of old vertices to upload (begin, end pairs) */
typedef struct {
    DentJob *j; uint32_t v0, v1;
    uint32_t vmin, vmax; int tocados; double ms;
    uint32_t *sp; int nsp, capsp;
} DentChunk;
#define DENT_CHUNK 4096
static void dent_span(DentChunk *c, uint32_t a, uint32_t b) {
    if (c->nsp == c->capsp) {
        int nc = c->capsp ? c->capsp * 2 : 4;
        uint32_t *n = (uint32_t *)realloc(c->sp, (size_t)nc * 2 * sizeof(uint32_t));
        if (!n) { if (c->nsp) { c->sp[2 * c->nsp - 1] = b; } return; }   /* (no room: the last span grows to cover it) */
        c->sp = n; c->capsp = nc;
    }
    c->sp[2 * c->nsp] = a; c->sp[2 * c->nsp + 1] = b; c->nsp++;
}
/* triangles longer than ~7 cm (world) in the hit zone, split (per piece) */
static void dent_split_job(void *ud, int begin, int end) {
    DentJob *J = (DentJob *)ud;
    const float alcance2 = 1.0f / DENT_EJE;
    for (int q = begin; q < end; q++) {
        DentJob *j = &J[q];
        G3DMesh *cm = j->cm;
        double t0 = dent_ms();
        j->vc_antes = cm->vertex_count; j->imin = 0xFFFFFFFFu; j->vmin = 0xFFFFFFFFu; j->vmax = 0; j->tocados = 0;
        dent_subdividir(cm, j->vcap, j->icap, 0.07f / j->s, j->cx, j->cy, j->cz, j->r * sqrtf(alcance2), &j->imin);
        if (cm->vertex_count > j->vc_antes) { j->vmin = j->vc_antes; j->vmax = cm->vertex_count - 1; }
        j->ms_split = dent_ms() - t0;
    }
}
/* the dent on a chunk of a piece's vertices: each vertex only depends on itself */
static void dent_chunk_job(void *ud, int begin, int end) {
    DentChunk *C = (DentChunk *)ud;
    for (int q = begin; q < end; q++) {
        DentChunk *c = &C[q];
        DentJob *j = c->j;
        G3DMesh *cm = j->cm;
        const DentCfg *K = &j->K;
        float ax = K->ax, ay = K->ay, az = K->az;
        float lim = (1.0f / DENT_EJE) * K->r2;
        double t0 = dent_ms();
        uint32_t vmin = 0xFFFFFFFFu, vmax = 0, vc_antes = j->vc_antes;
        int tocados = 0;
        uint32_t ts0 = 1, ts1 = 0;                             /* span of old touched vertices not listed yet */
        for (uint32_t v = c->v0; v < c->v1; v++) {
            G3DVertex *vx = &cm->vertices[v];
            float qx = vx->position[0] - j->cx, qy = vx->position[1] - j->cy, qz = vx->position[2] - j->cz;
            if (qx * qx + qy * qy + qz * qz >= lim) continue;
            float g[3];
            float h = dent_hg(K, qx, qy, qz, g);
            if (h == 0.0f) continue;
            float gx = g[0], gy = g[1], gz = g[2];
            float ag = ax * gx + ay * gy + az * gz;
            if (1.0f + ag < 0.25f) {                          /* do not let it fold (flipped normal) */
                float k = -0.75f / ag; gx *= k; gy *= k; gz *= k; ag = -0.75f;
            }
            vx->position[0] += ax * h; vx->position[1] += ay * h; vx->position[2] += az * h;
            /* normal: inverse transpose of the Jacobian (I + a g^T): n' = n - g (a.n) / (1 + a.g) */
            float *n = vx->normal;
            float an = (ax * n[0] + ay * n[1] + az * n[2]) / (1.0f + ag);
            float nx = n[0] - gx * an, ny = n[1] - gy * an, nz = n[2] - gz * an;
            float nl = sqrtf(nx * nx + ny * ny + nz * nz);
            if (nl > 1e-8f) { n[0] = nx / nl; n[1] = ny / nl; n[2] = nz / nl; }
            if (v < vmin) vmin = v;
            if (v > vmax) vmax = v;
            if (v < vc_antes) {                                /* the new ones are uploaded together at the end */
                if (ts0 <= ts1 && v > ts1 + 2048) { dent_span(c, ts0, ts1); ts0 = 1; ts1 = 0; }   /* gaps over 64 KB: another upload */
                if (ts0 > ts1) ts0 = v;
                ts1 = v;
            }
            tocados++;
        }
        if (ts0 <= ts1) dent_span(c, ts0, ts1);
        c->vmin = vmin; c->vmax = vmax; c->tocados = tocados; c->ms = dent_ms() - t0;
    }
}

/* (wx,wy,wz) hit point in the world; (dx,dy,dz) where the panel sinks towards (normally the hit direction);
   radius and depth in world meters; creases 0..1 (smooth panel .. very creased). name filters the pieces like
   G3D_ENTITY_SET_PART_EMISSIVE ("" all, "!rueda" all except those starting with rueda).
   Returns how many pieces were dented. */
int g3d_entity_impl_dent(int root, const char *nombre, float wx, float wy, float wz, float dx, float dy, float dz,
                         float radio, float prof, float arrugas) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active || radio <= 0.0f || prof == 0.0f) return 0;
    float dl = sqrtf(dx * dx + dy * dy + dz * dz);
    if (dl < 1e-6f) return 0;
    if (prof > radio * 0.6f) prof = radio * 0.6f;              /* deeper than this the panel would fold over itself */
    if (prof < -radio * 0.6f) prof = -radio * 0.6f;
    if (arrugas < 0.0f) arrugas = 0.0f; if (arrugas > 1.0f) arrugas = 1.0f;
    int prof_on = getenv("G3D_DENT_LOG") != NULL;
    double t_ini = prof_on ? dent_ms() : 0.0, tc = 0, t0;
    const float alcance2 = 1.0f / DENT_EJE;                    /* (how far it reaches, in r^2) */
    /* 1) here: the pieces it reaches and their copies (a new copy creates GPU buffers) */
    int nj = 0, capj = 0;
    DentJob *J = NULL;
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
        /* far from the piece: no copy at all */
        float ex = fmaxf(fmaxf(m->aabb_min[0] - c.x, c.x - m->aabb_max[0]), 0.0f);
        float ey = fmaxf(fmaxf(m->aabb_min[1] - c.y, c.y - m->aabb_max[1]), 0.0f);
        float ez = fmaxf(fmaxf(m->aabb_min[2] - c.z, c.z - m->aabb_max[2]), 0.0f);
        if (ex * ex + ey * ey + ez * ez >= alcance2 * r2) continue;
        int slot = -1;
        if (prof_on) t0 = dent_ms();
        G3DMesh *cm = dent_copia(i, e, &slot);
        if (prof_on) tc += dent_ms() - t0;
        if (getenv("G3D_DENT_LOG") && getenv("G3D_DENT_LOG")[0] == '2') printf("G3D: DENT %s vertices=%u %s\n", m->name, cm ? cm->vertex_count : m->vertex_count,
                                           cm ? "" : (m->skinned ? "SKIPPED (skinned)" : m->anim_node >= 0 ? "SKIPPED (animated node)" : "SKIPPED"));
        if (!cm) continue;
        if (nj == capj) {
            int nc = capj ? capj * 2 : 32;
            DentJob *nJ = (DentJob *)realloc(J, (size_t)nc * sizeof(DentJob));
            if (!nJ) break;
            J = nJ; capj = nc;
        }
        DentJob *j = &J[nj++];
        memset(j, 0, sizeof(*j));
        j->cm = cm; j->slot = slot; j->vcap = g_dent[slot].vcap; j->icap = g_dent[slot].icap;
        j->cx = c.x; j->cy = c.y; j->cz = c.z; j->s = s; j->r = r;
        DentCfg *K = &j->K;
        K->fase = wx * 3.1f + wy * 5.3f + wz * 1.7f;
        K->ax = ax; K->ay = ay; K->az = az; K->r2 = r2; K->prof = p; K->arr = arrugas; K->w = 6.2832f / (0.45f / s);   /* folds of ~45 cm */
        {   /* u, v: two axes on the sheet metal */
            float tx = fabsf(ax) < 0.9f ? 1.0f : 0.0f, ty = fabsf(ax) < 0.9f ? 0.0f : 1.0f, tz = 0.0f;
            K->ux = ay * tz - az * ty; K->uy = az * tx - ax * tz; K->uz = ax * ty - ay * tx;
            float ul = sqrtf(K->ux * K->ux + K->uy * K->uy + K->uz * K->uz); K->ux /= ul; K->uy /= ul; K->uz /= ul;
            K->vx = ay * K->uz - az * K->uy; K->vy = az * K->ux - ax * K->uz; K->vz = ax * K->uy - ay * K->ux;
        }
    }
    /* 2) on the job threads: the pieces split at the same time (each one only writes its own copy), then all their
       vertices dented in chunks (a big piece no longer keeps one thread busy while the rest wait) */
    double tp = prof_on ? dent_ms() : 0.0;
    g3d_jobs_parallel_for(nj, 1, dent_split_job, J);
    int nch = 0;
    for (int q = 0; q < nj; q++) nch += (int)((J[q].cm->vertex_count + DENT_CHUNK - 1) / DENT_CHUNK);
    DentChunk *C = nch ? (DentChunk *)calloc((size_t)nch, sizeof(DentChunk)) : NULL;
    if (nch && !C) nch = 0;
    for (int q = 0, k = 0; q < nj && C; q++)
        for (uint32_t v0 = 0; v0 < J[q].cm->vertex_count; v0 += DENT_CHUNK, k++) {
            C[k].j = &J[q]; C[k].v0 = v0;
            C[k].v1 = v0 + DENT_CHUNK < J[q].cm->vertex_count ? v0 + DENT_CHUNK : J[q].cm->vertex_count;
        }
    g3d_jobs_parallel_for(nch, 1, dent_chunk_job, C);
    for (int k = 0; k < nch; k++) {                           /* what each piece got */
        DentJob *j = C[k].j;
        if (C[k].vmin < j->vmin) j->vmin = C[k].vmin;
        if (C[k].vmin <= C[k].vmax && C[k].vmax > j->vmax) j->vmax = C[k].vmax;
        j->tocados += C[k].tocados; j->ms_dent += C[k].ms;
    }
    for (int q = 0; q < nj; q++)
        if (J[q].vmin <= J[q].vmax || J[q].imin != 0xFFFFFFFFu) g3d_mesh_calculate_bounds(J[q].cm);
    if (prof_on) tp = dent_ms() - tp;
    /* 3) here: what changed goes to the GPU */
    if (prof_on) t0 = dent_ms();
    int piezas = 0;
    for (int q = 0; q < nj; q++) {
        DentJob *j = &J[q];
        G3DMesh *cm = j->cm;
        if (j->vmin <= j->vmax || j->imin != 0xFFFFFFFFu) {   /* only the spans that changed go to the GPU */
            DentSlot *ds = &g_dent[j->slot];
            ds->sucia = 1;
            if (j->vmin < ds->dmin) ds->dmin = j->vmin;
            if (j->vmin <= j->vmax && j->vmax > ds->dmax) ds->dmax = j->vmax;
            if (j->imin < ds->dimin) ds->dimin = j->imin;
#ifndef VITA
            for (int k = 0; k < nch; k++) {
                if (C[k].j != j) continue;
                for (int t = 0; t < C[k].nsp; t++)
                    rhi_buffer_update(cm->rhi_vb, (size_t)C[k].sp[2 * t] * sizeof(G3DVertex), (size_t)(C[k].sp[2 * t + 1] - C[k].sp[2 * t] + 1) * sizeof(G3DVertex), &cm->vertices[C[k].sp[2 * t]]);
            }
            if (cm->vertex_count > j->vc_antes) rhi_buffer_update(cm->rhi_vb, (size_t)j->vc_antes * sizeof(G3DVertex), (size_t)(cm->vertex_count - j->vc_antes) * sizeof(G3DVertex), &cm->vertices[j->vc_antes]);
            if (j->imin < cm->index_count) rhi_buffer_update(cm->rhi_ib, (size_t)j->imin * sizeof(uint32_t), (size_t)(cm->index_count - j->imin) * sizeof(uint32_t), &cm->indices[j->imin]);
#else
            g3d_mesh_update_gpu(cm); g3d_mesh_update_indices_gpu(cm);
#endif
            /* ray tracing: refitted if only vertices moved, rebuilt (spread over frames) if triangles were split */
            if (cm->vertex_count > j->vc_antes || j->imin != 0xFFFFFFFFu) cm->rt_dirty = 2;
            else if (cm->rt_dirty < 1) cm->rt_dirty = 1;
        }
        if (j->tocados) piezas++;
    }
    for (int k = 0; k < nch; k++) free(C[k].sp);
    free(C);
    if (prof_on && getenv("G3D_DENT_LOG")[0] == '2')
        for (int q = 0; q < nj; q++) printf("G3D: DENT   %-24s %6u vertices: split %.2f ms, dent %.2f ms\n", J[q].cm->name, J[q].cm->vertex_count, J[q].ms_split, J[q].ms_dent);
    free(J);
    if (prof_on) printf("G3D: DENT root %d: %d pieces in %.2f ms (copy %.1f, split+dent %.1f on %d threads, upload %.1f)\n", root, piezas,
                        dent_ms() - t_ini, tc, tp, g3d_jobs_workers() + 1, dent_ms() - t0);
    return piezas;
}

/* Prepares the copies of all the pieces in advance (at load time): the first hit no longer has to create them. */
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

/* Leaves the pieces as they came from the factory (their copy becomes the original mesh again, no dents). Returns how many. */
int g3d_entity_impl_dent_reset(int root) {
    if (root < 0 || root >= g_entity_count || !g_entities[root].active) return 0;
    int n = 0;
    for (int k = 0; k < g_dent_n; k++) {      /* restored in place (and only what was touched): the copy stays prepared */
        int i = g_dent[k].ent;
        if (dent_slot_libre(k) || g_entities[i].parent_id != root || !g_dent[k].sucia) continue;
        dent_restaurar(k);
        n++;
    }
    return n;
}
/* how many dented copies exist (in use or free): for debugging */
int g3d_entity_impl_dent_copies(void) { return g_dent_n; }
