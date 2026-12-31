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
#include "libmod_3d_jobs.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#include <time.h>
static double so_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec * 1e-6; }

#define SO_W 256
#define SO_H 128
#define SO_T 8                       /* tile side for the max-depth summary */
#define SO_TW (SO_W / SO_T)
#define SO_TH (SO_H / SO_T)
#define SO_MAX_OCC 96                /* occluders per frame (the biggest on screen) */
#define SO_TRI_BUDGET 90000          /* triangles per frame (counted before discarding those off screen) */
#define SO_MESH_MAX_TRIS 6000        /* meshes above this are not occluders (unless they are a terrain grid) */
#define SO_TERR_N 97                 /* coarse terrain grid side (a finer terrain is reduced to this) */

static float so_depth[SO_W * SO_H];
static float so_tile[SO_TW * SO_TH];   /* farthest depth of each tile */
static int so_active, so_nocc, so_ntri, so_hidden;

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
/* A triangle ready to rasterize: screen corners (pixels, counter-clockwise after the fix), its farthest depth and its
   pixel box. Prepared in parallel; then each bin of the buffer is rasterized by its own job. */
typedef struct { float ax, ay, bx, by, cx, cy, z; int16_t x0, x1, y0, y1; } SoTri;
static void raster_tri_rect(const SoTri *t, int rx0, int rx1, int ry0, int ry1) {
    int y0 = t->y0 > ry0 ? t->y0 : ry0, y1 = t->y1 < ry1 ? t->y1 : ry1;
    int cx0 = t->x0 > rx0 ? t->x0 : rx0, cx1 = t->x1 < rx1 ? t->x1 : rx1;
    if (y0 > y1 || cx0 > cx1) return;
    float z = t->z;
    /* the three edge functions w(x) = w + ex * (x - x0) at the row's pixel centres; in each row the pixels inside are a
       span [xl, xr] solved from the three of them (before, every pixel of the box was tested: half of them for nothing) */
    float ex[3] = { t->by - t->cy, t->cy - t->ay, t->ay - t->by }, ey[3] = { t->cx - t->bx, t->ax - t->cx, t->bx - t->ax };
    float px = t->x0 + 0.5f, py = y0 + 0.5f;
    float wr[3] = { (px - t->bx) * ex[0] + (py - t->by) * ey[0], (px - t->cx) * ex[1] + (py - t->cy) * ey[1], (px - t->ax) * ex[2] + (py - t->ay) * ey[2] };
    for (int y = y0; y <= y1; y++) {
        float lo = 0.0f, hi = (float)(t->x1 - t->x0);   /* offsets from x0 */
        for (int k = 0; k < 3; k++) {
            float w = wr[k], e = ex[k];
            if (e > 0.0f) { float o = -w / e; if (o > lo) lo = o; }
            else if (e < 0.0f) { float o = w / -e; if (o < hi) hi = o; }
            else if (w < 0.0f) { lo = 1.0f; hi = 0.0f; }
        }
        if (lo <= hi) {
            int xl = t->x0 + (int)ceilf(lo - 1e-4f), xr = t->x0 + (int)floorf(hi + 1e-4f);
            if (xl < cx0) xl = cx0; if (xr > cx1) xr = cx1;
            float *row = &so_depth[y * SO_W];
            for (int x = xl; x <= xr; x++) if (z < row[x]) row[x] = z;
        }
        wr[0] += ey[0]; wr[1] += ey[1]; wr[2] += ey[2];
    }
}
/* positions (stride in floats) through mvp into clip (scratch of nv * 4), then the indexed triangles into out
   (room for nidx / 3); returns how many */
