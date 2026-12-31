/*
 * libmod_3d_atmosphere.c - Physically based sky and aerial perspective (see the header)
 *
 * Units inside the atmosphere: kilometers, planet centered at the origin, y up. The world is flat: the camera is
 * always on top of the planet (0, Rb + height, 0) and a world direction is used as it is.
 * The tables are for a sun of illuminance 1; the sky is drawn x E x K x brightness, E = luminance of the scene's
 * directional light (color x intensity) and K = a constant that puts the zenith of a sun at 45 degrees at ~0.16 E,
 * the range the engine's gradient skies always had.
 */
#include "libmod_3d_atmosphere.h"
#include "libmod_3d_log.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_ibl.h"
#include "libmod_3d_jobs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef VITA

#define RB 6360.0f
#define RTOP 6460.0f
#define TW 256
#define TH 64
#define MSN 32
#define SVW 192
#define SVH 108

/* ---- GLSL ---------------------------------------------------------------------------------------------------- */

#define ATMO_COMMON \
    "uniform vec4 uAtmo;\n"   /* bottom radius, top radius, aerosols x, unused */ \
    "const float ATMO_PI = 3.14159265;\n" \
    "float atmoRaySphere(vec3 ro, vec3 rd, float R){ float b = dot(ro, rd), c = dot(ro, ro) - R * R, h = b * b - c;\n" \
    "  if (h < 0.0) return -1.0; h = sqrt(h); float t0 = -b - h, t1 = -b + h; return t0 >= 0.0 ? t0 : (t1 >= 0.0 ? t1 : -1.0); }\n" \
    "void atmoMedium(float h, out vec3 sR, out vec3 sM, out vec3 ext){\n" \
    "  float hh = max(h, 0.0); float dR = exp(-hh / 8.0), dM = exp(-hh / 1.2), dO = max(0.0, 1.0 - abs(h - 25.0) / 15.0);\n" \
    "  sR = vec3(5.802e-3, 13.558e-3, 33.1e-3) * dR; sM = vec3(3.996e-3 * dM * uAtmo.z);\n" \
    "  ext = sR + sM * 1.1111 + vec3(0.650e-3, 1.881e-3, 0.085e-3) * dO; }\n" \
    "float atmoPhaseR(float c){ return 0.0596831 * (1.0 + c * c); }\n" \
    "float atmoPhaseM(float c){ const float g = 0.8; float g2 = g * g;\n" \
    "  return 0.1193662 * (1.0 - g2) * (1.0 + c * c) / ((2.0 + g2) * pow(max(1.0 + g2 - 2.0 * g * c, 1e-4), 1.5)); }\n" \
    "vec2 atmoTransUV(float r, float mu){\n" \
    "  float H = sqrt(uAtmo.y * uAtmo.y - uAtmo.x * uAtmo.x), rho = sqrt(max(r * r - uAtmo.x * uAtmo.x, 0.0));\n" \
    "  float disc = r * r * (mu * mu - 1.0) + uAtmo.y * uAtmo.y, d = max(0.0, -r * mu + sqrt(max(disc, 0.0)));\n" \
    "  float dmin = uAtmo.y - r, dmax = rho + H; return vec2((d - dmin) / max(dmax - dmin, 1e-6), rho / H); }\n"

/* the scattered light along a ray: single scattering of the sun (with the planet's shadow) + the multiple scattering
   table; T = what gets through. Samples spread as ((i+1)/N)^ex: ex 2 puts more of them near the camera. */
#define ATMO_INTEGRATE \
    "uniform sampler2D uAtmoT; uniform sampler2D uAtmoMS;\n" \
    "vec3 atmoTrans(float r, float mu){ return texture(uAtmoT, atmoTransUV(r, mu)).rgb; }\n" \
    "vec3 atmoMS(float r, float muS){ return texture(uAtmoMS, vec2(muS * 0.5 + 0.5, clamp((r - uAtmo.x) / (uAtmo.y - uAtmo.x), 0.0, 1.0))).rgb; }\n" \
    "vec3 atmoIntegrate(vec3 ro, vec3 rd, float tMax, vec3 sun, int N, float ex, out vec3 Tr){\n" \
    "  float c = dot(rd, sun), pR = atmoPhaseR(c), pM = atmoPhaseM(c);\n" \
    "  vec3 L = vec3(0.0), T = vec3(1.0); float tPrev = 0.0;\n" \
    "  for (int i = 0; i < N; i++) {\n" \
    "    float t1 = tMax * pow((float(i) + 1.0) / float(N), ex); float dt = t1 - tPrev; float t = tPrev + dt * 0.5; tPrev = t1;\n" \
    "    vec3 P = ro + rd * t; float r = length(P); float muS = dot(P / r, sun);\n" \
    "    vec3 sR, sM, ext; atmoMedium(r - uAtmo.x, sR, sM, ext);\n" \
    "    float sh = atmoRaySphere(P, sun, uAtmo.x) > 0.0 ? 0.0 : 1.0;\n" \
    "    vec3 S = atmoTrans(r, muS) * sh * (sR * pR + sM * pM) + atmoMS(r, muS) * (sR + sM);\n" \
    "    vec3 st = exp(-ext * dt); L += T * (S - S * st) / max(ext, vec3(1e-7)); T *= st;\n" \
    "  }\n" \
    "  Tr = T; return L; }\n"

