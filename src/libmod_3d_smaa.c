/*
 * libmod_3d_smaa.c - SMAA 1x, wired to the official SMAA.hlsl (GLSL_4 path)
 *
 * See libmod_3d_smaa.h for the pipeline. Notes worth keeping:
 *
 *  - SMAA_RT_METRICS is a uniform, not a compile-time constant, so a resize
 *    doesn't have to recompile three shader programs.
 *  - The lookup textures upload as-is, NOT flipped. glTexImage2D maps the first
 *    row of data to t=0 and DX10 maps it to v=0, so the bytes land where the
 *    shader's math expects them. The "flip for OpenGL" folklore is about
 *    framebuffers and image loaders, not raw texel uploads.
 *  - areaTex is sampled linearly and searchTex too (SMAA.hlsl reads it through
 *    SMAASampleLevelZero, the LINEAR sampler, despite the docs implying point).
 *  - Whether the scene image is Y-flipped for the GRAPH FBO doesn't matter:
 *    every pass works in the same space, so the result is consistent.
 */

#include "libmod_3d_smaa.h"
#include "libmod_3d_log.h"
#include "libmod_3d_shader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include "../third_party/smaa/AreaTex.h"
#include "../third_party/smaa/SearchTex.h"
#include "smaa_shader.h"
#endif

static int g_enabled = 1;

int g3d_smaa_enabled(void) { return g_enabled; }
void g3d_smaa_set_enabled(int enable) {
    const char *o = getenv("G3D_OFF");            /* debugging: G3D_OFF=smaa overrides what the game asks for */
    if (o && strstr(o, "smaa")) enable = 0;
    g_enabled = enable ? 1 : 0;
}

#ifndef VITA

static struct {
    int init, failed;
    int w, h;
    rhi_texture *area_rhi, *search_rhi;
    GLuint scene_tex, scene_fbo;     /* resolved LDR scene: SMAA's input */
    GLuint edges_tex, edges_fbo;
    GLuint blend_tex, blend_fbo;
    rhi_target *scene_rt, *edges_rt, *blend_rt;   /* the targets in the RHI; *_tex/_fbo are their GL mirror */
    rhi_geometry *geo; rhi_buffer *rvb;
    G3DShaderProgram *sh_edge, *sh_weight, *sh_blend;
} g;

/* Fullscreen triangle-pair in clip space. */
static const float QUAD[] = { -1,-1,  1,-1,  1,1,  -1,-1,  1,1,  -1,1 };

/* Build one SMAA program: the official header plus a small wrapper. Vertex and
   fragment stages include the same source with the opposite half gated out. */
static G3DShaderProgram *make_prog(const char *vs_main, const char *fs_main) {
    static const char *HDR =
        "#version 400 core\n"
        "#define SMAA_GLSL_4 1\n"
        "#define SMAA_PRESET_HIGH 1\n"
        "#define SMAA_RT_METRICS uSMAARTMetrics\n"
        "uniform vec4 uSMAARTMetrics;\n";

    size_t len = strlen(HDR) + strlen(SMAA_SRC_GLSL) + 4096;
    char *vs = (char *)malloc(len);
    char *fs = (char *)malloc(len);
    if (!vs || !fs) { free(vs); free(fs); return NULL; }

    snprintf(vs, len, "%s#define SMAA_INCLUDE_VS 1\n#define SMAA_INCLUDE_PS 0\n%s\n%s",
             HDR, SMAA_SRC_GLSL, vs_main);
    snprintf(fs, len, "%s#define SMAA_INCLUDE_VS 0\n#define SMAA_INCLUDE_PS 1\n%s\n%s",
             HDR, SMAA_SRC_GLSL, fs_main);

    G3DShaderProgram *p = g3d_shader_create(vs, fs);
    free(vs);
    free(fs);
    return p;
}

static GLuint make_rt(rhi_target **rt, GLuint *fbo, int w, int h, rhi_format fmt) {
    rhi_target_desc d = { (uint32_t)w, (uint32_t)h, fmt, 0, { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP } };
    *rt = rhi_target_create(&d);
    *fbo = rhi_gl_target_fbo(*rt);
    return rhi_gl_texture_id(rhi_target_color(*rt));
}

