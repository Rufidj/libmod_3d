/*
 * libmod_3d_light.c - Lighting Management Implementation
 */

#include "libmod_3d_light.h"
#include "libmod_3d_wld.h"
#include "libmod_3d_bsp.h"
#include "libmod_3d_log.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_fire.h"
#include "libmod_3d_fx.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static G3DLight g_lights[G3D_LIGHT_CAP];
static int g_light_count = 0;

int g3d_light_impl_create(int type, float r, float g, float b) {
    /* Reuses the slot of a destroyed light (one from a scene that no longer exists): without this lights only grew,
       and after 32 created in the whole game (sun + headlights of each race and each return to the map) no more
       could be created: the karts' headlights stopped lighting. */
    int light_id = -1;
    for (int i = 0; i < g_light_count; i++)
        if (!g_lights[i].active) { light_id = i; break; }
    if (light_id < 0) {
        if (g_light_count >= G3D_LIGHT_CAP) {
            g3d_log(G3D_LOG_ERROR, "Max lights reached\n");
            return -1;
        }
        light_id = g_light_count++;
    }
    G3DLight *light = &g_lights[light_id];

    memset(light, 0, sizeof(G3DLight));
    light_id++;      /* public ids start at 1: 0 means no light */
    light->id = light_id;
    light->type = type;
    light->active = 1;

    /* Color */
    light->color[0] = (r < 0.0f) ? 0.0f : (r > 1.0f) ? 1.0f : r;
    light->color[1] = (g < 0.0f) ? 0.0f : (g > 1.0f) ? 1.0f : g;
    light->color[2] = (b < 0.0f) ? 0.0f : (b > 1.0f) ? 1.0f : b;

    /* Default values */
    light->intensity = 1.0f;
    light->range = 100.0f;
    light->cone_angle = 45.0f;
    light->cast_shadows = 0;
    light->shadow_resolution = 2048;

    /* Direction defaults to down */
    light->direction = vec3_make(0, -1, 0);

    /* Add to active scene if one exists */
    int active_scene = g3d_scene_impl_get_active();
    if (active_scene >= 0) {
        g3d_scene_impl_add_light(active_scene, light_id);
    }

    g3d_log(G3D_LOG_DEBUG, "Light created: id=%d, type=%d\n", light_id, type);
    return light_id;
}

int g3d_light_impl_destroy(int light_id) {
    if (light_id < 1 || light_id > g_light_count)
        return 0;

    G3DLight *light = &g_lights[light_id - 1];

    if (!light->active)
        return 0;

    /* Remove from all scenes */
    for (int i = 0; i < 16; i++) {
        G3DScene *scene = g3d_scene_impl_get(i);
        if (scene) {
            g3d_scene_impl_remove_light(i, light_id);
        }
    }

    light->active = 0;
    g3d_log(G3D_LOG_DEBUG, "Light destroyed: id=%d\n", light_id);
    return 1;
}

G3DLight *g3d_light_impl_get(int light_id) {
    if (light_id < 1 || light_id > g_light_count)
        return NULL;

    G3DLight *light = &g_lights[light_id - 1];
    if (!light->active)
        return NULL;

    return light;
}

int g3d_light_impl_set_position(int light_id, float x, float y, float z) {
    G3DLight *light = g3d_light_impl_get(light_id);
    if (!light)
        return 0;

    light->position = vec3_make(x, y, z);
    return 1;
}

int g3d_light_impl_set_direction(int light_id, float dx, float dy, float dz) {
    G3DLight *light = g3d_light_impl_get(light_id);
    if (!light)
        return 0;

    Vec3 dir = vec3_make(dx, dy, dz);
    light->direction = vec3_normalize(dir);
    return 1;
}

