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
    "out vec3 vN;\n"
    "out vec2 vUV;\n"
    "out vec3 vWP;\n"
    "void main() {\n"
    "    mat4 M = mat4(iM0, iM1, iM2, iM3);\n"
    "    vec4 wp = M * vec4(position, 1.0);\n"
    /* altura sobre la base de la instancia en metros del mundo (no en unidades del modelo: un arbol modelado a 1000
       unidades se balanceaba metros) y fase por instancia (por vertice, la copa ondulaba a destiempo) */
    "    float sway = sin(uTime * 1.6 + iM3.x * 0.25 + iM3.z * 0.25)\n"
    "               * uWind * max(wp.y - iM3.y, 0.0) * 0.04;\n"
    "    wp.x += sway;\n"
    "    wp.z += sway * 0.5;\n"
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
    "uniform float uSnow;\n"         /* nieve cuajada (G3D_WEATHER_SNOW), solo en las que no tienen esqueleto */
    "out vec4 FragColor;\n"
    "float pcfA(vec2 uv, float cur, float bias) {\n"
    "    float sh = 0.0;\n"
    "    vec2 ts = 1.0 / vec2(textureSize(uShadowMap, 0));\n"
    "    for (int x = -1; x <= 1; x++)\n"
    "      for (int y = -1; y <= 1; y++)\n"
    "        sh += cur - bias > texture(uShadowMap, uv + vec2(x,y)*ts).r ? 1.0 : 0.0;\n"
    "    return sh / 9.0;\n"
    "}\n"
    "float shadowAt() {\n"                       /* dos cascadas en un atlas, como el shader principal */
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
    "    float d = max(dot(normalize(vN), normalize(-uLightDir)), 0.0);\n"
    "    float sh = shadowAt();\n"
    "    vec3 col = albedo * (uAmbient + uLightColor * d * (1.0 - sh * 0.7));\n"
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
    "void main() {\n"
    "    mat4 M = mat4(iM0, iM1, iM2, iM3);\n"
    "    vec4 wp = M * vec4(position, 1.0);\n"
    /* altura sobre la base de la instancia en metros del mundo (no en unidades del modelo: un arbol modelado a 1000
       unidades se balanceaba metros) y fase por instancia (por vertice, la copa ondulaba a destiempo) */
    "    float sway = sin(uTime * 1.6 + iM3.x * 0.25 + iM3.z * 0.25)\n"
    "               * uWind * max(wp.y - iM3.y, 0.0) * 0.04;\n"
    "    wp.x += sway; wp.z += sway * 0.5;\n"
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
    float lod_dist;           /* G3D_INSTANCES_SET_LOD: malla simplificada desde aqui (0 = la global de G3D_SET_LOD) */
    float max_dist;
    rhi_geometry *vao; rhi_buffer *inst_vbo;       /* camera pass: geometria + matrices visibles */
    rhi_geometry *vao_shadow; rhi_buffer *all_vbo; /* shadow pass: geometria + TODAS las matrices */
    int gpu_cap;            /* allocated visible VBO capacity (matrices) */
    int all_uploaded;       /* matrices currently in all_vbo */
    int dirty;              /* mats changed since last all_vbo upload */
    float *visible;         /* temp visible matrices, cap*16 */
    int alpha_cut;          /* 1 = alpha-test discard (foliage); 0 = solid */
    /* GPU skinning */
    int skinned;            /* 1 = skin on the GPU using skin_model's bones */
    G3DModel *skin_model;   /* bone matrix source (whole model, shared submeshes) */
    rhi_buffer *skin_vbo;   /* bind pose + normal + uv + joints + weights (interleaved) */
    /* Automatic LOD: an auto-decimated static mesh drawn for far instances */
    G3DMesh *lod_mesh;
    rhi_geometry *lod_vao; rhi_buffer *lod_inst_vbo;
    int lod_gpu_cap;
    float *lod_visible;     /* far matrices this frame */
    int vis_count, visf_count;   /* lo que sobrevivio al recorte este frame */
    /* REJILLA ESPACIAL. Sin ella se recorren TODAS las instancias en cada
       fotograma aunque no se vea ninguna: con 3585 palmeras de 31 piezas eran
       111.000 iteraciones por frame, y otras tantas en la pasada de sombras.
       Agrupadas en celdas, se descarta la celda entera de un test y el coste
       pasa a depender de lo que se ve, que es como debe ser. */
    int   *cells;        /* indices de instancia, ordenados por celda */
    int   *cell_start;   /* cside*cside + 1 */
    float *cell_y;       /* 2 por celda: y minima y maxima */
    float  cmin[2], ccell;
    int    cside;
    int    grid_dirty;
    /* Todas las piezas de un mismo modelo (tronco, hojas...) estan EN EL MISMO
       SITIO, asi que recortarlas por separado es hacer 31 veces el mismo
       trabajo. Con esto, las piezas 2..N reutilizan lo que calculo la primera.
       -1 = este grupo se recorta a si mismo. */
    int cull_src;
    /* PASADA DE SOMBRAS recortada: solo las instancias que caen dentro de la
       cascada, y las lejanas con la malla de bajo poligono. Antes se dibujaban
       TODAS con la malla completa en cada cascada: 1877 arboles de 125.000
       triangulos = 470 millones de triangulos por fotograma solo en sombras. */
    float *sh_near, *sh_far, *sh_ffar; int sh_cap;
    /* un juego de buferes por cascada: rellenar el mismo dos veces en un fotograma obliga a Vulkan a reservar memoria nueva
       (la GPU aun lee la copia anterior): ~150 us por dibujado, 5-6 ms en un bosque */
    rhi_geometry *vao_sh[2], *vao_shf[2], *vao_shff[2]; rhi_buffer *sh_vbo[2], *shf_vbo[2], *shff_vbo[2];
    G3DMesh *sh_lod;          /* solo para sombras lejanas: mucho mas tosca que lod_mesh (es nuestra: se libera aqui) */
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

