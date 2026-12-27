/* A waterfall must foam WHERE IT FALLS.
   The mist at the foot is not placed by hand: it comes from the same place where the waterfall
   module hangs the curtain, so it cannot drift away from it when the river
   moves. That is exactly what is checked here -- that the foot is at the bottom of the drop and
   not at the top, and that there are droplets only if there really is a waterfall. */
#include <SDL2/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <math.h>
#include "libmod_3d_water_field.h"
#include "libmod_3d_water_falls.h"
#include "libmod_3d_water_splash.h"

#define S  129
#define WS 128.0f

static float terr[S*S];
static int fails = 0;

/* Drops are counted by intercepting the particle system: the test links with -Wl,--wrap=g3d_particles_burst, so the
   engine's calls land here instead of in libmod_3d_particles.c. */
int   g_bursts = 0, g_droplets = 0;
float g_low = 1e9f, g_high = -1e9f;
void __wrap_g3d_particles_burst(float x, float y, float z, int count, float speed,
                         float size, float life, float r, float g, float b) {
    (void)x; (void)z; (void)speed; (void)size; (void)life; (void)r; (void)g; (void)b;
    g_bursts++; g_droplets += count;
    if (y < g_low)  g_low  = y;
    if (y > g_high) g_high = y;
}

static void check(const char *w, int ok, const char *d) {
    printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", w, d && *d ? " -- " : "", d ? d : "");
    if (!ok) fails++;
}

int main(void) {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_Window *w = SDL_CreateWindow("f", 0, 0, 64, 64,
                                     SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext ctx = SDL_GL_CreateContext(w);

    /* Sloped plateau with a V channel that carries the water to the edge,
       where it drops straight down: a clean cliff. Without a channel the spring
       spreads over the plateau and never reaches the drop. */
    const float TOP = 20.0f, BOT = 4.0f;
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            float dz = fabsf((float)j - (float)(S/2));
            float groove = (dz < 6.0f) ? (2.5f * (1.0f - dz / 6.0f)) : 0.0f;
            float h = (i < S/2)
                    ? TOP + 4.0f * (1.0f - (float)i / (float)(S/2)) - groove
                    : BOT;
            terr[j*S + i] = h;
        }

    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_set_evaporation(0.0f);
    g3d_waterfield_add_spring(-50.0f, 0.0f, 12.0f);
    g3d_waterfield_settle(40.0f);

    char buf[200];
    float feet[64 * 5];
    int n = g3d_water_falls_feet(feet, 64);
    snprintf(buf, sizeof buf, "%d feet, %d curtains", n, g3d_water_falls_count());
    check("the drop produces a waterfall", n > 0, buf);

    if (n > 0) {
        float lowest = 1e9f, highest = -1e9f;
        for (int i = 0; i < n; i++) {
            if (feet[i*5+1] < lowest)  lowest  = feet[i*5+1];
            if (feet[i*5+1] > highest) highest = feet[i*5+1];
        }
        snprintf(buf, sizeof buf, "highest foot=%.2f, edge=%.2f", highest, TOP);
        check("the foot is at the BOTTOM, not at the edge", highest < TOP - 2.0f, buf);

        g_bursts = 0; g_droplets = 0; g_low = 1e9f; g_high = -1e9f;
        for (int f = 0; f < 60; f++) g3d_water_splash_tick(1.0f / 60.0f);
        snprintf(buf, sizeof buf, "%d droplets in 1 s (%d bursts)", g_droplets, g_bursts);
        check("there is mist at the foot", g_droplets > 0, buf);

        snprintf(buf, sizeof buf, "droplets between y=%.2f and y=%.2f", g_low, g_high);
        check("and it comes from the bottom of the drop", g_high < TOP - 2.0f, buf);
    }

    /* Without water there is no waterfall, and therefore no mist either. */
    printf("and without a river, neither waterfall nor mist\n");
    g3d_waterfield_shutdown();
    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_settle(2.0f);
    int dry = g3d_water_falls_feet(feet, 64);
    g_droplets = 0;
    for (int f = 0; f < 30; f++) g3d_water_splash_tick(1.0f / 60.0f);
    snprintf(buf, sizeof buf, "%d feet, %d droplets", dry, g_droplets);
    check("dry cliff, nothing", dry == 0 && g_droplets == 0, buf);

    printf("\n%s (%d failure%s)\n", fails ? "FAILURES" : "ALL OK", fails, fails == 1 ? "" : "s");
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(w);
    return fails ? 1 : 0;
}
