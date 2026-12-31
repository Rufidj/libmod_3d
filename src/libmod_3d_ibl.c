/*
 * libmod_3d_ibl.c - Image Based Lighting built from the scene's own sky
 *
 * Pipeline (all lazy, only when the sky changes):
 *   1. sky -> environment cubemap      (the sky shader drawn into 6 faces)
 *   2. env -> irradiance cubemap       (cosine convolution, diffuse IBL)
 *   3. env -> prefiltered mip chain    (GGX importance sampling, specular IBL)
 *   4. BRDF integration LUT            (split-sum, built once)
 *
 * The PBR shader then does the standard split-sum:
 *   diffuse  = irradiance(N) * albedo * kD
 *   specular = prefiltered(R, roughness) * (F * A + B)
 */

#include "libmod_3d_ibl.h"
#include "libmod_3d_log.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_math.h"
#include <stdio.h>
#include <stdlib.h>

#include <math.h>

#include <SDL.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#define ENV_SIZE   128
#define IRR_SIZE   32
#define PREF_SIZE  128
#define PREF_MIPS  5
#define BRDF_SIZE  256

static struct {
    int initialized;
    int dirty;
    int enabled;
    int ready;
    float intensity;
#ifndef VITA
    rhi_texture *env_tex, *irr_tex, *pref_tex;
    rhi_target *rt;                      /* target without its own texture: each face/level is attached to it */
    rhi_target *brdf_rt;                 /* BRDF LUT (RG16F) */
    rhi_geometry *cube_geo, *quad_geo;
    rhi_buffer *cube_vb, *quad_vb;
    GLuint env_cube, irr_cube, pref_cube, brdf_lut, fbo;     /* ids GL: espejo transitorio */
#endif
    G3DShaderProgram *sh_irr, *sh_pref, *sh_brdf;
} g_ibl = { 0, 1, 1, 0, 1.0f };

void g3d_ibl_set_enabled(int enable) {
    if (g_ibl.enabled != (enable ? 1 : 0)) {
        g_ibl.enabled = enable ? 1 : 0;
        g_ibl.dirty = 1;
    }
}
int g3d_ibl_enabled(void) { return g_ibl.enabled; }

void g3d_ibl_set_intensity(float intensity) {
    g_ibl.intensity = (intensity < 0.0f) ? 0.0f : intensity;
}
float g3d_ibl_intensity(void) { return g_ibl.intensity; }

/* At most how often the environment map is rebuilt (ms). */
#define G3D_IBL_MIN_INTERVAL_MS 150

void g3d_ibl_invalidate(void) { g_ibl.dirty = 1; }

float g3d_ibl_prefilter_mips(void) { return (float)PREF_MIPS; }

#ifndef VITA

/* ---- shaders ------------------------------------------------------------- */

/* Draws a unit cube; the fragment stage uses the local position as a direction. */
static const char *VS_CUBE =
"#version 330 core\n"
"layout (location = 0) in vec3 aPos;\n"
"uniform mat4 uViewRot;\n"
"uniform mat4 uProjection;\n"
"out vec3 vLocal;\n"
"void main() {\n"
"    vLocal = aPos;\n"
"    gl_Position = uProjection * uViewRot * vec4(aPos, 1.0);\n"
"}\n";

/* Diffuse irradiance: cosine-weighted hemisphere convolution of the env map. */
static const char *FS_IRRADIANCE =
"#version 330 core\n"
"in vec3 vLocal;\n"
"out vec4 FragColor;\n"
"uniform samplerCube uEnv;\n"
"const float PI = 3.14159265359;\n"
"void main() {\n"
"    vec3 N = normalize(vLocal);\n"
"    vec3 up = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);\n"
"    vec3 right = normalize(cross(up, N));\n"
"    up = normalize(cross(N, right));\n"
"    vec3 irradiance = vec3(0.0);\n"
"    float nrSamples = 0.0;\n"
"    /* irradiance is very low frequency: a small mip of the environment (16x16 a face) and ~1000 directions give the\n"
"       same as 15800 directions over the full size, 16 times cheaper (it is redone while the sky changes) */\n"
"    const float dPhi = 0.1;\n"
"    const float dTheta = 0.1;\n"
"    for (float phi = 0.0; phi < 2.0 * PI; phi += dPhi) {\n"
"        for (float theta = 0.0; theta < 0.5 * PI; theta += dTheta) {\n"
"            vec3 tangent = vec3(sin(theta) * cos(phi), sin(theta) * sin(phi), cos(theta));\n"
"            vec3 dir = tangent.x * right + tangent.y * up + tangent.z * N;\n"
"            irradiance += textureLod(uEnv, dir, 3.0).rgb * cos(theta) * sin(theta);\n"
"            nrSamples += 1.0;\n"
"        }\n"
"    }\n"
"    irradiance = PI * irradiance / max(nrSamples, 1.0);\n"
"    FragColor = vec4(irradiance, 1.0);\n"
"}\n";

