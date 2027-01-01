/*
 * libmod_3d_shader.c - Shader Compilation and Management Implementation
 *
 * Compiles GLSL shaders, links programs, and manages uniforms
 */

#include "libmod_3d_shader.h"
#include "libmod_3d_gi.h"
#include "libmod_3d_log.h"
#include "libmod_3d_glcaps.h"
#include "libmod_3d_cloud_glsl.h"
#include "libmod_3d_cluster.h"   /* G3D_CLUSTER_GLSL */
#include "libmod_3d_mesh.h"   /* G3D_SKIN_MAX_BONES */
#include <stdio.h>
#include <SDL.h>
#include <stdlib.h>
#include <string.h>

#ifdef VITA
#include "libmod_ray_vita_gl.h"
#else
#ifdef _WIN32
#include <GL/glew.h>
#elif defined(__ANDROID__)
#include <GLES2/gl2.h>
#else
/* GL_GLEXT_PROTOTYPES gives real prototypes for GL 2.0+ entry points
   (glUniform3f, etc). Without them the compiler assumes implicit int(...)
   declarations and promotes float args to double -> wrong uniform values. */
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#endif

/* Compute-stage constants, guarded so this file still builds against a GLES2 or
   GL 2.1 header set (the code using them is runtime-gated on caps->compute). */
#ifndef GL_COMPUTE_SHADER
#define GL_COMPUTE_SHADER 0x91B9
#endif
#ifndef GL_SHADER_IMAGE_ACCESS_BARRIER_BIT
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT 0x00000020
#endif
#ifndef GL_TEXTURE_FETCH_BARRIER_BIT
#define GL_TEXTURE_FETCH_BARRIER_BIT 0x00000008
#endif
#ifndef GL_TEXTURE_UPDATE_BARRIER_BIT
#define GL_TEXTURE_UPDATE_BARRIER_BIT 0x00000100
#endif

/* ============================================================================
   SHADER COMPILATION  (compiling, linking and uniforms live in the RHI: libmod_3d_rhi.h)
   ============================================================================
 */

static G3DShaderProgram *program_from_rhi(const rhi_program_desc *d, const char *what) {
    G3DShaderProgram *program = (G3DShaderProgram *)calloc(1, sizeof(G3DShaderProgram));
    if (!program) return NULL;
    program->rhi = rhi_program_create(d, program->error_log, sizeof(program->error_log));
    if (!program->rhi) {
        g3d_log(G3D_LOG_ERROR, "%s compilation/link failed\n%s\n", what, program->error_log);
        free(program);
        return NULL;
    }
    program->linked = 1;
    program->id = (int)rhi_gl_program_id(program->rhi);   /* espejo transitorio */
    return program;
}

/* PS5: the shader driver links each program slowly and modules request the
 * same source many times (glTF submeshes, water, sky). Keep one program per
 * distinct source pair and never free it through g3d_shader_free. */
#if defined(__PROSPERO__)
#define G3D_SHADER_CACHE_MAX 128
typedef struct { char *vs; char *fs; G3DShaderProgram *prog; } G3DShaderCacheEntry;
static G3DShaderCacheEntry g3d_shader_cache[G3D_SHADER_CACHE_MAX];
static int g3d_shader_cache_count = 0;

static int g3d_shader_is_cached(G3DShaderProgram *program) {
    for (int i = 0; i < g3d_shader_cache_count; i++)
        if (g3d_shader_cache[i].prog == program) return 1;
    return 0;
}
#endif

static G3DShaderProgram *g3d_shader_create_uncached(const char *vert_source, const char *frag_source);

G3DShaderProgram *g3d_shader_create(const char *vert_source, const char *frag_source) {
#if defined(__PROSPERO__)
    for (int i = 0; i < g3d_shader_cache_count; i++) {
        if (strcmp(g3d_shader_cache[i].vs, vert_source) == 0 && strcmp(g3d_shader_cache[i].fs, frag_source) == 0)
            return g3d_shader_cache[i].prog;
    }
#endif
    Uint32 sp_t0 = SDL_GetTicks();
    G3DShaderProgram *prog = g3d_shader_create_uncached(vert_source, frag_source);
    g3d_log(G3D_LOG_DEBUG, "TIMING shader %ums frag=\"%.40s\"\n", (unsigned)(SDL_GetTicks() - sp_t0),
           frag_source ? frag_source : "?");
#if defined(__PROSPERO__)
    if (prog && g3d_shader_cache_count < G3D_SHADER_CACHE_MAX) {
        g3d_shader_cache[g3d_shader_cache_count].vs = strdup(vert_source);
        g3d_shader_cache[g3d_shader_cache_count].fs = strdup(frag_source);
        g3d_shader_cache[g3d_shader_cache_count].prog = prog;
        g3d_shader_cache_count++;
    }
#endif
    return prog;
}

static G3DShaderProgram *g3d_shader_create_uncached(const char *vert_source, const char *frag_source) {
    rhi_program_desc d = { .vertex = vert_source, .fragment = frag_source };
    G3DShaderProgram *program = program_from_rhi(&d, "shader program");
    if (program) g3d_log(G3D_LOG_DEBUG, "Shader program linked successfully (id=%d)\n", program->id);
    return program;
}

#ifndef VITA
/* Create a program with tessellation stages: vertex + TCS + TES + fragment. Needs a
   GL 4.0 context (GLEW provides the entry points). Returns NULL on failure. */
G3DShaderProgram *g3d_shader_create_tess(const char *vert_source, const char *tcs_source,
                                         const char *tes_source, const char *frag_source) {
    rhi_program_desc d = { .vertex = vert_source, .tess_control = tcs_source, .tess_eval = tes_source, .fragment = frag_source };
    G3DShaderProgram *program = program_from_rhi(&d, "tess shader program");
    if (program) g3d_log(G3D_LOG_DEBUG, "Tess shader program linked (id=%d)\n", program->id);
    return program;
}

/* Compute program. */
G3DShaderProgram *g3d_shader_create_compute(const char *comp_source) {
    if (!g3d_glcaps()->compute) {
        g3d_log(G3D_LOG_WARN, "compute shaders unavailable on this GL context\n");
        return NULL;
    }
    rhi_program_desc d = { .compute = comp_source };
    G3DShaderProgram *program = program_from_rhi(&d, "compute shader program");
    if (program) g3d_log(G3D_LOG_DEBUG, "Compute shader program linked (id=%d)\n", program->id);
    return program;
}

void g3d_shader_dispatch(G3DShaderProgram *program, int gx, int gy, int gz) {
    if (!program || !program->linked) return;
    if (gx < 1) gx = 1; if (gy < 1) gy = 1; if (gz < 1) gz = 1;
    rhi_dispatch(program->rhi, gx, gy, gz);
}

void g3d_shader_image_barrier(void) { rhi_image_barrier(); }
#else
G3DShaderProgram *g3d_shader_create_compute(const char *comp_source) { (void)comp_source; return NULL; }
void g3d_shader_dispatch(G3DShaderProgram *p, int gx, int gy, int gz) { (void)p; (void)gx; (void)gy; (void)gz; }
void g3d_shader_image_barrier(void) {}
#endif

void g3d_shader_free(G3DShaderProgram *program) {
    if (!program)
        return;
#if defined(__PROSPERO__)
    if (g3d_shader_is_cached(program))
        return;
#endif
    rhi_program_destroy(program->rhi);
    free(program);
}

void g3d_shader_use(G3DShaderProgram *program) {
    if (!program || !program->linked)
        return;
    rhi_program_use(program->rhi);
}

/* ============================================================================
   UNIFORM MANAGEMENT  (the location cache lives in the RHI backend)
   ============================================================================
 */

int g3d_shader_get_uniform(G3DShaderProgram *program, const char *name) {
    if (!program || !program->linked)
        return -1;
    return rhi_program_uniform_location(program->rhi, name);
}

void g3d_shader_set_mat4(G3DShaderProgram *program, const char *name, Mat4 mat) {
    if (program) rhi_uniform_mat4(program->rhi, name, mat.m, 1);
}

/* Upload an array of Mat4 (contiguous, column-major) to a uniform array, e.g.
   skeleton bone matrices for GPU skinning. */
void g3d_shader_set_mat4_array(G3DShaderProgram *program, const char *name,
                               const Mat4 *mats, int count) {
    if (!program || !mats || count <= 0)
        return;
    rhi_uniform_mat4(program->rhi, name, (const float *)mats, count);
}

void g3d_shader_set_mat3(G3DShaderProgram *program, const char *name, Mat4 mat) {
    if (!program)
        return;
    /* Extract 3x3 (for normal matrix) */
    float mat3[9] = {mat.m[0], mat.m[1], mat.m[2],   mat.m[4], mat.m[5],
                     mat.m[6], mat.m[8], mat.m[9],   mat.m[10]};
    rhi_uniform_mat3(program->rhi, name, mat3);
}

void g3d_shader_set_vec2(G3DShaderProgram *program, const char *name, float x, float y) {
    if (program) rhi_uniform_vec2(program->rhi, name, x, y);
}
void g3d_shader_set_vec3(G3DShaderProgram *program, const char *name, Vec3 vec) {
    if (program) rhi_uniform_vec3(program->rhi, name, vec.x, vec.y, vec.z);
}
void g3d_shader_set_vec4(G3DShaderProgram *program, const char *name, Vec4 vec) {
    if (program) rhi_uniform_vec4(program->rhi, name, vec.x, vec.y, vec.z, vec.w);
}
void g3d_shader_set_float(G3DShaderProgram *program, const char *name, float value) {
    if (program) rhi_uniform_float(program->rhi, name, value);
}
void g3d_shader_set_int(G3DShaderProgram *program, const char *name, int value) {
    if (program) rhi_uniform_int(program->rhi, name, value);
}
void g3d_shader_set_sampler2d(G3DShaderProgram *program, const char *name, int texture_unit) {
    if (program) rhi_uniform_int(program->rhi, name, texture_unit);
}

/* ============================================================================
   BUILT-IN SHADER SOURCES (Embedded)
   ============================================================================
 */

/* Phong Lighting Vertex Shader (OpenGL 3.3+) */
const char *g3d_shader_phong_vert_gl33 = R"glsl(
#version 330 core

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 texcoord;

uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProjection;
uniform mat3 uNormalMatrix;

out VS_OUT {
    vec3 position;
    vec3 normal;
    vec2 texcoord;
    vec2 lmcoord;
} vs_out;
// G3D_LM_IN

void main() {
    gl_Position = uProjection * uView * uModel * vec4(position, 1.0);

    vs_out.position = vec3(uModel * vec4(position, 1.0));
    vs_out.normal = normalize(uNormalMatrix * normal);
    vs_out.texcoord = texcoord;
    vs_out.lmcoord = vec2(0.0); // G3D_LM_OUT
}
)glsl";

/* Phong Lighting Fragment Shader (OpenGL 3.3+) */
const char *g3d_shader_phong_frag_gl33 = R"glsl(
#version 330 core

in VS_OUT {
    vec3 position;
    vec3 normal;
    vec2 texcoord;
    vec2 lmcoord;
} fs_in;

uniform sampler2D uAlbedoTexture;
uniform sampler2D uNormalMap; uniform int uHasNormalMap;
uniform sampler2D uMetalMap;  uniform int uHasMetalMap;
uniform sampler2D uRoughMap;  uniform int uHasRoughMap;
uniform sampler2D uHeightMap; uniform int uHasHeightMap; uniform float uParallax;   // parallax occlusion mapping (POM): white = high; uParallax = depth in UV
uniform sampler2D uShadowMap;

uniform vec3 uAlbedoColor;
uniform float uMetallic;
uniform float uRoughness;

uniform vec3 uCameraPosition;
uniform vec3 uAmbientLight;
uniform float uAmbientIntensity;
uniform int uFlipWinding;   // 1 when the GRAPH render flips Y (inverts winding)
// Baked light (a Quake or Half-Life map's lightmaps): it takes the place of the ambient and the sun
uniform sampler2D uLightmap; uniform int uHasLightmap; uniform float uLightmapScale;
// 1 = the texture ripples (the lava, the water and the teleports of a Quake or Half-Life map)
uniform int uTurb;

// Image based lighting captured from the sky (see libmod_3d_ibl.c). uHasIBL = 0
// falls back to flat ambient + the analytic skyEnv gradient.
uniform int uHasIBL;
uniform float uIBLIntensity;
uniform float uPrefilterMips;
uniform samplerCube uIrradiance;
uniform samplerCube uPrefilter;
uniform sampler2D uBRDFLUT;
uniform float uOpacity;     // entity opacity 0..1 (1 = opaque); < 1 -> transparent pass
uniform vec3  uEntityColor; // per-entity RGB tint (1,1,1 = none), multiplies albedo
uniform vec4  uWet;         // x: surface wetness, y: puddle level, z: rain falling on them, w: time (all 0 = dry)
uniform int   uWetGround;   // 1 = this mesh is big enough to be ground (puddles form on it, not on small props)
uniform float uSnow;        // snow cover 0..1 (G3D_WEATHER_SNOW)
uniform sampler2D uRoof;    // roof map (libmod_3d_weather.c): height of the first thing above, per cell
uniform float uRoofOn, uRoofCs, uRoofN, uRoofHalf; uniform vec2 uRoofCtr;
float roofCell(vec2 c, float y) {
    return smoothstep(0.8, 2.0, texelFetch(uRoof, ivec2(mod(c, uRoofN)), 0).r - y);
}
float roofCover(vec3 p) {   // 0..1: under a roof (tunnel, bridge, cave) it does not rain: neither wet nor puddles
    if (uRoofOn < 0.5) return 0.0;
    float d = max(abs(p.x - uRoofCtr.x), abs(p.z - uRoofCtr.y));
    if (d > uRoofHalf) return 0.0;
    vec2 g = p.xz / uRoofCs - 0.5, i = floor(g), f = g - i;
    float c = mix(mix(roofCell(i, p.y), roofCell(i + vec2(1.0, 0.0), p.y), f.x),
                  mix(roofCell(i + vec2(0.0, 1.0), p.y), roofCell(i + vec2(1.0, 1.0), p.y), f.x), f.y);
    return c * (1.0 - smoothstep(uRoofHalf * 0.85, uRoofHalf, d));
}
// Sky occlusion: how much of the sky is hidden from a surface by what is above it. It looks 2 m in front of it (along its
// normal): open air ground looks up (nothing above), a tunnel ceiling looks down (inside the tunnel) and the
// wall towards the tunnel's hollow; a building's facade, towards the street.
uniform float uSkyOcc;
float skyOcclusion(vec3 p, vec3 gn) {
    if (uSkyOcc <= 0.001) return 1.0;
    return 1.0 - uSkyOcc * roofCover(p + gn * 2.0);
}
float wetHash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float wetCell(vec2 c) {   // integer hash: g3d_weather_puddle_at() repeats it on the CPU
    uint h = uint(int(c.x)) * 374761393u + uint(int(c.y)) * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return float((h ^ (h >> 16u)) >> 8u) / 16777216.0;
}
float wetNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
    return mix(mix(wetCell(i), wetCell(i + vec2(1.0, 0.0)), f.x),
               mix(wetCell(i + vec2(0.0, 1.0)), wetCell(i + vec2(1.0, 1.0)), f.x), f.y);
}
// slope of the water surface made by the rings of falling drops (one drop per cell, two layers)
vec2 wetRipple(vec2 p, float t) {
    vec2 acc = vec2(0.0);
    for (int k = 0; k < 2; k++) {
        vec2 q = p * 1.7 + float(k) * 7.31;
        vec2 c = floor(q), f = fract(q) - 0.5;
        float h = wetHash(c + float(k)), ph = fract(t * 1.2 + h);
        vec2 d = f - (vec2(wetHash(c + 3.1), wetHash(c + 9.7)) * 0.4 - 0.2);
        float r = length(d), band = r - ph * 0.42;
        float w = sin(band * 55.0) * smoothstep(0.09, 0.0, abs(band)) * (1.0 - ph);
        acc += d / max(r, 0.001) * w;
    }
    return acc;
}

