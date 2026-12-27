/*
 * libmod_3d_nav.h - Navegacion para la IA: malla de navegacion (Recast), caminos (Detour) y multitudes
 * de agentes que se esquivan entre si (DetourCrowd).
 *
 * La malla se construye sola a partir del mundo de colision: el relieve de la escena, los cuerpos
 * estaticos de Jolt (mallas de nivel, carreteras...) y las cajas de colision. Lo que es suelo para la
 * fisica es suelo para la IA, sin marcar nada a mano. Va por baldosas y se construye en varios hilos,
 * asi que sirve tambien para mundos grandes. Se puede guardar y cargar para no construirla al jugar.
 */
#ifndef __LIBMOD_3D_NAV_H
#define __LIBMOD_3D_NAV_H

#ifdef __cplusplus
extern "C" {
#endif

#include "libmod_3d_camera.h"

#define G3D_NAV_SRC_TERRAIN 1   /* relieve de la escena (g3d_scene_heightfield) */
#define G3D_NAV_SRC_STATIC  2   /* cuerpos estaticos de Jolt (G3D_COLLIDER_ADD_MESH/MODEL, carreteras...) */
#define G3D_NAV_SRC_BOXES   4   /* cajas de G3D_COLLIDER_ADD_BOX */

#define G3D_NAV_MAX_AGENTS 256
#define G3D_NAV_MAX_PATH   256

/* Que geometria se usa al construir (suma de G3D_NAV_SRC_*; por omision todas). */
void  g3d_nav_set_sources(int mask);
/* Construye la malla para un agente de ese radio y altura, que sube escalones de max_climb y rampas
   de hasta max_slope grados. cell_size: precision horizontal (0 = radio/2). Devuelve los poligonos
   transitables (0 si no queda suelo) o -1 si falla. Borra los agentes. */
int   g3d_nav_build(float radius, float height, float max_climb, float max_slope, float cell_size);
/* Rehace solo las baldosas que tocan ese rectangulo XZ (una puerta que se abre, un puente que cae...),
   con la geometria de ahora. Devuelve las baldosas rehechas. */
int   g3d_nav_rebuild_area(float minx, float minz, float maxx, float maxz);
void  g3d_nav_clear(void);
int   g3d_nav_ready(void);
int   g3d_nav_save(const char *path);
int   g3d_nav_load(const char *path);

/* Camino (puntos de giro) entre dos puntos; devuelve cuantos (0 = no hay). Si el destino no se puede
   alcanzar, llega lo mas cerca posible y g3d_nav_path_partial() devuelve 1. */
int   g3d_nav_path(float sx, float sy, float sz, float ex, float ey, float ez);
int   g3d_nav_path_point(int i, float *x, float *y, float *z);
int   g3d_nav_path_partial(void);
/* Punto de la malla mas cercano / al azar / al azar a menos de 'radius' de (x,y,z). Dejan el
   resultado en g3d_nav_point(). Devuelven 1 si lo encuentran. */
int   g3d_nav_nearest(float x, float y, float z);
int   g3d_nav_random(void);
int   g3d_nav_random_near(float x, float y, float z, float radius);
void  g3d_nav_point(float *x, float *y, float *z);
/* Raya sobre la malla de (sx,sz) hacia (ex,ez): 1 si llega sin salirse del suelo transitable
   (linea de vision "a pie"); el punto donde se corta queda en g3d_nav_point(). */
int   g3d_nav_raycast(float sx, float sy, float sz, float ex, float ey, float ez);

/* Agentes: se mueven solos por la malla hacia su destino y se esquivan entre ellos. */
int   g3d_nav_agent_add(float x, float y, float z, float radius, float height, float speed);
void  g3d_nav_agent_remove(int a);
int   g3d_nav_agent_target(int a, float x, float y, float z);
void  g3d_nav_agent_stop(int a);
void  g3d_nav_agent_teleport(int a, float x, float y, float z);
void  g3d_nav_agent_set_speed(int a, float speed);
int   g3d_nav_agent_get(int a, float *x, float *y, float *z, float *vx, float *vy, float *vz);
/* 0 = parado / sin destino, 1 = yendo, 2 = ha llegado (a menos de su radio), -1 = no existe. */
int   g3d_nav_agent_state(int a);
void  g3d_nav_update(float dt);

/* Dibuja la malla (y los agentes) encima de la escena: 1 = encendido. */
void  g3d_nav_debug(int on);
void  g3d_nav_debug_render(G3DCamera *camera, int flip_y);

#ifdef __cplusplus
}
#endif
#endif
