/*
 * libmod_3d_softocc.c - Software occlusion culling for entities
 *
 * The GL path answers "is this entity behind something?" with occlusion queries, one frame late; Vulkan has none, so
 * there every entity was drawn even behind a hill or a building. Here the frame's big opaque occluders are rasterized
 * on the CPU into a small depth buffer (SO_W x SO_H), with each triangle pushed back to its farthest vertex, and every
 * entity's box is tested against it: hidden only if every pixel its box can touch (plus one of margin) is nearer than
 * the box's nearest point. Rules that keep it conservative:
 *   - occluders are opaque, without cut-out textures, unanimated and not skinned (their CPU vertices are where they draw);
 *   - a triangle crossing the near plane is skipped (fewer occluders, never more);
 *   - the terrain is rasterized as a coarse grid whose every vertex takes the LOWEST height of its surroundings, so it
 *     is never above the real ground;
 *   - a box with a corner behind the near plane, or off the screen, is visible.
 */
#include "libmod_3d_softocc.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_material.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_math.h"
#include "libmod_3d_log.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

#define SO_W 256
#define SO_H 128
#define SO_T 8                       /* tile side for the max-depth summary */
#define SO_TW (SO_W / SO_T)
#define SO_TH (SO_H / SO_T)
#define SO_MAX_OCC 96                /* occluders per frame (the biggest on screen) */
#define SO_TRI_BUDGET 60000          /* triangles per frame */
#define SO_MESH_MAX_TRIS 6000        /* meshes above this are not occluders (unless they are a terrain grid) */
#define SO_TERR_N 97                 /* coarse terrain grid side (a finer terrain is reduced to this) */

static float so_depth[SO_W * SO_H];
static float so_tile[SO_TW * SO_TH];   /* farthest depth of each tile */
static int so_active, so_nocc, so_ntri, so_hidden;
static float *so_clip; static int so_clip_cap;   /* transformed vertices: x, y, z, w */

int g3d_softocc_active(void) { return so_active; }
void g3d_softocc_stats(int *o, int *t, int *h) { if (o) *o = so_nocc; if (t) *t = so_ntri; if (h) *h = so_hidden; }

/* ---- terrain: coarse conservative grid, cached per mesh ---- */
typedef struct { const G3DMesh *mesh; const void *verts; float *pos; uint32_t *idx; int n, nidx; unsigned int built; } TerrOcc;
static TerrOcc so_terr[4];
static unsigned int so_frame;
static TerrOcc *terrain_occluder(const G3DMesh *m) {
    TerrOcc *t = NULL;
    for (int i = 0; i < 4; i++) if (so_terr[i].mesh == m) { t = &so_terr[i]; break; }
    if (!t) {   /* the least recently built slot */
        t = &so_terr[0];
        for (int i = 1; i < 4; i++) if (so_terr[i].built < t->built) t = &so_terr[i];
        free(t->pos); free(t->idx); memset(t, 0, sizeof(*t));
    }
    /* sculpting changes the heights: rebuilt every second or so (it is cheap) */
    if (t->pos && t->mesh == m && t->verts == (const void *)m->vertices && so_frame - t->built < 60) return t;
    int side = m->terrain_side, n = side < SO_TERR_N ? side : SO_TERR_N;
    if (n < 2) return NULL;
    float *pos = (float *)realloc(t->pos, (size_t)n * n * 3 * sizeof(float));
    uint32_t *idx = (uint32_t *)realloc(t->idx, (size_t)(n - 1) * (n - 1) * 6 * sizeof(uint32_t));
    if (!pos || !idx) { free(pos ? pos : t->pos); free(idx ? idx : t->idx); memset(t, 0, sizeof(*t)); return NULL; }
    t->pos = pos; t->idx = idx;
    float step = (float)(side - 1) / (float)(n - 1);
    for (int j = 0; j < n; j++) for (int i = 0; i < n; i++) {
        /* fine vertices of the coarse cells around this vertex: the lowest of them */
        int x0 = (int)floorf((i - 1) * step), x1 = (int)ceilf((i + 1) * step), z0 = (int)floorf((j - 1) * step), z1 = (int)ceilf((j + 1) * step);
        if (step <= 1.0001f) { x0 = x1 = i; z0 = z1 = j; }          /* not reduced: the exact heights */
        if (x0 < 0) x0 = 0; if (z0 < 0) z0 = 0; if (x1 > side - 1) x1 = side - 1; if (z1 > side - 1) z1 = side - 1;
        float lo = 1e30f;
        for (int z = z0; z <= z1; z++) for (int x = x0; x <= x1; x++) { float y = m->vertices[z * side + x].position[1]; if (y < lo) lo = y; }
        int fx = (int)lrintf(i * step), fz = (int)lrintf(j * step);
        const float *p = m->vertices[fz * side + fx].position;
        float *o = &pos[(j * n + i) * 3]; o[0] = p[0]; o[1] = lo; o[2] = p[2];
    }
    int k = 0;
    for (int j = 0; j < n - 1; j++) for (int i = 0; i < n - 1; i++) {
        uint32_t a = (uint32_t)(j * n + i), b = a + 1, c = a + (uint32_t)n, d = c + 1;
        idx[k++] = a; idx[k++] = c; idx[k++] = b; idx[k++] = b; idx[k++] = c; idx[k++] = d;
    }
    t->mesh = m; t->verts = m->vertices; t->n = n * n; t->nidx = k; t->built = so_frame;
    return t;
}

