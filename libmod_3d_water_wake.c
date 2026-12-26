/*
 * libmod_3d_water_wake.c - Agua que se deforma con lo que se mueve por ella (ver el .h)
 *
 * La ecuacion de ondas en una rejilla que va con el centro pedido:
 *     v += c^2 * laplaciano(h) * dt;   v *= 1 - amortiguacion * dt;   h += v * dt
 * Un casco que avanza mas deprisa que las olas (c) deja detras el cono en V, como la estela de un barco de verdad
 * (el angulo sale de c / velocidad). Los bordes son una esponja: las olas se apagan antes de llegar, sin rebotar.
 * La espuma se acumula donde el agua se mueve deprisa (lo que rompe) y detras de cada casco (la helice) y se
 * deshace en unos segundos.
 */
#include "libmod_3d_water_wake.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define WK_PUSH_MAX 64
#define WK_IMP_MAX  64
#define WK_SPONGE   14          /* celdas de esponja en cada borde */

typedef struct { float x, z, dx, dz, len, wid, dep; } WkPush;
typedef struct { float x, z, r, s; } WkImp;

static struct {
    int   n;                    /* celdas por lado (0 = apagado) */
    float cell, size;
    int   ci0, cj0;             /* celda del mundo de la (0, 0) de la rejilla */
    int   centered;
    float cx, cz;
    float *h, *v, *foam, *tmp, *tex;
    float *sponge;              /* factor de la esponja por celda de un lado (0..1, 1 = dentro) */
    unsigned int rev;
    float speed, damp, foamk;
    WkPush push[WK_PUSH_MAX]; int npush;
    WkImp  imp[WK_IMP_MAX];   int nimp;
    int   manual;               /* fotogramas que quedan de la ultima colocacion del juego (si no, va con la camara) */
} K = { .speed = 7.5f, .damp = 0.30f, .foamk = 1.0f };

static void wk_free(void) {
    free(K.h); free(K.v); free(K.foam); free(K.tmp); free(K.tex); free(K.sponge);
    K.h = K.v = K.foam = K.tmp = K.tex = K.sponge = NULL;
    K.n = 0; K.npush = K.nimp = 0; K.centered = 0;
}

int g3d_water_wake_enable(float size, int cells) {
    if (cells <= 0 || size <= 0.0f) { wk_free(); return 1; }
    if (cells < 16) cells = 16;
    if (cells > 1024) cells = 1024;
    if (K.n == cells && fabsf(K.size - size) < 1e-3f) return 1;
    wk_free();
    size_t nn = (size_t)cells * cells;
    K.h = calloc(nn, sizeof(float)); K.v = calloc(nn, sizeof(float)); K.foam = calloc(nn, sizeof(float));
    K.tmp = calloc(nn, sizeof(float)); K.tex = calloc(nn * 2, sizeof(float)); K.sponge = calloc((size_t)cells, sizeof(float));
    if (!K.h || !K.v || !K.foam || !K.tmp || !K.tex || !K.sponge) { wk_free(); return 0; }
    K.n = cells; K.size = size; K.cell = size / (float)cells;
    for (int i = 0; i < cells; i++) {
        int d = i < cells - 1 - i ? i : cells - 1 - i;
        float t = d >= WK_SPONGE ? 1.0f : (float)d / WK_SPONGE;
        K.sponge[i] = t * t * (3.0f - 2.0f * t);
    }
    K.rev++;
    return 1;
}

int g3d_water_wake_active(void) { return K.n > 0; }

void g3d_water_wake_center(float x, float z) { K.cx = x; K.cz = z; K.centered = 1; K.manual = 30; }

void g3d_water_wake_center_auto(float x, float z) {
    if (K.manual > 0) { K.manual--; return; }
    K.cx = x; K.cz = z; K.centered = 1;
}

void g3d_water_wake_push(float x, float z, float dx, float dz, float length, float width, float depth) {
    if (!K.n || K.npush >= WK_PUSH_MAX) return;
    float l = sqrtf(dx * dx + dz * dz);
    if (l < 1e-5f) { dx = 0.0f; dz = 1.0f; } else { dx /= l; dz /= l; }
    WkPush *p = &K.push[K.npush++];
    p->x = x; p->z = z; p->dx = dx; p->dz = dz;
    p->len = length > 0.2f ? length : 0.2f; p->wid = width > 0.2f ? width : 0.2f; p->dep = depth;
}

void g3d_water_wake_impulse(float x, float z, float radius, float strength) {
    if (!K.n || K.nimp >= WK_IMP_MAX) return;
    WkImp *q = &K.imp[K.nimp++];
    q->x = x; q->z = z; q->r = radius > K.cell ? radius : K.cell; q->s = strength;
}

