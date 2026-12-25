/*
 * libmod_3d_water_wake.h - Agua que se deforma con lo que se mueve por ella
 *
 * Un campo de olas de alta resolucion (por omision 256 x 256 celdas de 0,5 m) que sigue a un punto (el barco del
 * jugador, la camara...) y resuelve la ecuacion de ondas en la CPU. Lo que flota empuja el agua (un casco hunde una
 * elipse, al avanzar levanta la ola de proa y deja la estela en V), lo que cae da un golpe (un salto, un delfin) y
 * las ondas se propagan, se cruzan y se amortiguan. El agua del motor lo lee de una textura: la superficie sube y
 * baja de verdad (una malla fina encima de la zona), las normales salen de las olas y la espuma de donde rompen.
 * g3d_water_wake_height() devuelve la altura en un punto: los barcos pueden botar sobre la estela de otro.
 */
#ifndef __LIBMOD_3D_WATER_WAKE_H
#define __LIBMOD_3D_WATER_WAKE_H

#ifdef __cplusplus
extern "C" {
#endif

/* lado en metros y celdas por lado (16..1024); celdas <= 0 lo apaga y libera */
int   g3d_water_wake_enable(float size, int cells);
int   g3d_water_wake_active(void);
/* el centro de la zona simulada (se desplaza por celdas enteras: lo que sale se pierde, lo que entra esta en calma) */
void  g3d_water_wake_center(float x, float z);
/* un casco en el agua ESTE fotograma: centro, direccion de avance (dx, dz), eslora, manga y cuanto hunde el agua.
   Hay que llamarlo en cada fotograma mientras flote */
void  g3d_water_wake_push(float x, float z, float dx, float dz, float length, float width, float depth);
/* golpe: fuerza > 0 hunde el agua (algo que cae) y < 0 la levanta (algo que sale); radio en metros */
void  g3d_water_wake_impulse(float x, float z, float radius, float strength);
/* altura de las olas de la estela en (x, z) (0 fuera de la zona) */
float g3d_water_wake_height(float x, float z);
/* espuma de la estela en (x, z) (0..1) */
float g3d_water_wake_foam(float x, float z);
/* velocidad de las olas (m/s), cuanto se amortiguan (por segundo) y cuanta espuma dejan */
void  g3d_water_wake_set_style(float speed, float damping, float foam);
/* avanza la simulacion (lo llama el render del agua una vez por fotograma) */
void  g3d_water_wake_step(float dt);

/* para el render del agua: origen (x, z) de la celda 0 y lado en metros; datos (alto, espuma) por celda */
int   g3d_water_wake_layout(float *ox, float *oz, float *size, int *cells);
const float *g3d_water_wake_texels(unsigned int *revision);
void  g3d_water_wake_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif
