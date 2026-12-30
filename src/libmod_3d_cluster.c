/* libmod_3d_cluster.c - clustered lights (see libmod_3d_cluster.h) */
#include "libmod_3d_cluster.h"
#include "libmod_3d_light.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_rhi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define CX G3D_CL_X
#define CY G3D_CL_Y
#define CZ G3D_CL_Z
#define NCL (CX * CY * CZ)
#define TEXW 1024
#define MAX_LIGHTS 4096          /* at most this many lights of the frame in the grid */
#define MAX_ENTRIES (1 << 20)    /* at most this many light-cell entries (4 per texel) */

static struct {
    int on;                      /* -1 = environment not read yet */
    rhi_texture *grid, *lights;
    uint32_t grid_h, lights_h;
    float *gbuf, *lbuf;
    size_t gcap, lcap;
    int *cnt, *off, *rng;
    uint32_t *pairs; int pcap;   /* (cell << 12) | light of each entry */        /* per cell: how many and where they start; per light: x0 x1 y0 y1 z0 z1 */
    int rcap;
    Mat4 view, proj, vp;
    float z[4];
    int valid, n;
    int lid_slot[G3D_LIGHT_CAP]; /* game light -> index in the grid */
} C = { -1 };

int g3d_cluster_enabled(void) {
    if (C.on < 0) { const char *e = getenv("G3D_CLUSTERS"); C.on = e ? atoi(e) != 0 : 1; }
    return C.on;
}
int g3d_cluster_count(void) { return C.valid ? C.n : 0; }

static int ensure_tex(rhi_texture **t, uint32_t *have_h, uint32_t need_h) {
    if (*t && *have_h >= need_h) return 1;
    uint32_t h = 1; while (h < need_h) h <<= 1;
    if (*t) rhi_texture_destroy(*t);
    rhi_texture_desc d; memset(&d, 0, sizeof(d));
    d.format = RHI_FMT_RGBA32F; d.width = TEXW; d.height = h; d.mip_levels = 1;
    d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_NEAREST; d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP;
    *t = rhi_texture_create(&d);
    *have_h = *t ? h : 0;
    return *t != NULL;
}
static int grow(float **b, size_t *cap, size_t need) {
    if (*cap >= need) return 1;
    size_t n = *cap ? *cap : 4096; while (n < need) n *= 2;
    float *p = (float *)realloc(*b, n * sizeof(float)); if (!p) return 0;
    *b = p; *cap = n; return 1;
}

static void xform(const Mat4 *m, const float p[3], float o[4]) {
    for (int r = 0; r < 4; r++) o[r] = m->m[r] * p[0] + m->m[4 + r] * p[1] + m->m[8 + r] * p[2] + m->m[12 + r];
}
static float g_box[NCL][6];   /* box of each cell in view space (min xyz, max xyz) */
static void cell_boxes(const Mat4 *P) {
    Mat4 ip = mat4_inverse(*P);
    static float A[(CX + 1) * (CY + 1)][3], B[(CX + 1) * (CY + 1)][3];   /* each tile corner on the near and the far plane */
    for (int j = 0; j <= CY; j++) for (int i = 0; i <= CX; i++) {
        float x = -1.0f + 2.0f * i / CX, y = -1.0f + 2.0f * j / CY;
        for (int e = 0; e < 2; e++) {
            float z = e ? 1.0f : -1.0f, o[4];
            for (int r = 0; r < 4; r++) o[r] = ip.m[r] * x + ip.m[4 + r] * y + ip.m[8 + r] * z + ip.m[12 + r];
            float *d = e ? B[j * (CX + 1) + i] : A[j * (CX + 1) + i];
            d[0] = o[0] / o[3]; d[1] = o[1] / o[3]; d[2] = o[2] / o[3];
        }
    }
    float zs[CZ + 1];
    for (int k = 0; k <= CZ; k++) zs[k] = C.z[3] > 0.5f ? C.z[0] * expf((float)k / C.z[1]) : C.z[0] + (float)k / C.z[2];
    zs[0] = C.z[3] > 0.5f ? 0.0f : zs[0] - 1e4f;     /* what is before the first slice and after the last falls into them */
    zs[CZ] = zs[CZ] * 4.0f + 1e4f;
    for (int zz = 0; zz < CZ; zz++) for (int yy = 0; yy < CY; yy++) for (int xx = 0; xx < CX; xx++) {
        float *bx = g_box[(zz * CY + yy) * CX + xx];
        bx[0] = bx[1] = bx[2] = 1e30f; bx[3] = bx[4] = bx[5] = -1e30f;
        for (int q = 0; q < 4; q++) {
            int ci = (yy + (q >> 1)) * (CX + 1) + xx + (q & 1);
            const float *a = A[ci], *b = B[ci];
            float za = -a[2], zb = -b[2];
            for (int e = 0; e < 2; e++) {
                float z = zs[zz + e], t = (zb - za) != 0.0f ? (z - za) / (zb - za) : 0.0f;
                float pt[3] = { a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, -z };
                for (int c = 0; c < 3; c++) { if (pt[c] < bx[c]) bx[c] = pt[c]; if (pt[c] > bx[3 + c]) bx[3 + c] = pt[c]; }
            }
        }
    }
}
static int cell_hit(int k, const float c[3], float r) {
    const float *b = g_box[k]; float d2 = 0.0f;
    for (int i = 0; i < 3; i++) { float v = c[i] < b[i] ? b[i] - c[i] : (c[i] > b[3 + i] ? c[i] - b[3 + i] : 0.0f); d2 += v * v; }
    return d2 <= r * r;
}

