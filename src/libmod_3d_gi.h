#ifndef LIBMOD_3D_GI_H
#define LIBMOD_3D_GI_H
/* Global illumination with ray traced probes (Vulkan with ray tracing and reflections support).
   A grid of probes follows the camera; every frame each probe shoots rays into the scene (TLAS), shades what they hit
   (material color/texture, sun with its shadow, its own light, and the probes' previous light: several bounces) and
   keeps the result as L1 spherical harmonics. The ray traced PBR then takes its diffuse ambient from the 8 probes
   around each point instead of the sky: light bouncing off walls and ground, dark interiors, color bleeding.
   Turned on with g3d_gi_set(1), G3D_GI=1 in the environment or gi=1 in g3d.cfg (needs ray tracing on). */
#include "libmod_3d_camera.h"
#include "libmod_3d_math.h"

#define G3D_GI_UNIT 25   /* PBR texture unit of the probes */

void  g3d_gi_set(int on);
int   g3d_gi_wanted(void);
/* spacing between probes (world units) and probes per axis (x, y, z); defaults 4, 24, 8, 24 */
void  g3d_gi_set_grid(float spacing, int nx, int ny, int nz);
void  g3d_gi_set_rays(int rays);        /* rays per probe and frame (default 24) */
/* once per frame, after the TLAS: updates the probes around the camera. sun_dir: direction the light travels;
   sun_rgb: color * intensity (0 = no sun); amb_rgb: flat ambient (used for misses when there is no IBL) */
void  g3d_gi_frame(G3DCamera *cam, Vec3 sun_dir, Vec3 sun_rgb, Vec3 amb_rgb);
int   g3d_gi_active(void);              /* probes ready this frame */
void  g3d_gi_values(float out[8]);      /* what the PBR's GI uniforms depend on (view signature) */
void  g3d_gi_bind_texture(void);        /* every draw: the probes on G3D_GI_UNIT */
void  g3d_gi_set_uniforms(void *shader);/* when the view's uniforms are sent */
void  g3d_gi_shutdown(void);

/* PBR patch text (libmod_3d_shader.c, ray traced variants) */
extern const char g3d_gi_frag_decl[];

#endif