static const char *post_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 p;\n"
    "out vec2 vUV;\n"
    "void main(){ vUV = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";

/* The sky seen from the camera, 192x108: u = angle to the sun around (finer near it), v = height over the horizon
   (finer near it); the lower half, under the horizon. */
static const char *skyview_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    ATMO_COMMON ATMO_INTEGRATE
    "uniform float uCamR; uniform vec3 uSunDir;\n"
    "void main(){\n"
    "  float r = uCamR, Vh = sqrt(max(r * r - uAtmo.x * uAtmo.x, 0.0)), beta = acos(clamp(Vh / r, -1.0, 1.0)), zha = ATMO_PI - beta;\n"
    "  float vz; if (vUV.y < 0.5) { float c = 1.0 - 2.0 * vUV.y; vz = zha * (1.0 - c * c); } else { float c = 2.0 * vUV.y - 1.0; vz = zha + beta * c * c; }\n"
    "  float lvc = 1.0 - 2.0 * vUV.x * vUV.x, st = sin(vz);\n"
    "  vec3 rd = vec3(st * lvc, cos(vz), st * sqrt(max(1.0 - lvc * lvc, 0.0)));\n"
    "  vec3 sun = vec3(sqrt(max(1.0 - uSunDir.y * uSunDir.y, 0.0)), uSunDir.y, 0.0);\n"
    "  vec3 ro = vec3(0.0, r, 0.0);\n"
    "  float tg = atmoRaySphere(ro, rd, uAtmo.x), tt = atmoRaySphere(ro, rd, uAtmo.y);\n"
    "  float tMax = tg > 0.0 ? tg : tt;\n"
    "  vec3 T; vec3 L = tMax > 0.0 ? atmoIntegrate(ro, rd, tMax, sun, 30, 2.0, T) : vec3(0.0);\n"
    "  F = vec4(L, 1.0);\n"
    "}\n";

/* Aerial perspective: the air between the camera and each opaque pixel, into a target of its own (the HDR's depth
   cannot be read while the HDR is the target); then blended over the HDR as dst * a + rgb (a = mean transmittance;
   the HDR's own alpha is kept). Sky pixels: nothing (0, 1). */
static const char *aerial_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    ATMO_COMMON ATMO_INTEGRATE
    "uniform sampler2D uDepth; uniform mat4 uInvViewProj; uniform vec3 uCamPos; uniform vec2 uFullSize;\n"
    "uniform float uCamR; uniform vec3 uSunDir; uniform float uKm; uniform float uScale;\n"
    "void main(){\n"
    "  ivec2 fp = min(ivec2(vUV * uFullSize), ivec2(uFullSize) - 1);\n"
    "  float sd = texelFetch(uDepth, fp, 0).r;\n"
    "  if (sd >= 1.0) { F = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
    "  vec2 uv = (vec2(fp) + 0.5) / uFullSize;\n"
    "  vec4 ns = uInvViewProj * vec4(uv * 2.0 - 1.0, sd * 2.0 - 1.0, 1.0);\n"
    "  vec3 v = ns.xyz / ns.w - uCamPos; float d = length(v);\n"
    "  if (d < 1e-3) { F = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
    "  vec3 T; vec3 L = atmoIntegrate(vec3(0.0, uCamR, 0.0), v / d, d * uKm, uSunDir, 8, 1.0, T);\n"
    "  F = vec4(L * uScale, dot(T, vec3(0.3333333)));\n"
    "}\n";

static const char *compose_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uAP; uniform vec2 uFullSize;\n"
    "void main(){ F = texelFetch(uAP, min(ivec2(vUV * uFullSize), ivec2(uFullSize) - 1), 0); }\n";

