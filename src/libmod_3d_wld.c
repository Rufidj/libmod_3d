/*
 * libmod_3d_wld.c - .wld maps as a 3D level: DIV Games Studio 2 "mode 8" maps and their successor with layers.
 * See libmod_3d_wld.h. The map in memory and the readers of the files are in libmod_3d_wldmap.c.
 *
 * Each layer is built on its own, at its elevation. Its walls form a planar graph. Each face of that graph is a piece
 * of floor that belongs to one sector (the sector every wall around it names as its front or back), with holes where
 * other sectors sit inside it (pillars, pits, platforms). Floors and ceilings are the faces, triangulated with ear
 * clipping; on each wall the heights of the two sides give the wall pieces (a solid wall against the void, the step
 * between two floors, the lintel between two ceilings). Everything is in metres.
 */
#include "libmod_3d_wld.h"
#include "libmod_3d_wldmap.h"
#include "libmod_3d_log.h"
#include "libmod_3d_mem.h"
#include "libmod_3d_handle.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_light.h"
#include "libmod_3d_physics.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ---- one layer, ready to build -------------------------------------------- */
typedef struct { double x, y; } WPt;                      /* a point of the plan: y is the world z */
typedef struct {
    double floor_h, ceil_h; int floor_tex, ceil_tex, tag; double slab; int slab_tex;
    int move; double move_a, move_b, move_speed, move_wait;   /* a door or a lift: its height at rest (a), moved (b) */
    int mover;                                                /* its index in g_mov (-1: it does not move) */
} WRegion;
typedef struct { int a, b; int reg[4]; int nreg; int top, mid, bot; double tex_x, tex_y; int flags; } WEdge;

/* a face: one outer loop and its holes, as lists of half-edges */
typedef struct { int first, count; double area; int comp; int face; int hole_of; } WLoop;
typedef struct { int outer; int *holes; int nholes; int region; } WFace;

typedef struct {
    WPt *pt; int npt;
    WRegion *reg; int nreg;
    WEdge *edge; int nedge;
    int *loop_he; int nloop_he;      /* half-edges of all loops, loop after loop */
    WLoop *loop; int nloop;
    WFace *face; int nface;
    int *he_face;                    /* face on the side of each half-edge (-1 = void) */
    int face_side;                   /* +1: the face of a half-edge lies to its left (in plan x,y); -1: to its right */
    double elev;                     /* elevation of the layer (metres) */
    double texel;                    /* metres per texel */
    float *light; int nlight, caplight;  /* lights of the covered sectors: x, y, z, range (metres) */
} WMap;

/* the last built map, for the queries */
typedef struct { double x, z; int number, layer; } WFlag;
typedef struct {
    G3DWldObject o; int layer;
    /* a door (G3D_WLD_OBJ_DOOR) at run time */
    double ang;                      /* degrees it is open */
    int dstate;                      /* 0 shut, 1 opening, 2 open, 3 shutting */
    double timer;
    float bmn[3], bmx[3];            /* its box, scaled (g3d_wld_object_set_box; a 0.9 x 2.05 m leaf until then) */
    /* a zone */
    uint64_t inside;                 /* the characters in it (bit = id) */
    int done;                        /* G3D_WLD_OBJ_ONCE: it acted */
} WObj;
typedef struct {
    WMap *layer; int nlayer;
    WFlag *flag; int nflag;
    WObj *obj; int nobj;
    int sky;
    char dir[256];                   /* the folder of the map: the paths of its objects */
} WBuilt;
static WBuilt g_last;

static void wmap_free(WMap *m) {
    free(m->pt); free(m->reg); free(m->edge); free(m->loop_he); free(m->loop);
    for (int i = 0; i < m->nface; i++) free(m->face[i].holes);
    free(m->face); free(m->he_face); free(m->light);
    memset(m, 0, sizeof(*m));
}

