/*
 * libmod_3d_weather.h - Weather: snow and rain.
 *
 * The GPU does everything: each particle is computed in the shader from its number and the time (they need not be moved
 * from the CPU nor emitted), and they repeat in a box that follows the camera (what leaves on one side enters on the other):
 * there is always snow or rain around however much the camera moves. Drawn with depth test: walls and roofs
 * hide them.
 *   type 1 = SNOW  (flakes that fall slowly, sway and are carried by the wind)
 *   type 2 = RAIN  (fast vertical streaks)
 *   intensity 0..1 = how many particles are visible (0 = none, can be raised and lowered gradually when entering and leaving the area)
 */
#ifndef __LIBMOD_3D_WEATHER_H
#define __LIBMOD_3D_WEATHER_H
#include "libmod_3d_camera.h"
#include "libmod_3d_shader.h"
#ifdef __cplusplus
extern "C" {
#endif
void g3d_weather_set(int type, float intensity);                 /* type: 0 none, 1 snow, 2 rain */
void g3d_weather_set_wind(float wx, float wz);
void g3d_weather_wind_dir(float out[4]);   /* vegetation: unit direction x, z, strength (1 = breeze), 0 */                   /* viento horizontal en m/s */
/* size_mul: size of each particle (1 = normal); speed_mul: fall speed (1 = normal); color; area: box side in m (50 by default) */
void g3d_weather_set_style(float size_mul, float speed_mul, float r, float g, float b, float area);
/* wet surfaces: wet 0..1 (everything darker and shinier), puddles 0..1 (puddles on the ground), rain 0..1 (drop ripples) */
void g3d_weather_set_wetness(float wet, float puddles, float rain);
void g3d_weather_get_wetness(float out[4]);                      /* wet, puddles, rain, tiempo en segundos */
float g3d_weather_puddle_at(float x, float z);                   /* 0..1: puddle at that point (flat ground) */
void g3d_weather_render(G3DCamera *camera, int flip_y);
/* Roof map (what is above each point, around the camera): under a roof no drops fall and the ground does not get wet. */
void g3d_weather_frame(G3DCamera *camera);                       /* at the start of each render: casts the rays due */
void g3d_weather_roof_bind(G3DShaderProgram *sh, int unit);    /* uRoof... to the shader, texture on unit unit */
float g3d_weather_cover(float x, float y, float z);              /* 0..1: how sheltered that point is */
float g3d_weather_shelter(void);                                 /* 0..1: how sheltered the camera is (for the sound) */
#ifdef __cplusplus
}
#endif
/* SETTLED SNOW: 0..1, how much it whitens what faces up (ground, roofs, treetops), in patches, not under a roof */
void  g3d_weather_snow(float amount);
void  g3d_weather_hole(float x, float y, float z, float r);   /* no flakes or drops inside that sphere (a car, r = 0 none) */
float g3d_weather_get_snow(void);

#endif
