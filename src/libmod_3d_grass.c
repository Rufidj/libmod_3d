/*
 * libmod_3d_grass.c - Dense grass drawn by the GPU (G3D_SET_GRASS). See libmod_3d_grass.h.
 */
#include "libmod_3d_grass.h"
#include "libmod_3d_log.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_material.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_road.h"
#include "libmod_3d_renderer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef VITA
#include "g_rhi.h"

#define CAP_RES   512          /* texels per side of the picture of the ground */
#define RINGS     3
#define MAX_MARKS 512
#define TRAIL_RES  256
#define TRAIL_HALF 40.0f       /* m: the trails are kept this far from the camera */

extern void  g3d_instances_bind_lighting(G3DShaderProgram *sp, G3DCamera *camera, Mat4 view, Mat4 proj);
extern char *g3d_instances_frag_variant(const char *decl, const char *albedo);

static struct {
    int on;
    float density, height, radius;
    float root[3], tip[3];
    float slope_cos, min_y, max_y, wind;
    /* the picture of the ground */
    rhi_target *cap;
    Mat4 cap_vp;
    float cap_x, cap_y, cap_z, cap_half;
    int cap_ok, dirty;
    /* shaders and the blade */
    G3DShaderProgram *cap_sh, *draw_sh;
    int failed;
    rhi_buffer *blade_vb, *blade_ib;
    rhi_geometry *blade;
    rhi_buffer *road_vb;
    rhi_geometry *road_geo;
    int road_cap;
    /* trampled grass: who pushes it, and a picture of the trails around the camera that fades */
    int push_e[16]; float push_r[16]; int n_push;
    float trail_recover;   /* 0 = default (6 s), < 0 = it does not stay lying */
    rhi_target *trail[2]; int trail_cur, trail_ok, trail_ok_once;
    float trail_x, trail_z;
    G3DShaderProgram *trail_sh;
    rhi_buffer *tri_vb; rhi_geometry *tri;
    /* marked entities */
    int mark_e[MAX_MARKS]; float mark_w[MAX_MARKS]; int n_marks;
} G = { 0, 60.0f, 0.45f, 50.0f, { 0.10f, 0.20f, 0.04f }, { 0.42f, 0.58f, 0.16f }, 0.819f, -1e9f, 1e9f, 1.0f };

/* ---- the picture of the ground: height of the topmost surface, how flat it is, how much grass it has ---- */
static const char *cap_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 position;\n"
    "layout(location=1) in vec3 normal;\n"
    "layout(location=2) in vec2 texcoord;\n"
    "uniform mat4 uVP; uniform mat4 uModel; uniform float uCy;\n"
    "out vec3 vN; out vec2 vUV; out float vY;\n"
    "void main() {\n"
    "  vec4 w = uModel * vec4(position, 1.0);\n"
    "  gl_Position = uVP * w;\n"
    "  vN = mat3(uModel) * normal; vUV = texcoord; vY = w.y - uCy;\n"
    "}\n";
static const char *cap_frag =
    "#version 330 core\n"
    "in vec3 vN; in vec2 vUV; in float vY;\n"
    "uniform sampler2D uSplat; uniform int uMode; uniform float uW;\n"   /* 0 = weight uW, 1 = the G layer of the blend map */
    "uniform vec4 uRules; uniform float uCy;\n"     /* the terrain rules of that blend map (rock on slopes, snow above a height) */
    "out vec4 FragColor;\n"
    "void main() {\n"
    "  float w = uMode == 1 ? texture(uSplat, vUV).g * uW : uW;\n"
    "  vec3 n = normalize(vN);\n"
    "  if (uMode == 1 && uRules.x > 0.0) w *= 1.0 - smoothstep(uRules.x + 0.05, uRules.x - 0.05, abs(n.y));\n"
    "  if (uMode == 1 && uRules.z > 0.0) w *= 1.0 - smoothstep(-uRules.z, uRules.z, vY + uCy - uRules.y);\n"
    "  FragColor = vec4(vY, abs(n.y), w, 1.0);\n"
    "}\n";

/* ---- the trails: each frame the previous picture, moved with the camera and faded, plus a disc under each pusher
   that is near the ground ---- */
static const char *trail_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 p;\n"
    "out vec2 vUV;\n"
    "void main(){ vUV = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
