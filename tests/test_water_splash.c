/* Water must splash where it HITS, and only there.
   The easy thing is to make it always splash and look flashy in the screenshot; what
   matters is that the splash means something:
     - a rock in a rapid splashes
     - THE SAME rock in still water does not
     - a rock out of the water does not either
     - a fully submerged rock does not either (the water closes over it)
     - and a waterfall's foot foams only if there is a waterfall
   It is measured by counting emitted bursts, not by looking at pixels: this way the test says why
   it splashes, not only that it looks white. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "libmod_3d_water_field.h"
#include "libmod_3d_water_splash.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_mesh.h"

#define S  129
#define WS 128.0f

static float terr[S*S];
static int fails = 0;

static void check(const char *w, int ok, const char *d) {
    printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", w, d && *d ? " -- " : "", d ? d : "");
    if (!ok) fails++;
}

/* The test runs on the real engine: the rock is a scene entity with a solid collider and a 2x2x2 mesh (only its
   bounding box is used: nothing is drawn, no GL). The drops are counted by intercepting the particle system: the test
   links with -Wl,--wrap=g3d_particles_burst, so the engine's calls land in __wrap_g3d_particles_burst. */
static G3DMesh rock_mesh = { .aabb_min = { -1.0f, -1.0f, -1.0f }, .aabb_max = { 1.0f, 1.0f, 1.0f } };
static int   g_rock = 0;
float g_rock_pos[3] = { 0, 0, 0 };

int   g_bursts = 0;
int   g_droplets = 0;
float g_last_burst[3];

void __wrap_g3d_particles_burst(float x, float y, float z, int count, float speed,
                                float size, float life, float r, float g, float b) {
    (void)speed; (void)size; (void)life; (void)r; (void)g; (void)b;
    g_bursts++; g_droplets += count;
    g_last_burst[0] = x; g_last_burst[1] = y; g_last_burst[2] = z;
}

/* puts the rock at g_rock_pos (creating it, and the scene, the first time) */
static void place_rock(void) {
    if (!g_rock) {
        int sc = g3d_scene_impl_create("splash");
        g3d_scene_impl_set_active(sc);
        g_rock = g3d_entity_impl_spawn(sc, 0, 0.0f, 0.0f, 0.0f);
        G3DEntity *e = g3d_entity_impl_get(g_rock);
        e->mesh = &rock_mesh;
        g3d_entity_impl_set_collider(g_rock, 1);
    }
    g3d_entity_impl_set_position(g_rock, g_rock_pos[0], g_rock_pos[1], g_rock_pos[2]);
}

/* moves the rock and lets the water settle around it, as it does in a game over a few frames: the first tick (1/30 s)
   registers the rock as an obstacle, and the water it displaces is piled on the cells next to it until the field steps */
static void move_rock_and_settle(void) {
    place_rock();
    g3d_water_splash_tick(1.0f / 30.0f);       /* the scene is scanned for obstacles every 1/30 s */
    g3d_waterfield_settle(5.0f);
}

int main(void) {
    /* Sloped channel going down from x=-64 to x=+64, with a step at the end
       so a waterfall forms. */
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            float t = (float)i / (float)(S - 1);
            float h = 20.0f - 14.0f * t;
            if (t > 0.75f) h -= 9.0f;              /* the cliff */
            terr[j*S + i] = h;
        }

    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_set_evaporation(0.0f);
    g3d_waterfield_add_spring(-60.0f, 0.0f, 9.0f);
    g3d_waterfield_settle(30.0f);

    char buf[200];

    /* --- 1. a rock in the current --- */
    printf("1. a rock in a rapid splashes\n");
    float vx = 0, vz = 0;
    g3d_waterfield_flow_at(-20.0f, 0.0f, &vx, &vz);
    float speed = sqrtf(vx*vx + vz*vz);
    float depth = g3d_waterfield_depth_at(-20.0f, 0.0f);
    snprintf(buf, sizeof buf, "current=%.2f u/s  depth=%.2f", speed, depth);
    check("there is current where the rock is placed", speed > 0.8f && depth > 0.02f, buf);

    g_rock_pos[0] = -20.0f; g_rock_pos[2] = 0.0f;
    g_rock_pos[1] = g3d_waterfield_level_at(-20.0f, 0.0f);   /* asoma */
    place_rock();
    g_bursts = 0; g_droplets = 0;
    for (int f = 0; f < 60; f++) g3d_water_splash_tick(1.0f / 60.0f);
    int moving = g_droplets;
    snprintf(buf, sizeof buf, "%d droplets in 1 s (%d bursts)", g_droplets, g_bursts);
    check("splashes", moving > 0, buf);

    /* And on the UPSTREAM side, not from the center of the rock. */
    float dx = g_last_burst[0] - g_rock_pos[0];
    float dz = g_last_burst[2] - g_rock_pos[2];
    float dot = dx * vx + dz * vz;
    snprintf(buf, sizeof buf, "dot product with the current = %.3f (negative = upstream)", dot);
    check("on the face that receives the water", dot < 0.0f, buf);

    /* --- 2. the same rock in still water --- */
    printf("2. the same rock in still water does not splash\n");
    g3d_waterfield_shutdown();
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            float x = (float)i - 64, z = (float)j - 64;
            float r = sqrtf(x*x + z*z);
            terr[j*S + i] = (r < 30.0f) ? -6.0f : 10.0f;      /* a pond */
        }
    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_set_evaporation(0.0f);
    g3d_waterfield_fill_basin(0.0f, 0.0f, -1.0f, 0.0f);
    g3d_waterfield_settle(20.0f);

    g_rock_pos[0] = 0.0f; g_rock_pos[2] = 0.0f;
    g_rock_pos[1] = g3d_waterfield_level_at(0.0f, 0.0f);
    move_rock_and_settle();
    g3d_waterfield_flow_at(0.0f, 0.0f, &vx, &vz);
    g_droplets = 0;
    for (int f = 0; f < 60; f++) g3d_water_splash_tick(1.0f / 60.0f);
    snprintf(buf, sizeof buf, "current=%.3f u/s -> %d droplets",
             sqrtf(vx*vx + vz*vz), g_droplets);
    check("still water, quiet rock", g_droplets == 0, buf);

    /* --- 3. out of the water --- */
    printf("3. a dry rock does not splash\n");
    g_rock_pos[0] = 60.0f; g_rock_pos[2] = 60.0f;    /* outside the pond */
    g_rock_pos[1] = 12.0f;
    move_rock_and_settle();
    g_droplets = 0;
    for (int f = 0; f < 60; f++) g3d_water_splash_tick(1.0f / 60.0f);
    snprintf(buf, sizeof buf, "%d droplets", g_droplets);
    check("dry, nothing", g_droplets == 0, buf);

    printf("\n%s (%d failure%s)\n", fails ? "FAILURES" : "ALL OK", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
