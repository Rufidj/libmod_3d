/* Job system (see libmod_3d_jobs.h). One loop at a time: chunks are taken with an atomic counter; the workers sleep on a
   semaphore between loops. The caller does not return until every worker it woke has left the loop, so a worker that
   wakes late never runs a chunk of the next loop with the data of this one. */
#include "libmod_3d_jobs.h"
#include <SDL.h>
#include <stdlib.h>
#include "libmod_3d_log.h"

#define G3D_JOBS_MAX 7

static int g_nw = -1;                       /* -1 = not started yet */
static SDL_Thread *g_thr[G3D_JOBS_MAX];
static SDL_sem *g_go;
static SDL_atomic_t g_next, g_done, g_inside, g_quit;
static SDL_atomic_t g_busy;                 /* a loop is running: a caller on another thread runs its own alone */
static struct { g3d_job_fn fn; void *ud; int n, grain, nchunks; } g_job;

static void run_chunks(void) {
    for (;;) {
        int c = SDL_AtomicAdd(&g_next, 1);
        if (c >= g_job.nchunks) break;
        int b = c * g_job.grain, e = b + g_job.grain;
        if (e > g_job.n) e = g_job.n;
        g_job.fn(g_job.ud, b, e);
        SDL_AtomicAdd(&g_done, 1);
    }
}

static int worker(void *arg) {
    (void)arg;
    for (;;) {
        SDL_SemWait(g_go);
        if (SDL_AtomicGet(&g_quit)) break;
        run_chunks();
        SDL_AtomicAdd(&g_inside, -1);
    }
    return 0;
}

static void start(void) {
    int n = SDL_GetCPUCount() - 1;
#ifdef __vita__
    n = 0;
#endif
    const char *e = getenv("G3D_JOBS");
    if (e && *e) n = atoi(e);
    if (n > G3D_JOBS_MAX) n = G3D_JOBS_MAX;
    if (n < 0) n = 0;
    g_nw = 0;
    if (!n) return;
    g_go = SDL_CreateSemaphore(0);
    if (!g_go) return;
    SDL_AtomicSet(&g_quit, 0);
    for (int i = 0; i < n; i++) {
        g_thr[i] = SDL_CreateThread(worker, "g3d_job", NULL);
        if (!g_thr[i]) break;
        g_nw++;
    }
    g3d_log(G3D_LOG_INFO, "Jobs: %d worker threads\n", g_nw);
}

int g3d_jobs_workers(void) {
    if (g_nw < 0) start();
    return g_nw;
}

static inline void cpu_relax(void) {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#endif
}

void g3d_jobs_parallel_for(int n, int grain, g3d_job_fn fn, void *ud) {
    if (n <= 0 || !fn) return;
    if (grain < 1) grain = 1;
    if (g_nw < 0) start();
    int nchunks = (n + grain - 1) / grain;
    if (g_nw == 0 || nchunks < 2) { fn(ud, 0, n); return; }
    /* one loop at a time: the water's thread (or any other) may ask while the main one is in a loop; it then does
       its work by itself rather than waiting or mixing the two loops' chunks */
    if (!SDL_AtomicCAS(&g_busy, 0, 1)) { fn(ud, 0, n); return; }
    g_job.fn = fn; g_job.ud = ud; g_job.n = n; g_job.grain = grain; g_job.nchunks = nchunks;
    int wake = nchunks - 1 < g_nw ? nchunks - 1 : g_nw;
    SDL_AtomicSet(&g_done, 0);
    SDL_AtomicSet(&g_inside, wake);
    SDL_AtomicSet(&g_next, 0);      /* last: it publishes the job (SDL atomics are full barriers) */
    for (int i = 0; i < wake; i++) SDL_SemPost(g_go);
    run_chunks();
    int spins = 0;
    while (SDL_AtomicGet(&g_done) < nchunks || SDL_AtomicGet(&g_inside) > 0) {
        if (++spins < 4096) cpu_relax(); else { SDL_Delay(0); spins = 0; }
    }
    SDL_AtomicSet(&g_busy, 0);
}

void g3d_jobs_shutdown(void) {
    if (g_nw <= 0) { g_nw = -1; return; }
    SDL_AtomicSet(&g_quit, 1);
    for (int i = 0; i < g_nw; i++) SDL_SemPost(g_go);
    for (int i = 0; i < g_nw; i++) SDL_WaitThread(g_thr[i], NULL);
    SDL_DestroySemaphore(g_go); g_go = NULL;
    g_nw = -1;
}