/* Specular prefilter: GGX importance sampling per roughness level. */
static const char *FS_PREFILTER =
"#version 330 core\n"
"in vec3 vLocal;\n"
"out vec4 FragColor;\n"
"uniform samplerCube uEnv;\n"
"uniform float uRoughness;\n"
"uniform float uEnvSize;\n"
"const float PI = 3.14159265359;\n"
"float radicalInverse(uint bits) {\n"
"    bits = (bits << 16u) | (bits >> 16u);\n"
"    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);\n"
"    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);\n"
"    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);\n"
"    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);\n"
"    return float(bits) * 2.3283064365386963e-10;\n"
"}\n"
"vec2 hammersley(uint i, uint N) { return vec2(float(i) / float(N), radicalInverse(i)); }\n"
"vec3 importanceSampleGGX(vec2 Xi, vec3 N, float rough) {\n"
"    float a = rough * rough;\n"
"    float phi = 2.0 * PI * Xi.x;\n"
"    float cosTheta = sqrt((1.0 - Xi.y) / (1.0 + (a * a - 1.0) * Xi.y));\n"
"    float sinTheta = sqrt(1.0 - cosTheta * cosTheta);\n"
"    vec3 H = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);\n"
"    vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
"    vec3 tangent = normalize(cross(up, N));\n"
"    vec3 bitangent = cross(N, tangent);\n"
"    return normalize(tangent * H.x + bitangent * H.y + N * H.z);\n"
"}\n"
"float distGGX(float NdotH, float rough) {\n"
"    float a = rough * rough;\n"
"    float a2 = a * a;\n"
"    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;\n"
"    return a2 / max(PI * d * d, 1e-7);\n"
"}\n"
"void main() {\n"
"    vec3 N = normalize(vLocal);\n"
"    vec3 R = N, V = N;\n"
"    const uint SAMPLES = 128u;\n"
"    vec3 color = vec3(0.0);\n"
"    float weight = 0.0;\n"
"    for (uint i = 0u; i < SAMPLES; ++i) {\n"
"        vec2 Xi = hammersley(i, SAMPLES);\n"
"        vec3 H = importanceSampleGGX(Xi, N, uRoughness);\n"
"        vec3 L = normalize(2.0 * dot(V, H) * H - V);\n"
"        float NdotL = max(dot(N, L), 0.0);\n"
"        if (NdotL <= 0.0) continue;\n"
"        /* Sample a mip chosen from the sample density: kills the fireflies a\n"
"           flat mip-0 fetch produces on bright suns. */\n"
"        float NdotH = max(dot(N, H), 0.0);\n"
"        float HdotV = max(dot(H, V), 0.0);\n"
"        float D = distGGX(NdotH, uRoughness);\n"
"        float pdf = (D * NdotH / (4.0 * max(HdotV, 1e-4))) + 1e-4;\n"
"        float saTexel = 4.0 * PI / (6.0 * uEnvSize * uEnvSize);\n"
"        float saSample = 1.0 / (float(SAMPLES) * pdf + 1e-4);\n"
"        float mip = (uRoughness == 0.0) ? 0.0 : 0.5 * log2(saSample / saTexel);\n"
"        color += textureLod(uEnv, L, max(mip, 0.0)).rgb * NdotL;\n"
"        weight += NdotL;\n"
"    }\n"
"    FragColor = vec4(color / max(weight, 1e-4), 1.0);\n"
"}\n";

