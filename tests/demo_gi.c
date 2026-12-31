/* Global illumination demo/check: a closed room (white floor and ceiling, red wall on the left, green on the right) with
   a hole in the ceiling through which the sun lights a patch of the floor. Without GI the room is lit only by that patch
   and the flat sky ambient; with GI (probes) the light bounces: the walls tint the floor and each other, and the corners
   darken. Vulkan with ray tracing.
   Usage: demo_gi [frames=120] [capture.ppm]   (G3D_GI=1 turns GI on, G3D_GI_DEBUG=1 shows only the probes' light, 2 only the direct light, 3 only the specular)
   Needs G3D_SPV_DIR + G3D_GLSL2SPV. Prints the CPU and GPU frame time. */
#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "libmod_3d_rhi.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_camera.h"
#include "libmod_3d_primitives.h"
#include "libmod_3d_material.h"
#include "libmod_3d_math.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_light.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_gi.h"
int gr_clear_was_deferred = 0;
extern void g3d_rt_set(int on);
extern int g3d_rt_enabled(void);
#define W 1280
#define H 720

static G3DMesh *g_box;
static void slab(int sc, float x, float y, float z, float sx, float sy, float sz, float r, float g, float b) {
    int mat = g3d_material_impl_create(); g3d_material_impl_set_color(mat, r, g, b, 1);
    G3DMaterial *m = g3d_material_impl_get(mat); if (m) { m->roughness = 0.9f; m->metallic = 0.0f; }
    int e = g3d_entity_impl_spawn(sc, 0, x, y, z);
    G3DEntity *en = g3d_entity_impl_get(e); en->mesh = g_box; en->model_id = 0;
    g3d_entity_impl_set_scale(e, sx, sy, sz); g3d_entity_impl_set_material(e, mat);
}
static double now_ms(void) { return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency(); }

int main(int argc, char **argv) {
    int frames = argc > 1 ? atoi(argv[1]) : 120;
    const char *out = argc > 2 ? argv[2] : NULL;
    SDL_Init(SDL_INIT_VIDEO);
    SDL_Window *win = SDL_CreateWindow("demo_gi", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, W, H, SDL_WINDOW_VULKAN);
#ifdef G3D_HAVE_VULKAN
    if (rhi_vk_init(win)) return 2;
    rhi_select_backend(RHI_BACKEND_VULKAN); rhi_vk_set_vsync(0);
#else
    return 2;
#endif
    g3d_rt_set(getenv("DEMO_NORT") ? 0 : 1);
    if (!g3d_renderer_init(W, H)) { fprintf(stderr, "renderer_init failed\n"); return 3; }
    G3DCamera *cam = g3d_camera_impl_create(0);
    cam->fov = 70; cam->near_plane = 0.05f; cam->far_plane = 500; cam->aspect_ratio = (float)W / H;
    g3d_renderer_set_target(0); g3d_renderer_set_viewport_physical(0, 0, W, H);
    g3d_renderer_set_camera(cam);
    int sc = g3d_scene_impl_create("gi"); g3d_scene_impl_set_active(sc);
    g3d_sky_set_gradient(0.35f, 0.55f, 0.95f, 0.75f, 0.85f, 1.0f);
    int sun = g3d_light_impl_create(G3D_LIGHT_TYPE_DIRECTIONAL, 1.0f, 0.95f, 0.85f);
    g3d_light_impl_set_direction(sun, 0.25f, -1.0f, 0.15f); g3d_light_impl_set_intensity(sun, 4.0f);
    g3d_scene_impl_add_light(sc, sun);
    g3d_renderer_set_ambient_light(vec3_make(0.45f, 0.55f, 0.75f), 0.35f);
    g_box = g3d_primitive_create_cube(); g3d_mesh_upload_gpu(g_box);
    /* room 12 x 6 x 12, walls 0.4 thick; ceiling in four pieces leaving a 3 x 3 hole */
    slab(sc, 0, -0.2f, 0, 12.8f, 0.4f, 12.8f, 0.8f, 0.8f, 0.8f);              /* floor */
    slab(sc, -6.2f, 3, 0, 0.4f, 6, 12.8f, 0.85f, 0.12f, 0.1f);               /* left: red */
    slab(sc, 6.2f, 3, 0, 0.4f, 6, 12.8f, 0.12f, 0.75f, 0.15f);               /* right: green */
    slab(sc, 0, 3, -6.2f, 12.8f, 6, 0.4f, 0.8f, 0.8f, 0.8f);                 /* back */
    slab(sc, 0, 3, 6.2f, 12.8f, 6, 0.4f, 0.8f, 0.8f, 0.8f);                  /* front (behind the camera) */
    slab(sc, -3.75f, 6.2f, 0, 5.5f, 0.4f, 12.8f, 0.8f, 0.8f, 0.8f);          /* ceiling, left of the hole */
    slab(sc, 3.75f, 6.2f, 0, 5.5f, 0.4f, 12.8f, 0.8f, 0.8f, 0.8f);           /* right */
    slab(sc, 0, 6.2f, -3.75f, 2.0f, 0.4f, 5.5f, 0.8f, 0.8f, 0.8f);           /* back */
    slab(sc, 0, 6.2f, 3.75f, 2.0f, 0.4f, 5.5f, 0.8f, 0.8f, 0.8f);            /* front */
    slab(sc, 1.5f, 1.0f, -2.0f, 2.0f, 2.0f, 2.0f, 0.8f, 0.8f, 0.8f);         /* a block in the middle */
    g3d_renderer_set_shadows(1);
    g3d_gi_set_grid(1.0f, 24, 10, 24);
    double cpu = 0, wall = 0, t_last = now_ms(); int counted = 0;
    for (int f = 0; f < frames; f++) {
        cam->position = vec3_make(-1.0f, 2.2f, 5.2f);
        g3d_camera_look_at_impl(cam, vec3_make(0.6f, 1.6f, -4.0f), vec3_make(0, 1, 0)); g3d_camera_update(cam);
        if (out && f == frames - 1) setenv("G3D_VK_SHOT", out, 1);
        rhi_vk_begin_frame();
        double c0 = now_ms();
        g3d_renderer_render(); g3d_renderer_end_frame();
        double c1 = now_ms();
        rhi_vk_present();
        double tn = now_ms();
        if (f >= 20 && f < frames - 1) { cpu += c1 - c0; wall += tn - t_last; counted++; }
        t_last = tn;
        SDL_Event ev; while (SDL_PollEvent(&ev)) {}
    }
    printf("GI %s (rt %d): render CPU %.2f ms, frame %.2f ms\n", g3d_gi_active() ? "on" : "off", g3d_rt_enabled(), counted ? cpu / counted : 0.0, counted ? wall / counted : 0.0);
    return 0;
}