/* ---- rasterization ---- */
static void raster_tri(const float *a, const float *b, const float *c) {
    /* a, b, c: screen x, y (pixels) and depth (0..1) */
    float z = a[2] > b[2] ? a[2] : b[2]; if (c[2] > z) z = c[2];       /* the farthest of the three: never nearer than the triangle */
    if (z >= 1.0f) return;
    float area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    if (fabsf(area) < 1e-6f) return;
    if (area < 0) { const float *t = b; b = c; c = t; }               /* both faces: the order decides only the sign */
    float fx0 = fminf(a[0], fminf(b[0], c[0])), fx1 = fmaxf(a[0], fmaxf(b[0], c[0]));
    float fy0 = fminf(a[1], fminf(b[1], c[1])), fy1 = fmaxf(a[1], fmaxf(b[1], c[1]));
    int x0 = (int)floorf(fx0), x1 = (int)ceilf(fx1), y0 = (int)floorf(fy0), y1 = (int)ceilf(fy1);
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > SO_W - 1) x1 = SO_W - 1; if (y1 > SO_H - 1) y1 = SO_H - 1;
    if (x0 > x1 || y0 > y1) return;
    /* edge functions at pixel centres, stepped incrementally */
    float e0x = b[1] - c[1], e0y = c[0] - b[0], e1x = c[1] - a[1], e1y = a[0] - c[0], e2x = a[1] - b[1], e2y = b[0] - a[0];
    float px = x0 + 0.5f, py = y0 + 0.5f;
    float w0r = (px - b[0]) * e0x + (py - b[1]) * e0y;
    float w1r = (px - c[0]) * e1x + (py - c[1]) * e1y;
    float w2r = (px - a[0]) * e2x + (py - a[1]) * e2y;
    for (int y = y0; y <= y1; y++) {
        float w0 = w0r, w1 = w1r, w2 = w2r;
        float *row = &so_depth[y * SO_W];
        for (int x = x0; x <= x1; x++) {
            if (w0 >= 0 && w1 >= 0 && w2 >= 0 && z < row[x]) row[x] = z;
            w0 += e0x; w1 += e1x; w2 += e2x;
        }
        w0r += e0y; w1r += e1y; w2r += e2y;
    }
}