/* BRDF integration LUT (split-sum second term): x = NdotV, y = roughness. */
static const char *VS_QUAD =
"#version 330 core\n"
"layout (location = 0) in vec2 aPos;\n"
"out vec2 vUV;\n"
"void main() {\n"
"    vUV = aPos * 0.5 + 0.5;\n"
"    gl_Position = vec4(aPos, 0.0, 1.0);\n"
"}\n";

static const char *FS_BRDF =
"#version 330 core\n"
"in vec2 vUV;\n"
"out vec2 FragColor;\n"
"const float PI = 3.14159265359;\n"
"float radicalInverse(uint bits) {\n"
"    bits = (bits << 16u) | (bits >> 16u);\n"
"    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);\n"
"    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);\n"
"    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);\n"
"    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);\n"
"    return float(bits) * 2.3283064365386963e-10;\n"
"}\n"
"vec2 hammersley(uint i, uint N) { return vec2(float(i) / float(N), radicalInverse(i)); }\n"
"vec3 importanceSampleGGX(vec2 Xi, vec3 N, float rough) {\n"
"    float a = rough * rough;\n"
"    float phi = 2.0 * PI * Xi.x;\n"
"    float cosTheta = sqrt((1.0 - Xi.y) / (1.0 + (a * a - 1.0) * Xi.y));\n"
"    float sinTheta = sqrt(1.0 - cosTheta * cosTheta);\n"
"    vec3 H = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);\n"
"    vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
"    vec3 tangent = normalize(cross(up, N));\n"
"    vec3 bitangent = cross(N, tangent);\n"
"    return normalize(tangent * H.x + bitangent * H.y + N * H.z);\n"
"}\n"
/* Smith geometry with the IBL k (k = a^2/2), not the direct-light one. */
"float geomSchlickIBL(float NdotX, float rough) {\n"
"    float a = rough * rough;\n"
"    float k = a * a / 2.0;\n"
"    return NdotX / (NdotX * (1.0 - k) + k);\n"
"}\n"
"void main() {\n"
"    float NdotV = max(vUV.x, 1e-3);\n"
"    float rough = vUV.y;\n"
"    vec3 V = vec3(sqrt(1.0 - NdotV * NdotV), 0.0, NdotV);\n"
"    vec3 N = vec3(0.0, 0.0, 1.0);\n"
"    float A = 0.0, B = 0.0;\n"
"    const uint SAMPLES = 512u;\n"
"    for (uint i = 0u; i < SAMPLES; ++i) {\n"
"        vec2 Xi = hammersley(i, SAMPLES);\n"
"        vec3 H = importanceSampleGGX(Xi, N, rough);\n"
"        vec3 L = normalize(2.0 * dot(V, H) * H - V);\n"
"        float NdotL = max(L.z, 0.0);\n"
"        if (NdotL <= 0.0) continue;\n"
"        float NdotH = max(H.z, 0.0);\n"
"        float VdotH = max(dot(V, H), 0.0);\n"
"        float G = geomSchlickIBL(NdotV, rough) * geomSchlickIBL(NdotL, rough);\n"
"        float Gvis = (G * VdotH) / max(NdotH * NdotV, 1e-4);\n"
"        float Fc = pow(1.0 - VdotH, 5.0);\n"
"        A += (1.0 - Fc) * Gvis;\n"
"        B += Fc * Gvis;\n"
"    }\n"
"    FragColor = vec2(A, B) / float(SAMPLES);\n"
"}\n";

/* ---- geometry ------------------------------------------------------------ */

static const float CUBE_VERTS[] = {
    -1,-1,-1,  -1, 1, 1,  -1, 1,-1,   -1,-1,-1,  -1,-1, 1,  -1, 1, 1,
     1,-1,-1,   1, 1,-1,   1, 1, 1,    1,-1,-1,   1, 1, 1,   1,-1, 1,
    -1,-1,-1,   1,-1,-1,   1,-1, 1,   -1,-1,-1,   1,-1, 1,  -1,-1, 1,
    -1, 1,-1,  -1, 1, 1,   1, 1, 1,   -1, 1,-1,   1, 1, 1,   1, 1,-1,
    -1,-1,-1,   1, 1,-1,   1,-1,-1,   -1,-1,-1,  -1, 1,-1,   1, 1,-1,
    -1,-1, 1,   1,-1, 1,   1, 1, 1,   -1,-1, 1,   1, 1, 1,  -1, 1, 1,
};

