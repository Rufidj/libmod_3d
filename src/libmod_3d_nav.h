/*
 * libmod_3d_nav.h - Navigation for the AI: navigation mesh (Recast), paths (Detour) and crowds of agents
 * that avoid each other (DetourCrowd).
 *
 * The mesh builds itself from the collision world: the scene relief, the static Jolt bodies (level meshes,
 * roads...) and the collision boxes. What is ground for physics is ground for the AI, without marking anything
 * by hand. It is tiled and built on several threads, so it also works for big worlds. It can be saved and
 * loaded so it is not built while playing.
 */
#ifndef __LIBMOD_3D_NAV_H
#define __LIBMOD_3D_NAV_H

#ifdef __cplusplus
extern "C" {
#endif

#include "libmod_3d_camera.h"

#define G3D_NAV_SRC_TERRAIN 1   /* scene relief (g3d_scene_heightfield) */
#define G3D_NAV_SRC_STATIC  2   /* static Jolt bodies (G3D_COLLIDER_ADD_MESH/MODEL, roads...) */
#define G3D_NAV_SRC_BOXES   4   /* G3D_COLLIDER_ADD_BOX boxes */

#define G3D_NAV_MAX_AGENTS 256
#define G3D_NAV_MAX_PATH   256

/* Which geometry is used when building (sum of G3D_NAV_SRC_*; all by default). */
void  g3d_nav_set_sources(int mask);
/* Builds the mesh for an agent of that radius and height, which climbs steps of max_climb and ramps of up to
   max_slope degrees. cell_size: horizontal precision (0 = radius/2). Returns the walkable polygons (0 if no ground
   is left) or -1 on failure. Deletes the agents. */
int   g3d_nav_build(float radius, float height, float max_climb, float max_slope, float cell_size);
/* Rebuilds only the tiles touching that XZ rectangle (a door that opens, a bridge that falls...), with the current
   geometry. Returns the rebuilt tiles. */
int   g3d_nav_rebuild_area(float minx, float minz, float maxx, float maxz);
void  g3d_nav_clear(void);
int   g3d_nav_ready(void);
int   g3d_nav_save(const char *path);
int   g3d_nav_load(const char *path);

/* Path (turning points) between two points; returns how many (0 = none). If the destination cannot be reached, it
   gets as close as possible and g3d_nav_path_partial() returns 1. */
int   g3d_nav_path(float sx, float sy, float sz, float ex, float ey, float ez);
int   g3d_nav_path_point(int i, float *x, float *y, float *z);
int   g3d_nav_path_partial(void);
/* Point of the mesh closest / random / random within 'radius' of (x,y,z). They leave the result in g3d_nav_point().
   They return 1 if they find it. */
int   g3d_nav_nearest(float x, float y, float z);
int   g3d_nav_random(void);
int   g3d_nav_random_near(float x, float y, float z, float radius);
void  g3d_nav_point(float *x, float *y, float *z);
/* Ray over the mesh from (sx,sz) towards (ex,ez): 1 if it gets there without leaving the walkable ground ("on
   foot" line of sight); the point where it is cut is left in g3d_nav_point(). */
int   g3d_nav_raycast(float sx, float sy, float sz, float ex, float ey, float ez);

/* Agents: they move by themselves over the mesh towards their destination and avoid each other. */
int   g3d_nav_agent_add(float x, float y, float z, float radius, float height, float speed);
void  g3d_nav_agent_remove(int a);
int   g3d_nav_agent_target(int a, float x, float y, float z);
void  g3d_nav_agent_stop(int a);
void  g3d_nav_agent_teleport(int a, float x, float y, float z);
void  g3d_nav_agent_set_speed(int a, float speed);
int   g3d_nav_agent_get(int a, float *x, float *y, float *z, float *vx, float *vy, float *vz);
/* 0 = stopped / no destination, 1 = going, 2 = arrived (within its radius), -1 = does not exist. */
int   g3d_nav_agent_state(int a);
void  g3d_nav_update(float dt);

/* Draws the mesh (and the agents) over the scene: 1 = on. */
void  g3d_nav_debug(int on);
void  g3d_nav_debug_render(G3DCamera *camera, int flip_y);

#ifdef __cplusplus
}
#endif
#endif
