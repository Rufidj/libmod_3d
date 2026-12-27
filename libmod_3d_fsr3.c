/*
 * libmod_3d_fsr3.c - AMD FSR 3.1 (reescalado temporal) sobre el RHI. Ver libmod_3d_fsr3.h.
 *
 * Es el host de FidelityFX (ffx_fsr3upscaler.cpp del SDK v1.1.4) reducido a lo que usa el motor: mismos recursos, mismas
 * limpiezas y el mismo orden de pasadas, con constantes y enlaces resueltos aqui. Diferencias:
 *   - profundidad de OpenGL (ndc z en [-1, 1] guardada en [0, 1]): los factores de profundidad->distancia salen de la
 *     proyeccion de la camara en vez de near/far con la formula de D3D;
 *   - las imagenes de 8 bits de AMD (acumulacion, bloqueos, mascaras) son de 16 bits flotantes (GL no ofrece r8 de escritura
 *     en todos los drivers y el RHI no las tiene);
 *   - Lanczos aproximado (sin tabla) y sin mascara reactiva ni de transparencia (por ahora valen 0).
 */
#include "libmod_3d_fsr3.h"
#include "libmod_3d_log.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_rhi.h"
#include "libmod_3d_glcaps.h"
#include "libmod_3d_fsr3_shaders.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

enum {
    T_DILATED_MV, T_DILATED_DEPTH, T_RECON_DEPTH, T_LUMA_1, T_LUMA_2, T_INTERMEDIATE, T_ACC_1, T_ACC_2,
    T_LUMA_HIST_1, T_LUMA_HIST_2, T_DILATED_REACTIVE, T_SHADING_CHANGE, T_SPD_MIPS, T_FARTHEST_MIP1,
    T_UPSCALED_1, T_UPSCALED_2, T_NEW_LOCKS, T_OUTPUT, T_SPD_ATOMIC, T_FRAME_INFO, T_EXPOSURE, T_ZERO,
    T_COUNT
};

static struct {
    int on; float scale, sharpness;
    int reset_req;
    int failed;
    G3DShaderProgram *pass[G3D_FSR3_PASS_COUNT];
    G3DShaderProgram *clr_f[4], *clr_u;   /* limpieza de imagenes: r16f, rg16f, rgba16f/rgba32f, r32f / r32ui */
    rhi_texture *t[T_COUNT];
    int spd_levels;
    int rw, rh, ow, oh;                   /* tamanos con los que se crearon los recursos */
    int prw, prh, pow_, poh;              /* los del fotograma anterior */
    unsigned int frame;                   /* recursos par/impar */
    float frame_index, phase_count;
    float jx, jy, pjx, pjy;
    int first;
    /* lo enlazado en la pasada en curso */
    rhi_texture *color, *depth, *motion;
} F = { 0, 0.67f, 0.0f, 1 };

void g3d_fsr3_set(int on, float scale, float sharpness) {
    int o = on ? 1 : 0;
    if (o != F.on) F.reset_req = 1;
    F.on = o;
    if (scale > 0.0f) F.scale = scale < 0.25f ? 0.25f : (scale > 1.0f ? 1.0f : scale);
    F.sharpness = sharpness < 0.0f ? 0.0f : (sharpness > 1.0f ? 1.0f : sharpness);
}
int g3d_fsr3_enabled(void) {
    static int env = -1;
    if (env < 0) { const char *e = getenv("G3D_FSR3"); env = e ? (atoi(e) ? 1 : 0) : -2; if (env == 1) F.on = 1; }
    if (env == 0) return 0;
    return F.on && !F.failed && g3d_glcaps()->compute;
}
float g3d_fsr3_scale(void) {
    static int env = -1; static float es = 0.0f;
    if (env < 0) { const char *e = getenv("G3D_FSR3_SCALE"); env = e != NULL; if (e) es = (float)atof(e); }
    return (env && es > 0.0f) ? es : F.scale;
}
void g3d_fsr3_reset(void) { F.reset_req = 1; }

int g3d_fsr3_jitter_phases(int render_w, int display_w) {
    if (render_w <= 0) return 8;
    float r = (float)display_w / (float)render_w;
    int n = (int)(8.0f * r * r);
    return n < 8 ? 8 : n;
}