/* Vulkan: las instancias visibles se reescriben enteras cada fotograma. Con update, el backend copiaba antes el bufer
   viejo entero (para conservar lo que no se escribe) leyendo de memoria mapeada de la grafica, lentisima de leer desde
   el procesador: varios ms en un bosque. Respecify lo cambia por la otra copia sin conservar nada. */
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
/* Layouts: malla G3DVertex (attribs 0-2, 32 bytes), matrices por instancia (attribs 3-6, 64 bytes, divisor 1) y la malla de
   skinning intercalada (pos, normal, uv, joints, weights: attribs 0,1,2,7,8, 64 bytes). */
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

/* Auto-generate the group's low-poly LOD: a decimated STATIC copy of the mesh
   (bind pose for skinned groups) + its own VAO. Far instances draw this. */
static void group_build_lod(Group *gr) {
    if (!gr->mesh || gr->mesh->vertex_count < 24) return;   /* too small to bother */
    gr->lod_mesh = g3d_mesh_simplify(gr->mesh, 12);
    if (!gr->lod_mesh) return;
    gr->lod_visible = (float *)malloc((size_t)gr->cap * 16 * sizeof(float));
    gr->lod_inst_vbo = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, 0, NULL);
    gr->lod_vao = inst_geometry(&LAY_MESH, gr->lod_mesh->rhi_vb, gr->lod_inst_vbo, gr->lod_mesh->rhi_ib);
}

