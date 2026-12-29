/*
 * libmod_3d_wldobj.c - the objects a .wld map places (G3DWldObject), put into a scene.
 *
 * The map only says what goes where; this turns each object into the engine's own things:
 *   MODEL  the model of its file (loaded once for every object that uses it), turned and scaled, tinted; SOLID adds a
 *          box around it that nothing goes through.
 *   LIGHT  a point light, or a spot (G3D_WLD_OBJ_SPOT) towards its yaw and pitch.
 *   FIRE   the engine's fire (flames, their light, smoke and embers).
 *   SMOKE  a column of the lit smoke of G3D_FX, emitted every frame.
 *   ZONE   nothing to see: the game asks g3d_wld_zone_at (their actions are in the core, libmod_3d_wld.c).
 *   DOOR   a model with a box, turned each frame as the core says (g3d_wld_door_pose).
 * Fires and smoke hang from an empty entity of the scene, so destroying the scene takes them away. g3d_wld_objects_spawn
 * first takes away what it put before.
 */
#include "libmod_3d_wld.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_light.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_fire.h"
#include "libmod_3d_fx.h"
#include "libmod_3d_physics.h"
#include "libmod_3d_log.h"
#include "g3d.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>

#define DEG (3.14159265358979323846 / 180.0)

typedef struct {
    int index;           /* of the object in the map */
    int kind;
    int scene;
    int entity;          /* the root of a model, or the empty entity of a fire or smoke; -1 */
    int light;           /* -1 */
    int box;             /* -1 */
    float pos[3];
    float size, amount, acc;
    int pal;
    G3DModel *model;     /* a door: its model, scale and the yaw it was last put at */
    float sc[3], last_yaw;
} WSpawn;
static WSpawn *g_sp; static int g_nsp;

/* the models already loaded: a map with twenty chairs loads the chair once */
typedef struct { char path[512]; void *model; } WModel;
static WModel *g_models; static int g_nmodels;

static void *model_load(const char *path) {
    WModel *known = NULL;
    for (int i = 0; i < g_nmodels; i++) if (!strcmp(g_models[i].path, path)) known = &g_models[i];
    if (known && known->model) return known->model;
    if (known) {                                     /* it failed: again only if the file is there now */
        FILE *f = fopen(path, "rb");
        if (!f) return NULL;
        fclose(f);
    }
    const char *dot = strrchr(path, '.');
    int64_t r = -1;
    if (dot && (!strcasecmp(dot, ".glb") || !strcasecmp(dot, ".gltf"))) r = g3d_model_load_gltf(path);
    else if (dot && !strcasecmp(dot, ".obj")) r = g3d_model_load_obj(path);
    else if (dot && !strcasecmp(dot, ".fbx")) r = g3d_model_load_fbx(path);
    void *m = r > 0 ? (void *)(intptr_t)r : NULL;
    if (known) { known->model = m; return m; }
    if (!m) g3d_log(G3D_LOG_ERROR, "wld: the model of an object does not load: %s\n", path);
    g_models = (WModel *)realloc(g_models, (size_t)(g_nmodels + 1) * sizeof(WModel));
    snprintf(g_models[g_nmodels].path, sizeof(g_models[g_nmodels].path), "%s", path);
    g_models[g_nmodels++].model = m;                  /* a failure is remembered (said once) */
    return m;
}

/* the entity is still the one we made (the game may have destroyed the scene) */
static int entity_ours(const WSpawn *s) {
    if (s->entity < 0) return 0;
    G3DEntity *e = g3d_entity_impl_get(s->entity);
    return e && e->active && e->scene_id == s->scene;
}

void g3d_wld_objects_clear(void) {
    for (int i = 0; i < g_nsp; i++) {
        WSpawn *s = &g_sp[i];
        if (entity_ours(s)) {
            if (s->kind == G3D_WLD_OBJ_MODEL || s->kind == G3D_WLD_OBJ_DOOR) g3d_model_despawn(s->entity);
            else g3d_entity_impl_destroy(s->entity);
        }
        if (s->light >= 0) {
            G3DLight *l = g3d_light_impl_get(s->light);
            if (l && l->active) { g3d_scene_impl_remove_light(s->scene, s->light); g3d_light_destroy(s->light); }
        }
        if (s->box >= 0) g3d_collider_remove_box(s->box);
    }
    free(g_sp); g_sp = NULL; g_nsp = 0;
}

static float or1(float v) { return v > 0 ? v : 1.0f; }

