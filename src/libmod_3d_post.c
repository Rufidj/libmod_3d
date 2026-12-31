/*
 * libmod_3d_post.c - Automatic exposure, color grading and lens effects (see libmod_3d_post.h).
 *
 * Exposure: the HDR image is reduced to 64x64 storing (weight * log2 luminance, weight), with more weight at the center;
 * then it is averaged in 4x4 blocks down to 1x1 (64 -> 16 -> 4 -> 1). The log average adapts over time in a ping-pong
 * 1x1 texture: adapting to light is faster than to darkness, like the eye.
 *
 * LUT: stored as a 2D strip (N slices of N x N side by side) and interpolated between two slices in the shader, so the
 * RHI needs no 3D textures.
 */
#include "libmod_3d_post.h"
#include "libmod_3d_log.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_rhi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifndef VITA
#include <SDL2/SDL.h>
#include "SDL2/SDL_image.h"
#endif

#define AE_SIZE 64

static struct {
    int ae_on; float ae_comp, ae_speed, ae_min, ae_max;
    float temp, tint, contrast, sat;
    float vignette, grain, chroma;
    rhi_texture *lut; int lut_n; float lut_strength;
    rhi_target *lum[4];            /* 64, 16, 4, 1 */
    rhi_target *adapt[2]; int cur, have;
    G3DShaderProgram *lum_sh, *down_sh, *adapt_sh;
    unsigned int t_prev;
    int failed;
    float time;
    int le_on; float le_shadow, le_highlight;      /* local exposure: how much of the brightness difference between zones stays */
    int bal_on; float bal_sh[3], bal_hi[3], vibrance;
} P = { 0, 0.0f, 0.0f, -4.0f, 4.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, NULL, 0, 1.0f };

void g3d_post_set_auto_exposure(int on, float comp_ev, float speed) {
    if (on && !P.ae_on) P.have = 0;              /* starts already adapted, without a fade from black */
    P.ae_on = on ? 1 : 0;
    P.ae_comp = comp_ev;
    P.ae_speed = speed > 0.0f ? speed : 0.0f;
}
void g3d_post_set_exposure_range(float min_ev, float max_ev) {
    if (min_ev > max_ev) { float t = min_ev; min_ev = max_ev; max_ev = t; }
    P.ae_min = min_ev; P.ae_max = max_ev;
}
void g3d_post_set_grading(float temperature, float tint, float contrast, float saturation) {
    P.temp = temperature; P.tint = tint;
    P.contrast = contrast > 0.0f ? contrast : 0.0f;
    P.sat = saturation > 0.0f ? saturation : 0.0f;
}
/* Local exposure (as UE5): the brightness of each zone of the picture is pulled towards the average, keeping the detail
   inside it. shadow / highlight = how much of the difference stays in the dark / bright zones (1 = all, as without it;
   0.6 = the shade of a forest against the light reads, the sky does not burn). The zones come from the 64x64 of the
   automatic exposure, joined bilaterally (each pixel only takes the zones as bright as it): no halos on silhouettes. */
void g3d_post_set_local_exposure(int on, float shadow, float highlight) {
    if (on && !P.le_on && !P.ae_on) P.have = 0;
    P.le_on = on ? 1 : 0;
    P.le_shadow = shadow < 0.0f ? 0.0f : shadow > 1.0f ? 1.0f : shadow;
    P.le_highlight = highlight < 0.0f ? 0.0f : highlight > 1.0f ? 1.0f : highlight;
}
/* Color by tones: the shadows tinted towards one color and the highlights towards another, without changing the
   brightness (1,1,1 = no tint); vibrance -1..1 saturates the dull colors more than the already saturated ones. */
void g3d_post_set_color_balance(float sr, float sg, float sb, float hr, float hg, float hb, float vibrance) {
    P.bal_sh[0] = sr; P.bal_sh[1] = sg; P.bal_sh[2] = sb; P.bal_hi[0] = hr; P.bal_hi[1] = hg; P.bal_hi[2] = hb;
    P.vibrance = vibrance < -1.0f ? -1.0f : vibrance > 1.0f ? 1.0f : vibrance;
    P.bal_on = !(sr == 1.0f && sg == 1.0f && sb == 1.0f && hr == 1.0f && hg == 1.0f && hb == 1.0f && P.vibrance == 0.0f);
}
void g3d_post_set_lens(float vignette, float grain, float chromatic) {
    P.vignette = vignette < 0.0f ? 0.0f : vignette;
    P.grain = grain < 0.0f ? 0.0f : grain;
    P.chroma = chromatic < 0.0f ? 0.0f : chromatic;
}

/* ---- LUT ---- */
static void lut_free(void) { if (P.lut) rhi_texture_destroy(P.lut); P.lut = NULL; P.lut_n = 0; }

static rhi_texture *lut_make(rhi_format f, int n, const void *data) {
    rhi_texture_desc d = { f, (uint32_t)(n * n), (uint32_t)n, 1,
                           { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_NONE, RHI_WRAP_CLAMP, RHI_WRAP_CLAMP } };
    rhi_texture *t = rhi_texture_create(&d);
    if (t) rhi_texture_upload_level(t, 0, (uint32_t)(n * n), (uint32_t)n, data, 0);
    return t;
}

