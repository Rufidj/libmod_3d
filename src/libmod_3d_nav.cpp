/*
 * libmod_3d_nav.cpp - navigation for the AI (see libmod_3d_nav.h). Recast/Detour/DetourCrowd 1.6.0 in third_party/recast/.
 *
 * Tiled build (like RecastDemo's Sample_TileMesh): each tile rasterizes only the triangles that touch it, so tiles are
 * spread over threads and a big world does not need a single giant height field. The geometry comes from the
 * collision world (relief + static Jolt + boxes).
 */
#include "libmod_3d_nav.h"
#include "libmod_3d_log.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_math.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_physics.h"
#include "libmod_3d_scenefile.h"

#include "../third_party/recast/Recast.h"
#include "../third_party/recast/DetourNavMesh.h"
#include "../third_party/recast/DetourNavMeshBuilder.h"
#include "../third_party/recast/DetourNavMeshQuery.h"
#include "../third_party/recast/DetourCrowd.h"

#include <SDL.h>
#include <vector>
#include <atomic>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cfloat>

#ifdef USE_JOLT
extern "C" int g3d_jolt_static_triangles(float **out);
#endif

/* ------------------------------------------------------------------ estado */

struct NavCfg { float radius, height, climb, slope, cs, ch; int tile; };

static dtNavMesh      *g_nav;
static dtNavMeshQuery *g_q;
static dtCrowd        *g_crowd;
static dtQueryFilter   g_filter;
static NavCfg          g_cfg;
static int             g_sources = G3D_NAV_SRC_TERRAIN | G3D_NAV_SRC_STATIC | G3D_NAV_SRC_BOXES;
static float           g_orig[3];          /* corner of tile (0,0) */
static float           g_ymin, g_ymax;     /* height of the world at build time */
static int             g_dirty_draw = 1;   /* the mesh changed: rebuild what the debug mode draws */

static float g_path[G3D_NAV_MAX_PATH * 3];
static int   g_path_n, g_path_partial;
static float g_pt[3];

struct AgentExtra { int on; float target[3]; int has_target; };
static AgentExtra g_ag[G3D_NAV_MAX_AGENTS];

static unsigned int g_rng = 0x9E3779B9u;
static float frand() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return (g_rng & 0xFFFFFF) / 16777216.0f; }

/* --------------------------------------------------------------- geometria */

struct Geo {
    std::vector<float> v;                  /* 9 floats per triangle, in world space */
    float bmin[3], bmax[3];
    int tw, th; float tws;                 /* tiles in X and Z, tile width in the world */
    std::vector<std::vector<int>> bins;    /* triangles each tile touches (with its border) */
};

static void tri_push(std::vector<float> &v, const float *a, const float *b, const float *c) {
    v.insert(v.end(), a, a + 3); v.insert(v.end(), b, b + 3); v.insert(v.end(), c, c + 3);
}

static void box_push(std::vector<float> &v, const float mn[3], const float mx[3]) {
    float p[8][3];
    for (int i = 0; i < 8; i++) { p[i][0] = (i & 1) ? mx[0] : mn[0]; p[i][1] = (i & 2) ? mx[1] : mn[1]; p[i][2] = (i & 4) ? mx[2] : mn[2]; }
    /* faces pointing out (normal = (b-a)x(c-a)): up, down, -x, +x, -z, +z */
    static const int f[6][4] = { {2, 6, 7, 3}, {0, 1, 5, 4}, {0, 4, 6, 2}, {1, 3, 7, 5}, {0, 2, 3, 1}, {4, 5, 7, 6} };
    for (int k = 0; k < 6; k++) { tri_push(v, p[f[k][0]], p[f[k][1]], p[f[k][2]]); tri_push(v, p[f[k][0]], p[f[k][2]], p[f[k][3]]); }
}

static void geo_gather(Geo &g) {
    g.v.clear();
    if (g_sources & G3D_NAV_SRC_TERRAIN) {
        const float *H = nullptr; int side = 0; float ws = 0.0f;
        if (g3d_scene_heightfield(&H, &side, &ws) && side >= 2) {
            float cell = ws / (float)(side - 1), o = -ws * 0.5f;
            g.v.reserve((size_t)(side - 1) * (side - 1) * 18);
            for (int iz = 0; iz + 1 < side; iz++)
                for (int ix = 0; ix + 1 < side; ix++) {
                    float a[3] = { o + ix * cell,       H[iz * side + ix],           o + iz * cell };
                    float b[3] = { o + (ix + 1) * cell, H[iz * side + ix + 1],       o + iz * cell };
                    float c[3] = { o + ix * cell,       H[(iz + 1) * side + ix],     o + (iz + 1) * cell };
                    float d[3] = { o + (ix + 1) * cell, H[(iz + 1) * side + ix + 1], o + (iz + 1) * cell };
                    tri_push(g.v, a, c, b); tri_push(g.v, b, c, d);    /* normal towards +Y */
                }
        }
    }
#ifdef USE_JOLT
    if (g_sources & G3D_NAV_SRC_STATIC) {
        float *t = nullptr; int n = g3d_jolt_static_triangles(&t);
        if (n > 0) g.v.insert(g.v.end(), t, t + (size_t)n * 9);
        free(t);
    }
#endif
    if (g_sources & G3D_NAV_SRC_BOXES) {
        float mn[3], mx[3];
        for (int i = 0, n = g3d_collider_box_max(); i < n; i++) if (g3d_collider_box_get(i, mn, mx)) box_push(g.v, mn, mx);
    }
    for (int k = 0; k < 3; k++) { g.bmin[k] = FLT_MAX; g.bmax[k] = -FLT_MAX; }
    for (size_t i = 0; i < g.v.size(); i += 3)
        for (int k = 0; k < 3; k++) { if (g.v[i + k] < g.bmin[k]) g.bmin[k] = g.v[i + k]; if (g.v[i + k] > g.bmax[k]) g.bmax[k] = g.v[i + k]; }
}