const char *g3d_atmosphere_sky_glsl =
    ATMO_COMMON
    "uniform sampler2D uAtmoT; uniform sampler2D uAtmoSky;\n"
    "uniform float uAtmoCamR; uniform vec3 uAtmoSunDir; uniform float uAtmoScale; uniform vec3 uAtmoSunDisc;\n"
    /* flat world: under the horizon the sky goes on as at the horizon (the game's ground hides it) */
    "vec3 g3dAtmoSky(vec3 d){\n"
    "  float r = uAtmoCamR, Vh = sqrt(max(r * r - uAtmo.x * uAtmo.x, 0.0)), beta = acos(clamp(Vh / r, -1.0, 1.0)), zha = ATMO_PI - beta;\n"
    "  float vz = acos(clamp(d.y, -1.0, 1.0));\n"
    "  float v = vz < zha ? (1.0 - sqrt(max(1.0 - vz / zha, 0.0))) * 0.5 : 0.5;\n"
    "  v = min(v, 0.5 - 0.5 / 108.0);\n"
    "  vec2 hd = d.xz, hs = uAtmoSunDir.xz; float lh = length(hd), ls = length(hs);\n"
    "  float lvc = (lh > 1e-4 && ls > 1e-4) ? dot(hd / lh, hs / ls) : 1.0;\n"
    "  float u = sqrt(clamp((1.0 - lvc) * 0.5, 0.0, 1.0));\n"
    "  return texture(uAtmoSky, vec2(u, v)).rgb * uAtmoScale;\n"
    "}\n"
    "vec3 g3dAtmoSun(vec3 d){\n"   /* the disc (twice the real one), seen through the air */
    "  float c = dot(d, uAtmoSunDir); if (c < 0.99994 || d.y < -0.02) return vec3(0.0);\n"
    "  float e = smoothstep(0.99994, 0.99997, c);\n"
    "  return e * uAtmoSunDisc * texture(uAtmoT, atmoTransUV(uAtmoCamR, max(d.y, 0.0))).rgb;\n"
    "}\n";

/* ---- CPU mirror of the model: the two fixed tables and the colors -------------------------------------------- */

static struct {
    int on, inited, failed;
    float haze, dist, bright;
    int dirty;                       /* parameters changed: tables again */
    float K;
    float *tcpu, *mscpu;             /* RGB per texel */
    rhi_texture *tlut, *mslut;
    rhi_target *sky_rt;
    G3DShaderProgram *sky_sh, *ap_sh, *co_sh;
    rhi_target *ap_rt; int ap_w, ap_h;
    rhi_geometry *tri; rhi_buffer *tvb;
    float last_sun[3], last_r, last_E; int have_last;
    float camR, sun[3], E;           /* this frame */
    float top[3], hor[3]; int colors_ok;
} A = { 0, 0, 0, 1.0f, 1.0f, 1.0f, 1 };

static void c_medium(float h, float sR[3], float *sM, float ext[3]) {
    float hh = h > 0.0f ? h : 0.0f;
    float dR = expf(-hh / 8.0f), dM = expf(-hh / 1.2f), dO = 1.0f - fabsf(h - 25.0f) / 15.0f; if (dO < 0.0f) dO = 0.0f;
    static const float r[3] = { 5.802e-3f, 13.558e-3f, 33.1e-3f }, o[3] = { 0.650e-3f, 1.881e-3f, 0.085e-3f };
    *sM = 3.996e-3f * dM * A.haze;
    for (int i = 0; i < 3; i++) { sR[i] = r[i] * dR; ext[i] = sR[i] + *sM * 1.1111f + o[i] * dO; }
}
static float c_ray_sphere(const float ro[3], const float rd[3], float R) {
    float b = ro[0] * rd[0] + ro[1] * rd[1] + ro[2] * rd[2];
    float c = ro[0] * ro[0] + ro[1] * ro[1] + ro[2] * ro[2] - R * R, h = b * b - c;
    if (h < 0.0f) return -1.0f;
    h = sqrtf(h); float t0 = -b - h, t1 = -b + h;
    return t0 >= 0.0f ? t0 : (t1 >= 0.0f ? t1 : -1.0f);
}
static void c_trans_uv(float r, float mu, float *u, float *v) {
    float H = sqrtf(RTOP * RTOP - RB * RB), rho = sqrtf(fmaxf(r * r - RB * RB, 0.0f));
    float disc = r * r * (mu * mu - 1.0f) + RTOP * RTOP, d = fmaxf(0.0f, -r * mu + sqrtf(fmaxf(disc, 0.0f)));
    float dmin = RTOP - r, dmax = rho + H;
    *u = (d - dmin) / fmaxf(dmax - dmin, 1e-6f); *v = rho / H;
}
static void c_bilinear(const float *tab, int w, int h, float u, float v, float out[3]) {
    float x = u * w - 0.5f, y = v * h - 0.5f;
    if (x < 0) x = 0; if (y < 0) y = 0; if (x > w - 1) x = (float)(w - 1); if (y > h - 1) y = (float)(h - 1);
    int x0 = (int)x, y0 = (int)y, x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    float fx = x - x0, fy = y - y0;
    for (int i = 0; i < 3; i++) {
        float a = tab[(y0 * w + x0) * 3 + i] * (1 - fx) + tab[(y0 * w + x1) * 3 + i] * fx;
        float b = tab[(y1 * w + x0) * 3 + i] * (1 - fx) + tab[(y1 * w + x1) * 3 + i] * fx;
        out[i] = a * (1 - fy) + b * fy;
    }
}
static void c_trans(float r, float mu, float out[3]) { float u, v; c_trans_uv(r, mu, &u, &v); c_bilinear(A.tcpu, TW, TH, u, v, out); }
static void c_ms(float r, float muS, float out[3]) {
    float v = (r - RB) / (RTOP - RB); if (v < 0) v = 0; if (v > 1) v = 1;
    c_bilinear(A.mscpu, MSN, MSN, muS * 0.5f + 0.5f, v, out);
}

