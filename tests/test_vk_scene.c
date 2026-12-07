/* Renderer completo de libmod_3d sobre el backend elegido (gl | vk): inicializa, dibuja unos fotogramas y vuelca el ultimo.
   Uso: tests/run_vk_scene.sh */
#define GL_GLEXT_PROTOTYPES
#include <SDL.h>
#include <GL/gl.h>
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
#include "libmod_3d_sky.h"
#include "libmod_3d_smaa.h"
#include "libmod_3d_mesh.h"
int gr_clear_was_deferred = 0;   /* variable de libbggfx (2D) que el renderer consulta */
#define W 960
#define H 540

int main(int argc, char **argv) {
    int vk = argc > 1 && !strcmp(argv[1], "vk"); const char *out = argc > 2 ? argv[2] : "out.ppm";
    SDL_Init(SDL_INIT_VIDEO);
    SDL_Window *win = SDL_CreateWindow("s", 0, 0, W, H, vk ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL);
    if (vk) {
#ifdef G3D_HAVE_VULKAN
        if (rhi_vk_init(win)) return 2; rhi_select_backend(RHI_BACKEND_VULKAN); setenv("G3D_VK_SHOT", out, 1);
#endif
    } else {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY); SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_CreateContext(win);
    }
    if (!g3d_renderer_init(W, H)) { fprintf(stderr, "renderer_init fallo\n"); return 3; }
    G3DCamera *cam = g3d_camera_impl_create(0);
    cam->position = vec3_make(0, 3, 8); cam->fov = 60; cam->near_plane = 0.1f; cam->far_plane = 200; cam->aspect_ratio = (float)W / H;
    g3d_camera_look_at_impl(cam, vec3_make(0, 0.5f, 0), vec3_make(0, 1, 0)); g3d_camera_update(cam);
    g3d_renderer_set_target(0); g3d_renderer_set_viewport_physical(0, 0, W, H);
    g3d_renderer_set_camera(cam);
    g3d_renderer_set_directional_light(vec3_make(-0.5f, -1, -0.3f), vec3_make(1, 0.95f, 0.85f), 2.0f);
    g3d_renderer_set_ambient_light(vec3_make(0.4f, 0.5f, 0.7f), 0.5f);
    int sc = g3d_scene_impl_create("t"); g3d_scene_impl_set_active(sc);
    g3d_sky_set_gradient(0.2f, 0.4f, 0.9f, 0.8f, 0.85f, 0.95f);
    struct { G3DMesh *(*mk)(void); float x, y, z, sx, sy, sz, r, g, b; } objs[] = {
        { g3d_primitive_create_cube, 0, 1, 0, 1, 1, 1, 0.9f, 0.3f, 0.2f },
        { g3d_primitive_create_plane, 0, 0, 0, 20, 1, 20, 0.4f, 0.7f, 0.4f },
        { g3d_primitive_create_cube, 2.5f, 0.5f, -1, 0.5f, 0.5f, 0.5f, 0.2f, 0.4f, 0.9f } };
    for (int i = 0; i < 3; i++) {
        int mat = g3d_material_impl_create(); g3d_material_impl_set_color(mat, objs[i].r, objs[i].g, objs[i].b, 1);
        int e = g3d_entity_impl_spawn(sc, 0, objs[i].x, objs[i].y, objs[i].z);
        G3DEntity *en = g3d_entity_impl_get(e); G3DMesh *mm = objs[i].mk(); g3d_mesh_upload_gpu(mm); en->mesh = mm; en->model_id = 0;
        g3d_entity_impl_set_scale(e, objs[i].sx, objs[i].sy, objs[i].sz); g3d_entity_impl_set_material(e, mat);
    }
    g3d_renderer_set_shadows(1); if (getenv("NOHDR")) g3d_renderer_set_hdr(0);
    if (getenv("NOSSAO")) g3d_renderer_set_ssao(0, 1, 1); if (getenv("NOBLOOM")) g3d_renderer_set_bloom(0, 0, 1); if (getenv("NOSMAA")) g3d_smaa_set_enabled(0); if (getenv("NOSHADOW")) g3d_renderer_set_shadows(0);
    for (int f = 0; f < 3; f++) {
        if (vk) rhi_vk_begin_frame();
        g3d_renderer_render(); g3d_renderer_end_frame();
        if (vk) rhi_vk_present();
        else if (f == 2) { glBindFramebuffer(GL_FRAMEBUFFER, 0); unsigned char *px = malloc(W * H * 4); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
            FILE *fp = fopen(out, "wb"); fprintf(fp, "P6\n%d %d\n255\n", W, H); for (int y = H - 1; y >= 0; y--) for (int x = 0; x < W; x++) fwrite(px + (y * W + x) * 4, 1, 3, fp); fclose(fp); free(px); }
        if (!vk) SDL_GL_SwapWindow(win);
    }
    fprintf(stderr, "calls=%u tris=%u\n", g3d_renderer_get_draw_calls(), g3d_renderer_get_triangle_count());
    fprintf(stderr, "ok %s\n", rhi_backend_name());
    return 0;
}
