/*
 * libmod_3d_fire.c - Procedural shader fire + flickering torch light.
 */
unsigned int g3d_ticks(void);   /* effects clock (scale and pause: g3d_set_time_scale) */
#include "libmod_3d_fire.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_light.h"
#include "libmod_3d_math.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_fx.h"
#include "libmod_3d_heat.h"
#include "libmod_3d_renderer.h"
#include <SDL.h>
#include <math.h>
#include <stdlib.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#define FIRE_MAX 128

typedef struct { float x, y, z, size; int owner; float seed; float base_int; int active;
                 float smoke_acc, spark_acc; } Fire;   /* owner: root entity of the model that brought it (-1 = placed from the game) */

#define FIRE_VIEW_DIST  170.0f   /* farther than this it neither draws nor lights */
#define FIRE_FX_DIST     60.0f   /* smoke and sparks only from the near ones */

/* the fire counts if it belongs to the active scene (those of a model follow their root entity) */
static int fire_live(const Fire *f) {
    if (!f->active) return 0;
    if (f->owner < 0) return 1;
    G3DEntity *e = g3d_entity_impl_get(f->owner);
    return e && e->scene_id == g3d_scene_impl_get_active();
}
/* world position: those of a model store the local one and follow their root (moves, rotates, floating origin) */
static Vec3 fire_pos(const Fire *f) {
    if (f->owner < 0) return vec3_make(f->x, f->y, f->z);
    Mat4 w = g3d_entity_impl_get_world_matrix(f->owner);
    return vec3_make(w.m[0]*f->x + w.m[4]*f->y + w.m[8]*f->z + w.m[12],
                     w.m[1]*f->x + w.m[5]*f->y + w.m[9]*f->z + w.m[13],
                     w.m[2]*f->x + w.m[6]*f->y + w.m[10]*f->z + w.m[14]);
}
static Fire g_fires[FIRE_MAX];
static int  g_nfire = 0;

static unsigned int g_fp_seed = 12345;
static float frnd(void) { g_fp_seed = g_fp_seed * 1103515245u + 12345u; return (float)((g_fp_seed >> 8) & 0xFFFF) / 65535.0f; }

#ifndef VITA
static G3DShaderProgram *g_fire_shader = NULL;
static rhi_geometry *g_fire_geo = NULL;

static const char *fire_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 aCorner;\n"       /* x in [-0.5,0.5], y in [0,1] */
    "uniform vec3 uCenter; uniform vec3 uRight; uniform vec3 uUp;\n"
    "uniform float uW; uniform float uH; uniform mat4 uViewProj;\n"
    "out vec2 vUV; out vec3 vW; out vec4 vClip;\n"
    "void main(){\n"
    "  vUV = vec2(aCorner.x + 0.5, aCorner.y);\n"
    "  vW = uCenter + uRight * (aCorner.x * uW) + uUp * (aCorner.y * uH);\n"
    "  vClip = uViewProj * vec4(vW, 1.0); gl_Position = vClip;\n"
    "}\n";

/* A flame is a temperature field: a narrowing column, lifted into tongues by domain-warped noise that
   rises with time. The temperature goes through a blackbody ramp in HDR (the core blooms), the root is
   bluish, and it fades where it meets the logs and the ground (soft) and into the fog. */
static const char *fire_frag =
    "#version 330 core\n"
    "in vec2 vUV; in vec3 vW; in vec4 vClip; out vec4 F;\n"
    "uniform float uTime; uniform float uSeed; uniform float uSize;\n"
    "uniform sampler2D uDepthTex; uniform int uHasDepth; uniform mat4 uInvViewProj; uniform vec3 uCamPos;\n"
    "uniform int uFogEnabled; uniform float uFogStart; uniform float uFogEnd;\n"
    "float hash(vec2 p){ return fract(sin(dot(p, vec2(127.1,311.7))) * 43758.5453); }\n"
    "float vn(vec2 p){ vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);\n"
    "  return mix(mix(hash(i),hash(i+vec2(1,0)),f.x), mix(hash(i+vec2(0,1)),hash(i+vec2(1,1)),f.x), f.y); }\n"
    "float fbm(vec2 p){ float s=0.0,a=0.5; for(int i=0;i<4;i++){ s+=a*vn(p); p=p*2.02+vec2(1.7,9.2); a*=0.5; } return s; }\n"
    "void main(){\n"
    "  vec2 uv = vUV; float cx = uv.x - 0.5; float t = uTime + uSeed * 10.0;\n"
    "  vec2 q = vec2(cx*2.6 + uSeed*7.0, uv.y*2.0 - t*1.9);\n"