// Directional Light
uniform vec3 uLightDirection;
uniform vec3 uLightColor;
uniform float uLightIntensity;
uniform mat4 uLightSpaceMatrix;
uniform mat4 uLightSpaceMatrix2;
uniform int uCastShadow;

// Fog
uniform int uFogEnabled;
uniform vec3 uFogColor;
uniform float uFogStart;
uniform float uFogEnd;

// Extra point / spot lights (no shadows; directional above carries the shadow)
#define MAX_PL 16
uniform int   uNumPL;
uniform int   uPLType[MAX_PL];    // 1 = point, 2 = spot
uniform vec3  uPLPos[MAX_PL];
uniform vec3  uPLDir[MAX_PL];     // spot forward direction
uniform vec3  uPLCol[MAX_PL];
uniform float uPLInt[MAX_PL];
uniform float uPLRange[MAX_PL];
uniform float uPLCosIn[MAX_PL];   // cos(inner cone half-angle)
uniform float uPLCosOut[MAX_PL];  // cos(outer cone half-angle)
uniform int uClustered;           // 1 = lights come from the cluster grid (libmod_3d_cluster.c), not from uPL
)glsl" G3D_CLUSTER_GLSL R"glsl(
// Dynamic shadow maps for up to 4 spot/point lights (torches). Each shadows the point
// light in uPL slot uCasterSlot[k] (with clusters: its index in the grid).
)glsl" "#define MAX_SC " G3D_STR(G3D_MAX_SC) "\n"
#ifdef G3D_SPOT_ARRAY
"#define SPOT_ARRAY 1\n"
#endif
R"glsl(
#ifdef SPOT_ARRAY
uniform sampler2DArray uSpotShadowMap;
#define SPOTMAP(k) k
#define SPOTMAP_T int
#define SPOT_SIZE(m) textureSize(uSpotShadowMap, 0).xy
#define SPOT_TEX(m, uv) texture(uSpotShadowMap, vec3(uv, float(m))).r
#else
uniform sampler2D uSpotShadowMap[MAX_SC];
#define SPOTMAP(k) uSpotShadowMap[k]
#define SPOTMAP_T sampler2D
#define SPOT_SIZE(m) textureSize(m, 0)
#define SPOT_TEX(m, uv) texture(m, uv).r
#endif
uniform mat4 uSpotLightSpaceMatrix[MAX_SC];
uniform int uCasterSlot[MAX_SC];
uniform int uNumShadowCasters;
uniform int uSpotShadowEnabled;

// Clip plane (reflection pass discards geometry behind the mirror plane):
// uClipPlane = (nx,ny,nz,d); discard where dot(pos,n)+d < 0.
uniform int uClipEnable;
uniform vec4 uClipPlane;

// Voxel terrain: paint grass on flats and rock/wall texture on slopes / cave walls
// (so the painted top texture doesn't stretch down vertical surfaces).
uniform int uTriplanar;
uniform float uWorldUV;   // > 0: the material's maps projected in world space on the 3 axis planes (triplanar), repeated uWorldUV times per meter (G3D_MATERIAL_SET_WORLD_UV): nothing stretches on slopes
uniform float uNoTile;    // > 0: anti-repetition, each zone reads the texture at another offset (G3D_MATERIAL_SET_NOTILE)
uniform sampler2D uWallTexture;
uniform int uHasWallTex;

// Procedural terrain biomes: colour by world height + slope (sand -> grass ->
// rock -> snow, dark basalt + glowing lava on volcano peaks). No textures, no
// per-vertex data: the streamed terrain sets uBiome=1 and this paints itself.
uniform int   uScreen;     // 1 = a video screen: shows its picture as it is (emissive)
uniform vec3  uEmissive;   // own light of the material (glTF emissive, linear): lamps, signs, neon; tinted by the colour texture
uniform float uLava;       // live lava 0..1 (G3D_MATERIAL_SET_LAVA): procedural molten rock in world space
uniform float uScreenGain; // undoes the exposure of the resolve pass
uniform int   uScreenAces; // the resolve pass tonemaps with ACES: pre-invert it
uniform int   uBiome;
uniform float uBiomeAmp;   // world height scale (band thresholds are fractions of it)
uniform float uBiomeSea;   // sea level (world Y) subtracted from the height
// optional real textures per band (each band independently textured or flat)
uniform int       uHasBiomeTex;
uniform float     uBiomeTexScale;
uniform vec4      uBiomeTexMask;    // per band: 1 = use texture, 0 = flat colour
uniform sampler2D uBiomeSand;
uniform sampler2D uBiomeGrass;
uniform sampler2D uBiomeRock;
uniform sampler2D uBiomeSnow;
uniform int       uSplat;      // 1 = map blend (G3D_MODEL_SET_MATERIAL_SPLAT): layers = uBiome*, weights = uSplatMap (R sand, G grass, B rock, A = 1 - snow)
uniform sampler2D uSplatMap;
uniform vec4      uTerrainDetail; // near ground (G3D_SET_TERRAIN_DETAIL): x relief in m per unit of brightness (0 = off), y distance in m, z height blend between the layers (0 = off)
uniform vec4      uTerrainRules;  // over the splat (G3D_MODEL_SET_TERRAIN_RULES): x cos of the slope from which it is rock (0 = off), y snow height, z its border in m (0 = off), w large scale variation 0..1
uniform float     uTranslucency;  // 0..1 the sun through it seen against the light (leaves; automatic on cut out albedo)

layout(location = 0) out vec4 FragColor;
// second target (MRT, Vulkan HDR pass only; elsewhere discarded): what the screen space / ray traced reflection pass
// needs per pixel: octahedral normal (xy), roughness (z) and the specular weight already multiplied by occlusion and fog (w)
layout(location = 1) out vec4 FragSpec;
vec2 g3dOct(vec3 n) { n /= (abs(n.x) + abs(n.y) + abs(n.z)); vec2 o = n.xz; if (n.y < 0.0) o = (1.0 - abs(o.yx)) * vec2(o.x >= 0.0 ? 1.0 : -1.0, o.y >= 0.0 ? 1.0 : -1.0); return o; }

// cheap value noise for breaking up the flat colour bands
float biomeHash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}
float biomeNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = biomeHash(i), b = biomeHash(i + vec2(1,0));
    float c = biomeHash(i + vec2(0,1)), d = biomeHash(i + vec2(1,1));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// Anti-repetition (I. Quilez, "texture repetition", technique 3, with a procedural noise instead of a noise texture):
// a smooth noise picks one of 8 offsets of the texture per zone; two neighbouring offsets are read and blended where
// they meet (favouring the one that differs least). Offsets only, no rotation: valid for normal maps too.
vec4 ntTex(sampler2D s, vec2 uv) {
    if (uNoTile <= 0.0) return texture(s, uv);
    vec2 gx = dFdx(uv), gy = dFdy(uv);
    float l = biomeNoise(uv * 1.3) * 8.0, f = fract(l), ia = floor(l);
    vec2 oa = sin(vec2(3.0, 7.0) * ia), ob = sin(vec2(3.0, 7.0) * (ia + 1.0));
    vec4 a = textureGrad(s, uv + uNoTile * oa, gx, gy), b = textureGrad(s, uv + uNoTile * ob, gx, gy);
    vec4 d = a - b;
    return mix(a, b, smoothstep(0.2, 0.8, f - 0.1 * (d.x + d.y + d.z + d.w)));
}
// Triplanar (uWorldUV > 0): the three planes weighted by the normal (sharp blend), each plane's u mirrored by the
// side it faces so the texture is not reversed (B. Golus, "Normal Mapping for a Triplanar Shader")
vec3 tpWeights(vec3 n) { vec3 w = abs(n); w *= w; w *= w; return w / (w.x + w.y + w.z); }
vec3 tpSign(vec3 n) { return vec3(n.x < 0.0 ? -1.0 : 1.0, n.y < 0.0 ? -1.0 : 1.0, n.z < 0.0 ? -1.0 : 1.0); }
vec4 matTex(sampler2D s, vec2 uv) {
    if (uWorldUV <= 0.0) return ntTex(s, uv);
    vec3 n = normalize(fs_in.normal), w = tpWeights(n), sg = tpSign(n), p = fs_in.position * uWorldUV;
    return ntTex(s, vec2(p.z * sg.x, p.y)) * w.x + ntTex(s, vec2(p.x * sg.y, p.z)) * w.y + ntTex(s, vec2(-p.x * sg.z, p.y)) * w.z;
}
// A layer of the blended ground (splat): from above, two rotated scales mixed (k) so its repetition is not seen; on
// slopes also the two side planes (triplanar, weights an), with derivatives taken outside any branch. Before, only the
// rock layer was triplanar: snow, earth and grass stretched into vertical stripes down a mountain side.
vec3 splatLayer(sampler2D L, vec2 t1, vec2 t2, float k, vec3 an, vec2 tX, vec2 tZ, vec2 dXx, vec2 dXy, vec2 dZx, vec2 dZy) {
    vec3 top = mix(texture(L, t1).rgb, texture(L, t2).rgb, k);
    if (an.y > 0.97) return top;
    return top * an.y + textureGrad(L, tX, dXx, dXy).rgb * an.x + textureGrad(L, tZ, dZx, dZy).rgb * an.z;
}
// the normal map in triplanar: each plane's tangent normal reoriented onto the surface ("whiteout" blend)
vec3 tpNormal(sampler2D s, vec3 N) {
    vec3 w = tpWeights(N), sg = tpSign(N), p = fs_in.position * uWorldUV;
    vec3 tX = ntTex(s, vec2(p.z * sg.x, p.y)).xyz * 2.0 - 1.0;
    vec3 tY = ntTex(s, vec2(p.x * sg.y, p.z)).xyz * 2.0 - 1.0;
    vec3 tZ = ntTex(s, vec2(-p.x * sg.z, p.y)).xyz * 2.0 - 1.0;
    tX.x *= sg.x; tY.x *= sg.y; tZ.x *= -sg.z;
    tX = vec3(tX.xy + N.zy, abs(tX.z) * N.x);
    tY = vec3(tY.xy + N.xz, abs(tY.z) * N.y);
    tZ = vec3(tZ.xy + N.xy, abs(tZ.z) * N.z);
    return normalize(tX.zyx * w.x + tY.xzy * w.y + tZ.xyz * w.z);
}

// Sun shadow in two cascades inside an atlas (see g3d_renderer_shadow_pass): the near one takes the left 2/3 of the width; the
// far one, the right 1/3 (bottom half of the height). They blend at the near one's edge and the far one fades out at its limit.
float pcfAtlas(vec2 uv, float depth, float bias) {
    vec2 ts = 1.0 / vec2(textureSize(uShadowMap, 0));
    float s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += depth - bias > texture(uShadowMap, uv + vec2(x, y) * ts).r ? 1.0 : 0.0;
    return s / 9.0;
}

float mapShadow() {
    // offset a bit along the normal (more in the far one, with bigger texels): no self-shadow bands on slopes under grazing sun
    vec3 sn = normalize(fs_in.normal);
    vec4 n4 = uLightSpaceMatrix * vec4(fs_in.position + sn * 0.06, 1.0);
    vec3 nc = n4.xyz / n4.w * 0.5 + 0.5;
    float en = max(abs(nc.x - 0.5), abs(nc.y - 0.5)) * 2.0;        // 0 at the center of the near cascade, 1 at its edge
    float sN = 0.0;
    if (en < 0.97 && nc.z <= 1.0) sN = pcfAtlas(vec2(nc.x * (2.0 / 3.0), nc.y), nc.z, 0.005);
    if (en < 0.80) return sN;

    vec4 f4 = uLightSpaceMatrix2 * vec4(fs_in.position + sn * 0.35, 1.0);
    vec3 fc = f4.xyz / f4.w * 0.5 + 0.5;
    float ef = max(abs(fc.x - 0.5), abs(fc.y - 0.5)) * 2.0;
    float sF = 0.0;
    if (ef < 0.97 && fc.z <= 1.0) sF = pcfAtlas(vec2(2.0 / 3.0 + fc.x / 3.0, fc.y * 0.5), fc.z, 0.0032);           // ~1.9 m with 600 m of depth (SHADOW_FAR_DIST)
    sF *= 1.0 - smoothstep(0.78, 0.96, ef);                         // far away: the shadow fades out instead of popping in
    return mix(sN, sF, smoothstep(0.80, 0.96, en));
}

float calculateShadow() {
    if (uCastShadow == 0) return 0.0;
    float m = mapShadow();
    return m;
}

float calculateFog() {
    if (uFogEnabled == 0) return 1.0;

    float distance = length(fs_in.position - uCameraPosition);
    float fogFactor = (uFogEnd - distance) / (uFogEnd - uFogStart);
    fogFactor = clamp(fogFactor, 0.0, 1.0);

    return fogFactor;
}

