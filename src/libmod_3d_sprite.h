/*
 * libmod_3d_sprite.h - 2D sprites inside the 3D world (HD-2D / Octopath style).
 *
 * A sprite is a quad that faces the camera and is drawn IN THE OPAQUE PASS with
 * alpha test (discard), so it hides and is hidden by 3D geometry without
 * needing to sort anything.
 *
 * The texture comes from a normal BennuGD2 graphic (FPG/MAP/PNG already loaded):
 * the libmod_3d.c layer takes the GRAPH with bitmap_get(file, graph) and passes
 * the OpenGL texture id here. That is why the sprite is animated as
 * in 2D -- changing 'graph' -- and the graphic need not be loaded twice.
 */
#ifndef __LIBMOD_3D_SPRITE_H
#define __LIBMOD_3D_SPRITE_H

#include "libmod_3d_camera.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Facing mode */
#define G3D_SPRITE_CYLINDRICAL  0   /* rotates only horizontally: stays upright (characters) */
#define G3D_SPRITE_SPHERICAL    1   /* always faces the camera (items, effects) */

int  g3d_sprite_create(int scene_id, float x, float y, float z);
void g3d_sprite_set_origin(float x, float y, float z, float yaw);
void g3d_sprite_destroy(int id);
void g3d_sprites_clear(void);
int  g3d_sprite_count(void);
int  g3d_sprite_alive(int id);

void g3d_sprite_set_position(int id, float x, float y, float z);
void g3d_sprite_get_position(int id, float *x, float *y, float *z);

/* Texture + crop inside it (u0,v0)-(u1,v1) and the graphic's size in pixels,
   which gives the quad's aspect ratio. */
void g3d_sprite_set_texture(int id, unsigned int gl_tex, int px_w, int px_h,
                            float uscale, float vscale);

/* Sprite sheet: instead of one graphic per frame (FPG), a single graphic
   split into cells. Either a regular grid (columns x rows + frame number)
   or the crop in pixels, for irregular sheets. */
void g3d_sprite_set_grid(int id, int cols, int rows);
void g3d_sprite_set_frame(int id, int frame);
void g3d_sprite_set_cell(int id, int x, int y, int w, int h);

/* Size in the world: either the height in units is fixed, or one says how many pixels
   of the graphic fit in one world unit (handy for pixel art). */
void g3d_sprite_set_height(int id, float world_height);
void g3d_sprite_set_pixels_per_unit(int id, float ppu);

/* Point of the graphic placed at x,y,z. (0.5, 1.0) = bottom-center: the character's
   feet on the ground. If the graphic has control point 0, the BennuGD2 layer
   uses it instead. */
void g3d_sprite_set_anchor(int id, float ax, float ay);

void g3d_sprite_set_billboard(int id, int mode);
void g3d_sprite_set_cutout(int id, float threshold);   /* alpha below this = hole */
void g3d_sprite_set_tint(int id, float r, float g, float b, float a);
void g3d_sprite_set_flip(int id, int flip_x);
void g3d_sprite_set_scale(int id, float s);            /* the 'size' local (1.0 = 100%) */
void g3d_sprite_set_visible(int id, int visible);

/* Direction (0..ndirs-1) in which the sprite must be drawn: 0 = facing
   the camera, and it goes round. With this the .prg picks the graphic of its N poses. */
int  g3d_sprite_direction(int id, float angle_rad, int ndirs, G3DCamera *camera);

/* Drawing (called by the renderer, in the opaque pass). */
void g3d_sprites_render(G3DCamera *camera, int flip_y);
/* Shadows: the same quads in the shadow map, with the same alpha test. */
void g3d_sprites_render_depth(const float *light_view_proj16);
void g3d_sprite_set_shadow(int id, int on);
/* Filtering: nearest by default (pixel art); 1 = bilinear smoothing. */
void g3d_sprite_set_smooth(int id, int on);
/* 1 (default) = affected by the scene light: darkens at night and with the
   day cycle, instead of always being at full brightness. */
void g3d_sprite_set_lit(int id, int on);
/* 1 (default) = the screen position is rounded to whole pixels, so
   pixel art does not shimmer when moving. */
void g3d_sprite_set_snap(int id, int on);

void g3d_sprites_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