static const char *trail_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uPrev; uniform sampler2D uCap; uniform mat4 uCapVP; uniform float uCapY;\n"
    "uniform vec4 uT;\n"                 /* center x, z now; fade factor; half side */
    "uniform vec2 uPrevC;\n"             /* center of the previous picture */
    "uniform vec4 uPush[16]; uniform int uNPush;\n"   /* x, y (bottom), z, radius */
    "void main() {\n"
    "  vec2 xz = uT.xy + (vUV - 0.5) * 2.0 * uT.w;\n"
    "  vec2 pu = (xz - uPrevC) / (2.0 * uT.w) + 0.5;\n"
    "  float v = (pu.x > 0.0 && pu.y > 0.0 && pu.x < 1.0 && pu.y < 1.0) ? texture(uPrev, pu).r * uT.z : 0.0;\n"
    "  vec2 cu = (uCapVP * vec4(xz.x, 0.0, xz.y, 1.0)).xy * 0.5 + 0.5;\n"
    "  float gy = texture(uCap, cu).r + uCapY;\n"
    "  for (int i = 0; i < 16; i++) { if (i >= uNPush) break;\n"
    "    vec4 q = uPush[i]; float d = length(xz - q.xz);\n"
    "    if (q.y - gy < 1.5) v = max(v, 1.0 - smoothstep(q.w * 0.55, q.w, d)); }\n"
    "  F = vec4(v, 0.0, 0.0, 1.0);\n"
    "}\n";

