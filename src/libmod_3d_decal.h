/*
 * libmod_3d_decal.h - Decals on the ground and walls: tire marks, footprints, stains, burns...
 *
 * They all go in ONE ring of up to G3D_DECAL_MAX quads and are drawn in ONE call, without entities: each mark used to
 * be a transparent entity with its own draw call (700 marks = 700 calls). The fading is done by the GPU: adding one
 * costs writing 6 vertices, and what does not change is not uploaded again.
 *
 * The blend is multiplicative: the decal tints what is already drawn and lit (color * (1 - alpha) + tint * alpha),
 * so it darkens the same in full sun, at night or in a tunnel and needs no lights of its own. It does not write depth.
 */
#ifndef __LIBMOD_3D_DECAL_H
#define __LIBMOD_3D_DECAL_H
#include "libmod_3d_camera.h"
#ifdef __cplusplus
extern "C" {
#endif
#define G3D_DECAL_MAX 4096
/* A width x length rectangle centered at (x, y, z), with its normal towards +Y rotated 'pitch' degrees around X and then
   'yaw' around Y (like g3d_entity_set_rotation); the length goes along Z. Tint (r, g, b) 0..1 and opacity 'alpha' 0..1.
   Lasts 'life' seconds: in the second half it fades. life <= 0 = does not expire (until the ring reuses it or
   g3d_decal_clear). Returns its slot (0..G3D_DECAL_MAX-1); when the ring is full the oldest gives up its place. */
int  g3d_decal_add(float x, float y, float z, float pitch, float yaw, float width, float length,
                   float r, float g, float b, float alpha, float life);
/* The same, but round (an ellipse width x length) with a ragged edge and denser in the middle: burns, splashes,
   puddles, craters. Each one has its own edge. */
int  g3d_decal_add_round(float x, float y, float z, float pitch, float yaw, float width, float length,
                         float r, float g, float b, float alpha, float life);
void g3d_decal_clear(void);
int  g3d_decal_count(void);   /* cuantas siguen vivas */
void g3d_decal_render(G3DCamera *camera, int flip_y);
#ifdef __cplusplus
}
#endif
#endif
