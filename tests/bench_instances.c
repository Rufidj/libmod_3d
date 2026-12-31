/* Instance bench: N trees (trunk + canopy, two groups sharing their culling) on a flat world, camera flying low over
   them. Measures the CPU time of g3d_renderer_render and the wall time per frame (no vsync), on GL or Vulkan.
   Usage: bench_instances gl|vk [trees=100000] [frames=300] [capture.ppm]
   BENCH_MODEL=file.glb uses a real tree (every piece a group with its texture and alpha cut, all sharing the culling of the
   first, as games do); without it, a two-piece synthetic tree.
   BENCH_ENTITIES=N adds N scene entities (a box root with three box children each, like small vehicles): the CPU load
   of the entity passes (world matrices, culling, shadows), to measure the job system (G3D_JOBS=0 serial).
   BENCH_NOWIND=1 stops the wind (identical frames to compare captures).
   BENCH_WALL=1 puts a big wall in front of the camera (what occlusion culling should skip).
   BENCH_IMP=f turns impostors on (G3D_SET_IMPOSTOR_SCREEN, e.g. 0.04).
   G3D_INST_GPU=0 forces the CPU culling path (to compare). Vulkan needs G3D_SPV_DIR + G3D_GLSL2SPV. */
#define GL_GLEXT_PROTOTYPES
#include <SDL.h>
#include <GL/gl.h>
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
#include "libmod_3d_sky.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_instance.h"
#include "libmod_3d_gltf.h"
int gr_clear_was_deferred = 0;   /* libbggfx (2D) variable the renderer checks */
#define W 1280
#define H 720

/* sphere squashed/stretched and moved: (sx, sy, sz) scale, then y offset */
static G3DMesh *shape(int seg, float sx, float sy, float sz, float oy) {
    G3DMesh *m = g3d_primitive_create_sphere(seg);
    for (int a = 0; a < 3; a++) { m->aabb_min[a] = 1e30f; m->aabb_max[a] = -1e30f; }
    for (uint32_t i = 0; i < m->vertex_count; i++) {
        float *p = m->vertices[i].position;
        p[0] *= sx; p[1] = p[1] * sy + oy; p[2] *= sz;
        for (int a = 0; a < 3; a++) { if (p[a] < m->aabb_min[a]) m->aabb_min[a] = p[a]; if (p[a] > m->aabb_max[a]) m->aabb_max[a] = p[a]; }
    }
    g3d_mesh_upload_gpu(m);
    return m;
}
static double now_ms(void) { return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency(); }