static const float QUAD_VERTS[] = {
    -1,-1,   1,-1,   1, 1,
    -1,-1,   1, 1,  -1, 1,
};

static rhi_texture *make_cubemap(int size, int mips) {
    int levels = 1;
    if (mips) for (int sz = size; sz > 1; sz >>= 1) levels++;
    rhi_texture_desc d = {0};
    d.format = RHI_FMT_RGB16F; d.width = d.height = (uint32_t)size; d.mip_levels = (uint32_t)levels; d.cube = 1;
    d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR; d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP;
    d.sampler.mip_mode = mips ? RHI_MIP_LINEAR : RHI_MIP_NONE;
    rhi_texture *t = rhi_texture_create(&d);
    if (mips) rhi_texture_generate_mips(t);
    return t;
}

static int ibl_init(void) {
    Uint32 ibl_t0 = SDL_GetTicks();
    if (g_ibl.initialized)
        return 1;

    g_ibl.sh_irr  = g3d_shader_create(VS_CUBE, FS_IRRADIANCE);
    g_ibl.sh_pref = g3d_shader_create(VS_CUBE, FS_PREFILTER);
    g_ibl.sh_brdf = g3d_shader_create(VS_QUAD, FS_BRDF);
    if (!g_ibl.sh_irr || !g_ibl.sh_pref || !g_ibl.sh_brdf) {
        g3d_log(G3D_LOG_ERROR, "IBL shader compile failed\n");
        return 0;
    }

    g3d_log(G3D_LOG_DEBUG, "TIMING ibl.shaders=%ums\n", (unsigned)(SDL_GetTicks() - ibl_t0));
    { int c3[1] = {3}; g_ibl.cube_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, CUBE_VERTS, sizeof(CUBE_VERTS), 1, c3, &g_ibl.cube_vb); }
    { int c2[1] = {2}; g_ibl.quad_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, QUAD_VERTS, sizeof(QUAD_VERTS), 1, c2, &g_ibl.quad_vb); }

    g3d_log(G3D_LOG_DEBUG, "TIMING ibl.buffers=%ums\n", (unsigned)(SDL_GetTicks() - ibl_t0));
    g_ibl.env_tex = make_cubemap(ENV_SIZE, 1); g_ibl.env_cube = rhi_gl_texture_id(g_ibl.env_tex);
    g3d_log(G3D_LOG_DEBUG, "TIMING ibl.env_cube=%ums\n", (unsigned)(SDL_GetTicks() - ibl_t0));
    g_ibl.irr_tex = make_cubemap(IRR_SIZE, 0); g_ibl.irr_cube = rhi_gl_texture_id(g_ibl.irr_tex);
    g3d_log(G3D_LOG_DEBUG, "TIMING ibl.irr_cube=%ums\n", (unsigned)(SDL_GetTicks() - ibl_t0));
    g_ibl.pref_tex = make_cubemap(PREF_SIZE, 1); g_ibl.pref_cube = rhi_gl_texture_id(g_ibl.pref_tex);

    g3d_log(G3D_LOG_DEBUG, "TIMING ibl.pref_cube=%ums\n", (unsigned)(SDL_GetTicks() - ibl_t0));
    {
        rhi_target_desc bd = {0};
        bd.width = bd.height = BRDF_SIZE; bd.color_format = RHI_FMT_RG16F;
        bd.sampler.min_filter = bd.sampler.mag_filter = RHI_FILTER_LINEAR; bd.sampler.wrap_u = bd.sampler.wrap_v = RHI_WRAP_CLAMP;
        g_ibl.brdf_rt = rhi_target_create(&bd);
        g_ibl.brdf_lut = rhi_gl_texture_id(rhi_target_color(g_ibl.brdf_rt));
    }

    g3d_log(G3D_LOG_DEBUG, "TIMING ibl.brdf_tex=%ums\n", (unsigned)(SDL_GetTicks() - ibl_t0));
    g_ibl.rt = rhi_target_create_view();
    g_ibl.fbo = rhi_gl_target_fbo(g_ibl.rt);

    /* The BRDF LUT depends on nothing but the BRDF: bake it once. */
    GLint prev_fbo = 0, prev_vp[4];
    prev_fbo = (GLint)rhi_gl_target_current();
    rhi_get_viewport(prev_vp);
    rhi_target_bind(g_ibl.brdf_rt);
    rhi_viewport(0, 0, BRDF_SIZE, BRDF_SIZE);
    rhi_set_depth_test(0);
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_set_cull(RHI_CULL_NONE);
    g3d_shader_use(g_ibl.sh_brdf);
    rhi_draw(g_ibl.quad_geo, RHI_TOPO_TRIANGLES, 0, 6);
    rhi_geometry_unbind();
    rhi_gl_target_bind_raw((uint32_t)prev_fbo);
    rhi_viewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);

    g_ibl.initialized = 1;
    g3d_log(G3D_LOG_DEBUG, "TIMING ibl_init=%ums\n", (unsigned)(SDL_GetTicks() - ibl_t0));
    g3d_log(G3D_LOG_INFO, "IBL initialised (env %d², irradiance %d², prefilter %d² x%d mips, BRDF LUT %d²)\n",
           ENV_SIZE, IRR_SIZE, PREF_SIZE, PREF_MIPS, BRDF_SIZE);
    return 1;
}

