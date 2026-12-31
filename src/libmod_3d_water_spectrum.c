/*
 * libmod_3d_water_spectrum.c - Spectral (FFT) ocean waves on the GPU
 *
 * See the header for what this is and why. The pipeline per cascade per frame:
 * advance the base spectrum to time t, inverse-FFT it (log2(N) butterfly passes
 * along rows then columns), and assemble the displacement and derivative maps.
 *
 * The base spectrum h0 depends only on the wind, so it is generated once and
 * reused until the wind changes. The ping-pong scratch buffers are shared by all
 * cascades because the cascades are processed one after another.
 */

#include "libmod_3d_water_spectrum.h"
#include "libmod_3d_log.h"
#include "libmod_3d_water_spectrum_glsl.h"
#include "libmod_3d_glcaps.h"
#include "libmod_3d_shader.h"
extern int g3d_dev_cfg_pub(const char *key, int def);   /* dev tuning (libmod_3d_renderer.c) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef VITA
#ifdef _WIN32
#include <GL/glew.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_TEXTURE_2D_ARRAY
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#endif
#ifndef GL_READ_ONLY
#define GL_READ_ONLY  0x88B8
#define GL_WRITE_ONLY 0x88B9
#define GL_READ_WRITE 0x88BA
#endif

#define TAU 6.283185307179586f

static struct {
    int ready;
    int N, stages;

    G3DShaderProgram *cs_butterfly, *cs_h0, *cs_spectrum, *cs_fft, *cs_assemble;
    G3DShaderProgram *cs_line;   /* whole lines in shared memory (NULL: one dispatch per stage) */

    rhi_texture *butterfly;
    rhi_texture *h0[G3D_WATER_CASCADES];
    rhi_texture *ppA[2], *ppB[2];      /* shared scratch, ping-ponged */
    rhi_texture *displacement, *derivative;   /* 2D array textures, one layer per cascade */

    float tile[G3D_WATER_CASCADES];
    float band[G3D_WATER_CASCADES + 1];

    float wind_x, wind_z, wind_speed, fetch;
    float amplitude, choppy;
    int   spectrum_dirty;
} S = {
    .wind_x = 1.0f, .wind_z = 0.25f, .wind_speed = 14.0f, .fetch = 1.0f,
    .amplitude = 1.0f, .choppy = 1.0f,
};

/* --------------------------------------------------------------------------
   Setup
   -------------------------------------------------------------------------- */

static rhi_texture *tex2d(int n, rhi_format fmt) {
    rhi_texture_desc d = {0};
    d.format = fmt; d.width = d.height = (uint32_t)n; d.mip_levels = 1; d.storage = 1;
    d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR;     /* default wrap: repeat */
    return rhi_texture_create(&d);
}

static rhi_texture *tex2d_array(int n, int layers, rhi_format fmt) {
    /* With mips on purpose. Sampled at level 0 from afar, a wave mesh aliases: each pixel lands on some
       random wave and the surface sparkles. The mip chain averages the waves the pixel really covers, which is the only
       thing that makes a distant sea look calm and not noisy. rhi_texture_create allocates ALL levels. */
    int levels = 0;
    for (int sz = n; sz >= 1; sz >>= 1) { levels++; if (sz == 1) break; }
    rhi_texture_desc d = {0};
    d.format = fmt; d.width = d.height = (uint32_t)n; d.mip_levels = (uint32_t)levels; d.layers = (uint32_t)layers; d.storage = 1;
    d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR; d.sampler.mip_mode = RHI_MIP_LINEAR;
    return rhi_texture_create(&d);
}

static void spectrum_free_gl(void) {
    rhi_texture_destroy(S.butterfly); S.butterfly = NULL;
    for (int i = 0; i < G3D_WATER_CASCADES; i++) { rhi_texture_destroy(S.h0[i]); S.h0[i] = NULL; }
    for (int i = 0; i < 2; i++) {
        rhi_texture_destroy(S.ppA[i]); S.ppA[i] = NULL;
        rhi_texture_destroy(S.ppB[i]); S.ppB[i] = NULL;
    }
    rhi_texture_destroy(S.displacement); S.displacement = NULL;
    rhi_texture_destroy(S.derivative);   S.derivative = NULL;
}

static char *cs_src(const char *body) {
    const G3DGLCaps *c = g3d_glcaps();
    const char *ver = c->es ? "#version 310 es\nprecision highp float;\n"
                              "precision highp image2D;\nprecision highp image2DArray;\n"
                            : "#version 430\n";
    size_t n = strlen(ver) + strlen(body) + 1;
    char *s = (char *)malloc(n);
    if (!s) return NULL;
    strcpy(s, ver); strcat(s, body);
    return s;
}

