/*
 * libmod_3d_heat.h - Heat haze: the air above fires and explosions shimmers.
 *
 * During the frame, whatever is hot (fires, big flames, explosions) registers a source with g3d_heat_source.
 * After the effects, g3d_heat_render copies the scene once and redraws each source's area displaced by a
 * rising, wavy noise. Nothing in front of the hot air is dragged into it (scene depth).
 */
#ifndef __LIBMOD_3D_HEAT_H
#define __LIBMOD_3D_HEAT_H
#include "libmod_3d_camera.h"
#ifdef __cplusplus
extern "C" {
#endif
/* (x, y, z) = base of the hot column; w, h = its width and height in world units; strength 0..1 */
void g3d_heat_source(float x, float y, float z, float w, float h, float strength);
void g3d_heat_render(G3DCamera *camera, int flip_y);
void g3d_heat_set_enabled(int on);   /* 1 by default (0 on Vita) */
#ifdef __cplusplus
}
#endif
#endif