/* Libera todo lo del grupo en la GPU (las mallas, de las que cuelgan las geometrias, no son suyas). */
static void group_free_gpu(Group *gr) {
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
    for (int i = 0; i < MAX_GROUPS; i++)
        if (!g_inst.g[i].active) { idx = i; break; }
    if (idx < 0) return -1;
    Group *gr = &g_inst.g[idx];
    gr->mesh = (G3DMesh *)mesh;
    G3DTexture *t = (G3DTexture *)texture;
    gr->tex = (t && (intptr_t)t != -1) ? t->gl_handle : 0;   /* -1 = no texture */
    gr->cap = 256;
    gr->mats = (float *)malloc((size_t)gr->cap * 16 * sizeof(float));
    gr->visible = (float *)malloc((size_t)gr->cap * 16 * sizeof(float));
    gr->count = 0;
    gr->wind = 0.0f;
    gr->lod_dist = 0.0f;
    gr->max_dist = 250.0f;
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
    for (int i = 0; i < MAX_GROUPS; i++)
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
    gr->max_dist = 250.0f;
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

/* Reparte las instancias en celdas por su posicion en XZ. Conteo primero y
   colocacion despues (ordenacion por conteo): una sola pasada de reserva en vez
   de una lista por celda. */
static void group_build_grid(Group *gr) {
    free(gr->cells); free(gr->cell_start); free(gr->cell_y);
    gr->cells = NULL; gr->cell_start = NULL; gr->cell_y = NULL; gr->cside = 0;
    gr->grid_dirty = 0;
    if (gr->count < 64) return;      /* con pocas, la rejilla cuesta mas que ahorra */

    float mnx=1e30f, mnz=1e30f, mxx=-1e30f, mxz=-1e30f;
    for (int n = 0; n < gr->count; n++) {
        float *m = &gr->mats[n*16];
        if (m[12]<mnx) mnx=m[12]; if (m[12]>mxx) mxx=m[12];
        if (m[14]<mnz) mnz=m[14]; if (m[14]>mxz) mxz=m[14];
    }
    float w = mxx-mnx, d = mxz-mnz;
    float ext = (w>d?w:d); if (ext < 1.0f) ext = 1.0f;
    /* ~16 instancias por celda: bastante para que el descarte compense, no
       tantas como para que la rejilla ocupe mas que los datos. */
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
        /* Se crece con temporales y la capacidad solo sube si crecen todos: sin memoria, la copia no se
           anade (-1) y el grupo sigue como estaba (antes: punteros a NULL y fuga). Un buffer que ya ha
           crecido y otro que no es valido: los dos tienen al menos la capacidad vieja. */
        int ncap = gr->cap * 2;
        size_t nbytes = (size_t)ncap * 16 * sizeof(float);
        float *nm = (float *)realloc(gr->mats, nbytes);
        if (!nm) return -1;
        gr->mats = nm;
        float *nv = (float *)realloc(gr->visible, nbytes);
        if (!nv) return -1;
        gr->visible = nv;
        /* El buffer del LOD crece con los otros dos. Se quedaba en la capacidad
           inicial (256) mientras el grupo seguia creciendo, y al dibujar se
           escribia fuera: con mas de 256 copias y el LOD encendido, el juego se
           cerraba. Estuvo latente porque el LOD venia apagado de fabrica y nada
           lo encendia. */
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
    /* La rejilla del descarte guarda en que celda cae cada copia: si se mueve y no se rehace, la copia se sigue
       descartando con la caja de su celda vieja (algo que cambia de sitio desaparece al salir de ella). */
    gr->grid_dirty = 1;
}

void g3d_instances_set_wind(int group, float strength) {
    if (group >= 0 && group < MAX_GROUPS && g_inst.g[group].active)
        g_inst.g[group].wind = strength;
}
void g3d_instances_set_alpha_cut(int group, int enabled) {
    if (group >= 0 && group < MAX_GROUPS && g_inst.g[group].active)
        g_inst.g[group].alpha_cut = enabled ? 1 : 0;
}
/* Hace que `group` reutilice el recorte de `src` en vez de calcular el suyo.
   Solo vale si los dos tienen exactamente las mismas transformaciones, que es
   el caso de las piezas de un mismo modelo instanciado. */
void g3d_instances_share_cull(int group, int src) {
    if (group < 0 || group >= MAX_GROUPS || !g_inst.g[group].active) return;
    if (src < 0 || src >= MAX_GROUPS || src == group) { g_inst.g[group].cull_src = -1; return; }
    g_inst.g[group].cull_src = src;
}

void g3d_instances_set_distance(int group, float dist) {
    if (group >= 0 && group < MAX_GROUPS && g_inst.g[group].active)
        g_inst.g[group].max_dist = (dist > 1.0f) ? dist : 1.0f;
}
/* Distancia a partir de la que este grupo se dibuja con su malla simplificada, sin tocar la global (G3D_SET_LOD tambien
   simplifica los modelos enteros de la escena). 0 = volver a la global. */
void g3d_instances_set_lod(int group, float dist) {
    if (group >= 0 && group < MAX_GROUPS && g_inst.g[group].active)
        g_inst.g[group].lod_dist = (dist > 0.0f) ? dist : 0.0f;
}
void g3d_instances_clear(int group) {
    if (group >= 0 && group < MAX_GROUPS && g_inst.g[group].active)
        g_inst.g[group].count = 0;
}
/* Devolver el hueco, no solo vaciarlo.
   El fondo de grupos es fijo (MAX_GROUPS) y _clear deja el grupo OCUPADO: sirve
   para volver a llenarlo (pintar vegetacion es iterativo), pero quien ya no lo
   quiera tiene que soltarlo. Sin esto, cada limpieza del sembrado -- cargar una
   escena, abrir un proyecto -- se llevaba sus huecos para siempre, y al cabo de
   unas cuantas cargas no quedaba ninguno: seguias sembrando y lo nuevo no
   aparecia, sin un solo mensaje. */
void g3d_instances_destroy(int group) {
    if (group < 0 || group >= MAX_GROUPS) return;
    Group *gr = &g_inst.g[group];
    if (!gr->active) return;
#ifndef VITA
    group_free_gpu(gr);
#endif
    free(gr->mats);   gr->mats = NULL;
    free(gr->visible); gr->visible = NULL;
    free(gr->cells);      gr->cells = NULL;
    free(gr->cell_start); gr->cell_start = NULL;
    free(gr->cell_y);     gr->cell_y = NULL;
    gr->count = 0; gr->cap = 0;
    gr->mesh = NULL; gr->tex = 0;
    gr->active = 0;
}
/* Cuantos huecos quedan libres. El editor lo usa para avisar antes de que
   sembrar deje de funcionar en silencio. */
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
    g3d_shader_use(g_inst.skin_depth_shader);
    g3d_shader_set_mat4(g_inst.skin_depth_shader, "uLightSpace", light_space);

    /* Camara (para elegir malla completa o de bajo poligono) y escala del ortografico de la luz. */
    G3DCamera *cam = g3d_renderer_get_camera();
    Vec3 cp = cam ? cam->position : vec3_make(0.0f, 0.0f, 0.0f);
    /* En la sombra el detalle lejano no se aprecia: sin LOD fijado por el juego, malla simple a partir de 60 m. */
    /* Por grupo (abajo): esa distancia o la del grupo si es menor; y mas alla de 2,5 veces, una malla aun mas tosca (en la
       cascada lejana los texels miden ~30 cm). */
    float shlod = g_lod_dist > 0.0f ? g_lod_dist : 60.0f;
    const float *L = light_space.m;
    float lsx = sqrtf(L[0]*L[0] + L[4]*L[4] + L[8]*L[8]);
    float lsy = sqrtf(L[1]*L[1] + L[5]*L[5] + L[9]*L[9]);
    float lsxy = lsx > lsy ? lsx : lsy;
    /* que cascada es: cada una tiene su tamano fijo; la primera que llega (la cercana, todos los fotogramas) usa el juego 0 */
    static float esc0 = 0.0f;
    if (esc0 <= 0.0f) esc0 = lsxy;
    int c = fabsf(lsxy - esc0) <= esc0 * 0.01f ? 0 : 1;

    for (int i = 0; i < MAX_GROUPS; i++) {
        Group *gr = &g_inst.g[i];
        if (!gr->active || gr->count == 0) continue;
        if (!gr->skinned) {
            if (gr->sh_cap < gr->count) {
                /* igual que al anadir: sh_cap solo sube si crecen los tres; si no, este grupo no da sombra este
                   fotograma (y se reintenta el siguiente) */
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
                    if (!gr->sh_lod) gr->sh_lod = g3d_mesh_simplify(gr->mesh, 5);
                    if (gr->sh_lod && gr->sh_lod->index_count < gr->lod_mesh->index_count) {
                        gr->shff_vbo[c] = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_DYNAMIC, 0, NULL);
                        gr->vao_shff[c] = inst_geometry(&LAY_MESH, gr->sh_lod->rhi_vb, gr->shff_vbo[c], gr->sh_lod->rhi_ib);
                    }
                }
            }
            /* radio de la malla (en su espacio) */
            float ex = gr->mesh->aabb_max[0] - gr->mesh->aabb_min[0];
            float ey = gr->mesh->aabb_max[1] - gr->mesh->aabb_min[1];
            float ez = gr->mesh->aabb_max[2] - gr->mesh->aabb_min[2];
            float rad = 0.5f * sqrtf(ex*ex + ey*ey + ez*ez);
            float cyo = 0.5f * (gr->mesh->aabb_max[1] + gr->mesh->aabb_min[1]);
            float gl = (gr->lod_dist > 0.0f && gr->lod_dist < shlod) ? gr->lod_dist : shlod;
            float glod2 = gl * gl, glod3 = glod2 * 6.25f;
            int nn = 0, nf = 0, nff = 0, use_lod = (gr->vao_shf[c] != NULL), use_ff = (gr->vao_shff[c] != NULL);
            for (int n = 0; n < gr->count; n++) {
                const float *m = &gr->mats[n * 16];
                float s = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]);
                float wx = m[12], wy = m[13] + cyo * s, wz = m[14];
                float cx = L[0]*wx + L[4]*wy + L[8]*wz + L[12];
                float cy = L[1]*wx + L[5]*wy + L[9]*wz + L[13];
                float r = rad * s * lsxy;
                if (cx < -1.0f - r || cx > 1.0f + r || cy < -1.0f - r || cy > 1.0f + r) continue;
                float dx = m[12] - cp.x, dy = m[13] - cp.y, dz = m[14] - cp.z;
                float d2 = dx*dx + dy*dy + dz*dz;
                if (use_ff && d2 >= glod3) memcpy(&gr->sh_ffar[nff++ * 16], m, 64);
                else if (use_lod && d2 >= glod2) memcpy(&gr->sh_far[nf++ * 16], m, 64);
                else memcpy(&gr->sh_near[nn++ * 16], m, 64);
            }
            g3d_shader_use(g_inst.depth_shader);
            g3d_shader_set_float(g_inst.depth_shader, "uWind", gr->wind);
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
        ensure_all_uploaded(gr);
        if (gr->skinned && gr->skin_model) {
            g3d_shader_use(g_inst.skin_depth_shader);
            g3d_shader_set_mat4_array(g_inst.skin_depth_shader, "uBones", gr->skin_model->joint_matrix, gr->skin_model->joint_count < INST_MAX_BONES ? gr->skin_model->joint_count : INST_MAX_BONES);
            g3d_shader_set_vec3(g_inst.skin_depth_shader, "uSkinOffset", vec3_make(gr->skin_model->skin_offset[0], gr->skin_model->skin_offset[1], gr->skin_model->skin_offset[2]));
            g3d_shader_set_int(g_inst.skin_depth_shader, "uBoneCount", gr->skin_model->joint_count < INST_MAX_BONES ? gr->skin_model->joint_count : INST_MAX_BONES);
        } else {
            g3d_shader_use(g_inst.depth_shader);
            g3d_shader_set_float(g_inst.depth_shader, "uWind", gr->wind);
        }
        rhi_draw_indexed_instanced(gr->vao_shadow, RHI_TOPO_TRIANGLES, gr->mesh->index_count, 0, (uint32_t)gr->count);
    }
    rhi_geometry_unbind();