static void free_targets(void) {
    rhi_target_destroy(g.scene_rt); rhi_target_destroy(g.edges_rt); rhi_target_destroy(g.blend_rt);
    g.scene_rt = g.edges_rt = g.blend_rt = NULL;
    g.scene_tex = g.edges_tex = g.blend_tex = 0;
    g.scene_fbo = g.edges_fbo = g.blend_fbo = 0;
}

static int smaa_init(void) {
    if (g.failed) return 0;
    if (g.init)   return 1;

    g.sh_edge = make_prog(
        "layout (location = 0) in vec2 aPos;\n"
        "out vec2 vTex;\n"
        "out vec4 vOffset[3];\n"
        "void main() {\n"
        "    vTex = aPos * 0.5 + 0.5;\n"
        "    SMAAEdgeDetectionVS(vTex, vOffset);\n"
        "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
        "}\n",
        "in vec2 vTex;\n"
        "in vec4 vOffset[3];\n"
        "uniform sampler2D uColorTex;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    FragColor = vec4(SMAALumaEdgeDetectionPS(vTex, vOffset, uColorTex), 0.0, 0.0);\n"
        "}\n");

    g.sh_weight = make_prog(
        "layout (location = 0) in vec2 aPos;\n"
        "out vec2 vTex;\n"
        "out vec2 vPixcoord;\n"
        "out vec4 vOffset[3];\n"
        "void main() {\n"
        "    vTex = aPos * 0.5 + 0.5;\n"
        "    SMAABlendingWeightCalculationVS(vTex, vPixcoord, vOffset);\n"
        "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
        "}\n",
        "in vec2 vTex;\n"
        "in vec2 vPixcoord;\n"
        "in vec4 vOffset[3];\n"
        "uniform sampler2D uEdgesTex;\n"
        "uniform sampler2D uAreaTex;\n"
        "uniform sampler2D uSearchTex;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    FragColor = SMAABlendingWeightCalculationPS(vTex, vPixcoord, vOffset,\n"
        "                    uEdgesTex, uAreaTex, uSearchTex, vec4(0.0));\n"
        "}\n");

    g.sh_blend = make_prog(
        "layout (location = 0) in vec2 aPos;\n"
        "out vec2 vTex;\n"
        "out vec4 vOffset;\n"
        "void main() {\n"
        "    vTex = aPos * 0.5 + 0.5;\n"
        "    SMAANeighborhoodBlendingVS(vTex, vOffset);\n"
        "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
        "}\n",
        "in vec2 vTex;\n"
        "in vec4 vOffset;\n"
        "uniform sampler2D uColorTex;\n"
        "uniform sampler2D uBlendTex;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    FragColor = SMAANeighborhoodBlendingPS(vTex, vOffset, uColorTex, uBlendTex);\n"
        "}\n");

    if (!g.sh_edge || !g.sh_weight || !g.sh_blend) {
        g3d_log(G3D_LOG_WARN, "SMAA shaders failed to build - anti-aliasing disabled\n");
        g.failed = 1;
        return 0;
    }

    { int c2[1] = {2}; g.geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, QUAD, sizeof(QUAD), 1, c2, &g.rvb); }

    /* The two precomputed lookup tables, uploaded exactly as stored. */
    {
        rhi_texture_desc ad = { RHI_FMT_RG8, AREATEX_WIDTH, AREATEX_HEIGHT, 1, { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP } };
        g.area_rhi = rhi_texture_create(&ad); rhi_texture_upload_level(g.area_rhi, 0, AREATEX_WIDTH, AREATEX_HEIGHT, areaTexBytes, 0);
        rhi_texture_desc sd = { RHI_FMT_R8, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1, { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP } };
        g.search_rhi = rhi_texture_create(&sd); rhi_texture_upload_level(g.search_rhi, 0, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, searchTexBytes, 0);
    }

    g.init = 1;
    g3d_log(G3D_LOG_INFO, "SMAA 1x ready (preset HIGH, GLSL_4)\n");
    return 1;
}

static int ensure_targets(int w, int h) {
    if (w <= 0 || h <= 0)
        return 0;
    if (g.scene_tex && g.w == w && g.h == h)
        return 1;
    free_targets();
    GLint prev = (GLint)rhi_gl_target_current();
    g.scene_tex = make_rt(&g.scene_rt, &g.scene_fbo, w, h, RHI_FMT_RGBA8);
    g.edges_tex = make_rt(&g.edges_rt, &g.edges_fbo, w, h, RHI_FMT_RG8);
    g.blend_tex = make_rt(&g.blend_rt, &g.blend_fbo, w, h, RHI_FMT_RGBA8);
    rhi_gl_target_bind_raw((uint32_t)prev);
    g.w = w; g.h = h;
    return g.scene_tex && g.edges_tex && g.blend_tex;
}

