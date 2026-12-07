/* Prueba del backend Vulkan del RHI frente al GL: misma escena por la API rhi, dos backends, se comparan las imagenes.
   Uso (ver tests/run_rhi_vk.sh):  test_rhi_vk gl out_gl.ppm   |   G3D_SPV_DIR=... test_rhi_vk vk out_vk.ppm
   Para preparar el SPIR-V: G3D_DUMP_SHADERS=dir test_rhi_vk gl x.ppm; tools/rhi_vk/glsl2spv.py dir spv */
#define GL_GLEXT_PROTOTYPES
#include <SDL.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "libmod_3d_rhi.h"

#define W 640
#define H 360

static const char *VS_COL = "#version 330 core\nlayout(location=0) in vec2 aPos; layout(location=1) in vec2 aUV;\n"
    "uniform float uScale; uniform vec4 uOff; out vec2 vUV;\nvoid main(){ vUV = aUV; gl_Position = vec4(aPos*uScale + uOff.xy, 0.5, 1.0); }\n";
static const char *FS_COL = "#version 330 core\nin vec2 vUV; out vec4 F; uniform vec4 uTint;\nvoid main(){ F = vec4(vUV, 1.0 - vUV.x, 1.0) * uTint; }\n";
static const char *VS_TEX = "#version 330 core\nlayout(location=0) in vec2 aPos; layout(location=1) in vec2 aUV;\n"
    "uniform vec4 uOff; uniform float uScale; out vec2 vUV;\nvoid main(){ vUV = aUV; gl_Position = vec4(aPos*uScale + uOff.xy, 0.0, 1.0); }\n";
static const char *FS_TEX = "#version 330 core\nin vec2 vUV; out vec4 F; uniform sampler2D uTex; uniform vec4 uTint; uniform mat4 uM;\n"
    "void main(){ F = texture(uTex, vUV) * uTint; }\n";

static void shot(const char *path, int vk) {
    if (vk) return;   /* lo escribe el backend (G3D_VK_SHOT) */
    unsigned char *px = malloc(W * H * 4); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
    FILE *f = fopen(path, "wb"); fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int y = H - 1; y >= 0; y--) for (int x = 0; x < W; x++) fwrite(px + (y * W + x) * 4, 1, 3, f);
    fclose(f); free(px);
}

