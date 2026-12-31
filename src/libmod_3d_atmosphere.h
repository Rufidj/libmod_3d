/*
 * libmod_3d_atmosphere.h - Physically based sky and aerial perspective (G3D_SET_ATMOSPHERE)
 *
 * The model of Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique" (EGSR 2020):
 * Rayleigh + Mie + ozone over a curved Earth, with multiple scattering. Two tables depend only on the parameters and
 * are made on the CPU (transmittance 256x64, multiple scattering 32x32); the sky as seen from the camera (192x108) is
 * redrawn on the GPU when the sun or the camera height change. The sky dome, the IBL capture, the fog color and the
 * clouds' ambient read from there; distant things take the air between them and the camera (aerial perspective) in a
 * full screen pass over the opaque scene.
 */
#ifndef LIBMOD_3D_ATMOSPHERE_H
#define LIBMOD_3D_ATMOSPHERE_H

#include "libmod_3d_camera.h"
#include "libmod_3d_math.h"
#include "libmod_3d_shader.h"

void g3d_atmosphere_set(int on);
/* haze: aerosols (Mie) x, 1 = clear day, 3-6 = hazy summer, 10+ = smog; distance: world units -> meters x (1 = a unit
   is a meter; > 1 makes the haze come closer, for worlds smaller than the real thing); brightness: sky x (1 = the
   engine's usual range for a sun of intensity ~2) */
void g3d_atmosphere_params(float haze, float distance, float brightness);
int  g3d_atmosphere_active(void);

/* Start of the frame (before the IBL capture): tables up to date, sky seen from this camera, CPU colors. */
void g3d_atmosphere_update(G3DCamera *camera);

/* GLSL for the sky dome: declares uAtmo*, uAtmoSky, uAtmoT and g3dAtmoSky(dir) / g3dAtmoSun(dir). */
extern const char *g3d_atmosphere_sky_glsl;
/* Binds the tables (units: transmittance, sky view) and sets the uniforms of g3d_atmosphere_sky_glsl. */
void g3d_atmosphere_bind_sky(G3DShaderProgram *sh, int unit_t, int unit_sky);

/* Colors of the sky at the zenith and at the horizon (averaged around), in the same scale the dome draws. 0 = off. */
int  g3d_atmosphere_colors(float top[3], float horizon[3]);

/* Aerial perspective over dst (the HDR target): depth = its depth texture, inv_vp/cam of this frame. Leaves dst bound. */
void g3d_atmosphere_aerial_pass(rhi_texture *depth, Mat4 inv_vp, Vec3 cam, int w, int h, rhi_target *dst);

/* Aerial perspective inside a shader of its own, for what is drawn after the full screen pass and leaves no depth
   (water): put G3D_ATMO_AERIAL_GLSL after #version and, at the end, color = g3dAerial(world pos - camera, color).
   It costs 6 steps of the integral per pixel, only while the atmosphere is on. Units: transmittance, multiple
   scattering. */
void g3d_atmosphere_bind_aerial(G3DShaderProgram *sh, int unit_t, int unit_ms);

void g3d_atmosphere_shutdown(void);

#ifndef VITA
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

#define G3D_ATMO_AERIAL_GLSL ATMO_COMMON ATMO_INTEGRATE \
    "uniform int uAtmoAP; uniform float uAtmoCamR; uniform vec3 uAtmoSunDir; uniform float uAtmoKm; uniform float uAtmoScale;\n" \
    "vec3 g3dAerial(vec3 v, vec3 col){\n" \
    "  float d = length(v); if (uAtmoAP == 0 || d < 1e-3) return col;\n" \
    "  vec3 T; vec3 L = atmoIntegrate(vec3(0.0, uAtmoCamR, 0.0), v / d, d * uAtmoKm, uAtmoSunDir, 6, 1.0, T);\n" \
    "  return col * dot(T, vec3(0.3333333)) + L * uAtmoScale; }\n"
#else
#define G3D_ATMO_AERIAL_GLSL "vec3 g3dAerial(vec3 v, vec3 col){ return col; }\n"
#endif

#endif