/* ---- the blades ---- */
static const char *draw_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 aB;\n"                 /* x: across the blade -1..1, y: up it 0..1 */
    "uniform mat4 uView; uniform mat4 uProjection;\n"
    "uniform sampler2D uCap; uniform mat4 uCapVP; uniform float uCapY;\n"
    "uniform vec3 uCam;\n"
    "uniform float uSpacing; uniform int uN;\n"
    "uniform vec3 uRing;\n"                            /* inner and outer half side (m), 1 = the last ring (fades out) */
    "uniform vec4 uBlade;\n"                           /* height, width, cos of the steepest slope, time */
    "uniform vec4 uWind;\n"                            /* direction x, z, strength, - */
    "uniform vec2 uYRange;\n"
    "uniform vec3 uRoot; uniform vec3 uTip;\n"
    "uniform int uDbg;\n"
    "uniform sampler2D uTrail; uniform vec4 uTrailP;\n"   /* center x, z, 1 / side, on */
    "out vec3 vN; out vec2 vUV; out vec3 vWP; out vec3 vCol;\n"
    /* integer hash: the cells of a big world are tens of thousands, and sin() of such numbers is noise on the GPU */
    "float h1(vec2 p) { uvec2 q = uvec2(ivec2(floor(p))) * uvec2(1597334673u, 3812015801u);\n"
    "  uint n = (q.x ^ q.y) * 1597334673u; n ^= n >> 16; n *= 2246822519u; n ^= n >> 13; return float(n >> 8) * (1.0 / 16777216.0); }\n"
    "float vn(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);\n"
    "  return mix(mix(h1(i), h1(i + vec2(1, 0)), f.x), mix(h1(i + vec2(0, 1)), h1(i + vec2(1, 1)), f.x), f.y); }\n"
    "void hide() { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); vN = vec3(0, 1, 0); vUV = vec2(0); vWP = vec3(0); vCol = vec3(0); }\n"
    "void main() {\n"
    "  int i = gl_InstanceID;\n"
    "  vec2 cell = vec2(float(i % uN), float(i / uN)) - float(uN / 2) + floor(uCam.xz / uSpacing);\n"
    "  vec2 ctr = (cell + 0.5) * uSpacing;\n"
    "  vec2 dd = abs(ctr - uCam.xz); float cheb = max(dd.x, dd.y);\n"
    "  if (cheb < uRing.x || cheb >= uRing.y) { hide(); return; }\n"   /* it belongs to another ring */
    "  float r1 = h1(cell), r2 = h1(cell + vec2(7919.0, 0.0)), r3 = h1(cell + vec2(0.0, 7919.0)), r4 = h1(cell + vec2(104729.0, 3.0)), r5 = h1(cell + vec2(5.0, 104729.0));\n"
    "  vec2 xz = (cell + vec2(r1, r2)) * uSpacing;\n"
    /* towards the outer edge of a ring that has another one outside, the blades thin out to the density of the next
       one and widen to keep the cover: no seam between rings */
    "  float keep = uRing.z > 0.5 ? 1.0 : mix(1.0, 0.25, smoothstep(uRing.y * 0.6, uRing.y, cheb));\n"
    "  if (r4 > keep) { hide(); return; }\n"
    "  vec2 uv = (uCapVP * vec4(xz.x, 0.0, xz.y, 1.0)).xy * 0.5 + 0.5;\n"
    "  if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0) { hide(); return; }\n"
    "  vec4 g = textureLod(uCap, uv, 0.0);\n"
    "  if (g.a < 0.99) { hide(); return; }\n"          /* no ground there, or its edge */
    "  float y = g.r + uCapY;\n"
    "  if (y < uYRange.x || y > uYRange.y) { hide(); return; }\n"
    "  float pat = vn(xz * 0.11 + 3.7);\n"            /* thicker and thinner patches */
    "  float amount = g.b * smoothstep(uBlade.z - 0.06, uBlade.z + 0.06, g.g) * mix(0.55, 1.25, pat);\n"
    "  if (r3 > amount && uDbg == 0) { hide(); return; }\n"
    "  float dist = length(xz - uCam.xz);\n"
    "  float fade = uRing.z > 0.5 ? 1.0 - smoothstep(uRing.y * 0.55, uRing.y * 0.97, cheb) : 1.0;\n"
    /* far away the meadow is seen as a carpet: one tone, no dark roots, so the last blades melt into the ground */
    "  float far = uRing.z > 0.5 ? smoothstep(uRing.y * 0.3, uRing.y * 0.9, cheb) : 0.0;\n"
    "  float h = uBlade.x * (0.55 + 0.9 * r2) * mix(0.7, 1.2, pat) * fade * clamp(amount * 1.5, 0.35, 1.0);\n"
    "  if (h < 0.02) { hide(); return; }\n"
    "  float w = uBlade.y / sqrt(keep);\n"
    "  float yaw = r1 * 6.2831853;\n"
    "  vec3 side = vec3(cos(yaw), 0.0, sin(yaw));\n"
    /* the lean of each blade and the wind: waves that cross the meadow plus a gust that comes and goes */
    "  vec2 lean = vec2(r5 - 0.5, r4 - 0.5) * 0.7;\n"
    "  vec2 wd = uWind.xy; float t = uBlade.w;\n"
    "  float wave = sin(dot(xz, wd) * 0.35 - t * 2.1 + vn(xz * 0.05) * 4.0) * 0.5 + 0.5;\n"
    "  float gust = vn(xz * 0.03 - wd * t * 0.25);\n"
    "  float bend = uWind.z * (0.15 + 0.55 * wave * wave + 0.5 * gust) + 0.1 * sin(t * 3.1 + r1 * 30.0) * uWind.z;\n"
    "  vec2 b = lean + wd * bend;\n"
    "  if (uTrailP.w > 0.5) { vec2 tu = (xz - uTrailP.xy) * uTrailP.z + 0.5;\n"
    "    float tr = (tu.x > 0.0 && tu.y > 0.0 && tu.x < 1.0 && tu.y < 1.0) ? textureLod(uTrail, tu, 0.0).r : 0.0;\n"
    "    b = mix(b, normalize(lean + vec2(0.001)) * 1.5, tr); h *= 1.0 - 0.45 * tr; }\n"
    "  float s = aB.y;\n"
    "  vec3 base = vec3(xz.x, y - 0.03, xz.y);\n"
    "  vec3 up = vec3(b.x * pow(s, 1.7), (1.0 - 0.35 * dot(b, b) * s * s) * s, b.y * pow(s, 1.7)) * h;\n"
    "  vec3 wp = base + up + side * (aB.x * w * 0.5 * (1.0 - s * 0.82));\n"
    "  vec3 tng = normalize(vec3(b.x * 1.7 * pow(max(s, 0.05), 0.7), 1.0, b.y * 1.7 * pow(max(s, 0.05), 0.7)));\n"
    "  vec3 n = normalize(cross(side, tng));\n"
    "  n = normalize(n + side * aB.x * 0.35);\n"        /* rounded across */
    "  vN = normalize(mix(n, vec3(0.0, 1.0, 0.0), 0.5));\n"   /* half towards the sky: a meadow is lit as a whole */
    "  vUV = vec2(aB.x, s); vWP = wp;\n"
    "  vec3 c = mix(uRoot, uTip, smoothstep(0.0, 1.0, s)) * (0.8 + 0.4 * r4);\n"
    "  c = mix(c, uTip * vec3(1.35, 1.15, 0.55), smoothstep(0.55, 0.95, vn(xz * 0.07 + 11.0)) * 0.6);\n"   /* drier patches */
    /* the root in the shade of the others: darker where the grass is thick */
    "  float ao = mix(mix(0.6, 0.3, clamp(amount, 0.0, 1.0)), 1.0, s);\n"
    "  vCol = uDbg == 1 ? vec3(g.b * 4.0, 0.0, 0.0) : c * mix(ao, 0.8, far);\n"
    "  gl_Position = uProjection * uView * vec4(wp, 1.0);\n"
    "}\n";

static int g_blade_n;   /* indices of the blade */

