/*
 * libmod_3d_fx.c - smoke, flames and sparks (see libmod_3d_fx.h).
 */
unsigned int g3d_ticks(void);   /* effects clock (scale and pause: g3d_set_time_scale) */
#include "libmod_3d_fx.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_math.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_heat.h"
#include "libmod_3d_light.h"
#include "libmod_3d_jobs.h"
#include <SDL.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#define FX_MAX 6144
typedef struct { float x, y, z, vx, vy, vz, rx, ry, rz, age, life, s0, s1, alpha, stretch, seed; int kind, pal, alive; } FxP;
static FxP g_fx[FX_MAX];
static int g_fx_head = 0;
static int g_fx_act[FX_MAX], g_fx_nact = 0;      /* slots with a live particle: the 6144 are not walked every frame */
static unsigned int g_fx_seed = 987654321u;
/* xorshift32: an LCG's consecutive values are correlated, and directions drawn from them fell on a few
   planes (an explosion's smoke split into two balls) */
static float fxr(void) { g_fx_seed ^= g_fx_seed << 13; g_fx_seed ^= g_fx_seed >> 17; g_fx_seed ^= g_fx_seed << 5; return (float)(g_fx_seed >> 8) / 16777215.0f; }

void g3d_fx_emit(int kind, int pal, float x, float y, float z, float vx, float vy, float vz,
                 float life, float size0, float size1, float alpha, float stretch, float rvx, float rvy, float rvz) {
    if (!g_fx[g_fx_head].alive) g_fx_act[g_fx_nact++] = g_fx_head;      /* if it was still alive it is already in the list */
    FxP *p = &g_fx[g_fx_head]; g_fx_head = (g_fx_head + 1) % FX_MAX;
    p->x = x; p->y = y; p->z = z; p->vx = vx; p->vy = vy; p->vz = vz;
    p->age = 0; p->life = life > 0.02f ? life : 0.02f; p->s0 = size0; p->s1 = size1; p->alpha = alpha; p->stretch = stretch;
    p->rx = rvx; p->ry = rvy; p->rz = rvz; p->seed = fxr(); p->kind = kind; p->pal = pal; p->alive = 1;
}
/* ---- explosions: one call emits the whole effect; the engine keeps the flash light and the hot air ---- */
#define FX_BOOM_MAX 16
typedef struct { float x, y, z, size, seed; unsigned int t0; int alive; } FxBoom;
static FxBoom g_boom[FX_BOOM_MAX];
static int g_boom_head = 0;
#define BOOM_LIFE 1.6f   /* seconds of light and heat */
#define BOOM_VOL_LIFE 2.4f   /* seconds the volumetric fireball (and the soot it turns into) lasts */

/* PC: the fireball is a volume (raymarched, see fx_ball_frag); PS Vita, G3D_FX_FLAT=1 or a failed shader:
   the old billboards */
static int g_fx_ball_ok = -1;
static int fx_ball_volumetric(void) {
#ifdef __vita__
    return 0;
#else
    if (g_fx_ball_ok < 0) { const char *e = getenv("G3D_FX_FLAT"); g_fx_ball_ok = (e && atoi(e)) ? 0 : 1; }
    return g_fx_ball_ok;
#endif
}

static void rnd_dir(float *dx, float *dy, float *dz, float up_bias) {
    float x, y, z, l;
    do { x = fxr() * 2.0f - 1.0f; y = fxr() * 2.0f - 1.0f; z = fxr() * 2.0f - 1.0f; l = x*x + y*y + z*z; } while (l > 1.0f || l < 0.01f);
    l = 1.0f / sqrtf(l); x *= l; y *= l; z *= l;
    y = fabsf(y) * (1.0f - up_bias) + up_bias * (0.4f + 0.6f * fabsf(y));   /* mostly upwards: the ground stops the rest */
    l = 1.0f / sqrtf(x*x + y*y + z*z); *dx = x * l; *dy = y * l; *dz = z * l;
}

void g3d_fx_explosion(float x, float y, float z, float size) {
    float S = size > 0.05f ? size : 1.0f, dx, dy, dz, sp;
    FxBoom *b = &g_boom[g_boom_head]; g_boom_head = (g_boom_head + 1) % FX_BOOM_MAX;
    b->x = x; b->y = y; b->z = z; b->size = S; b->t0 = g3d_ticks(); b->alive = 1; b->seed = fxr();
    if (!fx_ball_volumetric()) {
    for (int i = 0; i < 4; i++)                                   /* white-hot flash */
        g3d_fx_emit(5, 0, x + (fxr() - 0.5f) * 0.2f * S, y + (fxr() - 0.5f) * 0.2f * S, z + (fxr() - 0.5f) * 0.2f * S,
                    0, S * 0.8f, 0, 0.20f + fxr() * 0.08f, S * 1.3f, S * 2.4f, 1.0f, 0.0f, 0, 0, 0);
    for (int i = 0; i < 22; i++) {                                /* fireball */
        rnd_dir(&dx, &dy, &dz, 0.35f); sp = S * (2.5f + fxr() * 4.5f);
        g3d_fx_emit(5, 0, x + dx * 0.3f * S, y + dy * 0.3f * S, z + dz * 0.3f * S, dx * sp, dy * sp, dz * sp,
                    0.45f + fxr() * 0.5f, S * (0.6f + fxr() * 0.3f), S * (1.3f + fxr() * 0.5f), 1.0f, 0.0f, 0, 0, 0);
    }
    }
    for (int i = 0; i < 30; i++) {                                /* soot that rises out of the fireball as a column */
        rnd_dir(&dx, &dy, &dz, 0.6f); sp = S * (0.8f + fxr() * 2.8f);
        float lift = S * (0.6f + fxr() * 2.6f);                   /* each puff its own rise: a column, not a ball */
        g3d_fx_emit(0, 1, x + dx * 0.5f * S, y + dy * 0.5f * S, z + dz * 0.5f * S, dx * sp * 0.7f, dy * sp + lift, dz * sp * 0.7f,
                    3.5f + fxr() * 3.5f, S * (0.5f + fxr() * 0.4f), S * (2.0f + fxr() * 1.6f), 0.72f, 0.0f, 0, 0, 0);
    }
    for (int i = 0; i < 12; i++) {                                /* dust pushed along the ground */
        float a = fxr() * 6.2832f; sp = S * (4.0f + fxr() * 4.0f);
        g3d_fx_emit(0, 2, x + cosf(a) * 0.4f * S, y + 0.1f * S, z + sinf(a) * 0.4f * S, cosf(a) * sp, 0.3f * S, sinf(a) * sp,
                    1.8f + fxr() * 1.5f, S * 0.7f, S * (3.0f + fxr() * 1.5f), 0.28f, 0.0f, 0, 0, 0);
    }
    for (int i = 0; i < 45; i++) {                                /* sparks */
        rnd_dir(&dx, &dy, &dz, 0.2f); sp = sqrtf(S) * (8.0f + fxr() * 12.0f);
        g3d_fx_emit(2, fxr() < 0.7f ? 2 : 0, x, y + 0.2f * S, z, dx * sp, dy * sp, dz * sp,
                    0.6f + fxr() * 1.0f, 0.05f + 0.02f * S, 0.02f, 1.0f, 4.0f, 0, 0, 0);
    }
    for (int i = 0; i < 25; i++) {                                /* embers floating down the smoke */
        rnd_dir(&dx, &dy, &dz, 0.4f); sp = S * (1.5f + fxr() * 4.0f);
        g3d_fx_emit(4, 2, x, y + 0.3f * S, z, dx * sp, dy * sp, dz * sp,
                    1.5f + fxr() * 1.8f, 0.04f * S + 0.02f, 0.02f, 1.0f, 0.6f, 0, 0, 0);
    }
}

