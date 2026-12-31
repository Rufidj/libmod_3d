/* The momentum solver (G3D_WATER_SOLVER_SWE) against the physics it is meant to have -- things the old pipes model
   cannot do, each measured against the textbook value where there is one:
     1. a lake at rest over an uneven bed stays at rest, and no water is made or lost;
     2. a dam break: the front runs over dry ground at 2 sqrt(g h0), the exact (Ritter) solution without friction;
     3. a rock in a current: the water piles up in front of it by about the velocity head v^2 / 2g, and behind it
        the flow turns back on itself (a recirculating wake) -- with the pipes it never does;
     4. a bend: the outer bank stands higher than the inner one (superelevation, about v^2 W / (g R)), much more
        than with the pipes, which turn the corner without inertia.
   Pure CPU. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "libmod_3d_water_field.h"

static int fails = 0;
static void check(const char *w, int ok, const char *d) {
    printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", w, d && *d ? " -- " : "", d ? d : "");
    if (!ok) fails++;
}

static double volume(void) {
    const float *d = g3d_waterfield_depth_array();
    int n = g3d_waterfield_side() * g3d_waterfield_side();
    float cw = g3d_waterfield_world_size() / (float)(g3d_waterfield_side() - 1);
    double v = 0.0;
    for (int i = 0; i < n; i++) v += d[i];
    return v * cw * cw;
}

/* ---- 1. lake at rest ---- */
#define S1 97
static float t1[S1 * S1];
static void lake_at_rest(void) {
    printf("1. a lake at rest stays at rest, and keeps its water\n");
    const float ws = 48.0f;
    for (int j = 0; j < S1; j++)
        for (int i = 0; i < S1; i++) {
            float x = ((float)i / (S1 - 1) - 0.5f) * ws, z = ((float)j / (S1 - 1) - 0.5f) * ws;
            float r = sqrtf(x * x + z * z);
            /* a bowl with lumps and a sharp step on its bed */
            t1[j * S1 + i] = 0.02f * r * r + 0.6f * sinf(x * 0.7f) * cosf(z * 0.5f) + (x > 3.0f ? 1.0f : 0.0f);
        }
    g3d_waterfield_init(t1, S1, ws);
    g3d_waterfield_set_evaporation(0.0f);
    g3d_waterfield_add_spring(0.0f, 0.0f, 80.0f);   /* (a spring's rate is depth per second on its cell) */
    g3d_waterfield_settle(60.0f);
    g3d_waterfield_clear_springs();
    /* a lake just filled sloshes for a long time, as a real one would: a rough bed calms it down first. Then, with
       no friction at all, nothing may set it moving again -- the solver must not invent currents over the lumps */
    g3d_waterfield_set_friction(1.0f);
    g3d_waterfield_settle(60.0f);
    g3d_waterfield_set_friction(0.0f);
    double v0 = volume();
    g3d_waterfield_settle(60.0f);
    double v1 = volume();
    g3d_waterfield_set_friction(0.03f);
    float vmax = 0.0f, lo = 1e30f, hi = -1e30f;
    for (float x = -8.0f; x <= 8.0f; x += 0.5f)
        for (float z = -8.0f; z <= 8.0f; z += 0.5f) {
            if (g3d_waterfield_depth_at(x, z) < 0.3f) continue;
            float vx, vz; g3d_waterfield_flow_at(x, z, &vx, &vz);
            float v = sqrtf(vx * vx + vz * vz); if (v > vmax) vmax = v;
            float l = g3d_waterfield_level_at(x, z); if (l < lo) lo = l; if (l > hi) hi = l;
        }
    char buf[200];
    snprintf(buf, sizeof buf, "%.2f m3 -> %.2f m3 over a minute", v0, v1);
    check("no water is made or lost", fabs(v1 - v0) < v0 * 0.002 + 0.01, buf);
    snprintf(buf, sizeof buf, "fastest %.4f m/s", vmax);
    check("the water is still", vmax < 0.005f, buf);
    snprintf(buf, sizeof buf, "surface %.3f .. %.3f", lo, hi);
    check("its surface is level over lumps and a step", hi - lo < 0.005f, buf);
    g3d_waterfield_shutdown();
}