/* positions (stride in floats) through mvp, then the indexed triangles */
static int raster_mesh(const Mat4 *mvp, const float *pos, int stride, int nv, const uint32_t *idx, int nidx) {
    if (nv > so_clip_cap) {
        float *c = (float *)realloc(so_clip, (size_t)nv * 4 * sizeof(float));
        if (!c) return 0;
        so_clip = c; so_clip_cap = nv;
    }
    const float *m = mvp->m;
    for (int i = 0; i < nv; i++) {
        const float *p = pos + (size_t)i * stride;
        float x = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12];
        float y = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13];
        float z = m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14];
        float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
        float *o = &so_clip[i * 4];
        if (w <= 1e-3f) { o[3] = -1.0f; continue; }                 /* behind the camera: its triangles are skipped */
        float iw = 1.0f / w;
        o[0] = (x * iw * 0.5f + 0.5f) * SO_W; o[1] = (y * iw * 0.5f + 0.5f) * SO_H; o[2] = z * iw * 0.5f + 0.5f; o[3] = w;
        if (o[2] < 0.0f) o[3] = -1.0f;                               /* in front of the near plane */
    }
    int n = 0;
    for (int t = 0; t + 2 < nidx; t += 3) {
        uint32_t ia = idx[t], ib = idx[t + 1], ic = idx[t + 2];
        if ((int)ia >= nv || (int)ib >= nv || (int)ic >= nv) continue;
        const float *a = &so_clip[ia * 4], *b = &so_clip[ib * 4], *c = &so_clip[ic * 4];
        if (a[3] < 0 || b[3] < 0 || c[3] < 0) continue;
        if ((a[0] < 0 && b[0] < 0 && c[0] < 0) || (a[0] > SO_W && b[0] > SO_W && c[0] > SO_W) ||
            (a[1] < 0 && b[1] < 0 && c[1] < 0) || (a[1] > SO_H && b[1] > SO_H && c[1] > SO_H)) continue;
        raster_tri(a, b, c); n++;
    }
    return n;
}

/* ---- who occludes ---- */
static int tex_solid(const G3DTexture *t) {
    if (!t) return 1;
    if (t->channels != 4) return 1;
    if (!t->data || !t->width || !t->height) return 0;               /* alpha we cannot see: not an occluder */
    size_t n = (size_t)t->width * t->height, step = n / 4096 + 1;
    for (size_t i = 0; i < n; i += step) if (t->data[i * 4 + 3] < 250) return 0;
    return 1;
}
static int mesh_static(const G3DMesh *m) {
    return m && m->vertices && m->indices && !m->skin_model && !m->vjoints && m->anim_node < 0 && m->blend_alpha <= 0.0f && !m->wld_dynamic;
}
static int entity_occluder(const G3DEntity *e, const G3DMesh *m) {
    if (!mesh_static(m) || e->opacity < 0.999f) return 0;
    if (!m->terrain_side && m->index_count / 3 > SO_MESH_MAX_TRIS) return 0;
    if (e->material_id >= 0) {
        G3DMaterial *mt = g3d_material_impl_get(e->material_id);
        if (mt && (mt->screen || !tex_solid((const G3DTexture *)mt->albedo_texture))) return 0;
    }
    return 1;
}

typedef struct { int id; float score; } Cand;
static int cand_cmp(const void *a, const void *b) {
    float d = ((const Cand *)b)->score - ((const Cand *)a)->score;
    return d > 0 ? 1 : d < 0 ? -1 : 0;
}

/* world box of an entity's mesh */
static void world_box(const G3DMesh *m, const Mat4 *w, float pad, float mn[3], float mx[3]) {
    float c[3], h[3];
    for (int a = 0; a < 3; a++) { c[a] = 0.5f * (m->aabb_min[a] + m->aabb_max[a]); h[a] = 0.5f * (m->aabb_max[a] - m->aabb_min[a]) * pad; }
    for (int a = 0; a < 3; a++) {
        float cc = w->m[12 + a], hh = 0.0f;
        for (int k = 0; k < 3; k++) { cc += w->m[k * 4 + a] * c[k]; hh += fabsf(w->m[k * 4 + a]) * h[k]; }
        mn[a] = cc - hh; mx[a] = cc + hh;
    }
}