/* the flash lights the surroundings and fades in a second (frame lights, like the fires) */
void g3d_fx_frame_lights(Vec3 cam) {
    unsigned int now = g3d_ticks();
    for (int i = 0; i < FX_BOOM_MAX; i++) {
        FxBoom *b = &g_boom[i]; if (!b->alive) continue;
        float age = (float)(now - b->t0) / 1000.0f;
        if (age > BOOM_LIFE) { b->alive = 0; continue; }
        float dx = b->x - cam.x, dy = b->y - cam.y, dz = b->z - cam.z;
        if (dx*dx + dy*dy + dz*dz > 250.0f * 250.0f) continue;
        G3DFrameLight *L = g3d_frame_light_add(); if (!L) return;
        L->type = G3D_LIGHT_TYPE_POINT; L->lid = -1;
        L->pos = vec3_make(b->x, b->y + b->size * (0.6f + age), b->z);
        L->dir = vec3_make(0, -1, 0);
        L->col[0] = 1.0f; L->col[1] = 0.62f - 0.2f * age / BOOM_LIFE; L->col[2] = 0.28f - 0.15f * age / BOOM_LIFE;
        /* the range already grows with the size: with the intensity growing as much, a big one (a depot, a comet)
           left the whole screen white for a second. sqrt: the same for size 1, a third for size 7 */
        float si = sqrtf(b->size);
        L->intensity = 12.0f * si * expf(-age * 5.0f) + 1.5f * si * (1.0f - age / BOOM_LIFE);
        L->range = 10.0f + 12.0f * b->size; L->cone = 0.0f;
    }
}

void g3d_fx_clear(void) { memset(g_fx, 0, sizeof(g_fx)); g_fx_head = 0; g_fx_nact = 0; }

#ifndef VITA
#define VF 12   /* floats per vertex: pos3 uv2 p4 a3 (alpha, stretched, size) */
static G3DShaderProgram *g_fx_shader = NULL;
static rhi_geometry *g_fx_geo = NULL; static rhi_buffer *g_fx_rvb = NULL;
static float *g_fx_buf = NULL;

static const char *fx_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV; layout(location=2) in vec4 aP; layout(location=3) in vec3 aA;\n"
    "uniform mat4 uVP; out vec2 vUV; out vec4 vP; out vec3 vA; out vec3 vW; out vec4 vClip;\n"
    "void main(){ vUV=aUV; vP=aP; vA=aA; vW=aPos; vClip = uVP * vec4(aPos,1.0); gl_Position = vClip; }\n";

/* Smoke is LIT: a normal is made from the puff's own density (sphere + domain-warped noise, through the
   screen derivatives) and lit by the sun with wrap lighting, the sky ambient from above, and light that
   comes through the thin edges against the sun. It erodes as it ages (breaks into wisps instead of fading
   as a disc). Young soot glows with the fire under it. Flames use a blackbody ramp in HDR (they bloom) and
   their cooled tips darken what is behind. Everything fades where it meets the opaque scene (soft
   particles) and goes into the fog. */
