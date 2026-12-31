/*
 * libmod_3d_instance.c - GPU instancing for open-world vegetation/props
 */

#include "libmod_3d_instance.h"
#include "libmod_3d_log.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_mesh.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_light.h"
#include "libmod_3d_terrain.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_math.h"
#include "libmod_3d_occlusion.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#define MAX_GROUPS 256

/* Wind of the trees, by levels: the trunk bends with the height squared, gusts cross the forest (phase by position along
   the wind), the branches move more the farther from the trunk, the leaves flutter (alpha-cut groups). uWindV = global
   direction (unit) and strength (G3D_WEATHER_WIND), uWind = how much this species moves (0 = rock). Same code in the
   shadow shaders: the shadow does not come off the tree. A few sines per vertex. */
static void set_wind_v(G3DShaderProgram *sp);
#define INST_WIND_GLSL \
    "uniform vec4 uWindV;\n" \
    "uniform float uLeaf;\n" \
    "vec3 g3dTreeWind(vec3 wp, vec3 base, float k, float t) {\n" \
    "    if (k <= 0.0) return wp;\n" \
    "    vec2 d = uWindV.xy; float s = uWindV.z * k;\n" \
    "    float h = max(wp.y - base.y, 0.0);\n" \
    "    float ph = dot(base.xz, d) * 0.035;\n" \
    "    float gust = 0.55 + 0.3 * sin(t * 0.9 - ph) + 0.15 * sin(t * 2.3 - ph * 2.1 + base.x * 0.13);\n" \
    "    float bend = s * gust * h * h * 0.006;\n" \
    "    float sw = s * h * 0.012 * sin(t * 1.7 + base.x * 0.31 + base.z * 0.17);\n" \
    "    vec2 off = d * (bend + sw);\n" \
    "    float r = length(wp.xz - base.xz);\n" \
    "    vec3 q = wp * 0.45;\n" \
    "    float br = s * min(r, 6.0) * 0.035 * sin(t * 3.1 + q.x + q.y * 0.7 + q.z);\n" \
    "    off += vec2(-d.y, d.x) * br * 0.6 + d * br;\n" \
    "    float fl = uLeaf * s * 0.025 * sin(t * 11.0 + dot(wp, vec3(2.7, 3.1, 1.9)));\n" \
    "    return wp + vec3(off.x + fl * 0.7, fl - dot(off, off) / (2.0 * max(h, 1.0)), off.y - fl * 0.5);\n" \
    "}\n"

/* Instanced Phong-ish shader: per-instance model matrix in attribs 3..6,
   directional + ambient light, optional wind sway by object height. */
static const char *inst_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 position;\n"
    "layout(location=1) in vec3 normal;\n"
    "layout(location=2) in vec2 texcoord;\n"
    "layout(location=3) in vec4 iM0;\n"
    "layout(location=4) in vec4 iM1;\n"
    "layout(location=5) in vec4 iM2;\n"
    "layout(location=6) in vec4 iM3;\n"
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "uniform float uTime;\n"
    "uniform float uWind;\n"
    INST_WIND_GLSL
    "out vec3 vN;\n"
    "out vec2 vUV;\n"
    "out vec3 vWP;\n"
    "void main() {\n"
    "    mat4 M = mat4(iM0, iM1, iM2, iM3);\n"
    "    vec4 wp = M * vec4(position, 1.0);\n"
    "    wp.xyz = g3dTreeWind(wp.xyz, iM3.xyz, uWind, uTime);\n"
    "    gl_Position = uProjection * uView * wp;\n"
    "    vN = normalize(mat3(M) * normal);\n"
    "    vUV = texcoord;\n"
    "    vWP = wp.xyz;\n"
    "}\n";

static const char *inst_frag =
    "#version 330 core\n"
    "in vec3 vN;\n"
    "in vec2 vUV;\n"
    "in vec3 vWP;\n"
    "uniform sampler2D uTex;\n"
    "uniform int uHasTex;\n"
    "uniform vec3 uLightDir;\n"
    "uniform vec3 uLightColor;\n"
    "uniform vec3 uAmbient;\n"
    "uniform sampler2D uShadowMap;\n"
    "uniform mat4 uLightSpace;\n"
    "uniform mat4 uLightSpace2;\n"
    "uniform int uHasShadow;\n"
    "uniform int uAlphaCut;\n"       /* 1 = alpha-test (foliage); 0 = solid (creatures) */
    "uniform float uSnow;\n"         /* settled snow (G3D_WEATHER_SNOW), only on those without a skeleton */
    "uniform vec3  uCamPos;\n"
    "uniform int   uFogEnabled;\n"   /* the same distance fog as the rest of the scene */
    "uniform vec3  uFogColor;\n"
    "uniform float uFogStart;\n"
    "uniform float uFogEnd;\n"
    "out vec4 FragColor;\n"
    "float pcfA(vec2 uv, float cur, float bias) {\n"
    "    float sh = 0.0;\n"
    "    vec2 ts = 1.0 / vec2(textureSize(uShadowMap, 0));\n"
    "    for (int x = -1; x <= 1; x++)\n"
    "      for (int y = -1; y <= 1; y++)\n"
    "        sh += cur - bias > texture(uShadowMap, uv + vec2(x,y)*ts).r ? 1.0 : 0.0;\n"
    "    return sh / 9.0;\n"
    "}\n"
    "float shadowAt() {\n"                       /* two cascades in an atlas, like the main shader */
    "    if (uHasShadow == 0) return 0.0;\n"
    "    vec4 l1 = uLightSpace * vec4(vWP, 1.0);\n"
    "    vec3 n = l1.xyz / l1.w * 0.5 + 0.5;\n"
    "    float en = max(abs(n.x - 0.5), abs(n.y - 0.5)) * 2.0;\n"
    "    float sN = 0.0;\n"
    "    if (en < 0.97 && n.z <= 1.0) sN = pcfA(vec2(n.x * (2.0/3.0), n.y), n.z, 0.003);\n"
    "    if (en < 0.80) return sN;\n"
    "    vec4 l2 = uLightSpace2 * vec4(vWP, 1.0);\n"
    "    vec3 f = l2.xyz / l2.w * 0.5 + 0.5;\n"
    "    float ef = max(abs(f.x - 0.5), abs(f.y - 0.5)) * 2.0;\n"
    "    float sF = 0.0;\n"
    "    if (ef < 0.97 && f.z <= 1.0) sF = pcfA(vec2(2.0/3.0 + f.x / 3.0, f.y * 0.5), f.z, 0.0024);\n"
    "    sF *= 1.0 - smoothstep(0.78, 0.96, ef);\n"
    "    return mix(sN, sF, smoothstep(0.80, 0.96, en));\n"
    "}\n"
    "void main() {\n"
    "    vec3 albedo = uHasTex == 1 ? texture(uTex, vUV).rgb : vec3(0.4, 0.6, 0.3);\n"
    "    if (uAlphaCut == 1 && uHasTex == 1 && texture(uTex, vUV).a < 0.5) discard;\n"  /* alpha-cut leaves only */
    "    if (uSnow > 0.001) { float up = smoothstep(0.25, 0.85, normalize(vN).y);\n"
    "        float n = fract(sin(dot(floor(vWP.xz * 1.7), vec2(12.9898, 78.233))) * 43758.5453);\n"
    "        albedo = mix(albedo, vec3(0.86, 0.89, 0.95), up * clamp(uSnow * 1.3 - n * 0.35, 0.0, 1.0)); }\n"
    /* Both faces lit: a leaf, a blade of grass or a fern frond is a sheet seen from either side, and with the normal
       of the other face it came out black whenever it turned its back to the sun. */
    "    vec3 n = normalize(vN);\n"
    "    if (!gl_FrontFacing) n = -n;\n"
    "    vec3 L = normalize(-uLightDir);\n"
    "    float d = max(dot(n, L), 0.0);\n"
    "    float sh = shadowAt();\n"
    "    float lit = 1.0 - sh * 0.7;\n"
    "    vec3 col = albedo * (uAmbient * (0.8 + 0.2 * n.y) + uLightColor * d * lit);\n"
    /* Foliage is thin: the sun also comes THROUGH it -- the glow of leaves seen against the light, warmer and more
       saturated than the lit face. Only for the alpha-cut kinds (plants), not rocks or creatures. */
    "    if (uAlphaCut == 1) {\n"
    "        vec3 V = normalize(uCamPos - vWP);\n"
    "        float back = max(dot(-n, L), 0.0);\n"
    "        float toward = pow(max(dot(-V, L), 0.0), 4.0);\n"
    "        col += albedo * albedo * 2.2 * uLightColor * (0.25 * back + 0.9 * toward) * lit;\n"
    "    }\n"
    "    if (uFogEnabled != 0) {\n"
    "        float t = clamp((distance(uCamPos, vWP) - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);\n"
    "        col = mix(col, uFogColor, t);\n"
    "    }\n"
    "    FragColor = vec4(col, 1.0);\n"
    "}\n";

/* Depth-only instanced shader for the shadow pass (same wind sway). */
static const char *inst_depth_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 position;\n"
    "layout(location=3) in vec4 iM0;\n"
    "layout(location=4) in vec4 iM1;\n"
    "layout(location=5) in vec4 iM2;\n"
    "layout(location=6) in vec4 iM3;\n"
    "uniform mat4 uLightSpace;\n"
    "uniform float uTime;\n"
    "uniform float uWind;\n"
    INST_WIND_GLSL
    "void main() {\n"
    "    mat4 M = mat4(iM0, iM1, iM2, iM3);\n"
    "    vec4 wp = M * vec4(position, 1.0);\n"
    "    wp.xyz = g3dTreeWind(wp.xyz, iM3.xyz, uWind, uTime);\n"
    "    gl_Position = uLightSpace * wp;\n"
    "}\n";
static const char *inst_depth_frag =
    "#version 330 core\n"
    "void main() {}\n";

/* ---- GPU-skinned instanced shaders (bind pose + per-vertex joints/weights,
   per-instance matrix in 3..6, bone matrices in uBones). Reuses inst_frag. ---- */
/* PS5's GL caps a vertex shader at 1024 default-uniform components (256 vec4);
   uBones is mat4[N] = 4N vec4, so it must stay well under that there. */
#if defined(__PROSPERO__) || defined(G3D_PS5_SHADERS)
#define INST_MAX_BONES 60
#else
#define INST_MAX_BONES 100
#endif
#ifndef G3D_STR
#define G3D_STR_(x) #x
#define G3D_STR(x) G3D_STR_(x)
#endif
static const char *inst_skin_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 position;\n"
    "layout(location=1) in vec3 normal;\n"
    "layout(location=2) in vec2 texcoord;\n"
    "layout(location=3) in vec4 iM0;\n"
    "layout(location=4) in vec4 iM1;\n"
    "layout(location=5) in vec4 iM2;\n"
    "layout(location=6) in vec4 iM3;\n"
    "layout(location=7) in vec4 joints;\n"
    "layout(location=8) in vec4 weights;\n"
    "uniform mat4 uView; uniform mat4 uProjection;\n"
    "uniform mat4 uBones[" G3D_STR(INST_MAX_BONES) "]; uniform vec3 uSkinOffset; uniform int uBoneCount;\n"
    "out vec3 vN; out vec2 vUV; out vec3 vWP;\n"
    "void main(){\n"
    "  mat4 M = mat4(iM0,iM1,iM2,iM3);\n"
    "  float ws = weights.x+weights.y+weights.z+weights.w;\n"
    "  ivec4 ji = clamp(ivec4(joints), ivec4(0), ivec4(uBoneCount-1));\n"   /* avoid garbage bones */
    "  mat4 sm;\n"
    "  if (ws < 1e-5) sm = mat4(1.0);\n"
    "  else sm = weights.x*uBones[ji.x] + weights.y*uBones[ji.y]\n"
    "          + weights.z*uBones[ji.z] + weights.w*uBones[ji.w];\n"
    "  vec3 sp = (sm * vec4(position,1.0)).xyz + uSkinOffset;\n"
    "  vec4 wp = M * vec4(sp, 1.0);\n"
    "  gl_Position = uProjection * uView * wp;\n"
    "  vN = normalize(mat3(M) * mat3(sm) * normal);\n"
    "  vUV = texcoord; vWP = wp.xyz;\n"
    "}\n";
static const char *inst_skin_depth_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 position;\n"
    "layout(location=3) in vec4 iM0;\n"
    "layout(location=4) in vec4 iM1;\n"
    "layout(location=5) in vec4 iM2;\n"
    "layout(location=6) in vec4 iM3;\n"
    "layout(location=7) in vec4 joints;\n"
    "layout(location=8) in vec4 weights;\n"
    "uniform mat4 uLightSpace;\n"
    "uniform mat4 uBones[" G3D_STR(INST_MAX_BONES) "]; uniform vec3 uSkinOffset; uniform int uBoneCount;\n"
    "void main(){\n"
    "  mat4 M = mat4(iM0,iM1,iM2,iM3);\n"
    "  float ws = weights.x+weights.y+weights.z+weights.w;\n"
    "  ivec4 ji = clamp(ivec4(joints), ivec4(0), ivec4(uBoneCount-1));\n"
    "  mat4 sm;\n"
    "  if (ws < 1e-5) sm = mat4(1.0);\n"
    "  else sm = weights.x*uBones[ji.x] + weights.y*uBones[ji.y]\n"
    "          + weights.z*uBones[ji.z] + weights.w*uBones[ji.w];\n"
    "  vec3 sp = (sm * vec4(position,1.0)).xyz + uSkinOffset;\n"
    "  gl_Position = uLightSpace * (M * vec4(sp,1.0));\n"
    "}\n";

typedef struct {
    int active;
    G3DMesh *mesh;
    unsigned int tex;       /* gl handle, 0 = none */
    float *mats;            /* count*16 instance model matrices */
    int count, cap;
    float wind;
    float lod_dist;           /* G3D_INSTANCES_SET_LOD: simplified mesh from here on (0 = the global one of G3D_SET_LOD) */
    float max_dist;
    float shadow_dist;        /* G3D_INSTANCES_SET_SHADOW: casts only this close to the camera; 0 = never; <0 = as max_dist */
    rhi_geometry *vao; rhi_buffer *inst_vbo;       /* camera pass: geometria + matrices visibles */
    rhi_geometry *vao_shadow; rhi_buffer *all_vbo; /* shadow pass: geometry + ALL matrices */
    int gpu_cap;            /* allocated visible VBO capacity (matrices) */
    int all_uploaded;       /* matrices currently in all_vbo */
    int dirty;              /* mats changed since last all_vbo upload */
    float *visible;         /* temp visible matrices, cap*16 */
    int alpha_cut;          /* 1 = alpha-test discard (foliage); 0 = solid */
    int cutout_tex;         /* its texture really has holes (>= 5 % of texels under half alpha): leaves, not a barrel */
    /* GPU skinning */
    int skinned;            /* 1 = skin on the GPU using skin_model's bones */
    G3DModel *skin_model;   /* bone matrix source (whole model, shared submeshes) */
    rhi_buffer *skin_vbo;   /* bind pose + normal + uv + joints + weights (interleaved) */
    /* Automatic LOD: an auto-decimated static mesh drawn for far instances */
    G3DMesh *lod_mesh;
    rhi_geometry *lod_vao; rhi_buffer *lod_inst_vbo;
    int lod_gpu_cap;
    float *lod_visible;     /* far matrices this frame */
    int vis_count, visf_count;   /* what survived culling this frame */
    /* SPATIAL GRID. Without it ALL the instances are walked every frame even if
       none is visible: with 3585 palm trees of 31 pieces that was 111,000
       iterations per frame, and as many in the shadow pass. Grouped in cells, a
       whole cell is discarded with one test and the cost depends on what is
       visible, as it should. */
    int   *cells;        /* instance indices, sorted by cell */
    int   *cell_start;   /* cside*cside + 1 */
    float *cell_y;       /* 2 per cell: minimum and maximum y */
    float  cmin[2], ccell;
    float  cscale;       /* largest scale of its instances (pads the cells' boxes) */
    int    cside;
    int    grid_dirty;
    /* All the pieces of the same model (trunk, leaves...) are IN THE SAME PLACE,
       so culling them separately does the same work 31 times. With this, pieces
       2..N reuse what the first one computed. -1 = this group culls itself. */
    int cull_src;
    /* Culled SHADOW PASS: only the instances inside the cascade, and the far ones
       with the low-poly mesh. They used to be drawn ALL with the full mesh in
       each cascade: 1877 trees of 125,000 triangles = 470 million triangles per
       frame just for shadows. */
    float *sh_near, *sh_far, *sh_ffar; int sh_cap;
    /* one set of buffers per cascade: filling the same one twice in a frame forces Vulkan to allocate new memory
       (the GPU still reads the previous copy): ~150 us per draw, 5-6 ms in a forest */
    rhi_geometry *vao_sh[2], *vao_shf[2], *vao_shff[2]; rhi_buffer *sh_vbo[2], *shf_vbo[2], *shff_vbo[2];
    G3DMesh *sh_lod;          /* only for far shadows: much coarser than lod_mesh (it is ours: freed here) */
    /* GPU-DRIVEN PATH (static groups, where rhi_gpu_driven): a compute pass culls the instances and picks their LOD, the
       draws are indirect. The CPU no longer walks the instances: its cost no longer depends on how many there are. */
    rhi_buffer *gd_mats;      /* all the matrices (SSBO, read by the culling and by the vertex shader) */
    rhi_buffer *gd_refs;      /* visible lists: 3 passes x 3 lists x gd_cap entries vec4(index, fade lo, fade hi, 0) */
    int gd_cap, gd_np, gd_dirty;
    int gd_off;               /* master: its first command inside each pass of g_gd_args (gd_np pieces x 3 lists) */
    int gd_master, gd_piece;  /* this frame: group whose lists this one draws (itself or the one it shares culling with; 0 = none: groups start at 1), index among its pieces */
    float gd_c[3], gd_r;      /* master: bounding sphere (mesh space) of all its pieces */
    float gd_shmax;           /* master: farthest any of its pieces casts a shadow (0 = none casts) */
    int gd_lod, gd_shlod;     /* master: some piece has a low-poly mesh / a shadow-only one */
    rhi_geometry *gd_geo[2], *gd_geo_sh[3]; int gd_geo_src;   /* this piece's meshes over the lists of group gd_geo_src (0 = none yet) */
    /* IMPOSTOR (master only): the whole model (all its pieces) baked from 8 directions around it, color and normal,
       drawn as one camera-facing quad per far instance (camera list 2). 0 = not baked yet, 1 = ready, -1 = failed. */
    rhi_texture *imp_tex;     /* RGBA8 array: layers 0-7 albedo + coverage, 8-15 normal (model space) + foliage flag */
    rhi_geometry *imp_geo;
    int imp_state;
} Group;

