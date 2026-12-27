/*
 * libmod_3d_decal.c - decals in a ring, a single draw call (see libmod_3d_decal.h).
 */
#include "libmod_3d_decal.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_math.h"
#include "libmod_3d_renderer.h"
#include <SDL.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DV 12                                  /* floats per vertex: pos3, tint4 (rgb + alpha), birth, life, uv2, 1 free */
#define DQ (6 * DV)                            /* floats per decal (two triangles without indices) */

static float *g_dc_buf;                        /* CPU copy of the whole ring */
static float g_dc_nace[G3D_DECAL_MAX], g_dc_vida[G3D_DECAL_MAX];
static int g_dc_head, g_dc_used;               /* next slot; slots ever used (what is drawn) */
static int g_dc_sucio_min = G3D_DECAL_MAX, g_dc_sucio_max = -1;   /* slots pending upload */
static int g_dc_vaciar;                        /* g3d_decal_clear: upload the whole ring, now empty */
static double g_dc_t;                          /* decal clock (seconds), advances when drawing */
static Uint32 g_dc_ultimo;

static G3DShaderProgram *g_dc_shader;
static rhi_geometry *g_dc_geo; static rhi_buffer *g_dc_vb;
static int g_dc_fallo;

static float reloj(void) {                     /* the current one even if this frame has not been drawn yet */
    Uint32 now = g3d_ticks();
    if (!g_dc_ultimo) g_dc_ultimo = now;
    double dt = (now - g_dc_ultimo) / 1000.0; if (dt > 0.25) dt = 0.25;   /* after a long pause it does not age at once */
    g_dc_t += dt; g_dc_ultimo = now;
    return (float)g_dc_t;
}

static int decal_put(float x, float y, float z, float pitch, float yaw, float width, float length,
                     float r, float g, float b, float alpha, float life, float shape) {
    if (!g_dc_buf) { g_dc_buf = (float *)calloc((size_t)G3D_DECAL_MAX * DQ, sizeof(float)); if (!g_dc_buf) return -1; }
    int s = g_dc_head; g_dc_head = (g_dc_head + 1) % G3D_DECAL_MAX;
    if (g_dc_used < G3D_DECAL_MAX) g_dc_used++;
    float t = reloj();
    g_dc_nace[s] = t; g_dc_vida[s] = life > 0.0f ? life : 0.0f;
    const float D2R = 0.01745329252f;
    Mat4 m = mat4_trs(vec3_make(x, y, z), quat_from_euler(pitch * D2R, yaw * D2R, 0.0f), vec3_make(width, 1.0f, length));
    static const float cx[6] = { -0.5f, 0.5f, 0.5f, 0.5f, -0.5f, -0.5f };     /* the plane of g3d_primitive_plane */
    static const float cz[6] = { -0.5f, -0.5f, 0.5f, 0.5f, 0.5f, -0.5f };
    float *o = g_dc_buf + (size_t)s * DQ;
    for (int k = 0; k < 6; k++, o += DV) {
        Vec3 p = mat4_transform_point(m, vec3_make(cx[k], 0.0f, cz[k]));
        o[0] = p.x; o[1] = p.y; o[2] = p.z;
        o[3] = r; o[4] = g; o[5] = b; o[6] = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
        o[7] = t; o[8] = g_dc_vida[s];
        o[9] = cx[k] + 0.5f; o[10] = cz[k] + 0.5f; o[11] = shape;
    }
    if (s < g_dc_sucio_min) g_dc_sucio_min = s;
    if (s > g_dc_sucio_max) g_dc_sucio_max = s;
    return s + 1;
}

int g3d_decal_add(float x, float y, float z, float pitch, float yaw, float width, float length,
                  float r, float g, float b, float alpha, float life) {
    return decal_put(x, y, z, pitch, yaw, width, length, r, g, b, alpha, life, 0.0f);
}

