/*
 * libmod_3d_cloth.h - Cloth simulation (flags, hanging sheets) via Verlet
 *
 * A cloth is a grid of particles linked by distance constraints, integrated with
 * Verlet and relaxed each frame. Pin an edge (hang/flag), blow wind on it, and
 * let a moving sphere (the character) push it. The result is a normal G3DMesh in
 * the active scene, so it gets textured/lit/shadowed like everything else.
 */

#ifndef __LIBMOD_3D_CLOTH_H
#define __LIBMOD_3D_CLOTH_H

#include "libmod_3d_texture.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create a cloth (width x height world units, nx*ny particles) with its top-left
   corner at (px,py,pz), flat in the XY plane hanging toward -Y. Spawns an entity
   in the active scene. Returns a cloth id, or -1. */
int g3d_cloth_create(float width, float height, int nx, int ny,
                     float px, float py, float pz);
/* Same, but the cloth's width axis points along (dirx,dirz) in the XZ plane
   instead of always +X -- needed to hang a cloth flat against a wall that
   doesn't face world X (a banner on a rotated building facade). */
int g3d_cloth_create_oriented(float width, float height, int nx, int ny,
                              float px, float py, float pz,
                              float dirx, float dirz);

/* Pin mode: 0 = top edge, 1 = top corners, 2 = left edge (flag). */
void g3d_cloth_pin(int cloth, int mode);

void g3d_cloth_set_wind(int cloth, float x, float y, float z, float strength);
void g3d_cloth_set_collider(int cloth, float x, float y, float z, float radius);
/* Global push: called by ANYTHING that must push cloths aside (the player, a
   rolling barrel, a car), once per frame with where it is and its thickness.
   Every cloth feels it, and it is forgotten when it stops being called. */
/* Returns how much cloth it is pushing right now (particles): 0 = air. With it,
   the pusher can slow down when crossing a heavy tarp. */
int  g3d_cloth_push(float x, float y, float z, float radius);
/* The same with a CAPSULE (from a to b, with a radius): the shape of a barrel, a
   person or a car, and it stops what sticks out from going through the cloth. */
int  g3d_cloth_push_capsule(float ax, float ay, float az,
                            float bx, float by, float bz, float radius);
void g3d_cloth_clear_collider(int cloth);
/* Capsules that only this cloth collides with (the body of who wears it): slot 0 to 11, radius 0 removes it. */
void g3d_cloth_set_capsule(int cloth, int slot, float ax, float ay, float az, float bx, float by, float bz,
                           float radius);
/* Where those capsules push the cloth out to (a wearer's back). (0,0,0): straight away from their axes. */
void g3d_cloth_set_way_out(int cloth, float x, float y, float z);
/* 0: the cloth does not feel the pushes that every cloth feels (g3d_cloth_push) */
void g3d_cloth_set_pushes(int cloth, int on);
void g3d_cloth_set_texture(int cloth, unsigned int gl_handle);
void g3d_cloth_set_texture_tex(int cloth, G3DTexture *tex);

/* Step the simulation by dt seconds and re-upload the mesh. */
void g3d_cloth_update(int cloth, float dt);

/* Removes a cloth from the world (and from the scene): without this, deleting it
   in the editor did not make it disappear -- it stayed drawn and still until restart. */
void g3d_cloth_destroy(int cloth);

void g3d_cloth_shutdown(void);
/* Moves ONE pin of the cloth: it is what allows hanging it from a moving rope
   (every frame it is told where that point of the rope is). */
void g3d_cloth_pin_move(int cloth, int i, int j, float x, float y, float z);
/* Shared with the ropes: moves a point away from this frame's pushes. */
int  g3d_push_apply(float *x, float *y, float *z);
void g3d_push_caducar(void);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_CLOTH_H */