static struct {
    int initialized;
    G3DShaderProgram *shader;
    G3DShaderProgram *depth_shader;
    G3DShaderProgram *skin_shader;
    G3DShaderProgram *skin_depth_shader;
    Group g[MAX_GROUPS];
} g_inst = {0};

/* Global automatic-LOD distance: beyond it an instance is drawn with the group's
   auto-generated low-poly (and un-skinned) mesh. 0 = LOD off. The game just sets
   this once; the engine LODs every instanced object with no per-object code. */
static float g_lod_dist = 0.0f;
void g3d_instances_set_lod_distance(float d) { g_lod_dist = (d > 0.0f) ? d : 0.0f; }
float g3d_instances_get_lod_distance(void) { return g_lod_dist; }
/* LOD by size on screen: an instance switches to the simplified mesh once its bounding sphere covers less than this
   fraction of the screen height (0 = off). A 1 m weed drops its detail a few metres away, a 10 m tree tens of metres
   away; with only a distance both switched at the same place, and small dense meshes were drawn whole at a few
   pixels. G3D_SET_LOD still caps it; a group's own G3D_INSTANCES_SET_LOD replaces it. */
static float g_lod_screen = 0.0f;
/* Shadows take the simplified mesh from this distance (0 = as the camera, G3D_SET_LOD or 60 m). A shadow loses the
   fine detail anyway (texel size, filtering), and the dense meshes of vegetation were most of the shadow pass: in the
   river scene the near cascade went 2.6 -> 0.3 ms with them simplified. */
static float g_shadow_lod = 0.0f;
void g3d_instances_set_shadow_lod(float dist) { g_shadow_lod = dist > 0.0f ? dist : 0.0f; }
void g3d_instances_set_lod_screen(float fraction) { g_lod_screen = fraction > 0.0f ? fraction : 0.0f; }
float g3d_instances_get_lod_screen(void) { return g_lod_screen; }
/* IMPOSTORS: beyond the distance where a model's bounding sphere covers less than this fraction of the screen height,
   each instance is one quad with the model baked from 8 sides (0 = off). Only on the GPU-driven path. */
static float g_imp_screen = 0.0f;
void g3d_instances_set_impostor_screen(float fraction) { g_imp_screen = fraction > 0.0f ? fraction : 0.0f; }
float g3d_instances_get_impostor_screen(void) { return g_imp_screen; }
/* switch distance per unit of world radius: d = r * k */
static float lod_screen_k(const G3DCamera *cam) {
    if (g_lod_screen <= 0.0f || !cam) return 0.0f;
    float th = tanf(0.5f * (cam->fov > 1.0f ? cam->fov : 60.0f) * 3.14159265f / 180.0f);
    return 2.0f / (g_lod_screen * 2.0f * th);   /* diameter 2r covers frac * (2 d tan) */
}

/* Vulkan: the visible instances are rewritten whole every frame. With update, the backend first copied the whole old
   buffer (to keep what is not written) reading from mapped GPU memory, very slow to read from the CPU: several ms in a
   forest. Respecify swaps it for the other copy without keeping anything. */
static int inst_orphan(void) { return rhi_backend_current() == RHI_BACKEND_VULKAN; }

static int inst_init(void) {
    if (g_inst.initialized) return 1;
#ifndef VITA
    g_inst.shader = g3d_shader_create(inst_vert, inst_frag);
    if (!g_inst.shader) { g3d_log(G3D_LOG_ERROR, "instance shader failed\n"); return 0; }
    g_inst.depth_shader = g3d_shader_create(inst_depth_vert, inst_depth_frag);
    if (!g_inst.depth_shader) { g3d_log(G3D_LOG_ERROR, "instance depth shader failed\n"); return 0; }
    g_inst.skin_shader = g3d_shader_create(inst_skin_vert, inst_frag);
    if (!g_inst.skin_shader) { g3d_log(G3D_LOG_ERROR, "instance skin shader failed\n"); return 0; }
    g_inst.skin_depth_shader = g3d_shader_create(inst_skin_depth_vert, inst_depth_frag);
    if (!g_inst.skin_depth_shader) { g3d_log(G3D_LOG_ERROR, "instance skin depth shader failed\n"); return 0; }
#endif
    g_inst.initialized = 1;
    return 1;
}

#ifndef VITA
/* Layouts: G3DVertex mesh (attribs 0-2, 32 bytes), per-instance matrices (attribs 3-6, 64 bytes, divisor 1) and the
   interleaved skinning mesh (pos, normal, uv, joints, weights: attribs 0,1,2,7,8, 64 bytes). */
static const rhi_vertex_layout LAY_MESH = { 32, 3, {
    { 0, 3, RHI_ATTR_FLOAT, 0, 0 }, { 1, 3, RHI_ATTR_FLOAT, 0, 12 }, { 2, 2, RHI_ATTR_FLOAT, 0, 24 } }, 0 };
static const rhi_vertex_layout LAY_MESH_POS = { 32, 1, { { 0, 3, RHI_ATTR_FLOAT, 0, 0 } }, 0 };
static const rhi_vertex_layout LAY_INST = { 64, 4, {
    { 3, 4, RHI_ATTR_FLOAT, 0, 0 }, { 4, 4, RHI_ATTR_FLOAT, 0, 16 }, { 5, 4, RHI_ATTR_FLOAT, 0, 32 }, { 6, 4, RHI_ATTR_FLOAT, 0, 48 } }, 1 };
static const rhi_vertex_layout LAY_SKIN = { 64, 5, {
    { 0, 3, RHI_ATTR_FLOAT, 0, 0 }, { 1, 3, RHI_ATTR_FLOAT, 0, 12 }, { 2, 2, RHI_ATTR_FLOAT, 0, 24 },
    { 7, 4, RHI_ATTR_FLOAT, 0, 32 }, { 8, 4, RHI_ATTR_FLOAT, 0, 48 } }, 0 };
static const rhi_vertex_layout LAY_SKIN_SHADOW = { 64, 3, {
    { 0, 3, RHI_ATTR_FLOAT, 0, 0 }, { 7, 4, RHI_ATTR_FLOAT, 0, 32 }, { 8, 4, RHI_ATTR_FLOAT, 0, 48 } }, 0 };

static rhi_geometry *inst_geometry(const rhi_vertex_layout *mesh_layout, rhi_buffer *mesh_vb, rhi_buffer *inst_vb, rhi_buffer *ib) {
    rhi_vertex_layout l[2] = { *mesh_layout, LAY_INST };
    rhi_buffer *v[2] = { mesh_vb, inst_vb };
    return rhi_geometry_create_multi(l, v, 2, ib, RHI_INDEX_U32);
}

/* Build the group VAO: mesh vertex buffer (attribs 0-2) + per-instance matrix
   buffer (attribs 3-6, divisor 1) + mesh index buffer. */
static void build_vao(Group *gr) {
    gr->inst_vbo = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, 0, NULL);
    gr->vao = inst_geometry(&LAY_MESH, gr->mesh->rhi_vb, gr->inst_vbo, gr->mesh->rhi_ib);
    /* Shadow VAO: same mesh + ALL instance matrices buffer */
    gr->all_vbo = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, 0, NULL);
    gr->vao_shadow = inst_geometry(&LAY_MESH_POS, gr->mesh->rhi_vb, gr->all_vbo, gr->mesh->rhi_ib);
}

/* Build a GPU-skinning group VAO: bind pose + normal + uv + joints + weights
   interleaved in skin_vbo (attribs 0,1,2,7,8), per-instance matrix (3..6), the
   mesh index buffer. The vertex shader skins from uBones. */
static void build_vao_skinned(Group *gr) {
    G3DMesh *m = gr->mesh;
    uint32_t vc = m->vertex_count;
    float *buf = (float *)malloc((size_t)vc * 16 * sizeof(float));
    for (uint32_t v = 0; v < vc; v++) {
        float *o = &buf[v * 16];
        o[0]=m->bind_pos[v*3+0]; o[1]=m->bind_pos[v*3+1]; o[2]=m->bind_pos[v*3+2];
        o[3]=m->bind_nrm[v*3+0]; o[4]=m->bind_nrm[v*3+1]; o[5]=m->bind_nrm[v*3+2];
        o[6]=m->vertices[v].texcoord[0]; o[7]=m->vertices[v].texcoord[1];
        o[8]=(float)m->vjoints[v*4+0]; o[9]=(float)m->vjoints[v*4+1];
        o[10]=(float)m->vjoints[v*4+2]; o[11]=(float)m->vjoints[v*4+3];
        o[12]=m->vweights[v*4+0]; o[13]=m->vweights[v*4+1];
        o[14]=m->vweights[v*4+2]; o[15]=m->vweights[v*4+3];
    }
    gr->skin_vbo = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, (size_t)vc * 16 * sizeof(float), buf);
    free(buf);

    /* camera VAO */
    gr->inst_vbo = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, 0, NULL);
    gr->vao = inst_geometry(&LAY_SKIN, gr->skin_vbo, gr->inst_vbo, m->rhi_ib);
    /* shadow VAO (pos + joints + weights + all-instance matrices) */
    gr->all_vbo = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, 0, NULL);
    gr->vao_shadow = inst_geometry(&LAY_SKIN_SHADOW, gr->skin_vbo, gr->all_vbo, m->rhi_ib);
}

/* Does the texture really cut holes? Only then is the mesh pruned as foliage (alpha_cut is on by default, so it says
   nothing): a solid with many islands (a scanned rock) would get holes. No CPU pixels = unknown = no. */
static int tex_has_cutout(const G3DTexture *t) {
    if (!t || !t->data || t->channels != 4 || !t->width || !t->height) return 0;
    size_t n = (size_t)t->width * t->height, step = n / 4096 + 1, holes = 0, seen = 0;
    for (size_t i = 0; i < n; i += step, seen++) if (t->data[i * 4 + 3] < 128) holes++;
    return seen && holes * 20 >= seen;
}
/* Fraction of the leaves pruning keeps for about `tris` triangles: a budget, not a ratio (a 260k-triangle tree and a
   6k fern both end up cheap). Never more than half, never under `floor_` (the kept leaves grow as 1/keep^0.42: x2.9 at 8 %, x4.4 at 3 %; the camera
   sees that, the far shadow does not). */
static float prune_keep(const G3DMesh *m, float tris, float floor_) {
    float k = tris / (float)(m->index_count / 3 + 1);
    return k > 0.5f ? 0.5f : (k < floor_ ? floor_ : k);
}
/* Auto-generate the group's low-poly LOD: a decimated STATIC copy of the mesh
   (bind pose for skinned groups) + its own VAO. Far instances draw this. */
static void group_build_lod(Group *gr) {
    if (!gr->mesh || gr->mesh->vertex_count < 24) return;   /* too small to bother */
    /* foliage is thinned (leaves kept whole), solids are clustered */
    gr->lod_mesh = gr->alpha_cut && gr->cutout_tex && !gr->skinned ? g3d_mesh_prune(gr->mesh, prune_keep(gr->mesh, 4000.0f, 0.08f), 1u) : NULL;
    int pruned = gr->lod_mesh != NULL;
    if (!gr->lod_mesh) gr->lod_mesh = g3d_mesh_simplify(gr->mesh, 12);   /* solids, and alpha-cut meshes that are not leaves */
    if (gr->lod_mesh) g3d_log(G3D_LOG_DEBUG, "instances: LOD %s %u -> %u triangles\n", pruned ? "pruned (foliage)" : "clustered",
                              gr->mesh->index_count / 3, gr->lod_mesh->index_count / 3);
    if (!gr->lod_mesh) return;
    gr->lod_visible = (float *)malloc((size_t)gr->cap * 16 * sizeof(float));
    gr->lod_inst_vbo = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, 0, NULL);
    gr->lod_vao = inst_geometry(&LAY_MESH, gr->lod_mesh->rhi_vb, gr->lod_inst_vbo, gr->lod_mesh->rhi_ib);
}

/* the coarsest mesh, only for far shadows */
static G3DMesh *group_shadow_lod_mesh(Group *gr) {
    G3DMesh *m = gr->alpha_cut && gr->cutout_tex && !gr->skinned ? g3d_mesh_prune(gr->mesh, prune_keep(gr->mesh, 1500.0f, 0.03f), 2u) : NULL;
    return m ? m : g3d_mesh_simplify(gr->mesh, 5);
}

/* Frees everything of the group on the GPU (the meshes, which the geometries hang from, are not its own). */
static void gd_free(Group *gr);
static void group_free_gpu(Group *gr) {
    gd_free(gr);
    rhi_geometry_destroy(gr->vao);        gr->vao = NULL;
    rhi_geometry_destroy(gr->vao_shadow); gr->vao_shadow = NULL;
    for (int c = 0; c < 2; c++) {
        rhi_geometry_destroy(gr->vao_sh[c]);   gr->vao_sh[c] = NULL;
        rhi_geometry_destroy(gr->vao_shf[c]);  gr->vao_shf[c] = NULL;
        rhi_geometry_destroy(gr->vao_shff[c]); gr->vao_shff[c] = NULL;
        rhi_buffer_destroy(gr->sh_vbo[c]);     gr->sh_vbo[c] = NULL;
        rhi_buffer_destroy(gr->shf_vbo[c]);    gr->shf_vbo[c] = NULL;
        rhi_buffer_destroy(gr->shff_vbo[c]);   gr->shff_vbo[c] = NULL;
    }
    rhi_geometry_destroy(gr->lod_vao);    gr->lod_vao = NULL;
    rhi_buffer_destroy(gr->inst_vbo);     gr->inst_vbo = NULL;
    rhi_buffer_destroy(gr->all_vbo);      gr->all_vbo = NULL;
    rhi_buffer_destroy(gr->skin_vbo);     gr->skin_vbo = NULL;
    rhi_buffer_destroy(gr->lod_inst_vbo); gr->lod_inst_vbo = NULL;
    if (gr->sh_lod) { g3d_mesh_free(gr->sh_lod); gr->sh_lod = NULL; }
    free(gr->sh_near); free(gr->sh_far); free(gr->sh_ffar); gr->sh_near = gr->sh_far = gr->sh_ffar = NULL; gr->sh_cap = 0;
    gr->gpu_cap = gr->lod_gpu_cap = 0; gr->all_uploaded = 0;
}

/* ============================ GPU-driven path ============================
   Per group and pass (camera, each shadow cascade) one compute thread per instance: frustum (or cascade window) and
   distance test, then the LOD: its index goes into the list of its mesh with an atomic counter, which is the instance
   count of an indirect draw. Near the LOD distance an instance goes into BOTH lists with complementary dither ranges
   (crossfade without popping), and it also fades out before the draw distance. The pieces of a model (trunk, leaves...)
   draw from the lists of the first one: one culling per model, as the CPU path did with g3d_instances_share_cull. */
