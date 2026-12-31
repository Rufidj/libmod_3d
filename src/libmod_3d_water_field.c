/*
 * libmod_3d_water_field.c - The unified water field (shallow-water simulation)
 *
 * Virtual-pipes shallow water (Mei et al. 2007): every cell holds a water depth
 * and four outflow fluxes. Each sub-step the fluxes accelerate toward
 * lower-total-height neighbours under gravity, get clamped so a cell can never
 * push out more water than it holds, and then depths follow from the net
 * in/outflow. Water pools in basins and runs down slopes as one continuous
 * field, so lakes and rivers are the same thing seen at different slopes.
 *
 * Three things this does differently from a textbook implementation, each
 * fixing a concrete artifact:
 *
 *  - The routing surface is smoothed, the REAL terrain is not. Terrain noise
 *    makes micro-pits that trap water and stop rivers flowing; routing over a
 *    smoothed copy lets water move, while depths and surface levels stay tied
 *    to the true ground, so water never floats above the terrain.
 *  - The sim only walks the wet bounding box, not the whole grid. A river on a
 *    1024^2 map touches a few percent of the cells.
 *  - The sub-step is chosen from the CFL condition instead of being fixed, so
 *    deep water stays stable and shallow water does not waste steps.
 */

#include "libmod_3d_water_field.h"
#include "libmod_3d_jobs.h"
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define WF_MAX_SPRINGS 256
#define WF_WET_EPS     0.004f    /* below this depth a cell counts as dry */
#define WF_GRAVITY     9.81f

typedef struct { int cell; float x, z, rate; int tag; } WFSpring;

static struct {
    int   active;
    int   side;
    float world_size;
    float cell_w;
    float inv_cell_w;

    float *terr;      /* exact terrain, sets levels and depths                */
    float *route;     /* smoothed copy, used only to route the flow           */
    float *d;         /* water depth per cell                                 */
    float *fL, *fR, *fT, *fB;   /* outflow flux to each neighbour             */
    float *vx, *vz;   /* horizontal velocity, units/second                    */
    float *hold;      /* surface each cell must keep (placed water); NULL = none  */
    unsigned char *obst;  /* 1 = solid: a rock stands here and water goes round it */
    /* momentum solver (G3D_WATER_SOLVER_SWE): momentum per cell (depth x velocity), the state at the start of the
       sub-step (h0, qx0, qz0) and the bed it runs on (zb). NULL until first used. */
    float *qx, *qz, *h0, *qx0, *qz0, *zb;
    float *ux, *uz, *slx, *slz;   /* per stage: velocities, and the limited slopes along x and z (4 per cell) */
    float manning;        /* bed roughness (Manning's n): what slows a river down */
    float maxv;           /* fastest water of the last sub-step, for the stable step */

    WFSpring springs[WF_MAX_SPRINGS];
    int   nspring;

    float rain, sea, evap, visc;
    int   route_smooth;
    float route_tol;         /* how far routing may deviate from real ground */

    /* inclusive bounding box of the wet region, in cells */
    int   bi0, bj0, bi1, bj1;
    int   any_wet;
    int   sea_dirty;         /* sea level or terrain changed -> one full sweep */

    float accum;             /* leftover time between frames */
    unsigned int revision;
    int stepped;            /* a sub-step computed something (all resting: nothing changed, no new revision) */
} W;

/* Revision numbers come from here and NEVER restart, not even when the field is
   torn down and rebuilt. Consumers (the GPU field texture, the waterfall sheets)
   cache by revision, and a counter that restarts at 1 can land on the number a
   consumer already has -- so a brand new field is mistaken for the old one and
   nothing updates. Costs one global; removes a whole class of stale-cache bugs
   that only appear when a scene is reloaded. */
static unsigned int g_wf_revision_seq = 1;
void g3d_waterfield_join(void);
#define wf_join() g3d_waterfield_join()
static unsigned int g_wf_terrain_rev = 1;   /* changes when the ground (or the whole field) changes: the renderer uploads everything again */

/* --------------------------------------------------------------------------
   Grid helpers
   -------------------------------------------------------------------------- */

/* World (x,z) -> continuous grid coordinates. The grid spans world_size units
   centred on the origin, with sample 0 at -world_size/2 and sample side-1 at
   +world_size/2. */
static void wf_grid_coords(float x, float z, float *gi, float *gj) {
    int grid = W.side - 1;
    *gi = (x / W.world_size + 0.5f) * (float)grid;
    *gj = (z / W.world_size + 0.5f) * (float)grid;
}

static int wf_cell_of(float x, float z) {
    float gi, gj;
    wf_grid_coords(x, z, &gi, &gj);
    int i = (int)lrintf(gi), j = (int)lrintf(gj);
    if (i < 0) i = 0;
    if (j < 0) j = 0;
    if (i > W.side - 1) i = W.side - 1;
    if (j > W.side - 1) j = W.side - 1;
    return j * W.side + i;
}

/* Corner indices + bilinear weights for a world position. Returns 0 if the
   point falls outside the field. */
static int wf_bilinear_setup(float x, float z, int c[4], float w[4]) {
    float gi, gj;
    wf_grid_coords(x, z, &gi, &gj);
    if (gi < 0.0f || gj < 0.0f || gi > (float)(W.side - 1) || gj > (float)(W.side - 1))
        return 0;
    int i0 = (int)floorf(gi), j0 = (int)floorf(gj);
    if (i0 > W.side - 2) i0 = W.side - 2;
    if (j0 > W.side - 2) j0 = W.side - 2;
    if (i0 < 0) i0 = 0;
    if (j0 < 0) j0 = 0;
    float fx = gi - (float)i0, fz = gj - (float)j0;
    if (fx < 0.0f) fx = 0.0f; else if (fx > 1.0f) fx = 1.0f;
    if (fz < 0.0f) fz = 0.0f; else if (fz > 1.0f) fz = 1.0f;
    int S = W.side;
    c[0] = j0 * S + i0;         w[0] = (1.0f - fx) * (1.0f - fz);
    c[1] = j0 * S + i0 + 1;     w[1] = fx * (1.0f - fz);
    c[2] = (j0 + 1) * S + i0;   w[2] = (1.0f - fx) * fz;
    c[3] = (j0 + 1) * S + i0 + 1; w[3] = fx * fz;
    return 1;
}

/* --------------------------------------------------------------------------
   Setup
   -------------------------------------------------------------------------- */

/* Rebuild the routing surface: a smoothed copy of the terrain, then clamped to
   stay within `route_tol` of the real ground.
 *
 * The clamp is the whole point. Smoothing alone fixes the problem it is meant
 * to fix -- noise-scale pits that trap water and stop a river flowing -- but it
 * also raises the floor of GENUINE basins, and a basin whose routing floor sits
 * above its real floor stops accepting water early, leaving a dish-shaped dent
 * in what should be a flat lake surface. Bounding the shift to the noise scale
 * keeps the micro-pit fix and limits the level error everywhere to route_tol.
 * The lower clamp matters just as much: unclamped smoothing shaves ridges, and
 * a shaved ridge leaks water over a barrier that should hold it. */
static void wf_rebuild_routing(void) {
    int S = W.side, N = S * S;
    memcpy(W.route, W.terr, (size_t)N * sizeof(float));
    if (W.route_smooth <= 0 || S < 3) return;

    float *tmp = (float *)malloc((size_t)N * sizeof(float));
    if (!tmp) return;
    for (int p = 0; p < W.route_smooth; p++) {
        for (int j = 0; j < S; j++) {
            for (int i = 0; i < S; i++) {
                float sum = 0.0f;
                int cnt = 0;
                for (int dj = -1; dj <= 1; dj++) {
                    int nj = j + dj;
                    if (nj < 0 || nj >= S) continue;
                    for (int di = -1; di <= 1; di++) {
                        int ni = i + di;
                        if (ni < 0 || ni >= S) continue;
                        sum += W.route[nj * S + ni];
                        cnt++;
                    }
                }
                tmp[j * S + i] = sum / (float)cnt;
            }
        }
        memcpy(W.route, tmp, (size_t)N * sizeof(float));
    }
    free(tmp);

    float tol = W.route_tol;
    for (int c = 0; c < N; c++) {
        float lo = W.terr[c] - tol, hi = W.terr[c] + tol;
        if (W.route[c] < lo) W.route[c] = lo;
        else if (W.route[c] > hi) W.route[c] = hi;
    }
}

static void wf_swe_free_rows(void);
static int wf_solver(void);
static void wf_wake_all(void);
static void wf_wake_cell(int i, int j);
static void wf_free_arrays(void) {
    wf_swe_free_rows();
    free(W.terr); free(W.route); free(W.d);
    free(W.fL); free(W.fR); free(W.fT); free(W.fB);
    free(W.vx); free(W.vz); free(W.hold); free(W.obst);
    free(W.qx); free(W.qz); free(W.h0); free(W.qx0); free(W.qz0); free(W.zb);
    free(W.ux); free(W.uz); free(W.slx); free(W.slz);
    W.qx = W.qz = W.h0 = W.qx0 = W.qz0 = W.zb = W.ux = W.uz = W.slx = W.slz = NULL;
    W.hold = NULL; W.obst = NULL;
    W.terr = W.route = W.d = NULL;
    W.fL = W.fR = W.fT = W.fB = NULL;
    W.vx = W.vz = NULL;
}

/* Field resolution cap (g3d_waterfield_set_max_side): with large worlds the simulation cost
   grows with the cells; above the cap the relief is resampled (bilinear) to a coarser grid. */
static int g_wf_max_side = 0;
static int g_wf_src_side = 0;
void g3d_waterfield_set_max_side(int n) { wf_join(); g_wf_max_side = n >= 2 ? n : 0; }

