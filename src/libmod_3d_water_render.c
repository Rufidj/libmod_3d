/*
 * libmod_3d_water_render.c - Drawing the unified water field
 *
 * The whole surface is ONE persistent grid over the world, plus ONE texture
 * describing the water (surface level, depth, flow) per cell. The grid is built
 * once; when the water moves, only the texture is re-uploaded. That is the
 * structural difference from the system this replaces, which rebuilt a CPU mesh
 * every single frame and so could never be either fast or smooth.
 *
 * Because the surface shape comes from a texture read in the vertex/evaluation
 * stage, sea, lakes and rivers are indistinguishable to the renderer -- they are
 * just different values in the same field.
 */

extern int g3d_dev_cfg_pub(const char *key, int def);   /* /app0/data/g3d.cfg dev tuning, see libmod_3d_renderer.c */
#include "libmod_3d_water_render.h"
#include "libmod_3d_log.h"
#include "libmod_3d_jobs.h"
#include "libmod_3d_water_field.h"
#include "libmod_3d_water_shaders.h"
#include "libmod_3d_water_spectrum.h"
#include "libmod_3d_water_falls.h"
#include "libmod_3d_glcaps.h"
#include "libmod_3d_atmosphere.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_ibl.h"
#include "libmod_3d_math.h"
#include "libmod_3d_cascade.h"
#include "libmod_3d_water_wake.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef VITA
#ifdef _WIN32
#include <GL/glew.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#include <SDL2/SDL.h>
#include "SDL2/SDL_image.h"
#endif

#ifndef GL_PATCHES
#define GL_PATCHES 0x000E
#endif
#ifndef GL_PATCH_VERTICES
#define GL_PATCH_VERTICES 0x8E72
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif

/* Base patch counts. Tessellation subdivides each patch further on the GPU, so
   the tessellated grid starts far coarser than the one that has to carry all of
   its detail in real vertices. */
#define WR_PATCHES_TESS 128
#define WR_PATCHES_FLAT 320
#define WR_FINE_EXTENT 1600.0f   /* side of the fine grid around the camera (without tessellation): 5 m per square */

#ifndef VITA

static struct {
    int inited;
    int failed;                  /* shader build failed: stop retrying */

    G3DShaderProgram *prog;
    G3DShaderProgram *prog_flat;   /* without tessellation: the same if there is none; with a wake everything is drawn with this one */
    int use_tess;
    int grid_tess;                 /* the built grid is made of patches (1) or triangles (0) */
    /* the wake (libmod_3d_water_wake.c): its texture and its fine mesh (a 0..1 grid scaled to its zone) */
    struct rhi_texture *wake_rt; int wake_n; unsigned int wake_rev;
    struct rhi_geometry *wgeo; struct rhi_buffer *wvb, *wib; int wgeo_res, wgeo_count;
    int force_tess;              /* -1 auto, 0 off, 1 on */

    unsigned int field_tex; struct rhi_texture *field_rt;   /* id GL = espejo transitorio */
    int   tex_side;
    unsigned int field_rev;      /* field revision the texture reflects */
    float *stage;                /* CPU staging buffer for texture updates */
    float *level;                /* per-cell surface level, incl. dry shoreline */
    int   up_i0, up_j0, up_i1, up_j1;   /* rect uploaded last time; i1<i0 = none */

    struct rhi_geometry *geo; struct rhi_buffer *rvb, *rib;
    int   index_count;
    int   grid_res;
    float grid_extent;
    float grid_origin_x, grid_origin_z;

    /* style */
    float amp, len, speed, choppy;
    float absorb[3], scatter[3];
    float rough, opacity, foam, refract;
    float sea_extent;
    int   want_spectrum;
    float spectrum_scale;
    float caustics;
    G3DShaderProgram *caustics_prog;
    struct rhi_geometry *caustics_geo;
    int   caustics_failed;
    G3DShaderProgram *under_prog;
    int   under_failed;
    float under_visibility, under_shafts;
    G3DShaderProgram *swash_prog;
    int   swash_failed;
    float surf_amount, surf_freq, surf_speed, surf_runup;
    float surf_height, surf_dir_x, surf_dir_z;
    float curl;                                  /* > 0: draw the breaking lip of the surf */
    struct rhi_geometry *cgeo; struct rhi_buffer *cvb, *cib; int cgeo_count;

    /* Falling water, drawn by this same mesh. */
    float fall_slope;        /* level drop per unit that counts as falling */
    float fall_drop;         /* smallest whole drop worth a curtain        */
    float fall_foam, fall_mist;

    /* Persistent foam: two R16F fields, ping-ponged by a compute pass. */
    G3DShaderProgram *foam_prog;
    int   foam_failed;
    unsigned int foam_tex[2]; struct rhi_texture *foam_rt[2];
    struct rhi_texture *detail_rt; int detail_failed;   /* surface detail array: layer 0 generated, 1.. custom */
    int detail_layers, detail_rev, detail_built_rev;
    struct rhi_texture *zone_rt[2]; int zone_rev, zone_built_rev; float zone_built_size;
    int   foam_side;
    int   foam_cur;
    float foam_last_t;
    float foam_decay;
    float foam_max_cover;    /* cap: the water tint is never fully hidden */
    float river_foam;        /* white water born from the flow of inland water (0 = none) */
    float inland_waves;      /* waves of lakes/pools/rivers relative to the sea's (0..1) */
    float hull[4][6];        /* boats: x, z, heading x, z, half length, half beam (length 0 = none) */
} R = {
    .want_spectrum = 1, .spectrum_scale = 1.0f, .caustics = 1.0f,
    .under_visibility = 28.0f, .under_shafts = 1.0f,
    /* Deliberately gentle out of the box: on a map whose ground sits just below
       the water line the whole field is one shallow shelf, and an aggressive
       breaker term paints all of it white. */
    .surf_amount = 0.55f, .surf_freq = 0.11f, .surf_speed = 0.16f, .surf_runup = 1.8f,
    .surf_height = 0.55f, .surf_dir_x = 1.0f, .surf_dir_z = 0.0f,
    .force_tess = -1,
    .amp = 0.22f, .len = 9.0f, .speed = 1.1f, .choppy = 1.0f,
    .absorb = { 0.45f, 0.09f, 0.045f },
    .scatter = { 0.06f, 0.20f, 0.24f },
    .rough = 0.06f, .opacity = 1.0f, .foam = 0.55f, .refract = 1.0f,
    .sea_extent = 4.0f,
    .foam_decay = 0.22f, .foam_max_cover = 0.78f, .river_foam = 1.0f,
    .inland_waves = 0.12f,
    /* One in one: a slope of 1 is 45 degrees, well past what a river bed does
       and short of nothing but a real ledge. A fixed DROP would not do -- 0.3
       units is seven degrees on the editor's 2.5-unit cells, and every ordinary
       hillside would come out draped in curtains. */
    .fall_slope = 1.0f, .fall_drop = 1.5f, .fall_foam = 1.0f, .fall_mist = 1.0f,
};

/* --------------------------------------------------------------------------
   Shader assembly
   -------------------------------------------------------------------------- */

static char *wr_concat(const char *a, const char *b, const char *c) {
    size_t n = strlen(a) + strlen(b) + strlen(c) + 1;
    char *s = (char *)malloc(n);
    if (!s) return NULL;
    strcpy(s, a); strcat(s, b); strcat(s, c);
    return s;
}

/* the fragment stage: also the physical sky's air (G3D_SET_ATMOSPHERE) */
static char *wr_concat3(const char *pre, const char *common, const char *frag) {
    char *a = wr_concat(pre, G3D_ATMO_AERIAL_GLSL, common);
    if (!a) return NULL;
    char *s = wr_concat(a, frag, "");
    free(a);
    return s;
}

/* Build the #version + feature #define preamble for the detected tier. One
   shader body serves every tier; only this string changes. */
static void wr_preamble(char *out, size_t n, int tess, int frag) {
    const G3DGLCaps *c = g3d_glcaps();
    const char *version;
    if (c->es)                                  version = "#version 300 es\n";
    else if (c->major > 4 || (c->major == 4 && c->minor >= 3)) version = "#version 430 core\n";
    else if (c->major == 4)                     version = "#version 400 core\n";
    else                                        version = "#version 330 core\n";

    int ibl = (c->tier >= G3D_TIER_MID);
    int ssr = (c->tier >= G3D_TIER_HIGH) && g3d_dev_cfg_pub("water_ssr", 1);   /* cfg water_ssr=0: no screen-space reflections */
    int spectrum = g3d_water_spectrum_ready() ? 1 : 0;

    snprintf(out, n,
             "%s%s#define G3D_TIER %d\n#define WATER_TESS %d\n"
             "#define WATER_IBL %d\n#define WATER_SSR %d\n#define WATER_SPECTRUM %d\n",
             version,
             (c->es && frag) ? "precision highp float;\nprecision highp sampler2D;\n"
                               "precision highp sampler2DArray;\n" : "",
             c->tier, tess ? 1 : 0, ibl, ssr, spectrum);
}

static int wr_build_shaders(void) {
    const G3DGLCaps *c = g3d_glcaps();
    int want_tess = (R.force_tess >= 0) ? R.force_tess
                                        : (c->tessellation && c->tier >= G3D_TIER_HIGH);

    char pre[320];
    if (want_tess) {
        char pv[320], pf[320];
        wr_preamble(pv, sizeof(pv), 1, 0);
        wr_preamble(pf, sizeof(pf), 1, 1);
        char *v = wr_concat(pv, g3d_water_glsl_common, g3d_water_glsl_vert);
        char *tc = wr_concat(pv, g3d_water_glsl_common, g3d_water_glsl_tcs);
        char *te = wr_concat(pv, g3d_water_glsl_common, g3d_water_glsl_tes);
        char *f = wr_concat3(pf, g3d_water_glsl_common, g3d_water_glsl_frag);
        if (v && tc && te && f)
            R.prog = g3d_shader_create_tess(v, tc, te, f);
        free(v); free(tc); free(te); free(f);
        if (R.prog) {
            R.use_tess = 1;
            char pp[320], pq[320];
            wr_preamble(pp, sizeof(pp), 0, 0);
            wr_preamble(pq, sizeof(pq), 0, 1);
            char *fv = wr_concat(pp, g3d_water_glsl_common, g3d_water_glsl_vert);
            char *ff = wr_concat3(pq, g3d_water_glsl_common, g3d_water_glsl_frag);
            if (fv && ff) R.prog_flat = g3d_shader_create(fv, ff);
            free(fv); free(ff);
            return 1;
        }
        g3d_log(G3D_LOG_WARN, "water tessellation path failed, falling back to the flat grid\n");
    }

    wr_preamble(pre, sizeof(pre), 0, 0);
    char pf[320];
    wr_preamble(pf, sizeof(pf), 0, 1);
    char *v = wr_concat(pre, g3d_water_glsl_common, g3d_water_glsl_vert);
    char *f = wr_concat3(pf, g3d_water_glsl_common, g3d_water_glsl_frag);
    if (v && f) R.prog = g3d_shader_create(v, f);
    free(v); free(f);
    R.use_tess = 0;
    R.prog_flat = R.prog;
    return R.prog != NULL;
}

/* --------------------------------------------------------------------------
   The grid
   -------------------------------------------------------------------------- */

#define WR_CURL_NU 384
#define WR_CURL_NS 20

static float wr_surf_short(void) {
    float x = (R.surf_freq - 0.3f) / 0.4f;
    x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
    return x * x * (3.0f - 2.0f * x);
}
/* the same bend as surfBend() in the shader */
static float wr_surf_bend(float u, float w, float t) {
    return 0.22f * sinf(u * 0.083f + 1.7f * sinf(u * 0.031f)) + 0.10f * sinf(u * 0.21f - t * 0.17f)
         + wr_surf_short() * 0.25f * sinf(u * 0.17f + 0.2f * w + 1.5f * sinf(u * 0.06f - 0.09f * w));
}

/* Which stretch of the shore has crest n rolling over (curl) or landing (spray)? Same maths as the vertex shader,
   sampled every few metres: most crests are doing neither, and their strips are not worth drawing. */
static void wr_crest_active(int n, float half, float t, float curl[2], float spray[2]) {
    curl[0] = spray[0] = 1e9f; curl[1] = spray[1] = -1e9f;
    float dx = R.surf_dir_x, dz = R.surf_dir_z, f = R.surf_freq;
    for (float u = -half; u <= half + 0.01f; u += 3.0f) {
        float target = (float)n + 0.25f + t * R.surf_speed;
        float lo = -half, hi = half;
        float glo = -g3d_waterfield_depth_at(dx * lo + dz * u, dz * lo - dx * u) * f + lo * f * 0.1f + wr_surf_bend(u, lo, t);
        float ghi = -g3d_waterfield_depth_at(dx * hi + dz * u, dz * hi - dx * u) * f + hi * f * 0.1f + wr_surf_bend(u, hi, t);
        if (glo > target || ghi < target) continue;
        float w = 0.0f;
        for (int i = 0; i < 14; i++) {
            w = 0.5f * (lo + hi);
            float ph = -g3d_waterfield_depth_at(dx * w + dz * u, dz * w - dx * u) * f + w * f * 0.1f + wr_surf_bend(u, w, t);
            if (ph > target) hi = w; else lo = w;
        }
        float d = g3d_waterfield_depth_at(dx * w + dz * u, dz * w - dx * u);
        if (d <= 0.3f) continue;
        float height = 0.72f + 0.28f * sinf(u * 0.057f + 2.0f * sinf(u * 0.023f + t * 0.11f));
        float raw = R.surf_height * R.surf_amount / powf(d > 0.45f ? d : 0.45f, 0.25f);
        float br = raw / fmaxf(0.78f * d, 0.001f) * (0.55f + 0.45f * height);
        if (br > 0.60f && br < 2.95f) { if (u < curl[0]) curl[0] = u; curl[1] = u; }
        if (br > 1.13f && br < 3.65f) { if (u < spray[0]) spray[0] = u; spray[1] = u; }
    }
}