void g3d_water_wake_set_style(float speed, float damping, float foam) {
    K.speed = speed > 0.5f ? speed : 0.5f;
    K.damp = damping > 0.0f ? damping : 0.0f;
    K.foamk = foam > 0.0f ? foam : 0.0f;
}

/* (x, z) del mundo -> celda (con fraccion) */
static int wk_grid(float x, float z, float *gi, float *gj) {
    if (!K.n) return 0;
    *gi = x / K.cell - (float)K.ci0;
    *gj = z / K.cell - (float)K.cj0;
    return *gi >= 0.0f && *gj >= 0.0f && *gi <= (float)(K.n - 1) && *gj <= (float)(K.n - 1);
}

static float wk_bilinear(const float *a, float x, float z) {
    float gi, gj;
    if (!wk_grid(x, z, &gi, &gj)) return 0.0f;
    int i = (int)gi, j = (int)gj;
    if (i > K.n - 2) i = K.n - 2;
    if (j > K.n - 2) j = K.n - 2;
    float fx = gi - i, fz = gj - j;
    const float *r0 = a + (size_t)j * K.n + i, *r1 = r0 + K.n;
    return (r0[0] * (1 - fx) + r0[1] * fx) * (1 - fz) + (r1[0] * (1 - fx) + r1[1] * fx) * fz;
}

float g3d_water_wake_height(float x, float z) { return K.n ? wk_bilinear(K.h, x, z) : 0.0f; }
float g3d_water_wake_foam(float x, float z) { return K.n ? wk_bilinear(K.foam, x, z) : 0.0f; }

/* la rejilla sigue al centro: se corre por celdas enteras */
static void wk_shift_one(float *a, int di, int dj) {
    int n = K.n;
    memset(K.tmp, 0, (size_t)n * n * sizeof(float));
    for (int j = 0; j < n; j++) {
        int sj = j + dj;
        if (sj < 0 || sj >= n) continue;
        int i0 = di < 0 ? -di : 0, i1 = di > 0 ? n - di : n;
        if (i1 <= i0) continue;
        memcpy(K.tmp + (size_t)j * n + i0, a + (size_t)sj * n + i0 + di, (size_t)(i1 - i0) * sizeof(float));
    }
    memcpy(a, K.tmp, (size_t)n * n * sizeof(float));
}

static void wk_recenter(void) {
    if (!K.centered) return;
    int ci = (int)floorf(K.cx / K.cell) - K.n / 2, cj = (int)floorf(K.cz / K.cell) - K.n / 2;
    int di = ci - K.ci0, dj = cj - K.cj0;
    if (!di && !dj) return;
    if (abs(di) >= K.n || abs(dj) >= K.n) {
        size_t nn = (size_t)K.n * K.n;
        memset(K.h, 0, nn * sizeof(float)); memset(K.v, 0, nn * sizeof(float)); memset(K.foam, 0, nn * sizeof(float));
    } else {
        wk_shift_one(K.h, di, dj); wk_shift_one(K.v, di, dj); wk_shift_one(K.foam, di, dj);
    }
    K.ci0 = ci; K.cj0 = cj;
}

/* recorre las celdas de la caja (x0..x1, z0..z1) del mundo */
#define WK_BOX(x0, z0, x1, z1, I0, J0, I1, J1) \
    int I0 = (int)floorf((x0) / K.cell) - K.ci0, J0 = (int)floorf((z0) / K.cell) - K.cj0; \
    int I1 = (int)ceilf((x1) / K.cell) - K.ci0, J1 = (int)ceilf((z1) / K.cell) - K.cj0; \
    if (I0 < 1) I0 = 1; if (J0 < 1) J0 = 1; if (I1 > K.n - 2) I1 = K.n - 2; if (J1 > K.n - 2) J1 = K.n - 2;

static void wk_impulses(void) {
    for (int k = 0; k < K.nimp; k++) {
        WkImp *q = &K.imp[k];
        float R = q->r * 2.0f;
        WK_BOX(q->x - R, q->z - R, q->x + R, q->z + R, i0, j0, i1, j1)
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                float wx = (i + K.ci0) * K.cell - q->x, wz = (j + K.cj0) * K.cell - q->z;
                float g = expf(-(wx * wx + wz * wz) / (q->r * q->r) * 2.0f);
                size_t c = (size_t)j * K.n + i;
                K.v[c] -= q->s * g;
                K.foam[c] += fabsf(q->s) * g * 0.25f * K.foamk;
            }
    }
    K.nimp = 0;
}