static float *wf_resample(const float *src, int ss, int ds) {
    float *o = (float *)malloc((size_t)ds * ds * sizeof(float));
    if (!o) return NULL;
    for (int j = 0; j < ds; j++) {
        float fj = (float)j * (float)(ss - 1) / (float)(ds - 1);
        int j0 = (int)fj; if (j0 > ss - 2) j0 = ss - 2; float tj = fj - (float)j0;
        for (int i = 0; i < ds; i++) {
            float fi = (float)i * (float)(ss - 1) / (float)(ds - 1);
            int i0 = (int)fi; if (i0 > ss - 2) i0 = ss - 2; float ti = fi - (float)i0;
            const float *a = src + (size_t)j0 * ss + i0, *b = a + ss;
            o[(size_t)j * ds + i] = (a[0] * (1.0f - ti) + a[1] * ti) * (1.0f - tj) + (b[0] * (1.0f - ti) + b[1] * ti) * tj;
        }
    }
    return o;
}

int g3d_waterfield_init(const float *terrain, int side, float world_size) { wf_join();
    if (!terrain || side < 2 || world_size <= 0.0f) return 0;
    wf_free_arrays();
    memset(&W, 0, sizeof(W));
    g_wf_src_side = side;
    float *rs = NULL;
    if (g_wf_max_side >= 2 && side > g_wf_max_side) {
        rs = wf_resample(terrain, side, g_wf_max_side);
        if (rs) { terrain = rs; side = g_wf_max_side; }
    }

    int N = side * side;
    W.side = side;
    W.world_size = world_size;
    W.cell_w = world_size / (float)(side - 1);
    W.inv_cell_w = 1.0f / W.cell_w;

    W.terr  = (float *)malloc((size_t)N * sizeof(float));
    W.route = (float *)malloc((size_t)N * sizeof(float));
    W.d  = (float *)calloc((size_t)N, sizeof(float));
    W.fL = (float *)calloc((size_t)N, sizeof(float));
    W.fR = (float *)calloc((size_t)N, sizeof(float));
    W.fT = (float *)calloc((size_t)N, sizeof(float));
    W.fB = (float *)calloc((size_t)N, sizeof(float));
    W.vx = (float *)calloc((size_t)N, sizeof(float));
    W.vz = (float *)calloc((size_t)N, sizeof(float));
    if (!W.terr || !W.route || !W.d || !W.fL || !W.fR || !W.fT || !W.fB || !W.vx || !W.vz) {
        wf_free_arrays();
        memset(&W, 0, sizeof(W));
        free(rs);
        return 0;
    }
    memcpy(W.terr, terrain, (size_t)N * sizeof(float));
    free(rs);

    W.sea = G3D_NO_WATER;
    W.rain = 0.0f;
    /* A little evaporation by default bounds a constant spring to a finite lake
       and river; with none, water spreads until it reaches a map edge. */
    W.evap = 0.04f;
    W.visc = 1.0f;
    W.manning = 0.03f;
    W.route_smooth = 1;
    W.route_tol = 0.25f;
    wf_rebuild_routing();

    W.any_wet = 0;
    W.sea_dirty = 1; wf_wake_all();
    W.bi0 = W.bj0 = 0;
    W.bi1 = W.bj1 = side - 1;
    W.revision = ++g_wf_revision_seq;
    g_wf_terrain_rev++;
    W.active = 1;
    return 1;
}

void g3d_waterfield_set_terrain(const float *terrain) { wf_join();
    if (!W.active || !terrain) return;
    /* Depths are kept: raising ground under a lake displaces the water rather
       than deleting it, and the sim redistributes it over the next steps. */
    if (g_wf_src_side != W.side && g_wf_src_side >= 2) {
        float *rs = wf_resample(terrain, g_wf_src_side, W.side);
        if (!rs) return;
        memcpy(W.terr, rs, (size_t)(W.side * W.side) * sizeof(float));
        free(rs);
    } else
        memcpy(W.terr, terrain, (size_t)(W.side * W.side) * sizeof(float));
    wf_rebuild_routing();
    W.sea_dirty = 1; wf_wake_all();   /* the sea must re-claim cells the edit lowered */
    W.revision = ++g_wf_revision_seq;
    g_wf_terrain_rev++;
}

void g3d_waterfield_shutdown(void) { wf_join();
    wf_free_arrays();
    memset(&W, 0, sizeof(W));
}

int   g3d_waterfield_active(void)     { return W.active; }
int   g3d_waterfield_side(void)       { return W.side; }
float g3d_waterfield_world_size(void) { return W.world_size; }
const float *g3d_waterfield_depth_array(void)   { return W.d; }
const float *g3d_waterfield_terrain_array(void) { return W.terr; }

void g3d_waterfield_flow_arrays(const float **vx, const float **vz) {
    if (vx) *vx = W.vx;
    if (vz) *vz = W.vz;
}
unsigned int g3d_waterfield_revision(void)      { return W.revision; }
unsigned int g3d_waterfield_terrain_revision(void) { return g_wf_terrain_rev; }


/* --------------------------------------------------------------------------
   Sources
   -------------------------------------------------------------------------- */

static void wf_touch_bounds(int i, int j);

int g3d_waterfield_add_spring_tagged(float x, float z, float rate, int tag) { wf_join();
    if (!W.active || W.nspring >= WF_MAX_SPRINGS) return -1;
    WFSpring *s = &W.springs[W.nspring];
    s->cell = wf_cell_of(x, z);
    s->x = x; s->z = z; s->rate = rate; s->tag = tag;

    /* The wet rectangle must cover the spring RIGHT AWAY. The simulation
       only walks that rectangle, so a spring outside it pours into
       a cell that is never visited: the water piles up in place and does not flow down.
       It only happened from a game, where the sea settles before the
       springs are created and leaves the rectangle stuck to the coast, with the river's
       head outside. */
    wf_touch_bounds(s->cell % W.side, s->cell / W.side);
    return W.nspring++;
}

int g3d_waterfield_add_spring(float x, float z, float rate) {
    return g3d_waterfield_add_spring_tagged(x, z, rate, 0);
}

void g3d_waterfield_clear_springs_tagged(int tag) { wf_join();
    int n = 0;
    for (int i = 0; i < W.nspring; i++)
        if (W.springs[i].tag != tag) W.springs[n++] = W.springs[i];
    W.nspring = n;
}

void g3d_waterfield_clear_springs(void) { wf_join(); wf_wake_all(); W.nspring = 0; }
int  g3d_waterfield_spring_count(void)  { return W.nspring; }

int g3d_waterfield_get_spring(int i, float *x, float *z, float *rate) {
    if (i < 0 || i >= W.nspring) return 0;
    if (x)    *x    = W.springs[i].x;
    if (z)    *z    = W.springs[i].z;
    if (rate) *rate = W.springs[i].rate;
    return 1;
}

void g3d_waterfield_set_sea_level(float y) { wf_join();
    /* Only a real change forces the full-grid sweep. Callers re-assert the sea
       level every frame, and marking it dirty each time would make every
       sub-step scan the whole map instead of just the wet region. */
    if (y == W.sea) return;
    float old = W.sea;
    W.sea = y;
    W.sea_dirty = 1; wf_wake_all();

    /* Tide going out: take back the water the sea itself had placed on ground
       that it no longer covers.
     *
     * Left to the simulation this is correct but slow -- the stranded water has
     * to physically run downhill, which takes tens of seconds of sim time and
     * looks like a plateau of water sitting above the new surface. Since the sea
     * put that water there, the sea can remove it, and lowering the level then
     * responds immediately. Ground the sea never reached is untouched, so
     * spring-fed and rain-fed lakes above the old shoreline survive. */
    if (W.active && old > G3D_NO_WATER_TEST && y < old) {
        int N = W.side * W.side;
        for (int c = 0; c < N; c++)
            if (W.terr[c] >= y && W.terr[c] < old)
                W.d[c] = 0.0f;
    }
    W.revision = ++g_wf_revision_seq;
}
float g3d_waterfield_get_sea_level(void)      { return W.sea; }
void g3d_waterfield_set_rain(float rate)      { wf_join(); W.rain = rate > 0.0f ? rate : 0.0f; wf_wake_all(); }
void g3d_waterfield_set_evaporation(float r)  { wf_join(); wf_wake_all(); W.evap = r > 0.0f ? r : 0.0f; }
void g3d_waterfield_set_viscosity(float s)    { wf_join(); W.visc = s < 0.0f ? 0.0f : s; }

void g3d_waterfield_set_routing(int passes, float tolerance) { wf_join();
    if (passes < 0) passes = 0;
    if (passes > 8) passes = 8;
    if (tolerance < 0.0f) tolerance = 0.0f;
    if (passes == W.route_smooth && tolerance == W.route_tol) return;
    W.route_smooth = passes;
    W.route_tol = tolerance;
    if (W.active) { wf_rebuild_routing(); W.revision = ++g_wf_revision_seq; }
}

void g3d_waterfield_get_params(float *rain, float *sea, float *evap, float *visc) {
    if (rain) *rain = W.rain;
    if (sea)  *sea  = W.sea;
    if (evap) *evap = W.evap;
    if (visc) *visc = W.visc;
}

/* --------------------------------------------------------------------------
   Authoring
   -------------------------------------------------------------------------- */

/* Mark every cell as wet so the next sub-step sees the newly placed water. */
static void wf_touch_bounds(int i, int j) {
    wf_wake_cell(i, j);
    if (!W.any_wet) { W.bi0 = W.bi1 = i; W.bj0 = W.bj1 = j; W.any_wet = 1; return; }
    if (i < W.bi0) W.bi0 = i;
    if (i > W.bi1) W.bi1 = i;
    if (j < W.bj0) W.bj0 = j;
    if (j > W.bj1) W.bj1 = j;
}

/* Empties the field's water keeping the terrain. Without this, whoever rebuilds the water
   (the editor when moving a lake, deleting it, or previewing) could only
   ADD: the water of the previous version stayed on top and the map
   flooded just by moving the mouse. */