/* Round with a ragged edge, darker in the middle; each one gets its own edge (the fraction carries a seed). */
int g3d_decal_add_round(float x, float y, float z, float pitch, float yaw, float width, float length,
                        float r, float g, float b, float alpha, float life) {
    static unsigned int seed = 0x9e3779b9u;
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    return decal_put(x, y, z, pitch, yaw, width, length, r, g, b, alpha, life, 1.0f + (float)(seed % 1000u) / 1001.0f);
}

void g3d_decal_clear(void) {
    if (!g_dc_buf) return;
    memset(g_dc_buf, 0, (size_t)G3D_DECAL_MAX * DQ * sizeof(float));   /* life 0 and alpha 0: they draw nothing */
    memset(g_dc_vida, 0, sizeof(g_dc_vida)); memset(g_dc_nace, 0, sizeof(g_dc_nace));
    g_dc_head = 0; g_dc_used = 0; g_dc_vaciar = 1;
    g_dc_sucio_min = G3D_DECAL_MAX; g_dc_sucio_max = -1;
}

int g3d_decal_count(void) {
    int n = 0; float t = (float)g_dc_t;
    for (int i = 0; i < g_dc_used; i++) if (g_dc_buf[(size_t)i * DQ + 6] > 0.0f && (g_dc_vida[i] <= 0.0f || t - g_dc_nace[i] < g_dc_vida[i])) n++;
    return n;
}

static const char *dc_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec4 aTinte; layout(location=2) in vec2 aT; layout(location=3) in vec3 aUV;\n"
    "uniform mat4 uVP; uniform float uTime; uniform vec3 uCam; uniform vec3 uFog;\n"   /* fog: on, start, end */
    "out vec4 vTinte; out vec2 vUV; out float vShape;\n"
    "void main(){\n"
    "  float edad = uTime - aT.x;\n"
    "  float a = aTinte.a;\n"
    "  if (aT.y > 0.0) a *= clamp(2.0 * (1.0 - edad / aT.y), 0.0, 1.0);\n"    /* the second half of its life fades out */
    "  if (uFog.x > 0.5) a *= clamp((uFog.z - distance(aPos, uCam)) / max(uFog.z - uFog.y, 0.001), 0.0, 1.0);\n"
    "  vTinte = vec4(aTinte.rgb, a); vUV = aUV.xy; vShape = aUV.z;\n"
    "  gl_Position = a > 0.002 ? uVP * vec4(aPos, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);\n"   /* expired: off screen */
    "}\n";
static const char *dc_frag =
    "#version 330 core\n"
    "in vec4 vTinte; in vec2 vUV; in float vShape; out vec4 F;\n"
    "void main(){\n"
    "  float a;\n"
    "  if (vShape < 0.5) {\n"                                 /* strip: soft edges, no straight cuts at the ends */
    "    vec2 b = min(vUV, 1.0 - vUV);\n"
    "    a = vTinte.a * smoothstep(0.0, 0.12, b.x) * smoothstep(0.0, 0.06, b.y);\n"
    "  } else {\n"                                            /* round: ragged edge (per-decal seed), denser inside */
    "    vec2 p = vUV * 2.0 - 1.0; float d = length(p); float an = atan(p.y, p.x); float sd = fract(vShape) * 40.0;\n"
    "    float e = 0.80 + 0.09 * sin(an * 5.0 + sd) + 0.06 * sin(an * 11.0 + sd * 1.7) + 0.04 * sin(an * 23.0 + sd * 2.3);\n"
    "    float streak = 0.5 + 0.5 * sin(an * 17.0 + sd * 3.1);\n"   /* rays thrown out by the blast */
    "    a = vTinte.a * (1.0 - smoothstep(e - 0.25 - 0.15 * streak, e + 0.03, d)) * (1.0 - 0.35 * d);\n"
    "  }\n"
    "  F = vec4(mix(vec3(1.0), vTinte.rgb, a), 1.0);\n"      /* blend: destination * F (the destination alpha is not touched) */
    "}\n";