static const char *gd_cull_comp =
    "#version 430 core\n"
    "layout(local_size_x = 64) in;\n"
    "layout(std430, binding = 0) readonly buffer InstMats { mat4 mats[]; };\n"
    "layout(std430, binding = 1) writeonly buffer InstRefs { vec4 refs[]; };\n"
    "struct G3DCmd { uint count; uint inst; uint first; int vofs; uint base; };\n"
    "layout(std430, binding = 2) buffer InstArgs { G3DCmd cmds[]; };\n"
    "uniform int uCount;\n"
    "uniform int uMode;\n"          /* 0 camera, 1 shadow cascade */
    "uniform int uFirst;\n"         /* first command of this pass */
    "uniform vec4 uPlanes[6];\n"
    "uniform vec3 uCam;\n"
    "uniform vec4 uSphere;\n"       /* bounding sphere in mesh space */
    "uniform vec4 uDist;\n"         /* camera: LOD distance (0 = none), crossfade band, draw distance, fade-out band; shadow: LOD 1 and LOD 2 distances, has LOD 1, has LOD 2 */
    "uniform mat4 uLight;\n"
    "uniform float uLsxy;\n"
    "uniform float uShMax;\n"      /* shadow: casts only this close to the camera */
    "uniform float uShMinR;\n"
    "uniform float uLodK;\n"       /* LOD by screen size: switch distance = radius * uLodK (0 = only uDist) */
    "uniform float uImpK;\n"       /* camera: impostor (list 2) from radius * uImpK on (0 = no impostor) */
    "uniform int uHiZOn;\n"        /* camera: occlusion against the previous frame's depth pyramid */
    "uniform mat4 uPrevVP;\n"      /* the view-projection that depth was drawn with */
    "uniform vec4 uHiZ;\n"         /* depth width, height (pixels), pyramid levels */
    "uniform sampler2D uHiZTex;\n" /* level L texel = farthest depth of its 2^(L+1) x 2^(L+1) pixels */
    /* hidden behind what was drawn last frame: the sphere's box, projected, is entirely farther than the farthest depth
       under it. Anything partly off that frame's screen, or crossing its near plane, counts as visible. */
    "bool occluded(vec3 c, float r) {\n"
    "    vec3 mn = vec3(1e9), mx = vec3(-1e9);\n"
    "    for (int k = 0; k < 8; k++) {\n"
    "        vec3 p = c + r * vec3((k & 1) != 0 ? 1.0 : -1.0, (k & 2) != 0 ? 1.0 : -1.0, (k & 4) != 0 ? 1.0 : -1.0);\n"
    "        vec4 q = uPrevVP * vec4(p, 1.0);\n"
    "        if (q.w <= 1e-4) return false;\n"
    "        vec3 n = q.xyz / q.w; mn = min(mn, n); mx = max(mx, n);\n"
    "    }\n"
    "    if (mn.x < -1.0 || mn.y < -1.0 || mx.x > 1.0 || mx.y > 1.0 || mn.z < -1.0) return false;\n"
    "    vec2 a = max((mn.xy * 0.5 + 0.5) * uHiZ.xy - 1.0, vec2(0.0));\n"         /* one pixel of margin: the TAA offset */
    "    vec2 b = min((mx.xy * 0.5 + 0.5) * uHiZ.xy + 1.0, uHiZ.xy - 1.0);\n"
    "    vec2 s = (b - a) * 0.5;\n"
    "    int L = int(ceil(log2(max(max(s.x, s.y), 1.0))));\n"
    "    if (L >= int(uHiZ.z)) return false;\n"
    "    ivec2 ls = textureSize(uHiZTex, L) - 1;\n"
    "    ivec2 p0 = min(ivec2(a) >> (L + 1), ls), p1 = min(ivec2(b) >> (L + 1), ls);\n"
    "    float d = max(max(texelFetch(uHiZTex, p0, L).r, texelFetch(uHiZTex, ivec2(p1.x, p0.y), L).r),\n"
    "                  max(texelFetch(uHiZTex, ivec2(p0.x, p1.y), L).r, texelFetch(uHiZTex, p1, L).r));\n"
    "    return mn.z * 0.5 + 0.5 > d;\n"
    "}\n"
    "void emit(int k, uint i, float lo, float hi) {\n"
    "    uint n = atomicAdd(cmds[uFirst + k].inst, 1u);\n"
    "    refs[cmds[uFirst + k].base + n] = vec4(float(i), lo, hi, 0.0);\n"
    "}\n"
    "void main() {\n"
    "    uint i = gl_GlobalInvocationID.x;\n"
    "    if (i >= uint(uCount)) return;\n"
    "    mat4 M = mats[i];\n"
    "    float s = max(length(M[0].xyz), max(length(M[1].xyz), length(M[2].xyz)));\n"
    "    vec3 c = (M * vec4(uSphere.xyz, 1.0)).xyz;\n"
    "    float r = uSphere.w * s;\n"
    "    float d = distance(M[3].xyz, uCam);\n"
    "    if (uMode == 0) {\n"
    "        if (d > uDist.z) return;\n"
    "        for (int p = 0; p < 6; p++) if (dot(uPlanes[p].xyz, c) + uPlanes[p].w < -r) return;\n"
    "        if (uHiZOn != 0 && occluded(c, r)) return;\n"
    "        float v = uDist.w > 0.0 ? clamp((uDist.z - d) / uDist.w, 0.0, 1.0) : 1.0;\n"
    "        float hi = v >= 1.0 ? 2.0 : v;\n"
    /* impostor: its pixels are [0, ti) of the dither, the meshes keep [ti, hi) */
    "        float ti = 0.0;\n"
    "        if (uImpK > 0.0) {\n"
    "            float I = r * uImpK, bi = max(I * 0.15, 1.0);\n"
    "            ti = clamp((d - (I - 0.5 * bi)) / bi, 0.0, 1.0);\n"
    "            if (ti > 0.0) emit(2, i, 0.0, min(ti, hi));\n"
    "            if (ti >= 1.0 || ti >= hi) return;\n"
    "        }\n"
    "        float L = uDist.x, band = uDist.y;\n"
    "        if (L > 0.0 && uLodK > 0.0) { L = min(L, r * uLodK); band = max(L * 0.1, 0.3); }\n"
    "        if (L <= 0.0) { emit(0, i, ti, hi); return; }\n"
    "        float t = clamp((d - (L - 0.5 * band)) / max(band, 0.001), 0.0, 1.0);\n"
    "        if (t <= ti) emit(t >= 1.0 ? 1 : 0, i, ti, hi);\n"
    "        else if (t >= 1.0) emit(1, i, ti, hi);\n"
    "        else { emit(0, i, t, hi); if (min(t, hi) > ti) emit(1, i, ti, min(t, hi)); }\n"
    "    } else {\n"
    "        if (d > uShMax) return;\n"
    "        vec4 l = uLight * vec4(c, 1.0);\n"
    "        float rr = r * uLsxy;\n"
    "        if (rr < uShMinR) return;\n"   /* smaller than a couple of texels of this cascade: invisible in it */
    "        if (l.x < -1.0 - rr || l.x > 1.0 + rr || l.y < -1.0 - rr || l.y > 1.0 + rr) return;\n"
    "        float L1 = uDist.x, L2 = uDist.y;\n"
    "        if (uLodK > 0.0) { L1 = min(L1, r * uLodK); L2 = min(L2, L1 * 2.5); }\n"
    "        int k = (uDist.w > 0.0 && d >= L2) ? 2 : (uDist.z > 0.0 && d >= L1) ? 1 : 0;\n"
    "        emit(k, i, 0.0, 2.0);\n"
    "    }\n"
    "}\n";
/* the other pieces of the model: same instance counts as the first one, their own index counts */
static const char *gd_fix_comp =
    "#version 430 core\n"
    "layout(local_size_x = 64) in;\n"
    "struct G3DCmd { uint count; uint inst; uint first; int vofs; uint base; };\n"
    "layout(std430, binding = 2) buffer InstArgs { G3DCmd cmds[]; };\n"
    "uniform int uFirst;\n"
    "uniform int uN;\n"
    "void main() {\n"
    "    int i = int(gl_GlobalInvocationID.x);\n"
    "    if (i < 3 || i >= uN) return;\n"
    "    cmds[uFirst + i].inst = cmds[uFirst + i % 3].inst;\n"
    "}\n";
static const char *gd_vert =
    "#version 430 core\n"
    "layout(location=0) in vec3 position;\n"
    "layout(location=1) in vec3 normal;\n"
    "layout(location=2) in vec2 texcoord;\n"
    "layout(location=3) in vec4 iRef;\n"
    "layout(std430, binding = 0) readonly buffer InstMats { mat4 mats[]; };\n"
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "uniform float uTime;\n"
    "uniform float uWind;\n"
    INST_WIND_GLSL
    "out vec3 vN;\n"
    "out vec2 vUV;\n"
    "out vec3 vWP;\n"
    "flat out vec2 vFade;\n"
    "void main() {\n"
    "    mat4 M = mats[int(iRef.x)];\n"
    "    vec4 wp = M * vec4(position, 1.0);\n"
    "    wp.xyz = g3dTreeWind(wp.xyz, M[3].xyz, uWind, uTime);\n"
    "    gl_Position = uProjection * uView * wp;\n"
    "    vN = normalize(mat3(M) * normal);\n"
    "    vUV = texcoord;\n"
    "    vWP = wp.xyz;\n"
    "    vFade = iRef.yz;\n"
    "}\n";
static const char *gd_depth_vert =
    "#version 430 core\n"
    "layout(location=0) in vec3 position;\n"
    "layout(location=3) in vec4 iRef;\n"
    "layout(std430, binding = 0) readonly buffer InstMats { mat4 mats[]; };\n"
    "uniform mat4 uLightSpace;\n"
    "uniform float uTime;\n"
    "uniform float uWind;\n"
    INST_WIND_GLSL
    "void main() {\n"
    "    mat4 M = mats[int(iRef.x)];\n"
    "    vec4 wp = M * vec4(position, 1.0);\n"
    "    wp.xyz = g3dTreeWind(wp.xyz, M[3].xyz, uWind, uTime);\n"
    "    gl_Position = uLightSpace * wp;\n"
    "}\n";
static const char *gd_depth_frag =
    "#version 430 core\n"
    "void main() {}\n";
/* the camera fragment shader is inst_frag plus the dither of the crossfade (interleaved gradient noise per pixel: the
   two meshes of an instance keep complementary pixels, and TAA blends them) */
/* Shadow casters smaller than about two texels of the cascade they are drawn into leave nothing visible there: a fern
   matters in the near cascade and is noise in the far one. Radius in light clip space (which spans 2 per side). */
static float sh_min_r(void) {
    uint32_t res = g3d_renderer_get_shadow_resolution();
    return res ? 1.0f / (float)res : 0.0f;
}
/* how far from the camera a group casts shadows: never past where it is drawn, and its own limit if it has one */
static float group_shadow_dist(const Group *g) {
    if (g->shadow_dist < 0.0f) return g->max_dist;
    return g->shadow_dist < g->max_dist ? g->shadow_dist : g->max_dist;
}
static char *gd_frag_src(void) {
    const char *a = "out vec4 FragColor;\n", *b = "void main() {\n";
    const char *pa = strstr(inst_frag, a), *pb = strstr(inst_frag, b), *pv = strstr(inst_frag, "\n");
    if (!pa || !pb || !pv || pb < pa) return NULL;
    const char *ins_a = "flat in vec2 vFade;\n";
    const char *ins_b = "    float g3dn = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
                        "    if (g3dn < vFade.x || g3dn >= vFade.y) discard;\n";
    size_t n = strlen(inst_frag) + strlen(ins_a) + strlen(ins_b) + 32;
    char *o = (char *)malloc(n); if (!o) return NULL;
    snprintf(o, n, "#version 430 core%.*s%s%.*s%s%s", (int)(pa + strlen(a) - pv), pv, ins_a, (int)(pb + strlen(b) - (pa + strlen(a))), pa + strlen(a), ins_b, pb + strlen(b));
    return o;
}
static int g_gd = -1;
static G3DShaderProgram *gd_cull, *gd_fix, *gd_shader, *gd_depth;
static const rhi_vertex_layout LAY_REF = { 16, 1, { { 3, 4, RHI_ATTR_FLOAT, 0, 0 } }, 1 };
#define GD_CMD ((size_t)sizeof(rhi_indexed_indirect))
static int gd_on(void) {
    if (g_gd >= 0) return g_gd;
    g_gd = 0;
    const char *e = getenv("G3D_INST_GPU");
    if (e && *e == '0') return 0;
    if (!rhi_gpu_driven()) { g3d_log(G3D_LOG_DEBUG, "instances: no GPU-driven drawing here, culled on the CPU\n"); return 0; }
    gd_cull = g3d_shader_create_compute(gd_cull_comp);
    gd_fix = g3d_shader_create_compute(gd_fix_comp);
    char *fs = gd_frag_src();
    gd_shader = fs ? g3d_shader_create(gd_vert, fs) : NULL; free(fs);
    gd_depth = g3d_shader_create(gd_depth_vert, gd_depth_frag);
    g_gd = gd_cull && gd_fix && gd_shader && gd_depth;
    g3d_log(g_gd ? G3D_LOG_INFO : G3D_LOG_WARN, "instances: culling and LOD %s\n", g_gd ? "on the GPU" : "on the CPU (the GPU shaders failed)");
    return g_gd;
}
/* index of a group in the table (groups start at 1: 0 = none) */
static int gd_idx(const Group *g) { return (int)(g - g_inst.g); }
/* mesh of list k of piece p: camera 0 full, 1 low-poly; shadow 0 full, 1 low-poly, 2 the shadow-only one. Pieces without a
   simplified mesh draw the full one in every list. */
static G3DMesh *gd_mesh(Group *p, int k, int shadow) {
    if (k >= 2 && shadow && p->sh_lod && p->lod_mesh && p->sh_lod->index_count < p->lod_mesh->index_count) return p->sh_lod;
    if (k >= 1 && p->lod_mesh) return p->lod_mesh;
    return p->mesh;
}
static void gd_free_geo(Group *p) {
    for (int k = 0; k < 2; k++) { rhi_geometry_destroy(p->gd_geo[k]); p->gd_geo[k] = NULL; }
    for (int k = 0; k < 3; k++) { rhi_geometry_destroy(p->gd_geo_sh[k]); p->gd_geo_sh[k] = NULL; }
    p->gd_geo_src = 0;
}
static rhi_geometry *gd_geom(Group *p, Group *m, int k, int shadow) {
    if (p->gd_geo_src != gd_idx(m)) { gd_free_geo(p); p->gd_geo_src = gd_idx(m); }
    rhi_geometry **slot = shadow ? &p->gd_geo_sh[k] : &p->gd_geo[k];
    if (!*slot) {
        G3DMesh *me = gd_mesh(p, k, shadow);
        rhi_vertex_layout l[2] = { shadow ? LAY_MESH_POS : LAY_MESH, LAY_REF };
        rhi_buffer *v[2] = { me->rhi_vb, m->gd_refs };
        *slot = rhi_geometry_create_multi(l, v, 2, me->rhi_ib, RHI_INDEX_U32);
    }
    return *slot;
}
/* Who draws from whose lists this frame, the pieces of each model, and the GPU buffers of the masters. */
static rhi_buffer *g_gd_args;   /* indirect commands of all the models: 3 passes x g_gd_cap */
static int g_gd_ncmd, g_gd_cap;
static void gd_assign(void) {
    g_gd_ncmd = 0;
    for (int i = 1; i < MAX_GROUPS; i++) { Group *g = &g_inst.g[i]; g->gd_master = 0; g->gd_np = 0; }
    for (int i = 1; i < MAX_GROUPS; i++) {
        Group *g = &g_inst.g[i];
        if (!g->active || g->skinned || !g->count || !g->mesh) continue;
        int m = i;
        if (g->cull_src > 0 && g->cull_src < MAX_GROUPS && g->cull_src != i) {
            Group *s = &g_inst.g[g->cull_src];
            if (s->active && !s->skinned && s->count == g->count && s->cull_src <= 0) m = g->cull_src;
        }
        Group *ms = &g_inst.g[m];
        if (!ms->gd_np) {   /* first piece seen of this model: sphere and LOD flags start from scratch */
            ms->gd_c[0] = ms->gd_c[1] = ms->gd_c[2] = 0; ms->gd_r = -1; ms->gd_lod = ms->gd_shlod = 0; ms->gd_shmax = 0.0f;
        }
        { float sd = group_shadow_dist(g); if (sd > ms->gd_shmax) ms->gd_shmax = sd; }
        g->gd_master = m; g->gd_piece = ms->gd_np++;
        /* the master's sphere grows to hold this piece's box */
        float c[3], r = 0;
        for (int a = 0; a < 3; a++) { c[a] = 0.5f * (g->mesh->aabb_min[a] + g->mesh->aabb_max[a]); float h = 0.5f * (g->mesh->aabb_max[a] - g->mesh->aabb_min[a]); r += h * h; }
        r = sqrtf(r);
        if (ms->gd_r < 0) { memcpy(ms->gd_c, c, sizeof(c)); ms->gd_r = r; }
        else {
            float dx = c[0] - ms->gd_c[0], dy = c[1] - ms->gd_c[1], dz = c[2] - ms->gd_c[2], d = sqrtf(dx*dx + dy*dy + dz*dz);
            if (d + r > ms->gd_r) {
                float nr = 0.5f * (d + r + ms->gd_r);
                if (d > 1e-6f) { float t = (nr - ms->gd_r) / d; ms->gd_c[0] += dx * t; ms->gd_c[1] += dy * t; ms->gd_c[2] += dz * t; }
                ms->gd_r = nr;
            }
        }
        if (g->lod_mesh) {
            ms->gd_lod = 1;
            if (!g->sh_lod) g->sh_lod = group_shadow_lod_mesh(g);
            if (g->sh_lod && g->sh_lod->index_count < g->lod_mesh->index_count) ms->gd_shlod = 1;
        }
    }
    for (int i = 1; i < MAX_GROUPS; i++) {
        Group *m = &g_inst.g[i];
        if (!m->gd_np) continue;
        if (!m->gd_mats || m->gd_cap < m->cap) {
            int cap = m->cap;
            if (!m->gd_mats) {
                m->gd_mats = rhi_buffer_create(RHI_BUFFER_STORAGE, RHI_USAGE_STATIC, (size_t)cap * 64, NULL);
                m->gd_refs = rhi_buffer_create(RHI_BUFFER_STORAGE, RHI_USAGE_STATIC, (size_t)cap * 9 * 16, NULL);
            } else {
                rhi_buffer_respecify(m->gd_mats, (size_t)cap * 64, NULL);
                rhi_buffer_respecify(m->gd_refs, (size_t)cap * 9 * 16, NULL);
            }
            m->gd_cap = cap; m->gd_dirty = 1;
        }
        if (m->gd_dirty) { rhi_buffer_update(m->gd_mats, 0, (size_t)m->count * 64, m->mats); m->gd_dirty = 0; }
        m->gd_off = g_gd_ncmd; g_gd_ncmd += m->gd_np * 3;
    }
    if (g_gd_ncmd > g_gd_cap) {   /* one command buffer for every model: a single reset per pass */
        g_gd_cap = g_gd_ncmd + g_gd_ncmd / 2 + 16;
        size_t sz = (size_t)3 * g_gd_cap * GD_CMD;
        if (!g_gd_args) g_gd_args = rhi_buffer_create(RHI_BUFFER_STORAGE, RHI_USAGE_STATIC, sz, NULL);
        else rhi_buffer_respecify(g_gd_args, sz, NULL);
    }
}
/* ============================ Hi-Z occlusion ============================
   After the opaque scene is drawn, its depth is copied and reduced into a pyramid of FARTHEST depths (level L: one
   texel per 2^(L+1) pixels). Next frame the camera culling projects each instance's sphere with the view that depth was
   drawn with and drops it if it is entirely behind: a forest behind a hill or the trees behind a building cost nothing.
   One frame late by nature, so after a camera jump (teleport, cut) it is skipped for that frame. Follows
   G3D_SET_OCCLUSION; G3D_HIZ=0 turns it off. */