int g3d_light_impl_set_color(int light_id, float r, float g, float b) {
    G3DLight *light = g3d_light_impl_get(light_id);
    if (!light)
        return 0;

    light->color[0] = (r < 0.0f) ? 0.0f : (r > 1.0f) ? 1.0f : r;
    light->color[1] = (g < 0.0f) ? 0.0f : (g > 1.0f) ? 1.0f : g;
    light->color[2] = (b < 0.0f) ? 0.0f : (b > 1.0f) ? 1.0f : b;
    return 1;
}

int g3d_light_impl_set_intensity(int light_id, float intensity) {
    G3DLight *light = g3d_light_impl_get(light_id);
    if (!light)
        return 0;

    light->intensity = (intensity < 0.0f) ? 0.0f : intensity;
    return 1;
}

int g3d_light_impl_set_range(int light_id, float range) {
    G3DLight *light = g3d_light_impl_get(light_id);
    if (!light)
        return 0;

    light->range = (range < 0.0f) ? 0.0f : range;
    return 1;
}

int g3d_light_impl_set_cone(int light_id, float angle_degrees) {
    G3DLight *light = g3d_light_impl_get(light_id);
    if (!light)
        return 0;

    if (angle_degrees < 1.0f) angle_degrees = 1.0f;
    if (angle_degrees > 179.0f) angle_degrees = 179.0f;
    light->cone_angle = angle_degrees;
    return 1;
}

int g3d_light_impl_enable_shadow(int light_id, int enabled) {
    G3DLight *light = g3d_light_impl_get(light_id);
    if (!light)
        return 0;

    light->cast_shadows = (enabled != 0) ? 1 : 0;
    return 1;
}

int g3d_light_impl_set_shadow_quality(int light_id, int resolution) {
    G3DLight *light = g3d_light_impl_get(light_id);
    if (!light)
        return 0;

    if (resolution < 512)
        resolution = 512;
    if (resolution > 4096)
        resolution = 4096;

    light->shadow_resolution = resolution;
    return 1;
}

int *g3d_light_impl_get_all(int *count) {
    static int light_ids[G3D_LIGHT_CAP];
    int idx = 0;

    for (int i = 0; i < g_light_count; i++) {
        if (g_lights[i].active) {
            light_ids[idx++] = i + 1;
        }
    }

    if (count)
        *count = idx;

    return (idx > 0) ? light_ids : NULL;
}

void g3d_light_impl_shutdown(void) {
    for (int i = 0; i < g_light_count; i++) {
        g_lights[i].active = 0;
    }
    g_light_count = 0;
    g3d_log(G3D_LOG_INFO, "Light system shut down\n");
}

/* ============================================================================
   AUTOMATIC LIGHTS AND FRAME LIGHTS
   Small pieces of a glowing material (glTF emissive) light by themselves: each street lamp bulb, tunnel light or
   red tail light gives a point light of its color, without marking anything in the model. Elongated pieces (neons,
   strips) only glow.
   ============================================================================ */
#define AUTO_MIN_EMIS   0.8f     /* minimum emissive (the largest channel) for a piece to light */
#define AUTO_MAX_SIZE   2.5f     /* longest side of the piece: bigger than this it is no longer a bulb */
#define AUTO_MAX_MESH   512      /* at most this many lights per mesh */
#define AUTO_RANGE      18.0f
#define AUTO_VIEW_DIST  160.0f   /* automatic lights farther than this from the camera do not count */

static float g_auto_k = 1.0f;
static int g_auto_on = -1;
void  g3d_auto_lights_set(float k) { g_auto_k = k < 0.0f ? 0.0f : k; }
float g3d_auto_lights_get(void) { return g_auto_k; }

static int uf_find(int *p, int a) { while (p[a] != a) { p[a] = p[p[a]]; a = p[a]; } return a; }
static void uf_join(int *p, int a, int b) { a = uf_find(p, a); b = uf_find(p, b); if (a != b) p[a < b ? b : a] = a < b ? a : b; }
typedef struct { int64_t k; int v; } vkey;
static int vkey_cmp(const void *a, const void *b) { int64_t x = ((const vkey *)a)->k, y = ((const vkey *)b)->k; return x < y ? -1 : x > y; }