/* The curl ribbon: x runs along a crest (0..1), z from the crest to the tip of the lip (0..1). */
static int wr_build_curl(void) {
    enum { NU = WR_CURL_NU, NS = WR_CURL_NS };
    static float v[(NU + 1) * (NS + 1) * 3];
    static unsigned int ix[NU * NS * 6];
    for (int j = 0; j <= NS; j++)
        for (int i = 0; i <= NU; i++) {
            float *p = &v[(j * (NU + 1) + i) * 3];
            p[0] = (float)i / NU; p[1] = 0.0f; p[2] = (float)j / NS;
        }
    int k = 0;
    for (int i = 0; i < NU; i++)            /* column by column: a stretch of shore is one contiguous range */
        for (int j = 0; j < NS; j++) {
            unsigned int a = (unsigned int)(j * (NU + 1) + i), b = a + 1, d = a + NU + 1, e = d + 1;
            ix[k++] = a; ix[k++] = d; ix[k++] = b;
            ix[k++] = b; ix[k++] = d; ix[k++] = e;
        }
    rhi_vertex_layout lay = {0};
    lay.stride = 3 * sizeof(float); lay.attr_count = 1;
    lay.attrs[0].location = 0; lay.attrs[0].components = 3; lay.attrs[0].type = RHI_ATTR_FLOAT;
    R.cvb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, sizeof(v), v);
    R.cib = rhi_buffer_create(RHI_BUFFER_INDEX, RHI_USAGE_STATIC, sizeof(ix), ix);
    R.cgeo = rhi_geometry_create(&lay, R.cvb, R.cib, RHI_INDEX_U32);
    R.cgeo_count = k;
    return R.cgeo != NULL;
}

void g3d_water_set_curl(float amount) { R.curl = amount; }

/* A flat lattice of quads over `extent` world units centred on the origin. With
   tessellation each quad is a 4-vertex patch the GPU subdivides; otherwise the
   quads are triangles and carry the detail themselves. */
static int wr_build_grid(float extent, int res, int tess) {
    if (res < 2) res = 2;
    int vside = res + 1;
    int nvert = vside * vside;

    float *verts = (float *)malloc((size_t)nvert * 3 * sizeof(float));
    if (!verts) return 0;
    float half = extent * 0.5f;
    float step = extent / (float)res;
    for (int j = 0; j < vside; j++) {
        for (int i = 0; i < vside; i++) {
            float *v = &verts[(j * vside + i) * 3];
            v[0] = -half + (float)i * step;
            v[1] = 0.0f;                       /* Y comes from the field texture */
            v[2] = -half + (float)j * step;
        }
    }

    int per = tess ? 4 : 6;
    int ncell = res * res;
    unsigned int *idx = (unsigned int *)malloc((size_t)ncell * per * sizeof(unsigned int));
    if (!idx) { free(verts); return 0; }
    int k = 0;
    for (int j = 0; j < res; j++) {
        for (int i = 0; i < res; i++) {
            unsigned int a = (unsigned int)(j * vside + i);
            unsigned int b = a + 1;
            unsigned int d = a + (unsigned int)vside;
            unsigned int e = d + 1;
            if (tess) {
                /* Corner order must match what the TCS assumes when it maps
                   edges to tessellation levels: 0-1-2-3 walking the quad. */
                idx[k++] = a; idx[k++] = b; idx[k++] = e; idx[k++] = d;
            } else {
                idx[k++] = a; idx[k++] = d; idx[k++] = b;
                idx[k++] = b; idx[k++] = d; idx[k++] = e;
            }
        }
    }

    /* the mesh is fully rebuilt when the resolution changes: the old one is freed and a new one created */
    rhi_geometry_destroy(R.geo); rhi_buffer_destroy(R.rvb); rhi_buffer_destroy(R.rib);
    {
        int comps[1] = {3};
        R.geo = NULL;
        rhi_vertex_layout lay = {0};
        lay.stride = 3 * sizeof(float); lay.attr_count = 1;
        lay.attrs[0].location = 0; lay.attrs[0].components = 3; lay.attrs[0].type = RHI_ATTR_FLOAT; (void)comps;
        R.rvb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, (size_t)nvert * 3 * sizeof(float), verts);
        R.rib = rhi_buffer_create(RHI_BUFFER_INDEX, RHI_USAGE_STATIC, (size_t)ncell * per * sizeof(unsigned int), idx);
        R.geo = rhi_geometry_create(&lay, R.rvb, R.rib, RHI_INDEX_U32);
    }

    free(verts); free(idx);
    R.index_count = ncell * per;
    R.grid_tess = tess;
    R.grid_res = res;
    R.grid_extent = extent;
    R.grid_origin_x = -half;
    R.grid_origin_z = -half;
    return 1;
}

/* --------------------------------------------------------------------------
   The field texture
   -------------------------------------------------------------------------- */

/* Per-cell surface level, including the DRY cells that border water.
 *
 * A dry cell must report the level of the water beside it, not its own ground
 * height. The texture is sampled with bilinear filtering, so a shore cell
 * holding its terrain height would drag the interpolated surface down into the
 * bank between the last wet sample and the first dry one -- the water would
 * visibly bend into the beach. Reporting the neighbouring water level instead
 * keeps the sheet flat right up to the shore, where the (higher, opaque)
 * terrain then hides its edge. Depth still goes to zero there, so the shader
 * fades the water out and discards it beyond. */
static void wr_compute_levels(int i0, int j0, int i1, int j1) {
    int S = g3d_waterfield_side();
    const float *d = g3d_waterfield_depth_array();
    const float *t = g3d_waterfield_terrain_array();

    for (int j = j0; j <= j1; j++) {
        for (int i = i0; i <= i1; i++) {
            int c = j * S + i;
            if (d[c] > 0.0f) { R.level[c] = t[c] + d[c]; continue; }
            float sum = 0.0f; int n = 0;
            for (int dj = -1; dj <= 1; dj++) {
                int nj = j + dj;
                if (nj < 0 || nj >= S) continue;
                for (int di = -1; di <= 1; di++) {
                    int ni = i + di;
                    if (ni < 0 || ni >= S) continue;
                    int nc = nj * S + ni;
                    if (d[nc] > 0.0f) { sum += t[nc] + d[nc]; n++; }
                }
            }
            R.level[c] = n ? (sum / (float)n) : t[c];
        }
    }
}

/* What was last uploaded for each cell. A river crossing the map makes the wet rectangle almost the whole field,
 * but from one frame to the next only a few hundred cells really move (springs, waterfalls): with this copy
 * only the blocks where something changed more than what can be seen are uploaded, not about 9 MB per frame. */
#define WR_TILE      32
#define WR_EPS_DEPTH 0.001f    /* m */
#define WR_EPS_FLOW  0.02f     /* m/s */
static float *wr_snap_d, *wr_snap_vx, *wr_snap_vz;
static unsigned char *wr_tile_mark;
static int wr_snap_side;
static unsigned int wr_snap_trev;

static int wr_snap_alloc(int S) {
    if (wr_snap_d && wr_snap_side == S) return 1;
    free(wr_snap_d); free(wr_snap_vx); free(wr_snap_vz); free(wr_tile_mark);
    size_t n = (size_t)S * S, nt = (size_t)((S + WR_TILE - 1) / WR_TILE) * ((S + WR_TILE - 1) / WR_TILE);
    wr_snap_d = malloc(n * sizeof(float)); wr_snap_vx = malloc(n * sizeof(float)); wr_snap_vz = malloc(n * sizeof(float));
    wr_tile_mark = malloc(nt);
    if (!wr_snap_d || !wr_snap_vx || !wr_snap_vz || !wr_tile_mark) {
        free(wr_snap_d); free(wr_snap_vx); free(wr_snap_vz); free(wr_tile_mark);
        wr_snap_d = wr_snap_vx = wr_snap_vz = NULL; wr_tile_mark = NULL; wr_snap_side = 0;
        return 0;
    }
    wr_snap_side = S;
    return 1;
}

/* levels + upload of a rectangle of cells (and the copy of what was uploaded, if asked) */
static void wr_upload_rect(int i0, int j0, int i1, int j1, const float *d, const float *vx, const float *vz, int snap) {
    int S = g3d_waterfield_side();
    wr_compute_levels(i0, j0, i1, j1);
    int w = i1 - i0 + 1, h = j1 - j0 + 1;
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            int c = (j + j0) * S + (i + i0);
            float *p = &R.stage[(j * w + i) * 4];
            p[0] = R.level[c];
            p[1] = d[c];
            p[2] = vx[c];
            p[3] = vz[c];
        }
        if (snap) {
            size_t c0 = (size_t)(j + j0) * S + i0;
            memcpy(wr_snap_d + c0, d + c0, (size_t)w * sizeof(float));
            memcpy(wr_snap_vx + c0, vx + c0, (size_t)w * sizeof(float));
            memcpy(wr_snap_vz + c0, vz + c0, (size_t)w * sizeof(float));
        }
    }
    rhi_texture_update(R.field_rt, 0, 0, (uint32_t)i0, (uint32_t)j0, (uint32_t)w, (uint32_t)h, R.stage);
}

/* A dry cell's level comes from its neighbours: a block is checked with a ring of one extra cell. */
static int wr_tile_changed(int i0, int j0, int i1, int j1, const float *d, const float *vx, const float *vz) {
    int S = g3d_waterfield_side();
    if (--i0 < 0) i0 = 0;
    if (--j0 < 0) j0 = 0;
    if (++i1 > S - 1) i1 = S - 1;
    if (++j1 > S - 1) j1 = S - 1;
    int n = i1 - i0 + 1;
    for (int j = j0; j <= j1; j++) {
        size_t c = (size_t)j * S + i0;
        const float *a = d + c, *b = wr_snap_d + c, *ax = vx + c, *bx = wr_snap_vx + c, *az = vz + c, *bz = wr_snap_vz + c;
        int ch = 0;                       /* without leaving mid-row: so the compiler does it with SIMD */
        for (int i = 0; i < n; i++)
            ch |= (fabsf(a[i] - b[i]) > WR_EPS_DEPTH) | (fabsf(ax[i] - bx[i]) > WR_EPS_FLOW) | (fabsf(az[i] - bz[i]) > WR_EPS_FLOW);
        if (ch) return 1;
    }
    return 0;
}

/* marking, a row of blocks per job: the whole field is compared every step of the simulation even when nothing moved
   (the sea of a big map: 0.7 ms per frame on one thread) */
typedef struct { int ti0, ti1, tj0, S, NT; const float *d, *vx, *vz; } WrMark;
static void wr_mark_rows(void *ud, int b, int e) {
    const WrMark *m = (const WrMark *)ud;
    for (int tj = m->tj0 + b; tj < m->tj0 + e; tj++)
        for (int ti = m->ti0; ti <= m->ti1; ti++) {
            int ci1 = ti * WR_TILE + WR_TILE - 1, cj1 = tj * WR_TILE + WR_TILE - 1;
            wr_tile_mark[tj * m->NT + ti] = (unsigned char)wr_tile_changed(ti * WR_TILE, tj * WR_TILE,
                ci1 > m->S - 1 ? m->S - 1 : ci1, cj1 > m->S - 1 ? m->S - 1 : cj1, m->d, m->vx, m->vz);
        }
}
static void wr_upload_dirty_tiles(int i0, int j0, int i1, int j1, const float *d, const float *vx, const float *vz) {
    int S = g3d_waterfield_side(), NT = (S + WR_TILE - 1) / WR_TILE;
    int ti0 = i0 / WR_TILE, tj0 = j0 / WR_TILE, ti1 = i1 / WR_TILE, tj1 = j1 / WR_TILE;
    /* First all are marked and then uploaded: if uploading as we go, the copy of an already uploaded block would hide the
       change its neighbour sees in the shared ring. */
    {   WrMark m = { ti0, ti1, tj0, S, NT, d, vx, vz };
        g3d_jobs_parallel_for(tj1 - tj0 + 1, 1, wr_mark_rows, &m); }
    /* consecutive marked blocks of a row go in a single upload */
    for (int tj = tj0; tj <= tj1; tj++) {
        int run = -1;
        for (int ti = ti0; ti <= ti1 + 1; ti++) {
            int m = ti <= ti1 && wr_tile_mark[tj * NT + ti];
            if (m && run < 0) run = ti;
            if (!m && run >= 0) {
                int ci1 = ti * WR_TILE - 1, cj1 = tj * WR_TILE + WR_TILE - 1;
                wr_upload_rect(run * WR_TILE, tj * WR_TILE, ci1 > S - 1 ? S - 1 : ci1, cj1 > S - 1 ? S - 1 : cj1, d, vx, vz, 1);
                run = -1;
            }
        }
    }
}