/* ---- recursos ---- */
static rhi_texture *mk(rhi_format f, int w, int h, int levels, int nearest) {
    rhi_texture_desc d = { 0 };
    d.format = f; d.width = (uint32_t)(w > 0 ? w : 1); d.height = (uint32_t)(h > 0 ? h : 1); d.mip_levels = (uint32_t)levels;
    d.sampler.min_filter = d.sampler.mag_filter = nearest ? RHI_FILTER_NEAREST : RHI_FILTER_LINEAR;
    d.sampler.mip_mode = levels > 1 ? RHI_MIP_LINEAR : RHI_MIP_NONE;
    d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP;
    d.storage = 1;
    return rhi_texture_create(&d);
}
static void free_resources(void) {
    for (int i = 0; i < T_COUNT; i++) { if (F.t[i]) rhi_texture_destroy(F.t[i]); F.t[i] = NULL; }
    F.rw = F.rh = F.ow = F.oh = 0;
}
static int ensure_resources(int rw, int rh, int ow, int oh) {
    if (F.t[0] && rw == F.rw && rh == F.rh && ow == F.ow && oh == F.oh) return 1;
    free_resources();
    int hw = (rw + 1) / 2, hh = (rh + 1) / 2;
    int m = hw > hh ? hw : hh, lv = 1; while (m > 1) { m >>= 1; lv++; }
    F.spd_levels = lv;
    F.t[T_DILATED_MV] = mk(RHI_FMT_RG16F, rw, rh, 1, 0);
    F.t[T_DILATED_DEPTH] = mk(RHI_FMT_R32F, rw, rh, 1, 0);
    F.t[T_RECON_DEPTH] = mk(RHI_FMT_R32UI, rw, rh, 1, 1);
    F.t[T_LUMA_1] = mk(RHI_FMT_R16F, rw, rh, 1, 0);
    F.t[T_LUMA_2] = mk(RHI_FMT_R16F, rw, rh, 1, 0);
    F.t[T_INTERMEDIATE] = mk(RHI_FMT_R16F, rw, rh, 1, 0);
    F.t[T_ACC_1] = mk(RHI_FMT_R16F, rw, rh, 1, 0);
    F.t[T_ACC_2] = mk(RHI_FMT_R16F, rw, rh, 1, 0);
    F.t[T_LUMA_HIST_1] = mk(RHI_FMT_RGBA16F, rw, rh, 1, 0);
    F.t[T_LUMA_HIST_2] = mk(RHI_FMT_RGBA16F, rw, rh, 1, 0);
    F.t[T_DILATED_REACTIVE] = mk(RHI_FMT_RGBA16F, rw, rh, 1, 0);
    F.t[T_SHADING_CHANGE] = mk(RHI_FMT_R16F, hw, hh, 1, 0);
    F.t[T_SPD_MIPS] = mk(RHI_FMT_RG16F, hw, hh, lv, 0);
    F.t[T_FARTHEST_MIP1] = mk(RHI_FMT_R16F, hw, hh, 1, 0);
    F.t[T_UPSCALED_1] = mk(RHI_FMT_RGBA16F, ow, oh, 1, 0);
    F.t[T_UPSCALED_2] = mk(RHI_FMT_RGBA16F, ow, oh, 1, 0);
    F.t[T_NEW_LOCKS] = mk(RHI_FMT_R16F, ow, oh, 1, 0);
    F.t[T_OUTPUT] = mk(RHI_FMT_RGBA16F, ow, oh, 1, 0);
    F.t[T_SPD_ATOMIC] = mk(RHI_FMT_R32UI, 1, 1, 1, 1);
    F.t[T_FRAME_INFO] = mk(RHI_FMT_RGBA32F, 1, 1, 1, 1);
    F.t[T_EXPOSURE] = mk(RHI_FMT_RGBA32F, 1, 1, 1, 1);
    F.t[T_ZERO] = mk(RHI_FMT_R16F, 1, 1, 1, 1);
    for (int i = 0; i < T_COUNT; i++) if (!F.t[i]) { g3d_log(G3D_LOG_ERROR, "FSR3: cannot create resource %d\n", i); free_resources(); return 0; }
    { const float e[4] = { 1.0f, 1.0f, 0.0f, 0.0f }; rhi_texture_update(F.t[T_EXPOSURE], 0, 0, 0, 0, 1, 1, e); }
    { const float z[1] = { 0.0f }; rhi_texture_update(F.t[T_ZERO], 0, 0, 0, 0, 1, 1, z); }
    F.rw = rw; F.rh = rh; F.ow = ow; F.oh = oh;
    F.first = 1;
    return 1;
}