static const char *fx_frag =
    "#version 330 core\n"
    "in vec2 vUV; in vec4 vP; in vec3 vA; in vec3 vW; in vec4 vClip; out vec4 F;\n"
    "uniform sampler2D uNoise; uniform sampler2D uDepthTex; uniform int uHasDepth; uniform mat4 uInvViewProj; uniform vec3 uCamPos;\n"
    "uniform vec3 uSunV; uniform vec3 uUpV; uniform vec3 uSunColor; uniform vec3 uAmbient; uniform float uFlipY;\n"
    "uniform int uFogEnabled; uniform vec3 uFogColor; uniform float uFogStart; uniform float uFogEnd; uniform float uTime;\n"
    "float hash(vec2 p){ return fract(sin(dot(p, vec2(127.1,311.7))) * 43758.5453); }\n"
    "float vn(vec2 p){ vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);\n"
    "  return mix(mix(hash(i),hash(i+vec2(1,0)),f.x), mix(hash(i+vec2(0,1)),hash(i+vec2(1,1)),f.x), f.y); }\n"
    "float fbm(vec2 p){ float s=0.0,a=0.5; for(int i=0;i<4;i++){ s+=a*vn(p); p=p*2.03+vec2(1.7,9.2); a*=0.5; } return s; }\n"
    /* uNoise: baked tileable gradient-noise fbm (r = detail, g/b = warp, a = low-frequency relief); one
       texture read instead of dozens of noise evaluations per pixel. 8 noise cells per texture repeat. */
    "vec4 NZ(vec2 q){ return texture(uNoise, q * 0.125); }\n"
    "float h3(vec3 p){ p=fract(p*0.3183099+0.1); p*=17.0; return fract(p.x*p.y*p.z*(p.x+p.y+p.z)); }\n"
    "float vn3(vec3 x){ vec3 i=floor(x), f=fract(x); f=f*f*(3.0-2.0*f);\n"
    "  return mix(mix(mix(h3(i),h3(i+vec3(1,0,0)),f.x), mix(h3(i+vec3(0,1,0)),h3(i+vec3(1,1,0)),f.x), f.y),\n"
    "             mix(mix(h3(i+vec3(0,0,1)),h3(i+vec3(1,0,1)),f.x), mix(h3(i+vec3(0,1,1)),h3(i+vec3(1,1,1)),f.x), f.y), f.z); }\n"
    "float billow(vec2 p, float seed, float age){\n"
    "  float r2 = dot(p,p); vec2 q = p*1.3 + vec2(seed*17.0, seed*9.0 + age*0.6);\n"
    "  return sqrt(max(1.0 - r2, 0.0))*0.9 + NZ(q).a*1.3;\n"
    "}\n"
    "float soft(float range){\n"
    "  if (uHasDepth == 0) return 1.0;\n"
    "  vec2 uv = vClip.xy / vClip.w * 0.5 + 0.5;\n"
    "  float d = texture(uDepthTex, uv).r;\n"
    "  vec4 w = uInvViewProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);\n"
    "  return clamp((length(w.xyz / w.w - uCamPos) - length(vW - uCamPos)) / range, 0.0, 1.0);\n"
    "}\n"
    "float fogf(){ if (uFogEnabled == 0) return 0.0;\n"
    "  return clamp((length(vW - uCamPos) - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0); }\n"
    "vec3 pal3(int pal){\n"
    "  if (pal==1) return vec3(0.30,0.60,1.0); if (pal==2) return vec3(1.0,0.55,0.10); if (pal==3) return vec3(0.85,0.35,1.0);\n"
    "  if (pal==4) return vec3(1.0,0.18,0.12); if (pal==5) return vec3(0.25,1.0,0.35); if (pal==6) return vec3(1.0); return vec3(1.0,0.92,0.55); }\n"
    "void main(){\n"
    "  float age=vP.x, seed=vP.y; int kind=int(vP.z+0.5); int pal=int(vP.w+0.5);\n"
    "  float alpha=vA.x; float stretched=vA.y; float size=vA.z;\n"
    "  vec2 p = vUV*2.0-1.0;\n"
    "  if (kind==0) {\n"                                   /* ---- smoke ---- */
    "    float r2 = dot(p,p);\n"
    "    vec2 q = p*1.25 + vec2(seed*17.0, seed*9.0);\n"
    "    vec2 w = vec2(NZ(q + vec2(0.0, age*0.9)).g, NZ(q + vec2(5.2, 1.3 - age*0.7)).b);\n"
    "    float n = NZ(q*1.1 + 1.7*w).r;\n"
    "    if (r2 > 1.0) discard;\n"
    /* the outline is noise too: no puff shows its disc, not even a young one */
    "    float rd = sqrt(r2) * 1.18 + (w.x - 0.5)*0.55;\n"
    "    float sph = sqrt(max(1.0 - rd*rd, 0.0));\n"
    "    float dens = sph*(0.50 + 0.95*n) - age*0.42 - 0.10;\n"   /* erodes with age */
    "    float a = smoothstep(0.0, 0.50, dens);\n"
    "    if (a < 0.004) discard;\n"
    /* relief of the puff (sphere + low-frequency billows), its gradient by finite differences in the
       billboard plane, turned by the puff's own rotation (the same angle the CPU used) into view space */
    "    vec2 e = vec2(0.06, 0.0);\n"
    "    float h0 = billow(p, seed, age), hx = billow(p + e.xy, seed, age), hy = billow(p + e.yx, seed, age);\n"
    "    vec2 g = vec2(hx - h0, hy - h0) / e.x;\n"
    "    float ang = seed*6.2832 + age*(seed - 0.5)*3.0; float c = cos(ang), sn = sin(ang);\n"
    "    vec2 gs = vec2(g.x*c - g.y*sn, g.x*sn + g.y*c);\n"
    "    vec3 N = normalize(vec3(-gs*0.55, 1.0));\n"

    "    float diff = pow(clamp(dot(N, uSunV)*0.5 + 0.5, 0.0, 1.0), 1.7);\n"
    "    float thru = pow(clamp(-uSunV.z, 0.0, 1.0), 3.0) * (1.0 - a) * 0.9;\n"   /* sun behind the smoke: bright edges */
    "    float up = dot(N, uUpV)*0.5 + 0.5;\n"
    "    vec3 alb = (pal==1) ? vec3(0.15,0.145,0.14) : (pal==2 ? vec3(0.34,0.33,0.32) : vec3(0.62,0.62,0.64));\n"
    "    vec3 col = alb * (uAmbient*(0.45 + 0.75*up) + uSunColor*(diff*0.95 + thru));\n"
    "    col *= 0.75 + 0.35*n;\n"
    "    if (pal != 0) col += vec3(1.0,0.30,0.06) * pow(max(1.0 - age*3.2, 0.0), 2.0) * (1.0 - smoothstep(-0.9, 0.5, p.y)) * (pal==1 ? 1.2 : 0.8) * (0.4 + n);\n"
    "    col = mix(col, uFogColor, fogf());\n"
    "    F = vec4(col, a * alpha * soft(max(size*0.45, 0.15)));\n"
    "  } else if (kind==3) {\n"                            /* ---- water spray ---- */
    "    float r = length(p);\n"
    "    float n = fbm(p*2.4 + vec2(seed*13.0, seed*7.0 - age*0.8));\n"
    "    float gotas = smoothstep(0.62, 0.95, vn(p*9.0 + seed*31.0));\n"      /* loose drops at the edge */
    "    float a = 1.0 - smoothstep(0.15, 1.0, r + (n-0.5)*1.2);\n"
    "    a = max(a * (0.55 + 0.6*n), gotas * (1.0 - smoothstep(0.5, 1.0, r)) * 0.8);\n"
    "    vec3 col = (pal==1) ? vec3(0.80,0.86,0.92) : vec3(0.93,0.97,1.0);\n"
    "    col *= (0.86 + 0.24*n) * (1.0 - 0.12*smoothstep(-0.5,0.9,p.y));\n"
    "    col *= clamp(uAmbient*0.8 + uSunColor*0.6, 0.0, 1.3);\n"
    "    col = mix(col, uFogColor, fogf());\n"
    "    F = vec4(col, a*alpha*(pal==1 ? 0.55 : 0.9) * soft(max(size*0.4, 0.1)));\n"
    "  } else if (kind==1 || kind==5) {\n"                 /* ---- flame (1) / fireball (5) ---- */
    "    float body; float T;\n"
    "    vec2 q = p*1.6 + vec2(seed*23.0, seed*5.0 - age*3.4);\n"
    "    vec4 wz = NZ(q*0.7 + vec2(age, -age));\n"
    "    float n = NZ(q + 0.8*wz.gb).r;\n"
    "    float n2 = NZ(p*5.5 + vec2(seed*41.0, -age*7.0)).a;\n"
    "    if (kind==1 && stretched < 0.5) {\n"              /* upright flame: the quad is its cross-section; the ray is marched */
    "      float cx = vUV.x - 0.5, v = vUV.y, t = uTime*(0.9 + seed*0.3) + seed*10.0;\n"   /* through its depth, in 3D */
    "      vec2 sw = (vec2(vn3(vec3(v*1.8 - t*1.4, seed*3.0, 0.5)), vn3(vec3(v*1.8 - t*1.2, seed*3.0 + 5.0, 2.5))) - 0.5)*0.75*v;\n"
    "      float wd = mix(0.44, 0.20, pow(v, 1.5));\n"
    "      if (abs(cx - sw.x) > wd*1.6 + 0.08) discard;\n"
    "      vec3 col = vec3(0.0); float tr = 1.0, fade = clamp(1.2 - age*1.1, 0.0, 1.0) * smoothstep(0.0, 0.10, v) * (1.0 - smoothstep(0.40, 0.95, v));\n"
    "      for (int i = 0; i < 8; i++) {\n"
    "        vec3 P = vec3(cx, v, (float(i) + 0.5)/8.0 - 0.5);\n"
    "        vec3 q = vec3(P.x*2.8, P.y*2.0 - t*1.9, P.z*2.8) + seed*7.0;\n"
    "        q.xz += 0.7*(vec2(vn3(q*0.8), vn3(q*0.8 + 3.1)) - 0.5);\n"
    "        float n = vn3(q*1.5)*0.78 + vn3(q*3.1 + 1.7)*0.22;\n"
    "        float shape = 1.0 - smoothstep(0.0, 1.0, length(P.xz - sw)/wd);\n"
    "        float Ti = clamp(shape*1.45 - v*1.05 + (n - 0.5)*(0.9 + 0.5*v), 0.0, 1.0) * fade;\n"
    "        float ai = smoothstep(0.06, 0.30, Ti);\n"
    "        if (ai < 0.002) continue;\n"
    "        vec3 e = vec3(smoothstep(0.0,0.30,Ti), 0.88*smoothstep(0.18,0.72,Ti), 0.70*smoothstep(0.55,1.0,Ti)) * (0.32 + 1.15*Ti*Ti);\n"
    "        float k = ai * 0.30;\n"                         /* 1/8 of the depth, a little denser than the old sheet */
    "        col += tr * e * k * 1.4; tr *= 1.0 - k*0.5;\n"
    "      }\n"
    "      float A = (1.0 - tr) * alpha * soft(max(size*0.35, 0.1));\n"
    "      if (A < 0.003) discard;\n"
    "      col *= alpha * soft(max(size*0.35, 0.1)) * (1.0 - fogf()*0.85);\n"
    "      F = vec4(col, A*0.8);\n"
    "      return;\n"
    "    } else if (stretched > 0.5) {\n"                  /* tongue: wide at the origin (x=0), thin at the tip (x=1) */
    "      float t = vUV.x; float wd = pow(max(1.0-t,0.0),0.7)*0.95 + 0.04;\n"
    "      body = (1.0 - smoothstep(0.2, 1.0, abs(p.y)/wd + (n-0.5)*0.8)) * smoothstep(0.0,0.07,t) * (1.0 - smoothstep(0.5,1.0,t));\n"
    "    } else {\n"
    "      float wy = clamp((p.y + 1.0)*0.5, 0.0, 1.0);\n"
    "      body = 1.0 - smoothstep(0.1, 1.0, length(vec2(p.x / mix(1.05, 0.40, wy), p.y)) + (n-0.5)*1.1);\n"
    "      body *= 1.0;\n"
    "    }\n"
    "    if (body >= 0.0) T = clamp(body * (1.15 - age*1.05) * (0.65 + 0.7*n) + (n2-0.5)*0.12, 0.0, 1.0);\n"
    "    float a = smoothstep(0.03, 0.35, T) * alpha;\n"
    "    if (a < 0.003) discard;\n"
    "    vec3 em;\n"
    "    if (pal==1) em = mix(vec3(0.05,0.15,1.0), vec3(0.75,0.92,1.0), smoothstep(0.4,1.0,T));\n"
    "    else if (pal==2) em = mix(vec3(0.40,0.04,0.9), vec3(1.0,0.85,1.0), smoothstep(0.4,1.0,T));\n"
    "    else em = vec3(smoothstep(0.0,0.30,T), 0.88*smoothstep(0.18,0.72,T), 0.70*smoothstep(0.55,1.0,T));\n"   /* blackbody */
    "    em *= 0.32 + 1.15*T*T;\n"                          /* HDR: the hot core blooms */
    "    float fg = fogf(); em *= 1.0 - fg*0.85;\n"
    "    a *= soft(max(size*0.35, 0.1));\n"
    "    float occ = 0.18 + 0.55*(1.0 - T)*age;\n"         /* cooled tips darken what is behind */
    "    F = vec4(em*a, a*occ);\n"
    "  } else {\n"                                         /* ---- spark (2) / ember (4) ---- */
    "    float r = (stretched > 0.5) ? length(vec2(p.x*0.9, p.y*2.2)) : length(p);\n"
    "    float core = clamp(1.0 - r, 0.0, 1.0);\n"
    "    vec3 c = pal3(pal);\n"
    "    float fl = (kind==4) ? 0.45 + 0.55*abs(sin(age*(26.0 + seed*30.0) + seed*60.0)) : 1.0;\n"
    "    vec3 col = mix(c, vec3(1.0), core*core*0.6) * 2.6 * fl;\n"
    "    float a = core*core * alpha * (1.0-age*0.6);\n"
    "    col *= 1.0 - fogf()*0.85;\n"
    "    F = vec4(col*a, a*0.4);\n"
    "  }\n"
    "}\n";

