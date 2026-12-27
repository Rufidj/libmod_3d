/*
 * libmod_3d_wld.c - DIV Games Studio 2 "mode 8" maps (.wld) as a 3D level. See libmod_3d_wld.h.
 *
 * File layout (little endian):
 *   "wld\x1a\x0d\x0a\x01\x00", int32 size of the EDITOR block, editor block (the editor's own copy of
 *   the map; it can be left half processed after a save, so it is not used), then the COMPILED block the
 *   DIV runtime renders, with natural C alignment:
 *     header  "DAT\0", int16 points, regions, walls, flags
 *     point   uint32 type, int32 x, y, int16 path, link                                   (16 bytes)
 *     region  uint32 type, int16 floor, ceil, below, above, int32 floor_tex, ceil_tex,
 *             char eff[9], int16 fade, tag                                                (36 bytes)
 *     wall    uint32 type, int16 p1, p2, front, back, int32 top_tex, mid_tex, bot_tex,
 *             char eff[9], int16 fade, tex_x, tex_y, mass, tag                            (44 bytes)
 *     flag    int32 x, y, number                                                         (12 bytes)
 *     general char title[24], palette[9], int32 scr_tex, back_tex, char back_eff[9], ... (68 bytes)
 *   The compiled block stores y flipped (FIN_GRID - y); flags are stored as in the editor.
 *
 * How the level is rebuilt: the walls form a planar graph. Each face of that graph is a piece of floor
 * that belongs to one region (the region every wall around it names as its front or back), with holes
 * where other regions sit inside it (pillars, pits, platforms). Floors and ceilings are the faces,
 * triangulated with ear clipping; on each wall the heights of the two sides give the wall pieces (a solid
 * wall against the void, the step between two floors, the lintel between two ceilings).
 */
#include "libmod_3d_wld.h"
#include "libmod_3d_log.h"
#include "libmod_3d_mem.h"
#include "libmod_3d_handle.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_light.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define WLD_FIN_GRID (32768 - 2560)

/* ---- little readers ------------------------------------------------------ */
static int rd16(const unsigned char *b) { return (int16_t)(b[0] | (b[1] << 8)); }
static int rd32(const unsigned char *b) { return (int32_t)((uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24)); }

/* ---- the map ------------------------------------------------------------- */
typedef struct { double x, y; } WPt;
typedef struct { int floor_h, ceil_h, floor_tex, ceil_tex; } WRegion;
typedef struct { int a, b; int reg[4]; int nreg; int top, mid, bot; int tex_x, tex_y; } WEdge;
typedef struct { int x, y, number; } WFlag;

/* a face: one outer loop and its holes, as lists of half-edges */
typedef struct { int first, count; double area; int comp; int face; int hole_of; } WLoop;
typedef struct { int outer; int *holes; int nholes; int region; } WFace;

typedef struct {
    WPt *pt; int npt;
    WRegion *reg; int nreg;
    WEdge *edge; int nedge;
    WFlag *flag; int nflag;
    int *loop_he; int nloop_he;      /* half-edges of all loops, loop after loop */
    WLoop *loop; int nloop;
    WFace *face; int nface;
    int *he_face;                    /* face on the side of each half-edge (-1 = void) */
    int face_side;                   /* +1: the face of a half-edge lies to its left (in map x,y); -1: to its right */
    int sky;
    float scale;
    float *light; int nlight, caplight;  /* lights of the covered regions: x, y, z, range (world units) */
} WMap;

static WMap g_last;                  /* the last loaded map, for the queries */

static void wmap_free(WMap *m) {
    free(m->pt); free(m->reg); free(m->edge); free(m->flag); free(m->loop_he); free(m->loop);
    for (int i = 0; i < m->nface; i++) free(m->face[i].holes);
    free(m->face); free(m->he_face); free(m->light);
    memset(m, 0, sizeof(*m));
}

/* half-edge h: edge h>>1, (h&1)==0 goes a->b, 1 goes b->a */
static int he_org(const WMap *m, int h) { const WEdge *e = &m->edge[h >> 1]; return (h & 1) ? e->b : e->a; }
static int he_dst(const WMap *m, int h) { const WEdge *e = &m->edge[h >> 1]; return (h & 1) ? e->a : e->b; }

static double loop_area(const WMap *m, int first, int count) {
    double s = 0;
    for (int i = 0; i < count; i++) {
        const WPt *p = &m->pt[he_org(m, m->loop_he[first + i])], *q = &m->pt[he_dst(m, m->loop_he[first + i])];
        s += p->x * q->y - q->x * p->y;
    }
    return s * 0.5;
}

static int point_in_loop(const WMap *m, const WLoop *l, double x, double y) {
    int in = 0;
    for (int i = 0; i < l->count; i++) {
        const WPt *p = &m->pt[he_org(m, m->loop_he[l->first + i])], *q = &m->pt[he_dst(m, m->loop_he[l->first + i])];
        if ((p->y > y) != (q->y > y) && x < (q->x - p->x) * (y - p->y) / (q->y - p->y) + p->x) in = !in;
    }
    return in;
}

/* ============================================================================
   Ear clipping with holes (the well known "earcut" method: holes are joined to the outer loop by a
   bridge, then ears are cut; when no ear is left the polygon is cleaned, its local self-crossings cured
   and, as a last resort, split in two along a valid diagonal).
   ============================================================================ */
typedef struct ENode { int i; double x, y; struct ENode *prev, *next; int steiner; } ENode;
typedef struct { ENode *pool; int n, cap; int *tri; int ntri, captri; } ECut;

