/*
 * libmod_3d_clouds.h - noise volumes of the volumetric clouds (see libmod_3d_clouds.c).
 */
#ifndef __LIBMOD_3D_CLOUDS_H
#define __LIBMOD_3D_CLOUDS_H
#include "libmod_3d_rhi.h"

int  g3d_clouds_ready(void);                                       /* makes the textures the first time; 1 = there are */
void g3d_clouds_bind(int unit_shape, int unit_detail, int unit_weather);
void g3d_clouds_shutdown(void);

#endif
