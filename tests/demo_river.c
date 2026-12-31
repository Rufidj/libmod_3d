/* River demo: a valley with an S-bend, a stretch of rapids strewn with boulders (some standing out of the water,
   some just under it) and a 1.2 m drop into a pool, all on the live water field at 25 cm cells. Shows what the
   momentum solver does that the pipes cannot: the water piles up against the rocks and leaves a wake behind them,
   swings to the outer bank in the bend, and jumps where the drop meets the pool.
   Usage: demo_river [frames=300] [capture.ppm]   (frames 0 = run until closed; keys 1-4 change the shot, Esc quits)
     DEMO_CAM=0..2       the shot (0 rapids from downstream, 1 the bend from above, 2 the drop and the pool)
     G3D_WATER_SOLVER=pipes   the old model, to compare
   Vulkan. Needs G3D_SPV_DIR + G3D_GLSL2SPV. Prints the frame time and what the simulation costs. */
#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "libmod_3d_rhi.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_camera.h"
#include "libmod_3d_primitives.h"
#include "libmod_3d_material.h"
#include "libmod_3d_math.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_light.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_water_field.h"
#include "libmod_3d_water_render.h"
#include "libmod_3d_instance.h"
#include "libmod_3d_gltf.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_post.h"
int gr_clear_was_deferred = 0;
#define W 1280
#define H 720
#define S 385                 /* 96 m at 25 cm */
#define WS 96.0f

static float terr[S * S];
typedef struct { float x, off, r, h; } Boulder;
static const Boulder boulders[] = {
    /* heights above the bottom of the channel (1.4 m under the bed line): the water there is ~0.4-0.6 m deep, so the
       tops stand half a metre or so out of it -- the scanned boulders drawn over them are about that tall */
    { 8.0f, -1.2f, 0.9f, 1.25f }, { 11.0f, 1.5f, 0.7f, 1.1f }, { 13.5f, -0.3f, 0.6f, 0.75f },   /* the third one just awash */
    { 16.0f, 2.0f, 0.8f, 1.2f }, { 17.5f, -1.8f, 0.5f, 0.95f }, { 6.0f, 0.8f, 0.5f, 1.0f },
};
static float centre(float x) { return 9.0f * sinf(x * 0.065f); }
static float bed(float x) {                  /* the river bed along its course */
    float b = 12.0f - 0.02f * (x + 48.0f);
    if (x > 4.0f) b -= 0.07f * (fminf(x, 20.0f) - 4.0f);   /* the rapids: steeper */
    if (x > 22.0f) b -= 1.2f;                              /* the drop */
    if (x > 22.0f && x < 32.0f) b -= 0.8f * sinf((x - 22.0f) / 10.0f * 3.14159f);   /* the pool below it */
    return b;
}
static float smoothstepf(float e0, float e1, float x) { float t = (x - e0) / (e1 - e0); t = t < 0 ? 0 : t > 1 ? 1 : t; return t * t * (3 - 2 * t); }
/* the floor of the valley: the same fall as the river but without its drop and its pool -- those belong to the channel;
   applied to the whole valley they cut a straight cliff from one side to the other */
static float valley(float x) {
    float b = 12.0f - 0.02f * (x + 48.0f);
    if (x > 4.0f) b -= 0.07f * (fminf(x, 20.0f) - 4.0f);
    return b - 1.2f * smoothstepf(12.0f, 36.0f, x);
}
static float height(float x, float z) {
    float off = z - centre(x), a = fabsf(off);
    float b = bed(x), h;
    if (a < 4.0f) h = b - 1.4f * (1.0f - (off / 4.0f) * (off / 4.0f));
    else {                                    /* banks, then a meadow with some relief */
        float bb = b + (valley(x) - b) * smoothstepf(4.0f, 12.0f, a);
        float r = 0.35f * powf(a - 4.0f, 1.25f);
        h = bb + (r < 3.5f ? r : 3.5f + 0.06f * (a - 4.0f - 6.4f));
        h += smoothstepf(9.0f, 18.0f, a) * (0.9f * sinf(x * 0.11f + z * 0.07f) + 0.6f * sinf(z * 0.15f - x * 0.05f) + 0.3f * sinf(x * 0.31f + z * 0.23f));
    }
    h += 0.05f * sinf(x * 0.9f + z * 0.4f) * cosf(z * 0.7f - x * 0.3f) + 0.03f * sinf(x * 2.3f - z * 1.9f);   /* the bed is not smooth */
    for (size_t k = 0; k < sizeof boulders / sizeof boulders[0]; k++) {   /* rounded boulders sitting on the bed */
        float dx = x - boulders[k].x, dz = off - boulders[k].off;
        float q = (dx * dx + dz * dz) / (boulders[k].r * boulders[k].r);
        if (q < 1.0f) {
            float rock = b - 1.4f + boulders[k].h * powf(1.0f - q, 0.35f);
            if (rock > h) h = rock;
        }
    }
    return h;
}


