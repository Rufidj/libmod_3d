/* River demo: a valley with an S-bend, a stretch of rapids strewn with boulders (some standing out of the water,
   some just under it) and a 1.2 m drop into a pool, all on the live water field at 25 cm cells. Shows what the
   momentum solver does that the pipes cannot: the water piles up against the rocks and leaves a wake behind them,
   swings to the outer bank in the bend, and jumps where the drop meets the pool.
   Usage: demo_river [frames=300] [capture.ppm]
     DEMO_CAM=0..2       the shot (0 rapids from downstream, 1 the bend from above, 2 the drop and the pool)
     G3D_WATER_SOLVER=pipes   the old model, to compare
   Vulkan. Needs G3D_SPV_DIR + G3D_GLSL2SPV. Prints the frame time and what the simulation costs. */
#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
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
#include "libmod_3d_water_field.h"
#include "libmod_3d_water_render.h"
int gr_clear_was_deferred = 0;
#define W 1280
#define H 720
#define S 385                 /* 96 m at 25 cm */
#define WS 96.0f

static float terr[S * S];
typedef struct { float x, off, r, h; } Boulder;
static const Boulder boulders[] = {
    { 8.0f, -1.2f, 0.9f, 2.4f }, { 11.0f, 1.5f, 0.7f, 2.0f }, { 13.5f, -0.3f, 0.6f, 1.2f },   /* the last one just awash */
    { 16.0f, 2.0f, 0.8f, 2.3f }, { 17.5f, -1.8f, 0.5f, 1.0f }, { 6.0f, 0.8f, 0.5f, 1.1f },
};
static float centre(float x) { return 9.0f * sinf(x * 0.065f); }
static float bed(float x) {                  /* the river bed along its course */
    float b = 12.0f - 0.02f * (x + 48.0f);
    if (x > 4.0f) b -= 0.07f * (fminf(x, 20.0f) - 4.0f);   /* the rapids: steeper */
    if (x > 22.0f) b -= 1.2f;                              /* the drop */
    if (x > 22.0f && x < 32.0f) b -= 0.8f * sinf((x - 22.0f) / 10.0f * 3.14159f);   /* the pool below it */
    return b;
}
static float height(float x, float z) {
    float off = z - centre(x), a = fabsf(off);
    float b = bed(x), h;
    if (a < 4.0f) h = b - 1.4f * (1.0f - (off / 4.0f) * (off / 4.0f));
    else { float r = 0.35f * powf(a - 4.0f, 1.25f); h = b + (r < 3.5f ? r : 3.5f + 0.06f * (a - 4.0f - 6.4f)); }   /* banks, then a meadow */
    h += 0.05f * sinf(x * 0.9f + z * 0.4f) * cosf(z * 0.7f - x * 0.3f) + 0.03f * sinf(x * 2.3f - z * 1.9f);   /* the bed is not smooth */
    for (size_t k = 0; k < sizeof boulders / sizeof boulders[0]; k++) {   /* rounded boulders sitting on the bed */
        float dx = x - boulders[k].x, dz = off - boulders[k].off;
        float q = (dx * dx + dz * dz) / (boulders[k].r * boulders[k].r);
        if (q < 1.0f) {
            float rock = b - 1.4f + boulders[k].h * powf(1.0f - q, 0.35f);
            if (rock > h) h = rock;
        }
    }
    return h;
}

static double now_ms(void) { return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency(); }