#endif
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

    /* Directional light + ambient from the scene */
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

    /* Set the common uniforms on BOTH the static and the skinned shader. */
    float now = (float)g3d_ticks() / 1000.0f;
    int shadows = g3d_renderer_shadows_on();
    if (shadows) { g3d_renderer_bind_shadow(1); glActiveTexture(GL_TEXTURE0); }
    Mat4 lspace = g3d_renderer_light_space();
    G3DShaderProgram *shaders2[2] = { g_inst.shader, g_inst.skin_shader };
    for (int s = 0; s < 2; s++) {
        G3DShaderProgram *sp = shaders2[s];
        g3d_shader_use(sp);
        g3d_shader_set_mat4(sp, "uView", view);
        g3d_shader_set_mat4(sp, "uProjection", proj);
        g3d_shader_set_float(sp, "uTime", now);
        {   extern float g3d_weather_get_snow(void);
            g3d_shader_set_float(sp, "uSnow", s == 0 ? g3d_weather_get_snow() : 0.0f); }
        g3d_shader_set_vec3(sp, "uLightDir", ldir);
        g3d_shader_set_vec3(sp, "uLightColor", lcol);
        /* La ambiental sale del CIELO, no de un valor fijo. Estaba clavada en
           0.40, asi que la vegetacion conservaba el 40% de su color pasara lo
           que pasara: de noche seguia igual de clara y parecia que el sol no le
           afectaba. Como el cielo lo mueve el propio ciclo dia/noche, con esto
           la vegetacion se oscurece con el resto de la escena. */
        float amb[3] = { 0.40f, 0.42f, 0.45f };
        g3d_sky_get_ambient(amb);
        g3d_shader_set_vec3(sp, "uAmbient", vec3_make(amb[0], amb[1], amb[2]));
        if (shadows) {
            g3d_shader_set_int(sp, "uShadowMap", 1);
            g3d_shader_set_mat4(sp, "uLightSpace", lspace);
            g3d_shader_set_mat4(sp, "uLightSpace2", g3d_renderer_light_space2());
            g3d_shader_set_int(sp, "uHasShadow", 1);
        } else {
            g3d_shader_set_int(sp, "uHasShadow", 0);
        }
    }

    rhi_set_depth_test(1);
    rhi_set_depth_func(RHI_DEPTH_LEQUAL);
    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_set_cull(RHI_CULL_NONE);
    glActiveTexture(GL_TEXTURE0);

    for (int i = 0; i < MAX_GROUPS; i++) {
        Group *gr = &g_inst.g[i];
        if (!gr->active || gr->count == 0) continue;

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
        int use_lod = (gld > 0.0f && gr->lod_mesh && gr->lod_visible);
        float lod2 = gld * gld;
        int vis = 0, visf = 0;
        /* Piezas hermanas: se copia el recorte ya hecho por la primera. */
        /* Solo se comparte si esta pieza puede dibujar EXACTAMENTE lo mismo que
           la maestra. Una pieza diminuta no genera malla de bajo poligono, y
           heredar su recuento de lejanos la mandaba a dibujar con un buffer que
           no existe -- el juego se cerraba. */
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

        /* Recorrido POR CELDAS: si una celda entera queda fuera, sus instancias
           no se tocan. Sin esto se recorrian todas siempre, y por eso bajar la
           distancia de dibujo no cambiaba nada. */
        int ncells = gr->cside ? gr->cside * gr->cside : 1;
        for (int cc = 0; cc < ncells; cc++) {
            int t0 = 0, t1 = gr->count;
            if (gr->cside) {
                t0 = gr->cell_start[cc]; t1 = gr->cell_start[cc+1];
                if (t0 >= t1) continue;
                int ci = cc % gr->cside, cj = cc / gr->cside;
                /* Caja de la celda, holgada con el tamano del propio modelo. */
                float ex = (amx.x - amn.x), ey = (amx.y - amn.y), ez = (amx.z - amn.z);
                Vec3 cmn = vec3_make(gr->cmin[0] + ci*gr->ccell - ex,
                                     gr->cell_y[cc*2] + amn.y - ey,
                                     gr->cmin[1] + cj*gr->ccell - ez);
                Vec3 cmx = vec3_make(gr->cmin[0] + (ci+1)*gr->ccell + ex,
                                     gr->cell_y[cc*2+1] + amx.y + ey,
                                     gr->cmin[1] + (cj+1)*gr->ccell + ez);
                /* Distancia: el punto de la caja mas cercano a la camara. */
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
            if (use_lod && d2 >= lod2) {
                for (int k = 0; k < 16; k++) gr->lod_visible[visf * 16 + k] = m[k];
                visf++;
            } else {
                for (int k = 0; k < 16; k++) gr->visible[vis * 16 + k] = m[k];
                vis++;
            }
        }

        }   /* fin del bucle de celdas */

        /* Lo recortado se guarda para que las piezas hermanas lo reutilicen. */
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
            } else g3d_shader_set_float(sp, "uWind", gr->wind);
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
#endif
    g_inst.shader = NULL;
    g_inst.initialized = 0;
}