static void mesh_auto_lights(G3DMesh *m) {
    m->auto_n = 0;
    float em = m->emissive[0]; if (m->emissive[1] > em) em = m->emissive[1]; if (m->emissive[2] > em) em = m->emissive[2];
    if (em < AUTO_MIN_EMIS || !m->vertices || !m->indices || m->vertex_count < 3 || m->anim_node >= 0) return;
    int n = (int)m->vertex_count;
    int *p = (int *)malloc((size_t)n * sizeof(int)); vkey *k = (vkey *)malloc((size_t)n * sizeof(vkey));
    if (!p || !k) { free(p); free(k); return; }
    for (int i = 0; i < n; i++) {
        p[i] = i;
        const float *v = m->vertices[i].position;   /* same position (glTF seams) = same vertex */
        int64_t qx = (int64_t)floorf(v[0] * 100.0f) & 0x1FFFFF, qy = (int64_t)floorf(v[1] * 100.0f) & 0x1FFFFF, qz = (int64_t)floorf(v[2] * 100.0f) & 0x1FFFFF;
        k[i].k = (qx << 42) | (qy << 21) | qz; k[i].v = i;
    }
    qsort(k, (size_t)n, sizeof(vkey), vkey_cmp);
    for (int i = 1; i < n; i++) if (k[i].k == k[i - 1].k) uf_join(p, k[i].v, k[i - 1].v);
    free(k);
    for (uint32_t t = 0; t + 2 < m->index_count; t += 3) {
        uint32_t a = m->indices[t], b = m->indices[t + 1], c = m->indices[t + 2];
        if (a < (uint32_t)n && b < (uint32_t)n && c < (uint32_t)n) { uf_join(p, (int)a, (int)b); uf_join(p, (int)b, (int)c); }
    }
    float *bx = (float *)malloc((size_t)n * 6 * sizeof(float));   /* box of each piece, stored in its root */
    if (!bx) { free(p); return; }
    for (int i = 0; i < n; i++) { bx[i*6] = bx[i*6+1] = bx[i*6+2] = 1e30f; bx[i*6+3] = bx[i*6+4] = bx[i*6+5] = -1e30f; }
    for (int i = 0; i < n; i++) {
        int r = uf_find(p, i); const float *v = m->vertices[i].position;
        for (int c = 0; c < 3; c++) { if (v[c] < bx[r*6+c]) bx[r*6+c] = v[c]; if (v[c] > bx[r*6+3+c]) bx[r*6+3+c] = v[c]; }
    }
    float col[3] = { m->emissive[0] / em, m->emissive[1] / em, m->emissive[2] / em };
    float fuerza = (em > 2.0f ? 2.0f : em) * 5.0f;   /* street lamp (1.2) = 6, tunnel light (2.2) = 10 */
    float *out = NULL; int no = 0, cap = 0;
    for (int i = 0; i < n && no < AUTO_MAX_MESH; i++) {
        if (uf_find(p, i) != i) continue;
        float sx = bx[i*6+3] - bx[i*6], sy = bx[i*6+4] - bx[i*6+1], sz = bx[i*6+5] - bx[i*6+2];
        float lado = sx > sy ? (sx > sz ? sx : sz) : (sy > sz ? sy : sz);
        if (lado > AUTO_MAX_SIZE || lado < 0.01f) continue;
        if (no == cap) { cap = cap ? cap * 2 : 16; float *nw = (float *)realloc(out, (size_t)cap * 7 * sizeof(float)); if (!nw) break; out = nw; }
        float *L = out + no * 7;
        L[0] = (bx[i*6] + bx[i*6+3]) * 0.5f; L[1] = bx[i*6+1] - 0.05f; L[2] = (bx[i*6+2] + bx[i*6+5]) * 0.5f;   /* under the bulb */
        L[3] = col[0]; L[4] = col[1]; L[5] = col[2]; L[6] = fuerza;
        no++;
    }
    free(bx); free(p);
    m->auto_l = out; m->auto_n = no;
    if (no > 0 && getenv("G3D_LIGHTS_DEBUG")) fprintf(stderr, "G3D: %d automatic lights in mesh %s (emissive %.2f)\n", no, m->name, em);
}

