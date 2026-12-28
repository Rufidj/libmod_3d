/*
 * libmod_3d_wldedit.c - changing a .wld map with layers. See libmod_3d_wldedit.h.
 *
 * The loader does not mind which side of a wall is "front": a wall just names the sectors on its two sides, and each
 * face of the plan takes the sector its walls name. So every operation here only has to keep, for each wall, the
 * right pair of sectors. To know which sector lies at a point it asks the loader itself (g3d_wld_plan), so the editor
 * and the game always agree.
 */
#include "libmod_3d_wldedit.h"
#include "libmod_3d_wld.h"
#include "libmod_3d_mem.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define EPS G3D_WLDEDIT_EPS

/* ---- small geometry ---- */
static double seg_dist2(double px, double pz, double ax, double az, double bx, double bz, double *t) {
    double dx = bx - ax, dz = bz - az, l2 = dx * dx + dz * dz, u = 0.0;
    if (l2 > 0) { u = ((px - ax) * dx + (pz - az) * dz) / l2; if (u < 0) u = 0; if (u > 1) u = 1; }
    if (t) *t = u;
    double qx = ax + u * dx - px, qz = az + u * dz - pz;
    return qx * qx + qz * qz;
}
static double cross3(double ax, double az, double bx, double bz, double cx, double cz) {
    return (bx - ax) * (cz - az) - (bz - az) * (cx - ax);
}
/* do segments p1-p2 and q1-q2 meet (touching counts)? */
static int segs_meet(double p1x, double p1z, double p2x, double p2z, double q1x, double q1z, double q2x, double q2z) {
    if (seg_dist2(q1x, q1z, p1x, p1z, p2x, p2z, NULL) < EPS * EPS) return 1;
    if (seg_dist2(q2x, q2z, p1x, p1z, p2x, p2z, NULL) < EPS * EPS) return 1;
    if (seg_dist2(p1x, p1z, q1x, q1z, q2x, q2z, NULL) < EPS * EPS) return 1;
    if (seg_dist2(p2x, p2z, q1x, q1z, q2x, q2z, NULL) < EPS * EPS) return 1;
    double d1 = cross3(q1x, q1z, q2x, q2z, p1x, p1z), d2 = cross3(q1x, q1z, q2x, q2z, p2x, p2z);
    double d3 = cross3(p1x, p1z, p2x, p2z, q1x, q1z), d4 = cross3(p1x, p1z, p2x, p2z, q2x, q2z);
    return ((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0));
}
static int point_in_poly(const double *xz, int n, double x, double z) {
    int in = 0;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        double xi = xz[2 * i], zi = xz[2 * i + 1], xj = xz[2 * j], zj = xz[2 * j + 1];
        if ((zi > z) != (zj > z) && x < (xj - xi) * (z - zi) / (zj - zi) + xi) in = !in;
    }
    return in;
}
static double poly_area(const double *xz, int n) {
    double s = 0;
    for (int i = 0, j = n - 1; i < n; j = i++) s += xz[2 * j] * xz[2 * i + 1] - xz[2 * i] * xz[2 * j + 1];
    return s * 0.5;
}
static double poly_dist2(const double *xz, int n, double x, double z) {
    double best = HUGE_VAL;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        double d = seg_dist2(x, z, xz[2 * j], xz[2 * j + 1], xz[2 * i], xz[2 * i + 1], NULL);
        if (d < best) best = d;
    }
    return best;
}

static void replace_side(G3DWldWall *w, int from, int to) {
    if (w->front == from) w->front = to;
    else if (w->back == from) w->back = to;
}

/* ---- the whole map ---- */
G3DWldMap *g3d_wldmap_copy(const G3DWldMap *map) {
    if (!map) return NULL;
    unsigned char *buf = NULL; long size = 0;
    if (!g3d_wldmap_write(map, &buf, &size) || !buf) { free(buf); return NULL; }
    G3DWldMap *m = g3d_wldmap_read(buf, size, map->texel);
    free(buf);
    if (m) memcpy(m->dir, map->dir, sizeof(m->dir));            /* not in the file */
    return m;
}

/* ---- finding ---- */
int g3d_wldedit_find_vertex(const G3DWldLayer *l, double x, double z, double r) {
    if (!l) return -1;
    int best = -1; double bd = r * r;
    for (int i = 0; i < l->nvert; i++) {
        double dx = l->vert[i].x - x, dz = l->vert[i].z - z, d = dx * dx + dz * dz;
        if (d <= bd) { bd = d; best = i; }
    }
    return best;
}

int g3d_wldedit_find_wall(const G3DWldLayer *l, double x, double z, double r, double *px, double *pz) {
    if (!l) return -1;
    int best = -1; double bd = r * r, bt = 0;
    for (int i = 0; i < l->nwall; i++) {
        const G3DWldWall *w = &l->wall[i];
        if (w->v0 < 0 || w->v0 >= l->nvert || w->v1 < 0 || w->v1 >= l->nvert) continue;
        const G3DWldVertex *a = &l->vert[w->v0], *b = &l->vert[w->v1];
        double t, d = seg_dist2(x, z, a->x, a->z, b->x, b->z, &t);
        if (d <= bd) { bd = d; best = i; bt = t; }
    }
    if (best >= 0) {
        const G3DWldVertex *a = &l->vert[l->wall[best].v0], *b = &l->vert[l->wall[best].v1];
        if (px) *px = a->x + bt * (b->x - a->x);
        if (pz) *pz = a->z + bt * (b->z - a->z);
    }
    return best;
}

int g3d_wldedit_sector_walls(const G3DWldLayer *l, int s, int **walls) {
    if (walls) *walls = NULL;
    if (!l) return 0;
    int n = 0;
    for (int i = 0; i < l->nwall; i++) if (l->wall[i].front == s || l->wall[i].back == s) n++;
    if (walls && n) {
        *walls = (int *)malloc((size_t)n * sizeof(int));
        n = 0;
        for (int i = 0; i < l->nwall; i++) if (l->wall[i].front == s || l->wall[i].back == s) (*walls)[n++] = i;
    }
    return n;
}