static int wr_ensure_field_texture(void) {
    int S = g3d_waterfield_side();
    if (S < 2) return 0;

    int recreate = (!R.field_tex || R.tex_side != S);
    if (recreate) {
        if (R.field_tex) { rhi_texture_destroy(R.field_rt); R.field_rt = NULL; R.field_tex = 0; }
    if (R.foam_tex[0]) { rhi_texture_destroy(R.foam_rt[0]); rhi_texture_destroy(R.foam_rt[1]); R.foam_rt[0] = R.foam_rt[1] = NULL; R.foam_tex[0] = R.foam_tex[1] = 0; }
    R.foam_side = 0; R.foam_last_t = 0.0f;
    if (R.foam_prog) { g3d_shader_free(R.foam_prog); R.foam_prog = NULL; }
        free(R.stage); free(R.level);
        R.stage = (float *)malloc((size_t)S * S * 4 * sizeof(float));
        R.level = (float *)malloc((size_t)S * S * sizeof(float));
        if (!R.stage || !R.level) return 0;

        {   /* With CLAMP it matters: sampling past the edge must repeat the shore, not wrap the other side of the map. */
            rhi_texture_desc fd = {0};
            fd.format = RHI_FMT_RGBA32F; fd.width = fd.height = (uint32_t)S; fd.mip_levels = 1;
            fd.sampler.min_filter = fd.sampler.mag_filter = RHI_FILTER_LINEAR; fd.sampler.wrap_u = fd.sampler.wrap_v = RHI_WRAP_CLAMP;
            R.field_rt = rhi_texture_create(&fd);
            R.field_tex = rhi_gl_texture_id(R.field_rt);
        }
        R.tex_side = S;
        R.field_rev = 0;
        R.up_i0 = 0; R.up_j0 = 0; R.up_i1 = -1; R.up_j1 = -1;
    }

    unsigned int rev = g3d_waterfield_revision();
    if (!recreate && rev == R.field_rev) return 1;
    R.field_rev = rev;

    const float *d = g3d_waterfield_depth_array();
    const float *vx, *vz;
    g3d_waterfield_flow_arrays(&vx, &vz);

    /* Only the wet region (plus a ring for the shoreline feather) can have
       changed. On a big map a river touches a few percent of the cells, so
       uploading just that rectangle is the difference between this scaling and
       not. The first upload after (re)creation has to cover everything. */
    int i0 = 0, j0 = 0, i1 = S - 1, j1 = S - 1;
    int have_wet = 1;
    if (!recreate) {
        have_wet = g3d_waterfield_wet_bounds(&i0, &j0, &i1, &j1);
        if (!have_wet) { i0 = j0 = 0; i1 = j1 = -1; }
        else { i0 -= 2; j0 -= 2; i1 += 2; j1 += 2; }

        /* Also refresh whatever we wrote LAST time. Water that recedes -- lower
           the sea level, drain a lake -- leaves cells outside the new wet box,
           and those texels would keep their old surface level forever, standing
           as a wall of stale water at the previous height next to the new one.
           Uploading the union of the old and new rectangles retires them. */
        if (R.up_i1 >= R.up_i0) {
            if (i1 < i0) { i0 = R.up_i0; j0 = R.up_j0; i1 = R.up_i1; j1 = R.up_j1; }
            else {
                if (R.up_i0 < i0) i0 = R.up_i0;
                if (R.up_j0 < j0) j0 = R.up_j0;
                if (R.up_i1 > i1) i1 = R.up_i1;
                if (R.up_j1 > j1) j1 = R.up_j1;
            }
        }
        if (i1 < i0 || j1 < j0) {          /* nothing wet and nothing stale */
            R.up_i0 = 0; R.up_j0 = 0; R.up_i1 = -1; R.up_j1 = -1;
            return 1;
        }
        if (i0 < 0) i0 = 0;
        if (j0 < 0) j0 = 0;
        if (i1 > S - 1) i1 = S - 1;
        if (j1 > S - 1) j1 = S - 1;
    }
    /* Remember the wet part only: the margin is recomputed from the field each
       time anyway, and growing the remembered rect without bound would defeat
       the whole point of partial uploads. */
    if (have_wet && g3d_waterfield_wet_bounds(&R.up_i0, &R.up_j0, &R.up_i1, &R.up_j1)) {
        R.up_i0 -= 2; R.up_j0 -= 2; R.up_i1 += 2; R.up_j1 += 2;
    } else {
        R.up_i0 = 0; R.up_j0 = 0; R.up_i1 = -1; R.up_j1 = -1;
    }

    /* Full upload: new texture, new ground or no copy of what was uploaded. Otherwise, only the blocks that changed. */
    unsigned int trev = g3d_waterfield_terrain_revision();
    if (recreate || !wr_snap_d || wr_snap_side != S || trev != wr_snap_trev) {
        if (!wr_snap_alloc(S)) { wr_upload_rect(i0, j0, i1, j1, d, vx, vz, 0); return 1; }
        wr_snap_trev = trev;
        wr_upload_rect(i0, j0, i1, j1, d, vx, vz, 1);
        return 1;
    }
    wr_upload_dirty_tiles(i0, j0, i1, j1, d, vx, vz);
    return 1;
}


/* --------------------------------------------------------------------------
   Caustics
   -------------------------------------------------------------------------- */

/* Full-screen additive pass that lights whatever the depth buffer says is under
   water. Done in screen space precisely so that nothing else -- terrain, models,
   the cave shader -- needs to know caustics exist. Needs the scene depth, so it
   is skipped when the renderer has not captured any. */

/* --------------------------------------------------------------------------
   Persistent foam

   Foam driven purely by the wave phase blinks in and out with the wave, which
   is one of the loudest tells that water is a shader. Real foam is left behind:
   the wave breaks, the raft of white stays on the surface, the current drags it
   and it dissolves over many seconds. So we keep a field of it and let a compute
   pass advect and decay it, topping it up wherever the surface is breaking.

   No compute (older GL, GLES 3.0)? The textures still exist and stay zero, so
   the surface simply falls back to the instantaneous foam it had before.
   -------------------------------------------------------------------------- */

#ifndef GL_R16F
#define GL_R16F  0x822D
#endif
#ifndef GL_RED
#define GL_RED   0x1903
#endif
#ifndef GL_WRITE_ONLY
#define GL_WRITE_ONLY 0x88B9
#endif

/* ---- Surface detail texture -------------------------------------------------------------------------------
   Built once on the CPU, tileable, so the engine needs no asset file:
     RG = slope of a field of capillary-gravity ripples, synthesised by inverse FFT of an isotropic spectrum
          (Phillips falloff for the long end, a capillary cut for the short end): real water statistics, not value
          noise, so it has no lattice and no blobs.
     B  = foam lace: a cellular (Worley F2-F1) network of filaments plus small bubble clusters. A value near 1
          foams first; the shader thresholds it against the remembered foam, so thin cover is a lace of streaks
          and thick cover goes white, as river foam does.
     A  = ripple height (0.5 = mean), so foam can gather in the troughs. */
#define WD_N 512
static unsigned int wd_hash(unsigned int x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16; return x;
}
static float wd_rand(unsigned int *s) { *s = wd_hash(*s + 0x9e3779b9U); return (float)(*s & 0xffffff) / 16777216.0f; }
/* in-place radix-2 FFT of n complex values with stride; inverse when inv */
static void wd_fft(float *re, float *im, int n, int stride, int inv) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i * stride]; re[i * stride] = re[j * stride]; re[j * stride] = t;
            t = im[i * stride]; im[i * stride] = im[j * stride]; im[j * stride] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double ang = 2.0 * M_PI / len * (inv ? 1.0 : -1.0);
        float wr = (float)cos(ang), wi = (float)sin(ang);
        for (int i = 0; i < n; i += len) {
            float cr = 1.0f, ci = 0.0f;
            for (int k = 0; k < len / 2; k++) {
                int a = (i + k) * stride, b = (i + k + len / 2) * stride;
                float tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
                float nr = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = nr;
            }
        }
    }
}
static void wd_fft2(float *re, float *im, int n) {
    for (int y = 0; y < n; y++) wd_fft(re + y * n, im + y * n, n, 1, 1);
    for (int x = 0; x < n; x++) wd_fft(re + x, im + x, n, n, 1);
}
/* tileable Worley: F1 and F2 distances (in cell units) over a g x g grid of jittered points */
static void wd_worley(float u, float v, int g, unsigned int seed, float *f1, float *f2) {
    float px = u * g, py = v * g;
    int cx = (int)floorf(px), cy = (int)floorf(py);
    float d1 = 9.0f, d2 = 9.0f;
    for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
        int gx = cx + i, gy = cy + j;
        unsigned int h = wd_hash((unsigned int)(((gx % g) + g) % g) * 73856093U ^ (unsigned int)(((gy % g) + g) % g) * 19349663U ^ seed);
        float ox = (float)(h & 0xffff) / 65536.0f, oy = (float)(h >> 16) / 65536.0f;
        float dx = gx + ox - px, dy = gy + oy - py, d = sqrtf(dx * dx + dy * dy);
        if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) d2 = d;
    }
    *f1 = d1; *f2 = d2;
}
static unsigned char *wd_build(void) {
    const int N = WD_N;
    const float L = 6.0f;                                      /* metres the tile spans at uv scale 1 */
    float *hr = (float *)calloc((size_t)N * N, sizeof(float)), *hi = (float *)calloc((size_t)N * N, sizeof(float));
    float *xr = (float *)calloc((size_t)N * N, sizeof(float)), *xi = (float *)calloc((size_t)N * N, sizeof(float));
    float *zr = (float *)calloc((size_t)N * N, sizeof(float)), *zi = (float *)calloc((size_t)N * N, sizeof(float));
    unsigned char *out = (unsigned char *)malloc((size_t)N * N * 4);
    if (!hr || !hi || !xr || !xi || !zr || !zi || !out) { free(hr); free(hi); free(xr); free(xi); free(zr); free(zi); free(out); return NULL; }
    unsigned int s = 12345u;
    const float kpeak = 2.0f * (float)M_PI / 1.2f;              /* longest ripples ~1 m */
    const float kcap = 2.0f * (float)M_PI / 0.10f;              /* capillary cut ~10 cm: round ripples, not crumple */
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        int mx = x <= N / 2 ? x : x - N, my = y <= N / 2 ? y : y - N;
        float kx = 2.0f * (float)M_PI * mx / L, kz = 2.0f * (float)M_PI * my / L;
        float k = sqrtf(kx * kx + kz * kz);
        size_t i = (size_t)y * N + x;
        if (k < 1e-4f) continue;
        float P = expf(-(kpeak * kpeak) / (k * k)) / (k * k * k * k * sqrtf(k)) * expf(-(k * k) / (kcap * kcap));
        float a = sqrtf(P * 0.5f);
        float g1 = wd_rand(&s), g2 = wd_rand(&s);           /* Box-Muller */
        float r = sqrtf(-2.0f * logf(g1 + 1e-7f)), th = 2.0f * (float)M_PI * g2;
        float re = a * r * cosf(th), im = a * r * sinf(th);
        hr[i] = re; hi[i] = im;
        xr[i] = -kx * im; xi[i] = kx * re;                     /* d/dx = i kx */
        zr[i] = -kz * im; zi[i] = kz * re;
    }
    wd_fft2(hr, hi, N); wd_fft2(xr, xi, N); wd_fft2(zr, zi, N);
    double vs = 0.0, vh = 0.0;
    for (size_t i = 0; i < (size_t)N * N; i++) { vs += xr[i] * xr[i] + zr[i] * zr[i]; vh += hr[i] * hr[i]; }
    float ss = (float)(0.5 * 0.28 / sqrt(vs / (2.0 * N * N) + 1e-20));   /* 1 sigma of slope -> 0.14 around 0.5 */
    float hs = (float)(0.5 * 0.30 / sqrt(vh / ((double)N * N) + 1e-20));
    float ws = (float)(1.0 / sqrt(vh / ((double)N * N) + 1e-20));   /* hr, hi: two independent unit fields for warping */
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        size_t i = (size_t)y * N + x;
        float u = (x + 0.5f) / N, v = (y + 0.5f) / N;
        /* foam lace: filaments on the borders of big cells, broken by medium cells, dotted with bubbles */
        float a1, a2, b1, b2, c1, c2;
        /* warp the cells with the (smooth, tileable) ripple fields so the net is torn and stretched like real
           foam instead of a tiling of polygons, and let a third field thin out whole stretches of it */
        float w1 = hr[i] * ws, w2 = hi[i] * ws;
        size_t j = (size_t)((y + N / 3) % N) * N + (size_t)((x + N / 2) % N);
        float w3 = hi[j] * ws;
        float wu = u + 0.035f * w1, wv = v + 0.035f * w2;
        wd_worley(wu, wv, 7, 0x1234u, &a1, &a2);
        wd_worley(wu + 0.01f * w2, wv - 0.01f * w1, 19, 0x5678u, &b1, &b2);
        wd_worley(u, v, 64, 0x9abcu, &c1, &c2);
        float width = 0.10f + 0.12f * fminf(fmaxf(0.5f + 0.4f * w3, 0.0f), 1.0f);
        float fil = 1.0f - fminf((a2 - a1) / width, 1.0f);       /* 1 on the borders of the big cells */
        float med = 1.0f - fminf((b2 - b1) / 0.30f, 1.0f);
        float bub = 1.0f - fminf(c1 / 0.5f, 1.0f);               /* small round bubbles */
        float keep = fminf(fmaxf(0.55f + 0.45f * w3, 0.0f), 1.0f); /* some filaments fade out */
        float lace = 0.6f * fil * fil * (0.35f + 0.65f * keep) + 0.25f * med * keep + 0.25f * bub * (0.3f + 0.7f * fmaxf(fil, med));
        lace = fminf(fmaxf(lace * 1.2f, 0.0f), 1.0f);
        float sx = 0.5f + xr[i] * ss, sz = 0.5f + zr[i] * ss, h = 0.5f + hr[i] * hs;
        out[i * 4 + 0] = (unsigned char)(fminf(fmaxf(sx, 0.0f), 1.0f) * 255.0f + 0.5f);
        out[i * 4 + 1] = (unsigned char)(fminf(fmaxf(sz, 0.0f), 1.0f) * 255.0f + 0.5f);
        out[i * 4 + 2] = (unsigned char)(lace * 255.0f + 0.5f);
        out[i * 4 + 3] = (unsigned char)(fminf(fmaxf(h, 0.0f), 1.0f) * 255.0f + 0.5f);
    }
    free(hr); free(hi); free(xr); free(xi); free(zr); free(zi);
    return out;
}
/* exposed for tests/tools: writes N*N*4 bytes, returns N (0 on failure); caller frees */
unsigned char *g3d_water_detail_pixels(int *n) {
    unsigned char *p = wd_build();
    if (n) *n = p ? WD_N : 0;
    return p;
}
/* ---- Water styles ------------------------------------------------------------------------------------------
   Up to WS_MAX looks for water (colour/absorption, roughness, foam, ripple strength and scale, detail texture).
   Style 0 is the default one that g3d_water_render_set_optics / set_detail edit. Each pixel is given weights:
     - from zones painted over the field (two RGBA8 maps = one weight channel per style, so linear filtering
       blends their borders for free), and where no zone covers it,
     - from its class: sea (the open water at sea level), lake (still inland water) or river (inland water that
       runs, faded in by the speed of the current, so one channel can go from pool to rapid).
   With a single style in use none of this costs anything in the shader. */
#define WS_MAX 8
#define WS_ZONES 64
#define WS_ZMAP 256
typedef struct {
    int used;
    float absorb[3], scatter[3], rough, foam, ripple, scale;
    int layer;                       /* detail layer: 0 = generated */
} WStyle;
typedef struct { int style; int rect; float x0, z0, x1, z1, feather; } WZone;
static WStyle ws_style[WS_MAX] = { { 1, {0}, {0}, 0, 0, 1.0f, 1.0f, 0 } };
static int ws_class[3];              /* sea, lake, river */
static WZone ws_zone[WS_ZONES];
static int ws_nzones;
static unsigned char *ws_layer_px[WS_MAX];   /* CPU copies of the custom detail layers (WD_N^2 RGBA) */
static int ws_nlayers = 1;

