/*
 * libmod_3d_rope.h - Ropes: the same simulation as cloth, but in one
 * dimension. A row of particles joined by fixed distances, integrated with
 * Verlet and relaxed every frame, drawn as a TUBE (not a line, so it can be
 * seen from any angle). It hangs between two points, moves with the wind and
 * whatever passes pushes it aside -- it shares the pushes of cloth.
 *
 * One rope does it all; what it does is said with properties (g3d_rope_set). A rope
 * made grabbable can be hung from: the body under the hands is a pendulum, and the
 * rope takes the shape that hanging gives it. Pinned at both ends it is a level one
 * (hand over hand along it, and swinging round it); pinned only at the first it is a
 * hanging one (climbing it, and swinging).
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

/* ---- properties and state (g3d_rope_set / g3d_rope_get) ---- */
enum {
    G3D_ROPE_GRABBABLE   = 1,   /* can be hung from (0) */
    G3D_ROPE_SWING       = 2,   /* answers to the push of the one hanging (1) */
    G3D_ROPE_FULL_TURN   = 3,   /* level rope: can be swung all the way round (1) */
    G3D_ROPE_CLIMBABLE   = 4,   /* can be climbed, or travelled hand over hand (1) */
    G3D_ROPE_SOLID       = 5,   /* gives way to the pushes of cloth: bodies (1) */
    G3D_ROPE_PUSH_FORCE  = 6,   /* how much the push does, 1 = normal */
    G3D_ROPE_MAX_ANGLE   = 7,   /* millidegrees: the highest swing without a full turn (70000) */
    G3D_ROPE_CLIMB_SPEED = 8,   /* metres per second on a hanging rope (1.1) */
    G3D_ROPE_HANG_LENGTH = 9,   /* from the hands to the feet of who hangs (1.9) */
    G3D_ROPE_FLOOR       = 10,  /* height the loose end lies on */
    G3D_ROPE_DAMPING     = 11,  /* share of its speed the rope keeps each step (0.995) */
    G3D_ROPE_HEADING     = 12,  /* hanging rope held: which way to face, millidegrees; he turns to it a hand at a time */
    G3D_ROPE_FEET        = 13,  /* hanging rope held: how far under the hands the feet clamp it, 0 = not */
    /* state of the one hanging (read only, but for ALONG) */
    G3D_ROPE_HELD = 20, G3D_ROPE_LEVEL, G3D_ROPE_ALONG,
    G3D_ROPE_HAND_X, G3D_ROPE_HAND_Y, G3D_ROPE_HAND_Z,       /* where the weight is held */
    G3D_ROPE_DOWN_X, G3D_ROPE_DOWN_Y, G3D_ROPE_DOWN_Z,       /* from the hands to the feet */
    G3D_ROPE_ANGLE, G3D_ROPE_SPIN,                           /* level: millidegrees, and per second */
    G3D_ROPE_VX, G3D_ROPE_VY, G3D_ROPE_VZ,                   /* the speed it was let go with */
    G3D_ROPE_FACE,                                           /* level: the way the holder faces */
    G3D_ROPE_LEAN,                                           /* level: the sway from hand to hand, -1..1 */
    G3D_ROPE_HAND0_X, G3D_ROPE_HAND0_Y, G3D_ROPE_HAND0_Z,    /* level: each hand on it */
    G3D_ROPE_HAND1_X, G3D_ROPE_HAND1_Y, G3D_ROPE_HAND1_Z,
    G3D_ROPE_HAND0_MOVE, G3D_ROPE_HAND1_MOVE                 /* level: 0..1 through its move, 1 = there */
};
/* Rope 0 = all of them. Returns 1, or 0 if there is no such rope or property. */
int   g3d_rope_set(int rope, int what, float value);
float g3d_rope_get(int rope, int what);
/* Draws the rope by repeating a model, one per segment, in place of the tube. The model
   runs from its origin along +Y; it is stretched to each segment. NULL: the tube again. */
int   g3d_rope_set_model(int rope, void *model);

/* Takes hold of the grabbable rope within 'reach' of (x,y,z), where the hands are.
   (vx,vy,vz): how the body comes, which the swing keeps. heading: where it faces,
   millidegrees. Returns the rope, or 0. */
int  g3d_rope_grab(float x, float y, float z, float vx, float vy, float vz, float reach, float heading);
/* One step of who hangs, before g3d_rope_update. (push_x,push_z): the way the body is
   thrown, up to length 1. move: -1..1, up a hanging rope, or towards the second end of
   a level one. */
void g3d_rope_hang(int rope, float push_x, float push_z, float move, float dt);
/* The body ran into something: (x,z) is the way out of it. */
void g3d_rope_hang_push(int rope, float x, float z);
/* Where the body under the hands faces (fx,fz), and its way up: the side the rope is kept on. */
void g3d_rope_hang_body(int rope, float ux, float uy, float uz, float fx, float fz);
/* The shape of that body: capsule 'slot' (0..11) from a to b, which a hanging rope rests on under the hands.
   Say them every frame; radius 0 takes one away. */
void g3d_rope_hang_capsule(int rope, int slot, float ax, float ay, float az, float bx, float by, float bz, float radius);
void g3d_rope_release(int rope);
void g3d_rope_destroy(int rope);
void g3d_rope_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif /* __LIBMOD_3D_ROPE_H */