static const char *hiz_cs0_src =
    "#version 430 core\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(r32f, binding = 0) writeonly uniform image2D uDst;\n"
    "uniform sampler2D uSrc;\n"
    "uniform uvec4 uSize;\n"        /* source w, h, destination w, h */
    "void main() {\n"
    "    ivec2 o = ivec2(gl_GlobalInvocationID.xy);\n"
    "    ivec4 S = ivec4(uSize);\n"
    "    if (o.x >= S.z || o.y >= S.w) return;\n"
    "    ivec2 m = S.xy - 1, q = o * 2;\n"
    "    float d = max(max(texelFetch(uSrc, min(q, m), 0).r, texelFetch(uSrc, min(q + ivec2(1, 0), m), 0).r),\n"
    "                  max(texelFetch(uSrc, min(q + ivec2(0, 1), m), 0).r, texelFetch(uSrc, min(q + ivec2(1, 1), m), 0).r));\n"
    "    imageStore(uDst, o, vec4(d));\n"
    "}\n";
static const char *hiz_csn_src =
    "#version 430 core\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(r32f, binding = 0) writeonly uniform image2D uDst;\n"
    "layout(r32f, binding = 1) readonly uniform image2D uSrcImg;\n"
    "uniform uvec4 uSize;\n"
    "void main() {\n"
    "    ivec2 o = ivec2(gl_GlobalInvocationID.xy);\n"
    "    ivec4 S = ivec4(uSize);\n"
    "    if (o.x >= S.z || o.y >= S.w) return;\n"
    "    ivec2 m = S.xy - 1, q = o * 2;\n"
    "    float d = max(max(imageLoad(uSrcImg, min(q, m)).r, imageLoad(uSrcImg, min(q + ivec2(1, 0), m)).r),\n"
    "                  max(imageLoad(uSrcImg, min(q + ivec2(0, 1), m)).r, imageLoad(uSrcImg, min(q + ivec2(1, 1), m)).r));\n"
    "    imageStore(uDst, o, vec4(d));\n"
    "}\n";
#define HIZ_UNIT 27
static G3DShaderProgram *hiz_cs0, *hiz_csn;
static rhi_texture *hiz_tex, *hiz_dummy;
static int hiz_dw, hiz_dh, hiz_lv, hiz_ok, hiz_failed;
static Mat4 hiz_vp; static Vec3 hiz_cp, hiz_fw;
static int hiz_wanted(void) {
    static int env = -1;
    if (env < 0) { const char *e = getenv("G3D_HIZ"); env = !(e && *e == '0'); }
    return env && !hiz_failed && g3d_occlusion_enabled();
}
static rhi_texture *hiz_make(int w, int h, int levels) {
    rhi_texture_desc d = {0};
    d.format = RHI_FMT_R32F; d.width = (uint32_t)w; d.height = (uint32_t)h; d.mip_levels = (uint32_t)levels; d.storage = 1;
    d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_NEAREST; d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP;
    return rhi_texture_create(&d);
}
static void ivec4_set(G3DShaderProgram *p, const char *n, int a, int b, int c, int d) {
    uint32_t v[4] = { (uint32_t)a, (uint32_t)b, (uint32_t)c, (uint32_t)d };
    rhi_uniform_uvec4(p->rhi, n, v);
}
/* Called at the end of the instances' draw, with the opaque scene's depth complete. */
static void hiz_build(G3DCamera *cam, int flip_y) {
    hiz_ok = 0;
    if (!cam || !hiz_wanted() || !g3d_renderer_fresh_scene_depth()) return;
    if (!hiz_cs0) {
        hiz_cs0 = g3d_shader_create_compute(hiz_cs0_src);
        hiz_csn = g3d_shader_create_compute(hiz_csn_src);
        if (!hiz_cs0 || !hiz_csn) { g3d_log(G3D_LOG_WARN, "instances: Hi-Z shaders failed, no occlusion culling\n"); hiz_failed = 1; return; }
    }
    int dw = 0, dh = 0; g3d_renderer_scene_depth_size(&dw, &dh);
    if (dw < 8 || dh < 8) return;
    int w0 = (dw + 1) / 2, h0 = (dh + 1) / 2, lv = 1;
    for (int m = w0 > h0 ? w0 : h0; m > 1; m = (m + 1) / 2) lv++;
    if (!hiz_tex || dw != hiz_dw || dh != hiz_dh) {
        rhi_texture_destroy(hiz_tex);
        hiz_tex = hiz_make(w0, h0, lv);
        if (!hiz_tex) { hiz_failed = 1; return; }
        hiz_dw = dw; hiz_dh = dh; hiz_lv = lv;
    }
    rhi_texture_bind(NULL, HIZ_UNIT);
    g3d_shader_use(hiz_cs0);
    g3d_renderer_bind_scene_depth(HIZ_UNIT);
    g3d_shader_set_int(hiz_cs0, "uSrc", HIZ_UNIT);
    rhi_texture_bind_image(hiz_tex, 0, RHI_ACCESS_WRITE, 0, 0);
    ivec4_set(hiz_cs0, "uSize", dw, dh, w0, h0);
    g3d_shader_dispatch(hiz_cs0, (w0 + 7) / 8, (h0 + 7) / 8, 1);
    g3d_shader_image_barrier();
    rhi_texture_bind(NULL, HIZ_UNIT);
    g3d_shader_use(hiz_csn);
    int sw = w0, sh = h0;
    for (int l = 1; l < lv; l++) {
        int tw = (sw + 1) / 2, th = (sh + 1) / 2;
        rhi_texture_bind_image(hiz_tex, 1, RHI_ACCESS_READ, (uint32_t)(l - 1), 0);
        rhi_texture_bind_image(hiz_tex, 0, RHI_ACCESS_WRITE, (uint32_t)l, 0);
        ivec4_set(hiz_csn, "uSize", sw, sh, tw, th);
        g3d_shader_dispatch(hiz_csn, (tw + 7) / 8, (th + 7) / 8, 1);
        g3d_shader_image_barrier();
        sw = tw; sh = th;
    }
    Mat4 proj = g3d_camera_get_projection(cam);
    if (flip_y) { proj.m[1] = -proj.m[1]; proj.m[5] = -proj.m[5]; proj.m[9] = -proj.m[9]; proj.m[13] = -proj.m[13]; }
    hiz_vp = mat4_multiply(proj, g3d_camera_get_view(cam));
    hiz_cp = cam->position;
    Mat4 v = g3d_camera_get_view(cam);
    hiz_fw = vec3_make(-v.m[2], -v.m[6], -v.m[10]);
    {   static int said; if (!said) { said = 1; g3d_log(G3D_LOG_DEBUG, "instances: Hi-Z occlusion on (%dx%d depth, %d levels)\n", dw, dh, lv); } }
    hiz_ok = 1;
}
/* camera-culling uniforms: on only with a pyramid from a view close to this one */
static void hiz_bind(G3DCamera *cam) {
    int on = hiz_ok && cam;
    if (on) {
        Mat4 v = g3d_camera_get_view(cam);
        Vec3 fw = vec3_make(-v.m[2], -v.m[6], -v.m[10]);
        Vec3 d = vec3_sub(cam->position, hiz_cp);
        if (vec3_dot(d, d) > 16.0f || vec3_dot(fw, hiz_fw) < 0.94f) on = 0;   /* > 4 m or > ~20 degrees in a frame: a cut */
    }
    if (!hiz_dummy) hiz_dummy = hiz_make(1, 1, 1);
    rhi_texture_bind(on ? hiz_tex : hiz_dummy, HIZ_UNIT);
    g3d_shader_set_int(gd_cull, "uHiZTex", HIZ_UNIT);
    g3d_shader_set_int(gd_cull, "uHiZOn", on);
    if (on) {
        g3d_shader_set_mat4(gd_cull, "uPrevVP", hiz_vp);
        rhi_uniform_vec4(gd_cull->rhi, "uHiZ", (float)hiz_dw, (float)hiz_dh, (float)hiz_lv, 0.0f);
    }
}
/* Culling of every model for pass `slot` (0 camera, 1/2 shadow cascades): one reset of that pass's commands, then the
   dispatches back to back (each writes its own lists and commands) and a single barrier; the same for the other pieces. */
static void gd_cull_all(int slot, int shadow, const float *planes, Vec3 cp, const Mat4 *light, float lsxy, float shlod) {
    if (!g_gd_ncmd) return;
    float lodk = lod_screen_k(g3d_renderer_get_camera());
    float impk = 0.0f;
    {   G3DCamera *cam = g3d_renderer_get_camera();
        if (g_imp_screen > 0.0f && cam) { float th = tanf(0.5f * (cam->fov > 1.0f ? cam->fov : 60.0f) * 3.14159265f / 180.0f); impk = 1.0f / (g_imp_screen * th); } }
    static rhi_indexed_indirect *cmd; static int ncmd;
    if (g_gd_ncmd > ncmd) { rhi_indexed_indirect *c = (rhi_indexed_indirect *)realloc(cmd, (size_t)g_gd_ncmd * GD_CMD); if (!c) return; cmd = c; ncmd = g_gd_ncmd; }
    int fixes = 0;
    for (int i = 1; i < MAX_GROUPS; i++) {
        Group *p = &g_inst.g[i];
        if (!p->gd_master) continue;
        Group *m = &g_inst.g[p->gd_master];
        if (m->gd_np > 1) fixes = 1;
        for (int k = 0; k < 3; k++) {
            rhi_indexed_indirect *c = &cmd[m->gd_off + p->gd_piece * 3 + k];
            c->index_count = (!shadow && k == 2 && p == m && m->imp_state > 0) ? 6u : gd_mesh(p, k, shadow)->index_count;
            c->instance_count = 0; c->first_index = 0; c->vertex_offset = 0;
            c->first_instance = (uint32_t)((slot * 3 + k) * m->gd_cap);
        }
    }
    rhi_buffer_update(g_gd_args, (size_t)slot * g_gd_cap * GD_CMD, (size_t)g_gd_ncmd * GD_CMD, cmd);
    rhi_buffer_bind_storage(g_gd_args, 2);
    g3d_shader_use(gd_cull);
    g3d_shader_set_int(gd_cull, "uMode", shadow);
    if (planes) rhi_uniform_vec4_array(gd_cull->rhi, "uPlanes", 6, planes);
    g3d_shader_set_vec3(gd_cull, "uCam", cp);
    if (light) g3d_shader_set_mat4(gd_cull, "uLight", *light);
    g3d_shader_set_float(gd_cull, "uLsxy", lsxy);
    if (!shadow) hiz_bind(g3d_renderer_get_camera());
    else g3d_shader_set_int(gd_cull, "uHiZOn", 0);
    rhi_compute_batch(1);
    for (int i = 1; i < MAX_GROUPS; i++) {
        Group *m = &g_inst.g[i];
        if (!m->gd_np) continue;
        float dist[4];
        if (shadow) {
            float gl = (m->lod_dist > 0.0f && m->lod_dist < shlod) ? m->lod_dist : shlod;
            dist[0] = gl; dist[1] = gl * 2.5f; dist[2] = m->gd_lod ? 1.0f : 0.0f; dist[3] = m->gd_shlod ? 1.0f : 0.0f;
        } else {
            float gld = m->lod_dist > 0.0f ? m->lod_dist : g_lod_dist;
            if (gld <= 0.0f && lodk > 0.0f && m->lod_dist <= 0.0f) gld = 1.0e30f;   /* screen size alone decides */
            float lod = (gld > 0.0f && m->gd_lod) ? gld : 0.0f;
            dist[0] = lod; dist[1] = lod * 0.1f > 2.0f ? lod * 0.1f : 2.0f;
            dist[2] = m->max_dist; dist[3] = m->max_dist * 0.08f > 2.0f ? m->max_dist * 0.08f : 2.0f;
        }
        if (shadow && m->gd_shmax <= 0.0f) continue;   /* casts no shadow: its commands stay at 0 instances */
        rhi_buffer_bind_storage(m->gd_mats, 0); rhi_buffer_bind_storage(m->gd_refs, 1);
        g3d_shader_set_float(gd_cull, "uShMax", shadow ? m->gd_shmax : 1.0e30f);
        g3d_shader_set_float(gd_cull, "uShMinR", shadow ? sh_min_r() : 0.0f);
        g3d_shader_set_float(gd_cull, "uLodK", m->lod_dist > 0.0f ? 0.0f : lodk);
        g3d_shader_set_float(gd_cull, "uImpK", (!shadow && m->imp_state > 0) ? impk : 0.0f);
        g3d_shader_set_int(gd_cull, "uCount", m->count);
        g3d_shader_set_int(gd_cull, "uFirst", slot * g_gd_cap + m->gd_off);
        rhi_uniform_vec4(gd_cull->rhi, "uSphere", m->gd_c[0], m->gd_c[1], m->gd_c[2], m->gd_r);
        rhi_uniform_vec4(gd_cull->rhi, "uDist", dist[0], dist[1], dist[2], dist[3]);
        g3d_shader_dispatch(gd_cull, (m->count + 63) / 64, 1, 1);
    }
    rhi_compute_batch(0);
    if (!shadow) rhi_texture_bind(NULL, HIZ_UNIT);
    if (fixes) {
        g3d_shader_use(gd_fix);
        rhi_compute_batch(1);
        for (int i = 1; i < MAX_GROUPS; i++) {
            Group *m = &g_inst.g[i];
            if (m->gd_np < 2) continue;
            g3d_shader_set_int(gd_fix, "uFirst", slot * g_gd_cap + m->gd_off);
            g3d_shader_set_int(gd_fix, "uN", m->gd_np * 3);
            g3d_shader_dispatch(gd_fix, (m->gd_np * 3 + 63) / 64, 1, 1);
        }
        rhi_compute_batch(0);
    }
}
static size_t gd_cmd_off(Group *p, int slot, int k) { Group *m = &g_inst.g[p->gd_master]; return ((size_t)slot * g_gd_cap + (size_t)m->gd_off + (size_t)p->gd_piece * 3 + (size_t)k) * GD_CMD; }
static void gd_free(Group *gr) {
    int me = gd_idx(gr);
    for (int i = 1; i < MAX_GROUPS; i++) if (g_inst.g[i].gd_geo_src == me) gd_free_geo(&g_inst.g[i]);   /* pieces drawing from these lists */
    gd_free_geo(gr);
    rhi_geometry_destroy(gr->imp_geo); gr->imp_geo = NULL;
    rhi_texture_destroy(gr->imp_tex); gr->imp_tex = NULL; gr->imp_state = 0;
    rhi_buffer_destroy(gr->gd_mats); rhi_buffer_destroy(gr->gd_refs);
    gr->gd_mats = gr->gd_refs = NULL; gr->gd_cap = gr->gd_np = 0; gr->gd_master = 0;
}

/* ============================ Impostors ============================
   A far tree of a few thousand triangles still costs its vertices, and a forest of them is most of the frame. Past the
   impostor distance an instance is drawn as ONE camera-facing quad that shows the model baked beforehand from 8 sides:
   color with coverage, and its normals, so it keeps the same sun, shade, translucency and fog as the real mesh. The
   view is picked per pixel between the two nearest baked directions (dither, TAA blends it), and the switch from the
   meshes crossfades with the same dither as the LOD. The bake happens once per model, before the frame's scene pass;
   the views are read back to the CPU once to bleed the colors past the silhouette (no dark fringe in the mipmaps). */