static int make_shaders(void) {
    if (G.failed) return 0;
    if (G.draw_sh) return 1;
    G.cap_sh = g3d_shader_create(cap_vert, cap_frag);
    char *fs = g3d_instances_frag_variant("in vec3 vCol;\n", "vCol");
    G.draw_sh = fs ? g3d_shader_create(draw_vert, fs) : NULL;
    free(fs);
    /* the blade: two quads and the tip */
    static const float v[] = { -1, 0,  1, 0,  -1, 0.4f,  1, 0.4f,  -1, 0.75f,  1, 0.75f,  0, 1 };
    static const uint32_t ix[] = { 0, 1, 3,  0, 3, 2,  2, 3, 5,  2, 5, 4,  4, 5, 6 };
    g_blade_n = (int)(sizeof ix / sizeof ix[0]);
    static const rhi_vertex_layout lay = { 8, 1, { { 0, 2, RHI_ATTR_FLOAT, 0, 0 } } };
    G.blade_vb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, sizeof v, v);
    G.blade_ib = rhi_buffer_create(RHI_BUFFER_INDEX, RHI_USAGE_STATIC, sizeof ix, ix);
    G.blade = (G.blade_vb && G.blade_ib) ? rhi_geometry_create(&lay, G.blade_vb, G.blade_ib, RHI_INDEX_U32) : NULL;
    if (!G.cap_sh || !G.draw_sh || !G.blade) {
        G.failed = 1;
        g3d_log(G3D_LOG_WARN, "grass: the shaders could not be built\n");
        return 0;
    }
    return 1;
}

void g3d_grass_set(int on, float density, float height, float radius) {
    G.on = on ? 1 : 0;
    if (density > 0.0f) G.density = density > 400.0f ? 400.0f : density;
    if (height > 0.0f) G.height = height;
    if (radius > 1.0f) G.radius = radius > 300.0f ? 300.0f : radius;
    G.dirty = 1;
}
void g3d_grass_color_impl(float rr, float rg, float rb, float tr, float tg, float tb) {
    G.root[0] = rr; G.root[1] = rg; G.root[2] = rb;
    G.tip[0] = tr; G.tip[1] = tg; G.tip[2] = tb;
}
void g3d_grass_params_impl(float max_slope_deg, float min_y, float max_y, float wind) {
    if (max_slope_deg > 0.0f) G.slope_cos = cosf((max_slope_deg > 89.0f ? 89.0f : max_slope_deg) * 0.01745329f);
    G.min_y = min_y; G.max_y = max_y > min_y ? max_y : 1e9f;
    G.wind = wind < 0.0f ? 0.0f : wind;
}
int g3d_grass_ground_impl(int entity, float weight) {
    for (int i = 0; i < G.n_marks; i++) if (G.mark_e[i] == entity) {
        if (weight < 0.0f) { G.mark_e[i] = G.mark_e[--G.n_marks]; G.mark_w[i] = G.mark_w[G.n_marks]; }
        else G.mark_w[i] = weight;
        G.dirty = 1; return 1;
    }
    if (weight < 0.0f) return 1;
    if (G.n_marks >= MAX_MARKS) return 0;
    G.mark_e[G.n_marks] = entity; G.mark_w[G.n_marks] = weight; G.n_marks++;
    G.dirty = 1;
    return 1;
}
void g3d_grass_refresh_impl(void) { G.dirty = 1; }
/* an entity that tramples the grass (a car, a character): radius m; 0 = no longer */
int g3d_grass_pusher_impl(int entity, float radius) {
    for (int i = 0; i < G.n_push; i++) if (G.push_e[i] == entity) {
        if (radius <= 0.0f) { G.n_push--; G.push_e[i] = G.push_e[G.n_push]; G.push_r[i] = G.push_r[G.n_push]; }
        else G.push_r[i] = radius;
        return 1;
    }
    if (radius <= 0.0f) return 1;
    if (G.n_push >= 16) return 0;
    G.push_e[G.n_push] = entity; G.push_r[G.n_push] = radius; G.n_push++;
    return 1;
}
/* seconds the trampled grass takes to stand up again (default 6; 0 = it does not stay lying, it only bends while pushed) */
void g3d_grass_trail_impl(float seconds) { G.trail_recover = seconds > 0.0f ? seconds : -1.0f; }
int  g3d_grass_active(void) { return G.on; }

static float total_radius(void) { return G.radius; }

/* does the box of the mesh, placed by `m`, touch the square of the picture? */
static int box_in(const G3DMesh *me, const Mat4 *m, float x0, float z0, float x1, float z1) {
    const float *a = me->aabb_min, *b = me->aabb_max;
    if (a[0] > b[0]) return 1;                       /* without a box: always */
    float mnx = 1e30f, mxx = -1e30f, mnz = 1e30f, mxz = -1e30f;
    for (int k = 0; k < 8; k++) {
        float px = (k & 1) ? b[0] : a[0], py = (k & 2) ? b[1] : a[1], pz = (k & 4) ? b[2] : a[2];
        float wx = m->m[0] * px + m->m[4] * py + m->m[8] * pz + m->m[12];
        float wz = m->m[2] * px + m->m[6] * py + m->m[10] * pz + m->m[14];
        if (wx < mnx) mnx = wx; if (wx > mxx) mxx = wx; if (wz < mnz) mnz = wz; if (wz > mxz) mxz = wz;
    }
    return !(mxx < x0 || mnx > x1 || mxz < z0 || mnz > z1);
}