#ifdef __vita__
/* PS Vita: the shader above computes four-octave noise on every pixel and the GPU sank (to 12 fps) as soon as
   drifting karts gathered: the puffs are big and pile up. Here the noise comes precomputed from a texture (a single
   read per pixel) and smoke and glowing effects each have their own shader, without choosing per pixel. */
static G3DShaderProgram *g_fx_humo = NULL;
static const char *fx_vert_vita =
    "#version 330 core\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV; layout(location=2) in vec4 aP; layout(location=3) in vec3 aA;\n"
    "uniform mat4 uVP; out vec2 vUV; out vec4 vP; out vec2 vA;\n"
    "void main(){ vUV=aUV; vP=aP; vA=aA.xy; gl_Position = uVP * vec4(aPos,1.0); }\n";
static GLuint g_fx_ruido = 0;
static const char *fx_humo_vita =
    "#version 330 core\n"
    "in vec2 vUV; in vec4 vP; in vec2 vA; out vec4 F; uniform sampler2D uRuido;\n"
    "void main(){\n"
    "  vec2 p = vUV*2.0-1.0;\n"
    "  float n = texture(uRuido, vUV*0.42 + vec2(vP.y*7.0, vP.y*3.0 + vP.x*0.3)).r;\n"
    "  float a = 1.0 - smoothstep(0.10, 1.0, length(p) + (n-0.5)*0.95);\n"
    "  float negro = step(0.5, vP.w);\n"
    "  vec3 col = mix(vec3(0.70,0.70,0.72), vec3(0.12,0.115,0.12), negro) * (0.78 + 0.34*n) * (1.0 - 0.14*vUV.y);\n"
    "  F = vec4(col, a*vA.x);\n"
    "}\n";
static const char *fx_brillo_vita =
    "#version 330 core\n"
    "in vec2 vUV; in vec4 vP; in vec2 vA; out vec4 F; uniform sampler2D uRuido;\n"
    "void main(){\n"
    "  float age = vP.x; float seed = vP.y; float pal = vP.w; vec2 p = vUV*2.0-1.0;\n"
    "  if (vP.z < 1.5 || vP.z > 4.5) {\n"
    "    float n = texture(uRuido, vUV*0.55 + vec2(seed*11.0 - age*1.6, seed*5.0)).r;\n"
    "    float body;\n"
    "    if (vA.y > 0.5) { float t = vUV.x; float w = (1.0-t)*0.95 + 0.04; body = (1.0 - smoothstep(0.25, 1.0, abs(p.y)/w + (n-0.5)*0.7)) * smoothstep(0.0,0.07,t) * (1.0 - smoothstep(0.55,1.0,t)); }\n"
    "    else body = 1.0 - smoothstep(0.2, 1.0, length(p) + (n-0.5)*0.8);\n"
    "    float T = clamp(body * (1.05 - age*0.9) * (0.75 + 0.5*n), 0.0, 1.0);\n"
    "    vec3 c0 = vec3(1.0,0.10,0.02); vec3 c1 = vec3(1.0,0.62,0.05); vec3 c2 = vec3(1.0,0.96,0.72);\n"
    "    if (pal > 1.5) { c0 = vec3(0.45,0.05,0.9); c1 = vec3(0.85,0.30,1.0); c2 = vec3(1.0,0.88,1.0); }\n"
    "    else if (pal > 0.5) { c0 = vec3(0.05,0.18,1.0); c1 = vec3(0.15,0.65,1.0); c2 = vec3(0.85,0.95,1.0); }\n"
    "    vec3 col = mix(mix(c0, c1, smoothstep(0.12,0.50,T)), c2, smoothstep(0.62,1.0,T));\n"
    "    float a = clamp(T*1.5,0.0,1.0) * vA.x;\n"
    "    F = vec4(col*a*1.25, a*0.50);\n"
    "  } else {\n"
    "    vec2 q = vec2(p.x*0.9, p.y*mix(1.0, 2.2, vA.y)); float core = clamp(1.0 - dot(q,q), 0.0, 1.0);\n"
    "    vec3 c = vec3(1.0,0.92,0.55);\n"
    "    if (pal > 5.5) c = vec3(1.0,1.0,1.0); else if (pal > 4.5) c = vec3(0.25,1.0,0.35); else if (pal > 3.5) c = vec3(1.0,0.18,0.12); else if (pal > 2.5) c = vec3(0.85,0.35,1.0); else if (pal > 1.5) c = vec3(1.0,0.55,0.10); else if (pal > 0.5) c = vec3(0.30,0.60,1.0);\n"
    "    float a = core*core * vA.x * (1.0-age*0.6);\n"
    "    F = vec4(mix(c, vec3(1.0), core*core*0.7)*a*1.4, a*0.55);\n"
    "  }\n"
    "}\n";

/* four-octave noise, 64x64 and seamlessly tiling */
static void fx_crear_ruido(void) {
    static unsigned char px[64 * 64 * 4];
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            float s = 0.0f, a = 0.5f;
            for (int o = 0, lado = 4; o < 4; o++, lado *= 2, a *= 0.5f) {
                float fx = x * lado / 64.0f, fy = y * lado / 64.0f;
                int ix = (int)fx, iy = (int)fy; fx -= ix; fy -= iy;
                fx = fx * fx * (3.0f - 2.0f * fx); fy = fy * fy * (3.0f - 2.0f * fy);
                float v[4];
                for (int k = 0; k < 4; k++) {
                    unsigned h = (unsigned)((ix + (k & 1)) % lado) * 374761393u + (unsigned)((iy + (k >> 1)) % lado) * 668265263u + (unsigned)o * 2246822519u;
                    h = (h ^ (h >> 13)) * 1274126177u; v[k] = ((h >> 16) & 255) / 255.0f;
                }
                s += a * ((v[0] + (v[1] - v[0]) * fx) * (1.0f - fy) + (v[2] + (v[3] - v[2]) * fx) * fy);
            }
            unsigned char *d = &px[(y * 64 + x) * 4];
            d[0] = d[1] = d[2] = (unsigned char)(s * 255.0f); d[3] = 255;
        }
    glGenTextures(1, &g_fx_ruido); glBindTexture(GL_TEXTURE_2D, g_fx_ruido);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindTexture(GL_TEXTURE_2D, 0);
}
#endif