void g3d_decal_render(G3DCamera *camera, int flip_y) {
    if (!camera || !g_dc_buf || !g_dc_used || g_dc_fallo) return;
    reloj();
    if (!g_dc_shader) {
        g_dc_shader = g3d_shader_create(dc_vert, dc_frag);
        if (!g_dc_shader) { g_dc_fallo = 1; return; }
        int comps[4] = { 3, 4, 2, 3 };   /* the last one carries uv + the free float (3-component attribute) */
        /* in GPU memory: each frame only the new span is uploaded (as dynamic, Vulkan copied the whole ring) */
        g_dc_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, g_dc_buf, (size_t)G3D_DECAL_MAX * DQ * sizeof(float), 4, comps, &g_dc_vb);
        if (!g_dc_geo) { g_dc_fallo = 1; return; }
        g_dc_sucio_min = G3D_DECAL_MAX; g_dc_sucio_max = -1; g_dc_vaciar = 0;
    }
    if (g_dc_vaciar) {
        rhi_buffer_update(g_dc_vb, 0, (size_t)G3D_DECAL_MAX * DQ * sizeof(float), g_dc_buf);
        g_dc_vaciar = 0; g_dc_sucio_min = G3D_DECAL_MAX; g_dc_sucio_max = -1;
    }
    if (g_dc_sucio_max >= g_dc_sucio_min) {   /* only the new slots (on wrap-around, from the first to the last touched) */
        size_t a = (size_t)g_dc_sucio_min * DQ * sizeof(float), n = (size_t)(g_dc_sucio_max - g_dc_sucio_min + 1) * DQ * sizeof(float);
        rhi_buffer_update(g_dc_vb, a, n, (const char *)g_dc_buf + a);
        g_dc_sucio_min = G3D_DECAL_MAX; g_dc_sucio_max = -1;
    }
    Mat4 view = g3d_camera_get_view(camera), proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1] = -proj.m[1]; proj.m[5] = -proj.m[5]; proj.m[9] = -proj.m[9]; proj.m[13] = -proj.m[13]; }
    int fog_on = 0; Vec3 fog_col; float fog_s = 0.0f, fog_e = 0.0f;
    g3d_renderer_get_fog(&fog_on, &fog_col, &fog_s, &fog_e);
    g3d_shader_use(g_dc_shader);
    g3d_shader_set_mat4(g_dc_shader, "uVP", mat4_multiply(proj, view));
    g3d_shader_set_float(g_dc_shader, "uTime", (float)g_dc_t);
    g3d_shader_set_vec3(g_dc_shader, "uCam", camera->position);
    g3d_shader_set_vec3(g_dc_shader, "uFog", vec3_make(fog_on ? 1.0f : 0.0f, fog_s, fog_e));
    rhi_state prev; rhi_get_state(&prev);
    rhi_set_blend_custom(RHI_BF_ZERO, RHI_BF_SRC_COLOR, RHI_BF_ZERO, RHI_BF_ONE, RHI_BOP_ADD, RHI_BOP_ADD);
    rhi_set_depth_test(1); rhi_set_depth_func(RHI_DEPTH_LEQUAL); rhi_set_depth_write(0); rhi_set_cull(RHI_CULL_NONE);
    rhi_set_depth_bias(-1.0f, -4.0f);          /* in front of the ground it lies on (no depth flicker) */
    rhi_draw(g_dc_geo, RHI_TOPO_TRIANGLES, 0, (uint32_t)g_dc_used * 6);
    rhi_geometry_unbind();
    rhi_set_depth_bias(prev.bias_factor, prev.bias_units);
    rhi_set_depth_write(!prev.depth_write_off); rhi_set_depth_func((rhi_depth_func)prev.depth_func); rhi_set_depth_test(prev.depth_test);
    rhi_set_blend((rhi_blend)prev.blend); rhi_set_cull((rhi_cull)prev.cull);
}