#ifndef __vita__   /* the Vita GPU cannot afford the warp: plain rising noise there */
    "  q += 0.6 * vec2(fbm(q*0.8 + vec2(0.0, -t*0.5)), fbm(q*0.8 + vec2(3.1, -t*0.7)));\n"
#endif
    "  float n = fbm(q*1.5);\n"
    "  float sway = (fbm(vec2(uv.y*1.5 - t*1.2, uSeed*3.0)) - 0.5) * 0.35 * uv.y;\n"
    "  float w = mix(0.40, 0.05, pow(uv.y, 0.8));\n"
    "  float shape = 1.0 - smoothstep(0.0, 1.0, abs(cx - sway) / w);\n"
    "  float T = shape*1.3 - uv.y*0.95 + (n - 0.5)*1.3;\n"
    "  T = clamp(T, 0.0, 1.0) * smoothstep(0.0, 0.10, uv.y);\n"
    "  float a = smoothstep(0.04, 0.30, T);\n"
    "  if (a < 0.003) discard;\n"
    "  vec3 em = vec3(smoothstep(0.0,0.30,T), 0.88*smoothstep(0.18,0.72,T), 0.70*smoothstep(0.55,1.0,T));\n"
    "  em *= 0.5 + 1.9*T*T;\n"
    "  em += vec3(0.10,0.25,0.95) * (1.0 - smoothstep(0.02, 0.20, uv.y)) * shape * 0.7;\n"   /* blue root */
    "  if (uHasDepth == 1) {\n"
    "    vec2 su = vClip.xy / vClip.w * 0.5 + 0.5;\n"
    "    vec4 sw = uInvViewProj * vec4(su * 2.0 - 1.0, texture(uDepthTex, su).r * 2.0 - 1.0, 1.0);\n"
    "    a *= clamp((length(sw.xyz / sw.w - uCamPos) - length(vW - uCamPos)) / max(uSize*0.25, 0.05), 0.0, 1.0);\n"
    "  }\n"
    "  if (uFogEnabled == 1) em *= 1.0 - 0.85*clamp((length(vW - uCamPos) - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);\n"
    "  F = vec4(em * a, a * 0.22);\n"                  /* premultiplied: glows, and the cool tips veil a little */
    "}\n";

#ifndef __vita__
/* Volumetric flame: the same temperature field, but in 3D. A box around the fire is drawn and, on its far
   faces only (winding-independent: the face normal must point away from the camera), a ray is marched
   from where it enters the box to where it leaves it or meets the scene. Emission is integrated along
   the ray, so the core glows more than the thin edges and the flame keeps its body from every angle. */
#define FIRE_BOX_HW 0.62f   /* box half width and height, in fire sizes */
#define FIRE_BOX_H  2.10f
static G3DShaderProgram *g_firev_shader = NULL;
static rhi_geometry *g_firev_geo = NULL;
static int g_fire_flat = -1;   /* G3D_FIRE_FLAT=1: the old billboards (comparison, slow GPUs) */

static const char *firev_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec3 aN;\n"   /* aPos in [-1,1]x[0,1]x[-1,1] */
    "uniform vec3 uBase; uniform float uSize; uniform float uHW; uniform float uH; uniform mat4 uViewProj;\n"
    "out vec3 vW; out vec3 vN; out vec4 vClip;\n"
    "void main(){\n"
    "  vW = uBase + uSize * vec3(aPos.x*uHW, aPos.y*uH - 0.02, aPos.z*uHW); vN = aN;\n"
    "  vClip = uViewProj * vec4(vW, 1.0); gl_Position = vClip;\n"
    "}\n";