#ifndef __vita__
/* Tileable gradient-noise fbm baked into an RGBA8 texture (period = the texture): r = 4-octave detail,
   g/b = 3-octave warp fields, a = 2-octave low-frequency relief. */
static rhi_texture *g_fx_noise = NULL;
static float bake_grad(int ix, int iy, int per, unsigned salt, float fx, float fy) {
    unsigned h = (unsigned)((ix % per + per) % per) * 374761393u + (unsigned)((iy % per + per) % per) * 668265263u + salt * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u; h ^= h >> 16;
    float a = (float)(h & 0xFFFF) / 65535.0f * 6.2831853f;
    return cosf(a) * fx + sinf(a) * fy;
}
static float bake_gn(float x, float y, int per, unsigned salt) {
    int ix = (int)floorf(x), iy = (int)floorf(y); float fx = x - ix, fy = y - iy;
    float ux = fx * fx * fx * (fx * (fx * 6 - 15) + 10), uy = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
    float a = bake_grad(ix, iy, per, salt, fx, fy), b = bake_grad(ix + 1, iy, per, salt, fx - 1, fy);
    float c = bake_grad(ix, iy + 1, per, salt, fx, fy - 1), d = bake_grad(ix + 1, iy + 1, per, salt, fx - 1, fy - 1);
    return (a + (b - a) * ux) + ((c + (d - c) * ux) - (a + (b - a) * ux)) * uy;
}
static float bake_fbm(float x, float y, int oct, unsigned salt) {   /* x, y in cells over a period of 8 */
    float s = 0.5f, amp = 0.6f; int per = 8;
    for (int o = 0; o < oct; o++, amp *= 0.5f, per *= 2, x *= 2.0f, y *= 2.0f) s += amp * bake_gn(x, y, per, salt + (unsigned)o * 7u);
    return s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
}
enum { FX_NOISE_N = 128 };
static void fx_noise_rows(void *ud, int y0, int y1) {   /* rows [y0, y1) of the noise (each row on its own: any thread) */
    enum { N = FX_NOISE_N };
    unsigned char *px = (unsigned char *)ud;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < N; x++) {
            float u = x * 8.0f / N, v = y * 8.0f / N;
            unsigned char *d = &px[(y * N + x) * 4];
            d[0] = (unsigned char)(bake_fbm(u, v, 4, 11u) * 255.0f + 0.5f);
            d[1] = (unsigned char)(bake_fbm(u, v, 3, 101u) * 255.0f + 0.5f);
            d[2] = (unsigned char)(bake_fbm(u, v, 3, 211u) * 255.0f + 0.5f);
            d[3] = (unsigned char)(bake_fbm(u, v, 2, 307u) * 255.0f + 0.5f);
        }
}
/* Made the first time there is smoke or fire: 11 ms on one thread was a visible hitch when the first car caught
   fire; the rows are shared out among the job threads. */
static void fx_bake_noise(void) {
    enum { N = FX_NOISE_N };
    unsigned char *px = (unsigned char *)malloc(N * N * 4);
    if (!px) return;
    g3d_jobs_parallel_for(N, 8, fx_noise_rows, px);
    rhi_texture_desc td; memset(&td, 0, sizeof(td));
    td.format = RHI_FMT_RGBA8; td.width = N; td.height = N; td.mip_levels = 0;
    td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.mip_mode = RHI_MIP_LINEAR;
    td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_REPEAT;
    g_fx_noise = rhi_texture_create(&td);
    if (g_fx_noise) { rhi_texture_upload_level(g_fx_noise, 0, N, N, px, (size_t)N * N * 4); rhi_texture_generate_mips(g_fx_noise); }
    free(px);
}
#endif

#ifndef __vita__
/* the baked noise, for other effects (heat haze) */
struct rhi_texture *g3d_fx_noise_texture(void) { if (!g_fx_noise) fx_bake_noise(); return g_fx_noise; }
#endif

#ifndef __vita__
/* ---- Volumetric fireball: one per explosion. A cube around the ball is drawn and, on its far faces only
   (the face normal points away from the camera: winding-independent), a ray is marched through a 3D field
   from where it enters the cube to where it leaves it or meets the scene. The ball expands and rises; its
   temperature falls from the core outwards and with age, so it goes white -> yellow -> orange -> dark red
   and turns into black soot, which hides the fire behind it, is lit by the sun and glows from inside. ---- */
static G3DShaderProgram *g_ball_shader = NULL;
static rhi_geometry *g_ball_geo = NULL;
#define BALL_BOX 1.55f   /* cube half size, in ball radii */

static const char *fx_ball_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec3 aN;\n"
    "uniform vec3 uC; uniform float uR; uniform float uBox; uniform mat4 uVP;\n"
    "out vec3 vW; out vec3 vN; out vec4 vClip;\n"
    "void main(){ vW = uC + aPos*uR*uBox; vN = aN; vClip = uVP*vec4(vW,1.0); gl_Position = vClip; }\n";