/* ---- limpieza de imagenes (los "clear jobs" del host de AMD) ---- */
static const char *clr_src_fmt =
    "#version 430 core\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(%s, binding = 0) writeonly uniform %s img;\n"
    "uniform %s uV; uniform vec2 uSize;\n"
    "void main(){ ivec2 p = ivec2(gl_GlobalInvocationID.xy); if (p.x < int(uSize.x) && p.y < int(uSize.y)) imageStore(img, p, uV); }\n";
static G3DShaderProgram *clr_prog(const char *fmt, int uint_img) {
    char src[1024];
    snprintf(src, sizeof src, clr_src_fmt, fmt, uint_img ? "uimage2D" : "image2D", uint_img ? "uvec4" : "vec4");
    return g3d_shader_create_compute(src);
}
static void clear_tex(rhi_texture *t, int level, int w, int h, float v0, float v1, float v2, float v3) {
    rhi_format f = t == F.t[T_SPD_MIPS] ? RHI_FMT_RG16F : (t == F.t[T_FRAME_INFO] ? RHI_FMT_RGBA32F : RHI_FMT_R16F);
    if (t == F.t[T_RECON_DEPTH] || t == F.t[T_SPD_ATOMIC]) f = RHI_FMT_R32UI;
    else if (t == F.t[T_LUMA_HIST_1] || t == F.t[T_LUMA_HIST_2]) f = RHI_FMT_RGBA16F;
    G3DShaderProgram *p;
    switch (f) {
        case RHI_FMT_R32UI:   p = F.clr_u; break;
        case RHI_FMT_RG16F:   p = F.clr_f[1]; break;
        case RHI_FMT_RGBA16F: p = F.clr_f[2]; break;
        case RHI_FMT_RGBA32F: p = F.clr_f[3]; break;
        default:              p = F.clr_f[0]; break;
    }
    if (!p) return;
    g3d_shader_use(p);
    rhi_texture_bind_image(t, 0, RHI_ACCESS_WRITE, (uint32_t)level, 0);
    if (f == RHI_FMT_R32UI) {
        uint32_t u[4]; memcpy(&u[0], &v0, 4); memcpy(&u[1], &v1, 4); memcpy(&u[2], &v2, 4); memcpy(&u[3], &v3, 4);
        rhi_uniform_uvec4(p->rhi, "uV", u);
    } else rhi_uniform_vec4(p->rhi, "uV", v0, v1, v2, v3);
    rhi_uniform_vec2(p->rhi, "uSize", (float)w, (float)h);
    g3d_shader_dispatch(p, (w + 7) / 8, (h + 7) / 8, 1);
}

static int init_programs(void) {
    if (F.pass[0]) return 1;
    if (F.failed) return 0;
    for (int i = 0; i < G3D_FSR3_PASS_COUNT; i++) {
        F.pass[i] = g3d_shader_create_compute(g3d_fsr3_passes[i].src);
        if (!F.pass[i]) { g3d_log(G3D_LOG_WARN, "FSR3: pass %s does not compile: disabled\n", g3d_fsr3_passes[i].name); F.failed = 1; return 0; }
    }
    F.clr_f[0] = clr_prog("r16f", 0); F.clr_f[1] = clr_prog("rg16f", 0); F.clr_f[2] = clr_prog("rgba16f", 0); F.clr_f[3] = clr_prog("rgba32f", 0);
    F.clr_u = clr_prog("r32ui", 1);
    if (!F.clr_f[0] || !F.clr_f[1] || !F.clr_f[2] || !F.clr_f[3] || !F.clr_u) { F.failed = 1; return 0; }
    g3d_log(G3D_LOG_INFO, "FSR 3.1 ready (%d compute passes)\n", G3D_FSR3_PASS_COUNT);
    return 1;
}

