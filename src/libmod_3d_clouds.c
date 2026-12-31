/*
 * libmod_3d_clouds.c - noise volumes for the volumetric clouds.
 *
 * The cloud pass (libmod_3d_renderer.c) builds every cloud from three tileable textures, made once on the CPU
 * (in parallel) the first time the clouds are drawn:
 *   - shape  (128^3, RGBA): R = Perlin-Worley (puffy billows), G/B/A = Worley fbm at 3 frequencies (erosion of the
 *     shape at large scale);
 *   - detail (32^3, RGBA): Worley fbm at 3 frequencies, wisps that erode the edges;
 *   - weather (256^2, RGBA): R = coverage, G = cloud type (stratus .. cumulonimbus), B = a second coverage.
 * There are no 3D textures in the RHI: a volume is a 2D array with one layer per slice, and the shader blends two
 * layers (cloudTex3 in libmod_3d_cloud_glsl.h). Float data (RGBA16F) so GL and Vulkan create it the same way.
 */
#include "libmod_3d_clouds.h"
#include "libmod_3d_log.h"
#include <SDL.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SHAPE_N  128
#define DETAIL_N 32
#define WEATHER_N 256

static struct { rhi_texture *shape, *detail, *weather; int tried; } C;

/* ---- tileable noises (period in cells) ---- */
static uint32_t hash3(int x, int y, int z, uint32_t seed) {
    uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^ (uint32_t)z * 0xcb1ab31fu ^ seed * 0x9e3779b9u;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
    return h;
}
static inline float u01(uint32_t h) { return (float)(h & 0xffffff) / 16777216.0f; }
static inline int wrapi(int a, int p) { a %= p; return a < 0 ? a + p : a; }