static const char *fx_ball_frag =
    "#version 330 core\n"
    "in vec3 vW; in vec3 vN; in vec4 vClip; out vec4 F;\n"
    "uniform vec3 uC; uniform float uR; uniform float uBox; uniform float uAge; uniform float uSeed;\n"
    "uniform sampler2D uDepthTex; uniform int uHasDepth; uniform mat4 uInvViewProj; uniform vec3 uCamPos;\n"
    "uniform vec3 uSunW; uniform vec3 uSunColor; uniform vec3 uAmbient;\n"
    "uniform int uFogEnabled; uniform vec3 uFogColor; uniform float uFogStart; uniform float uFogEnd;\n"
    "float h3(vec3 p){ p=fract(p*0.3183099+0.1); p*=17.0; return fract(p.x*p.y*p.z*(p.x+p.y+p.z)); }\n"
    "float vn3(vec3 x){ vec3 i=floor(x), f=fract(x); f=f*f*(3.0-2.0*f);\n"
    "  return mix(mix(mix(h3(i),h3(i+vec3(1,0,0)),f.x), mix(h3(i+vec3(0,1,0)),h3(i+vec3(1,1,0)),f.x), f.y),\n"
    "             mix(mix(h3(i+vec3(0,0,1)),h3(i+vec3(1,0,1)),f.x), mix(h3(i+vec3(0,1,1)),h3(i+vec3(1,1,1)),f.x), f.y), f.z); }\n"
    "float fbm3(vec3 p){ float s=0.0,a=0.5; for(int i=0;i<4;i++){ s+=a*vn3(p); p=p*2.07+vec3(1.7,9.2,4.1); a*=0.5; } return s/0.9375; }\n"
    /* the field at p (in ball radii, from the centre): density and temperature */
    "void field(vec3 p, out float dens, out float T){\n"
    "  float r = length(p);\n"
    "  vec3 q = p*2.4 + vec3(uSeed*31.0, uSeed*17.0 - uAge*1.1, uSeed*7.0);\n"   /* rolls upwards */
    "  q += 0.6*vec3(vn3(q*0.5 + 3.1), vn3(q*0.5 + 7.7), vn3(q*0.5 + 1.3)) - 0.3;\n"
    "  float n = fbm3(q);\n"
    "  float lump = vn3(p*1.3 + uSeed*13.0);\n"                    /* big lobes: no two balls alike */
    "  float d = 1.0 - r + (n - 0.5)*1.5 + (lump - 0.5)*0.9 - 0.05 - uAge*0.22;\n"   /* cauliflower surface, erodes with age */
    "  d -= max(-p.y - 0.55, 0.0)*1.5;\n"                          /* flattened underneath */
    "  d -= smoothstep(1.15, 1.55, r)*2.5;\n"                       /* never reaches the bounds (no straight cuts) */
    "  dens = smoothstep(0.0, 0.10, d) * (1.0 - smoothstep(0.8, BOOM_VOL_LIFE, uAge));\n"
    "  float n2 = vn3(q*2.6 + 5.0);\n"
    "  float cool = 0.45 + 1.3*vn3(p*2.0 + vec3(uSeed*5.0, -uAge*0.6, 0.0));\n"   /* some pockets cool sooner: fire and soot mixed */
    "  T = (1.4 - r*1.1 + (n - 0.5)*1.9 + (n2 - 0.5)*0.6) * (1.6 - uAge*1.35*cool) + max(0.15 - uAge, 0.0)*8.0;\n"
    "  T = clamp(T, 0.0, 1.0);\n"
    "}\n"
    "void main(){\n"
    "  vec3 rdW = normalize(vW - uCamPos);\n"
    "  if (dot(vN, rdW) <= 0.0) discard;\n"                         /* near faces: the far ones do the work */
    "  vec3 ro = (uCamPos - uC)/uR, rd = rdW;\n"
    "  vec3 inv = 1.0/rd, ta = (-uBox - ro)*inv, tb = (uBox - ro)*inv, mn = min(ta,tb), mx = max(ta,tb);\n"
    "  float t0 = max(max(max(mn.x, mn.y), mn.z), 0.0), t1 = min(min(mx.x, mx.y), mx.z);\n"
    "  if (uHasDepth == 1) {\n"
    "    vec2 su = vClip.xy/vClip.w*0.5 + 0.5;\n"
    "    vec4 sw = uInvViewProj*vec4(su*2.0 - 1.0, texture(uDepthTex, su).r*2.0 - 1.0, 1.0);\n"
    "    t1 = min(t1, length(sw.xyz/sw.w - uCamPos)/uR);\n"
    "  }\n"
    /* a sphere of radius ~1.6 holds everything: skip the cube's empty corners */
    "  float b = dot(ro, rd), c = dot(ro, ro) - 2.6, disc = b*b - c;\n"
    "  if (disc <= 0.0) discard;\n"
    "  t0 = max(t0, -b - sqrt(disc)); t1 = min(t1, -b + sqrt(disc));\n"
    "  if (t1 <= t0) discard;\n"
    "  const int N = 40; float dt = (t1 - t0)/float(N);\n"
    "  float j = fract(52.9829189*fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
    "  vec3 col = vec3(0.0); float tr = 1.0;\n"
    "  vec3 glowC = vec3(1.0, 0.30, 0.06);\n"
    "  for (int i = 0; i < N; i++) {\n"
    "    if (tr < 0.01) break;\n"
    "    vec3 p = ro + rd*(t0 + (float(i) + j)*dt);\n"
    "    float dens, T; field(p, dens, T);\n"
    "    if (dens < 0.003) continue;\n"
    "    vec3 em = vec3(smoothstep(0.0,0.30,T), 0.88*smoothstep(0.18,0.72,T), 0.70*smoothstep(0.55,1.0,T)) * (0.35 + 2.4*T*T);\n"
    "    float hot = smoothstep(0.13, 0.40, T);\n"
    "    float sig = dens * mix(8.0, 4.5, hot);\n"                    /* soot is thick, the fire thinner */
    "    float r = length(p);\n"
    "    float sun = clamp(dot(p/max(r,0.001), uSunW)*0.5 + 0.5, 0.0, 1.0);\n"
    "    vec3 soot = vec3(0.11, 0.105, 0.10) * (uAmbient*(0.55 + 0.6*clamp(p.y*0.5 + 0.5, 0.0, 1.0)) + uSunColor*sun*1.1)\n"
    "              + glowC * smoothstep(0.0, 0.12, T) * 0.6;\n"                    /* lit by the fire inside */
    "    vec3 src = mix(soot, em, hot);\n"
    "    float a = 1.0 - exp(-sig*dt);\n"
    "    col += tr * a * src;\n"
    "    tr *= 1.0 - a;\n"
    "  }\n"
    "  if (tr > 0.997) discard;\n"
    "  if (uFogEnabled == 1) {\n"
    "    float fg = clamp((t0*uR - uFogStart)/max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);\n"
    "    col = mix(col, uFogColor*(1.0 - tr), fg*0.85);\n"
    "  }\n"
    "  F = vec4(col, 1.0 - tr);\n"                                     /* premultiplied */
    "}\n";

static void fx_ball_init(void) {
    char *src = (char *)malloc(strlen(fx_ball_frag) + 64);
    if (!src) { g_fx_ball_ok = 0; return; }
    /* the life constant into the shader */
    const char *at = strstr(fx_ball_frag, "BOOM_VOL_LIFE");
    size_t pre = (size_t)(at - fx_ball_frag);
    memcpy(src, fx_ball_frag, pre);
    sprintf(src + pre, "%.2f%s", BOOM_VOL_LIFE, at + strlen("BOOM_VOL_LIFE"));
    g_ball_shader = g3d_shader_create(fx_ball_vert, src);
    free(src);
    static const float fn[6][3] = { {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1} };
    static const float c[4][2] = { {-1,-1},{1,-1},{1,1},{-1,1} };
    static const int tri[6] = { 0,1,2, 0,2,3 };
    float v[36 * 6]; int n = 0;
    for (int f = 0; f < 6; f++) {
        int ax = fn[f][0] != 0 ? 0 : (fn[f][1] != 0 ? 1 : 2), ua = (ax + 1) % 3, va = (ax + 2) % 3;
        for (int k = 0; k < 6; k++) {
            float P[3]; P[ax] = fn[f][ax]; P[ua] = c[tri[k]][0]; P[va] = c[tri[k]][1];
            v[n++] = P[0]; v[n++] = P[1]; v[n++] = P[2];
            v[n++] = fn[f][0]; v[n++] = fn[f][1]; v[n++] = fn[f][2];
        }
    }
    int comps[2] = {3, 3};
    g_ball_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, v, sizeof(v), 2, comps, NULL);
    if (!g_ball_shader || !g_ball_geo) g_fx_ball_ok = 0;
}

/* draws the live fireballs; sun and ambient in world space */
static void fx_ball_render(Mat4 vp, Vec3 cam, unsigned int now, const float sd[3], const float sc[3], const float amb[3]) {
    int any = 0;
    for (int i = 0; i < FX_BOOM_MAX; i++)
        if (g_boom[i].alive && (float)(now - g_boom[i].t0) / 1000.0f < BOOM_VOL_LIFE) { any = 1; break; }
    if (!any) return;
    if (!g_ball_shader && g_fx_ball_ok) fx_ball_init();
    if (!g_ball_shader) return;
    G3DShaderProgram *sh = g_ball_shader;
    g3d_shader_use(sh);
    g3d_shader_set_mat4(sh, "uVP", vp);
    g3d_shader_set_float(sh, "uBox", BALL_BOX);
    int has_depth = g3d_renderer_fresh_scene_depth();
    g3d_shader_set_int(sh, "uHasDepth", has_depth);
    if (has_depth) { g3d_renderer_bind_scene_depth(2); g3d_shader_set_int(sh, "uDepthTex", 2); }
    g3d_shader_set_mat4(sh, "uInvViewProj", mat4_inverse(vp));
    g3d_shader_set_vec3(sh, "uCamPos", cam);
    g3d_shader_set_vec3(sh, "uSunW", vec3_make(sd[0], sd[1], sd[2]));
    g3d_shader_set_vec3(sh, "uSunColor", vec3_make(sc[0], sc[1], sc[2]));
    g3d_shader_set_vec3(sh, "uAmbient", vec3_make(amb[0], amb[1], amb[2]));
    int fen = 0; Vec3 fcol = vec3_make(0.7f, 0.78f, 0.88f); float fst = 0.0f, fnd = 1.0f;
    g3d_renderer_get_fog(&fen, &fcol, &fst, &fnd);
    g3d_shader_set_int(sh, "uFogEnabled", fen);
    g3d_shader_set_vec3(sh, "uFogColor", fcol);
    g3d_shader_set_float(sh, "uFogStart", fst);
    g3d_shader_set_float(sh, "uFogEnd", fnd);
    /* the cube's far faces may lie inside walls or the ground: with the scene depth the shader stops the ray */
    rhi_set_blend(RHI_BLEND_PREMUL); rhi_set_depth_test(has_depth ? 0 : 1); rhi_set_depth_write(0); rhi_set_cull(RHI_CULL_NONE);
    for (int i = 0; i < FX_BOOM_MAX; i++) {
        FxBoom *b = &g_boom[i]; if (!b->alive) continue;
        float age = (float)(now - b->t0) / 1000.0f;
        if (age >= BOOM_VOL_LIFE) continue;
        float S = b->size;
        float R = S * (0.40f + 1.15f * (1.0f - expf(-age * 4.5f)));        /* expands fast, then slows */
        Vec3 C = vec3_make(b->x, b->y + S * (0.25f + 0.95f * age), b->z);  /* and rises */
        g3d_shader_set_vec3(sh, "uC", C);
        g3d_shader_set_float(sh, "uR", R);
        g3d_shader_set_float(sh, "uAge", age);
        g3d_shader_set_float(sh, "uSeed", b->seed);
        rhi_draw(g_ball_geo, RHI_TOPO_TRIANGLES, 0, 36);
    }
    rhi_set_depth_test(1);
}
#endif

