/* libmod_3d_cluster.h - luces por clusters (Forward+ con rejilla 3D)
 *
 * La pantalla se parte en CX x CY baldosas y la profundidad de la vista en CZ cortes exponenciales. Una vez por fotograma, para la
 * camara principal, cada luz puntual o foco del fotograma (g3d_frame_lights) se apunta en las celdas que toca su esfera. El PBR
 * busca la celda de su pixel y solo recorre esas luces: cientos de luces cuestan lo que las pocas que llegan a cada pixel.
 * Todo viaja en dos texturas RGBA32F leidas con texelFetch (GL 3.3, GLES 3, Vulkan): sin compute ni buffers de almacenamiento.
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
#define G3D_CL_UNIT_GRID   19   /* unidades de textura del PBR */
#define G3D_CL_UNIT_LIGHTS 20


/* Reparte las luces del fotograma para esta vista y proyeccion (la de rasterizar, con el desplazamiento del TAA). */
void g3d_cluster_build(const Mat4 *view, const Mat4 *proj);
/* 1 = la rejilla vale para estas matrices (las del dibujo): el shader puede usarla. */
int  g3d_cluster_matches(const Mat4 *view, const Mat4 *proj);
/* Enlaza las texturas y fija los uniformes de la rejilla en un programa con el PBR. */
void g3d_cluster_bind(void *shader_program);   /* G3DShaderProgram * */
/* indice en la rejilla (el del shader) de la luz del juego lid; -1 si no esta en el fotograma */
int  g3d_cluster_light_slot(int lid);
/* Desactiva la rejilla (cfg/entorno G3D_CLUSTERS=0): se vuelve a las 16 luces por objeto. */
int  g3d_cluster_enabled(void);
int  g3d_cluster_count(void);   /* luces en la rejilla del fotograma */
void g3d_cluster_shutdown(void);

/* GLSL comun (PBR y niebla volumetrica): lectura de la rejilla. Necesita los uniformes de abajo. */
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
