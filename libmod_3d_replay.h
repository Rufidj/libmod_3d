/*
 * libmod_3d_replay.h - Grabadora de repeticiones
 *
 * Graba, a un ritmo fijo, la posicion y el giro de las entidades que se le dan (pistas) y unos valores libres del
 * juego (velocidad, marcha, si derrapa...), y luego los reproduce en cualquier instante interpolando entre las dos
 * muestras que lo rodean. Se guarda y se carga de archivo, con una linea de informacion libre (fecha, etapa...) que
 * se puede leer sin cargar la repeticion entera (para listarlas en un menu).
 *
 * Las pistas se graban por numero, no por entidad: al cargar una repeticion en otra partida, cada pista se vuelve a
 * atar a su entidad con g3d_replay_track (las entidades no tienen por que tener el mismo id).
 *
 * Grabar:      g3d_replay_rec(pistas, valores, hz); g3d_replay_track(0, coche)...;
 *              cada fotograma: g3d_replay_value(k, v)...; g3d_replay_capture(t);   (t: segundos de partida)
 *              g3d_replay_stop(); g3d_replay_save("archivo", "info");
 * Reproducir:  g3d_replay_load("archivo"); g3d_replay_track(...); cada fotograma: g3d_replay_apply(t); g3d_replay_get(k, t)
 * Los angulos van en radianes (como g3d_entity_set_rotation).
 */
#ifndef LIBMOD_3D_REPLAY_H
#define LIBMOD_3D_REPLAY_H

int   g3d_replay_rec(int tracks, int values, float hz);
void  g3d_replay_track(int track, int entity);
void  g3d_replay_value(int slot, float v);
int   g3d_replay_capture(float t);          /* 1 si ha guardado una muestra (respeta el ritmo hz) */
void  g3d_replay_stop(void);
int   g3d_replay_recording(void);
int   g3d_replay_save(const char *file, const char *info);
int   g3d_replay_load(const char *file);
const char *g3d_replay_info(void);          /* la de la repeticion cargada o grabada */
const char *g3d_replay_peek(const char *file);   /* la de un archivo, sin cargarlo ("" si no es una repeticion) */
float g3d_replay_start(void);               /* t de la primera muestra */
float g3d_replay_length(void);              /* segundos entre la primera y la ultima */
int   g3d_replay_frames(void);
void  g3d_replay_apply(float t);            /* coloca las entidades atadas en el instante t */
float g3d_replay_get(int slot, float t);    /* valor interpolado */
float g3d_replay_get_step(int slot, float t);   /* el de la muestra anterior, sin interpolar (marchas, estados) */
void  g3d_replay_clear(void);

#endif
