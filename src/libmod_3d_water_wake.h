/*
 * libmod_3d_water_wake.h - Water deformed by whatever moves through it
 *
 * A high resolution wave field (by default 256 x 256 cells of 0.5 m) that follows a point (the player's
 * boat, the camera...) and solves the wave equation on the CPU. What floats pushes the water (a hull sinks an
 * ellipse, moving forward it raises the bow wave and leaves the V wake), what falls hits it (a jump, a dolphin) and
 * the ripples spread, cross and die out. The engine's water reads it from a texture: the surface really rises and
 * falls (a fine mesh over the zone), normals come from the waves and foam from where they break.
 * g3d_water_wake_height() returns the height at a point: boats can bounce on another one's wake.
 */
#ifndef __LIBMOD_3D_WATER_WAKE_H
#define __LIBMOD_3D_WATER_WAKE_H

#ifdef __cplusplus
extern "C" {
#endif

/* side in meters and cells per side (16..1024); cells <= 0 turns it off and frees it */
int   g3d_water_wake_enable(float size, int cells);
int   g3d_water_wake_active(void);
/* center of the simulated zone (it shifts by whole cells: what leaves is lost, what enters is calm) */
void  g3d_water_wake_center(float x, float z);
/* the same, but only if the game has not placed it in the last half second (the renderer moves it with the camera) */
void  g3d_water_wake_center_auto(float x, float z);
/* a hull in the water THIS frame: center, forward direction (dx, dz), length, beam and how much it sinks the water.
   Must be called every frame while it floats */
void  g3d_water_wake_push(float x, float z, float dx, float dz, float length, float width, float depth);
/* hit: force > 0 sinks the water (something falling in) and < 0 raises it (something leaving); radius in meters */
void  g3d_water_wake_impulse(float x, float z, float radius, float strength);
/* height of the wake waves at (x, z) (0 outside the zone) */
float g3d_water_wake_height(float x, float z);
/* wake foam at (x, z) (0..1) */
float g3d_water_wake_foam(float x, float z);
/* wave speed (m/s), how much they are damped (per second) and how much foam they leave */
void  g3d_water_wake_set_style(float speed, float damping, float foam);
/* advances the simulation (called by the water renderer once per frame) */
void  g3d_water_wake_step(float dt);

/* for the water renderer: origin (x, z) of cell 0 and side in meters; data (height, foam) per cell */
int   g3d_water_wake_layout(float *ox, float *oz, float *size, int *cells);
const float *g3d_water_wake_texels(unsigned int *revision);
void  g3d_water_wake_shutdown(void);

/* AUTOMATIC WAKE (libmod_3d_water.c): the entity deforms the water by itself while touching it. Length and beam in meters,
   height = how tall it is above its origin (taken as its base); length <= 0 removes it. Turns the wave zone on if
   needed (160 m following the camera if the game does not call g3d_water_wake_center). */
int   g3d_entity_set_wake(int entity, float length, float width, float height);
int   g3d_water_wake_tracked(void);
/* every frame, from the renderer: pushes the wake of the flagged entities */
void  g3d_water_wake_auto(float dt, float cam_x, float cam_z);

#ifdef __cplusplus
}
#endif
#endif
