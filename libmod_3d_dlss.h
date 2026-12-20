/*
 * libmod_3d_dlss.h - NVIDIA DLSS (Super Resolution y DLAA) como reescalador temporal, alternativo a FSR 3.1.
 *
 * Solo con Vulkan y GPU NVIDIA RTX, y solo si esta el complemento libg3d_dlss.so (se compila aparte con el SDK de NVIDIA,
 * ver dlss/dlss.cmake) junto al modulo. Recibe lo mismo que FSR 3.1: color HDR a menos resolucion con desplazamiento de
 * subpixel, profundidad y vectores de movimiento; devuelve la imagen a resolucion de pantalla, antes del bloom y del tonemap.
 */
#ifndef __LIBMOD_3D_DLSS_H
#define __LIBMOD_3D_DLSS_H

#ifdef __cplusplus
extern "C" {
#endif

/* on: 1 = DLSS; quality: 0 = DLAA (solo antialias, resolucion nativa), 1 = calidad, 2 = equilibrado, 3 = rendimiento,
   4 = ultra rendimiento */
void  g3d_dlss_set(int on, int quality);
void  g3d_dlss_set_model(int model);  /* 0 = automatico, 1 = ligero (CNN: ~la mitad de coste en RTX 20/30), 2 = transformer (mas nitido) */
int   g3d_dlss_available(void);      /* 1 = se puede usar aqui (carga el complemento la primera vez) */
int   g3d_dlss_enabled(void);        /* pedido y disponible */
float g3d_dlss_scale(int display_w, int display_h);   /* resolucion de render / pantalla para la calidad elegida */
float g3d_dlss_quality_scale(int quality);           /* la proporcion tipica de esa calidad (para usar FSR 3.1 en su lugar) */
void  g3d_dlss_reset(void);
/* como g3d_fsr3_dispatch: color, profundidad y vectores (RG16F, uv_anterior - uv) de render_w x render_h -> rhi_texture*
   RGBA16F de out_w x out_h, o NULL si no se pudo */
void *g3d_dlss_dispatch(void *color, void *depth, void *motion, int render_w, int render_h, int out_w, int out_h,
                        float jitter_x, float jitter_y, float dt_seconds, int reset);
void  g3d_dlss_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