float calcCasterShadow(SPOTMAP_T map, mat4 lsm) {
    vec4 ls = lsm * vec4(fs_in.position, 1.0);
    vec3 proj = ls.xyz / ls.w;
    proj = proj * 0.5 + 0.5;
    if (proj.z > 1.0) return 0.0;
    if (proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) return 0.0;
    float current = proj.z;
    float shadow = 0.0;
    vec2 texelSize = 1.0 / vec2(SPOT_SIZE(map));
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float pcf = SPOT_TEX(map, proj.xy + vec2(x, y) * texelSize);
            shadow += current - 0.0015 > pcf ? 1.0 : 0.0;
        }
    }
    return shadow / 9.0;
}

// ---- PBR (Cook-Torrance, metallic/roughness) + procedural-sky IBL ----
const float PBR_PI = 3.14159265;
float distGGX(float NdotH, float rough) {
    float a = rough * rough; float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (PBR_PI * d * d);
}
float geomSchlick(float NdotX, float rough) {
    float r = rough + 1.0; float k = (r * r) / 8.0;
    return NdotX / (NdotX * (1.0 - k) + k);
}
vec3 fresnelSchlick(float cosT, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosT, 0.0, 1.0), 5.0);
}
vec3 fresnelRough(float cosT, vec3 F0, float rough) {
    return F0 + (max(vec3(1.0 - rough), F0) - F0) * pow(clamp(1.0 - cosT, 0.0, 1.0), 5.0);
}
vec3 skyEnv(vec3 dir) {   // cheap environment for reflections/ambient
    float t = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
    return mix(vec3(0.55, 0.60, 0.68), vec3(0.30, 0.50, 0.85), t);
}
// Direct-light BRDF. Diffuse is NOT divided by PI (PI folded into the light) so the
// base brightness stays close to the old Phong look.
vec3 pbrDirect(vec3 N, vec3 V, vec3 L, vec3 albedo, float rough, float metal, vec3 F0, vec3 radiance) {
    float NdotL = max(dot(N, L), 0.0);
    if (NdotL <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float NdotV = max(dot(N, V), 0.0);
    float NdotH = max(dot(N, H), 0.0);
    float HdotV = max(dot(H, V), 0.0);
    float D = distGGX(NdotH, rough);
    float G = geomSchlick(NdotV, rough) * geomSchlick(NdotL, rough);
    vec3  F = fresnelSchlick(HdotV, F0);
    vec3 spec = (D * G * F) / max(4.0 * NdotV * NdotL, 0.001);
    vec3 kd = (vec3(1.0) - F) * (1.0 - metal);
    return (kd * albedo + spec) * radiance * NdotL;
}
)glsl"
/* shared world-space cloud field -> lets the sun be shadowed by the low clouds */
"uniform float uTime;\n"
"uniform vec3 uSunDir;\n"
G3D_CLOUD_GLSL
R"glsl(
// ---- live lava (G3D_MATERIAL_SET_LAVA): value noise in world space ----
float lvHash(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float lvNoise(vec3 x) {
    vec3 i = floor(x), f = fract(x); f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(lvHash(i), lvHash(i + vec3(1, 0, 0)), f.x), mix(lvHash(i + vec3(0, 1, 0)), lvHash(i + vec3(1, 1, 0)), f.x), f.y),
               mix(mix(lvHash(i + vec3(0, 0, 1)), lvHash(i + vec3(1, 0, 1)), f.x), mix(lvHash(i + vec3(0, 1, 1)), lvHash(i + vec3(1, 1, 1)), f.x), f.y), f.z);
}
float lvFbm(vec3 p) { float s = 0.0, a = 0.5; for (int i = 0; i < 4; i++) { s += a * lvNoise(p); p = p * 2.03 + vec3(1.7, 9.2, 3.1); a *= 0.5; } return s; }
void main() {
    if (uClipEnable == 1 &&
        dot(fs_in.position, uClipPlane.xyz) + uClipPlane.w < 0.0) discard;

    // ---- parallax occlusion mapping (POM): find where the view ray hits the height map and read everything there ----
    vec2 uvp = fs_in.texcoord;
    if (uTurb == 1) uvp += 0.125 * sin(uvp.yx * 8.0 + uTime);   // as Quake: 8 texels of a 64 one, a turn a 2*pi seconds
    float pomShadow = 1.0;
    vec3 pomN = vec3(0.0);   // tangent-space normal derived from the height map (if there is no normal map)
    // A face that samples a single point of its texture (palette atlases) has no tangent frame: building one from
    // zero derivatives gives NaN, or rounding noise. No relief there.
    vec2 uvStep = fwidth(fs_in.texcoord);
    bool uvVaries = dot(uvStep, uvStep) > 1e-12;
    if (uHasHeightMap == 1 && uParallax > 0.0 && uvVaries && uWorldUV <= 0.0) {   // (relief follows the mesh's UVs: not in triplanar)
        vec3 gN = normalize(fs_in.normal);
        bool ff = (uFlipWinding == 1) ? (!gl_FrontFacing) : gl_FrontFacing;
        if (!ff) gN = -gN;
        vec3 dp1 = dFdx(fs_in.position), dp2 = dFdy(fs_in.position);
        vec2 du1 = dFdx(fs_in.texcoord), du2 = dFdy(fs_in.texcoord);
        vec3 dp2p = cross(dp2, gN), dp1p = cross(gN, dp1);
        vec3 T = normalize(dp2p * du1.x + dp1p * du2.x);
        vec3 B = normalize(dp2p * du1.y + dp1p * du2.y);
        vec3 Vw = normalize(uCameraPosition - fs_in.position);
        vec3 Vt = vec3(dot(Vw, T), dot(Vw, B), dot(Vw, gN));
        // far away (high mip) the relief is not noticeable: it fades between mip 1 and 3.5 and stops being computed
        vec2 hsz = vec2(textureSize(uHeightMap, 0));
        float lod = log2(max(max(length(du1 * hsz), length(du2 * hsz)), 1e-6));
        float pomK = 1.0 - smoothstep(1.0, 3.5, lod);
        float pdepth = uParallax * pomK;
        if (Vt.z > 0.0 && pomK > 0.0) {
            float layers = mix(32.0, 8.0, clamp(Vt.z, 0.0, 1.0)) * mix(0.5, 1.0, pomK);
            float dl = 1.0 / layers;
            vec2 dUV = Vt.xy / max(Vt.z, 0.08) * pdepth * dl;
            float cur = 0.0;
            vec2 cuv = fs_in.texcoord;
            float d = 1.0 - textureGrad(uHeightMap, cuv, du1, du2).r;
            for (int i = 0; i < 32; i++) {
                if (cur >= d || float(i) >= layers) break;
                cuv -= dUV; cur += dl;
                d = 1.0 - textureGrad(uHeightMap, cuv, du1, du2).r;
            }
            vec2 puv = cuv + dUV;   // refinement between the last layer above and the first one below
            float after = d - cur, before = (1.0 - textureGrad(uHeightMap, puv, du1, du2).r) - (cur - dl);
            float w = after / min(after - before, -1e-5);
            uvp = mix(cuv, puv, clamp(w, 0.0, 1.0));
            // sun self-shadowing inside the relief
            vec3 Lw = normalize(-uLightDirection);
            vec3 Lt = vec3(dot(Lw, T), dot(Lw, B), dot(Lw, gN));
            if (Lt.z > 0.0 && uLightIntensity > 0.0) {
                float d0 = 1.0 - textureGrad(uHeightMap, uvp, du1, du2).r, occ = 0.0;
                vec2 sUV = Lt.xy / max(Lt.z, 0.08) * pdepth;
                for (int i = 1; i <= 8; i++) {
                    float t = float(i) / 8.0 * d0;
                    float ds = 1.0 - textureGrad(uHeightMap, uvp + sUV * t, du1, du2).r;
                    occ = max(occ, (d0 - t - ds) * (1.0 - float(i) / 9.0));
                }
                pomShadow = 1.0 - clamp(occ * 6.0, 0.0, 1.0);
            }
            if (uHasNormalMap == 0) {   // without a normal map: the relief's own one
                vec2 ts = 1.0 / vec2(textureSize(uHeightMap, 0));
                float hl = textureGrad(uHeightMap, uvp - vec2(ts.x, 0.0), du1, du2).r, hr = textureGrad(uHeightMap, uvp + vec2(ts.x, 0.0), du1, du2).r;
                float hd = textureGrad(uHeightMap, uvp - vec2(0.0, ts.y), du1, du2).r, hu = textureGrad(uHeightMap, uvp + vec2(0.0, ts.y), du1, du2).r;
                float k = pdepth / max(ts.x, ts.y) * 0.5;
                pomN = normalize(vec3((hl - hr) * k, (hd - hu) * k, 1.0));
            }
        }
    }

    // Alpha cutout (foliage / cards): drop near-transparent texels. Opaque
    // textures (alpha=1, and the 1x1 white default) are unaffected.
    vec4 texel = matTex(uAlbedoTexture, uvp);
    if (texel.a < 0.5 && uScreen == 0) discard;   // a screen is always solid (black until its video gives a picture)

    // Albedo = texture * tint color (a white default texture is bound when the
    // material has no albedo map, so this yields the tint color alone)
    vec3 albedo = texel.rgb * uAlbedoColor;
    float tdH = 0.0;

    // Live lava: plates of dark crust drifting over molten rock, glowing cracks that pulse, all rising slowly.
    // World space, so a box that grows or moves stays one continuous body of lava.
    vec3 lavaGlow = vec3(0.0);
    if (uLava > 0.0) {
        float lt = uTime;
        vec3 lq = fs_in.position * 0.9 + vec3(0.0, -lt * 0.12, 0.0);
        vec3 lw = vec3(lvNoise(lq * 0.7 + vec3(0.0, lt * 0.05, 0.0)), lvNoise(lq * 0.7 + vec3(5.2, 1.3, lt * 0.04)),
                       lvNoise(lq * 0.7 + vec3(2.1, 7.7, -lt * 0.05)));
        float ln = lvFbm(lq + lw * 1.6);
        float crack = 1.0 - smoothstep(0.0, 0.07, abs(ln - 0.5));
        float melt = smoothstep(0.50, 0.72, lvFbm(lq * 1.7 - lw + vec3(0.0, lt * 0.2, 0.0)));
        float heat = clamp(max(crack * 0.9, melt * 0.75), 0.0, 1.0) * (0.8 + 0.2 * sin(lt * 1.7 + ln * 12.0));
        // bubbles on faces looking up: domes that swell with hot gas, glow through their skin and pop in a ring
        if (normalize(fs_in.normal).y > 0.6) {
            vec2 bp = fs_in.position.xz * 2.2;
            vec2 bc = floor(bp);
            float bub = 0.0, ring = 0.0;
            for (int bj = -1; bj <= 1; bj++) for (int bi = -1; bi <= 1; bi++) {
                vec2 c = bc + vec2(float(bi), float(bj));
                float h = lvHash(vec3(c, 7.3));
                if (h < 0.35) continue;                                   // not every cell has a bubble
                vec2 o = vec2(lvHash(vec3(c, 1.1)), lvHash(vec3(c, 4.7)));
                float ph = fract(lt / (1.6 + h * 2.4) + h * 13.0);        // its life 0..1
                float rmax = 0.22 + 0.22 * lvHash(vec3(c, 9.9));
                // irregular edge: the distance wobbles with noise, so it is not a perfect circle
                float d = length(bp - c - o) * (0.8 + 0.4 * lvNoise(vec3(bp * 3.1, lt * 0.7 + h * 9.0)));
                if (ph < 0.82) {
                    float g = smoothstep(0.0, 0.82, ph), r = rmax * g;
                    float dome = 1.0 - smoothstep(r * 0.55, r, d);
                    float skin = smoothstep(r * 0.55, r * 0.9, d) * dome;   // darker rim of the skin
                    bub = max(bub, dome * (0.15 + 0.5 * g * g) - skin * 0.3);
                } else {
                    float k = (ph - 0.82) / 0.18, rr = rmax * (1.0 + 0.9 * k);
                    ring = max(ring, (1.0 - smoothstep(0.0, 0.14 + 0.12 * k, abs(d - rr))) * (1.0 - k) * 0.5);
                    bub = max(bub, (1.0 - smoothstep(rr * 0.2, rr * 0.9, d)) * (1.0 - k) * 0.9);   // the open hole, white hot
                }
            }
            heat = clamp(max(heat, bub) + ring, 0.0, 1.0);
        }
        vec3 crust = vec3(0.05, 0.038, 0.034) * (0.6 + 0.8 * texel.rgb);
        vec3 hot = mix(vec3(0.85, 0.10, 0.02), vec3(1.0, 0.50, 0.07), heat);
        hot = mix(hot, vec3(1.0, 0.80, 0.40), heat * heat * heat * heat * 0.6);
        albedo = mix(albedo, crust, uLava);
        lavaGlow = hot * heat * heat * 3.2 * uLava;
    }   // the ground's relief from its brightness (splat, G3D_SET_TERRAIN_DETAIL)

    // Voxel terrain: keep the painted grass on flats, blend to procedural rock on
    // slopes / cave walls (by the geometric up-facing normal) so nothing stretches.
    if (uTriplanar == 1) {
        vec3 gN = normalize(fs_in.normal);
        float slope = 1.0 - clamp(gN.y, 0.0, 1.0);      // 0 flat -> 1 vertical
        vec3 wp = fs_in.position;
        vec3 rock;
        if (uHasWallTex == 1) {
            // triplanar: sample the wall texture on the 3 axis planes, weighted by
            // the normal, so it never stretches on vertical cave walls
            vec3 an = abs(gN); an /= (an.x + an.y + an.z);
            float s = 0.12;
            vec3 tX = texture(uWallTexture, wp.zy * s).rgb;
            vec3 tY = texture(uWallTexture, wp.xz * s).rgb;
            vec3 tZ = texture(uWallTexture, wp.xy * s).rgb;
            rock = tX * an.x + tY * an.y + tZ * an.z;
        } else {
            float n = 0.5 + 0.25 * sin(wp.x * 0.7) * sin(wp.z * 0.6)
                          + 0.25 * sin(wp.y * 0.9 + wp.x * 0.3);
            n = clamp(n, 0.0, 1.0);
            rock = mix(vec3(0.30, 0.27, 0.24), vec3(0.52, 0.48, 0.43), n);
        }
        albedo = mix(albedo, rock, smoothstep(0.35, 0.72, slope));
    }

    // ---- Procedural terrain biomes (height + slope) ----
    float biomeLava = 0.0;
    if (uBiome == 1) {
        vec3 wp = fs_in.position;
        float amp = max(uBiomeAmp, 1.0);
        float r   = (wp.y - uBiomeSea) / amp;          // height in amplitude units
        vec3  gN  = normalize(fs_in.normal);
        float slope = 1.0 - clamp(gN.y, 0.0, 1.0);     // 0 flat -> 1 vertical

        // per-fragment noise so bands aren't perfectly flat
        float nz = biomeNoise(wp.xz * 0.02) * 0.5 + biomeNoise(wp.xz * 0.08) * 0.5;
        r += (nz - 0.5) * 0.12;

        // Per-band base colour: flat procedural, overridden by a texture where one
        // is supplied (each band independent, so you can texture only some).
        vec3 sand  = vec3(0.80, 0.74, 0.53);
        vec3 grass = mix(vec3(0.28, 0.46, 0.20), vec3(0.20, 0.37, 0.15), nz);
        vec3 rock  = mix(vec3(0.46, 0.42, 0.37), vec3(0.36, 0.32, 0.29), nz);
        vec3 snow  = vec3(0.94, 0.95, 0.99);
        if (uHasBiomeTex == 1) {
            vec2 tuv = wp.xz * uBiomeTexScale;
            if (uBiomeTexMask.x > 0.5) sand  = texture(uBiomeSand,  tuv).rgb;
            if (uBiomeTexMask.y > 0.5) grass = texture(uBiomeGrass, tuv).rgb;
            if (uBiomeTexMask.z > 0.5) rock  = texture(uBiomeRock,  tuv).rgb;
            if (uBiomeTexMask.w > 0.5) snow  = texture(uBiomeSnow,  tuv).rgb;
        }

        vec3 col = sand;
        col = mix(col, grass, smoothstep(0.06, 0.16, r));
        col = mix(col, rock,  smoothstep(0.55, 0.95, r));
        col = mix(col, snow,  smoothstep(1.15, 1.45, r));
        // steep faces are always rock (no grass/snow clinging to cliffs)
        col = mix(col, rock, smoothstep(0.50, 0.75, slope));

        // volcanoes: only the ridged peaks climb this high -> dark basalt, then
        // glowing lava right at the summit.
        col = mix(col, vec3(0.12, 0.10, 0.10), smoothstep(1.60, 1.95, r));
        biomeLava = smoothstep(2.30, 2.85, r);
        col = mix(col, vec3(1.00, 0.35, 0.06), biomeLava);

        albedo = col;
    }

    // ---- Ground with map blending (splat): RGBA = sand, grass, rock, snow; the rest, the own albedo ----
    if (uSplat == 1) {
        vec4 w = texture(uSplatMap, fs_in.texcoord);
        w.a = 1.0 - w.a;                       // alpha stores 1 - snow (opaque = no snow)
        // rules over the painted map: rock where it is steep (by the real normal, so a cliff is rock even if the map is
        // coarse) and snow above a height, with a ragged border; snow does not stay on the cliffs
        if (uTerrainRules.x > 0.0 || uTerrainRules.z > 0.0) {
            float jit = biomeNoise(fs_in.position.xz * 0.11) - 0.5;
            float rk = uTerrainRules.x > 0.0 ? smoothstep(uTerrainRules.x + 0.05, uTerrainRules.x - 0.05, abs(normalize(fs_in.normal).y) + jit * 0.08) : 0.0;
            float sn = uTerrainRules.z > 0.0 ? smoothstep(-uTerrainRules.z, uTerrainRules.z, fs_in.position.y - uTerrainRules.y + jit * uTerrainRules.z * 1.5) * (1.0 - rk * 0.8) : 0.0;
            w = mix(w, vec4(0.0, 0.0, 1.0, 0.0), rk);
            w = mix(w, vec4(0.0, 0.0, 0.0, 1.0), sn);
        }
        vec3 wp = fs_in.position;
        // two rotated scales so each layer's tiling is not noticeable
        vec2 t1 = wp.xz * uBiomeTexScale;
        vec2 t2 = mat2(0.8, -0.6, 0.6, 0.8) * wp.xz * (uBiomeTexScale * 0.31) + 0.37;
        float nz = biomeNoise(wp.xz * 0.05), k = 0.3 + 0.4 * nz;
        // every layer triplanar on slopes (nothing stretches on a mountain side); from above, as before
        vec3 an = abs(normalize(fs_in.normal)); an = an * an; an = an * an; an /= (an.x + an.y + an.z);
        vec2 tX = wp.zy * uBiomeTexScale, tZ = wp.xy * uBiomeTexScale;
        vec2 dXx = dFdx(tX), dXy = dFdy(tX), dZx = dFdx(tZ), dZy = dFdy(tZ);
        vec3 c0 = vec3(0.0), c1 = vec3(0.0), c2 = vec3(0.0), c3 = vec3(0.0);
        vec4 on = step(0.5, uBiomeTexMask) * step(0.003, w);
        if (on.x > 0.5) c0 = splatLayer(uBiomeSand,  t1, t2, k, an, tX, tZ, dXx, dXy, dZx, dZy);
        if (on.y > 0.5) c1 = splatLayer(uBiomeGrass, t1, t2, k, an, tX, tZ, dXx, dXy, dZx, dZy);
        if (on.z > 0.5) c2 = splatLayer(uBiomeRock,  t1, t2, k, an, tX, tZ, dXx, dXy, dZx, dZy);
        if (on.w > 0.5) c3 = splatLayer(uBiomeSnow,  t1, t2, k, an, tX, tZ, dXx, dXy, dZx, dZy);
        w *= on;
        if (uTerrainDetail.z > 0.0) {   // height blend: what stands out in its texture (stones, tufts) shows through the other layer
            const vec3 LW = vec3(0.3, 0.59, 0.11);
            vec4 hw = w + vec4(dot(c0, LW), dot(c1, LW), dot(c2, LW), dot(c3, LW)) * uTerrainDetail.z * on;
            float top = max(max(hw.x, hw.y), max(hw.z, hw.w)) - 0.2;
            vec4 nw = max(hw - top, 0.0) * on;
            float sw0 = w.x + w.y + w.z + w.w, sn = nw.x + nw.y + nw.z + nw.w;
            if (sn > 1e-4) w = nw * (sw0 / sn);
        }
        vec3 col = c0 * w.x + c1 * w.y + c2 * w.z + c3 * w.w; float sw = w.x + w.y + w.z + w.w;
        albedo = col + albedo * clamp(1.0 - sw, 0.0, 1.0);
        tdH = dot(albedo, vec3(0.3, 0.59, 0.11)) * uTerrainDetail.x;
        if (uTerrainRules.w > 0.0) {   // large scale tint: greener and drier zones, so a valley is not one repeated texture
            float m = biomeNoise(wp.xz * 0.0035) * 0.65 + biomeNoise(wp.xz * 0.013) * 0.35;
            albedo *= mix(vec3(1.0), mix(vec3(0.80, 0.88, 0.78), vec3(1.14, 1.06, 0.86), m), uTerrainRules.w);
        }
    }

    albedo *= uEntityColor;   // per-entity RGB tint (BennuGD-style colour)

    vec3 normal = normalize(fs_in.normal);
    vec3 viewDir = normalize(uCameraPosition - fs_in.position);
    // Two-sided shading: flip the normal on genuine BACK faces, decided by the
    // triangle winding (gl_FrontFacing), NOT the view angle. The old view-angle
    // test flipped grazing FRONT faces too, so a large flat ground seen from near
    // ground level flipped to face-down right at eye level -> a hard dark seam along
    // the horizon. flip_y (GRAPH render) inverts winding, so correct for it.
    bool frontFace = (uFlipWinding == 1) ? (!gl_FrontFacing) : gl_FrontFacing;
    if (!frontFace) normal = -normal;

    // Tangent-space normal map WITHOUT precomputed tangents: build the TBN from the
    // screen-space derivatives of position and UV (Schuler's cotangent frame).
    if (uHasNormalMap == 1 && uWorldUV > 0.0) {
        normal = tpNormal(uNormalMap, normal);
    } else if (uHasNormalMap == 1 && uvVaries) {
        vec3 nT = ntTex(uNormalMap, uvp).xyz * 2.0 - 1.0;
        vec3 dp1 = dFdx(fs_in.position), dp2 = dFdy(fs_in.position);
        vec2 du1 = dFdx(fs_in.texcoord), du2 = dFdy(fs_in.texcoord);
        vec3 dp2p = cross(dp2, normal), dp1p = cross(normal, dp1);
        vec3 T = dp2p * du1.x + dp1p * du2.x;
        vec3 B = dp2p * du1.y + dp1p * du2.y;
        float invmax = inversesqrt(max(dot(T, T), dot(B, B)));
        normal = normalize(mat3(T * invmax, B * invmax, normal) * nT);
    }
    if (uHasHeightMap == 1 && uParallax > 0.0 && uHasNormalMap == 0) {   // relief without a normal map: the normal comes from the heights
        vec3 dp1 = dFdx(fs_in.position), dp2 = dFdy(fs_in.position);   // derivatives outside of what changes per pixel
        vec2 du1 = dFdx(fs_in.texcoord), du2 = dFdy(fs_in.texcoord);
        vec3 dp2p = cross(dp2, normal), dp1p = cross(normal, dp1);
        vec3 T = normalize(dp2p * du1.x + dp1p * du2.x), B = normalize(dp2p * du1.y + dp1p * du2.y);
        if (pomN.z > 0.0) normal = normalize(mat3(T, B, normal) * pomN);
    }

    // relief of the near ground from its brightness: a bump from the screen derivatives, no extra texture reads
    if (uSplat == 1 && uTerrainDetail.x > 0.0) {
        float near = 1.0 - smoothstep(uTerrainDetail.y * 0.6, uTerrainDetail.y, length(uCameraPosition - fs_in.position));
        vec3 dpx = dFdx(fs_in.position), dpy = dFdy(fs_in.position);
        float hx = dFdx(tdH), hy = dFdy(tdH);
        vec3 r1 = cross(dpy, normal), r2 = cross(normal, dpx); float det = dot(dpx, r1);
        vec3 grad = sign(det) * (hx * r1 + hy * r2) * near;
        if (abs(det) > 1e-12) normal = normalize(abs(det) * normal - grad);
    }

    // ---- wet surfaces and puddles (flat, upward facing; puddles only on ground meshes) ----
    float puddle = 0.0, wetUp = 0.0;
    vec4 wetV = uWet;
    if (wetV.x > 0.001 || wetV.y > 0.001) wetV.xyz *= 1.0 - roofCover(fs_in.position);
    if (wetV.x > 0.001 || wetV.y > 0.001) {
        vec3 gN = normalize(fs_in.normal); if (!frontFace) gN = -gN;
        wetUp = smoothstep(0.55, 0.95, gN.y);
        albedo *= 1.0 - wetV.x * (0.18 + 0.20 * wetUp);               // wet materials look darker
        if (wetV.y > 0.001 && uWetGround == 1) {
            vec2 wp = fs_in.position.xz;
            float n = wetNoise(wp * 0.13) * 0.62 + wetNoise(wp * 0.37 + 17.0) * 0.28 + wetNoise(wp * 1.1 + 5.0) * 0.10;
            float edge = 0.97 - wetV.y * 0.47;                         // the more water, the bigger the puddles (at most about half the ground)
            puddle = smoothstep(edge - 0.035, edge + 0.035, n) * smoothstep(0.965, 0.997, gN.y)
                   * smoothstep(0.0, 0.10, wetV.y);                              // the first ones fade in
            if (puddle > 0.0) {
                vec2 rip = wetV.z > 0.001 ? wetRipple(wp, wetV.w) * wetV.z * 0.35 : vec2(0.0);
                normal = normalize(mix(normal, vec3(rip.x, 1.0, rip.y), puddle));
                albedo *= 1.0 - 0.45 * puddle;
            }
        }
    }

    // ---- snow cover: on what faces up, in drifts (noise), thicker the flatter; not under a roof ----
    float snowK = 0.0;
    if (uSnow > 0.001) {
        vec3 gS = normalize(fs_in.normal); if (!frontFace) gS = -gS;
        vec2 sq = fs_in.position.xz;
        float sn = wetNoise(sq * 0.07) * 0.55 + wetNoise(sq * 0.31 + 7.0) * 0.30 + wetNoise(sq * 1.9 + 3.0) * 0.15;
        float up = smoothstep(0.50, 0.92, gS.y);
        float c = uSnow * 1.35 + (sn - 0.5) * 0.9 - (1.0 - up) * 0.6;
        snowK = up * smoothstep(0.15, 0.55, c) * (1.0 - roofCover(fs_in.position));
        albedo = mix(albedo, vec3(0.86, 0.89, 0.95), snowK);
        normal = normalize(mix(normal, gS, snowK * 0.6));
    }

    // ---- PBR lighting ----
    vec3 N = normal;
    vec3 V = viewDir;
    float rough = clamp(uRoughness, 0.045, 1.0);
    float metal = clamp(uMetallic, 0.0, 1.0);
    if (uHasRoughMap == 1) rough = clamp(matTex(uRoughMap, uvp).r, 0.045, 1.0);
    if (uHasMetalMap == 1) metal = clamp(matTex(uMetalMap, uvp).r, 0.0, 1.0);
    rough = mix(rough, rough * 0.50, wetV.x * smoothstep(0.88, 0.99, wetUp));
    rough = mix(rough, 0.18, puddle);                              // not mirror smooth: headlights would glare
    rough = mix(rough, 0.62, snowK); metal = mix(metal, 0.0, snowK);
    vec3 F0 = mix(vec3(0.04), albedo, metal);   // dielectrics ~4%, metals tint by albedo

    // Direct: directional (sun). The shadow (with rays, the dearest thing here) only where the sun lights:
    // facing away from it or with a lightmap, pbrDirect gives 0 whatever it is.
    vec3 Lo = vec3(0.0), g3dSun = vec3(0.0);   // g3dSun: the sun's part (its share goes in the output alpha)
    if (uHasLightmap == 0 && uLightIntensity > 0.0 && dot(N, normalize(-uLightDirection)) > 0.0) {
        float shadow = calculateShadow();
        float shadowFactor = 1.0 - (shadow * 0.7);
        vec3 L = normalize(-uLightDirection);
        vec3 radiance = uLightColor * uLightIntensity * shadowFactor * pomShadow * cloudShadow(fs_in.position);
        g3dSun = pbrDirect(N, V, L, albedo, rough, metal, F0, radiance);
        Lo += g3dSun;
    }
    // Leaves: the sun also comes THROUGH a thin sheet -- the glow of foliage against the light, warmer and more
    // saturated than its lit face, darkened where other leaves shade it
    if (uTranslucency > 0.0 && uHasLightmap == 0 && uLightIntensity > 0.0) {
        vec3 Lt = normalize(-uLightDirection);
        float back = clamp(-dot(N, Lt), 0.0, 1.0);
        float fwd = pow(clamp(dot(-V, Lt), 0.0, 1.0), 6.0);
        float tr = 0.4 * back + 1.1 * fwd * (0.4 + 0.6 * back);
        if (tr > 0.002) {
            float shT = 1.0 - calculateShadow() * 0.85;
            vec3 tcol = albedo * (albedo * 1.6 + 0.08);
            Lo += tcol * uLightColor * uLightIntensity * shT * cloudShadow(fs_in.position) * tr * uTranslucency;
        }
    }
    // Dynamic shadows: up to 4 caster lights (torches) each with their own shadow map.
    //float casterMul[MAX_SC];
    //for (int k = 0; k < MAX_SC; k++) {
    //    casterMul[k] = 1.0;
    //    if (uSpotShadowEnabled == 1 && k < uNumShadowCasters)
    //        casterMul[k] = 1.0 - calcCasterShadow(uSpotShadowMap[k], uSpotLightSpaceMatrix[k]);
    //}

    // Dynamic shadows: up to 4 caster lights (torches) each with their own shadow map.
    float casterMul[MAX_SC];
    for (int k = 0; k < MAX_SC; k++) {
        casterMul[k] = 1.0;
    }

#ifndef SPOT_ARRAY
    if (uSpotShadowEnabled == 1) {
        if (0 < uNumShadowCasters) casterMul[0] = 1.0 - calcCasterShadow(SPOTMAP(0), uSpotLightSpaceMatrix[0]);
        if (1 < uNumShadowCasters) casterMul[1] = 1.0 - calcCasterShadow(SPOTMAP(1), uSpotLightSpaceMatrix[1]);
#if MAX_SC > 2
        if (2 < uNumShadowCasters) casterMul[2] = 1.0 - calcCasterShadow(SPOTMAP(2), uSpotLightSpaceMatrix[2]);
        if (3 < uNumShadowCasters) casterMul[3] = 1.0 - calcCasterShadow(SPOTMAP(3), uSpotLightSpaceMatrix[3]);
#endif
    }
#endif

    // Direct: point / spot lights
    if (uClustered == 1) {   // only those of this pixel's cell
        vec4 hc = clFetch(clCell(fs_in.position));
        int o0 = int(hc.x), nc = int(hc.y);
        for (int j = 0; j < nc; j++) {
            int li = clIndex(o0 + j);
            vec4 la = clLight(li, 0), lb = clLight(li, 1);
            vec3 toL = la.xyz - fs_in.position;
            float d2 = dot(toL, toL);
            if (d2 >= la.w * la.w) continue;
            float dist = sqrt(d2);
            vec3 L = toL / max(dist, 0.0001);
            float att = 1.0 - dist / max(la.w, 0.0001); att *= att;
            float spotF = 1.0;
            if (lb.w > -1.5) {
                vec4 lc = clLight(li, 2);
                spotF = clamp((dot(normalize(lc.xyz), -L) - lc.w) / max(lb.w - lc.w, 0.0001), 0.0, 1.0);
                if (spotF <= 0.0) continue;
            }
            if (uNumShadowCasters > 0) {   // spotlights with shadow (at most MAX_SC)
#ifdef SPOT_ARRAY
                if (uSpotShadowEnabled == 1 && att * spotF > 0.003) {
                    for (int k = 0; k < MAX_SC; k++)
                        if (k < uNumShadowCasters && uCasterSlot[k] == li) spotF *= 1.0 - calcCasterShadow(k, uSpotLightSpaceMatrix[k]);
                }
#else
                for (int k = 0; k < MAX_SC; k++)
                    if (k < uNumShadowCasters && uCasterSlot[k] == li) spotF *= casterMul[k];
#endif
            }
            Lo += pbrDirect(N, V, L, albedo, rough, metal, F0, lb.rgb * att * spotF);
        }
    } else
    for (int i = 0; i < uNumPL; i++) {
        vec3 toL = uPLPos[i] - fs_in.position;
        float dist = length(toL);
        vec3 L = toL / max(dist, 0.0001);
        float att = clamp(1.0 - dist / max(uPLRange[i], 0.0001), 0.0, 1.0);
        att = att * att;
        float spotF = 1.0;
        if (uPLType[i] == 2) {
            float theta = dot(normalize(uPLDir[i]), -L);
            spotF = clamp((theta - uPLCosOut[i]) /
                          max(uPLCosIn[i] - uPLCosOut[i], 0.0001), 0.0, 1.0);
        }
        if (att * spotF <= 0.0) continue;       // this light does not reach this pixel: neither shadow nor BRDF (with 8 lights at night, most do not reach)
        // apply the shadow map whose caster slot matches this light
#ifdef SPOT_ARRAY
        // with the layered texture the index can be dynamic: the shadow (9 reads) is only computed where the light reaches
        if (uSpotShadowEnabled == 1 && att * spotF > 0.003) {
            for (int k = 0; k < MAX_SC; k++)
                if (k < uNumShadowCasters && uCasterSlot[k] == i) spotF *= 1.0 - calcCasterShadow(k, uSpotLightSpaceMatrix[k]);
        }
#else
        for (int k = 0; k < MAX_SC; k++)
            if (k < uNumShadowCasters && uCasterSlot[k] == i) spotF *= casterMul[k];
#endif
        vec3 radiance = uPLCol[i] * uPLInt[i] * att * spotF;
        Lo += pbrDirect(N, V, L, albedo, rough, metal, F0, radiance);
    }

    // Ambient / IBL. With uHasIBL the environment is the REAL sky, captured into
    // cubemaps: cosine-convolved irradiance for diffuse and a roughness-indexed
    // prefiltered chain + BRDF LUT for specular (split-sum). Without it, fall
    // back to the old flat ambient + analytic gradient.
    float NdotV = max(dot(N, V), 0.0);
    vec3 Fenv = fresnelRough(NdotV, F0, rough);
    vec3 kdA = (vec3(1.0) - Fenv) * (1.0 - metal);
    vec3 R = reflect(-V, N);
    vec3 iblDiff, iblSpec, g3dSpecW;
    if (uHasIBL == 1) {
        vec3 irradiance = texture(uIrradiance, N).rgb * uIBLIntensity;
        iblDiff = irradiance * albedo * kdA;
        vec3 pref = textureLod(uPrefilter, R, rough * (uPrefilterMips - 1.0)).rgb * uIBLIntensity;
        vec2 ab = texture(uBRDFLUT, vec2(NdotV, rough)).rg;
        g3dSpecW = Fenv * ab.x + ab.y;
        iblSpec = pref * g3dSpecW;
    } else {
        iblDiff = uAmbientLight * uAmbientIntensity * albedo * kdA;
        g3dSpecW = Fenv * (1.0 - rough * 0.6);
        iblSpec = skyEnv(R) * g3dSpecW;
    }
    float g3dSpecVis = 1.0;   // how much of the environment specular reaches the pixel (reflection pass)
    {   vec3 gnO = normalize(fs_in.normal); if (!frontFace) gnO = -gnO;
        float occS = skyOcclusion(fs_in.position, gnO);
        iblDiff *= occS; iblSpec *= occS; g3dSpecVis = occS; }
    if (uHasLightmap == 1) {   // the map's own light: no sky inside its rooms
        vec3 lm = texture(uLightmap, fs_in.lmcoord).rgb * uLightmapScale;
        iblDiff = lm * albedo * kdA;
        float lmk = clamp(dot(lm, vec3(0.299, 0.587, 0.114)), 0.0, 1.0);
        iblSpec *= lmk; g3dSpecVis *= lmk;
    }
    vec3 result = iblDiff + iblSpec + Lo;

    // a puddle mirrors the sky, more the flatter you look at it
    if (puddle > 0.0) {
        vec3 Rw = reflect(-V, N); Rw.y = abs(Rw.y);
        vec3 sky = (uHasIBL == 1) ? textureLod(uPrefilter, Rw, 0.6).rgb * uIBLIntensity : skyEnv(Rw);
        float fres = 0.10 + 0.80 * pow(1.0 - max(dot(N, V), 0.0), 3.0);
        result = mix(result, sky, puddle * fres);
        g3dSpecW = mix(g3dSpecW * g3dSpecVis, vec3(1.0), puddle * fres); g3dSpecVis = 1.0;
    }

    // Lava glows (emissive) so volcano summits stay bright even in shadow.
    result += vec3(1.0, 0.32, 0.05) * biomeLava * 2.2;
    result += uEmissive * texel.rgb * uAlbedoColor;
    result += lavaGlow;

    if (uScreen == 1) {
        vec3 y = clamp(texel.rgb * uAlbedoColor, 0.0, 0.93);
        vec3 x = y;
        if (uScreenAces == 1) {
            vec3 a = 2.51 - 2.43 * y, b = 0.03 - 0.59 * y;
            x = (-b + sqrt(b * b + 4.0 * a * 0.14 * y)) / (2.0 * a);
        }
        result = x * uScreenGain;
    }

    // Apply fog
    float fogFactor = calculateFog();
    result = mix(uFogColor, result, fogFactor);

    // opaque: the alpha is how much of the light here is NOT straight from the sun. The occlusion pass darkens only that
    // part (the sun has its shadows) and the contact shadows only the sun's (g3d_renderer_ssao_pass)
    float g3dSunA = 1.0 - clamp(dot(g3dSun, vec3(0.2126, 0.7152, 0.0722)) * fogFactor / max(dot(result, vec3(0.2126, 0.7152, 0.0722)), 1e-4), 0.0, 1.0);
    FragColor = vec4(result, uOpacity > 0.996 ? g3dSunA : uOpacity);
    FragSpec = (uOpacity > 0.996 && uScreen == 0)
        ? vec4(g3dOct(N), mix(rough, 0.04, puddle), dot(g3dSpecW, vec3(0.2126, 0.7152, 0.0722)) * g3dSpecVis * fogFactor)
        : vec4(0.0);
}
)glsl";

