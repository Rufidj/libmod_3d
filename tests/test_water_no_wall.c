/* Water does not hang over dry rock.
 *
 * A dry cell reports the water level next to it, so the sheet
 * reaches the shore flat instead of sinking into the bank. Where that
 * breaks is in a canyon: the dry wall has water on both sides at very
 * different heights -- the lake below, the plateau stream above -- and bilinear
 * filtering between the two raises huge sheets planted in the air over the
 * wall. In the view they show up as flat, semi-transparent sheets covering
 * half the frame.
 *
 * The rule that removes them is to read the CELL instead of its interpolation: where the
 * simulation says there is no water, nothing is drawn. Here the canyon is built and
 * the water left over the half of the frame where there is only canyon is counted,
 * above the horizon, which is where there can be none.
 */
#include <SDL2/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <math.h>

#include "libmod_3d_water_field.h"
#include "libmod_3d_water_render.h"
#include "libmod_3d_camera.h"

#define S  161
#define WS 400.0f
#define VW 1280
#define VH 720

static int fails = 0;
static float terr[S * S];
static unsigned char px[VW * VH * 4];

static void check(const char *what, int ok, const char *detail) {
    printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", what,
           detail && *detail ? " -- " : "", detail ? detail : "");
    if (!ok) fails++;
}

static int screen_row(G3DCamera *cam, float x, float y, float z) {
    Mat4 vp = mat4_multiply(g3d_camera_get_projection(cam), g3d_camera_get_view(cam));
    float w  = vp.m[3] * x + vp.m[7] * y + vp.m[11] * z + vp.m[15];
    float cy = vp.m[1] * x + vp.m[5] * y + vp.m[9]  * z + vp.m[13];
    if (fabsf(w) < 1e-6f) return -1;
    return (int)((cy / w * 0.5f + 0.5f) * VH);
}

int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { printf("no SDL: %s\n", SDL_GetError()); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window *win = SDL_CreateWindow("wall", 0, 0, VW, VH,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { printf("no window: %s\n", SDL_GetError()); SDL_Quit(); return 77; }
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) { printf("no context: %s\n", SDL_GetError()); SDL_Quit(); return 77; }

    GLuint fbo = 0, colour = 0, depth = 0;
    glGenTextures(1, &colour);
    glBindTexture(GL_TEXTURE_2D, colour);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, VW, VH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, VW, VH);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        printf("incomplete target\n"); return 1;
    }
    glViewport(0, 0, VW, VH);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);

    /* Canyon with almost vertical walls and a plateau above, at editor scale:
       400 units, cell of 2.5. The sea fills the canyon, the spring wets the
       plateau, and between the two lies the dry wall. */
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            float x = (-WS * 0.5f) + (float)i * (WS / (S - 1));
            float z = (-WS * 0.5f) + (float)j * (WS / (S - 1));
            float h = 30.0f - 0.02f * z;
            if (fabsf(x) < 28.0f)      h = 0.0f;
            else if (fabsf(x) < 33.0f) h = 30.0f * ((fabsf(x) - 28.0f) / 5.0f);
            terr[j * S + i] = h;
        }
    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_set_evaporation(0.01f);
    g3d_waterfield_set_sea_level(8.0f);
    g3d_waterfield_add_spring(60.0f, 60.0f, 20.0f);
    g3d_waterfield_settle(90.0f);

    char buf[200];
    float lago = g3d_waterfield_level_at(0.0f, 60.0f);
    float meseta = g3d_waterfield_level_at(45.0f, 60.0f);
    snprintf(buf, sizeof buf, "lake=%.1f  plateau=%.1f", lago, meseta);
    check("there are two waters at very different heights", meseta - lago > 12.0f, buf);

    G3DCamera *cam = g3d_camera_impl_create(0);
    if (!cam) { printf("no camera\n"); return 1; }
    cam->fov = 60.0f; cam->near_plane = 0.1f; cam->far_plane = 2000.0f;
    cam->aspect_ratio = (float)VW / (float)VH;
    cam->position = vec3_make(0.0f, 14.0f, 90.0f);
    g3d_camera_look_at_impl(cam, vec3_make(24.0f, 18.0f, 45.0f), vec3_make(0, 1, 0));
    g3d_camera_update(cam);

    for (int f = 0; f < 4; f++) {
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        g3d_water_render(cam, 0);
    }
    glReadPixels(0, 0, VW, VH, GL_RGBA, GL_UNSIGNED_BYTE, px);

    /* Above the HORIZON (the camera height seen from afar) there can only be
       the distant sheet of the plateau, which falls in the right half of the
       frame. The left half is canyon: up there there is no water at all, and
       whatever appears is a sheet hanging over the wall. */
    int horiz = screen_row(cam, 0.0f, cam->position.y, -900.0f);
    snprintf(buf, sizeof buf, "row %d of %d", horiz, VH);
    check("the horizon falls inside the frame", horiz > 40 && horiz < VH - 40, buf);

    long colgada = 0, zona = 0;
    for (int y = horiz + 12; y < VH; y++)
        for (int x = 0; x < VW / 2; x++) {
            const unsigned char *p = &px[(y * VW + x) * 4];
            zona++;
            if (p[0] + p[1] + p[2] > 12) colgada++;
        }
    double frac = zona ? (double)colgada / (double)zona : 0.0;
    snprintf(buf, sizeof buf, "%.1f%% of the area (%ld px)", frac * 100.0, colgada);
    check("no sheets hanging over the canyon", frac < 0.05, buf);

    /* And nothing extra is discarded: the lake still fills the low part. */
    long lago_px = 0;
    for (int y = 0; y < horiz - 12 && y < VH; y++)
        for (int x = 0; x < VW; x++) {
            const unsigned char *p = &px[(y * VW + x) * 4];
            if (p[0] + p[1] + p[2] > 12) lago_px++;
        }
    snprintf(buf, sizeof buf, "%ld px", lago_px);
    check("the water that does exist is still visible", lago_px > 100000, buf);

    g3d_water_render_shutdown();
    g3d_waterfield_shutdown();
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf(fails ? "\n%d FAILURES\n" : "\nALL CORRECT (%d failures)\n", fails);
    return fails ? 1 : 0;
}