static G3DFrameLight *g_fl = NULL;
static int g_fl_n = 0, g_fl_cap = 0;
static Vec3 g_fl_cam;
static int g_fl_ngame = 0;
const G3DFrameLight *g3d_frame_light(int i) { return (i >= 0 && i < g_fl_n) ? &g_fl[i] : NULL; }
G3DFrameLight *g3d_frame_light_add(void);
static G3DFrameLight *fl_add(void) { return g3d_frame_light_add(); }
G3DFrameLight *g3d_frame_light_add(void) {
    if (g_fl_n == g_fl_cap) {
        int nc = g_fl_cap ? g_fl_cap * 2 : 256;
        G3DFrameLight *nw = (G3DFrameLight *)realloc(g_fl, (size_t)nc * sizeof(G3DFrameLight));
        if (!nw) return NULL;
        g_fl = nw; g_fl_cap = nc;
    }
    return &g_fl[g_fl_n++];
}

void g3d_frame_lights_build(Vec3 cam) {
    g_fl_n = 0; g_fl_cam = cam;
    int lc = 0; int *ids = g3d_scene_impl_get_lights(&lc);
    for (int i = 0; i < lc && ids; i++) {   /* first the game's ones (headlights, spotlights...) */
        G3DLight *l = g3d_light_impl_get(ids[i]);
        if (!l || !l->active || (l->type != G3D_LIGHT_TYPE_POINT && l->type != G3D_LIGHT_TYPE_SPOT)) continue;
        if (l->intensity <= 0.0f) continue;   /* switched off (flashes waiting for an explosion): it lights nothing, and in the
                                                 grid every pixel within its range still walked it */
        G3DFrameLight *f = fl_add(); if (!f) break;
        f->type = l->type; f->lid = ids[i]; f->pos = l->position; f->dir = vec3_normalize(l->direction);
        f->col[0] = l->color[0]; f->col[1] = l->color[1]; f->col[2] = l->color[2];
        f->intensity = l->intensity; f->range = (l->range > 0.01f) ? l->range : 20.0f; f->cone = l->cone_angle;
    }
    g_fl_ngame = g_fl_n;
    g3d_fire_frame_lights(cam);   /* torches and bonfires: always, also by day */
    g3d_fx_frame_lights(cam);     /* explosion flashes */
    g3d_wld_frame_lights(cam);    /* the covered rooms of a DIV2 .wld map */
    g3d_bsp_frame_lights(cam);    /* the lights of a Quake map */
    g3d_wld_frame_anim(SDL_GetTicks() / 1000.0);   /* and its animated textures */
    g3d_wld_frame_movers(SDL_GetTicks() / 1000.0); /* its doors and lifts */
    g3d_bsp_frame_movers(SDL_GetTicks() / 1000.0); /* the doors, platforms and buttons of a Quake map */
    g3d_wld_frame_objects(SDL_GetTicks() / 1000.0); /* and the smoke of its objects */
    static float env_k = 1.0f;
    if (g_auto_on < 0) { const char *e = getenv("G3D_AUTO_LIGHTS"); g_auto_on = e ? atof(e) > 0.0 : 1; if (e && atof(e) > 0.0) env_k = (float)atof(e); }   /* G3D_AUTO_LIGHTS=0 removes them; =2 doubles their strength (testing) */
    if (!g_auto_on || g_auto_k <= 0.001f) return;
    int ne = 0; int *ents = g3d_scene_impl_get_entities(&ne);
    for (int i = 0; i < ne && ents; i++) {
        G3DEntity *e = g3d_entity_impl_get(ents[i]);
        if (!e || !e->active || !e->mesh) continue;
        G3DMesh *m = (G3DMesh *)e->mesh;
        if (m->emissive[0] < AUTO_MIN_EMIS && m->emissive[1] < AUTO_MIN_EMIS && m->emissive[2] < AUTO_MIN_EMIS) continue;
        if (m->auto_n == 0 && !m->auto_l) { mesh_auto_lights(m); if (m->auto_n == 0) m->auto_n = -1; }   /* -1 = computed, no lights */
        if (m->auto_n <= 0) continue;
        Mat4 w = g3d_entity_impl_get_world_matrix(ents[i]);
        for (int j = 0; j < m->auto_n; j++) {
            const float *L = m->auto_l + j * 7;
            Vec3 pw = vec3_make(w.m[0]*L[0] + w.m[4]*L[1] + w.m[8]*L[2] + w.m[12],
                                w.m[1]*L[0] + w.m[5]*L[1] + w.m[9]*L[2] + w.m[13],
                                w.m[2]*L[0] + w.m[6]*L[1] + w.m[10]*L[2] + w.m[14]);
            float dx = pw.x - cam.x, dy = pw.y - cam.y, dz = pw.z - cam.z;
            if (dx*dx + dy*dy + dz*dz > AUTO_VIEW_DIST * AUTO_VIEW_DIST) continue;
            G3DFrameLight *f = fl_add(); if (!f) return;
            f->type = G3D_LIGHT_TYPE_POINT; f->lid = -1; f->pos = pw; f->dir = vec3_make(0, -1, 0);
            f->col[0] = L[3]; f->col[1] = L[4]; f->col[2] = L[5];
            f->intensity = L[6] * g_auto_k * env_k; f->range = AUTO_RANGE; f->cone = 0.0f;
        }
    }
}

