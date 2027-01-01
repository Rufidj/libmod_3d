/*
 * libmod_3d_cascade.h - Scenery waterfalls (water falling from an edge into a pool)
 *
 * A hand-placed waterfall: the edge (x, y, z), where the water leaves towards (dx, dz), the width and the height of the
 * fall down to the pool surface. It is drawn with three pieces that look good up close and from afar:
 *   - the CURTAIN: three layers (core, jets and strands) leaving the edge on their fall parabola; jets that
 *     accelerate on the way down, a broken edge that frays, the light of scattering water (it does not go dark in the
 *     shade) and soft edges against rock and water (scene depth);
 *   - the MIST: soft clouds born at the foot that rise and spread (soft particles, no cut against the ground);
 *   - the FOOT: foam and ripples leaving the impact on the pool surface.
 * It does not depend on the water field: it works the same with lakes, rivers, the sea or no water.
 */
#ifndef LIBMOD_3D_CASCADE_H
#define LIBMOD_3D_CASCADE_H

#include "libmod_3d_camera.h"

#ifdef __cplusplus
extern "C" {
#endif

#define G3D_MAX_CASCADES 64

/* Returns the waterfall id, or -1. (dx, dz) need not be normalized. */
int  g3d_cascade_add(float x, float y, float z, float dx, float dz, float width, float drop);
/* flow: 0.3 trickles .. 1 normal .. 1.6 torrent; mist and foam: 0 none .. 1 normal .. 2 lots. */
void g3d_cascade_set_style(int id, float caudal, float niebla, float espuma);
/* speed m/s: thrown in an arc at that speed (over a road, e.g.); 0 = from the flow */
void g3d_cascade_set_launch(int id, float speed);
/* half thickness in metres: the fall is drawn as a body of water (ray marched) instead of sheets; 0 = sheets */
void g3d_cascade_set_volume(int id, float thickness);
/* who stands under a body of water: (x, y, z) the top, radius of the gap it opens below; 0 = nobody */
void g3d_cascade_set_obstacle(int id, float x, float y, float z, float radius);
void g3d_cascade_set_color(int id, float r, float g, float b);   /* water tint (light greenish blue by default) */
void g3d_cascade_remove(int id);
void g3d_cascade_clear(void);
int  g3d_cascade_count(void);

void g3d_cascade_render(G3DCamera *camera, int flip_y);
/* Only the curtains. The renderer draws them BEFORE copying the scene for the water, so the pool reflects and
   refracts them; g3d_cascade_render does not repeat them in that frame. */
void g3d_cascade_render_curtains(G3DCamera *camera, int flip_y);
/* The feet of the waterfalls, so the water can draw the impact: up to `max` entries of 8 floats
   (x, y, z of the center, radius, flow, foam, 0, 0), the closest to (camx, camz). Returns how many. */
int  g3d_cascade_impacts(float *out, int max, float camx, float camz);
void g3d_cascade_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