#define IMP_FR 256          /* pixels per baked view */
#define IMP_NV 8            /* views around the model (atlas 4 x 2 when baking) */
static G3DShaderProgram *imp_bake, *imp_draw;
static rhi_buffer *imp_vb, *imp_ib;
static int imp_failed;
static const rhi_vertex_layout LAY_QUAD = { 8, 1, { { 0, 2, RHI_ATTR_FLOAT, 0, 0 } }, 0 };
static const char *imp_bake_vert =
    "#version 430 core\n"
    "layout(location=0) in vec3 position;\n"
    "layout(location=1) in vec3 normal;\n"
    "layout(location=2) in vec2 texcoord;\n"
    "uniform mat4 uVP;\n"
    "out vec3 vN;\n"
    "out vec2 vUV;\n"
    "void main() { gl_Position = uVP * vec4(position, 1.0); vN = normal; vUV = texcoord; }\n";
static const char *imp_bake_frag =
    "#version 430 core\n"
    "in vec3 vN;\n"
    "in vec2 vUV;\n"
    "uniform sampler2D uTex;\n"
    "uniform int uHasTex;\n"
    "uniform int uAlphaCut;\n"
    "uniform int uMode;\n"          /* 0 color, 1 normal */
    "uniform vec3 uViewDir;\n"      /* model space, toward the baking camera */
    "out vec4 FragColor;\n"
    "void main() {\n"
    "    vec4 t = uHasTex == 1 ? texture(uTex, vUV) : vec4(0.4, 0.6, 0.3, 1.0);\n"
    "    if (uAlphaCut == 1 && uHasTex == 1 && t.a < 0.5) discard;\n"
    "    if (uMode == 0) { FragColor = vec4(t.rgb, 1.0); return; }\n"
    "    vec3 n = normalize(vN);\n"
    "    if (dot(n, uViewDir) < 0.0) n = -n;\n"       /* the face seen, as the two-sided lighting does */
    "    FragColor = vec4(n * 0.5 + 0.5, uAlphaCut == 1 ? 1.0 : 0.0);\n"
    "}\n";
static const char *imp_draw_vert =
    "#version 430 core\n"
    "layout(location=0) in vec2 corner;\n"
    "layout(location=3) in vec4 iRef;\n"
    "layout(std430, binding = 0) readonly buffer InstMats { mat4 mats[]; };\n"
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "uniform vec3 uCamPos;\n"
    "uniform vec4 uSphere;\n"
    "out vec2 vQ;\n"
    "out vec3 vWP;\n"
    "flat out vec2 vFade;\n"
    "flat out float vFrame;\n"
    "flat out vec3 vAx;\n"
    "flat out vec3 vAy;\n"
    "flat out vec3 vAz;\n"
    "void main() {\n"
    "    mat4 M = mats[int(iRef.x)];\n"
    "    float s = max(length(M[0].xyz), max(length(M[1].xyz), length(M[2].xyz)));\n"
    "    vec3 c = (M * vec4(uSphere.xyz, 1.0)).xyz;\n"
    "    float r = uSphere.w * s;\n"
    "    vAx = normalize(M[0].xyz); vAy = normalize(M[1].xyz); vAz = normalize(M[2].xyz);\n"
    "    vec3 tc = uCamPos - c;\n"
    "    vec3 f = vec3(-tc.x, 0.0, -tc.z);\n"
    "    f = dot(f, f) > 1e-8 ? normalize(f) : vec3(0.0, 0.0, -1.0);\n"
    "    vec3 right = normalize(cross(f, vec3(0.0, 1.0, 0.0)));\n"
    "    vec3 wp = c + right * (corner.x * r) + vec3(0.0, corner.y * r, 0.0);\n"
    "    vec3 l = vec3(dot(tc, vAx), dot(tc, vAy), dot(tc, vAz));\n"   /* the camera seen from the model */
    "    float a = atan(l.x, l.z) / 6.28318530718 * 8.0;\n"
    "    vFrame = a < 0.0 ? a + 8.0 : a;\n"
    "    gl_Position = uProjection * uView * vec4(wp, 1.0);\n"
    "    vQ = corner * 0.5 + 0.5;\n"
    "    vWP = wp;\n"
    "    vFade = iRef.yz;\n"
    "}\n";
/* the fragment shader: the same lighting as inst_frag, with the baked albedo and normal */
static const char *imp_draw_frag_main =
    "in vec2 vQ;\n"
    "flat in vec2 vFade;\n"
    "flat in float vFrame;\n"
    "flat in vec3 vAx;\n"
    "flat in vec3 vAy;\n"
    "flat in vec3 vAz;\n"
    "uniform sampler2DArray uImp;\n"
    "void main() {\n"
    "    float g3dn = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
    "    if (g3dn < vFade.x || g3dn >= vFade.y) discard;\n"
    "    float g2 = fract(g3dn * 7.31 + 0.37);\n"
    "    int fr = int(floor(vFrame + g2)) % 8;\n"
    "    vec4 a = texture(uImp, vec3(vQ, float(fr)));\n"
    /* stochastic alpha test: a texel with coverage a is kept on a fraction a of the pixels. In the mipmaps a canopy
       averages to partial coverage, and a fixed cut turned the distant forest into a solid dark band. */
    "    if (a.a < 0.06 + 0.88 * fract(g3dn * 13.7 + 0.71)) discard;\n"
    "    vec4 nn = texture(uImp, vec3(vQ, float(fr + 8)));\n"
    "    vec3 albedo = a.rgb;\n"
    "    vec3 nl = nn.xyz * 2.0 - 1.0;\n"
    "    vec3 n = normalize(vAx * nl.x + vAy * nl.y + vAz * nl.z);\n"
    "    if (uSnow > 0.001) { float up = smoothstep(0.25, 0.85, n.y);\n"
    "        albedo = mix(albedo, vec3(0.86, 0.89, 0.95), up * clamp(uSnow * 1.3, 0.0, 1.0)); }\n"
    "    vec3 L = normalize(-uLightDir);\n"
    "    float d = max(dot(n, L), 0.0);\n"
    "    float sh = shadowAt();\n"
    "    float lit = 1.0 - sh * 0.7;\n"
    "    vec3 col = albedo * (uAmbient * (0.8 + 0.2 * n.y) + uLightColor * d * lit);\n"
    "    if (nn.a > 0.5) {\n"
    "        vec3 V = normalize(uCamPos - vWP);\n"
    "        float back = max(dot(-n, L), 0.0);\n"
    "        float toward = pow(max(dot(-V, L), 0.0), 4.0);\n"
    "        col += albedo * albedo * 2.2 * uLightColor * (0.25 * back + 0.9 * toward) * lit;\n"
    "    }\n"
    "    if (uFogEnabled != 0) {\n"
    "        float t = clamp((distance(uCamPos, vWP) - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);\n"
    "        col = mix(col, uFogColor, t);\n"
    "    }\n"
    "    FragColor = vec4(col, 1.0);\n"
    "}\n";
/* inst_frag up to its main(), with its uniforms and shadowAt, then the impostor's main */
static char *imp_frag_src(void) {
    const char *pb = strstr(inst_frag, "void main() {\n"), *pv = strstr(inst_frag, "\n");
    if (!pb || !pv) return NULL;
    size_t n = strlen(inst_frag) + strlen(imp_draw_frag_main) + 64;
    char *o = (char *)malloc(n); if (!o) return NULL;
    snprintf(o, n, "#version 430 core%.*s%s", (int)(pb - pv), pv, imp_draw_frag_main);
    return o;
}
static int imp_init(void) {
    if (imp_failed) return 0;
    if (imp_draw) return 1;
    imp_bake = g3d_shader_create(imp_bake_vert, imp_bake_frag);
    char *fs = imp_frag_src();
    imp_draw = fs ? g3d_shader_create(imp_draw_vert, fs) : NULL; free(fs);
    static const float q[8] = { -1, -1, 1, -1, 1, 1, -1, 1 };
    static const uint32_t ix[6] = { 0, 1, 2, 0, 2, 3 };
    imp_vb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, sizeof(q), q);
    imp_ib = rhi_buffer_create(RHI_BUFFER_INDEX, RHI_USAGE_STATIC, sizeof(ix), ix);
    if (!imp_bake || !imp_draw || !imp_vb || !imp_ib) {
        g3d_log(G3D_LOG_WARN, "instances: impostor shaders failed, impostors off\n");
        imp_failed = 1; return 0;
    }
    return 1;
}
/* Reads a baked atlas back (RGBA8, rows in texture order). */
static int imp_read(rhi_target *t, int w, int h, unsigned char *dst) {
#ifdef G3D_HAVE_VULKAN
    if (rhi_backend_current() == RHI_BACKEND_VULKAN) return rhi_vk_read_pixels(rhi_target_color(t), 0, 0, w, h, dst) == 0;
#endif
#ifndef VITA
    rhi_gl_target_bind_raw(rhi_gl_target_fbo(t));
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, dst);
    return 1;
#else
    (void)t; (void)w; (void)h; (void)dst; return 0;
#endif
}
/* Pushes the colors of the covered texels outward into the empty ones (a few rings), so the mipmaps and the bilinear
   filter at the silhouette blend with the right color instead of the black background. Coverage (alpha) is kept. */
static void imp_dilate(unsigned char *px, int w, int h, int rings) {
    unsigned char *mask = (unsigned char *)malloc((size_t)w * h), *nm = (unsigned char *)malloc((size_t)w * h);
    unsigned char *tmp = (unsigned char *)malloc((size_t)w * h * 4);
    if (!mask || !nm || !tmp) { free(mask); free(nm); free(tmp); return; }
    for (int i = 0; i < w * h; i++) mask[i] = px[i * 4 + 3] > 0;
    for (int it = 0; it < rings; it++) {
        memcpy(tmp, px, (size_t)w * h * 4); memcpy(nm, mask, (size_t)w * h);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            int i = y * w + x; if (mask[i]) continue;
            int sum[3] = {0, 0, 0}, k = 0;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                int xx = x + dx, yy = y + dy;
                if ((dx | dy) == 0 || xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                if ((xx / IMP_FR) != (x / IMP_FR) || (yy / IMP_FR) != (y / IMP_FR)) continue;   /* not across views */
                int j = yy * w + xx; if (!mask[j]) continue;
                sum[0] += px[j * 4]; sum[1] += px[j * 4 + 1]; sum[2] += px[j * 4 + 2]; k++;
            }
            if (!k) continue;
            tmp[i * 4] = (unsigned char)(sum[0] / k); tmp[i * 4 + 1] = (unsigned char)(sum[1] / k); tmp[i * 4 + 2] = (unsigned char)(sum[2] / k);
            nm[i] = 1;
        }
        memcpy(px, tmp, (size_t)w * h * 4); memcpy(mask, nm, (size_t)w * h);
    }
    free(mask); free(nm); free(tmp);
}
/* Bakes master m (all the pieces drawing from its lists). Returns 1 if the impostor is ready. */
static int imp_bake_model(Group *m) {
    const int W = IMP_FR * 4, H = IMP_FR * 2;
    float r = m->gd_r; if (r <= 0.0f) return 0;
    Vec3 c = vec3_make(m->gd_c[0], m->gd_c[1], m->gd_c[2]);
    rhi_target_desc td = {0};
    td.width = W; td.height = H; td.color_format = RHI_FMT_RGBA8; td.has_depth = 1;
    td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_NEAREST; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
    rhi_target *t = rhi_target_create(&td);
    if (!t) return 0;
    unsigned char *px[2] = { (unsigned char *)malloc((size_t)W * H * 4), (unsigned char *)malloc((size_t)W * H * 4) };
    int ok = px[0] && px[1];
    rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE); rhi_set_color_write(1); rhi_set_depth_write(1);
    rhi_set_depth_bias(0.0f, 0.0f); rhi_set_scissor(0, 0, 0, 0, 0);
    for (int mode = 0; mode < 2 && ok; mode++) {
        rhi_begin_pass(t, 0, 0, W, H, RHI_CLEAR_COLOR | RHI_CLEAR_DEPTH, 0, 0, 0, 0);
        rhi_set_depth_test(1); rhi_set_depth_func(RHI_DEPTH_LEQUAL);
        g3d_shader_use(imp_bake);
        g3d_shader_set_int(imp_bake, "uMode", mode);
        g3d_shader_set_int(imp_bake, "uTex", 0);
        for (int v = 0; v < IMP_NV; v++) {
            float a = (float)v * 6.28318530718f / IMP_NV;
            Vec3 dir = vec3_make(sinf(a), 0.0f, cosf(a));
            Mat4 view = mat4_look_at(vec3_add(c, vec3_scale(dir, 3.0f * r)), c, vec3_make(0, 1, 0));
            Mat4 proj = mat4_ortho(-r, r, -r, r, 1.9f * r, 4.1f * r);
            rhi_viewport((v % 4) * IMP_FR, (v / 4) * IMP_FR, IMP_FR, IMP_FR);
            g3d_shader_set_mat4(imp_bake, "uVP", mat4_multiply(proj, view));
            g3d_shader_set_vec3(imp_bake, "uViewDir", dir);
            for (int i = 1; i < MAX_GROUPS; i++) {
                Group *p = &g_inst.g[i];
                if (p->gd_master != gd_idx(m) || !p->mesh || !p->mesh->rhi_geo) continue;
                g3d_shader_set_int(imp_bake, "uAlphaCut", p->alpha_cut);
                if (p->tex) { rhi_texture_bind_gl(p->tex, 0); g3d_shader_set_int(imp_bake, "uHasTex", 1); }
                else g3d_shader_set_int(imp_bake, "uHasTex", 0);
                rhi_draw_indexed(p->mesh->rhi_geo, RHI_TOPO_TRIANGLES, p->mesh->index_count, 0);
            }
        }
        rhi_geometry_unbind();
        ok = imp_read(t, W, H, px[mode]);
    }
    rhi_target_destroy(t);
    if (ok) {
        /* the normals' alpha is the foliage flag, not coverage: dilate them with the color's coverage */
        for (int i = 0; i < W * H; i++) { unsigned char cov = px[0][i * 4 + 3]; px[1][i * 4 + 3] = cov ? (px[1][i * 4 + 3] > 127 ? 255 : 1) : 0; }
        imp_dilate(px[0], W, H, 8); imp_dilate(px[1], W, H, 8);
        for (int i = 0; i < W * H; i++) if (px[1][i * 4 + 3] == 1) px[1][i * 4 + 3] = 0;
        rhi_texture_desc d = {0};
        d.format = RHI_FMT_RGBA8; d.width = d.height = IMP_FR; d.mip_levels = 0; d.layers = IMP_NV * 2;
        d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_LINEAR; d.sampler.mip_mode = RHI_MIP_LINEAR;
        d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP;
        m->imp_tex = rhi_texture_create(&d);
        unsigned char *lay = (unsigned char *)malloc((size_t)IMP_FR * IMP_FR * 4);
        ok = m->imp_tex && lay;
        for (int k = 0; k < 2 && ok; k++) for (int v = 0; v < IMP_NV; v++) {
            int ox = (v % 4) * IMP_FR, oy = (v / 4) * IMP_FR;
            for (int y = 0; y < IMP_FR; y++) memcpy(lay + (size_t)y * IMP_FR * 4, px[k] + ((size_t)(oy + y) * W + ox) * 4, (size_t)IMP_FR * 4);
            rhi_texture_update(m->imp_tex, 0, (uint32_t)(k * IMP_NV + v), 0, 0, IMP_FR, IMP_FR, lay);
        }
        if (ok) rhi_texture_generate_mips(m->imp_tex);
        free(lay);
    }
    free(px[0]); free(px[1]);
    if (!ok) { rhi_texture_destroy(m->imp_tex); m->imp_tex = NULL; }
    return ok;
}
/* Before the scene pass: bakes the impostors still missing (two models per frame at most: each one waits for the GPU once). */
void g3d_instances_prepare(void) {
#ifndef VITA
    if (g_imp_screen <= 0.0f || !g_inst.initialized || !gd_on() || !imp_init()) return;
    gd_assign();
    int baked = 0;
    for (int i = 1; i < MAX_GROUPS && baked < 2; i++) {
        Group *m = &g_inst.g[i];
        if (!m->gd_np || m->imp_state != 0) continue;
        if (m->count < 8) continue;                     /* a handful of instances is not worth a bake */
        m->imp_state = imp_bake_model(m) ? 1 : -1;
        g3d_log(G3D_LOG_DEBUG, "instances: impostor of group %d (%d pieces, r %.2f) %s\n", i, m->gd_np, m->gd_r, m->imp_state > 0 ? "baked" : "failed");
        baked++;
    }
#endif
}

/* Upload all instance matrices to all_vbo if they changed. */
static void ensure_all_uploaded(Group *gr) {
    if (!gr->dirty && gr->all_uploaded == gr->count) return;
    rhi_buffer_respecify(gr->all_vbo, (size_t)gr->count * 64, gr->mats);
    gr->all_uploaded = gr->count;
    gr->dirty = 0;
}
#endif

