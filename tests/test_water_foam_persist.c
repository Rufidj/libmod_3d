/* Foam must REMEMBER.
   Foam that is only a function of the wave phase appears and disappears with
   it, and that is half the reason shader water looks like a shader. Real
   foam stays: the wave breaks, leaves the white patch floating, the current
   stretches it and it takes seconds to dissolve.

   This measures exactly that, not that "foam is visible": it is generated for a while,
   generation is cut off abruptly, and it is checked that what remains decreases GRADUALLY.
   With the old (instantaneous) foam this test would give 0 on the first frame
   after the cut. */
#include <SDL2/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "libmod_3d_water_field.h"
#include "libmod_3d_water_render.h"
#include "libmod_3d_camera.h"

#define S  161
#define WS 400.0f
#define VW 320
#define VH 200

static float terr[S*S];
static float foam[S*S];
static int fails = 0;

static void check(const char *w, int ok, const char *d) {
    printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", w, d && *d ? " -- " : "", d ? d : "");
    if (!ok) fails++;
}

/* Only cells with a deep bottom count: on the shoal there is a constant foam
   floor (the water is always churned there) that proves nothing about
   memory. */
static float foam_mass_deep(void) {
    const float *dep = g3d_waterfield_depth_array();
    double sum = 0.0;
    for (int i = 0; i < S*S; i++)
        if (dep[i] > 1.2f) sum += foam[i];
    return (float)sum;
}

static float foam_peak_deep(void) {
    const float *dep = g3d_waterfield_depth_array();
    float m = 0.0f;
    for (int i = 0; i < S*S; i++)
        if (dep[i] > 1.2f && foam[i] > m) m = foam[i];
    return m;
}

int main(void) {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window *w = SDL_CreateWindow("f", 0, 0, VW, VH,
                                     SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext ctx = SDL_GL_CreateContext(w);
    GLuint fbo, col, dep;
    glGenTextures(1, &col); glBindTexture(GL_TEXTURE_2D, col);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, VW, VH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenRenderbuffers(1, &dep); glBindRenderbuffer(GL_RENDERBUFFER, dep);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, VW, VH);
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, col, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, dep);

    /* Beach: gentle ramp from deep to dry, which is where waves break. */
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++)
            terr[j*S + i] = -9.0f + 14.0f * ((float)j / (float)(S - 1));

    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_set_sea_level(0.0f);
    g3d_waterfield_settle(4.0f);

    G3DCamera *cam = g3d_camera_impl_create(0);
    cam->position = vec3_make(0, 40, 150);
    cam->fov = 60; cam->near_plane = 0.1f; cam->far_plane = 900;
    cam->aspect_ratio = (float)VW / VH;
    g3d_camera_look_at_impl(cam, vec3_make(0, 0, 0), vec3_make(0, 1, 0));
    g3d_camera_update(cam);
    glViewport(0, 0, VW, VH);

    g3d_water_render_set_surf(1.0f, 0.11f, 0.16f, 1.8f);
    g3d_water_render_set_surf_wave(1.2f, 0.0f);

    int side = 0;
    if (!g3d_water_render_foam_readback(foam, &side)) {
        /* first frame: one draw is needed for the field to exist */
    }

    /* --- 1. it is generated ---------------------------------------------- */
    printf("1. the breaker generates foam\n");
    /* REAL time: the pass uses the clock, so it must be left running. */
    for (int f = 0; f < 60; f++) {
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        g3d_water_render(cam, 0);
        SDL_Delay(16);
    }
    if (!g3d_water_render_foam_readback(foam, &side)) {
        printf("  [SKIP] no compute: persistent foam does not apply on this machine\n");
        return 0;
    }
    float peak = foam_peak_deep();
    float m0   = foam_mass_deep();
    char buf[160];
    snprintf(buf, sizeof buf, "peak=%.2f mass=%.0f", peak, m0);
    check("foam appears in deep water", peak > 0.3f && m0 > 20.0f, buf);

    /* --- 2. recuerda ---------------------------------------------------- */
    /* Generation is cut off abruptly. Whatever stays in the field from
       here on is pure memory. */
    printf("2. cutting generation does NOT make it vanish at once\n");
    g3d_water_render_set_surf(0.0f, 0.11f, 0.16f, 1.8f);

    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    g3d_water_render(cam, 0);
    SDL_Delay(16);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    g3d_water_render(cam, 0);
    g3d_water_render_foam_readback(foam, &side);
    float m1 = foam_mass_deep();
    snprintf(buf, sizeof buf, "%.0f -> %.0f one frame later (%.0f%%)",
             m0, m1, 100.0 * m1 / (m0 > 0 ? m0 : 1));
    check("survives the next frame", m1 > m0 * 0.85f, buf);

    /* --- 3. and it dissolves gradually ------------------------------------ */
    printf("3. and it dissolves in seconds, not frames\n");
    /* About one second of wall clock, not 60 frames: the decay follows the
       clock, and on a software rasterizer 60 frames take several seconds. */
    for (Uint32 t0 = SDL_GetTicks(); SDL_GetTicks() - t0 < 1000; ) {
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        g3d_water_render(cam, 0);
        SDL_Delay(16);
    }
    g3d_water_render_foam_readback(foam, &side);
    float m2 = foam_mass_deep();
    float frac = m2 / (m0 > 0 ? m0 : 1);
    snprintf(buf, sizeof buf, "%.0f%% remains after ~1 s", 100.0 * frac);
    /* With a decay of 0.22/s, one second leaves ~0.80. Neither frozen nor erased. */
    check("decreases gradually", frac > 0.55f && frac < 0.97f, buf);

    for (int f = 0; f < 180; f++) {
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        g3d_water_render(cam, 0);
        SDL_Delay(16);
    }
    g3d_water_render_foam_readback(foam, &side);
    float m3 = foam_mass_deep();
    snprintf(buf, sizeof buf, "%.0f%% remains after ~4 s", 100.0 * m3 / (m0 > 0 ? m0 : 1));
    check("it ends up dissolving", m3 < m2 * 0.85f, buf);

    printf("\n%s (%d failure%s)\n", fails ? "FAILURES" : "ALL OK", fails, fails == 1 ? "" : "s");
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(w);
    return fails ? 1 : 0;
}