static G3DShaderProgram *build_cs(const char *body, const char *label) {
    char *src = cs_src(body);
    if (!src) return NULL;
    G3DShaderProgram *p = g3d_shader_create_compute(src);
    free(src);
    if (!p) g3d_log(G3D_LOG_ERROR, "water spectrum: %s failed to build\n", label);
    return p;
}

/* The butterfly table depends only on N, so it is generated once at init. */
static void build_butterfly(void) {
    g3d_shader_use(S.cs_butterfly);
    g3d_shader_set_int(S.cs_butterfly, "uN", S.N);
    g3d_shader_set_int(S.cs_butterfly, "uStages", S.stages);
    rhi_texture_bind_image(S.butterfly, 0, RHI_ACCESS_WRITE, 0, 0);
    g3d_shader_dispatch(S.cs_butterfly, S.stages, S.N / 16, 1);
    g3d_shader_image_barrier();
}

/* Regenerate every cascade's base spectrum. Only needed when the wind changes. */
static void build_h0(void) {
    g3d_shader_use(S.cs_h0);
    float wl = sqrtf(S.wind_x * S.wind_x + S.wind_z * S.wind_z);
    float wx = wl > 1e-5f ? S.wind_x / wl : 1.0f;
    float wz = wl > 1e-5f ? S.wind_z / wl : 0.0f;
    g3d_shader_set_int(S.cs_h0, "uN", S.N);
    g3d_shader_set_vec2(S.cs_h0, "uWindDir", wx, wz);
    g3d_shader_set_float(S.cs_h0, "uWindSpeed", S.wind_speed);
    /* Calibrated so amplitude = 1 gives roughly 0.6 units RMS wave height -- a
       moderate breeze-driven sea. The Phillips constant has no natural scale of
       its own, so this is the number that decides whether the default looks like
       a lake or a hurricane; test_water_fft.c pins the resulting RMS to a range
       so it cannot drift unnoticed. */
    g3d_shader_set_float(S.cs_h0, "uAmplitude", S.amplitude * 1.6e-7f);
    g3d_shader_set_float(S.cs_h0, "uFetch", S.fetch);

    for (int c = 0; c < G3D_WATER_CASCADES; c++) {
        g3d_shader_set_float(S.cs_h0, "uTileSize", S.tile[c]);
        g3d_shader_set_vec2(S.cs_h0, "uBandLimit", S.band[c], S.band[c + 1]);
        g3d_shader_set_int(S.cs_h0, "uSeed", 1013 + c * 7717);
        rhi_texture_bind_image(S.h0[c], 0, RHI_ACCESS_WRITE, 0, 0);
        g3d_shader_dispatch(S.cs_h0, S.N / 16, S.N / 16, 1);
    }
    g3d_shader_image_barrier();
    S.spectrum_dirty = 0;
}

int g3d_water_spectrum_init(int resolution) {
    if (S.ready) return 1;
    if (!g3d_glcaps()->compute) return 0;

    int n = resolution;
    if (n < 32) n = 32;
    /* Round down to a power of two: the butterfly FFT requires it. */
    int p = 1, stages = 0;
    while (p * 2 <= n) { p *= 2; stages++; }
    n = p;

    S.N = n;
    S.stages = stages;

    S.cs_butterfly = build_cs(g3d_wspec_glsl_butterfly, "butterfly");
    S.cs_h0        = build_cs(g3d_wspec_glsl_h0,        "h0");
    S.cs_spectrum  = build_cs(g3d_wspec_glsl_spectrum,  "spectrum");
    S.cs_fft       = build_cs(g3d_wspec_glsl_fft,       "fft");
    /* one dispatch per direction instead of one per stage: up to 1024 elements a line (the workgroup) and
       2 x N x 16 bytes of shared memory (16 KB at 512, the minimum Vulkan guarantees) */
    S.cs_line = NULL;
    if (n <= 512 && g3d_dev_cfg_pub("water_fft_line", 1)) {
        size_t m = strlen(g3d_wspec_glsl_fft_line) + 32;
        char *b = (char *)malloc(m);
        if (b) { snprintf(b, m, "#define FFT_N %d\n%s", n, g3d_wspec_glsl_fft_line);
                 char *src = cs_src(b); free(b);
                 if (src) { S.cs_line = g3d_shader_create_compute(src); free(src); } }
        if (!S.cs_line) g3d_log(G3D_LOG_WARN, "water spectrum: the shared memory FFT did not build, one pass per stage\n");
    }
    S.cs_assemble  = build_cs(g3d_wspec_glsl_assemble,  "assemble");
    if (!S.cs_butterfly || !S.cs_h0 || !S.cs_spectrum || !S.cs_fft || !S.cs_assemble) {
        g3d_water_spectrum_shutdown();
        return 0;
    }

    /* Cascade tiles, largest to smallest. The bands below hand each cascade an
       exclusive slice of the spectrum; overlapping them would count the same
       waves twice and double their height. */
    S.tile[0] = 400.0f;
    S.tile[1] = 90.0f;
    S.tile[2] = 18.0f;
    S.band[0] = 0.0f;
    S.band[1] = TAU * 6.0f / S.tile[1];
    S.band[2] = TAU * 6.0f / S.tile[2];
    S.band[3] = 1.0e9f;

    {
        rhi_texture_desc bd = {0};
        bd.format = RHI_FMT_RGBA32F; bd.width = (uint32_t)S.stages; bd.height = (uint32_t)S.N; bd.mip_levels = 1; bd.storage = 1;
        S.butterfly = rhi_texture_create(&bd);     /* NEAREST filter (default) */
    }

    for (int c = 0; c < G3D_WATER_CASCADES; c++) S.h0[c] = tex2d(S.N, RHI_FMT_RGBA32F);
    for (int i = 0; i < 2; i++) {
        S.ppA[i] = tex2d(S.N, RHI_FMT_RGBA32F);
        S.ppB[i] = tex2d(S.N, RHI_FMT_RGBA32F);
    }
    S.displacement = tex2d_array(S.N, G3D_WATER_CASCADES, RHI_FMT_RGBA16F);
    S.derivative   = tex2d_array(S.N, G3D_WATER_CASCADES, RHI_FMT_RGBA16F);

    build_butterfly();
    build_h0();

    S.ready = 1;
    g3d_log(G3D_LOG_INFO, "spectral ocean ready (%d^2, %d cascades, %d FFT stages)\n",
           S.N, G3D_WATER_CASCADES, S.stages);
    return 1;
}