/* .cube: LUT_3D_SIZE N and N^3 lines "r g b" with red varying fastest. Stored in RGBA32F, as a strip. */
static int lut_load_cube(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256]; int n = 0, k = 0; float *px = NULL; float dmin[3] = { 0, 0, 0 }, dmax[3] = { 1, 1, 1 };
    while (fgets(line, sizeof line, f)) {
        char *s = line; while (*s == ' ' || *s == '\t') s++;
        if (*s == '#' || *s == '\n' || *s == '\r' || !*s) continue;
        if (!strncmp(s, "TITLE", 5) || !strncmp(s, "LUT_1D_SIZE", 11)) { if (s[4] != 'E') { n = -1; break; } continue; }
        if (!strncmp(s, "DOMAIN_MIN", 10)) { sscanf(s + 10, "%f %f %f", &dmin[0], &dmin[1], &dmin[2]); continue; }
        if (!strncmp(s, "DOMAIN_MAX", 10)) { sscanf(s + 10, "%f %f %f", &dmax[0], &dmax[1], &dmax[2]); continue; }
        if (!strncmp(s, "LUT_3D_SIZE", 11)) {
            n = atoi(s + 11);
            if (n < 2 || n > 128) { n = -1; break; }
            px = (float *)calloc((size_t)n * n * n * 4, sizeof(float));
            if (!px) { n = -1; break; }
            continue;
        }
        float r, g, b;
        if (n > 0 && px && k < n * n * n && sscanf(s, "%f %f %f", &r, &g, &b) == 3) {
            int x = k % n, y = (k / n) % n, z = k / (n * n);   /* r, g, b */
            float *o = &px[((size_t)y * n * n + (size_t)z * n + x) * 4];   /* slice = blue; inside: x = red, y = green */
            o[0] = (r - dmin[0]) / (dmax[0] - dmin[0]); o[1] = (g - dmin[1]) / (dmax[1] - dmin[1]); o[2] = (b - dmin[2]) / (dmax[2] - dmin[2]); o[3] = 1.0f;
            k++;
        }
    }
    fclose(f);
    if (n <= 0 || !px || k != n * n * n) { free(px); g3d_log(G3D_LOG_ERROR, "LUT .cube not valid: %s\n", path); return 0; }
    rhi_texture *t = lut_make(RHI_FMT_RGBA32F, n, px);
    free(px);
    if (!t) return 0;
    lut_free(); P.lut = t; P.lut_n = n;
    return 1;
}

/* PNG (or whatever SDL_image reads) as a strip: width = N*N, height = N; also vertical (width N, height N*N) */
static int lut_load_image(const char *path) {
#ifndef VITA
    SDL_Surface *s0 = IMG_Load(path);
    if (!s0) { g3d_log(G3D_LOG_ERROR, "cannot read LUT: %s\n", path); return 0; }
    SDL_Surface *s = SDL_ConvertSurfaceFormat(s0, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(s0);
    if (!s) return 0;
    int w = s->w, h = s->h, n = 0, vertical = 0;
    if (h > 1 && w == h * h) n = h;
    else if (w > 1 && h == w * w) { n = w; vertical = 1; }
    if (n < 2) { g3d_log(G3D_LOG_ERROR, "LUT of size %dx%d: expected N*N x N\n", w, h); SDL_FreeSurface(s); return 0; }
    unsigned char *px = (unsigned char *)malloc((size_t)n * n * n * 4);
    if (!px) { SDL_FreeSurface(s); return 0; }
    SDL_LockSurface(s);
    for (int z = 0; z < n; z++) for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
        int sx = vertical ? x : z * n + x, sy = vertical ? z * n + y : y;
        memcpy(&px[((size_t)y * n * n + (size_t)z * n + x) * 4], (unsigned char *)s->pixels + (size_t)sy * s->pitch + (size_t)sx * 4, 4);
    }
    SDL_UnlockSurface(s);
    SDL_FreeSurface(s);
    rhi_texture *t = lut_make(RHI_FMT_RGBA8, n, px);
    free(px);
    if (!t) return 0;
    lut_free(); P.lut = t; P.lut_n = n;
    return 1;
#else
    (void)path; return 0;
#endif
}

int g3d_post_set_lut(const char *path, float strength) {
    P.lut_strength = strength < 0.0f ? 0.0f : (strength > 1.0f ? 1.0f : strength);
    if (!path || !*path) { lut_free(); return 1; }
    size_t l = strlen(path);
    int ok = (l > 5 && (!strcmp(path + l - 5, ".cube") || !strcmp(path + l - 5, ".CUBE"))) ? lut_load_cube(path) : lut_load_image(path);
    if (ok) g3d_log(G3D_LOG_INFO, "color LUT %s (%d^3)\n", path, P.lut_n);
    return ok;
}

/* ---- Exposicion automatica ---- */
static const char *ae_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 p;\n"
    "out vec2 vUV;\n"
    "void main(){ vUV = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