/* ---- splitting ---- */
int g3d_wldedit_split_wall(G3DWldLayer *l, int w, double x, double z) {
    if (!l || w < 0 || w >= l->nwall || !isfinite(x) || !isfinite(z)) return G3D_WLDEDIT_BAD_ARGS;
    G3DWldWall piece = l->wall[w];
    if (piece.v0 < 0 || piece.v0 >= l->nvert || piece.v1 < 0 || piece.v1 >= l->nvert) return G3D_WLDEDIT_BAD_ARGS;
    const G3DWldVertex a = l->vert[piece.v0], b = l->vert[piece.v1];
    double t;
    seg_dist2(x, z, a.x, a.z, b.x, b.z, &t);
    double px = a.x + t * (b.x - a.x), pz = a.z + t * (b.z - a.z);
    if ((px - a.x) * (px - a.x) + (pz - a.z) * (pz - a.z) < EPS * EPS) return piece.v0;
    if ((px - b.x) * (px - b.x) + (pz - b.z) * (pz - b.z) < EPS * EPS) return piece.v1;
    int v = g3d_wldmap_add_vertex(l, px, pz);
    l->wall[w].v1 = v;
    piece.v0 = v;
    g3d_wldmap_add_wall(l, &piece);
    return v;
}

int g3d_wldedit_vertex_at(G3DWldLayer *l, double x, double z) {
    if (!l || !isfinite(x) || !isfinite(z)) return G3D_WLDEDIT_BAD_ARGS;
    int v = g3d_wldedit_find_vertex(l, x, z, EPS);
    if (v >= 0) return v;
    int w = g3d_wldedit_find_wall(l, x, z, EPS, NULL, NULL);
    if (w >= 0) return g3d_wldedit_split_wall(l, w, x, z);
    return g3d_wldmap_add_vertex(l, x, z);
}

/* ---- tidying ---- */
static void tidy(G3DWldLayer *l, int *sremap, int *vremap) {
    /* walls that divide nothing */
    int n = 0;
    for (int i = 0; i < l->nwall; i++) {
        G3DWldWall w = l->wall[i];
        if (w.v0 < 0 || w.v0 >= l->nvert || w.v1 < 0 || w.v1 >= l->nvert || w.v0 == w.v1) continue;
        if (l->vert[w.v0].x == l->vert[w.v1].x && l->vert[w.v0].z == l->vert[w.v1].z) continue;
        if (w.front >= l->nsector) w.front = -1;
        if (w.back >= l->nsector) w.back = -1;
        if (w.front < 0) { w.front = w.back; w.back = -1; }
        if (w.front == w.back) continue;                        /* the same on both sides (or nothing) */
        /* the same wall twice: one wall with the sectors of both */
        int dup = -1;
        for (int j = 0; j < n; j++)
            if ((l->wall[j].v0 == w.v0 && l->wall[j].v1 == w.v1) || (l->wall[j].v0 == w.v1 && l->wall[j].v1 == w.v0)) { dup = j; break; }
        if (dup >= 0) {
            G3DWldWall *d = &l->wall[dup];
            int s[2] = { w.front, w.back };
            for (int k = 0; k < 2; k++)
                if (s[k] >= 0 && d->front != s[k] && d->back != s[k] && d->back < 0) d->back = s[k];
            continue;
        }
        l->wall[n++] = w;
    }
    l->nwall = n;
    /* sectors without walls */
    int ns = l->nsector;
    int *sm = (int *)malloc((size_t)(ns ? ns : 1) * sizeof(int));
    for (int i = 0; i < ns; i++) sm[i] = -1;
    for (int i = 0; i < l->nwall; i++) {
        if (l->wall[i].front >= 0) sm[l->wall[i].front] = 1;
        if (l->wall[i].back >= 0) sm[l->wall[i].back] = 1;
    }
    int k = 0;
    for (int i = 0; i < ns; i++) if (sm[i] > 0) { l->sector[k] = l->sector[i]; sm[i] = k++; }
    l->nsector = k;
    for (int i = 0; i < l->nwall; i++) {
        if (l->wall[i].front >= 0) l->wall[i].front = sm[l->wall[i].front];
        if (l->wall[i].back >= 0) l->wall[i].back = sm[l->wall[i].back];
    }
    if (sremap) memcpy(sremap, sm, (size_t)ns * sizeof(int));
    free(sm);
    /* vertices without walls */
    int nv = l->nvert;
    int *vm = (int *)malloc((size_t)(nv ? nv : 1) * sizeof(int));
    for (int i = 0; i < nv; i++) vm[i] = -1;
    for (int i = 0; i < l->nwall; i++) { vm[l->wall[i].v0] = 1; vm[l->wall[i].v1] = 1; }
    k = 0;
    for (int i = 0; i < nv; i++) if (vm[i] > 0) { l->vert[k] = l->vert[i]; vm[i] = k++; }
    l->nvert = k;
    for (int i = 0; i < l->nwall; i++) { l->wall[i].v0 = vm[l->wall[i].v0]; l->wall[i].v1 = vm[l->wall[i].v1]; }
    if (vremap) memcpy(vremap, vm, (size_t)nv * sizeof(int));
    free(vm);
}

void g3d_wldedit_tidy(G3DWldLayer *l, int *remap) {
    if (l) tidy(l, remap, NULL);
}

/* ---- what the builder sees ---- */
/* Each wall gets the names of the sectors the builder finds on its sides. A wall between two sectors stays between two
   (whichever they are) and a solid one stays solid, so what is built does not change; only names that no longer
   match are fixed (a closed pocket whose sector the builder decides by majority, say). Repeated until nothing
   changes. Returns how many walls were renamed. */