static const char *firev_frag =
    "#version 330 core\n"
    "in vec3 vW; in vec3 vN; in vec4 vClip; out vec4 F;\n"
    "uniform vec3 uBase; uniform float uSize; uniform float uHW; uniform float uH;\n"
    "uniform float uTime; uniform float uSeed; uniform int uSteps; uniform float uGain;\n"
    "uniform sampler2D uDepthTex; uniform int uHasDepth; uniform mat4 uInvViewProj; uniform vec3 uCamPos;\n"
    "uniform int uFogEnabled; uniform float uFogStart; uniform float uFogEnd;\n"
    "float h3(vec3 p){ p=fract(p*0.3183099+0.1); p*=17.0; return fract(p.x*p.y*p.z*(p.x+p.y+p.z)); }\n"
    "float vn3(vec3 x){ vec3 i=floor(x), f=fract(x); f=f*f*(3.0-2.0*f);\n"
    "  return mix(mix(mix(h3(i),h3(i+vec3(1,0,0)),f.x), mix(h3(i+vec3(0,1,0)),h3(i+vec3(1,1,0)),f.x), f.y),\n"
    "             mix(mix(h3(i+vec3(0,0,1)),h3(i+vec3(1,0,1)),f.x), mix(h3(i+vec3(0,1,1)),h3(i+vec3(1,1,1)),f.x), f.y), f.z); }\n"
    "float fbm3(vec3 p){ float s=0.0,a=0.5; for(int i=0;i<3;i++){ s+=a*vn3(p); p=p*2.03+vec3(1.7,9.2,4.1); a*=0.5; } return s/0.875; }\n"
    /* temperature at p (fire sizes, origin at the base): a narrowing, swaying column lifted into tongues */
    "float temp(vec3 p, float t, out float h){\n"
    "  h = p.y/1.9;\n"
    /* the whole fire wavers: the tongues bend, they are not noise added on top (it would average out along the ray) */
    "  vec3 wq = vec3(p.x*2.0, p.y*1.3 - t*1.7, p.z*2.0) + uSeed*7.0;\n"
    "  vec2 xz = p.xz + (vec2(vn3(wq), vn3(wq + vec3(5.2,1.3,7.1))) - 0.5) * 0.32 * (0.25 + h);\n"
    "  float T0 = 0.0;\n"
    "  for (int k = 0; k < 4; k++) {\n"                                 /* a tall central tongue and three around it */
    "    float fk = float(k), an = fk*2.0944 + uSeed*6.2832;\n"
    "    float rr = k == 0 ? 0.0 : 0.24;\n"
    "    float ph = vn3(vec3(t*(1.5 + 0.35*fk) + fk*3.7, uSeed*11.0, fk*2.1));\n"   /* each one pulses on its own */
    "    float Hk = (k == 0 ? 1.9 : 0.85 + 0.55*fract(fk*0.618 + uSeed)) * (0.6 + 0.8*ph);\n"
    "    float hk = p.y / Hk;\n"
    "    if (hk >= 1.0) continue;\n"
    "    vec2 sw = (vec2(vn3(vec3(hk*1.6 - t*1.3, fk*7.0 + uSeed*5.0, 0.5)), vn3(vec3(hk*1.6 - t*1.15, fk*7.0 + uSeed*5.0, 4.5))) - 0.5) * 0.5 * hk;\n"
    "    vec2 c = vec2(cos(an), sin(an)) * rr * (1.0 - 0.4*hk) + sw;\n"  /* they sway apart, each its own way */
    "    float w = mix(k == 0 ? 0.25 : 0.16, 0.012, hk);\n"             /* a cone that ends in a point */
    "    float tk = sqrt(max(1.0 - length(xz - c)/w, 0.0)) * (1.0 - 0.6*hk) * mix(0.72, 1.0, smoothstep(0.0, 0.3, hk));\n"   /* hottest on the axis, a little above the root */
    "    T0 = max(T0, tk);\n"
    "  }\n"
    "  vec3 q = vec3(p.x*6.0, p.y*2.2 - t*3.2, p.z*6.0) + uSeed*3.0;\n"   /* fine flicker */
    "  T0 += (vn3(q) - 0.5) * 0.22 * step(0.001, T0);\n"
    "  return clamp(T0*1.1, 0.0, 1.0) * smoothstep(0.0, 0.06, h);\n"
    "}\n"
    "void main(){\n"
    "  vec3 rdW = normalize(vW - uCamPos);\n"
    "  if (dot(vN, rdW) <= 0.0) discard;\n"                              /* near faces: the far ones do the work */
    "  vec3 ro = (uCamPos - uBase) / uSize, rd = rdW;\n"
    "  vec3 bmin = vec3(-uHW, -0.02, -uHW), bmax = vec3(uHW, uH - 0.02, uHW);\n"
    "  vec3 inv = 1.0 / rd, ta = (bmin - ro)*inv, tb = (bmax - ro)*inv, mn = min(ta,tb), mx = max(ta,tb);\n"
    "  float t0 = max(max(max(mn.x, mn.y), mn.z), 0.0), t1 = min(min(mx.x, mx.y), mx.z);\n"
    "  if (uHasDepth == 1) {\n"
    "    vec2 su = vClip.xy / vClip.w * 0.5 + 0.5;\n"
    "    vec4 sw = uInvViewProj * vec4(su * 2.0 - 1.0, texture(uDepthTex, su).r * 2.0 - 1.0, 1.0);\n"
    "    t1 = min(t1, length(sw.xyz / sw.w - uCamPos) / uSize);\n"
    "  }\n"
    "  if (t1 <= t0) discard;\n"
    "  float dt = (t1 - t0) / float(uSteps);\n"
    "  float j = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
    "  float tm = uTime + uSeed*10.0;\n"
    "  vec3 col = vec3(0.0); float tr = 1.0;\n"
    "  for (int i = 0; i < 48; i++) {\n"
    "    if (i >= uSteps || tr < 0.02) break;\n"
    "    float h; float T = temp(ro + rd*(t0 + (float(i) + j)*dt), tm, h);\n"
    "    if (T < 0.04) continue;\n"
    "    float a = smoothstep(0.07, 0.24, T);\n"
    "    vec3 em = vec3(smoothstep(0.0,0.30,T), 0.88*smoothstep(0.18,0.72,T), 0.70*smoothstep(0.55,1.0,T));\n"
    "    em *= 0.5 + 1.9*T*T;\n"
    "    em += vec3(0.10,0.25,0.95) * (1.0 - smoothstep(0.02, 0.20, h)) * smoothstep(0.35, 0.8, T) * 0.7;\n"   /* blue root */
    "    float k = a * dt * uGain;\n"
    "    col += tr * em * k;\n"
    "    tr *= 1.0 - clamp(k * 0.22, 0.0, 1.0);\n"                        /* the cool tips veil a little */
    "  }\n"
    "  if (uFogEnabled == 1) col *= 1.0 - 0.85*clamp((t0*uSize - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);\n"
    "  if (tr > 0.999 && dot(col, col) < 1e-6) discard;\n"
    "  F = vec4(col, 1.0 - tr);\n"                                       /* premultiplied */
    "}\n";