int g3d_instances_create(void *mesh, void *texture) {
    if (!mesh || !inst_init()) return -1;
    int idx = -1;
    for (int i = 1; i < MAX_GROUPS; i++)
        if (!g_inst.g[i].active) { idx = i; break; }
    if (idx < 0) return -1;
    Group *gr = &g_inst.g[idx];
    gr->mesh = (G3DMesh *)mesh;
    G3DTexture *t = (G3DTexture *)texture;
    gr->tex = (t && (intptr_t)t != -1) ? t->gl_handle : 0;   /* -1 = no texture */
    gr->cutout_tex = tex_has_cutout((t && (intptr_t)t != -1) ? t : NULL);
    gr->cap = 256;
    gr->mats = (float *)malloc((size_t)gr->cap * 16 * sizeof(float));
    gr->visible = (float *)malloc((size_t)gr->cap * 16 * sizeof(float));
    gr->count = 0;
    gr->wind = 0.0f;
    gr->lod_dist = 0.0f;
    gr->max_dist = 250.0f; gr->shadow_dist = -1.0f;
    gr->cull_src = -1;
    gr->cells = NULL; gr->cell_start = NULL; gr->cell_y = NULL;
    gr->cside = 0; gr->grid_dirty = 1;
    gr->alpha_cut = 1;      /* default: foliage-style alpha test */
    gr->gpu_cap = 0;
#ifndef VITA
    build_vao(gr);
    group_build_lod(gr);
#endif
    gr->active = 1;
    return idx;
}

int g3d_instances_create_skinned(void *mesh, void *texture, void *model) {
    G3DMesh *m = (G3DMesh *)mesh;
    G3DModel *mo = (G3DModel *)model;
    if (!m || !mo || !inst_init()) return -1;
    if (!m->bind_pos || !m->bind_nrm || !m->vjoints || !m->vweights) return -1;  /* not skinnable */
    int idx = -1;
    for (int i = 1; i < MAX_GROUPS; i++)
        if (!g_inst.g[i].active) { idx = i; break; }
    if (idx < 0) return -1;
    Group *gr = &g_inst.g[idx];
    memset(gr, 0, sizeof(Group));
    gr->mesh = m;
    G3DTexture *t = (G3DTexture *)texture;
    gr->tex = (t && (intptr_t)t != -1) ? t->gl_handle : 0;
    gr->cap = 256;
    gr->mats = (float *)malloc((size_t)gr->cap * 16 * sizeof(float));
    gr->visible = (float *)malloc((size_t)gr->cap * 16 * sizeof(float));
    gr->max_dist = 250.0f; gr->shadow_dist = -1.0f;
    gr->cull_src = -1;
    gr->cells = NULL; gr->cell_start = NULL; gr->cell_y = NULL;
    gr->cside = 0; gr->grid_dirty = 1;
    gr->alpha_cut = 1;      /* creatures with alpha textures still discard transparent bg */
    gr->skinned = 1;
    gr->skin_model = mo;
#ifndef VITA
    build_vao_skinned(gr);
    group_build_lod(gr);   /* far instances -> static decimated bind pose */
#endif
    gr->active = 1;
    return idx;
}

/* Distributes the instances in cells by their XZ position. Count first and
   place afterwards (counting sort): a single allocation pass instead of a list
   per cell. */
static void group_build_grid(Group *gr) {
    free(gr->cells); free(gr->cell_start); free(gr->cell_y);
    gr->cells = NULL; gr->cell_start = NULL; gr->cell_y = NULL; gr->cside = 0;
    gr->grid_dirty = 0;
    if (gr->count < 64) return;      /* with few of them, the grid costs more than it saves */

    float mnx=1e30f, mnz=1e30f, mxx=-1e30f, mxz=-1e30f;
    gr->cscale = 1.0f;
    for (int n = 0; n < gr->count; n++) {
        float *m = &gr->mats[n*16];
        float sc = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]); if (sc > gr->cscale) gr->cscale = sc;
        if (m[12]<mnx) mnx=m[12]; if (m[12]>mxx) mxx=m[12];
        if (m[14]<mnz) mnz=m[14]; if (m[14]>mxz) mxz=m[14];
    }
    float w = mxx-mnx, d = mxz-mnz;
    float ext = (w>d?w:d); if (ext < 1.0f) ext = 1.0f;
    /* ~16 instances per cell: enough for discarding to pay off, not so many that
       the grid takes more than the data. */
    int side = (int)sqrtf((float)gr->count / 16.0f);
    if (side < 2) side = 2; if (side > 64) side = 64;

    int nc = side*side;
    gr->cell_start = (int*)calloc((size_t)nc+1, sizeof(int));
    gr->cells      = (int*)malloc((size_t)gr->count * sizeof(int));
    gr->cell_y     = (float*)malloc((size_t)nc * 2 * sizeof(float));
    if (!gr->cell_start || !gr->cells || !gr->cell_y) {
        free(gr->cells); free(gr->cell_start); free(gr->cell_y);
        gr->cells=NULL; gr->cell_start=NULL; gr->cell_y=NULL; return;
    }
    gr->cside = side; gr->cmin[0]=mnx; gr->cmin[1]=mnz;
    gr->ccell = ext / (float)side + 1e-4f;

    for (int i = 0; i < nc; i++) { gr->cell_y[i*2]=1e30f; gr->cell_y[i*2+1]=-1e30f; }
    #define CELL_OF(n) ({ float *mm=&gr->mats[(n)*16]; \
        int ci=(int)((mm[12]-gr->cmin[0])/gr->ccell); \
        int cj=(int)((mm[14]-gr->cmin[1])/gr->ccell); \
        if(ci<0)ci=0; if(ci>=side)ci=side-1; \
        if(cj<0)cj=0; if(cj>=side)cj=side-1; cj*side+ci; })
    for (int n = 0; n < gr->count; n++) gr->cell_start[CELL_OF(n)+1]++;
    for (int i = 0; i < nc; i++) gr->cell_start[i+1] += gr->cell_start[i];
    int *fill = (int*)calloc((size_t)nc, sizeof(int));
    if (!fill) return;
    for (int n = 0; n < gr->count; n++) {
        int c = CELL_OF(n);
        gr->cells[gr->cell_start[c] + fill[c]++] = n;
        float y = gr->mats[n*16+13];
        if (y < gr->cell_y[c*2])   gr->cell_y[c*2]   = y;
        if (y > gr->cell_y[c*2+1]) gr->cell_y[c*2+1] = y;
    }
    free(fill);
    #undef CELL_OF
}

int g3d_instances_add(int group, float x, float y, float z,
                      float yaw_deg, float scale) {
    if (group < 0 || group >= MAX_GROUPS || !g_inst.g[group].active) return -1;
    Group *gr = &g_inst.g[group];
    if (gr->count >= gr->cap) {
        /* It grows with temporaries and the capacity only rises if all of them grow: without memory the copy is
           not added (-1) and the group stays as it was (before: NULL pointers and a leak). A buffer that already
           grew and another that did not is valid: both have at least the old capacity. */
        int ncap = gr->cap * 2;
        size_t nbytes = (size_t)ncap * 16 * sizeof(float);
        float *nm = (float *)realloc(gr->mats, nbytes);
        if (!nm) return -1;
        gr->mats = nm;
        float *nv = (float *)realloc(gr->visible, nbytes);
        if (!nv) return -1;
        gr->visible = nv;
        /* The LOD buffer grows with the other two. It stayed at the initial capacity
           (256) while the group kept growing, and drawing wrote out of bounds:
           with more than 256 copies and LOD on, the game closed. It was latent
           because LOD came off by default and nothing turned it on. */
        if (gr->lod_visible) {
            float *nl = (float *)realloc(gr->lod_visible, nbytes);
            if (!nl) return -1;
            gr->lod_visible = nl;
        }
        gr->cap = ncap;
    }
    Mat4 m = mat4_trs(vec3_make(x, y, z),
                      quat_from_euler(0.0f, yaw_deg * 3.14159265f / 180.0f, 0.0f),
                      vec3_make(scale, scale, scale));
    for (int k = 0; k < 16; k++)
        gr->mats[gr->count * 16 + k] = m.m[k];
    gr->count++;
    gr->dirty = 1;
    gr->gd_dirty = 1;
    gr->grid_dirty = 1;
    return gr->count - 1;
}

/* Update an existing instance in place (no append). Lets one-process-per-object
   code (BennuGD idiom) own a stable slot for its whole life and just refresh its
   transform each frame, while still drawing the whole group in one call. */
void g3d_instances_set(int group, int index, float x, float y, float z,
                       float yaw_deg, float scale) {
    if (group < 0 || group >= MAX_GROUPS || !g_inst.g[group].active) return;
    Group *gr = &g_inst.g[group];
    if (index < 0 || index >= gr->count) return;
    Mat4 m = mat4_trs(vec3_make(x, y, z),
                      quat_from_euler(0.0f, yaw_deg * 3.14159265f / 180.0f, 0.0f),
                      vec3_make(scale, scale, scale));
    for (int k = 0; k < 16; k++)
        gr->mats[index * 16 + k] = m.m[k];
    gr->dirty = 1;
    gr->gd_dirty = 1;
    /* The culling grid stores which cell each copy falls in: if it moves and the grid is not rebuilt, the copy keeps
       being culled with the box of its old cell (something that changes place disappears when it leaves it). */
    gr->grid_dirty = 1;
}

void g3d_instances_set_wind(int group, float strength) {
    if (group >= 0 && group < MAX_GROUPS && g_inst.g[group].active)
        g_inst.g[group].wind = strength;
}
void g3d_instances_set_alpha_cut(int group, int enabled) {
    if (group < 0 || group >= MAX_GROUPS || !g_inst.g[group].active) return;
    Group *gr = &g_inst.g[group];
    enabled = enabled ? 1 : 0;
    if (gr->alpha_cut == enabled) return;
    gr->alpha_cut = enabled;
#ifndef VITA
    /* its simplified meshes depend on it (foliage is pruned, solids clustered): rebuild them */
    if (!gr->skinned && gr->mesh) {
        group_free_gpu(gr);
        if (gr->lod_mesh) { g3d_mesh_free(gr->lod_mesh); gr->lod_mesh = NULL; }
        free(gr->lod_visible); gr->lod_visible = NULL;
        build_vao(gr);
        group_build_lod(gr);
    }
#endif
}
/* Makes `group` reuse the culling of `src` instead of computing its own.
   Only valid if both have exactly the same transforms, which is the case of the
   pieces of the same instanced model. */
void g3d_instances_share_cull(int group, int src) {
    if (group < 0 || group >= MAX_GROUPS || !g_inst.g[group].active) return;
    if (src < 0 || src >= MAX_GROUPS || src == group) { g_inst.g[group].cull_src = -1; return; }
    g_inst.g[group].cull_src = src;
}

void g3d_instances_set_distance(int group, float dist) {
    if (group >= 0 && group < MAX_GROUPS && g_inst.g[group].active)
        g_inst.g[group].max_dist = (dist > 1.0f) ? dist : 1.0f;
}
/* Distance from which this group is drawn with its simplified mesh, without touching the global one (G3D_SET_LOD also
   simplifies the whole models of the scene). 0 = back to the global one. */
void g3d_instances_set_shadow(int group, float dist) {
    if (group > 0 && group < MAX_GROUPS && g_inst.g[group].active) g_inst.g[group].shadow_dist = dist;
}
void g3d_instances_set_lod(int group, float dist) {
    if (group >= 0 && group < MAX_GROUPS && g_inst.g[group].active)
        g_inst.g[group].lod_dist = (dist > 0.0f) ? dist : 0.0f;
}
void g3d_instances_clear(int group) {
    if (group >= 0 && group < MAX_GROUPS && g_inst.g[group].active)
        g_inst.g[group].count = 0;
}
/* Return the slot, not just empty it.
   The group pool is fixed (MAX_GROUPS) and _clear leaves the group TAKEN: that is
   for filling it again (painting vegetation is iterative), but whoever no longer
   wants it has to release it. Without this, every clear of the scattering --
   loading a scene, opening a project -- took its slots forever, and after a few
   loads none was left: you kept scattering and nothing new appeared, without a
   single message. */
void g3d_instances_destroy(int group) {
    if (group < 0 || group >= MAX_GROUPS) return;
    Group *gr = &g_inst.g[group];
    if (!gr->active) return;
#ifndef VITA
    group_free_gpu(gr);
    if (gr->lod_mesh) { g3d_mesh_free(gr->lod_mesh); gr->lod_mesh = NULL; }   /* its own (it leaked) */
#endif
    free(gr->lod_visible); gr->lod_visible = NULL;
    free(gr->mats);   gr->mats = NULL;
    free(gr->visible); gr->visible = NULL;
    free(gr->cells);      gr->cells = NULL;
    free(gr->cell_start); gr->cell_start = NULL;
    free(gr->cell_y);     gr->cell_y = NULL;
    gr->count = 0; gr->cap = 0;
    gr->mesh = NULL; gr->tex = 0;
    gr->active = 0;
}
/* How many slots are left free. The editor uses it to warn before scattering
   silently stops working. */
int g3d_instances_free_slots(void) {
    int n = 0;
    for (int i = 0; i < MAX_GROUPS; i++) if (!g_inst.g[i].active) n++;
    return n;
}
int g3d_instances_count(int group) {
    if (group < 0 || group >= MAX_GROUPS || !g_inst.g[group].active) return 0;
    return g_inst.g[group].count;
}

/* ---- data-driven scatter (editor-facing population) -------------------- */

static unsigned int s_rng = 1;
static float frand(float a, float b) {
    s_rng = s_rng * 1103515245u + 12345u;
    float t = ((s_rng >> 16) & 0x7fff) / 32767.0f;
    return a + (b - a) * t;
}

int g3d_scatter_mesh(void *mesh, void *texture, void *terrain, int count,
                     float area, float smin, float smax, float wind,
                     unsigned int seed) {
    int g = g3d_instances_create(mesh, texture);
    if (g < 0) return -1;
    g3d_instances_set_wind(g, wind);
    G3DMesh *tm = (G3DMesh *)terrain;
    s_rng = seed ? seed : 1;
    for (int i = 0; i < count; i++) {
        float x = frand(-area, area);
        float z = frand(-area, area);
        float y = tm ? g3d_terrain_get_height(tm, x, z) : 0.0f;
        float yaw = frand(0.0f, 360.0f);
        float sc = frand(smin, smax);
        g3d_instances_add(g, x, y, z, yaw, sc);
    }
    return g;
}

int g3d_scatter_model(void *modelv, void *terrain, int count, float area,
                      float target_h, float scale_var, float wind,
                      unsigned int seed) {
    G3DModel *m = (G3DModel *)modelv;
    if (!m || m->mesh_count == 0) return -1;
    /* model height = max Y extent across submeshes */
    float ymin = m->meshes[0].aabb_min[1], ymax = m->meshes[0].aabb_max[1];
    for (uint32_t s = 1; s < m->mesh_count; s++) {
        if (m->meshes[s].aabb_min[1] < ymin) ymin = m->meshes[s].aabb_min[1];
        if (m->meshes[s].aabb_max[1] > ymax) ymax = m->meshes[s].aabb_max[1];
    }
    float h = ymax - ymin;
    if (h <= 0.0f) h = 1.0f;
    float base = target_h / h;
    float smin = base * (1.0f - scale_var);
    float smax = base * (1.0f + scale_var);
    int first = -1;
    for (uint32_t s = 0; s < m->mesh_count; s++) {
        void *tex = m->mesh_textures ? m->mesh_textures[s] : NULL;
        /* same seed per submesh -> identical placement so parts line up */
        int g = g3d_scatter_mesh(&m->meshes[s], tex, terrain, count, area,
                                 smin, smax, wind, seed);
        if (first < 0) first = g;
    }
    return first;
}

