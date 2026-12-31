/* libmod_3d_cluster.h - clustered lights (Forward+ with a 3D grid)
 *
 * The screen is split into CX x CY tiles and the view depth into CZ exponential slices. Once per frame, for the
 * main camera, each point light or spot light of the frame (g3d_frame_lights) is recorded in the cells its sphere touches.
 * The PBR finds the cell of its pixel and only walks those lights: hundreds of lights cost what the few that reach each
 * pixel cost. Everything travels in two RGBA32F textures read with texelFetch (GL 3.3, GLES 3, Vulkan): no compute nor
 * storage buffers.
 */
#ifndef __LIBMOD_3D_CLUSTER_H
#define __LIBMOD_3D_CLUSTER_H

#include "libmod_3d_math.h"

#ifdef __cplusplus
extern "C" {
#endif

#define G3D_CL_X 16
#define G3D_CL_Y 9
#define G3D_CL_Z 24
#define G3D_CL_UNIT_GRID   19   /* PBR texture units */
#define G3D_CL_UNIT_LIGHTS 20


/* Distributes the frame's lights for this view and projection (the rasterization one, with the TAA offset). */
void g3d_cluster_build(const Mat4 *view, const Mat4 *proj);
/* 1 = the grid is valid for these matrices (the drawing ones): the shader can use it. */
int  g3d_cluster_matches(const Mat4 *view, const Mat4 *proj);
/* Binds the textures and sets the grid uniforms in a program with the PBR. */
void g3d_cluster_bind(void *shader_program);   /* G3DShaderProgram * */
/* The same in two halves: the textures (every draw: the units are shared by every program) and the uniforms (once per
   program and view, they are kept); g3d_cluster_values gives what those uniforms depend on (36 floats). */
void g3d_cluster_bind_textures(void);
void g3d_cluster_bind_uniforms(void *shader_program);
void g3d_cluster_values(float out[36]);
/* index in the grid (the shader's) of game light lid; -1 if it is not in the frame */
int  g3d_cluster_light_slot(int lid);
/* Disables the grid (cfg/environment G3D_CLUSTERS=0): back to 16 lights per object. */
int  g3d_cluster_enabled(void);
int  g3d_cluster_count(void);   /* lights in the frame's grid */
void g3d_cluster_shutdown(void);

/* Shared GLSL (PBR and volumetric fog): reading the grid. Needs the uniforms below. */
#define G3D_CLUSTER_GLSL \
"uniform sampler2D uClusterTex;\n" \
"uniform sampler2D uLightTex;\n" \
"uniform mat4 uClusterVP;\n" \
"uniform mat4 uClusterV;\n" \
"uniform vec4 uClusterZ;\n"   /* cerca, escala log, escala lineal, 1 = perspectiva */ \
"#define CL_X 16\n#define CL_Y 9\n#define CL_Z 24\n#define CL_N (CL_X * CL_Y * CL_Z)\n" \
"vec4 clFetch(int i) { return texelFetch(uClusterTex, ivec2(i & 1023, i >> 10), 0); }\n" \
"vec4 clLight(int li, int c) { int t = li * 3 + c; return texelFetch(uLightTex, ivec2(t & 1023, t >> 10), 0); }\n" \
"int clCell(vec3 wp) {\n" \
"    vec4 c = uClusterVP * vec4(wp, 1.0);\n" \
"    vec2 n = c.xy / c.w;\n" \
"    float vz = -(uClusterV * vec4(wp, 1.0)).z;\n" \
"    float s = uClusterZ.w > 0.5 ? log(max(vz, uClusterZ.x) / uClusterZ.x) * uClusterZ.y : (vz - uClusterZ.x) * uClusterZ.z;\n" \
"    int ix = clamp(int((n.x * 0.5 + 0.5) * float(CL_X)), 0, CL_X - 1);\n" \
"    int iy = clamp(int((n.y * 0.5 + 0.5) * float(CL_Y)), 0, CL_Y - 1);\n" \
"    int iz = clamp(int(s), 0, CL_Z - 1);\n" \
"    return (iz * CL_Y + iy) * CL_X + ix;\n" \
"}\n" \
"int clIndex(int e) { vec4 q = clFetch(CL_N + (e >> 2)); int c = e & 3; return int(c < 2 ? (c == 0 ? q.x : q.y) : (c == 2 ? q.z : q.w)); }\n"

#ifdef __cplusplus
}
#endif
#endif