void g3d_waterfield_clear_water(void) { wf_join(); wf_wake_all();
    if (!W.active) return;
    int N = W.side * W.side;
    if (W.d)  memset(W.d,  0, (size_t)N * sizeof(float));
    if (W.fL) memset(W.fL, 0, (size_t)N * sizeof(float));
    if (W.fR) memset(W.fR, 0, (size_t)N * sizeof(float));
    if (W.fT) memset(W.fT, 0, (size_t)N * sizeof(float));
    if (W.fB) memset(W.fB, 0, (size_t)N * sizeof(float));
    if (W.vx) memset(W.vx, 0, (size_t)N * sizeof(float));
    if (W.vz) memset(W.vz, 0, (size_t)N * sizeof(float));
    if (W.hold) { free(W.hold); W.hold = NULL; }
    W.any_wet = 0;
    W.bi0 = W.bj0 = 0; W.bi1 = W.bj1 = W.side - 1;
    W.sea_dirty = 1; wf_wake_all();          /* the sea claims back what is its own */
    W.revision = ++g_wf_revision_seq;
}

void g3d_waterfield_clear_holds(void) { wf_join(); wf_wake_all();
    if (W.hold) { free(W.hold); W.hold = NULL; W.revision = ++g_wf_revision_seq; }
}

/* Remember that this cell must keep at least `level` of surface. */
static void wf_hold_cell(int c, float level) {
    if (!W.hold) {
        int N = W.side * W.side;
        W.hold = (float *)malloc((size_t)N * sizeof(float));
        if (!W.hold) return;
        for (int k = 0; k < N; k++) W.hold[k] = G3D_NO_WATER;
    }
    if (level > W.hold[c]) W.hold[c] = level;
}

int g3d_waterfield_fill_basin(float x, float z, float level, float max_radius) { wf_join();
    if (!W.active) return 0;
    int S = W.side, N = S * S;
    int seed = wf_cell_of(x, z);
    if (W.terr[seed] >= level) return 0;      /* the seed is already above water */

    char *seen = (char *)calloc((size_t)N, 1);
    int *queue = (int *)malloc((size_t)N * sizeof(int));
    if (!seen || !queue) { free(seen); free(queue); return 0; }

    /* Breadth-first over connected cells below the surface. Flood fill, not a
       height test over the whole map: water poured here must not appear in an
       unrelated basin that happens to sit at the same altitude. */
    int head = 0, tail = 0, filled = 0;
    queue[tail++] = seed;
    seen[seed] = 1;
    float r2 = max_radius > 0.0f ? max_radius * max_radius : 0.0f;
    int si = seed % S, sj = seed / S;

    while (head < tail) {
        int c = queue[head++];
        int i = c % S, j = c / S;
        float need = level - W.terr[c];
        if (need <= 0.0f) continue;
        if (need > W.d[c]) W.d[c] = need;
        wf_hold_cell(c, level);
        wf_touch_bounds(i, j);
        filled++;

        const int di[4] = { -1, 1, 0, 0 }, dj[4] = { 0, 0, -1, 1 };
        for (int k = 0; k < 4; k++) {
            int ni = i + di[k], nj = j + dj[k];
            if (ni < 0 || nj < 0 || ni >= S || nj >= S) continue;
            int nc = nj * S + ni;
            if (seen[nc] || W.terr[nc] >= level) continue;
            if (r2 > 0.0f) {
                float dx = (float)(ni - si) * W.cell_w, dz = (float)(nj - sj) * W.cell_w;
                if (dx * dx + dz * dz > r2) continue;
            }
            seen[nc] = 1;
            queue[tail++] = nc;
        }
    }
    free(seen); free(queue);
    if (filled) W.revision = ++g_wf_revision_seq;
    return filled;
}

int g3d_waterfield_add_channel(const float *pts_xyz, int n, float width) { wf_join();
    if (!W.active || !pts_xyz || n < 2) return 0;
    int S = W.side;
    float half = width * 0.5f;
    if (half < W.cell_w * 0.5f) half = W.cell_w * 0.5f;
    int filled = 0;

    for (int s = 0; s < n - 1; s++) {
        const float *a = &pts_xyz[s * 3], *b = &pts_xyz[(s + 1) * 3];
        float ax = a[0], az = a[2], bx = b[0], bz = b[2];
        float dx = bx - ax, dz = bz - az;
        float len2 = dx * dx + dz * dz;
        if (len2 < 1e-8f) continue;

        /* Cell range covering this segment's swept rectangle. */
        float minx = (ax < bx ? ax : bx) - half, maxx = (ax > bx ? ax : bx) + half;
        float minz = (az < bz ? az : bz) - half, maxz = (az > bz ? az : bz) + half;
        float gi0, gj0, gi1, gj1;
        wf_grid_coords(minx, minz, &gi0, &gj0);
        wf_grid_coords(maxx, maxz, &gi1, &gj1);
        int i0 = (int)floorf(gi0), i1 = (int)ceilf(gi1);
        int j0 = (int)floorf(gj0), j1 = (int)ceilf(gj1);
        if (i0 < 0) i0 = 0;
        if (j0 < 0) j0 = 0;
        if (i1 > S - 1) i1 = S - 1;
        if (j1 > S - 1) j1 = S - 1;

        for (int j = j0; j <= j1; j++) {
            for (int i = i0; i <= i1; i++) {
                float wxp = ((float)i / (float)(S - 1) - 0.5f) * W.world_size;
                float wzp = ((float)j / (float)(S - 1) - 0.5f) * W.world_size;
                /* Distance to the segment, and how far along it we are: the
                   surface height is interpolated from the endpoints so the
                   course can descend along its length. */
                float t = ((wxp - ax) * dx + (wzp - az) * dz) / len2;
                if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
                float px = ax + dx * t, pz = az + dz * t;
                float ex = wxp - px, ez = wzp - pz;
                if (ex * ex + ez * ez > half * half) continue;

                int c = j * S + i;
                float surf = a[1] + (b[1] - a[1]) * t;
                float need = surf - W.terr[c];
                if (need <= 0.0f) continue;
                if (need > W.d[c]) W.d[c] = need;
                wf_hold_cell(c, surf);
                wf_touch_bounds(i, j);
                filled++;
            }
        }
    }
    if (filled) W.revision = ++g_wf_revision_seq;
    return filled;
}

/* --------------------------------------------------------------------------
   Simulation
   -------------------------------------------------------------------------- */

/* Widen the active box by one ring and clamp it to the grid, so water can
   advance into cells that were dry last step. */
static void wf_expand_bounds(void) {
    if (--W.bi0 < 0) W.bi0 = 0;
    if (--W.bj0 < 0) W.bj0 = 0;
    if (++W.bi1 > W.side - 1) W.bi1 = W.side - 1;
    if (++W.bj1 > W.side - 1) W.bj1 = W.side - 1;
}

/* One physical sub-step of `h` seconds over the active box. Returns the maximum
   depth seen, which sets the next step's CFL limit. */
/* Springs, rain and the sea, minus evaporation, over the active box widened by one ring (they can wet new cells).
   Shared by both solvers. */
static void wf_sources(float h) {
    int S = W.side;
    wf_expand_bounds();

    int swe = wf_solver() == G3D_WATER_SOLVER_SWE;
    for (int k = 0; k < W.nspring; k++) {
        int c = W.springs[k].cell;
        float rate = W.springs[k].rate;
        /* With inertia, a strong spring poured into ONE cell is a column of water collapsing in every direction --
           uphill too, like a burst dam. A real spring wells up over an area: the flow is spread over a disc so that
           no cell rises faster than WF_SPRING_RISE metres a second. */
#define WF_SPRING_RISE 0.5f
        if (swe && rate > WF_SPRING_RISE) {
            int r = (int)ceilf(sqrtf(rate / (WF_SPRING_RISE * 3.14159265f)));
            int ci = c % S, cj = c / S, n = 0;
            for (int pass = 0; pass < 2; pass++) {
                for (int dj = -r; dj <= r; dj++)
                    for (int di = -r; di <= r; di++) {
                        int i = ci + di, j = cj + dj;
                        if (i < 0 || j < 0 || i >= S || j >= S || di * di + dj * dj > r * r) continue;
                        int cc = j * S + i;
                        if (W.obst && W.obst[cc]) continue;
                        if (pass == 0) { n++; continue; }
                        W.d[cc] += rate * h / (float)n;
                        wf_touch_bounds(i, j);
                    }
                if (!n) break;
            }
            if (n) continue;
        }
        W.d[c] += rate * h;
        if (W.d[c] < 0.0f) W.d[c] = 0.0f;
        wf_wake_cell(c % S, c / S);
    }
    int has_sea = (W.sea > G3D_NO_WATER_TEST);
    if (W.rain > 0.0f || W.evap > 0.0f || has_sea || W.hold) {
        float add = W.rain * h, ev = W.evap * h;
        /* Normally the active box is enough. Two cases need a full sweep: rain
           wets every cell by definition, and the sea must claim its cells once
           after the level or the terrain changes. Afterwards sea cells stay wet
           and therefore stay inside the box, so the sweep is not repeated. */
        int full = W.sea_dirty || (W.rain > 0.0f);
        int i0 = W.bi0, j0 = W.bj0, i1 = W.bi1, j1 = W.bj1;
        if (full) { i0 = 0; j0 = 0; i1 = S - 1; j1 = S - 1; W.sea_dirty = 0; }
        for (int j = j0; j <= j1; j++) {
            for (int i = i0; i <= i1; i++) {
                int c = j * S + i;
                /* Placed water is exempt from evaporation ONLY DOWN TO the level
                   it was placed at; anything above that evaporates normally.
                 *
                 * Both simpler rules are wrong. Refilling to the level makes an
                 * authored lake an inexhaustible spring and floods the map.
                 * Exempting the cell outright looks fine until something feeds
                 * it -- a river's head spring pours into cells that then have no
                 * way to lose water at all, so it creeps up for as long as the
                 * game runs. Evaporating only the excess leaves both a lake that
                 * cannot dry up and a fed channel that reaches equilibrium. */
                float dep = W.d[c] + add;
                float floor_d = 0.0f;
                if (W.hold && W.hold[c] > G3D_NO_WATER_TEST) {
                    floor_d = W.hold[c] - W.terr[c];
                    if (floor_d < 0.0f) floor_d = 0.0f;
                }
                float loss = ev;
                if (dep - loss < floor_d) loss = dep - floor_d;
                if (loss > 0.0f) dep -= loss;
                if (dep < 0.0f) dep = 0.0f;
                if (has_sea) {
                    /* The sea is a boundary condition, so it PINS the depth of
                       every cell it covers instead of only topping it up. Filling
                       one way only meant lowering the sea left the water it had
                       already placed stranded at the old height -- a cliff of
                       water standing over the new surface, which is what dragging
                       a level slider in the editor produced. Ground above the sea
                       is untouched, so springs and rain still make their own
                       lakes up there. */
                    float need = W.sea - W.terr[c];
                    if (need > 0.0f) {
                        /* ...but PLACED water overrides the sea. A lake
                           placed by hand on a basin whose bottom lies below
                           sea level is an author's decision, not a puddle
                           the sea should level. Without this, in the editor (no
                           sea) the lake was visible and in the game (which does create a sea)
                           it disappeared: the pin lowered it to sea level on the
                           first settle. */
                        float keep = 0.0f;
                        if (W.hold && W.hold[c] > G3D_NO_WATER_TEST)
                            keep = W.hold[c] - W.terr[c];
                        dep = (need > keep) ? need : keep;
                    }
                }
                W.d[c] = dep;
            }
        }
        if (full) { W.bi0 = 0; W.bj0 = 0; W.bi1 = S - 1; W.bj1 = S - 1; }
    }
}