/* 1 = the box may be seen */
static int box_visible(const Mat4 *vp, const float mn[3], const float mx[3]) {
    float sx0 = 1e30f, sy0 = 1e30f, sx1 = -1e30f, sy1 = -1e30f, zmin = 1e30f;
    const float *m = vp->m;
    for (int k = 0; k < 8; k++) {
        float p[3] = { (k & 1) ? mx[0] : mn[0], (k & 2) ? mx[1] : mn[1], (k & 4) ? mx[2] : mn[2] };
        float x = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12];
        float y = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13];
        float z = m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14];
        float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
        if (w <= 1e-3f) return 1;
        float iw = 1.0f / w, sx = (x * iw * 0.5f + 0.5f) * SO_W, sy = (y * iw * 0.5f + 0.5f) * SO_H, sz = z * iw * 0.5f + 0.5f;
        if (sz < 0.0f) return 1;
        if (sx < sx0) sx0 = sx; if (sx > sx1) sx1 = sx; if (sy < sy0) sy0 = sy; if (sy > sy1) sy1 = sy; if (sz < zmin) zmin = sz;
    }
    if (sx0 < 0 || sy0 < 0 || sx1 > SO_W || sy1 > SO_H) return 1;   /* partly off the screen: not judged */
    int x0 = (int)floorf(sx0) - 1, x1 = (int)floorf(sx1) + 1, y0 = (int)floorf(sy0) - 1, y1 = (int)floorf(sy1) + 1;   /* one pixel of margin */
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > SO_W - 1) x1 = SO_W - 1; if (y1 > SO_H - 1) y1 = SO_H - 1;
    for (int ty = y0 / SO_T; ty <= y1 / SO_T; ty++) for (int tx = x0 / SO_T; tx <= x1 / SO_T; tx++) {
        if (so_tile[ty * SO_TW + tx] < zmin) continue;                 /* the whole tile is nearer */
        int ax = tx * SO_T > x0 ? tx * SO_T : x0, bx = tx * SO_T + SO_T - 1 < x1 ? tx * SO_T + SO_T - 1 : x1;
        int ay = ty * SO_T > y0 ? ty * SO_T : y0, by = ty * SO_T + SO_T - 1 < y1 ? ty * SO_T + SO_T - 1 : y1;
        for (int y = ay; y <= by; y++) for (int x = ax; x <= bx; x++) if (so_depth[y * SO_W + x] >= zmin) return 1;
    }
    return 0;
}

