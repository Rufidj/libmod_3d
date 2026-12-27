/*
 * libmod_3d_cascade.h - Cascadas de decorado (agua que cae de un borde a una poza)
 *
 * Una cascada colocada a mano: el borde (x, y, z), hacia donde sale el agua (dx, dz), el ancho y la altura de la
 * caida hasta la superficie de la poza. Se dibuja con tres piezas que se ven bien de cerca y de lejos:
 *   - la CORTINA: tres capas (nucleo, chorros y hebras) que salen del borde con su parabola de caida; chorros que
 *     aceleran al bajar, borde roto que se deshilacha, luz de agua que dispersa (no se apaga a la sombra) y bordes
 *     suaves contra la roca y el agua (profundidad de la escena);
 *   - la NIEBLA: nubes blandas que nacen al pie, suben y se abren (particulas suaves, sin corte contra el suelo);
 *   - el PIE: espuma y ondas que salen del impacto sobre la superficie de la poza.
 * No depende del campo de agua: sirve igual con lagos, rios, el mar o sin agua.
 */
#ifndef LIBMOD_3D_CASCADE_H
#define LIBMOD_3D_CASCADE_H

#include "libmod_3d_camera.h"

#ifdef __cplusplus
extern "C" {
#endif

#define G3D_MAX_CASCADES 64

/* Devuelve el id de la cascada, o -1. (dx, dz) no hace falta que este normalizado. */
int  g3d_cascade_add(float x, float y, float z, float dx, float dz, float width, float drop);
/* caudal: 0.3 hilos de agua .. 1 normal .. 1.6 torrente; niebla y espuma: 0 nada .. 1 normal .. 2 mucha. */
void g3d_cascade_set_style(int id, float caudal, float niebla, float espuma);
/* speed m/s: sale despedida en arco con esa velocidad (por encima de una carretera, p. ej.); 0 = segun el caudal */
void g3d_cascade_set_launch(int id, float speed);
void g3d_cascade_set_color(int id, float r, float g, float b);   /* tono del agua (por defecto azul verdoso claro) */
void g3d_cascade_remove(int id);
void g3d_cascade_clear(void);
int  g3d_cascade_count(void);

void g3d_cascade_render(G3DCamera *camera, int flip_y);
/* Solo las cortinas. El renderer las dibuja ANTES de copiar la escena para el agua, para que la poza las
   refleje y las refracte; g3d_cascade_render no las repite en ese fotograma. */
void g3d_cascade_render_curtains(G3DCamera *camera, int flip_y);
/* El pie de las cascadas, para que el agua dibuje el choque: hasta `max` entradas de 8 floats
   (x, y, z del centro, radio, caudal, espuma, 0, 0), las mas cercanas a (camx, camz). Devuelve cuantas. */
int  g3d_cascade_impacts(float *out, int max, float camx, float camz);
void g3d_cascade_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