int g3d_frame_lights_pick(const float mn[3], const float mx[3], const float *M, int *out, int maxn) {
    float a[3], b[3];
    if (M) {   /* world box of the transformed local box */
        for (int c = 0; c < 3; c++) { a[c] = b[c] = M[12 + c]; }
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) {
            float e = M[c * 4 + r] * mn[c], f = M[c * 4 + r] * mx[c];
            if (e < f) { a[r] += e; b[r] += f; } else { a[r] += f; b[r] += e; }
        }
    } else { for (int c = 0; c < 3; c++) { a[c] = mn[c]; b[c] = mx[c]; } }
    float sc[G3D_FRAME_PL]; int n = 0;
    if (maxn > G3D_FRAME_PL) maxn = G3D_FRAME_PL;
    for (int i = 0; i < g_fl_n; i++) {
        const G3DFrameLight *f = &g_fl[i];
        float p[3] = { f->pos.x, f->pos.y, f->pos.z }, d2 = 0.0f;
        for (int c = 0; c < 3; c++) { float v = p[c] < a[c] ? a[c] - p[c] : (p[c] > b[c] ? p[c] - b[c] : 0.0f); d2 += v * v; }
        if (d2 > f->range * f->range) continue;   /* does not reach the box */
        float dx = p[0] - g_fl_cam.x, dy = p[1] - g_fl_cam.y, dz = p[2] - g_fl_cam.z;
        float s = dx*dx + dy*dy + dz*dz + d2 * 4.0f;
        if (f->lid >= 0) s *= 0.5f;   /* the game's ones (headlights) a little ahead */
        if (n < maxn) { int j = n++; while (j > 0 && sc[j-1] > s) { sc[j] = sc[j-1]; out[j] = out[j-1]; j--; } sc[j] = s; out[j] = i; }
        else if (maxn > 0 && s < sc[maxn-1]) { int j = maxn - 1; while (j > 0 && sc[j-1] > s) { sc[j] = sc[j-1]; out[j] = out[j-1]; j--; } sc[j] = s; out[j] = i; }
    }
    return n;
}
