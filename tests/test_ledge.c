/* Ledges (libmod_3d_ledge.c): on the CPU, against a wall made up here: its face is the plane z = 0 looking at +z,
   with one step that sticks out 10 cm up to y = 2 and from x = -1 to 1. */
#include <stdio.h>
#include <math.h>
#include "libmod_3d_ledge.h"

static int fails = 0;
static void check(const char *w, int ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", w); if (!ok) fails++; }

static float wall(float ox, float oy, float oz, float dx, float dy, float dz, float maxd, void *user) {
    (void)dx; (void)dy; (void)dz; (void)user;
    if (oy > 5.0f) return maxd;
    return oz - ((oy <= 2.0f && fabsf(ox) <= 1.0f) ? 0.1f : 0.0f);
}

static int find(float x, float y, float span, float out[3]) {
    return g3d_ledge_search(wall, 0, x, y, 0.0f, 0.0f, 1.0f, span, out);
}

int main(void) {
    float o[3];
    check("finds the step", find(0, 1.9f, 0.35f, o) && fabsf(o[1] - 2.0f) < 0.045f && fabsf(o[2] - 0.1f) < 0.001f);
    check("not out of the span", !find(0, 1.5f, 0.1f, o) && o[1] == 1.5f && fabsf(o[2] - 0.1f) < 0.001f);
    check("none on a plain wall", !find(3, 1.9f, 0.35f, o) && fabsf(o[2]) < 0.001f);
    check("looks to the side", find(1.1f, 1.9f, 0.35f, o) && o[0] < 1.0f);
    check("no wall: the point itself", !find(0, 7.0f, 0.2f, o) && o[2] == 0.0f);
    g3d_ledge_set(0.2f, 0, 0);
    check("a lip shallower than asked is no ledge", !find(0, 1.9f, 0.35f, o));
    g3d_ledge_set(0, 0, 0.05f);
    check("out of reach", !find(0, 1.8f, 0.35f, o));
    g3d_ledge_set(0, 0, 0);
    check("defaults again", find(0, 1.9f, 0.35f, o));
    printf("%s\n", fails ? "FAILED" : "OK");
    return fails != 0;
}
