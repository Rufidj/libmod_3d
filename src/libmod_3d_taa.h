/*
 * libmod_3d_taa.h - Antialiasing temporal (TAA).
 *
 * Cada fotograma la proyeccion se desplaza una fraccion de pixel (secuencia de Halton 2,3), de modo que en unos pocos
 * fotogramas cada pixel ha muestreado varios puntos de su area. El pase TAA reproyecta la imagen acumulada del
 * fotograma anterior al actual con la profundidad y las matrices de camara, la recorta a lo que es posible segun los
 * vecinos del pixel actual (asi no deja estelas cuando algo aparece o se mueve) y la mezcla con la muestra nueva.
 * Va en HDR, antes del bloom y del tonemap. Quita los dientes de sierra Y el parpadeo de los detalles finos (vallas,
 * hierba, brillos), que un AA espacial como SMAA no puede quitar.
 */
#ifndef __LIBMOD_3D_TAA_H
#define __LIBMOD_3D_TAA_H

#include "libmod_3d_math.h"

#ifdef __cplusplus
extern "C" {
#endif

void  g3d_taa_set_enabled(int enable);
int   g3d_taa_enabled(void);
/* Peso de la muestra nueva (0.05 = mas suave y estable, 0.2 = responde antes); por defecto 0.1 */
void  g3d_taa_set_blend(float w);
/* Olvida el historial (cambio de camara brusco, corte de escena): el siguiente fotograma empieza de cero */
void  g3d_taa_reset(void);

/* Para el renderer */
void  g3d_taa_frame_begin(int w, int h, Mat4 view, Mat4 proj_unjittered);   /* fija el desplazamiento de este fotograma */
void  g3d_taa_jitter_off(void);                                                /* la escena ya esta dibujada */
void  g3d_taa_apply_jitter(Mat4 *proj);                                        /* lo usa g3d_camera_get_projection */
/* Proyeccion CON desplazamiento (y volteo) con la que se rasteriza la escena: la pasada de velocidad la usa igual */
void  g3d_taa_set_raster_proj(Mat4 proj_jittered);
/* Vectores de movimiento por objeto: el renderer anota cada entidad opaca que dibuja (matriz de modelo y, si tiene piel
   por GPU, su modelo de huesos). Las que se movieron desde el fotograma anterior se redibujan en una textura de velocidad
   que el resolve usa en vez del movimiento de la camara. Devuelve 0 si este fotograma no hay TAA. */
int   g3d_taa_motion_on(void);
void  g3d_taa_motion_note(int entity_id, void *mesh, Mat4 model, void *skin_model);
/* Resuelve: color HDR y profundidad de este fotograma -> textura (rhi_texture*) con la imagen acumulada, o NULL */
void *g3d_taa_resolve(void *hdr_color, void *depth, int w, int h);
/* Resolve externo (FSR 3): el TAA solo pone el desplazamiento (con `phases` posiciones) y los vectores; no resuelve */
void  g3d_taa_set_external(int on, int phases);
/* Vectores sin TAA (motion blur): el TAA sigue las matrices y anota los objetos, sin desplazar la camara */
void  g3d_taa_set_need_motion(int on);
void  g3d_taa_jitter_pixels(float *x, float *y);                               /* desplazamiento de este fotograma, en pixeles */
int   g3d_taa_take_reset(void);                                                 /* 1 = el historial no vale (y se da por atendido) */
/* Vectores de movimiento de pantalla completa (RG16F, uv_anterior - uv) de este fotograma, o NULL */
void *g3d_taa_motion_vectors(void *depth, int w, int h);
void  g3d_taa_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
