/* Posproceso de camara: exposicion automatica, gradacion de color (balance de blancos, contraste, saturacion, LUT) y
   efectos de lente (vineta, grano, aberracion cromatica). Todo se aplica en la pasada de tonemap del renderer.

   El motor trabaja en espacio gamma (las texturas no se linealizan); lo que necesita luz lineal (medir la exposicion,
   los tonemappers AgX y Neutral) linealiza con 2.2 y vuelve a codificar, para que el aspecto por omision no cambie. */
#ifndef LIBMOD_3D_POST_H
#define LIBMOD_3D_POST_H

/* Exposicion automatica: mide la luminancia media (con peso en el centro) y la lleva a gris medio poco a poco.
   comp_ev = correccion en pasos (+1 = el doble de luz); speed = rapidez de adaptacion (1/s, 0 = valor por omision). */
void g3d_post_set_auto_exposure(int on, float comp_ev, float speed);
/* Limites de lo que puede corregir, en pasos respecto a la exposicion manual (por omision -4..+4) */
void g3d_post_set_exposure_range(float min_ev, float max_ev);
/* temperatura -1..1 (calido +), tinte -1..1 (magenta +), contraste (1 = igual), saturacion (1 = igual, 0 = gris) */
void g3d_post_set_grading(float temperature, float tint, float contrast, float saturation);
/* vineta 0..1, grano 0..1, aberracion cromatica 0..1 */
void g3d_post_set_lens(float vignette, float grain, float chromatic);
/* LUT de color: PNG en tira (N*N x N, el formato de Unity/Unreal) o .cube (Resolve, Photoshop...). "" o NULL la quita.
   Devuelve 1 si se cargo. */
int g3d_post_set_lut(const char *path, float strength);

/* Para el renderer. g3d_post_exposure mide la imagen HDR y devuelve la textura 1x1 con log2 de la luminancia adaptada,
   o NULL si la exposicion automatica esta apagada. g3d_post_bind pone en el shader de tonemap los uniformes y texturas
   (unidades 3 y 4); fallback = textura blanca para dejar algo enlazado (Vulkan). */
void *g3d_post_exposure(void *hdr_tex, void *geo, int w, int h, float pre_exposure);   /* mide tras la exposicion manual */
void g3d_post_bind(void *shader, void *exposure_tex, void *fallback_tex, int out_w, int out_h);
void g3d_post_shutdown(void);

/* Profundidad de campo: foco en metros (<= 0: automatico, lo que hay en el centro de la imagen), apertura (cuanto se
   desenfoca lo que no esta a esa distancia; 0 = nada), desenfoque maximo en pixeles a 1080p (por omision 12) */
void g3d_post_set_dof(int on, float focus_dist, float aperture, float max_blur);
/* Motion blur: fuerza = fraccion del movimiento de un fotograma a 60 fps (0.5 = obturador de 180 grados, el del cine);
   no depende de los fps reales. Usa los vectores de movimiento por objeto del TAA (aunque el TAA este apagado). */
void g3d_post_set_motion_blur(int on, float strength);
int  g3d_post_motion_blur_on(void);
/* Para el renderer: una vez por fotograma al empezar el posproceso; y DOF + motion blur sobre la imagen HDR
   (devuelve la textura resultante, o la de entrada si no hay nada que hacer) */
void g3d_post_frame(void);
void *g3d_post_dof_mb(void *hdr_tex, void *depth_tex, void *mv_tex, void *geo, int w, int h, float proj_m10, float proj_m14, int persp);

#endif
