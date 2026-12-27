/*
 * libmod_3d_heat.c - Heat haze over fires and explosions (see libmod_3d_heat.h).
 */
unsigned int g3d_ticks(void);   /* effects clock (scale and pause: g3d_set_time_scale) */
#include "libmod_3d_heat.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_math.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_rhi.h"
#include <math.h>
#include <string.h>

#define HEAT_MAX 64
typedef struct { float x, y, z, w, h, s; } HeatSrc;
static HeatSrc g_heat[HEAT_MAX];
static int g_nheat = 0;
#ifdef __vita__
static int g_heat_on = 0;     /* the copy of the scene is too expensive there */
#else
static int g_heat_on = 1;
#endif

void g3d_heat_set_enabled(int on) { g_heat_on = on ? 1 : 0; }

void g3d_heat_source(float x, float y, float z, float w, float h, float strength) {
    if (!g_heat_on || g_nheat >= HEAT_MAX || strength <= 0.01f || w <= 0.0f || h <= 0.0f) return;
    HeatSrc *s = &g_heat[g_nheat++];
    s->x = x; s->y = y; s->z = z; s->w = w; s->h = h; s->s = strength > 1.0f ? 1.0f : strength;
}

#ifndef __vita__
struct rhi_texture *g3d_fx_noise_texture(void);
static G3DShaderProgram *g_heat_shader = NULL;
static rhi_geometry *g_heat_geo = NULL;
static int g_heat_failed = 0;

static const char *heat_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 aCorner;\n"       /* x in [-0.5,0.5], y in [0,1] */
    "uniform vec3 uCenter; uniform vec3 uRight; uniform vec3 uUp;\n"
    "uniform float uW; uniform float uH; uniform mat4 uViewProj;\n"
    "out vec2 vUV; out vec3 vW; out vec4 vClip;\n"
    "void main(){\n"
    "  vUV = vec2(aCorner.x + 0.5, aCorner.y);\n"
    "  vW = uCenter + uRight * (aCorner.x * uW) + uUp * (aCorner.y * uH);\n"
    "  vClip = uViewProj * vec4(vW, 1.0); gl_Position = vClip;\n"
    "}\n";

/* Redraws the scene behind the hot column, displaced by two layers of rising noise. The displacement fades
   to zero at the edges of the column (no seams), shrinks with distance, and never pulls in a pixel that is
   in front of the column (it would smear a pole or a character standing before the fire). */
static const char *heat_frag =
    "#version 330 core\n"
    "in vec2 vUV; in vec3 vW; in vec4 vClip; out vec4 F;\n"
    "uniform sampler2D uScene; uniform sampler2D uDepthTex; uniform sampler2D uNoise; uniform int uHasDepth;\n"
    "uniform mat4 uInvViewProj; uniform vec3 uCamPos;\n"
    "uniform float uTime; uniform float uSeed; uniform float uStrength; uniform float uW;\n"
    "float sceneDist(vec2 uv){\n"
    "  vec4 w = uInvViewProj * vec4(uv * 2.0 - 1.0, texture(uDepthTex, uv).r * 2.0 - 1.0, 1.0);\n"
    "  return length(w.xyz / w.w - uCamPos);\n"
    "}\n"
    "void main(){\n"
    "  float u = vUV.x, v = vUV.y;\n"
    "  float mask = sin(3.14159 * u); mask *= mask;\n"
    "  mask *= smoothstep(0.0, 0.20, v) * (1.0 - smoothstep(0.40, 1.0, v));\n"
    "  if (mask < 0.003) discard;\n"
    "  vec2 n1 = texture(uNoise, vec2(u*0.9 + uSeed, v*0.7 - uTime*0.55)).gb - 0.5;\n"
    "  vec2 n2 = texture(uNoise, vec2(u*2.1 - uSeed, v*1.6 - uTime*1.15)).gb - 0.5;\n"
    "  vec2 off = (n1 + 0.6*n2) * vec2(1.0, 0.6) * uStrength * mask * 0.05 * uW / max(vClip.w, 0.5);\n"
    "  vec2 suv = vClip.xy / vClip.w * 0.5 + 0.5;\n"
    "  vec2 tuv = suv + off;\n"
    "  if (uHasDepth == 1) {\n"
    "    float me = length(vW - uCamPos);\n"
    "    if (sceneDist(tuv) < me || sceneDist(suv) < me) tuv = suv;\n"
    "  }\n"
    "  F = vec4(texture(uScene, tuv).rgb, smoothstep(0.0, 0.05, mask));\n"
    "}\n";