int main(int argc, char **argv) {
    int frames = argc > 1 ? atoi(argv[1]) : 300;
    const char *out = argc > 2 ? argv[2] : NULL;
    int shot = getenv("DEMO_CAM") ? atoi(getenv("DEMO_CAM")) : 0;
    SDL_Init(SDL_INIT_VIDEO);
    SDL_Window *win = SDL_CreateWindow("demo_river", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, W, H, SDL_WINDOW_VULKAN);
#ifdef G3D_HAVE_VULKAN
    if (rhi_vk_init(win)) return 2;
    rhi_select_backend(RHI_BACKEND_VULKAN); rhi_vk_set_vsync(0);
#else
    return 2;
#endif
    if (!g3d_renderer_init(W, H)) { fprintf(stderr, "renderer_init failed\n"); return 3; }
    G3DCamera *cam = g3d_camera_impl_create(0);
    cam->fov = 60; cam->near_plane = 0.1f; cam->far_plane = 600; cam->aspect_ratio = (float)W / H;
    g3d_renderer_set_target(0); g3d_renderer_set_viewport_physical(0, 0, W, H);
    g3d_renderer_set_camera(cam);
    int sc = g3d_scene_impl_create("river"); g3d_scene_impl_set_active(sc);
    g3d_sky_set_gradient(0.35f, 0.55f, 0.95f, 0.75f, 0.85f, 1.0f);
    int sun = g3d_light_impl_create(G3D_LIGHT_TYPE_DIRECTIONAL, 1.0f, 0.95f, 0.85f);
    g3d_light_impl_set_direction(sun, 0.4f, -1.0f, 0.3f); g3d_light_impl_set_intensity(sun, 3.0f);
    g3d_scene_impl_add_light(sc, sun);
    g3d_renderer_set_ambient_light(vec3_make(0.45f, 0.55f, 0.75f), 0.4f);
    g3d_renderer_set_shadows(1);

    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++)
            terr[j * S + i] = height(((float)i / (S - 1) - 0.5f) * WS, ((float)j / (S - 1) - 0.5f) * WS);
    G3DMesh *tm = g3d_primitive_terrain_from_heights(S, WS, terr, 24.0f);
    g3d_mesh_upload_gpu(tm);
    int mat = g3d_material_impl_create(); g3d_material_impl_set_color(mat, 0.20f, 0.19f, 0.15f, 1);
    G3DMaterial *m = g3d_material_impl_get(mat); if (m) { m->roughness = 0.95f; m->metallic = 0.0f; }
    int e = g3d_entity_impl_spawn(sc, 0, 0, 0, 0);
    G3DEntity *en = g3d_entity_impl_get(e); en->mesh = tm; en->model_id = 0;
    g3d_entity_impl_set_material(e, mat);

    if (getenv("DEMO_NOCAUST")) g3d_water_render_set_caustics(0.0f);
    g3d_waterfield_init(terr, S, WS);
    g3d_waterfield_set_evaporation(0.003f);   /* splashes on the banks dry up; the river itself barely notices */
    const float cw = WS / (S - 1), Q = 7.0f;             /* m3/s */
    g3d_waterfield_add_spring(-46.0f, centre(-46.0f), Q / (cw * cw));
    double t0 = now_ms();
    g3d_waterfield_settle(150.0f);                        /* let it fill the course and reach the edge */
    printf("solver %s: 150 s of river settled in %.0f ms\n",
           g3d_waterfield_get_solver() == G3D_WATER_SOLVER_SWE ? "SWE" : "pipes", now_ms() - t0);

    double cpu = 0, sim = 0; int counted = 0;
    for (int f = 0; f < frames; f++) {
        Vec3 eye, at;
        float ex, ez, ax, az, ey, ay;
        if (shot == 3)      { ex = -55.0f; ez = -60.0f; ey = 70.0f; ax = 0.0f; az = 0.0f; ay = 6.0f; }        /* the whole course */
        else if (shot == 1) { ex = -30.0f; ez = centre(-20.0f) - 22.0f; ey = 0.0f; ax = -18.0f; az = centre(-18.0f); ay = 0.0f; }
        else if (shot == 2) { ex = 33.0f; ez = centre(33.0f) - 6.0f; ey = 0.0f; ax = 22.0f; az = centre(22.0f); ay = 0.0f; }
        else                { ex = 22.0f; ez = centre(22.0f) + 5.0f; ey = 0.0f; ax = 11.0f; az = centre(11.0f); ay = 0.0f; }
        if (shot != 3) {    /* heights from the ground itself */
            ey = height(ex, ez) + (shot == 1 ? 16.0f : 3.5f);
            ay = bed(ax) - 0.6f;
        }
        eye = vec3_make(ex, ey, ez); at = vec3_make(ax, ay, az);
        cam->position = eye;
        g3d_camera_look_at_impl(cam, at, vec3_make(0, 1, 0)); g3d_camera_update(cam);
        if (out && f == frames - 1) setenv("G3D_VK_SHOT", out, 1);
        rhi_vk_begin_frame();
        double a = now_ms();
        g3d_renderer_render(); g3d_renderer_end_frame();
        double b = now_ms();
        rhi_vk_present();
        double c = now_ms();
        if (f >= frames / 2 && f < frames - 1) { cpu += b - a; sim += c - a; counted++; }
        SDL_Event ev; while (SDL_PollEvent(&ev)) {}
    }
    printf("render CPU %.2f ms, frame %.2f ms\n", counted ? cpu / counted : 0.0, counted ? sim / counted : 0.0);
    return 0;
}