/* Worley F1, inverted (1 at the feature points), in [0,1]. p in cells, period per cells. */
static float worley(float px, float py, float pz, int period, uint32_t seed) {
    int ix = (int)floorf(px), iy = (int)floorf(py), iz = (int)floorf(pz);
    float fx = px - (float)ix, fy = py - (float)iy, fz = pz - (float)iz, best = 9.0f;
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                uint32_t h = hash3(wrapi(ix + dx, period), wrapi(iy + dy, period), wrapi(iz + dz, period), seed);
                float ox = (float)dx + u01(h) - fx, oy = (float)dy + u01(h * 0x27d4eb2du + 1u) - fy, oz = (float)dz + u01(h * 0x165667b1u + 7u) - fz;
                float d = ox * ox + oy * oy + oz * oz;
                if (d < best) best = d;
            }
    float d = sqrtf(best);
    return 1.0f - (d > 1.0f ? 1.0f : d);
}
static float worley_fbm(float x, float y, float z, int period, uint32_t seed) {   /* x,y,z in [0,1) */
    return worley(x * period, y * period, z * period, period, seed) * 0.625f
         + worley(x * period * 2, y * period * 2, z * period * 2, period * 2, seed + 1) * 0.25f
         + worley(x * period * 4, y * period * 4, z * period * 4, period * 4, seed + 2) * 0.125f;
}
static inline float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
static float grad3(uint32_t h, float x, float y, float z) {
    switch (h % 12u) {
        case 0: return x + y;  case 1: return -x + y; case 2: return x - y;  case 3: return -x - y;
        case 4: return x + z;  case 5: return -x + z; case 6: return x - z;  case 7: return -x - z;
        case 8: return y + z;  case 9: return -y + z; case 10: return y - z; default: return -y - z;
    }
}
static float perlin(float px, float py, float pz, int period, uint32_t seed) {   /* about [-1,1] */
    int ix = (int)floorf(px), iy = (int)floorf(py), iz = (int)floorf(pz);
    float fx = px - (float)ix, fy = py - (float)iy, fz = pz - (float)iz;
    float u = fade(fx), v = fade(fy), w = fade(fz), c[8];
    for (int k = 0; k < 8; k++) {
        int dx = k & 1, dy = (k >> 1) & 1, dz = k >> 2;
        c[k] = grad3(hash3(wrapi(ix + dx, period), wrapi(iy + dy, period), wrapi(iz + dz, period), seed), fx - (float)dx, fy - (float)dy, fz - (float)dz);
    }
    float x00 = c[0] + (c[1] - c[0]) * u, x10 = c[2] + (c[3] - c[2]) * u, x01 = c[4] + (c[5] - c[4]) * u, x11 = c[6] + (c[7] - c[6]) * u;
    float y0 = x00 + (x10 - x00) * v, y1 = x01 + (x11 - x01) * v;
    return y0 + (y1 - y0) * w;
}
static float perlin_fbm(float x, float y, float z, int period, int oct, uint32_t seed) {
    float s = 0.0f, a = 0.5f, n = 0.0f;
    for (int o = 0; o < oct; o++) { s += a * perlin(x * period, y * period, z * period, period, seed + (uint32_t)o); n += a; a *= 0.5f; period *= 2; }
    return s / n;
}
static inline float remapf(float v, float a, float b, float c, float d) { return c + (v - a) / (b - a) * (d - c); }
static inline float sat(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

/* ---- generation, by slices on every core ---- */
typedef struct { float *out; int n, z0, z1, kind; } Job;
static int gen_job(void *p) {
    Job *j = (Job *)p;
    int n = j->n;
    for (int z = j->z0; z < j->z1; z++)
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                float fx = ((float)x + 0.5f) / (float)n, fy = ((float)y + 0.5f) / (float)n, fz = ((float)z + 0.5f) / (float)n;
                float *o = j->out + (((size_t)z * n + y) * n + x) * 4;
                if (j->kind == 0) {   /* shape */
                    float pf = perlin_fbm(fx, fy, fz, 4, 4, 11u) * 0.5f + 0.5f;
                    pf = sat(remapf(pf, 0.25f, 0.85f, 0.0f, 1.0f));   /* spread the narrow range of the fbm */
                    float w0 = worley_fbm(fx, fy, fz, 4, 21u);
                    o[0] = sat(remapf(pf, w0 - 1.0f, 1.0f, 0.0f, 1.0f));   /* Perlin-Worley */
                    o[1] = w0;
                    o[2] = worley_fbm(fx, fy, fz, 8, 31u);
                    o[3] = worley_fbm(fx, fy, fz, 16, 41u);
                } else {             /* detail */
                    o[0] = worley_fbm(fx, fy, fz, 2, 51u);
                    o[1] = worley_fbm(fx, fy, fz, 4, 61u);
                    o[2] = worley_fbm(fx, fy, fz, 8, 71u);
                    o[3] = 1.0f;
                }
            }
    return 0;
}
static void gen_volume(float *out, int n, int kind) {
    int nt = SDL_GetCPUCount(); if (nt < 1) nt = 1; if (nt > 32) nt = 32; if (nt > n) nt = n;
    Job jobs[32]; SDL_Thread *th[32];
    for (int i = 0; i < nt; i++) {
        jobs[i] = (Job){ out, n, n * i / nt, n * (i + 1) / nt, kind };
        th[i] = i ? SDL_CreateThread(gen_job, "g3d_clouds", &jobs[i]) : NULL;
    }
    gen_job(&jobs[0]);
    for (int i = 1; i < nt; i++) { if (th[i]) SDL_WaitThread(th[i], NULL); else gen_job(&jobs[i]); }
}
static void gen_weather(float *out, int n) {
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            float fx = ((float)x + 0.5f) / (float)n, fy = ((float)y + 0.5f) / (float)n;
            float *o = out + ((size_t)y * n + x) * 4;
            /* coverage: big fronts (Perlin) with round clusters (Worley) */
            float c = perlin_fbm(fx, fy, 0.5f, 4, 5, 81u) * 0.5f + 0.5f;
            float w = worley(fx * 8, fy * 8, 0.5f, 8, 91u);
            o[0] = sat(remapf(c * 0.7f + w * 0.3f, 0.2f, 0.8f, 0.0f, 1.0f));
            o[1] = sat(remapf(perlin_fbm(fx, fy, 0.25f, 2, 3, 101u) * 0.5f + 0.5f, 0.3f, 0.7f, 0.0f, 1.0f));   /* type */
            o[2] = sat(remapf(perlin_fbm(fx, fy, 0.75f, 8, 4, 111u) * 0.5f + 0.5f, 0.25f, 0.75f, 0.0f, 1.0f));
            o[3] = 1.0f;
        }
}
static rhi_texture *make_tex(int n, int layers, const float *data) {
    rhi_texture_desc d; memset(&d, 0, sizeof(d));
    d.format = RHI_FMT_RGBA16F; d.width = d.height = (uint32_t)n; d.mip_levels = 1; d.layers = (uint32_t)layers;
    d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR; d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_REPEAT;
    rhi_texture *t = rhi_texture_create(&d);
    if (!t) return NULL;
    for (int l = 0; l < layers; l++) rhi_texture_update(t, 0, (uint32_t)l, 0, 0, (uint32_t)n, (uint32_t)n, data + (size_t)l * n * n * 4);
    return t;
}

int g3d_clouds_ready(void) {
    if (C.shape && C.detail && C.weather) return 1;
    if (C.tried) return 0;
    C.tried = 1;
    uint32_t t0 = SDL_GetTicks();
    size_t big = (size_t)SHAPE_N * SHAPE_N * SHAPE_N * 4;
    float *buf = (float *)malloc(big * sizeof(float));
    if (!buf) { g3d_log(G3D_LOG_WARN, "clouds: out of memory for the noise\n"); return 0; }
    gen_volume(buf, SHAPE_N, 0);
    C.shape = make_tex(SHAPE_N, SHAPE_N, buf);
    gen_volume(buf, DETAIL_N, 1);
    C.detail = make_tex(DETAIL_N, DETAIL_N, buf);
    gen_weather(buf, WEATHER_N);
    C.weather = make_tex(WEATHER_N, 1, buf);
    free(buf);
    g3d_log(G3D_LOG_INFO, "clouds: noise volumes made in %u ms\n", (unsigned)(SDL_GetTicks() - t0));
    return C.shape && C.detail && C.weather;
}
void g3d_clouds_bind(int unit_shape, int unit_detail, int unit_weather) {
    rhi_texture_bind(C.shape, unit_shape);
    rhi_texture_bind(C.detail, unit_detail);
    rhi_texture_bind(C.weather, unit_weather);
}
void g3d_clouds_shutdown(void) {
    rhi_texture_destroy(C.shape); rhi_texture_destroy(C.detail); rhi_texture_destroy(C.weather);
    memset(&C, 0, sizeof(C));
}