#endif

void g3d_heat_render(G3DCamera *camera, int flip_y) {
#ifndef __vita__
    int n = g_nheat; g_nheat = 0;
    if (!camera || n == 0 || !g_heat_on || g_heat_failed) return;
    if (!g_heat_shader) {
        g_heat_shader = g3d_shader_create(heat_vert, heat_frag);
        float quad[8] = { -0.5f,0.0f,  0.5f,0.0f,  -0.5f,1.0f,  0.5f,1.0f };
        int comps[1] = {2};
        g_heat_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, quad, sizeof(quad), 1, comps, NULL);
        if (!g_heat_shader || !g_heat_geo) { g_heat_failed = 1; return; }
    }
    struct rhi_texture *noise = g3d_fx_noise_texture();
    if (!noise) return;

    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 vp = mat4_multiply(proj, view);
    Vec3 cp = camera->position, fwd = g3d_camera_get_forward(camera);
    Vec3 up = vec3_make(0.0f, 1.0f, 0.0f), right = vec3_normalize(vec3_cross(up, fwd));

    /* anything in view? (the copy of the scene is the expensive part: skip it otherwise) */
    int any = 0;
    for (int i = 0; i < n && !any; i++) {
        float dx = g_heat[i].x - cp.x, dy = g_heat[i].y + g_heat[i].h * 0.5f - cp.y, dz = g_heat[i].z - cp.z;
        float d2 = dx*dx + dy*dy + dz*dz, r = g_heat[i].h + g_heat[i].w;
        if (d2 < 120.0f * 120.0f && (dx*fwd.x + dy*fwd.y + dz*fwd.z > -r)) any = 1;
    }
    if (!any) return;

    int has_depth = g3d_renderer_fresh_scene_depth();
    if (!g3d_renderer_capture_scene()) return;

    G3DShaderProgram *sh = g_heat_shader;
    g3d_shader_use(sh);
    g3d_renderer_bind_scene(1);  g3d_shader_set_int(sh, "uScene", 1);
    rhi_texture_bind(noise, 3);  g3d_shader_set_int(sh, "uNoise", 3);
    g3d_shader_set_int(sh, "uHasDepth", has_depth);
    if (has_depth) { g3d_renderer_bind_scene_depth(2); g3d_shader_set_int(sh, "uDepthTex", 2); }
    g3d_shader_set_mat4(sh, "uViewProj", vp);
    g3d_shader_set_mat4(sh, "uInvViewProj", mat4_inverse(vp));
    g3d_shader_set_vec3(sh, "uCamPos", cp);
    g3d_shader_set_vec3(sh, "uRight", right);
    g3d_shader_set_vec3(sh, "uUp", up);
    g3d_shader_set_float(sh, "uTime", (float)g3d_ticks() / 1000.0f);

    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_test(1);
    rhi_set_depth_write(0);
    rhi_set_cull(RHI_CULL_NONE);
    for (int i = 0; i < n; i++) {
        HeatSrc *s = &g_heat[i];
        g3d_shader_set_vec3(sh, "uCenter", vec3_make(s->x, s->y, s->z));
        g3d_shader_set_float(sh, "uW", s->w);
        g3d_shader_set_float(sh, "uH", s->h);
        g3d_shader_set_float(sh, "uStrength", s->s);
        g3d_shader_set_float(sh, "uSeed", (float)((i * 37) % 17) * 0.13f);
        rhi_draw(g_heat_geo, RHI_TOPO_TRIANGLE_STRIP, 0, 4);
    }
    rhi_geometry_unbind();
    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_NONE);
#else
    (void)camera; (void)flip_y; g_nheat = 0;
#endif
}
