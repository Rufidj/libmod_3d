/*
 * libmod_3d_dlss.h - NVIDIA DLSS (Super Resolution and DLAA) as a temporal upscaler, an alternative to FSR 3.1.
 *
 * Only with Vulkan and an NVIDIA RTX GPU, and only if the libg3d_dlss.so plugin (built separately with the NVIDIA SDK,
 * see dlss/dlss.cmake) is next to the module. It receives the same as FSR 3.1: HDR color at a lower resolution with a
 * subpixel offset, depth and motion vectors; it returns the image at screen resolution, before bloom and tonemapping.
 */
#ifndef __LIBMOD_3D_DLSS_H
#define __LIBMOD_3D_DLSS_H

#ifdef __cplusplus
extern "C" {
#endif

/* on: 1 = DLSS; quality: 0 = DLAA (solo antialias, resolucion nativa), 1 = calidad, 2 = equilibrado, 3 = rendimiento,
   4 = ultra rendimiento */
void  g3d_dlss_set(int on, int quality);
void  g3d_dlss_set_model(int model);  /* 0 = automatic, 1 = light (CNN: ~half the cost on RTX 20/30), 2 = transformer (sharper) */
int   g3d_dlss_available(void);      /* 1 = can be used here (loads the plugin the first time) */
int   g3d_dlss_enabled(void);        /* requested and available */
float g3d_dlss_scale(int display_w, int display_h);   /* render / screen resolution for the chosen quality */
float g3d_dlss_quality_scale(int quality);           /* the typical ratio of that quality (to use FSR 3.1 instead) */
void  g3d_dlss_reset(void);
/* like g3d_fsr3_dispatch: color, depth and vectors (RG16F, previous_uv - uv) of render_w x render_h -> rhi_texture*
   RGBA16F of out_w x out_h, or NULL if it could not */
void *g3d_dlss_dispatch(void *color, void *depth, void *motion, int render_w, int render_h, int out_w, int out_h,
                        float jitter_x, float jitter_y, float dt_seconds, int reset);
void  g3d_dlss_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