/* Distributes the triangles into the tiles of the grid starting at g_orig (with a 'border' margin). */
static void geo_bin(Geo &g, float border) {
    g.tws = g_cfg.tile * g_cfg.cs;
    g.tw = (int)ceilf((g.bmax[0] - g_orig[0]) / g.tws); if (g.tw < 1) g.tw = 1;
    g.th = (int)ceilf((g.bmax[2] - g_orig[2]) / g.tws); if (g.th < 1) g.th = 1;
    g.bins.assign((size_t)g.tw * g.th, std::vector<int>());
    int nt = (int)(g.v.size() / 9);
    for (int t = 0; t < nt; t++) {
        const float *p = &g.v[(size_t)t * 9];
        float x0 = fminf(p[0], fminf(p[3], p[6])) - border, x1 = fmaxf(p[0], fmaxf(p[3], p[6])) + border;
        float z0 = fminf(p[2], fminf(p[5], p[8])) - border, z1 = fmaxf(p[2], fmaxf(p[5], p[8])) + border;
        int ax = (int)floorf((x0 - g_orig[0]) / g.tws), bx = (int)floorf((x1 - g_orig[0]) / g.tws);
        int az = (int)floorf((z0 - g_orig[2]) / g.tws), bz = (int)floorf((z1 - g_orig[2]) / g.tws);
        if (ax < 0) ax = 0; if (az < 0) az = 0; if (bx >= g.tw) bx = g.tw - 1; if (bz >= g.th) bz = g.th - 1;
        for (int z = az; z <= bz; z++) for (int x = ax; x <= bx; x++) g.bins[(size_t)z * g.tw + x].push_back(t);
    }
}

/* ------------------------------------------------------------ one tile */

struct TileOut { int tx, ty; unsigned char *data; int size; };

static unsigned char *build_tile(const Geo &g, int tx, int ty, int *out_size, rcContext *ctx) {
    *out_size = 0;
    const std::vector<int> &bin = g.bins[(size_t)ty * g.tw + tx];
    if (bin.empty()) return nullptr;

    rcConfig cfg; memset(&cfg, 0, sizeof cfg);
    cfg.cs = g_cfg.cs; cfg.ch = g_cfg.ch;
    cfg.walkableSlopeAngle = g_cfg.slope;
    cfg.walkableHeight = (int)ceilf(g_cfg.height / cfg.ch);
    cfg.walkableClimb = (int)floorf(g_cfg.climb / cfg.ch);
    cfg.walkableRadius = (int)ceilf(g_cfg.radius / cfg.cs);
    cfg.maxEdgeLen = (int)(12.0f / cfg.cs);
    cfg.maxSimplificationError = 1.3f;
    cfg.minRegionArea = 8 * 8;
    cfg.mergeRegionArea = 20 * 20;
    cfg.maxVertsPerPoly = DT_VERTS_PER_POLYGON;
    cfg.tileSize = g_cfg.tile;
    cfg.borderSize = cfg.walkableRadius + 3;
    cfg.width = cfg.height = cfg.tileSize + cfg.borderSize * 2;
    cfg.detailSampleDist = cfg.cs * 6.0f < 0.9f ? 0.0f : cfg.cs * 6.0f;
    cfg.detailSampleMaxError = cfg.ch;
    cfg.bmin[0] = g_orig[0] + tx * g.tws - cfg.borderSize * cfg.cs;
    cfg.bmin[1] = g_ymin;
    cfg.bmin[2] = g_orig[2] + ty * g.tws - cfg.borderSize * cfg.cs;
    cfg.bmax[0] = g_orig[0] + (tx + 1) * g.tws + cfg.borderSize * cfg.cs;
    cfg.bmax[1] = g_ymax;
    cfg.bmax[2] = g_orig[2] + (ty + 1) * g.tws + cfg.borderSize * cfg.cs;

    /* triangles of this tile; walkable those within the slope */
    std::vector<float> v; v.reserve(bin.size() * 9);
    std::vector<unsigned char> area(bin.size());
    const float cmin = cosf(g_cfg.slope * 0.01745329252f);
    for (size_t i = 0; i < bin.size(); i++) {
        const float *p = &g.v[(size_t)bin[i] * 9];
        v.insert(v.end(), p, p + 9);
        float e0[3] = { p[3] - p[0], p[4] - p[1], p[5] - p[2] }, e1[3] = { p[6] - p[0], p[7] - p[1], p[8] - p[2] };
        float n[3] = { e0[1] * e1[2] - e0[2] * e1[1], e0[2] * e1[0] - e0[0] * e1[2], e0[0] * e1[1] - e0[1] * e1[0] };
        float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        area[i] = (l > 1e-12f && n[1] / l > cmin) ? RC_WALKABLE_AREA : RC_NULL_AREA;
    }

    unsigned char *nav = nullptr;
    rcHeightfield *solid = rcAllocHeightfield();
    rcCompactHeightfield *chf = nullptr; rcContourSet *cset = nullptr; rcPolyMesh *pm = nullptr; rcPolyMeshDetail *dm = nullptr;
    do {
        if (!solid || !rcCreateHeightfield(ctx, *solid, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch)) break;
        if (!rcRasterizeTriangles(ctx, v.data(), area.data(), (int)bin.size(), *solid, cfg.walkableClimb)) break;
        rcFilterLowHangingWalkableObstacles(ctx, cfg.walkableClimb, *solid);
        rcFilterLedgeSpans(ctx, cfg.walkableHeight, cfg.walkableClimb, *solid);
        rcFilterWalkableLowHeightSpans(ctx, cfg.walkableHeight, *solid);
        chf = rcAllocCompactHeightfield();
        if (!chf || !rcBuildCompactHeightfield(ctx, cfg.walkableHeight, cfg.walkableClimb, *solid, *chf)) break;
        rcFreeHeightField(solid); solid = nullptr;
        if (!rcErodeWalkableArea(ctx, cfg.walkableRadius, *chf)) break;
        if (!rcBuildDistanceField(ctx, *chf)) break;
        if (!rcBuildRegions(ctx, *chf, cfg.borderSize, cfg.minRegionArea, cfg.mergeRegionArea)) break;
        cset = rcAllocContourSet();
        if (!cset || !rcBuildContours(ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset)) break;
        if (cset->nconts == 0) break;
        pm = rcAllocPolyMesh();
        if (!pm || !rcBuildPolyMesh(ctx, *cset, cfg.maxVertsPerPoly, *pm)) break;
        dm = rcAllocPolyMeshDetail();
        if (!dm || !rcBuildPolyMeshDetail(ctx, *pm, *chf, cfg.detailSampleDist, cfg.detailSampleMaxError, *dm)) break;
        if (pm->nverts >= 0xffff || pm->npolys == 0) break;
        for (int i = 0; i < pm->npolys; i++) { pm->flags[i] = pm->areas[i] == RC_WALKABLE_AREA ? 1 : 0; if (pm->areas[i] == RC_WALKABLE_AREA) pm->areas[i] = 0; }

        dtNavMeshCreateParams p; memset(&p, 0, sizeof p);
        p.verts = pm->verts; p.vertCount = pm->nverts;
        p.polys = pm->polys; p.polyAreas = pm->areas; p.polyFlags = pm->flags; p.polyCount = pm->npolys; p.nvp = pm->nvp;
        p.detailMeshes = dm->meshes; p.detailVerts = dm->verts; p.detailVertsCount = dm->nverts;
        p.detailTris = dm->tris; p.detailTriCount = dm->ntris;
        p.walkableHeight = g_cfg.height; p.walkableRadius = g_cfg.radius; p.walkableClimb = g_cfg.climb;
        p.tileX = tx; p.tileY = ty; p.tileLayer = 0;
        rcVcopy(p.bmin, pm->bmin); rcVcopy(p.bmax, pm->bmax);
        p.cs = cfg.cs; p.ch = cfg.ch; p.buildBvTree = true;
        if (!dtCreateNavMeshData(&p, &nav, out_size)) { nav = nullptr; *out_size = 0; }
    } while (0);
    rcFreeHeightField(solid); rcFreeCompactHeightfield(chf); rcFreeContourSet(cset); rcFreePolyMeshDetail(dm); rcFreePolyMesh(pm);
    return nav;
}

/* Builds the tiles of the list in parallel and adds them to the mesh (removing any that was there). */
static int build_tiles(const Geo &g, std::vector<TileOut> &todo) {
    std::atomic<int> next(0);
    auto work = [&]() {
        rcContext ctx(false);
        for (;;) {
            int i = next.fetch_add(1);
            if (i >= (int)todo.size()) break;
            todo[i].data = build_tile(g, todo[i].tx, todo[i].ty, &todo[i].size, &ctx);
        }
    };
    int nth = (int)std::thread::hardware_concurrency(); if (nth < 1) nth = 1; if (nth > 16) nth = 16;
#if defined(__EMSCRIPTEN__) || defined(__vita__)
    nth = 1;
#endif
    if (nth > (int)todo.size()) nth = (int)todo.size();
    std::vector<std::thread> th;
    for (int i = 1; i < nth; i++) th.emplace_back(work);
    work();
    for (auto &t : th) t.join();
    int n = 0;
    for (auto &t : todo) {
        dtTileRef old = g_nav->getTileRefAt(t.tx, t.ty, 0);
        if (old) g_nav->removeTile(old, nullptr, nullptr);
        if (!t.data) continue;
        if (dtStatusFailed(g_nav->addTile(t.data, t.size, DT_TILE_FREE_DATA, 0, nullptr))) dtFree(t.data);
        else n++;
    }
    return n;
}

/* ------------------------------------------------------------ multitud */

static void crowd_init(float max_radius) {
    if (g_crowd) dtFreeCrowd(g_crowd);
    g_crowd = dtAllocCrowd();
    if (!g_crowd || !g_crowd->init(G3D_NAV_MAX_AGENTS, max_radius, g_nav)) { dtFreeCrowd(g_crowd); g_crowd = nullptr; return; }
    dtObstacleAvoidanceParams op; memcpy(&op, g_crowd->getObstacleAvoidanceParams(0), sizeof op);
    static const unsigned char divs[4] = { 5, 5, 7, 7 }, rings[4] = { 2, 2, 2, 3 }, depth[4] = { 1, 2, 3, 3 };
    for (int i = 0; i < 4; i++) {   /* RecastDemo's four levels: low, medium, good, high */
        op.velBias = 0.5f; op.adaptiveDivs = divs[i]; op.adaptiveRings = rings[i]; op.adaptiveDepth = depth[i];
        g_crowd->setObstacleAvoidanceParams(i, &op);
    }
    memset(g_ag, 0, sizeof g_ag);
}

static void nav_after_change(void) {
    if (!g_q) g_q = dtAllocNavMeshQuery();
    g_q->init(g_nav, 4096);
    crowd_init(fmaxf(g_cfg.radius * 4.0f, 2.0f));
    g_path_n = 0; g_dirty_draw = 1;
}

/* ------------------------------------------------------------------ API */