int g3d_water_spectrum_ready(void) { return S.ready; }

/* --------------------------------------------------------------------------
   Parameters
   -------------------------------------------------------------------------- */

void g3d_water_spectrum_set_wind(float dir_x, float dir_z, float speed,
                                 float fetch_scale) {
    if (speed < 0.1f) speed = 0.1f;
    if (fetch_scale < 0.05f) fetch_scale = 0.05f;
    if (fetch_scale > 1.0f) fetch_scale = 1.0f;
    if (dir_x == S.wind_x && dir_z == S.wind_z &&
        speed == S.wind_speed && fetch_scale == S.fetch)
        return;                       /* regenerating h0 is not free */
    S.wind_x = dir_x; S.wind_z = dir_z;
    S.wind_speed = speed; S.fetch = fetch_scale;
    S.spectrum_dirty = 1;
}

void g3d_water_spectrum_set_amplitude(float amplitude, float choppiness) {
    if (amplitude < 0.0f) amplitude = 0.0f;
    if (choppiness < 0.0f) choppiness = 0.0f;
    if (choppiness > 2.0f) choppiness = 2.0f;
    if (amplitude != S.amplitude) { S.amplitude = amplitude; S.spectrum_dirty = 1; }
    S.choppy = choppiness;            /* applied at assemble time: no rebuild */
}

void g3d_water_spectrum_tile_sizes(float *out) {
    if (!out) return;
    for (int c = 0; c < G3D_WATER_CASCADES; c++) out[c] = S.tile[c];
}

/* --------------------------------------------------------------------------
   Per-frame update
   -------------------------------------------------------------------------- */

/* Run log2(N) butterfly passes over one ping-pong pair, in one direction.
   Returns the index of the buffer holding the result. */
static int fft_direction(rhi_texture **pp, int start, int vertical) {
    int src = start;
    if (S.cs_line) {
        g3d_shader_use(S.cs_line);
        g3d_shader_set_int(S.cs_line, "uVertical", vertical);
        g3d_shader_set_int(S.cs_line, "uStages", S.stages);
        rhi_texture_bind_image(pp[src], 0, RHI_ACCESS_READ, 0, 0);
        rhi_texture_bind_image(pp[1 - src], 1, RHI_ACCESS_WRITE, 0, 0);
        rhi_texture_bind_image(S.butterfly, 2, RHI_ACCESS_READ, 0, 0);
        g3d_shader_dispatch(S.cs_line, 1, S.N, 1);
        g3d_shader_image_barrier();
        return 1 - src;
    }
    for (int stage = 0; stage < S.stages; stage++) {
        g3d_shader_set_int(S.cs_fft, "uStage", stage);
        g3d_shader_set_int(S.cs_fft, "uVertical", vertical);
        rhi_texture_bind_image(pp[src], 0, RHI_ACCESS_READ, 0, 0);
        rhi_texture_bind_image(pp[1 - src], 1, RHI_ACCESS_WRITE, 0, 0);
        g3d_shader_dispatch(S.cs_fft, S.N / 16, S.N / 16, 1);
        /* Each pass reads what the previous one wrote, so they cannot overlap. */
        g3d_shader_image_barrier();
        src = 1 - src;
    }
    return src;
}