int main(int argc, char **argv) {
    int vk = argc > 1 && !strcmp(argv[1], "vk"); const char *out = argc > 2 ? argv[2] : "out.ppm";
    SDL_Init(SDL_INIT_VIDEO);
    SDL_Window *win = SDL_CreateWindow("t", 0, 0, W, H, vk ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL);
    SDL_GLContext ctx = NULL;
    if (vk) {
#ifdef G3D_HAVE_VULKAN
        if (rhi_vk_init(win)) return 2; rhi_select_backend(RHI_BACKEND_VULKAN); setenv("G3D_VK_SHOT", out, 1);
#else
        return 3;
#endif
    } else { SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE); ctx = SDL_GL_CreateContext(win); }
    char err[512];
    rhi_program *pc = rhi_program_create(&(rhi_program_desc){ VS_COL, NULL, NULL, FS_COL, NULL }, err, sizeof(err));
    rhi_program *pt = rhi_program_create(&(rhi_program_desc){ VS_TEX, NULL, NULL, FS_TEX, NULL }, err, sizeof(err));
    if (!pc || !pt) { fprintf(stderr, "programa: %s\n", err); return 4; }
    float tri[] = { -0.8f, -0.8f, 0, 0,   0.8f, -0.8f, 1, 0,   0.0f, 0.8f, 0.5f, 1 };
    float quad[] = { -1, -1, 0, 0,   1, -1, 1, 0,   -1, 1, 0, 1,   1, 1, 1, 1 };
    int comps[2] = { 2, 2 }; rhi_buffer *b1, *b2;
    rhi_geometry *gt = rhi_geometry_create_floats(RHI_USAGE_STATIC, tri, sizeof(tri), 2, comps, &b1);
    rhi_geometry *gq = rhi_geometry_create_floats(RHI_USAGE_STATIC, quad, sizeof(quad), 2, comps, &b2);
    /* textura con mips: tablero 64x64 */
    rhi_texture_desc td = { RHI_FMT_RGBA8, 64, 64, 0, { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_LINEAR, RHI_WRAP_REPEAT, RHI_WRAP_REPEAT } };
    rhi_texture *tex = rhi_texture_create(&td); unsigned char chk[64 * 64 * 4];
    for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) { int c = ((x / 8) + (y / 8)) & 1; unsigned char *p = chk + (y * 64 + x) * 4; p[0] = c ? 255 : 40; p[1] = c ? 200 : 60; p[2] = c ? 30 : 160; p[3] = 255; }
    rhi_texture_upload_level(tex, 0, 64, 64, chk, 0); rhi_texture_generate_mips(tex);
    rhi_target_desc rd = { 256, 256, RHI_FMT_RGBA8, 1, { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP }, 0 };
    rhi_target *rt = rhi_target_create(&rd);
    for (int frame = 0; frame < 2; frame++) {
        if (vk) rhi_vk_begin_frame();
        /* pasada 1: destino fuera de pantalla, triangulo con degradado */
        rhi_begin_pass(rt, 0, 0, 256, 256, RHI_CLEAR_COLOR | RHI_CLEAR_DEPTH, 0.1f, 0.1f, 0.5f, 1);
        rhi_set_depth_test(1); rhi_set_blend(RHI_BLEND_NONE);
        rhi_program_use(pc); rhi_uniform_float(pc, "uScale", 1.0f); rhi_uniform_vec4(pc, "uOff", 0, 0, 0, 0); rhi_uniform_vec4(pc, "uTint", 1, 1, 1, 1);
        rhi_draw(gt, RHI_TOPO_TRIANGLES, 0, 3);
        /* pasada 2: pantalla */
        rhi_begin_pass(NULL, 0, 0, W, H, RHI_CLEAR_COLOR | RHI_CLEAR_DEPTH, 0.25f, 0.25f, 0.25f, 1);
        rhi_set_depth_test(0); rhi_set_blend(RHI_BLEND_NONE);
        rhi_program_use(pt); rhi_texture_bind(rhi_target_color(rt), 0); rhi_uniform_int(pt, "uTex", 0);
        rhi_uniform_float(pt, "uScale", 0.5f); rhi_uniform_vec4(pt, "uOff", -0.5f, 0, 0, 0); rhi_uniform_vec4(pt, "uTint", 1, 1, 1, 1);
        rhi_draw(gq, RHI_TOPO_TRIANGLE_STRIP, 0, 4);
        rhi_texture_bind(tex, 1); rhi_uniform_int(pt, "uTex", 1); rhi_set_blend(RHI_BLEND_ALPHA);
        rhi_uniform_float(pt, "uScale", 0.4f); rhi_uniform_vec4(pt, "uOff", 0.55f, 0.1f, 0, 0); rhi_uniform_vec4(pt, "uTint", 1, 1, 1, 0.7f);
        rhi_draw(gq, RHI_TOPO_TRIANGLE_STRIP, 0, 4);
        rhi_program_use(pc); rhi_uniform_float(pc, "uScale", 0.15f); rhi_uniform_vec4(pc, "uOff", 0.55f, -0.6f, 0, 0); rhi_uniform_vec4(pc, "uTint", 1, 1, 1, 1);
        rhi_set_blend(RHI_BLEND_NONE); rhi_draw(gt, RHI_TOPO_TRIANGLES, 0, 3);
        if (vk) rhi_vk_present(); else { shot(out, 0); SDL_GL_SwapWindow(win); }
    }
    fprintf(stderr, "ok %s\n", rhi_backend_name());
    return 0;
}