/* Shadow Depth Vertex Shader (OpenGL 3.3+) */
const char *g3d_shader_shadow_vert_gl33 = R"glsl(
#version 330 core

layout(location = 0) in vec3 position;

uniform mat4 uLightSpaceMatrix;
uniform mat4 uModel;

void main() {
    gl_Position = uLightSpaceMatrix * uModel * vec4(position, 1.0);
}
)glsl";

/* Shadow Depth Fragment Shader (OpenGL 3.3+) */
const char *g3d_shader_shadow_frag_gl33 = R"glsl(
#version 330 core

void main() {
    // Depth is automatically written to gl_FragDepth
    // Just output dummy color (not used in shadow pass)
    gl_FragColor = vec4(1.0);
}
)glsl";

/* GLES2 Variants (for Android/VITA) */
const char *g3d_shader_phong_vert_gles2 = R"glsl(
#version 100

attribute vec3 position;
attribute vec3 normal;
attribute vec2 texcoord;

uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProjection;
uniform mat3 uNormalMatrix;

varying vec3 vPosition;
varying vec3 vNormal;
varying vec2 vTexcoord;

void main() {
    gl_Position = uProjection * uView * uModel * vec4(position, 1.0);

    vPosition = vec3(uModel * vec4(position, 1.0));
    vNormal = normalize(uNormalMatrix * normal);
    vTexcoord = texcoord;
}
)glsl";