/* recurso de AMD (nombre de la tabla generada) -> textura de este fotograma */
static rhi_texture *res(const char *n, int odd) {
#define IS(x) (!strcmp(n, x))
    if (IS("INPUT_COLOR")) return F.color;
    if (IS("INPUT_DEPTH")) return F.depth;
    if (IS("INPUT_MOTION_VECTORS")) return F.motion;
    if (IS("INPUT_EXPOSURE")) return F.t[T_EXPOSURE];
    if (IS("REACTIVE_MASK") || IS("TRANSPARENCY_AND_COMPOSITION_MASK") || IS("LANCZOS_LUT")) return F.t[T_ZERO];
    if (IS("DILATED_MOTION_VECTORS")) return F.t[T_DILATED_MV];
    if (IS("DILATED_DEPTH")) return F.t[T_DILATED_DEPTH];
    if (IS("RECONSTRUCTED_PREV_NEAREST_DEPTH")) return F.t[T_RECON_DEPTH];
    if (IS("CURRENT_LUMA")) return F.t[odd ? T_LUMA_2 : T_LUMA_1];
    if (IS("PREVIOUS_LUMA")) return F.t[odd ? T_LUMA_1 : T_LUMA_2];
    if (IS("FARTHEST_DEPTH") || IS("LUMA_INSTABILITY")) return F.t[T_INTERMEDIATE];
    if (IS("FARTHEST_DEPTH_MIP1")) return F.t[T_FARTHEST_MIP1];
    if (IS("SPD_MIPS") || !strncmp(n, "SPD_MIPS_LEVEL_", 15)) return F.t[T_SPD_MIPS];
    if (IS("SPD_GLOBAL_ATOMIC")) return F.t[T_SPD_ATOMIC];
    if (IS("FRAME_INFO")) return F.t[T_FRAME_INFO];
    if (IS("SHADING_CHANGE")) return F.t[T_SHADING_CHANGE];
    if (IS("DILATED_REACTIVE_MASKS")) return F.t[T_DILATED_REACTIVE];
    if (IS("NEW_LOCKS")) return F.t[T_NEW_LOCKS];
    if (IS("UPSCALED_OUTPUT")) return F.t[T_OUTPUT];
    return NULL;
#undef IS
}
/* SRV y UAV del mismo nombre con historial: se lee el del fotograma anterior y se escribe el otro */
static rhi_texture *res_srv(const char *n, int odd) {
    if (!strcmp(n, "ACCUMULATION")) return F.t[odd ? T_ACC_2 : T_ACC_1];
    if (!strcmp(n, "INTERNAL_UPSCALED")) return F.t[odd ? T_UPSCALED_2 : T_UPSCALED_1];
    if (!strcmp(n, "RCAS_INPUT")) return F.t[odd ? T_UPSCALED_1 : T_UPSCALED_2];
    if (!strcmp(n, "LUMA_HISTORY")) return F.t[odd ? T_LUMA_HIST_2 : T_LUMA_HIST_1];
    return res(n, odd);
}
static rhi_texture *res_uav(const char *n, int odd) {
    if (!strcmp(n, "ACCUMULATION")) return F.t[odd ? T_ACC_1 : T_ACC_2];
    if (!strcmp(n, "INTERNAL_UPSCALED")) return F.t[odd ? T_UPSCALED_1 : T_UPSCALED_2];
    if (!strcmp(n, "LUMA_HISTORY")) return F.t[odd ? T_LUMA_HIST_1 : T_LUMA_HIST_2];
    return res(n, odd);
}

typedef struct {
    float renderSize[2], prevRenderSize[2], upscaleSize[2], prevUpscaleSize[2], maxRenderSize[2], maxUpscaleSize[2];
    float devToView[4], jitter[2], prevJitter[2], mvScale[2], downscale[2], mvJitterCancel[2];
    float tanHalfFov, jitterSeqLen, dt, deltaPreExposure, viewToMeters, frameIndex;
    float velocityFactor, reactivenessScale, shadingChangeScale, accAddedPerFrame, minDisocclusionAcc;
    float spdMips, spdNumGroups, spdOffset[2], spdRenderSize[2];
    uint32_t rcas[4];
} Consts;

