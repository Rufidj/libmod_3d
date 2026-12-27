/*
 * libmod_3d_weather.h - Clima: nieve y lluvia.
 *
 * Todo lo hace la GPU: cada particula se calcula en el shader a partir de su numero y del tiempo (no hay que moverlas desde la
 * CPU ni emitirlas), y se repiten en una caja que sigue a la camara (lo que sale por un lado entra por el otro): siempre hay
 * nieve o lluvia alrededor sin importar cuanto se mueva la camara. Se dibuja con prueba de profundidad: las paredes y los techos
 * las tapan.
 *   tipo 1 = NIEVE  (copos que caen despacio, se mecen y los lleva el viento)
 *   tipo 2 = LLUVIA (rayas verticales rapidas)
 *   intensidad 0..1 = cuantas particulas se ven (0 = nada, se puede subir y bajar poco a poco para entrar y salir de la zona)
 */
#ifndef __LIBMOD_3D_WEATHER_H
#define __LIBMOD_3D_WEATHER_H
#include "libmod_3d_camera.h"
#include "libmod_3d_shader.h"
#ifdef __cplusplus
extern "C" {
#endif
void g3d_weather_set(int type, float intensity);                 /* type: 0 nada, 1 nieve, 2 lluvia */
void g3d_weather_set_wind(float wx, float wz);                   /* viento horizontal en m/s */
/* size_mul: tamano de cada particula (1 = normal); speed_mul: velocidad de caida (1 = normal); color; area: lado de la caja en m (50 por defecto) */
void g3d_weather_set_style(float size_mul, float speed_mul, float r, float g, float b, float area);
/* superficies mojadas: wet 0..1 (todo mas oscuro y brillante), puddles 0..1 (charcos en el suelo), rain 0..1 (ondas de las gotas) */
void g3d_weather_set_wetness(float wet, float puddles, float rain);
void g3d_weather_get_wetness(float out[4]);                      /* wet, puddles, rain, tiempo en segundos */
float g3d_weather_puddle_at(float x, float z);                   /* 0..1: charco en ese punto (suelo llano) */
void g3d_weather_render(G3DCamera *camera, int flip_y);
/* Mapa de techos (lo que hay encima de cada punto, alrededor de la camara): bajo techo no caen gotas ni se moja el suelo. */
void g3d_weather_frame(G3DCamera *camera);                       /* al empezar cada render: lanza los rayos que tocan */
void g3d_weather_roof_bind(G3DShaderProgram *sh, int unit);    /* uRoof... al shader, textura en la unidad unit */
float g3d_weather_cover(float x, float y, float z);              /* 0..1: cuanto esta a cubierto ese punto */
float g3d_weather_shelter(void);                                 /* 0..1: cuanto esta a cubierto la camara (para el sonido) */
#ifdef __cplusplus
}
#endif
/* NIEVE CUAJADA: 0..1, cuanto blanquea lo que mira hacia arriba (suelo, techos, copas), a manchas, no bajo techo */
void  g3d_weather_snow(float amount);
void  g3d_weather_hole(float x, float y, float z, float r);   /* sin copos ni gotas dentro de esa esfera (un coche, r = 0 nada) */
float g3d_weather_get_snow(void);

#endif