static ENode *e_new(ECut *c, int i, double x, double y) {
    if (c->n >= c->cap) return NULL;
    ENode *p = &c->pool[c->n++];
    p->i = i; p->x = x; p->y = y; p->prev = p->next = NULL; p->steiner = 0;
    return p;
}
static ENode *e_insert(ECut *c, int i, double x, double y, ENode *last) {
    ENode *p = e_new(c, i, x, y);
    if (!p) return last;
    if (!last) { p->prev = p->next = p; }
    else { p->next = last->next; p->prev = last; last->next->prev = p; last->next = p; }
    return p;
}
static void e_remove(ENode *p) { p->next->prev = p->prev; p->prev->next = p->next; }
static double e_area(const ENode *p, const ENode *q, const ENode *r) { return (q->y - p->y) * (r->x - q->x) - (q->x - p->x) * (r->y - q->y); }
static int e_equals(const ENode *a, const ENode *b) { return a->x == b->x && a->y == b->y; }
static void e_push(ECut *c, int a, int b, int d) {
    if (c->ntri + 3 > c->captri) { c->captri = c->captri ? c->captri * 2 : 96; c->tri = G3D_XREALLOC(c->tri, (size_t)c->captri * sizeof(int)); }
    c->tri[c->ntri++] = a; c->tri[c->ntri++] = b; c->tri[c->ntri++] = d;
}
static int e_in_tri(double ax, double ay, double bx, double by, double cx, double cy, double px, double py) {
    return (cx - px) * (ay - py) >= (ax - px) * (cy - py) &&
           (ax - px) * (by - py) >= (bx - px) * (ay - py) &&
           (bx - px) * (cy - py) >= (cx - px) * (by - py);
}
static ENode *e_filter(ENode *start, ENode *end) {
    if (!start) return start;
    if (!end) end = start;
    ENode *p = start; int again;
    do {
        again = 0;
        if (!p->steiner && (e_equals(p, p->next) || e_area(p->prev, p, p->next) == 0)) {
            e_remove(p); p = end = p->prev;
            if (p == p->next) break;
            again = 1;
        } else p = p->next;
    } while (again || p != end);
    return end;
}
static int e_is_ear(ENode *ear) {
    ENode *a = ear->prev, *b = ear, *c = ear->next;
    if (e_area(a, b, c) >= 0) return 0;
    for (ENode *p = c->next; p != a; p = p->next)
        if (!(p->x == a->x && p->y == a->y) && e_in_tri(a->x, a->y, b->x, b->y, c->x, c->y, p->x, p->y) &&
            e_area(p->prev, p, p->next) >= 0) return 0;
    return 1;
}
static int e_sign(double v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }
static int e_on_seg(const ENode *p, const ENode *q, const ENode *r) {
    return q->x <= fmax(p->x, r->x) && q->x >= fmin(p->x, r->x) && q->y <= fmax(p->y, r->y) && q->y >= fmin(p->y, r->y);
}
static int e_intersects(const ENode *p1, const ENode *q1, const ENode *p2, const ENode *q2) {
    int o1 = e_sign(e_area(p1, q1, p2)), o2 = e_sign(e_area(p1, q1, q2));
    int o3 = e_sign(e_area(p2, q2, p1)), o4 = e_sign(e_area(p2, q2, q1));
    if (o1 != o2 && o3 != o4) return 1;
    if (o1 == 0 && e_on_seg(p1, p2, q1)) return 1;
    if (o2 == 0 && e_on_seg(p1, q2, q1)) return 1;
    if (o3 == 0 && e_on_seg(p2, p1, q2)) return 1;
    if (o4 == 0 && e_on_seg(p2, q1, q2)) return 1;
    return 0;
}
static int e_locally_inside(const ENode *a, const ENode *b) {
    return e_area(a->prev, a, a->next) < 0 ? e_area(a, b, a->next) >= 0 && e_area(a, a->prev, b) >= 0
                                           : e_area(a, b, a->prev) < 0 || e_area(a, a->next, b) < 0;
}
static int e_intersects_poly(const ENode *a, const ENode *b) {
    const ENode *p = a;
    do {
        if (p->i != a->i && p->next->i != a->i && p->i != b->i && p->next->i != b->i && e_intersects(p, p->next, a, b)) return 1;
        p = p->next;
    } while (p != a);
    return 0;
}
static int e_middle_inside(const ENode *a, const ENode *b) {
    const ENode *p = a; int in = 0; double px = (a->x + b->x) / 2, py = (a->y + b->y) / 2;
    do {
        if (((p->y > py) != (p->next->y > py)) && p->next->y != p->y &&
            (px < (p->next->x - p->x) * (py - p->y) / (p->next->y - p->y) + p->x)) in = !in;
        p = p->next;
    } while (p != a);
    return in;
}
static int e_valid_diagonal(const ENode *a, const ENode *b) {
    return a->next->i != b->i && a->prev->i != b->i && !e_intersects_poly(a, b) &&
           ((e_locally_inside(a, b) && e_locally_inside(b, a) && e_middle_inside(a, b) &&
             (e_area(a->prev, a, b->prev) != 0 || e_area(a, b->prev, b) != 0)) ||
            (e_equals(a, b) && e_area(a->prev, a, a->next) > 0 && e_area(b->prev, b, b->next) > 0));
}
static ENode *e_split(ECut *c, ENode *a, ENode *b) {
    ENode *a2 = e_new(c, a->i, a->x, a->y), *b2 = e_new(c, b->i, b->x, b->y);
    if (!a2 || !b2) return NULL;
    ENode *an = a->next, *bp = b->prev;
    a->next = b; b->prev = a;
    a2->next = an; an->prev = a2;
    b2->next = a2; a2->prev = b2;
    bp->next = b2; b2->prev = bp;
    return b2;
}
static ENode *e_cure(ECut *c, ENode *start) {
    ENode *p = start;
    do {
        ENode *a = p->prev, *b = p->next->next;
        if (!e_equals(a, b) && e_intersects(a, p, p->next, b) && e_locally_inside(a, b) && e_locally_inside(b, a)) {
            e_push(c, a->i, p->i, b->i);
            e_remove(p); e_remove(p->next);
            p = start = b;
        }
        p = p->next;
    } while (p != start);
    return e_filter(p, NULL);
}
static void e_linked(ECut *c, ENode *ear, int pass, int depth);
static void e_split_cut(ECut *c, ENode *start, int depth) {
    ENode *a = start;
    do {
        for (ENode *b = a->next->next; b != a->prev; b = b->next) {
            if (a->i != b->i && e_valid_diagonal(a, b)) {
                ENode *s = e_split(c, a, b);
                if (!s) return;
                a = e_filter(a, a->next); s = e_filter(s, s->next);
                e_linked(c, a, 0, depth + 1); e_linked(c, s, 0, depth + 1);
                return;
            }
        }
        a = a->next;
    } while (a != start);
}
static void e_linked(ECut *c, ENode *ear, int pass, int depth) {
    if (!ear || depth > 64) return;
    ENode *stop = ear;
    while (ear->prev != ear->next) {
        ENode *prev = ear->prev, *next = ear->next;
        if (e_is_ear(ear)) {
            e_push(c, prev->i, ear->i, next->i);
            e_remove(ear);
            ear = next->next; stop = next->next;
            continue;
        }
        ear = next;
        if (ear == stop) {
            if (pass == 0) e_linked(c, e_filter(ear, NULL), 1, depth);
            else if (pass == 1) e_linked(c, e_cure(c, e_filter(ear, NULL)), 2, depth);
            else e_split_cut(c, ear, depth);
            break;
        }
    }
}
/* the ring of a loop, oriented: outer loops end with negative e_area turns as convex (clockwise in
   earcut's sense), holes the other way */