#endif

static void ensure_fire_gl(void) {
    if (g_fire_shader) return;
    g_fire_shader = g3d_shader_create(fire_vert, fire_frag);
    float quad[8] = { -0.5f,0.0f,  0.5f,0.0f,  -0.5f,1.0f,  0.5f,1.0f };
    { int comps[1] = {2}; g_fire_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, quad, sizeof(quad), 1, comps, NULL); }
#ifndef __vita__
    { const char *e = getenv("G3D_FIRE_FLAT"); g_fire_flat = (e && atoi(e)) ? 1 : 0; }
    if (!g_fire_flat) {
        g_firev_shader = g3d_shader_create(firev_vert, firev_frag);
        /* a box [-1,1]x[0,1]x[-1,1]: 6 faces x 2 triangles, each vertex with its face's outward normal */
        static const float fn[6][3] = { {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1} };
        float v[36*6]; int n = 0;
        for (int f = 0; f < 6; f++) {
            float N[3] = { fn[f][0], fn[f][1], fn[f][2] };
            int ax = N[0] != 0 ? 0 : (N[1] != 0 ? 1 : 2), ua = (ax + 1) % 3, va = (ax + 2) % 3;
            float c[4][2] = { {-1,-1},{1,-1},{1,1},{-1,1} };
            static const int tri[6] = { 0,1,2, 0,2,3 };
            for (int k = 0; k < 6; k++) {
                float P[3]; P[ax] = N[ax]; P[ua] = c[tri[k]][0]; P[va] = c[tri[k]][1];
                v[n++] = P[0]; v[n++] = P[1] * 0.5f + 0.5f; v[n++] = P[2];   /* y to [0,1] */
                v[n++] = N[0]; v[n++] = N[1]; v[n++] = N[2];
            }
        }
        int comps[2] = {3, 3};
        g_firev_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, v, sizeof(v), 2, comps, NULL);
        if (!g_firev_shader || !g_firev_geo) g_fire_flat = 1;
    }