/* The 6 cubemap face orientations (OpenGL convention). */
static void face_views(Mat4 out[6]) {
    Vec3 o = vec3_make(0.0f, 0.0f, 0.0f);
    out[0] = mat4_look_at(o, vec3_make( 1,  0,  0), vec3_make(0, -1,  0));
    out[1] = mat4_look_at(o, vec3_make(-1,  0,  0), vec3_make(0, -1,  0));
    out[2] = mat4_look_at(o, vec3_make( 0,  1,  0), vec3_make(0,  0,  1));
    out[3] = mat4_look_at(o, vec3_make( 0, -1,  0), vec3_make(0,  0, -1));
    out[4] = mat4_look_at(o, vec3_make( 0,  0,  1), vec3_make(0, -1,  0));
    out[5] = mat4_look_at(o, vec3_make( 0,  0, -1), vec3_make(0, -1,  0));
}

static void draw_cube(void) {
    rhi_draw(g_ibl.cube_geo, RHI_TOPO_TRIANGLES, 0, 36);
    rhi_geometry_unbind();
}

/* ---- Incremental bake -----------------------------------------------------------------------
   One full bake is ~43 render passes (6 sky faces, mipmaps, 6 irradiance faces, PREF_MIPS x 6
   prefilter faces): ~30 ms on the PS5, i.e. a visible hitch every time the day/night cycle makes the
   environment dirty. The bake is therefore a list of small steps that g3d_ibl_update() runs a few
   at a time (IBL_STEPS_PER_UPDATE), so the cost is spread over several frames. The very first bake (no
   usable IBL yet) still runs all at once. Desktop keeps the old behaviour: all steps in one call. */
#define IBL_STEPS (6 + 1 + 6 + PREF_MIPS * 6)
#ifdef __PROSPERO__
#  define IBL_STEPS_PER_UPDATE 6
#  define IBL_INTERVAL_MS 400
#else
#  define IBL_STEPS_PER_UPDATE IBL_STEPS
#  define IBL_INTERVAL_MS G3D_IBL_MIN_INTERVAL_MS
#endif
static int g_ibl_step = 0;            /* next step of a running bake; 0 = idle */
static int g_ibl_running = 0;