/* 4 bilinear samples per 64x64 texel: they cover 8x8 pixels of a 512 image, plenty for an average */
static const char *ae_lum_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uHDR; uniform vec2 uStep; uniform float uPre;\n"
    "float L(vec2 uv){ vec3 c = pow(max(texture(uHDR, uv).rgb * uPre, vec3(0.0)), vec3(2.2)); return dot(c, vec3(0.2126, 0.7152, 0.0722)); }\n"
    "void main(){\n"
    "  float l = 0.25 * (L(vUV + uStep * vec2(-0.25, -0.25)) + L(vUV + uStep * vec2(0.25, -0.25)) + L(vUV + uStep * vec2(-0.25, 0.25)) + L(vUV + uStep * vec2(0.25, 0.25)));\n"
    "  vec2 d = vUV - 0.5; float w = 0.35 + exp(-dot(d, d) * 8.0);\n"      /* the center weighs about 4 times more than the corners */
    "  F = vec4(w * clamp(log2(max(l, 1e-5)), -16.0, 16.0), w, 0.0, 1.0); }\n";
static const char *ae_down_frag =
    "#version 330 core\n"
    "out vec4 F; uniform sampler2D uSrc; uniform int uN;\n"
    "void main(){ ivec2 b = ivec2(gl_FragCoord.xy) * uN; vec2 s = vec2(0.0);\n"
    "  for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) if (x < uN && y < uN) s += texelFetch(uSrc, b + ivec2(x, y), 0).rg;\n"
    "  F = vec4(s, 0.0, 1.0); }\n";
static const char *ae_adapt_frag =
    "#version 330 core\n"
    "out vec4 F; uniform sampler2D uAvg; uniform sampler2D uPrev; uniform vec3 uK;\n"   /* x = up, y = down, z = 1 without history */
    "void main(){ vec2 s = texelFetch(uAvg, ivec2(0), 0).rg; float cur = s.y > 0.0 ? s.x / s.y : -2.5;\n"
    "  float prev = texelFetch(uPrev, ivec2(0), 0).r;\n"
    "  float k = uK.z > 0.5 ? 1.0 : (cur > prev ? uK.x : uK.y);\n"
    "  F = vec4(mix(prev, cur, k), 0.0, 0.0, 1.0); }\n";

static rhi_target *ae_target(int size, rhi_format f) {
    rhi_target_desc td = { 0 };
    td.width = td.height = (uint32_t)size; td.color_format = f;
    td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_NEAREST; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
    return rhi_target_create(&td);
}

static int ae_init(void) {
    if (P.failed) return 0;
    if (P.lum_sh) return 1;
    P.lum_sh = g3d_shader_create(ae_vert, ae_lum_frag);
    P.down_sh = g3d_shader_create(ae_vert, ae_down_frag);
    P.adapt_sh = g3d_shader_create(ae_vert, ae_adapt_frag);
    int sz[4] = { AE_SIZE, AE_SIZE / 4, AE_SIZE / 16, 1 };
    for (int i = 0; i < 4; i++) P.lum[i] = ae_target(sz[i], RHI_FMT_RG16F);
    for (int i = 0; i < 2; i++) P.adapt[i] = ae_target(1, RHI_FMT_RGBA16F);
    if (!P.lum_sh || !P.down_sh || !P.adapt_sh || !P.lum[0] || !P.lum[1] || !P.lum[2] || !P.lum[3] || !P.adapt[0] || !P.adapt[1]) {
        g3d_log(G3D_LOG_WARN, "automatic exposure not available\n");
        P.failed = 1; return 0;
    }
    return 1;
}

/* Once per frame, before all the post-processing: the elapsed time (with the high resolution counter: at
   300 fps whole milliseconds would make the motion blur shake) */
static float post_dt = 1.0f / 60.0f;
void g3d_post_frame(void) {
#ifndef VITA
    static Uint64 prev = 0;
    Uint64 now = SDL_GetPerformanceCounter();
    float dt = prev ? (float)((double)(now - prev) / (double)SDL_GetPerformanceFrequency()) : 1.0f / 60.0f;
    prev = now;
#else
    float dt = 1.0f / 60.0f;
#endif
    if (dt > 0.25f) dt = 0.25f;
    if (dt < 1e-4f) dt = 1e-4f;
    post_dt = dt;
    P.time += dt;
}

