/*
 * libmod_3d_fsr3.h - Reescalado temporal AMD FSR 3.1 (FidelityFX Super Resolution, licencia MIT, ver fsr3/ffx/LICENSE.txt).
 *
 * La escena se dibuja a menos resolucion con un desplazamiento de subpixel distinto cada fotograma (el del TAA, con mas
 * fases); FSR 3.1 reconstruye la imagen a la resolucion de pantalla acumulando fotogramas con los vectores de movimiento
 * (camara + objetos), la profundidad y su deteccion de desoclusiones, cambios de sombreado y detalles finos. Sustituye
 * al TAA (tambien es su antialias) y a FSR 1. Va en HDR, antes del bloom y del tonemap.
 *
 * Pasadas de computo (fsr3/gen_fsr3.py las genera a partir del codigo GLSL de AMD): preparar entradas, piramide de luma,
 * piramide y mapa de cambio de sombreado, reactividad, inestabilidad de luma, acumulacion y, opcional, RCAS (nitidez).
 * Necesita computo (OpenGL 4.3 o Vulkan); si no lo hay, no se activa.
 */
#ifndef __LIBMOD_3D_FSR3_H
#define __LIBMOD_3D_FSR3_H

#include "libmod_3d_math.h"

#ifdef __cplusplus
extern "C" {
#endif

/* on: 1 = FSR 3.1; scale: resolucion de render / pantalla (0.5 = rendimiento, 0.59 = equilibrado, 0.67 = calidad,
   0.77 = ultra calidad, 1.0 = solo antialias nativo); sharpness 0..1 (0 = sin RCAS) */
void  g3d_fsr3_set(int on, float scale, float sharpness);
int   g3d_fsr3_enabled(void);
float g3d_fsr3_scale(void);
void  g3d_fsr3_reset(void);

/* Para el renderer: fases del desplazamiento para esta proporcion (8 x (pantalla / render)^2) */
int   g3d_fsr3_jitter_phases(int render_w, int display_w);
/* color HDR, profundidad y vectores (RG16F, uv_anterior - uv) a render_w x render_h -> textura RGBA16F de out_w x out_h
   (rhi_texture*), o NULL si no se pudo. proj: proyeccion de la camara (sin desplazamiento); jitter en pixeles. */
void *g3d_fsr3_dispatch(void *color, void *depth, void *motion, int render_w, int render_h, int out_w, int out_h,
                        Mat4 proj, float jitter_x, float jitter_y, float dt_seconds, int reset);
void  g3d_fsr3_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