int main(int argc, char **argv) {
    int vk = argc > 1 && !strcmp(argv[1], "vk");
    int trees = argc > 2 ? atoi(argv[2]) : 100000, frames = argc > 3 ? atoi(argv[3]) : 300;
    const char *out = argc > 4 ? argv[4] : NULL;
    SDL_Init(SDL_INIT_VIDEO);
    SDL_Window *win = SDL_CreateWindow("bench_instances", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, W, H, vk ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL);
    if (vk) {
#ifdef G3D_HAVE_VULKAN
        if (rhi_vk_init(win)) return 2; rhi_select_backend(RHI_BACKEND_VULKAN); rhi_vk_set_vsync(0);
#else
        return 2;
#endif
    } else {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY); SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_CreateContext(win); SDL_GL_SetSwapInterval(0);
    }
    if (!g3d_renderer_init(W, H)) { fprintf(stderr, "renderer_init failed\n"); return 3; }
    G3DCamera *cam = g3d_camera_impl_create(0);
    cam->fov = 60; cam->near_plane = 0.1f; cam->far_plane = 1500; cam->aspect_ratio = (float)W / H;
    g3d_renderer_set_target(0); g3d_renderer_set_viewport_physical(0, 0, W, H);
    g3d_renderer_set_camera(cam);
    g3d_renderer_set_directional_light(vec3_make(-0.5f, -1, -0.3f), vec3_make(1, 0.95f, 0.85f), 2.0f);
    g3d_renderer_set_ambient_light(vec3_make(0.4f, 0.5f, 0.7f), 0.5f);
    int sc = g3d_scene_impl_create("t"); g3d_scene_impl_set_active(sc);
    g3d_sky_set_gradient(0.2f, 0.4f, 0.9f, 0.8f, 0.85f, 0.95f);
    {   /* ground */
        int mat = g3d_material_impl_create(); g3d_material_impl_set_color(mat, 0.35f, 0.5f, 0.3f, 1);
        int e = g3d_entity_impl_spawn(sc, 0, 0, 0, 0);
        G3DEntity *en = g3d_entity_impl_get(e); G3DMesh *mm = g3d_primitive_create_plane(); g3d_mesh_upload_gpu(mm); en->mesh = mm; en->model_id = 0;
        g3d_entity_impl_set_scale(e, 2400, 1, 2400); g3d_entity_impl_set_material(e, mat);
    }
    /* tree: thin tall trunk + round canopy, both with enough vertices for the automatic LOD */
    int grp[256], ng = 0; float base = 1.0f;
    const char *mp = getenv("BENCH_MODEL");
    G3DModel *model = mp ? g3d_gltf_load_shared(mp) : NULL;
    if (mp && !model) { fprintf(stderr, "cannot load %s\n", mp); return 4; }
    if (model) {   /* real tree: about 9 m tall */
        float y0 = 1e30f, y1 = -1e30f;
        for (uint32_t k = 0; k < model->mesh_count; k++) { if (model->meshes[k].aabb_min[1] < y0) y0 = model->meshes[k].aabb_min[1]; if (model->meshes[k].aabb_max[1] > y1) y1 = model->meshes[k].aabb_max[1]; }
        base = 9.0f / (y1 - y0 > 1e-4f ? y1 - y0 : 1.0f);
        uint32_t ntri = 0;
        for (uint32_t k = 0; k < model->mesh_count && ng < 256; k++) {
            grp[ng] = g3d_instances_create(&model->meshes[k], model->mesh_textures ? model->mesh_textures[k] : NULL);
            if (grp[ng] < 0) continue;
            ntri += model->meshes[k].index_count / 3;
            if (ng) g3d_instances_share_cull(grp[ng], grp[0]);
            ng++;
        }
        fprintf(stderr, "%s: %d pieces, %u triangles, scale %.3f\n", mp, ng, ntri, base);
    } else {
        G3DMesh *trunk = shape(10, 0.25f, 1.6f, 0.25f, 1.6f), *crown = shape(24, 1.6f, 1.4f, 1.6f, 4.0f);
        grp[0] = g3d_instances_create(crown, NULL); grp[1] = g3d_instances_create(trunk, NULL); ng = 2;
        g3d_instances_share_cull(grp[1], grp[0]);
    }
    srand(7);
    float area = sqrtf((float)trees) * 7.0f;   /* ~7 m between trees */
    for (int i = 0; i < trees; i++) {
        float x = ((float)rand() / RAND_MAX - 0.5f) * area, z = ((float)rand() / RAND_MAX - 0.5f) * area;
        float yaw = (float)rand() / RAND_MAX * 360.0f, s = base * (0.8f + 0.5f * (float)rand() / RAND_MAX);
        for (int k = 0; k < ng; k++) g3d_instances_add(grp[k], x, 0, z, yaw, s);
    }
    for (int k = 0; k < ng; k++) { g3d_instances_set_distance(grp[k], 900); g3d_instances_set_wind(grp[k], getenv("BENCH_NOWIND") ? 0.0f : 0.3f); }
    g3d_instances_set_lod_distance(60);
    if (getenv("BENCH_IMP")) g3d_instances_set_impostor_screen((float)atof(getenv("BENCH_IMP")));   /* impostors: fraction of the screen height */
    if (getenv("BENCH_ENTITIES")) {   /* N "vehicles": a box root and three box children, scattered over the same area */
        int ne = atoi(getenv("BENCH_ENTITIES")), mat = g3d_material_impl_create();
        g3d_material_impl_set_color(mat, 0.8f, 0.3f, 0.2f, 1);
        G3DMesh *box = g3d_primitive_create_cube(); g3d_mesh_upload_gpu(box);
        for (int i = 0; i < ne; i++) {
            float x = ((float)rand() / RAND_MAX - 0.5f) * area, z = ((float)rand() / RAND_MAX - 0.5f) * area;
            int r = g3d_entity_impl_spawn(sc, 0, x, 0.6f, z);
            G3DEntity *en = g3d_entity_impl_get(r); if (!en) break; en->mesh = box; en->model_id = 0;
            g3d_entity_impl_set_scale(r, 2.0f, 0.8f, 4.0f); g3d_entity_impl_set_rotation(r, 0, (float)rand() / RAND_MAX * 360.0f, 0);
            g3d_entity_impl_set_material(r, mat);
            for (int k = 0; k < 3; k++) {
                int c = g3d_entity_impl_spawn(sc, 0, 0, 0, 0);
                G3DEntity *ce = g3d_entity_impl_get(c); if (!ce) break; ce->mesh = box; ce->model_id = 0;
                g3d_entity_impl_set_parent(c, r);
                g3d_entity_impl_set_position(c, k == 2 ? 0.0f : (k ? 0.3f : -0.3f), 0.8f, k == 2 ? -0.3f : 0.2f);
                g3d_entity_impl_set_scale(c, 0.3f, 0.5f, 0.2f); g3d_entity_impl_set_material(c, mat);
            }
        }
        fprintf(stderr, "%d entities\n", ne * 4);
    }
    int wall_e = -1;   /* BENCH_WALL=1: a big wall in front of the camera, hiding most of the forest (occlusion culling) */
    if (getenv("BENCH_WALL")) {
        int mat = g3d_material_impl_create(); g3d_material_impl_set_color(mat, 0.5f, 0.5f, 0.55f, 1);
        G3DMesh *box = g3d_primitive_create_cube(); g3d_mesh_upload_gpu(box);
        wall_e = g3d_entity_impl_spawn(sc, 0, 0, 0, 0);
        G3DEntity *we = g3d_entity_impl_get(wall_e);
        if (we) { we->mesh = box; we->model_id = 0; g3d_entity_impl_set_material(wall_e, mat);
                  g3d_entity_impl_set_scale(wall_e, 160.0f, 120.0f, 1.0f); g3d_entity_impl_set_rotation(wall_e, 0, atan2f(1.0f, 0.35f) * 57.29578f, 0); }
    }
    g3d_renderer_set_shadows(getenv("NOSHADOW") ? 0 : 1);
    double cpu = 0, wall = 0, t_last = now_ms(); int counted = 0; unsigned int last_dc = 0, last_tc = 0;
    for (int f = 0; f < frames; f++) {
        float t = (float)f / (float)frames;
        cam->position = vec3_make(-0.3f * area + t * 0.6f * area * 0.5f, 30.0f, 0.0f);
        g3d_camera_look_at_impl(cam, vec3_add(cam->position, vec3_make(1.0f, -0.22f, 0.35f)), vec3_make(0, 1, 0)); g3d_camera_update(cam);
        if (wall_e >= 0) g3d_entity_impl_set_position(wall_e, cam->position.x + 60.0f * 0.944f, 10.0f, cam->position.z + 60.0f * 0.33f);
        if (vk && out && f == frames - 1) setenv("G3D_VK_SHOT", out, 1);   /* the backend captures every frame while it is set */
        if (vk) rhi_vk_begin_frame();
        double c0 = now_ms();
        g3d_renderer_render();
        unsigned int dc = g3d_renderer_get_draw_calls(), tc = g3d_renderer_get_triangle_count();
        g3d_renderer_end_frame();
        double c1 = now_ms();
        if (f == frames - 1) { last_dc = dc; last_tc = tc; }
        if (vk) rhi_vk_present();
        else {
            if (out && f == frames - 1) { glBindFramebuffer(GL_FRAMEBUFFER, 0); unsigned char *px = malloc(W * H * 4); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
                FILE *fp = fopen(out, "wb"); fprintf(fp, "P6\n%d %d\n255\n", W, H); for (int y = H - 1; y >= 0; y--) for (int x = 0; x < W; x++) fwrite(px + (y * W + x) * 4, 1, 3, fp); fclose(fp); free(px); }
            SDL_GL_SwapWindow(win);
        }
        double tn = now_ms();
        if (f >= 30) { cpu += c1 - c0; wall += tn - t_last; counted++; }
        if (getenv("BENCH_TRACE") && f % 10 == 0) fprintf(stderr, "f%d cpu %.2f frame %.2f\n", f, c1 - c0, tn - t_last);
        t_last = tn;
        SDL_Event ev; while (SDL_PollEvent(&ev)) {}
    }
    const char *e = getenv("G3D_INST_GPU");
    printf("%s %s trees=%d frames=%d: render CPU %.2f ms, frame %.2f ms (%.0f fps), last frame %u draws %u tris\n",
           rhi_backend_name(), e && *e == '0' ? "cpu-cull" : "gpu-cull", trees, counted, cpu / counted, wall / counted, 1000.0 * counted / wall,
           last_dc, last_tc);
    return 0;
}
