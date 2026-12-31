/* Camera post-processing: automatic exposure, color grading (white balance, contrast, saturation, LUT) and lens
   effects (vignette, grain, chromatic aberration). All applied in the renderer's tonemap pass.

   The engine works in gamma space (textures are not linearized); what needs linear light (measuring exposure, the
   AgX and Neutral tonemappers) linearizes with 2.2 and encodes again, so the default look does not change. */
#ifndef LIBMOD_3D_POST_H
#define LIBMOD_3D_POST_H

/* Automatic exposure: measures the average luminance (center-weighted) and brings it to middle gray little by little.
   comp_ev = correction in stops (+1 = twice the light); speed = adaptation speed (1/s, 0 = default value). */
void g3d_post_set_auto_exposure(int on, float comp_ev, float speed);
/* Limits of what it can correct, in stops relative to the manual exposure (by default -4..+4) */
void g3d_post_set_exposure_range(float min_ev, float max_ev);
/* temperature -1..1 (warm +), tint -1..1 (magenta +), contrast (1 = same), saturation (1 = same, 0 = gray) */
void g3d_post_set_grading(float temperature, float tint, float contrast, float saturation);
/* vineta 0..1, grano 0..1, aberracion cromatica 0..1 */
void g3d_post_set_lens(float vignette, float grain, float chromatic);
void g3d_post_set_local_exposure(int on, float shadow, float highlight);
void g3d_post_set_color_balance(float sr, float sg, float sb, float hr, float hg, float hb, float vibrance);
/* Color LUT: PNG strip (N*N x N, the Unity/Unreal format) or .cube (Resolve, Photoshop...). "" or NULL removes it.
   Returns 1 if it was loaded. */
int g3d_post_set_lut(const char *path, float strength);

/* For the renderer. g3d_post_exposure measures the HDR image and returns the 1x1 texture with log2 of the adapted
   luminance, or NULL if automatic exposure is off. g3d_post_bind sets the uniforms and textures in the tonemap shader
   (units 3 and 4); fallback = white texture to leave something bound (Vulkan). */
void *g3d_post_exposure(void *hdr_tex, void *geo, int w, int h, float pre_exposure);   /* measures after the manual exposure */
void g3d_post_bind(void *shader, void *exposure_tex, void *fallback_tex, int out_w, int out_h);
void g3d_post_shutdown(void);

/* Depth of field: focus in meters (<= 0: automatic, what is at the center of the image), aperture (how much what is
   not at that distance blurs; 0 = none), maximum blur in pixels at 1080p (12 by default) */
void g3d_post_set_dof(int on, float focus_dist, float aperture, float max_blur);
/* Motion blur: strength = fraction of one frame's motion at 60 fps (0.5 = 180 degree shutter, the cinema one);
   it does not depend on the real fps. Uses the TAA per-object motion vectors (even if TAA is off). */
void g3d_post_set_motion_blur(int on, float strength);
int  g3d_post_motion_blur_on(void);
/* For the renderer: once per frame when the post-processing starts; and DOF + motion blur on the HDR image
   (returns the resulting texture, or the input one if there is nothing to do) */
void g3d_post_frame(void);
void *g3d_post_dof_mb(void *hdr_tex, void *depth_tex, void *mv_tex, void *geo, int w, int h, float proj_m10, float proj_m14, int persp);

#endif