/* ---- scenery (RIO_ASSETS: Poly Haven CC0 scans reduced for real time, see ~/Escritorio/RioBench/tools) ----------- */
static float urand(void) { return (float)rand() / (float)RAND_MAX; }
static float terr_at(float x, float z) {     /* bilinear height of the terrain */
    float fx = (x / WS + 0.5f) * (S - 1), fz = (z / WS + 0.5f) * (S - 1);
    int i = (int)fx, j = (int)fz; if (i < 0) i = 0; if (j < 0) j = 0; if (i > S - 2) i = S - 2; if (j > S - 2) j = S - 2;
    float u = fx - i, v = fz - j;
    float a = terr[j * S + i], b = terr[j * S + i + 1], c = terr[(j + 1) * S + i], d = terr[(j + 1) * S + i + 1];
    return (a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + d * u) * v;
}
static float slope_at(float x, float z) {
    float e = 0.5f;
    float gx = (terr_at(x + e, z) - terr_at(x - e, z)) / (2 * e), gz = (terr_at(x, z + e) - terr_at(x, z - e)) / (2 * e);
    return sqrtf(gx * gx + gz * gz);
}
typedef struct { int grp[32], ng, skip; float y0, y1, ext; } Kind;
/* every piece of the model is one instance group; they share the culling of the first (they stand in the same place) */
static int kind_load(Kind *k, const char *dir, const char *name, int alpha, float wind, float dist) {
    char path[600]; snprintf(path, sizeof path, "%s/glb/%s.glb", dir, name);
    memset(k, 0, sizeof *k);
    {   const char *sk = getenv("DEMO_SKIP");   /* to measure: DEMO_SKIP=grass_medium,fern_02,... (substrings) */
        if (sk) { char tmp[256]; snprintf(tmp, sizeof tmp, "%s", sk); for (char *t = strtok(tmp, ","); t; t = strtok(NULL, ",")) if (strstr(name, t)) { k->skip = 1; return 0; } } }
    G3DModel *m = g3d_gltf_load_shared(path);
    if (!m) { fprintf(stderr, "scenery: cannot load %s\n", path); return 0; }
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    for (uint32_t i = 0; i < m->mesh_count && k->ng < 32; i++) {
        for (int a = 0; a < 3; a++) { if (m->meshes[i].aabb_min[a] < mn[a]) mn[a] = m->meshes[i].aabb_min[a]; if (m->meshes[i].aabb_max[a] > mx[a]) mx[a] = m->meshes[i].aabb_max[a]; }
        int g = g3d_instances_create(&m->meshes[i], m->mesh_textures ? m->mesh_textures[i] : NULL);
        if (g < 0) continue;
        if (k->ng) g3d_instances_share_cull(g, k->grp[0]);
        g3d_instances_set_alpha_cut(g, alpha); g3d_instances_set_wind(g, wind); g3d_instances_set_distance(g, dist);
        k->grp[k->ng++] = g;
    }
    k->y0 = mn[1]; k->y1 = mx[1]; k->ext = fmaxf(mx[0] - mn[0], mx[2] - mn[2]);
    if (getenv("DEMO_VERBOSE")) printf("  %-24s %2d pieces  width %.2f  y %.2f .. %.2f\n", name, k->ng, k->ext, k->y0, k->y1);
    return k->ng;
}
static int far_from_eyes(float x, float z, float r);
/* water (after the settle) within r of (x, z) */
static int wet_near(float x, float z, float r) {
    const float o[5][2] = { { 0, 0 }, { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
    for (int k = 0; k < 5; k++) if (g3d_waterfield_depth_at(x + o[k][0] * r, z + o[k][1] * r) > 0.01f) return 1;
    return 0;
}
/* procedural grass: a tuft mesh and a root-to-tip gradient (rgb at the root, the middle and the tip) */
static int kind_grass(Kind *k, unsigned int seed, const float c[9]) {
    memset(k, 0, sizeof *k);
    {   const char *sk = getenv("DEMO_SKIP"); if (sk && strstr(sk, "grass")) { k->skip = 1; return 0; } }
    G3DMesh *m = g3d_primitive_grass_tuft(14, 0.45f, 0.16f, seed);
    if (!m) return 0;
    g3d_mesh_upload_gpu(m);
    unsigned char px[64 * 4 * 4];
    for (int y = 0; y < 64; y++) {
        float t = y / 63.0f, a = t < 0.5f ? t * 2 : (t - 0.5f) * 2;
        const float *p0 = t < 0.5f ? c : c + 3, *p1 = t < 0.5f ? c + 3 : c + 6;
        for (int x = 0; x < 4; x++) for (int ch = 0; ch < 3; ch++) px[(y * 4 + x) * 4 + ch] = (unsigned char)(255 * (p0[ch] + (p1[ch] - p0[ch]) * a));
        for (int x = 0; x < 4; x++) px[(y * 4 + x) * 4 + 3] = 255;
    }
    G3DTexture *tx = g3d_texture_create_from_data("grass_grad", 4, 64, 4, px);
    if (tx) g3d_texture_upload_gpu(tx);
    int g = g3d_instances_create(m, tx);
    if (g < 0) return 0;
    g3d_instances_set_alpha_cut(g, 0); g3d_instances_set_wind(g, 1.0f); g3d_instances_set_distance(g, 45);
    /* grass casts no shadow: in the shadow map it cost more than drawing it (4 of 15 ms), and nobody misses it; it
       still receives the shadow of the trees */
    g3d_instances_set_shadow(g, getenv("DEMO_GRASS_SHADOW") ? (float)atof(getenv("DEMO_GRASS_SHADOW")) : 0.0f);
    k->grp[0] = g; k->ng = 1; k->y0 = 0; k->y1 = 0.45f; k->ext = 0.5f;
    return 1;
}
static void kind_put(Kind *k, float x, float z, float yaw, float sc, float sink) {
    if (k->skip) return;
    float half = 0.5f * k->ext * sc;                  /* some "plants" are whole patches several metres wide */
    if (wet_near(x, z, half + 0.2f) || !far_from_eyes(x, z, half + 1.5f)) return;
    float y = terr_at(x, z) - k->y0 * sc - sink;
    for (int i = 0; i < k->ng; i++) g3d_instances_add(k->grp[i], x, y, z, yaw, sc);
}
static void kind_put_y(Kind *k, float x, float y, float z, float yaw, float sc) {
    for (int i = 0; i < k->ng; i++) g3d_instances_add(k->grp[i], x, y, z, yaw, sc);
}
#define MAXT 400
static float tree_x[MAXT], tree_z[MAXT]; static int ntree;
static void scenery(int material) {
    const char *dir = getenv("RIO_ASSETS");
    char def[512];
    if (!dir) { snprintf(def, sizeof def, "%s/Escritorio/RioBench/assets", getenv("HOME") ? getenv("HOME") : "."); dir = def; }
    char p[600]; snprintf(p, sizeof p, "%s/glb/island_tree_01.glb", dir);
    FILE *f = fopen(p, "rb"); if (!f) { printf("scenery: no assets in %s (flat colours)\n", dir); return; } fclose(f);
    srand(11);
    if (getenv("DEMO_VERBOSE")) for (float x = -40; x <= 30; x += 10) printf("  water at x=%.0f: depth %.2f, level %.2f, bed %.2f\n", x, g3d_waterfield_depth_at(x, centre(x)), g3d_waterfield_level_at(x, centre(x)), terr_at(x, centre(x)));

    /* trees on the meadow and the upper banks, apart from each other and from the camera spots */
    Kind tA, tB, stump, trunk;
    kind_load(&tA, dir, "island_tree_01", 1, 0.25f, 400); kind_load(&tB, dir, "tree_small_02", 1, 0.3f, 400);
    kind_load(&stump, dir, "tree_stump_01", 0, 0, 120); kind_load(&trunk, dir, "dead_tree_trunk", 0, 0, 150);
    for (int tries = 0; tries < 6000 && ntree < 70; tries++) {
        float x = (urand() - 0.5f) * 92.0f, z = (urand() - 0.5f) * 92.0f, a = fabsf(z - centre(x));
        if (a < 7.5f || slope_at(x, z) > 0.5f || !far_from_eyes(x, z, 7.0f)) continue;
        int ok = 1; for (int t = 0; t < ntree && ok; t++) if ((tree_x[t] - x) * (tree_x[t] - x) + (tree_z[t] - z) * (tree_z[t] - z) < 49.0f) ok = 0;
        if (!ok) continue;
        tree_x[ntree] = x; tree_z[ntree] = z; ntree++;
        Kind *k = urand() < 0.45f ? &tB : &tA;
        kind_put(k, x, z, urand() * 360, (k == &tA ? 1.3f : 1.1f) * (0.7f + 0.6f * urand()), 0.15f);
    }
    for (int n = 0; n < 8; n++) { float x = (urand() - 0.5f) * 80, z = centre(x) + (urand() < 0.5f ? -1 : 1) * (6 + urand() * 10); if (far_from_eyes(x, z, 4)) kind_put(&stump, x, z, urand() * 360, 0.8f + 0.5f * urand(), 0.1f); }
    for (int n = 0; n < 4; n++) { float x = (urand() - 0.5f) * 70, z = centre(x) + (urand() < 0.5f ? -1 : 1) * (8 + urand() * 8); if (far_from_eyes(x, z, 6)) kind_put(&trunk, x, z, urand() * 360, 0.9f + 0.3f * urand(), 0.25f); }

    /* the boulders of the river: a scanned rock over each bump of the terrain the water flows round */
    Kind bA, bB, rs1, rs2;
    kind_load(&bA, dir, "boulder_01", 0, 0, 200); kind_load(&bB, dir, "namaqualand_boulder_02", 0, 0, 200);
    kind_load(&rs1, dir, "rock_moss_set_01", 0, 0, 120); kind_load(&rs2, dir, "rock_moss_set_02", 0, 0, 120);
    for (size_t k = 0; k < sizeof boulders / sizeof boulders[0]; k++) {
        Kind *kk = (k & 1) ? &bB : &bA;
        if (!kk->ng) continue;
        float x = boulders[k].x, z = centre(x) + boulders[k].off;
        float top = bed(x) - 1.4f + boulders[k].h, sc = 2.3f * boulders[k].r / fmaxf(kk->ext, 0.01f);
        kind_put_y(kk, x, top - kk->y1 * sc + 0.08f, z, urand() * 360, sc);
    }
    /* mossy rocks along the banks and scattered on the meadow */
    for (int n = 0; n < 60; n++) {
        float x = (urand() - 0.5f) * 90, side = urand() < 0.5f ? -1 : 1, a = n < 45 ? 3.6f + urand() * 3.0f : 8 + urand() * 30;
        float z = centre(x) + side * a; if (!far_from_eyes(x, z, 2.5f)) continue;
        kind_put(urand() < 0.5f ? &rs1 : &rs2, x, z, urand() * 360, n < 45 ? 0.22f + 0.2f * urand() : 0.3f + 0.35f * urand(), 0.15f);
    }

    /* plants: ferns and nettles by the water and under the trees, shrubs, and grass over the meadow */
    Kind fern, nettle, shrub, g1, g2;
    kind_load(&fern, dir, "fern_02", 1, 0.5f, 70); kind_load(&nettle, dir, "nettle_plant", 1, 0.5f, 60);
    kind_load(&shrub, dir, "shrub_02", 1, 0.4f, 110); /* the meadow: thousands of procedural tufts (~60 triangles each); the scanned grass patches are ~8000 triangles a
       piece and drawing tens of thousands of them cost 160 ms of GPU per frame */
    Kind gg[3];
    const float gc[3][9] = { { 0.05f, 0.10f, 0.03f, 0.16f, 0.30f, 0.07f, 0.42f, 0.52f, 0.17f },
                             { 0.06f, 0.11f, 0.03f, 0.22f, 0.32f, 0.08f, 0.58f, 0.58f, 0.24f },
                             { 0.04f, 0.09f, 0.03f, 0.12f, 0.25f, 0.06f, 0.30f, 0.44f, 0.12f } };
    for (int k = 0; k < 3; k++) kind_grass(&gg[k], 17 + k * 31, gc[k]);
    (void)g1; (void)g2;
    for (int n = 0; n < 1600; n++) {
        float x = (urand() - 0.5f) * 92, z;
        if (n < 1000) z = centre(x) + (urand() < 0.5f ? -1 : 1) * (4.3f + urand() * 4.5f);
        else { int t = rand() % (ntree ? ntree : 1); if (!ntree) break; float an = urand() * 6.283f, r = 1.5f + urand() * 4; x = tree_x[t] + cosf(an) * r; z = tree_z[t] + sinf(an) * r; }
        if (!far_from_eyes(x, z, 1.2f) || slope_at(x, z) > 0.9f) continue;
        kind_put(urand() < 0.7f ? &fern : &nettle, x, z, urand() * 360, 1.0f + 0.9f * urand(), 0.05f);
    }
    for (int n = 0; n < 160; n++) {
        float x = (urand() - 0.5f) * 92, z = (urand() - 0.5f) * 92;
        if (fabsf(z - centre(x)) < 6.5f || !far_from_eyes(x, z, 3)) continue;
        kind_put(&shrub, x, z, urand() * 360, 0.4f + 0.4f * urand(), 0.05f);
    }
    int ng = 0;
    for (int n = 0; n < 220000; n++) {
        float x = (urand() - 0.5f) * 94, z = (urand() - 0.5f) * 94;
        if (fabsf(z - centre(x)) < 4.6f + urand() * 1.5f || slope_at(x, z) > 0.8f || !far_from_eyes(x, z, 0.8f)) continue;
        kind_put(&gg[rand() % 3], x, z, urand() * 360, 0.7f + 0.8f * urand(), 0.02f);
        ng++;
    }
    g3d_instances_set_lod_distance(getenv("DEMO_LOD") ? (float)atof(getenv("DEMO_LOD")) : 30.0f);
    /* and by size on screen: a weed drops to its simplified mesh a few metres away, a tree much farther */
    /* shadows take the simplified (pruned) vegetation from 8 m: the near cascade went 2.6 -> 0.9 ms */
    g3d_instances_set_shadow_lod(getenv("DEMO_SHLOD") ? (float)atof(getenv("DEMO_SHLOD")) : 8.0f);
    g3d_instances_set_lod_screen(getenv("DEMO_LODSCREEN") ? (float)atof(getenv("DEMO_LODSCREEN")) : 0.1f);
    g3d_instances_set_impostor_screen(getenv("DEMO_IMP") ? (float)atof(getenv("DEMO_IMP")) : 0.0f);
    printf("scenery: %d trees, %d tufts of grass\n", ntree, ng);

    /* the ground: photo textures blended by a map -- R river stones, G grass, B mossy rock, A (stored as 1 - w) forest
       floor under the trees */
    G3DTexture *L[4];
    const char *ln[4] = { "river_small_rocks", "forrest_ground_01", "mossy_rock", "brown_mud_leaves_01" };
    for (int k = 0; k < 4; k++) { snprintf(p, sizeof p, "%s/tex/%s_diff.jpg", dir, ln[k]); L[k] = g3d_texture_load_impl(p); if (L[k]) g3d_texture_upload_gpu(L[k]); }
    unsigned char *map = (unsigned char *)malloc((size_t)S * S * 4);
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            float x = ((float)i / (S - 1) - 0.5f) * WS, z = ((float)j / (S - 1) - 0.5f) * WS, a = fabsf(z - centre(x));
            float nz = 0.5f + 0.5f * sinf(x * 0.7f + z * 0.3f) * cosf(z * 0.55f - x * 0.2f);
            float wr = 1.0f - smoothstepf(4.2f, 6.0f, a + 0.8f * nz);
            if (wet_near(x, z, 0.6f)) wr = 1.0f;   /* stones wherever the water runs, also where it spread wider */
            float sl = slope_at(x, z), wb = smoothstepf(0.6f, 1.0f, sl);
            for (size_t k = 0; k < sizeof boulders / sizeof boulders[0]; k++) {
                float dx = x - boulders[k].x, dz = (z - centre(x)) - boulders[k].off;
                if (dx * dx + dz * dz < boulders[k].r * boulders[k].r * 1.4f) wb = 1.0f;
            }
            float wf = 0.0f;
            for (int t = 0; t < ntree; t++) { float d2 = (x - tree_x[t]) * (x - tree_x[t]) + (z - tree_z[t]) * (z - tree_z[t]); if (d2 < 30.0f) wf = fmaxf(wf, 1.0f - smoothstepf(6.0f, 30.0f, d2 + 8 * nz)); }
            wb = fmaxf(wb, 0.0f) * (1.0f - wr * 0.5f);
            wf *= (1.0f - wr) * (1.0f - wb);
            float wg = fmaxf(1.0f - wr - wb - wf, 0.0f), sum = wr + wg + wb + wf;
            unsigned char *o = map + ((size_t)j * S + i) * 4;
            o[0] = (unsigned char)(255 * wr / sum); o[1] = (unsigned char)(255 * wg / sum); o[2] = (unsigned char)(255 * wb / sum);
            o[3] = (unsigned char)(255 - 255 * wf / sum);
        }
    G3DTexture *mt = g3d_texture_create_from_data("river_splat", S, S, 4, map);
    free(map);
    if (mt) g3d_texture_upload_gpu(mt);
    G3DMaterial *m = g3d_material_impl_get(material);
    if (m && mt) {
        static G3DSplatSet set;
        set.map = mt; for (int k = 0; k < 4; k++) set.layer[k] = L[k]; set.scale = 0.33f;
        m->splat = &set;
        g3d_material_impl_set_color(material, 0.32f, 0.30f, 0.24f, 1);
    }
}

/* the camera spots (the shots below): nothing big may stand on them */
static int far_from_eyes(float x, float z, float r) {
    const float e[3][2] = { { 22.0f, 0 }, { -30.0f, 0 }, { 33.0f, 0 } };
    float ez[3] = { centre(22.0f) + 5.0f, centre(-20.0f) - 22.0f, centre(33.0f) - 6.0f };
    for (int k = 0; k < 3; k++) { float dx = x - e[k][0], dz = z - ez[k]; if (dx * dx + dz * dz < r * r) return 0; }
    return 1;
}
static double now_ms(void) { return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency(); }

int main(int argc, char **argv) {
    int frames = argc > 1 ? atoi(argv[1]) : 300;
    const char *out = argc > 2 ? argv[2] : NULL;
    int shot = getenv("DEMO_CAM") ? atoi(getenv("DEMO_CAM")) : 0;
    SDL_Init(SDL_INIT_VIDEO);
    SDL_Window *win = SDL_CreateWindow("demo_river", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, W, H, SDL_WINDOW_VULKAN);
#ifdef G3D_HAVE_VULKAN
    if (rhi_vk_init(win)) return 2;
    rhi_select_backend(RHI_BACKEND_VULKAN); rhi_vk_set_vsync(frames <= 0 && !getenv("DEMO_NOVSYNC"));
#else
    return 2;
#endif
    if (!g3d_renderer_init(W, H)) { fprintf(stderr, "renderer_init failed\n"); return 3; }
    G3DCamera *cam = g3d_camera_impl_create(0);
    cam->fov = 60; cam->near_plane = 0.1f; cam->far_plane = 600; cam->aspect_ratio = (float)W / H;
    g3d_renderer_set_target(0); g3d_renderer_set_viewport_physical(0, 0, W, H);
    g3d_renderer_set_camera(cam);
    int sc = g3d_scene_impl_create("river"); g3d_scene_impl_set_active(sc);
    g3d_sky_set_gradient(0.35f, 0.55f, 0.95f, 0.75f, 0.85f, 1.0f);
    int sun = g3d_light_impl_create(G3D_LIGHT_TYPE_DIRECTIONAL, 1.0f, 0.95f, 0.85f);
    g3d_light_impl_set_direction(sun, 0.4f, -1.0f, 0.3f); g3d_light_impl_set_intensity(sun, 3.0f);
    g3d_scene_impl_add_light(sc, sun);
    g3d_renderer_set_ambient_light(vec3_make(0.45f, 0.55f, 0.75f), 0.4f);
    g3d_renderer_set_shadows(1);

    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++)
            terr[j * S + i] = height(((float)i / (S - 1) - 0.5f) * WS, ((float)j / (S - 1) - 0.5f) * WS);
    G3DMesh *tm = g3d_primitive_terrain_from_heights(S, WS, terr, 1.0f);   /* UV 0..1: the blend map covers the terrain once */
    g3d_mesh_upload_gpu(tm);
    int mat = g3d_material_impl_create(); g3d_material_impl_set_color(mat, 0.20f, 0.19f, 0.15f, 1);
    G3DMaterial *m = g3d_material_impl_get(mat); if (m) { m->roughness = 0.95f; m->metallic = 0.0f; }
    int e = g3d_entity_impl_spawn(sc, 0, 0, 0, 0);
    G3DEntity *en = g3d_entity_impl_get(e); en->mesh = tm; en->model_id = 0;
    g3d_entity_impl_set_material(e, mat);

    /* Water styles: running water is a clear green-brown forest river; still pools are darker and glassier. A
       DEMO_ZONE adds a muddy patch painted over the field to try the zones. */
    {
        int rio = g3d_water_style_create(), lago = g3d_water_style_create();
        g3d_water_style_set_optics(rio, 0.55f, 0.15f, 0.28f, 0.025f, 0.055f, 0.040f, 0.05f);
        g3d_water_style_set_optics(lago, 0.70f, 0.22f, 0.30f, 0.012f, 0.035f, 0.030f, 0.03f);
        g3d_water_style_set_ripples(lago, 0.45f, 1.6f);
        g3d_water_style_set_classes(0, lago, rio);
        if (getenv("DEMO_ZONE")) {
            int barro = g3d_water_style_create();
            g3d_water_style_set_optics(barro, 2.2f, 2.0f, 1.9f, 0.30f, 0.21f, 0.10f, 0.08f);
            g3d_water_style_set_foam(barro, 0.9f);
            g3d_water_style_zone(barro, (float)atof(getenv("DEMO_ZONE")), centre((float)atof(getenv("DEMO_ZONE"))), 9.0f, 4.0f);
        }
        const char *tn = getenv("DEMO_WATER_NORMAL"), *tf = getenv("DEMO_WATER_FOAM");
        if (tn || tf) g3d_water_style_set_texture(rio, tn, tf);
    }
    if (getenv("DEMO_NOCAUST")) g3d_water_render_set_caustics(0.0f);
    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_set_evaporation(0.003f);   /* splashes on the banks dry up; the river itself barely notices */
    const float cw = WS / (S - 1), Q = 7.0f;             /* m3/s */
    g3d_waterfield_add_spring(-46.0f, centre(-46.0f), Q / (cw * cw));
    double t0 = now_ms();
    g3d_waterfield_settle(150.0f);                        /* let it fill the course and reach the edge */
    printf("solver %s: 150 s of river settled in %.0f ms\n",
           g3d_waterfield_get_solver() == G3D_WATER_SOLVER_SWE ? "SWE" : "pipes", now_ms() - t0);
    /* after the water: nothing may grow where it runs */
    if (!getenv("DEMO_BARE")) {
        scenery(mat);
        /* late afternoon: a low warm sun through a haze over the river, light shafts between the trees */
        g3d_light_impl_set_direction(sun, 0.55f, -0.5f, 0.45f); g3d_light_impl_set_intensity(sun, getenv("DEMO_SUN") ? atof(getenv("DEMO_SUN")) : 2.6f);
        g3d_light_impl_set_color(sun, 1.0f, 0.86f, 0.68f);
        g3d_sky_set_gradient(0.42f, 0.58f, 0.82f, 0.86f, 0.84f, 0.80f);
        g3d_renderer_set_ambient_light(vec3_make(0.55f, 0.62f, 0.72f), getenv("DEMO_AMB") ? atof(getenv("DEMO_AMB")) : 0.22f);
        if (!getenv("DEMO_NOFOG")) {
            g3d_renderer_set_fog(1, vec3_make(0.62f, 0.66f, 0.68f), 40.0f, 260.0f);
            g3d_renderer_set_volumetric_fog(1, getenv("DEMO_VFOG") ? atof(getenv("DEMO_VFOG")) : 0.01f, 5.0f, 0.3f, 0.65f);
        }
        g3d_renderer_set_ssao(1, 0.6f, 1.0f);
        g3d_renderer_set_tonemap(1);
        g3d_renderer_set_exposure(getenv("DEMO_EXPO") ? atof(getenv("DEMO_EXPO")) : 0.8f);
        g3d_renderer_set_bloom(1, 0.25f, 1.2f);
        g3d_post_set_grading(0.12f, 0.0f, 1.15f, 1.3f);   /* a warm afternoon, a graded look */
        g3d_post_set_lens(0.28f, 0.0f, 0.0f);
    }

    double cpu = 0, sim = 0; int counted = 0;
    int quit = 0;
    if (getenv("DEMO_VERBOSE")) printf("shot %d\n", shot);
    for (int f = 0; (frames <= 0 || f < frames) && !quit; f++) {
        Vec3 eye, at;
        float ex, ez, ax, az, ey, ay;
        if (shot == 3)      { ex = -55.0f; ez = -60.0f; ey = 70.0f; ax = 0.0f; az = 0.0f; ay = 6.0f; }        /* the whole course */
        else if (shot == 1) { ex = -30.0f; ez = centre(-20.0f) - 22.0f; ey = 0.0f; ax = -18.0f; az = centre(-18.0f); ay = 0.0f; }
        else if (shot == 2) { ex = 33.0f; ez = centre(33.0f) - 6.0f; ey = 0.0f; ax = 22.0f; az = centre(22.0f); ay = 0.0f; }
        else                { ex = 22.0f; ez = centre(22.0f) + 5.0f; ey = 0.0f; ax = 11.0f; az = centre(11.0f); ay = 0.0f; }
        if (shot != 3) {    /* heights from the ground itself */
            ey = height(ex, ez) + (shot == 1 ? 16.0f : 3.5f);
            ay = bed(ax) - 0.6f;
        }
        eye = vec3_make(ex, ey, ez); at = vec3_make(ax, ay, az);
        cam->position = eye;
        g3d_camera_look_at_impl(cam, at, vec3_make(0, 1, 0)); g3d_camera_update(cam);
        if (out && f == frames - 1) setenv("G3D_VK_SHOT", out, 1);
        rhi_vk_begin_frame();
        double a = now_ms();
        g3d_renderer_render(); g3d_renderer_end_frame();
        double b = now_ms();
        rhi_vk_present();
        double c = now_ms();
        if (f >= frames / 2 && f < frames - 1) { cpu += b - a; sim += c - a; counted++; }
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) quit = 1;
            else if (ev.type == SDL_KEYDOWN) {
                SDL_Keycode k = ev.key.keysym.sym;
                if (k == SDLK_ESCAPE) quit = 1;
                else if (k >= SDLK_1 && k <= SDLK_4) shot = (int)(k - SDLK_1);
            }
        }
    }
    printf("render CPU %.2f ms, frame %.2f ms\n", counted ? cpu / counted : 0.0, counted ? sim / counted : 0.0);
    return 0;
}