void *g3d_post_exposure(void *hdr_tex, void *geo, int w, int h, float pre_exposure) {
    float dt = post_dt;
    if ((!P.ae_on && !P.le_on) || !hdr_tex || !geo || w <= 0 || h <= 0 || !ae_init()) return NULL;
    rhi_geometry *g = (rhi_geometry *)geo;
    rhi_set_depth_test(0); rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE);

    rhi_target_bind(P.lum[0]); rhi_viewport(0, 0, AE_SIZE, AE_SIZE);
    g3d_shader_use(P.lum_sh);
    rhi_texture_bind((rhi_texture *)hdr_tex, 0); g3d_shader_set_int(P.lum_sh, "uHDR", 0);
    g3d_shader_set_vec2(P.lum_sh, "uStep", 1.0f / AE_SIZE, 1.0f / AE_SIZE);
    g3d_shader_set_float(P.lum_sh, "uPre", pre_exposure);
    rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);

    g3d_shader_use(P.down_sh);
    int sz[4] = { AE_SIZE, AE_SIZE / 4, AE_SIZE / 16, 1 };
    for (int i = 1; i < 4; i++) {
        rhi_target_bind(P.lum[i]); rhi_viewport(0, 0, sz[i], sz[i]);
        rhi_texture_bind(rhi_target_color(P.lum[i - 1]), 0); g3d_shader_set_int(P.down_sh, "uSrc", 0);
        g3d_shader_set_int(P.down_sh, "uN", sz[i - 1] / sz[i]);
        rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
    }

    float sp = P.ae_speed > 0.0f ? P.ae_speed : 1.5f;
    float k_up = 1.0f - expf(-dt * sp * 2.0f), k_down = 1.0f - expf(-dt * sp);   /* adapts to light twice as fast */
    int dst = P.cur ^ 1;
    rhi_target_bind(P.adapt[dst]); rhi_viewport(0, 0, 1, 1);
    g3d_shader_use(P.adapt_sh);
    rhi_texture_bind(rhi_target_color(P.lum[3]), 0); g3d_shader_set_int(P.adapt_sh, "uAvg", 0);
    rhi_texture_bind(rhi_target_color(P.adapt[P.cur]), 1); g3d_shader_set_int(P.adapt_sh, "uPrev", 1);
    g3d_shader_set_vec3(P.adapt_sh, "uK", vec3_make(k_up, k_down, P.have ? 0.0f : 1.0f));
    rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();
    P.cur = dst; P.have = 1;
    return rhi_target_color(P.adapt[dst]);
#ifdef VITA
    (void)w; (void)h;
#endif
}

void g3d_post_bind(void *shader, void *exposure_tex, void *fallback_tex, int out_w, int out_h) {
    G3DShaderProgram *ts = (G3DShaderProgram *)shader;
    rhi_texture_bind(exposure_tex ? (rhi_texture *)exposure_tex : (rhi_texture *)fallback_tex, 3);
    g3d_shader_set_int(ts, "uExpTex", 3);
    g3d_shader_set_vec4(ts, "uAE", vec4_make(exposure_tex && P.ae_on ? 1.0f : 0.0f, P.ae_comp, P.ae_min, P.ae_max));
    int le = exposure_tex && P.le_on && P.lum[0];
    rhi_texture_bind(le ? rhi_target_color(P.lum[0]) : (rhi_texture *)fallback_tex, 5);
    g3d_shader_set_int(ts, "uLumTex", 5);
    g3d_shader_set_vec4(ts, "uLocal", vec4_make(le ? 1.0f : 0.0f, P.le_shadow, P.le_highlight, 0.0f));
    g3d_shader_set_vec4(ts, "uBalS", vec4_make(P.bal_sh[0], P.bal_sh[1], P.bal_sh[2], P.bal_on ? 1.0f : 0.0f));
    g3d_shader_set_vec4(ts, "uBalH", vec4_make(P.bal_hi[0], P.bal_hi[1], P.bal_hi[2], P.vibrance));
    g3d_shader_set_vec4(ts, "uGrade", vec4_make(P.temp, P.tint, P.contrast, P.sat));
    g3d_shader_set_vec4(ts, "uLens", vec4_make(P.vignette, P.grain, P.chroma, P.time));
    int lut = P.lut && P.lut_strength > 0.0f;
    rhi_texture_bind(lut ? P.lut : (rhi_texture *)fallback_tex, 4);
    g3d_shader_set_int(ts, "uLut", 4);
    g3d_shader_set_vec2(ts, "uLutP", lut ? (float)P.lut_n : 0.0f, P.lut_strength);
    g3d_shader_set_vec2(ts, "uOutSize", (float)(out_w > 0 ? out_w : 1), (float)(out_h > 0 ? out_h : 1));
}

/* ---- Depth of field and motion blur ---------------------------------------------------------------------- */
static struct {
    int dof_on; float focus, aperture, max_blur;
    int mb_on; float mb_strength;
    rhi_target *half[2], *full[2], *tile[2], *focus_rt[2], *tile4;   /* tile4: the velocity max in 4x4 blocks */
    int hw, hh, fw, fh, tw, th, fcur, fhave;
    G3DShaderProgram *pre_sh, *bokeh_sh, *tent_sh, *comb_sh, *af_sh, *tmax_sh, *nmax_sh, *mb_sh, *bmax_sh;
    int failed;
} D = { 0, 0.0f, 1.0f, 12.0f, 0, 0.5f };

void g3d_post_set_dof(int on, float focus_dist, float aperture, float max_blur) {
    if (on && !D.dof_on) D.fhave = 0;
    D.dof_on = on ? 1 : 0;
    D.focus = focus_dist;                               /* <= 0: autofocus (what is at the center) */
    D.aperture = aperture > 0.0f ? aperture : 0.0f;
    D.max_blur = max_blur > 0.0f ? max_blur : 12.0f;
}
void g3d_post_set_motion_blur(int on, float strength) {
    D.mb_on = on ? 1 : 0;
    D.mb_strength = strength > 0.0f ? strength : 0.0f;
}
int g3d_post_motion_blur_on(void) { return D.mb_on && D.mb_strength > 0.0f && !D.failed; }