static int ws_valid(int s) { return s >= 0 && s < WS_MAX && ws_style[s].used; }
static int ws_count(void) { int n = 1; for (int i = 1; i < WS_MAX; i++) if (ws_style[i].used) n = i + 1; return n; }

int g3d_water_style_create(void) {
    for (int i = 1; i < WS_MAX; i++) if (!ws_style[i].used) {
        WStyle *w = &ws_style[i];
        memcpy(w->absorb, R.absorb, sizeof w->absorb); memcpy(w->scatter, R.scatter, sizeof w->scatter);
        w->rough = R.rough; w->foam = R.foam; w->ripple = ws_style[0].ripple; w->scale = ws_style[0].scale;
        w->layer = ws_style[0].layer; w->used = 1;
        return i;
    }
    return -1;
}
void g3d_water_style_destroy(int s) {
    if (s <= 0 || s >= WS_MAX) return;
    ws_style[s].used = 0;
    for (int k = 0; k < 3; k++) if (ws_class[k] == s) ws_class[k] = 0;
    int j = 0;
    for (int i = 0; i < ws_nzones; i++) if (ws_zone[i].style != s) ws_zone[j++] = ws_zone[i];
    if (j != ws_nzones) { ws_nzones = j; R.zone_rev++; }
}
int g3d_water_style_set_optics(int s, float ar, float ag, float ab, float sr, float sg, float sb, float roughness) {
    if (!ws_valid(s)) return 0;
    if (s == 0) { g3d_water_render_set_optics(ar, ag, ab, sr, sg, sb, roughness, R.opacity); return 1; }
    WStyle *w = &ws_style[s];
    w->absorb[0] = ar < 0.0f ? 0.0f : ar; w->absorb[1] = ag < 0.0f ? 0.0f : ag; w->absorb[2] = ab < 0.0f ? 0.0f : ab;
    w->scatter[0] = sr; w->scatter[1] = sg; w->scatter[2] = sb;
    w->rough = roughness < 0.001f ? 0.001f : roughness;
    return 1;
}
int g3d_water_style_set_foam(int s, float foam) {
    if (!ws_valid(s)) return 0;
    if (s == 0) R.foam = foam < 0.0f ? 0.0f : foam; else ws_style[s].foam = foam < 0.0f ? 0.0f : foam;
    return 1;
}
int g3d_water_style_set_ripples(int s, float strength, float scale) {
    if (!ws_valid(s)) return 0;
    ws_style[s].ripple = strength < 0.0f ? 0.0f : strength;
    ws_style[s].scale = scale < 0.05f ? 0.05f : scale;
    return 1;
}
int g3d_water_style_set_classes(int sea, int lake, int river) {
    if (!ws_valid(sea) || !ws_valid(lake) || !ws_valid(river)) return 0;
    ws_class[0] = sea; ws_class[1] = lake; ws_class[2] = river;
    return 1;
}
static int ws_add_zone(int s, int rect, float x0, float z0, float x1, float z1, float feather) {
    if (!ws_valid(s) || ws_nzones >= WS_ZONES) return 0;
    WZone *z = &ws_zone[ws_nzones++];
    z->style = s; z->rect = rect; z->x0 = x0; z->z0 = z0; z->x1 = x1; z->z1 = z1; z->feather = feather < 0.0f ? 0.0f : feather;
    R.zone_rev++;
    return 1;
}
int g3d_water_style_zone(int s, float x, float z, float radius, float feather) {
    return ws_add_zone(s, 0, x, z, radius < 0.0f ? 0.0f : radius, 0.0f, feather);
}
int g3d_water_style_zone_rect(int s, float x0, float z0, float x1, float z1, float feather) {
    return ws_add_zone(s, 1, fminf(x0, x1), fminf(z0, z1), fmaxf(x0, x1), fmaxf(z0, z1), feather);
}
void g3d_water_style_clear_zones(void) { if (ws_nzones) { ws_nzones = 0; R.zone_rev++; } }

/* A custom detail layer from the user's images. `normal_png`: a tangent-space normal map (any size, it must tile;
   u = world X, v = world Z); `foam_png`: grey foam pattern, white foams first. Either may be NULL/"" to keep the
   generated one. The normal map's strength is normalised (its own steepness does not matter: set_ripples does). */
static SDL_Surface *ws_load_rgba(const char *path) {
    if (!path || !*path) return NULL;
    SDL_Surface *s = IMG_Load(path);
    if (!s) { g3d_log(G3D_LOG_WARN, "water style: cannot load '%s': %s\n", path, IMG_GetError()); return NULL; }
    SDL_Surface *c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(s);
    return c;
}
static void ws_sample(SDL_Surface *s, float u, float v, float out[4]) {   /* bilinear, wrapping */
    int W = s->w, H = s->h;
    float x = u * W - 0.5f, y = v * H - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    const unsigned char *px = (const unsigned char *)s->pixels;
    for (int c = 0; c < 4; c++) out[c] = 0.0f;
    for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) {
        int xx = ((x0 + i) % W + W) % W, yy = ((y0 + j) % H + H) % H;
        float w = (i ? fx : 1.0f - fx) * (j ? fy : 1.0f - fy);
        const unsigned char *p = px + (size_t)yy * s->pitch + (size_t)xx * 4;
        for (int c = 0; c < 4; c++) out[c] += w * p[c] / 255.0f;
    }
}
int g3d_water_style_set_texture(int s, const char *normal_png, const char *foam_png) {
    if (!ws_valid(s)) return 0;
    int has_n = normal_png && *normal_png, has_f = foam_png && *foam_png;
    if (!has_n && !has_f) { ws_style[s].layer = 0; R.detail_rev++; return 1; }
    SDL_Surface *ns = ws_load_rgba(normal_png), *fs = ws_load_rgba(foam_png);
    if ((has_n && !ns) || (has_f && !fs)) { if (ns) SDL_FreeSurface(ns); if (fs) SDL_FreeSurface(fs); return 0; }
    int n = 0;
    unsigned char *gen = g3d_water_detail_pixels(&n);       /* what is not given comes from the generated layer */
    if (!gen) { if (ns) SDL_FreeSurface(ns); if (fs) SDL_FreeSurface(fs); return 0; }
    if (ns) {
        float *sl = (float *)malloc((size_t)n * n * 2 * sizeof(float));
        if (sl) {
            double var = 0.0;
            for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
                float c[4]; ws_sample(ns, (x + 0.5f) / n, (y + 0.5f) / n, c);
                float nx = c[0] * 2.0f - 1.0f, ny = c[1] * 2.0f - 1.0f, nz = fmaxf(c[2] * 2.0f - 1.0f, 0.15f);
                float sx = -nx / nz, sz = -ny / nz;
                sl[((size_t)y * n + x) * 2] = sx; sl[((size_t)y * n + x) * 2 + 1] = sz;
                var += sx * sx + sz * sz;
            }
            float k = (float)(0.14 / sqrt(var / (2.0 * n * n) + 1e-12));   /* one sigma of slope = 0.14, as generated */
            for (size_t i = 0; i < (size_t)n * n; i++) {
                float a = 0.5f + sl[i * 2] * k, b = 0.5f + sl[i * 2 + 1] * k;
                gen[i * 4 + 0] = (unsigned char)(fminf(fmaxf(a, 0.0f), 1.0f) * 255.0f + 0.5f);
                gen[i * 4 + 1] = (unsigned char)(fminf(fmaxf(b, 0.0f), 1.0f) * 255.0f + 0.5f);
                gen[i * 4 + 3] = 128;
            }
            free(sl);
        }
        SDL_FreeSurface(ns);
    }
    if (fs) {
        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
            float c[4]; ws_sample(fs, (x + 0.5f) / n, (y + 0.5f) / n, c);
            float l = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
            gen[((size_t)y * n + x) * 4 + 2] = (unsigned char)(fminf(fmaxf(l, 0.0f), 1.0f) * 255.0f + 0.5f);
        }
        SDL_FreeSurface(fs);
    }
    int layer = ws_style[s].layer;
    if (layer <= 0) {                                       /* a free layer, or a fresh one */
        int used[WS_MAX] = {0};
        for (int i = 0; i < WS_MAX; i++) if (ws_style[i].used && ws_style[i].layer > 0) used[ws_style[i].layer] = 1;
        for (layer = 1; layer < WS_MAX && used[layer]; layer++) ;
        if (layer >= WS_MAX) { free(gen); return 0; }
    }
    free(ws_layer_px[layer]);
    ws_layer_px[layer] = gen;
    ws_style[s].layer = layer;
    if (layer + 1 > ws_nlayers) ws_nlayers = layer + 1;
    R.detail_rev++;
    return 1;
}

static int wr_ensure_detail_texture(void) {
    if (R.detail_failed) return 0;
    if (R.detail_rt && R.detail_built_rev == R.detail_rev) return 1;
    int layers = ws_nlayers < 2 ? 2 : ws_nlayers;            /* an array needs >1 layer to be an array */
    if (R.detail_rt && R.detail_layers != layers) { rhi_texture_destroy(R.detail_rt); R.detail_rt = NULL; }
    if (!R.detail_rt) {
        rhi_texture_desc d = {0};
        d.format = RHI_FMT_RGBA8; d.width = d.height = WD_N; d.mip_levels = 0; d.layers = (uint32_t)layers;
        d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR; d.sampler.mip_mode = RHI_MIP_LINEAR;
        d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_REPEAT;
        R.detail_rt = rhi_texture_create(&d);
        if (!R.detail_rt) { R.detail_failed = 1; return 0; }
        R.detail_layers = layers;
        if (!ws_layer_px[0]) ws_layer_px[0] = wd_build();
        if (!ws_layer_px[0]) { R.detail_failed = 1; return 0; }
    }
    for (int l = 0; l < layers; l++)
        rhi_texture_update(R.detail_rt, 0, (uint32_t)l, 0, 0, WD_N, WD_N, ws_layer_px[l] ? ws_layer_px[l] : ws_layer_px[0]);
    rhi_texture_generate_mips(R.detail_rt);
    R.detail_built_rev = R.detail_rev;
    return 1;
}

/* Rasterise the zones into the two weight maps (WS_ZMAP^2 over the field, centred on the origin). */
static int wr_ensure_zone_maps(float fsize) {
    if (!ws_nzones) return 0;
    if (R.zone_rt[0] && R.zone_built_rev == R.zone_rev && R.zone_built_size == fsize) return 1;
    if (!R.zone_rt[0]) {
        for (int k = 0; k < 2; k++) {
            rhi_texture_desc d = {0};
            d.format = RHI_FMT_RGBA8; d.width = d.height = WS_ZMAP; d.mip_levels = 1;
            d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR; d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP;
            R.zone_rt[k] = rhi_texture_create(&d);
            if (!R.zone_rt[k]) return 0;
        }
    }
    unsigned char *m = (unsigned char *)calloc((size_t)WS_ZMAP * WS_ZMAP * 8, 1);
    if (!m) return 0;
    float cell = fsize / WS_ZMAP;
    for (int y = 0; y < WS_ZMAP; y++) for (int x = 0; x < WS_ZMAP; x++) {
        float wx = -fsize * 0.5f + (x + 0.5f) * cell, wz = -fsize * 0.5f + (y + 0.5f) * cell;
        float w[WS_MAX] = {0};
        for (int i = 0; i < ws_nzones; i++) {                /* later zones paint over earlier ones */
            const WZone *z = &ws_zone[i];
            float d;                                          /* signed distance outside the shape */
            if (z->rect) {
                float dx = fmaxf(z->x0 - wx, wx - z->x1), dz = fmaxf(z->z0 - wz, wz - z->z1);
                d = fmaxf(dx, dz);
            } else d = sqrtf((wx - z->x0) * (wx - z->x0) + (wz - z->z0) * (wz - z->z0)) - z->x1;
            float f = z->feather > 0.0f ? 1.0f - fminf(fmaxf((d + z->feather) / (2.0f * z->feather), 0.0f), 1.0f)
                                        : (d <= 0.0f ? 1.0f : 0.0f);
            f = f * f * (3.0f - 2.0f * f);
            if (f <= 0.0f) continue;
            for (int k = 0; k < WS_MAX; k++) w[k] *= 1.0f - f;
            w[z->style] += f;
        }
        size_t o = ((size_t)y * WS_ZMAP + x) * 4;
        for (int k = 0; k < 4; k++) {
            m[o + k] = (unsigned char)(fminf(w[k], 1.0f) * 255.0f + 0.5f);
            m[(size_t)WS_ZMAP * WS_ZMAP * 4 + o + k] = (unsigned char)(fminf(w[k + 4], 1.0f) * 255.0f + 0.5f);
        }
    }
    rhi_texture_upload_level(R.zone_rt[0], 0, WS_ZMAP, WS_ZMAP, m, (size_t)WS_ZMAP * WS_ZMAP * 4);
    rhi_texture_upload_level(R.zone_rt[1], 0, WS_ZMAP, WS_ZMAP, m + (size_t)WS_ZMAP * WS_ZMAP * 4, (size_t)WS_ZMAP * WS_ZMAP * 4);
    free(m);
    R.zone_built_rev = R.zone_rev; R.zone_built_size = fsize;
    return 1;
}

static int wr_ensure_foam_textures(int S) {
    if (R.foam_tex[0] && R.foam_side == S) return 1;
    if (R.foam_tex[0]) { rhi_texture_destroy(R.foam_rt[0]); rhi_texture_destroy(R.foam_rt[1]); R.foam_rt[0] = R.foam_rt[1] = NULL; R.foam_tex[0] = R.foam_tex[1] = 0; }

    float *zero = (float *)calloc((size_t)S * S, sizeof(float));
    if (!zero) return 0;
    for (int k = 0; k < 2; k++) {
        rhi_texture_desc fd = {0};
        fd.format = RHI_FMT_R16F; fd.width = fd.height = (uint32_t)S; fd.mip_levels = 1; fd.storage = 1;
        fd.sampler.min_filter = fd.sampler.mag_filter = RHI_FILTER_LINEAR; fd.sampler.wrap_u = fd.sampler.wrap_v = RHI_WRAP_CLAMP;
        R.foam_rt[k] = rhi_texture_create(&fd);
        rhi_texture_update(R.foam_rt[k], 0, 0, 0, 0, (uint32_t)S, (uint32_t)S, zero);
        R.foam_tex[k] = rhi_gl_texture_id(R.foam_rt[k]);
    }
    free(zero);
    R.foam_side = S;
    R.foam_cur = 0;
    return 1;
}