/* the engine's roads as bare ground: a ribbon of each one, a little wider than the road and 1.5 m above it (the
   road that is seen, modeled apart, may sit higher than the line of the engine's; a tunnel runs far deeper) */
static int road_ribbons(float x0, float z0, float x1, float z1) {
    int nv = 0, cap = 0;
    G3DVertex *v = NULL;
    for (int r = 0; r < G3D_ROAD_MAX; r++) {
        float len = g3d_road_length(r);
        if (len <= 0.0f) continue;
        const float step = 2.0f;
        int n = (int)(len / step) + 1;
        float px = 0, pz = 0, py = 0, pw = 0, pyaw = 0; int have = 0;
        for (int k = 0; k <= n; k++) {
            float d = k * step; if (d > len) d = len;
            float x = g3d_road_x(r, d), z = g3d_road_z(r, d);
            float marg = g3d_road_width(r, d) * 0.5f + 0.6f;
            int in = x + marg + 4.0f > x0 && x - marg - 4.0f < x1 && z + marg + 4.0f > z0 && z - marg - 4.0f < z1;
            float y = g3d_road_y(r, d) + 1.5f, yaw = g3d_road_yaw(r, d);
            if (in && have) {
                if (nv + 6 > cap) {
                    cap = cap ? cap * 2 : 6 * 1024;
                    G3DVertex *nvv = (G3DVertex *)realloc(v, (size_t)cap * sizeof(G3DVertex));
                    if (!nvv) { free(v); return 0; }
                    v = nvv;
                }
                /* the perpendicular of the heading: x = cos, z = -sin (as the road builds its edges) */
                float ax = cosf(pyaw) * pw, az = -sinf(pyaw) * pw, bx = cosf(yaw) * marg, bz = -sinf(yaw) * marg;
                float q[4][3] = { { px - ax, py, pz - az }, { px + ax, py, pz + az }, { x + bx, y, z + bz }, { x - bx, y, z - bz } };
                static const int tri[6] = { 0, 1, 2, 0, 2, 3 };
                for (int t = 0; t < 6; t++) {
                    G3DVertex *o = &v[nv++]; memset(o, 0, sizeof *o);
                    o->position[0] = q[tri[t]][0]; o->position[1] = q[tri[t]][1]; o->position[2] = q[tri[t]][2];
                    o->normal[1] = 1.0f;
                }
            }
            px = x; pz = z; py = y; pw = marg; pyaw = yaw; have = 1;
        }
    }
    if (nv == 0) { free(v); return 0; }
    if (!G.road_vb || nv > G.road_cap) {
        if (G.road_geo) rhi_geometry_destroy(G.road_geo);
        if (G.road_vb) rhi_buffer_destroy(G.road_vb);
        G.road_vb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, (size_t)cap * sizeof(G3DVertex), NULL);   /* (cap >= nv) */
        static const rhi_vertex_layout lay = { sizeof(G3DVertex), 3, {
            { 0, 3, RHI_ATTR_FLOAT, 0, offsetof(G3DVertex, position) },
            { 1, 3, RHI_ATTR_FLOAT, 0, offsetof(G3DVertex, normal) },
            { 2, 2, RHI_ATTR_FLOAT, 0, offsetof(G3DVertex, texcoord) } } };
        G.road_geo = G.road_vb ? rhi_geometry_create(&lay, G.road_vb, NULL, RHI_INDEX_U32) : NULL;
        G.road_cap = cap;
    }
    if (G.road_vb) rhi_buffer_update(G.road_vb, 0, (size_t)nv * sizeof(G3DVertex), v);
    free(v);
    return G.road_geo ? nv : 0;
}

static float mark_of(int entity) {
    for (int i = 0; i < G.n_marks; i++) if (G.mark_e[i] == entity) return G.mark_w[i];
    return -1.0f;
}