extern "C" {

void g3d_nav_set_sources(int mask) { g_sources = mask; }

void g3d_nav_clear(void) {
    if (g_crowd) { dtFreeCrowd(g_crowd); g_crowd = nullptr; }
    if (g_q) { dtFreeNavMeshQuery(g_q); g_q = nullptr; }
    if (g_nav) { dtFreeNavMesh(g_nav); g_nav = nullptr; }
    memset(g_ag, 0, sizeof g_ag); g_path_n = 0; g_dirty_draw = 1;
}

int g3d_nav_ready(void) { return g_nav && g_q ? 1 : 0; }

int g3d_nav_build(float radius, float height, float max_climb, float max_slope, float cell_size) {
    Uint32 t0 = SDL_GetTicks();
    g3d_nav_clear();
    g_cfg.radius = radius > 0.01f ? radius : 0.5f;
    g_cfg.height = height > 0.05f ? height : 2.0f;
    g_cfg.climb  = max_climb >= 0.0f ? max_climb : 0.4f;
    g_cfg.slope  = max_slope > 0.0f && max_slope < 90.0f ? max_slope : 45.0f;
    g_cfg.cs     = cell_size > 0.01f ? cell_size : fmaxf(g_cfg.radius * 0.5f, 0.05f);
    g_cfg.ch     = fmaxf(g_cfg.cs * 0.5f, 0.02f);
    g_cfg.tile   = 64;

    Geo g; geo_gather(g);
    if (g.v.empty()) { g3d_log(G3D_LOG_WARN, "nav: no geometry (neither terrain nor colliders)\n"); return -1; }
    g_orig[0] = g.bmin[0]; g_orig[1] = g.bmin[1]; g_orig[2] = g.bmin[2];
    g_ymin = g.bmin[1] - 1.0f; g_ymax = g.bmax[1] + g_cfg.height + 1.0f;
    for (;;) {   /* up to 16384 tiles (the bits of Detour's reference) */
        float tws = g_cfg.tile * g_cfg.cs;
        long n = (long)ceilf((g.bmax[0] - g.bmin[0]) / tws) * (long)ceilf((g.bmax[2] - g.bmin[2]) / tws);
        if (n <= 16384 || g_cfg.tile >= 1024) break;
        g_cfg.tile *= 2;
    }
    int border = (int)ceilf(g_cfg.radius / g_cfg.cs) + 3;
    geo_bin(g, border * g_cfg.cs);

    int tiles = g.tw * g.th, tb = 0;
    while ((1 << tb) < tiles) tb++;
    if (tb > 14) tb = 14;
    dtNavMeshParams np; memset(&np, 0, sizeof np);
    rcVcopy(np.orig, g_orig);
    np.tileWidth = np.tileHeight = g.tws;
    np.maxTiles = 1 << tb; np.maxPolys = 1 << (22 - tb);
    g_nav = dtAllocNavMesh();
    if (!g_nav || dtStatusFailed(g_nav->init(&np))) { g3d_nav_clear(); return -1; }

    std::vector<TileOut> todo;
    for (int y = 0; y < g.th; y++) for (int x = 0; x < g.tw; x++) todo.push_back({ x, y, nullptr, 0 });
    int made = build_tiles(g, todo);
    nav_after_change();

    int polys = 0;
    const dtNavMesh *cn = g_nav;
    for (int i = 0; i < cn->getMaxTiles(); i++) { const dtMeshTile *t = cn->getTile(i); if (t && t->header) polys += t->header->polyCount; }
    g3d_log(G3D_LOG_INFO, "nav: %d triangles -> %d tiles of %dx%d (%d with ground), %d polygons, cell %.2f, %u ms\n",
            (int)(g.v.size() / 9), tiles, g_cfg.tile, g_cfg.tile, made, polys, g_cfg.cs, SDL_GetTicks() - t0);
    return polys;
}

int g3d_nav_rebuild_area(float minx, float minz, float maxx, float maxz) {
    if (!g_nav) return 0;
    Geo g; geo_gather(g);
    /* the grid is the build one: what falls outside it is not rebuilt */
    g.bmax[0] = fmaxf(g.bmax[0], g_orig[0] + 1.0f); g.bmax[2] = fmaxf(g.bmax[2], g_orig[2] + 1.0f);
    int border = (int)ceilf(g_cfg.radius / g_cfg.cs) + 3;
    geo_bin(g, border * g_cfg.cs);
    float m = border * g_cfg.cs;
    int ax = (int)floorf((minx - m - g_orig[0]) / g.tws), bx = (int)floorf((maxx + m - g_orig[0]) / g.tws);
    int az = (int)floorf((minz - m - g_orig[2]) / g.tws), bz = (int)floorf((maxz + m - g_orig[2]) / g.tws);
    if (ax < 0) ax = 0; if (az < 0) az = 0; if (bx >= g.tw) bx = g.tw - 1; if (bz >= g.th) bz = g.th - 1;
    std::vector<TileOut> todo;
    for (int y = az; y <= bz; y++) for (int x = ax; x <= bx; x++) todo.push_back({ x, y, nullptr, 0 });
    if (todo.empty()) return 0;
    build_tiles(g, todo);
    g_dirty_draw = 1;
    return (int)todo.size();
}

/* Own format: header + parameters + tiles as they are (Detour data, ready for addTile). */
struct NavFileHdr { char magic[4]; int version, ntiles; dtNavMeshParams params; NavCfg cfg; float orig[3], ymin, ymax; };

int g3d_nav_save(const char *path) {
    if (!g_nav || !path) return 0;
    FILE *f = fopen(path, "wb"); if (!f) return 0;
    const dtNavMesh *cn = g_nav;
    NavFileHdr h; memset(&h, 0, sizeof h); memcpy(h.magic, "G3NV", 4); h.version = 1;
    for (int i = 0; i < cn->getMaxTiles(); i++) { const dtMeshTile *t = cn->getTile(i); if (t && t->header && t->dataSize) h.ntiles++; }
    memcpy(&h.params, g_nav->getParams(), sizeof h.params); h.cfg = g_cfg;
    rcVcopy(h.orig, g_orig); h.ymin = g_ymin; h.ymax = g_ymax;
    fwrite(&h, sizeof h, 1, f);
    for (int i = 0; i < cn->getMaxTiles(); i++) {
        const dtMeshTile *t = cn->getTile(i);
        if (!t || !t->header || !t->dataSize) continue;
        int sz = t->dataSize; fwrite(&sz, sizeof sz, 1, f); fwrite(t->data, 1, sz, f);
    }
    int ok = !ferror(f); fclose(f);
    return ok;
}

int g3d_nav_load(const char *path) {
    FILE *f = path ? fopen(path, "rb") : nullptr; if (!f) return 0;
    NavFileHdr h;
    if (fread(&h, sizeof h, 1, f) != 1 || memcmp(h.magic, "G3NV", 4) || h.version != 1) { fclose(f); return 0; }
    g3d_nav_clear();
    g_cfg = h.cfg; rcVcopy(g_orig, h.orig); g_ymin = h.ymin; g_ymax = h.ymax;
    g_nav = dtAllocNavMesh();
    if (!g_nav || dtStatusFailed(g_nav->init(&h.params))) { fclose(f); g3d_nav_clear(); return 0; }
    for (int i = 0; i < h.ntiles; i++) {
        int sz = 0; if (fread(&sz, sizeof sz, 1, f) != 1 || sz <= 0) break;
        unsigned char *d = (unsigned char *)dtAlloc(sz, DT_ALLOC_PERM);
        if (!d || fread(d, 1, sz, f) != (size_t)sz) { dtFree(d); break; }
        if (dtStatusFailed(g_nav->addTile(d, sz, DT_TILE_FREE_DATA, 0, nullptr))) dtFree(d);
    }
    fclose(f);
    nav_after_change();
    return 1;
}

static dtPolyRef nearest(const float *p, float *out) {
    if (!g_q) return 0;
    float ext[3] = { g_cfg.radius * 4.0f + 1.0f, g_cfg.height * 2.0f + 2.0f, g_cfg.radius * 4.0f + 1.0f };
    dtPolyRef r = 0;
    if (dtStatusFailed(g_q->findNearestPoly(p, ext, &g_filter, &r, out))) return 0;
    if (!r) {   /* far from the mesh: search a much bigger box */
        float big[3] = { 32.0f, 64.0f, 32.0f };
        if (dtStatusFailed(g_q->findNearestPoly(p, big, &g_filter, &r, out))) return 0;
    }
    return r;
}

int g3d_nav_path(float sx, float sy, float sz, float ex, float ey, float ez) {
    g_path_n = 0; g_path_partial = 0;
    if (!g_q) return 0;
    float s[3] = { sx, sy, sz }, e[3] = { ex, ey, ez }, ns[3], ne[3];
    dtPolyRef rs = nearest(s, ns), re = nearest(e, ne);
    if (!rs || !re) return 0;
    static dtPolyRef polys[1024]; int np = 0;
    dtStatus st = g_q->findPath(rs, re, ns, ne, &g_filter, polys, &np, 1024);
    if (dtStatusFailed(st) || np <= 0) return 0;
    if (polys[np - 1] != re || dtStatusDetail(st, DT_PARTIAL_RESULT)) {   /* unreachable: to the closest point of the last polygon */
        g_path_partial = 1;
        g_q->closestPointOnPoly(polys[np - 1], e, ne, nullptr);
    }
    int n = 0;
    g_q->findStraightPath(ns, ne, polys, np, g_path, nullptr, nullptr, &n, G3D_NAV_MAX_PATH, 0);
    g_path_n = n;
    return n;
}

int g3d_nav_path_point(int i, float *x, float *y, float *z) {
    if (i < 0 || i >= g_path_n) return 0;
    if (x) *x = g_path[i * 3]; if (y) *y = g_path[i * 3 + 1]; if (z) *z = g_path[i * 3 + 2];
    return 1;
}
int g3d_nav_path_partial(void) { return g_path_partial; }

int g3d_nav_nearest(float x, float y, float z) {
    float p[3] = { x, y, z };
    return nearest(p, g_pt) ? 1 : 0;
}
int g3d_nav_random(void) {
    if (!g_q) return 0;
    dtPolyRef r;
    return dtStatusSucceed(g_q->findRandomPoint(&g_filter, frand, &r, g_pt)) ? 1 : 0;
}
int g3d_nav_random_near(float x, float y, float z, float radius) {
    float p[3] = { x, y, z }, np[3];
    dtPolyRef s = nearest(p, np); if (!s) return 0;
    dtPolyRef r;
    return dtStatusSucceed(g_q->findRandomPointAroundCircle(s, np, radius, &g_filter, frand, &r, g_pt)) ? 1 : 0;
}
void g3d_nav_point(float *x, float *y, float *z) { if (x) *x = g_pt[0]; if (y) *y = g_pt[1]; if (z) *z = g_pt[2]; }

int g3d_nav_raycast(float sx, float sy, float sz, float ex, float ey, float ez) {
    float s[3] = { sx, sy, sz }, ns[3];
    dtPolyRef r = nearest(s, ns); if (!r) return 0;
    float e[3] = { ex, ns[1], ez }, t = 0.0f, nrm[3];
    dtPolyRef path[256]; int np = 0;
    if (dtStatusFailed(g_q->raycast(r, ns, e, &g_filter, &t, nrm, path, &np, 256))) return 0;
    float k = t > 1.0f ? 1.0f : t;
    for (int i = 0; i < 3; i++) g_pt[i] = ns[i] + (e[i] - ns[i]) * k;
    if (np > 0) { float h; if (dtStatusSucceed(g_q->getPolyHeight(path[np - 1], g_pt, &h))) g_pt[1] = h; }
    (void)ey;
    return t >= 1.0f ? 1 : 0;
}

/* --------------------------------------------------------------- agentes */

static dtCrowdAgentParams agent_params(float radius, float height, float speed) {
    dtCrowdAgentParams p; memset(&p, 0, sizeof p);
    p.radius = radius; p.height = height;
    p.maxSpeed = speed; p.maxAcceleration = speed * 4.0f;
    p.collisionQueryRange = radius * 12.0f; p.pathOptimizationRange = radius * 30.0f;
    p.separationWeight = 2.0f;
    p.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO | DT_CROWD_OBSTACLE_AVOIDANCE | DT_CROWD_SEPARATION;
    p.obstacleAvoidanceType = 2; p.queryFilterType = 0;
    return p;
}

static inline bool ag_ok(int a) { return g_crowd && a >= 0 && a < G3D_NAV_MAX_AGENTS && g_ag[a].on && g_crowd->getAgent(a)->active; }

int g3d_nav_agent_add(float x, float y, float z, float radius, float height, float speed) {
    if (!g_crowd) return -1;
    if (radius <= 0.0f) radius = g_cfg.radius;
    if (height <= 0.0f) height = g_cfg.height;
    if (speed <= 0.0f) speed = 3.5f;
    float p[3] = { x, y, z }, np[3];
    if (!nearest(p, np)) return -1;
    dtCrowdAgentParams ap = agent_params(radius, height, speed);
    int a = g_crowd->addAgent(np, &ap);
    if (a < 0) return -1;
    g_ag[a].on = 1; g_ag[a].has_target = 0;
    return a + 1;   /* ids start at 1 */
}

void g3d_nav_agent_remove(int id) {
    const int a = id - 1;
    if (ag_ok(a)) { g_crowd->removeAgent(a); g_ag[a].on = 0; } }

int g3d_nav_agent_target(int id, float x, float y, float z) {
    const int a = id - 1;
    
    if (!ag_ok(a)) return 0;
    float p[3] = { x, y, z }, np[3];
    dtPolyRef r = nearest(p, np); if (!r) return 0;
    if (!g_crowd->requestMoveTarget(a, r, np)) return 0;
    rcVcopy(g_ag[a].target, np); g_ag[a].has_target = 1;
    return 1;
}

void g3d_nav_agent_stop(int id) {
    const int a = id - 1;
    if (ag_ok(a)) { g_crowd->resetMoveTarget(a); g_ag[a].has_target = 0; } }

void g3d_nav_agent_teleport(int id, float x, float y, float z) {
    const int a = id - 1;
    
    if (!ag_ok(a)) return;
    float p[3] = { x, y, z }, np[3];
    dtPolyRef r = nearest(p, np); if (!r) return;
    dtCrowdAgent *ag = g_crowd->getEditableAgent(a);
    ag->corridor.reset(r, np); ag->boundary.reset();
    rcVcopy(ag->npos, np);
    memset(ag->vel, 0, sizeof ag->vel); memset(ag->dvel, 0, sizeof ag->dvel); memset(ag->nvel, 0, sizeof ag->nvel);
    ag->nneis = 0; ag->topologyOptTime = 0; ag->targetReplanTime = 0; ag->ncorners = 0;
    ag->state = DT_CROWDAGENT_STATE_WALKING;
    if (g_ag[a].has_target) g3d_nav_agent_target(id, g_ag[a].target[0], g_ag[a].target[1], g_ag[a].target[2]);
    else g_crowd->resetMoveTarget(a);
}

void g3d_nav_agent_set_speed(int id, float speed) {
    const int a = id - 1;
    
    if (!ag_ok(a) || speed <= 0.0f) return;
    dtCrowdAgentParams p = g_crowd->getAgent(a)->params;
    p.maxSpeed = speed; p.maxAcceleration = speed * 4.0f;
    g_crowd->updateAgentParameters(a, &p);
}

int g3d_nav_agent_get(int id, float *x, float *y, float *z, float *vx, float *vy, float *vz) {
    const int a = id - 1;
    
    if (!ag_ok(a)) return 0;
    const dtCrowdAgent *ag = g_crowd->getAgent(a);
    if (x) *x = ag->npos[0]; if (y) *y = ag->npos[1]; if (z) *z = ag->npos[2];
    if (vx) *vx = ag->vel[0]; if (vy) *vy = ag->vel[1]; if (vz) *vz = ag->vel[2];
    return 1;
}

int g3d_nav_agent_state(int id) {
    const int a = id - 1;
    
    if (!ag_ok(a)) return -1;
    if (!g_ag[a].has_target) return 0;
    const dtCrowdAgent *ag = g_crowd->getAgent(a);
    float dx = ag->npos[0] - g_ag[a].target[0], dz = ag->npos[2] - g_ag[a].target[2];
    if (dx * dx + dz * dz <= ag->params.radius * ag->params.radius) return 2;
    if (ag->targetState == DT_CROWDAGENT_TARGET_FAILED) return 0;
    return 1;
}

void g3d_nav_update(float dt) {
    if (!g_crowd || dt <= 0.0f) return;
    if (dt > 0.1f) dt = 0.1f;
    g_crowd->update(dt, nullptr);
}

/* ------------------------------------------------------------ depuracion */

static int g_dbg_on;
static G3DShaderProgram *g_dbg_sh;
static rhi_geometry *g_dbg_geo, *g_dbg_lgeo, *g_dbg_ageo; static rhi_buffer *g_dbg_vb, *g_dbg_lvb, *g_dbg_avb;
static int g_dbg_tris, g_dbg_lines, g_dbg_fail;
#define DBG_AG_VERTS (G3D_NAV_MAX_AGENTS * 10)

void g3d_nav_debug(int on) { g_dbg_on = on; }

static const char *dbg_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec4 aCol;\n"
    "uniform mat4 uVP; out vec4 vCol;\n"
    "void main(){ vCol = aCol; gl_Position = uVP * vec4(aPos, 1.0); }\n";
static const char *dbg_frag =
    "#version 330 core\n"
    "in vec4 vCol; out vec4 F;\n"
    "void main(){ F = vCol; }\n";

static void vpush(std::vector<float> &o, const float *p, float r, float g, float b, float a, float lift) {
    o.push_back(p[0]); o.push_back(p[1] + lift); o.push_back(p[2]); o.push_back(r); o.push_back(g); o.push_back(b); o.push_back(a);
}

static void dbg_rebuild(void) {
    if (g_dbg_geo) { rhi_geometry_destroy(g_dbg_geo); rhi_buffer_destroy(g_dbg_vb); g_dbg_geo = nullptr; g_dbg_vb = nullptr; }
    if (g_dbg_lgeo) { rhi_geometry_destroy(g_dbg_lgeo); rhi_buffer_destroy(g_dbg_lvb); g_dbg_lgeo = nullptr; g_dbg_lvb = nullptr; }
    g_dbg_tris = g_dbg_lines = 0;
    if (!g_nav) return;
    std::vector<float> t, l;
    const dtNavMesh *cn = g_nav;
    const float lift = g_cfg.ch * 1.5f;
    for (int i = 0; i < cn->getMaxTiles(); i++) {
        const dtMeshTile *tile = cn->getTile(i);
        if (!tile || !tile->header) continue;
        for (int pi = 0; pi < tile->header->polyCount; pi++) {
            const dtPoly *p = &tile->polys[pi];
            if (p->getType() == DT_POLYTYPE_OFFMESH_CONNECTION) continue;
            const dtPolyDetail *pd = &tile->detailMeshes[pi];
            /* color per island (tile region): zones are told apart without clipping the map */
            unsigned int h = (unsigned int)(i * 2654435761u) ^ (unsigned int)(pi * 40503u);
            float r = 0.10f + 0.15f * ((h >> 3) & 3) / 3.0f, g = 0.55f + 0.30f * ((h >> 7) & 3) / 3.0f, b = 0.75f + 0.25f * ((h >> 11) & 1);
            for (int j = 0; j < pd->triCount; j++) {
                const unsigned char *dt = &tile->detailTris[(pd->triBase + j) * 4];
                for (int k = 0; k < 3; k++) {
                    const float *v = dt[k] < p->vertCount ? &tile->verts[p->verts[dt[k]] * 3] : &tile->detailVerts[(pd->vertBase + dt[k] - p->vertCount) * 3];
                    vpush(t, v, r, g, b, 0.35f, lift);
                }
            }
            for (int j = 0; j < p->vertCount; j++) {   /* edges: strong those without a neighbour (walls, cliffs) */
                const float *a = &tile->verts[p->verts[j] * 3], *c = &tile->verts[p->verts[(j + 1) % p->vertCount] * 3];
                bool wall = p->neis[j] == 0;
                float al = wall ? 0.95f : 0.25f, cr = wall ? 0.05f : 0.0f, cg = wall ? 0.15f : 0.2f, cb = wall ? 0.25f : 0.3f;
                vpush(l, a, cr, cg, cb, al, lift * 1.5f); vpush(l, c, cr, cg, cb, al, lift * 1.5f);
            }
        }
    }
    int comps[2] = { 3, 4 };
    if (!t.empty()) { g_dbg_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, t.data(), t.size() * sizeof(float), 2, comps, &g_dbg_vb); g_dbg_tris = (int)(t.size() / 7); }
    if (!l.empty()) { g_dbg_lgeo = rhi_geometry_create_floats(RHI_USAGE_STATIC, l.data(), l.size() * sizeof(float), 2, comps, &g_dbg_lvb); g_dbg_lines = (int)(l.size() / 7); }
}

