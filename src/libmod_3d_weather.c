/*
 * libmod_3d_weather.c - snow and rain (see libmod_3d_weather.h).
 */
unsigned int g3d_ticks(void);   /* effects clock (scale and pause: g3d_set_time_scale) */
#include <stdint.h>
#include "libmod_3d_weather.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_math.h"
#include <SDL.h>
#include <math.h>
#include <stdlib.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#define WEATHER_MAX 9000

static int   g_w_type = 0;
static float g_w_int = 0.0f;
static float g_w_wind[2] = { 0.0f, 0.0f };
static float g_w_size = 1.0f, g_w_speed = 1.0f, g_w_col[3] = { 1.0f, 1.0f, 1.0f }, g_w_area = 50.0f;
static int   g_w_style_set = 0;

void g3d_weather_set(int type, float intensity) {
    g_w_type = type < 0 ? 0 : (type > 2 ? 2 : type);
    g_w_int = intensity < 0.0f ? 0.0f : (intensity > 1.0f ? 1.0f : intensity);
}
void g3d_weather_set_wind(float wx, float wz) { g_w_wind[0] = wx; g_w_wind[1] = wz; }
/* the wind for the vegetation: unit direction and strength (a breeze of 1 when there is none: things kept swaying) */
void g3d_weather_wind_dir(float out[4]) {
    float wx = g_w_wind[0], wz = g_w_wind[1], m = sqrtf(wx * wx + wz * wz);
    if (m < 0.01f) { out[0] = 0.8f; out[1] = 0.6f; out[2] = 1.0f; }
    else { out[0] = wx / m; out[1] = wz / m; out[2] = m / 5.0f > 3.0f ? 3.0f : m / 5.0f < 0.3f ? 0.3f : m / 5.0f; }
    out[3] = 0.0f;
}
void g3d_weather_set_style(float size_mul, float speed_mul, float r, float g, float b, float area) {
    g_w_size = size_mul > 0.05f ? size_mul : 0.05f; g_w_speed = speed_mul > 0.05f ? speed_mul : 0.05f;
    g_w_col[0] = r; g_w_col[1] = g; g_w_col[2] = b; g_w_area = area > 10.0f ? area : 10.0f; g_w_style_set = 1;
}