static void capture(G3DCamera *cam) {
    if (!G.cap) {
        rhi_target_desc td = {0};
        td.width = td.height = CAP_RES; td.color_format = RHI_FMT_RGBA16F; td.has_depth = 1;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        G.cap = rhi_target_create(&td);
        if (!G.cap) { G.failed = 1; g3d_log(G3D_LOG_WARN, "grass: no target for the picture of the ground\n"); return; }
    }
    float half = total_radius() + 30.0f;
    float texel = 2.0f * half / CAP_RES;
    float cx = floorf(cam->position.x / (texel * 8.0f) + 0.5f) * texel * 8.0f;   /* on the texel grid: the grass does not swim */
    float cz = floorf(cam->position.z / (texel * 8.0f) + 0.5f) * texel * 8.0f;
    float cy = cam->position.y;
    Mat4 view = mat4_look_at(vec3_make(cx, cy + 600.0f, cz), vec3_make(cx, cy, cz), vec3_make(0.0f, 0.0f, -1.0f));
    Mat4 proj = mat4_ortho(-half, half, -half, half, 1.0f, 1600.0f);
    G.cap_vp = mat4_multiply(proj, view);
    G.cap_x = cx; G.cap_y = cy; G.cap_z = cz; G.cap_half = half;

    int prev_vp[4]; uint32_t prev_fbo = rhi_gl_target_current(); rhi_get_viewport(prev_vp);
    rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE); rhi_set_color_write(1); rhi_set_depth_write(1);
    rhi_set_depth_bias(0.0f, 0.0f); rhi_set_scissor(0, 0, 0, 0, 0);
    rhi_begin_pass(G.cap, 0, 0, CAP_RES, CAP_RES, RHI_CLEAR_COLOR | RHI_CLEAR_DEPTH, 0, 0, 0, 0);
    rhi_set_depth_test(1); rhi_set_depth_func(RHI_DEPTH_LEQUAL);
    G3DShaderProgram *sh = G.cap_sh;
    g3d_shader_use(sh);
    g3d_shader_set_mat4(sh, "uVP", G.cap_vp);
    g3d_shader_set_float(sh, "uCy", cy);
    g3d_shader_set_int(sh, "uSplat", 0);
    float x0 = cx - half, x1 = cx + half, z0 = cz - half, z1 = cz + half;
    int n = 0, drawn = 0; int *ents = g3d_scene_impl_get_entities(&n);
    for (int i = 0; i < n; i++) {
        G3DEntity *e = g3d_entity_impl_get(ents[i]);
        if (!e || !e->active || !e->mesh) continue;
        G3DMesh *me = (G3DMesh *)e->mesh;
        if (me->skinned || !me->rhi_geo || me->blend_alpha > 0.0f) continue;
        float w = mark_of(ents[i]);
        int mode = 0;
        G3DTexture *spl = NULL;
        if (w < 0.0f) {   /* not marked: only a ground with a blend map */
            G3DMaterial *mat = e->material_id >= 0 ? g3d_material_impl_get(e->material_id) : NULL;
            G3DSplatSet *ss = mat ? (G3DSplatSet *)mat->splat : NULL;
            spl = ss ? (G3DTexture *)ss->map : NULL;
            if (!spl || !spl->gl_handle || mat->biome) continue;
            mode = 1; w = 1.0f;
        }
        Mat4 world = g3d_entity_impl_get_world_matrix(ents[i]);
        if (!box_in(me, &world, x0, z0, x1, z1)) continue;
        if (mode == 1) g3d_texture_bind(spl, 0);
        {   G3DMaterial *mt = mode == 1 ? g3d_material_impl_get(e->material_id) : NULL;
            G3DSplatSet *ss = mt ? (G3DSplatSet *)mt->splat : NULL;
            g3d_shader_set_vec4(sh, "uRules", ss ? (Vec4){ ss->rock_cos, ss->snow_y, ss->snow_fade, 0.0f } : (Vec4){ 0, 0, 0, 0 }); }
        g3d_shader_set_int(sh, "uMode", mode);
        g3d_shader_set_float(sh, "uW", w);
        g3d_shader_set_mat4(sh, "uModel", world);
        rhi_draw_indexed(me->rhi_geo, RHI_TOPO_TRIANGLES, me->index_count, 0);
        drawn++;
    }
    int nr = road_ribbons(x0, z0, x1, z1);
    if (nr > 0) {
        g3d_shader_set_int(sh, "uMode", 0);
        g3d_shader_set_float(sh, "uW", 0.0f);
        g3d_shader_set_mat4(sh, "uModel", mat4_identity());
        rhi_draw(G.road_geo, RHI_TOPO_TRIANGLES, 0, (uint32_t)nr);
    }
    rhi_geometry_unbind();
    rhi_gl_target_bind_raw(prev_fbo);
    rhi_viewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    G.cap_ok = 1; G.dirty = 0;
    g3d_log(G3D_LOG_DEBUG, "grass: ground picture at (%.0f, %.0f), %d pieces, %d road triangles\n", cx, cz, drawn, nr / 3);
}

