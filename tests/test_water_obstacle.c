/* Water must flow AROUND rocks, not through them.
   Splashing on the rock without deflecting is a trick: the foam is visible but the river
   still passes through the stone. What is measured here is the real
   deflection, with the three things that reveal it:
     - no running water remains inside the rock
     - upstream it piles up (it hits something)
     - and more passes along the sides than before (it goes where it can)
   THE SAME channel is compared with and without a rock, so there is no way for it to pass
   by chance. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "libmod_3d_water_field.h"

#define S  129
#define WS 128.0f

static float terr[S*S];
static int fails = 0;

static void check(const char *w, int ok, const char *d) {
    printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", w, d && *d ? " -- " : "", d ? d : "");
    if (!ok) fails++;
}

/* Channel sloping from -x to +x, with a groove in z so the water stays
   concentrated and what it does on meeting the stone is noticeable. */
static void build_river(void) {
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            float t = (float)i / (float)(S - 1);
            float dz = fabsf((float)j - (float)(S/2));
            float groove = (dz < 10.0f) ? (3.0f * (1.0f - dz / 10.0f)) : 0.0f;
            terr[j*S + i] = 24.0f - 16.0f * t - groove;
        }
}

/* Water in the band NEXT TO the rock. Two single points are not enough: the
   channel is narrow and the deflected water spreads, so what counts is
   how much there is in the whole side strip. */
static float side_water(void) {
    double sum = 0.0;
    for (float x = -6.0f; x <= 6.0f; x += 1.0f)
        for (float z = 4.0f; z <= 12.0f; z += 1.0f) {
            sum += g3d_waterfield_depth_at(x,  z);
            sum += g3d_waterfield_depth_at(x, -z);
        }
    return (float)sum;
}

static void run(float *out_depth, int n_samples, const float *rock) {
    g3d_waterfield_shutdown();
    build_river();
    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_set_evaporation(0.0f);
    g3d_waterfield_add_spring(-56.0f, 0.0f, 14.0f);
    if (rock) g3d_waterfield_set_obstacles(rock, 1);
    g3d_waterfield_settle(60.0f);
    (void)n_samples; (void)out_depth;
}

int main(void) {
    char buf[220];

    /* The rock: an 8x8 block in the middle of the channel, at x=0. */
    const float rock[4] = { -4.0f, -4.0f, 4.0f, 4.0f };

    /* --- without rock --- */
    run(NULL, 0, NULL);
    float free_mid    = g3d_waterfield_depth_at(0.0f, 0.0f);
    float free_up     = g3d_waterfield_depth_at(-8.0f, 0.0f);
    float free_side   = side_water();
    printf("free channel: center=%.3f  upstream=%.3f  sides=%.3f\n",
           free_mid, free_up, free_side);
    check("the river runs down the middle", free_mid > 0.01f, NULL);

    /* --- with rock --- */
    run(NULL, 0, rock);
    float rock_mid  = g3d_waterfield_depth_at(0.0f, 0.0f);
    float rock_up   = g3d_waterfield_depth_at(-8.0f, 0.0f);
    float rock_side = side_water();
    printf("with rock:    center=%.3f  upstream=%.3f  sides=%.3f\n",
           rock_mid, rock_up, rock_side);

    printf("1. water does not go through the stone\n");
    snprintf(buf, sizeof buf, "%.4f inside the rock (before %.4f)", rock_mid, free_mid);
    check("no water runs inside", rock_mid < free_mid * 0.35f, buf);
    check("the cell is marked", g3d_waterfield_obstacle_at(0.0f, 0.0f) == 1, NULL);
    check("and the one right next to it is not", g3d_waterfield_obstacle_at(0.0f, 7.0f) == 0, NULL);

    printf("2. it piles up upstream\n");
    snprintf(buf, sizeof buf, "%.4f -> %.4f right in front of the rock", free_up, rock_up);
    check("the level rises on impact", rock_up > free_up * 1.05f, buf);

    printf("3. and it goes around the sides\n");
    snprintf(buf, sizeof buf, "%.3f -> %.3f of water in the side strip", free_side, rock_side);
    check("more water passes outside", rock_side > free_side * 1.05f, buf);

    printf("4. removing the rock leaves it as it was\n");
    g3d_waterfield_set_obstacles(NULL, 0);
    check("the cell is released", g3d_waterfield_obstacle_at(0.0f, 0.0f) == 0, NULL);
    g3d_waterfield_settle(60.0f);
    float back = g3d_waterfield_depth_at(0.0f, 0.0f);
    snprintf(buf, sizeof buf, "%.4f (free was %.4f)", back, free_mid);
    check("the river returns to the middle", back > free_mid * 0.5f, buf);

    printf("\n%s (%d failure%s)\n", fails ? "FAILURES" : "ALL OK", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