static float wf_substep(float h) {
    int S = W.side;
    const float area = W.cell_w * W.cell_w;
    const float damp = W.visc;
    int has_sea = (W.sea > G3D_NO_WATER_TEST);
    wf_sources(h);

    /* Accelerate the four outflow pipes toward lower total-height neighbours.
       Total height uses the ROUTING terrain so noise pits do not trap water;
       off-grid neighbours use the cell's own terrain, which drains the edges. */
    for (int j = W.bj0; j <= W.bj1; j++) {
        for (int i = W.bi0; i <= W.bi1; i++) {
            int c = j * S + i;
            float dc = W.d[c];
            if (dc <= 0.0f) { W.fL[c] = W.fR[c] = W.fT[c] = W.fB[c] = 0.0f; continue; }
            /* Nothing flows out of solid rock. */
            if (W.obst && W.obst[c]) { W.fL[c] = W.fR[c] = W.fT[c] = W.fB[c] = 0.0f; continue; }

            /* Under the sea the pits of the ground are already full: the surface there is ground plus depth. Adding the
               depth to the routing height, which fills them in, would pile the sea up into a wall of water. */
#define WF_GROUND(k) ((has_sea && W.terr[k] < W.sea) ? W.terr[k] : W.route[k])
            float own = WF_GROUND(c);
            float hc = own + dc;
            /* With a sea, what lies past the map edge is sea, not dry ground: draining into it there would leave a
               step between the field and the ocean drawn around it. */
            float off = (has_sea && W.sea > own) ? W.sea : own;
            float sL = (i > 0)     ? (WF_GROUND(c - 1) + W.d[c - 1]) : off;
            float sR = (i < S - 1) ? (WF_GROUND(c + 1) + W.d[c + 1]) : off;
            float sT = (j > 0)     ? (WF_GROUND(c - S) + W.d[c - S]) : off;
            float sB = (j < S - 1) ? (WF_GROUND(c + S) + W.d[c + S]) : off;
#undef WF_GROUND

            float acc = h * WF_GRAVITY;
            float nL = (W.fL[c] + acc * (hc - sL)) * damp; if (nL < 0.0f) nL = 0.0f;
            float nR = (W.fR[c] + acc * (hc - sR)) * damp; if (nR < 0.0f) nR = 0.0f;
            float nT = (W.fT[c] + acc * (hc - sT)) * damp; if (nT < 0.0f) nT = 0.0f;
            float nB = (W.fB[c] + acc * (hc - sB)) * damp; if (nB < 0.0f) nB = 0.0f;

            /* ...and nothing flows INTO it either. Closing these four pipes is
               the whole trick: the water arriving at a rock has nowhere forward
               to go, so it piles up on the upstream face and leaves sideways --
               which is what going round something actually is. */
            if (W.obst) {
                if (i > 0     && W.obst[c - 1]) nL = 0.0f;
                if (i < S - 1 && W.obst[c + 1]) nR = 0.0f;
                if (j > 0     && W.obst[c - S]) nT = 0.0f;
                if (j < S - 1 && W.obst[c + S]) nB = 0.0f;
            }

            /* A cell may never push out more water than it holds -- and where an
               author placed water, it may only give away the EXCESS above that.
             *
               This is what makes hand-placed lakes and rivers stable without
               either drying up or inventing water. A placed body keeps exactly
               the surface it was given: it cannot drain, because it will not
               hand over its own volume, and it cannot flood, because it never
               produces any. Rain, springs and the sea still pile water on top,
               and THAT surplus flows away normally -- so a lake still overflows
               its rim when something fills it past the brim. */
            float avail = dc;
            if (W.hold && W.hold[c] > G3D_NO_WATER_TEST) {
                float keep = W.hold[c] - W.terr[c];
                if (keep > 0.0f) avail = dc - keep;
                if (avail < 0.0f) avail = 0.0f;
            }
            float out = (nL + nR + nT + nB) * h;
            float have = avail * area;
            if (out > have && out > 1e-9f) {
                float k = have / out;
                nL *= k; nR *= k; nT *= k; nB *= k;
            }
            W.fL[c] = nL; W.fR[c] = nR; W.fT[c] = nT; W.fB[c] = nB;
        }
    }

    /* Apply the net flux to the depths and derive per-cell velocity, tracking
       the new wet bounds and the deepest water as we go. */
    int ni0 = S, nj0 = S, ni1 = -1, nj1 = -1;
    float maxd = 0.0f;
    for (int j = W.bj0; j <= W.bj1; j++) {
        for (int i = W.bi0; i <= W.bi1; i++) {
            int c = j * S + i;
            float in = 0.0f;
            if (i > 0)     in += W.fR[c - 1];
            if (i < S - 1) in += W.fL[c + 1];
            if (j > 0)     in += W.fB[c - S];
            if (j < S - 1) in += W.fT[c + S];
            float out = W.fL[c] + W.fR[c] + W.fT[c] + W.fB[c];

            float dep = W.d[c] + h * (in - out) / area;
            if (dep < 0.0f) dep = 0.0f;
            W.d[c] = dep;

            if (dep > WF_WET_EPS) {
                if (i < ni0) ni0 = i;
                if (j < nj0) nj0 = j;
                if (i > ni1) ni1 = i;
                if (j > nj1) nj1 = j;
                if (dep > maxd) maxd = dep;

                /* Velocity from the average flux through the cell's faces. */
                float fx = ((i > 0     ? W.fR[c - 1] : 0.0f) - W.fL[c]
                          + W.fR[c] - (i < S - 1 ? W.fL[c + 1] : 0.0f)) * 0.5f;
                float fz = ((j > 0     ? W.fB[c - S] : 0.0f) - W.fT[c]
                          + W.fB[c] - (j < S - 1 ? W.fT[c + S] : 0.0f)) * 0.5f;
                float dd = dep > 0.05f ? dep : 0.05f;
                float ux = fx / (W.cell_w * dd);
                float uz = fz / (W.cell_w * dd);

                /* Cap the speed by the Froude number.
                 *
                 * The virtual-pipes model has no friction, so discharge over a
                 * thin film comes out as an enormous velocity -- measured 30
                 * units/s on an ordinary river, about 108 km/h. Real channel
                 * flow is limited by the bed instead: even a fast mountain
                 * stream stays near Fr = 1..2, where the speed cannot much
                 * exceed the shallow-water wave speed sqrt(g*h). Capping there
                 * costs one square root and keeps the flow map, the drift on
                 * floating objects and the ripple scroll all believable. The
                 * DEPTHS are untouched, so this changes how the water looks and
                 * pushes, never where it goes. */
                float speed = sqrtf(ux * ux + uz * uz);
                float vmax = 2.0f * sqrtf(WF_GRAVITY * dd);
                if (speed > vmax && speed > 1e-6f) {
                    float k = vmax / speed;
                    ux *= k; uz *= k;
                }
                W.vx[c] = ux;
                W.vz[c] = uz;
            } else {
                W.vx[c] = W.vz[c] = 0.0f;
            }
        }
    }

    if (ni1 < 0) {
        W.any_wet = 0;
        W.bi0 = W.bj0 = 0;
        W.bi1 = W.bj1 = S - 1;
    } else {
        W.any_wet = 1;
        W.bi0 = ni0; W.bj0 = nj0; W.bi1 = ni1; W.bj1 = nj1;
    }
    return maxd;
}

/* Largest stable sub-step for the current water, from the shallow-water CFL
   condition dt <= cell / (2*sqrt(g*h)): deep water carries fast gravity waves
   and needs finer steps, shallow water does not. */
static float wf_stable_step(float maxd) {
    if (maxd < 0.01f) maxd = 0.01f;
    float dt = 0.45f * W.cell_w / sqrtf(WF_GRAVITY * maxd);
    if (dt > 0.033f) dt = 0.033f;    /* never coarser than ~1 frame  */
    if (dt < 0.002f) dt = 0.002f;    /* nor finer than is affordable */
    return dt;
}