static void wbuilt_free(WBuilt *b) {
    for (int i = 0; i < b->nlayer; i++) wmap_free(&b->layer[i]);
    free(b->layer); free(b->flag); free(b->obj);
    memset(b, 0, sizeof(*b));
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
typedef struct { int code; void *tex; int tw, th; G3DVertex *v; int n, cap; float alpha; } WBucket;
typedef struct { WBucket *b; int n, cap; g3d_wld_texture_fn fn; void *user; const G3DWldMap *map; int dyn; } WOut;
/* dyn: building the moving parts of a door or a lift (no lights) */

/* ---- the textures of the map (TEXS): image files and animations ---- */
static g3d_wld_file_fn g_file_fn;
void g3d_wld_set_file_loader(g3d_wld_file_fn fn) { g_file_fn = fn; }

typedef struct { G3DTexture *shown; G3DTexture **frame; int n; float fps; } WAnim;
static WAnim *g_anim; static int g_nanim, g_capanim;

/* an animated texture: the frames are graphics of the FPG; what the meshes use is a texture of its own whose GPU
   image is the frame of the moment (g3d_wld_frame_anim), so nothing else has to know it moves */
static void *wld_anim(WOut *o, const G3DWldTex *d, int *tw, int *th) {
    int n = d->count > 0 ? d->count : 1;
    G3DTexture **fr = (G3DTexture **)calloc((size_t)n, sizeof(G3DTexture *));
    int got = 0;
    for (int i = 0; i < n; i++) {
        int w = 0, h = 0;
        fr[i] = (G3DTexture *)o->fn(o->user, d->first + i, &w, &h);
        if (fr[i] && !got) { *tw = w; *th = h; got = 1; }
    }
    G3DTexture *first = NULL;
    for (int i = 0; i < n && !first; i++) first = fr[i];
    if (!first) { free(fr); return NULL; }
    for (int i = 0; i < n; i++) if (!fr[i]) fr[i] = first;     /* a missing frame: the first one */
    if (n == 1 || d->fps <= 0) { free(fr); return first; }
    for (int i = 0; i < g_nanim; i++) {                         /* the same animation again (a map rebuilt): reuse it */
        WAnim *a = &g_anim[i];
        if (a->n != n || a->fps != d->fps || memcmp(a->frame, fr, (size_t)n * sizeof(*fr))) continue;
        free(fr);
        return a->shown;
    }
    G3DTexture *shown = (G3DTexture *)calloc(1, sizeof(G3DTexture));
    *shown = *first;
    shown->data = NULL; shown->data_size = 0;                   /* not its own: the frames keep the pixels */
    if (g_nanim >= g_capanim) { g_capanim = g_capanim ? g_capanim * 2 : 8; g_anim = G3D_XREALLOC(g_anim, (size_t)g_capanim * sizeof(WAnim)); }
    g_anim[g_nanim].shown = shown; g_anim[g_nanim].frame = fr; g_anim[g_nanim].n = n; g_anim[g_nanim].fps = d->fps;
    g_nanim++;
    return shown;
}

void g3d_wld_frame_anim(double seconds) {
    for (int i = 0; i < g_nanim; i++) {
        WAnim *a = &g_anim[i];
        int k = (int)fmod(seconds * a->fps, (double)a->n);
        if (k < 0 || k >= a->n) k = 0;
        a->shown->rhi = a->frame[k]->rhi;
        a->shown->gl_handle = a->frame[k]->gl_handle;
    }
}

static void *wld_texture(WOut *o, int code, int *tw, int *th, float *alpha) {
    const G3DWldTex *d = o->map ? g3d_wldmap_find_tex(o->map, code) : NULL;
    *alpha = (d && d->alpha > 0.0f && d->alpha < 0.999f) ? d->alpha : 0.0f;
    if (!d) return o->fn ? o->fn(o->user, code, tw, th) : NULL;
    switch (d->kind) {
        case G3D_WLD_TEX_PNG: {
            if (!g_file_fn || !d->path[0]) return NULL;
            char p[512];
            int abs = d->path[0] == '/' || d->path[0] == '\\' || (d->path[0] && d->path[1] == ':');
            snprintf(p, sizeof(p), "%s%s", abs ? "" : o->map->dir, d->path);
            return g_file_fn(p, tw, th);
        }
        case G3D_WLD_TEX_ANIM:
            return o->fn ? wld_anim(o, d, tw, th) : NULL;
        default:
            return o->fn ? o->fn(o->user, d->first > 0 ? d->first : code, tw, th) : NULL;
    }
}

static WBucket *bucket_for(WOut *o, int code) {
    for (int i = 0; i < o->n; i++) if (o->b[i].code == code) return &o->b[i];
    if (o->n >= o->cap) { o->cap = o->cap ? o->cap * 2 : 32; o->b = G3D_XREALLOC(o->b, (size_t)o->cap * sizeof(WBucket)); }
    WBucket *b = &o->b[o->n++];
    memset(b, 0, sizeof(*b));
    b->code = code;
    b->tex = wld_texture(o, code, &b->tw, &b->th, &b->alpha);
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

/* one piece of wall between heights y0 < y1 (over the layer) on the half-edge p->q, facing the side given by n2.
   vtop: the height where the texture starts; tex_x, tex_y: offset in texels */
static void wall_piece(WOut *o, const WMap *m, int code, const WPt *p0, const WPt *q0, const double n2[2],
                       double y0, double y1, double vtop, double tex_x, double tex_y, double inset) {
    if (!code || y1 <= y0) return;
    /* inset: moved this far (metres) towards its own side. The engine draws both faces of every triangle, so two
       walls back to back in the same plane (one for each sector) would fight for the same pixels and flicker. */
    WPt pp = { p0->x + n2[0] * inset, p0->y + n2[1] * inset }, qq = { q0->x + n2[0] * inset, q0->y + n2[1] * inset };
    const WPt *p = &pp, *q = &qq;
    WBucket *b = bucket_for(o, code);
    double tx = m->texel, e = m->elev;
    double len = hypot(q->x - p->x, q->y - p->y) / tx;          /* texels */
    /* seen from the face side, p is on the right: u runs from q to p so the texture is not mirrored */
    float u0 = (float)((tex_x + len) / b->tw), u1 = (float)(tex_x / b->tw);
    float vt = (float)((tex_y + (vtop - y1) / tx) / b->th), vb = (float)((tex_y + (vtop - y0) / tx) / b->th);
    float n[3] = { (float)n2[0], 0.0f, (float)n2[1] };
    float A[5] = { (float)p->x, (float)(y0 + e), (float)p->y, u0, vb };
    float B[5] = { (float)q->x, (float)(y0 + e), (float)q->y, u1, vb };
    float C[5] = { (float)q->x, (float)(y1 + e), (float)q->y, u1, vt };
    float D[5] = { (float)p->x, (float)(y1 + e), (float)p->y, u0, vt };
    bucket_tri(b, A, B, C, n);
    bucket_tri(b, A, C, D, n);
}

#define WLD_BACK_TO_BACK 0.0125   /* metres between two walls back to back */

static int pick(int a, int b, int c) { return a ? a : (b ? b : c); }

/* the walls seen from the sector of half-edge h (x) towards the other side (y, -1 = void) */
static void wall_side(WOut *o, const WMap *m, int h, int x, int y, double inset) {
    if (x < 0 || x == y) return;
    const WEdge *e = &m->edge[h >> 1];
    const WRegion *rx = &m->reg[x];
    if (rx->ceil_h <= rx->floor_h) return;                      /* a solid sector: nothing is seen from it */
    const WPt *p = &m->pt[he_org(m, h)], *q = &m->pt[he_dst(m, h)];
    double dx = q->x - p->x, dy = q->y - p->y, l = hypot(dx, dy);
    if (l <= 0) return;
    double n2[2] = { -dy / l * m->face_side, dx / l * m->face_side };  /* towards the face of h */
    if (y < 0) {
        wall_piece(o, m, pick(e->mid, e->bot, e->top), p, q, n2, rx->floor_h, rx->ceil_h, rx->ceil_h, e->tex_x, e->tex_y, inset);
        return;
    }
    const WRegion *ry = &m->reg[y];
    if ((e->flags & G3D_WLD_WALL_PANE) && e->mid && x < y && ry->ceil_h > ry->floor_h) {   /* glass, a grille: once */
        double b0 = rx->floor_h > ry->floor_h ? rx->floor_h : ry->floor_h, b1 = rx->ceil_h < ry->ceil_h ? rx->ceil_h : ry->ceil_h;
        wall_piece(o, m, e->mid, p, q, n2, b0, b1, b1, e->tex_x, e->tex_y, 0.0);
    }
    if (ry->ceil_h <= ry->floor_h && ry->slab > 0) {            /* a block (a box): its side, and above it nothing */
        double bot = ry->floor_h - ry->slab, top = ry->floor_h;
        if (bot < rx->floor_h) bot = rx->floor_h;
        if (top > rx->ceil_h) top = rx->ceil_h;
        wall_piece(o, m, pick(e->bot, e->mid, e->top), p, q, n2, bot, top, top, e->tex_x, e->tex_y, inset);
        return;
    }
    if (ry->floor_h > rx->floor_h) {                            /* a step up (or the side of a solid sector) */
        double top = ry->floor_h < rx->ceil_h ? ry->floor_h : rx->ceil_h;
        int code = (e->flags & G3D_WLD_WALL_PANE) ? pick(e->bot, e->top, e->mid) : pick(e->bot, e->mid, e->top);   /* a pane: not of glass */
        wall_piece(o, m, code, p, q, n2, rx->floor_h, top, top, e->tex_x, e->tex_y, inset);
    }
    if (ry->ceil_h < rx->ceil_h && !(rx->ceil_tex == 0 && ry->ceil_tex == 0)) {   /* a lower ceiling; open sky on both sides: none */
        double bot = ry->ceil_h > rx->floor_h ? ry->ceil_h : rx->floor_h;
        int code = (e->flags & G3D_WLD_WALL_PANE) ? pick(e->top, e->bot, e->mid) : pick(e->top, e->mid, e->bot);
        /* the face of a door (it comes down from the lintel): its texture goes with its lower edge, so it slides up and
           down with it, as in Doom (shut it looks as it did); any other: hung from the ceiling */
        double vtop = (ry->move & G3D_WLD_MOVE_KIND) == G3D_WLD_MOVE_DOOR ? bot + (rx->ceil_h - ry->floor_h) : rx->ceil_h;
        wall_piece(o, m, code, p, q, n2, bot, rx->ceil_h, vtop, e->tex_x, e->tex_y, inset);
    }
}

/* A slab: the floor of a sector as a solid block `slab` metres thick. Its underside is lifted this much so that a ceiling
   of the layer below at the same height (the usual case) covers it instead of flickering against it. */
#define WLD_SLAB_LIFT 0.01

/* the edge of the slab of sector x seen from the other side of half-edge h: towards the void (the facade between two
   floors, with the graphic of the wall) or towards a hole (a sector with no floor: with the graphic of the slab) */
static void slab_side(WOut *o, const WMap *m, int h, int x, int y) {
    if (x < 0 || x == y) return;
    const WRegion *rx = &m->reg[x];
    if (rx->slab <= 0) return;
    const WEdge *e = &m->edge[h >> 1];
    int code;
    if (y < 0) code = pick(e->mid, e->bot, e->top);
    else {
        if (!rx->floor_tex || m->reg[y].floor_tex) return;
        code = rx->slab_tex ? rx->slab_tex : rx->floor_tex;
    }
    const WPt *p = &m->pt[he_org(m, h)], *q = &m->pt[he_dst(m, h)];
    double dx = q->x - p->x, dy = q->y - p->y, l = hypot(dx, dy);
    if (l <= 0) return;
    double out[2] = { dy / l * m->face_side, -dx / l * m->face_side };   /* away from the face of h */
    /* seen from outside the twin half-edge runs q -> p */
    wall_piece(o, m, code, q, p, out, rx->floor_h - rx->slab, rx->floor_h, rx->floor_h, e->tex_x, e->tex_y, 0.0);
}

/* ============================================================================
   A layer of the map -> its planar graph
   ============================================================================ */
static int find_root(int *uf, int i) { while (uf[i] != i) { uf[i] = uf[uf[i]]; i = uf[i]; } return i; }

#define WLD_DEG (3.14159265358979323846 / 180.0)
#define WLD_MAX_COORD 1.0e6   /* metres: anything further is a broken map */

/* A sector that moves: a door (its ceiling between its floor and ceil_h) or a lift (its floor between floor_h and
   move_to). The static geometry is built with it as open as it gets (the door open, the lift down), so that the walls
   that never change (against a solid wall or the void) cover every position. */
#define WLD_DOOR_SHUT 0.002   /* metres between the floor and the ceiling of a closed door: not solid, so its face is drawn */
static void wld_region_move(WRegion *r, const G3DWldSector *s) {
    int kind = s->move & G3D_WLD_MOVE_KIND;
    if (!kind) return;
    double sp = (isfinite(s->move_speed) && s->move_speed > 0.01) ? s->move_speed : 2.0;
    double wt = (isfinite(s->move_wait) && s->move_wait > 0) ? s->move_wait : 0.0;
    if (kind == G3D_WLD_MOVE_DOOR) {
        if (r->ceil_h <= r->floor_h + 0.05) return;            /* nothing to open */
        r->move_a = r->floor_h + WLD_DOOR_SHUT; r->move_b = r->ceil_h;
    } else if (kind == G3D_WLD_MOVE_SLIDE) {                   /* how far its leaves go: known with its shape */
        if (r->ceil_h <= r->floor_h + 0.05) return;
        r->move_a = 0.0; r->move_b = 1.0;
        if (!(isfinite(s->move_speed) && s->move_speed > 0.01)) sp = 1.0;   /* slower than a Doom door */
    } else if (kind == G3D_WLD_MOVE_CABIN) {
        double to = isfinite(s->move_to) ? s->move_to : r->floor_h;
        if (r->ceil_h < r->floor_h + 1.0 || to < r->floor_h + 0.5) return;   /* no room inside, or nowhere to go */
        r->move_a = r->floor_h; r->move_b = to;
        r->slab = 0.0;
    } else {
        double to = isfinite(s->move_to) ? s->move_to : r->floor_h;
        if (fabs(to - r->floor_h) < 0.01) return;              /* it goes nowhere */
        double hi = to > r->floor_h ? to : r->floor_h;
        if (!r->ceil_tex) { if (r->ceil_h < hi + 3.0) r->ceil_h = hi + 3.0; }   /* an open shaft */
        else if (hi > r->ceil_h - 0.1) { if (to > r->floor_h) to = r->ceil_h - 0.1; if (to <= r->floor_h) return; }
        r->move_a = r->floor_h; r->move_b = to;
        if (to < r->floor_h) r->floor_h = to;                  /* static: down */
        r->slab = 0.0;                                         /* a lift is a column, not a slab */
    }
    r->move = s->move; r->move_speed = sp; r->move_wait = wt;
}

/* the layer as the builder wants it: repeated points merged, the walls on the same pair of points made one edge
   that knows every sector around it */
static void wld_from_layer(WMap *m, const G3DWldLayer *L, double texel) {
    memset(m, 0, sizeof(*m));
    m->elev = L->elevation;
    m->texel = texel;
    int np = L->nvert, nr = L->nsector, nw = L->nwall;
    int *remap = (int *)malloc((size_t)(np ? np : 1) * sizeof(int));
    m->pt = (WPt *)malloc((size_t)(np ? np : 1) * sizeof(WPt));
    for (int i = 0; i < np; i++) {
        double x = L->vert[i].x, y = L->vert[i].z;
        if (!isfinite(x) || !isfinite(y) || fabs(x) > WLD_MAX_COORD || fabs(y) > WLD_MAX_COORD) { remap[i] = -1; continue; }
        int k = -1;
        for (int j = 0; j < m->npt; j++) if (m->pt[j].x == x && m->pt[j].y == y) { k = j; break; }
        if (k < 0) { k = m->npt++; m->pt[k].x = x; m->pt[k].y = y; }
        remap[i] = k;
    }
    m->reg = (WRegion *)calloc((size_t)(nr ? nr : 1), sizeof(WRegion)); m->nreg = nr;
    for (int i = 0; i < nr; i++) {
        const G3DWldSector *s = &L->sector[i];
        m->reg[i].floor_h = s->floor_h; m->reg[i].ceil_h = s->ceil_h;
        if (!isfinite(s->floor_h) || !isfinite(s->ceil_h) || fabsf(s->floor_h) > WLD_MAX_COORD || fabsf(s->ceil_h) > WLD_MAX_COORD)
            m->reg[i].floor_h = m->reg[i].ceil_h = 0.0;          /* a height out of the world: solid, nothing drawn */
        m->reg[i].floor_tex = s->floor_tex; m->reg[i].ceil_tex = s->ceil_tex; m->reg[i].tag = s->tag;
        m->reg[i].slab = (isfinite(s->slab) && s->slab > 0 && s->slab < WLD_MAX_COORD) ? s->slab : 0.0;
        m->reg[i].slab_tex = s->slab_tex;
        m->reg[i].mover = -1;
        wld_region_move(&m->reg[i], s);
    }
    m->edge = (WEdge *)calloc((size_t)(nw ? nw : 1), sizeof(WEdge));
    for (int i = 0; i < nw; i++) {
        const G3DWldWall *w = &L->wall[i];
        int a = w->v0, c = w->v1;
        if (a < 0 || a >= np || c < 0 || c >= np) continue;
        a = remap[a]; c = remap[c];
        if (a < 0 || c < 0 || a == c) continue;                 /* a vertex out of the world: no wall */
        int k = -1;
        for (int j = 0; j < m->nedge; j++)
            if ((m->edge[j].a == a && m->edge[j].b == c) || (m->edge[j].a == c && m->edge[j].b == a)) { k = j; break; }
        WEdge *e;
        if (k < 0) { e = &m->edge[m->nedge++]; e->a = a; e->b = c; e->nreg = 0;
                     e->top = w->top; e->mid = w->mid; e->bot = w->bot;
                     e->tex_x = w->tex_x; e->tex_y = w->tex_y; e->flags = w->flags; }
        else { e = &m->edge[k];
               e->flags |= w->flags;
               if (!e->top) e->top = w->top;
               if (!e->mid) e->mid = w->mid;
               if (!e->bot) e->bot = w->bot; }
        int rr[2] = { w->front, w->back };
        for (int t = 0; t < 2; t++) {
            if (rr[t] < 0 || rr[t] >= nr) continue;
            int dup = 0; for (int u = 0; u < e->nreg; u++) if (e->reg[u] == rr[t]) dup = 1;
            if (!dup && e->nreg < 4) e->reg[e->nreg++] = rr[t];
        }
    }
    free(remap);
}

typedef struct { int h; double ang; } WOut_he;
static int cmp_ang(const void *a, const void *b) {
    double x = ((const WOut_he *)a)->ang, y = ((const WOut_he *)b)->ang;
    return x < y ? -1 : (x > y);
}

/* faces by the size of their outer loop, biggest first */
typedef struct { double area; int face; } WFaceArea;
static int cmp_face_area(const void *a, const void *b) {
    const WFaceArea *x = (const WFaceArea *)a, *y = (const WFaceArea *)b;
    if (x->area != y->area) return x->area > y->area ? -1 : 1;
    return x->face - y->face;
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
        if (l->area * outer_sign >= 0 || fabs(l->area) < 1e-9 * m->texel * m->texel) continue;   /* outside loops, and spikes */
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
    /* the face on the side of each half-edge */
    m->he_face = (int *)malloc((size_t)(nh ? nh : 1) * sizeof(int));
    for (int h = 0; h < nh; h++) {
        const WLoop *l = &m->loop[he_loop[h]];
        m->he_face[h] = l->face >= 0 ? l->face : l->hole_of;
    }
    /* the region of a face: the one every wall around it names (a vote, in case the map is not clean). The walls of
       its outer loop vote first: the loops of its holes are shared with the sectors inside them (a house in a yard
       has more walls than the yard), so they only count when the outer loop names no sector. A wall names the sectors
       of both its sides, so a sector inside another one would tie with it: the faces are settled from the biggest
       down, and a wall does not vote for the sector already settled on its other side. */
    int *votes = (int *)calloc((size_t)(m->nreg ? m->nreg : 1), sizeof(int));
    WFaceArea *order = (WFaceArea *)malloc((size_t)(m->nface ? m->nface : 1) * sizeof(WFaceArea));
    char *done = (char *)calloc((size_t)(m->nface ? m->nface : 1), 1);
    for (int fi = 0; fi < m->nface; fi++) { order[fi].face = fi; order[fi].area = fabs(m->loop[m->face[fi].outer].area); }
    qsort(order, (size_t)m->nface, sizeof(WFaceArea), cmp_face_area);
    for (int oi = 0; oi < m->nface; oi++) {
        WFace *f = &m->face[order[oi].face];
        int best = -1;
        for (int round = 0; round < 2 && best < 0; round++) {
            int k0 = round == 0 ? -1 : 0, k1 = round == 0 ? 0 : f->nholes;
            for (int pass = 0; pass < 2; pass++)
                for (int k = k0; k < k1; k++) {
                    const WLoop *l = &m->loop[k < 0 ? f->outer : f->holes[k]];
                    for (int j = 0; j < l->count; j++) {
                        int h = m->loop_he[l->first + j];
                        const WEdge *e = &m->edge[h >> 1];
                        int tf = m->he_face[h ^ 1], other = (tf >= 0 && done[tf]) ? m->face[tf].region : -1;
                        for (int r = 0; r < e->nreg; r++) {
                            if (e->reg[r] == other && e->nreg > 1) continue;
                            if (pass == 0) { votes[e->reg[r]]++; if (best < 0 || votes[e->reg[r]] > votes[best]) best = e->reg[r]; }
                            else votes[e->reg[r]] = 0;
                        }
                    }
                }
        }
        f->region = best;
        done[order[oi].face] = 1;
    }
    free(votes); free(order); free(done);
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
#define WLD_LIGHT_MIN_AREA 1.0   /* square metres: a smaller covered sector gets no light of its own */

/* the lights of a covered face (a room with a ceiling: the sun does not get in). DIV lit each region by itself;
   here a small room gets one light in the middle, a big one a grid of them, just under the ceiling. */
static void wld_face_lights(WMap *m, const WFace *f, const ECut *c) {
    const WRegion *r = &m->reg[f->region];
    if (!r->ceil_tex) return;                                   /* open to the sky */
    double hgt = r->ceil_h - r->floor_h;
    double y = r->ceil_h + m->elev - (hgt * 0.2 < 0.4 ? hgt * 0.2 : 0.4);
    double area = 0, best = -1, bx = 0, bz = 0;
    for (int t = 0; t + 2 < c->ntri; t += 3) {
        const WPt *a = &m->pt[c->tri[t]], *b = &m->pt[c->tri[t + 1]], *d = &m->pt[c->tri[t + 2]];
        double ar = fabs((b->x - a->x) * (d->y - a->y) - (d->x - a->x) * (b->y - a->y)) * 0.5;
        area += ar;
        if (ar > best) { best = ar; bx = (a->x + b->x + d->x) / 3; bz = (a->y + b->y + d->y) / 3; }
    }
    if (best <= 0 || area < WLD_LIGHT_MIN_AREA) return;          /* a doorway, a window: lit by the rooms around */
    double step = WLD_LIGHT_STEP;
    int added = 0;
    if (area > step * step * 1.5) {
        const WLoop *o = &m->loop[f->outer];
        double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30;
        for (int j = 0; j < o->count; j++) {
            const WPt *p = &m->pt[he_org(m, m->loop_he[o->first + j])];
            if (p->x < x0) x0 = p->x; if (p->x > x1) x1 = p->x; if (p->y < y0) y0 = p->y; if (p->y > y1) y1 = p->y;
        }
        /* counted with integers: a room absurdly big (a broken map) must not loop for ever */
        double nx = ceil((x1 - x0) / step - 0.5), ny = ceil((y1 - y0) / step - 0.5);
        if (nx * ny <= WLD_MAX_LIGHTS)
            for (int j = 0; j < (int)ny; j++)
                for (int i = 0; i < (int)nx; i++) {
                    double gx = x0 + step * (i + 0.5), gy = y0 + step * (j + 0.5);
                    if (point_in_face(m, f, gx, gy)) { add_light(m, gx, y, gy, WLD_LIGHT_STEP * 1.25 + hgt * 0.5); added++; }
                }
    }
    if (!added) {
        double rng = sqrt(area) * 0.9 + hgt * 0.5;
        add_light(m, bx, y, bz, rng < 4.0 ? 4.0 : (rng > 20.0 ? 20.0 : rng));
    }
}

/* what of a face is drawn: its floor, its ceiling, the underside of its slab */
#define WLD_F_FLOOR 1
#define WLD_F_CEIL  2
#define WLD_F_SLAB  4
#define WLD_F_ALL   7
/* of a sector that moves, what never changes (static) and what does (the moving parts) */
static int wld_face_parts(const WRegion *r, int moving) {
    int kind = r->move & G3D_WLD_MOVE_KIND;
    if (kind == G3D_WLD_MOVE_DOOR) return moving ? WLD_F_CEIL : (WLD_F_FLOOR | WLD_F_SLAB);
    if (kind == G3D_WLD_MOVE_LIFT) return moving ? WLD_F_FLOOR : (WLD_F_CEIL | WLD_F_SLAB);
    if (kind == G3D_WLD_MOVE_CABIN) return moving ? (WLD_F_FLOOR | WLD_F_CEIL) : 0;
    if (kind == G3D_WLD_MOVE_SLIDE) return moving ? 0 : WLD_F_ALL;   /* a passage; only its leaves move */
    return moving ? 0 : WLD_F_ALL;
}

static void wld_face_mesh(WOut *o, WMap *m, const WFace *f, int parts) {
    if (f->region < 0 || !parts) return;
    const WRegion *r = &m->reg[f->region];
    /* no room between floor and ceiling: a solid sector. DIV draws nothing of it (its neighbours give its sides);
       with a slab it is a block (a thick wall, a parapet): its top and its underside are drawn */
    int solid = r->ceil_h <= r->floor_h;
    if (solid && r->slab <= 0) return;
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
    double tx = m->texel;
    for (int pass = 0; pass < 2; pass++) {
        int code = pass == 0 ? r->floor_tex : r->ceil_tex;
        if (!code || (solid && pass == 1) || !(parts & (pass == 0 ? WLD_F_FLOOR : WLD_F_CEIL))) continue;
        WBucket *b = bucket_for(o, code);
        double h = (pass == 0 ? r->floor_h : r->ceil_h) + m->elev;
        float nn[3] = { 0.0f, pass == 0 ? 1.0f : -1.0f, 0.0f };
        for (int t = 0; t + 2 < c.ntri; t += 3) {
            float V[3][5];
            for (int k = 0; k < 3; k++) {
                const WPt *p = &m->pt[c.tri[t + k]];
                V[k][0] = (float)p->x; V[k][1] = (float)h; V[k][2] = (float)p->y;
                V[k][3] = (float)(p->x / tx / b->tw); V[k][4] = (float)(p->y / tx / b->th);
            }
            bucket_tri(b, V[0], V[1], V[2], nn);
        }
    }
    if (r->slab > 0 && r->floor_tex && (parts & WLD_F_SLAB)) {   /* the underside of the slab */
        WBucket *b = bucket_for(o, r->slab_tex ? r->slab_tex : r->floor_tex);
        double h = r->floor_h - r->slab + WLD_SLAB_LIFT + m->elev;
        float nn[3] = { 0.0f, -1.0f, 0.0f };
        for (int t = 0; t + 2 < c.ntri; t += 3) {
            float V[3][5];
            for (int k = 0; k < 3; k++) {
                const WPt *p = &m->pt[c.tri[t + k]];
                V[k][0] = (float)p->x; V[k][1] = (float)h; V[k][2] = (float)p->y;
                V[k][3] = (float)(p->x / tx / b->tw); V[k][4] = (float)(p->y / tx / b->th);
            }
            bucket_tri(b, V[0], V[1], V[2], nn);
        }
    }
    if (!solid && !o->dyn) wld_face_lights(m, f, &c);
    free(c.tri);
    for (int k = 0; k < nr; k++) { free(xy[k]); free(ids[k]); }
    free(xy); free(ids); free(n);
}

/* ---- doors and lifts of the last map built ---------------------------------------------------------------------- */
typedef struct { int code; void *tex; int tw, th; float alpha; int cap; int mesh; } WMovTex;
typedef struct {
    int layer, region, kind, autom, tag;
    double a, b;                   /* the moving height at rest and moved (door: its ceiling; lift: its floor) */
    double v, speed, wait, timer;  /* where it is now */
    int state;                     /* 0 at rest, 1 going to b, 2 at b, 3 coming back */
    int armed;                     /* an automatic lift moves again only after nobody stands on it */
    int *he; int nhe;              /* the walls that change: (half-edge, sector seen from, other sector) */
    WMovTex *tx; int ntx;          /* its textures and, once built, the submesh of the model for each */
    double x0, z0, x1, z1;         /* its plan, as a box */
    double top;                    /* door: the top of its box (the highest ceiling beside it) */
    /* a sliding door: its doorway as a box along (ux, uz) from its centre, and its leaves */
    double scx, scz, sux, suz, slen, swid; int sdir, scode;
    int box;                       /* collision box for the characters */
    /* a cabin */
    double hgt;                    /* from its floor to its ceiling */
    double stops[16]; int nstops;  /* the heights of its floor where it stops (one per layer it reaches) */
    int si, target, dir;           /* the stop it is at (or leaving), the one it is going to (-1), going up (1) / down */
    unsigned calls;                /* the stops it has been called to (a bit each): the lit buttons */
    int wbox[8], nwbox, cbox;      /* boxes of its walls and of its ceiling */
    int cabin;                     /* a landing door: the cabin it belongs to (-1: an ordinary door) */
} WMover;
static WMover *g_mov; static int g_nmov;
static G3DModel *g_mov_model;      /* the model that has the moving submeshes */

static void movers_free(void) {
    for (int i = 0; i < g_nmov; i++) {
        if (g_mov[i].box >= 0) g3d_collider_remove_box(g_mov[i].box);
        if (g_mov[i].cbox >= 0) g3d_collider_remove_box(g_mov[i].cbox);
        for (int j = 0; j < g_mov[i].nwbox; j++) if (g_mov[i].wbox[j] >= 0) g3d_collider_remove_box(g_mov[i].wbox[j]);
        free(g_mov[i].he); free(g_mov[i].tx);
    }
    free(g_mov); g_mov = NULL; g_nmov = 0; g_mov_model = NULL;
}

/* is that half-edge a wall that changes when the sector that moves on one of its sides moves? (it changes unless the
   other side is the void or a solid sector: those walls are built once, with the sector as open as it gets) */
static int wld_edge_moving(const WMap *m, int x, int y) {
    if (x < 0 || y < 0 || x == y) return -1;
    const WRegion *rx = &m->reg[x], *ry = &m->reg[y];
    int mx = (rx->move & G3D_WLD_MOVE_KIND) && (rx->move & G3D_WLD_MOVE_KIND) != G3D_WLD_MOVE_SLIDE ? rx->mover : -1;
    int my = (ry->move & G3D_WLD_MOVE_KIND) && (ry->move & G3D_WLD_MOVE_KIND) != G3D_WLD_MOVE_SLIDE ? ry->mover : -1;
    if (mx < 0 && my < 0) return -1;
    if (mx >= 0 && my < 0 && ry->ceil_h <= ry->floor_h) return -1;
    if (my >= 0 && mx < 0 && rx->ceil_h <= rx->floor_h) return -1;
    return mx >= 0 ? mx : my;                                   /* two movers side by side: the first one rebuilds it */
}
static void mover_add_he(WMover *mv, int h, int x, int y) {
    mv->he = G3D_XREALLOC(mv->he, (size_t)(mv->nhe + 1) * 3 * sizeof(int));
    mv->he[mv->nhe * 3] = h; mv->he[mv->nhe * 3 + 1] = x; mv->he[mv->nhe * 3 + 2] = y;
    mv->nhe++;
}

/* the geometry of one layer */
static void wld_layer_mesh(WOut *o, WMap *m) {
    wld_graph(m);
    for (int fi = 0; fi < m->nface; fi++) {
        int r = m->face[fi].region;
        wld_face_mesh(o, m, &m->face[fi], r >= 0 ? wld_face_parts(&m->reg[r], 0) : 0);
    }
    for (int e = 0; e < m->nedge; e++) {
        int l = he_region(m, 2 * e), r = he_region(m, 2 * e + 1);
        int cl = l >= 0 && (m->reg[l].move & G3D_WLD_MOVE_KIND) == G3D_WLD_MOVE_CABIN && m->reg[l].mover >= 0;
        int cr = r >= 0 && (m->reg[r].move & G3D_WLD_MOVE_KIND) == G3D_WLD_MOVE_CABIN && m->reg[r].mover >= 0;
        if (cl || cr) {                                         /* the walls of a cabin go with it */
            if (cl) mover_add_he(&g_mov[m->reg[l].mover], 2 * e, l, m->edge[e].nreg > 1 ? r : -1);
            if (cr) mover_add_he(&g_mov[m->reg[r].mover], 2 * e + 1, r, m->edge[e].nreg > 1 ? l : -1);
            continue;
        }
        if (m->edge[e].nreg > 1) {
            int k = wld_edge_moving(m, l, r);
            if (k >= 0) {                                       /* built with the door or the lift */
                mover_add_he(&g_mov[k], 2 * e, l, r);
                mover_add_he(&g_mov[k], 2 * e + 1, r, l);
                continue;
            }
        }
        if (m->edge[e].nreg == 1) {
            /* DIV keeps it as a solid wall (no sector behind) even when another sector lies on the other side:
               a full wall, seen from both sides */
            double inset = (l >= 0 && r >= 0) ? WLD_BACK_TO_BACK : 0.0;   /* a face on each side, back to back */
            wall_side(o, m, 2 * e, l, -1, inset);
            wall_side(o, m, 2 * e + 1, r, -1, inset);
            continue;
        }
        wall_side(o, m, 2 * e, l, r, 0.0);
        wall_side(o, m, 2 * e + 1, r, l, 0.0);
    }
    for (int e = 0; e < m->nedge; e++) {
        int l = he_region(m, 2 * e), r = he_region(m, 2 * e + 1);
        slab_side(o, m, 2 * e, l, r);
        slab_side(o, m, 2 * e + 1, r, l);
    }
}

/* ============================================================================
   Public
   ============================================================================ */
/* every layer: its graph, its geometry (into o) and its lights. The result becomes "the last map". */
static void wld_build_all(const G3DWldMap *map, WOut *o, WBuilt *B) {
    memset(B, 0, sizeof(*B));
    B->nlayer = map->nlayer;
    B->layer = (WMap *)calloc((size_t)(B->nlayer ? B->nlayer : 1), sizeof(WMap));
    B->sky = map->sky;
    memcpy(B->dir, map->dir, sizeof(B->dir)); B->dir[sizeof(B->dir) - 1] = 0;
    double texel = map->texel > 0 && isfinite(map->texel) ? map->texel : 1.0 / 40.0;
    for (int li = 0; li < map->nlayer; li++) {
        const G3DWldLayer *L = &map->layer[li];
        WMap *m = &B->layer[li];
        wld_from_layer(m, L, texel);
        if (!isfinite(m->elev) || fabs(m->elev) > WLD_MAX_COORD) m->elev = 0.0;
        for (int r = 0; r < m->nreg; r++) {                    /* its doors and lifts */
            WRegion *rg = &m->reg[r];
            if (!rg->move) continue;
            g_mov = G3D_XREALLOC(g_mov, (size_t)(g_nmov + 1) * sizeof(WMover));
            WMover *mv = &g_mov[g_nmov];
            memset(mv, 0, sizeof(*mv));
            mv->layer = li; mv->region = r; mv->kind = rg->move & G3D_WLD_MOVE_KIND; mv->autom = (rg->move & G3D_WLD_MOVE_AUTO) != 0;
            mv->tag = rg->tag; mv->a = rg->move_a; mv->b = rg->move_b; mv->speed = rg->move_speed; mv->wait = rg->move_wait;
            if (mv->autom && (mv->kind == G3D_WLD_MOVE_DOOR || mv->kind == G3D_WLD_MOVE_SLIDE) && mv->wait <= 0) mv->wait = 3.0;   /* an automatic door closes */
            if (mv->kind == G3D_WLD_MOVE_SLIDE)
                mv->sdir = (rg->move & G3D_WLD_MOVE_SLIDE_NEG) && !(rg->move & G3D_WLD_MOVE_SLIDE_POS) ? -1 :
                           (rg->move & G3D_WLD_MOVE_SLIDE_POS) && !(rg->move & G3D_WLD_MOVE_SLIDE_NEG) ? 1 : 0;
            mv->v = mv->a; mv->armed = 1; mv->box = -1; mv->cbox = -1; mv->cabin = -1; mv->target = -1; mv->calls = 0; mv->dir = 1;
            if (mv->kind == G3D_WLD_MOVE_CABIN) mv->hgt = rg->ceil_h - rg->floor_h;
            rg->mover = g_nmov++;
        }
        wld_layer_mesh(o, m);
        for (int k = 0; k < L->nflag; k++) {
            B->flag = G3D_XREALLOC(B->flag, (size_t)(B->nflag + 1) * sizeof(WFlag));
            WFlag *f = &B->flag[B->nflag++];
            f->x = L->flag[k].x; f->z = L->flag[k].z; f->number = L->flag[k].number; f->layer = li;
        }
        for (int k = 0; k < L->nobj; k++) {
            const G3DWldObject *ob = &L->obj[k];
            if (ob->kind < 1 || ob->kind > G3D_WLD_OBJ_KINDS || fabs(ob->x) > WLD_MAX_COORD || fabs(ob->z) > WLD_MAX_COORD) continue;
            B->obj = G3D_XREALLOC(B->obj, (size_t)(B->nobj + 1) * sizeof(WObj));
            WObj *w = &B->obj[B->nobj++];
            memset(w, 0, sizeof(*w));
            w->o = *ob; w->layer = li;
            w->bmn[0] = -0.45f; w->bmn[1] = 0.0f; w->bmn[2] = -0.025f;
            w->bmx[0] = 0.45f;  w->bmx[1] = 2.05f; w->bmx[2] = 0.025f;
        }
    }
    /* cabins: a stop at the floor of every layer between where they are and where they go; their landing doors */
    for (int k = 0; k < g_nmov; k++) {
        WMover *c = &g_mov[k];
        if (c->kind != G3D_WLD_MOVE_CABIN) continue;
        double e0 = B->layer[c->layer].elev;
        double cand[64]; int nc = 0;
        for (int li = 0; li < B->nlayer && nc < 63; li++) {
            double h = B->layer[li].elev - e0;                  /* a layer's floor, over the layer of the cabin */
            if (h > c->a + 0.3 && h < c->b - 0.3) cand[nc++] = h;
        }
        cand[nc++] = c->b;
        for (int x = 1; x < nc; x++) for (int y = x; y > 0 && cand[y] < cand[y - 1]; y--) { double t = cand[y]; cand[y] = cand[y - 1]; cand[y - 1] = t; }
        c->stops[c->nstops++] = c->a;
        for (int x = 0; x < nc && c->nstops < 16; x++)
            if (cand[x] > c->stops[c->nstops - 1] + 0.3) c->stops[c->nstops++] = cand[x];
        if (!c->tag) continue;
        for (int j = 0; j < g_nmov; j++) {
            WMover *d = &g_mov[j];
            if ((d->kind != G3D_WLD_MOVE_DOOR && d->kind != G3D_WLD_MOVE_SLIDE) || d->tag != c->tag) continue;
            d->cabin = k; d->autom = 0;
            if (d->wait <= 0) d->wait = 4.0;
        }
    }
}

static void wld_stats(const WBuilt *B, int *npt, int *nreg, int *nedge, int *nface, int *nlight) {
    *npt = *nreg = *nedge = *nface = *nlight = 0;
    for (int i = 0; i < B->nlayer; i++) {
        *npt += B->layer[i].npt; *nreg += B->layer[i].nreg; *nedge += B->layer[i].nedge;
        *nface += B->layer[i].nface; *nlight += B->layer[i].nlight;
    }
}

/* ---- the moving parts ---- */
static void mover_set(WMap *m, WMover *mv, double v) {
    mv->v = v;
    if (mv->kind == G3D_WLD_MOVE_SLIDE) return;                 /* nothing of the sector changes */
    if (mv->kind == G3D_WLD_MOVE_DOOR) m->reg[mv->region].ceil_h = v;
    else if (mv->kind == G3D_WLD_MOVE_CABIN) { m->reg[mv->region].floor_h = v; m->reg[mv->region].ceil_h = v + mv->hgt; }
    else m->reg[mv->region].floor_h = v;
}
/* buckets ready for the textures it is known to use (so no texture is asked for again) */
static void wout_seed(WOut *o, const WMover *mv, const WOut *base) {
    for (int i = 0; i < mv->ntx; i++) {
        WBucket *b = bucket_for(o, mv->tx[i].code);
        if (!b->tex) { b->tex = mv->tx[i].tex; b->tw = mv->tx[i].tw; b->th = mv->tx[i].th; b->alpha = mv->tx[i].alpha; }
    }
    if (base)
        for (int i = 0; i < base->n; i++) {
            int have = 0;
            for (int j = 0; j < o->n; j++) if (o->b[j].code == base->b[i].code) have = 1;
            if (have) continue;
            if (o->n >= o->cap) { o->cap = o->cap ? o->cap * 2 : 32; o->b = G3D_XREALLOC(o->b, (size_t)o->cap * sizeof(WBucket)); }
            WBucket *b = &o->b[o->n++];
            memset(b, 0, sizeof(*b));
            b->code = base->b[i].code; b->tex = base->b[i].tex; b->tw = base->b[i].tw; b->th = base->b[i].th; b->alpha = base->b[i].alpha;
        }
}
static void wout_clear(WOut *o) { for (int i = 0; i < o->n; i++) o->b[i].n = 0; }
static void wout_free(WOut *o) { for (int i = 0; i < o->n; i++) free(o->b[i].v); free(o->b); memset(o, 0, sizeof(*o)); }

/* the walls of a cabin, from its floor to its ceiling; where it opens to a sector (its doorway: the landing door of the
   bottom layer), only the lintel over the height of that doorway. A little inside, so that the walls of its shaft on the
   layers above do not fight with them. */
#define WLD_CABIN_INSET 0.02
static void cabin_walls(WOut *o, const WMap *m, const WMover *mv) {
    const WRegion *rx = &m->reg[mv->region];
    for (int i = 0; i < mv->nhe; i++) {
        int h = mv->he[i * 3], y = mv->he[i * 3 + 2];
        const WEdge *e = &m->edge[h >> 1];
        const WPt *p = &m->pt[he_org(m, h)], *q = &m->pt[he_dst(m, h)];
        double dx = q->x - p->x, dy = q->y - p->y, l = hypot(dx, dy);
        if (l <= 0) continue;
        double n2[2] = { -dy / l * m->face_side, dx / l * m->face_side };
        double from = rx->floor_h;
        if (y >= 0 && m->reg[y].ceil_h > m->reg[y].floor_h) {   /* its doorway */
            double open = m->reg[y].ceil_h - m->reg[y].floor_h;
            if ((m->reg[y].move & G3D_WLD_MOVE_KIND) == G3D_WLD_MOVE_DOOR) open = (m->reg[y].mover >= 0 ? g_mov[m->reg[y].mover].b : m->reg[y].ceil_h) - m->reg[y].floor_h;
            from = rx->floor_h + open;
            wall_piece(o, m, pick(e->top, e->mid, e->bot), p, q, n2, from, rx->ceil_h, rx->ceil_h, e->tex_x, e->tex_y, WLD_CABIN_INSET);
            continue;
        }
        wall_piece(o, m, pick(e->mid, e->bot, e->top), p, q, n2, from, rx->ceil_h, rx->ceil_h, e->tex_x, e->tex_y, WLD_CABIN_INSET);
    }
}

/* the leaves of a sliding door now: their ends along its axis, from its centre; how many */
#define WLD_LEAF_GAP 0.005    /* metres: the leaf a little shorter than the doorway, so its ends do not fight with the jambs */
static int slide_leaves(const WMover *mv, double s[2][2]) {
    double h = mv->slen * 0.5, v = mv->v;
    if (mv->sdir) { s[0][0] = -h + WLD_LEAF_GAP + mv->sdir * v; s[0][1] = h - WLD_LEAF_GAP + mv->sdir * v; return 1; }
    s[0][0] = -h + WLD_LEAF_GAP - v; s[0][1] = -WLD_LEAF_GAP * 0.5 - v;
    s[1][0] = WLD_LEAF_GAP * 0.5 + v; s[1][1] = h - WLD_LEAF_GAP + v;
    return 2;
}
static WPt slide_pt(const WMover *mv, double s, double t) {
    WPt p = { mv->scx + mv->sux * s - mv->suz * t, mv->scz + mv->suz * s + mv->sux * t };
    return p;
}
/* a leaf: a box from the floor to the ceiling of its doorway, its four sides (its top and bottom are never seen) */
static void slide_emit(WOut *o, const WMap *m, const WMover *mv) {
    const WRegion *r = &m->reg[mv->region];
    double s[2][2], t = mv->swid * 0.5;
    int n = slide_leaves(mv, s);
    for (int k = 0; k < n; k++) {
        WPt a = slide_pt(mv, s[k][0], -t), b = slide_pt(mv, s[k][1], -t), c = slide_pt(mv, s[k][1], t), d = slide_pt(mv, s[k][0], t);
        double nf[2] = { -mv->suz, mv->sux }, nb[2] = { mv->suz, -mv->sux }, ne[2] = { mv->sux, mv->suz }, ns[2] = { -mv->sux, -mv->suz };
        wall_piece(o, m, mv->scode, &c, &d, nf, r->floor_h, r->ceil_h, r->ceil_h, 0, 0, 0.0);
        wall_piece(o, m, mv->scode, &a, &b, nb, r->floor_h, r->ceil_h, r->ceil_h, 0, 0, 0.0);
        wall_piece(o, m, mv->scode, &b, &c, ne, r->floor_h, r->ceil_h, r->ceil_h, 0, 0, 0.0);
        wall_piece(o, m, mv->scode, &d, &a, ns, r->floor_h, r->ceil_h, r->ceil_h, 0, 0, 0.0);
    }
}

static void mover_emit(WOut *o, WMap *m, const WMover *mv) {
    if (mv->kind == G3D_WLD_MOVE_SLIDE) { slide_emit(o, m, mv); return; }
    for (int fi = 0; fi < m->nface; fi++)
        if (m->face[fi].region == mv->region) wld_face_mesh(o, m, &m->face[fi], wld_face_parts(&m->reg[mv->region], 1));
    if (mv->kind == G3D_WLD_MOVE_CABIN) { cabin_walls(o, m, mv); return; }
    for (int i = 0; i < mv->nhe; i++) wall_side(o, m, mv->he[i * 3], mv->he[i * 3 + 1], mv->he[i * 3 + 2], 0.0);
}
/* after a trial position: the textures it used and how many vertices each needed at most */
static void mover_learn(WMover *mv, const WOut *o, float bmin[3], float bmax[3]) {
    for (int i = 0; i < o->n; i++) {
        const WBucket *b = &o->b[i];
        if (b->n < 3) continue;
        int k = -1;
        for (int j = 0; j < mv->ntx; j++) if (mv->tx[j].code == b->code) k = j;
        if (k < 0) {
            mv->tx = G3D_XREALLOC(mv->tx, (size_t)(mv->ntx + 1) * sizeof(WMovTex));
            k = mv->ntx++;
            memset(&mv->tx[k], 0, sizeof(WMovTex));
            mv->tx[k].code = b->code; mv->tx[k].tex = b->tex; mv->tx[k].tw = b->tw; mv->tx[k].th = b->th; mv->tx[k].alpha = b->alpha;
            mv->tx[k].mesh = -1;
        }
        if (b->n > mv->tx[k].cap) mv->tx[k].cap = b->n;
        for (int v = 0; v < b->n; v++)
            for (int c = 0; c < 3; c++) {
                float x = b->v[v].position[c];
                if (x < bmin[c]) bmin[c] = x;
                if (x > bmax[c]) bmax[c] = x;
            }
    }
}
/* vertices of the moving submesh: the triangles of now, then two dots at the corners of everything it can cover (its
   bounds, for the culling) and the rest of the room it has, empty */
#define WLD_MOV_SPARE 6
static void mover_fill(G3DVertex *dst, int cap, const WBucket *b, const float bmin[3], const float bmax[3]) {
    int n = b ? b->n : 0;
    if (n > cap - WLD_MOV_SPARE) n = (cap - WLD_MOV_SPARE) / 3 * 3;
    if (n > 0) memcpy(dst, b->v, (size_t)n * sizeof(G3DVertex));
    for (int i = n; i < cap; i++) {
        memset(&dst[i], 0, sizeof(G3DVertex));
        const float *p = (i >= n + 3 && i < n + 6) ? bmax : bmin;
        dst[i].position[0] = p[0]; dst[i].position[1] = p[1]; dst[i].position[2] = p[2];
        dst[i].normal[1] = 1.0f;
    }
}

/* the collision box of a door (what is closed of it, up to the top of its doorway) or of a lift (its column) */
static void mover_box(const WMover *mv) {
    if (mv->box < 0 || mv->layer >= g_last.nlayer) return;
    double e = g_last.layer[mv->layer].elev, y0, y1;
    if (mv->kind == G3D_WLD_MOVE_SLIDE) {                       /* a box round each leaf */
        const WRegion *r = &g_last.layer[mv->layer].reg[mv->region];
        double s[2][2], t = mv->swid * 0.5;
        int n = slide_leaves(mv, s);
        g3d_collider_set_box(mv->box, 0, -1.0e5f, 0, 0, -1.0e5f + 0.01f, 0);
        for (int k = 0; k < mv->nwbox; k++) {
            if (k >= n) { g3d_collider_set_box(mv->wbox[k], 0, -1.0e5f, 0, 0, -1.0e5f + 0.01f, 0); continue; }
            WPt p[4] = { slide_pt(mv, s[k][0], -t), slide_pt(mv, s[k][1], -t), slide_pt(mv, s[k][1], t), slide_pt(mv, s[k][0], t) };
            double x0 = p[0].x, x1 = p[0].x, z0 = p[0].y, z1 = p[0].y;
            for (int i = 1; i < 4; i++) {
                if (p[i].x < x0) x0 = p[i].x; if (p[i].x > x1) x1 = p[i].x;
                if (p[i].y < z0) z0 = p[i].y; if (p[i].y > z1) z1 = p[i].y;
            }
            g3d_collider_set_box(mv->wbox[k], (float)x0, (float)(r->floor_h + e), (float)z0, (float)x1, (float)(r->ceil_h + e), (float)z1);
        }
        return;
    }
    if (mv->kind == G3D_WLD_MOVE_CABIN) {                       /* its floor (a column), its ceiling, its walls */
        const WMap *m = &g_last.layer[mv->layer];
        float f = (float)(mv->v + e), c = (float)(mv->v + mv->hgt + e);
        g3d_collider_set_box(mv->box, (float)mv->x0, (float)(mv->a - 0.3 + e), (float)mv->z0, (float)mv->x1, f, (float)mv->z1);
        if (mv->cbox >= 0) g3d_collider_set_box(mv->cbox, (float)mv->x0, c, (float)mv->z0, (float)mv->x1, c + 0.2f, (float)mv->z1);
        int w = 0;
        for (int i = 0; i < mv->nhe && w < mv->nwbox; i++) {
            int h = mv->he[i * 3], y = mv->he[i * 3 + 2];
            if (y >= 0 && m->reg[y].ceil_h > m->reg[y].floor_h) continue;   /* its doorway */
            const WPt *p = &m->pt[he_org(m, h)], *q = &m->pt[he_dst(m, h)];
            if (fabs(p->x - q->x) > 1e-6 && fabs(p->y - q->y) > 1e-6) continue;   /* (only walls along x or z) */
            double t = 0.05;
            g3d_collider_set_box(mv->wbox[w++], (float)((p->x < q->x ? p->x : q->x) - t), f, (float)((p->y < q->y ? p->y : q->y) - t),
                                 (float)((p->x > q->x ? p->x : q->x) + t), c, (float)((p->y > q->y ? p->y : q->y) + t));
        }
        return;
    }
    if (mv->kind == G3D_WLD_MOVE_DOOR) { y0 = mv->v; y1 = mv->top; }
    else { y0 = (mv->a < mv->b ? mv->a : mv->b) - 0.3; y1 = mv->v; }
    if (y1 - y0 < 0.01) { y0 = -1.0e5; y1 = -1.0e5 + 0.01; e = 0; }   /* nothing solid: out of the way */
    g3d_collider_set_box(mv->box, (float)mv->x0, (float)(y0 + e), (float)mv->z0, (float)mv->x1, (float)(y1 + e), (float)mv->z1);
}

/* the doorway of a sliding door: its axis is its longest side; its leaf, the graphic of a wall between it and an open
   sector beside it (the central one, which an open wall does not draw), a little thinner than the doorway */
#define WLD_LEAF_INSET 0.03   /* metres of each face of the wall the leaf keeps inside, so that it hides in it */
static void slide_shape(const WMap *m, WMover *mv) {
    double best = -1, ux = 1, uz = 0;
    for (int fi = 0; fi < m->nface; fi++) {
        const WFace *f = &m->face[fi];
        if (f->region != mv->region) continue;
        const WLoop *l = &m->loop[f->outer];
        for (int j = 0; j < l->count; j++) {
            const WPt *p = &m->pt[he_org(m, m->loop_he[l->first + j])], *q = &m->pt[he_dst(m, m->loop_he[l->first + j])];
            double dx = q->x - p->x, dz = q->y - p->y, len = hypot(dx, dz);
            if (len > best + 1e-9) { best = len; ux = dx / len; uz = dz / len; }
        }
    }
    if (ux < -1e-9 || (fabs(ux) <= 1e-9 && uz < 0)) { ux = -ux; uz = -uz; }   /* towards +x (or +z): so NEG and POS mean x and z */
    double s0 = 1e30, s1 = -1e30, t0 = 1e30, t1 = -1e30;
    for (int fi = 0; fi < m->nface; fi++) {
        const WFace *f = &m->face[fi];
        if (f->region != mv->region) continue;
        const WLoop *l = &m->loop[f->outer];
        for (int j = 0; j < l->count; j++) {
            const WPt *p = &m->pt[he_org(m, m->loop_he[l->first + j])];
            double s = p->x * ux + p->y * uz, t = -p->x * uz + p->y * ux;
            if (s < s0) s0 = s; if (s > s1) s1 = s; if (t < t0) t0 = t; if (t > t1) t1 = t;
        }
    }
    if (s1 < s0) { s0 = s1 = t0 = t1 = 0; }
    double cs = (s0 + s1) * 0.5, ct = (t0 + t1) * 0.5;
    mv->sux = ux; mv->suz = uz; mv->scx = ux * cs - uz * ct; mv->scz = uz * cs + ux * ct;
    mv->slen = s1 - s0;
    mv->swid = (t1 - t0) - 2 * WLD_LEAF_INSET;
    if (mv->swid < 0.02) mv->swid = (t1 - t0) * 0.5;
    mv->b = mv->sdir ? mv->slen : mv->slen * 0.5;               /* how far its leaves go */
    mv->scode = 0;
    for (int pass = 0; pass < 3; pass++)        /* first the side of a room: with a floor, not a lift cabin nor its shaft */
        for (int e = 0; e < m->nedge && !mv->scode; e++) {
            int l = he_region(m, 2 * e), r = he_region(m, 2 * e + 1);
            int o = l == mv->region ? r : (r == mv->region ? l : -2);
            if (o == -2 || o < 0 || m->reg[o].ceil_h <= m->reg[o].floor_h) continue;
            if (pass < 2 && (m->reg[o].move & G3D_WLD_MOVE_KIND)) continue;
            if (pass == 0 && !m->reg[o].floor_tex) continue;
            mv->scode = pick(m->edge[e].mid, m->edge[e].top, 0);
        }
    for (int e = 0; e < m->nedge && !mv->scode; e++) {
        int l = he_region(m, 2 * e), r = he_region(m, 2 * e + 1);
        if (l == mv->region || r == mv->region) mv->scode = pick(m->edge[e].mid, m->edge[e].top, m->edge[e].bot);
    }
}

/* after the static geometry: for each door and lift, the textures and room its moving parts need (tried at every
   height where something changes) and its parts at rest, appended to out */
static int movers_prepare(WBuilt *B, const WOut *base, g3d_wld_texture_fn tex, void *user, const G3DWldMap *map,
                          G3DWldPart **out, int n) {
    for (int k = 0; k < g_nmov; k++) {
        WMover *mv = &g_mov[k];
        WMap *m = &B->layer[mv->layer];
        if (mv->kind == G3D_WLD_MOVE_SLIDE) slide_shape(m, mv);
        double lo = mv->a < mv->b ? mv->a : mv->b, hi = mv->a < mv->b ? mv->b : mv->a;
        /* the heights to try: the ends, the middle, and around every floor and ceiling beside it */
        int ns = 0, caps = 8 + mv->nhe * 6 + 16;
        double *hs = (double *)malloc((size_t)caps * sizeof(double));
        hs[ns++] = lo; hs[ns++] = hi; hs[ns++] = (lo + hi) * 0.5;
        if (ns + mv->nstops <= caps) for (int i = 0; i < mv->nstops; i++) hs[ns++] = mv->stops[i];
        mv->top = hi + 0.5;
        int seen_top = 0;
        for (int i = 0; i < mv->nhe; i++) {
            int y = mv->he[i * 3 + 2] == mv->region ? mv->he[i * 3 + 1] : mv->he[i * 3 + 2];
            if (y < 0 || y == mv->region) continue;
            const WRegion *ry = &m->reg[y];
            double c[3] = { ry->floor_h, ry->ceil_h, 0 };
            for (int t = 0; t < 2; t++)
                for (int d = -1; d <= 1; d++) {
                    double h = c[t] + d * 0.01;
                    if (h > lo && h < hi && ns < caps) hs[ns++] = h;
                }
            if (ry->ceil_h > ry->floor_h && (!seen_top || ry->ceil_h > mv->top)) { mv->top = ry->ceil_h; seen_top = 1; }
        }
        if (mv->top < hi) mv->top = hi;
        float bmin[3] = { 1e30f, 1e30f, 1e30f }, bmax[3] = { -1e30f, -1e30f, -1e30f };
        WOut t; memset(&t, 0, sizeof(t)); t.fn = tex; t.user = user; t.map = map; t.dyn = 1;
        wout_seed(&t, mv, base);
        for (int i = 0; i < ns; i++) {
            wout_clear(&t);
            mover_set(m, mv, hs[i]);
            mover_emit(&t, m, mv);
            mover_learn(mv, &t, bmin, bmax);
        }
        free(hs);
        /* at rest */
        wout_clear(&t);
        mover_set(m, mv, mv->a);
        mover_emit(&t, m, mv);
        for (int j = 0; j < mv->ntx; j++) {
            WMovTex *x = &mv->tx[j];
            x->cap = (x->cap + WLD_MOV_SPARE + 2) / 3 * 3;
            const WBucket *b = NULL;
            for (int i = 0; i < t.n; i++) if (t.b[i].code == x->code) b = &t.b[i];
            *out = G3D_XREALLOC(*out, (size_t)(n + 1) * sizeof(G3DWldPart));
            G3DWldPart *p = &(*out)[n++];
            memset(p, 0, sizeof(*p));
            p->code = x->code; p->tex = x->tex; p->alpha = b ? b->alpha : x->alpha; p->n = x->cap; p->mover = k + 1;
            p->v = (G3DVertex *)malloc((size_t)x->cap * sizeof(G3DVertex));
            mover_fill(p->v, x->cap, b, bmin, bmax);
        }
        wout_free(&t);
        /* its box in the plan */
        mv->x0 = mv->z0 = 1e30; mv->x1 = mv->z1 = -1e30;
        for (int fi = 0; fi < m->nface; fi++) {
            const WFace *f = &m->face[fi];
            if (f->region != mv->region) continue;
            const WLoop *l = &m->loop[f->outer];
            for (int j = 0; j < l->count; j++) {
                const WPt *p = &m->pt[he_org(m, m->loop_he[l->first + j])];
                if (p->x < mv->x0) mv->x0 = p->x; if (p->x > mv->x1) mv->x1 = p->x;
                if (p->y < mv->z0) mv->z0 = p->y; if (p->y > mv->z1) mv->z1 = p->y;
            }
        }
        if (mv->x1 < mv->x0) { mv->x0 = mv->x1 = mv->z0 = mv->z1 = 0; }
    }
    return n;
}

int g3d_wld_geometry(const G3DWldMap *map, g3d_wld_texture_fn tex, void *user, G3DWldPart **parts) {
    if (parts) *parts = NULL;
    if (!map) return -1;
    movers_free();
    WOut o; memset(&o, 0, sizeof(o)); o.fn = tex; o.user = user; o.map = map;
    WBuilt B;
    wld_build_all(map, &o, &B);
    int n = 0;
    G3DWldPart *out = (G3DWldPart *)calloc((size_t)(o.n ? o.n : 1), sizeof(G3DWldPart));
    for (int i = 0; i < o.n; i++) {
        WBucket *b = &o.b[i];
        if (b->n < 3) continue;
        out[n].code = b->code; out[n].tex = b->tex; out[n].v = b->v; out[n].n = b->n; out[n].alpha = b->alpha;
        b->v = NULL;
        n++;
    }
    n = movers_prepare(&B, &o, tex, user, map, &out, n);
    wout_free(&o);
    wbuilt_free(&g_last);
    g_last = B;
    for (int k = 0; k < g_nmov; k++) {                          /* their boxes, now that the map is the last one */
        WMover *mv = &g_mov[k];
        mv->box = g3d_collider_add_box(0, 0, 0, 0, 0, 0);
        if (mv->kind == G3D_WLD_MOVE_SLIDE) {
            mv->wbox[0] = g3d_collider_add_box(0, 0, 0, 0, 0, 0);
            mv->wbox[1] = g3d_collider_add_box(0, 0, 0, 0, 0, 0);
            mv->nwbox = 2;
        }
        if (mv->kind == G3D_WLD_MOVE_CABIN) {
            mv->cbox = g3d_collider_add_box(0, 0, 0, 0, 0, 0);
            const WMap *m = &g_last.layer[mv->layer];
            for (int i = 0; i < mv->nhe && mv->nwbox < 8; i++) {
                int h = mv->he[i * 3], y = mv->he[i * 3 + 2];
                if (y >= 0 && m->reg[y].ceil_h > m->reg[y].floor_h) continue;
                const WPt *p = &m->pt[he_org(m, h)], *q = &m->pt[he_dst(m, h)];
                if (fabs(p->x - q->x) > 1e-6 && fabs(p->y - q->y) > 1e-6) continue;
                mv->wbox[mv->nwbox++] = g3d_collider_add_box(0, 0, 0, 0, 0, 0);
            }
        }
        mover_box(mv);
    }
    if (parts) *parts = out; else g3d_wld_geometry_free(out, n);
    return n;
}

void g3d_wld_geometry_free(G3DWldPart *parts, int n) {
    if (!parts) return;
    for (int i = 0; i < n; i++) free(parts[i].v);
    free(parts);
}

G3DModel *g3d_wld_build(const G3DWldMap *map, g3d_wld_texture_fn tex, void *user, const char *name) {
    if (!map) return NULL;
    if (!name) name = map->title;
    G3DWldPart *parts;
    int np = g3d_wld_geometry(map, tex, user, &parts);
    if (np <= 0) {
        g3d_wld_geometry_free(parts, np);
        g3d_log(G3D_LOG_ERROR, "wld has no geometry: %s\n", name);
        return NULL;
    }
    G3DMesh *meshes = (G3DMesh *)calloc((size_t)np, sizeof(G3DMesh));
    void **textures = (void **)calloc((size_t)np, sizeof(void *));
    int nout = 0, ntris = 0;
    for (int i = 0; i < np; i++) {
        G3DWldPart *b = &parts[i];
        uint32_t *idx = (uint32_t *)malloc((size_t)b->n * sizeof(uint32_t));
        for (int k = 0; k < b->n; k++) idx[k] = (uint32_t)k;
        char mname[32]; snprintf(mname, sizeof(mname), "wld_%d", b->code);
        G3DMesh *mesh = g3d_mesh_create(mname, b->v, (uint32_t)b->n, idx, (uint32_t)b->n);
        free(idx);
        if (!mesh) continue;
        meshes[nout] = *mesh; g3d_handle_del(mesh); free(mesh);
        g3d_mesh_calculate_bounds(&meshes[nout]);
        g3d_mesh_upload_gpu(&meshes[nout]);
        textures[nout] = b->tex;
        meshes[nout].blend_alpha = b->alpha;                        /* glass */
        if (b->mover > 0 && b->mover <= g_nmov) {                   /* a door or a lift: its vertices change */
            meshes[nout].wld_dynamic = 1;
            WMover *mv = &g_mov[b->mover - 1];
            for (int j = 0; j < mv->ntx; j++) if (mv->tx[j].code == b->code) mv->tx[j].mesh = nout;
        }
        ntris += b->n / 3;
        nout++;
    }
    g3d_wld_geometry_free(parts, np);

    G3DModel *model = (G3DModel *)calloc(1, sizeof(G3DModel));
    g3d_handle_add(G3D_HT_G3DModel, model);
    model->meshes = meshes;
    model->mesh_count = (uint32_t)nout;
    model->mesh_textures = textures;
    model->albedo_texture = textures[0];
    strncpy(model->filepath, name, sizeof(model->filepath) - 1);
    g3d_model_calculate_bounds(model);
    g_mov_model = g_nmov ? model : NULL;

    int npt, nreg, nedge, nface, nlight;
    wld_stats(&g_last, &npt, &nreg, &nedge, &nface, &nlight);
    g3d_log(G3D_LOG_INFO, "WLD loaded: %s (%d layers, %d points, %d regions, %d walls, %d faces, %d textures, %d triangles, %d lights)\n",
            name, g_last.nlayer, npt, nreg, nedge, nface, nout, ntris, nlight);
    return model;
}

G3DModel *g3d_wld_load(const char *path, float scale, g3d_wld_texture_fn tex, void *user) {
    G3DWldMap *map = g3d_wldmap_load(path, scale);
    if (!map) return NULL;
    G3DModel *model = g3d_wld_build(map, tex, user, path);
    g3d_wldmap_free(map);
    return model;
}

int g3d_wld_flag_count(void) { return g_last.nflag; }
int g3d_wld_sky_code(void) { return g_last.sky; }

/* the face under plan point (x, y): the smallest one that contains it and not in one of its holes */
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

static int layer_heights(const WMap *m, double x, double z, float *floor_y, float *ceil_y) {
    if (!m->nface) return 0;
    int f = wld_face_at(m, x, z);
    if (f < 0) return 0;
    const WRegion *r = &m->reg[m->face[f].region];
    if (floor_y) *floor_y = (float)(r->floor_h + m->elev);
    if (ceil_y) *ceil_y = (float)(r->ceil_h + m->elev);
    return 1;
}

int g3d_wld_heights(float x, float z, float *floor_y, float *ceil_y) {
    if (!g_last.nlayer) return 0;
    return layer_heights(&g_last.layer[0], x, z, floor_y, ceil_y);
}

/* ---- queries with a height: the map can have several floors over the same point ---- */
#define WLD_FEET 0.05      /* a point this far under a floor still stands on it */

/* the sector a point stands in: the highest floor at (x, z) that is not above y */
static int wld_locate(const WBuilt *B, double x, double y, double z, int *layer, int *region, double *floor_y) {
    int found = 0; double best = -HUGE_VAL;
    for (int li = 0; li < B->nlayer; li++) {
        const WMap *m = &B->layer[li];
        if (!m->nface) continue;
        int f = wld_face_at(m, x, z);
        if (f < 0) continue;
        const WRegion *r = &m->reg[m->face[f].region];
        if (!r->floor_tex || r->ceil_h <= r->floor_h) continue;
        double fy = r->floor_h + m->elev;
        if (fy <= y + WLD_FEET && fy > best) { best = fy; found = 1; if (layer) *layer = li; if (region) *region = m->face[f].region; }
    }
    if (found && floor_y) *floor_y = best;
    return found;
}

float g3d_wld_floor_at(float x, float y, float z) {
    double f;
    return wld_locate(&g_last, x, y, z, NULL, NULL, &f) ? (float)f : -G3D_WLD_NONE;
}

float g3d_wld_ceil_at(float x, float y, float z) {
    double best = HUGE_VAL;
    for (int li = 0; li < g_last.nlayer; li++) {
        const WMap *m = &g_last.layer[li];
        if (!m->nface) continue;
        int f = wld_face_at(m, x, z);
        if (f < 0) continue;
        const WRegion *r = &m->reg[m->face[f].region];
        if (r->ceil_h <= r->floor_h) continue;
        double c = r->ceil_h + m->elev;
        if (r->ceil_tex && c >= y - WLD_FEET && c < best) best = c;
        if (r->floor_tex) {                                     /* a floor of a layer above: its underside */
            double under = r->floor_h - (r->slab > 0 ? r->slab : 0.0) + m->elev;
            if (r->floor_h + m->elev > y + WLD_FEET && under < best) best = under;
        }
    }
    return best == HUGE_VAL ? G3D_WLD_NONE : (float)best;
}

int g3d_wld_tag_at(float x, float y, float z) {
    int li, r;
    if (!wld_locate(&g_last, x, y, z, &li, &r, NULL)) return -1;
    return g_last.layer[li].reg[r].tag;
}

/* ---- checks ------------------------------------------------------------------ */
typedef struct { G3DWldIssue *v; int n, cap; } WIssues;

static void issue_add(WIssues *is, int kind, int level, int layer, int sector, int other_layer, int other_sector,
                      double x, double z, const char *text) {
    /* one report per pair of sectors and kind */
    for (int i = 0; i < is->n; i++) {
        const G3DWldIssue *o = &is->v[i];
        if (o->kind == kind && o->layer == layer && o->sector == sector && o->other_layer == other_layer &&
            o->other_sector == other_sector && sector >= 0) return;
    }
    if (is->n >= is->cap) { is->cap = is->cap ? is->cap * 2 : 32; is->v = G3D_XREALLOC(is->v, (size_t)is->cap * sizeof(G3DWldIssue)); }
    G3DWldIssue *o = &is->v[is->n++];
    o->kind = kind; o->level = level; o->layer = layer; o->sector = sector;
    o->other_layer = other_layer; o->other_sector = other_sector; o->x = x; o->z = z;
    snprintf(o->text, sizeof(o->text), "%s", text);
}

static double orient(const WPt *a, const WPt *b, const WPt *c) { return (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x); }
static int on_segment(const WPt *a, const WPt *b, const WPt *p) {
    return fmin(a->x, b->x) <= p->x && p->x <= fmax(a->x, b->x) && fmin(a->y, b->y) <= p->y && p->y <= fmax(a->y, b->y);
}

/* two walls of a layer that cross or overlap (sharing an end is fine) */
static void check_crossings(WIssues *is, const WMap *m, int li) {
    for (int i = 0; i < m->nedge; i++) {
        const WEdge *e = &m->edge[i];
        const WPt *a = &m->pt[e->a], *b = &m->pt[e->b];
        double x0 = fmin(a->x, b->x), x1 = fmax(a->x, b->x), y0 = fmin(a->y, b->y), y1 = fmax(a->y, b->y);
        for (int j = i + 1; j < m->nedge; j++) {
            const WEdge *g = &m->edge[j];
            const WPt *c = &m->pt[g->a], *d = &m->pt[g->b];
            if (fmax(c->x, d->x) < x0 || fmin(c->x, d->x) > x1 || fmax(c->y, d->y) < y0 || fmin(c->y, d->y) > y1) continue;
            int shared = (e->a == g->a) + (e->a == g->b) + (e->b == g->a) + (e->b == g->b);
            double o1 = orient(a, b, c), o2 = orient(a, b, d), o3 = orient(c, d, a), o4 = orient(c, d, b);
            int bad = 0;
            if (shared == 0) {
                if (((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0)) && ((o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0))) bad = 1;
                else if ((o1 == 0 && on_segment(a, b, c)) || (o2 == 0 && on_segment(a, b, d)) ||
                         (o3 == 0 && on_segment(c, d, a)) || (o4 == 0 && on_segment(c, d, b))) bad = 1;   /* touches */
            } else if (shared == 1 && o1 == 0 && o2 == 0) {
                /* in line with a common end: they overlap if the other ends lie on the same side of it */
                int s = (e->a == g->a || e->a == g->b) ? e->a : e->b;
                const WPt *p = &m->pt[s], *u = &m->pt[e->a == s ? e->b : e->a], *v = &m->pt[g->a == s ? g->b : g->a];
                if ((u->x - p->x) * (v->x - p->x) + (u->y - p->y) * (v->y - p->y) > 0) bad = 1;
            }
            if (bad) {
                char t[160];
                snprintf(t, sizeof t, "walls cross or overlap in layer %d", li);
                issue_add(is, G3D_WLD_ISSUE_CROSSING, G3D_LOG_ERROR, li, -1, li, -1, (a->x + b->x) * 0.5, (a->y + b->y) * 0.5, t);
            }
        }
    }
}

/* the triangles of a face, as point indices into c->tri (c->ntri indices); free(c->tri) afterwards */
static void face_cut(const WMap *m, const WFace *f, ECut *c) {
    int nr = 1 + f->nholes;
    double **pts = (double **)malloc((size_t)nr * sizeof(double *));
    int **ids = (int **)malloc((size_t)nr * sizeof(int *)), *cnt = (int *)malloc((size_t)nr * sizeof(int));
    for (int k = 0; k < nr; k++) {
        const WLoop *l = &m->loop[k == 0 ? f->outer : f->holes[k - 1]];
        pts[k] = (double *)malloc((size_t)l->count * 2 * sizeof(double));
        ids[k] = (int *)malloc((size_t)l->count * sizeof(int));
        cnt[k] = l->count;
        for (int j = 0; j < l->count; j++) {
            int v = he_org(m, m->loop_he[l->first + j]);
            pts[k][2 * j] = m->pt[v].x; pts[k][2 * j + 1] = m->pt[v].y; ids[k][j] = v;
        }
    }
    memset(c, 0, sizeof(*c));
    e_cut(c, pts, ids, cnt, nr);
    for (int k = 0; k < nr; k++) { free(pts[k]); free(ids[k]); }
    free(pts); free(ids); free(cnt);
}

/* points inside a face: the centres of its triangles */
static int face_samples(const WMap *m, const WFace *f, double *xy, int max) {
    ECut c;
    face_cut(m, f, &c);
    int n = 0;
    for (int t = 0; t + 2 < c.ntri && n < max; t += 3) {
        const WPt *a = &m->pt[c.tri[t]], *b = &m->pt[c.tri[t + 1]], *d = &m->pt[c.tri[t + 2]];
        xy[2 * n] = (a->x + b->x + d->x) / 3; xy[2 * n + 1] = (a->y + b->y + d->y) / 3; n++;
    }
    free(c.tri);
    return n;
}

#define WLD_CHECK_EPS 0.005   /* metres: closer than this is the same height */

/* the lowest height (world) up to which the walls around face fi close it: what a gap above its ceiling would be
   seen through. A neighbour shows its walls up to its ceiling (up to its top, if it is a block); the void: nothing. */
static double face_rim(const WMap *m, int fi) {
    const WFace *f = &m->face[fi];
    double rim = 1e30;
    for (int k = 0; k <= f->nholes; k++) {
        const WLoop *l = &m->loop[k == 0 ? f->outer : f->holes[k - 1]];
        for (int j = 0; j < l->count; j++) {
            int t = m->he_face[m->loop_he[l->first + j] ^ 1];
            int r = t >= 0 ? m->face[t].region : -1;
            if (r < 0) return -1e30;
            const WRegion *rg = &m->reg[r];
            double top = rg->ceil_h <= rg->floor_h ? rg->floor_h : rg->ceil_h;
            if (top + m->elev < rim) rim = top + m->elev;
        }
    }
    return rim;
}

/* sector u of layer lu over sector d (face fd) of layer ld, met at plan point (x, z); nearest: no layer in between
   has a floor there (only then can a gap between the two be seen) */
static void check_pair(WIssues *is, const WBuilt *B, int lu, int u, int ld, int d, int fd, int nearest, double x, double z) {
    const WMap *mu = &B->layer[lu], *md = &B->layer[ld];
    const WRegion *ru = &mu->reg[u], *rd = &md->reg[d];
    if (ru->ceil_h <= ru->floor_h || rd->ceil_h <= rd->floor_h) return;
    if (rd->move) return;                 /* a door or a cabin: its ceiling moves, and a cabin runs up its shaft */
    double up_floor = ru->floor_h + mu->elev, under = up_floor - ru->slab;
    double dn_floor = rd->floor_h + md->elev, dn_ceil = rd->ceil_h + md->elev;
    char t[160];
    if (dn_floor > under + WLD_CHECK_EPS) {
        snprintf(t, sizeof t, "layer %d sector %d is under layer %d sector %d, but higher", ld, d, lu, u);
        issue_add(is, G3D_WLD_ISSUE_LAYERS_CROSS, G3D_LOG_ERROR, ld, d, lu, u, x, z, t);
    } else if (ru->floor_tex && dn_ceil > under + WLD_CHECK_EPS) {
        snprintf(t, sizeof t, "the ceiling of layer %d sector %d goes into the slab of layer %d sector %d", ld, d, lu, u);
        issue_add(is, G3D_WLD_ISSUE_CEIL_IN_SLAB, G3D_LOG_ERROR, ld, d, lu, u, x, z, t);
    } else if (nearest && ru->floor_tex && rd->ceil_tex && dn_ceil < under - WLD_CHECK_EPS &&
               face_rim(md, fd) < under - WLD_CHECK_EPS) {                   /* a gap that can be seen */
        snprintf(t, sizeof t, "a gap of %.2f m between the ceiling of layer %d sector %d and the slab of layer %d sector %d",
                 under - dn_ceil, ld, d, lu, u);
        issue_add(is, G3D_WLD_ISSUE_GAP_UNDER_SLAB, G3D_LOG_WARN, ld, d, lu, u, x, z, t);
    }
}

int g3d_wld_check(const G3DWldMap *map, G3DWldIssue **out) {
    if (out) *out = NULL;
    if (!map) return 0;
    WIssues is; memset(&is, 0, sizeof(is));
    char t[160];
    /* what the file says */
    for (int li = 0; li < map->nlayer; li++) {
        const G3DWldLayer *L = &map->layer[li];
        for (int i = 0; i < L->nwall; i++) {
            const G3DWldWall *w = &L->wall[i];
            if (w->v0 < 0 || w->v0 >= L->nvert || w->v1 < 0 || w->v1 >= L->nvert) {
                snprintf(t, sizeof t, "wall %d of layer %d names a vertex that does not exist", i, li);
                issue_add(&is, G3D_WLD_ISSUE_BAD_VERTEX, G3D_LOG_ERROR, li, -1, li, i, 0, 0, t);
            } else if (L->vert[w->v0].x == L->vert[w->v1].x && L->vert[w->v0].z == L->vert[w->v1].z) {
                snprintf(t, sizeof t, "wall %d of layer %d has no length", i, li);
                issue_add(&is, G3D_WLD_ISSUE_ZERO_WALL, G3D_LOG_WARN, li, -1, li, i, L->vert[w->v0].x, L->vert[w->v0].z, t);
            }
        }
    }
    /* what the builder sees */
    WOut o; memset(&o, 0, sizeof(o));
    WBuilt B;
    WBuilt keep = g_last; memset(&g_last, 0, sizeof(g_last));      /* the queries keep the map they had */
    WMover *keep_mov = g_mov; int keep_nmov = g_nmov; G3DModel *keep_model = g_mov_model;
    g_mov = NULL; g_nmov = 0;
    wld_build_all(map, &o, &B);
    for (int i = 0; i < g_nmov; i++) { free(g_mov[i].he); free(g_mov[i].tx); }   /* (they have no boxes) */
    free(g_mov);
    g_mov = keep_mov; g_nmov = keep_nmov; g_mov_model = keep_model;
    g_last = keep;
    for (int i = 0; i < o.n; i++) free(o.b[i].v);
    free(o.b);
    for (int li = 0; li < B.nlayer; li++) check_crossings(&is, &B.layer[li], li);
    /* layers over layers: sample each face of one and look what the other has there */
    double xy[2 * 64];
    for (int la = 0; la < B.nlayer; la++) {
        const WMap *ma = &B.layer[la];
        for (int fi = 0; fi < ma->nface; fi++) {
            const WFace *f = &ma->face[fi];
            if (f->region < 0) continue;
            int ns = face_samples(ma, f, xy, 64);
            for (int k = 0; k < ns; k++)
                for (int lb = 0; lb < B.nlayer; lb++) {
                    if (lb == la) continue;
                    const WMap *mb = &B.layer[lb];
                    int g = wld_face_at(mb, xy[2 * k], xy[2 * k + 1]);
                    if (g < 0 || mb->face[g].region < 0) continue;
                    /* the higher layer of the two is the one on top */
                    int lo = la < lb ? la : lb, hi = la < lb ? lb : la, nearest = 1;
                    for (int lm = lo + 1; lm < hi && nearest; lm++) {
                        int h = wld_face_at(&B.layer[lm], xy[2 * k], xy[2 * k + 1]);
                        int r = h >= 0 ? B.layer[lm].face[h].region : -1;
                        if (r >= 0 && B.layer[lm].reg[r].floor_tex) nearest = 0;
                    }
                    if (la > lb) check_pair(&is, &B, la, f->region, lb, mb->face[g].region, g, nearest, xy[2 * k], xy[2 * k + 1]);
                    else         check_pair(&is, &B, lb, mb->face[g].region, la, f->region, fi, nearest, xy[2 * k], xy[2 * k + 1]);
                }
        }
    }
    for (int i = 0; i < B.nflag; i++) {
        const WFlag *fl = &B.flag[i];
        const WMap *m = &B.layer[fl->layer];
        if (!m->nface || wld_face_at(m, fl->x, fl->z) < 0) {
            snprintf(t, sizeof t, "flag %d of layer %d is outside every sector", fl->number, fl->layer);
            issue_add(&is, G3D_WLD_ISSUE_FLAG_OUTSIDE, G3D_LOG_WARN, fl->layer, -1, fl->layer, fl->number, fl->x, fl->z, t);
        }
    }
    wbuilt_free(&B);
    if (out) *out = is.v; else free(is.v);
    return is.n;
}

int g3d_wld_flag(int number, float *x, float *y, float *z) {
    for (int i = 0; i < g_last.nflag; i++) {
        const WFlag *fl = &g_last.flag[i];
        if (fl->number != number) continue;
        float fx = (float)fl->x, fz = (float)fl->z, fy = (float)g_last.layer[fl->layer].elev;
        layer_heights(&g_last.layer[fl->layer], fx, fz, &fy, NULL);
        if (x) *x = fx;
        if (y) *y = fy;
        if (z) *z = fz;
        return 1;
    }
    return 0;
}

/* ---- the objects of the map ---- */
int g3d_wld_object_count(void) { return g_last.nobj; }
const char *g3d_wld_dir(void) { return g_last.dir; }

const G3DWldObject *g3d_wld_object(int i, float pos[3]) {
    if (i < 0 || i >= g_last.nobj) return NULL;
    const WObj *w = &g_last.obj[i];
    if (pos) {
        float fy = (float)g_last.layer[w->layer].elev;
        layer_heights(&g_last.layer[w->layer], w->o.x, w->o.z, &fy, NULL);   /* on the floor under it */
        pos[0] = (float)w->o.x; pos[1] = fy + w->o.y; pos[2] = (float)w->o.z;
    }
    return &w->o;
}

int g3d_wld_object_find(const char *name) {
    if (!name || !*name) return -1;
    for (int i = 0; i < g_last.nobj; i++) if (!strcmp(g_last.obj[i].o.name, name)) return i;
    return -1;
}

/* the size of a zone, 0 = 2 m */
static double zone_size(float v) { return v > 0 ? v : 2.0; }

static int zone_holds(int i, float x, float y, float z) {
    float p[3];
    const G3DWldObject *o = g3d_wld_object(i, p);
    double a = o->yaw * WLD_DEG, c = cos(a), sn = sin(a);
    double dx = x - p[0], dz = z - p[2];
    double lx = dx * c - dz * sn, lz = dx * sn + dz * c;     /* into the zone, turned back */
    if (fabs(lx) > zone_size(o->sx) * 0.5 || fabs(lz) > zone_size(o->sz) * 0.5) return 0;
    return y >= p[1] - 0.05 && y <= p[1] + zone_size(o->sy);
}

int g3d_wld_zone_at(float x, float y, float z, int from) {
    for (int i = from < 0 ? 0 : from; i < g_last.nobj; i++)
        if (g_last.obj[i].o.kind == G3D_WLD_OBJ_ZONE && zone_holds(i, x, y, z)) return i;
    return -1;
}

/* ---- doors made of a model: they turn on a hinge ---- */
void g3d_wld_object_set_box(int i, const float mn[3], const float mx[3]) {
    if (i < 0 || i >= g_last.nobj || !mn || !mx || !(mx[0] > mn[0]) || !(mx[2] >= mn[2])) return;
    memcpy(g_last.obj[i].bmn, mn, sizeof(float) * 3); memcpy(g_last.obj[i].bmx, mx, sizeof(float) * 3);
}
static double door_open(const WObj *w) { return w->o.p0 != 0 ? w->o.p0 : 90.0; }
static double door_speed(const WObj *w) { return w->o.p1 > 0 ? w->o.p1 : 120.0; }
/* the door open `ang` degrees: where its entity goes (plan x, z), its yaw, and its hinge and free edge in plan */
static void door_pose(const WObj *w, double ang, double P[2], double *yaw, double H[2], double T[2]) {
    int right = (w->o.flags & G3D_WLD_OBJ_HINGE_R) != 0;
    double hx = right ? w->bmx[0] : w->bmn[0], fx = right ? w->bmn[0] : w->bmx[0], hz = (w->bmn[2] + w->bmx[2]) * 0.5;
    double a0 = w->o.yaw * WLD_DEG, a = (w->o.yaw + ang) * WLD_DEG;
    double c0 = cos(a0), s0 = sin(a0), c = cos(a), sn = sin(a);
    double h[2] = { w->o.x + hx * c0 + hz * s0, w->o.z - hx * s0 + hz * c0 };        /* the hinge does not move */
    double p[2] = { h[0] - (hx * c + hz * sn), h[1] - (-hx * sn + hz * c) };
    if (P) { P[0] = p[0]; P[1] = p[1]; }
    if (yaw) *yaw = w->o.yaw + ang;
    if (H) { H[0] = h[0]; H[1] = h[1]; }
    if (T) { T[0] = p[0] + fx * c + hz * sn; T[1] = p[1] - fx * sn + hz * c; }
}
static double seg_dist(double x, double z, const double a[2], const double b[2]) {
    double dx = b[0] - a[0], dz = b[1] - a[1], l = dx * dx + dz * dz;
    double t = l > 0 ? ((x - a[0]) * dx + (z - a[1]) * dz) / l : 0;
    if (t < 0) t = 0; if (t > 1) t = 1;
    double ex = a[0] + t * dx - x, ez = a[1] + t * dz - z;
    return sqrt(ex * ex + ez * ez);
}
/* how far a point is from the leaf (plan), and whether it is at the height of the door */
static double door_dist(int i, double ang, float x, float y, float z) {
    float p[3];
    g3d_wld_object(i, p);
    const WObj *w = &g_last.obj[i];
    if (y < p[1] + w->bmn[1] - 1.0 || y > p[1] + w->bmx[1]) return 1e30;
    double H[2], T[2];
    door_pose(w, ang, NULL, NULL, H, T);
    return seg_dist(x, z, H, T);
}
int g3d_wld_door_pose(int i, float pos[3], float *yaw) {
    if (i < 0 || i >= g_last.nobj || g_last.obj[i].o.kind != G3D_WLD_OBJ_DOOR) return 0;
    double P[2], a;
    float p[3];
    g3d_wld_object(i, p);
    door_pose(&g_last.obj[i], g_last.obj[i].ang, P, &a, NULL, NULL);
    if (pos) { pos[0] = (float)P[0]; pos[1] = p[1]; pos[2] = (float)P[1]; }
    if (yaw) *yaw = (float)a;
    return 1;
}
float g3d_wld_door_angle(int i) { return i >= 0 && i < g_last.nobj ? (float)g_last.obj[i].ang : 0.0f; }
static void door_use(WObj *w) {
    if (w->dstate == 0 || w->dstate == 3) w->dstate = 1;
    else w->dstate = 3;
}
/* the nearest door within reach, -1 */
static int door_near(float x, float y, float z, float reach, double *dist) {
    int best = -1; double bd = 1e30;
    for (int i = 0; i < g_last.nobj; i++) {
        if (g_last.obj[i].o.kind != G3D_WLD_OBJ_DOOR) continue;
        double d = door_dist(i, g_last.obj[i].ang, x, y, z);
        if (d <= reach && d < bd) { bd = d; best = i; }
    }
    if (dist) *dist = bd;
    return best;
}
/* a character the leaf would hit open `ang` degrees */
static int door_hits(int i, double ang) {
    for (int id = 1; id < g3d_char_max(); id++) {
        float x, y, z, r, h;
        if (!g3d_char_info(id, &x, &y, &z, &r, &h)) continue;
        if (door_dist(i, ang, x, y + 0.1f, z) < r + 0.02) return 1;
    }
    return 0;
}
static void doors_frame(double dt) {
    for (int i = 0; i < g_last.nobj; i++) {
        WObj *w = &g_last.obj[i];
        if (w->o.kind != G3D_WLD_OBJ_DOOR) continue;
        if (w->o.flags & G3D_WLD_OBJ_AUTO) {          /* it opens to whoever comes up to it */
            int near = 0;
            for (int id = 1; id < g3d_char_max() && !near; id++) {
                float x, y, z, r, h;
                if (g3d_char_info(id, &x, &y, &z, &r, &h) && door_dist(i, 0.0, x, y + 0.1f, z) < 1.4) near = 1;
            }
            if (near && (w->dstate == 0 || w->dstate == 3)) w->dstate = 1;
            if (near && w->dstate == 2) w->timer = 3.0;
            if (w->dstate == 2) { w->timer -= dt; if (w->timer <= 0) w->dstate = 3; }
        }
        if (w->dstate != 1 && w->dstate != 3) continue;
        double target = w->dstate == 1 ? door_open(w) : 0.0, step = door_speed(w) * dt;
        double na = w->ang < target ? (w->ang + step > target ? target : w->ang + step) : (w->ang - step < target ? target : w->ang - step);
        if (na != w->ang && door_hits(i, na)) {        /* somebody in the way: shutting, it opens again; opening, it waits */
            if (w->dstate == 3) w->dstate = 1;
            continue;
        }
        w->ang = na;
        if (na == target) { w->dstate = w->dstate == 1 ? 2 : 0; w->timer = 3.0; }
    }
}

/* ---- what zones do when someone comes in ---- */
static void zones_frame(void) {
    int n = g3d_char_max(); if (n > 64) n = 64;
    for (int i = 0; i < g_last.nobj; i++) {
        WObj *w = &g_last.obj[i];
        if (w->o.kind != G3D_WLD_OBJ_ZONE || !w->o.action) continue;
        for (int id = 1; id < n; id++) {
            float x, y, z, r, h;
            uint64_t bit = (uint64_t)1 << id;
            int in = g3d_char_info(id, &x, &y, &z, &r, &h) && zone_holds(i, x, y, z);
            if (!in) { w->inside &= ~bit; continue; }
            if (w->inside & bit) continue;
            w->inside |= bit;
            if ((w->o.flags & G3D_WLD_OBJ_ONCE) && w->done) continue;
            w->done = 1;
            if (w->o.action == G3D_WLD_ZONE_START) g3d_wld_mover_start(w->o.target);
            else if (w->o.action == G3D_WLD_ZONE_TELEPORT) {
                float fx, fy, fz;
                if (g3d_wld_flag(w->o.target, &fx, &fy, &fz)) { g3d_char_set_position(id, fx, fy + 0.05f, fz); w->inside &= ~bit; }
            }
        }
    }
}

/* ---- lights of the covered rooms, added to the frame's lights (clustered grid) ---- */
static float g_wld_light_k = 0.0f;
static float g_wld_light_rgb[3] = { 1.0f, 0.90f, 0.75f };
#define WLD_LIGHT_VIEW 120.0f

void g3d_wld_set_lights(float strength, float r, float g, float b) {
    g_wld_light_k = strength < 0 ? 0 : strength;
    if (r > 0 || g > 0 || b > 0) { g_wld_light_rgb[0] = r; g_wld_light_rgb[1] = g; g_wld_light_rgb[2] = b; }
}
int g3d_wld_light_count(void) {
    int n = 0;
    for (int i = 0; i < g_last.nlayer; i++) n += g_last.layer[i].nlight;
    return n;
}

void g3d_wld_frame_lights(Vec3 cam) {
    if (g_wld_light_k <= 0.0f) return;
    for (int li = 0; li < g_last.nlayer; li++) {
        const WMap *m = &g_last.layer[li];
        for (int i = 0; i < m->nlight; i++) {
            const float *L = m->light + i * 4;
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
}

/* ---- doors and lifts at run time ----------------------------------------------------------------------------------- */
/* distance in plan from (x, z) to the box of a mover (0 inside) */
static double mover_dist(const WMover *mv, double x, double z) {
    double dx = x < mv->x0 ? mv->x0 - x : (x > mv->x1 ? x - mv->x1 : 0);
    double dz = z < mv->z0 ? mv->z0 - z : (z > mv->z1 ? z - mv->z1 : 0);
    return sqrt(dx * dx + dz * dz);
}
/* the lowest and highest a character can stand and still reach it */
static void mover_span(const WMover *mv, double *y0, double *y1) {
    double e = mv->layer < g_last.nlayer ? g_last.layer[mv->layer].elev : 0.0;
    const WRegion *r = mv->layer < g_last.nlayer ? &g_last.layer[mv->layer].reg[mv->region] : NULL;
    double lo = mv->a < mv->b ? mv->a : mv->b, hi = mv->a < mv->b ? mv->b : mv->a;
    if ((mv->kind == G3D_WLD_MOVE_DOOR || mv->kind == G3D_WLD_MOVE_SLIDE) && r) { lo = r->floor_h; hi = r->floor_h; }
    *y0 = lo + e - 1.0; *y1 = hi + e + 0.6;
}
/* a cabin asked to go to a stop (it goes when its doors are closed; on its way, it remembers one more) */
/* a call (a button, or a landing door) to a stop: it is remembered until the cabin opens there */
static void cabin_call(WMover *c, int stop) {
    if (stop < 0 || stop >= c->nstops) return;
    c->calls |= 1u << stop;
}
/* where to go, as a real lift: the nearest call ahead in the direction it goes, else it turns round; -1 if none.
   ahead_only: while moving it does not turn round (it will at the end of its run) */
static int cabin_next(WMover *c, int ahead_only) {
    for (int pass = 0; pass < 2; pass++) {
        int best = -1; double bd = 1e30;
        for (int i = 0; i < c->nstops; i++) {
            if (!(c->calls & (1u << i))) continue;
            double d = (c->stops[i] - c->v) * c->dir;
            if (d > (ahead_only ? -1e-6 : 1e-4) && d < bd) { bd = d; best = i; }   /* moving: a stop it is reaching counts */
        }
        if (best >= 0 || ahead_only) return best;
        c->dir = -c->dir;
    }
    return -1;
}
/* the stop of a cabin in front of a landing door */
static int cabin_stop_of(const WMover *c, const WMover *d) {
    if (d->layer >= g_last.nlayer || c->layer >= g_last.nlayer) return -1;
    double h = g_last.layer[d->layer].elev + g_last.layer[d->layer].reg[d->region].floor_h - g_last.layer[c->layer].elev;
    int best = -1; double bd = 0.6;
    for (int i = 0; i < c->nstops; i++) if (fabs(c->stops[i] - h) < bd) { bd = fabs(c->stops[i] - h); best = i; }
    return best;
}
/* use: at rest it goes; moved, it comes back; on its way back it turns round. A landing door calls its cabin; inside a
   cabin, it goes to the next floor (up, and down from the top). */
static void mover_use(WMover *mv) {
    if (mv->cabin >= 0 && mv->cabin < g_nmov) { WMover *c = &g_mov[mv->cabin]; cabin_call(c, cabin_stop_of(c, mv)); return; }
    if (mv->kind == G3D_WLD_MOVE_CABIN) {
        if (mv->state == 1) return;
        if (mv->si + mv->dir < 0 || mv->si + mv->dir >= mv->nstops) mv->dir = -mv->dir;
        cabin_call(mv, mv->si + mv->dir);
        return;
    }
    if (mv->state == 0 || mv->state == 3) mv->state = 1;
    else if (mv->state == 2) mv->state = 3;
}

int g3d_wld_mover_count(void) { return g_nmov; }
float g3d_wld_mover_value(int i) {
    if (i < 0 || i >= g_nmov || g_mov[i].layer >= g_last.nlayer) return 0.0f;
    return (float)(g_mov[i].v + g_last.layer[g_mov[i].layer].elev);
}

static int mover_near(float x, float y, float z, float reach) {
    int best = -1; double bd = 1e30;
    for (int k = 0; k < g_nmov; k++) {
        double y0, y1, d = mover_dist(&g_mov[k], x, z);
        mover_span(&g_mov[k], &y0, &y1);
        if (d > reach || y < y0 || y > y1) continue;
        if (g_mov[k].kind == G3D_WLD_MOVE_CABIN && d <= 0) { best = k; break; }   /* inside a cabin: its buttons */
        if (d < bd) { bd = d; best = k; }
    }
    return best;
}
/* a door made of a model nearer than the mover k: its index, else -1 */
static int door_first(float x, float y, float z, float reach, int k) {
    double dd;
    int j = door_near(x, y, z, reach, &dd);
    if (j < 0) return -1;
    if (k >= 0 && (g_mov[k].kind == G3D_WLD_MOVE_CABIN || mover_dist(&g_mov[k], x, z) < dd)) return -1;
    return j;
}
int g3d_wld_use(float x, float y, float z, float reach) {
    int k = mover_near(x, y, z, reach), j = door_first(x, y, z, reach, k);
    if (j >= 0) { door_use(&g_last.obj[j]); return 1; }
    if (k < 0) return 0;
    mover_use(&g_mov[k]);
    return 1;
}
int g3d_wld_usable(float x, float y, float z, float reach) {
    int k = mover_near(x, y, z, reach), j = door_first(x, y, z, reach, k);
    if (j >= 0) return g_last.obj[j].dstate == 1 || g_last.obj[j].dstate == 2 ? G3D_WLD_USABLE_CLOSE : G3D_WLD_USABLE_OPEN;
    if (k < 0) return 0;
    if (g_mov[k].cabin >= 0) return G3D_WLD_USABLE_CALL;
    switch (g_mov[k].kind) {
        case G3D_WLD_MOVE_DOOR: case G3D_WLD_MOVE_SLIDE:
                                 return g_mov[k].state == 1 || g_mov[k].state == 2 ? G3D_WLD_USABLE_CLOSE : G3D_WLD_USABLE_OPEN;
        case G3D_WLD_MOVE_LIFT:  return G3D_WLD_USABLE_LIFT;
        default:                 return G3D_WLD_USABLE_CABIN;
    }
}

int g3d_wld_mover_start(int tag) {
    int n = 0;
    for (int k = 0; k < g_nmov; k++) if (g_mov[k].tag == tag && g_mov[k].cabin < 0) { mover_use(&g_mov[k]); n++; }
    for (int i = 0; i < g_last.nobj; i++)
        if (g_last.obj[i].o.kind == G3D_WLD_OBJ_DOOR && g_last.obj[i].o.tag == tag) { door_use(&g_last.obj[i]); n++; }
    return n;
}

/* the cabin with that tag: send it to stop `stop` (0 = the lowest); its stop now (-1 moving or no such cabin) */
static WMover *cabin_by_tag(int tag) {
    for (int k = 0; k < g_nmov; k++) if (g_mov[k].kind == G3D_WLD_MOVE_CABIN && g_mov[k].tag == tag) return &g_mov[k];
    return NULL;
}
int g3d_wld_lift_call(int tag, int stop) {
    WMover *c = cabin_by_tag(tag);
    if (!c || stop < 0 || stop >= c->nstops) return 0;
    cabin_call(c, stop);
    return 1;
}
int g3d_wld_lift_stop(int tag) {
    WMover *c = cabin_by_tag(tag);
    return (c && c->state != 1) ? c->si : -1;
}
int g3d_wld_lift_stops(int tag) {
    WMover *c = cabin_by_tag(tag);
    return c ? c->nstops : 0;
}
/* for a panel of buttons: the floor to show (the stop nearest to where it is, also on its way), where it is going
   (1 up, -1 down, 0 still) and the stops it has been called to (bit n = stop n) */
int g3d_wld_lift_floor(int tag) {
    WMover *c = cabin_by_tag(tag);
    if (!c) return -1;
    int best = 0;
    for (int i = 1; i < c->nstops; i++) if (fabs(c->stops[i] - c->v) < fabs(c->stops[best] - c->v)) best = i;
    return best;
}
int g3d_wld_lift_dir(int tag) {
    WMover *c = cabin_by_tag(tag);
    return c && c->state == 1 ? (c->stops[c->target] > c->v ? 1 : -1) : 0;
}
int g3d_wld_lift_calls(int tag) {
    WMover *c = cabin_by_tag(tag);
    return c ? (int)c->calls : 0;
}
/* the tag of the cabin the point (x, y, z) is in (its feet on the cabin floor, within its walls); -1 if none */
int g3d_wld_lift_at(float x, float y, float z) {
    for (int k = 0; k < g_nmov; k++) {
        const WMover *c = &g_mov[k];
        if (c->kind != G3D_WLD_MOVE_CABIN || c->layer >= g_last.nlayer) continue;
        double f = c->v + g_last.layer[c->layer].elev;
        if (mover_dist(c, x, z) <= 0 && y > f - 0.3 && y < f + c->hgt) return c->tag;
    }
    return -1;
}

void g3d_wld_model_freed(void *model) { if (model && model == (void *)g_mov_model) g_mov_model = NULL; }

/* a character in the way: inside its plan (with its radius) and between y0 and y1 (world) */
static int mover_char_in(const WMover *mv, double grow, double y0, double y1, int standing) {
    for (int id = 1; id < g3d_char_max(); id++) {
        float x, y, z, r, h;
        if (!g3d_char_info(id, &x, &y, &z, &r, &h)) continue;
        if (mover_dist(mv, x, z) > r + grow) continue;
        if (standing) { if (fabs(y - y0) < 0.15) return 1; continue; }
        if (y + h > y0 && y < y1) return 1;
    }
    return 0;
}

static void mover_rebuild(WMover *mv) {
    if (!g_mov_model) return;
    WMap *m = &g_last.layer[mv->layer];
    WOut t; memset(&t, 0, sizeof(t)); t.dyn = 1;
    wout_seed(&t, mv, NULL);
    mover_emit(&t, m, mv);
    for (int j = 0; j < mv->ntx; j++) {
        const WMovTex *x = &mv->tx[j];
        if (x->mesh < 0 || x->mesh >= (int)g_mov_model->mesh_count) continue;
        G3DMesh *mesh = &g_mov_model->meshes[x->mesh];
        if (!mesh->vertices || (int)mesh->vertex_count != x->cap) continue;
        const WBucket *b = NULL;
        for (int i = 0; i < t.n; i++) if (t.b[i].code == x->code) b = &t.b[i];
        /* keep the two dots of its bounds: they are after the triangles it had */
        float bmin[3], bmax[3];
        memcpy(bmin, mesh->aabb_min, sizeof(bmin)); memcpy(bmax, mesh->aabb_max, sizeof(bmax));
        mover_fill(mesh->vertices, x->cap, b, bmin, bmax);
        g3d_mesh_update_gpu(mesh);
        mesh->rt_dirty = 1;
    }
    wout_free(&t);
}

/* open the landing doors of cabin k at its stop si */
static void cabin_open(int k, const WMover *c) {
    for (int j = 0; j < g_nmov; j++) {
        WMover *d = &g_mov[j];
        if (d->cabin != k || cabin_stop_of(c, d) != c->si) continue;
        if (d->state == 0 || d->state == 3) d->state = 1;
        else if (d->state == 2) d->timer = d->wait;
    }
}
#define WLD_CABIN_GO 1.5       /* seconds: with somewhere to go, its open doors wait at most this */
static void cabin_frame(int k, WMover *c, WMap *m, double dt) {
    (void)m;
    if (c->state != 1) {
        if (!c->calls) return;
        if (c->calls & (1u << c->si)) { c->calls &= ~(1u << c->si); cabin_open(k, c); return; }   /* here: it opens */
        int closed = 1;                                         /* it goes when its doors are closed */
        for (int j = 0; j < g_nmov; j++) {
            WMover *d = &g_mov[j];
            if (d->cabin != k || d->state == 0) continue;
            closed = 0;
            if (d->state == 2 && d->timer > WLD_CABIN_GO) d->timer = WLD_CABIN_GO;
        }
        if (!closed) return;
        c->target = cabin_next(c, 0);
        if (c->target < 0) { c->calls = 0; return; }
        c->state = 1;
    } else {
        int t = cabin_next(c, 1);                               /* a nearer floor called on its way */
        if (t >= 0) c->target = t;
    }
    double target = c->stops[c->target], v = c->v, step = c->speed * dt;
    double nv = v < target ? (v + step > target ? target : v + step) : (v - step < target ? target : v - step);
    if (fabs(nv - target) < 1e-6) nv = target;
    if (nv != v) { mover_set(&g_last.layer[c->layer], c, nv); mover_rebuild(c); mover_box(c); }
    if (nv == target) {
        c->si = c->target; c->target = -1; c->state = 0;
        c->calls &= ~(1u << c->si);
        cabin_open(k, c);
    }
}

void g3d_wld_frame_movers(double seconds) {
    static double last = -1.0;
    double dt = last < 0 ? 0.0 : seconds - last;
    last = seconds;
    if (dt < 0) dt = 0; if (dt > 0.1) dt = 0.1;
    doors_frame(dt);
    zones_frame();
    for (int k = 0; k < g_nmov; k++) {
        WMover *mv = &g_mov[k];
        if (mv->layer >= g_last.nlayer) continue;
        WMap *m = &g_last.layer[mv->layer];
        double e = m->elev;
        if (mv->kind == G3D_WLD_MOVE_CABIN) { cabin_frame(k, mv, m, dt); continue; }
        /* automatic: a door opens to whoever comes up to it; a lift goes when someone steps on it */
        if (mv->autom) {
            double y0, y1; mover_span(mv, &y0, &y1);
            if (mv->kind == G3D_WLD_MOVE_DOOR || mv->kind == G3D_WLD_MOVE_SLIDE) {
                int near = mover_char_in(mv, 1.2, y0, y1, 0);
                if (near && (mv->state == 0 || mv->state == 3)) mv->state = 1;
                if (near && mv->state == 2) mv->timer = mv->wait;
            } else {
                int on = mover_char_in(mv, -0.05, mv->v + e, 0, 1);
                if (on && mv->armed && (mv->state == 0 || mv->state == 2)) { mover_use(mv); mv->armed = 0; }
                if (!on) mv->armed = 1;
            }
        }
        if (mv->state == 2 && mv->wait > 0) {
            mv->timer -= dt;
            if (mv->timer <= 0) mv->state = 3;
        }
        if (mv->state != 1 && mv->state != 3) continue;
        double target = mv->state == 1 ? mv->b : mv->a, v = mv->v, step = mv->speed * dt;
        double nv = v < target ? (v + step > target ? target : v + step) : (v - step < target ? target : v - step);
        /* a door does not come down on anybody: it goes back up */
        if (mv->kind == G3D_WLD_MOVE_DOOR && nv < v && mover_char_in(mv, 0.0, nv + e, mv->top + e, 0)) { mv->state = 1; continue; }
        if (mv->kind == G3D_WLD_MOVE_SLIDE && nv < v) {         /* nor does a sliding one shut on anybody */
            const WRegion *r = &m->reg[mv->region];
            if (mover_char_in(mv, 0.0, r->floor_h + e, r->ceil_h + e, 0)) { mv->state = 1; continue; }
        }
        if (nv != v) {
            mover_set(m, mv, nv);
            mover_rebuild(mv);
            mover_box(mv);
        }
        if (nv == target) {
            if (mv->state == 1) { mv->state = 2; mv->timer = mv->wait; }
            else mv->state = 0;
        }
    }
}

/* ---- one layer for the editor ---- */
struct G3DWldPlan { WMap m; double *xz; int *sector; int ntri; };

G3DWldPlan *g3d_wld_plan(const G3DWldMap *map, int layer) {
    if (!map || layer < 0 || layer >= map->nlayer) return NULL;
    G3DWldPlan *p = (G3DWldPlan *)calloc(1, sizeof(G3DWldPlan));
    double texel = map->texel > 0 && isfinite(map->texel) ? map->texel : 1.0 / 40.0;
    wld_from_layer(&p->m, &map->layer[layer], texel);
    wld_graph(&p->m);
    int cap = 0;
    for (int fi = 0; fi < p->m.nface; fi++) {
        const WFace *f = &p->m.face[fi];
        if (f->region < 0) continue;
        ECut c;
        face_cut(&p->m, f, &c);
        int nt = c.ntri / 3;
        if (p->ntri + nt > cap) {
            cap = (p->ntri + nt) * 2 + 16;
            p->xz = G3D_XREALLOC(p->xz, (size_t)cap * 6 * sizeof(double));
            p->sector = G3D_XREALLOC(p->sector, (size_t)cap * sizeof(int));
        }
        for (int t = 0; t < nt; t++) {
            for (int k = 0; k < 3; k++) {
                const WPt *q = &p->m.pt[c.tri[3 * t + k]];
                p->xz[6 * p->ntri + 2 * k] = q->x; p->xz[6 * p->ntri + 2 * k + 1] = q->y;
            }
            p->sector[p->ntri++] = f->region;
        }
        free(c.tri);
    }
    return p;
}

void g3d_wld_plan_free(G3DWldPlan *p) {
    if (!p) return;
    wmap_free(&p->m);
    free(p->xz); free(p->sector); free(p);
}

int g3d_wld_plan_sector_at(const G3DWldPlan *p, double x, double z) {
    if (!p || !p->m.nface) return -1;
    int f = wld_face_at(&p->m, x, z);
    return f >= 0 ? p->m.face[f].region : -1;
}

int g3d_wld_plan_triangles(const G3DWldPlan *p, const double **xz, const int **sector) {
    if (xz) *xz = p ? p->xz : NULL;
    if (sector) *sector = p ? p->sector : NULL;
    return p ? p->ntri : 0;
}

int g3d_wld_plan_wall_sides(const G3DWldPlan *p, double ax, double az, double bx, double bz, int *s1, int *s2) {
    if (s1) *s1 = -1;
    if (s2) *s2 = -1;
    if (!p || !p->m.he_face) return 0;
    const WMap *m = &p->m;
    int a = -1, b = -1;
    for (int i = 0; i < m->npt && (a < 0 || b < 0); i++) {
        if (m->pt[i].x == ax && m->pt[i].y == az) a = i;
        if (m->pt[i].x == bx && m->pt[i].y == bz) b = i;
    }
    if (a < 0 || b < 0) return 0;
    for (int e = 0; e < m->nedge; e++)
        if ((m->edge[e].a == a && m->edge[e].b == b) || (m->edge[e].a == b && m->edge[e].b == a)) {
            if (s1) *s1 = he_region(m, 2 * e);
            if (s2) *s2 = he_region(m, 2 * e + 1);
            return 1;
        }
    return 0;
}