static int resync(G3DWldMap *map, int layer, int *track) {
    int changed = 0;
    for (int pass = 0; pass < 4; pass++) {
        G3DWldLayer *l = &map->layer[layer];
        G3DWldPlan *p = g3d_wld_plan(map, layer);
        int n = 0;
        for (int i = 0; i < l->nwall; i++) {
            G3DWldWall *w = &l->wall[i];
            if (w->v0 < 0 || w->v0 >= l->nvert || w->v1 < 0 || w->v1 >= l->nvert) continue;
            const G3DWldVertex *a = &l->vert[w->v0], *b = &l->vert[w->v1];
            if (a->x == b->x && a->z == b->z) continue;
            int s1, s2;
            if (!g3d_wld_plan_wall_sides(p, a->x, a->z, b->x, b->z, &s1, &s2)) continue;
            if (w->back >= 0 && w->front >= 0) {
                if ((w->front == s1 && w->back == s2) || (w->front == s2 && w->back == s1)) continue;
                w->front = s1; w->back = s2;                    /* the same on both sides: tidy drops it */
                if (w->front < 0) { w->front = w->back; w->back = -1; }   /* nothing on one side: a solid wall */
                n++;
            } else {
                int x = w->front >= 0 ? w->front : w->back;
                if (x >= 0 && (x == s1 || x == s2)) continue;
                w->front = s1 >= 0 ? s1 : s2; w->back = -1;
                n++;
            }
        }
        g3d_wld_plan_free(p);
        if (!n) break;
        changed += n;
        int ns = l->nsector;
        int *sm = (int *)malloc((size_t)(ns ? ns : 1) * sizeof(int));
        tidy(l, sm, NULL);
        if (track && *track >= 0 && *track < ns) *track = sm[*track];   /* the sector the caller follows */
        free(sm);
    }
    return changed;
}

int g3d_wldedit_resync(G3DWldMap *map, int layer) {
    if (!map || layer < 0 || layer >= map->nlayer) return G3D_WLDEDIT_BAD_ARGS;
    return resync(map, layer, NULL);
}

/* ---- drawing a sector ---- */
typedef struct { double t, x, z; } Cut;
static int cmp_cut(const void *a, const void *b) {
    double x = ((const Cut *)a)->t, y = ((const Cut *)b)->t;
    return x < y ? -1 : (x > y);
}