static void set_consts(G3DShaderProgram *p, const Consts *c) {
    rhi_program *r = p->rhi;
#define V2(n, a) rhi_uniform_vec2(r, "cbFSR3Upscaler_" n, (a)[0], (a)[1])
#define F1(n, v) rhi_uniform_float(r, "cbFSR3Upscaler_" n, v)
    V2("iRenderSize", c->renderSize); V2("iPreviousFrameRenderSize", c->prevRenderSize);
    V2("iUpscaleSize", c->upscaleSize); V2("iPreviousFrameUpscaleSize", c->prevUpscaleSize);
    V2("iMaxRenderSize", c->maxRenderSize); V2("iMaxUpscaleSize", c->maxUpscaleSize);
    rhi_uniform_vec4(r, "cbFSR3Upscaler_fDeviceToViewDepth", c->devToView[0], c->devToView[1], c->devToView[2], c->devToView[3]);
    V2("fJitter", c->jitter); V2("fPreviousFrameJitter", c->prevJitter);
    V2("fMotionVectorScale", c->mvScale); V2("fDownscaleFactor", c->downscale); V2("fMotionVectorJitterCancellation", c->mvJitterCancel);
    F1("fTanHalfFOV", c->tanHalfFov); F1("fJitterSequenceLength", c->jitterSeqLen); F1("fDeltaTime", c->dt);
    F1("fDeltaPreExposure", c->deltaPreExposure); F1("fViewSpaceToMetersFactor", c->viewToMeters); F1("fFrameIndex", c->frameIndex);
    F1("fVelocityFactor", c->velocityFactor); F1("fReactivenessScale", c->reactivenessScale); F1("fShadingChangeScale", c->shadingChangeScale);
    F1("fAccumulationAddedPerFrame", c->accAddedPerFrame); F1("fMinDisocclusionAccumulation", c->minDisocclusionAcc);
#undef V2
#undef F1
    if (rhi_program_uniform_location(r, "cbSPD_mips") >= 0) {
        rhi_uniform_float(r, "cbSPD_mips", c->spdMips); rhi_uniform_float(r, "cbSPD_numWorkGroups", c->spdNumGroups);
        rhi_uniform_vec2(r, "cbSPD_workGroupOffset", c->spdOffset[0], c->spdOffset[1]);
        rhi_uniform_vec2(r, "cbSPD_renderSize", c->spdRenderSize[0], c->spdRenderSize[1]);
    }
    if (rhi_program_uniform_location(r, "cbRCAS_rcasConfig") >= 0) rhi_uniform_uvec4(r, "cbRCAS_rcasConfig", c->rcas);
}

static void run_pass(int id, const Consts *c, int odd, int gx, int gy) {
    const G3DFsr3Pass *ps = &g3d_fsr3_passes[id];
    G3DShaderProgram *p = F.pass[id];
    g3d_shader_use(p);
    for (int i = 0; i < ps->ntex; i++) {
        rhi_texture *t = res_srv(ps->tex[i].res, odd);
        if (!t) t = F.t[T_ZERO];
        rhi_texture_bind(t, 8 + i);                       /* unidades 8.. : no pisar las que el renderer usa para la escena */
        rhi_uniform_int(p->rhi, ps->tex[i].glsl, 8 + i);
    }
    for (int i = 0; i < ps->nimg; i++) {
        rhi_texture *t = res_uav(ps->img[i].res, odd);
        rhi_texture_bind_image(t, ps->img[i].unit, RHI_ACCESS_READ_WRITE, (uint32_t)ps->img[i].level, 0);
    }
    set_consts(p, c);
    g3d_shader_dispatch(p, gx, gy, 1);
    g3d_shader_image_barrier();
}

/* RCAS (FSR 1): nitidez en paradas -> constantes empaquetadas */
static uint16_t f32_to_f16(float f) {
    union { float f; uint32_t u; } v = { f }; uint32_t s = (v.u >> 16) & 0x8000, e = (v.u >> 23) & 0xff, m = v.u & 0x7fffff;
    if (e == 0xff) return (uint16_t)(s | 0x7c00 | (m ? 0x200 : 0));
    int ne = (int)e - 127 + 15;
    if (ne >= 31) return (uint16_t)(s | 0x7c00);
    if (ne <= 0) { if (ne < -10) return (uint16_t)s; m |= 0x800000; return (uint16_t)(s | (m >> (14 - ne))); }
    return (uint16_t)(s | ((uint32_t)ne << 10) | (m >> 13));
}