/* --------------------------------------------------------------------------
   Momentum solver: the shallow-water equations with inertia

   The pipes above move water only down the slope of its surface: it has no memory of where it was going, so it creeps
   round a rock, turns a bend without touching the outer bank and leaves nothing behind an obstacle. Here every cell
   carries its MOMENTUM (depth x velocity), so all of that emerges: the flow piles up against a rock and splits round it
   with a wake behind, overshoots a bend and climbs the outer bank, races down a slope and jumps where it slows down.

   Finite volumes, the textbook scheme for rivers and floods:
     - HLL fluxes of mass and momentum across every face. Conservative: a thin fast jet falling into a deep pool hands
       its momentum to the whole pool (it barely stirs it) instead of dragging it along at its own speed;
     - hydrostatic reconstruction (Audusse et al. 2004): a lake at rest over any bed stays exactly at rest, and depths
       never go negative, so wet/dry fronts (a river advancing over dry ground) need no special cases;
     - second order (MUSCL reconstruction with a minmod limiter, Heun steps), so eddies are not smeared out at once;
       first order beside dry cells, rock and the map edge, where it must not overshoot;
     - Manning's friction of the bed, solved implicitly, which is what limits how fast a river runs.
   Rocks (obstacles) are walls that reflect the flow; the map edges are open (water leaves, never enters); the sea,
   placed water (hold), springs, rain, evaporation and the routing ground mean the same as for the pipes, so the editor,
   the scenes and the games need not know which solver runs.
   -------------------------------------------------------------------------- */

static int g_wf_solver = -1;    /* -1: not decided yet (environment), else G3D_WATER_SOLVER_* */
static int wf_solver(void) {
    if (g_wf_solver < 0) {
        const char *e = getenv("G3D_WATER_SOLVER");
        g_wf_solver = (e && (!strcmp(e, "pipes") || !strcmp(e, "0"))) ? G3D_WATER_SOLVER_PIPES : G3D_WATER_SOLVER_SWE;
    }
    return g_wf_solver;
}
void g3d_waterfield_set_solver(int solver) { wf_join(); g_wf_solver = solver == G3D_WATER_SOLVER_PIPES ? G3D_WATER_SOLVER_PIPES : G3D_WATER_SOLVER_SWE; }
int  g3d_waterfield_get_solver(void) { return wf_solver(); }
void g3d_waterfield_set_friction(float manning) { wf_join(); wf_wake_all(); W.manning = manning < 0.0f ? 0.0f : manning; }

static void wf_tiles_free(void);
static void wf_swe_free_rows(void) { wf_tiles_free(); }
static int wf_swe_ensure(void) {
    if (W.qx) return 1;
    size_t n = (size_t)W.side * (size_t)W.side;
    float **a[] = { &W.qx, &W.qz, &W.h0, &W.qx0, &W.qz0, &W.zb, &W.ux, &W.uz, &W.slx, &W.slz };
    for (size_t k = 0; k < sizeof a / sizeof a[0]; k++) *a[k] = (float *)calloc(k >= 8 ? 4 * n : n, sizeof(float));
    int ok = 1;
    for (size_t k = 0; k < sizeof a / sizeof a[0]; k++) if (!*a[k]) ok = 0;
    if (!ok) { for (size_t m = 0; m < sizeof a / sizeof a[0]; m++) { free(*a[m]); *a[m] = NULL; } wf_swe_free_rows(); return 0; }
    return 1;
}

#define WF_DRY   1e-4f      /* below this the velocity of a cell is taken as zero (q / h would blow up) */
static float wf_minmod(float a, float b) { return (a * b <= 0.0f) ? 0.0f : (fabsf(a) < fabsf(b) ? a : b); }

/* HLL flux across a face between a left and a right state (n = normal velocity, t = tangential), after the
   hydrostatic reconstruction: f[0] mass, f[1] normal momentum, f[2] tangential momentum (carried upwind). */
static void wf_hll(float hL, float uL, float vL, float hR, float uR, float vR, float f[3]) {
    const float g = WF_GRAVITY;
    if (hL <= 0.0f && hR <= 0.0f) { f[0] = f[1] = f[2] = 0.0f; return; }
    float cL = sqrtf(g * hL), cR = sqrtf(g * hR), sL, sR;
    if (hL <= 0.0f) { uL = 0.0f; sL = uR - 2.0f * cR; sR = uR + cR; }
    else if (hR <= 0.0f) { uR = 0.0f; sL = uL - cL; sR = uL + 2.0f * cL; }
    else { sL = fminf(uL - cL, uR - cR); sR = fmaxf(uL + cL, uR + cR); }
    float FL0 = hL * uL, FL1 = hL * uL * uL + 0.5f * g * hL * hL;
    float FR0 = hR * uR, FR1 = hR * uR * uR + 0.5f * g * hR * hR;
    if (sL >= 0.0f) { f[0] = FL0; f[1] = FL1; }
    else if (sR <= 0.0f) { f[0] = FR0; f[1] = FR1; }
    else {
        float inv = 1.0f / (sR - sL);
        f[0] = (sR * FL0 - sL * FR0 + sL * sR * (hR - hL)) * inv;
        f[1] = (sR * FL1 - sL * FR1 + sL * sR * (hR * uR - hL * uL)) * inv;
    }
    f[2] = f[0] * (f[0] > 0.0f ? vL : vR);
}

/* A cell's state at its two faces along one axis comes from its value plus/minus half its slope (MUSCL). The slopes
   (depth, surface, normal and tangential velocity) are computed once per cell and stage, minmod-limited, and only
   where both neighbours are wet open water: beside dry ground, rock or the edge the cell stays first order. */
static void wf_slopes(int c, int cm, int cp, const float *un, const float *ut, float *o) {
    o[0] = o[1] = o[2] = o[3] = 0.0f;
    float h = W.d[c];
    if (cm < 0 || cp < 0 || h <= WF_WET_EPS || W.d[cm] <= WF_WET_EPS || W.d[cp] <= WF_WET_EPS) return;
    if (W.obst && (W.obst[cm] || W.obst[cp])) return;
    float hm = W.d[cm], hp = W.d[cp], z = W.zb[c];
    float dh = wf_minmod(h - hm, hp - h);
    if (h - 0.5f * fabsf(dh) < 0.0f) dh = 0.0f;
    o[0] = dh;
    o[1] = wf_minmod((h + z) - (hm + W.zb[cm]), (hp + W.zb[cp]) - (h + z));
    o[2] = wf_minmod(un[c] - un[cm], un[cp] - un[c]);
    o[3] = wf_minmod(ut[c] - ut[cm], ut[cp] - ut[c]);
}

/* One face between cell a (its upper side) and cell b (its lower side); either may be -1 (the open map edge) or -2
   (rock: a mirror of the other side). sl are the slopes along this axis, un / ut the velocities normal and tangential
   to it. Writes the face's fluxes: o[0] mass, o[1] normal momentum as seen by a, o[2] as seen by b (they differ by
   the hydrostatic correction of each side), o[3] tangential momentum. */
static void wf_face3(int a, int b, const float *sl, const float *un, const float *ut, float sea_ghost, float *o) {
    const float g = WF_GRAVITY;
    float hl = 0, ul = 0, vl = 0, zl = 0, hr = 0, ur = 0, vr = 0, zr = 0;
    if (a >= 0) {
        const float *s = sl + 4 * (size_t)a;
        hl = W.d[a] + 0.5f * s[0]; zl = W.d[a] + W.zb[a] + 0.5f * s[1] - hl;
        ul = un[a] + 0.5f * s[2]; vl = ut[a] + 0.5f * s[3];
    }
    if (b >= 0) {
        const float *s = sl + 4 * (size_t)b;
        hr = W.d[b] - 0.5f * s[0]; zr = W.d[b] + W.zb[b] - 0.5f * s[1] - hr;
        ur = un[b] - 0.5f * s[2]; vr = ut[b] - 0.5f * s[3];
    }
    if (a < 0) {
        zl = zr;
        if (a == -2) { hl = hr; ul = -ur; vl = vr; }
        else { hl = sea_ghost > zr ? sea_ghost - zr : 0.0f; ul = vl = 0.0f; }
    }
    if (b < 0) {
        zr = zl;
        if (b == -2) { hr = hl; ur = -ul; vr = vl; }
        else { hr = sea_ghost > zl ? sea_ghost - zl : 0.0f; ur = vr = 0.0f; }
    }
    float zs = zl > zr ? zl : zr;
    float hls = hl + zl - zs; if (hls < 0.0f) hls = 0.0f;
    float hrs = hr + zr - zs; if (hrs < 0.0f) hrs = 0.0f;
    float f[3];
    wf_hll(hls, ul, vl, hrs, ur, vr, f);
    if (a == -1 && f[0] > 0.0f) { f[0] = 0.0f; f[2] = 0.0f; }   /* open edges let water out, never in */
    if (b == -1 && f[0] < 0.0f) { f[0] = 0.0f; f[2] = 0.0f; }
    o[0] = f[0];
    o[1] = f[1] + 0.5f * g * (hl * hl - hls * hls);
    o[2] = f[1] + 0.5f * g * (hr * hr - hrs * hrs);
    o[3] = f[2];
}

/* ---- the work, tile by tile ----
   The field is cut into WF_TILE x WF_TILE tiles. Only the tiles where the water moved in the last sub-step (or that
   something woke: a spring, an edit, the sea, rain) are computed, plus a ring of tiles around them; the rest is
   water at rest -- a calm sea, a still lake, dry ground -- and costs nothing. A face between a computed cell and a
   resting one carries nothing (both sides were still, and a closed face keeps the mass exact).
   Each tile writes only its own cells and the faces it owns (the face on the low side of each of its cells, and the
   map edge on its high side), so the tiles run on the job threads with no ordering between them. */