/* Returns 0 if the sky is not ready yet (the bake is abandoned and retried later). */
static int ibl_run_step(int s, const Mat4 *views, Mat4 proj) {
    if (s < 6) {                                         /* 1. sky -> environment cubemap */
        rhi_viewport(0, 0, ENV_SIZE, ENV_SIZE);
        rhi_target_attach(g_ibl.rt, g_ibl.env_tex, 0, (uint32_t)s);
        { float cc_[4]; g3d_renderer_get_clear_color(cc_); rhi_clear(RHI_CLEAR_COLOR, cc_[0], cc_[1], cc_[2], cc_[3]); }
        return g3d_sky_render_env(views[s], proj) ? 1 : 0;
    }
    s -= 6;
    rhi_set_depth_test(0);
    if (s == 0) {                                        /* env mips: the prefilter samples them */
        rhi_texture_generate_mips(g_ibl.env_tex);
        return 1;
    }
    s -= 1;
    if (s < 6) {                                         /* 2. diffuse irradiance */
        g3d_shader_use(g_ibl.sh_irr);
        g3d_shader_set_mat4(g_ibl.sh_irr, "uProjection", proj);
        rhi_texture_bind(g_ibl.env_tex, 0);
        g3d_shader_set_int(g_ibl.sh_irr, "uEnv", 0);
        rhi_viewport(0, 0, IRR_SIZE, IRR_SIZE);
        g3d_shader_set_mat4(g_ibl.sh_irr, "uViewRot", views[s]);
        rhi_target_attach(g_ibl.rt, g_ibl.irr_tex, 0, (uint32_t)s);
        { float cc_[4]; g3d_renderer_get_clear_color(cc_); rhi_clear(RHI_CLEAR_COLOR, cc_[0], cc_[1], cc_[2], cc_[3]); }
        draw_cube();
        return 1;
    }
    s -= 6;                                              /* 3. specular prefilter, (mip, face) */
    int mip = s / 6, f = s % 6;
    int msize = PREF_SIZE >> mip;
    if (msize < 1) msize = 1;
    g3d_shader_use(g_ibl.sh_pref);
    g3d_shader_set_mat4(g_ibl.sh_pref, "uProjection", proj);
    g3d_shader_set_float(g_ibl.sh_pref, "uEnvSize", (float)ENV_SIZE);
    rhi_texture_bind(g_ibl.env_tex, 0);
    g3d_shader_set_int(g_ibl.sh_pref, "uEnv", 0);
    rhi_viewport(0, 0, msize, msize);
    g3d_shader_set_float(g_ibl.sh_pref, "uRoughness", (float)mip / (float)(PREF_MIPS - 1));
    g3d_shader_set_mat4(g_ibl.sh_pref, "uViewRot", views[f]);
    rhi_target_attach(g_ibl.rt, g_ibl.pref_tex, (uint32_t)mip, (uint32_t)f);
    { float cc_[4]; g3d_renderer_get_clear_color(cc_); rhi_clear(RHI_CLEAR_COLOR, cc_[0], cc_[1], cc_[2], cc_[3]); }
    draw_cube();
    return 1;
}