static int slice_of(float z) {
    float s = C.z[3] > 0.5f ? logf((z > C.z[0] ? z : C.z[0]) / C.z[0]) * C.z[1] : (z - C.z[0]) * C.z[2];
    int i = (int)floorf(s);
    return i < 0 ? 0 : (i >= CZ ? CZ - 1 : i);
}

void g3d_cluster_build(const Mat4 *view, const Mat4 *proj) {
    C.valid = 0;
    if (!g3d_cluster_enabled() || !rhi_backend_ready()) return;
    const Mat4 *P = proj;
    int persp = P->m[11] != 0.0f;
    float n, f;
    if (persp) { n = P->m[14] / (P->m[10] - 1.0f); f = P->m[14] / (P->m[10] + 1.0f); }
    else       { n = (P->m[14] + 1.0f) / P->m[10]; f = (P->m[14] - 1.0f) / P->m[10]; }
    if (!(n > 0.0f) || !(f > n)) { if (persp) return; if (!(f > n)) return; }
    float rn = n;   /* the real near plane (discard and clip); n is kept for the slices */
    if (persp) {   /* the slices, where the distribution is needed: what is closer than 0.5 m falls into the first and beyond 400 m into the last */
        if (n < 0.5f) n = 0.5f;
        if (f > 400.0f) f = 400.0f;
        if (f < n * 4.0f) f = n * 4.0f;
    }
    C.z[0] = n; C.z[1] = persp ? (float)CZ / logf(f / n) : 0.0f; C.z[2] = (float)CZ / (f - n); C.z[3] = persp ? 1.0f : 0.0f;
    C.view = *view; C.proj = *proj; C.vp = mat4_multiply(*proj, *view);
    {   Mat4 pb = *proj; pb.m[8] = 0.0f; pb.m[9] = 0.0f;   /* without the TAA offset (symmetric cameras) */
        if (persp && (fabsf(proj->m[8]) > 0.01f || fabsf(proj->m[9]) > 0.01f)) pb = *proj;   /* truly asymmetric: as is */
        static Mat4 last; static int have = 0;
        if (!have || memcmp(&last, &pb, sizeof(Mat4)) != 0) { cell_boxes(&pb); last = pb; have = 1; }
    }

    int nl = 0;
    while (g3d_frame_light(nl)) nl++;
    if (nl > MAX_LIGHTS) nl = MAX_LIGHTS;
    if (!C.cnt) { C.cnt = (int *)calloc(NCL, sizeof(int)); C.off = (int *)calloc(NCL, sizeof(int)); }
    if (C.rcap < nl) { int nc = nl < 256 ? 256 : nl; int *r = (int *)realloc(C.rng, (size_t)nc * 6 * sizeof(int)); if (!r) return; C.rng = r; C.rcap = nc; }
    if (!C.cnt || !C.off) return;
    for (int i = 0; i < G3D_LIGHT_CAP; i++) C.lid_slot[i] = -1;
    memset(C.cnt, 0, NCL * sizeof(int));
    int np = 0;

    /* the lights into their texture: 3 texels each (pos+range, color*intensity+inner cos, direction+outer cos) */
    if (!grow(&C.lbuf, &C.lcap, (size_t)(nl * 3 + TEXW) * 4)) return;
    for (int i = 0; i < nl; i++) {
        const G3DFrameLight *l = g3d_frame_light(i);
        float *q = C.lbuf + (size_t)i * 12;
        float outer = (l->cone > 0.5f) ? l->cone : 40.0f;
        int spot = l->type == G3D_LIGHT_TYPE_SPOT;
        q[0] = l->pos.x; q[1] = l->pos.y; q[2] = l->pos.z; q[3] = l->range;
        q[4] = l->col[0] * l->intensity; q[5] = l->col[1] * l->intensity; q[6] = l->col[2] * l->intensity;
        q[7] = spot ? cosf(outer * 0.5f * 0.75f * 3.14159265f / 180.0f) : -2.0f;   /* -2 = puntual */
        q[8] = l->dir.x; q[9] = l->dir.y; q[10] = l->dir.z; q[11] = spot ? cosf(outer * 0.5f * 3.14159265f / 180.0f) : 0.0f;
        if (l->lid >= 0 && l->lid < G3D_LIGHT_CAP && C.lid_slot[l->lid] < 0) C.lid_slot[l->lid] = i;

        /* the cells its sphere touches: slices by depth, tiles by the projected box */
        int *R = C.rng + i * 6; R[0] = 1; R[1] = 0;   /* vacia */
        float c[4], p3[3] = { l->pos.x, l->pos.y, l->pos.z }, r = l->range;
        xform(view, p3, c);
        float zc = -c[2], z0 = zc - r, z1 = zc + r;
        if (z1 < rn || r <= 0.0f) continue;
        int x0 = 0, x1 = CX - 1, y0 = 0, y1 = CY - 1;
        {   /* the 8 corners of its box, clipped to the near plane (what is behind is not seen), projected */
            float mnx = 1e30f, mny = 1e30f, mxx = -1e30f, mxy = -1e30f;
            for (int k = 0; k < 8; k++) {
                float v[4] = { c[0] + ((k & 1) ? r : -r), c[1] + ((k & 2) ? r : -r), c[2] + ((k & 4) ? r : -r), 1.0f };
                if (persp && v[2] > -rn) v[2] = -rn;
                float cx = P->m[0] * v[0] + P->m[4] * v[1] + P->m[8] * v[2] + P->m[12];
                float cy = P->m[1] * v[0] + P->m[5] * v[1] + P->m[9] * v[2] + P->m[13];
                float cw = P->m[3] * v[0] + P->m[7] * v[1] + P->m[11] * v[2] + P->m[15];
                if (cw < 1e-6f) cw = 1e-6f;
                cx /= cw; cy /= cw;
                if (cx < mnx) mnx = cx; if (cx > mxx) mxx = cx; if (cy < mny) mny = cy; if (cy > mxy) mxy = cy;
            }
            if (mxx < -1.0f || mnx > 1.0f || mxy < -1.0f || mny > 1.0f) continue;   /* off screen */
            x0 = (int)floorf((mnx * 0.5f + 0.5f) * CX); x1 = (int)floorf((mxx * 0.5f + 0.5f) * CX);
            y0 = (int)floorf((mny * 0.5f + 0.5f) * CY); y1 = (int)floorf((mxy * 0.5f + 0.5f) * CY);
            if (x0 < 0) x0 = 0; if (x1 > CX - 1) x1 = CX - 1; if (y0 < 0) y0 = 0; if (y1 > CY - 1) y1 = CY - 1;
        }
        R[0] = x0; R[1] = x1; R[2] = y0; R[3] = y1; R[4] = slice_of(z0); R[5] = slice_of(z1);
        float rr = r * 1.02f + 0.02f;   /* the boxes are without the TAA offset (less than a pixel): a little margin */
        for (int zz = R[4]; zz <= R[5]; zz++) for (int yy = y0; yy <= y1; yy++) for (int xx = x0; xx <= x1; xx++) {
            int k = (zz * CY + yy) * CX + xx;
            if (!cell_hit(k, c, rr)) continue;   /* the sphere against the cell box */
            if (np == C.pcap) { int nc = C.pcap ? C.pcap * 2 : 16384; uint32_t *q2 = (uint32_t *)realloc(C.pairs, (size_t)nc * sizeof(uint32_t)); if (!q2) break; C.pairs = q2; C.pcap = nc; }
            C.pairs[np++] = ((uint32_t)k << 12) | (uint32_t)i;
            C.cnt[k]++;
        }
    }
    int total = 0;
    for (int k = 0; k < NCL; k++) {
        int c = C.cnt[k];
        if (total + c > MAX_ENTRIES) c = MAX_ENTRIES - total;
        C.off[k] = total; C.cnt[k] = c; total += c;
    }
    size_t gtex = (size_t)NCL + ((size_t)total + 3) / 4;
    if (!grow(&C.gbuf, &C.gcap, (gtex + TEXW) * 4)) return;
    for (int k = 0; k < NCL; k++) { float *h = C.gbuf + (size_t)k * 4; h[0] = (float)C.off[k]; h[1] = (float)C.cnt[k]; h[2] = h[3] = 0.0f; }
    float *idx = C.gbuf + (size_t)NCL * 4;
    int *fill = C.off;   /* reused as a cursor: the header is already written */
    for (int p = 0; p < np; p++) {   /* in light order: each cell receives them in the same order as before */
        int k = (int)(C.pairs[p] >> 12), e = fill[k];
        if (e - (int)C.gbuf[(size_t)k * 4] >= (int)C.gbuf[(size_t)k * 4 + 1]) continue;   /* full cell (global cap) */
        idx[e] = (float)(C.pairs[p] & 4095u); fill[k] = e + 1;
    }
    /* into the textures: whole rows of 1024 texels (the rest of the last row is not read) */
    uint32_t grows = (uint32_t)((gtex + TEXW - 1) / TEXW), lrows = (uint32_t)(((size_t)nl * 3 + TEXW - 1) / TEXW);
    if (lrows < 1) lrows = 1;
    if (!ensure_tex(&C.grid, &C.grid_h, grows) || !ensure_tex(&C.lights, &C.lights_h, lrows)) return;
    memset(C.gbuf + gtex * 4, 0, ((size_t)grows * TEXW - gtex) * 4 * sizeof(float));
    memset(C.lbuf + (size_t)nl * 12, 0, ((size_t)lrows * TEXW - (size_t)nl * 3) * 4 * sizeof(float));
    rhi_texture_update(C.grid, 0, 0, 0, 0, TEXW, grows, C.gbuf);
    rhi_texture_update(C.lights, 0, 0, 0, 0, TEXW, lrows, C.lbuf);
    C.n = nl; C.valid = 1;
    {   static int dbg = -1; static unsigned fr = 0; if (dbg < 0) dbg = getenv("G3D_CLUSTERS_DEBUG") != NULL;
        if (dbg && (fr++ % 120) == 0) {
            int mx = 0, used = 0; for (int k = 0; k < NCL; k++) { int c = (int)C.gbuf[k * 4 + 1]; if (c > mx) mx = c; if (c) used++; }
            fprintf(stderr, "G3D-CLUSTERS: lights=%d refs=%d cells_with_light=%d/%d max_per_cell=%d near=%.3f far=%.1f\n", nl, total, used, NCL, mx, n, f);
        } }
}