void g3d_water_spectrum_update(float t) {
    if (!S.ready) return;
    if (S.spectrum_dirty) build_h0();

    for (int c = 0; c < G3D_WATER_CASCADES; c++) {
        /* 1. advance the spectrum to time t */
        g3d_shader_use(S.cs_spectrum);
        g3d_shader_set_int(S.cs_spectrum, "uN", S.N);
        g3d_shader_set_float(S.cs_spectrum, "uTileSize", S.tile[c]);
        g3d_shader_set_float(S.cs_spectrum, "uTime", t);
        rhi_texture_bind_image(S.h0[c], 0, RHI_ACCESS_READ, 0, 0);
        rhi_texture_bind_image(S.ppA[0], 1, RHI_ACCESS_WRITE, 0, 0);
        rhi_texture_bind_image(S.ppB[0], 2, RHI_ACCESS_WRITE, 0, 0);
        g3d_shader_dispatch(S.cs_spectrum, S.N / 16, S.N / 16, 1);
        g3d_shader_image_barrier();

        /* 2. inverse FFT: rows, then columns, for both packed field pairs */
        g3d_shader_use(S.cs_fft);
        g3d_shader_set_int(S.cs_fft, "uN", S.N);
        rhi_texture_bind_image(S.butterfly, 2, RHI_ACCESS_READ, 0, 0);
        int ia = fft_direction(S.ppA, 0, 0);
        ia = fft_direction(S.ppA, ia, 1);
        int ib = fft_direction(S.ppB, 0, 0);
        ib = fft_direction(S.ppB, ib, 1);

        /* 3. unshift, normalise, write this cascade's layer */
        g3d_shader_use(S.cs_assemble);
        g3d_shader_set_int(S.cs_assemble, "uN", S.N);
        g3d_shader_set_int(S.cs_assemble, "uLayer", c);
        g3d_shader_set_float(S.cs_assemble, "uTileSize", S.tile[c]);
        g3d_shader_set_float(S.cs_assemble, "uChoppy", S.choppy);
        rhi_texture_bind_image(S.ppA[ia], 0, RHI_ACCESS_READ, 0, 0);
        rhi_texture_bind_image(S.ppB[ib], 1, RHI_ACCESS_READ, 0, 0);
        rhi_texture_bind_image(S.displacement, 2, RHI_ACCESS_WRITE, 0, 1);
        rhi_texture_bind_image(S.derivative, 3, RHI_ACCESS_WRITE, 0, 1);
        g3d_shader_dispatch(S.cs_assemble, S.N / 16, S.N / 16, 1);
        g3d_shader_image_barrier();
    }

    /* Rebuild the mip chains from the new level 0. Without this the distance
       LOD would keep sampling last frame's -- or an empty -- mip. */
    rhi_texture_generate_mips(S.displacement);
    rhi_texture_generate_mips(S.derivative);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

int g3d_water_spectrum_bind(int unit_displacement, int unit_derivative) {
    if (!S.ready) return 0;
    rhi_texture_bind(S.displacement, unit_displacement);
    rhi_texture_bind(S.derivative, unit_derivative);
    glActiveTexture(GL_TEXTURE0);
    return G3D_WATER_CASCADES;
}

void g3d_water_spectrum_shutdown(void) {
    if (S.cs_butterfly) { g3d_shader_free(S.cs_butterfly); S.cs_butterfly = NULL; }
    if (S.cs_h0)        { g3d_shader_free(S.cs_h0);        S.cs_h0 = NULL; }
    if (S.cs_spectrum)  { g3d_shader_free(S.cs_spectrum);  S.cs_spectrum = NULL; }
    if (S.cs_fft)       { g3d_shader_free(S.cs_fft);       S.cs_fft = NULL; }
    if (S.cs_line)      { g3d_shader_free(S.cs_line);      S.cs_line = NULL; }
    if (S.cs_assemble)  { g3d_shader_free(S.cs_assemble);  S.cs_assemble = NULL; }
    spectrum_free_gl();
    S.ready = 0;
}

#else  /* VITA: no compute */

int  g3d_water_spectrum_init(int r) { (void)r; return 0; }
int  g3d_water_spectrum_ready(void) { return 0; }
void g3d_water_spectrum_set_wind(float a, float b, float c, float d) { (void)a; (void)b; (void)c; (void)d; }
void g3d_water_spectrum_set_amplitude(float a, float b) { (void)a; (void)b; }
void g3d_water_spectrum_update(float t) { (void)t; }
int  g3d_water_spectrum_bind(int a, int b) { (void)a; (void)b; return 0; }
void g3d_water_spectrum_tile_sizes(float *o) { (void)o; }
void g3d_water_spectrum_shutdown(void) {}

#endif
