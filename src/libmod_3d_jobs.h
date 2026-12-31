#ifndef LIBMOD_3D_JOBS_H
#define LIBMOD_3D_JOBS_H
/* Job system: a pool of worker threads that splits a loop into chunks (parallel_for). The calling thread works too and
   the call returns when every chunk is done. Threads are started on the first use.
   G3D_JOBS=n sets the number of workers (0 = everything on the calling thread). Default: CPUs - 1, at most 7 (none on
   PS Vita, whose cores are already taken). */

/* fn(ud, begin, end) handles items [begin, end). It runs on several threads at once: it may only write what belongs to
   its own items. grain = items per chunk (the loop is not split when n <= grain). One loop at a time: called from another
   thread while a loop is running, it does its own loop alone on that thread (the water simulation's thread uses it). */
typedef void (*g3d_job_fn)(void *ud, int begin, int end);
void g3d_jobs_parallel_for(int n, int grain, g3d_job_fn fn, void *ud);

int  g3d_jobs_workers(void);     /* worker threads (0 = serial) */
void g3d_jobs_shutdown(void);

#endif
