/*
 * libmod_3d_atmosphere.h - Physically based sky and aerial perspective (G3D_SET_ATMOSPHERE)
 *
 * The model of Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique" (EGSR 2020):
 * Rayleigh + Mie + ozone over a curved Earth, with multiple scattering. Two tables depend only on the parameters and
 * are made on the CPU (transmittance 256x64, multiple scattering 32x32); the sky as seen from the camera (192x108) is
 * redrawn on the GPU when the sun or the camera height change. The sky dome, the IBL capture, the fog color and the
 * clouds' ambient read from there; distant things take the air between them and the camera (aerial perspective) in a
 * full screen pass over the opaque scene.
 */
#ifndef LIBMOD_3D_ATMOSPHERE_H
#define LIBMOD_3D_ATMOSPHERE_H

#include "libmod_3d_camera.h"
#include "libmod_3d_math.h"
#include "libmod_3d_shader.h"

void g3d_atmosphere_set(int on);
/* haze: aerosols (Mie) x, 1 = clear day, 3-6 = hazy summer, 10+ = smog; distance: world units -> meters x (1 = a unit
   is a meter; > 1 makes the haze come closer, for worlds smaller than the real thing); brightness: sky x (1 = the
   engine's usual range for a sun of intensity ~2) */
void g3d_atmosphere_params(float haze, float distance, float brightness);
int  g3d_atmosphere_active(void);

/* Start of the frame (before the IBL capture): tables up to date, sky seen from this camera, CPU colors. */
void g3d_atmosphere_update(G3DCamera *camera);

/* GLSL for the sky dome: declares uAtmo*, uAtmoSky, uAtmoT and g3dAtmoSky(dir) / g3dAtmoSun(dir). */
extern const char *g3d_atmosphere_sky_glsl;
/* Binds the tables (units: transmittance, sky view) and sets the uniforms of g3d_atmosphere_sky_glsl. */
void g3d_atmosphere_bind_sky(G3DShaderProgram *sh, int unit_t, int unit_sky);

/* Colors of the sky at the zenith and at the horizon (averaged around), in the same scale the dome draws. 0 = off. */
int  g3d_atmosphere_colors(float top[3], float horizon[3]);

/* Aerial perspective over dst (the HDR target): depth = its depth texture, inv_vp/cam of this frame. Leaves dst bound. */
void g3d_atmosphere_aerial_pass(rhi_texture *depth, Mat4 inv_vp, Vec3 cam, int w, int h, rhi_target *dst);

void g3d_atmosphere_shutdown(void);

#endif