static void ensure_fx_gl(void) {
    if (g_fx_shader) return;
#ifdef __vita__
    g_fx_humo = g3d_shader_create(fx_vert_vita, fx_humo_vita);
    g_fx_shader = g3d_shader_create(fx_vert_vita, fx_brillo_vita);
    (void)fx_vert;
    fx_crear_ruido();
    (void)fx_frag;
#else
    g_fx_shader = g3d_shader_create(fx_vert, fx_frag);
    if (!g_fx_noise) fx_bake_noise();
#endif
    g_fx_buf = (float *)malloc(sizeof(float) * VF * 6 * FX_MAX);
    { int comps[4] = {3, 2, 4, 3}; g_fx_geo = rhi_geometry_create_floats(RHI_USAGE_DYNAMIC, NULL, sizeof(float) * VF * 6 * FX_MAX, 4, comps, &g_fx_rvb); }
}

static float *g_depth_ref;
static int cmp_depth(const void *a, const void *b) {   /* far to near */
    float da = g_depth_ref[*(const int *)a], db = g_depth_ref[*(const int *)b];
    return (da < db) - (da > db);
}

/* Writes the quad of a particle and returns the floats written. */
static int emit_quad(float *o, const FxP *p, float size, float alpha, Vec3 cR, Vec3 cU) {
    float u = p->age / p->life;
    Vec3 A = cR, B = cU; float la = size, lb = size; float st = 0.0f;
    if ((p->kind == 1 || p->kind == 2 || p->kind == 4 || p->kind == 5) && p->stretch > 0.01f) {
        float sp = sqrtf(p->vx * p->vx + p->vy * p->vy + p->vz * p->vz);
        if (sp > 0.05f) {
            Vec3 v = vec3_make(p->vx / sp, p->vy / sp, p->vz / sp);
            Vec3 f = vec3_cross(cR, cU);                      /* where the camera looks (or its inverse, it makes no difference) */
            Vec3 w = vec3_cross(v, f); float wl = sqrtf(w.x * w.x + w.y * w.y + w.z * w.z);
            if (wl > 0.02f) {
                A = v; B = vec3_make(w.x / wl, w.y / wl, w.z / wl);
                la = size * (1.0f + p->stretch); lb = size; st = 1.0f;
            }
        }
    }
    float lift = 0.0f;
    if (st < 0.5f && p->kind == 1) {                      /* flame: upright and taller than wide, anchored near its base */
        float hl = sqrtf(cR.x * cR.x + cR.z * cR.z);
        if (hl > 0.05f) A = vec3_make(cR.x / hl, 0.0f, cR.z / hl);
        B = vec3_make(0.0f, 1.0f, 0.0f); lb = size * (1.15f + 0.8f * p->seed); la = size * (1.15f - 0.2f * p->seed); lift = lb * 0.35f;
    }
    if (st < 0.5f && p->kind == 0) {                      /* smoke turns slowly */
        float ang = p->seed * 6.2832f + u * (p->seed - 0.5f) * 3.0f, c = cosf(ang), s = sinf(ang);
        A = vec3_make(cR.x * c + cU.x * s, cR.y * c + cU.y * s, cR.z * c + cU.z * s);
        B = vec3_make(-cR.x * s + cU.x * c, -cR.y * s + cU.y * c, -cR.z * s + cU.z * c);
    }
    static const float cx[6] = { -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, -0.5f };
    static const float cy[6] = { -0.5f, -0.5f, 0.5f, -0.5f, 0.5f, 0.5f };
    for (int k = 0; k < 6; k++) {
        float ox = cx[k], oy = cy[k];
        /* when stretched, the quad center moves forward half a length: the flame origin stays at x=0 */
        float px = p->x + A.x * ox * la + B.x * oy * lb + (st > 0.5f ? A.x * la * 0.5f : 0.0f);
        float py = p->y + A.y * ox * la + B.y * oy * lb + (st > 0.5f ? A.y * la * 0.5f : 0.0f) + lift;
        float pz = p->z + A.z * ox * la + B.z * oy * lb + (st > 0.5f ? A.z * la * 0.5f : 0.0f);
        o[0] = px; o[1] = py; o[2] = pz; o[3] = ox + 0.5f; o[4] = oy + 0.5f;
        o[5] = u; o[6] = p->seed; o[7] = (float)p->kind; o[8] = (float)p->pal; o[9] = alpha; o[10] = st; o[11] = size;
        o += VF;
    }
    return VF * 6;
}
#endif

