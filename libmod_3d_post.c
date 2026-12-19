/*
 * libmod_3d_post.c - Exposicion automatica, gradacion de color y efectos de lente (ver libmod_3d_post.h).
 *
 * Exposicion: la imagen HDR se reduce a 64x64 guardando (peso * log2 luminancia, peso), con mas peso en el centro;
 * luego se promedia en bloques de 4x4 hasta 1x1 (64 -> 16 -> 4 -> 1). La media logaritmica se adapta en el tiempo en
 * una textura 1x1 de ida y vuelta: abrir los ojos a la luz es mas rapido que a la oscuridad, como el ojo.
 *
 * LUT: se guarda como tira 2D (N cortes de N x N uno al lado del otro) y se interpola entre dos cortes en el shader,
 * asi no hacen falta texturas 3D en el RHI.
 */
#include "libmod_3d_post.h"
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
} P = { 0, 0.0f, 0.0f, -4.0f, 4.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, NULL, 0, 1.0f };

void g3d_post_set_auto_exposure(int on, float comp_ev, float speed) {
    if (on && !P.ae_on) P.have = 0;              /* empieza ya adaptada, sin fundido desde negro */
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

/* .cube: LUT_3D_SIZE N y N^3 lineas "r g b" con el rojo variando mas rapido. Se guarda en RGBA32F, en tira. */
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
            float *o = &px[((size_t)y * n * n + (size_t)z * n + x) * 4];   /* corte = azul; dentro: x = rojo, y = verde */
            o[0] = (r - dmin[0]) / (dmax[0] - dmin[0]); o[1] = (g - dmin[1]) / (dmax[1] - dmin[1]); o[2] = (b - dmin[2]) / (dmax[2] - dmin[2]); o[3] = 1.0f;
            k++;
        }
    }
    fclose(f);
    if (n <= 0 || !px || k != n * n * n) { free(px); fprintf(stderr, "G3D: LUT .cube no valida: %s\n", path); return 0; }
    rhi_texture *t = lut_make(RHI_FMT_RGBA32F, n, px);
    free(px);
    if (!t) return 0;
    lut_free(); P.lut = t; P.lut_n = n;
    return 1;
}

/* PNG (o lo que lea SDL_image) en tira: ancho = N*N, alto = N; tambien en vertical (ancho N, alto N*N) */
static int lut_load_image(const char *path) {
#ifndef VITA
    SDL_Surface *s0 = IMG_Load(path);
    if (!s0) { fprintf(stderr, "G3D: LUT no se pudo leer: %s\n", path); return 0; }
    SDL_Surface *s = SDL_ConvertSurfaceFormat(s0, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(s0);
    if (!s) return 0;
    int w = s->w, h = s->h, n = 0, vertical = 0;
    if (h > 1 && w == h * h) n = h;
    else if (w > 1 && h == w * w) { n = w; vertical = 1; }
    if (n < 2) { fprintf(stderr, "G3D: LUT con tamano %dx%d: se espera N*N x N\n", w, h); SDL_FreeSurface(s); return 0; }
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
    if (ok) printf("G3D: LUT de color %s (%d^3)\n", path, P.lut_n);
    return ok;
}

/* ---- Exposicion automatica ---- */
static const char *ae_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 p;\n"
    "out vec2 vUV;\n"
    "void main(){ vUV = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
/* 4 muestras bilineales por texel de 64x64: cubren 8x8 pixeles de una imagen de 512, de sobra para una media */
static const char *ae_lum_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F; uniform sampler2D uHDR; uniform vec2 uStep; uniform float uPre;\n"
    "float L(vec2 uv){ vec3 c = pow(max(texture(uHDR, uv).rgb * uPre, vec3(0.0)), vec3(2.2)); return dot(c, vec3(0.2126, 0.7152, 0.0722)); }\n"
    "void main(){\n"
    "  float l = 0.25 * (L(vUV + uStep * vec2(-0.25, -0.25)) + L(vUV + uStep * vec2(0.25, -0.25)) + L(vUV + uStep * vec2(-0.25, 0.25)) + L(vUV + uStep * vec2(0.25, 0.25)));\n"
    "  vec2 d = vUV - 0.5; float w = 0.35 + exp(-dot(d, d) * 8.0);\n"      /* el centro pesa unas 4 veces mas que las esquinas */
    "  F = vec4(w * clamp(log2(max(l, 1e-5)), -16.0, 16.0), w, 0.0, 1.0); }\n";
static const char *ae_down_frag =
    "#version 330 core\n"
    "out vec4 F; uniform sampler2D uSrc; uniform int uN;\n"
    "void main(){ ivec2 b = ivec2(gl_FragCoord.xy) * uN; vec2 s = vec2(0.0);\n"
    "  for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) if (x < uN && y < uN) s += texelFetch(uSrc, b + ivec2(x, y), 0).rg;\n"
    "  F = vec4(s, 0.0, 1.0); }\n";
static const char *ae_adapt_frag =
    "#version 330 core\n"
    "out vec4 F; uniform sampler2D uAvg; uniform sampler2D uPrev; uniform vec3 uK;\n"   /* x = subir, y = bajar, z = 1 sin historial */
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
        fprintf(stderr, "G3D: exposicion automatica no disponible\n");
        P.failed = 1; return 0;
    }
    return 1;
}