const char *g3d_shader_phong_frag_gles2 = R"glsl(
#version 100
precision mediump float;

varying vec3 vPosition;
varying vec3 vNormal;
varying vec2 vTexcoord;

uniform sampler2D uAlbedoTexture;
uniform vec3 uAlbedoColor;
uniform vec3 uCameraPosition;
uniform vec3 uAmbientLight;
uniform float uAmbientIntensity;
uniform int uFlipWinding;   // 1 when the GRAPH render flips Y (inverts winding)
uniform float uOpacity;     // entity opacity 0..1 (1 = opaque); < 1 -> transparent pass
uniform vec3  uEntityColor; // per-entity RGB tint (1,1,1 = none), multiplies albedo

uniform vec3 uLightDirection;
uniform vec3 uLightColor;
uniform float uLightIntensity;

void main() {
    vec3 albedo = texture2D(uAlbedoTexture, vTexcoord).rgb * uAlbedoColor;
    vec3 normal = normalize(vNormal);

    vec3 lightDir = normalize(-uLightDirection);
    float diff = max(dot(normal, lightDir), 0.0);

    vec3 ambient = uAmbientLight * uAmbientIntensity;
    vec3 diffuse = uLightColor * diff * uLightIntensity;

    vec3 result = albedo * (ambient + diffuse);

    gl_FragColor = vec4(result, uOpacity);
}
)glsl";

#ifdef __vita__
/* PBR variants for the Vita (vita/gl_vita.c recognises them by their markers): with alpha test (on the Vita GPU
   a fragment shader with discard prevents discarding hidden fragments, so it is only used on textures that really have
   holes) and with headlights (only when a spotlight is on: during the day it costs nothing). */