static void t_rows(void *ud, int b, int e) {
    (void)ud;
    float H = sqrtf(RTOP * RTOP - RB * RB);
    for (int y = b; y < e; y++) for (int x = 0; x < TW; x++) {
        float xm = (x + 0.5f) / TW, xr = (y + 0.5f) / TH;
        float rho = H * xr, r = sqrtf(rho * rho + RB * RB), dmin = RTOP - r, dmax = rho + H, d = dmin + xm * (dmax - dmin);
        float mu = d == 0.0f ? 1.0f : (H * H - rho * rho - d * d) / (2.0f * r * d);
        if (mu > 1) mu = 1; if (mu < -1) mu = -1;
        float ro[3] = { 0, r, 0 }, rd[3] = { sqrtf(fmaxf(1 - mu * mu, 0)), mu, 0 };
        float tmax = c_ray_sphere(ro, rd, RTOP); if (tmax < 0) tmax = 0;
        float od[3] = { 0, 0, 0 }; const int N = 40;
        for (int i = 0; i < N; i++) {
            float t = (i + 0.5f) / N * tmax, P[3] = { ro[0] + rd[0] * t, ro[1] + rd[1] * t, ro[2] + rd[2] * t };
            float sR[3], sM, ext[3]; c_medium(sqrtf(P[0] * P[0] + P[1] * P[1] + P[2] * P[2]) - RB, sR, &sM, ext);
            for (int k = 0; k < 3; k++) od[k] += ext[k] * tmax / N;
        }
        for (int k = 0; k < 3; k++) A.tcpu[(y * TW + x) * 3 + k] = expf(-od[k]);
    }
}
/* multiple scattering (Hillaire 5.5.2): from each point, the light of the sky around as if every bounce were
   isotropic; 64 directions, ground of albedo 0.3 */