int g3d_wldedit_draw_sector(G3DWldMap *map, int layer, const double *in, int n,
                            const G3DWldSector *like, const G3DWldWall *wall_like) {
    if (!map || layer < 0 || layer >= map->nlayer || !in || n < 0) return G3D_WLDEDIT_BAD_ARGS;
    G3DWldLayer *l = &map->layer[layer];
    /* the outline, without repeated points */
    double *xz = (double *)malloc((size_t)(n ? n : 1) * 2 * sizeof(double));
    int m = 0;
    for (int i = 0; i < n; i++) {
        double x = in[2 * i], z = in[2 * i + 1];
        if (!isfinite(x) || !isfinite(z)) { free(xz); return G3D_WLDEDIT_BAD_ARGS; }
        if (m && fabs(x - xz[2 * (m - 1)]) < EPS && fabs(z - xz[2 * (m - 1) + 1]) < EPS) continue;
        xz[2 * m] = x; xz[2 * m + 1] = z; m++;
    }
    while (m > 1 && fabs(xz[0] - xz[2 * (m - 1)]) < EPS && fabs(xz[1] - xz[2 * (m - 1) + 1]) < EPS) m--;
    if (m < 3) { free(xz); return G3D_WLDEDIT_TOO_SMALL; }
    for (int i = 0; i < m; i++)
        for (int j = i + 1; j < m; j++) {
            if (j == i + 1 || (i == 0 && j == m - 1)) continue;   /* neighbours share a corner */
            int i2 = (i + 1) % m, j2 = (j + 1) % m;
            if (segs_meet(xz[2 * i], xz[2 * i + 1], xz[2 * i2], xz[2 * i2 + 1], xz[2 * j], xz[2 * j + 1], xz[2 * j2], xz[2 * j2 + 1])) {
                free(xz); return G3D_WLDEDIT_SELF_CROSS;
            }
        }
    double area = poly_area(xz, m);
    if (fabs(area) < EPS * EPS) { free(xz); return G3D_WLDEDIT_TOO_SMALL; }
    /* what is there now (before anything changes) */
    G3DWldPlan *plan = g3d_wld_plan(map, layer);

    /* the points of the outline: its corners, the vertices that lie on it and where it crosses walls */
    int *chain = NULL, nchain = 0, capchain = 0;
    for (int i = 0; i < m; i++) {
        double ax = xz[2 * i], az = xz[2 * i + 1], bx = xz[2 * ((i + 1) % m)], bz = xz[2 * ((i + 1) % m) + 1];
        Cut *cut = NULL; int nc = 0, capc = 0;
#define ADD_CUT(T, X, Z) do { if (nc >= capc) { capc = capc ? capc * 2 : 16; cut = G3D_XREALLOC(cut, (size_t)capc * sizeof(Cut)); } \
                              cut[nc].t = (T); cut[nc].x = (X); cut[nc].z = (Z); nc++; } while (0)
        ADD_CUT(0.0, ax, az);
        for (int v = 0; v < l->nvert; v++) {
            double t, d = seg_dist2(l->vert[v].x, l->vert[v].z, ax, az, bx, bz, &t);
            if (d < EPS * EPS && t > 0 && t < 1) ADD_CUT(t, l->vert[v].x, l->vert[v].z);
        }
        for (int w = 0; w < l->nwall; w++) {               /* the pieces of walls split already, too */
            const G3DWldWall *wa = &l->wall[w];
            if (wa->v0 < 0 || wa->v0 >= l->nvert || wa->v1 < 0 || wa->v1 >= l->nvert) continue;
            double cx = l->vert[wa->v0].x, cz = l->vert[wa->v0].z, dx = l->vert[wa->v1].x, dz = l->vert[wa->v1].z;
            double rx = bx - ax, rz = bz - az, sx = dx - cx, sz = dz - cz, den = rx * sz - rz * sx;
            if (fabs(den) < 1e-12) continue;                    /* parallel: the vertices on it are enough */
            double t = ((cx - ax) * sz - (cz - az) * sx) / den, u = ((cx - ax) * rz - (cz - az) * rx) / den;
            if (t > 0 && t < 1 && u > 0 && u < 1) ADD_CUT(t, ax + t * rx, az + t * rz);
        }
#undef ADD_CUT
        qsort(cut, (size_t)nc, sizeof(Cut), cmp_cut);
        for (int k = 0; k < nc; k++) {
            int v = g3d_wldedit_vertex_at(l, cut[k].x, cut[k].z);
            if (nchain && chain[nchain - 1] == v) continue;
            if (nchain >= capchain) { capchain = capchain ? capchain * 2 : 32; chain = G3D_XREALLOC(chain, (size_t)capchain * sizeof(int)); }
            chain[nchain++] = v;
        }
        free(cut);
    }
    while (nchain > 1 && chain[nchain - 1] == chain[0]) nchain--;

    /* each piece of the outline: the wall already there, or a new one; and what lies on each side of it */
    double side = area > 0 ? 1.0 : -1.0;                        /* inside is to the left when the outline turns that way */
    int nwall1 = l->nwall;
    char *shared = (char *)calloc((size_t)(nwall1 ? nwall1 : 1), 1);
    int *pw = (int *)malloc((size_t)(nchain ? nchain : 1) * sizeof(int));
    int *pin = (int *)malloc((size_t)(nchain ? nchain : 1) * sizeof(int));
    int *pout = (int *)malloc((size_t)(nchain ? nchain : 1) * sizeof(int));
    int *rep = (int *)malloc((size_t)(nchain ? nchain : 1) * sizeof(int)), nrep = 0;
    for (int i = 0; i < nchain; i++) {
        int a = chain[i], b = chain[(i + 1) % nchain];
        pw[i] = -1;
        for (int w = 0; w < l->nwall; w++)
            if ((l->wall[w].v0 == a && l->wall[w].v1 == b) || (l->wall[w].v0 == b && l->wall[w].v1 == a)) { pw[i] = w; break; }
        if (pw[i] >= 0) shared[pw[i]] = 1;
        double ax = l->vert[a].x, az = l->vert[a].z, bx = l->vert[b].x, bz = l->vert[b].z;
        double dx = bx - ax, dz = bz - az, len = hypot(dx, dz);
        double mx = (ax + bx) * 0.5, mz = (az + bz) * 0.5, d = len * 0.25 < 2 * EPS ? len * 0.25 : 2 * EPS;   /* nearer than EPS would have been joined */
        double nx = -dz / len * side, nz = dx / len * side;
        pin[i] = g3d_wld_plan_sector_at(plan, mx + nx * d, mz + nz * d);
        pout[i] = g3d_wld_plan_sector_at(plan, mx - nx * d, mz - nz * d);
        int seen = 0;
        for (int k = 0; k < nrep; k++) if (rep[k] == pin[i]) seen = 1;
        if (!seen) rep[nrep++] = pin[i];
    }
    g3d_wld_plan_free(plan);

    /* the new sector */
    G3DWldSector s;
    if (like) s = *like;
    else {
        int from = -1;
        for (int k = 0; k < nrep && from < 0; k++) if (rep[k] >= 0 && rep[k] < l->nsector) from = rep[k];
        if (from >= 0) s = l->sector[from];
        else { memset(&s, 0, sizeof(s)); s.ceil_h = 3.0f; s.floor_tex = s.ceil_tex = 1; }
    }
    int ns = g3d_wldmap_add_sector(l, &s);

    /* inside the outline, the new sector takes the place of what touched the outline from inside */
    for (int w = 0; w < nwall1; w++) {
        if (shared[w]) continue;
        G3DWldWall *wa = &l->wall[w];
        if (wa->v0 < 0 || wa->v0 >= l->nvert || wa->v1 < 0 || wa->v1 >= l->nvert) continue;
        double mx = (l->vert[wa->v0].x + l->vert[wa->v1].x) * 0.5, mz = (l->vert[wa->v0].z + l->vert[wa->v1].z) * 0.5;
        if (!point_in_poly(xz, m, mx, mz) || poly_dist2(xz, m, mx, mz) < EPS * EPS) continue;
        int f = wa->front, b = wa->back;
        for (int k = 0; k < nrep; k++) {
            if (f == rep[k]) wa->front = ns;
            if (b == rep[k]) wa->back = ns;
        }
    }
    /* the outline */
    G3DWldWall wl;
    if (wall_like) wl = *wall_like;
    else { memset(&wl, 0, sizeof(wl)); wl.top = wl.mid = wl.bot = 1; }
    for (int i = 0; i < nchain; i++) {
        if (pw[i] >= 0) {
            G3DWldWall *wa = &l->wall[pw[i]];
            if (wa->front == pin[i] || wa->back == pin[i]) replace_side(wa, pin[i], ns);
            else if (wa->front < 0) wa->front = ns;
            else if (wa->back < 0) wa->back = ns;
            else wa->back = ns;
            /* a wall with a block or the void on its other side is seen only from the new sector: it takes the
               graphics of the new walls. One between two open sectors is seen from both and keeps its own. */
            int other = wa->front == ns ? wa->back : wa->front;
            if (wall_like && (other < 0 || other >= l->nsector || l->sector[other].ceil_h <= l->sector[other].floor_h)) {
                wa->top = wl.top; wa->mid = wl.mid; wa->bot = wl.bot;
            }
            continue;
        }
        G3DWldWall w = wl;
        w.v0 = chain[i]; w.v1 = chain[(i + 1) % nchain];
        w.front = ns; w.back = pout[i];
        g3d_wldmap_add_wall(l, &w);
    }
    free(shared); free(pw); free(pin); free(pout); free(rep); free(chain); free(xz);

    int *sm = (int *)malloc((size_t)l->nsector * sizeof(int));
    tidy(l, sm, NULL);
    int r = sm[ns];
    free(sm);
    resync(map, layer, &r);
    return r >= 0 ? r : G3D_WLDEDIT_TOO_SMALL;
}