static void trail_update(G3DCamera *cam) {
    G.trail_ok = 0;
    if (G.n_push == 0 || !G.cap_ok) return;
    if (!G.trail_sh) {
        G.trail_sh = g3d_shader_create(trail_vert, trail_frag);
        float tri[] = { -1, -1, 3, -1, -1, 3 }; int comps[1] = { 2 };
        G.tri = rhi_geometry_create_floats(RHI_USAGE_STATIC, tri, sizeof(tri), 1, comps, &G.tri_vb);
        rhi_target_desc td = {0};
        td.width = td.height = TRAIL_RES; td.color_format = RHI_FMT_R8;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        for (int i = 0; i < 2; i++) G.trail[i] = rhi_target_create(&td);
        if (!G.trail_sh || !G.tri || !G.trail[0] || !G.trail[1]) { g3d_log(G3D_LOG_WARN, "grass: no trails\n"); G.n_push = 0; return; }
        G.trail_x = cam->position.x; G.trail_z = cam->position.z;
    }
    static unsigned int t_prev = 0;
    unsigned int now = g3d_ticks();
    float dt = t_prev ? (float)(now - t_prev) / 1000.0f : 0.016f; t_prev = now;
    if (dt > 0.25f) dt = 0.25f;
    float rec = G.trail_recover < 0.0f ? 0.05f : G.trail_recover > 0.0f ? G.trail_recover : 6.0f;
    float texel = 2.0f * TRAIL_HALF / TRAIL_RES;
    float cx = floorf(cam->position.x / texel + 0.5f) * texel, cz = floorf(cam->position.z / texel + 0.5f) * texel;
    Vec4 pu[16]; int np = 0;
    for (int i = 0; i < G.n_push; i++) {
        G3DEntity *e = g3d_entity_impl_get(G.push_e[i]);
        if (!e || !e->active) continue;
        Mat4 m = g3d_entity_impl_get_world_matrix(G.push_e[i]);
        pu[np++] = (Vec4){ m.m[12], m.m[13] - 0.5f, m.m[14], G.push_r[i] };
    }
    int prev_vp[4]; uint32_t prev_fbo = rhi_gl_target_current(); rhi_get_viewport(prev_vp);
    int dst = G.trail_cur ^ 1;
    rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE); rhi_set_depth_test(0); rhi_set_scissor(0, 0, 0, 0, 0);
    rhi_begin_pass(G.trail[dst], 0, 0, TRAIL_RES, TRAIL_RES, 0, 0, 0, 0, 0);
    G3DShaderProgram *sh = G.trail_sh;
    g3d_shader_use(sh);
    rhi_texture_bind(rhi_target_color(G.trail[G.trail_cur]), 0); g3d_shader_set_int(sh, "uPrev", 0);
    rhi_texture_bind(rhi_target_color(G.cap), 1); g3d_shader_set_int(sh, "uCap", 1);
    g3d_shader_set_mat4(sh, "uCapVP", G.cap_vp);
    g3d_shader_set_float(sh, "uCapY", G.cap_y);
    /* fades to 5% in `rec` seconds; the first time there is no previous picture */
    g3d_shader_set_vec4(sh, "uT", (Vec4){ cx, cz, G.trail_ok_once ? expf(-dt / rec * 3.0f) : 0.0f, TRAIL_HALF });
    g3d_shader_set_vec2(sh, "uPrevC", G.trail_x, G.trail_z);
    g3d_shader_set_int(sh, "uNPush", np);
    for (int i = 0; i < np; i++) { char n[16]; snprintf(n, sizeof n, "uPush[%d]", i); g3d_shader_set_vec4(sh, n, pu[i]); }
    rhi_draw(G.tri, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();
    rhi_gl_target_bind_raw(prev_fbo);
    rhi_viewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    rhi_set_depth_test(1);
    G.trail_cur = dst; G.trail_x = cx; G.trail_z = cz; G.trail_ok = 1; G.trail_ok_once = 1;
}

void g3d_grass_prepare(G3DCamera *cam) {
    if (!G.on || !cam || !make_shaders()) return;
    float dx = cam->position.x - G.cap_x, dz = cam->position.z - G.cap_z;
    float lim = G.cap_half - total_radius() - 4.0f;
    if (!G.cap_ok || G.dirty || fabsf(dx) > lim || fabsf(dz) > lim || fabsf(cam->position.y - G.cap_y) > 400.0f)
        capture(cam);
    trail_update(cam);
}