static void ms_rows(void *ud, int b, int e) {
    (void)ud;
    for (int y = b; y < e; y++) for (int x = 0; x < MSN; x++) {
        float muS = ((x + 0.5f) / MSN) * 2.0f - 1.0f, r = RB + ((y + 0.5f) / MSN) * (RTOP - RB);
        float sun[3] = { sqrtf(fmaxf(1 - muS * muS, 0)), muS, 0 }, ro[3] = { 0, r, 0 };
        float Lsum[3] = { 0, 0, 0 }, Fsum[3] = { 0, 0, 0 };
        for (int i = 0; i < 8; i++) for (int j = 0; j < 8; j++) {
            float ct = 1.0f - 2.0f * (i + 0.5f) / 8.0f, stt = sqrtf(fmaxf(1 - ct * ct, 0)), ph = 6.2831853f * (j + 0.5f) / 8.0f;
            float rd[3] = { stt * cosf(ph), ct, stt * sinf(ph) };
            float tg = c_ray_sphere(ro, rd, RB), tt = c_ray_sphere(ro, rd, RTOP), tmax = tg > 0 ? tg : tt;
            if (tmax <= 0) continue;
            float L[3] = { 0, 0, 0 }, F[3] = { 0, 0, 0 }, T[3] = { 1, 1, 1 }; const int N = 20;
            for (int s = 0; s < N; s++) {
                float dt = tmax / N, t = (s + 0.5f) * dt, P[3] = { ro[0] + rd[0] * t, ro[1] + rd[1] * t, ro[2] + rd[2] * t };
                float pr = sqrtf(P[0] * P[0] + P[1] * P[1] + P[2] * P[2]), mus = (P[0] * sun[0] + P[1] * sun[1] + P[2] * sun[2]) / pr;
                float sR[3], sM, ext[3]; c_medium(pr - RB, sR, &sM, ext);
                float Ts[3]; c_trans(pr, mus, Ts);
                float shd = c_ray_sphere(P, sun, RB) > 0.0f ? 0.0f : 1.0f;
                for (int k = 0; k < 3; k++) {
                    float sc = sR[k] + sM, st = expf(-ext[k] * dt), ex = fmaxf(ext[k], 1e-7f);
                    float S = Ts[k] * shd * sc * 0.0795775f;   /* 1/(4 pi) */
                    L[k] += T[k] * (S - S * st) / ex;
                    F[k] += T[k] * (sc - sc * st) / ex;
                    T[k] *= st;
                }
            }
            if (tg > 0) {   /* the lit ground seen at the end of the ray */
                float P[3] = { ro[0] + rd[0] * tg, ro[1] + rd[1] * tg, ro[2] + rd[2] * tg };
                float mus = (P[0] * sun[0] + P[1] * sun[1] + P[2] * sun[2]) / RB, Ts[3]; c_trans(RB, mus, Ts);
                for (int k = 0; k < 3; k++) L[k] += T[k] * Ts[k] * fmaxf(mus, 0.0f) * 0.3f / 3.14159265f;
            }
            for (int k = 0; k < 3; k++) { Lsum[k] += L[k]; Fsum[k] += F[k]; }
        }
        for (int k = 0; k < 3; k++) {
            float l2 = Lsum[k] / 64.0f, f = Fsum[k] / 64.0f;
            A.mscpu[(y * MSN + x) * 3 + k] = l2 / (1.0f - fminf(f, 0.99f));
        }
    }
}
/* the sky in direction rd from height r (sun illuminance 1), as the GPU table does it */
static void c_sky(float r, const float rd[3], const float sun[3], float out[3]) {
    float ro[3] = { 0, r, 0 };
    float tg = c_ray_sphere(ro, rd, RB), tt = c_ray_sphere(ro, rd, RTOP), tmax = tg > 0 ? tg : tt;
    out[0] = out[1] = out[2] = 0; if (tmax <= 0) return;
    float c = rd[0] * sun[0] + rd[1] * sun[1] + rd[2] * sun[2], g = 0.8f, g2 = g * g;
    float pR = 0.0596831f * (1 + c * c), pM = 0.1193662f * (1 - g2) * (1 + c * c) / ((2 + g2) * powf(fmaxf(1 + g2 - 2 * g * c, 1e-4f), 1.5f));
    float T[3] = { 1, 1, 1 }, tp = 0; const int N = 30;
    for (int i = 0; i < N; i++) {
        float f = (i + 1.0f) / N, t1 = tmax * f * f, dt = t1 - tp, t = tp + dt * 0.5f; tp = t1;
        float P[3] = { ro[0] + rd[0] * t, ro[1] + rd[1] * t, ro[2] + rd[2] * t };
        float pr = sqrtf(P[0] * P[0] + P[1] * P[1] + P[2] * P[2]), mus = (P[0] * sun[0] + P[1] * sun[1] + P[2] * sun[2]) / pr;
        float sR[3], sM, ext[3]; c_medium(pr - RB, sR, &sM, ext);
        float Ts[3], M[3]; c_trans(pr, mus, Ts); c_ms(pr, mus, M);
        float shd = c_ray_sphere(P, sun, RB) > 0.0f ? 0.0f : 1.0f;
        for (int k = 0; k < 3; k++) {
            float S = Ts[k] * shd * (sR[k] * pR + sM * pM) + M[k] * (sR[k] + sM);
            float st = expf(-ext[k] * dt);
            out[k] += T[k] * (S - S * st) / fmaxf(ext[k], 1e-7f); T[k] *= st;
        }
    }
}
static float lum(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

static int build_tables(void) {
    if (!A.tcpu) A.tcpu = (float *)malloc(sizeof(float) * TW * TH * 3);
    if (!A.mscpu) A.mscpu = (float *)malloc(sizeof(float) * MSN * MSN * 3);
    if (!A.tcpu || !A.mscpu) return 0;
    g3d_jobs_parallel_for(TH, 4, t_rows, NULL);
    g3d_jobs_parallel_for(MSN, 2, ms_rows, NULL);
    if (A.K <= 0.0f) {   /* once, with the parameters of a clear day: the zenith of a sun at 45 degrees -> 0.16 */
        float s = 0.70710678f, sun[3] = { s, s, 0 }, up[3] = { 0, 1, 0 }, z[3];
        c_sky(RB + 0.001f, up, sun, z);
        A.K = 0.16f / fmaxf(lum(z), 1e-6f);
    }
    float *buf = (float *)malloc(sizeof(float) * TW * TH * 4);
    if (!buf) return 0;
    rhi_texture_desc d; memset(&d, 0, sizeof(d));
    d.format = RHI_FMT_RGBA16F; d.mip_levels = 1;
    d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR; d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP;
    if (!A.tlut) { d.width = TW; d.height = TH; A.tlut = rhi_texture_create(&d); }
    if (!A.mslut) { d.width = MSN; d.height = MSN; A.mslut = rhi_texture_create(&d); }
    if (!A.tlut || !A.mslut) { free(buf); return 0; }
    for (int i = 0; i < TW * TH; i++) { memcpy(buf + i * 4, A.tcpu + i * 3, 3 * sizeof(float)); buf[i * 4 + 3] = 1.0f; }
    rhi_texture_update(A.tlut, 0, 0, 0, 0, TW, TH, buf);
    for (int i = 0; i < MSN * MSN; i++) { memcpy(buf + i * 4, A.mscpu + i * 3, 3 * sizeof(float)); buf[i * 4 + 3] = 1.0f; }
    rhi_texture_update(A.mslut, 0, 0, 0, 0, MSN, MSN, buf);
    free(buf);
    return 1;
}

static int init_gpu(void) {
    if (A.inited) return !A.failed;
    A.inited = 1;
    A.sky_sh = g3d_shader_create(post_vert, skyview_frag);
    A.ap_sh = g3d_shader_create(post_vert, aerial_frag);
    A.co_sh = g3d_shader_create(post_vert, compose_frag);
    float tri[] = { -1, -1, 3, -1, -1, 3 }; int comps[1] = { 2 };
    A.tri = rhi_geometry_create_floats(RHI_USAGE_STATIC, tri, sizeof(tri), 1, comps, &A.tvb);
    rhi_target_desc td; memset(&td, 0, sizeof(td));
    td.width = SVW; td.height = SVH; td.color_format = RHI_FMT_RGBA16F;
    td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
    A.sky_rt = rhi_target_create(&td);
    if (!A.sky_sh || !A.ap_sh || !A.co_sh || !A.tri || !A.sky_rt) {
        g3d_log(G3D_LOG_WARN, "atmosphere: could not be set up (shaders or targets); the gradient sky stays\n");
        A.failed = 1; return 0;
    }
    return 1;
}

static void set_common(G3DShaderProgram *sh) {
    g3d_shader_set_vec4(sh, "uAtmo", vec4_make(RB, RTOP, A.haze, 0.0f));
}

void g3d_atmosphere_set(int on) {
    A.on = on ? 1 : 0; A.have_last = 0;
    g3d_ibl_invalidate();
}
void g3d_atmosphere_params(float haze, float distance, float brightness) {
    float h = haze > 0.0f ? haze : 1.0f, d = distance > 0.0f ? distance : 1.0f, b = brightness > 0.0f ? brightness : 1.0f;
    if (h != A.haze) A.dirty = 1;
    A.haze = h; A.dist = d; A.bright = b; A.have_last = 0;
    g3d_ibl_invalidate();
}
int g3d_atmosphere_active(void) { return A.on && A.inited && !A.failed && A.tlut && A.colors_ok; }

void g3d_atmosphere_update(G3DCamera *camera) {
    if (!A.on || !init_gpu()) return;
    if (A.dirty || !A.tlut) { if (!build_tables()) { A.failed = 1; return; } A.dirty = 0; A.have_last = 0; }
    float sd[3], sc[3];
    g3d_sky_get_sun(sd, sc);
    float l = sqrtf(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]); if (l < 1e-6f) { sd[0] = 0; sd[1] = 1; sd[2] = 0; l = 1; }
    for (int i = 0; i < 3; i++) A.sun[i] = sd[i] / l;
    A.E = lum(sc); if (A.E <= 0.0f) A.E = 0.0f;
    float cy = camera ? camera->position.y : 0.0f;
    A.camR = RB + fmaxf(cy * A.dist * 0.001f, 0.0f) + 0.0002f;
    if (A.camR > RTOP - 0.01f) A.camR = RTOP - 0.01f;
    int changed = !A.have_last || fabsf(A.camR - A.last_r) > 0.01f || fabsf(A.E - A.last_E) > 0.01f * fmaxf(A.last_E, 0.01f)
               || A.sun[0] * A.last_sun[0] + A.sun[1] * A.last_sun[1] + A.sun[2] * A.last_sun[2] < 0.999995f;
    if (!changed) return;
    A.have_last = 1; A.last_r = A.camR; A.last_E = A.E; memcpy(A.last_sun, A.sun, sizeof(A.sun));

    /* the sky seen from here, on the GPU */
    int prev_vp[4]; uint32_t prev_fbo = rhi_gl_target_current(); rhi_get_viewport(prev_vp);
    rhi_target_bind(A.sky_rt);
    rhi_viewport(0, 0, SVW, SVH);
    rhi_set_depth_test(0); rhi_set_cull(RHI_CULL_NONE); rhi_set_blend(RHI_BLEND_NONE);
    g3d_shader_use(A.sky_sh);
    set_common(A.sky_sh);
    rhi_texture_bind(A.tlut, 0); g3d_shader_set_int(A.sky_sh, "uAtmoT", 0);
    rhi_texture_bind(A.mslut, 1); g3d_shader_set_int(A.sky_sh, "uAtmoMS", 1);
    g3d_shader_set_float(A.sky_sh, "uCamR", A.camR);
    g3d_shader_set_vec3(A.sky_sh, "uSunDir", vec3_make(A.sun[0], A.sun[1], A.sun[2]));
    rhi_draw(A.tri, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();
    rhi_gl_target_bind_raw(prev_fbo);
    rhi_viewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    rhi_set_depth_test(1);

    /* the same on the CPU for the colors other things use (fog, clouds' ambient, stars) */
    float s = A.E * A.K * A.bright, up[3] = { 0, 1, 0 }, z[3], h[3] = { 0, 0, 0 };
    c_sky(A.camR, up, A.sun, z);
    for (int i = 0; i < 8; i++) {   /* 2 degrees over the horizon, all around */
        float a = 6.2831853f * (i + 0.5f) / 8.0f, ce = 0.99939f, se = 0.0349f, rd[3] = { ce * cosf(a), se, ce * sinf(a) }, c[3];
        c_sky(A.camR, rd, A.sun, c);
        for (int k = 0; k < 3; k++) h[k] += c[k] / 8.0f;
    }
    for (int k = 0; k < 3; k++) { A.top[k] = z[k] * s; A.hor[k] = h[k] * s; }
    A.colors_ok = 1;
    g3d_ibl_invalidate();   /* the environment is the sky (the IBL keeps its own pace) */
}

void g3d_atmosphere_bind_sky(G3DShaderProgram *sh, int unit_t, int unit_sky) {
    set_common(sh);
    rhi_texture_bind(A.tlut, unit_t); g3d_shader_set_int(sh, "uAtmoT", unit_t);
    rhi_texture_bind(rhi_target_color(A.sky_rt), unit_sky); g3d_shader_set_int(sh, "uAtmoSky", unit_sky);
    g3d_shader_set_float(sh, "uAtmoCamR", A.camR);
    g3d_shader_set_vec3(sh, "uAtmoSunDir", vec3_make(A.sun[0], A.sun[1], A.sun[2]));
    g3d_shader_set_float(sh, "uAtmoScale", A.E * A.K * A.bright);
    float disc = A.E * A.bright * 8.0f;
    g3d_shader_set_vec3(sh, "uAtmoSunDisc", vec3_make(disc, disc, disc));
}

int g3d_atmosphere_colors(float top[3], float horizon[3]) {
    if (!g3d_atmosphere_active()) return 0;
    if (top) memcpy(top, A.top, sizeof(A.top));
    if (horizon) memcpy(horizon, A.hor, sizeof(A.hor));
    return 1;
}

void g3d_atmosphere_aerial_pass(rhi_texture *depth, Mat4 inv_vp, Vec3 cam, int w, int h, rhi_target *dst) {
    if (!g3d_atmosphere_active() || !depth || !dst || w <= 0 || h <= 0) return;
    if (!A.ap_rt || A.ap_w != w || A.ap_h != h) {
        if (A.ap_rt) rhi_target_destroy(A.ap_rt);
        rhi_target_desc td; memset(&td, 0, sizeof(td));
        td.width = (uint32_t)w; td.height = (uint32_t)h; td.color_format = RHI_FMT_RGBA16F;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_NEAREST; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        A.ap_rt = rhi_target_create(&td); A.ap_w = w; A.ap_h = h;
        if (!A.ap_rt) return;
    }
    rhi_set_depth_test(0); rhi_set_cull(RHI_CULL_NONE); rhi_set_blend(RHI_BLEND_NONE);
    rhi_target_bind(A.ap_rt);
    rhi_viewport(0, 0, w, h);
    G3DShaderProgram *sh = A.ap_sh;
    g3d_shader_use(sh);
    set_common(sh);
    rhi_texture_bind(A.tlut, 0); g3d_shader_set_int(sh, "uAtmoT", 0);
    rhi_texture_bind(A.mslut, 1); g3d_shader_set_int(sh, "uAtmoMS", 1);
    rhi_texture_bind(depth, 2); g3d_shader_set_int(sh, "uDepth", 2);
    g3d_shader_set_mat4(sh, "uInvViewProj", inv_vp);
    g3d_shader_set_vec3(sh, "uCamPos", cam);
    g3d_shader_set_vec2(sh, "uFullSize", (float)w, (float)h);
    g3d_shader_set_float(sh, "uCamR", A.camR);
    g3d_shader_set_vec3(sh, "uSunDir", vec3_make(A.sun[0], A.sun[1], A.sun[2]));
    g3d_shader_set_float(sh, "uKm", A.dist * 0.001f);
    g3d_shader_set_float(sh, "uScale", A.E * A.K * A.bright);
    rhi_draw(A.tri, RHI_TOPO_TRIANGLES, 0, 3);

    rhi_target_bind(dst);
    rhi_viewport(0, 0, w, h);
    rhi_set_blend_custom(RHI_BF_ONE, RHI_BF_SRC_ALPHA, RHI_BF_ZERO, RHI_BF_ONE, RHI_BOP_ADD, RHI_BOP_ADD);
    g3d_shader_use(A.co_sh);
    rhi_texture_bind(rhi_target_color(A.ap_rt), 0); g3d_shader_set_int(A.co_sh, "uAP", 0);
    g3d_shader_set_vec2(A.co_sh, "uFullSize", (float)w, (float)h);
    rhi_draw(A.tri, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_set_depth_test(1);
}

void g3d_atmosphere_shutdown(void) {
    if (A.sky_sh) g3d_shader_free(A.sky_sh);
    if (A.ap_sh) g3d_shader_free(A.ap_sh);
    if (A.co_sh) g3d_shader_free(A.co_sh);
    if (A.ap_rt) rhi_target_destroy(A.ap_rt);
    if (A.sky_rt) rhi_target_destroy(A.sky_rt);
    if (A.tlut) rhi_texture_destroy(A.tlut);
    if (A.mslut) rhi_texture_destroy(A.mslut);
    if (A.tri) rhi_geometry_destroy(A.tri);
    if (A.tvb) rhi_buffer_destroy(A.tvb);
    free(A.tcpu); free(A.mscpu);
    A.sky_sh = A.ap_sh = A.co_sh = NULL; A.ap_rt = NULL; A.sky_rt = NULL; A.tlut = A.mslut = NULL; A.tri = NULL; A.tvb = NULL;
    A.tcpu = A.mscpu = NULL; A.inited = A.failed = 0; A.dirty = 1; A.colors_ok = 0; A.have_last = 0;
}

#else   /* PS Vita: no atmosphere */
void g3d_atmosphere_set(int on) { (void)on; }
void g3d_atmosphere_params(float haze, float distance, float brightness) { (void)haze; (void)distance; (void)brightness; }
int  g3d_atmosphere_active(void) { return 0; }
void g3d_atmosphere_update(G3DCamera *camera) { (void)camera; }
const char *g3d_atmosphere_sky_glsl = "";
void g3d_atmosphere_bind_sky(G3DShaderProgram *sh, int unit_t, int unit_sky) { (void)sh; (void)unit_t; (void)unit_sky; }
int  g3d_atmosphere_colors(float top[3], float horizon[3]) { (void)top; (void)horizon; return 0; }
void g3d_atmosphere_aerial_pass(rhi_texture *depth, Mat4 inv_vp, Vec3 cam, int w, int h, rhi_target *dst) { (void)depth; (void)inv_vp; (void)cam; (void)w; (void)h; (void)dst; }
void g3d_atmosphere_shutdown(void) {}
#endif
