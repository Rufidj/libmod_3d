/*
 * libmod_3d_taa.h - Temporal antialiasing (TAA).
 *
 * Every frame the projection is shifted by a fraction of a pixel (Halton 2,3 sequence), so that in a few
 * frames each pixel has sampled several points of its area. The TAA pass reprojects the accumulated image of the
 * previous frame onto the current one with depth and the camera matrices, clips it to what is plausible given the
 * neighbours of the current pixel (so it leaves no trails when something appears or moves) and blends it with the new sample.
 * It runs in HDR, before bloom and tonemapping. It removes jaggies AND the flicker of fine details (fences,
 * grass, highlights), which a spatial AA like SMAA cannot remove.
 */
#ifndef __LIBMOD_3D_TAA_H
#define __LIBMOD_3D_TAA_H

#include "libmod_3d_math.h"

#ifdef __cplusplus
extern "C" {
#endif

void  g3d_taa_set_enabled(int enable);
int   g3d_taa_enabled(void);
/* Weight of the new sample (0.05 = smoother and more stable, 0.2 = reacts faster); default 0.1 */
void  g3d_taa_set_blend(float w);
/* Forgets the history (abrupt camera change, scene cut): the next frame starts from scratch */
void  g3d_taa_reset(void);

/* For the renderer */
void  g3d_taa_frame_begin(int w, int h, Mat4 view, Mat4 proj_unjittered);   /* sets this frame's jitter */
void  g3d_taa_jitter_off(void);                                                /* the scene is already drawn */
void  g3d_taa_apply_jitter(Mat4 *proj);                                        /* used by g3d_camera_get_projection */
/* Projection WITH jitter (and flip) the scene is rasterized with: the velocity pass uses the same */
void  g3d_taa_set_raster_proj(Mat4 proj_jittered);
/* Per-object motion vectors: the renderer records each opaque entity it draws (model matrix and, if GPU
   skinned, its bone model). Those that moved since the previous frame are redrawn into a velocity texture
   that the resolve uses instead of the camera motion. Returns 0 if there is no TAA this frame. */
int   g3d_taa_motion_on(void);
void  g3d_taa_motion_note(int entity_id, void *mesh, Mat4 model, void *skin_model);
/* Resolve: HDR color and depth of this frame -> texture (rhi_texture*) with the accumulated image, or NULL */
void *g3d_taa_resolve(void *hdr_color, void *depth, int w, int h);
/* External resolve (FSR 3): TAA only provides the jitter (with `phases` positions) and the vectors; it does not resolve */
void  g3d_taa_set_external(int on, int phases);
/* Vectors without TAA (motion blur): TAA tracks matrices and records objects, without jittering the camera */
void  g3d_taa_set_need_motion(int on);
void  g3d_taa_jitter_pixels(float *x, float *y);                               /* this frame's jitter, in pixels */
int   g3d_taa_take_reset(void);                                                 /* 1 = the history is invalid (and it is marked as handled) */
/* Full-screen motion vectors (RG16F, previous_uv - uv) of this frame, or NULL */
void *g3d_taa_motion_vectors(void *depth, int w, int h);
void  g3d_taa_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