static float g_wet = 0.0f, g_puddle = 0.0f, g_wet_rain = 0.0f;
static float w_sat(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
void g3d_weather_set_wetness(float wet, float puddles, float rain) { g_wet = w_sat(wet); g_puddle = w_sat(puddles); g_wet_rain = w_sat(rain); }
/* the same noise as the shader (wetCell / wetNoise), so the game can know where a puddle is */
static float w_cell(float x, float y) {
    uint32_t h = (uint32_t)(int32_t)x * 374761393u + (uint32_t)(int32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) >> 8) / 16777216.0f;
}
static float w_noise(float x, float y) {
    float ix = floorf(x), iy = floorf(y), fx = x - ix, fy = y - iy;
    fx = fx * fx * (3.0f - 2.0f * fx); fy = fy * fy * (3.0f - 2.0f * fy);
    float a = w_cell(ix, iy) + (w_cell(ix + 1, iy) - w_cell(ix, iy)) * fx;
    float b = w_cell(ix, iy + 1) + (w_cell(ix + 1, iy + 1) - w_cell(ix, iy + 1)) * fx;
    return a + (b - a) * fy;
}
static float w_step(float a, float b, float v) { float t = w_sat((v - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
float g3d_weather_puddle_at(float x, float z) {
    if (g_puddle <= 0.001f) return 0.0f;
    float n = w_noise(x * 0.13f, z * 0.13f) * 0.62f + w_noise(x * 0.37f + 17.0f, z * 0.37f + 17.0f) * 0.28f
            + w_noise(x * 1.1f + 5.0f, z * 1.1f + 5.0f) * 0.10f;
    float edge = 0.97f - g_puddle * 0.47f;
    return w_step(edge - 0.035f, edge + 0.035f, n) * w_step(0.0f, 0.10f, g_puddle);
}
void g3d_weather_get_wetness(float out[4]) { out[0] = g_wet; out[1] = g_puddle; out[2] = g_wet_rain; out[3] = (float)(g3d_ticks() % 1000000u) * 0.001f; }

#ifndef VITA
static G3DShaderProgram *g_w_shader = NULL;
static rhi_geometry *g_w_geo = NULL;

static const char *w_vert =
    "#version 330 core\n"
    "uniform mat4 uVP; uniform vec3 uCam; uniform vec3 uRight; uniform float uTime; uniform float uCount;\n"
    "uniform vec3 uWind; uniform float uType; uniform float uSize; uniform float uSpeed; uniform vec3 uBox;\n"
    "uniform sampler2D uRoof; uniform float uRoofOn; uniform float uRoofCs; uniform float uRoofN; uniform vec2 uRoofCtr; uniform float uRoofHalf;\n"   /* roof map */
    "uniform vec4 uHole;\n"   /* sphere without flakes (the car with the camera inside) */
    "out vec2 vUV; out float vA;\n"
    "float h1(float n){ return fract(sin(n*12.9898)*43758.5453); }\n"
    "void main(){\n"
    "  int id = gl_VertexID / 6; int c = gl_VertexID % 6; float fid = float(id);\n"
    "  if (fid >= uCount) { gl_Position = vec4(2.0,2.0,2.0,1.0); vUV = vec2(0.0); vA = 0.0; return; }\n"
    "  vec3 r = vec3(h1(fid+1.0), h1(fid+7.3), h1(fid+13.7));\n"
    "  bool snow = uType < 1.5;\n"
    "  float fall = snow ? (0.9 + 1.3*h1(fid+3.1)) : (16.0 + 7.0*h1(fid+3.1));\n"
    "  vec3 vel = vec3(uWind.x * (snow ? 1.0 : 0.35), -fall*uSpeed, uWind.z * (snow ? 1.0 : 0.35));\n"
    "  vec3 p = r*uBox + vel*uTime;\n"
    "  if (snow) { p.x += sin(uTime*(0.5+r.x*0.8)+fid)*0.7; p.z += cos(uTime*(0.4+r.z*0.8)+fid*1.7)*0.7; }\n"
    "  vec3 rel = mod(p - uCam + uBox*0.5, uBox) - uBox*0.5;\n"
    "  vec3 w = uCam + rel;\n"
    /* under a roof (tunnel, cave, bridge) nothing falls: a drop is only seen above the first thing in its vertical */
    "  if (uRoofOn > 0.5 && max(abs(w.x-uRoofCtr.x), abs(w.z-uRoofCtr.y)) < uRoofHalf && w.y < texelFetch(uRoof, ivec2(mod(floor(w.xz / uRoofCs), uRoofN)), 0).r) { gl_Position = vec4(2.0,2.0,2.0,1.0); vUV = vec2(0.0); vA = 0.0; return; }\n"
    "  if (uHole.w > 0.0 && length(w - uHole.xyz) < uHole.w) { gl_Position = vec4(2.0,2.0,2.0,1.0); vUV = vec2(0.0); vA = 0.0; return; }\n"
    "  vec2 q = (c==0)?vec2(-0.5,-0.5):(c==1)?vec2(0.5,-0.5):(c==2)?vec2(0.5,0.5):(c==3)?vec2(-0.5,-0.5):(c==4)?vec2(0.5,0.5):vec2(-0.5,0.5);\n"
    "  vec3 pos;\n"
    "  if (snow) { float s = (0.055 + 0.085*h1(fid+9.0)) * uSize; pos = w + (uRight*q.x + vec3(0.0,1.0,0.0)*q.y) * s; }\n"
    "  else { vec3 rt = normalize(vec3(uRight.x, 0.0, uRight.z) + vec3(0.0001)); pos = w + rt*q.x*0.035*uSize + vec3(0.0,1.0,0.0)*q.y*0.75*uSize; }\n"
    "  gl_Position = uVP * vec4(pos, 1.0);\n"
    "  vUV = q + 0.5;\n"
    "  float d = length(rel);\n"
    "  vA = smoothstep(0.7, 3.5, d) * (1.0 - smoothstep(uBox.x*0.36, uBox.x*0.5, length(rel.xz)));\n"
    "}\n";

static const char *w_frag =
    "#version 330 core\n"
    "in vec2 vUV; in float vA; uniform vec3 uColor; uniform float uType; out vec4 F;\n"
    "void main(){\n"
    "  vec2 p = vUV*2.0-1.0; float a;\n"
    "  if (uType < 1.5) { a = (1.0 - smoothstep(0.15, 1.0, length(p))) * 0.95; }\n"
    "  else { a = (1.0 - smoothstep(0.0, 1.0, abs(p.x))) * (1.0 - smoothstep(0.55, 1.0, abs(p.y))) * 0.5; }\n"   /* smoothstep with reversed edges is undefined: in SPIR-V it gave 0 and the rain was not visible */
    "  F = vec4(uColor, a * vA);\n"
    "}\n";

/* ---- roof map ----
   Grid of ROOF_N x ROOF_N cells of ROOF_CS meters around the camera (anchored to the world: each world cell always falls
   on the same texel of the texture, so it does not need shifting). Each texel stores the height of the FIRST thing a
   vertical ray cast from high above finds: the ground in the open, and the roof, the hill or the bridge when there is
   something above. A point is sheltered if what is above is well above it. Used by the drops (not drawn under a
   roof), wet ground and puddles (dry under a roof: see g3d_weather_roof_bind) and the game (g3d_weather_cover and
   g3d_weather_shelter: the rain sound, splashes). Rays are spread across frames (nearby cells
   first) and only cast while it rains, snows or the ground is wet. */
#define ROOF_N      128
#define ROOF_CS     1.5f                               /* cell side in meters: 192 m per side in total */
#define ROOF_RAYS   384                                /* rays per frame at most */
#define ROOF_NADA   (-1.0e9f)                          /* no data or nothing below: in the open */
#define ROOF_DESDE  0.8f                               /* meters of roof above from which it starts to cover */
#define ROOF_HASTA  2.0f                               /* ... and fully */
#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#ifdef USE_JOLT
extern float g3d_jolt_ground_below(float x, float z, float y_top, float y_min);
extern int g3d_jolt_mesh_count(void);
#endif
static float  g_hole[4];
void g3d_weather_hole(float x, float y, float z, float r) { g_hole[0] = x; g_hole[1] = y; g_hole[2] = z; g_hole[3] = r > 0.0f ? r : 0.0f; }
static float  g_roof[ROOF_N * ROOF_N];
static int    g_roof_cx[ROOF_N * ROOF_N], g_roof_cz[ROOF_N * ROOF_N];
static unsigned char g_roof_ok[ROOF_N * ROOF_N];
static int    g_roof_meshes = -1, g_roof_rr = 0, g_roof_on = 0, g_roof_dirty = 0;
static int    g_roof_ccx = 0, g_roof_ccz = 0;          /* camera cell at the last update */
static float  g_roof_shelter = 0.0f;
static GLuint g_roof_tex = 0; static rhi_texture *g_roof_rhi = NULL;

static int roof_mod(int a) { a %= ROOF_N; return a < 0 ? a + ROOF_N : a; }
/* Sky occlusion: under a roof (tunnel, bridge, arcade, cave) the ambient light and the sky's light (IBL) go down. It uses this same
   map, so while it is on the map is kept up to date even when it does not rain. 0 = off; 1 = nothing of the sky reaches under a roof.
   G3D_SKY_OCC=<0..1> sets it (tests). */
static float g_sky_occ = -1.0f;
float g3d_weather_sky_occlusion(void) {
    if (g_sky_occ < 0.0f) { const char *e = getenv("G3D_SKY_OCC"); g_sky_occ = e ? (float)atof(e) : 0.75f; }
    return g_sky_occ;
}
void g3d_weather_set_sky_occlusion(float k) { g_sky_occ = k < 0.0f ? 0.0f : (k > 1.0f ? 1.0f : k); }
float g3d_weather_get_snow(void);
static int roof_activo(void) { return (g_w_type != 0 && g_w_int > 0.001f) || g_wet > 0.001f || g_puddle > 0.001f || g3d_weather_get_snow() > 0.001f || g3d_weather_sky_occlusion() > 0.001f; }

/* height of what is above world cell (X, Z); ROOF_NADA if unknown */
static float roof_celda(int X, int Z) {
    if (!g_roof_on) return ROOF_NADA;
    int t = roof_mod(Z) * ROOF_N + roof_mod(X);
    if (g_roof_cx[t] != X || g_roof_cz[t] != Z || !g_roof_ok[t]) return ROOF_NADA;
    return g_roof[t];
}
static float roof_cubre(float techo, float y) { return w_step(ROOF_DESDE, ROOF_HASTA, techo - y); }

/* Updates the map around the camera (g3d_weather_frame, at the start of each render). */
static void roof_update(Vec3 cam) {
#if defined(__vita__) && defined(USE_JOLT)
    /* PS Vita: no roof map (hundreds of rays per frame): one ray every few frames tells whether the camera is
       sheltered, and then it stops raining */
    {   static unsigned n = 0; static float quiere = 0.0f;
        if (!roof_activo() || g3d_jolt_mesh_count() <= 0) { g_roof_shelter = 0.0f; quiere = 0.0f; return; }
        if ((n++ % 8) == 0) { float y = g3d_jolt_ground_below(cam.x, cam.z, cam.y + 200.0f, cam.y - 5.0f); quiere = (y > cam.y + 1.5f) ? 1.0f : 0.0f; }
        g_roof_shelter += (quiere - g_roof_shelter) * 0.2f;
        return;
    }
#endif
#ifdef USE_JOLT
    int meshes = g3d_jolt_mesh_count();
    if (meshes <= 0 || !roof_activo()) { g_roof_on = 0; g_roof_shelter = 0.0f; return; }
    if (meshes != g_roof_meshes) {                     /* another level: everything again */
        g_roof_meshes = meshes;
        for (int t = 0; t < ROOF_N * ROOF_N; t++) { g_roof_ok[t] = 0; g_roof[t] = ROOF_NADA; g_roof_cx[t] = 0x7fffffff; }
    }
    int ccx = (int)floorf(cam.x / ROOF_CS), ccz = (int)floorf(cam.z / ROOF_CS), x0 = ccx - ROOF_N / 2, z0 = ccz - ROOF_N / 2;
    float ytop = cam.y + 400.0f, ymin = cam.y - 300.0f;
    int budget = ROOF_RAYS;
    /* first forget every texel that now stands for another world cell: the shader reads them all, and one waiting
       for its ray would darken the ground with what is over a place left behind */
    for (int jj = 0; jj < ROOF_N; jj++) {
        int Z = z0 + jj, j = roof_mod(Z);
        for (int ii = 0; ii < ROOF_N; ii++) {
            int X = x0 + ii, t = j * ROOF_N + roof_mod(X);
            if (g_roof_cx[t] != X || g_roof_cz[t] != Z) {
                g_roof_cx[t] = X; g_roof_cz[t] = Z; g_roof_ok[t] = 0; g_roof[t] = ROOF_NADA; g_roof_dirty = 1;
            }
        }
    }
    for (int pass = 0; pass < 3 && budget > 0; pass++) {
        int rad = pass == 0 ? 12 : (pass == 1 ? 40 : ROOF_N);    /* first the surroundings, then what is visible, then the rest */
        int ja = pass == 2 ? 0 : ROOF_N / 2 - rad, jb = pass == 2 ? ROOF_N : ROOF_N / 2 + rad;
        if (ja < 0) ja = 0; if (jb > ROOF_N) jb = ROOF_N;
        for (int jj = ja; jj < jb && budget > 0; jj++) {
            int Z = z0 + jj, j = roof_mod(Z);
            for (int ii = ja; ii < jb && budget > 0; ii++) {
                int X = x0 + ii, t = j * ROOF_N + roof_mod(X);
                if (g_roof_ok[t]) continue;
                float y = g3d_jolt_ground_below(((float)X + 0.5f) * ROOF_CS, ((float)Z + 0.5f) * ROOF_CS, ytop, ymin);
                g_roof[t] = (y > -1.0e29f) ? y : ROOF_NADA; g_roof_ok[t] = 1; budget--; g_roof_dirty = 1;
            }
        }
    }
    for (int k = 0; k < 32 && budget > 0; k++, budget--) {        /* slow re-check (something moving, a door opening) */
        g_roof_rr = (g_roof_rr + 1) % (ROOF_N * ROOF_N); g_roof_ok[g_roof_rr] = 0;
    }
    g_roof_ccx = ccx; g_roof_ccz = ccz; g_roof_on = 1;
    /* how sheltered the camera is: what is above in a circle of about 6 m (so the sound changes gradually
       when entering a tunnel); about 3 m from the camera it counts more */
    {
        float sum = 0.0f, wsum = 0.0f;
        for (int dz = -4; dz <= 4; dz++) for (int dx = -4; dx <= 4; dx++) {
            int d2 = dx * dx + dz * dz; if (d2 > 17) continue;
            float w = d2 <= 4 ? 2.0f : 1.0f;
            sum += w * roof_cubre(roof_celda(ccx + dx, ccz + dz), cam.y); wsum += w;
        }
        g_roof_shelter = sum / wsum;
    }
    if (!g_roof_tex) {
        rhi_texture_desc rd = {0};
        rd.format = RHI_FMT_R32F; rd.width = rd.height = ROOF_N; rd.mip_levels = 1;
        rd.sampler.wrap_u = rd.sampler.wrap_v = RHI_WRAP_REPEAT;     /* filtro NEAREST */
        g_roof_rhi = rhi_texture_create(&rd);
        rhi_texture_update(g_roof_rhi, 0, 0, 0, 0, ROOF_N, ROOF_N, g_roof);
        g_roof_tex = rhi_gl_texture_id(g_roof_rhi);
        g_roof_dirty = 0;
    } else if (g_roof_dirty) {
        rhi_texture_update(g_roof_rhi, 0, 0, 0, 0, ROOF_N, ROOF_N, g_roof);
        g_roof_dirty = 0;
    }
#else
    (void)cam;
#endif
}

/* Binds the roof map on unit 'unit' and passes its data to the shader (uRoof, uRoofOn, uRoofCs, uRoofN, uRoofCtr,
   uRoofHalf). Leaves unit 0 active. */
void g3d_weather_frame(G3DCamera *camera) { if (camera) roof_update(camera->position); }
void g3d_weather_roof_bind(G3DShaderProgram *sh, int unit) {
    int on = g_roof_on && g_roof_tex;
    if (on) { rhi_texture_bind_gl(g_roof_tex, unit); glActiveTexture(GL_TEXTURE0); }
    g3d_shader_set_sampler2d(sh, "uRoof", unit);
    g3d_shader_set_float(sh, "uRoofOn", on ? 1.0f : 0.0f);
    g3d_shader_set_float(sh, "uRoofCs", ROOF_CS);
    g3d_shader_set_float(sh, "uRoofN", (float)ROOF_N);
    g3d_shader_set_vec2(sh, "uRoofCtr", ((float)g_roof_ccx + 0.5f) * ROOF_CS, ((float)g_roof_ccz + 0.5f) * ROOF_CS);
    g3d_shader_set_float(sh, "uRoofHalf", (float)(ROOF_N / 2 - 2) * ROOF_CS);
    g3d_shader_set_float(sh, "uSkyOcc", g3d_weather_sky_occlusion());
}

float g3d_weather_cover(float x, float y, float z) {
    if (!g_roof_on) return 0.0f;
    float gx = x / ROOF_CS - 0.5f, gz = z / ROOF_CS - 0.5f, ix = floorf(gx), iz = floorf(gz), fx = gx - ix, fz = gz - iz;
    int X = (int)ix, Z = (int)iz;
    float a = roof_cubre(roof_celda(X, Z), y), b = roof_cubre(roof_celda(X + 1, Z), y);
    float c = roof_cubre(roof_celda(X, Z + 1), y), d = roof_cubre(roof_celda(X + 1, Z + 1), y);
    return (a + (b - a) * fx) * (1.0f - fz) + (c + (d - c) * fx) * fz;
}
float g3d_weather_shelter(void) { return g_roof_on ? g_roof_shelter : 0.0f; }

static void ensure_w_gl(void) {
    if (g_w_shader) return;
    g_w_shader = g3d_shader_create(w_vert, w_frag);
    g_w_geo = rhi_geometry_create_empty();          /* no attributes: vertices come from gl_VertexID */
}
#endif

#ifdef __vita__
/* PS Vita: no gl_VertexID nor textures in the vertex shader. Drops go in a fixed buffer (three random numbers and the
   corner of each one) and the vertex shader moves them: the CPU does nothing per drop. Fewer than on PC: fill rate is costly. */
#define WV_NIEVE 1100
#define WV_LLUVIA 700
static const char *wv_vert =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec3 normal;\n"           /* x: speed randomness */
    "layout(location = 2) in vec2 texcoord;\n"         /* esquina: -0.5..0.5 */
    "uniform mat4 uVP; uniform vec3 uCam; uniform vec3 uRight; uniform float uTime;\n"
    "uniform vec3 uWind; uniform float uSnow; uniform float uSize; uniform float uSpeed; uniform vec3 uBox;\n"
    "out vec2 vUV; out float vA;\n"
    "void main(){\n"
    "  float fall = mix(16.0 + 7.0*normal.x, 0.9 + 1.3*normal.x, uSnow);\n"
    "  vec3 vel = vec3(uWind.x * mix(0.35, 1.0, uSnow), -fall*uSpeed, uWind.z * mix(0.35, 1.0, uSnow));\n"
    "  vec3 p = position*uBox + vel*uTime;\n"
    "  p.x += uSnow * sin(uTime*(0.5+position.x*0.8) + normal.x*40.0)*0.7;\n"
    "  vec3 rel = (fract((p - uCam)/uBox + vec3(0.5)) - vec3(0.5))*uBox;\n"
    "  vec2 tam = mix(vec2(0.045, 0.85), vec2(0.07 + 0.09*normal.x), uSnow) * uSize;\n"
    "  vec3 pos = uCam + rel + uRight*(texcoord.x*tam.x) + vec3(0.0, texcoord.y*tam.y, 0.0);\n"
    "  gl_Position = uVP * vec4(pos, 1.0);\n"
    "  vUV = texcoord*2.0;\n"
    "  vA = clamp((length(rel) - 0.7)*0.4, 0.0, 1.0) * clamp((uBox.x*0.5 - length(rel.xz))*(7.0/uBox.x), 0.0, 1.0);\n"
    "}\n";
static const char *wv_frag =
    "#version 330 core\n"
    "in vec2 vUV; in float vA; uniform vec3 uColor; uniform float uSnow; out vec4 F;\n"
    "void main(){\n"
    "  float nieve = clamp(1.0 - dot(vUV, vUV), 0.0, 1.0) * 0.95;\n"
    "  float lluvia = (1.0 - abs(vUV.x)) * (1.0 - vUV.y*vUV.y) * 0.75;\n"
    "  F = vec4(uColor, mix(lluvia, nieve, uSnow) * vA);\n"
    "}\n";
static G3DShaderProgram *g_wv_shader = NULL;
static rhi_geometry *g_wv_geo = NULL; static rhi_buffer *g_wv_rvb = NULL;

static void ensure_wv_gl(void) {
    if (g_wv_shader) return;
    static const float esq[6][2] = { {-0.5f,-0.5f}, {0.5f,-0.5f}, {0.5f,0.5f}, {-0.5f,-0.5f}, {0.5f,0.5f}, {-0.5f,0.5f} };
    float *b = (float *)malloc(WV_NIEVE * 6 * 8 * sizeof(float)), *o = b;
    if (!b) return;
    uint32_t s = 12345u;
#define AZAR() ((s = s * 1664525u + 1013904223u), (float)(s >> 8) / 16777216.0f)
    for (int i = 0; i < WV_NIEVE; i++) {
        float x = AZAR(), y = AZAR(), z = AZAR(), v = AZAR();
        for (int c = 0; c < 6; c++, o += 8) { o[0] = x; o[1] = y; o[2] = z; o[3] = v; o[4] = 0; o[5] = 0; o[6] = esq[c][0]; o[7] = esq[c][1]; }
    }
#undef AZAR
    g_wv_shader = g3d_shader_create(wv_vert, wv_frag);
    { int comps[3] = {3, 3, 2}; g_wv_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, b, WV_NIEVE * 6 * 8 * sizeof(float), 3, comps, &g_wv_rvb); }
    free(b);
}

static void vita_weather_render(G3DCamera *camera, int flip_y) {
    float fuerza = g_w_int * (1.0f - g_roof_shelter);
    if (!camera || g_w_type == 0 || fuerza <= 0.02f) return;
    ensure_wv_gl();
    if (!g_wv_shader) return;
    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    int nieve = g_w_type == 1;
    float area = (g_w_area < 34.0f ? g_w_area : 34.0f);             /* smaller box than on PC: the same density with fewer drops */
    float color[3] = { g_w_col[0], g_w_col[1], g_w_col[2] };
    if (!g_w_style_set && !nieve) { color[0] = 0.75f; color[1] = 0.82f; color[2] = 0.95f; }
    g3d_shader_use(g_wv_shader);
    g3d_shader_set_mat4(g_wv_shader, "uVP", mat4_multiply(proj, view));
    g3d_shader_set_vec3(g_wv_shader, "uCam", camera->position);
    g3d_shader_set_vec3(g_wv_shader, "uRight", g3d_camera_get_right(camera));
    g3d_shader_set_float(g_wv_shader, "uTime", (float)(g3d_ticks() % 600000u) * 0.001f);
    g3d_shader_set_vec3(g_wv_shader, "uWind", vec3_make(g_w_wind[0], 0.0f, g_w_wind[1]));
    g3d_shader_set_float(g_wv_shader, "uSnow", nieve ? 1.0f : 0.0f);
    g3d_shader_set_float(g_wv_shader, "uSize", g_w_size);
    g3d_shader_set_float(g_wv_shader, "uSpeed", g_w_speed);
    g3d_shader_set_vec3(g_wv_shader, "uBox", vec3_make(area, area * 0.6f, area));
    g3d_shader_set_vec3(g_wv_shader, "uColor", vec3_make(color[0], color[1], color[2]));
    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_test(1); rhi_set_depth_write(0); rhi_set_cull(RHI_CULL_NONE);
    rhi_draw(g_wv_geo, RHI_TOPO_TRIANGLES, 0, (uint32_t)((int)((nieve ? WV_NIEVE : WV_LLUVIA) * fuerza) * 6));
    rhi_geometry_unbind();
    rhi_set_depth_write(1); rhi_set_blend(RHI_BLEND_NONE);
}
#endif

void g3d_weather_render(G3DCamera *camera, int flip_y) {
#ifdef __vita__
    vita_weather_render(camera, flip_y);
    return;
#endif
#ifndef VITA
    if (!camera || g_w_type == 0 || g_w_int <= 0.001f) return;
    ensure_w_gl();
    if (!g_w_shader) return;
    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 vp = mat4_multiply(proj, view);
    Vec3 cR = g3d_camera_get_right(camera);
    float time = (float)fmod((double)g3d_ticks() / 1000.0, 3600.0);
    float maxn = (g_w_type == 1) ? 8000.0f : 6000.0f;
    float color[3] = { g_w_col[0], g_w_col[1], g_w_col[2] };
    if (!g_w_style_set) {                            /* default: white snow, bluish rain */
        if (g_w_type == 1) { color[0] = 1.0f; color[1] = 1.0f; color[2] = 1.0f; } else { color[0] = 0.75f; color[1] = 0.82f; color[2] = 0.95f; }
    }
    g3d_shader_use(g_w_shader);
    g3d_shader_set_mat4(g_w_shader, "uVP", vp);
    g3d_shader_set_vec3(g_w_shader, "uCam", camera->position);
    { Vec4 hv = { g_hole[0], g_hole[1], g_hole[2], g_hole[3] }; g3d_shader_set_vec4(g_w_shader, "uHole", hv); }
    g3d_shader_set_vec3(g_w_shader, "uRight", cR);
    g3d_shader_set_float(g_w_shader, "uTime", time);
    g3d_shader_set_float(g_w_shader, "uCount", maxn * g_w_int);
    g3d_shader_set_vec3(g_w_shader, "uWind", vec3_make(g_w_wind[0], 0.0f, g_w_wind[1]));
    g3d_shader_set_float(g_w_shader, "uType", (float)g_w_type);
    g3d_shader_set_float(g_w_shader, "uSize", g_w_size);
    g3d_shader_set_float(g_w_shader, "uSpeed", g_w_speed);
    g3d_shader_set_vec3(g_w_shader, "uBox", vec3_make(g_w_area, g_w_area * 0.6f, g_w_area));
    g3d_shader_set_vec3(g_w_shader, "uColor", vec3_make(color[0], color[1], color[2]));
    g3d_weather_roof_bind(g_w_shader, 0);
    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_test(1); rhi_set_depth_write(0); rhi_set_cull(RHI_CULL_NONE);
    {   /* only the drops that are really drawn (the shader discarded the rest, but after running): 6 vertices per drop */
        int n_gotas = (int)(maxn * g_w_int) + 1;
        if (n_gotas > WEATHER_MAX) n_gotas = WEATHER_MAX;
        rhi_draw(g_w_geo, RHI_TOPO_TRIANGLES, 0, (uint32_t)(n_gotas * 6));
    }
    rhi_geometry_unbind();
    rhi_set_depth_write(1);
#else
    (void)camera; (void)flip_y;
#endif
}

/* nieve cuajada (ver libmod_3d_weather.h) */
static float g_snow_cover = 0.0f;
void  g3d_weather_snow(float amount) { g_snow_cover = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount); }
float g3d_weather_get_snow(void) { return g_snow_cover; }