#endif
}
#endif

int g3d_fire_add_owned(float x, float y, float z, float size, int owner) {
    if (g_nfire >= FIRE_MAX) return -1;
    Fire *f = &g_fires[g_nfire];
    f->x = x; f->y = y; f->z = z; f->size = size > 0.1f ? size : 1.0f;
    f->seed = (float)rand() / (float)RAND_MAX;
    f->base_int = 3.0f + f->size * 1.5f;
    f->active = 1; f->owner = owner;
    f->smoke_acc = f->spark_acc = 0.0f;
    return ++g_nfire;
}
int g3d_fire_add(float x, float y, float z, float size) { return g3d_fire_add_owned(x, y, z, size, -1); }

/* the entity was destroyed: its fires go (the table is compacted) */
void g3d_fire_owner_gone(int owner) {
    if (owner < 0 || g_nfire == 0) return;
    int n = 0;
    for (int i = 0; i < g_nfire; i++) if (g_fires[i].owner != owner) g_fires[n++] = g_fires[i];
    g_nfire = n;
}

/* the flickering warm light of each fire goes into the frame's light list (it uses no engine lights nor shadows) */
void g3d_fire_frame_lights(Vec3 cam) {
    if (g_nfire == 0) return;
    float t = (float)g3d_ticks() / 1000.0f;
    for (int i = 0; i < g_nfire; i++) {
        Fire *f = &g_fires[i];
        if (!fire_live(f)) continue;
        Vec3 P = fire_pos(f);
        float dx = P.x - cam.x, dy = P.y - cam.y, dz = P.z - cam.z;
        if (dx*dx + dy*dy + dz*dz > FIRE_VIEW_DIST * FIRE_VIEW_DIST) continue;
        G3DFrameLight *L = g3d_frame_light_add(); if (!L) return;
        float s = f->seed * 6.28f;
        float fl = 0.80f + 0.14f * sinf(t * 11.0f + s) + 0.08f * sinf(t * 23.0f + s * 2.0f) + 0.05f * sinf(t * 41.0f + s * 3.7f);
        L->type = G3D_LIGHT_TYPE_POINT; L->lid = -1;
        L->pos = vec3_make(P.x + 0.05f * sinf(t * 9.0f + s), P.y + f->size * 0.6f, P.z + 0.05f * cosf(t * 7.0f + s));
        L->dir = vec3_make(0, -1, 0);
        L->col[0] = 1.0f; L->col[1] = 0.52f; L->col[2] = 0.18f;
        L->intensity = f->base_int * fl; L->range = 8.0f + f->size * 8.0f; L->cone = 0.0f;
    }
}

void g3d_fire_move(int id, float x, float y, float z) {
    if (id < 0 || id >= g_nfire) return;
    g_fires[id].x = x; g_fires[id].y = y; g_fires[id].z = z;
}

void g3d_fire_clear(void) { g_nfire = 0; }
int  g3d_fire_count(void) { return g_nfire; }