#define WF_TILE 16
static struct {
    int ntx, nty;                /* tiles per axis */
    unsigned char *act;          /* per tile: computed next sub-step (moving, or not quiet for long enough yet) */
    unsigned short *quiet;       /* per tile: sub-steps in a row without movement */
    unsigned char *proc;         /* per tile: computed this sub-step */
    unsigned char *wet;          /* per tile: holds water (for the wet box) */
    float *tdep, *tvel;          /* per tile: deepest and fastest water of its last sub-step */
    int *list; int nlist;        /* the tiles computed this sub-step */
    float *fx, *fz;              /* face fluxes, 4 per face: x faces (S+1) per row, z faces S per row, S+1 rows */
    int wake_all;
    float sea, k, h;
    int stage;
} WT;

static void wf_tiles_free(void) {
    free(WT.act); free(WT.quiet); free(WT.proc); free(WT.wet); free(WT.tdep); free(WT.tvel); free(WT.list); free(WT.fx); free(WT.fz);
    memset(&WT, 0, sizeof WT);
}
static int wf_tiles_ensure(void) {
    if (WT.act) return 1;
    int S = W.side;
    WT.ntx = WT.nty = (S + WF_TILE - 1) / WF_TILE;
    size_t nt = (size_t)WT.ntx * WT.nty, nf = (size_t)(S + 1) * S * 4;
    WT.act = (unsigned char *)calloc(nt, 1); WT.quiet = (unsigned short *)calloc(nt, sizeof(unsigned short)); WT.proc = (unsigned char *)calloc(nt, 1); WT.wet = (unsigned char *)calloc(nt, 1);
    WT.tdep = (float *)calloc(nt, sizeof(float)); WT.tvel = (float *)calloc(nt, sizeof(float));
    WT.list = (int *)malloc(nt * sizeof(int));
    WT.fx = (float *)calloc(nf, sizeof(float)); WT.fz = (float *)calloc(nf, sizeof(float));
    if (!WT.act || !WT.quiet || !WT.proc || !WT.wet || !WT.tdep || !WT.tvel || !WT.list || !WT.fx || !WT.fz) { wf_tiles_free(); return 0; }
    WT.wake_all = 1;
    return 1;
}
/* something changed the field from outside: everything is looked at again on the next sub-step */
static void wf_wake_all(void) { WT.wake_all = 1; }
static void wf_wake_cell(int i, int j) {
    if (WT.act && i >= 0 && j >= 0 && i < W.side && j < W.side) {
        int t = (j / WF_TILE) * WT.ntx + i / WF_TILE;
        WT.act[t] = 1; WT.quiet[t] = 0;
    }
}
#define WF_PROC(i, j) (WT.proc[((j) / WF_TILE) * WT.ntx + (i) / WF_TILE])

/* the tile t's cell range */
#define WF_TILE_RANGE(t) int tx_ = (t) % WT.ntx, ty_ = (t) / WT.ntx; \
    int i0 = tx_ * WF_TILE, j0 = ty_ * WF_TILE, i1 = i0 + WF_TILE - 1, j1 = j0 + WF_TILE - 1; \
    if (i1 > W.side - 1) i1 = W.side - 1; \
    if (j1 > W.side - 1) j1 = W.side - 1;

static void wf_job_prepare(void *ud, int b, int e) {   /* the bed (placed water is part of it) and the start state */
    (void)ud; int S = W.side;
    for (int n = b; n < e; n++) {
        WF_TILE_RANGE(WT.list[n]);
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                int c = j * S + i;
                /* the REAL ground, not the smoothed routing copy the pipes need: water with inertia runs over the
                   little pits that would trap the pipes' water, and a lake's surface comes out exactly level */
                W.zb[c] = W.terr[c];
                /* Placed water (hold) is a body the author put there: it never drains below its level nor moves on
                   its own, only what is poured on top of it flows. So for the solver it is part of the bed, and the
                   cell's water is just the excess: the mass stays exact (refilling it afterwards made water). */
                if (W.hold && W.hold[c] > G3D_NO_WATER_TEST) {
                    float keep = W.hold[c] - W.terr[c];
                    if (keep > 0.0f) {
                        W.d[c] = W.d[c] > keep ? W.d[c] - keep : 0.0f;
                        W.zb[c] += keep;
                    }
                }
                W.h0[c] = W.d[c]; W.qx0[c] = W.qx[c]; W.qz0[c] = W.qz[c];
            }
    }
}

static void wf_job_vel(void *ud, int b, int e) {        /* velocities once per cell */
    (void)ud; int S = W.side;
    for (int n = b; n < e; n++) {
        WF_TILE_RANGE(WT.list[n]);
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                int c = j * S + i;
                float h = W.d[c];
                if (h > WF_DRY && !(W.obst && W.obst[c])) { float ih = 1.0f / h; W.ux[c] = W.qx[c] * ih; W.uz[c] = W.qz[c] * ih; }
                else W.ux[c] = W.uz[c] = 0.0f;
            }
    }
}

static void wf_job_slopes(void *ud, int b, int e) {     /* limited slopes along x and z */
    (void)ud; int S = W.side;
    for (int n = b; n < e; n++) {
        WF_TILE_RANGE(WT.list[n]);
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                int c = j * S + i;
                wf_slopes(c, i > 0 ? c - 1 : -1, i < S - 1 ? c + 1 : -1, W.ux, W.uz, W.slx + 4 * (size_t)c);
                wf_slopes(c, j > 0 ? c - S : -1, j < S - 1 ? c + S : -1, W.uz, W.ux, W.slz + 4 * (size_t)c);
            }
    }
}

/* a face with no water on either side (and no sea beyond the edge) carries nothing */
#define WF_EMPTY(a, b) (((a) < 0 || W.d[a] <= 0.0f) && ((b) < 0 || W.d[b] <= 0.0f) \
                        && !((a) < 0 && (b) >= 0 && WT.sea > W.zb[b]) && !((b) < 0 && (a) >= 0 && WT.sea > W.zb[a]))
#define WF_CELL(c) ((W.obst && W.obst[c]) ? -2 : (c))
static void wf_one_face(int a, int b, int x_axis, float *o) {
    if (WF_EMPTY(a, b)) { o[0] = o[1] = o[2] = o[3] = 0.0f; return; }
    if (a >= 0) a = WF_CELL(a);
    if (b >= 0) b = WF_CELL(b);
    if (x_axis) wf_face3(a, b, W.slx, W.ux, W.uz, WT.sea, o);
    else        wf_face3(a, b, W.slz, W.uz, W.ux, WT.sea, o);
}
static void wf_job_faces(void *ud, int b, int e) {
    (void)ud; int S = W.side;
    for (int n = b; n < e; n++) {
        WF_TILE_RANGE(WT.list[n]);
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                int c = j * S + i;
                /* x face on the low side of the cell, between (i-1, j) and (i, j); the map edge on the high side */
                float *o = WT.fx + 4 * ((size_t)j * (S + 1) + i);
                if (i == 0) wf_one_face(-1, c, 1, o);
                else if (WF_PROC(i - 1, j)) wf_one_face(c - 1, c, 1, o);
                else o[0] = o[1] = o[2] = o[3] = 0.0f;
                if (i == S - 1) wf_one_face(c, -1, 1, WT.fx + 4 * ((size_t)j * (S + 1) + S));
                o = WT.fz + 4 * ((size_t)j * S + i);
                if (j == 0) wf_one_face(-1, c, 0, o);
                else if (WF_PROC(i, j - 1)) wf_one_face(c - S, c, 0, o);
                else o[0] = o[1] = o[2] = o[3] = 0.0f;
                if (j == S - 1) wf_one_face(c, -1, 0, WT.fz + 4 * ((size_t)S * S + i));
            }
    }
}
#undef WF_EMPTY
#undef WF_CELL

/* each cell gathers its four faces (a face towards a resting tile is closed), adds the bed's slope inside it (second
   order: -g h dz/dx with dz the difference of its reconstructed beds; zero where the reconstruction is flat) and takes
   the stage's Euler step (Heun: the second stage averages with the start) */
static void wf_job_update(void *ud, int b, int e) {
    (void)ud; int S = W.side;
    const float g = WF_GRAVITY, k = WT.k;
    for (int n = b; n < e; n++) {
        WF_TILE_RANGE(WT.list[n]);
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                int c = j * S + i;
                if (W.obst && W.obst[c]) continue;
                const float *L = WT.fx + 4 * ((size_t)j * (S + 1) + i), *R = L + 4;
                const float *T = WT.fz + 4 * ((size_t)j * S + i), *B = WT.fz + 4 * ((size_t)(j + 1) * S + i);
                int rOK = i == S - 1 || WF_PROC(i + 1, j), bOK = j == S - 1 || WF_PROC(i, j + 1);
                float rh = L[0], rqx = L[2], rqz = L[3];          /* the low faces: this cell is their b side */
                if (rOK) { rh -= R[0]; rqx -= R[1]; rqz -= R[3]; } /* the high faces: its a side */
                rh += T[0]; rqz += T[2]; rqx += T[3];
                if (bOK) { rh -= B[0]; rqz -= B[1]; rqx -= B[3]; }
                const float *sx = W.slx + 4 * (size_t)c, *sz = W.slz + 4 * (size_t)c;
                rqx -= g * W.d[c] * (sx[1] - sx[0]);
                rqz -= g * W.d[c] * (sz[1] - sz[0]);
                float hn = W.d[c] + k * rh, qxn = W.qx[c] + k * rqx, qzn = W.qz[c] + k * rqz;
                if (WT.stage == 1) { hn = 0.5f * (W.h0[c] + hn); qxn = 0.5f * (W.qx0[c] + qxn); qzn = 0.5f * (W.qz0[c] + qzn); }
                if (hn < 0.0f) hn = 0.0f;
                W.d[c] = hn; W.qx[c] = qxn; W.qz[c] = qzn;
            }
    }
}

/* the bed's friction (implicit, so it can stop a thin film dead without overshooting), placed water back on top, the
   cells' velocities, and per tile: wet or not, the deepest and fastest water, and whether anything moved */