static void xform_verts(const Mat4 *mvp, const float *pos, int stride, int v0, int v1, float *clip) {
    const float *m = mvp->m;
    for (int i = v0; i < v1; i++) {
        const float *p = pos + (size_t)i * stride;
        float x = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12];
        float y = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13];
        float z = m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14];
        float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
        float *o = &clip[i * 4];
        if (w <= 1e-3f) { o[3] = -1.0f; continue; }                 /* behind the camera: its triangles are skipped */
        float iw = 1.0f / w;
        o[0] = (x * iw * 0.5f + 0.5f) * SO_W; o[1] = (y * iw * 0.5f + 0.5f) * SO_H; o[2] = z * iw * 0.5f + 0.5f; o[3] = w;
        if (o[2] < 0.0f) o[3] = -1.0f;                               /* in front of the near plane */
    }
}
/* indices t0..t1 (multiples of 3) of a mesh whose vertices are in clip: the triangles to rasterize, packed in out */
static int setup_tris(const float *clip, int nv, const uint32_t *idx, int t0, int t1, SoTri *out) {
    int n = 0;
    for (int t = t0; t + 2 < t1; t += 3) {
        uint32_t ia = idx[t], ib = idx[t + 1], ic = idx[t + 2];
        if ((int)ia >= nv || (int)ib >= nv || (int)ic >= nv) continue;
        const float *a = &clip[ia * 4], *b = &clip[ib * 4], *c = &clip[ic * 4];
        if (a[3] < 0 || b[3] < 0 || c[3] < 0) continue;
        if ((a[0] < 0 && b[0] < 0 && c[0] < 0) || (a[0] > SO_W && b[0] > SO_W && c[0] > SO_W) ||
            (a[1] < 0 && b[1] < 0 && c[1] < 0) || (a[1] > SO_H && b[1] > SO_H && c[1] > SO_H)) continue;
        float z = a[2] > b[2] ? a[2] : b[2]; if (c[2] > z) z = c[2];   /* the farthest of the three: never nearer than the triangle */
        if (z >= 1.0f) continue;
        float area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        if (fabsf(area) < 1e-6f) continue;
        if (area < 0) { const float *tt = b; b = c; c = tt; }         /* both faces: the order decides only the sign */
        float fx0 = fminf(a[0], fminf(b[0], c[0])), fx1 = fmaxf(a[0], fmaxf(b[0], c[0]));
        float fy0 = fminf(a[1], fminf(b[1], c[1])), fy1 = fmaxf(a[1], fmaxf(b[1], c[1]));
        int x0 = (int)floorf(fx0), x1 = (int)ceilf(fx1), y0 = (int)floorf(fy0), y1 = (int)ceilf(fy1);
        if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > SO_W - 1) x1 = SO_W - 1; if (y1 > SO_H - 1) y1 = SO_H - 1;
        if (x0 > x1 || y0 > y1) continue;
        SoTri *o = &out[n++];
        o->ax = a[0]; o->ay = a[1]; o->bx = b[0]; o->by = b[1]; o->cx = c[0]; o->cy = c[1]; o->z = z;
        o->x0 = (int16_t)x0; o->x1 = (int16_t)x1; o->y0 = (int16_t)y0; o->y1 = (int16_t)y1;
    }
    return n;
}

/* ---- who occludes ---- */
static int tex_solid_scan(const G3DTexture *t) {
    if (!t->data || !t->width || !t->height) return 0;               /* alpha we cannot see: not an occluder */
    size_t n = (size_t)t->width * t->height, step = n / 4096 + 1;
    for (size_t i = 0; i < n; i += step) if (t->data[i * 4 + 3] < 250) return 0;
    return 1;
}
/* the answer per texture is remembered (it was read again for every entity, every frame: a millisecond in a city);
   the key includes its pixels and size, so a texture that is reloaded or replaced is looked at again */