int g3d_softocc_frame(G3DCamera *camera, int *entities, int entity_count) {
    so_active = 0; so_nocc = so_ntri = so_hidden = 0;
    so_frame++;
    if (!camera || !entities || entity_count <= 0) return 0;
    Mat4 vp = mat4_multiply(g3d_camera_get_projection(camera), g3d_camera_get_view(camera));
    Vec3 cp = camera->position;
    float th = tanf(0.5f * (camera->fov > 1.0f ? camera->fov : 60.0f) * 3.14159265f / 180.0f);

    /* candidates: big on screen (sphere radius over distance), biggest first */
    static Cand *cand; static int ccap;
    if (entity_count > ccap) { Cand *c = (Cand *)realloc(cand, (size_t)entity_count * sizeof(Cand)); if (!c) return 0; cand = c; ccap = entity_count; }
    int nc = 0;
    for (int i = 0; i < entity_count; i++) {
        G3DEntity *e = g3d_entity_impl_get(entities[i]);
        if (!e) continue;
        e->occ_visible = 1;
        if (!e->active || !e->mesh) continue;
        G3DMesh *m = (G3DMesh *)e->mesh;
        if (!entity_occluder(e, m)) continue;
        Mat4 w = g3d_entity_impl_get_world_matrix(entities[i]);
        float mn[3], mx[3]; world_box(m, &w, 1.0f, mn, mx);
        float r = 0.5f * sqrtf((mx[0] - mn[0]) * (mx[0] - mn[0]) + (mx[1] - mn[1]) * (mx[1] - mn[1]) + (mx[2] - mn[2]) * (mx[2] - mn[2]));
        float dx = 0.5f * (mn[0] + mx[0]) - cp.x, dy = 0.5f * (mn[1] + mx[1]) - cp.y, dz = 0.5f * (mn[2] + mx[2]) - cp.z;
        float d = sqrtf(dx * dx + dy * dy + dz * dz);
        float s = m->terrain_side ? 1e9f : (d > r ? r / (d * th) : 10.0f);   /* fraction of the half screen height; the terrain always first */
        if (s < 0.12f) continue;
        cand[nc].id = entities[i]; cand[nc].score = s; nc++;
    }
    if (!nc) return 0;
    qsort(cand, (size_t)nc, sizeof(Cand), cand_cmp);
    if (nc > SO_MAX_OCC) nc = SO_MAX_OCC;

    for (int i = 0; i < SO_W * SO_H; i++) so_depth[i] = 1.0f;
    for (int i = 0; i < nc && so_ntri < SO_TRI_BUDGET; i++) {
        G3DEntity *e = g3d_entity_impl_get(cand[i].id);
        G3DMesh *m = (G3DMesh *)e->mesh;
        Mat4 w = g3d_entity_impl_get_world_matrix(cand[i].id);
        Mat4 mvp = mat4_multiply(vp, w);
        int n;
        if (m->terrain_side > 1 && m->vertex_count == (uint32_t)(m->terrain_side * m->terrain_side)) {
            TerrOcc *t = terrain_occluder(m);
            if (!t) continue;
            n = raster_mesh(&mvp, t->pos, 3, t->n, t->idx, t->nidx);
        } else {
            if (m->terrain_side || so_ntri + (int)(m->index_count / 3) > SO_TRI_BUDGET) continue;
            n = raster_mesh(&mvp, m->vertices[0].position, (int)(sizeof(G3DVertex) / sizeof(float)), (int)m->vertex_count, m->indices, (int)m->index_count);
        }
        so_ntri += n; so_nocc++;
    }
    if (!so_ntri) return 0;
    {   const char *dump = getenv("G3D_SOFTOCC_DUMP");   /* debug: the depth buffer as a PGM image (top row first) */
        FILE *f = dump ? fopen(dump, "wb") : NULL;
        if (f) { fprintf(f, "P5\n%d %d\n255\n", SO_W, SO_H);
                 for (int y = SO_H - 1; y >= 0; y--) for (int x = 0; x < SO_W; x++) { float d = so_depth[y * SO_W + x]; fputc(d >= 1.0f ? 255 : (int)(powf(d, 64.0f) * 254.0f), f); }
                 fclose(f); } }
    for (int ty = 0; ty < SO_TH; ty++) for (int tx = 0; tx < SO_TW; tx++) {
        float z = 0.0f;
        for (int y = 0; y < SO_T; y++) for (int x = 0; x < SO_T; x++) { float d = so_depth[(ty * SO_T + y) * SO_W + tx * SO_T + x]; if (d > z) z = d; }
        so_tile[ty * SO_TW + tx] = z;
    }

    /* the test: every entity that could be drawn */
    for (int i = 0; i < entity_count; i++) {
        G3DEntity *e = g3d_entity_impl_get(entities[i]);
        if (!e || !e->active || !e->mesh) continue;
        G3DMesh *m = (G3DMesh *)e->mesh;
        if (m->anim_node >= 0) continue;                               /* its box is in the node's space */
        Mat4 w = g3d_entity_impl_get_world_matrix(entities[i]);
        float mn[3], mx[3]; world_box(m, &w, m->skin_model || m->vjoints ? 1.8f : 1.02f, mn, mx);   /* animated: room for the pose */
        if (!box_visible(&vp, mn, mx)) { e->occ_visible = 0; so_hidden++; }
    }
    so_active = 1;
    return 1;
}