#define POST_Z \
    "uniform sampler2D uDepth; uniform vec3 uZ;\n" \
    "float lin(vec2 uv){ float d = texture(uDepth, uv).r; return uZ.z > 0.5 ? uZ.y / (d * 2.0 - 1.0 + uZ.x) : d * 100.0; }\n"
#define POST_COC \
    "uniform vec4 uDof; uniform sampler2D uFocus;\n"      /* focus (<=0 automatic), aperture, maximum radius (half-res px) */ \
    "float coc(vec2 uv){ float f = uDof.x > 0.0 ? uDof.x : texelFetch(uFocus, ivec2(0), 0).r;\n" \
    "  return clamp((1.0 - f / max(lin(uv), 1e-3)) * uDof.y, -1.0, 1.0) * uDof.z; }\n"

/* autofocus: the distance at the center, adapted over time */
static const char *af_frag =
    "#version 330 core\n"
    "out vec4 F; uniform sampler2D uPrev; uniform vec2 uK;\n" POST_Z
    "void main(){ float z = lin(vec2(0.5));\n"   /* the closest of the central point, like a camera's focus */
    "  z = min(z, min(min(lin(vec2(0.49, 0.5)), lin(vec2(0.51, 0.5))), min(lin(vec2(0.5, 0.49)), lin(vec2(0.5, 0.51)))));\n"
    "  float p = texelFetch(uPrev, ivec2(0), 0).r; F = vec4(uK.y > 0.5 ? z : mix(p, z, uK.x), 0.0, 0.0, 1.0); }\n";
/* half resolution: color (weighted against fireflies) + the strongest blur of the 4 pixels */
static const char *pre_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uSrc; uniform vec2 uTexel;\n" POST_Z POST_COC
    "void main(){ vec3 c = vec3(0.0); float ws = 0.0, cmin = 1e9, cmax = -1e9;\n"
    "  for (int i = 0; i < 4; i++) { vec2 uv = vUV + uTexel * (vec2(float(i & 1), float(i >> 1)) - 0.5);\n"
    "    vec3 s = texture(uSrc, uv).rgb; float w = 1.0 / (1.0 + max(s.r, max(s.g, s.b))); c += s * w; ws += w;\n"
    "    float k = coc(uv); cmin = min(cmin, k); cmax = max(cmax, k); }\n"
    "  F = vec4(c / ws, cmax >= -cmin ? cmax : cmin); }\n";
/* bokeh: Vogel disc; background (only what is behind and whose blur reaches) and foreground separately */
static const char *bokeh_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uSrc; uniform vec2 uTexel; uniform float uMaxR;\n"
    "float W(float c, float r){ return clamp((c - r + 2.0) / 2.0, 0.0, 1.0); }\n"
    "void main(){ float c0 = texture(uSrc, vUV).a; vec3 bg = vec3(0.0), fg = vec3(0.0); float bw = 0.0, fw = 0.0;\n"
    "  for (int i = 0; i < 36; i++) { float r = sqrt((float(i) + 0.5) / 36.0) * uMaxR; float a = float(i) * 2.39996323;\n"
    "    vec2 o = r * vec2(cos(a), sin(a)); vec4 s = texture(uSrc, vUV + o * uTexel);\n"
    "    float b = W(max(0.0, min(s.a, c0)), r); bg += s.rgb * b; bw += b;\n"
    "    float f = W(-s.a, r); fg += s.rgb * f; fw += f; }\n"
    "  bg /= max(bw, 1e-4); fg /= max(fw, 1e-4); float a = clamp(fw * 3.14159265 / 36.0, 0.0, 1.0);\n"
    "  F = vec4(mix(bg, fg, a), a); }\n";
static const char *tent_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uSrc; uniform vec2 uTexel;\n"
    "void main(){ vec2 o = uTexel * 0.5; F = 0.25 * (texture(uSrc, vUV + vec2(-o.x, -o.y)) + texture(uSrc, vUV + vec2(o.x, -o.y)) + texture(uSrc, vUV + vec2(-o.x, o.y)) + texture(uSrc, vUV + o)); }\n";
static const char *comb_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uSrc; uniform sampler2D uDofTex;\n" POST_Z POST_COC
    "void main(){ vec3 c = texelFetch(uSrc, ivec2(gl_FragCoord.xy), 0).rgb; vec4 d = texture(uDofTex, vUV);\n"
    "  float s = smoothstep(0.1, 1.0, abs(coc(vUV)));\n"
    "  F = vec4(mix(c, d.rgb, s + d.a - s * d.a), 1.0); }\n";
/* motion blur (McGuire et al. 2012): maximum velocity per tile and per neighbourhood, and gathering with depth weights */
#define MB_VEL \
    "uniform sampler2D uMV; uniform vec2 uOut; uniform float uScale; uniform float uMaxR;\n" \
    "vec2 vel(vec2 uv){ vec2 v = texture(uMV, uv).rg * uOut * uScale; float l = length(v); return l > uMaxR ? v * (uMaxR / l) : v; }\n"
static const char *tmax_frag =
    "#version 330 core\n"
    "out vec4 F; uniform int uTS;\n" MB_VEL
    "void main(){ vec2 b = floor(gl_FragCoord.xy) * float(uTS); vec2 m = vec2(0.0); float ml = 0.0;\n"
    "  for (int y = 0; y < uTS; y++) for (int x = 0; x < uTS; x++) {\n"
    "    vec2 v = vel((b + vec2(float(x), float(y)) + 0.5) / uOut); float l = dot(v, v); if (l > ml) { ml = l; m = v; } }\n"
    "  F = vec4(m, 0.0, 1.0); }\n";