/* los cascos: el agua bajo cada uno baja hacia su forma (elipse suave); la popa bate espuma */
static void wk_hulls(float dts, int foam_too, float dt_foam) {
    float k = 18.0f * dts; if (k > 1.0f) k = 1.0f;
    for (int p = 0; p < K.npush; p++) {
        WkPush *b = &K.push[p];
        float hl = b->len * 0.5f, hw = b->wid * 0.5f, R = hl > hw ? hl : hw;
        WK_BOX(b->x - R, b->z - R, b->x + R, b->z + R, i0, j0, i1, j1)
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                float wx = (i + K.ci0) * K.cell - b->x, wz = (j + K.cj0) * K.cell - b->z;
                float a = wx * b->dx + wz * b->dz, c = -wx * b->dz + wz * b->dx;
                float q = (a * a) / (hl * hl) + (c * c) / (hw * hw);
                if (q >= 1.0f) continue;
                float s = (1.0f - q) * (1.0f - q);
                size_t ci = (size_t)j * K.n + i;
                float tgt = -b->dep * s;
                float dh = (tgt - K.h[ci]) * k * s;
                K.h[ci] += dh;
                K.v[ci] *= 1.0f - 0.5f * s * k;
                if (foam_too && a < -0.15f * hl)                     /* la popa: la helice bate el agua */
                    K.foam[ci] += dt_foam * 3.0f * s * K.foamk;
            }
    }
}

void g3d_water_wake_step(float dt) {
    if (!K.n) { K.npush = K.nimp = 0; return; }
    if (dt <= 0.0f) return;
    if (dt > 0.05f) dt = 0.05f;
    wk_recenter();
    wk_impulses();

    int n = K.n;
    float c2 = K.speed * K.speed / (K.cell * K.cell);
    float dmax = 0.45f * K.cell / K.speed;                          /* estabilidad: c dt / dx < 1/raiz(2) */
    int sub = (int)ceilf(dt / dmax); if (sub < 1) sub = 1; if (sub > 8) sub = 8;
    float dts = dt / sub;
    for (int s = 0; s < sub; s++) {
        wk_hulls(dts, s == 0, dt);
        float dd = 1.0f - K.damp * dts;
        for (int j = 1; j < n - 1; j++) {
            float *h = K.h + (size_t)j * n, *v = K.v + (size_t)j * n;
            float sj = K.sponge[j];
            for (int i = 1; i < n - 1; i++) {
                float lap = h[i - 1] + h[i + 1] + h[i - n] + h[i + n] - 4.0f * h[i];
                float sp = sj < K.sponge[i] ? sj : K.sponge[i];
                v[i] = (v[i] + c2 * lap * dts) * dd * (0.92f + 0.08f * sp);
            }
        }
        for (int j = 1; j < n - 1; j++) {
            float *h = K.h + (size_t)j * n, *v = K.v + (size_t)j * n;
            float sj = K.sponge[j];
            for (int i = 1; i < n - 1; i++) {
                float sp = sj < K.sponge[i] ? sj : K.sponge[i];
                h[i] = (h[i] + v[i] * dts) * (0.97f + 0.03f * sp);
            }
        }
    }
    K.npush = 0;

    /* espuma: donde el agua sube o baja deprisa (rompe) y lo que dejan los cascos; se deshace en ~3 s */
    float keep = expf(-dt / 3.0f);
    float add = dt * 0.55f * K.foamk;
    size_t nn = (size_t)n * n;
    for (size_t c = 0; c < nn; c++) {
        float va = fabsf(K.v[c]);
        float f = K.foam[c] * keep + (va > 0.9f ? (va - 0.9f) * add : 0.0f);
        K.foam[c] = f > 1.0f ? 1.0f : f;
        K.tex[c * 2 + 0] = K.h[c];
        K.tex[c * 2 + 1] = K.foam[c];
    }
    K.rev++;
}

int g3d_water_wake_layout(float *ox, float *oz, float *size, int *cells) {
    if (!K.n) return 0;
    /* el centro del texel i cae en la celda i: el origen de la textura va media celda antes */
    if (ox) *ox = K.ci0 * K.cell - 0.5f * K.cell;
    if (oz) *oz = K.cj0 * K.cell - 0.5f * K.cell;
    if (size) *size = K.n * K.cell;
    if (cells) *cells = K.n;
    return 1;
}

const float *g3d_water_wake_texels(unsigned int *revision) {
    if (revision) *revision = K.rev;
    return K.n ? K.tex : NULL;
}

void g3d_water_wake_shutdown(void) { wk_free(); }