static char *vita_marcar(const char *src, const char *a, const char *b) {
    size_t n = strlen(src);
    char *f = (char *)malloc(n + 64);
    if (!f) return NULL;
    memcpy(f, src, n);
    snprintf(f + n, 64, "\n%s%s", a, b);
    return f;
}
#ifdef __cplusplus
extern "C"
#endif
G3DShaderProgram *g3d_shader_vita_variante(int recorte, int faro) {
    char *v = vita_marcar(g3d_shader_phong_vert_gl33, faro ? "// VITA_FARO\n" : "", "");
    char *f = vita_marcar(g3d_shader_phong_frag_gl33, faro ? "// VITA_FARO\n" : "", recorte ? "// VITA_RECORTE\n" : "");
    G3DShaderProgram *p = (v && f) ? g3d_shader_create(v, f) : NULL;
    free(v); free(f);
    return p;
}
#endif
/* The ray traced PBR (Vulkan with ray_query only, see libmod_3d_rt.c). It is built on top of the usual text (which
   does not change: its prebuilt SPIR-V is still valid): the extension and G3D_RT after #version, and a ray towards the sun at
   the start of calculateShadow() against the scene (TLAS with the entities' meshes): exact shadow at any
   distance, without cascades or jaggies. What is not in the TLAS (instanced vegetation, sprites) stays in the
   shadow map, which with ray tracing only carries them. OpenGL never sees this text. */
/* ---- PBR variant with ray tracing (Vulkan + VK_KHR_ray_query) ----
   Built by patching the text of the normal PBR (which does not change: its prebuilt SPIR-V is still valid):
   - sun shadow by a ray (replaces the shadow map for entities);
   - with refl: real reflections on puddles, wet ground and shiny surfaces. The ray hits the scene (TLAS) and
     the hit point is shaded with its material's texture and color (instance table and texture array in set 2,
     see g_rhi_vk_rt.c), lit by the sun (with its shadow), the ambient and point/spot lights. */
static const char g3d_rt_cabecera[] = "#extension GL_EXT_ray_query : require\n#define G3D_RT 1\n";
static const char g3d_rt_cabecera_refl[] =
"#extension GL_EXT_buffer_reference : require\n#extension GL_EXT_buffer_reference_uvec2 : require\n#extension GL_EXT_nonuniform_qualifier : require\n#define G3D_RT_REFL 1\n";
static const char g3d_rt_sombra_antes[] = "float calculateShadow() {\n    if (uCastShadow == 0) return 0.0;\n";
static const char g3d_rt_sombra_despues[] =
"uniform accelerationStructureEXT uTLAS;\n"
"uniform int uRTShadow;\n"
"float rtSunShadow() {\n"
"    vec3 L = normalize(-uLightDirection);\n"
"    vec3 n = normalize(fs_in.normal);\n"
"    if (dot(n, L) < 0.0) n = -n;\n"                                       /* double-sided faces: offset towards the light side */
"    float d = length(fs_in.position - uCameraPosition);\n"
"    vec3 o = fs_in.position + n * (0.01 + d * 0.0004) + L * 0.005;\n"     /* off the surface itself (acne) */
"    rayQueryEXT rq;\n"
"    rayQueryInitializeEXT(rq, uTLAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, 0xFF, o, 0.0, L, 3000.0);\n"
"    while (rayQueryProceedEXT(rq)) {}\n"
"    return rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;\n"
"}\n"
"";
/* before main: the reflection function (needs the sky, lights and clouds already declared) */
static const char g3d_rt_reflejo[] =
"layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer RTF { float v[]; };\n"
"layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer RTU { uint v[]; };\n"
"struct RTInst { uvec2 pos; uvec2 idx; uvec2 uv; uint tex; uint color; uint flags; uint em0; uint em1; uint p2; };\n"
"layout(std430, set = 2, binding = 0) readonly buffer RTInstBuf { RTInst rtInst[]; };\n"
"layout(set = 2, binding = 1) uniform sampler2D uRTTex[4096];\n"
"uniform int uRTRefl;\n"
"vec3 rtPos(uvec2 a, uint i) { RTF p = RTF(a); return vec3(p.v[i * 3u], p.v[i * 3u + 1u], p.v[i * 3u + 2u]); }\n"
"vec2 rtUV(uvec2 a, uint i) { RTF p = RTF(a); return vec2(p.v[i * 2u], p.v[i * 2u + 1u]); }\n"
/* color of what is seen in direction R from P (n: normal at P, to leave the surface); miss if there is nothing */
"vec3 rtReflect(vec3 P, vec3 n, vec3 R, vec3 miss, float tmax, bool sombra) {\n"
"    float d = length(P - uCameraPosition);\n"
"    vec3 o = P + n * (0.02 + d * 0.0005);\n"
"    rayQueryEXT rq;\n"
"    rayQueryInitializeEXT(rq, uTLAS, gl_RayFlagsOpaqueEXT, 0xFF, o, 0.0, R, tmax);\n"
"    while (rayQueryProceedEXT(rq)) {}\n"
"    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) return miss;\n"
"    float t = rayQueryGetIntersectionTEXT(rq, true);\n"
"    RTInst it = rtInst[rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true)];\n"
"    uint pr = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));\n"
"    vec2 bc = rayQueryGetIntersectionBarycentricsEXT(rq, true);\n"
"    RTU ix = RTU(it.idx);\n"
"    uint i0 = ix.v[pr * 3u], i1 = ix.v[pr * 3u + 1u], i2 = ix.v[pr * 3u + 2u];\n"
"    vec3 hp = o + R * t;\n"
"    vec3 hn = -R;\n"
"    if (it.pos != uvec2(0u)) {\n"
"        vec3 a = rtPos(it.pos, i0), b = rtPos(it.pos, i1), c = rtPos(it.pos, i2);\n"
"        mat4x3 o2w = rayQueryGetIntersectionObjectToWorldEXT(rq, true);\n"
"        vec3 gn = mat3(o2w) * cross(b - a, c - a);\n"
"        if (dot(gn, gn) > 1e-20) hn = normalize(gn);\n"
"    }\n"
"    if (dot(hn, R) > 0.0) hn = -hn;\n"
"    vec4 mc = unpackUnorm4x8(it.color);\n"
"    vec3 alb = mc.rgb * mc.rgb;\n"                                       /* color is stored as square root (more precision in the darks) */
"    if (it.tex != 0xFFFFFFFFu && it.uv != uvec2(0u)) {\n"
"        vec2 uv = rtUV(it.uv, i0) * (1.0 - bc.x - bc.y) + rtUV(it.uv, i1) * bc.x + rtUV(it.uv, i2) * bc.y;\n"
"        float lod = clamp(log2(1.0 + (d + t) * 0.08), 0.0, 9.0);\n"         /* no derivatives: level by distance */
"        alb *= textureLod(uRTTex[nonuniformEXT(it.tex)], uv, lod).rgb;\n"
"    }\n"
"    if ((it.flags & 1u) != 0u) return alb;\n"                              /* screens: seen as they are */
"    vec3 L = normalize(-uLightDirection);\n"
"    float ndl = max(dot(hn, L), 0.0);\n"
"    if (ndl > 0.0 && sombra) {\n"
"        rayQueryEXT sq;\n"
"        rayQueryInitializeEXT(sq, uTLAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, 0xFF, hp + hn * 0.03, 0.0, L, 3000.0);\n"
"        while (rayQueryProceedEXT(sq)) {}\n"
"        if (rayQueryGetIntersectionTypeEXT(sq, true) != gl_RayQueryCommittedIntersectionNoneEXT) ndl *= 0.3;\n"
"    }\n"
"    vec3 amb = (uHasIBL == 1) ? texture(uIrradiance, hn).rgb * uIBLIntensity : uAmbientLight * uAmbientIntensity;\n"
"    vec3 col = alb * (amb + uLightColor * uLightIntensity * ndl * cloudShadow(hp));\n"
"    for (int i = 0; i < uNumPL; i++) {\n"                                  /* street lamps, headlights: they also light what is reflected */
"        vec3 toL = uPLPos[i] - hp; float dist = length(toL); vec3 Lp = toL / max(dist, 0.0001);\n"
"        float att = clamp(1.0 - dist / max(uPLRange[i], 0.0001), 0.0, 1.0); att *= att;\n"
"        if (uPLType[i] == 2) att *= clamp((dot(normalize(uPLDir[i]), -Lp) - uPLCosOut[i]) / max(uPLCosIn[i] - uPLCosOut[i], 0.0001), 0.0, 1.0);\n"
"        col += alb * uPLCol[i] * uPLInt[i] * att * max(dot(hn, Lp), 0.0);\n"
"    }\n"
"    col += vec3(unpackHalf2x16(it.em0), unpackHalf2x16(it.em1).x) * alb;\n"   /* street lamps, signs: their own light */
"    if (uFogEnabled == 1) col = mix(uFogColor, col, clamp((uFogEnd - t) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0));\n"
"    return col;\n"
"}\n";
/* variant patches: { anchor, text, mode } (0 = replace the anchor, 1 = insert before, 2 = insert after) */
typedef struct { const char *ancla, *texto; int modo, solo_refl; } g3d_rt_parche;
static const g3d_rt_parche g3d_rt_parches[] = {
    /* global illumination by probes (libmod_3d_gi.c): its declarations, then the diffuse ambient taken from the probes
       around the point (mixed in at the edges of the grid) and no sky occlusion on it (the probes already see the walls) */
    { "vec3 skyEnv(vec3 dir) {   // cheap", g3d_gi_frag_decl, 1, 0 },
    { "    {   vec3 gnO = normalize(fs_in.normal); if (!frontFace) gnO = -gnO;\n",
      "    float g3dGI = 0.0;\n"
      "    if (uGIOn >= 1) { vec4 gi = giIrr(fs_in.position, N); g3dGI = smoothstep(0.0, 0.9, gi.a); iblDiff = mix(iblDiff, gi.rgb * albedo * kdA, g3dGI);\n"
      /* the sky's specular does not get into a room either: scaled by how much of the sky's light the probes receive */
      "        vec3 skyI = (uHasIBL == 1) ? texture(uIrradiance, N).rgb * uIBLIntensity : uAmbientLight * uAmbientIntensity;\n"
      "        float occG = clamp(dot(gi.rgb, vec3(0.299, 0.587, 0.114)) / max(dot(skyI, vec3(0.299, 0.587, 0.114)), 1e-3), 0.0, 1.0);\n"
      "        iblSpec *= mix(1.0, occG, g3dGI);\n"
      "        if (uGIOn == 2) { iblDiff = gi.rgb; iblSpec = vec3(0.0); Lo = vec3(0.0); }\n"
      "        else if (uGIOn == 3) { iblDiff = vec3(0.0); iblSpec = vec3(0.0); }\n"
      "        else if (uGIOn == 4) { iblDiff = vec3(0.0); Lo = vec3(0.0); } }\n", 1, 0 },   /* G3D_GI_DEBUG=1: only the probes' light, 2: only direct light, 3: only specular */
    { "        iblDiff *= occS; iblSpec *= occS; g3dSpecVis = occS; }\n", "        iblDiff *= mix(occS, 1.0, g3dGI); iblSpec *= occS; g3dSpecVis = occS; }\n", 0, 0 },
    /* with GI the shade gets its light from the probes: the old 30 % of sun left in it (a fake bounce) goes away */
    { "        float shadowFactor = 1.0 - (shadow * 0.7);\n", "        float shadowFactor = 1.0 - shadow * ((uGIOn >= 1) ? 1.0 : 0.7);\n", 0, 0 },
    { "float calculateShadow() {\n    if (uCastShadow == 0) return 0.0;\n", g3d_rt_sombra_despues, 1, 0 },
    /* the ray only where the shadow map does not already say "fully in shadow" (the result is their union: the same) */
    { "    float m = mapShadow();\n", "    if (m < 0.999 && uRTShadow == 1 && rtSunShadow() > 0.5) return 1.0;\n", 2, 0 },
    { "void main() {\n    if (uClipEnable == 1 &&", g3d_rt_reflejo, 1, 1 },
    /* puddles: the sky is not mixed here; its weight is recorded and the real reflection (buildings, karts, lamps, and the
       sky if the ray hits nothing) is added by the screen pass g3d_renderer_rt_refl_pass, one ray per visible pixel */
    { "    // a puddle mirrors the sky, more the flatter you look at it\n", "    float g3dPuddleW = 0.0;\n", 1, 1 },
    { "        result = mix(result, sky, puddle * fres);\n",
      /* with rays the puddle reflects more even when seen from above (exaggerated on purpose: otherwise it only shows at grazing angles) */
      "        if (uRTRefl >= 1) g3dPuddleW = clamp(puddle * (0.45 + 0.50 * pow(1.0 - max(dot(N, V), 0.0), 2.0)), 0.0, 1.0); else result = mix(result, sky, puddle * fres);\n", 0, 1 },
    /* shiny surfaces (paint, glass, polished metal): the environment specular becomes the scene */
    { "    vec3 result = iblDiff + iblSpec + Lo;\n",
      "    float g3dGlossD = length(fs_in.position - uCameraPosition);\n"   /* far away it cannot be told apart: no rays (building windows) */
      "    if (uRTRefl >= 1 && rough < 0.4 && puddle < 0.5 && wetV.x * wetUp < 0.05 && g3dGlossD < 90.0) {\n"
      "        vec3 envR = (uHasIBL == 1) ? textureLod(uPrefilter, R, rough * (uPrefilterMips - 1.0)).rgb * uIBLIntensity : skyEnv(R);\n"
      "        vec2 ab2 = texture(uBRDFLUT, vec2(NdotV, rough)).rg;\n"
      "        vec3 w = (uHasIBL == 1) ? (Fenv * ab2.x + ab2.y) : Fenv * (1.0 - rough * 0.6);\n"
      "        iblSpec = mix(iblSpec, rtReflect(fs_in.position, N, R, envR, 1500.0, true) * w, (1.0 - smoothstep(0.12, 0.4, rough)) * (1.0 - smoothstep(60.0, 90.0, g3dGlossD)));\n"
      "    }\n", 1, 1 },
    /* the puddle weight goes in the output alpha (HDR does not use it) for the reflection pass; the rest of the wet ground
       does not reflect the scene (it would be a mirror: the asphalt would not be seen) */
    { "    // Lava glows (emissive)",
      "    float g3dRefMask = (uRTRefl >= 1 && uWetGround == 1) ? g3dPuddleW : 0.0;\n", 1, 1 },
    { "    FragColor = vec4(result, uOpacity > 0.996 ? g3dSunA : uOpacity);\n",
      "    FragColor = vec4(result, (uRTRefl >= 1 && uOpacity > 0.996) ? 1.0 - g3dRefMask : (uOpacity > 0.996 ? g3dSunA : uOpacity));\n", 0, 1 },
};
static G3DShaderProgram *phong_rt_con(const char *vert, int refl) {
    const char *src = g3d_shader_phong_frag_gl33, *vv = strstr(src, "#version"), *nl = vv ? strchr(vv, '\n') : NULL;
    if (!nl) return NULL;
    size_t cap = strlen(src) + sizeof(g3d_rt_cabecera) + sizeof(g3d_rt_cabecera_refl) + 1;
    for (size_t i = 0; i < sizeof(g3d_rt_parches) / sizeof(g3d_rt_parches[0]); i++) cap += strlen(g3d_rt_parches[i].texto);
    char *f = (char *)malloc(cap), *w = f;
    if (!f) return NULL;
    memcpy(w, src, (size_t)(nl + 1 - src)); w += nl + 1 - src;            /* #version */
    w += sprintf(w, "%s%s", g3d_rt_cabecera, refl ? g3d_rt_cabecera_refl : "");
    const char *r = nl + 1;
    for (;;) {   /* the next patch to apply in the text */
        const g3d_rt_parche *pc = NULL; const char *at = NULL;
        for (size_t i = 0; i < sizeof(g3d_rt_parches) / sizeof(g3d_rt_parches[0]); i++) {
            if (g3d_rt_parches[i].solo_refl && !refl) continue;
            const char *x = strstr(r, g3d_rt_parches[i].ancla);
            if (x && (!at || x < at)) { at = x; pc = &g3d_rt_parches[i]; }
        }
        if (!pc) break;
        size_t la = strlen(pc->ancla), lt = strlen(pc->texto);
        memcpy(w, r, (size_t)(at - r)); w += at - r;
        if (pc->modo == 1) { memcpy(w, pc->texto, lt); w += lt; memcpy(w, at, la); w += la; }
        else if (pc->modo == 2) { memcpy(w, at, la); w += la; memcpy(w, pc->texto, lt); w += lt; }
        else { memcpy(w, pc->texto, lt); w += lt; }
        r = at + la;
    }
    strcpy(w, r);
    /* every patch must have found its place */
    int falta = 0;
    for (size_t i = 0; i < sizeof(g3d_rt_parches) / sizeof(g3d_rt_parches[0]); i++)
        if ((!g3d_rt_parches[i].solo_refl || refl) && !strstr(src, g3d_rt_parches[i].ancla)) { g3d_log(G3D_LOG_ERROR, "the PBR shader changed: anchor %d of the ray-traced variant is missing\n", (int)i); falta = 1; }
    G3DShaderProgram *p = falta ? NULL : g3d_shader_create(vert, f);
    free(f);
    return p;
}
G3DShaderProgram *g3d_shader_load_phong_rt(int refl) { return phong_rt_con(g3d_shader_phong_vert_gl33, refl); }
/* the PBR for meshes with baked light: the same with attribute 3, its lightmap coordinates (rt: 0 none, 1 ray traced
   shadows, 2 and reflections) */
