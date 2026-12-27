/*
 * libmod_3d_decal.h - Calcomanias sobre el suelo y las paredes: marcas de neumatico, huellas, manchas, quemaduras...
 *
 * Todas van en UN anillo de hasta G3D_DECAL_MAX quads y se dibujan en UNA llamada, sin entidades: antes cada marca era una
 * entidad transparente con su propia llamada de dibujo (700 marcas = 700 llamadas). El desvanecido lo hace la GPU: anadir
 * una cuesta escribir 6 vertices, y lo que no cambia no se vuelve a subir.
 *
 * La mezcla es multiplicativa: la calcomania tine lo que ya esta dibujado e iluminado (color * (1 - alfa) + tinte * alfa),
 * asi que oscurece igual a pleno sol, de noche o en un tunel y no necesita luces propias. No escribe profundidad.
 */
#ifndef __LIBMOD_3D_DECAL_H
#define __LIBMOD_3D_DECAL_H
#include "libmod_3d_camera.h"
#ifdef __cplusplus
extern "C" {
#endif
#define G3D_DECAL_MAX 4096
/* Un rectangulo de ancho x largo centrado en (x, y, z), con su normal hacia +Y girada 'pitch' grados sobre X y luego 'yaw'
   sobre Y (como g3d_entity_set_rotation); el largo va en Z. Tinte (r, g, b) 0..1 y opacidad 'alpha' 0..1. Dura 'life'
   segundos: en la segunda mitad se desvanece. life <= 0 = no caduca (hasta que el anillo la reutilice o g3d_decal_clear).
   Devuelve su hueco (0..G3D_DECAL_MAX-1); al llenarse el anillo la mas vieja deja su sitio. */
int  g3d_decal_add(float x, float y, float z, float pitch, float yaw, float width, float length,
                   float r, float g, float b, float alpha, float life);
void g3d_decal_clear(void);
int  g3d_decal_count(void);   /* cuantas siguen vivas */
void g3d_decal_render(G3DCamera *camera, int flip_y);
#ifdef __cplusplus
}
#endif
#endif