/* ---- 2. dam break over dry ground ---- */
#define S2 257
static float t2[S2 * S2];
static void dam_break(void) {
    printf("2. a dam break runs out at 2 sqrt(g h0)\n");
    const float ws = 128.0f, h0 = 1.0f;
    /* a long flat channel (walls 5 m high at |z| > 4); a dam at x = -40 holds a reservoir filled from a spring */
    for (int j = 0; j < S2; j++)
        for (int i = 0; i < S2; i++) {
            float x = ((float)i / (S2 - 1) - 0.5f) * ws, z = ((float)j / (S2 - 1) - 0.5f) * ws;
            float h = fabsf(z) > 4.0f ? 5.0f : 0.0f;
            if (x > -40.5f && x < -39.5f) h = 5.0f;   /* the dam */
            if (x < -60.0f) h = 5.0f;                  /* the back wall */
            t2[j * S2 + i] = h;
        }
    g3d_waterfield_init(t2, S2, ws);
    g3d_waterfield_set_evaporation(0.0f);
    g3d_waterfield_add_spring(-50.0f, 0.0f, 40.0f);
    /* fill to h0 (a spring adds depth to one cell: its rate x seconds = cells x depth), then calm it with a rough bed */
    int cells = 0;
    for (int j = 0; j < S2; j++) for (int i = 0; i < S2; i++) {
        float x = ((float)i / (S2 - 1) - 0.5f) * ws;
        if (t2[j * S2 + i] == 0.0f && x < -40.0f) cells++;
    }
    g3d_waterfield_settle((float)cells * h0 / 40.0f);
    g3d_waterfield_clear_springs();
    g3d_waterfield_set_friction(1.0f);
    g3d_waterfield_settle(60.0f);
    g3d_waterfield_set_friction(0.0f);                 /* Ritter's solution has none */
    float hr = g3d_waterfield_depth_at(-50.0f, 0.0f);
    /* open the dam */
    for (int j = 0; j < S2; j++) for (int i = 0; i < S2; i++) {
        float x = ((float)i / (S2 - 1) - 0.5f) * ws, z = ((float)j / (S2 - 1) - 0.5f) * ws;
        if (x > -40.5f && x < -39.5f && fabsf(z) <= 4.0f) t2[j * S2 + i] = 0.0f;
    }
    g3d_waterfield_set_terrain(t2);
    const float T = 2.0f, c0 = sqrtf(9.81f * hr);
    g3d_waterfield_settle(T);
    /* Ritter: h = (2 c0 - x / t)^2 / 9g between -c0 t and 2 c0 t. The very tip, where the depth goes to zero, always
       lags on a grid; the profile behind it is what is compared */
    float err = 0.0f;
    for (float x = -0.8f * c0 * T; x <= 1.2f * c0 * T; x += 0.5f) {
        float a = 2.0f * c0 - x / T, ex = a * a / (9.0f * 9.81f);
        float e = fabsf(g3d_waterfield_depth_at(x - 40.0f, 0.0f) - ex);
        if (e > err) err = e;
    }
    char buf[200];
    snprintf(buf, sizeof buf, "reservoir %.3f m; worst error along the wave %.3f m after %.0f s", hr, err, T);
    check("the wave has the shape of the exact solution", err < 0.06f * hr, buf);
    float hd = g3d_waterfield_depth_at(-40.0f, 0.0f);
    snprintf(buf, sizeof buf, "%.3f m at the dam, exact 4/9 h0 = %.3f", hd, 4.0f / 9.0f * hr);
    check("at the dam the depth is 4/9 of the reservoir's", fabsf(hd - 4.0f / 9.0f * hr) < 0.03f * hr, buf);
    float front = 0.0f;
    for (float x = 0.0f; x < 3.0f * c0 * T; x += 0.25f) if (g3d_waterfield_depth_at(x - 40.0f, 0.0f) > 0.01f * hr) front = x;
    /* where the exact wave is 1 % of the reservoir deep: 2 c0 - x / t = 0.3 c0 */
    snprintf(buf, sizeof buf, "1 %% deep at %.1f m, exact %.1f m (the tip itself at %.1f m)", front, 1.7f * c0 * T, 2.0f * c0 * T);
    check("and its front runs out at nearly 2 sqrt(g h0)", front > 0.8f * 1.7f * c0 * T && front < 1.05f * 1.7f * c0 * T, buf);
    g3d_waterfield_set_friction(0.03f);
    g3d_waterfield_shutdown();
}

/* ---- 3. a rock in a current ---- */
#define S3 193
static float t3[S3 * S3];
static void channel(int with_bend) {
    const float ws = 96.0f;
    for (int j = 0; j < S3; j++)
        for (int i = 0; i < S3; i++) {
            float x = ((float)i / (S3 - 1) - 0.5f) * ws, z = ((float)j / (S3 - 1) - 0.5f) * ws;
            float h;
            if (!with_bend) {
                h = 10.0f - 0.01f * x;                                   /* 1 % slope towards +x */
                if (fabsf(z) > 8.0f) h += 5.0f;                          /* banks */
            } else {
                /* a U: up the line x = -20 from z = -48 to 0, round a half circle of radius 20 about (0, 0) over the
                   top, and down the line x = 20; 10 m wide, falling 1 % along its length s */
                float s, off;
                if (z < 0.0f) {
                    if (x < 0.0f) { s = z + 48.0f; off = x + 20.0f; }
                    else          { s = 48.0f + 20.0f * 3.14159265f - z; off = x - 20.0f; }
                } else {
                    float a = atan2f(z, x), r = sqrtf(x * x + z * z);
                    s = 48.0f + (3.14159265f - a) * 20.0f; off = r - 20.0f;
                }
                h = 10.0f - 0.01f * s;
                if (fabsf(off) > 5.0f) h += 5.0f;
            }
            t3[j * S3 + i] = h;
        }
    g3d_waterfield_init(t3, S3, ws);
    g3d_waterfield_set_evaporation(0.0f);
}