/* ---- moving a vertex ---- */
int g3d_wldedit_move_vertex(G3DWldMap *map, int layer, int v, double x, double z) {
    if (!map || layer < 0 || layer >= map->nlayer) return G3D_WLDEDIT_BAD_ARGS;
    G3DWldLayer *l = &map->layer[layer];
    if (v < 0 || v >= l->nvert || !isfinite(x) || !isfinite(z)) return G3D_WLDEDIT_BAD_ARGS;
    int u = g3d_wldedit_find_vertex(l, x, z, EPS);
    if (u == v) u = -1;
    if (u >= 0) { x = l->vert[u].x; z = l->vert[u].z; }
    /* where every wall would go: walls of v end at (x, z); those of v and u together are one point */
    int target = u >= 0 ? u : v;
    for (int i = 0; i < l->nwall; i++) {
        const G3DWldWall *a = &l->wall[i];
        int a0 = a->v0 == v ? target : a->v0, a1 = a->v1 == v ? target : a->v1;
        if (a->v0 != v && a->v1 != v) continue;
        if (a0 == a1) continue;                                 /* the wall between v and u: it goes */
        double ax = a0 == target ? x : l->vert[a0].x, az = a0 == target ? z : l->vert[a0].z;
        double bx = a1 == target ? x : l->vert[a1].x, bz = a1 == target ? z : l->vert[a1].z;
        for (int j = 0; j < l->nwall; j++) {
            if (j == i) continue;
            const G3DWldWall *b = &l->wall[j];
            int b0 = b->v0 == v ? target : b->v0, b1 = b->v1 == v ? target : b->v1;
            if (b0 == b1) continue;
            if ((b0 == a0 && b1 == a1) || (b0 == a1 && b1 == a0)) continue;   /* the same wall twice: tidy joins them */
            double cx = b0 == target ? x : l->vert[b0].x, cz = b0 == target ? z : l->vert[b0].z;
            double dx = b1 == target ? x : l->vert[b1].x, dz = b1 == target ? z : l->vert[b1].z;
            int common = (b0 == a0 || b0 == a1 || b1 == a0 || b1 == a1);
            if (common) {
                /* sharing a corner they may only meet there: not lie along each other */
                int sh = (b0 == a0 || b0 == a1) ? b0 : b1, ot = sh == b0 ? b1 : b0;
                int ao = sh == a0 ? a1 : a0;
                double ox = ot == target ? x : l->vert[ot].x, oz = ot == target ? z : l->vert[ot].z;
                double px = ao == target ? x : l->vert[ao].x, pz = ao == target ? z : l->vert[ao].z;
                if (seg_dist2(ox, oz, ax, az, bx, bz, NULL) < EPS * EPS || seg_dist2(px, pz, cx, cz, dx, dz, NULL) < EPS * EPS)
                    return G3D_WLDEDIT_CROSSES;
                continue;
            }
            if (segs_meet(ax, az, bx, bz, cx, cz, dx, dz)) return G3D_WLDEDIT_CROSSES;
        }
    }
    /* a loose vertex dropped on a wall would split it: not allowed either (draw through it instead) */
    for (int j = 0; j < l->nwall && u < 0; j++) {
        const G3DWldWall *b = &l->wall[j];
        if (b->v0 == v || b->v1 == v) continue;
        if (seg_dist2(x, z, l->vert[b->v0].x, l->vert[b->v0].z, l->vert[b->v1].x, l->vert[b->v1].z, NULL) < EPS * EPS)
            return G3D_WLDEDIT_CROSSES;
    }
    l->vert[v].x = x; l->vert[v].z = z;
    if (u >= 0) {
        for (int i = 0; i < l->nwall; i++) {
            if (l->wall[i].v0 == v) l->wall[i].v0 = u;
            if (l->wall[i].v1 == v) l->wall[i].v1 = u;
        }
        tidy(l, NULL, NULL);
    }
    resync(map, layer, NULL);
    l = &map->layer[layer];
    return g3d_wldedit_find_vertex(l, x, z, EPS);
}

/* ---- sectors ---- */
int g3d_wldedit_delete_sector(G3DWldMap *map, int layer, int s) {
    if (!map || layer < 0 || layer >= map->nlayer) return G3D_WLDEDIT_BAD_ARGS;
    G3DWldLayer *l = &map->layer[layer];
    if (s < 0 || s >= l->nsector) return G3D_WLDEDIT_BAD_ARGS;
    for (int i = 0; i < l->nwall; i++) {
        if (l->wall[i].front == s) l->wall[i].front = -1;
        if (l->wall[i].back == s) l->wall[i].back = -1;
    }
    /* tidy takes away its walls with nothing on either side, and then the sector, which has no walls left */
    int *sm = (int *)malloc((size_t)l->nsector * sizeof(int));
    tidy(l, sm, NULL);
    free(sm);
    resync(map, layer, NULL);
    return 0;
}

int g3d_wldedit_merge_sector(G3DWldMap *map, int layer, int s, int into) {
    if (!map || layer < 0 || layer >= map->nlayer) return G3D_WLDEDIT_BAD_ARGS;
    G3DWldLayer *l = &map->layer[layer];
    if (s < 0 || s >= l->nsector || into < 0 || into >= l->nsector || s == into) return G3D_WLDEDIT_BAD_ARGS;
    for (int i = 0; i < l->nwall; i++) {
        if (l->wall[i].front == s) l->wall[i].front = into;
        if (l->wall[i].back == s) l->wall[i].back = into;
    }
    int *sm = (int *)malloc((size_t)l->nsector * sizeof(int));
    tidy(l, sm, NULL);
    int r = sm[into];
    free(sm);
    resync(map, layer, &r);
    return r;
}

/* ---- layers ---- */
static void *dup_array(const void *p, int n, size_t size) {
    if (!p || n <= 0) return NULL;
    void *q = malloc((size_t)n * size);
    memcpy(q, p, (size_t)n * size);
    return q;
}