static char *lm_vert(void) {
    const char *src = g3d_shader_phong_vert_gl33, *mi = "// G3D_LM_IN", *mo = "vec2(0.0); // G3D_LM_OUT";
    const char *a = strstr(src, mi), *b = strstr(src, mo);
    if (!a || !b || b < a) return NULL;
    const char *in = "layout(location = 3) in vec2 lmuv;", *out = "lmuv;";
    char *v = (char *)malloc(strlen(src) + strlen(in) + strlen(out) + 1), *w = v;
    if (!v) return NULL;
    memcpy(w, src, (size_t)(a - src)); w += a - src;
    w += sprintf(w, "%s", in);
    memcpy(w, a + strlen(mi), (size_t)(b - (a + strlen(mi)))); w += b - (a + strlen(mi));
    w += sprintf(w, "%s", out);
    strcpy(w, b + strlen(mo));
    return v;
}
/* The PBR without its two discards (alpha test, mirror clip plane): for solid textures outside the mirror pass. With a
   discard the GPU cannot reject hidden fragments before shading them (early depth / LRZ on mobile). */
/* the fragment without its discards; with lite, also without the branches most materials never take */
static const char *g_lite_blocks[] = {
    "if (uHasHeightMap == 1 && uParallax > 0.0 && uvVaries",                    /* parallax occlusion (POM) */
    "if (uLava > 0.0) {", "if (uTriplanar == 1) {", "if (uBiome == 1) {", "if (uSplat == 1) {",
    "if (uSplat == 1 && uTerrainDetail.x > 0.0) {", "if (uHasHeightMap == 1 && uParallax > 0.0 && uHasNormalMap == 0) {",
    "if (uSnow > 0.001) {", "if (uTranslucency > 0.0 && uHasLightmap == 0", "if (uSpotShadowEnabled == 1) {",
    "if (uNumShadowCasters > 0) {", "if (uHasLightmap == 1) {", "if (uScreen == 1) {", NULL
};
/* blanks "if (...) { ... }" from its anchor to the closing brace (newlines kept); 0 if the anchor is missing or it has
   an else behind */
static int blank_block(char *f, const char *anchor) {
    char *p = strstr(f, anchor), *q;
    if (!p || !(q = strchr(p, '{'))) return 0;
    int d = 0;
    for (; *q; q++) { if (*q == '{') d++; else if (*q == '}' && --d == 0) break; }
    if (!*q) return 0;
    { const char *r = q + 1; while (*r == ' ' || *r == '\n' || *r == '\t') r++; if (!strncmp(r, "else", 4)) return 0; }
    int pre = 0;   /* preprocessor lines inside stay (their #if/#endif pairs are balanced there) */
    for (char *c = p; c <= q; c++) {
        if (*c == '\n') { pre = 0; const char *r = c + 1; while (*r == ' ') r++; pre = *r == '#'; continue; }
        if (!pre) *c = ' ';
    }
    return 1;
}
static char *phong_frag_variant(int lite) {
    const char *src = g3d_shader_phong_frag_gl33, *p;
    char *f = (char *)malloc(strlen(src) + 1), *o = f;
    if (!f) return NULL;
    while ((p = strstr(src, "discard;")) != NULL) {
        memcpy(o, src, (size_t)(p - src)); o += p - src;
        memcpy(o, "{}      ", 8); o += 8;          /* same length */
        src = p + 8;
    }
    strcpy(o, src);
    for (int i = 0; lite && g_lite_blocks[i]; i++)
        if (!blank_block(f, g_lite_blocks[i])) { g3d_log(G3D_LOG_WARN, "lite PBR: block not found: %s\n", g_lite_blocks[i]); free(f); return NULL; }
    return f;
}
/* The PBR without its two discards (alpha test, mirror clip plane): for solid textures outside the mirror pass. With a
   discard the GPU cannot reject hidden fragments before shading them (early depth / LRZ on mobile). */
G3DShaderProgram *g3d_shader_load_phong_opaque(void) {
    char *f = phong_frag_variant(0);
    if (!f) return NULL;
    G3DShaderProgram *prog = g3d_shader_create(g3d_shader_phong_vert_gl33, f);
    free(f);
    return prog;
}
/* The same, also without relief, lava, terrain (biomes, splat, voxel), snow, leaves, spotlight shadows, lightmaps and
   screens: a much smaller shader (on mobile GPUs the registers of the branches never taken still cost every pixel) */
G3DShaderProgram *g3d_shader_load_phong_lite(void) {
    char *f = phong_frag_variant(1);
    if (!f) return NULL;
    G3DShaderProgram *prog = g3d_shader_create(g3d_shader_phong_vert_gl33, f);
    free(f);
    return prog;
}
G3DShaderProgram *g3d_shader_load_phong_lm(int rt) {
    char *v = lm_vert();
    if (!v) return NULL;
    G3DShaderProgram *p = rt ? phong_rt_con(v, rt == 2) : g3d_shader_create(v, g3d_shader_phong_frag_gl33);
    free(v);
    return p;
}
/* Fragment of the wet ground reflection pass (full screen, after opaque geometry and the sky): rebuilds position and
   normal from depth, reads from the scene alpha how much each pixel reflects and casts the ray with rtReflect.
   Output: reflected color and its weight (blended with RHI_BLEND_ALPHA). Returns owned memory (free). */
char *g3d_shader_rt_refl_pass_frag(void) {
    static const char cab[] =
        "#version 330 core\n#extension GL_EXT_ray_query : require\n"
        "#extension GL_EXT_buffer_reference : require\n#extension GL_EXT_buffer_reference_uvec2 : require\n#extension GL_EXT_nonuniform_qualifier : require\n"
        "in vec2 vUV; out vec4 F;\n"
        "uniform sampler2D uDepth; uniform sampler2D uScene; uniform mat4 uInvViewProj; uniform vec2 uTexel;\n"
        "uniform vec3 uCameraPosition; uniform vec3 uLightDirection; uniform vec3 uLightColor; uniform float uLightIntensity;\n"
        "uniform vec3 uAmbientLight; uniform float uAmbientIntensity;\n"
        "uniform int uHasIBL; uniform float uIBLIntensity; uniform samplerCube uIrradiance; uniform samplerCube uPrefilter;\n"
        "uniform int uFogEnabled; uniform vec3 uFogColor; uniform float uFogStart; uniform float uFogEnd;\n"
        "#define MAX_PL 8\n"
        "uniform int uNumPL; uniform int uPLType[MAX_PL]; uniform vec3 uPLPos[MAX_PL]; uniform vec3 uPLDir[MAX_PL]; uniform vec3 uPLCol[MAX_PL];\n"
        "uniform float uPLInt[MAX_PL]; uniform float uPLRange[MAX_PL]; uniform float uPLCosIn[MAX_PL]; uniform float uPLCosOut[MAX_PL];\n"
        "uniform float uTime; uniform vec3 uSunDir;\n"
        "uniform accelerationStructureEXT uTLAS;\n"
        "uniform int uVer;\n"
        G3D_CLOUD_GLSL;
    static const char cuerpo[] =
        "vec3 wpos(vec2 uv, float d) { vec4 p = uInvViewProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0); return p.xyz / p.w; }\n"
        "void main() {\n"
        "    float d0 = texture(uDepth, vUV).r;\n"
        "    float m = 1.0 - texture(uScene, vUV).a;\n"
        "    if (d0 >= 1.0 || m < 0.004) { F = vec4(0.0); return; }\n"
        "    vec3 P = wpos(vUV, d0);\n"
        /* the exact surface with a ray from the camera (real triangle, normal and point): deriving the normal from
           depth gives bands, especially at high resolution (rows of pixels with the same quantized depth) */
        "    vec3 N = vec3(0.0); bool ok = false;\n"
        "    {\n"
        "        vec3 dir = P - uCameraPosition; float L = length(dir); dir /= max(L, 1e-4);\n"
        "        rayQueryEXT pq;\n"
        "        rayQueryInitializeEXT(pq, uTLAS, gl_RayFlagsOpaqueEXT, 0xFF, uCameraPosition, 0.0, dir, L * 1.02 + 0.5);\n"
        "        while (rayQueryProceedEXT(pq)) {}\n"
        "        if (rayQueryGetIntersectionTypeEXT(pq, true) == gl_RayQueryCommittedIntersectionTriangleEXT) {\n"
        "            float t = rayQueryGetIntersectionTEXT(pq, true);\n"
        "            RTInst it = rtInst[rayQueryGetIntersectionInstanceCustomIndexEXT(pq, true)];\n"
        "            if (it.pos != uvec2(0u) && abs(t - L) < L * 0.02 + 0.3) {\n"
        "                uint pr = uint(rayQueryGetIntersectionPrimitiveIndexEXT(pq, true)); RTU ix = RTU(it.idx);\n"
        "                vec3 a = rtPos(it.pos, ix.v[pr * 3u]), b = rtPos(it.pos, ix.v[pr * 3u + 1u]), c = rtPos(it.pos, ix.v[pr * 3u + 2u]);\n"
        "                vec3 gn = mat3(rayQueryGetIntersectionObjectToWorldEXT(pq, true)) * cross(b - a, c - a);\n"
        "                if (dot(gn, gn) > 1e-20) { N = normalize(gn); P = uCameraPosition + dir * t; ok = true; }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    if (!ok) {\n"   /* no triangle (e.g. something not in the ray traced scene): depth, straightened if it is almost floor */
        "        vec2 ex = vec2(uTexel.x, 0.0) * 2.0, ey = vec2(0.0, uTexel.y) * 2.0;\n"
        "        float dl = texture(uDepth, vUV - ex).r, dr = texture(uDepth, vUV + ex).r, dd = texture(uDepth, vUV - ey).r, du = texture(uDepth, vUV + ey).r;\n"
        "        vec3 dx = abs(dr - d0) < abs(d0 - dl) ? wpos(vUV + ex, dr) - P : P - wpos(vUV - ex, dl);\n"
        "        vec3 dy = abs(du - d0) < abs(d0 - dd) ? wpos(vUV + ey, du) - P : P - wpos(vUV - ey, dd);\n"
        "        N = normalize(cross(dx, dy));\n"
        "        if (abs(N.y) > 0.9) N = vec3(0.0, sign(N.y), 0.0);\n"
        "    }\n"
        "    vec3 V = normalize(uCameraPosition - P);\n"
        "    if (dot(N, V) < 0.0) N = -N;\n"
        "    vec3 R = reflect(-V, N);\n"
        "    if (R.y <= 0.0) { F = vec4(0.0); return; }\n"
                "    vec3 envR = (uHasIBL == 1) ? textureLod(uPrefilter, R, 1.5).rgb * uIBLIntensity : uFogColor;\n"
        "    vec3 rc = rtReflect(P, N, R, envR, 400.0, false);\n"
        "    if (uFogEnabled == 1) rc = mix(uFogColor, rc, clamp((uFogEnd - length(P - uCameraPosition)) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0));\n"
        "    F = uVer == 1 ? vec4(rc, 1.0) : vec4(rc, clamp(m, 0.0, 1.0));\n"
        "}\n";
    size_t n = sizeof(cab) + sizeof(g3d_rt_reflejo) + sizeof(cuerpo);
    char *f = (char *)malloc(n);
    if (f) { strcpy(f, cab); strcat(f, g3d_rt_reflejo); strcat(f, cuerpo); }
    return f;
}
/* Fragment of the reflection pass (screen space reflections, plus a ray where the screen does not know: what is off
   screen or hidden). Reads what the PBR left in the second target (normal, roughness, specular weight), marches the
   reflected ray over the depth buffer and outputs what must be ADDED to the HDR: (reflection - environment the PBR
   already put) x weight. Glossy surfaces jitter the ray by their roughness (GGX), TAA averages it. rt = 1: with
   ray_query for the misses. Returns owned memory (free). */
