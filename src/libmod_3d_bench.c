/*
 * libmod_3d_bench.c - Repeatable frame benchmark, driven by environment variables (no game code needed)
 *
 *   G3D_BENCH=report.txt     turns it on: after the warm-up, measures N frames and writes the report there
 *   G3D_BENCH_WARMUP=180     frames skipped first (loading, shader compiles, caches)
 *   G3D_BENCH_FRAMES=1200    frames measured
 *   G3D_BENCH_EXIT=1         closes the program when the report is written (0 = keeps running)
 *
 * Per frame: wall time (everything, as the player feels it), the 3D renderer's CPU time, the GPU time (Vulkan
 * timestamps) and draws/triangles; the report gives averages and percentiles plus the average of every CPU stage and
 * every GPU pass, so two runs (before/after a change) can be compared line by line with tools/bench_compare.py.
 * Run it on a fixed path: a game's own demo or bot mode (DemoRuta: DEMO_BOT=1).
 */
#include "libmod_3d_bench.h"
#include "libmod_3d_log.h"
#include "libmod_3d_rhi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define B_MAXLAB 96

typedef struct { char name[48]; double sum; } BLab;
static struct {
    int state;                   /* -1 off, 0 not decided yet, 1 warming up, 2 measuring, 3 done */
    int warm, n, seen, got, gpu_got, exit_after;
    char path[512];
    double *frame, *cpu, *gpu;
    double draws, tris;
    BLab cs[B_MAXLAB]; int ncs;  /* CPU stages */
    BLab gs[B_MAXLAB]; int ngs;  /* GPU passes */
    int rw, rh;
} B;

static BLab *lab_find(BLab *t, int *n, const char *name) {
    for (int i = 0; i < *n; i++) if (!strcmp(t[i].name, name)) return &t[i];
    if (*n >= B_MAXLAB) return NULL;
    BLab *l = &t[(*n)++]; snprintf(l->name, sizeof(l->name), "%s", name); l->sum = 0.0; return l;
}

#ifdef G3D_HAVE_VULKAN
static void gpu_cb(int n, const char *const *labels, const double *ms, double total) {
    if (B.state != 2 || B.gpu_got >= B.n) return;
    B.gpu[B.gpu_got++] = total;
    for (int i = 0; i < n; i++) {
        /* the cascades and the targets carry numbers that change from frame to frame: grouped by their first words */
        char k[48]; snprintf(k, sizeof(k), "%s", labels[i]);
        if (!strncmp(k, "rt ", 3)) { char *sp = strchr(k + 3, ' '); if (sp) { sp = strchr(sp + 1, ' '); if (sp) *sp = 0; } }
        BLab *l = lab_find(B.gs, &B.ngs, k); if (l) l->sum += ms[i];
    }
}
#endif

int g3d_bench_active(void) { return B.state == 1 || B.state == 2; }

static void start(void) {
    const char *p = getenv("G3D_BENCH");
    if (!p || !*p) { B.state = -1; return; }
    snprintf(B.path, sizeof(B.path), "%s", p);
    const char *e;
    B.warm = (e = getenv("G3D_BENCH_WARMUP")) ? atoi(e) : 180;
    B.n = (e = getenv("G3D_BENCH_FRAMES")) ? atoi(e) : 1200;
    B.exit_after = (e = getenv("G3D_BENCH_EXIT")) ? atoi(e) : 1;
    if (B.n < 10) B.n = 10;
    B.frame = (double *)calloc((size_t)B.n, sizeof(double));
    B.cpu = (double *)calloc((size_t)B.n, sizeof(double));
    B.gpu = (double *)calloc((size_t)B.n, sizeof(double));
    if (!B.frame || !B.cpu || !B.gpu) { B.state = -1; return; }
    B.state = 1;
#ifdef G3D_HAVE_VULKAN
    if (rhi_backend_current() == RHI_BACKEND_VULKAN) rhi_vk_set_pass_callback(gpu_cb);
#endif
    g3d_log(G3D_LOG_INFO, "benchmark: %d warm-up frames, then %d measured -> %s\n", B.warm, B.n, B.path);
}

