/*
 * libmod_3d_animator.h - Animador de personajes: transiciones suaves, capas con mascara, mezcla sincronizada,
 * root motion e IK (dos huesos y mirar a un punto). Un animador por modelo; el juego dice QUE quiere (correr,
 * disparar con el torso, apoyar el pie aqui) y el animador lo mezcla todo y cierra la pose una vez por fotograma.
 *
 *   an = g3d_animator_create(modelo);
 *   g3d_animator_set_entity(an, entidad);          // para dar los objetivos de IK y el root motion en el mundo
 *   g3d_animator_play(an, 0, andar, 0.25, 1);      // capa 0 (cuerpo): andar, entrando en 0,25 s
 *   g3d_animator_blend(an, 0, correr, v / vmax);   // andar<->correr con el paso sincronizado
 *   g3d_animator_mask(an, 1, g3d_model_node_find(modelo, "spine"));   // capa 1 solo del torso hacia arriba
 *   g3d_animator_play(an, 1, disparar, 0.1, 0);
 *   g3d_animator_ik(an, 0, pie_izq, x, y, z, 1.0);   // el pie al suelo
 *   g3d_animator_update(an, dt);                   // una vez por fotograma: muestrea, mezcla, IK y piel
 */
#ifndef __LIBMOD_3D_ANIMATOR_H
#define __LIBMOD_3D_ANIMATOR_H

#include "libmod_3d_mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

#define G3D_ANIMATOR_LAYERS 4
#define G3D_ANIMATOR_IK     4

int   g3d_animator_create(G3DModel *model);              /* -1 si no se puede (modelo sin nodos) */
void  g3d_animator_destroy(int an);
void  g3d_animator_set_entity(int an, int entity);       /* -1 = sin entidad: objetivos y root motion en espacio del modelo */
int   g3d_animator_find(int an, const char *name);       /* animacion por nombre (parte del nombre, sin mayusculas); -1 */
/* Cambia la animacion de una capa mezclando desde la actual durante `fade` segundos. La misma animacion que ya suena
   no se reinicia (salvo si era de una vez y termino). anim = -1 apaga la capa (con su fundido). */
void  g3d_animator_play(int an, int layer, int anim, float fade, int loop);
void  g3d_animator_set_speed(int an, int layer, float speed);   /* 1 = normal; negativa = hacia atras */
/* Mezcla sincronizada: la capa reproduce a la vez su animacion y anim_b con el mismo paso (los pies coinciden aunque
   duren distinto), weight 0 = solo la suya, 1 = solo anim_b. anim_b = -1 la quita. */
void  g3d_animator_blend(int an, int layer, int anim_b, float weight);
void  g3d_animator_mask(int an, int layer, int node);    /* la capa solo mueve ese nodo y sus hijos; -1 = todo el cuerpo */
void  g3d_animator_weight(int an, int layer, float weight, float fade);   /* peso de la capa (no la 0), con fundido */
void  g3d_animator_update(int an, float dt);
float g3d_animator_time(int an, int layer);              /* segundos dentro de la animacion actual */
int   g3d_animator_finished(int an, int layer);          /* 1 = la animacion de una vez ha llegado al final */
int   g3d_animator_current(int an, int layer);
/* Root motion: 1 = el desplazamiento horizontal del hueso raiz se quita de la pose y se entrega como movimiento
   (g3d_animator_root_delta, en el mundo si hay entidad) para que el juego mueva al personaje con el. */
void  g3d_animator_root_motion(int an, int on);
float g3d_animator_root_delta(int an, int comp);         /* lo que se movio en el ultimo update: 0 = x, 1 = y, 2 = z */
/* IK de dos huesos: lleva el nodo (pie, mano) al punto doblando su padre (rodilla, codo) y su abuelo (cadera, hombro). */
void  g3d_animator_ik(int an, int slot, int node, float x, float y, float z, float weight);
void  g3d_animator_ik_pole(int an, int slot, float x, float y, float z);  /* hacia donde se dobla la rodilla/codo */
/* Mirar a un punto: gira el nodo (cabeza, cuello) hacia el, como mucho max_angle radianes. */
void  g3d_animator_look_at(int an, int slot, int node, float x, float y, float z, float weight, float max_angle);
void  g3d_animator_ik_off(int an, int slot);
void  g3d_animator_destroy_model(G3DModel *model);       /* al liberar un modelo: sus animadores dejan de usarlo */

#ifdef __cplusplus
}
#endif

#endif