void *g3d_fsr3_dispatch(void *color, void *depth, void *motion, int rw, int rh, int ow, int oh,
                        Mat4 proj, float jx, float jy, float dt, int reset) {
    if (!g3d_fsr3_enabled() || !color || !depth || !motion || rw <= 0 || rh <= 0 || ow <= 0 || oh <= 0) return NULL;
    if (!init_programs()) return NULL;
    if (!ensure_resources(rw, rh, ow, oh)) return NULL;
    F.color = (rhi_texture *)color; F.depth = (rhi_texture *)depth; F.motion = (rhi_texture *)motion;
    int odd = (int)(F.frame & 1);
    int resetAcc = reset || F.reset_req || F.first;
    F.reset_req = 0;

    Consts c; memset(&c, 0, sizeof c);
    F.pjx = F.jx; F.pjy = F.jy; F.jx = jx; F.jy = jy;
    c.renderSize[0] = (float)rw; c.renderSize[1] = (float)rh;
    c.prevRenderSize[0] = (float)(F.prw ? F.prw : rw); c.prevRenderSize[1] = (float)(F.prh ? F.prh : rh);
    c.upscaleSize[0] = (float)ow; c.upscaleSize[1] = (float)oh;
    c.prevUpscaleSize[0] = (float)(F.pow_ ? F.pow_ : ow); c.prevUpscaleSize[1] = (float)(F.poh ? F.poh : oh);
    c.maxRenderSize[0] = (float)rw; c.maxRenderSize[1] = (float)rh; c.maxUpscaleSize[0] = (float)ow; c.maxUpscaleSize[1] = (float)oh;
    /* distancia = [1] / (d - [0]) con d la profundidad guardada [0,1] de una proyeccion de OpenGL:
       ndc = 2d - 1, distancia = m14 / (ndc + m10) -> [0] = (1 - m10) / 2, [1] = m14 / 2 */
    c.devToView[0] = (1.0f - proj.m[10]) * 0.5f;
    c.devToView[1] = proj.m[14] * 0.5f;
    if (proj.m[11] == 0.0f) { c.devToView[0] = -1e6f; c.devToView[1] = 1e6f; }   /* ortografica: distancia casi constante */
    c.devToView[2] = proj.m[0] != 0.0f ? 1.0f / fabsf(proj.m[0]) : 1.0f;
    c.devToView[3] = proj.m[5] != 0.0f ? 1.0f / fabsf(proj.m[5]) : 1.0f;
    c.jitter[0] = F.jx; c.jitter[1] = F.jy; c.prevJitter[0] = F.pjx; c.prevJitter[1] = F.pjy;
    c.mvScale[0] = 1.0f; c.mvScale[1] = 1.0f;                     /* los vectores ya vienen en UV */
    c.downscale[0] = (float)rw / (float)ow; c.downscale[1] = (float)rh / (float)oh;
    c.tanHalfFov = c.devToView[2];                                 /* tan(fov horizontal / 2) = 1 / m0 */
    int phases = g3d_fsr3_jitter_phases(rw, ow);
    if (resetAcc || F.phase_count == 0.0f) F.phase_count = (float)phases;
    else if ((float)phases > F.phase_count) F.phase_count += 1.0f;
    else if ((float)phases < F.phase_count) F.phase_count -= 1.0f;
    c.jitterSeqLen = F.phase_count;
    c.dt = dt < 0.0f ? 0.0f : (dt > 1.0f ? 1.0f : dt);
    c.deltaPreExposure = 1.0f; c.viewToMeters = 1.0f;
    F.frame_index = resetAcc ? 0.0f : F.frame_index + 1.0f;
    c.frameIndex = F.frame_index;
    c.velocityFactor = 1.0f; c.reactivenessScale = 1.0f; c.shadingChangeScale = 1.0f;
    c.accAddedPerFrame = 1.0f / 3.0f; c.minDisocclusionAcc = -1.0f / 3.0f;
    /* SPD de la piramide de luma: teselas de 64x64 del render */
    int sgx = (rw - 1) / 64 + 1, sgy = (rh - 1) / 64 + 1;
    { int r = rw > rh ? rw : rh; float l = floorf(log2f((float)r)); c.spdMips = l < 12.0f ? l : 12.0f; }
    c.spdNumGroups = (float)(sgx * sgy); c.spdRenderSize[0] = (float)rw; c.spdRenderSize[1] = (float)rh;
    {   float sh = (-2.0f * F.sharpness) + 2.0f; float s = exp2f(-sh); uint32_t u; memcpy(&u, &s, 4);
        uint16_t h = f32_to_f16(s); c.rcas[0] = u; c.rcas[1] = (uint32_t)h | ((uint32_t)h << 16); }

    rhi_set_depth_test(0); rhi_set_blend(RHI_BLEND_NONE);
    int hw = (rw + 1) / 2, hh = (rh + 1) / 2;
    if (F.first) {
        clear_tex(F.t[T_ACC_1], 0, rw, rh, 0, 0, 0, 0); clear_tex(F.t[T_ACC_2], 0, rw, rh, 0, 0, 0, 0);
        clear_tex(F.t[T_LUMA_1], 0, rw, rh, 0, 0, 0, 0); clear_tex(F.t[T_LUMA_2], 0, rw, rh, 0, 0, 0, 0);
        F.first = 0;
    }
    if (resetAcc) {
        clear_tex(res_srv("ACCUMULATION", odd), 0, rw, rh, 0, 0, 0, 0);
        for (int l = 0, w = hw, h = hh; l < F.spd_levels; l++, w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1) clear_tex(F.t[T_SPD_MIPS], l, w, h, 0, 0, 0, 0);
        clear_tex(F.t[T_FRAME_INFO], 0, 1, 1, -1.0f, 1.0f, 0.0f, 0.0f);
    }
    clear_tex(F.t[T_RECON_DEPTH], 0, rw, rh, 1.0f, 1.0f, 1.0f, 1.0f);    /* bits de 1.0f: la profundidad mas lejana */
    clear_tex(F.t[T_SPD_ATOMIC], 0, 1, 1, 0, 0, 0, 0);
    for (int l = 0, w = hw, h = hh; l < F.spd_levels; l++, w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1) clear_tex(F.t[T_SPD_MIPS], l, w, h, 0, 0, 0, 0);
    g3d_shader_image_barrier();

    int sx = (rw + 7) / 8, sy = (rh + 7) / 8, dx = (ow + 7) / 8, dy = (oh + 7) / 8;
    run_pass(G3D_FSR3_PREPARE_INPUTS, &c, odd, sx, sy);
    run_pass(G3D_FSR3_LUMA_PYRAMID, &c, odd, sgx, sgy);
    run_pass(G3D_FSR3_SHADING_CHANGE_PYRAMID, &c, odd, sgx, sgy);
    run_pass(G3D_FSR3_SHADING_CHANGE, &c, odd, ((int)(rw * 0.5f) + 7) / 8, ((int)(rh * 0.5f) + 7) / 8);
    run_pass(G3D_FSR3_PREPARE_REACTIVITY, &c, odd, sx, sy);
    run_pass(G3D_FSR3_LUMA_INSTABILITY, &c, odd, sx, sy);
    int sharpen = F.sharpness > 0.0f;
    run_pass(sharpen ? G3D_FSR3_ACCUMULATE_SHARPEN : G3D_FSR3_ACCUMULATE, &c, odd, dx, dy);
    rhi_texture *out = F.t[T_OUTPUT];
    if (sharpen) run_pass(G3D_FSR3_RCAS, &c, odd, (ow + 15) / 16, (oh + 15) / 16);

    F.prw = rw; F.prh = rh; F.pow_ = ow; F.poh = oh;
    F.frame++;
    return out;
}

void g3d_fsr3_shutdown(void) {
    free_resources();
    for (int i = 0; i < G3D_FSR3_PASS_COUNT; i++) { if (F.pass[i]) g3d_shader_free(F.pass[i]); F.pass[i] = NULL; }
    for (int i = 0; i < 4; i++) { if (F.clr_f[i]) g3d_shader_free(F.clr_f[i]); F.clr_f[i] = NULL; }
    if (F.clr_u) { g3d_shader_free(F.clr_u); F.clr_u = NULL; }
    F.failed = 0; F.frame = 0; F.frame_index = 0.0f; F.phase_count = 0.0f; F.prw = F.prh = F.pow_ = F.poh = 0;
}