int g3d_wldedit_copy_layer(G3DWldMap *map, int from, const char *name, float elevation) {
    if (!map || from < 0 || from >= map->nlayer || !isfinite(elevation)) return G3D_WLDEDIT_BAD_ARGS;
    int idx = map->nlayer;
    g3d_wldmap_add_layer(map, name, elevation);               /* may move the array: take the pointers afterwards */
    const G3DWldLayer *src = &map->layer[from];
    G3DWldLayer *dst = &map->layer[idx];
    dst->vert = (G3DWldVertex *)dup_array(src->vert, src->nvert, sizeof(G3DWldVertex)); dst->nvert = dst->capvert = dst->vert ? src->nvert : 0;
    dst->wall = (G3DWldWall *)dup_array(src->wall, src->nwall, sizeof(G3DWldWall));     dst->nwall = dst->capwall = dst->wall ? src->nwall : 0;
    dst->sector = (G3DWldSector *)dup_array(src->sector, src->nsector, sizeof(G3DWldSector)); dst->nsector = dst->capsector = dst->sector ? src->nsector : 0;
    dst->flag = (G3DWldFlag *)dup_array(src->flag, src->nflag, sizeof(G3DWldFlag));     dst->nflag = dst->capflag = dst->flag ? src->nflag : 0;
    dst->obj = (G3DWldObject *)dup_array(src->obj, src->nobj, sizeof(G3DWldObject));   dst->nobj = dst->capobj = dst->obj ? src->nobj : 0;
    return idx;
}

int g3d_wldedit_remove_layer(G3DWldMap *map, int layer) {
    if (!map || layer < 0 || layer >= map->nlayer) return G3D_WLDEDIT_BAD_ARGS;
    G3DWldLayer *l = &map->layer[layer];
    free(l->vert); free(l->wall); free(l->sector); free(l->flag); free(l->obj);
    memmove(&map->layer[layer], &map->layer[layer + 1], (size_t)(map->nlayer - layer - 1) * sizeof(G3DWldLayer));
    map->nlayer--;
    return 0;
}

int g3d_wldedit_move_layer(G3DWldMap *map, int layer, int to) {
    if (!map || layer < 0 || layer >= map->nlayer || to < 0 || to >= map->nlayer) return G3D_WLDEDIT_BAD_ARGS;
    G3DWldLayer t = map->layer[layer];
    if (to < layer) memmove(&map->layer[to + 1], &map->layer[to], (size_t)(layer - to) * sizeof(G3DWldLayer));
    else memmove(&map->layer[layer], &map->layer[layer + 1], (size_t)(to - layer) * sizeof(G3DWldLayer));
    map->layer[to] = t;
    return 0;
}

/* ---- tools that build several pieces at once ---- */
/* the layer whose elevation is the next one up (dir 1) or down (dir -1) from layer's; -1 = none */
static int layer_next(const G3DWldMap *m, int layer, int dir) {
    int best = -1; float e = m->layer[layer].elevation;
    for (int i = 0; i < m->nlayer; i++) {
        float d = (m->layer[i].elevation - e) * (float)dir;
        if (i == layer || d <= 1e-4f) continue;
        if (best < 0 || (m->layer[i].elevation - m->layer[best].elevation) * (float)dir < 0) best = i;
    }
    return best;
}

/* the sector of layer at (x, z) as the builder sees it; -1 = none */
static int sector_at(const G3DWldMap *m, int layer, double x, double z) {
    G3DWldPlan *p = g3d_wld_plan(m, layer);
    int s = p ? g3d_wld_plan_sector_at(p, x, z) : -1;
    g3d_wld_plan_free(p);
    return s;
}

/* the work is done on a copy; this puts it in place of the map (which keeps its address) */
static void commit(G3DWldMap *map, G3DWldMap *c) {
    G3DWldMap t = *map; *map = *c; *c = t;
    g3d_wldmap_free(c);
}

static void rect_xz(double *xz, double x0, double z0, double x1, double z1) {
    xz[0] = x0; xz[1] = z0; xz[2] = x1; xz[3] = z0; xz[4] = x1; xz[5] = z1; xz[6] = x0; xz[7] = z1;
}

#define WLD_MAX_RISER 0.35