/* the 16x16 tiles from the 4x4 blocks: two short reductions instead of 256 reads in a row per tile (a tile pass has
   few pixels, and a long loop on each one left the GPU waiting) */
static const char *bmax_frag =
    "#version 330 core\n"
    "out vec4 F; uniform sampler2D uTile;\n"
    "void main(){ ivec2 b = ivec2(gl_FragCoord.xy) * 4; ivec2 n = textureSize(uTile, 0) - 1; vec2 m = vec2(0.0); float ml = 0.0;\n"
    "  for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { vec2 v = texelFetch(uTile, min(b + ivec2(x, y), n), 0).rg;\n"
    "    float l = dot(v, v); if (l > ml) { ml = l; m = v; } }\n"
    "  F = vec4(m, 0.0, 1.0); }\n";
static const char *nmax_frag =
    "#version 330 core\n"
    "out vec4 F; uniform sampler2D uTile;\n"
    "void main(){ ivec2 p = ivec2(gl_FragCoord.xy); ivec2 n = textureSize(uTile, 0) - 1; vec2 m = vec2(0.0); float ml = 0.0;\n"
    "  for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) { vec2 v = texelFetch(uTile, clamp(p + ivec2(x, y), ivec2(0), n), 0).rg;\n"
    "    float l = dot(v, v); if (l > ml) { ml = l; m = v; } }\n"
    "  F = vec4(m, 0.0, 1.0); }\n";
static const char *mb_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uSrc; uniform sampler2D uNeigh; uniform float uTime;\n" POST_Z MB_VEL
    "float cone(float d, float l){ return clamp(1.0 - d / l, 0.0, 1.0); }\n"
    "float cyl(float d, float l){ return 1.0 - smoothstep(0.95 * l, 1.05 * l, d); }\n"
    "void main(){ vec3 c = texelFetch(uSrc, ivec2(gl_FragCoord.xy), 0).rgb;\n"
    "  vec2 vn = texture(uNeigh, vUV).rg; float ln = length(vn);\n"
    "  if (ln < 0.5) { F = vec4(c, 1.0); return; }\n"
    "  vec2 vc = vel(vUV); float lc = max(length(vc), 0.5); float zc = lin(vUV); float S = 0.02 * zc + 0.01;\n"
    "  float j = fract(52.9829189 * fract(dot(gl_FragCoord.xy + uTime * 61.0, vec2(0.06711056, 0.00583715)))) - 0.5;\n"
    "  float ws = 1.0 / lc; vec3 acc = c * ws;\n"
    "  for (int i = 0; i < 16; i++) { float t = mix(-1.0, 1.0, (float(i) + 0.5 * j + 1.0) / 17.0); float d = abs(t) * ln;\n"
    "    vec2 uy = vUV + vn * t / uOut; float zy = lin(uy); float ly = max(length(vel(uy)), 0.5);\n"
    "    float f = clamp(1.0 - (zy - zc) / S, 0.0, 1.0), b = clamp(1.0 - (zc - zy) / S, 0.0, 1.0);\n"
    "    float w = f * cone(d, ly) + b * cone(d, lc) + cyl(d, ly) * cyl(d, lc) * 2.0;\n"
    "    acc += texture(uSrc, uy).rgb * w; ws += w; }\n"
    "  F = vec4(acc / ws, 1.0); }\n";

