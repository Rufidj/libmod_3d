/*
 * libmod_3d_shader.h - Shader Compilation and Management
 *
 * Handles GLSL shader compilation, linking, and uniform management
 * Supports PC (OpenGL 3.3+) and VITA/Android (GLES2) variants
 */

#ifndef __LIBMOD_3D_SHADER_H
/* How many torch/spot lights can cast a dynamic shadow at once. Each one costs a
   fragment-shader sampler in the main lit shader, and PS5's GL only allows 16
   samplers per fragment shader (the shader needs 14 + this). WebGL2 in many
   browsers also caps MAX_TEXTURE_IMAGE_UNITS at 16. */
#ifndef G3D_MAX_SC
#  if defined(__EMSCRIPTEN__)
#    define G3D_MAX_SC 2
#  else
#    define G3D_MAX_SC 4
#  endif
#endif
/* PS5: spotlight shadow maps go in ONE layered texture (sampler2DArray): uses 1 sampler instead of 4.
   G3D_PS5_SHADERS: on PC, generate the same shaders as the console (to prepare its SPIR-V, see tools/rhi_vk). */
#if defined(__PROSPERO__) || defined(G3D_FORCE_SPOT_ARRAY) || defined(G3D_PS5_SHADERS)
#  define G3D_SPOT_ARRAY 1
#endif
#define G3D_STR_(x) #x
#define G3D_STR(x) G3D_STR_(x)
#define __LIBMOD_3D_SHADER_H

#include "libmod_3d_math.h"
#include "libmod_3d_rhi.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
   SHADER TYPES
   ============================================================================
 */

typedef enum {
    G3D_SHADER_PHONG,       /* Phong lighting + shadow mapping */
    G3D_SHADER_SHADOW,      /* Depth-only for shadow passes */
    G3D_SHADER_SKYBOX,      /* Skybox rendering */
    G3D_SHADER_UNLIT,       /* Unlit (color only) */
} G3DShaderType;

typedef enum {
    G3D_UNIFORM_MATRIX4,
    G3D_UNIFORM_MATRIX3,
    G3D_UNIFORM_VEC3,
    G3D_UNIFORM_VEC4,
    G3D_UNIFORM_FLOAT,
    G3D_UNIFORM_INT,
    G3D_UNIFORM_SAMPLER2D,
} G3DUniformType;

/* ============================================================================
   SHADER STRUCTURES
   ============================================================================
 */

typedef struct {
    int id;                     /* GL program id: TRANSITIONAL MIRROR of rhi */
    int linked;                 /* 1 if successfully linked */
    char error_log[1024];       /* Linking error message */
    rhi_program *rhi;           /* the program in the RHI (stages, linking and uniform cache live there) */
} G3DShaderProgram;

/* ============================================================================
   SHADER COMPILATION API
   ============================================================================
 */

/* Create shader program from vertex and fragment source */
G3DShaderProgram *g3d_shader_create(const char *vert_source,
                                     const char *frag_source);
G3DShaderProgram *g3d_shader_create_tess(const char *vert_source, const char *tcs_source,
                                         const char *tes_source, const char *frag_source);

/* Compute program (GL 4.3 / GLES 3.1). Check g3d_glcaps()->compute first;
   returns NULL where compute is unavailable. */
G3DShaderProgram *g3d_shader_create_compute(const char *comp_source);

/* Run a compute program over `gx * gy * gz` work groups. The program must
   already be bound with g3d_shader_use(). */
void g3d_shader_dispatch(G3DShaderProgram *program, int gx, int gy, int gz);

/* Wait for compute image writes to be visible to subsequent texture reads. */
void g3d_shader_image_barrier(void);

/* Load built-in shader (by type) */
G3DShaderProgram *g3d_shader_load_builtin(G3DShaderType type);
G3DShaderProgram *g3d_shader_load_skinned(G3DShaderType type);   /* PHONG or SHADOW with GPU skinning */
G3DShaderProgram *g3d_shader_load_phong_opaque(void);
G3DShaderProgram *g3d_shader_load_phong_lite(void);     /* and without the branches of relief/lava/terrain/snow/leaves/spot shadows/lightmaps/screens */   /* the PBR without alpha test nor clip plane (solid textures) */
G3DShaderProgram *g3d_shader_load_phong_lm(int rt);       /* the same with baked light (lightmap, attribute 3); rt as g3d_rt */
G3DShaderProgram *g3d_shader_load_phong_rt(int refl);   /* PBR with ray traced sun shadow (Vulkan + ray_query); refl: and reflections */
G3DShaderProgram *g3d_shader_load_skinned_phong_rt(int refl);   /* the same with GPU skinning */
char *g3d_shader_ssr_frag(int rt);                       /* fragment of the reflection pass: screen space (+ rays with rt) (free) */
char *g3d_shader_rt_refl_pass_frag(void);               /* fragment of the wet ground reflection pass (free) */

/* Free shader program */
void g3d_shader_free(G3DShaderProgram *program);

/* Use shader program for rendering */
void g3d_shader_use(G3DShaderProgram *program);

/* Get uniform location and cache it */
int g3d_shader_get_uniform(G3DShaderProgram *program, const char *name);

/* ============================================================================
   UNIFORM SETTING API
   ============================================================================
 */

void g3d_shader_set_mat4_array(G3DShaderProgram *program, const char *name,
                               const Mat4 *mats, int count);
void g3d_shader_set_mat4(G3DShaderProgram *program, const char *name,
                         Mat4 mat);
void g3d_shader_set_mat3(G3DShaderProgram *program, const char *name,
                         Mat4 mat);  /* Extract 3x3 from 4x4 */

void g3d_shader_set_vec2(G3DShaderProgram *program, const char *name,
                         float x, float y);
void g3d_shader_set_vec3(G3DShaderProgram *program, const char *name,
                         Vec3 vec);
void g3d_shader_set_vec4(G3DShaderProgram *program, const char *name,
                         Vec4 vec);

void g3d_shader_set_float(G3DShaderProgram *program, const char *name,
                          float value);
void g3d_shader_set_int(G3DShaderProgram *program, const char *name,
                        int value);

void g3d_shader_set_sampler2d(G3DShaderProgram *program, const char *name,
                              int texture_unit);

/* ============================================================================
   BUILT-IN SHADER SOURCES (Embedded in C)
   ============================================================================
 */

/* Phong Lighting Shader (PC - OpenGL 3.3+) */
extern const char *g3d_shader_phong_vert_gl33;
extern const char *g3d_shader_phong_frag_gl33;

/* Shadow Depth Shader (PC - OpenGL 3.3+) */
extern const char *g3d_shader_shadow_vert_gl33;
extern const char *g3d_shader_shadow_frag_gl33;

/* GLES2 Variants (for Android/VITA future) */
extern const char *g3d_shader_phong_vert_gles2;
extern const char *g3d_shader_phong_frag_gles2;

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_SHADER_H */