int g3d_cluster_matches(const Mat4 *view, const Mat4 *proj) {
    return C.valid && memcmp(view, &C.view, sizeof(Mat4)) == 0 && memcmp(proj, &C.proj, sizeof(Mat4)) == 0;
}

void g3d_cluster_bind_textures(void) {
    rhi_texture_bind(C.grid, G3D_CL_UNIT_GRID);
    rhi_texture_bind(C.lights, G3D_CL_UNIT_LIGHTS);
}
void g3d_cluster_values(float out[36]) {
    memcpy(out, C.vp.m, 16 * sizeof(float)); memcpy(out + 16, C.view.m, 16 * sizeof(float)); memcpy(out + 32, C.z, 4 * sizeof(float));
}
void g3d_cluster_bind(void *shader_program) {
    g3d_cluster_bind_textures();
    g3d_cluster_bind_uniforms(shader_program);
}
void g3d_cluster_bind_uniforms(void *shader_program) {
    G3DShaderProgram *sh = (G3DShaderProgram *)shader_program;
    g3d_shader_set_sampler2d(sh, "uClusterTex", G3D_CL_UNIT_GRID);
    g3d_shader_set_sampler2d(sh, "uLightTex", G3D_CL_UNIT_LIGHTS);
    g3d_shader_set_mat4(sh, "uClusterVP", C.vp);
    g3d_shader_set_mat4(sh, "uClusterV", C.view);
    g3d_shader_set_vec4(sh, "uClusterZ", vec4_make(C.z[0], C.z[1], C.z[2], C.z[3]));
}

int g3d_cluster_light_slot(int lid) {
    return (C.valid && lid >= 0 && lid < G3D_LIGHT_CAP) ? C.lid_slot[lid] : -1;
}

void g3d_cluster_shutdown(void) {
    if (C.grid) rhi_texture_destroy(C.grid);
    if (C.lights) rhi_texture_destroy(C.lights);
    free(C.gbuf); free(C.lbuf); free(C.cnt); free(C.off); free(C.rng); free(C.pairs);
    int on = C.on;
    memset(&C, 0, sizeof(C)); C.on = on;
}