static rhi_target *post_rt(int w, int h, rhi_format f, int linear) {
    rhi_target_desc td = { 0 };
    td.width = (uint32_t)w; td.height = (uint32_t)h; td.color_format = f;
    td.sampler.min_filter = td.sampler.mag_filter = linear ? RHI_FILTER_LINEAR : RHI_FILTER_NEAREST;
    td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
    return rhi_target_create(&td);
}
static int fx_init(void) {
    if (D.failed) return 0;
    if (D.pre_sh) return 1;
    D.pre_sh = g3d_shader_create(ae_vert, pre_frag);   D.bokeh_sh = g3d_shader_create(ae_vert, bokeh_frag);
    D.tent_sh = g3d_shader_create(ae_vert, tent_frag); D.comb_sh = g3d_shader_create(ae_vert, comb_frag);
    D.af_sh = g3d_shader_create(ae_vert, af_frag);     D.tmax_sh = g3d_shader_create(ae_vert, tmax_frag);
    D.nmax_sh = g3d_shader_create(ae_vert, nmax_frag); D.mb_sh = g3d_shader_create(ae_vert, mb_frag);
    D.bmax_sh = g3d_shader_create(ae_vert, bmax_frag);
    for (int i = 0; i < 2; i++) D.focus_rt[i] = post_rt(1, 1, RHI_FMT_RGBA16F, 0);
    if (!D.pre_sh || !D.bokeh_sh || !D.tent_sh || !D.comb_sh || !D.af_sh || !D.tmax_sh || !D.nmax_sh || !D.mb_sh || !D.bmax_sh || !D.focus_rt[0] || !D.focus_rt[1]) {
        g3d_log(G3D_LOG_WARN, "depth of field / motion blur not available\n");
        D.failed = 1; return 0;
    }
    return 1;
}
static int fx_size(int w, int h) {
    if (w != D.fw || h != D.fh || !D.full[0]) {
        for (int i = 0; i < 2; i++) { if (D.full[i]) rhi_target_destroy(D.full[i]); if (D.half[i]) rhi_target_destroy(D.half[i]); if (D.tile[i]) rhi_target_destroy(D.tile[i]); D.full[i] = D.half[i] = D.tile[i] = NULL; }
        if (D.tile4) { rhi_target_destroy(D.tile4); D.tile4 = NULL; }
        D.fw = w; D.fh = h; D.hw = (w + 1) / 2; D.hh = (h + 1) / 2; D.tw = (w + 15) / 16; D.th = (h + 15) / 16;
        for (int i = 0; i < 2; i++) {
            D.full[i] = post_rt(w, h, RHI_FMT_RGBA16F, 1);
            D.half[i] = post_rt(D.hw, D.hh, RHI_FMT_RGBA16F, 1);
            D.tile[i] = post_rt(D.tw, D.th, RHI_FMT_RG16F, 0);
        }
        D.tile4 = post_rt(D.tw * 4, D.th * 4, RHI_FMT_RG16F, 0);
    }
    return D.full[0] && D.full[1] && D.half[0] && D.half[1] && D.tile[0] && D.tile[1] && D.tile4;
}
static void fx_pass(rhi_target *t, int w, int h, G3DShaderProgram *sh) {
    rhi_target_bind(t); rhi_viewport(0, 0, w, h); g3d_shader_use(sh);
}
static void fx_z(G3DShaderProgram *sh, rhi_texture *depth, int unit, const float z[3]) {
    rhi_texture_bind(depth, unit); g3d_shader_set_int(sh, "uDepth", unit);
    g3d_shader_set_vec3(sh, "uZ", vec3_make(z[0], z[1], z[2]));
}