/* Must run BEFORE the surface program is bound: it binds programs of its own,
   and uniforms set afterwards would land on the wrong one. */
static void wr_foam_update(float t) {
    int S = g3d_waterfield_side();
    if (S < 2) return;
    if (!wr_ensure_foam_textures(S)) return;

    const G3DGLCaps *c = g3d_glcaps();
    if (!c->compute || R.foam_failed) return;

    if (!R.foam_prog) {
        /* Compute needs its own #version -- the surface preamble may say 330. */
        char pre[320];
        wr_preamble(pre, sizeof(pre), 0, 0);
        const char *nl = strchr(pre, '\n');
        char comp[400];
        snprintf(comp, sizeof(comp), "%s%s",
                 c->es ? "#version 310 es\nprecision highp float;\n"
                         "precision highp sampler2D;\nprecision highp image2D;\n"
                       : "#version 430 core\n",
                 nl ? nl + 1 : "");
        char *src = wr_concat(comp, g3d_water_glsl_common, g3d_water_glsl_foam_comp);
        if (src) R.foam_prog = g3d_shader_create_compute(src);
        free(src);
        if (!R.foam_prog) {
            g3d_log(G3D_LOG_WARN, "persistent foam unavailable, using instantaneous foam\n");
            R.foam_failed = 1;
            return;
        }
    }

    /* Real seconds, clamped: a long stall must not teleport the foam across the
       map, and a paused editor must not decay it to nothing in one step. */
    float dt = (R.foam_last_t > 0.0f) ? (t - R.foam_last_t) : 0.016f;
    R.foam_last_t = t;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    if (dt <= 0.0f) return;

    int nxt = R.foam_cur ^ 1;
    G3DShaderProgram *sh = R.foam_prog;
    g3d_shader_use(sh);
    g3d_shader_set_int(sh, "uN", S);
    g3d_shader_set_float(sh, "uDt", dt);
    g3d_shader_set_float(sh, "uDecay", R.foam_decay);
    g3d_shader_set_float(sh, "uRiverFoam", R.river_foam);
    g3d_shader_set_float(sh, "uTime", t);
    g3d_shader_set_float(sh, "uSurfAmount", R.surf_amount);
    g3d_shader_set_float(sh, "uSurfFreq", R.surf_freq);
    g3d_shader_set_float(sh, "uSurfSpeed", R.surf_speed);
    g3d_shader_set_float(sh, "uSurfHeight", R.surf_height);
    g3d_shader_set_vec2(sh, "uSurfDir", R.surf_dir_x, R.surf_dir_z);
    float ffsize = g3d_waterfield_world_size();
    g3d_shader_set_vec4(sh, "uFieldOriginSize",
                        vec4_make(-ffsize * 0.5f, -ffsize * 0.5f, ffsize, ffsize));

    rhi_texture_bind(R.field_rt, 0);
    g3d_shader_set_int(sh, "uFieldTex", 0);
    rhi_texture_bind(R.foam_rt[R.foam_cur], 1);
    g3d_shader_set_int(sh, "uFoamPrev", 1);
    rhi_texture_bind_image(R.foam_rt[nxt], 0, RHI_ACCESS_WRITE, 0, 0);

    g3d_shader_dispatch(sh, (S + 15) / 16, (S + 15) / 16, 1);
    g3d_shader_image_barrier();

    glActiveTexture(GL_TEXTURE0);
    R.foam_cur = nxt;
}

int g3d_water_render_foam_readback(float *out, int *side) {
#ifdef __ANDROID__
    (void)out; (void)side; return 0;     /* GLES has no glGetTexImage (only the tests read the foam back) */
#else
    if (!out || !R.foam_tex[0] || R.foam_side < 2) return 0;
    if (side) *side = R.foam_side;
    glBindTexture(GL_TEXTURE_2D, R.foam_tex[R.foam_cur]);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RED, GL_FLOAT, out);
    glBindTexture(GL_TEXTURE_2D, 0);
    return 1;
#endif
}

/* MANUAL WATER VOLUMES (g3d_water_volume_add): boxes of water the field does not know about -- the tank of an
   underground aquarium, an indoor pool --. Inside, the camera looks submerged (wobble and tint) and
   caustics light whatever is in them as if their lid were the surface. Two at most in the caustics
   (separate uniforms: uniform arrays do not go through Vulkan's reflection). */
#define WR_VOL_MAX 2
static struct { float x0, z0, x1, z1, top, bot, caus, post, tint[3]; } g_wvol[WR_VOL_MAX];
static int g_wvol_n = 0;
int g3d_water_render_volume_add(float x0, float z0, float x1, float z1, float top, float bot,
                                float caustics, float wobble, float r, float g, float b) {
    if (g_wvol_n >= WR_VOL_MAX) return -1;
    g_wvol[g_wvol_n].x0 = fminf(x0, x1); g_wvol[g_wvol_n].x1 = fmaxf(x0, x1);
    g_wvol[g_wvol_n].z0 = fminf(z0, z1); g_wvol[g_wvol_n].z1 = fmaxf(z0, z1);
    g_wvol[g_wvol_n].top = fmaxf(top, bot); g_wvol[g_wvol_n].bot = fminf(top, bot);
    g_wvol[g_wvol_n].caus = caustics; g_wvol[g_wvol_n].post = wobble;
    g_wvol[g_wvol_n].tint[0] = r; g_wvol[g_wvol_n].tint[1] = g; g_wvol[g_wvol_n].tint[2] = b;
    return ++g_wvol_n;
}
void g3d_water_render_volume_clear(void) { g_wvol_n = 0; }
int g3d_water_render_volume_at(float x, float y, float z, float *tint, float *wobble) {
    for (int i = 0; i < g_wvol_n; i++) {
        if (x > g_wvol[i].x0 && x < g_wvol[i].x1 && z > g_wvol[i].z0 && z < g_wvol[i].z1 &&
            y < g_wvol[i].top && y > g_wvol[i].bot) {
            if (tint) { tint[0] = g_wvol[i].tint[0]; tint[1] = g_wvol[i].tint[1]; tint[2] = g_wvol[i].tint[2]; }
            if (wobble) *wobble = g_wvol[i].post;
            return 1;
        }
    }
    return 0;
}

static void wr_caustics(G3DCamera *camera, Mat4 view, Mat4 proj, Mat4 invvp,
                        float t, int flip_y) {
    if (R.caustics <= 0.0f || R.caustics_failed) return;
    unsigned int dep = g3d_renderer_scene_depth_texture();
    if (!dep) return;

    if (!R.caustics_prog) {
        char pv[320], pf[320];
        wr_preamble(pv, sizeof(pv), 0, 0);
        wr_preamble(pf, sizeof(pf), 0, 1);
        char *v = wr_concat(pv, g3d_water_glsl_common, g3d_water_glsl_caustics_vert);
        char *f = wr_concat(pf, g3d_water_glsl_common, g3d_water_glsl_caustics_frag);
        if (v && f) R.caustics_prog = g3d_shader_create(v, f);
        free(v); free(f);
        if (!R.caustics_prog) { R.caustics_failed = 1; return; }
        R.caustics_geo = rhi_geometry_create_empty();   /* vertices are generated by the shader */
    }

    G3DShaderProgram *sh = R.caustics_prog;
    g3d_shader_use(sh);
    g3d_shader_set_mat4(sh, "uInvViewProj", invvp);
    g3d_shader_set_vec3(sh, "uCameraPos", camera->position);
    g3d_shader_set_float(sh, "uTime", t);
    g3d_shader_set_float(sh, "uStrength", R.caustics);
    g3d_shader_set_float(sh, "uFlipY", flip_y ? 1.0f : 0.0f);
    g3d_shader_set_vec3(sh, "uAbsorption", vec3_make(R.absorb[0], R.absorb[1], R.absorb[2]));

    float fsize = g3d_waterfield_world_size();
    g3d_shader_set_vec4(sh, "uFieldOriginSize",
                        vec4_make(-fsize * 0.5f, -fsize * 0.5f, fsize, fsize));
    g3d_shader_set_float(sh, "uSeaLevel", g3d_waterfield_get_sea_level());
    g3d_shader_set_int(sh, "uVolN", g_wvol_n);
    for (int i = 0; i < WR_VOL_MAX; i++) {
        int k = i < g_wvol_n ? i : 0;
        g3d_shader_set_vec4(sh, i ? "uVol1" : "uVol0", vec4_make(g_wvol[k].x0, g_wvol[k].z0, g_wvol[k].x1, g_wvol[k].z1));
        g3d_shader_set_vec4(sh, i ? "uVolY1" : "uVolY0", vec4_make(g_wvol[k].top, g_wvol[k].bot, g_wvol[k].caus, 0.0f));
    }

    {
        float sd[3] = { 0 }, sc[3] = { 0 };
        g3d_sky_get_sun(sd, sc);
        float slen = sd[0]*sd[0] + sd[1]*sd[1] + sd[2]*sd[2];
        if (slen < 1e-6f) { sd[0] = 0.35f; sd[1] = 0.82f; sd[2] = 0.45f; slen = 1.0f; }
        float inv = 1.0f / sqrtf(sd[0]*sd[0] + sd[1]*sd[1] + sd[2]*sd[2]);
        if (sc[0] + sc[1] + sc[2] < 1e-4f) { sc[0] = 1.0f; sc[1] = 0.97f; sc[2] = 0.92f; }
        g3d_shader_set_vec3(sh, "uSunDir", vec3_make(sd[0]*inv, sd[1]*inv, sd[2]*inv));
        g3d_shader_set_vec3(sh, "uSunColor", vec3_make(sc[0], sc[1], sc[2]));
    }

    rhi_texture_bind(R.field_rt, 0);
    g3d_shader_set_int(sh, "uFieldTex", 0);
    g3d_renderer_bind_scene_depth(2);
    g3d_shader_set_int(sh, "uDepthTex", 2);
    if (g3d_renderer_scene_texture()) {
        g3d_renderer_bind_scene(1);
        g3d_shader_set_int(sh, "uSceneTex", 1);
        g3d_shader_set_int(sh, "uHasScene", 1);
    } else {
        g3d_shader_set_int(sh, "uHasScene", 0);
    }
    if (g3d_water_spectrum_ready()) {
        g3d_water_spectrum_bind(3, 4);
        g3d_shader_set_int(sh, "uDisplacement", 3);
        g3d_shader_set_int(sh, "uDerivative", 4);
        float tiles[G3D_WATER_CASCADES];
        g3d_water_spectrum_tile_sizes(tiles);
        g3d_shader_set_vec4(sh, "uTileSizes",
                            vec4_make(tiles[0], tiles[1], tiles[2], 0.0f));
        g3d_shader_set_float(sh, "uSpectrumScale", R.spectrum_scale);
    }

    /* Light is added, never removed: caustics brighten, they do not tint. */
    rhi_set_blend(RHI_BLEND_ONE_ONE);
    rhi_set_depth_test(0);
    rhi_set_depth_write(0);
    rhi_draw(R.caustics_geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();
    /* Hand the state back exactly as it was found. Leaving the depth mask off
       silently breaks every later pass that wants to write depth -- including
       the next frame's glClear, which honours the write mask. */
    rhi_set_depth_test(1);
    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_ALPHA);
    glActiveTexture(GL_TEXTURE0);
    (void)view; (void)proj;
}


/* Volumetric underwater. Only while the camera itself is submerged: above the
   surface the water shader has already absorbed everything seen through it, and
   running both would apply the same extinction twice. */
