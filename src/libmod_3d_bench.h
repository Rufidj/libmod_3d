#ifndef LIBMOD_3D_BENCH_H
#define LIBMOD_3D_BENCH_H
/* Frame benchmark (libmod_3d_bench.c): G3D_BENCH=report.txt [G3D_BENCH_WARMUP, G3D_BENCH_FRAMES, G3D_BENCH_EXIT]. */
/* Called by the renderer once per frame with that frame's CPU stages (outside_name: the stage that is everything
   outside the 3D renderer: script, 2D, present). */
void g3d_bench_frame(int nstage, const char *const *names, const double *ms, const char *outside_name,
                     unsigned int draws, unsigned int tris, int rw, int rh, int created, double created_ms);
int g3d_bench_active(void);
#endif