static ENode *e_ring(ECut *c, const double *xy, const int *ids, int n, int want_cw) {
    double s = 0;
    for (int i = 0, j = n - 1; i < n; j = i++) s += (xy[2 * j] - xy[2 * i]) * (xy[2 * i + 1] + xy[2 * j + 1]);
    ENode *last = NULL;
    if (want_cw == (s > 0)) for (int i = 0; i < n; i++) last = e_insert(c, ids[i], xy[2 * i], xy[2 * i + 1], last);
    else for (int i = n - 1; i >= 0; i--) last = e_insert(c, ids[i], xy[2 * i], xy[2 * i + 1], last);
    if (last && e_equals(last, last->next)) { ENode *nx = last->next; e_remove(last); last = nx; }
    return last;
}
static ENode *e_bridge(ENode *hole, ENode *outer) {
    ENode *p = outer, *m = NULL; double hx = hole->x, hy = hole->y, qx = -INFINITY;
    do {
        if (hy <= p->y && hy >= p->next->y && p->next->y != p->y) {
            double x = p->x + (hy - p->y) * (p->next->x - p->x) / (p->next->y - p->y);
            if (x <= hx && x > qx) { qx = x; m = p->x < p->next->x ? p : p->next; if (x == hx) return m; }
        }
        p = p->next;
    } while (p != outer);
    if (!m) return NULL;
    ENode *stop = m; double mx = m->x, my = m->y, tmin = INFINITY;
    p = m;
    do {
        if (hx >= p->x && p->x >= mx && hx != p->x &&
            e_in_tri(hy < my ? hx : qx, hy, mx, my, hy < my ? qx : hx, hy, p->x, p->y)) {
            double t = fabs(hy - p->y) / (hx - p->x);
            if (e_locally_inside(p, hole) &&
                (t < tmin || (t == tmin && (p->x > m->x || (p->x == m->x &&
                 e_area(m->prev, m, p->prev) < 0 && e_area(p->next, m, m->next) < 0))))) { m = p; tmin = t; }
        }
        p = p->next;
    } while (p != stop);
    return m;
}
static int e_cmp_x(const void *a, const void *b) {
    const ENode *p = *(ENode *const *)a, *q = *(ENode *const *)b;
    return p->x < q->x ? -1 : (p->x > q->x ? 1 : (p->y < q->y ? -1 : (p->y > q->y)));
}
/* rings[0] = outer, rings[1..] = holes; each ring = n points (xy) with their ids. Triangles -> c->tri (ids) */
static void e_cut(ECut *c, double **xy, int **ids, int *n, int nrings) {
    int total = 0; for (int r = 0; r < nrings; r++) total += n[r];
    c->cap = total * 4 + 64; c->n = 0;
    c->pool = (ENode *)malloc((size_t)c->cap * sizeof(ENode));
    ENode *outer = e_ring(c, xy[0], ids[0], n[0], 1);
    if (!outer || outer->next == outer->prev) { free(c->pool); c->pool = NULL; return; }
    if (nrings > 1) {
        ENode **q = (ENode **)malloc((size_t)(nrings - 1) * sizeof(ENode *)); int nq = 0;
        for (int r = 1; r < nrings; r++) {
            ENode *l = e_ring(c, xy[r], ids[r], n[r], 0);
            if (!l) continue;
            if (l == l->next) l->steiner = 1;
            ENode *p = l, *left = l;
            do { if (p->x < left->x || (p->x == left->x && p->y < left->y)) left = p; p = p->next; } while (p != l);
            q[nq++] = left;
        }
        qsort(q, nq, sizeof(ENode *), e_cmp_x);
        for (int i = 0; i < nq; i++) {
            ENode *b = e_bridge(q[i], outer);
            if (!b) continue;
            ENode *br = e_split(c, b, q[i]);
            if (!br) break;
            e_filter(br, br->next);
            outer = e_filter(b, b->next);
        }
        free(q);
    }
    e_linked(c, outer, 0, 0);
    free(c->pool); c->pool = NULL;
}

/* ============================================================================
   Geometry buckets: one per texture
   ============================================================================ */
typedef struct { int code; void *tex; int tw, th; G3DVertex *v; int n, cap; } WBucket;
typedef struct { WBucket *b; int n, cap; g3d_wld_texture_fn fn; void *user; } WOut;

