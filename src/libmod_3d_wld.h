/*
 * libmod_3d_wld.h - DIV Games Studio 2 "mode 8" maps (.wld) as a modern 3D level.
 *
 * A .wld is a 2D map of regions (sectors): each region has a floor height, a ceiling height and
 * textures, and walls separate one region from another (or from the void). The loader rebuilds it as
 * real geometry (floors, ceilings, walls and steps) in a static G3DModel, so the level gets the
 * lighting, shadows, collision and the rest of the engine. Written from the file format; no DIV code.
 *
 * Coordinates: map x -> world X, map y (as the DIV editor shows it, y down) -> world Z, heights -> Y.
 * Everything is multiplied by `scale` (map units -> world units; 0 = 1/40, so a 64-unit DIV character is 1.6 m).
 */
#ifndef __LIBMOD_3D_WLD_H
#define __LIBMOD_3D_WLD_H

#include "libmod_3d_mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Gives the texture of graphic `code` (a G3DTexture*, already on the GPU) and its size in pixels, or
   NULL if there is none. The host takes it from wherever the graphics are (a BennuGD FPG). It is asked
   once per code. */
typedef void *(*g3d_wld_texture_fn)(void *user, int code, int *width, int *height);

/* Load a .wld into a static model (one submesh per texture). NULL on failure. The map is remembered
   as "the last .wld" for the queries below. */
G3DModel *g3d_wld_load(const char *path, float scale, g3d_wld_texture_fn tex, void *user);

/* Of the last loaded .wld: */
int   g3d_wld_flag_count(void);
/* Position of flag `number` (the number given in the DIV editor), on the floor of its region.
   0 if there is no such flag. */
int   g3d_wld_flag(int number, float *x, float *y, float *z);
/* Floor and ceiling height (world units) at world (x, z); 0 if outside the map. */
int   g3d_wld_heights(float x, float z, float *floor_y, float *ceil_y);
/* Code of the background (sky) graphic of the map, 0 if none. */
int   g3d_wld_sky_code(void);

/* Lights of the covered rooms (regions with a ceiling texture: the sun does not reach them): one point light in a
   small room, a grid of them in a big one, just under the ceiling. Off (strength 0) until asked for; r,g,b = 0 keeps
   the colour (warm white). They assume the model was placed at the origin without scaling. */
void  g3d_wld_set_lights(float strength, float r, float g, float b);
int   g3d_wld_light_count(void);
/* called while the frame's lights are built (libmod_3d_light.c) */
void  g3d_wld_frame_lights(Vec3 cam);

#ifdef __cplusplus
}
#endif

#endif