void g3d_fire_render(G3DCamera *camera, int flip_y) {
#ifndef VITA
    if (!camera || g_nfire == 0) return;
    ensure_fire_gl();
    if (!g_fire_shader) return;

    float t = (float)g3d_ticks() / 1000.0f;

    /* which fires are visible: from the active scene, near and in front of the camera */
    static unsigned char vis[FIRE_MAX];
    static Vec3 wp[FIRE_MAX];
    Vec3 cp = camera->position, cf = g3d_camera_get_forward(camera);
    int nvis = 0;
    for (int i = 0; i < g_nfire; i++) {
        Fire *f = &g_fires[i]; vis[i] = 0;
        if (!fire_live(f)) continue;
        wp[i] = fire_pos(f);
        float dx = wp[i].x - cp.x, dy = wp[i].y + f->size - cp.y, dz = wp[i].z - cp.z, d2 = dx*dx + dy*dy + dz*dz;
        if (d2 > FIRE_VIEW_DIST * FIRE_VIEW_DIST) continue;
        if (d2 > FIRE_FX_DIST * FIRE_FX_DIST && dx*cf.x + dy*cf.y + dz*cf.z < 0.0f) continue;   /* behind: not even drawn */
        vis[i] = d2 < FIRE_FX_DIST * FIRE_FX_DIST ? 2 : 1;   /* 2 = near: also smoke and sparks */
        nvis++;
    }
    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 vp = mat4_multiply(proj, view);

    Vec3 fwd = g3d_camera_get_forward(camera);
    Vec3 up = vec3_make(0.0f, 1.0f, 0.0f);
    /* cylindrical billboard: horizontal right, vertical up (flames stand upright) */
    Vec3 right = vec3_normalize(vec3_cross(up, fwd));

    G3DShaderProgram *sh = g_fire_shader;
    g3d_shader_use(sh);
    g3d_shader_set_mat4(sh, "uViewProj", vp);
    g3d_shader_set_vec3(sh, "uRight", right);
    g3d_shader_set_vec3(sh, "uUp", up);
    g3d_shader_set_float(sh, "uTime", t);
    if (nvis) {
        int has_depth = g3d_renderer_fresh_scene_depth();
        g3d_shader_set_int(sh, "uHasDepth", has_depth);
        if (has_depth) { g3d_renderer_bind_scene_depth(2); g3d_shader_set_int(sh, "uDepthTex", 2); }
        g3d_shader_set_mat4(sh, "uInvViewProj", mat4_inverse(vp));
        g3d_shader_set_vec3(sh, "uCamPos", cp);
        int fen = 0; Vec3 fcol; float fst = 0.0f, fnd = 1.0f;
        g3d_renderer_get_fog(&fen, &fcol, &fst, &fnd);
        g3d_shader_set_int(sh, "uFogEnabled", fen);
        g3d_shader_set_float(sh, "uFogStart", fst);
        g3d_shader_set_float(sh, "uFogEnd", fnd);
    }

    rhi_set_blend(RHI_BLEND_PREMUL);
    rhi_set_depth_test(1);
    rhi_set_depth_write(0);
    rhi_set_cull(RHI_CULL_NONE);
#ifndef __vita__
    if (!g_fire_flat && nvis) {
        /* volumetric: the box's far faces may lie inside walls or the ground, so with the scene depth at hand
           the occlusion is done in the shader (the ray stops at the scene) and the depth test is off */
        G3DShaderProgram *vs = g_firev_shader;
        int has_depth = g3d_renderer_fresh_scene_depth();
        g3d_shader_use(vs);
        g3d_shader_set_mat4(vs, "uViewProj", vp);
        g3d_shader_set_float(vs, "uTime", t);
        g3d_shader_set_float(vs, "uHW", FIRE_BOX_HW);
        g3d_shader_set_float(vs, "uH", FIRE_BOX_H);
        g3d_shader_set_float(vs, "uGain", 2.4f);
        g3d_shader_set_int(vs, "uHasDepth", has_depth);
        if (has_depth) { g3d_renderer_bind_scene_depth(2); g3d_shader_set_int(vs, "uDepthTex", 2); }
        g3d_shader_set_mat4(vs, "uInvViewProj", mat4_inverse(vp));
        g3d_shader_set_vec3(vs, "uCamPos", cp);
        int fen = 0; Vec3 fcol; float fst = 0.0f, fnd = 1.0f;
        g3d_renderer_get_fog(&fen, &fcol, &fst, &fnd);
        g3d_shader_set_int(vs, "uFogEnabled", fen);
        g3d_shader_set_float(vs, "uFogStart", fst);
        g3d_shader_set_float(vs, "uFogEnd", fnd);
        rhi_set_depth_test(has_depth ? 0 : 1);
        for (int i = 0; i < g_nfire; i++) {
            Fire *f = &g_fires[i];
            if (!vis[i]) continue;
            if (vis[i] == 2) g3d_heat_source(wp[i].x, wp[i].y + f->size * 0.5f, wp[i].z, f->size * 1.5f, f->size * 3.4f, 0.85f);
            g3d_shader_set_vec3(vs, "uBase", wp[i]);
            g3d_shader_set_float(vs, "uSize", f->size);
            g3d_shader_set_float(vs, "uSeed", f->seed);
            g3d_shader_set_int(vs, "uSteps", vis[i] == 2 ? 44 : 20);
            rhi_draw(g_firev_geo, RHI_TOPO_TRIANGLES, 0, 36);
        }
        rhi_set_depth_test(1);
        nvis = 0;   /* the billboards below are skipped */
    }
#endif
    /* three layers: the main column and two smaller ones to the sides, each with its own noise */
    static const float lay_off[3] = { 0.0f, -0.22f, 0.24f }, lay_w[3] = { 0.95f, 0.62f, 0.58f },
                       lay_h[3] = { 1.9f, 1.25f, 1.15f }, lay_seed[3] = { 0.0f, 0.37f, 0.71f };
    for (int i = 0; i < g_nfire && nvis; i++) {
        Fire *f = &g_fires[i];
        if (!vis[i]) continue;
        g3d_shader_set_float(sh, "uSize", f->size);
        if (vis[i] == 2) g3d_heat_source(wp[i].x, wp[i].y + f->size * 0.5f, wp[i].z, f->size * 1.5f, f->size * 3.4f, 0.85f);
#ifdef __vita__
        for (int l = 0; l >= 0; l--) {                              /* PS Vita: just the main column (fill rate) */
#else
        for (int l = (vis[i] == 2 ? 2 : 0); l >= 0; l--) {        /* far: just the main column */
#endif
            Vec3 c = vec3_make(wp[i].x + right.x * lay_off[l] * f->size, wp[i].y, wp[i].z + right.z * lay_off[l] * f->size);
            g3d_shader_set_vec3(sh, "uCenter", c);
            g3d_shader_set_float(sh, "uW", f->size * lay_w[l]);
            g3d_shader_set_float(sh, "uH", f->size * lay_h[l]);
            g3d_shader_set_float(sh, "uSeed", f->seed + lay_seed[l]);
            rhi_draw(g_fire_geo, RHI_TOPO_TRIANGLE_STRIP, 0, 4);
        }
    }
    rhi_geometry_unbind();

    /* ---- smoke, embers and licking flames: emitted into the effects system (lit smoke, soft) ---- */
    static float last_t = 0.0f;
    float dt = (last_t > 0.0f) ? (t - last_t) : 0.016f; last_t = t;
    if (dt > 0.1f) dt = 0.1f; if (dt < 0.0f) dt = 0.0f;
    for (int i = 0; i < g_nfire; i++) {
        Fire *f = &g_fires[i]; if (vis[i] != 2) { f->smoke_acc = f->spark_acc = 0.0f; continue; }
        float S = f->size, fx = wp[i].x, fy = wp[i].y, fz = wp[i].z;
        for (f->smoke_acc += dt; f->smoke_acc > 0.11f; f->smoke_acc -= 0.11f) {
            g3d_fx_emit(0, 2, fx + (frnd()-0.5f)*S*0.3f, fy + S*1.25f, fz + (frnd()-0.5f)*S*0.3f,
                        (frnd()-0.5f)*0.25f, 0.9f + frnd()*0.5f, (frnd()-0.5f)*0.25f,
                        3.5f + frnd()*1.5f, S*0.45f, S*2.4f, 0.32f, 0.0f, 0.0f, 0.0f, 0.0f);
            /* a licking tongue at the base gives the fire body and movement (the volumetric flame has its own) */
#ifndef __vita__
            if (!g_fire_flat) continue;
#endif
            float a = frnd() * 6.2832f, r = frnd() * S * 0.22f;
            g3d_fx_emit(1, 0, fx + cosf(a)*r, fy + S*0.15f, fz + sinf(a)*r,
                        (frnd()-0.5f)*0.2f, S*(1.1f + frnd()*0.6f), (frnd()-0.5f)*0.2f,
                        0.45f + frnd()*0.25f, S*0.30f, S*0.12f, 0.55f, 0.0f, 0.0f, 0.0f, 0.0f);
        }
        for (f->spark_acc += dt; f->spark_acc > 0.06f; f->spark_acc -= 0.06f)
            if (frnd() < 0.55f)
                g3d_fx_emit(4, 2, fx + (frnd()-0.5f)*S*0.4f, fy + S*0.3f, fz + (frnd()-0.5f)*S*0.4f,
                            (frnd()-0.5f)*0.8f, S*(1.4f + frnd()*1.8f), (frnd()-0.5f)*0.8f,
                            1.2f + frnd()*1.2f, S*0.035f, S*0.02f, 1.0f, 0.8f, 0.0f, 0.0f, 0.0f);
    }
    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_blend(RHI_BLEND_NONE);
#else
    (void)camera; (void)flip_y;
#endif
}