static int cmpd(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static double pct(const double *s, int n, double p) { int i = (int)(p * (n - 1) + 0.5); return s[i < 0 ? 0 : i >= n ? n - 1 : i]; }
static double avg(const double *v, int n) { double t = 0; for (int i = 0; i < n; i++) t += v[i]; return n ? t / n : 0.0; }
static int labcmp(const void *a, const void *b) { double x = ((const BLab *)a)->sum, y = ((const BLab *)b)->sum; return x < y ? 1 : x > y ? -1 : 0; }

static void line3(FILE *f, const char *name, double *v, int n) {
    if (n <= 0) { fprintf(f, "%-14s n/a\n", name); return; }
    double a = avg(v, n);
    qsort(v, (size_t)n, sizeof(double), cmpd);
    fprintf(f, "%-14s avg %7.2f ms   p50 %7.2f   p95 %7.2f   p99 %7.2f   max %7.2f\n", name, a, pct(v, n, 0.5), pct(v, n, 0.95), pct(v, n, 0.99), v[n - 1]);
}

static void finish(void) {
    B.state = 3;
#ifdef G3D_HAVE_VULKAN
    if (rhi_backend_current() == RHI_BACKEND_VULKAN) rhi_vk_set_pass_callback(NULL);
#endif
    FILE *f = fopen(B.path, "w");
    if (!f) { g3d_log(G3D_LOG_WARN, "benchmark: cannot write %s\n", B.path); return; }
    int n = B.got;
    double fa = avg(B.frame, n);
    fprintf(f, "G3D benchmark: %d frames measured after %d of warm-up, %s, render %dx%d\n", n, B.warm, rhi_backend_name(), B.rw, B.rh);
    {   /* 1 %% low: the average fps of the slowest 1 %% of frames */
        double *s = (double *)malloc((size_t)n * sizeof(double)); memcpy(s, B.frame, (size_t)n * sizeof(double));
        qsort(s, (size_t)n, sizeof(double), cmpd);
        int k = n / 100 > 0 ? n / 100 : 1; double t = 0; for (int i = n - k; i < n; i++) t += s[i];
        fprintf(f, "fps            avg %7.1f   1%% low %7.1f\n", fa > 0 ? 1000.0 / fa : 0.0, t > 0 ? 1000.0 * k / t : 0.0);
        free(s);
    }
    line3(f, "frame (wall)", B.frame, n);
    line3(f, "cpu 3d", B.cpu, n);
    line3(f, "gpu", B.gpu, B.gpu_got);
    fprintf(f, "draws          avg %9.0f\ntriangles      avg %9.0f\n", B.draws / (n ? n : 1), B.tris / (n ? n : 1));
    qsort(B.cs, (size_t)B.ncs, sizeof(BLab), labcmp);
    fprintf(f, "\ncpu stages (avg ms per frame):\n");
    for (int i = 0; i < B.ncs; i++) if (B.cs[i].sum / n >= 0.01) fprintf(f, "  %7.3f  %s\n", B.cs[i].sum / n, B.cs[i].name);
    if (B.gpu_got) {
        qsort(B.gs, (size_t)B.ngs, sizeof(BLab), labcmp);
        fprintf(f, "\ngpu passes (avg ms per frame):\n");
        for (int i = 0; i < B.ngs; i++) if (B.gs[i].sum / B.gpu_got >= 0.01) fprintf(f, "  %7.3f  %s\n", B.gs[i].sum / B.gpu_got, B.gs[i].name);
    }
    fclose(f);
    g3d_log(G3D_LOG_INFO, "benchmark: written %s (%.1f fps)\n", B.path, fa > 0 ? 1000.0 / fa : 0.0);
    if (B.exit_after) { fflush(NULL); exit(0); }
}

void g3d_bench_frame(int nstage, const char *const *names, const double *ms, const char *outside_name,
                     unsigned int draws, unsigned int tris, int rw, int rh) {
    if (B.state == 0) start();
    if (B.state != 1 && B.state != 2) return;
    if (B.state == 1) { if (++B.seen < B.warm) return; B.state = 2; return; }
    double tot = 0.0, cpu = 0.0;
    for (int i = 0; i < nstage; i++) {
        if (!names[i]) continue;
        tot += ms[i];
        if (!(outside_name && !strcmp(names[i], outside_name))) cpu += ms[i];
        BLab *l = lab_find(B.cs, &B.ncs, names[i]); if (l) l->sum += ms[i];
    }
    B.frame[B.got] = tot; B.cpu[B.got] = cpu; B.got++;
    B.draws += draws; B.tris += tris; B.rw = rw; B.rh = rh;
    if (B.got >= B.n) finish();
}