static void wr_underwater(G3DCamera *camera, Mat4 invvp, float t, int flip_y) {
    if (R.under_failed || !g3d_waterfield_active()) return;
    float lvl = g3d_waterfield_level_at(camera->position.x, camera->position.z);
    if (lvl < G3D_NO_WATER_TEST || camera->position.y >= lvl) return;
    unsigned int dep = g3d_renderer_scene_depth_texture();
    if (!dep) return;

    if (!R.under_prog) {
        char pv[320], pf[320];
        wr_preamble(pv, sizeof(pv), 0, 0);
        wr_preamble(pf, sizeof(pf), 0, 1);
        char *v = wr_concat(pv, g3d_water_glsl_common, g3d_water_glsl_caustics_vert);
        char *f = wr_concat(pf, g3d_water_glsl_common, g3d_water_glsl_underwater_frag);
        if (v && f) R.under_prog = g3d_shader_create(v, f);
        free(v); free(f);
        if (!R.under_prog) { R.under_failed = 1; return; }
        if (!R.caustics_geo) R.caustics_geo = rhi_geometry_create_empty();
    }

    G3DShaderProgram *sh = R.under_prog;
    g3d_shader_use(sh);
    g3d_shader_set_mat4(sh, "uInvViewProj", invvp);
    g3d_shader_set_vec3(sh, "uCameraPos", camera->position);
    g3d_shader_set_float(sh, "uTime", t);
    g3d_shader_set_float(sh, "uFlipY", flip_y ? 1.0f : 0.0f);
    g3d_shader_set_float(sh, "uVisibility", R.under_visibility);
    g3d_shader_set_float(sh, "uShafts", R.under_shafts);
    g3d_shader_set_vec3(sh, "uAbsorption", vec3_make(R.absorb[0], R.absorb[1], R.absorb[2]));
    g3d_shader_set_vec3(sh, "uScatterColor", vec3_make(R.scatter[0], R.scatter[1], R.scatter[2]));
    {
        float sd[3] = { 0 }, sc[3] = { 0 };
        g3d_sky_get_sun(sd, sc);
        float sl = sd[0]*sd[0] + sd[1]*sd[1] + sd[2]*sd[2];
        if (sl < 1e-6f) { sd[0] = 0.35f; sd[1] = 0.82f; sd[2] = 0.45f; }
        float inv = 1.0f / sqrtf(sd[0]*sd[0] + sd[1]*sd[1] + sd[2]*sd[2]);
        if (sc[0] + sc[1] + sc[2] < 1e-4f) { sc[0] = 1.0f; sc[1] = 0.97f; sc[2] = 0.92f; }
        g3d_shader_set_vec3(sh, "uSunDir", vec3_make(sd[0]*inv, sd[1]*inv, sd[2]*inv));
        g3d_shader_set_vec3(sh, "uSunColor", vec3_make(sc[0], sc[1], sc[2]));
    }
    g3d_renderer_bind_scene_depth(2);
    g3d_shader_set_int(sh, "uDepthTex", 2);
    float fsize = g3d_waterfield_world_size();
    g3d_shader_set_vec4(sh, "uFieldOriginSize",
                        vec4_make(-fsize * 0.5f, -fsize * 0.5f, fsize, fsize));
    g3d_shader_set_float(sh, "uSeaLevel", g3d_waterfield_get_sea_level());
    rhi_texture_bind(R.field_rt, 0);
    g3d_shader_set_int(sh, "uFieldTex", 0);

    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_test(0);
    rhi_set_depth_write(0);
    rhi_draw(R.caustics_geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();
    rhi_set_depth_test(1);
    rhi_set_depth_write(1);
    glActiveTexture(GL_TEXTURE0);
}


/* The swash sheet running up the sand. Screen space for the same reason the
   caustics are: the water surface does not exist over dry ground, so the only
   way to put water there is to work from what the depth buffer already drew. */
static void wr_swash(G3DCamera *camera, Mat4 invvp, float t, int flip_y) {
    if (R.swash_failed || R.surf_amount <= 0.0f || R.surf_runup <= 0.0f) return;
    if (!g3d_waterfield_active()) return;
    unsigned int dep = g3d_renderer_scene_depth_texture();
    if (!dep) return;

    if (!R.swash_prog) {
        char pv[320], pf[320];
        wr_preamble(pv, sizeof(pv), 0, 0);
        wr_preamble(pf, sizeof(pf), 0, 1);
        char *v = wr_concat(pv, g3d_water_glsl_common, g3d_water_glsl_caustics_vert);
        char *f = wr_concat(pf, g3d_water_glsl_common, g3d_water_glsl_swash_frag);
        if (v && f) R.swash_prog = g3d_shader_create(v, f);
        free(v); free(f);
        if (!R.swash_prog) { R.swash_failed = 1; return; }
        if (!R.caustics_geo) R.caustics_geo = rhi_geometry_create_empty();
    }

    G3DShaderProgram *sh = R.swash_prog;
    g3d_shader_use(sh);
    g3d_shader_set_mat4(sh, "uInvViewProj", invvp);
    g3d_shader_set_vec3(sh, "uCameraPos", camera->position);
    g3d_shader_set_float(sh, "uTime", t);
    g3d_shader_set_float(sh, "uFlipY", flip_y ? 1.0f : 0.0f);
    g3d_shader_set_float(sh, "uSurfAmount", R.surf_amount);
    g3d_shader_set_float(sh, "uSurfFreq", R.surf_freq);
    g3d_shader_set_float(sh, "uSurfSpeed", R.surf_speed);
    g3d_shader_set_float(sh, "uSurfRunup", R.surf_runup);
    g3d_shader_set_float(sh, "uSurfHeight", R.surf_height);
    g3d_shader_set_vec2(sh, "uSurfDir", R.surf_dir_x, R.surf_dir_z);
    {
        float sd[3] = { 0 }, sc[3] = { 0 }, amb[3] = { 0 };
        g3d_sky_get_sun(sd, sc);
        g3d_sky_get_ambient(amb);
        if (sc[0] + sc[1] + sc[2] < 1e-4f) { sc[0] = 1.0f; sc[1] = 0.97f; sc[2] = 0.92f; }
        if (amb[0] + amb[1] + amb[2] < 1e-4f) { amb[0] = 0.22f; amb[1] = 0.27f; amb[2] = 0.33f; }
        g3d_shader_set_vec3(sh, "uSunColor", vec3_make(sc[0], sc[1], sc[2]));
        g3d_shader_set_vec3(sh, "uAmbient", vec3_make(amb[0], amb[1], amb[2]));
    }
    float fsize = g3d_waterfield_world_size();
    g3d_shader_set_vec4(sh, "uFieldOriginSize",
                        vec4_make(-fsize * 0.5f, -fsize * 0.5f, fsize, fsize));
    g3d_shader_set_float(sh, "uSeaLevel", g3d_waterfield_get_sea_level());
    rhi_texture_bind(R.field_rt, 0);
    g3d_shader_set_int(sh, "uFieldTex", 0);
    g3d_renderer_bind_scene_depth(2);
    g3d_shader_set_int(sh, "uDepthTex", 2);

    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_test(0);
    rhi_set_depth_write(0);
    rhi_draw(R.caustics_geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();
    rhi_set_depth_test(1);
    rhi_set_depth_write(1);
    glActiveTexture(GL_TEXTURE0);
}

/* --------------------------------------------------------------------------
   Render
   -------------------------------------------------------------------------- */

/* The wake (libmod_3d_water_wake.c): its texture (height, foam per cell) and the fine mesh that draws it, a 0..1
   grid that the vertex shader scales to the zone (uGridXform). */
static int wr_wake_prepare(void) {
    float ox, oz, size; int n;
    if (!g3d_water_wake_layout(&ox, &oz, &size, &n)) return 0;
    if (!R.wake_rt || R.wake_n != n) {
        if (R.wake_rt) rhi_texture_destroy(R.wake_rt);
        rhi_texture_desc d = {0};
        d.format = RHI_FMT_RG16F; d.width = d.height = (uint32_t)n; d.mip_levels = 1;
        d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR; d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP;
        R.wake_rt = rhi_texture_create(&d);
        R.wake_n = n; R.wake_rev = 0;
        if (!R.wake_rt) return 0;
    }
    unsigned int rev;
    const float *tx = g3d_water_wake_texels(&rev);
    if (tx && rev != R.wake_rev) {
        rhi_texture_update(R.wake_rt, 0, 0, 0, 0, (uint32_t)n, (uint32_t)n, tx);
        R.wake_rev = rev;
    }
    int res = n > 512 ? 512 : n;
    if (!R.wgeo || R.wgeo_res != res) {
        int vs = res + 1;
        float *v = (float *)malloc((size_t)vs * vs * 3 * sizeof(float));
        unsigned int *ix = (unsigned int *)malloc((size_t)res * res * 6 * sizeof(unsigned int));
        if (!v || !ix) { free(v); free(ix); return 0; }
        for (int j = 0; j < vs; j++)
            for (int i = 0; i < vs; i++) {
                float *q = &v[(j * vs + i) * 3];
                q[0] = (float)i / res; q[1] = 0.0f; q[2] = (float)j / res;
            }
        int k = 0;
        for (int j = 0; j < res; j++)
            for (int i = 0; i < res; i++) {
                unsigned int a = (unsigned int)(j * vs + i), b = a + 1, d = a + (unsigned int)vs, e = d + 1;
                ix[k++] = a; ix[k++] = d; ix[k++] = b; ix[k++] = b; ix[k++] = d; ix[k++] = e;
            }
        rhi_geometry_destroy(R.wgeo); rhi_buffer_destroy(R.wvb); rhi_buffer_destroy(R.wib);
        rhi_vertex_layout lay = {0};
        lay.stride = 3 * sizeof(float); lay.attr_count = 1;
        lay.attrs[0].location = 0; lay.attrs[0].components = 3; lay.attrs[0].type = RHI_ATTR_FLOAT;
        R.wvb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, (size_t)vs * vs * 3 * sizeof(float), v);
        R.wib = rhi_buffer_create(RHI_BUFFER_INDEX, RHI_USAGE_STATIC, (size_t)k * sizeof(unsigned int), ix);
        R.wgeo = rhi_geometry_create(&lay, R.wvb, R.wib, RHI_INDEX_U32);
        free(v); free(ix);
        R.wgeo_res = res; R.wgeo_count = k;
    }
    return R.wgeo != NULL;
}

void g3d_water_render(G3DCamera *camera, int flip_y) {
    if (!camera || R.failed) return;
    if (!g3d_waterfield_active()) return;

    if (!R.inited) {
        if (g3d_dev_cfg_pub("nospectrum", 0)) R.want_spectrum = 0;
        /* Spectral waves where the hardware can run them. This must happen
           BEFORE the shaders are built, because whether the spectrum exists is
           compiled into them as WATER_SPECTRUM. */
        if (R.want_spectrum && g3d_glcaps()->compute && !g3d_water_spectrum_ready())
#ifdef __PROSPERO__
            g3d_water_spectrum_init(g3d_dev_cfg_pub("water_fft", 128));   /* 4x less FFT work than 256 */
#else
            g3d_water_spectrum_init(g3d_dev_cfg_pub("water_fft", 256));
#endif

        if (!wr_build_shaders()) {
            g3d_log(G3D_LOG_ERROR, "water shader build failed; water disabled\n");
            R.failed = 1;
            return;
        }
        R.inited = 1;
        g3d_log(G3D_LOG_INFO, "water renderer ready (tier=%s, %s grid)\n",
               g3d_tier_name(g3d_glcaps()->tier),
               R.use_tess ? "tessellated" : "flat");
    }
    if (!wr_ensure_field_texture()) return;
    /* With a wake it is drawn without tessellation: sea patches are hundreds of meters wide and their waves would not
       match the wake's fine mesh; the flat grid has 5 m squares around the camera and blends with it. */
    int wake = g3d_water_wake_active() && R.prog_flat && wr_wake_prepare();
    int tess = R.use_tess && !wake;

    /* The grid spans the terrain, or further out when a sea is set, so the
       ocean reaches past the shore instead of stopping at the map edge. */
    float fsize = g3d_waterfield_world_size();
    float sea = g3d_waterfield_get_sea_level();
    float extent = (sea > G3D_NO_WATER_TEST) ? fsize * R.sea_extent : fsize;
    int res = tess ? WR_PATCHES_TESS : WR_PATCHES_FLAT;
    if (!R.geo || R.grid_extent != extent || R.grid_res != res || R.grid_tess != tess) {
        if (!wr_build_grid(extent, res, tess)) return;
    }

    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) {
        proj.m[1] = -proj.m[1]; proj.m[5] = -proj.m[5];
        proj.m[9] = -proj.m[9]; proj.m[13] = -proj.m[13];
    }
    Mat4 viewproj = mat4_multiply(proj, view);
    Mat4 invvp = mat4_inverse(viewproj);

    float t = (float)g3d_ticks() / 1000.0f;

    /* Advance the FFT cascades BEFORE binding the surface program. The compute
       passes bind their own programs, so running them mid-setup would leave a
       compute shader active and send every uniform after this point to the wrong
       program -- which silently draws nothing at all. */
    /* The FFT cascades and the foam pass are the water's CPU/driver-heavy part (~6 ms on the PS5). Their
       state is time-based, so running them every 2nd frame (default on PS5) only halves the update rate. */
    static unsigned int wr_tick = 0;
#ifdef __PROSPERO__
    int wr_every = g3d_dev_cfg_pub("water_every", 2);
#else
    int wr_every = g3d_dev_cfg_pub("water_every", 1);
#endif
    int wr_run = (wr_every <= 1) || ((wr_tick++ % (unsigned)wr_every) == 0);

    if (wr_run && g3d_water_spectrum_ready())
        g3d_water_spectrum_update(t);

    /* Same rule for the foam pass, and it must come before the surface reads
       the field it just wrote. */
    if (wr_run && !g3d_dev_cfg_pub("nofoam", 0)) wr_foam_update(t);

    /* second pass: the curl ribbon, with the flat program and the same uniforms */
    int curl = R.curl > 0.0f && R.surf_amount > 0.0f && R.surf_height > 0.0f && R.prog_flat &&
               (R.cgeo || wr_build_curl());
    for (int pass = 0; pass < (curl ? 3 : 1); pass++) {   /* water, curl, spray */
    G3DShaderProgram *sh = (tess && !pass) ? R.prog : R.prog_flat;
    g3d_shader_use(sh);
    g3d_shader_set_vec4(sh, "uCurl", vec4_make((float)pass, 0.0f, 0.0f, 0.0f));
    g3d_shader_set_float(sh, "uDepthOnly", 0.0f);

    g3d_shader_set_mat4(sh, "uView", view);
    g3d_shader_set_mat4(sh, "uProjection", proj);
    g3d_shader_set_mat4(sh, "uViewProj", viewproj);
    g3d_shader_set_mat4(sh, "uInvViewProj", invvp);
    g3d_shader_set_vec3(sh, "uCameraPos", camera->position);

    g3d_shader_set_float(sh, "uTime", t);
    g3d_shader_set_float(sh, "uWaveAmp", R.amp);
    g3d_shader_set_float(sh, "uWaveLen", R.len);
    g3d_shader_set_float(sh, "uWaveSpeed", R.speed);
    g3d_shader_set_float(sh, "uChoppy", R.choppy);
    g3d_shader_set_float(sh, "uInlandWaves", R.inland_waves);
    {   int n = 0;
        for (int i = 0; i < 4; i++) {
            const float *h = R.hull[i];
            char nm[24];
            if (h[4] <= 0.0f || h[5] <= 0.0f) continue;
            snprintf(nm, sizeof nm, "uHull[%d]", n);
            g3d_shader_set_vec4(sh, nm, vec4_make(h[0], h[1], h[2], h[3]));
            snprintf(nm, sizeof nm, "uHullSize[%d]", n);
            g3d_shader_set_vec4(sh, nm, vec4_make(h[4], h[5], 0.0f, 0.0f));
            n++;
        }
        g3d_shader_set_int(sh, "uHullN", n);
    }
    {   static int dbg = -1;
        if (dbg < 0) { const char *e = getenv("G3D_WATER_DEBUG"); dbg = e ? atoi(e) : 0; }
        g3d_shader_set_int(sh, "uDebug", dbg);
    }
    {   /* the foot of the decorative waterfalls falling into this water (the ones nearest the camera) */
        float imp[8 * 8];
        int n = g3d_cascade_impacts(imp, 8, camera->position.x, camera->position.z);
        g3d_shader_set_int(sh, "uImpactN", n);
        for (int i = 0; i < n; i++) {
            char nm[24];
            snprintf(nm, sizeof nm, "uImpact[%d]", i);
            g3d_shader_set_vec4(sh, nm, vec4_make(imp[i * 8 + 0], imp[i * 8 + 1], imp[i * 8 + 2], imp[i * 8 + 3]));
            snprintf(nm, sizeof nm, "uImpactK[%d]", i);
            g3d_shader_set_vec4(sh, nm, vec4_make(imp[i * 8 + 4], imp[i * 8 + 5], imp[i * 8 + 6], imp[i * 8 + 7]));
        }
    }
    g3d_shader_set_float(sh, "uSurfAmount", R.surf_amount);
    g3d_shader_set_float(sh, "uSurfFreq", R.surf_freq);
    g3d_shader_set_float(sh, "uSurfSpeed", R.surf_speed);
    g3d_shader_set_float(sh, "uSurfRunup", R.surf_runup);
    g3d_shader_set_float(sh, "uSurfHeight", R.surf_height);
    g3d_shader_set_vec2(sh, "uSurfDir", R.surf_dir_x, R.surf_dir_z);

    /* Field placement. The shader turns a world XZ into a texture UV with this,
       so it must match how the field itself is laid out: centred on the origin. */
    g3d_shader_set_vec4(sh, "uFieldOriginSize",
                        vec4_make(-fsize * 0.5f, -fsize * 0.5f, fsize, fsize));
    g3d_shader_set_float(sh, "uSeaLevel", sea);

    {   /* Falling water. The cell size is the natural step for walking the
           field: anything shorter just resamples the same bilinear ramp. */
        int fside = g3d_waterfield_side();
        float cell = (fside > 1) ? fsize / (float)(fside - 1) : 1.0f;
        g3d_shader_set_float(sh, "uFieldCell", cell);
        g3d_shader_set_float(sh, "uFallSlope", R.fall_slope);
        g3d_shader_set_float(sh, "uFallDrop", R.fall_drop);
        g3d_shader_set_float(sh, "uFallFoam", R.fall_foam);
        g3d_shader_set_float(sh, "uFallMist", R.fall_mist);
    }

    g3d_shader_set_vec3(sh, "uAbsorption", vec3_make(R.absorb[0], R.absorb[1], R.absorb[2]));
    g3d_shader_set_vec3(sh, "uScatterColor", vec3_make(R.scatter[0], R.scatter[1], R.scatter[2]));
    g3d_shader_set_float(sh, "uRoughness", R.rough);
    g3d_shader_set_float(sh, "uOpacity", R.opacity);
    g3d_shader_set_float(sh, "uFoamAmount", R.foam);
    g3d_shader_set_float(sh, "uFoamMaxCover", R.foam_max_cover);
    /* Unit 8: 5, 6 and 7 belong to IBL (g3d_ibl_bind further below). On 7 the foam was covered by the IBL LUT
       and the water read that LUT as foam: milky lakes and pools from shore to shore. */
    rhi_texture_bind(R.foam_rt[R.foam_cur], 8);
    g3d_shader_set_int(sh, "uFoamTex", 8);
    glActiveTexture(GL_TEXTURE0);
    g3d_shader_set_float(sh, "uRefractStrength", R.refract);

    {   /* Sun + ambient from the sky, so the water is lit like everything else.
         *
         * A scene that never configured a sky reports zero for all of it, and
         * water lit by nothing is not merely dark: the foam term multiplies the
         * light colour, so crests and shorelines paint pure BLACK over the
         * surface. Falling back to a plain overhead sun keeps such scenes
         * looking like water instead of tar. */
        float sd[3] = { 0.0f, 0.0f, 0.0f }, sc[3] = { 0.0f, 0.0f, 0.0f };
        float amb[3] = { 0.0f, 0.0f, 0.0f };
        g3d_sky_get_sun(sd, sc);
        g3d_sky_get_ambient(amb);

        float slen = sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2];
        if (slen < 1e-6f) {
            sd[0] = 0.35f; sd[1] = 0.82f; sd[2] = 0.45f;
            slen = sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2];
        }
        float inv = 1.0f / sqrtf(slen);
        sd[0] *= inv; sd[1] *= inv; sd[2] *= inv;

        if (sc[0] + sc[1] + sc[2] < 1e-4f) {
            sc[0] = 1.0f; sc[1] = 0.97f; sc[2] = 0.92f;
        }
        if (amb[0] + amb[1] + amb[2] < 1e-4f) {
            amb[0] = 0.22f; amb[1] = 0.27f; amb[2] = 0.33f;
        }

        g3d_shader_set_vec3(sh, "uSunDir", vec3_make(sd[0], sd[1], sd[2]));
        g3d_shader_set_vec3(sh, "uSunColor", vec3_make(sc[0], sc[1], sc[2]));
        g3d_shader_set_vec3(sh, "uAmbient", vec3_make(amb[0], amb[1], amb[2]));
    }

    {   /* same fog as the world, or distant water floats on the horizon */
        int fen = 0; Vec3 fcol = vec3_make(0.7f, 0.78f, 0.88f); float fst = 0.0f, fnd = 1.0f;
        g3d_renderer_get_fog(&fen, &fcol, &fst, &fnd);
        g3d_shader_set_int(sh, "uFogEnabled", fen);
        g3d_shader_set_vec3(sh, "uFogColor", fcol);
        g3d_shader_set_float(sh, "uFogStart", fst);
        g3d_shader_set_float(sh, "uFogEnd", fnd);
    }
    g3d_atmosphere_bind_aerial(sh, 14, 15);   /* the air between the camera and the water */

    rhi_texture_bind(R.field_rt, 0);
    g3d_shader_set_int(sh, "uFieldTex", 0);

    unsigned int scn = g3d_renderer_scene_texture();
    unsigned int dep = g3d_renderer_scene_depth_texture();
    if (scn && dep) {
        g3d_renderer_bind_scene(1);
        g3d_shader_set_int(sh, "uSceneTex", 1);
        g3d_renderer_bind_scene_depth(2);
        g3d_shader_set_int(sh, "uDepthTex", 2);
        g3d_shader_set_int(sh, "uHasScene", 1);
    } else {
        g3d_shader_set_int(sh, "uHasScene", 0);
    }

    if (g3d_glcaps()->tier >= G3D_TIER_MID) {
        int has_ibl = g3d_ibl_enabled() ? g3d_ibl_bind(5, 6, 7) : 0;
        g3d_shader_set_int(sh, "uHasIBL", has_ibl);
        if (has_ibl) {
            g3d_shader_set_int(sh, "uPrefilter", 6);
            g3d_shader_set_float(sh, "uPrefilterMips", g3d_ibl_prefilter_mips());
        }
    }

    if (g3d_water_spectrum_ready()) {
        /* Binding only -- the cascades were advanced before this program was
           made current, because the compute passes swap the active program. */
        int n = g3d_water_spectrum_bind(3, 4);
        if (n > 0) {
            g3d_shader_set_int(sh, "uDisplacement", 3);
            g3d_shader_set_int(sh, "uDerivative", 4);
            float tiles[G3D_WATER_CASCADES];
            g3d_water_spectrum_tile_sizes(tiles);
            g3d_shader_set_vec4(sh, "uTileSizes",
                                vec4_make(tiles[0], tiles[1], tiles[2], 0.0f));
            g3d_shader_set_float(sh, "uSpectrumScale", R.spectrum_scale);
        }
    }

    float wox = 0.0f, woz = 0.0f, wsz = 0.0f; int wn = 0;
    if (wake) {
        g3d_water_wake_layout(&wox, &woz, &wsz, &wn);
        rhi_texture_bind(R.wake_rt, 9);
        g3d_shader_set_vec4(sh, "uWake", vec4_make(wox, woz, wsz, wsz / (float)wn));
    } else {
        rhi_texture_bind(R.field_rt, 9);                /* something valid on the unit even if it is not read */
        g3d_shader_set_vec4(sh, "uWake", vec4_make(0.0f, 0.0f, 0.0f, 0.0f));
    }
    g3d_shader_set_int(sh, "uWakeTex", 9);
    if (wr_ensure_detail_texture()) rhi_texture_bind(R.detail_rt, 10);
    g3d_shader_set_int(sh, "uDetailTex", 10);
    {   /* styles: style 0 is the default look (set_optics / set_detail) */
        int n = ws_count();
        char nm[32];
        for (int i = 0; i < n; i++) {
            const WStyle *w = &ws_style[i];
            const float *ab = i == 0 ? R.absorb : w->absorb, *sc = i == 0 ? R.scatter : w->scatter;
            float ro = i == 0 ? R.rough : w->rough, fo = i == 0 ? R.foam : w->foam;
            if (!w->used) { ab = R.absorb; sc = R.scatter; ro = R.rough; fo = R.foam; }
            snprintf(nm, sizeof nm, "uStyleAbs[%d]", i); g3d_shader_set_vec4(sh, nm, vec4_make(ab[0], ab[1], ab[2], ro));
            snprintf(nm, sizeof nm, "uStyleSca[%d]", i); g3d_shader_set_vec4(sh, nm, vec4_make(sc[0], sc[1], sc[2], fo));
            snprintf(nm, sizeof nm, "uStyleDet[%d]", i);
            g3d_shader_set_vec4(sh, nm, vec4_make(w->used ? w->ripple : 1.0f, w->used ? w->scale : 1.0f, (float)(w->used ? w->layer : 0), 0.0f));
        }
        g3d_shader_set_int(sh, "uStyleN", n);
        g3d_shader_set_vec3(sh, "uStyleClass", vec3_make((float)ws_class[0], (float)ws_class[1], (float)ws_class[2]));
        int zones = n > 1 && wr_ensure_zone_maps(fsize);
        g3d_shader_set_int(sh, "uStyleZones", zones);
        rhi_texture_bind(zones ? R.zone_rt[0] : R.field_rt, 11);
        rhi_texture_bind(zones ? R.zone_rt[1] : R.field_rt, 12);
        g3d_shader_set_int(sh, "uStyleMap0", 11);
        g3d_shader_set_int(sh, "uStyleMap1", 12);
    }

    if (tess) {
        g3d_shader_set_float(sh, "uTessNear", 24.0f);
        g3d_shader_set_float(sh, "uTessFar", 320.0f);
        g3d_shader_set_float(sh, "uTessMax", (float)g3d_dev_cfg_pub("water_tess", 14));   /* cfg water_tess: most subdivisions of a patch */
    }

    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_test(1);
    /* Transparent: test against the world but do not occlude what comes after. */
    rhi_set_depth_write(0);
    rhi_set_cull(RHI_CULL_NONE);

    /* A tall wave hides part of itself. Blending without depth let the triangles behind show through in mesh order, as
       hard polygons: with surf, lay the depth down first and then blend only the nearest surface. */
    int prepass = pass < 2 && R.surf_amount > 0.0f && R.surf_height > 0.0f;   /* spray only blends */
    for (int z = 0; z <= prepass; z++) {
    if (prepass) {
        rhi_set_color_write(z);
        g3d_shader_set_float(sh, "uDepthOnly", z ? 0.0f : 1.0f);
        rhi_set_depth_write(!z);
        rhi_set_depth_func(z ? RHI_DEPTH_LEQUAL : RHI_DEPTH_LESS);
    }
    if (pass) {
        /* one ribbon per crest that can be inside the water: the phase spans these numbers */
        float half = g3d_waterfield_world_size() * 0.5f;   /* only where the depth is known, not the whole sea */
        int first = (int)floorf(-R.surf_freq * (30.0f + half * 0.1f) - t * R.surf_speed) - 1;
        int last = (int)ceilf(R.surf_freq * half * 0.1f - t * R.surf_speed) + 1;
        if (last - first > 64) first = last - 64;
        for (int n = first; n <= last; n++) {
            float cr[2], sp[2];
            wr_crest_active(n, half, t, cr, sp);
            float *r = pass == 2 ? sp : cr;
            if (r[0] > r[1]) continue;                  /* this crest is not breaking anywhere */
            int i0 = (int)floorf((r[0] - 3.0f + half) / (2.0f * half) * WR_CURL_NU);
            int i1 = (int)ceilf((r[1] + 3.0f + half) / (2.0f * half) * WR_CURL_NU);
            if (i0 < 0) i0 = 0;
            if (i1 > WR_CURL_NU) i1 = WR_CURL_NU;
            for (int shell = 0; shell < (pass == 2 ? 4 : 1); shell++) {   /* the spray bank has body: nested shells */
                g3d_shader_set_vec4(sh, "uCurl", vec4_make((float)pass, (float)n, half, (float)shell));
                rhi_draw_indexed(R.cgeo, RHI_TOPO_TRIANGLES, (uint32_t)((i1 - i0) * WR_CURL_NS * 6),
                                 (uint32_t)(i0 * WR_CURL_NS * 6));
            }
        }
    } else if (tess) {
        rhi_draw_indexed(R.geo, RHI_TOPO_PATCH4, (uint32_t)R.index_count, 0);
    } else {
        g3d_shader_set_vec4(sh, "uWakeHole", wake ? vec4_make(wox + wsz * 0.5f, woz + wsz * 0.5f, wsz * 0.5f, 0.0f)
                                                  : vec4_make(0.0f, 0.0f, 0.0f, 0.0f));
        g3d_shader_set_vec4(sh, "uWakeMorph", vec4_make(1.0f, 1.0f, 0.0f, 0.0f));
        /* Flat grid: with WR_PATCHES_FLAT squares over the whole world each one is tens of meters wide and a narrow
           river falls between two vertices (it was not visible in WebGL or in GL without tessellation). The same
           grid shrunk to WR_FINE_EXTENT around the camera is also drawn, and the coarse one leaves that square unpainted. */
        float fine = WR_FINE_EXTENT;
        if (fine > extent) fine = extent;
        float cell = fine / (float)R.grid_res;
        float cx = floorf(camera->position.x / cell + 0.5f) * cell, cz = floorf(camera->position.z / cell + 0.5f) * cell;
        float half = fine * 0.5f - cell;              /* one square of overlap: no gap between the two */
        g3d_shader_set_vec4(sh, "uGridXform", vec4_make(0.0f, 0.0f, 1.0f, 0.0f));
        g3d_shader_set_vec4(sh, "uGridHole", vec4_make(cx, cz, fine < extent ? half : 0.0f, 0.0f));
        rhi_draw_indexed(R.geo, RHI_TOPO_TRIANGLES, (uint32_t)R.index_count, 0);
        if (fine < extent) {
            g3d_shader_set_vec4(sh, "uGridXform", vec4_make(cx, cz, fine / extent, 0.0f));
            g3d_shader_set_vec4(sh, "uGridHole", vec4_make(0.0f, 0.0f, 0.0f, 0.0f));
            rhi_draw_indexed(R.geo, RHI_TOPO_TRIANGLES, (uint32_t)R.index_count, 0);
        }
        if (wake) {
            /* the wake mesh: at its edge it follows the surrounding grid (the fine one if any) */
            float lc = (fine < extent) ? cell : extent / (float)R.grid_res;
            float lx = (fine < extent) ? cx - fine * 0.5f : -extent * 0.5f;
            float lz = (fine < extent) ? cz - fine * 0.5f : -extent * 0.5f;
            g3d_shader_set_vec4(sh, "uGridXform", vec4_make(wox, woz, wsz, 0.0f));
            g3d_shader_set_vec4(sh, "uGridHole", vec4_make(0.0f, 0.0f, 0.0f, 0.0f));
            g3d_shader_set_vec4(sh, "uWakeHole", vec4_make(0.0f, 0.0f, 0.0f, 0.0f));
            g3d_shader_set_vec4(sh, "uWakeMorph", vec4_make(lc, 10.0f, 1.0f, 0.0f));
            g3d_shader_set_vec4(sh, "uWakeLattice", vec4_make(lx, lz, 0.0f, 0.0f));
            rhi_draw_indexed(R.wgeo, RHI_TOPO_TRIANGLES, (uint32_t)R.wgeo_count, 0);
        }
    }
    }   /* depth, colour */
    if (prepass) rhi_set_depth_func(RHI_DEPTH_LESS);
    }   /* passes */
    rhi_geometry_unbind();

    rhi_set_depth_write(1);
    glActiveTexture(GL_TEXTURE0);

    /* The surface mesh above already drew the falls, so this normally only
       refreshes the analysis the spray at their feet is placed from. It still
       draws the old quad curtains when they are switched back on, which is the
       only way to compare the two side by side. */
    g3d_water_falls_render(camera, flip_y);

    /* Caustics last: they light the sea bed, which is already on screen. */
    wr_caustics(camera, view, proj, invvp, t, flip_y);

    /* The swash goes over the sand the caustics just lit. */
    wr_swash(camera, invvp, t, flip_y);

    /* Last of all: the water the camera is actually sitting in, which fogs
       everything already drawn -- caustics included. */
    wr_underwater(camera, invvp, t, flip_y);
}

