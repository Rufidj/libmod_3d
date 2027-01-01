#include <math.h>
#include "libmod_3d_ledge.h"

#define STEP 0.04f     /* vertical distance between rays */
#define NONE (-9.0f)   /* no wall there */

static float g_lip = 0.055f, g_side = 0.14f, g_reach = 0.374166f;
static float g_point[3];

void g3d_ledge_set(float lip, float side, float reach) {
    g_lip = lip > 0.0f ? lip : 0.055f;
    g_side = side > 0.0f ? side : 0.14f;
    g_reach = reach > 0.0f ? reach : 0.374166f;
}

/* How far the wall sticks out of the plane of the point: a ray thrown at it from one metre away */
static float jut(G3DLedgeRay ray, void *user, float x, float y, float z, float nx, float nz) {
    float d = ray(x + nx, y, z + nz, -nx, 0.0f, -nz, 1.6f, user);
    return d >= 1.59f ? NONE : 1.0f - d;
}

/* A ledge is a height where the stone sticks out and, just above, goes back in. The nearest one wins; distance in
   height weighs a little more than to the side. */
int g3d_ledge_search(G3DLedgeRay ray, void *user, float x, float y, float z, float nx, float nz, float span,
                     float out[3]) {
    float best = g_reach * g_reach;
    int found = 0;
    for (int k = 0; k < 3; k++) {
        float off = k == 1 ? -g_side : k == 2 ? g_side : 0.0f;
        float lx = x + nz * off, lz = z - nx * off;
        float up2 = jut(ray, user, lx, y + span + 2 * STEP, lz, nx, nz);
        float up1 = jut(ray, user, lx, y + span + STEP, lz, nx, nz);
        int inside = 0;
        for (int j = 0; j * STEP <= span * 2.0f + 0.001f; j++) {
            float high = y + span - j * STEP;
            float p = jut(ray, user, lx, high, lz, nx, nz);
            if (p > -0.3f && p - up2 > g_lip) {
                if (!inside) {
                    float dh = high + 0.02f - y, d = 1.3f * dh * dh + off * off;
                    if (d < best) {
                        best = d; found = 1;
                        out[0] = lx + nx * p; out[1] = high + 0.02f; out[2] = lz + nz * p;
                    }
                }
                inside = 1;
            } else {
                inside = 0;
            }
            up2 = up1; up1 = p;
        }
    }
    if (found) return 1;
    float p = jut(ray, user, x, y, z, nx, nz);
    if (p < -0.3f) p = 0.0f;
    out[0] = x + nx * p; out[1] = y; out[2] = z + nz * p;
    return 0;
}

#ifdef USE_JOLT
extern float g3d_jolt_ray_dist(float ox, float oy, float oz, float dx, float dy, float dz, float maxd);
#endif

static float world_ray(float ox, float oy, float oz, float dx, float dy, float dz, float maxd, void *user) {
    (void)user;
#ifdef USE_JOLT
    return g3d_jolt_ray_dist(ox, oy, oz, dx, dy, dz, maxd);
#else
    (void)ox; (void)oy; (void)oz; (void)dx; (void)dy; (void)dz;
    return maxd;
#endif
}

int g3d_ledge_find(float x, float y, float z, float nx, float nz, float span) {
    return g3d_ledge_search(world_ray, 0, x, y, z, nx, nz, span, g_point);
}
float g3d_ledge_x(void) { return g_point[0]; }
float g3d_ledge_y(void) { return g_point[1]; }
float g3d_ledge_z(void) { return g_point[2]; }
