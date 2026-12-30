/* sprof: sampling profiler for the main thread, loaded with LD_PRELOAD (no root, no perf).
   SPROF_OUT=file   where to write the samples (each line: the PCs of the stack, innermost first)
   SPROF_DELAY=s    start after s seconds (skip loading)
   SPROF_REAL=1     wall clock (also the time the thread is blocked) instead of CPU time
   Resolve with res.py. Use it as: timeout ... env SPROF_OUT=... LD_PRELOAD=.../sprof.so program
   (env right before the program: otherwise timeout itself loads it). */
#define _GNU_SOURCE
#include <signal.h>
#include <sys/time.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <sys/syscall.h>
#include <execinfo.h>
#include <pthread.h>
#define N 120000
#define D 10
static void *st[N][D]; static unsigned char nd[N]; static volatile int n; static pid_t mainpid; static long other, tot;
static char g_out[512];
static void h(int s, siginfo_t *si, void *uc_) {
    (void)s; (void)si; tot++;
    if (syscall(SYS_gettid) != mainpid) { other++; return; }
    int k = n; if (k >= N) return;
    ucontext_t *uc = uc_;
    void *bt[D + 3]; int m = backtrace(bt, D + 3);
    void *pc = (void *)uc->uc_mcontext.gregs[REG_RIP];
    int j0 = 0; for (int j = 0; j < m; j++) if (bt[j] == pc) { j0 = j; break; }   /* skip the handler's own frames */
    int c = 0; if (j0 == 0) st[k][c++] = pc;
    for (int j = j0; j < m && c < D; j++) st[k][c++] = bt[j];
    nd[k] = (unsigned char)c; n = k + 1;
}
static void dump(void) {
    if (!*g_out) return;
    FILE *f = fopen(g_out, "w"); if (!f) return;
    fprintf(f, "# samples %d other_threads %ld total %ld\n", n, other, tot);
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < nd[i]; j++) {
            Dl_info d; const char *sym = "", *lib = "?"; unsigned long off = 0; void *a = st[i][j];
            if (j > 0) a = (char *)a - 1;   /* return address -> the call */
            if (dladdr(a, &d)) { if (d.dli_sname) sym = d.dli_sname; if (d.dli_fname) lib = d.dli_fname; off = (unsigned long)((char *)a - (char *)d.dli_fbase); }
            fprintf(f, "%s%s\t%s\t%lx", j ? "\t|\t" : "", sym, lib, off);
        }
        fputc('\n', f);
    }
    fclose(f);
}
static void *dumper(void *a) { (void)a; for (;;) { sleep(5); dump(); } return 0; }
__attribute__((constructor)) static void init(void) {
    if (!getenv("SPROF_OUT")) return;
    snprintf(g_out, sizeof g_out, "%s", getenv("SPROF_OUT"));
    int delay = getenv("SPROF_DELAY") ? atoi(getenv("SPROF_DELAY")) : 0;
    int real = getenv("SPROF_REAL") && atoi(getenv("SPROF_REAL"));
    unsetenv("SPROF_OUT"); unsetenv("LD_PRELOAD");   /* the processes it starts (shader compiler...) must not overwrite the file */
    mainpid = getpid();
    { void *w[2]; backtrace(w, 2); }   /* loads libgcc now, not inside the handler */
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = h; sa.sa_flags = SA_SIGINFO | SA_RESTART;
    if (real) {   /* a timer of the main thread on the wall clock */
        sigaction(SIGRTMIN + 3, &sa, 0);
        struct sigevent se; memset(&se, 0, sizeof se); se.sigev_notify = SIGEV_THREAD_ID; se.sigev_signo = SIGRTMIN + 3; se._sigev_un._tid = mainpid;
        timer_t t; if (timer_create(CLOCK_MONOTONIC, &se, &t) == 0) {
            struct itimerspec its = { { 0, 1000000 }, { delay > 0 ? delay : 0, delay > 0 ? 0 : 1000000 } }; timer_settime(t, 0, &its, 0); }
    } else {
        sigaction(SIGPROF, &sa, 0);
        struct itimerval it = { { 0, 1000 }, { delay > 0 ? delay : 0, delay > 0 ? 0 : 1000 } }; setitimer(ITIMER_PROF, &it, 0);
    }
    atexit(dump); pthread_t t; pthread_create(&t, 0, dumper, 0); pthread_detach(t);
}
