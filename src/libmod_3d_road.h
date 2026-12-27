/*
 * libmod_3d_road.h - Roads: ONLY where one can drive.
 *
 * A road is a list of nodes (position, width, banking, surface) joined by smooth
 * curves. The engine computes its center line and can query it: "am I on the road?",
 * "where is the point 50 m ahead?", "how wide is it here?". Everything else (start, finish,
 * laps, rivals, boosts...) is done by the game in code.
 *
 * Conventions: heading 0 faces +Z and grows towards +X (forward = (sin heading, cos heading)),
 * same as the vehicle. "Left" is the left of whoever moves forward. Positive banking raises the right edge.
 */
#ifndef __LIBMOD_3D_ROAD_H
#define __LIBMOD_3D_ROAD_H

#ifdef __cplusplus
extern "C" {
#endif

#define G3D_ROAD_MAX        8
#define G3D_ROAD_MAX_NODES  2048   /* one node every 10 m: stages of up to 20 km (with 512 they were cut at 5.1 km) */

int   g3d_road_create(int closed);                 /* road id, or -1 */
void  g3d_road_destroy(int road);
void  g3d_road_clear(void);
/* Adds a node. follow=1: the road follows the terrain (height = terrain + dy); follow=0: fixed height y.
   surface is the tag of the stretch that LEAVES this node (0 = asphalt, 1 = dirt, 2 = ice, 3 = mud,
   or whatever the game decides). Returns the node index, or -1. */
int   g3d_road_add_node(int road, float x, float z, float y, float width, float bank_deg,
                        int follow, float dy, int surface);
/* A node's own tangent (the direction and "strength" with which the curve passes through it): (0, 0) = automatic,
   which is the normal case. Useful for very tight curves or to reproduce a layout drawn in the editor. */
void  g3d_road_set_tangent(int road, int node, float tx, float tz);
/* Computes the center line. Call it after adding the nodes and AFTER loading the terrain if any
   node follows it. Returns the number of samples (0 if there is no valid layout). */
int   g3d_road_build(int road);
int   g3d_road_count(void);                        /* carreteras existentes */
int   g3d_road_nodes(int road);
int   g3d_road_closed(int road);
float g3d_road_length(int road);

/* Queries by travelled distance d (m). On a closed road d wraps around; on an open one it is clamped. */
float g3d_road_x(int road, float d);
float g3d_road_y(int road, float d);
float g3d_road_z(int road, float d);
float g3d_road_yaw(int road, float d);             /* rumbo en radianes */
float g3d_road_width(int road, float d);
int   g3d_road_surface(int road, float d);

/* The road is ONLY information about where one can drive: it is neither drawn nor does it change the ground (the look
   is that of your painted terrain or your model, and the ground that of your terrain or your collision). What follows
   is optional, for roads made up in code or for debugging.

   g3d_road_show creates the mesh (one per surface) as scene entities. g3d_road_entity gives the entity of a surface to
   change its material or texture (g3d_entity_set_material, g3d_material_set_texture...), or -1 if it has none. */
int   g3d_road_show(int road, int scene);          /* returns the number of entities created */
void  g3d_road_hide(int road);
int   g3d_road_entity(int road, int surface);
void  g3d_road_set_color(int surface, float r, float g, float b);   /* default color of a surface */

/* Ground height at (x, z) IF the point is within the width of a road. Does not touch g3d_road_near_*.
   Returns 1 and leaves the height in *h; 0 if the point is not on any road. This is what makes the
   road count as ground (g3d_scene_terrain_height queries it). */
int   g3d_road_ground(float x, float z, float *h);
void  g3d_road_set_ground(int road, int on);    /* 1 = the road counts as ground (g3d_scene_terrain_height); 0 by default */

/* Finds the road nearest to (x, z) and keeps the result for the g3d_road_near_* calls.
   Returns the road id, or -1 if there is none. */
int   g3d_road_nearest(float x, float z);
int   g3d_road_nearest_near(int road, float x, float z, float dist_prev, float y);   /* with continuity: for bridges and crossings */
float g3d_road_near_dist(void);                    /* travelled distance of the projected point */
float g3d_road_near_offset(void);                  /* lateral offset from the center (+ = left) */
float g3d_road_near_y(void);                       /* road height there */
float g3d_road_near_width(void);
int   g3d_road_near_surface(void);
int   g3d_road_near_on(void);                      /* 1 if the point is within the width */
float g3d_road_near_yaw(void);

#ifdef __cplusplus
}
#endif
#endif