static WBucket *bucket_for(WOut *o, int code) {
    for (int i = 0; i < o->n; i++) if (o->b[i].code == code) return &o->b[i];
    if (o->n >= o->cap) { o->cap = o->cap ? o->cap * 2 : 32; o->b = G3D_XREALLOC(o->b, (size_t)o->cap * sizeof(WBucket)); }
    WBucket *b = &o->b[o->n++];
    memset(b, 0, sizeof(*b));
    b->code = code;
    if (o->fn) b->tex = o->fn(o->user, code, &b->tw, &b->th);
    if (b->tw <= 0) b->tw = 64;
    if (b->th <= 0) b->th = 64;
    return b;
}
static void bucket_vert(WBucket *b, float x, float y, float z, const float n[3], float u, float v) {
    if (b->n >= b->cap) { b->cap = b->cap ? b->cap * 2 : 192; b->v = G3D_XREALLOC(b->v, (size_t)b->cap * sizeof(G3DVertex)); }
    G3DVertex *p = &b->v[b->n++];
    p->position[0] = x; p->position[1] = y; p->position[2] = z;
    p->normal[0] = n[0]; p->normal[1] = n[1]; p->normal[2] = n[2];
    p->texcoord[0] = u; p->texcoord[1] = v;
}
/* a triangle facing n: the corners are put in the order that makes it front facing from that side */
static void bucket_tri(WBucket *b, const float *A, const float *B, const float *C, const float n[3]) {
    float e1[3] = { B[0] - A[0], B[1] - A[1], B[2] - A[2] }, e2[3] = { C[0] - A[0], C[1] - A[1], C[2] - A[2] };
    float cr[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
    const float *P = B, *Q = C;
    if (cr[0] * n[0] + cr[1] * n[1] + cr[2] * n[2] < 0) { P = C; Q = B; }
    bucket_vert(b, A[0], A[1], A[2], n, A[3], A[4]);
    bucket_vert(b, P[0], P[1], P[2], n, P[3], P[4]);
    bucket_vert(b, Q[0], Q[1], Q[2], n, Q[3], Q[4]);
}

/* one piece of wall between heights y0 < y1 (map units) over the half-edge p->q, facing the side given by n2 */
static void wall_piece(WOut *o, const WMap *m, int code, const WPt *p0, const WPt *q0, const double n2[2],
                       double y0, double y1, double vtop, int tex_x, int tex_y, double inset) {
    if (!code || y1 <= y0) return;
    /* inset: moved this many map units towards its own side. The engine draws both faces of every triangle, so two
       walls back to back in the same plane (one for each region) would fight for the same pixels and flicker. */
    WPt pp = { p0->x + n2[0] * inset, p0->y + n2[1] * inset }, qq = { q0->x + n2[0] * inset, q0->y + n2[1] * inset };
    const WPt *p = &pp, *q = &qq;
    WBucket *b = bucket_for(o, code);
    float s = m->scale;
    double len = hypot(q->x - p->x, q->y - p->y);
    /* seen from the face side, p is on the right: u runs from q to p so the texture is not mirrored */
    float u0 = (float)((tex_x + len) / b->tw), u1 = (float)(tex_x / b->tw);
    float vt = (float)((tex_y + vtop - y1) / b->th), vb = (float)((tex_y + vtop - y0) / b->th);
    float n[3] = { (float)n2[0], 0.0f, (float)n2[1] };
    float A[5] = { (float)(p->x * s), (float)(y0 * s), (float)(p->y * s), u0, vb };
    float B[5] = { (float)(q->x * s), (float)(y0 * s), (float)(q->y * s), u1, vb };
    float C[5] = { (float)(q->x * s), (float)(y1 * s), (float)(q->y * s), u1, vt };
    float D[5] = { (float)(p->x * s), (float)(y1 * s), (float)(p->y * s), u0, vt };
    bucket_tri(b, A, B, C, n);
    bucket_tri(b, A, C, D, n);
}

#define WLD_BACK_TO_BACK 0.5   /* map units (about 1 cm) between two walls back to back */

static int pick(int a, int b, int c) { return a ? a : (b ? b : c); }

/* the walls seen from the region of half-edge h (x) towards the other side (y, -1 = void) */
static void wall_side(WOut *o, const WMap *m, int h, int x, int y, double inset) {
    if (x < 0 || x == y) return;
    const WEdge *e = &m->edge[h >> 1];
    const WRegion *rx = &m->reg[x];
    if (rx->ceil_h <= rx->floor_h) return;                      /* a solid region: nothing is seen from it */
    const WPt *p = &m->pt[he_org(m, h)], *q = &m->pt[he_dst(m, h)];
    double dx = q->x - p->x, dy = q->y - p->y, l = hypot(dx, dy);
    if (l <= 0) return;
    double n2[2] = { -dy / l * m->face_side, dx / l * m->face_side };  /* towards the face of h */
    if (y < 0) {
        wall_piece(o, m, pick(e->mid, e->bot, e->top), p, q, n2, rx->floor_h, rx->ceil_h, rx->ceil_h, e->tex_x, e->tex_y, inset);
        return;
    }
    const WRegion *ry = &m->reg[y];
    if (ry->floor_h > rx->floor_h) {                            /* a step up (or the side of a block) */
        double top = ry->floor_h < rx->ceil_h ? ry->floor_h : rx->ceil_h;
        wall_piece(o, m, pick(e->bot, e->mid, e->top), p, q, n2, rx->floor_h, top, top, e->tex_x, e->tex_y, inset);
    }
    if (ry->ceil_h < rx->ceil_h && !(rx->ceil_tex == 0 && ry->ceil_tex == 0)) {   /* a lower ceiling; open sky on both sides: none */
        double bot = ry->ceil_h > rx->floor_h ? ry->ceil_h : rx->floor_h;
        wall_piece(o, m, pick(e->top, e->mid, e->bot), p, q, n2, bot, rx->ceil_h, rx->ceil_h, e->tex_x, e->tex_y, inset);
    }
}

/* ============================================================================
   Parse + planar graph
   ============================================================================ */
static int find_root(int *uf, int i) { while (uf[i] != i) { uf[i] = uf[uf[i]]; i = uf[i]; } return i; }

static int wld_parse(WMap *m, const unsigned char *b, long size) {
    if (size < 12 || memcmp(b, "wld\x1a\x0d\x0a\x01", 7)) { g3d_log(G3D_LOG_ERROR, "wld: not a DIV2 .wld file\n"); return 0; }
    long p = 12 + (long)rd32(b + 8);
    if (p < 12 || p + 12 > size || memcmp(b + p, "DAT", 3)) { g3d_log(G3D_LOG_ERROR, "wld: compiled block not found\n"); return 0; }
    int np = rd16(b + p + 4), nr = rd16(b + p + 6), nw = rd16(b + p + 8), nf = rd16(b + p + 10);
    p += 12;
    if (np < 0 || nr < 0 || nw < 0 || nf < 0 || p + (long)np * 16 + (long)nr * 36 + (long)nw * 44 + (long)nf * 12 + 68 > size) {
        g3d_log(G3D_LOG_ERROR, "wld: truncated file\n"); return 0;
    }
    /* points, merging the ones at the same place */
    int *remap = (int *)malloc((size_t)(np ? np : 1) * sizeof(int));
    m->pt = (WPt *)malloc((size_t)(np ? np : 1) * sizeof(WPt));
    for (int i = 0; i < np; i++, p += 16) {
        double x = rd32(b + p + 4), y = WLD_FIN_GRID - rd32(b + p + 8);
        int k = -1;
        for (int j = 0; j < m->npt; j++) if (m->pt[j].x == x && m->pt[j].y == y) { k = j; break; }
        if (k < 0) { k = m->npt++; m->pt[k].x = x; m->pt[k].y = y; }
        remap[i] = k;
    }
    m->reg = (WRegion *)calloc((size_t)(nr ? nr : 1), sizeof(WRegion)); m->nreg = nr;
    for (int i = 0; i < nr; i++, p += 36) {
        m->reg[i].floor_h = rd16(b + p + 4); m->reg[i].ceil_h = rd16(b + p + 6);
        m->reg[i].floor_tex = rd32(b + p + 12); m->reg[i].ceil_tex = rd32(b + p + 16);
    }
    /* walls -> unique edges (two walls on the same pair of points are one edge with both regions) */
    m->edge = (WEdge *)calloc((size_t)(nw ? nw : 1), sizeof(WEdge));
    for (int i = 0; i < nw; i++, p += 44) {
        int a = rd16(b + p + 4), c = rd16(b + p + 6), fr = rd16(b + p + 8), bk = rd16(b + p + 10);
        if (a < 0 || a >= np || c < 0 || c >= np) continue;
        a = remap[a]; c = remap[c];
        if (a == c) continue;
        int k = -1;
        for (int j = 0; j < m->nedge; j++)
            if ((m->edge[j].a == a && m->edge[j].b == c) || (m->edge[j].a == c && m->edge[j].b == a)) { k = j; break; }
        WEdge *e;
        if (k < 0) { e = &m->edge[m->nedge++]; e->a = a; e->b = c; e->nreg = 0;
                     e->top = rd32(b + p + 12); e->mid = rd32(b + p + 16); e->bot = rd32(b + p + 20);
                     e->tex_x = rd16(b + p + 36); e->tex_y = rd16(b + p + 38); }
        else { e = &m->edge[k];
               if (!e->top) e->top = rd32(b + p + 12);
               if (!e->mid) e->mid = rd32(b + p + 16);
               if (!e->bot) e->bot = rd32(b + p + 20); }
        int rr[2] = { fr, bk };
        for (int t = 0; t < 2; t++) {
            if (rr[t] < 0 || rr[t] >= nr) continue;
            int dup = 0; for (int u = 0; u < e->nreg; u++) if (e->reg[u] == rr[t]) dup = 1;
            if (!dup && e->nreg < 4) e->reg[e->nreg++] = rr[t];
        }
    }
    m->flag = (WFlag *)calloc((size_t)(nf ? nf : 1), sizeof(WFlag)); m->nflag = nf;
    for (int i = 0; i < nf; i++, p += 12) { m->flag[i].x = rd32(b + p); m->flag[i].y = rd32(b + p + 4); m->flag[i].number = rd32(b + p + 8); }
    m->sky = rd32(b + p + 40);
    free(remap);
    return 1;
}

typedef struct { int h; double ang; } WOut_he;
static int cmp_ang(const void *a, const void *b) {
    double x = ((const WOut_he *)a)->ang, y = ((const WOut_he *)b)->ang;
    return x < y ? -1 : (x > y);
}

static void wld_graph(WMap *m) {
    int nh = m->nedge * 2;
    /* outgoing half-edges of each point, sorted by angle */
    int *deg = (int *)calloc((size_t)(m->npt > 0 ? m->npt : 0) + 1, sizeof(int));
    for (int h = 0; h < nh; h++) deg[he_org(m, h) + 1]++;
    for (int i = 0; i < m->npt; i++) deg[i + 1] += deg[i];
    WOut_he *out = (WOut_he *)malloc((size_t)(nh ? nh : 1) * sizeof(WOut_he));
    int *fill = (int *)calloc((size_t)m->npt, sizeof(int));
    for (int h = 0; h < nh; h++) {
        int v = he_org(m, h), w = he_dst(m, h);
        WOut_he *o = &out[deg[v] + fill[v]++];
        o->h = h; o->ang = atan2(m->pt[w].y - m->pt[v].y, m->pt[w].x - m->pt[v].x);
    }
    int *pos = (int *)malloc((size_t)(nh ? nh : 1) * sizeof(int));   /* index of each half-edge in its point's list */
    for (int v = 0; v < m->npt; v++) {
        qsort(out + deg[v], (size_t)(deg[v + 1] - deg[v]), sizeof(WOut_he), cmp_ang);
        for (int k = deg[v]; k < deg[v + 1]; k++) pos[out[k].h] = k;
    }
    /* loops: next(h) = the outgoing half-edge that follows the twin of h around the destination point */
    m->loop_he = (int *)malloc((size_t)(nh ? nh : 1) * sizeof(int));
    m->loop = (WLoop *)malloc((size_t)(nh ? nh : 1) * sizeof(WLoop));
    int *seen = (int *)calloc((size_t)(nh ? nh : 1), sizeof(int));
    int *he_loop = (int *)malloc((size_t)(nh ? nh : 1) * sizeof(int));
    for (int h0 = 0; h0 < nh; h0++) {
        if (seen[h0]) continue;
        WLoop *l = &m->loop[m->nloop];
        l->first = m->nloop_he; l->count = 0;
        int h = h0;
        while (!seen[h]) {
            seen[h] = 1; he_loop[h] = m->nloop;
            m->loop_he[m->nloop_he++] = h; l->count++;
            int v = he_dst(m, h), t = h ^ 1, k = pos[t] - deg[v], d = deg[v + 1] - deg[v];
            h = out[deg[v] + (k + 1) % d].h;
        }
        l->area = loop_area(m, l->first, l->count);
        l->face = -1; l->hole_of = -1;
        m->nloop++;
    }
    /* connected pieces of the drawing */
    int *uf = (int *)malloc((size_t)(m->npt ? m->npt : 1) * sizeof(int));
    for (int i = 0; i < m->npt; i++) uf[i] = i;
    for (int i = 0; i < m->nedge; i++) { int a = find_root(uf, m->edge[i].a), c = find_root(uf, m->edge[i].b); if (a != c) uf[a] = c; }
    for (int i = 0; i < m->nloop; i++) m->loop[i].comp = find_root(uf, he_org(m, m->loop_he[m->loop[i].first]));
    /* the biggest loop is the outside of a piece: its sign is the sign of the "outside" loops */
    double big = 0; int outer_sign = 1;
    for (int i = 0; i < m->nloop; i++) if (fabs(m->loop[i].area) > big) { big = fabs(m->loop[i].area); outer_sign = m->loop[i].area > 0 ? 1 : -1; }
    /* with this "next" rule the face of a loop is on the same side of all its half-edges; bounded faces turn
       against the outside sign, so if they are positive (counter-clockwise in map x,y) the face is on the left */
    m->face_side = -outer_sign;
    m->face = (WFace *)calloc((size_t)(m->nloop ? m->nloop : 1), sizeof(WFace));
    for (int i = 0; i < m->nloop; i++) {
        WLoop *l = &m->loop[i];
        if (l->area * outer_sign >= 0 || fabs(l->area) < 1e-9) continue;   /* outside loops, and spikes */
        WFace *f = &m->face[m->nface]; f->outer = i; f->region = -1;
        l->face = m->nface++;
    }
    /* each outside loop sits inside the smallest bounded loop of another piece that contains it: a hole there */
    for (int i = 0; i < m->nloop; i++) {
        WLoop *l = &m->loop[i];
        if (l->face >= 0) continue;
        const WPt *pt = &m->pt[he_org(m, m->loop_he[l->first])];
        int best = -1; double ba = 0;
        for (int fi = 0; fi < m->nface; fi++) {
            const WLoop *o = &m->loop[m->face[fi].outer];
            if (o->comp == l->comp) continue;
            if (best >= 0 && fabs(o->area) >= ba) continue;
            if (point_in_loop(m, o, pt->x, pt->y)) { best = fi; ba = fabs(o->area); }
        }
        if (best < 0) continue;
        WFace *f = &m->face[best];
        f->holes = G3D_XREALLOC(f->holes, (size_t)(f->nholes + 1) * sizeof(int));
        f->holes[f->nholes++] = i;
        l->hole_of = best;
    }
    /* the region of a face: the one every wall around it names (a vote, in case the map is not clean) */
    int *votes = (int *)calloc((size_t)(m->nreg ? m->nreg : 1), sizeof(int));
    for (int fi = 0; fi < m->nface; fi++) {
        WFace *f = &m->face[fi];
        int best = -1;
        for (int pass = 0; pass < 2; pass++)
            for (int k = -1; k < f->nholes; k++) {
                const WLoop *l = &m->loop[k < 0 ? f->outer : f->holes[k]];
                for (int j = 0; j < l->count; j++) {
                    const WEdge *e = &m->edge[m->loop_he[l->first + j] >> 1];
                    for (int r = 0; r < e->nreg; r++) {
                        if (pass == 0) { votes[e->reg[r]]++; if (best < 0 || votes[e->reg[r]] > votes[best]) best = e->reg[r]; }
                        else votes[e->reg[r]] = 0;
                    }
                }
            }
        f->region = best;
    }
    free(votes);
    m->he_face = (int *)malloc((size_t)(nh ? nh : 1) * sizeof(int));
    for (int h = 0; h < nh; h++) {
        const WLoop *l = &m->loop[he_loop[h]];
        m->he_face[h] = l->face >= 0 ? l->face : l->hole_of;
    }
    free(deg); free(out); free(fill); free(pos); free(seen); free(he_loop); free(uf);
}

static int he_region(const WMap *m, int h) { int f = m->he_face[h]; return f >= 0 ? m->face[f].region : -1; }

/* floor and ceiling of a face */
static int point_in_face(const WMap *m, const WFace *f, double x, double y) {
    if (!point_in_loop(m, &m->loop[f->outer], x, y)) return 0;
    for (int k = 0; k < f->nholes; k++) if (point_in_loop(m, &m->loop[f->holes[k]], x, y)) return 0;
    return 1;
}

#define WLD_MAX_LIGHTS 4096

static void add_light(WMap *m, double x, double y, double z, double range) {
    if (m->nlight >= WLD_MAX_LIGHTS) return;
    if (m->nlight >= m->caplight) { m->caplight = m->caplight ? m->caplight * 2 : 64; m->light = G3D_XREALLOC(m->light, (size_t)m->caplight * 4 * sizeof(float)); }
    float *L = m->light + m->nlight++ * 4;
    L[0] = (float)x; L[1] = (float)y; L[2] = (float)z; L[3] = (float)range;
}

#define WLD_LIGHT_STEP 9.0    /* metres between the lights of a big covered room */

/* the lights of a covered face (a room with a ceiling: the sun does not get in). DIV lit each region by itself;
   here a small room gets one light in the middle, a big one a grid of them, just under the ceiling. */
static void wld_face_lights(WMap *m, const WFace *f, const ECut *c) {
    const WRegion *r = &m->reg[f->region];
    if (!r->ceil_tex) return;                                   /* open to the sky */
    double s = m->scale, hgt = (r->ceil_h - r->floor_h) * s;
    double y = r->ceil_h * s - (hgt * 0.2 < 0.4 ? hgt * 0.2 : 0.4);
    double area = 0, best = -1, bx = 0, bz = 0;
    for (int t = 0; t + 2 < c->ntri; t += 3) {
        const WPt *a = &m->pt[c->tri[t]], *b = &m->pt[c->tri[t + 1]], *d = &m->pt[c->tri[t + 2]];
        double ar = fabs((b->x - a->x) * (d->y - a->y) - (d->x - a->x) * (b->y - a->y)) * 0.5;
        area += ar;
        if (ar > best) { best = ar; bx = (a->x + b->x + d->x) / 3; bz = (a->y + b->y + d->y) / 3; }
    }
    if (best <= 0) return;
    double step = WLD_LIGHT_STEP / s;                           /* in map units */
    int added = 0;
    if (area > step * step * 1.5) {
        const WLoop *o = &m->loop[f->outer];
        double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30;
        for (int j = 0; j < o->count; j++) {
            const WPt *p = &m->pt[he_org(m, m->loop_he[o->first + j])];
            if (p->x < x0) x0 = p->x; if (p->x > x1) x1 = p->x; if (p->y < y0) y0 = p->y; if (p->y > y1) y1 = p->y;
        }
        for (double gy = y0 + step * 0.5; gy < y1; gy += step)
            for (double gx = x0 + step * 0.5; gx < x1; gx += step)
                if (point_in_face(m, f, gx, gy)) { add_light(m, gx * s, y, gy * s, WLD_LIGHT_STEP * 1.25 + hgt * 0.5); added++; }
    }
    if (!added) {
        double rng = sqrt(area) * s * 0.9 + hgt * 0.5;
        add_light(m, bx * s, y, bz * s, rng < 4.0 ? 4.0 : (rng > 20.0 ? 20.0 : rng));
    }
}

static void wld_face_mesh(WOut *o, WMap *m, const WFace *f) {
    if (f->region < 0) return;
    const WRegion *r = &m->reg[f->region];
    if (r->ceil_h <= r->floor_h) return;
    if (!r->floor_tex && !r->ceil_tex) return;
    int nr = 1 + f->nholes;
    double **xy = (double **)malloc((size_t)nr * sizeof(double *));
    int **ids = (int **)malloc((size_t)nr * sizeof(int *)), *n = (int *)malloc((size_t)nr * sizeof(int));
    for (int k = 0; k < nr; k++) {
        const WLoop *l = &m->loop[k == 0 ? f->outer : f->holes[k - 1]];
        xy[k] = (double *)malloc((size_t)l->count * 2 * sizeof(double));
        ids[k] = (int *)malloc((size_t)l->count * sizeof(int));
        n[k] = l->count;
        for (int j = 0; j < l->count; j++) {
            int v = he_org(m, m->loop_he[l->first + j]);
            xy[k][2 * j] = m->pt[v].x; xy[k][2 * j + 1] = m->pt[v].y; ids[k][j] = v;
        }
    }
    ECut c; memset(&c, 0, sizeof(c));
    e_cut(&c, xy, ids, n, nr);
    float s = m->scale;
    for (int pass = 0; pass < 2; pass++) {
        int code = pass == 0 ? r->floor_tex : r->ceil_tex;
        if (!code) continue;
        WBucket *b = bucket_for(o, code);
        double h = pass == 0 ? r->floor_h : r->ceil_h;
        float nn[3] = { 0.0f, pass == 0 ? 1.0f : -1.0f, 0.0f };
        for (int t = 0; t + 2 < c.ntri; t += 3) {
            float V[3][5];
            for (int k = 0; k < 3; k++) {
                const WPt *p = &m->pt[c.tri[t + k]];
                V[k][0] = (float)(p->x * s); V[k][1] = (float)(h * s); V[k][2] = (float)(p->y * s);
                V[k][3] = (float)(p->x / b->tw); V[k][4] = (float)(p->y / b->th);
            }
            bucket_tri(b, V[0], V[1], V[2], nn);
        }
    }
    wld_face_lights(m, f, &c);
    free(c.tri);
    for (int k = 0; k < nr; k++) { free(xy[k]); free(ids[k]); }
    free(xy); free(ids); free(n);
}

/* ============================================================================
   Public
   ============================================================================ */
G3DModel *g3d_wld_load(const char *path, float scale, g3d_wld_texture_fn tex, void *user) {
    if (!path) return NULL;
    if (scale <= 0) scale = 1.0f / 40.0f;   /* DIV characters were 64 units tall: 1.6 m */
    FILE *fp = fopen(path, "rb");
    if (!fp) { g3d_log(G3D_LOG_ERROR, "wld open failed: %s\n", path); return NULL; }
    fseek(fp, 0, SEEK_END); long size = ftell(fp); fseek(fp, 0, SEEK_SET);
    unsigned char *buf = (unsigned char *)malloc((size_t)(size > 0 ? size : 1));
    if (size <= 0 || fread(buf, 1, (size_t)size, fp) != (size_t)size) { fclose(fp); free(buf); g3d_log(G3D_LOG_ERROR, "wld read failed: %s\n", path); return NULL; }
    fclose(fp);

    WMap m; memset(&m, 0, sizeof(m));
    m.scale = scale;
    if (!wld_parse(&m, buf, size)) { free(buf); wmap_free(&m); return NULL; }
    free(buf);
    wld_graph(&m);

    WOut o; memset(&o, 0, sizeof(o)); o.fn = tex; o.user = user;
    for (int fi = 0; fi < m.nface; fi++) wld_face_mesh(&o, &m, &m.face[fi]);
    for (int e = 0; e < m.nedge; e++) {
        int l = he_region(&m, 2 * e), r = he_region(&m, 2 * e + 1);
        if (m.edge[e].nreg == 1) {
            /* DIV keeps it as a solid wall (no region behind) even when another region lies on the other side:
               a full wall, seen from both sides */
            double inset = (l >= 0 && r >= 0) ? WLD_BACK_TO_BACK : 0.0;   /* a face on each side, back to back */
            wall_side(&o, &m, 2 * e, l, -1, inset);
            wall_side(&o, &m, 2 * e + 1, r, -1, inset);
            continue;
        }
        wall_side(&o, &m, 2 * e, l, r, 0.0);
        wall_side(&o, &m, 2 * e + 1, r, l, 0.0);
    }

    int valid = 0;
    for (int i = 0; i < o.n; i++) if (o.b[i].n >= 3) valid++;
    if (!valid) {
        for (int i = 0; i < o.n; i++) free(o.b[i].v);
        free(o.b); wmap_free(&m);
        g3d_log(G3D_LOG_ERROR, "wld has no geometry: %s\n", path);
        return NULL;
    }
    G3DMesh *meshes = (G3DMesh *)calloc((size_t)valid, sizeof(G3DMesh));
    void **textures = (void **)calloc((size_t)valid, sizeof(void *));
    int nout = 0, ntris = 0;
    for (int i = 0; i < o.n; i++) {
        WBucket *b = &o.b[i];
        if (b->n < 3) { free(b->v); continue; }
        uint32_t *idx = (uint32_t *)malloc((size_t)b->n * sizeof(uint32_t));
        for (int k = 0; k < b->n; k++) idx[k] = (uint32_t)k;
        char name[32]; snprintf(name, sizeof(name), "wld_%d", b->code);
        G3DMesh *mesh = g3d_mesh_create(name, b->v, (uint32_t)b->n, idx, (uint32_t)b->n);
        free(idx); free(b->v);
        if (!mesh) continue;
        meshes[nout] = *mesh; g3d_handle_del(mesh); free(mesh);
        g3d_mesh_calculate_bounds(&meshes[nout]);
        g3d_mesh_upload_gpu(&meshes[nout]);
        textures[nout] = b->tex;
        ntris += b->n / 3;
        nout++;
    }
    free(o.b);

    G3DModel *model = (G3DModel *)calloc(1, sizeof(G3DModel));
    g3d_handle_add(G3D_HT_G3DModel, model);
    model->meshes = meshes;
    model->mesh_count = (uint32_t)nout;
    model->mesh_textures = textures;
    model->albedo_texture = textures[0];
    strncpy(model->filepath, path, sizeof(model->filepath) - 1);
    g3d_model_calculate_bounds(model);

    g3d_log(G3D_LOG_INFO, "WLD loaded: %s (%d points, %d regions, %d walls, %d faces, %d textures, %d triangles, %d lights)\n",
            path, m.npt, m.nreg, m.nedge, m.nface, nout, ntris, m.nlight);
    wmap_free(&g_last);
    g_last = m;
    return model;
}

int g3d_wld_flag_count(void) { return g_last.nflag; }
int g3d_wld_sky_code(void) { return g_last.sky; }

/* the face under map point (x, y): the smallest one that contains it and not in one of its holes */
static int wld_face_at(const WMap *m, double x, double y) {
    int best = -1; double ba = 0;
    for (int fi = 0; fi < m->nface; fi++) {
        const WFace *f = &m->face[fi];
        const WLoop *o = &m->loop[f->outer];
        if (f->region < 0 || (best >= 0 && fabs(o->area) >= ba)) continue;
        if (!point_in_loop(m, o, x, y)) continue;
        int in_hole = 0;
        for (int k = 0; k < f->nholes && !in_hole; k++) in_hole = point_in_loop(m, &m->loop[f->holes[k]], x, y);
        if (in_hole) continue;
        best = fi; ba = fabs(o->area);
    }
    return best;
}

int g3d_wld_heights(float x, float z, float *floor_y, float *ceil_y) {
    if (!g_last.nface || g_last.scale <= 0) return 0;
    int f = wld_face_at(&g_last, x / g_last.scale, z / g_last.scale);
    if (f < 0) return 0;
    const WRegion *r = &g_last.reg[g_last.face[f].region];
    if (floor_y) *floor_y = r->floor_h * g_last.scale;
    if (ceil_y) *ceil_y = r->ceil_h * g_last.scale;
    return 1;
}

int g3d_wld_flag(int number, float *x, float *y, float *z) {
    for (int i = 0; i < g_last.nflag; i++) {
        if (g_last.flag[i].number != number) continue;
        float fx = g_last.flag[i].x * g_last.scale, fz = g_last.flag[i].y * g_last.scale, fy = 0;
        g3d_wld_heights(fx, fz, &fy, NULL);
        if (x) *x = fx;
        if (y) *y = fy;
        if (z) *z = fz;
        return 1;
    }
    return 0;
}

/* ---- lights of the covered rooms, added to the frame's lights (clustered grid) ---- */
static float g_wld_light_k = 0.0f;
static float g_wld_light_rgb[3] = { 1.0f, 0.90f, 0.75f };
#define WLD_LIGHT_VIEW 120.0f

void g3d_wld_set_lights(float strength, float r, float g, float b) {
    g_wld_light_k = strength < 0 ? 0 : strength;
    if (r > 0 || g > 0 || b > 0) { g_wld_light_rgb[0] = r; g_wld_light_rgb[1] = g; g_wld_light_rgb[2] = b; }
}
int g3d_wld_light_count(void) { return g_last.nlight; }

void g3d_wld_frame_lights(Vec3 cam) {
    if (g_wld_light_k <= 0.0f) return;
    for (int i = 0; i < g_last.nlight; i++) {
        const float *L = g_last.light + i * 4;
        float dx = L[0] - cam.x, dy = L[1] - cam.y, dz = L[2] - cam.z;
        if (dx * dx + dy * dy + dz * dz > (WLD_LIGHT_VIEW + L[3]) * (WLD_LIGHT_VIEW + L[3])) continue;
        G3DFrameLight *f = g3d_frame_light_add();
        if (!f) return;
        f->type = G3D_LIGHT_TYPE_POINT; f->lid = -1;
        f->pos = vec3_make(L[0], L[1], L[2]); f->dir = vec3_make(0, -1, 0);
        f->col[0] = g_wld_light_rgb[0]; f->col[1] = g_wld_light_rgb[1]; f->col[2] = g_wld_light_rgb[2];
        f->intensity = g_wld_light_k; f->range = L[3]; f->cone = 0.0f;
    }
}
