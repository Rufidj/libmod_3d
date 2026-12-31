#ifndef LIBMOD_3D_SOFTOCC_H
#define LIBMOD_3D_SOFTOCC_H
/* Software occlusion culling for entities (libmod_3d_softocc.c): the big opaque occluders of the frame (buildings,
   large rocks, the terrain) are rasterized on the CPU into a small depth buffer and each entity's box is tested
   against it. Same frame, no latency, no GPU queries: it is what entities use where there are no occlusion queries
   (Vulkan). Every rule errs toward drawing. */
#include "libmod_3d_camera.h"

/* Rasterizes this frame's occluders seen from `camera` and marks each entity's occ_visible. 0 = not run (off). */
int g3d_softocc_frame(G3DCamera *camera, int *entities, int entity_count);
int g3d_softocc_active(void);             /* the last frame ran it (occ_visible holds its answer) */
void g3d_softocc_stats(int *occluders, int *triangles, int *hidden);
#endif
