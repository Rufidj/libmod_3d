/*
 * libmod_3d_replay.h - Replay recorder
 *
 * Records, at a fixed rate, the position and rotation of the entities it is given (tracks) and some free values of
 * the game (speed, gear, whether it drifts...), and then plays them back at any instant interpolating between the
 * two samples around it. It is saved to and loaded from a file, with a free information line (date, stage...) that
 * can be read without loading the whole replay (to list them in a menu).
 *
 * Tracks are recorded by number, not by entity: when loading a replay in another game, each track is bound again
 * to its entity with g3d_replay_track (the entities need not have the same id).
 *
 * Record:      g3d_replay_rec(tracks, values, hz); g3d_replay_track(0, car)...;
 *              every frame: g3d_replay_value(k, v)...; g3d_replay_capture(t);   (t: game seconds)
 *              g3d_replay_stop(); g3d_replay_save("file", "info");
 * Play back:   g3d_replay_load("file"); g3d_replay_track(...); every frame: g3d_replay_apply(t); g3d_replay_get(k, t)
 * Angles are in radians (like g3d_entity_set_rotation).
 */
#ifndef LIBMOD_3D_REPLAY_H
#define LIBMOD_3D_REPLAY_H

int   g3d_replay_rec(int tracks, int values, float hz);
void  g3d_replay_track(int track, int entity);
void  g3d_replay_value(int slot, float v);
int   g3d_replay_capture(float t);          /* 1 if it stored a sample (respects the hz rate) */
void  g3d_replay_stop(void);
int   g3d_replay_recording(void);
int   g3d_replay_save(const char *file, const char *info);
int   g3d_replay_load(const char *file);
const char *g3d_replay_info(void);          /* that of the loaded or recorded replay */
const char *g3d_replay_peek(const char *file);   /* that of a file, without loading it ("" if it is not a replay) */
float g3d_replay_start(void);               /* t of the first sample */
float g3d_replay_length(void);              /* seconds between the first and the last */
int   g3d_replay_frames(void);
void  g3d_replay_apply(float t);            /* places the bound entities at instant t */
float g3d_replay_get(int slot, float t);    /* valor interpolado */
float g3d_replay_get_step(int slot, float t);   /* that of the previous sample, without interpolation (gears, states) */
void  g3d_replay_clear(void);

#endif
