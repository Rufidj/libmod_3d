/*
 * libmod_3d_grass.h - Dense grass drawn by the GPU (G3D_SET_GRASS)
 *
 * A meadow is hundreds of thousands of blades: as instances or entities that is a buffer per blade and the CPU
 * walking them. Here the CPU stores nothing per blade. Around the camera there are rings of cells (each ring twice
 * as wide and twice as sparse as the one inside it, with wider blades so the cover stays the same); each cell has
 * a blade whose position, height, yaw, tint and lean come from a hash of the cell, so it is always the same blade
 * at the same place. One instanced draw per ring.
 *
 * WHERE it grows comes from a picture of the ground taken from above, redone when the camera has moved far enough:
 * each texel keeps the height of the topmost surface, how flat it is and how much grass it has. The amount of grass
 * is the G layer of the ground's blend map (the same splat that paints sand/grass/rock/snow, G3D_MODEL_SET_
 * MATERIAL_SPLAT): grass grows where the ground already looks like grass, which is what UE5 does with its landscape
 * layers. The engine's roads are drawn into that picture as bare ground, and entities can be marked as ground with
 * grass or as bare ground (G3D_GRASS_GROUND).
 *
 * The light is the one of the instanced vegetation (sun with its cascades, sky ambient, the sun through the blade);
 * aerial perspective and volumetric fog are applied afterwards over the depth, as to everything else.
 */
#ifndef __LIBMOD_3D_GRASS_H
#define __LIBMOD_3D_GRASS_H

#include "libmod_3d_camera.h"

#ifdef __cplusplus
extern "C" {
#endif

/* on 0/1; density in blades per square meter near the camera (default 60); height of a blade in meters (0.45);
   radius in meters to which there is grass (50). */
void g3d_grass_set(int on, float density, float height, float radius);
/* color at the root and at the tip (linear 0..1) */
void g3d_grass_color_impl(float rr, float rg, float rb, float tr, float tg, float tb);
/* steepest slope with grass in degrees (35), height range in world Y where it grows, wind strength 0..2 (1) */
void g3d_grass_params_impl(float max_slope_deg, float min_y, float max_y, float wind);
/* entity as ground: weight > 0 = grows that much grass (0..1) over all of it, 0 = bare ground that hides what is
   below (a square, a rock), < 0 = back to the default (its blend map if it has one, else not seen). */
int  g3d_grass_ground_impl(int entity, float weight);
/* the ground changed (a level was loaded, a road was built): take the picture again */
void g3d_grass_refresh_impl(void);
/* an entity that tramples the grass (a car, a character): within `radius` m of it the grass lies down and stays so
   for a while (up to 16 of them; radius 0 = no longer). Costs a 256x256 pass per frame only while there is one. */
int  g3d_grass_pusher_impl(int entity, float radius);
/* seconds the trampled grass takes to stand up again (default 6; 0 = it does not stay lying, only while pushed) */
void g3d_grass_trail_impl(float seconds);
int  g3d_grass_active(void);

/* renderer: before the scene pass (may take the picture of the ground), and in the opaque pass */
void g3d_grass_prepare(G3DCamera *camera);
void g3d_grass_render(G3DCamera *camera, int flip_y);
void g3d_grass_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_GRASS_H */