char *g3d_shader_ssr_frag(int rt) {
    static const char cab_rt[] =
        "#version 330 core\n#extension GL_EXT_ray_query : require\n"
        "#extension GL_EXT_buffer_reference : require\n#extension GL_EXT_buffer_reference_uvec2 : require\n#extension GL_EXT_nonuniform_qualifier : require\n"
        "#define G3D_SSR_RT 1\n"
        "uniform accelerationStructureEXT uTLAS;\n";
    static const char cab_ssr[] = "#version 330 core\n";
    static const char comun[] =
        "in vec2 vUV; out vec4 F;\n"
        "uniform sampler2D uDepth; uniform sampler2D uScene; uniform sampler2D uSpec;\n"
        "uniform mat4 uProj; uniform mat4 uInvProj; uniform mat4 uView; uniform mat4 uInvView; uniform mat4 uInvViewProj;\n"
        "uniform vec2 uTexel; uniform vec2 uSize; uniform float uFrame; uniform float uJitter; uniform float uMaxDist; uniform float uMaxRough;\n"
        "uniform float uPrefilterMips; uniform int uDebug;\n"
        "uniform vec3 uCameraPosition; uniform vec3 uLightDirection; uniform vec3 uLightColor; uniform float uLightIntensity;\n"
        "uniform vec3 uAmbientLight; uniform float uAmbientIntensity;\n"
        "uniform int uHasIBL; uniform float uIBLIntensity; uniform samplerCube uIrradiance; uniform samplerCube uPrefilter;\n"
        "uniform int uFogEnabled; uniform vec3 uFogColor; uniform float uFogStart; uniform float uFogEnd;\n"
        "#define MAX_PL 8\n"
        "uniform int uNumPL; uniform int uPLType[MAX_PL]; uniform vec3 uPLPos[MAX_PL]; uniform vec3 uPLDir[MAX_PL]; uniform vec3 uPLCol[MAX_PL];\n"
        "uniform float uPLInt[MAX_PL]; uniform float uPLRange[MAX_PL]; uniform float uPLCosIn[MAX_PL]; uniform float uPLCosOut[MAX_PL];\n"
        "uniform float uTime; uniform vec3 uSunDir;\n";
    static const char cuerpo[] =
        "vec3 g3dUnOct(vec2 o) { vec3 n = vec3(o.x, 1.0 - abs(o.x) - abs(o.y), o.y); if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0); return normalize(n); }\n"
        "float viewZ(float d) { float A = uProj[2][2], B = uProj[3][2]; return -B / ((d * 2.0 - 1.0) + A); }\n"
        "vec3 viewPos(vec2 uv, float d) { vec4 v = uInvProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0); return v.xyz / v.w; }\n"
        "float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }\n"
        /* screen space march of the view space ray P + R*t; returns uv of the hit and its confidence (0 = nothing) */
        "vec3 ssrMarch(vec3 P, vec3 R, float jit) {\n"
        "    float nearP = uProj[3][2] / (uProj[2][2] - 1.0);\n"
        "    float L = uMaxDist;\n"
        "    if (R.z > 0.0) L = min(L, (-nearP * 1.05 - P.z) / R.z);\n"           /* toward the camera: stop before the near plane */
        "    if (L <= 0.0) return vec3(0.0);\n"
        "    vec3 E = P + R * L;\n"
        "    vec4 H0 = uProj * vec4(P, 1.0), H1 = uProj * vec4(E, 1.0);\n"
        "    float k0 = 1.0 / H0.w, k1 = 1.0 / H1.w;\n"
        "    vec2 S0 = H0.xy * k0 * 0.5 + 0.5, S1 = H1.xy * k1 * 0.5 + 0.5;\n"
        "    float zk0 = P.z * k0, zk1 = E.z * k1;\n"
        "    float pix = length((S1 - S0) * uSize);\n"
        "    float n = clamp(pix / 6.0, 4.0, 40.0);\n"                              /* about one sample every 6 pixels, at most 40 */
        "    float tPrev = 0.0;\n"
        "    for (float i = 1.0; i <= 40.0; i += 1.0) {\n"
        "        if (i > n) break;\n"
        "        float t = (i - 1.0 + jit) / n;\n"
        "        vec2 uv = mix(S0, S1, t);\n"
        "        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return vec3(0.0);\n"
        "        float rz = mix(zk0, zk1, t) / mix(k0, k1, t);\n"
        "        float sd = texture(uDepth, uv).r;\n"
        "        float sz = viewZ(sd);\n"
        "        float thick = max(0.25, abs(sz) * 0.025) + abs(rz - mix(zk0, zk1, tPrev) / mix(k0, k1, tPrev));\n"
        "        if (rz < sz && rz > sz - thick) {\n"
        "            float a = tPrev, b = t;\n"                                     /* refine between the previous sample and this one */
        "            for (int j = 0; j < 5; j++) {\n"
        "                float m = 0.5 * (a + b); vec2 um = mix(S0, S1, m);\n"
        "                float mz = mix(zk0, zk1, m) / mix(k0, k1, m);\n"
        "                if (mz < viewZ(texture(uDepth, um).r)) b = m; else a = m;\n"
        "            }\n"
        "            uv = mix(S0, S1, b);\n"
        "            if (texture(uDepth, uv).r >= 1.0) return vec3(0.0);\n"         /* the sky: let the environment / the ray answer */
        "            vec2 e = min(uv, 1.0 - uv);\n"
        "            float c = smoothstep(0.0, 0.06, min(e.x, e.y)) * (1.0 - smoothstep(0.75, 1.0, b));\n"
        "            return vec3(uv, c);\n"
        "        }\n"
        "        tPrev = t;\n"
        "    }\n"
        "    return vec3(0.0);\n"
        "}\n"
        "void main() {\n"
        "    vec4 sp = texture(uSpec, vUV);\n"
        "    float d0 = texture(uDepth, vUV).r;\n"
        "    float rough = sp.z, w = sp.w;\n"
        "    F = vec4(0.0);\n"
        "    if (d0 >= 1.0 || w < 0.004 || rough > uMaxRough || uHasIBL == 0) return;\n"
        "    vec3 N = g3dUnOct(sp.xy);\n"
        "    vec4 wp4 = uInvViewProj * vec4(vUV * 2.0 - 1.0, d0 * 2.0 - 1.0, 1.0); vec3 P = wp4.xyz / wp4.w;\n"
        "    vec3 V = normalize(uCameraPosition - P);\n"
        "    if (dot(N, V) < 0.0) N = -N;\n"
        "    vec3 R0 = reflect(-V, N);\n"
        /* what the PBR already added for this reflection: the prefiltered environment along the mirror direction */
        "    vec3 env = textureLod(uPrefilter, R0, rough * (uPrefilterMips - 1.0)).rgb * uIBLIntensity;\n"
        /* glossy: a GGX sample around N (one per pixel and frame; TAA averages them) */
        "    vec3 R = R0;\n"
        "    float a2 = rough * rough; a2 *= a2;\n"
        "    if (uJitter > 0.5 && rough > 0.06) {\n"
        "        vec2 xi = vec2(ign(gl_FragCoord.xy + uFrame * 5.588238), ign(gl_FragCoord.yx * 1.37 + uFrame * 3.1715 + 17.0));\n"
        "        xi.y *= 0.85;\n"                                                    /* without the longest tail: fewer fireflies */
        "        float phi = 6.2831853 * xi.x, ct = sqrt((1.0 - xi.y) / (1.0 + (a2 - 1.0) * xi.y)), st = sqrt(1.0 - ct * ct);\n"
        "        vec3 up = abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);\n"
        "        vec3 tx = normalize(cross(up, N)), ty = cross(N, tx);\n"
        "        vec3 Hh = normalize(tx * (st * cos(phi)) + ty * (st * sin(phi)) + N * ct);\n"
        "        R = reflect(-V, Hh);\n"
        "        if (dot(R, N) <= 0.0) R = R0;\n"
        "    }\n"
        "    vec3 Pv = (uView * vec4(P, 1.0)).xyz;\n"
        "    vec3 Rv = normalize(mat3(uView) * R);\n"
        "    vec3 h = ssrMarch(Pv + mat3(uView) * N * (0.02 + 0.002 * abs(Pv.z)), Rv, ign(gl_FragCoord.xy * 0.731 + uFrame * 2.3));\n"
        "    vec3 refl = env; float conf = h.z;\n"
        "    if (conf > 0.0) refl = mix(env, textureLod(uScene, h.xy, 0.0).rgb, conf);\n"
        "#ifdef G3D_SSR_RT\n"
        "    if (conf < 0.99) {\n"                                                  /* off screen or hidden: a real ray */
        "        vec3 envM = textureLod(uPrefilter, R, rough * (uPrefilterMips - 1.0)).rgb * uIBLIntensity;\n"
        "        vec3 rc = rtReflect(P, N, R, envM, 600.0, rough < 0.25);\n"
        "        refl = mix(rc, refl, conf);\n"
        "    }\n"
        "#endif\n"
        "    vec3 scene = texture(uScene, vUV).rgb;\n"
        "    float fade = 1.0 - smoothstep(uMaxRough * 0.65, uMaxRough, rough);\n"
        "    vec3 add = (refl - env) * w * fade;\n"
        "    add = max(scene + add, vec3(0.0)) - scene;\n"                          /* never below black (grey weight vs tinted metal) */
        "    F = vec4(add, 0.0);\n"
        /* G3D_SSR_DEBUG: 1 weight (red) and roughness (green), 2 screen hit confidence, 3 what is added (x4) */
        "    if (uDebug == 1) F = vec4(w, rough, 0.0, 1.0); else if (uDebug == 2) F = vec4(conf, 0.0, 0.0, 1.0); else if (uDebug == 3) F = vec4(add * 4.0, 1.0);\n"
        "}\n";
    size_t n = sizeof(cab_rt) + sizeof(comun) + sizeof(g3d_rt_reflejo) + sizeof(G3D_CLOUD_GLSL) + sizeof(cuerpo) + 16;
    char *f = (char *)malloc(n);
    if (!f) return NULL;
    strcpy(f, rt ? cab_rt : cab_ssr); strcat(f, comun);
    if (rt) { strcat(f, G3D_CLOUD_GLSL); strcat(f, g3d_rt_reflejo); }
    strcat(f, cuerpo);
    return f;
}
/* GPU skinning of entities: the same shaders with the rest mesh deformed by the model's bones
   (attributes 7 = bones, 8 = weights; uBones = model->joint_matrix; uSkinOffset = the model's recentering). The fragment is
   the usual one: the variant only changes where position and normal come from. */
#define G3D_SKIN_STR_(x) #x
#define G3D_SKIN_STR(x) G3D_SKIN_STR_(x)
#define G3D_SKIN_GLSL \
    "layout(location = 7) in vec4 joints;\n" \
    "layout(location = 8) in vec4 weights;\n" \
    "uniform mat4 uBones[" G3D_SKIN_STR(G3D_SKIN_MAX_BONES) "];\n" \
    "uniform vec3 uSkinOffset;\n" \
    "uniform int uBoneCount;\n" \
    "mat4 skinMatrix() {\n" \
    "    float ws = weights.x + weights.y + weights.z + weights.w;\n" \
    "    if (ws < 1e-5) return mat4(1.0);\n" \
    "    ivec4 ji = clamp(ivec4(joints + 0.5), ivec4(0), ivec4(uBoneCount - 1));\n" \
    "    return (weights.x * uBones[ji.x] + weights.y * uBones[ji.y] + weights.z * uBones[ji.z] + weights.w * uBones[ji.w]) / ws;\n" \
    "}\n"
static const char *g3d_shader_phong_skin_vert =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec3 normal;\n"
    "layout(location = 2) in vec2 texcoord;\n"
    G3D_SKIN_GLSL
    "uniform mat4 uModel;\n"
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "uniform mat3 uNormalMatrix;\n"
    "out VS_OUT {\n"
    "    vec3 position;\n"
    "    vec3 normal;\n"
    "    vec2 texcoord;\n"
    "    vec2 lmcoord;\n"
    "} vs_out;\n"
    "void main() {\n"
    "    mat4 sm = skinMatrix();\n"
    "    vec4 wp = uModel * vec4((sm * vec4(position, 1.0)).xyz + uSkinOffset, 1.0);\n"
    "    gl_Position = uProjection * uView * wp;\n"
    "    vs_out.position = wp.xyz;\n"
    "    vs_out.normal = normalize(uNormalMatrix * (mat3(sm) * normal));\n"
    "    vs_out.texcoord = texcoord;\n"
    "    vs_out.lmcoord = vec2(0.0);\n"
    "}\n";
static const char *g3d_shader_shadow_skin_vert =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    G3D_SKIN_GLSL
    "uniform mat4 uLightSpaceMatrix;\n"
    "uniform mat4 uModel;\n"
    "void main() {\n"
    "    vec3 p = (skinMatrix() * vec4(position, 1.0)).xyz + uSkinOffset;\n"
    "    gl_Position = uLightSpaceMatrix * uModel * vec4(p, 1.0);\n"
    "}\n";
/* the ray traced variant for skinned meshes deformed on the GPU (their BLAS is refitted by libmod_3d_rt.c from the CPU) */
G3DShaderProgram *g3d_shader_load_skinned_phong_rt(int refl) { return phong_rt_con(g3d_shader_phong_skin_vert, refl); }
G3DShaderProgram *g3d_shader_load_skinned(G3DShaderType type) {
    switch (type) {
    case G3D_SHADER_PHONG:  return g3d_shader_create(g3d_shader_phong_skin_vert, g3d_shader_phong_frag_gl33);
    case G3D_SHADER_SHADOW: return g3d_shader_create(g3d_shader_shadow_skin_vert, g3d_shader_shadow_frag_gl33);
    default: return NULL;
    }
}

G3DShaderProgram *g3d_shader_load_builtin(G3DShaderType type) {
    switch (type) {
    case G3D_SHADER_PHONG:
        return g3d_shader_create(g3d_shader_phong_vert_gl33,
                                 g3d_shader_phong_frag_gl33);
    case G3D_SHADER_SHADOW:
        return g3d_shader_create(g3d_shader_shadow_vert_gl33,
                                 g3d_shader_shadow_frag_gl33);
    default:
        return NULL;
    }
}