static void rock(int solver, float *pile, float *v_up, float *wake_min) {
    g3d_waterfield_set_solver(solver);
    channel(0);
    g3d_waterfield_add_spring(-44.0f, 0.0f, 30.0f);
    g3d_waterfield_settle(40.0f);
    float before = g3d_waterfield_level_at(-4.0f, 0.0f);
    float vx, vz; g3d_waterfield_flow_at(-4.0f, 0.0f, &vx, &vz);
    *v_up = vx;
    const float box[4] = { -1.5f, -1.5f, 1.5f, 1.5f };   /* a 3 x 3 m rock in the middle */
    g3d_waterfield_set_obstacles(box, 1);
    g3d_waterfield_settle(40.0f);
    *pile = g3d_waterfield_level_at(-2.0f, 0.0f) - before;
    /* the lee: on the centre line just behind the rock, the flow runs back upstream into it */
    float m = 1e30f;
    for (float x = 2.0f; x <= 5.0f; x += 0.5f) {
        g3d_waterfield_flow_at(x, 0.0f, &vx, &vz);
        if (vx < m) m = vx;
    }
    *wake_min = m;
    g3d_waterfield_shutdown();
}

static void rock_test(void) {
    printf("3. a rock in a current: it piles up in front, and the wake turns back behind it\n");
    float pile_s, v_s, wake_s, pile_p, v_p, wake_p;
    rock(G3D_WATER_SOLVER_SWE, &pile_s, &v_s, &wake_s);
    rock(G3D_WATER_SOLVER_PIPES, &pile_p, &v_p, &wake_p);
    char buf[240];
    float head = v_s * v_s / (2.0f * 9.81f);
    snprintf(buf, sizeof buf, "current %.2f m/s, rises %.3f m in front (velocity head %.3f)", v_s, pile_s, head);
    check("the water piles up against the rock", pile_s > head * 0.5f, buf);
    snprintf(buf, sizeof buf, "slowest flow on the centre line behind it %.3f m/s (pipes: %.3f)", wake_s, wake_p);
    check("behind the rock the water flows back (a recirculating wake)", wake_s < -0.02f, buf);
    check("which the pipes never do", wake_p >= -0.001f, buf);
    g3d_waterfield_set_solver(G3D_WATER_SOLVER_SWE);
}

/* ---- 4. a bend ---- */
static float superelevation(int solver, float *speed) {
    g3d_waterfield_set_solver(solver);
    channel(1);
    g3d_waterfield_add_spring(-20.0f, -44.0f, 30.0f);
    g3d_waterfield_settle(60.0f);
    /* the top of the bend, (0, 20): outer bank at r = 24, inner at r = 16 */
    float outer = g3d_waterfield_level_at(0.0f, 23.5f), inner = g3d_waterfield_level_at(0.0f, 16.5f);
    float vx, vz; g3d_waterfield_flow_at(0.0f, 20.0f, &vx, &vz);
    *speed = sqrtf(vx * vx + vz * vz);
    g3d_waterfield_shutdown();
    return outer - inner;
}

static void bend_test(void) {
    printf("4. a bend: the outer bank stands higher than the inner one\n");
    float vs, vp;
    float ds = superelevation(G3D_WATER_SOLVER_SWE, &vs);
    float dp = superelevation(G3D_WATER_SOLVER_PIPES, &vp);
    float theory = vs * vs * 7.0f / (9.81f * 20.0f);
    char buf[240];
    snprintf(buf, sizeof buf, "outer - inner %.3f m at %.2f m/s (v^2 W / g R = %.3f); pipes %.3f m", ds, vs, theory, dp);
    check("the outer bank is higher, as much as the theory says", ds > theory * 0.5f && ds < theory * 2.0f, buf);
    check("far more than with the pipes", ds > dp * 2.0f + 0.005f, buf);
    g3d_waterfield_set_solver(G3D_WATER_SOLVER_SWE);
}

int main(void) {
    g3d_waterfield_set_solver(G3D_WATER_SOLVER_SWE);
    lake_at_rest();
    dam_break();
    rock_test();
    bend_test();
    printf("\n%s (%d failure%s)\n", fails ? "FAILURES" : "ALL OK", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