void g3d_nav_debug_render(G3DCamera *camera, int flip_y) {
    if (!g_dbg_on || !camera || g_dbg_fail) return;
    if (!g_dbg_sh) {
        g_dbg_sh = g3d_shader_create(dbg_vert, dbg_frag);
        if (!g_dbg_sh) { g_dbg_fail = 1; return; }
    }
    if (g_dirty_draw) { dbg_rebuild(); g_dirty_draw = 0; }

    /* agents: vertical pole + line to their target */
    std::vector<float> av;
    if (g_crowd) for (int a = 0; a < G3D_NAV_MAX_AGENTS; a++) {
        if (!ag_ok(a)) continue;
        const dtCrowdAgent *ag = g_crowd->getAgent(a);
        float top[3] = { ag->npos[0], ag->npos[1] + ag->params.height, ag->npos[2] };
        vpush(av, ag->npos, 1.0f, 0.55f, 0.1f, 1.0f, 0.0f); vpush(av, top, 1.0f, 0.55f, 0.1f, 1.0f, 0.0f);
        float r = ag->params.radius;
        for (int k = 0; k < 2; k++) {   /* radius cross */
            float p0[3] = { ag->npos[0] - (k ? 0 : r), ag->npos[1], ag->npos[2] - (k ? r : 0) };
            float p1[3] = { ag->npos[0] + (k ? 0 : r), ag->npos[1], ag->npos[2] + (k ? r : 0) };
            vpush(av, p0, 1.0f, 0.55f, 0.1f, 1.0f, 0.05f); vpush(av, p1, 1.0f, 0.55f, 0.1f, 1.0f, 0.05f);
        }
        if (g_ag[a].has_target) { vpush(av, ag->npos, 1.0f, 0.9f, 0.2f, 0.8f, 0.1f); vpush(av, g_ag[a].target, 1.0f, 0.9f, 0.2f, 0.8f, 0.1f); }
    }
    for (int i = 0; i + 1 < g_path_n; i++) {   /* the last requested path */
        vpush(av, &g_path[i * 3], 1.0f, 0.2f, 0.8f, 1.0f, 0.15f); vpush(av, &g_path[(i + 1) * 3], 1.0f, 0.2f, 0.8f, 1.0f, 0.15f);
    }
    int nav_verts = (int)(av.size() / 7);
    if (nav_verts > DBG_AG_VERTS) nav_verts = DBG_AG_VERTS;
    if (nav_verts && !g_dbg_ageo) {
        int comps[2] = { 3, 4 };
        std::vector<float> zero((size_t)DBG_AG_VERTS * 7, 0.0f);
        g_dbg_ageo = rhi_geometry_create_floats(RHI_USAGE_DYNAMIC, zero.data(), zero.size() * sizeof(float), 2, comps, &g_dbg_avb);
    }
    if (nav_verts && g_dbg_avb) rhi_buffer_update(g_dbg_avb, 0, (size_t)nav_verts * 7 * sizeof(float), av.data());

    Mat4 view = g3d_camera_get_view(camera), proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1] = -proj.m[1]; proj.m[5] = -proj.m[5]; proj.m[9] = -proj.m[9]; proj.m[13] = -proj.m[13]; }
    g3d_shader_use(g_dbg_sh);
    g3d_shader_set_mat4(g_dbg_sh, "uVP", mat4_multiply(proj, view));
    rhi_state prev; rhi_get_state(&prev);
    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_test(1); rhi_set_depth_func(RHI_DEPTH_LEQUAL); rhi_set_depth_write(0); rhi_set_cull(RHI_CULL_NONE);
    rhi_set_depth_bias(-1.0f, -8.0f);
    if (g_dbg_geo) rhi_draw(g_dbg_geo, RHI_TOPO_TRIANGLES, 0, (uint32_t)g_dbg_tris);
    if (g_dbg_lgeo) rhi_draw(g_dbg_lgeo, RHI_TOPO_LINES, 0, (uint32_t)g_dbg_lines);
    if (nav_verts && g_dbg_ageo) { rhi_set_depth_test(0); rhi_draw(g_dbg_ageo, RHI_TOPO_LINES, 0, (uint32_t)nav_verts); }
    rhi_geometry_unbind();
    rhi_set_depth_bias(prev.bias_factor, prev.bias_units);
    rhi_set_depth_write(!prev.depth_write_off); rhi_set_depth_func((rhi_depth_func)prev.depth_func); rhi_set_depth_test(prev.depth_test);
    rhi_set_blend((rhi_blend)prev.blend); rhi_set_cull((rhi_cull)prev.cull);
}

}   /* extern "C" */