#ifdef G3D_HAVE_VULKAN
void rhi_vk_debug_texel(const char *name, rhi_texture *t, uint32_t level, uint32_t layer);
void rhi_vk_debug_clear_test(rhi_texture *t, uint32_t layer);
#endif
void g3d_ibl_update(void) {
#ifdef G3D_HAVE_VULKAN
    {   static int f = 0, on = -1; if (on < 0) on = getenv("G3D_IBL_DEBUG") != NULL;
        if (on && g_ibl.env_tex && ++f == 400) {
            for (int fc = 0; fc < 6; fc += 3) { rhi_vk_debug_texel("env", g_ibl.env_tex, 0, fc); rhi_vk_debug_texel("env", g_ibl.env_tex, 2, fc);
                rhi_vk_debug_texel("irr", g_ibl.irr_tex, 0, fc); rhi_vk_debug_texel("pref", g_ibl.pref_tex, 0, fc); rhi_vk_debug_texel("pref", g_ibl.pref_tex, 2, fc); }
            if (g_ibl.brdf_rt) rhi_vk_debug_texel("brdf(2D, RG16F)", rhi_target_color(g_ibl.brdf_rt), 0, 0);
            rhi_vk_debug_clear_test(g_ibl.env_tex, 1); rhi_vk_debug_texel("env after clearing to 1,2,3,4", g_ibl.env_tex, 0, 1);
            fprintf(stderr, "IBL-TEXEL ready=%d dirty=%d enabled=%d\n", g_ibl.ready, g_ibl.dirty, g_ibl.enabled);
        } }
#endif
    if (!g_ibl.enabled || !g_ibl.dirty)
        return;
    if (!ibl_init())
        return;

    /* RITMO MAXIMO (see the interval note below): not more than one bake per IBL_INTERVAL_MS. A bake
       that is already running keeps going every frame until its steps are done. */
    if (!g_ibl_running) {
        static unsigned int last_ms = 0;
        unsigned int now = SDL_GetTicks();
        if (last_ms != 0 && g_ibl.ready && (now - last_ms) < IBL_INTERVAL_MS)
            return;              /* still dirty: it will be redone as soon as it is due */
        last_ms = now;
        g_ibl_running = 1;
        g_ibl_step = 0;
    }

    GLint prev_fbo = 0, prev_vp[4];
    prev_fbo = (GLint)rhi_gl_target_current();
    rhi_get_viewport(prev_vp);

    Mat4 views[6];
    face_views(views);
    Mat4 proj = mat4_perspective(90.0f, 1.0f, 0.1f, 10.0f);

    rhi_target_bind(g_ibl.rt);
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_set_cull(RHI_CULL_NONE);

    int budget = g_ibl.ready ? IBL_STEPS_PER_UPDATE : IBL_STEPS;   /* first bake: all at once */
    int sky_ok = 1;
    while (budget-- > 0 && g_ibl_step < IBL_STEPS) {
        if (!ibl_run_step(g_ibl_step, views, proj)) { sky_ok = 0; break; }
        g_ibl_step++;
    }

    rhi_gl_target_bind_raw((uint32_t)prev_fbo);
    rhi_viewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    rhi_set_depth_test(1);

    {   static int avisos = 0;   /* G3D_HITCH: how many times it is baked, and whether it gives up */
        static int on = -1; if (on < 0) on = getenv("G3D_HITCH") != NULL;
        if (on && avisos < 40) { avisos++; fprintf(stderr, "G3D-IBL: step %d/%d ready=%d sky=%d\n", g_ibl_step, IBL_STEPS, g_ibl.ready, sky_ok); } }
    if (!sky_ok) {               /* the sky isn't up yet: stay dirty and retry later */
        g_ibl_running = 0; g_ibl_step = 0;
        return;
    }
    if (g_ibl_step >= IBL_STEPS) {
        g_ibl_running = 0; g_ibl_step = 0;
        g_ibl.dirty = 0;
        g_ibl.ready = 1;
    }
}

int g3d_ibl_bind(int unit_irradiance, int unit_prefilter, int unit_brdf) {
    if (!g_ibl.enabled || !g_ibl.ready)
        return 0;
    rhi_texture_bind(g_ibl.irr_tex, unit_irradiance);
    rhi_texture_bind(g_ibl.pref_tex, unit_prefilter);
    rhi_texture_bind(rhi_target_color(g_ibl.brdf_rt), unit_brdf);
    return 1;
}

void g3d_ibl_shutdown(void) {
    if (!g_ibl.initialized)
        return;
    rhi_texture_destroy(g_ibl.env_tex); rhi_texture_destroy(g_ibl.irr_tex); rhi_texture_destroy(g_ibl.pref_tex);
    rhi_target_destroy(g_ibl.brdf_rt); rhi_target_destroy(g_ibl.rt);
    rhi_geometry_destroy(g_ibl.cube_geo); rhi_buffer_destroy(g_ibl.cube_vb);
    rhi_geometry_destroy(g_ibl.quad_geo); rhi_buffer_destroy(g_ibl.quad_vb);
    if (g_ibl.sh_irr)  g3d_shader_free(g_ibl.sh_irr);
    if (g_ibl.sh_pref) g3d_shader_free(g_ibl.sh_pref);
    if (g_ibl.sh_brdf) g3d_shader_free(g_ibl.sh_brdf);
    g_ibl.initialized = 0;
    g_ibl.ready = 0;
}

#else  /* VITA: no IBL (kept as the flat-ambient fallback) */

void g3d_ibl_update(void) {}
int  g3d_ibl_bind(int a, int b, int c) { (void)a; (void)b; (void)c; return 0; }
void g3d_ibl_shutdown(void) {}

#endif
