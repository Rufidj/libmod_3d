/*
 * libmod_3d_fsr3.h - AMD FSR 3.1 temporal upscaling (FidelityFX Super Resolution, MIT license, see third_party/fsr3/LICENSE.txt).
 *
 * The scene is drawn at a lower resolution with a different subpixel offset every frame (the TAA one, with more
 * phases); FSR 3.1 rebuilds the image at screen resolution accumulating frames with the motion vectors (camera +
 * objects), the depth and its detection of disocclusions, shading changes and fine detail. It replaces TAA (it is also
 * its antialiasing) and FSR 1. It runs in HDR, before bloom and tonemapping.
 *
 * Compute passes (tools/gen_fsr3.py generates them from AMD's GLSL code): prepare inputs, luma pyramid, shading change
 * pyramid and map, reactivity, luma instability, accumulation and, optionally, RCAS (sharpening).
 * Needs compute (OpenGL 4.3 or Vulkan); without it, it is not enabled.
 */
#ifndef __LIBMOD_3D_FSR3_H
#define __LIBMOD_3D_FSR3_H

#include "libmod_3d_math.h"

#ifdef __cplusplus
extern "C" {
#endif

/* on: 1 = FSR 3.1; scale: render / screen resolution (0.5 = performance, 0.59 = balanced, 0.67 = quality,
   0.77 = ultra quality, 1.0 = native antialiasing only); sharpness 0..1 (0 = no RCAS) */
void  g3d_fsr3_set(int on, float scale, float sharpness);
int   g3d_fsr3_enabled(void);
float g3d_fsr3_scale(void);
void  g3d_fsr3_reset(void);

/* For the renderer: offset phases for this ratio (8 x (screen / render)^2) */
int   g3d_fsr3_jitter_phases(int render_w, int display_w);
/* HDR color, depth and vectors (RG16F, previous_uv - uv) at render_w x render_h -> RGBA16F texture of out_w x out_h
   (rhi_texture*), or NULL if it could not. proj: camera projection (without offset); jitter in pixels. */
void *g3d_fsr3_dispatch(void *color, void *depth, void *motion, int render_w, int render_h, int out_w, int out_h,
                        Mat4 proj, float jitter_x, float jitter_y, float dt_seconds, int reset);
void  g3d_fsr3_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