/* --------------------------------------------------------------------------
   Tuning
   -------------------------------------------------------------------------- */

void g3d_water_render_set_waves(float amplitude, float wavelength, float speed,
                                float choppy) {
    R.amp = amplitude < 0.0f ? 0.0f : amplitude;
    R.len = wavelength > 0.05f ? wavelength : 0.05f;
    R.speed = speed;
    R.choppy = choppy < 0.0f ? 0.0f : (choppy > 2.0f ? 2.0f : choppy);
}

void g3d_water_render_set_optics(float ar, float ag, float ab,
                                 float sr, float sg, float sb,
                                 float roughness, float opacity) {
    R.absorb[0] = ar < 0.0f ? 0.0f : ar;
    R.absorb[1] = ag < 0.0f ? 0.0f : ag;
    R.absorb[2] = ab < 0.0f ? 0.0f : ab;
    R.scatter[0] = sr; R.scatter[1] = sg; R.scatter[2] = sb;
    R.rough = roughness < 0.001f ? 0.001f : roughness;
    R.opacity = opacity < 0.0f ? 0.0f : (opacity > 1.0f ? 1.0f : opacity);
}

void g3d_water_render_set_detail(float foam, float refraction) {
    R.foam = foam < 0.0f ? 0.0f : foam;
    R.refract = refraction < 0.0f ? 0.0f : refraction;
}

