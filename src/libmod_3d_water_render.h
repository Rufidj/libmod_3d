/*
 * libmod_3d_water_render.h - Drawing the unified water field
 *
 * Renders whatever libmod_3d_water_field.c says is wet, at the best quality the
 * GPU supports (see libmod_3d_glcaps.h). Sea, lakes and rivers are one draw
 * call over one persistent grid: the grid never changes, the field texture does.
 *
 * This replaces the old per-frame CPU mesh rebuild. Nothing here writes to the
 * field -- rendering is strictly a reader, so the simulation stays identical on
 * every platform and only the look degrades on weaker hardware.
 */

#ifndef __LIBMOD_3D_WATER_RENDER_H
#define __LIBMOD_3D_WATER_RENDER_H

#include "libmod_3d_camera.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Draw the water. Safe to call with no field: it does nothing. `flip_y` matches
   the projection Y-flip the renderer uses when drawing into a GRAPH FBO. */
void g3d_water_render(G3DCamera *camera, int flip_y);

/* Wave shape. `choppy` (0..1) trades round swell for sharp, peaked crests. */
void g3d_water_render_set_waves(float amplitude, float wavelength, float speed,
                                float choppy);

/* Optical properties. `absorption` is per-channel extinction per world unit --
   this is what makes water look like water, so keep red much higher than blue
   (clear water is roughly 0.45, 0.09, 0.045). `scatter` is the colour light
   picks up bouncing around inside the body. */
void g3d_water_render_set_optics(float ar, float ag, float ab,
                                 float sr, float sg, float sb,
                                 float roughness, float opacity);

/* Foam intensity (0 = none) and how strongly the surface bends what is behind
   it (0 = no refraction). */
void g3d_water_render_set_detail(float foam, float refraction);

/* Falling water. Where the water SURFACE itself drops steeply, this same mesh
   stops being a surface and becomes the curtain of a waterfall: no waves, faces
   downhill, streaks that accelerate as they fall and foam that keeps building
   all the way to the bottom.
   `slope` is the drop per unit of ground that counts as falling (1 = 45
   degrees; it must be a SLOPE and not a height, or on fine cells every hillside
   sprouts a curtain), `drop` the smallest whole fall worth drawing, and
   `foam`/`mist` the look at the foot. `slope` huge turns the whole thing off. */
void g3d_water_render_set_falls(float slope, float drop, float foam, float mist);

/* White water of rivers and streams: foam born where the current is fast and shallow, piles up against rocks, shears
   round them or runs down a steep stretch, then carried downstream by the flow. 1 = default, 0 = none. */
void g3d_water_render_set_river_foam(float amount);
/* The tileable surface detail the water uses (RG ripple slope, B foam lace, A ripple height): *n = side, n*n*4
   bytes, caller frees. Generated on the CPU, the same pixels the renderer uploads. */
unsigned char *g3d_water_detail_pixels(int *n);

/* Water styles: different looks for seas, lakes, rivers or painted zones (up to 8; style 0 = the default look
   that set_optics / set_detail edit). Each pixel blends the styles of the zones that cover it and, where none
   does, the style of its class: sea (open water at sea level), lake (still inland water) or river (inland water
   that runs: it fades in with the speed of the current). One style in use costs nothing. */
int  g3d_water_style_create(void);                           /* a copy of style 0; -1 when all 8 are taken */
void g3d_water_style_destroy(int style);                     /* its classes go back to 0, its zones are removed */
int  g3d_water_style_set_optics(int style, float ar, float ag, float ab,   /* absorption per metre (RGB)       */
                                float sr, float sg, float sb,              /* colour scattered back by the body */
                                float roughness);
int  g3d_water_style_set_foam(int style, float foam);       /* shore/crest/white-water foam amount (0.55 default) */
int  g3d_water_style_set_ripples(int style, float strength, float scale);   /* 1, 1 = default; scale = size */
/* Own detail: a tileable tangent-space normal map (u = world X, v = world Z; its steepness is normalised, use
   set_ripples for strength) and/or a grey foam pattern (white foams first). NULL/"" keeps the generated one. */
int  g3d_water_style_set_texture(int style, const char *normal_png, const char *foam_png);
int  g3d_water_style_set_classes(int sea, int lake, int river);
/* Zones, painted in order over the field; feather = width of the soft border in world units. */
int  g3d_water_style_zone(int style, float x, float z, float radius, float feather);
int  g3d_water_style_zone_rect(int style, float x0, float z0, float x1, float z1, float feather);
void g3d_water_style_clear_zones(void);

/* Caustics: the net of light the surface casts on everything beneath it.
   0 disables the pass entirely; 1 is the default strength. */
void g3d_water_render_set_caustics(float strength);
float g3d_water_render_get_caustics(void);

/* Waves of inland water (lakes, pools, rivers: whatever is not at sea level) relative to the sea's.
   0 = mirror with only ripples .. 1 = the same waves as the sea. Default 0.12. */
void g3d_water_render_set_inland(float waves);

/* Beach surf: waves that shoal, break into a white line and run up the sand.
   `amount` 0 disables it. `wavelength` is measured in units of DEPTH (the phase
   follows the bottom, which is what turns the crests to face the shore), `speed`
   is how fast they roll in, and `runup` is how far up the beach the swash
   reaches, in world units. */
void g3d_water_render_set_surf(float amount, float wavelength, float speed,
                               float runup);

/* Shape of the shore swell: crest `height` in world units, and the compass
   `direction_deg` it rolls in from. Direction only rules out at sea -- as the
   waves feel the bottom they refract and turn to face the shore anyway, which is
   what real ones do. */
void g3d_water_render_set_surf_wave(float height, float direction_deg);

/* A boat's hull (index 0..3): the sea is not drawn inside an ellipse with blunt
   ends, centred at x, z and heading yaw_mdeg. Half length 0 removes it. */
void g3d_water_render_set_hull(int index, float x, float z, float yaw_mdeg,
                               float half_length, float half_beam);
float g3d_water_surf_height(float x, float z);
void g3d_water_set_curl(float amount);

/* Underwater look while the camera is submerged: how far you can see, and how
   strong the shafts of sunlight are (0 = none). */
void g3d_water_render_set_underwater(float visibility, float shafts);
/* Manual water volumes (boxes the field does not know: the tank of an underground aquarium). Inside, submerged
   camera ('wobble' and r,g,b tint) and caustics by 'caustics'. Returns its index or -1 (two at most). */
int  g3d_water_render_volume_add(float x0, float z0, float x1, float z1, float top, float bot,
                                 float caustics, float wobble, float r, float g, float b);
void g3d_water_render_volume_clear(void);
int  g3d_water_render_volume_at(float x, float y, float z, float *tint, float *wobble);

/* Force the surface geometry path off/on regardless of hardware, for testing
   the fallback look. -1 = automatic (the default). */
void g3d_water_render_force_tessellation(int mode);

/* How far past the terrain the sea is drawn, as a multiple of the field size
   (default 4). Only matters when a sea level is set. */
void g3d_water_render_set_sea_extent(float multiple);

/* Read back the persistent foam field (one float per cell, 0..1) into `out`,
   which must hold side*side floats; `side` receives the field side. Returns 0
   when there is no foam field yet or the hardware has no compute. Exists so the
   foam can be measured, not just looked at. */
int g3d_water_render_foam_readback(float *out, int *side);

void g3d_water_render_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_WATER_RENDER_H */