/* a box around the model, turned yaw: what nothing goes through (0 if it has no size) */
static int model_box_of(const G3DModel *m, const float p[3], float sx, float sy, float sz, float yaw, float mn[3], float mx[3]) {
    float c = cosf(yaw), sn = sinf(yaw);
    mn[0] = 1e30f; mn[1] = p[1] + m->aabb_min[1] * sy; mn[2] = 1e30f;
    mx[0] = -1e30f; mx[1] = p[1] + m->aabb_max[1] * sy; mx[2] = -1e30f;
    for (int k = 0; k < 4; k++) {
        float lx = ((k & 1) ? m->aabb_max[0] : m->aabb_min[0]) * sx, lz = ((k & 2) ? m->aabb_max[2] : m->aabb_min[2]) * sz;
        float wx = p[0] + lx * c + lz * sn, wz = p[2] - lx * sn + lz * c;
        if (wx < mn[0]) mn[0] = wx;
        if (wx > mx[0]) mx[0] = wx;
        if (wz < mn[2]) mn[2] = wz;
        if (wz > mx[2]) mx[2] = wz;
    }
    return mx[0] > mn[0] && mx[1] > mn[1] && mx[2] > mn[2];
}
static int model_box(const G3DModel *m, const float p[3], float sx, float sy, float sz, float yaw) {
    float mn[3], mx[3];
    if (!model_box_of(m, p, sx, sy, sz, yaw, mn, mx)) return -1;
    return g3d_collider_add_box(mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
}
/* a door: its entity and its box where the map says it is now */
static void door_place(WSpawn *s) {
    float p[3], yaw;
    if (!s->model || !g3d_wld_door_pose(s->index, p, &yaw)) return;
    s->last_yaw = yaw;
    const G3DWldObject *o = g3d_wld_object(s->index, NULL);
    float a = (float)(yaw * DEG);
    g3d_entity_impl_set_position(s->entity, p[0], p[1], p[2]);
    g3d_entity_impl_set_rotation(s->entity, (float)(o->pitch * DEG), a, (float)(o->roll * DEG));
    float mn[3], mx[3];
    if (s->box >= 0) {
        if (model_box_of(s->model, p, s->sc[0], s->sc[1], s->sc[2], a, mn, mx))
            g3d_collider_set_box(s->box, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
    }
}

int g3d_wld_objects_spawn(int scene) {
    g3d_wld_objects_clear();
    if (!g3d_scene_impl_get(scene)) return 0;
    int n = g3d_wld_object_count(), made = 0;
    const char *dir = g3d_wld_dir();
    int active = g3d_scene_impl_get_active();
    for (int i = 0; i < n; i++) {
        float p[3];
        const G3DWldObject *o = g3d_wld_object(i, p);
        if (!o || o->kind == G3D_WLD_OBJ_ZONE) continue;
        WSpawn s; memset(&s, 0, sizeof(s));
        s.index = i; s.kind = o->kind; s.scene = scene; s.entity = s.light = s.box = -1;
        memcpy(s.pos, p, sizeof(s.pos));
        float yaw = (float)(o->yaw * DEG), pitch = (float)(o->pitch * DEG), roll = (float)(o->roll * DEG);
        switch (o->kind) {
            case G3D_WLD_OBJ_MODEL:
            case G3D_WLD_OBJ_DOOR: {
                if (!o->path[0]) break;
                char path[512];
                int abs = o->path[0] == '/' || o->path[0] == '\\' || o->path[1] == ':';
                snprintf(path, sizeof(path), "%s%s", abs ? "" : dir, o->path);
                G3DModel *m = (G3DModel *)model_load(path);
                if (!m) break;
                s.entity = g3d_model_spawn(scene, m, p[0], p[1], p[2], 0.0f, yaw);
                if (s.entity < 0) break;
                float sx = or1(o->sx), sy = o->sy > 0 ? o->sy : sx, sz = o->sz > 0 ? o->sz : sx;   /* one scale: all three */
                g3d_entity_impl_set_rotation(s.entity, pitch, yaw, roll);
                if (sx != 1.0f || sy != 1.0f || sz != 1.0f) g3d_entity_impl_set_scale(s.entity, sx, sy, sz);
                if (o->r > 0 || o->g > 0 || o->b > 0) g3d_entity_impl_set_color(s.entity, o->r, o->g, o->b);
                if (o->kind == G3D_WLD_OBJ_DOOR) {        /* a door: the core turns it; its box, always */
                    float mn[3] = { m->aabb_min[0] * sx, m->aabb_min[1] * sy, m->aabb_min[2] * sz };
                    float mx[3] = { m->aabb_max[0] * sx, m->aabb_max[1] * sy, m->aabb_max[2] * sz };
                    g3d_wld_object_set_box(i, mn, mx);
                    s.model = m; s.sc[0] = sx; s.sc[1] = sy; s.sc[2] = sz;
                    s.box = model_box(m, p, sx, sy, sz, yaw);
                    door_place(&s);
                } else if (o->flags & G3D_WLD_OBJ_SOLID) s.box = model_box(m, p, sx, sy, sz, yaw);
                break;
            }
            case G3D_WLD_OBJ_LIGHT: {
                int spot = (o->flags & G3D_WLD_OBJ_SPOT) != 0;
                float r = o->r, g = o->g, b = o->b;
                if (r <= 0 && g <= 0 && b <= 0) { r = 1.0f; g = 0.9f; b = 0.75f; }
                s.light = (int)g3d_light_create(spot ? G3D_LIGHT_TYPE_SPOT : G3D_LIGHT_TYPE_POINT, r, g, b);
                if (s.light < 0) break;
                if (active != scene) {                     /* a new light goes to the active scene: to this one instead */
                    if (active >= 0) g3d_scene_impl_remove_light(active, s.light);
                    g3d_scene_impl_add_light(scene, s.light);
                }
                g3d_light_set_position(s.light, p[0], p[1], p[2]);
                g3d_light_set_intensity(s.light, or1(o->p0));
                g3d_light_set_range(s.light, o->p1 > 0 ? o->p1 : 8.0f);
                if (spot) {
                    g3d_light_set_direction(s.light, sinf(yaw) * cosf(pitch), -sinf(pitch), cosf(yaw) * cosf(pitch));
                    g3d_light_set_cone(s.light, 45.0f);
                }
                if (o->flags & G3D_WLD_OBJ_SHADOW) g3d_light_enable_shadow(s.light, 1);
                break;
            }
            case G3D_WLD_OBJ_FIRE:
            case G3D_WLD_OBJ_SMOKE:
                s.entity = g3d_entity_impl_spawn(scene, 0, p[0], p[1], p[2]);   /* empty: it carries them */
                if (s.entity < 0) break;
                s.size = or1(o->p0);
                if (o->kind == G3D_WLD_OBJ_FIRE) { g3d_fire_add_owned(0, 0, 0, s.size, s.entity); break; }
                s.amount = o->p1 > 0 ? (o->p1 < 1 ? o->p1 : 1.0f) : 1.0f;
                {   /* the smoke has three colours: white, soot, grey */
                    float lum = 0.3f * o->r + 0.59f * o->g + 0.11f * o->b;
                    s.pal = (o->r <= 0 && o->g <= 0 && o->b <= 0) ? 2 : lum > 0.66f ? 0 : lum < 0.33f ? 1 : 2;
                }
                break;
        }
        if (s.entity < 0 && s.light < 0) continue;
        g_sp = (WSpawn *)realloc(g_sp, (size_t)(g_nsp + 1) * sizeof(WSpawn));
        g_sp[g_nsp++] = s;
        made++;
    }
    return made;
}

int g3d_wld_object_handle(int index) {
    for (int i = 0; i < g_nsp; i++)
        if (g_sp[i].index == index) return g_sp[i].kind == G3D_WLD_OBJ_LIGHT ? g_sp[i].light : g_sp[i].entity;
    return -1;
}

/* smoke rises: so many puffs a second for each column of the active scene */
#define SMOKE_RATE 10.0f
void g3d_wld_frame_objects(double seconds) {
    static double last = -1;
    float dt = last < 0 ? 0.0f : (float)(seconds - last);
    last = seconds;
    for (int i = 0; i < g_nsp; i++) {                      /* doors that turned */
        WSpawn *s = &g_sp[i];
        if (s->kind != G3D_WLD_OBJ_DOOR || !entity_ours(s)) continue;
        float yaw;
        if (g3d_wld_door_pose(s->index, NULL, &yaw) && yaw != s->last_yaw) door_place(s);
    }
    if (dt <= 0 || dt > 0.25f) return;
    int active = g3d_scene_impl_get_active();
    for (int i = 0; i < g_nsp; i++) {
        WSpawn *s = &g_sp[i];
        if (s->kind != G3D_WLD_OBJ_SMOKE || s->scene != active || !entity_ours(s)) continue;
        s->acc += dt * SMOKE_RATE * s->amount;
        while (s->acc >= 1.0f) {
            s->acc -= 1.0f;
            float k = s->size;
            float jx = ((float)rand() / RAND_MAX - 0.5f) * 0.3f * k, jz = ((float)rand() / RAND_MAX - 0.5f) * 0.3f * k;
            float wx = ((float)rand() / RAND_MAX - 0.5f) * 0.25f * k, wz = ((float)rand() / RAND_MAX - 0.5f) * 0.25f * k;
            g3d_fx_emit(0, s->pal, s->pos[0] + jx, s->pos[1], s->pos[2] + jz, wx, 0.7f * k, wz,
                        4.0f, 0.35f * k, 1.8f * k, 0.55f, 0.0f, 0.0f, 0.0f, 0.0f);
        }
    }
}