unsigned int g3d_smaa_scene_fbo(int width, int height) {
    if (!g_enabled || !smaa_init() || !ensure_targets(width, height))
        return 0;
    return g.scene_fbo;
}

void g3d_smaa_apply(unsigned int dst_fbo, int vp_x, int vp_y, int vp_w, int vp_h) {
    if (!g_enabled || !g.init || !g.scene_tex)
        return;

    Vec4 metrics = vec4_make(1.0f / (float)g.w, 1.0f / (float)g.h, (float)g.w, (float)g.h);

    rhi_set_depth_test(0);
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_set_cull(RHI_CULL_NONE);

    /* 1. edges */
    rhi_target_bind(g.edges_rt);
    rhi_viewport(0, 0, g.w, g.h);
    rhi_clear(RHI_CLEAR_COLOR, 0, 0, 0, 0);
    g3d_shader_use(g.sh_edge);
    g3d_shader_set_vec4(g.sh_edge, "uSMAARTMetrics", metrics);
    rhi_texture_bind(rhi_target_color(g.scene_rt), 0);
    g3d_shader_set_int(g.sh_edge, "uColorTex", 0);
    rhi_draw(g.geo, RHI_TOPO_TRIANGLES, 0, 6);

    /* 2. blending weights */
    rhi_target_bind(g.blend_rt);
    rhi_viewport(0, 0, g.w, g.h);
    rhi_clear(RHI_CLEAR_COLOR, 0, 0, 0, 0);
    g3d_shader_use(g.sh_weight);
    g3d_shader_set_vec4(g.sh_weight, "uSMAARTMetrics", metrics);
    rhi_texture_bind(rhi_target_color(g.edges_rt), 0);
    g3d_shader_set_int(g.sh_weight, "uEdgesTex", 0);
    rhi_texture_bind(g.area_rhi, 1);
    g3d_shader_set_int(g.sh_weight, "uAreaTex", 1);
    rhi_texture_bind(g.search_rhi, 2);
    g3d_shader_set_int(g.sh_weight, "uSearchTex", 2);
    rhi_draw(g.geo, RHI_TOPO_TRIANGLES, 0, 6);

    /* 3. neighborhood blending -> the real target */
    rhi_gl_target_bind_raw((uint32_t)(dst_fbo));
    rhi_viewport(vp_x, vp_y, vp_w, vp_h);
    g3d_shader_use(g.sh_blend);
    g3d_shader_set_vec4(g.sh_blend, "uSMAARTMetrics", metrics);
    rhi_texture_bind(rhi_target_color(g.scene_rt), 0);
    g3d_shader_set_int(g.sh_blend, "uColorTex", 0);
    rhi_texture_bind(rhi_target_color(g.blend_rt), 1);
    g3d_shader_set_int(g.sh_blend, "uBlendTex", 1);
    rhi_draw(g.geo, RHI_TOPO_TRIANGLES, 0, 6);

    rhi_geometry_unbind();
    glActiveTexture(GL_TEXTURE0);
}

void g3d_smaa_shutdown(void) {
    if (!g.init)
        return;
    free_targets();
    rhi_texture_destroy(g.area_rhi); rhi_texture_destroy(g.search_rhi); g.area_rhi = g.search_rhi = NULL;
    rhi_geometry_destroy(g.geo); rhi_buffer_destroy(g.rvb); g.geo = NULL; g.rvb = NULL;
    if (g.sh_edge)   g3d_shader_free(g.sh_edge);
    if (g.sh_weight) g3d_shader_free(g.sh_weight);
    if (g.sh_blend)  g3d_shader_free(g.sh_blend);
    memset(&g, 0, sizeof(g));
}

#else /* VITA */

unsigned int g3d_smaa_scene_fbo(int w, int h) { (void)w; (void)h; return 0; }
void g3d_smaa_apply(unsigned int f, int a, int b, int c, int d) {
    (void)f; (void)a; (void)b; (void)c; (void)d;
}
void g3d_smaa_shutdown(void) {}

#endif
