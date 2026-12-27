/*
 * libmod_3d_fx.h - "Real" particle effects: smoke, flames and sparks.
 *
 * They are all shaded billboards (animated fbm noise) drawn in ONE single call: the game only emits
 * particles with g3d_fx_emit and the engine moves them, grows them, colors them by age and fades them.
 *   kind 0 = SMOKE  (normal blending, sorted far to near). pal 0 = white/dust, 1 = dark soot.
 *   kind 1 = FLAME  (bright blending, color by temperature/age: white->yellow->orange->red).
 *                   pal 0 = orange fire, 1 = blue fire, 2 = purple fire. stretch > 0 stretches the flame in
 *                   the direction of its velocity (tongue of fire).
 *   (rvx,rvy,rvz) = carrier velocity: the particle moves with v + rv but is oriented/stretched only by v
 *   (so a flame can stick to a running kart: rv = kart velocity, v = jet backwards).
 *   kind 2 = SPARK  (bright point stretched along its velocity). pal 0 yellow, 1 blue, 2 orange, 3 purple, 4 red, 5 green, 6 white.
 *   kind 4 = EMBER  (glowing ember carried up by hot air, swirling and flickering). Same palette as the spark.
 *   kind 5 = FIREBALL (a billowing ball of fire, as in explosions; palettes as the flame). Type 1 flames are
 *            upright tongues of fire anchored near their base, like the campfire.
 *   Smoke pal 2 = grey wood smoke. Smoke is lit by the sun and the sky; everything fades softly where it meets
 *   the scene (soft particles) and goes into the fog.
 *   kind 3 = WATER  (normal blending, with the smoke): pal 0 = spray falling with gravity (the wake of a boat, a
 *                   splash), pal 1 = mist that floats and slows down.
 */
#ifndef __LIBMOD_3D_FX_H
#define __LIBMOD_3D_FX_H
#include "libmod_3d_camera.h"
#ifdef __cplusplus
extern "C" {
#endif
void g3d_fx_emit(int kind, int pal, float x, float y, float z, float vx, float vy, float vz,
                 float life, float size0, float size1, float alpha, float stretch, float rvx, float rvy, float rvz);
/* Explosion at (x, y, z): flash, fireball, soot, dust, sparks and embers, a light that fades in a second and
   shimmering hot air. size 1 = a car; 0.3 = a grenade; 4 = a fuel depot. */
void g3d_fx_explosion(float x, float y, float z, float size);
void g3d_fx_frame_lights(Vec3 cam);   /* called while the frame's lights are built */
void g3d_fx_clear(void);
void g3d_fx_render(G3DCamera *camera, int flip_y);
#ifdef __cplusplus
}
#endif
#endif