#define WF_MOVING_V  0.0005f    /* m/s: slower water is at rest */
#define WF_MOVING_D  2e-6f      /* m per sub-step: a smaller change of depth is no change */
#define WF_QUIET_STEPS 64       /* sub-steps at rest before a tile sleeps */
static void wf_job_finish(void *ud, int b, int e) {
    (void)ud; int S = W.side;
    const float g = WF_GRAVITY, n2 = W.manning * W.manning, h = WT.h;
    for (int n = b; n < e; n++) {
        int t = WT.list[n];
        WF_TILE_RANGE(t);
        float maxd = 0.0f, maxv = 0.0f, moved = 0.0f;
        int wet = 0;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                int c = j * S + i;
                float mv = W.d[c];                       /* the water that moves (above placed water) */
                float dd = fabsf(mv - W.h0[c]);
                if (dd > moved) moved = dd;
                if (W.hold && W.hold[c] > G3D_NO_WATER_TEST) {
                    float keep = W.hold[c] - W.terr[c];
                    if (keep > 0.0f) W.d[c] = mv + keep;
                }
                float dep = W.d[c];
                float ux = 0.0f, uz = 0.0f;
                if (mv > WF_DRY) {
                    ux = W.qx[c] / mv; uz = W.qz[c] / mv;
                    float sp = sqrtf(ux * ux + uz * uz);
                    float hf = mv > 0.01f ? mv : 0.01f;
                    float fr = 1.0f + h * g * n2 * sp / (hf * cbrtf(hf));   /* Manning: h^(4/3) */
                    ux /= fr; uz /= fr;
                    W.qx[c] = ux * mv; W.qz[c] = uz * mv;
                } else W.qx[c] = W.qz[c] = 0.0f;
                if (dep > WF_WET_EPS) {
                    wet = 1;
                    if (dep > maxd) maxd = dep;
                    W.vx[c] = ux; W.vz[c] = uz;
                    float a = fabsf(ux) > fabsf(uz) ? fabsf(ux) : fabsf(uz);
                    if (a > maxv) maxv = a;
                } else W.vx[c] = W.vz[c] = 0.0f;
            }
        WT.wet[t] = (unsigned char)wet; WT.tdep[t] = maxd; WT.tvel[t] = maxv;
        /* A tile only rests after a while without movement: water sloshing stops for an instant at each turn
           (with its surface still tilted), and freezing it there would leave the tilt standing for good. */
        if (maxv > WF_MOVING_V || moved > WF_MOVING_D) { WT.quiet[t] = 0; WT.act[t] = 1; }
        else { if (WT.quiet[t] < 65535) WT.quiet[t]++; WT.act[t] = WT.quiet[t] < WF_QUIET_STEPS; }
    }
}

static float wf_substep_swe(float h) {
    int S = W.side;
    if (!wf_tiles_ensure()) return 0.0f;
    wf_sources(h);
    WT.sea = (W.sea > G3D_NO_WATER_TEST) ? W.sea : -1e30f;
    WT.k = h / W.cell_w; WT.h = h;
    int nt = WT.ntx * WT.nty;
    if (WT.wake_all || W.rain > 0.0f) {           /* rain falls everywhere: nothing rests */
        WT.wake_all = 0;
        for (int t = 0; t < nt; t++) { WT.act[t] = 1; WT.quiet[t] = 0; }
    }
    /* the tiles computed: the moving ones and a ring of tiles round them (the water may spill into them) */
    if (nt <= 0) return 0.0f;
    memset(WT.proc, 0, (size_t)nt);
    for (int ty = 0; ty < WT.nty; ty++)
        for (int tx = 0; tx < WT.ntx; tx++) {
            if (!WT.act[ty * WT.ntx + tx]) continue;
            for (int y = ty - 1; y <= ty + 1; y++)
                for (int x = tx - 1; x <= tx + 1; x++)
                    if (x >= 0 && y >= 0 && x < WT.ntx && y < WT.nty) WT.proc[y * WT.ntx + x] = 1;
        }
    WT.nlist = 0;
    for (int t = 0; t < nt; t++) if (WT.proc[t]) WT.list[WT.nlist++] = t;
    if (WT.nlist) {
        /* a few tiles per chunk; a handful in all is not worth waking the threads for */
        int grain = WT.nlist < 16 ? WT.nlist : 2;
        g3d_jobs_parallel_for(WT.nlist, grain, wf_job_prepare, NULL);
        for (int stage = 0; stage < 2; stage++) {   /* Heun: an Euler step, another from there, the average */
            WT.stage = stage;
            g3d_jobs_parallel_for(WT.nlist, grain, wf_job_vel, NULL);
            g3d_jobs_parallel_for(WT.nlist, grain, wf_job_slopes, NULL);
            g3d_jobs_parallel_for(WT.nlist, grain, wf_job_faces, NULL);
            g3d_jobs_parallel_for(WT.nlist, grain, wf_job_update, NULL);
        }
        g3d_jobs_parallel_for(WT.nlist, grain, wf_job_finish, NULL);
    }

    /* the deepest and fastest water of what was computed (for the next step's length), and the wet box over every
       wet tile (resting ones keep what they had) */
    float maxd = 0.0f, maxv = 0.0f;
    for (int n = 0; n < WT.nlist; n++) {
        int t = WT.list[n];
        if (WT.tdep[t] > maxd) maxd = WT.tdep[t];
        if (WT.tvel[t] > maxv) maxv = WT.tvel[t];
    }
    int tx0 = WT.ntx, ty0 = WT.nty, tx1 = -1, ty1 = -1;
    for (int ty = 0; ty < WT.nty; ty++)
        for (int tx = 0; tx < WT.ntx; tx++)
            if (WT.wet[ty * WT.ntx + tx]) {
                if (tx < tx0) tx0 = tx;
                if (tx > tx1) tx1 = tx;
                if (ty < ty0) ty0 = ty;
                if (ty > ty1) ty1 = ty;
            }
    W.maxv = maxv;
    if (tx1 < 0) {
        W.any_wet = 0;
        W.bi0 = W.bj0 = 0;
        W.bi1 = W.bj1 = S - 1;
    } else {
        W.any_wet = 1;
        W.bi0 = tx0 * WF_TILE; W.bj0 = ty0 * WF_TILE;
        W.bi1 = (tx1 + 1) * WF_TILE - 1; W.bj1 = (ty1 + 1) * WF_TILE - 1;
        if (W.bi1 > S - 1) W.bi1 = S - 1;
        if (W.bj1 > S - 1) W.bj1 = S - 1;
    }
    return maxd;
}
#undef WF_TILE_RANGE
#undef WF_PROC

/* one sub-step of whichever solver runs, and its stable length (the SWE one limited by the speed of the water too:
   CFL 0.4 over the fastest wave, |u| + sqrt(g h)) */
static float wf_step_any(float h) {
    if (wf_solver() == G3D_WATER_SOLVER_SWE && wf_swe_ensure()) { float r = wf_substep_swe(h); if (WT.nlist > 0) W.stepped = 1; return r; }
    W.stepped = 1;
    return wf_substep(h);
}
static float wf_stable_any(float maxd) {
    float dt = wf_stable_step(maxd);
    if (wf_solver() == G3D_WATER_SOLVER_SWE && W.qx) {
        if (maxd < 0.01f) maxd = 0.01f;
        float d2 = 0.4f * W.cell_w / (sqrtf(WF_GRAVITY * maxd) + W.maxv);
        if (d2 < dt) dt = d2 < 0.0005f ? 0.0005f : d2;
    }
    return dt;
}

/* Solid things standing in the water. Replaces the WHOLE set every call rather
   than adding to it: the caller rescans the scene periodically, and an additive
   API would pile duplicate rocks up forever -- the same bug the springs had.

   Boxes are { min_x, min_z, max_x, max_z }. The revision only moves when the
   mask actually CHANGED, so a rock that has not moved does not force everything
   keyed on the field (waterfall geometry, GPU uploads) to rebuild 30 times a
   second. */
const unsigned char *g3d_waterfield_obstacle_array(void) { return W.active ? W.obst : NULL; }

/* A cell an obstacle no longer covers gets back the water of a placed body (fill_basin, add_lake...): held cells only
   give away what is ABOVE their level, so the hole left by a rock taken out of a still lake never refilled and the
   water around it kept "falling" into it. */
static void wf_refill_freed(const unsigned char *old_mask, const unsigned char *new_mask) {
    if (!W.hold || !W.d) return;
    for (int c = 0, N = W.side * W.side; c < N; c++) {
        if (!old_mask[c] || (new_mask && new_mask[c])) continue;
        if (W.hold[c] <= G3D_NO_WATER_TEST) continue;
        float keep = W.hold[c] - W.terr[c];
        if (W.d[c] < keep) W.d[c] = keep;
    }
}

/* the water next to cells that became or stopped being rock has somewhere new to go (or must leave): wake it there */
static void wf_wake_mask_changes(const unsigned char *old_mask, const unsigned char *new_mask) {
    int S = W.side;
    for (int c = 0, N = S * S; c < N; c++)
        if ((old_mask ? old_mask[c] : 0) != (new_mask ? new_mask[c] : 0)) wf_wake_cell(c % S, c / S);
}

/* Games call this every frame (the splash system passes the boxes of the moving objects), so an unchanged mask must
   cost nothing and must not wake the resting water. */
