/*
 * libmod_3d_light.h - Lighting Management
 *
 * Manages directional, point, and spot lights with shadow mapping
 */

#ifndef __LIBMOD_3D_LIGHT_H
#define __LIBMOD_3D_LIGHT_H

#include "libmod_3d_math.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Light type values (matches #define in libmod_3d.h) */
#define G3D_LIGHT_TYPE_DIRECTIONAL 0
#define G3D_LIGHT_TYPE_POINT 1
#define G3D_LIGHT_TYPE_SPOT 2

/* luces del juego como mucho (las puntuales se reparten por clusters: cada pixel solo recorre las que le llegan) */
#define G3D_LIGHT_CAP 1024

typedef struct {
    int id;
    int type;
    int active;

    /* Position/Direction */
    Vec3 position;
    Vec3 direction;

    /* Color and intensity */
    float color[3];  /* RGB */
    float intensity;

    /* Range (for point/spot lights) */
    float range;

    /* Cone angle (for spot lights) */
    float cone_angle;

    /* Shadows */
    int cast_shadows;
    int shadow_resolution;
    uint32_t shadow_map_handle;
} G3DLight;

/* Light lifecycle */
int g3d_light_impl_create(int type, float r, float g, float b);
int g3d_light_impl_destroy(int light_id);
G3DLight *g3d_light_impl_get(int light_id);

/* Light properties */
int g3d_light_impl_set_position(int light_id, float x, float y, float z);
int g3d_light_impl_set_direction(int light_id, float dx, float dy, float dz);
int g3d_light_impl_set_color(int light_id, float r, float g, float b);
int g3d_light_impl_set_intensity(int light_id, float intensity);
int g3d_light_impl_set_range(int light_id, float range);
int g3d_light_impl_set_cone(int light_id, float angle_degrees);
int g3d_light_impl_enable_shadow(int light_id, int enabled);
int g3d_light_impl_set_shadow_quality(int light_id, int resolution);

/* Get all lights */
int *g3d_light_impl_get_all(int *count);

/* Cleanup */
void g3d_light_impl_shutdown(void);

/* Luces del fotograma: las puntuales/focos del juego + las automaticas de las piezas que brillan (farolas, luces de
   tunel...). g3d_frame_lights_build una vez por fotograma; luego cada dibujo pide las que le tocan (como mucho 8). */
typedef struct {
    int type;          /* G3D_LIGHT_TYPE_POINT / _SPOT */
    int lid;           /* id de la luz del juego (para su sombra), -1 = automatica */
    Vec3 pos, dir;
    float col[3], intensity, range, cone;
} G3DFrameLight;
void g3d_frame_lights_build(Vec3 cam);
/* las (como mucho maxn) que alcanzan la caja (aabb local de la malla, m16 = su matriz de mundo; m16 NULL = caja ya en mundo) */
#define G3D_FRAME_PL 16   /* luces puntuales como mucho por dibujo (MAX_PL del PBR) */
int  g3d_frame_lights_pick(const float aabb_min[3], const float aabb_max[3], const float *m16, int *out, int maxn);
const G3DFrameLight *g3d_frame_light(int i);
G3DFrameLight *g3d_frame_light_add(void);   /* para quien aporte luces propias (fuegos) durante g3d_frame_lights_build */
/* fuerza de las luces automaticas (0 = apagadas; el juego la sube de noche) y si se crean (G3D_AUTO_LIGHTS=0 las quita) */
void  g3d_auto_lights_set(float k);
float g3d_auto_lights_get(void);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_LIGHT_H */