int g3d_wldedit_stair(G3DWldMap *map, int layer, double x0, double z0, double x1, double z1, int dir,
                      const G3DWldSector *like, const G3DWldWall *wall_like) {
    if (!map || layer < 0 || layer >= map->nlayer || dir < 0 || dir > 3) return G3D_WLDEDIT_BAD_ARGS;
    if (!isfinite(x0) || !isfinite(z0) || !isfinite(x1) || !isfinite(z1)) return G3D_WLDEDIT_BAD_ARGS;
    if (x0 > x1) { double t = x0; x0 = x1; x1 = t; }
    if (z0 > z1) { double t = z0; z0 = z1; z1 = t; }
    int up = layer_next(map, layer, 1);
    if (up < 0) return G3D_WLDEDIT_NO_LAYER;
    double rise_all = map->layer[up].elevation - map->layer[layer].elevation;
    int risers = (int)ceil(rise_all / WLD_MAX_RISER - 1e-9), steps = risers - 1;
    double len = dir <= G3D_WLDEDIT_UP_NZ ? z1 - z0 : x1 - x0;
    if (steps < 1 || len / steps < 0.15 || (dir <= G3D_WLDEDIT_UP_NZ ? x1 - x0 : z1 - z0) < 0.3) return G3D_WLDEDIT_TOO_SMALL;
    G3DWldSector base;
    int s0 = like ? -1 : sector_at(map, layer, (x0 + x1) / 2, (z0 + z1) / 2);
    if (like) base = *like;
    else if (s0 >= 0) base = map->layer[layer].sector[s0];
    else { memset(&base, 0, sizeof(base)); base.ceil_h = 3.0f; base.floor_tex = 1; }
    G3DWldMap *c = g3d_wldmap_copy(map);
    if (!c) return G3D_WLDEDIT_BAD_ARGS;
    double rise = rise_all / risers, run = len / steps, xz[8];
    for (int k = 1; k <= steps; k++) {
        double a = run * (k - 1), b = run * k;
        switch (dir) {
            case G3D_WLDEDIT_UP_PZ: rect_xz(xz, x0, z0 + a, x1, z0 + b); break;
            case G3D_WLDEDIT_UP_NZ: rect_xz(xz, x0, z1 - b, x1, z1 - a); break;
            case G3D_WLDEDIT_UP_PX: rect_xz(xz, x0 + a, z0, x0 + b, z1); break;
            default:                rect_xz(xz, x1 - b, z0, x1 - a, z1); break;
        }
        G3DWldSector st = base;
        st.floor_h = (float)(base.floor_h + rise * k);
        st.ceil_tex = 0;                                        /* open: the hole of the layer above */
        if (st.ceil_h < st.floor_h + 0.5f) st.ceil_h = st.floor_h + 0.5f;
        st.slab = base.slab > 0 ? (float)(rise * k) + base.slab : 0.0f;   /* on an upper floor: solid down to the slab */
        int r = g3d_wldedit_draw_sector(c, layer, xz, 4, &st, wall_like);
        if (r < 0) { g3d_wldmap_free(c); return r; }
    }
    /* the hole above: what is there, without floor */
    G3DWldSector h;
    int su = sector_at(c, up, (x0 + x1) / 2, (z0 + z1) / 2);
    if (su >= 0) h = c->layer[up].sector[su];
    else { memset(&h, 0, sizeof(h)); h.ceil_h = base.ceil_h; h.ceil_tex = base.ceil_tex; }
    h.floor_tex = 0; h.slab = 0; h.floor_h = 0;
    rect_xz(xz, x0, z0, x1, z1);
    int r = g3d_wldedit_draw_sector(c, up, xz, 4, &h, wall_like);
    if (r < 0) { g3d_wldmap_free(c); return r; }
    commit(map, c);
    return steps;
}

/* the walls of sector `sec` of layer l: those whose other side is not `except` (-2: all) get graphic code */
static void paint_sector_walls(G3DWldLayer *l, int sec, int except_solid, int code) {
    if (sec < 0 || !code) return;
    for (int i = 0; i < l->nwall; i++) {
        G3DWldWall *w = &l->wall[i];
        if (w->front != sec && w->back != sec) continue;
        int other = w->front == sec ? w->back : w->front;
        if (except_solid && other >= 0 && other < l->nsector && l->sector[other].ceil_h <= l->sector[other].floor_h) continue;
        w->top = w->mid = w->bot = code;
    }
}

#define WLD_LIFT_WALL 0.2      /* thickness of the walls of the shaft */
#define WLD_LIFT_DOOR_W 1.0    /* width of the landing doors */
#define WLD_LIFT_DOOR_H 2.1
#define WLD_LIFT_CABIN_H 2.5