void g3d_instances_render_depth(Mat4 light_space) {
    if (!g_inst.initialized || !g_inst.depth_shader) return;
#ifndef VITA
    int any = 0;
    for (int i = 0; i < MAX_GROUPS; i++) if (g_inst.g[i].active && g_inst.g[i].count) any = 1;
    if (!any) return;

    float now = (float)g3d_ticks() / 1000.0f;
    g3d_shader_use(g_inst.depth_shader);
    g3d_shader_set_mat4(g_inst.depth_shader, "uLightSpace", light_space);
    g3d_shader_set_float(g_inst.depth_shader, "uTime", now);
    set_wind_v(g_inst.depth_shader);
    g3d_shader_use(g_inst.skin_depth_shader);
    g3d_shader_set_mat4(g_inst.skin_depth_shader, "uLightSpace", light_space);

    /* Camera (to choose the full or low-poly mesh) and scale of the light's orthographic projection. */
    G3DCamera *cam = g3d_renderer_get_camera();
    Vec3 cp = cam ? cam->position : vec3_make(0.0f, 0.0f, 0.0f);
    /* In the shadow, far detail is not noticeable: without a LOD set by the game, simple mesh from 60 m. */
    /* Per group (below): that distance or the group's if smaller; and beyond 2.5 times, an even coarser mesh (in the far
       cascade texels measure ~30 cm). */
    float shlod = g_shadow_lod > 0.0f ? g_shadow_lod : g_lod_dist > 0.0f ? g_lod_dist : 60.0f;
    const float *L = light_space.m;
    float lsx = sqrtf(L[0]*L[0] + L[4]*L[4] + L[8]*L[8]);
    float lsy = sqrtf(L[1]*L[1] + L[5]*L[5] + L[9]*L[9]);
    float lsxy = lsx > lsy ? lsx : lsy;
    /* which cascade it is: each one has its fixed size; the first to arrive (the near one, every frame) uses set 0 */
    static float esc0 = 0.0f;
    if (esc0 <= 0.0f) esc0 = lsxy;
    int c = fabsf(lsxy - esc0) <= esc0 * 0.01f ? 0 : 1;

    float minr = sh_min_r();
    int gd = gd_on();
    if (gd) {   /* static groups: culled and LOD-picked on the GPU, indirect draws */
        gd_assign();
        gd_cull_all(1 + c, 1, NULL, cp, &light_space, lsxy, shlod);
        g3d_shader_use(gd_depth);
        g3d_shader_set_mat4(gd_depth, "uLightSpace", light_space);
        g3d_shader_set_float(gd_depth, "uTime", now);
        set_wind_v(gd_depth);
        for (int i = 1; i < MAX_GROUPS; i++) {
            Group *p = &g_inst.g[i];
            if (!p->gd_master) continue;
            Group *m = &g_inst.g[p->gd_master];
            if (m->gd_shmax <= 0.0f) continue;
            g3d_shader_set_float(gd_depth, "uWind", p->wind); g3d_shader_set_float(gd_depth, "uLeaf", p->alpha_cut ? 1.0f : 0.0f);
            rhi_buffer_bind_storage(m->gd_mats, 0);
            int nk = m->gd_shlod ? 3 : m->gd_lod ? 2 : 1;
            for (int k = 0; k < nk; k++) rhi_draw_indexed_indirect(gd_geom(p, m, k, 1), RHI_TOPO_TRIANGLES, g_gd_args, gd_cmd_off(p, 1 + c, k));
        }
    }

    for (int i = 0; i < MAX_GROUPS; i++) {
        Group *gr = &g_inst.g[i];
        if (!gr->active || gr->count == 0) continue;
        if (gd && gr->gd_master) continue;
        float shd = group_shadow_dist(gr), shd2 = shd * shd;
        if (shd <= 0.0f) continue;
        if (!gr->skinned) {
            if (gr->sh_cap < gr->count) {
                /* as when adding: sh_cap only rises if the three grow; otherwise this group casts no shadow this
                   frame (and it is retried on the next) */
                size_t nb = (size_t)gr->cap * 64;
                float *a = (float *)realloc(gr->sh_near, nb); if (a) gr->sh_near = a;
                float *b = a ? (float *)realloc(gr->sh_far, nb) : NULL; if (b) gr->sh_far = b;
                float *d = b ? (float *)realloc(gr->sh_ffar, nb) : NULL; if (d) gr->sh_ffar = d;
                if (!d) continue;
                gr->sh_cap = gr->cap;
            }
            if (!gr->vao_sh[c]) {
                gr->sh_vbo[c] = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, 0, NULL);
                gr->vao_sh[c] = inst_geometry(&LAY_MESH_POS, gr->mesh->rhi_vb, gr->sh_vbo[c], gr->mesh->rhi_ib);
                if (gr->lod_mesh) {
                    gr->shf_vbo[c] = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, 0, NULL);
                    gr->vao_shf[c] = inst_geometry(&LAY_MESH, gr->lod_mesh->rhi_vb, gr->shf_vbo[c], gr->lod_mesh->rhi_ib);
                    if (!gr->sh_lod) gr->sh_lod = group_shadow_lod_mesh(gr);
                    if (gr->sh_lod && gr->sh_lod->index_count < gr->lod_mesh->index_count) {
                        gr->shff_vbo[c] = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, 0, NULL);
                        gr->vao_shff[c] = inst_geometry(&LAY_MESH, gr->sh_lod->rhi_vb, gr->shff_vbo[c], gr->sh_lod->rhi_ib);
                    }
                }
            }
            /* radius of the mesh (in its space) */
            float ex = gr->mesh->aabb_max[0] - gr->mesh->aabb_min[0];
            float ey = gr->mesh->aabb_max[1] - gr->mesh->aabb_min[1];
            float ez = gr->mesh->aabb_max[2] - gr->mesh->aabb_min[2];
            float rad = 0.5f * sqrtf(ex*ex + ey*ey + ez*ez);
            float cyo = 0.5f * (gr->mesh->aabb_max[1] + gr->mesh->aabb_min[1]);
            float gl = (gr->lod_dist > 0.0f && gr->lod_dist < shlod) ? gr->lod_dist : shlod;
            float glod2 = gl * gl, glod3 = glod2 * 6.25f;
            float lk = gr->lod_dist > 0.0f ? 0.0f : lod_screen_k(cam);
            int nn = 0, nf = 0, nff = 0, use_lod = (gr->vao_shf[c] != NULL), use_ff = (gr->vao_shff[c] != NULL);
            /* By cells of the group's grid, as the camera pass: a cell outside the cascade is skipped whole. Walking
               every instance of every group in each cascade was ~9 % of the frame's CPU in a big world. */
            if (gr->grid_dirty) group_build_grid(gr);
            int ncells = gr->cside ? gr->cside * gr->cside : 1;
            for (int cc = 0; cc < ncells; cc++) {
            int t0 = 0, t1 = gr->count;
            if (gr->cside) {
                t0 = gr->cell_start[cc]; t1 = gr->cell_start[cc + 1];
                if (t0 >= t1) continue;
                int ci = cc % gr->cside, cj = cc / gr->cside;
                /* the cell's box, padded with the size of the model itself (as the camera pass) */
                float ps = gr->cscale > 1.0f ? gr->cscale : 1.0f;
                float hx = 0.5f * gr->ccell + ex * ps, hz = 0.5f * gr->ccell + ez * ps;
                float bx = gr->cmin[0] + (ci + 0.5f) * gr->ccell, bz = gr->cmin[1] + (cj + 0.5f) * gr->ccell;
                float y0 = gr->cell_y[cc * 2] - (fabsf(gr->mesh->aabb_min[1]) + ey) * ps, y1 = gr->cell_y[cc * 2 + 1] + (fabsf(gr->mesh->aabb_max[1]) + ey) * ps;
                float by = 0.5f * (y0 + y1), hy = 0.5f * (y1 - y0);
                float ccx = L[0]*bx + L[4]*by + L[8]*bz + L[12], ccy = L[1]*bx + L[5]*by + L[9]*bz + L[13];
                float rx = fabsf(L[0])*hx + fabsf(L[4])*hy + fabsf(L[8])*hz, ry = fabsf(L[1])*hx + fabsf(L[5])*hy + fabsf(L[9])*hz;
                if (ccx + rx < -1.0f || ccx - rx > 1.0f || ccy + ry < -1.0f || ccy - ry > 1.0f) continue;
            }
            for (int t = t0; t < t1; t++) {
                int n = gr->cside ? gr->cells[t] : t;
                const float *m = &gr->mats[n * 16];
                float s = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]);
                float wx = m[12], wy = m[13] + cyo * s, wz = m[14];
                float cx = L[0]*wx + L[4]*wy + L[8]*wz + L[12];
                float cy = L[1]*wx + L[5]*wy + L[9]*wz + L[13];
                float r = rad * s * lsxy;
                if (r < minr) continue;
                if (cx < -1.0f - r || cx > 1.0f + r || cy < -1.0f - r || cy > 1.0f + r) continue;
                float dx = m[12] - cp.x, dy = m[13] - cp.y, dz = m[14] - cp.z;
                float d2 = dx*dx + dy*dy + dz*dz;
                if (d2 > shd2) continue;
                if (lk > 0.0f) {   /* LOD by size on screen, per instance */
                    float L1 = rad * s * lk; if (L1 > gl) L1 = gl;
                    glod2 = L1 * L1; glod3 = glod2 * 6.25f;
                }
                if (use_ff && d2 >= glod3) memcpy(&gr->sh_ffar[nff++ * 16], m, 64);
                else if (use_lod && d2 >= glod2) memcpy(&gr->sh_far[nf++ * 16], m, 64);
                else memcpy(&gr->sh_near[nn++ * 16], m, 64);
            }
            }   /* end of the cell loop */
            g3d_shader_use(g_inst.depth_shader);
            g3d_shader_set_float(g_inst.depth_shader, "uWind", gr->wind); g3d_shader_set_float(g_inst.depth_shader, "uLeaf", gr->alpha_cut ? 1.0f : 0.0f);
            if (nn > 0) {
                rhi_buffer_respecify(gr->sh_vbo[c], (size_t)nn * 64, gr->sh_near);
                rhi_draw_indexed_instanced(gr->vao_sh[c], RHI_TOPO_TRIANGLES, gr->mesh->index_count, 0, (uint32_t)nn);
            }
            if (nf > 0) {
                rhi_buffer_respecify(gr->shf_vbo[c], (size_t)nf * 64, gr->sh_far);
                rhi_draw_indexed_instanced(gr->vao_shf[c], RHI_TOPO_TRIANGLES, gr->lod_mesh->index_count, 0, (uint32_t)nf);
            }
            if (nff > 0) {
                rhi_buffer_respecify(gr->shff_vbo[c], (size_t)nff * 64, gr->sh_ffar);
                rhi_draw_indexed_instanced(gr->vao_shff[c], RHI_TOPO_TRIANGLES, gr->sh_lod->index_count, 0, (uint32_t)nff);
            }
            continue;
        }
        if (gr->skinned && gr->skin_model && gr->skin_vbo) {
            /* animated crowd: only the copies inside this cascade's window (they were all drawn into every cascade:
               a whole circuit's public in the 60 m one, ~1 ms of GPU in DemoRuta) */
            if (gr->sh_cap < gr->count) {
                size_t nb = (size_t)gr->cap * 64;
                float *a = (float *)realloc(gr->sh_near, nb); if (a) gr->sh_near = a;
                float *b = a ? (float *)realloc(gr->sh_far, nb) : NULL; if (b) gr->sh_far = b;
                float *d = b ? (float *)realloc(gr->sh_ffar, nb) : NULL; if (d) gr->sh_ffar = d;
                if (!d) continue;
                gr->sh_cap = gr->cap;
            }
            if (!gr->vao_sh[c]) {
                gr->sh_vbo[c] = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, 0, NULL);
                gr->vao_sh[c] = inst_geometry(&LAY_SKIN_SHADOW, gr->skin_vbo, gr->sh_vbo[c], gr->mesh->rhi_ib);
            }
            float ex = gr->mesh->aabb_max[0] - gr->mesh->aabb_min[0];
            float ey = gr->mesh->aabb_max[1] - gr->mesh->aabb_min[1];
            float ez = gr->mesh->aabb_max[2] - gr->mesh->aabb_min[2];
            float rad = 0.75f * sqrtf(ex*ex + ey*ey + ez*ez);          /* 1.5 times the rest pose's: arms move */
            float cyo = 0.5f * (gr->mesh->aabb_max[1] + gr->mesh->aabb_min[1]);
            int nn = 0;
            for (int n = 0; n < gr->count; n++) {
                const float *m = &gr->mats[n * 16];
                float sc = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]);
                float wx = m[12], wy = m[13] + cyo * sc, wz = m[14];
                float cx = L[0]*wx + L[4]*wy + L[8]*wz + L[12];
                float cy = L[1]*wx + L[5]*wy + L[9]*wz + L[13];
                float r = rad * sc * lsxy;
                if (cx < -1.0f - r || cx > 1.0f + r || cy < -1.0f - r || cy > 1.0f + r) continue;
                float dx = m[12] - cp.x, dy = m[13] - cp.y, dz = m[14] - cp.z;
                if (dx*dx + dy*dy + dz*dz > shd2) continue;
                memcpy(&gr->sh_near[nn++ * 16], m, 64);
            }
            if (nn == 0) continue;
            g3d_shader_use(g_inst.skin_depth_shader);
            g3d_shader_set_mat4_array(g_inst.skin_depth_shader, "uBones", gr->skin_model->joint_matrix, gr->skin_model->joint_count < INST_MAX_BONES ? gr->skin_model->joint_count : INST_MAX_BONES);
            g3d_shader_set_vec3(g_inst.skin_depth_shader, "uSkinOffset", vec3_make(gr->skin_model->skin_offset[0], gr->skin_model->skin_offset[1], gr->skin_model->skin_offset[2]));
            g3d_shader_set_int(g_inst.skin_depth_shader, "uBoneCount", gr->skin_model->joint_count < INST_MAX_BONES ? gr->skin_model->joint_count : INST_MAX_BONES);
            rhi_buffer_respecify(gr->sh_vbo[c], (size_t)nn * 64, gr->sh_near);
            rhi_draw_indexed_instanced(gr->vao_sh[c], RHI_TOPO_TRIANGLES, gr->mesh->index_count, 0, (uint32_t)nn);
            continue;
        }
        ensure_all_uploaded(gr);
        if (gr->skinned && gr->skin_model) {
            g3d_shader_use(g_inst.skin_depth_shader);
            g3d_shader_set_mat4_array(g_inst.skin_depth_shader, "uBones", gr->skin_model->joint_matrix, gr->skin_model->joint_count < INST_MAX_BONES ? gr->skin_model->joint_count : INST_MAX_BONES);
            g3d_shader_set_vec3(g_inst.skin_depth_shader, "uSkinOffset", vec3_make(gr->skin_model->skin_offset[0], gr->skin_model->skin_offset[1], gr->skin_model->skin_offset[2]));
            g3d_shader_set_int(g_inst.skin_depth_shader, "uBoneCount", gr->skin_model->joint_count < INST_MAX_BONES ? gr->skin_model->joint_count : INST_MAX_BONES);
        } else {
            g3d_shader_use(g_inst.depth_shader);
            g3d_shader_set_float(g_inst.depth_shader, "uWind", gr->wind); g3d_shader_set_float(g_inst.depth_shader, "uLeaf", gr->alpha_cut ? 1.0f : 0.0f);
        }
        rhi_draw_indexed_instanced(gr->vao_shadow, RHI_TOPO_TRIANGLES, gr->mesh->index_count, 0, (uint32_t)gr->count);
    }
    rhi_geometry_unbind();
#endif
}

/* The sun, the sky's ambient, the fog and the shadow cascades on one of these programs: the same light for every kind of
   instance (and for the grass of libmod_3d_grass.c, which draws with a variant of inst_frag). */
static void set_wind_v(G3DShaderProgram *sp) {
    extern void g3d_weather_wind_dir(float out[4]);
    float w[4]; g3d_weather_wind_dir(w);
    g3d_shader_set_vec4(sp, "uWindV", (Vec4){ w[0], w[1], w[2], w[3] });
}
static void inst_lighting(G3DShaderProgram *sp, G3DCamera *camera, Mat4 view, Mat4 proj, int skinned) {
    Vec3 ldir = vec3_make(-0.4f, -0.8f, -0.4f);
    Vec3 lcol = vec3_make(1.0f, 1.0f, 0.95f);
    int lc = 0; int *lids = g3d_scene_impl_get_lights(&lc);
    for (int i = 0; i < lc; i++) {
        G3DLight *l = g3d_light_impl_get(lids[i]);
        if (l && l->type == G3D_LIGHT_TYPE_DIRECTIONAL) {
            ldir = l->direction;
            lcol = vec3_scale(vec3_make(l->color[0], l->color[1], l->color[2]), l->intensity);
            break;
        }
    }
    float now = (float)g3d_ticks() / 1000.0f;
    int shadows = g3d_renderer_shadows_on();
    g3d_shader_use(sp);
    g3d_shader_set_mat4(sp, "uView", view);
    g3d_shader_set_mat4(sp, "uProjection", proj);
    g3d_shader_set_float(sp, "uTime", now);
    set_wind_v(sp);
    {   extern float g3d_weather_get_snow(void);
        g3d_shader_set_float(sp, "uSnow", !skinned ? g3d_weather_get_snow() : 0.0f); }
    g3d_shader_set_vec3(sp, "uLightDir", ldir);
    g3d_shader_set_vec3(sp, "uLightColor", lcol);
    /* The ambient comes from the SKY, not from a fixed value. It was pinned at
       0.40, so vegetation kept 40% of its color whatever happened: at night it
       stayed just as bright and it looked like the sun did not affect it. As
       the sky is driven by the day/night cycle itself, with this the
       vegetation darkens with the rest of the scene. */
    float amb[3] = { 0.40f, 0.42f, 0.45f };
    g3d_sky_get_ambient(amb);
    g3d_shader_set_vec3(sp, "uAmbient", vec3_make(amb[0], amb[1], amb[2]));
    {   int fen = 0; Vec3 fcol = vec3_make(0.7f, 0.78f, 0.88f); float fst = 0.0f, fnd = 1.0f;
        g3d_renderer_get_fog(&fen, &fcol, &fst, &fnd);
        g3d_shader_set_int(sp, "uFogEnabled", fen);
        g3d_shader_set_vec3(sp, "uFogColor", fcol);
        g3d_shader_set_float(sp, "uFogStart", fst);
        g3d_shader_set_float(sp, "uFogEnd", fnd);
        g3d_shader_set_vec3(sp, "uCamPos", camera->position); }
    if (shadows) {
        g3d_shader_set_int(sp, "uShadowMap", 1);
        g3d_shader_set_mat4(sp, "uLightSpace", g3d_renderer_light_space());
        g3d_shader_set_mat4(sp, "uLightSpace2", g3d_renderer_light_space2());
        g3d_shader_set_int(sp, "uHasShadow", 1);
    } else {
        g3d_shader_set_int(sp, "uHasShadow", 0);
    }
}
void g3d_instances_bind_lighting(G3DShaderProgram *sp, G3DCamera *camera, Mat4 view, Mat4 proj) {
    if (g3d_renderer_shadows_on()) { g3d_renderer_bind_shadow(1); glActiveTexture(GL_TEXTURE0); }
    inst_lighting(sp, camera, view, proj, 0);
}
/* inst_frag with its own inputs and albedo: `decl` goes after the inputs, `albedo` replaces where the color comes from. */
char *g3d_instances_frag_variant(const char *decl, const char *albedo) {
    const char *in_at = "in vec3 vWP;\n", *al = "vec3(0.4, 0.6, 0.3)";
    const char *pi = strstr(inst_frag, in_at), *pa = strstr(inst_frag, al);
    if (!pi || !pa || pa < pi) return NULL;
    pi += strlen(in_at);
    size_t n = strlen(inst_frag) + strlen(decl) + strlen(albedo) + 8;
    char *o = (char *)malloc(n); if (!o) return NULL;
    snprintf(o, n, "%.*s%s%.*s%s%s", (int)(pi - inst_frag), inst_frag, decl, (int)(pa - pi), pi, albedo, pa + strlen(al));
    return o;
}