void g3d_grass_render(G3DCamera *cam, int flip_y) {
    if (!G.on || !cam || !G.cap_ok || G.failed) return;
    Mat4 view = g3d_camera_get_view(cam);
    Mat4 proj = g3d_camera_get_projection(cam);
    if (flip_y) { proj.m[1] = -proj.m[1]; proj.m[5] = -proj.m[5]; proj.m[9] = -proj.m[9]; proj.m[13] = -proj.m[13]; }
    G3DShaderProgram *sh = G.draw_sh;
    g3d_instances_bind_lighting(sh, cam, view, proj);   /* (leaves it in use) */
    g3d_shader_set_int(sh, "uAlphaCut", 1);             /* the sun through the blades */
    g3d_shader_set_int(sh, "uHasTex", 0);
    rhi_texture_bind(rhi_target_color(G.trail_ok ? G.trail[G.trail_cur] : G.cap), 3); g3d_shader_set_int(sh, "uTrail", 3);
    g3d_shader_set_vec4(sh, "uTrailP", (Vec4){ G.trail_x, G.trail_z, 1.0f / (2.0f * TRAIL_HALF), G.trail_ok ? 1.0f : 0.0f });
    g3d_shader_set_int(sh, "uDbg", getenv("G3D_GRASS_DBG") ? 1 : 0);   /* G3D_GRASS_DBG=1: every blade, red = how much grass the picture says */
    rhi_texture_bind(rhi_target_color(G.cap), 2);
    g3d_shader_set_int(sh, "uCap", 2);
    g3d_shader_set_mat4(sh, "uCapVP", G.cap_vp);
    g3d_shader_set_float(sh, "uCapY", G.cap_y);
    g3d_shader_set_vec3(sh, "uCam", cam->position);
    g3d_shader_set_vec2(sh, "uYRange", G.min_y, G.max_y);
    g3d_shader_set_vec3(sh, "uRoot", vec3_make(G.root[0], G.root[1], G.root[2]));
    g3d_shader_set_vec3(sh, "uTip", vec3_make(G.tip[0], G.tip[1], G.tip[2]));
    float t = (float)fmod((double)g3d_ticks() / 1000.0, 3600.0);
    {   extern void g3d_weather_wind_dir(float out[4]);   /* the same wind as the trees (G3D_WEATHER_WIND) */
        float w[4]; g3d_weather_wind_dir(w);
        g3d_shader_set_vec4(sh, "uWind", (Vec4){ w[0], w[1], G.wind * 0.35f * w[2], 0.0f }); }
    rhi_set_depth_test(1); rhi_set_depth_func(RHI_DEPTH_LEQUAL); rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE);
    float s0 = 1.0f / sqrtf(G.density);
    float outer = total_radius() / (float)(1 << (RINGS - 1));
    float inner = 0.0f;
    for (int k = 0; k < RINGS; k++) {
        float sp = s0 * (float)(1 << k);
        int n = (int)ceilf(2.0f * outer / sp) + 2;
        if (n > 1200) n = 1200;
        g3d_shader_set_float(sh, "uSpacing", sp);
        g3d_shader_set_int(sh, "uN", n);
        g3d_shader_set_vec3(sh, "uRing", vec3_make(inner, outer, k == RINGS - 1 ? 1.0f : 0.0f));
        /* a blade as wide as the spacing allows: the sparse rings with wider ones so the meadow does not thin out */
        g3d_shader_set_vec4(sh, "uBlade", (Vec4){ G.height, fminf(sp * 0.9f, 0.05f * (float)(1 << k) * 1.15f), G.slope_cos, t });
        rhi_draw_indexed_instanced(G.blade, RHI_TOPO_TRIANGLES, (uint32_t)g_blade_n, 0, (uint32_t)(n * n));
        g3d_renderer_add_stats(1, 0);
        inner = outer; outer *= 2.0f;
    }
    rhi_geometry_unbind();
}

void g3d_grass_shutdown(void) {
    if (G.blade) rhi_geometry_destroy(G.blade);
    if (G.blade_vb) rhi_buffer_destroy(G.blade_vb);
    if (G.blade_ib) rhi_buffer_destroy(G.blade_ib);
    if (G.road_geo) rhi_geometry_destroy(G.road_geo);
    if (G.road_vb) rhi_buffer_destroy(G.road_vb);
    if (G.cap) rhi_target_destroy(G.cap);
    for (int i = 0; i < 2; i++) { if (G.trail[i]) rhi_target_destroy(G.trail[i]); G.trail[i] = NULL; }
    if (G.tri) rhi_geometry_destroy(G.tri);
    if (G.tri_vb) rhi_buffer_destroy(G.tri_vb);
    G.tri = NULL; G.tri_vb = NULL; G.trail_sh = NULL; G.trail_ok = G.trail_ok_once = 0;
    G.blade = NULL; G.blade_vb = G.blade_ib = NULL; G.road_geo = NULL; G.road_vb = NULL; G.cap = NULL; G.road_cap = 0;
    G.cap_ok = 0;
    /* the programs belong to the shader cache, which is freed with the renderer */
    G.cap_sh = G.draw_sh = NULL; G.failed = 0;
}

#else   /* PS Vita: no grass */
void g3d_grass_set(int on, float density, float height, float radius) { (void)on; (void)density; (void)height; (void)radius; }
void g3d_grass_color_impl(float rr, float rg, float rb, float tr, float tg, float tb) { (void)rr; (void)rg; (void)rb; (void)tr; (void)tg; (void)tb; }
void g3d_grass_params_impl(float a, float b, float c, float d) { (void)a; (void)b; (void)c; (void)d; }
int  g3d_grass_ground_impl(int entity, float weight) { (void)entity; (void)weight; return 0; }
int  g3d_grass_pusher_impl(int entity, float radius) { (void)entity; (void)radius; return 0; }
void g3d_grass_trail_impl(float seconds) { (void)seconds; }
void g3d_grass_refresh_impl(void) {}
int  g3d_grass_active(void) { return 0; }
void g3d_grass_prepare(G3DCamera *camera) { (void)camera; }
void g3d_grass_render(G3DCamera *camera, int flip_y) { (void)camera; (void)flip_y; }
void g3d_grass_shutdown(void) {}
#endif
