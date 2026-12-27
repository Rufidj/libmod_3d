/*
 * libmod_3d_rope.h - Ropes: the same simulation as cloth, but in one
 * dimension. A row of particles joined by fixed distances, integrated with
 * Verlet and relaxed every frame, drawn as a TUBE (not a line, so it can be
 * seen from any angle). It hangs between two points, moves with the wind and
 * whatever passes pushes it aside -- it shares the pushes of cloth.
 *
 * Useful for stretching ropes, cables, vines and bridges... and for HANGING CLOTH:
 * ask where a point of the rope is and move the cloth's anchor there.
 */
#ifndef __LIBMOD_3D_ROPE_H
#define __LIBMOD_3D_ROPE_H
#ifdef __cplusplus
extern "C" {
#endif

/* Creates a rope from (ax,ay,az) to (bx,by,bz) with 'segmentos' segments and 'grosor'
   radius. 'holgura' is how much longer it is than the distance between the ends:
   0 = taut, 0.3 = sags quite a bit. Returns an id, or -1. */
int  g3d_rope_create(float ax, float ay, float az,
                     float bx, float by, float bz,
                     int segmentos, float grosor, float holgura);
/* Pins or releases an end: end 0 = the first, 1 = the last. */
void g3d_rope_pin(int rope, int extremo, int fijo);
/* Pins any point of the rope wherever told (a hook that moves). */
void g3d_rope_pin_move(int rope, int punto, float x, float y, float z);
void g3d_rope_set_wind(int rope, float x, float y, float z, float strength);
/* Hangs weight from a point: the rope bends there. Say it EVERY FRAME while it
   stays hanging; if it stops being said, the rope recovers by itself. */
void g3d_rope_load(int rope, int punto, float peso);
void g3d_rope_set_texture(int rope, unsigned int gl_handle);
/* Where point n of the rope is now (to hang things from it). */
int  g3d_rope_point(int rope, int punto, float *x, float *y, float *z);
int  g3d_rope_points(int rope);
void g3d_rope_update(int rope, float dt);
void g3d_rope_destroy(int rope);
void g3d_rope_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif /* __LIBMOD_3D_ROPE_H */