void g3d_instances_render_all(G3DCamera *camera, int flip_y) {
    if (!g_inst.initialized || !g_inst.shader || !camera) return;
#ifndef VITA
    int any = 0;
    for (int i = 0; i < MAX_GROUPS; i++) if (g_inst.g[i].active && g_inst.g[i].count) any = 1;
    if (!any) return;

    g3d_camera_update(camera);
    g3d_camera_update_frustum(camera);
    Vec3 cp = camera->position;

    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) {
        proj.m[1] = -proj.m[1]; proj.m[5] = -proj.m[5];
        proj.m[9] = -proj.m[9]; proj.m[13] = -proj.m[13];
    }

    int shadows = g3d_renderer_shadows_on();
    if (shadows) { g3d_renderer_bind_shadow(1); glActiveTexture(GL_TEXTURE0); }
    int gd = gd_on();
    int imp = gd && g_imp_screen > 0.0f && imp_draw;
    G3DShaderProgram *shaders2[4] = { g_inst.shader, g_inst.skin_shader, gd_shader, imp_draw };
    for (int s = 0; s < (imp ? 4 : gd ? 3 : 2); s++) inst_lighting(shaders2[s], camera, view, proj, s == 1);

    rhi_set_depth_test(1);
    rhi_set_depth_func(RHI_DEPTH_LEQUAL);
    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_set_cull(RHI_CULL_NONE);
    glActiveTexture(GL_TEXTURE0);

    if (gd) {   /* static groups: culled and LOD-picked on the GPU, indirect draws */
        gd_assign();
        float planes[24];
        for (int p = 0; p < 6; p++) for (int k = 0; k < 4; k++) planes[p * 4 + k] = camera->frustum_planes[p][k];
        gd_cull_all(0, 0, planes, cp, NULL, 0.0f, 0.0f);
        G3DShaderProgram *sp = gd_shader;
        g3d_shader_use(sp);
        for (int i = 1; i < MAX_GROUPS; i++) {
            Group *p = &g_inst.g[i];
            if (!p->gd_master) continue;
            Group *m = &g_inst.g[p->gd_master];
            g3d_shader_set_int(sp, "uAlphaCut", p->alpha_cut);
            if (p->tex) { rhi_texture_bind_gl(p->tex, 0); g3d_shader_set_int(sp, "uTex", 0); g3d_shader_set_int(sp, "uHasTex", 1); }
            else g3d_shader_set_int(sp, "uHasTex", 0);
            rhi_buffer_bind_storage(m->gd_mats, 0);
            g3d_shader_set_float(sp, "uWind", p->wind); g3d_shader_set_float(sp, "uLeaf", p->alpha_cut ? 1.0f : 0.0f);
            rhi_draw_indexed_indirect(gd_geom(p, m, 0, 0), RHI_TOPO_TRIANGLES, g_gd_args, gd_cmd_off(p, 0, 0));
            if (m->gd_lod) {   /* far ones: no sway, as on the CPU path */
                g3d_shader_set_float(sp, "uWind", 0.0f);
                rhi_draw_indexed_indirect(gd_geom(p, m, 1, 0), RHI_TOPO_TRIANGLES, g_gd_args, gd_cmd_off(p, 0, 1));
            }
            g3d_renderer_add_stats(m->gd_lod ? 2 : 1, 0);
        }
        if (imp) {   /* the far ones of the baked models: one quad each */
            g3d_shader_use(imp_draw);
            g3d_shader_set_int(imp_draw, "uImp", 0);
            for (int i = 1; i < MAX_GROUPS; i++) {
                Group *m = &g_inst.g[i];
                if (!m->gd_np || m->imp_state <= 0 || !m->imp_tex) continue;
                if (!m->imp_geo) {
                    rhi_vertex_layout l[2] = { LAY_QUAD, LAY_REF };
                    rhi_buffer *v[2] = { imp_vb, m->gd_refs };
                    m->imp_geo = rhi_geometry_create_multi(l, v, 2, imp_ib, RHI_INDEX_U32);
                    if (!m->imp_geo) { m->imp_state = -1; continue; }
                }
                rhi_texture_bind(m->imp_tex, 0);
                rhi_buffer_bind_storage(m->gd_mats, 0);
                rhi_uniform_vec4(imp_draw->rhi, "uSphere", m->gd_c[0], m->gd_c[1], m->gd_c[2], m->gd_r);
                rhi_draw_indexed_indirect(m->imp_geo, RHI_TOPO_TRIANGLES, g_gd_args, gd_cmd_off(m, 0, 2));
                g3d_renderer_add_stats(1, 0);
            }
        }
    }

    for (int i = 0; i < MAX_GROUPS; i++) {
        Group *gr = &g_inst.g[i];
        if (!gr->active || gr->count == 0) continue;
        if (gd && gr->gd_master) continue;

        /* CPU cull: keep instances within distance and in the frustum */
        float md2 = gr->max_dist * gr->max_dist;
        Vec3 amn = vec3_make(gr->mesh->aabb_min[0], gr->mesh->aabb_min[1], gr->mesh->aabb_min[2]);
        Vec3 amx = vec3_make(gr->mesh->aabb_max[0], gr->mesh->aabb_max[1], gr->mesh->aabb_max[2]);
        /* Pad the bind-pose AABB so animated geometry (crab legs, bird wings that
           swing well beyond the bind pose) near the frustum edge is not wrongly
           culled -> no pop/flicker. 80% bigger box. */
        {
            float cx=(amn.x+amx.x)*0.5f, cy=(amn.y+amx.y)*0.5f, cz=(amn.z+amx.z)*0.5f;
            float hx=(amx.x-amn.x)*0.9f, hy=(amx.y-amn.y)*0.9f, hz=(amx.z-amn.z)*0.9f;
            amn = vec3_make(cx-hx, cy-hy, cz-hz);
            amx = vec3_make(cx+hx, cy+hy, cz+hz);
        }
        /* Bin visible instances into NEAR (full/LOD0) and FAR (auto low-poly). */
        float gld = gr->lod_dist > 0.0f ? gr->lod_dist : g_lod_dist;
        float lk = gr->lod_dist > 0.0f ? 0.0f : lod_screen_k(camera);
        if (gld <= 0.0f && lk > 0.0f) gld = 1.0e30f;   /* screen size alone decides */
        int use_lod = (gld > 0.0f && gr->lod_mesh && gr->lod_visible);
        float lod2 = gld * gld;
        float lrad = 0.5f * sqrtf((amx.x-amn.x)*(amx.x-amn.x) + (amx.y-amn.y)*(amx.y-amn.y) + (amx.z-amn.z)*(amx.z-amn.z)) / 1.8f;   /* the box was padded 1.8x above */
        int vis = 0, visf = 0;
        /* Sibling pieces: the culling already done by the first one is copied. */
        /* Only shared if this piece can draw EXACTLY the same as the master. A tiny
           piece does not generate a low-poly mesh, and inheriting its far count
           sent it to draw with a buffer that does not exist -- the game closed. */
        if (gr->cull_src >= 0 && g_inst.g[gr->cull_src].active &&
            g_inst.g[gr->cull_src].count == gr->count &&
            gr->cap >= g_inst.g[gr->cull_src].cap &&
            (!g_inst.g[gr->cull_src].visf_count ||
             (gr->lod_mesh && gr->lod_visible && gr->lod_vao))) {
            Group *ms = &g_inst.g[gr->cull_src];
            vis = ms->vis_count; visf = ms->visf_count;
            if (vis > 0)  memcpy(gr->visible, ms->visible, (size_t)vis * 16 * sizeof(float));
            if (visf > 0) memcpy(gr->lod_visible, ms->lod_visible, (size_t)visf * 16 * sizeof(float));
            goto subir_al_gpu;
        }
        if (gr->grid_dirty) group_build_grid(gr);

        /* Walk BY CELLS: if a whole cell is outside, its instances are not touched.
           Without this they were all walked always, which is why lowering the
           draw distance changed nothing. */
        int ncells = gr->cside ? gr->cside * gr->cside : 1;
        for (int cc = 0; cc < ncells; cc++) {
            int t0 = 0, t1 = gr->count;
            if (gr->cside) {
                t0 = gr->cell_start[cc]; t1 = gr->cell_start[cc+1];
                if (t0 >= t1) continue;
                int ci = cc % gr->cside, cj = cc / gr->cside;
                /* Box of the cell, padded with the size of the model itself. */
                float ex = (amx.x - amn.x), ey = (amx.y - amn.y), ez = (amx.z - amn.z);
                Vec3 cmn = vec3_make(gr->cmin[0] + ci*gr->ccell - ex,
                                     gr->cell_y[cc*2] + amn.y - ey,
                                     gr->cmin[1] + cj*gr->ccell - ez);
                Vec3 cmx = vec3_make(gr->cmin[0] + (ci+1)*gr->ccell + ex,
                                     gr->cell_y[cc*2+1] + amx.y + ey,
                                     gr->cmin[1] + (cj+1)*gr->ccell + ez);
                /* Distance: the point of the box closest to the camera. */
                float qx = cp.x < cmn.x ? cmn.x : (cp.x > cmx.x ? cmx.x : cp.x);
                float qz = cp.z < cmn.z ? cmn.z : (cp.z > cmx.z ? cmx.z : cp.z);
                float qy = cp.y < cmn.y ? cmn.y : (cp.y > cmx.y ? cmx.y : cp.y);
                float ddx = qx-cp.x, ddy = qy-cp.y, ddz = qz-cp.z;
                if (ddx*ddx + ddy*ddy + ddz*ddz > md2) continue;
                if (!g3d_camera_frustum_contains_aabb(camera, cmn, cmx)) continue;
            }
        for (int t = t0; t < t1; t++) {
            int n = gr->cside ? gr->cells[t] : t;
            float *m = &gr->mats[n * 16];
            float ix = m[12], iy = m[13], iz = m[14];
            float dx = ix - cp.x, dy = iy - cp.y, dz = iz - cp.z;
            float d2 = dx*dx + dy*dy + dz*dz;
            if (d2 > md2) continue;
            /* world AABB ~ instance pos + scaled mesh AABB (scale from m[0]) */
            float s = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]);
            Vec3 wmn = vec3_make(ix + amn.x*s, iy + amn.y*s, iz + amn.z*s);
            Vec3 wmx = vec3_make(ix + amx.x*s, iy + amx.y*s, iz + amx.z*s);
            if (!g3d_camera_frustum_contains_aabb(camera, wmn, wmx)) continue;
            float il2 = lod2;
            if (lk > 0.0f) { float L = lrad * s * lk; if (L * L < il2) il2 = L * L; }
            if (use_lod && d2 >= il2) {
                for (int k = 0; k < 16; k++) gr->lod_visible[visf * 16 + k] = m[k];
                visf++;
            } else {
                for (int k = 0; k < 16; k++) gr->visible[vis * 16 + k] = m[k];
                vis++;
            }
        }

        }   /* end of the cell loop */

        /* The culled result is kept so sibling pieces can reuse it. */
        gr->vis_count = vis; gr->visf_count = visf;
subir_al_gpu:
        /* NEAR batch: full mesh (skinned if the group is skinned). */
        if (vis > 0) {
            if (vis > gr->gpu_cap || inst_orphan()) { if (vis > gr->gpu_cap) gr->gpu_cap = vis; rhi_buffer_respecify(gr->inst_vbo, (size_t)vis * 64, gr->visible); }
            else rhi_buffer_update(gr->inst_vbo, 0, (size_t)vis * 64, gr->visible);
            G3DShaderProgram *sp = gr->skinned ? g_inst.skin_shader : g_inst.shader;
            g3d_shader_use(sp);
            g3d_shader_set_int(sp, "uAlphaCut", gr->alpha_cut);
            if (gr->tex) { rhi_texture_bind_gl(gr->tex, 0); g3d_shader_set_int(sp, "uTex", 0); g3d_shader_set_int(sp, "uHasTex", 1); }
            else g3d_shader_set_int(sp, "uHasTex", 0);
            if (gr->skinned && gr->skin_model) {
                g3d_shader_set_mat4_array(sp, "uBones", gr->skin_model->joint_matrix, gr->skin_model->joint_count < INST_MAX_BONES ? gr->skin_model->joint_count : INST_MAX_BONES);
                g3d_shader_set_vec3(sp, "uSkinOffset", vec3_make(gr->skin_model->skin_offset[0], gr->skin_model->skin_offset[1], gr->skin_model->skin_offset[2]));
                g3d_shader_set_int(sp, "uBoneCount", gr->skin_model->joint_count < INST_MAX_BONES ? gr->skin_model->joint_count : INST_MAX_BONES);
            } else g3d_shader_set_float(sp, "uWind", gr->wind); g3d_shader_set_float(sp, "uLeaf", gr->alpha_cut ? 1.0f : 0.0f);
            rhi_draw_indexed_instanced(gr->vao, RHI_TOPO_TRIANGLES, gr->mesh->index_count, 0, (uint32_t)vis);
            g3d_renderer_add_stats(1, (gr->mesh->index_count / 3) * (uint32_t)vis);
        }

        /* FAR batch: auto-decimated STATIC mesh (never skinned -> cheap). */
        if (visf > 0) {
            if (visf > gr->lod_gpu_cap || inst_orphan()) { if (visf > gr->lod_gpu_cap) gr->lod_gpu_cap = visf; rhi_buffer_respecify(gr->lod_inst_vbo, (size_t)visf * 64, gr->lod_visible); }
            else rhi_buffer_update(gr->lod_inst_vbo, 0, (size_t)visf * 64, gr->lod_visible);
            G3DShaderProgram *sp = g_inst.shader;
            g3d_shader_use(sp);
            g3d_shader_set_int(sp, "uAlphaCut", gr->alpha_cut);
            if (gr->tex) { rhi_texture_bind_gl(gr->tex, 0); g3d_shader_set_int(sp, "uTex", 0); g3d_shader_set_int(sp, "uHasTex", 1); }
            else g3d_shader_set_int(sp, "uHasTex", 0);
            g3d_shader_set_float(sp, "uWind", 0.0f);
            rhi_draw_indexed_instanced(gr->lod_vao, RHI_TOPO_TRIANGLES, gr->lod_mesh->index_count, 0, (uint32_t)visf);
            g3d_renderer_add_stats(1, (gr->lod_mesh->index_count / 3) * (uint32_t)visf);
        }
    }
    rhi_geometry_unbind();
    if (gd && g_gd_ncmd) hiz_build(camera, flip_y);   /* this frame's opaque depth: the next frame's occlusion */
#endif
}

void g3d_instances_shutdown(void) {
#ifndef VITA
    for (int i = 0; i < MAX_GROUPS; i++) {
        Group *gr = &g_inst.g[i];
        if (!gr->active) continue;
        group_free_gpu(gr);
        free(gr->mats); free(gr->visible);
        gr->active = 0;
    }
    if (g_inst.shader) g3d_shader_free(g_inst.shader);
    rhi_buffer_destroy(g_gd_args); g_gd_args = NULL; g_gd_cap = g_gd_ncmd = 0;
    rhi_buffer_destroy(imp_vb); rhi_buffer_destroy(imp_ib); imp_vb = imp_ib = NULL;
    if (imp_bake) g3d_shader_free(imp_bake);
    if (imp_draw) g3d_shader_free(imp_draw);
    imp_bake = imp_draw = NULL; imp_failed = 0;
    rhi_texture_destroy(hiz_tex); rhi_texture_destroy(hiz_dummy); hiz_tex = hiz_dummy = NULL; hiz_ok = 0; hiz_dw = hiz_dh = 0;
    if (hiz_cs0) g3d_shader_free(hiz_cs0);
    if (hiz_csn) g3d_shader_free(hiz_csn);
    hiz_cs0 = hiz_csn = NULL; hiz_failed = 0;
#endif
    g_inst.shader = NULL;
    g_inst.initialized = 0;
}