int g3d_wldedit_lift(G3DWldMap *map, int layer, int top, double x0, double z0, double x1, double z1, int side, int tag,
                     const int tex[4], const G3DWldWall *wall_like) {
    if (!map || layer < 0 || layer >= map->nlayer || side < 0 || side > 3 || !wall_like) return G3D_WLDEDIT_BAD_ARGS;
    if (!isfinite(x0) || !isfinite(z0) || !isfinite(x1) || !isfinite(z1)) return G3D_WLDEDIT_BAD_ARGS;
    if (x0 > x1) { double t = x0; x0 = x1; x1 = t; }
    if (z0 > z1) { double t = z0; z0 = z1; z1 = t; }
    double along = side <= 1 ? x1 - x0 : z1 - z0;
    if (x1 - x0 < 1.0 || z1 - z0 < 1.0 || along < WLD_LIFT_DOOR_W + 0.1) return G3D_WLDEDIT_TOO_SMALL;
    float e0 = map->layer[layer].elevation;
    if (top < 0) {                                              /* up to the highest layer */
        top = layer;
        for (int i = 0; i < map->nlayer; i++) if (map->layer[i].elevation > map->layer[top].elevation) top = i;
    }
    if (top >= map->nlayer || map->layer[top].elevation < e0 + 1.5f) return G3D_WLDEDIT_NO_LAYER;
    float e1 = map->layer[top].elevation;
    int wall = wall_like->mid ? wall_like->mid : (wall_like->bot ? wall_like->bot : wall_like->top);
    int t_floor = tex && tex[0] ? tex[0] : wall, t_ceil = tex && tex[1] ? tex[1] : wall;
    int t_wall = tex && tex[2] ? tex[2] : wall, t_door = tex && tex[3] ? tex[3] : wall;
    G3DWldMap *c = g3d_wldmap_copy(map);
    if (!c) return G3D_WLDEDIT_BAD_ARGS;
    double T = WLD_LIFT_WALL, W = WLD_LIFT_DOOR_W, xz[8];
    double mid = side <= 1 ? (x0 + x1) / 2 : (z0 + z1) / 2, d0 = mid - W / 2, d1 = mid + W / 2;
    /* the ring of walls and the doorway, in the side of the door */
    double ring[4][4] = { { x0 - T, z0 - T, x1 + T, z0 }, { x0 - T, z1, x1 + T, z1 + T }, { x0 - T, z0, x0, z1 }, { x1, z0, x1 + T, z1 } };
    for (int li = 0; li < c->nlayer; li++) {
        float e = c->layer[li].elevation;
        if (e < e0 - 1e-4f || e > e1 + 1e-4f) continue;
        int bottom = li == layer;
        /* what the room has there: its ceiling and its slab */
        int sr = sector_at(c, li, side == 0 ? mid : (side == 1 ? mid : (side == 2 ? x0 - T - 0.3 : x1 + T + 0.3)),
                           side <= 1 ? (side == 0 ? z0 - T - 0.3 : z1 + T + 0.3) : mid);
        G3DWldSector room;
        if (sr >= 0) room = c->layer[li].sector[sr];
        else { memset(&room, 0, sizeof(room)); room.ceil_h = 3.0f; room.floor_tex = t_floor; room.ceil_tex = t_ceil; }
        float hgt = room.ceil_h > room.floor_h + 2.2f ? room.ceil_h : 3.0f;
        G3DWldSector block; memset(&block, 0, sizeof(block));
        block.floor_h = block.ceil_h = hgt; block.floor_tex = wall; block.slab = hgt + (room.slab > 0 ? room.slab : 0); block.slab_tex = wall;
        for (int k = 0; k < 4; k++) {
            double *b = ring[k];
            if (k == side) {                                    /* two pieces, the doorway between */
                if (side <= 1) {
                    rect_xz(xz, b[0], b[1], d0, b[3]); int r = g3d_wldedit_draw_sector(c, li, xz, 4, &block, wall_like); if (r < 0) goto fail;
                    rect_xz(xz, d1, b[1], b[2], b[3]); r = g3d_wldedit_draw_sector(c, li, xz, 4, &block, wall_like); if (r < 0) goto fail;
                } else {
                    rect_xz(xz, b[0], b[1], b[2], d0); int r = g3d_wldedit_draw_sector(c, li, xz, 4, &block, wall_like); if (r < 0) goto fail;
                    rect_xz(xz, b[0], d1, b[2], b[3]); r = g3d_wldedit_draw_sector(c, li, xz, 4, &block, wall_like); if (r < 0) goto fail;
                }
            } else {
                rect_xz(xz, b[0], b[1], b[2], b[3]);
                int r = g3d_wldedit_draw_sector(c, li, xz, 4, &block, wall_like); if (r < 0) goto fail;
            }
        }
        /* the landing door */
        G3DWldSector door; memset(&door, 0, sizeof(door));
        door.floor_h = room.floor_h; door.ceil_h = room.floor_h + WLD_LIFT_DOOR_H; door.floor_tex = room.floor_tex ? room.floor_tex : t_floor;
        door.ceil_tex = t_door; door.slab = room.slab; door.slab_tex = room.slab_tex; door.tag = tag; door.move = G3D_WLD_MOVE_SLIDE;   /* two leaves from the middle, as in a real lift */
        double *b = ring[side];
        if (side <= 1) rect_xz(xz, d0, b[1], d1, b[3]); else rect_xz(xz, b[0], d0, b[2], d1);
        double dcx = side <= 1 ? mid : (b[0] + b[2]) / 2, dcz = side <= 1 ? (b[1] + b[3]) / 2 : mid;
        if (g3d_wldedit_draw_sector(c, li, xz, 4, &door, wall_like) < 0) goto fail;
        /* the shaft: the cabin at the bottom, a hole above */
        G3DWldSector sh; memset(&sh, 0, sizeof(sh));
        if (bottom) {
            sh.floor_h = room.floor_h; sh.ceil_h = room.floor_h + WLD_LIFT_CABIN_H; sh.floor_tex = t_floor; sh.ceil_tex = t_ceil;
            sh.tag = tag; sh.move = G3D_WLD_MOVE_CABIN; sh.move_to = e1 - e0 + room.floor_h;
        } else { sh.floor_h = 0; sh.ceil_h = hgt; }
        rect_xz(xz, x0, z0, x1, z1);
        if (g3d_wldedit_draw_sector(c, li, xz, 4, &sh, wall_like) < 0) goto fail;
        /* graphics: the cabin inside, the landing door on the side of the room */
        G3DWldLayer *L = &c->layer[li];
        if (bottom) paint_sector_walls(L, sector_at(c, li, (x0 + x1) / 2, (z0 + z1) / 2), 0, t_wall);
        int sd = sector_at(c, li, dcx, dcz);
        int ss = sector_at(c, li, (x0 + x1) / 2, (z0 + z1) / 2);
        if (sd >= 0)
            for (int i = 0; i < L->nwall; i++) {
                G3DWldWall *w = &L->wall[i];
                if (w->front != sd && w->back != sd) continue;
                int other = w->front == sd ? w->back : w->front;
                if (other == ss || (other >= 0 && other < L->nsector && L->sector[other].ceil_h <= L->sector[other].floor_h)) continue;
                w->top = w->mid = w->bot = t_door;              /* its face, seen from the room */
            }
    }
    commit(map, c);
    return 0;
fail:
    g3d_wldmap_free(c);
    return G3D_WLDEDIT_CROSSES;
}

int g3d_wldedit_hole(G3DWldMap *map, int layer, const double *xz, int n, const G3DWldWall *wall_like) {
    if (!map || layer < 0 || layer >= map->nlayer || !xz || n < 3) return G3D_WLDEDIT_BAD_ARGS;
    double cx = 0, cz = 0;
    for (int i = 0; i < n; i++) { cx += xz[2 * i]; cz += xz[2 * i + 1]; }
    cx /= n; cz /= n;
    G3DWldMap *c = g3d_wldmap_copy(map);
    if (!c) return G3D_WLDEDIT_BAD_ARGS;
    G3DWldSector h;
    int s = sector_at(c, layer, cx, cz);
    if (s >= 0) h = c->layer[layer].sector[s];
    else { memset(&h, 0, sizeof(h)); h.ceil_h = 3.0f; }
    h.floor_tex = 0; h.slab = 0;
    int r = g3d_wldedit_draw_sector(c, layer, xz, n, &h, wall_like);
    if (r < 0) { g3d_wldmap_free(c); return r; }
    int dn = layer_next(c, layer, -1);
    if (dn >= 0) {                                              /* below: the same room, open upwards */
        int sd = sector_at(c, dn, cx, cz);
        if (sd >= 0 && c->layer[dn].sector[sd].ceil_h > c->layer[dn].sector[sd].floor_h) {
            G3DWldSector o = c->layer[dn].sector[sd];
            o.ceil_tex = 0;
            r = g3d_wldedit_draw_sector(c, dn, xz, n, &o, wall_like);
            if (r < 0) { g3d_wldmap_free(c); return r; }
        }
    }
    commit(map, c);
    return 0;
}