#define SO_TS_N 1024
static struct { const G3DTexture *t; const void *data; int w, h, solid; } so_ts[SO_TS_N];
static int tex_solid(const G3DTexture *t) {
    if (!t) return 1;
    if (t->channels != 4) return 1;
    unsigned h = (unsigned)(((uintptr_t)t >> 4) * 2654435761u) & (SO_TS_N - 1);
    for (int k = 0; k < 8; k++) {
        unsigned i = (h + (unsigned)k) & (SO_TS_N - 1);
        if (so_ts[i].t == t && so_ts[i].data == (const void *)t->data && so_ts[i].w == (int)t->width && so_ts[i].h == (int)t->height) return so_ts[i].solid;
        if (!so_ts[i].t || k == 7) {
            so_ts[i].t = t; so_ts[i].data = t->data; so_ts[i].w = (int)t->width; so_ts[i].h = (int)t->height; so_ts[i].solid = tex_solid_scan(t);
            return so_ts[i].solid;
        }
    }
    return tex_solid_scan(t);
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

/* ---- parallel rasterization ----
   Each occluder is cut into pieces (a few thousand vertices or triangles each) so the big ones (the terrain) are
   shared out too. Pieces of vertices are transformed first; then pieces of triangles are set up into one shared
   array and counted per bin (a small rectangle of the buffer). The triangles are then listed per bin (each piece
   fills its own part of the lists, in parallel) and each bin job rasterizes only its list, clipped to the bin. */
#define SO_BAND 4                     /* rows per bin (fine: the horizon rows hold most of the work) */
#define SO_BCOL 32                    /* and columns: the horizon is shared out along its width too */
#define SO_NBX (SO_W / SO_BCOL)
#define SO_NB (SO_H / SO_BAND * SO_NBX)
#define SO_PIECE_V 4096               /* vertices per piece */
#define SO_PIECE_T 3072               /* triangles per piece */
typedef struct { Mat4 mvp; const float *pos; int stride, nv; const uint32_t *idx; int nidx; float *clip; int clip_cap; } SoJob;
typedef struct { int job, b, e; uint32_t base; int ntri; int bc[SO_NB]; } SoPiece;   /* b..e: vertices, or indices */
static SoJob so_jobs[SO_MAX_OCC];
static SoPiece *so_vp, *so_tp; static int so_vp_cap, so_tp_cap;
static SoTri *so_tris; static uint32_t so_tris_cap;      /* all the frame's triangles */
static uint32_t *so_bins; static uint32_t so_bins_cap;   /* triangle indices, bin after bin */
static uint32_t so_bstart[SO_NB + 1];                    /* where each bin's list starts */
static uint32_t *so_pstart; static int so_pstart_cap;    /* where each piece writes in each bin */
static int so_job_room(SoJob *j) {   /* the job's own scratch (kept between frames) */
    if (j->nv > j->clip_cap) { float *c = (float *)realloc(j->clip, (size_t)j->nv * 4 * sizeof(float)); if (!c) return 0; j->clip = c; j->clip_cap = j->nv; }
    return 1;
}
static int so_grow(SoPiece **a, int *cap, int n) {
    if (n <= *cap) return 1;
    int c = n + 64; SoPiece *p = (SoPiece *)realloc(*a, (size_t)c * sizeof(SoPiece)); if (!p) return 0;
    *a = p; *cap = c; return 1;
}
static void so_xform_job(void *ud, int b, int e) {
    (void)ud;
    for (int i = b; i < e; i++) { const SoPiece *p = &so_vp[i]; const SoJob *j = &so_jobs[p->job]; xform_verts(&j->mvp, j->pos, j->stride, p->b, p->e, j->clip); }
}
static void so_setup_job(void *ud, int b, int e) {
    (void)ud;
    for (int i = b; i < e; i++) {
        SoPiece *p = &so_tp[i]; const SoJob *j = &so_jobs[p->job];
        SoTri *tri = so_tris + p->base;
        p->ntri = setup_tris(j->clip, j->nv, j->idx, p->b, p->e, tri);
        memset(p->bc, 0, sizeof(p->bc));
        for (int t = 0; t < p->ntri; t++)
            for (int by = tri[t].y0 / SO_BAND; by <= tri[t].y1 / SO_BAND; by++)
                for (int bx = tri[t].x0 / SO_BCOL; bx <= tri[t].x1 / SO_BCOL; bx++) p->bc[by * SO_NBX + bx]++;
    }
}
static void so_fill_job(void *ud, int b, int e) {
    (void)ud;
    for (int i = b; i < e; i++) {
        const SoPiece *p = &so_tp[i];
        uint32_t cur[SO_NB]; memcpy(cur, so_pstart + (size_t)i * SO_NB, sizeof(cur));
        const SoTri *tri = so_tris + p->base;
        for (int t = 0; t < p->ntri; t++)
            for (int by = tri[t].y0 / SO_BAND; by <= tri[t].y1 / SO_BAND; by++)
                for (int bx = tri[t].x0 / SO_BCOL; bx <= tri[t].x1 / SO_BCOL; bx++) so_bins[cur[by * SO_NBX + bx]++] = p->base + (uint32_t)t;
    }
}
static void so_bin_job(void *ud, int b, int e) {
    (void)ud;
    for (int bin = b; bin < e; bin++) {
        int ry0 = bin / SO_NBX * SO_BAND, rx0 = bin % SO_NBX * SO_BCOL;
        for (uint32_t i = so_bstart[bin]; i < so_bstart[bin + 1]; i++) raster_tri_rect(&so_tris[so_bins[i]], rx0, rx0 + SO_BCOL - 1, ry0, ry0 + SO_BAND - 1);
    }
}
/* the test, in parallel: every entity that could be drawn */
typedef struct { const Mat4 *vp; const int *ents; int hidden; } SoTest;
static void so_test_job(void *ud, int b, int e) {
    SoTest *st = (SoTest *)ud;
    int h = 0;
    for (int i = b; i < e; i++) {
        G3DEntity *en = g3d_entity_impl_get(st->ents[i]);
        if (!en || !en->active || !en->mesh) continue;
        G3DMesh *m = (G3DMesh *)en->mesh;
        if (m->anim_node >= 0) continue;                               /* its box is in the node's space */
        Mat4 w = g3d_entity_impl_get_world_matrix(st->ents[i]);
        float mn[3], mx[3]; world_box(m, &w, m->skin_model || m->vjoints ? 1.8f : 1.02f, mn, mx);   /* animated: room for the pose */
        if (!box_visible(st->vp, mn, mx)) { en->occ_visible = 0; h++; }
    }
    if (h) __atomic_fetch_add(&st->hidden, h, __ATOMIC_RELAXED);
}

int g3d_softocc_frame(G3DCamera *camera, int *entities, int entity_count) {
    so_active = 0; so_nocc = so_ntri = so_hidden = 0;
    so_frame++;
    double t0 = so_now(), t1 = 0, t2 = 0, t3 = 0, tp = 0;
    static int log_on = -1; if (log_on < 0) log_on = getenv("G3D_SOFTOCC_LOG") != NULL;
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

    t1 = so_now();
    for (int i = 0; i < SO_W * SO_H; i++) so_depth[i] = 1.0f;
    /* 1. what each occluder rasterizes and its pieces (serial: the terrain cache and the matrices) */
    int nj = 0, nvp = 0, ntp = 0; uint32_t budget = 0;
    for (int i = 0; i < nc; i++) {
        G3DEntity *e = g3d_entity_impl_get(cand[i].id);
        G3DMesh *m = (G3DMesh *)e->mesh;
        Mat4 w = g3d_entity_impl_get_world_matrix(cand[i].id);
        SoJob *j = &so_jobs[nj];
        j->mvp = mat4_multiply(vp, w);
        if (m->terrain_side > 1 && m->vertex_count == (uint32_t)(m->terrain_side * m->terrain_side)) {
            TerrOcc *t = terrain_occluder(m);
            if (!t) continue;
            j->pos = t->pos; j->stride = 3; j->nv = t->n; j->idx = t->idx; j->nidx = t->nidx;
        } else {
            if (m->terrain_side || budget + m->index_count / 3 > SO_TRI_BUDGET) continue;
            j->pos = m->vertices[0].position; j->stride = (int)(sizeof(G3DVertex) / sizeof(float)); j->nv = (int)m->vertex_count; j->idx = m->indices; j->nidx = (int)m->index_count;
        }
        if (!so_job_room(j)) continue;
        int nvj = (j->nv + SO_PIECE_V - 1) / SO_PIECE_V, ntj = (j->nidx / 3 + SO_PIECE_T - 1) / SO_PIECE_T;
        if (!so_grow(&so_vp, &so_vp_cap, nvp + nvj) || !so_grow(&so_tp, &so_tp_cap, ntp + ntj)) break;
        for (int v = 0; v < j->nv; v += SO_PIECE_V) { SoPiece *p = &so_vp[nvp++]; p->job = nj; p->b = v; p->e = v + SO_PIECE_V < j->nv ? v + SO_PIECE_V : j->nv; }
        for (int t = 0; t < j->nidx / 3; t += SO_PIECE_T) {
            SoPiece *p = &so_tp[ntp++]; p->job = nj; p->b = t * 3; p->e = (t + SO_PIECE_T < j->nidx / 3 ? t + SO_PIECE_T : j->nidx / 3) * 3;
            p->base = budget + (uint32_t)t;
        }
        budget += (uint32_t)(j->nidx / 3);
        nj++;
        if (budget >= SO_TRI_BUDGET) break;
    }
    if (budget > so_tris_cap) { SoTri *t = (SoTri *)realloc(so_tris, (size_t)budget * sizeof(SoTri)); if (!t) return 0; so_tris = t; so_tris_cap = budget; }
    if (ntp > so_pstart_cap) { uint32_t *ps = (uint32_t *)realloc(so_pstart, (size_t)ntp * SO_NB * sizeof(uint32_t)); if (!ps) return 0; so_pstart = ps; so_pstart_cap = ntp; }
    /* 2. transform the vertices, then set up the triangles, piece by piece */
    double ta = so_now();
    g3d_jobs_parallel_for(nvp, 1, so_xform_job, NULL);
    double tb = so_now();
    g3d_jobs_parallel_for(ntp, 1, so_setup_job, NULL);
    tp = so_now();
    for (int i = 0; i < ntp; i++) so_ntri += so_tp[i].ntri;
    so_nocc = nj;
    /* 3. lists per bin: where each piece writes, then each one fills its part */
    uint32_t tot = 0;
    for (int k = 0; k < SO_NB; k++) { so_bstart[k] = tot; for (int i = 0; i < ntp; i++) { so_pstart[(size_t)i * SO_NB + k] = tot; tot += (uint32_t)so_tp[i].bc[k]; } }
    so_bstart[SO_NB] = tot;
    if (tot > so_bins_cap) { uint32_t *bn = (uint32_t *)realloc(so_bins, (size_t)tot * sizeof(uint32_t)); if (!bn) return 0; so_bins = bn; so_bins_cap = tot; }
    g3d_jobs_parallel_for(ntp, 1, so_fill_job, NULL);
    double tf = so_now();
    /* 4. rasterize: each job a bin (a few rows by a few columns), only its triangles */
    if (so_ntri) g3d_jobs_parallel_for(SO_NB, 1, so_bin_job, NULL);
    t2 = so_now();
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
    {   SoTest st = { &vp, entities, 0 };
        g3d_jobs_parallel_for(entity_count, 128, so_test_job, &st);
        so_hidden = st.hidden; }
    t3 = so_now();
    if (log_on && so_frame % 60 == 0)
        fprintf(stderr, "SOFTOCC ents=%d cand=%d occ=%d tris=%d hidden=%d | ms: select %.2f prep %.2f raster %.2f test %.2f [list %.2f xform %.2f tris %.2f | lists %.2f bins %.2f] pieces %d+%d | workers %d\n", entity_count, nc, so_nocc, so_ntri, so_hidden, t1 - t0, tp - t1, t2 - tp, t3 - t2, ta - t1, tb - ta, tp - tb, tf - tp, t2 - tf, nvp, ntp, g3d_jobs_workers());
    so_active = 1;
    return 1;
}