int g3d_waterfield_set_obstacles(const float *boxes, int n) { wf_join();
    if (!W.active) return 0;
    int S = W.side, N = S * S;
    float cell = W.world_size / (float)(S - 1);
    float ox = -W.world_size * 0.5f, oz = -W.world_size * 0.5f;

    if (n <= 0 || !boxes) {
        if (!W.obst) return 0;
        wf_wake_mask_changes(W.obst, NULL);
        wf_refill_freed(W.obst, NULL);
        free(W.obst); W.obst = NULL;
        W.revision = ++g_wf_revision_seq;
        return 0;
    }

    unsigned char *mask = (unsigned char *)calloc((size_t)N, 1);
    if (!mask) return 0;

    int blocked = 0;
    for (int b = 0; b < n; b++) {
        const float *r = &boxes[b * 4];
        int i0 = (int)floorf((r[0] - ox) / cell);
        int i1 = (int)ceilf ((r[2] - ox) / cell);
        int j0 = (int)floorf((r[1] - oz) / cell);
        int j1 = (int)ceilf ((r[3] - oz) / cell);
        if (i0 < 0) i0 = 0; if (j0 < 0) j0 = 0;
        if (i1 > S - 1) i1 = S - 1; if (j1 > S - 1) j1 = S - 1;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++)
                if (!mask[j * S + i]) { mask[j * S + i] = 1; blocked++; }
    }

    if (W.obst && memcmp(W.obst, mask, (size_t)N) == 0) { free(mask); return blocked; }

    /* Water caught under a rock that just appeared is DISPLACED, not deleted:
       it goes to whichever neighbours are still free. Dropping it instead would
       make a river lose volume every time something was placed in it. */
    if (W.d) {
        for (int j = 0; j < S; j++)
            for (int i = 0; i < S; i++) {
                int c = j * S + i;
                if (!mask[c] || W.d[c] <= 0.0f) continue;
                int nb[4], nn = 0;
                if (i > 0     && !mask[c - 1]) nb[nn++] = c - 1;
                if (i < S - 1 && !mask[c + 1]) nb[nn++] = c + 1;
                if (j > 0     && !mask[c - S]) nb[nn++] = c - S;
                if (j < S - 1 && !mask[c + S]) nb[nn++] = c + S;
                if (!nn) continue;
                float share = W.d[c] / (float)nn;
                for (int k = 0; k < nn; k++) W.d[nb[k]] += share;
                W.d[c] = 0.0f;
            }
    }

    wf_wake_mask_changes(W.obst, mask);
    if (W.obst) wf_refill_freed(W.obst, mask);
    free(W.obst);
    W.obst = mask;
    W.revision = ++g_wf_revision_seq;
    return blocked;
}

int g3d_waterfield_obstacle_at(float x, float z) {
    if (!W.active || !W.obst) return 0;
    int S = W.side;
    float cell = W.world_size / (float)(S - 1);
    int i = (int)((x + W.world_size * 0.5f) / cell + 0.5f);
    int j = (int)((z + W.world_size * 0.5f) / cell + 0.5f);
    if (i < 0 || j < 0 || i >= S || j >= S) return 0;
    return W.obst[j * S + i] ? 1 : 0;
}

static void wf_step_sync(float dt) {
    if (!W.active || dt <= 0.0f) return;
    if (dt > 0.25f) dt = 0.25f;          /* ignore hitches / breakpoints */

    const int MAX_SUB = wf_solver() == G3D_WATER_SOLVER_SWE ? 16 : 8;
    float maxd = 0.0f;
    for (int j = W.bj0; j <= W.bj1; j++)
        for (int i = W.bi0; i <= W.bi1; i++) {
            float dep = W.d[j * W.side + i];
            if (dep > maxd) maxd = dep;
        }

    W.accum += dt;
    int n = 0;
    W.stepped = 0;
    while (n < MAX_SUB) {
        float h = wf_stable_any(maxd);
        if (W.accum < h) break;
        maxd = wf_step_any(h);
        W.accum -= h;
        n++;
    }
    if (n == MAX_SUB) W.accum = 0.0f;    /* fell behind: drop the backlog */
    /* only if something moved: the whole field at rest (a calm sea) does not make the renderer compare it again */
    if (n > 0 && W.stepped) W.revision = ++g_wf_revision_seq;
}

/* --------------------------------------------------------------------------
   Step on another thread

   A large map's field is hundreds of thousands of cells per sub-step: on the main thread it ate several ms of each
   frame. The renderer launches the step when the frame starts (g3d_waterfield_step_async) and waits for it right before
   using the water (g3d_waterfield_join), so it runs alongside the shadows and the main pass. Meanwhile the field can be
   READ (at most one sees a cell's value before or after); whatever changes it waits for the thread first.
   -------------------------------------------------------------------------- */
#if !defined(__EMSCRIPTEN__) && !defined(__vita__) && !defined(VITA)
#include <SDL.h>
static SDL_Thread *wf_thr;
static SDL_sem *wf_go, *wf_done;
static int wf_busy, wf_thr_failed;
static float wf_async_dt;
static int wf_worker(void *arg) {
    (void)arg;
    for (;;) { SDL_SemWait(wf_go); wf_step_sync(wf_async_dt); SDL_SemPost(wf_done); }
    return 0;
}
void g3d_waterfield_join(void) { if (wf_busy) { SDL_SemWait(wf_done); wf_busy = 0; } }
void g3d_waterfield_step_async(float dt) {
    wf_join();
    if (!W.active || dt <= 0.0f) return;
    if (!wf_thr && !wf_thr_failed && !getenv("G3D_WATER_SYNC")) {
        wf_go = SDL_CreateSemaphore(0); wf_done = SDL_CreateSemaphore(0);
        wf_thr = (wf_go && wf_done) ? SDL_CreateThread(wf_worker, "g3d_water", NULL) : NULL;
        if (wf_thr) SDL_DetachThread(wf_thr); else wf_thr_failed = 1;
    }
    if (!wf_thr) { wf_step_sync(dt); return; }
    wf_async_dt = dt; wf_busy = 1;
    SDL_SemPost(wf_go);
}
#else
void g3d_waterfield_join(void) {}
void g3d_waterfield_step_async(float dt) { wf_step_sync(dt); }
#endif

void g3d_waterfield_step(float dt) { wf_join(); wf_step_sync(dt); }

void g3d_waterfield_settle(float seconds) { wf_join();
    if (!W.active || seconds <= 0.0f) return;

    /* The stable step is computed with the DEEPEST water already present. Starting from
       zero accepted the largest possible step on the first iteration,
       which on an already full field violates the CFL by far: the first pass comes out
       unstable and the step collapses for the rest, so a freshly placed
       spring injects but its water never moves -- a column stays
       stuck in its cell.
       It was only noticeable from a game, because there the sea settles BEFORE
       the springs are created; in the editor the order is the opposite. */
    float t = 0.0f, maxd = 0.0f;
    for (int i = 0, n = W.side * W.side; i < n; i++)
        if (W.d[i] > maxd) maxd = W.d[i];
    int guard = 0;
    /* The cap must allow for the seconds ASKED FOR. It was fixed at 8000
       sub-steps: with the stable step of a full field that is about 60 s, so
       asking for 600 was the same as asking for 60 -- the river never finished
       filling however much you turned the knob up. */
    int limite = (int)(seconds / 0.001f) + 1000;   /* 0.001 = paso minimo */
    if (limite < 8000) limite = 8000;
    while (t < seconds && guard < limite) {
        float h = wf_stable_any(maxd);
        maxd = wf_step_any(h);
        t += h;
        guard++;
    }
    W.accum = 0.0f;
    W.revision = ++g_wf_revision_seq;
}

/* --------------------------------------------------------------------------
   Queries
   -------------------------------------------------------------------------- */

float g3d_waterfield_terrain_at(float x, float z) {
    if (!W.active) return 0.0f;
    int c[4]; float w[4];
    if (!wf_bilinear_setup(x, z, c, w)) return 0.0f;
    return W.terr[c[0]] * w[0] + W.terr[c[1]] * w[1]
         + W.terr[c[2]] * w[2] + W.terr[c[3]] * w[3];
}

float g3d_waterfield_level_at(float x, float z) {
    if (!W.active) return G3D_NO_WATER;
    int c[4]; float w[4];
    if (!wf_bilinear_setup(x, z, c, w)) {
        /* Outside the field the sea, if any, still extends to the horizon. */
        return (W.sea > G3D_NO_WATER_TEST) ? W.sea : G3D_NO_WATER;
    }
    /* Interpolate over the WET corners only, renormalising their weights. A dry
       corner sits on high ground; folding its terrain height into the average
       would tilt the surface up into the bank and make objects near the shore
       float above the water. */
    float sum = 0.0f, wsum = 0.0f;
    for (int k = 0; k < 4; k++) {
        if (W.d[c[k]] > WF_WET_EPS) {
            sum  += (W.terr[c[k]] + W.d[c[k]]) * w[k];
            wsum += w[k];
        }
    }
    if (wsum < 1e-5f) return G3D_NO_WATER;
    return sum / wsum;
}

float g3d_waterfield_depth_at(float x, float z) {
    if (!W.active) return 0.0f;
    float lvl = g3d_waterfield_level_at(x, z);
    if (lvl < G3D_NO_WATER_TEST) return 0.0f;
    float t = g3d_waterfield_terrain_at(x, z);
    return (lvl > t) ? (lvl - t) : 0.0f;
}

void g3d_waterfield_flow_at(float x, float z, float *vx, float *vz) {
    if (vx) *vx = 0.0f;
    if (vz) *vz = 0.0f;
    if (!W.active) return;
    int c[4]; float w[4];
    if (!wf_bilinear_setup(x, z, c, w)) return;
    float ax = 0.0f, az = 0.0f, wsum = 0.0f;
    for (int k = 0; k < 4; k++) {
        if (W.d[c[k]] > WF_WET_EPS) {
            ax   += W.vx[c[k]] * w[k];
            az   += W.vz[c[k]] * w[k];
            wsum += w[k];
        }
    }
    if (wsum < 1e-5f) return;
    if (vx) *vx = ax / wsum;
    if (vz) *vz = az / wsum;
}

int g3d_waterfield_wet_bounds(int *i0, int *j0, int *i1, int *j1) {
    if (!W.active || !W.any_wet) return 0;
    if (i0) *i0 = W.bi0;
    if (j0) *j0 = W.bj0;
    if (i1) *i1 = W.bi1;
    if (j1) *j1 = W.bj1;
    return 1;
}
