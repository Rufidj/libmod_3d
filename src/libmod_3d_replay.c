/*
 * libmod_3d_replay.c - Grabadora de repeticiones (ver libmod_3d_replay.h)
 *
 * Cada muestra: t, por pista x y z pitch yaw roll, y los valores. Todo float, en un bloque que crece al doble. Al
 * reproducir se busca la muestra por biseccion (las t van en orden) y se interpola: lineal las posiciones y los
 * valores, y los angulos por el camino corto (un coche que pasa de 179 a -179 grados gira 2, no 358).
 *
 * Archivo: "G3DREP1\0", int pistas, int valores, int muestras, float hz, int largo_info, info, y las muestras.
 */
#include "libmod_3d_replay.h"
#include "g3d.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define RP_MAX_TRACKS 64
#define RP_MAX_VALUES 256
#define RP_MAGIC "G3DREP1"

static struct {
    int ntr, nval, stride;      /* floats por muestra: 1 + 6*ntr + nval */
    float hz;
    float *data; int n, cap;
    int rec;
    float last_t;
    int ent[RP_MAX_TRACKS];
    float cur[RP_MAX_VALUES];
    char info[512];
} R = { 0 };

static void rp_free(void) { free(R.data); R.data = NULL; R.n = R.cap = 0; }

void g3d_replay_clear(void) {
    rp_free(); R.rec = 0; R.ntr = R.nval = R.stride = 0; R.info[0] = 0;
    for (int i = 0; i < RP_MAX_TRACKS; i++) R.ent[i] = -1;
}

int g3d_replay_rec(int tracks, int values, float hz) {
    g3d_replay_clear();
    if (tracks < 0 || tracks > RP_MAX_TRACKS || values < 0 || values > RP_MAX_VALUES) return 0;
    R.ntr = tracks; R.nval = values; R.stride = 1 + 6 * tracks + values;
    R.hz = hz > 0.5f ? hz : 30.0f;
    R.rec = 1; R.last_t = -1e30f;
    memset(R.cur, 0, sizeof(R.cur));
    return 1;
}

void g3d_replay_track(int track, int entity) {
    if (track >= 0 && track < RP_MAX_TRACKS) R.ent[track] = entity;
}

void g3d_replay_value(int slot, float v) {
    if (slot >= 0 && slot < RP_MAX_VALUES) R.cur[slot] = v;
}

int g3d_replay_capture(float t) {
    if (!R.rec || !R.stride) return 0;
    if (R.n > 0 && t - R.last_t < 1.0f / R.hz - 1e-4f) return 0;
    if (R.n == R.cap) {
        int nc = R.cap ? R.cap * 2 : 1024;
        float *nd = (float *)realloc(R.data, (size_t)nc * (size_t)R.stride * sizeof(float));
        if (!nd) { R.rec = 0; return 0; }
        R.data = nd; R.cap = nc;
    }
    float *s = &R.data[(size_t)R.n * (size_t)R.stride];
    s[0] = t;
    for (int k = 0; k < R.ntr; k++) {
        float *q = &s[1 + 6 * k];
        q[0] = q[1] = q[2] = q[3] = q[4] = q[5] = 0.0f;
        if (R.ent[k] >= 0) {
            g3d_entity_get_position(R.ent[k], &q[0], &q[1], &q[2]);
            g3d_entity_get_rotation(R.ent[k], &q[3], &q[4], &q[5]);
        }
    }
    memcpy(&s[1 + 6 * R.ntr], R.cur, (size_t)R.nval * sizeof(float));
    R.n++; R.last_t = t;
    return 1;
}

void g3d_replay_stop(void) { R.rec = 0; }
int  g3d_replay_recording(void) { return R.rec; }

int g3d_replay_save(const char *file, const char *info) {
    if (!file || !R.n) return 0;
    if (info) { strncpy(R.info, info, sizeof(R.info) - 1); R.info[sizeof(R.info) - 1] = 0; }
    FILE *f = fopen(file, "wb");
    if (!f) return 0;
    int li = (int)strlen(R.info);
    int ok = fwrite(RP_MAGIC, 1, 8, f) == 8
          && fwrite(&R.ntr, sizeof(int), 1, f) == 1 && fwrite(&R.nval, sizeof(int), 1, f) == 1
          && fwrite(&R.n, sizeof(int), 1, f) == 1 && fwrite(&R.hz, sizeof(float), 1, f) == 1
          && fwrite(&li, sizeof(int), 1, f) == 1 && (li == 0 || fwrite(R.info, 1, (size_t)li, f) == (size_t)li)
          && fwrite(R.data, sizeof(float) * (size_t)R.stride, (size_t)R.n, f) == (size_t)R.n;
    fclose(f);
    return ok;
}