void *g3d_post_exposure(void *hdr_tex, void *geo, int w, int h, float pre_exposure) {
#ifndef VITA
    unsigned int now = SDL_GetTicks();
#else
    unsigned int now = P.t_prev + 16;
#endif
    float dt = P.t_prev ? (float)(now - P.t_prev) / 1000.0f : 1.0f / 60.0f;
    if (dt > 0.25f) dt = 0.25f;
    P.t_prev = now;
    P.time += dt;
    if (!P.ae_on || !hdr_tex || !geo || w <= 0 || h <= 0 || !ae_init()) return NULL;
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
    float k_up = 1.0f - expf(-dt * sp * 2.0f), k_down = 1.0f - expf(-dt * sp);   /* a la luz se adapta el doble de rapido */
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
    g3d_shader_set_vec4(ts, "uAE", vec4_make(exposure_tex ? 1.0f : 0.0f, P.ae_comp, P.ae_min, P.ae_max));
    g3d_shader_set_vec4(ts, "uGrade", vec4_make(P.temp, P.tint, P.contrast, P.sat));
    g3d_shader_set_vec4(ts, "uLens", vec4_make(P.vignette, P.grain, P.chroma, P.time));
    int lut = P.lut && P.lut_strength > 0.0f;
    rhi_texture_bind(lut ? P.lut : (rhi_texture *)fallback_tex, 4);
    g3d_shader_set_int(ts, "uLut", 4);
    g3d_shader_set_vec2(ts, "uLutP", lut ? (float)P.lut_n : 0.0f, P.lut_strength);
    g3d_shader_set_vec2(ts, "uOutSize", (float)(out_w > 0 ? out_w : 1), (float)(out_h > 0 ? out_h : 1));
}

void g3d_post_shutdown(void) {
    for (int i = 0; i < 4; i++) { if (P.lum[i]) rhi_target_destroy(P.lum[i]); P.lum[i] = NULL; }
    for (int i = 0; i < 2; i++) { if (P.adapt[i]) rhi_target_destroy(P.adapt[i]); P.adapt[i] = NULL; }
    if (P.lum_sh) g3d_shader_free(P.lum_sh);
    if (P.down_sh) g3d_shader_free(P.down_sh);
    if (P.adapt_sh) g3d_shader_free(P.adapt_sh);
    P.lum_sh = P.down_sh = P.adapt_sh = NULL;
    lut_free();
    P.have = 0; P.failed = 0; P.t_prev = 0;
}