void *g3d_post_dof_mb(void *hdr_tex, void *depth_tex, void *mv_tex, void *geo, int w, int h, float proj_m10, float proj_m14, int persp) {
    int dof = D.dof_on && D.aperture > 0.0f, mb = g3d_post_motion_blur_on() && mv_tex;
    if ((!dof && !mb) || !hdr_tex || !depth_tex || !geo || w <= 0 || h <= 0 || !fx_init() || !fx_size(w, h)) return hdr_tex;
    rhi_geometry *g = (rhi_geometry *)geo;
    rhi_texture *src = (rhi_texture *)hdr_tex, *depth = (rhi_texture *)depth_tex;
    const float z[3] = { proj_m10, proj_m14, persp ? 1.0f : 0.0f };
    int out = 0;
    rhi_set_depth_test(0); rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE);
    float scale_px = (float)h / 1080.0f;                 /* the radii are given for 1080p */

    if (dof) {
        rhi_texture *ftex = rhi_target_color(D.focus_rt[D.fcur]);
        if (D.focus <= 0.0f) {                            /* enfoque automatico, adaptado en ~0.25 s */
            int dst = D.fcur ^ 1;
            fx_pass(D.focus_rt[dst], 1, 1, D.af_sh);
            fx_z(D.af_sh, depth, 0, z);
            rhi_texture_bind(rhi_target_color(D.focus_rt[D.fcur]), 1); g3d_shader_set_int(D.af_sh, "uPrev", 1);
            g3d_shader_set_vec2(D.af_sh, "uK", 1.0f - expf(-post_dt * 8.0f), D.fhave ? 0.0f : 1.0f);
            rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
            D.fcur = dst; D.fhave = 1; ftex = rhi_target_color(D.focus_rt[dst]);
        }
        float maxr = D.max_blur * scale_px * 0.5f;        /* in half resolution pixels */
        if (maxr > 24.0f) maxr = 24.0f;
        Vec4 dp = vec4_make(D.focus, D.aperture, maxr, 0.0f);
        fx_pass(D.half[0], D.hw, D.hh, D.pre_sh);
        rhi_texture_bind(src, 0); g3d_shader_set_int(D.pre_sh, "uSrc", 0);
        fx_z(D.pre_sh, depth, 1, z);
        rhi_texture_bind(ftex, 2); g3d_shader_set_int(D.pre_sh, "uFocus", 2);
        g3d_shader_set_vec4(D.pre_sh, "uDof", dp);
        g3d_shader_set_vec2(D.pre_sh, "uTexel", 1.0f / (float)w, 1.0f / (float)h);
        rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
        fx_pass(D.half[1], D.hw, D.hh, D.bokeh_sh);
        rhi_texture_bind(rhi_target_color(D.half[0]), 0); g3d_shader_set_int(D.bokeh_sh, "uSrc", 0);
        g3d_shader_set_vec2(D.bokeh_sh, "uTexel", 1.0f / (float)D.hw, 1.0f / (float)D.hh);
        g3d_shader_set_float(D.bokeh_sh, "uMaxR", maxr);
        rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
        fx_pass(D.half[0], D.hw, D.hh, D.tent_sh);
        rhi_texture_bind(rhi_target_color(D.half[1]), 0); g3d_shader_set_int(D.tent_sh, "uSrc", 0);
        g3d_shader_set_vec2(D.tent_sh, "uTexel", 1.0f / (float)D.hw, 1.0f / (float)D.hh);
        rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
        fx_pass(D.full[0], w, h, D.comb_sh);
        rhi_texture_bind(src, 0); g3d_shader_set_int(D.comb_sh, "uSrc", 0);
        rhi_texture_bind(rhi_target_color(D.half[0]), 1); g3d_shader_set_int(D.comb_sh, "uDofTex", 1);
        fx_z(D.comb_sh, depth, 2, z);
        rhi_texture_bind(ftex, 3); g3d_shader_set_int(D.comb_sh, "uFocus", 3);
        g3d_shader_set_vec4(D.comb_sh, "uDof", dp);
        rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
        src = rhi_target_color(D.full[0]); out = 1;
    }
    if (mb) {
        /* the displacement of one frame at 60 fps times the strength (0.5 = 180 degree shutter); half = radius */
        float sc = 0.5f * D.mb_strength * (1.0f / 60.0f) / post_dt;
        float maxr = 32.0f * scale_px;
        rhi_texture *mv = (rhi_texture *)mv_tex;
        fx_pass(D.tile4, D.tw * 4, D.th * 4, D.tmax_sh);
        rhi_texture_bind(mv, 0); g3d_shader_set_int(D.tmax_sh, "uMV", 0);
        g3d_shader_set_vec2(D.tmax_sh, "uOut", (float)w, (float)h);
        g3d_shader_set_float(D.tmax_sh, "uScale", sc); g3d_shader_set_float(D.tmax_sh, "uMaxR", maxr);
        g3d_shader_set_int(D.tmax_sh, "uTS", 4);
        rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
        fx_pass(D.tile[0], D.tw, D.th, D.bmax_sh);
        rhi_texture_bind(rhi_target_color(D.tile4), 0); g3d_shader_set_int(D.bmax_sh, "uTile", 0);
        rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
        fx_pass(D.tile[1], D.tw, D.th, D.nmax_sh);
        rhi_texture_bind(rhi_target_color(D.tile[0]), 0); g3d_shader_set_int(D.nmax_sh, "uTile", 0);
        rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
        rhi_target *dst = out ? D.full[1] : D.full[0];
        fx_pass(dst, w, h, D.mb_sh);
        rhi_texture_bind(src, 0); g3d_shader_set_int(D.mb_sh, "uSrc", 0);
        rhi_texture_bind(rhi_target_color(D.tile[1]), 1); g3d_shader_set_int(D.mb_sh, "uNeigh", 1);
        fx_z(D.mb_sh, depth, 2, z);
        rhi_texture_bind(mv, 3); g3d_shader_set_int(D.mb_sh, "uMV", 3);
        g3d_shader_set_vec2(D.mb_sh, "uOut", (float)w, (float)h);
        g3d_shader_set_float(D.mb_sh, "uScale", sc); g3d_shader_set_float(D.mb_sh, "uMaxR", maxr);
        g3d_shader_set_float(D.mb_sh, "uTime", P.time);
        rhi_draw(g, RHI_TOPO_TRIANGLES, 0, 3);
        src = rhi_target_color(dst);
    }
    rhi_geometry_unbind();
    return src;
}

static void fx_shutdown(void) {
    for (int i = 0; i < 2; i++) {
        if (D.full[i]) rhi_target_destroy(D.full[i]);
        if (D.half[i]) rhi_target_destroy(D.half[i]);
        if (D.tile[i]) rhi_target_destroy(D.tile[i]);
        if (D.focus_rt[i]) rhi_target_destroy(D.focus_rt[i]);
        D.full[i] = D.half[i] = D.tile[i] = D.focus_rt[i] = NULL;
    }
    if (D.tile4) { rhi_target_destroy(D.tile4); D.tile4 = NULL; }
    G3DShaderProgram **sh[9] = { &D.pre_sh, &D.bokeh_sh, &D.tent_sh, &D.comb_sh, &D.af_sh, &D.tmax_sh, &D.nmax_sh, &D.mb_sh, &D.bmax_sh };
    for (int i = 0; i < 9; i++) { if (*sh[i]) g3d_shader_free(*sh[i]); *sh[i] = NULL; }
    D.fw = D.fh = 0; D.fhave = 0; D.failed = 0;
}

void g3d_post_shutdown(void) {
    fx_shutdown();
    for (int i = 0; i < 4; i++) { if (P.lum[i]) rhi_target_destroy(P.lum[i]); P.lum[i] = NULL; }
    for (int i = 0; i < 2; i++) { if (P.adapt[i]) rhi_target_destroy(P.adapt[i]); P.adapt[i] = NULL; }
    if (P.lum_sh) g3d_shader_free(P.lum_sh);
    if (P.down_sh) g3d_shader_free(P.down_sh);
    if (P.adapt_sh) g3d_shader_free(P.adapt_sh);
    P.lum_sh = P.down_sh = P.adapt_sh = NULL;
    lut_free();
    P.have = 0; P.failed = 0; P.t_prev = 0;
}