/* cabecera: devuelve el FILE abierto justo detras de la info, o NULL */
static FILE *rp_open(const char *file, int *ntr, int *nval, int *n, float *hz, char *info, int infosz) {
    char mg[8];
    FILE *f = file ? fopen(file, "rb") : NULL;
    if (!f) return NULL;
    int li = 0;
    if (fread(mg, 1, 8, f) != 8 || memcmp(mg, RP_MAGIC, 8) != 0
        || fread(ntr, sizeof(int), 1, f) != 1 || fread(nval, sizeof(int), 1, f) != 1
        || fread(n, sizeof(int), 1, f) != 1 || fread(hz, sizeof(float), 1, f) != 1
        || fread(&li, sizeof(int), 1, f) != 1
        || *ntr < 0 || *ntr > RP_MAX_TRACKS || *nval < 0 || *nval > RP_MAX_VALUES || *n < 0 || li < 0 || li > 100000) {
        fclose(f); return NULL;
    }
    int keep = li < infosz - 1 ? li : infosz - 1;
    if (fread(info, 1, (size_t)keep, f) != (size_t)keep) { fclose(f); return NULL; }
    info[keep] = 0;
    if (li > keep) fseek(f, li - keep, SEEK_CUR);
    return f;
}

const char *g3d_replay_peek(const char *file) {
    static char buf[512];
    int a, b, c; float h;
    FILE *f = rp_open(file, &a, &b, &c, &h, buf, sizeof(buf));
    if (!f) return "";
    fclose(f);
    return buf;
}

int g3d_replay_load(const char *file) {
    int ntr, nval, n; float hz; char info[512];
    FILE *f = rp_open(file, &ntr, &nval, &n, &hz, info, sizeof(info));
    if (!f) return 0;
    int stride = 1 + 6 * ntr + nval;
    float *d = (float *)malloc((size_t)(n > 0 ? n : 1) * (size_t)stride * sizeof(float));
    if (!d || fread(d, sizeof(float) * (size_t)stride, (size_t)n, f) != (size_t)n) { free(d); fclose(f); return 0; }
    fclose(f);
    g3d_replay_clear();
    R.ntr = ntr; R.nval = nval; R.stride = stride; R.hz = hz; R.data = d; R.n = R.cap = n;
    strcpy(R.info, info);
    return 1;
}

const char *g3d_replay_info(void) { return R.info; }
int   g3d_replay_frames(void) { return R.n; }
float g3d_replay_start(void) { return R.n ? R.data[0] : 0.0f; }
float g3d_replay_length(void) { return R.n > 1 ? R.data[(size_t)(R.n - 1) * (size_t)R.stride] - R.data[0] : 0.0f; }

/* las dos muestras que rodean t y cuanto se va de una a otra */
static int rp_find(float t, const float **a, const float **b, float *f) {
    if (!R.n) return 0;
    const float *d = R.data; size_t st = (size_t)R.stride;
    if (t <= d[0] || R.n == 1) { *a = *b = d; *f = 0.0f; return 1; }
    if (t >= d[(size_t)(R.n - 1) * st]) { *a = *b = &d[(size_t)(R.n - 1) * st]; *f = 0.0f; return 1; }
    int lo = 0, hi = R.n - 1;
    while (hi - lo > 1) { int m = (lo + hi) / 2; if (d[(size_t)m * st] <= t) lo = m; else hi = m; }
    *a = &d[(size_t)lo * st]; *b = &d[(size_t)hi * st];
    float dt = (*b)[0] - (*a)[0];
    *f = dt > 1e-6f ? (t - (*a)[0]) / dt : 0.0f;
    return 1;
}

static float ang_lerp(float a, float b, float f) {
    float d = fmodf(b - a, 6.28318531f);
    if (d > 3.14159265f) d -= 6.28318531f;
    if (d < -3.14159265f) d += 6.28318531f;
    return a + d * f;
}

void g3d_replay_apply(float t) {
    const float *a, *b; float f;
    if (!rp_find(t, &a, &b, &f)) return;
    for (int k = 0; k < R.ntr; k++) {
        if (R.ent[k] < 0) continue;
        const float *p = &a[1 + 6 * k], *q = &b[1 + 6 * k];
        g3d_entity_set_position(R.ent[k], p[0] + (q[0] - p[0]) * f, p[1] + (q[1] - p[1]) * f, p[2] + (q[2] - p[2]) * f);
        g3d_entity_set_rotation(R.ent[k], ang_lerp(p[3], q[3], f), ang_lerp(p[4], q[4], f), ang_lerp(p[5], q[5], f));
    }
}

float g3d_replay_get(int slot, float t) {
    const float *a, *b; float f;
    if (slot < 0 || slot >= R.nval || !rp_find(t, &a, &b, &f)) return 0.0f;
    int o = 1 + 6 * R.ntr + slot;
    return a[o] + (b[o] - a[o]) * f;
}

float g3d_replay_get_step(int slot, float t) {
    const float *a, *b; float f;
    if (slot < 0 || slot >= R.nval || !rp_find(t, &a, &b, &f)) return 0.0f;
    return a[1 + 6 * R.ntr + slot];
}
