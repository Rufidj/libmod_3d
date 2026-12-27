/* A waterfall must SPLIT when it meets a rock, and join again
   below. Splashing is not enough: the foam is visible but the curtain still passes
   through the stone, which is exactly what was meant to be fixed.

   What is measured is the geometry, comparing THE SAME waterfall with and without a rock:
     - with the rock in front the curtain splits into strips (more quads)
     - a gap remains: no strip covers the span the stone hides
     - and where it hits a splash point appears
   And most importantly: removing the rock brings back EXACTLY the previous curtain.
   Otherwise, each rock would leave extra geometry forever. */
#include <SDL2/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <math.h>
#include "libmod_3d_camera.h"
#include "libmod_3d_water_field.h"
#include "libmod_3d_water_falls.h"

#define S  129
#define WS 128.0f
/* The strips a curtain is split into (the module's WF_SPLIT_COLS). */
#define WF_COLS_TEST 4

static float terr[S*S];
static int fails = 0;

/* Linked against the whole engine (g3d): the particles, camera, fog and sky functions are the real ones. */

static void check(const char *w, int ok, const char *d) {
    printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", w, d && *d ? " -- " : "", d ? d : "");
    if (!ok) fails++;
}

/* The geometry is rebuilt on demand. It is forced by asking for the feet, which is the
   same rebuild drawing does but without needing a camera or
   shaders: here the geometry is measured, not how it is painted. */
static float g_feet[256 * 5];
static int   g_nfeet = 0;
static void rebuild(void) { g_nfeet = g3d_water_falls_feet(g_feet, 256); }

int main(void) {
    char b[220];
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_Window *w = SDL_CreateWindow("r", 0, 0, 64, 64,
                                     SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext ctx = SDL_GL_CreateContext(w);

    /* Plateau with a V channel that carries the water to the cliff edge,
       at x = 0, where it drops straight down. */
    const float TOP = 20.0f, BOT = 4.0f;
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            float dz = fabsf((float)j - (float)(S/2));
            float groove = (dz < 6.0f) ? (2.5f * (1.0f - dz / 6.0f)) : 0.0f;
            terr[j*S + i] = (i < S/2)
                          ? TOP + 4.0f * (1.0f - (float)i / (float)(S/2)) - groove
                          : BOT;
        }

    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_set_evaporation(0.0f);
    g3d_waterfield_add_spring(-56.0f, 0.0f, 14.0f);
    g3d_waterfield_settle(60.0f);

    g3d_water_falls_set_obstacles(NULL, 0);
    rebuild();
    int limpio = g3d_water_falls_count();
    snprintf(b, sizeof b, "%d curtains", limpio);
    check("there is a waterfall to talk about", limpio > 0, b);
    snprintf(b, sizeof b, "%d split", g3d_water_falls_split_count());
    check("without rocks nothing splits", g3d_water_falls_split_count() == 0, b);

    printf("1. with a rock in front, the curtain opens\n");
    /* A stone halfway down the wall, right in the channel (x ~ 0, z ~ 0). */
    const float ROCK_Y0 = 9.0f, ROCK_Y1 = 14.0f;
    float rock[6] = { -3.0f, ROCK_Y0, -4.0f, 3.0f, ROCK_Y1, 4.0f };
    g3d_water_falls_set_obstacles(rock, 1);
    rebuild();
    int conroca = g3d_water_falls_count();
    snprintf(b, sizeof b, "%d curtains with the rock, %d without it", conroca, limpio);
    check("the curtain splits into strips", conroca > limpio, b);
    snprintf(b, sizeof b, "%d split curtains", g3d_water_falls_split_count());
    check("and is recorded as split", g3d_water_falls_split_count() > 0, b);

    printf("2. and a GAP remains where the stone is\n");
    /* The gap is checked by COUNTING. The rock is wider than the curtain and its
       vertical span falls entirely inside the drop, so every strip must
       come out in exactly TWO pieces: the one above and the one below. If any
       came out in one piece, it would still go through the stone, and the count would not
       add up. */
    int esperado = limpio * WF_COLS_TEST * 2;
    snprintf(b, sizeof b, "%d pieces, expected %d (%d curtains x %d strips x 2)",
             conroca, esperado, limpio, WF_COLS_TEST);
    check("each strip comes out in two: above and below, nothing in between",
          conroca == esperado, b);

    /* And it also splashes where it hits, not on the ground. */
    const float *feet = g_feet;
    int nf = g_nfeet;
    int golpe = 0; float mejor = -1e9f;
    for (int i = 0; i < nf; i++) {
        float fx = feet[i*5], fy = feet[i*5+1], fz = feet[i*5+2];
        if (fx < -3.5f || fx > 3.5f || fz < -4.5f || fz > 4.5f) continue;
        if (fabsf(fy - ROCK_Y1) < 0.5f) { golpe++; if (fy > mejor) mejor = fy; }
    }
    snprintf(b, sizeof b, "%d impact points on the rock face (y=%.1f, rock up to %.1f)",
             golpe, mejor, ROCK_Y1);
    check("splashes WHERE it hits, not on the ground", golpe > 0, b);

    printf("3. removing the rock brings back the previous waterfall\n");
    g3d_water_falls_set_obstacles(NULL, 0);
    rebuild();
    int vuelta = g3d_water_falls_count();
    snprintf(b, sizeof b, "%d curtains, before %d", vuelta, limpio);
    check("exactly the same geometry", vuelta == limpio, b);
    snprintf(b, sizeof b, "%d split", g3d_water_falls_split_count());
    check("and without split marks", g3d_water_falls_split_count() == 0, b);

    printf("3b. a rock OFFSET from the stream plane splits it too\n");
    /* This is the real case, and the one that failed: the curtain is stored as a
       zero thickness plane, and a stone that did not cross it exactly never
       touched it. Here the rock is next to the plane, not on it -- which is how
       any rock placed by eye in a falling river ends up. */
    float ladeada[6] = { -0.2f, ROCK_Y0, -4.0f, 4.0f, ROCK_Y1, 4.0f };
    g3d_water_falls_set_obstacles(ladeada, 1);
    rebuild();
    snprintf(b, sizeof b, "%d curtains, %d split",
             g3d_water_falls_count(), g3d_water_falls_split_count());
    check("splits it even if it does not cross the exact plane",
          g3d_water_falls_split_count() > 0, b);

    printf("4. a rock outside the drop touches nothing\n");
    float lejos[6] = { 40.0f, 0.0f, 40.0f, 46.0f, 6.0f, 46.0f };
    g3d_water_falls_set_obstacles(lejos, 1);
    rebuild();
    snprintf(b, sizeof b, "%d curtains, %d split",
             g3d_water_falls_count(), g3d_water_falls_split_count());
    check("the waterfall stays whole",
          g3d_water_falls_count() == limpio && g3d_water_falls_split_count() == 0, b);

    printf("\n%s (%d failure%s)\n", fails ? "FAILURES" : "ALL OK", fails, fails == 1 ? "" : "s");
    g3d_water_falls_shutdown();
    g3d_waterfield_shutdown();
    SDL_GL_DeleteContext(ctx); SDL_DestroyWindow(w); SDL_Quit();
    return fails ? 1 : 0;
}