void g3d_water_render_set_surf(float amount, float wavelength, float speed,
                               float runup) {
    R.surf_amount = amount < 0.0f ? 0.0f : amount;
    /* The phase runs on DEPTH, so "wavelength" is how many units of depth one
       band spans -- a gentler beach therefore shows wider bands, which is what
       a real one does. */
    R.surf_freq = wavelength > 0.05f ? (1.0f / wavelength) : 0.11f;
    R.surf_speed = speed;
    R.surf_runup = runup < 0.0f ? 0.0f : runup;
}

void g3d_water_render_set_hull(int index, float x, float z, float yaw_mdeg,
                               float half_length, float half_beam) {
    if (index < 0 || index > 3) return;
    float a = yaw_mdeg * (float)(3.14159265358979 / 180000.0);
    float *h = R.hull[index];
    h[0] = x; h[1] = z; h[2] = sinf(a); h[3] = cosf(a);
    h[4] = half_length; h[5] = half_beam;
}

void g3d_water_render_set_surf_wave(float height, float direction_deg) {
    R.surf_height = height < 0.0f ? 0.0f : height;
    /* Stored as a unit vector: the shader dots it with a world position every
       pixel, so the trigonometry belongs here, once. */
    float a = direction_deg * 0.01745329252f;
    R.surf_dir_x = cosf(a);
    R.surf_dir_z = sinf(a);
}

void g3d_water_render_set_underwater(float visibility, float shafts) {
    R.under_visibility = visibility > 1.0f ? visibility : 1.0f;
    R.under_shafts = shafts < 0.0f ? 0.0f : shafts;
}

void g3d_water_render_set_falls(float slope, float drop, float foam, float mist) {
    R.fall_slope = slope > 0.05f ? slope : 0.05f;
    R.fall_drop  = drop  > 0.05f ? drop  : 0.05f;
    R.fall_foam  = foam < 0.0f ? 0.0f : foam;
    R.fall_mist  = mist < 0.0f ? 0.0f : mist;
}

void g3d_water_render_set_inland(float waves) {
    R.inland_waves = waves < 0.0f ? 0.0f : (waves > 1.0f ? 1.0f : waves);
}

void g3d_water_render_set_river_foam(float amount) { R.river_foam = amount < 0.0f ? 0.0f : amount; }

void g3d_water_render_set_caustics(float strength) {
    R.caustics = strength < 0.0f ? 0.0f : strength;
}
float g3d_water_render_get_caustics(void) { return R.caustics; }

void g3d_water_render_force_tessellation(int mode) {
    if (mode == R.force_tess) return;
    R.force_tess = mode;
    /* Rebuild on the next frame: the grid topology differs between the paths. */
    if (R.prog) { g3d_shader_free(R.prog); R.prog = NULL; }
    R.inited = 0;
    R.failed = 0;
    R.grid_res = 0;
}

void g3d_water_render_set_sea_extent(float multiple) {
    R.sea_extent = multiple < 1.0f ? 1.0f : multiple;
}

void g3d_water_render_shutdown(void) {
    if (R.prog_flat && R.prog_flat != R.prog) g3d_shader_free(R.prog_flat);
    R.prog_flat = NULL;
    if (R.prog) { g3d_shader_free(R.prog); R.prog = NULL; }
    if (R.wake_rt) { rhi_texture_destroy(R.wake_rt); R.wake_rt = NULL; R.wake_n = 0; }
    if (R.detail_rt) { rhi_texture_destroy(R.detail_rt); R.detail_rt = NULL; }
    R.detail_failed = 0; R.detail_layers = 0;
    for (int k = 0; k < 2; k++) if (R.zone_rt[k]) { rhi_texture_destroy(R.zone_rt[k]); R.zone_rt[k] = NULL; }
    R.zone_built_rev = -1;
    rhi_geometry_destroy(R.wgeo); rhi_buffer_destroy(R.wvb); rhi_buffer_destroy(R.wib); R.wgeo = NULL; R.wvb = R.wib = NULL; R.wgeo_res = 0;
    if (R.caustics_prog) { g3d_shader_free(R.caustics_prog); R.caustics_prog = NULL; }
    if (R.under_prog) { g3d_shader_free(R.under_prog); R.under_prog = NULL; }
    if (R.swash_prog) { g3d_shader_free(R.swash_prog); R.swash_prog = NULL; }
    R.swash_failed = 0;
    R.under_failed = 0;
    if (R.caustics_geo) { rhi_geometry_destroy(R.caustics_geo); R.caustics_geo = NULL; }
    R.caustics_failed = 0;
    if (R.field_tex) { rhi_texture_destroy(R.field_rt); R.field_rt = NULL; R.field_tex = 0; }
    rhi_geometry_destroy(R.geo); rhi_buffer_destroy(R.rvb); rhi_buffer_destroy(R.rib); R.geo = NULL; R.rvb = R.rib = NULL;
    free(R.stage); R.stage = NULL;
    free(R.level); R.level = NULL;
    R.inited = 0; R.failed = 0; R.tex_side = 0; R.grid_res = 0;
}

#else /* VITA: no GL path yet */

void g3d_water_render(G3DCamera *camera, int flip_y) { (void)camera; (void)flip_y; }
void g3d_water_render_set_waves(float a, float w, float s, float c) { (void)a; (void)w; (void)s; (void)c; }
void g3d_water_render_set_hull(int i, float x, float z, float y, float l, float b) { (void)i; (void)x; (void)z; (void)y; (void)l; (void)b; }
void g3d_water_render_set_optics(float ar, float ag, float ab, float sr, float sg,
                                 float sb, float r, float o) {
    (void)ar; (void)ag; (void)ab; (void)sr; (void)sg; (void)sb; (void)r; (void)o;
}
void g3d_water_render_set_detail(float f, float r) { (void)f; (void)r; }
void g3d_water_render_set_falls(float s, float d, float f, float m) {
    (void)s; (void)d; (void)f; (void)m;
}
void g3d_water_render_force_tessellation(int m) { (void)m; }
void g3d_water_render_set_inland(float w) { (void)w; }
void g3d_water_render_set_river_foam(float a) { (void)a; }
int g3d_water_style_create(void) { return -1; }
void g3d_water_style_destroy(int s) { (void)s; }
int g3d_water_style_set_optics(int s, float ar, float ag, float ab, float sr, float sg, float sb, float r) {
    (void)s; (void)ar; (void)ag; (void)ab; (void)sr; (void)sg; (void)sb; (void)r; return 0;
}
int g3d_water_style_set_foam(int s, float f) { (void)s; (void)f; return 0; }
int g3d_water_style_set_ripples(int s, float a, float b) { (void)s; (void)a; (void)b; return 0; }
int g3d_water_style_set_texture(int s, const char *n, const char *f) { (void)s; (void)n; (void)f; return 0; }
int g3d_water_style_set_classes(int a, int b, int c) { (void)a; (void)b; (void)c; return 0; }
int g3d_water_style_zone(int s, float x, float z, float r, float f) { (void)s; (void)x; (void)z; (void)r; (void)f; return 0; }
int g3d_water_style_zone_rect(int s, float a, float b, float c, float d, float f) { (void)s; (void)a; (void)b; (void)c; (void)d; (void)f; return 0; }
void g3d_water_style_clear_zones(void) {}
void g3d_water_render_set_sea_extent(float m) { (void)m; }
void g3d_water_render_shutdown(void) {}

#endif

/* Height of the beach surf over the sea level at a point, now. It mirrors surfHeightAt() of the shaders (without the
   lip that pitches forward): whatever changes there has to change here. 0 outside the field or where it is dry. */
float g3d_water_surf_height(float x, float z) {
    if (R.surf_amount <= 0.0f || R.surf_height <= 0.0f) return 0.0f;
    float depth = g3d_waterfield_depth_at(x, z);
    if (depth <= 0.0f) return 0.0f;
    float t = (float)g3d_ticks() / 1000.0f;
    float dep = -depth * R.surf_freq;
    float dir = (x * R.surf_dir_x + z * R.surf_dir_z) * R.surf_freq * 0.1f;
    float ph = dep + dir - t * R.surf_speed;
    float amp = R.surf_height * R.surf_amount / powf(depth > 0.45f ? depth : 0.45f, 0.25f);
    if (amp > 0.78f * depth) amp = 0.78f * depth;
    float f2 = R.surf_freq * R.surf_freq;
    float steep = 0.6f / (f2 > 0.001f ? f2 : 0.001f);
    if (amp > steep) amp = steep;
    float u = x * R.surf_dir_z - z * R.surf_dir_x;
    ph += wr_surf_bend(u, x * R.surf_dir_x + z * R.surf_dir_z, t);
    {   /* surfGroup() */
        float a = R.surf_height + 0.5f, b = 3.0f * R.surf_height + 1.6f;
        float n = (depth - a) / (b - a); n = n < 0.0f ? 0.0f : (n > 1.0f ? 1.0f : n);
        float fr = ph + 0.25f - floorf(ph + 0.25f);
        float m = (fr - 0.55f) / 0.45f; m = m < 0.0f ? 0.0f : (m > 1.0f ? 1.0f : m);
        float k = floorf(ph + 0.25f) + m * m * (3.0f - 2.0f * m);
        float v = sinf(u * 0.22f + k * 2.4f + 1.9f * sinf(u * 0.047f + k * 4.1f));
        float g = (v + 0.4f) / 1.25f; g = g < 0.0f ? 0.0f : (g > 1.0f ? 1.0f : g);
        float s = wr_surf_short();
        amp *= (1.0f - s * n * n * (3.0f - 2.0f * n)) * (1.0f - s + s * (0.05f + 1.15f * g * g * (3.0f - 2.0f * g)));
    }
    amp *= 0.72f + 0.28f * sinf(u * 0.057f + 2.0f * sinf(u * 0.023f + t * 0.11f));
    return (1.3f * powf(0.5f + 0.5f * sinf(ph * 6.2831853f), 4.0f - 1.6f * wr_surf_short()) - 0.3f) * amp;
}