void g3d_fx_render(G3DCamera *camera, int flip_y) {
#ifndef VITA
    if (!camera) return;
    static Uint32 last = 0; Uint32 now = g3d_ticks();
    float dt = last ? (now - last) / 1000.0f : 0.016f; last = now;
    if (dt > 0.05f) dt = 0.05f;

    int live = 0;
    for (int a = 0; a < g_fx_nact; a++) {
        FxP *p = &g_fx[g_fx_act[a]];
        p->age += dt; if (p->age >= p->life) { p->alive = 0; continue; }
        g_fx_act[live++] = g_fx_act[a];
        if (p->kind == 0)      { float d = 1.0f - 1.3f * dt; p->vx *= d; p->vy *= d; p->vz *= d; p->vy += 0.5f * dt; }
        else if (p->kind == 1 || p->kind == 5) { float d = 1.0f - 2.2f * dt; p->vx *= d; p->vy *= d; p->vz *= d; p->vy += 1.6f * dt; }
        else if (p->kind == 3) {                          /* water: falls (pal 1 = mist, floats and slows down) */
            if (p->pal == 1) { float d = 1.0f - 1.4f * dt; p->vx *= d; p->vy *= d; p->vz *= d; p->vy -= 0.4f * dt; }
            else { float d = 1.0f - 0.35f * dt; p->vx *= d; p->vz *= d; p->vy -= 9.8f * dt; }
        }
        else if (p->kind == 4) {                          /* ember: carried up by the hot air, swirling */
            float d = 1.0f - 1.2f * dt; p->vx *= d; p->vy *= d; p->vz *= d; p->vy += 1.1f * dt;
            float ph = p->age * (3.0f + p->seed * 4.0f) + p->seed * 40.0f;
            p->vx += sinf(ph) * 3.2f * dt; p->vz += cosf(ph * 1.3f) * 3.2f * dt;
        }
        else                   { p->vy -= 9.8f * dt; }
        p->x += (p->vx + p->rx) * dt; p->y += (p->vy + p->ry) * dt; p->z += (p->vz + p->rz) * dt;
    }
    g_fx_nact = live;
    for (int i = 0; i < FX_BOOM_MAX; i++) {                /* the air over an explosion shimmers while it cools */
        FxBoom *b = &g_boom[i]; if (!b->alive) continue;
        float age = (float)(now - b->t0) / 1000.0f;
        if (age < BOOM_LIFE) g3d_heat_source(b->x, b->y, b->z, b->size * 3.0f, b->size * (3.0f + 2.0f * age), 1.0f - age / BOOM_LIFE);
        if (age < BOOM_VOL_LIFE && fx_ball_volumetric()) live++;
    }
    if (!live) return;

    ensure_fx_gl();
    if (!g_fx_shader) return;
    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 vp = mat4_multiply(proj, view);
    Vec3 cR = g3d_camera_get_right(camera), cU = g3d_camera_get_up(camera), cF = g3d_camera_get_forward(camera);

#ifdef __vita__
    if (!g_fx_humo) return;
    rhi_texture_bind_gl(g_fx_ruido, 0);
    g3d_shader_use(g_fx_humo);
    g3d_shader_set_mat4(g_fx_humo, "uVP", vp);
    g3d_shader_set_int(g_fx_humo, "uRuido", 0);
#else
    g3d_shader_use(g_fx_shader);
    g3d_shader_set_mat4(g_fx_shader, "uVP", vp);
    float sd[3] = { 0 }, sc[3] = { 0 }, amb[3] = { 0 };
    {
        G3DShaderProgram *sh = g_fx_shader;
        if (g_fx_noise) rhi_texture_bind(g_fx_noise, 3);
        g3d_shader_set_int(sh, "uNoise", 3);
        int has_depth = g3d_renderer_fresh_scene_depth();
        g3d_shader_set_int(sh, "uHasDepth", has_depth);
        if (has_depth) { g3d_renderer_bind_scene_depth(2); g3d_shader_set_int(sh, "uDepthTex", 2); }
        g3d_shader_set_mat4(sh, "uInvViewProj", mat4_inverse(vp));
        g3d_shader_set_vec3(sh, "uCamPos", camera->position);
        g3d_sky_get_sun(sd, sc);
        g3d_sky_get_ambient(amb);
        if (sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2] < 1e-6f) { sd[0] = 0.35f; sd[1] = 0.82f; sd[2] = 0.45f; }
        if (sc[0] + sc[1] + sc[2] < 1e-4f && amb[0] + amb[1] + amb[2] < 1e-4f) {
            sc[0] = 1.0f; sc[1] = 0.97f; sc[2] = 0.92f; amb[0] = 0.22f; amb[1] = 0.27f; amb[2] = 0.33f;
        }
        float il = 1.0f / sqrtf(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]);
        sd[0] *= il; sd[1] *= il; sd[2] *= il;
        /* directions in view space: the smoke normal is built in screen space */
        const float *m = view.m;
        Vec3 sv = vec3_make(m[0] * sd[0] + m[4] * sd[1] + m[8] * sd[2], m[1] * sd[0] + m[5] * sd[1] + m[9] * sd[2], m[2] * sd[0] + m[6] * sd[1] + m[10] * sd[2]);
        Vec3 uv = vec3_make(m[4], m[5], m[6]);
        g3d_shader_set_vec3(sh, "uSunV", sv);
        g3d_shader_set_vec3(sh, "uUpV", uv);
        g3d_shader_set_vec3(sh, "uSunColor", vec3_make(sc[0], sc[1], sc[2]));
        g3d_shader_set_vec3(sh, "uAmbient", vec3_make(amb[0], amb[1], amb[2]));
        g3d_shader_set_float(sh, "uFlipY", flip_y ? -1.0f : 1.0f);
        g3d_shader_set_float(sh, "uTime", (float)now / 1000.0f);
        int fen = 0; Vec3 fcol = vec3_make(0.7f, 0.78f, 0.88f); float fst = 0.0f, fnd = 1.0f;
        g3d_renderer_get_fog(&fen, &fcol, &fst, &fnd);
        g3d_shader_set_int(sh, "uFogEnabled", fen);
        g3d_shader_set_vec3(sh, "uFogColor", fcol);
        g3d_shader_set_float(sh, "uFogStart", fst);
        g3d_shader_set_float(sh, "uFogEnd", fnd);
    }
#endif
    rhi_set_blend(RHI_BLEND_ALPHA); rhi_set_depth_test(1); rhi_set_depth_write(0); rhi_set_cull(RHI_CULL_NONE);

    /* ---- smoke: far to near, normal blending ---- */
    static int idx[FX_MAX]; static float dep[FX_MAX]; int n = 0;
    for (int a = 0; a < g_fx_nact; a++) { int i = g_fx_act[a]; if (g_fx[i].kind == 0 || g_fx[i].kind == 3) { dep[i] = g_fx[i].x * cF.x + g_fx[i].y * cF.y + g_fx[i].z * cF.z; idx[n++] = i; } }
    if (n) {
        g_depth_ref = dep; qsort(idx, n, sizeof(int), cmp_depth);
        float *o = g_fx_buf;
        for (int k = 0; k < n; k++) {
            FxP *p = &g_fx[idx[k]]; float u = p->age / p->life;
            float env = p->kind == 0 ? (u < 0.10f ? u / 0.10f : 1.0f) * (1.0f - u * u * u)   /* the shader erodes it as it ages */
                                     : (u < 0.12f ? u / 0.12f : 1.0f - (u - 0.12f) / 0.88f);
            o += emit_quad(o, p, p->s0 + (p->s1 - p->s0) * u, p->alpha * env, cR, cU);
        }
        rhi_buffer_respecify(g_fx_rvb, (size_t)((char *)o - (char *)g_fx_buf), g_fx_buf);
        rhi_set_blend(RHI_BLEND_ALPHA);
        rhi_draw(g_fx_geo, RHI_TOPO_TRIANGLES, 0, (uint32_t)n * 6);
    }
#ifndef __vita__
    /* ---- volumetric fireballs: over the soot behind them, under the flames and sparks ---- */
    if (fx_ball_volumetric()) {
        fx_ball_render(vp, camera->position, now, sd, sc, amb);
        g3d_shader_use(g_fx_shader);
        rhi_set_depth_test(1); rhi_set_depth_write(0); rhi_set_cull(RHI_CULL_NONE);
    }
#endif
    /* ---- flames and sparks: "bright" blending (premultiplied, partly additive) ---- */
#ifdef __vita__
    g3d_shader_use(g_fx_shader);
    g3d_shader_set_mat4(g_fx_shader, "uVP", vp);
    g3d_shader_set_int(g_fx_shader, "uRuido", 0);
#endif
    n = 0; { float *o = g_fx_buf;
        for (int a = 0; a < g_fx_nact; a++) {
            FxP *p = &g_fx[g_fx_act[a]]; if (p->kind == 0 || p->kind == 3) continue;
            float u = p->age / p->life;
            float env = (u < 0.06f ? u / 0.06f : 1.0f);
            if (p->kind == 2 || p->kind == 4) env = 1.0f;
            if (p->kind == 1 && p->seed < 0.2f && p->s0 >= 0.3f)      /* the big flames heat the air above them */
                g3d_heat_source(p->x, p->y, p->z, p->s0 * 1.8f, p->s0 * 3.5f, 0.7f * p->alpha * env * (1.0f - u));
            o += emit_quad(o, p, p->s0 + (p->s1 - p->s0) * u, p->alpha * env, cR, cU); n++;
        }
        if (n) {
            rhi_buffer_respecify(g_fx_rvb, (size_t)((char *)o - (char *)g_fx_buf), g_fx_buf);
            rhi_set_blend(RHI_BLEND_PREMUL);
            rhi_draw(g_fx_geo, RHI_TOPO_TRIANGLES, 0, (uint32_t)n * 6);
        }
    }
    rhi_geometry_unbind();
#ifdef __vita__
    glBindTexture(GL_TEXTURE_2D, 0);
#endif
    rhi_set_depth_write(1); rhi_set_blend(RHI_BLEND_ALPHA); rhi_set_blend(RHI_BLEND_NONE);
#else
    (void)camera; (void)flip_y;
#endif
}
