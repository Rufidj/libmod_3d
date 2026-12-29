/* The .wld format with layers: what is written is read back the same, blocks and fields of other versions are
   skipped or filled with 0, and a broken file is refused without crashing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "libmod_3d_wldmap.h"
#include "libmod_3d_wldedit.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

/* a map with two layers: a room and a smaller room over it */
static G3DWldMap *two_floors(void) {
    G3DWldMap *m = g3d_wldmap_new(0.025f);
    m->sky = 47;
    strcpy(m->title, "casa");
    strcpy(m->fpg, "graficos/casa.fpg");
    for (int f = 0; f < 2; f++) {
        G3DWldLayer *l = g3d_wldmap_add_layer(m, f ? "Planta 1" : "Planta 0", f * 3.25f);
        double s = f ? 4.0 : 6.0;
        int v[4] = { g3d_wldmap_add_vertex(l, 0, 0), g3d_wldmap_add_vertex(l, s, 0),
                     g3d_wldmap_add_vertex(l, s, s), g3d_wldmap_add_vertex(l, 0, s) };
        G3DWldSector sec = { 0.0f, 3.0f, 10 + f, 20 + f, 7 * f };
        if (!f) { sec.slope = G3D_WLD_SLOPE_FLOOR | G3D_WLD_SLOPE_CEIL; sec.slope_dir = 45.0f; sec.floor_to = 0.5f; sec.ceil_to = 3.5f; }
        if (f) { sec.move = G3D_WLD_MOVE_LIFT | G3D_WLD_MOVE_AUTO; sec.move_to = 1.25f; sec.move_speed = 1.5f; sec.move_wait = 4.0f; sec.key = G3D_WLD_KEY_RED; }
        int r = g3d_wldmap_add_sector(l, &sec);
        for (int i = 0; i < 4; i++) {
            G3DWldWall w = { v[i], v[(i + 1) % 4], r, -1, 0, 30 + i, 0, 1.5f * i, -2.0f, i, i == 2 ? G3D_WLD_WALL_PANE : 0 };
            g3d_wldmap_add_wall(l, &w);
        }
        g3d_wldmap_add_flag(l, 1.0 + f, 2.0, f + 1);
        G3DWldObject ob = { G3D_WLD_OBJ_MODEL + f, 1.25 + f, -3.5, 0.75f, 90.0f, -10.0f, 5.0f, 1.5f, 2.0f, 0.5f,
                            0.25f, 0.5f, 1.0f, 3.0f, 7.5f, 40 + f, G3D_WLD_OBJ_SOLID, "silla", "modelos/silla.glb" };
        g3d_wldmap_add_object(l, &ob);
        if (f) { ob.kind = G3D_WLD_OBJ_ZONE; ob.name[0] = 0; ob.path[0] = 0; g3d_wldmap_add_object(l, &ob); }
    }
    G3DWldTex glass = { 1000, G3D_WLD_TEX_GRAPH, 31, 0, 0.0f, 0.35f, "" }, water = { 1001, G3D_WLD_TEX_ANIM, 84, 10, 8.0f, 0, "" };
    G3DWldTex png = { 1002, G3D_WLD_TEX_PNG, 0, 0, 0.0f, 0, "texturas/moqueta.png" };
    g3d_wldmap_set_tex(m, &glass); g3d_wldmap_set_tex(m, &water); g3d_wldmap_set_tex(m, &png);
    return m;
}

static int same_map(const G3DWldMap *a, const G3DWldMap *b) {
    if (a->nlayer != b->nlayer || a->texel != b->texel || a->sky != b->sky || strcmp(a->title, b->title) || strcmp(a->fpg, b->fpg)) return 0;
    if (a->ntex != b->ntex) return 0;
    for (int i = 0; i < a->ntex; i++) {
        const G3DWldTex *x = &a->tex[i], *y = &b->tex[i];
        if (x->code != y->code || x->kind != y->kind || x->first != y->first || x->count != y->count || x->fps != y->fps ||
            x->alpha != y->alpha || strcmp(x->path, y->path)) return 0;
    }
    for (int i = 0; i < a->nlayer; i++) {
        const G3DWldLayer *x = &a->layer[i], *y = &b->layer[i];
        if (strcmp(x->name, y->name) || x->elevation != y->elevation) return 0;
        if (x->nvert != y->nvert || x->nsector != y->nsector || x->nwall != y->nwall || x->nflag != y->nflag) return 0;
        if (memcmp(x->vert, y->vert, (size_t)x->nvert * sizeof(*x->vert))) return 0;
        if (memcmp(x->sector, y->sector, (size_t)x->nsector * sizeof(*x->sector))) return 0;
        if (memcmp(x->wall, y->wall, (size_t)x->nwall * sizeof(*x->wall))) return 0;
        for (int k = 0; k < x->nflag; k++)
            if (x->flag[k].x != y->flag[k].x || x->flag[k].z != y->flag[k].z || x->flag[k].number != y->flag[k].number) return 0;
        if (x->nobj != y->nobj) return 0;
        for (int k = 0; k < x->nobj; k++) {
            const G3DWldObject *p = &x->obj[k], *q = &y->obj[k];
            if (p->kind != q->kind || p->x != q->x || p->z != q->z || p->y != q->y || p->yaw != q->yaw || p->pitch != q->pitch ||
                p->roll != q->roll || p->sx != q->sx || p->sy != q->sy || p->sz != q->sz || p->r != q->r || p->g != q->g ||
                p->b != q->b || p->p0 != q->p0 || p->p1 != q->p1 || p->tag != q->tag || p->flags != q->flags ||
                strcmp(p->name, q->name) || strcmp(p->path, q->path)) return 0;
        }
    }
    return 1;
}

/* ---- building files by hand -------------------------------------------------- */
typedef struct { unsigned char b[4096]; long n; } Buf;
static void put(Buf *w, const void *p, long n) { memcpy(w->b + w->n, p, (size_t)n); w->n += n; }
static void u32(Buf *w, uint32_t u) { unsigned char c[4] = { (unsigned char)u, (unsigned char)(u >> 8), (unsigned char)(u >> 16), (unsigned char)(u >> 24) }; put(w, c, 4); }
static void f32(Buf *w, float f) { uint32_t u; memcpy(&u, &f, 4); u32(w, u); }
static void f64(Buf *w, double d) { uint64_t u; memcpy(&u, &d, 8); u32(w, (uint32_t)u); u32(w, (uint32_t)(u >> 32)); }
static long begin(Buf *w, const char *tag) { put(w, tag, 4); long at = w->n; u32(w, 0); return at; }
static void end(Buf *w, long at) { uint32_t u = (uint32_t)(w->n - at - 4); memcpy(w->b + at, &u, 4); }   /* little endian host */

int main(void) {
    /* 1. write, read, write: the same map and the same bytes; saved to a file as well */
    G3DWldMap *m = two_floors();
    unsigned char *a, *b; long na, nb;
    CHECK(g3d_wldmap_write(m, &a, &na));
    G3DWldMap *r = g3d_wldmap_read(a, na, 0);
    CHECK(r && same_map(m, r));
    CHECK(r && g3d_wldmap_write(r, &b, &nb) && nb == na && !memcmp(a, b, (size_t)na));
    CHECK(m->layer[1].nobj == 2 && r && r->layer[1].nobj == 2 && !strcmp(r->layer[0].obj[0].path, "modelos/silla.glb"));
    CHECK(r && r->layer[1].sector[0].key == G3D_WLD_KEY_RED && r->layer[0].sector[0].key == 0);   /* the key it needs */
    if (r) { free(b); g3d_wldmap_free(r); }
    {   /* a copied layer keeps its objects; removing one */
        G3DWldMap *c = g3d_wldmap_copy(m);
        CHECK(c && g3d_wldedit_copy_layer(c, 1, "copia", 9.0f) == 2 && c->layer[2].nobj == 2 && c->layer[2].obj[1].kind == G3D_WLD_OBJ_ZONE);
        CHECK(c && g3d_wldmap_remove_object(&c->layer[2], 0) && c->layer[2].nobj == 1 && c->layer[2].obj[0].kind == G3D_WLD_OBJ_ZONE);
        CHECK(c && !g3d_wldmap_remove_object(&c->layer[2], 1));
        g3d_wldmap_free(c);
    }
    CHECK(g3d_wldmap_find_tex(m, 1001) && g3d_wldmap_find_tex(m, 1001)->count == 10 && !g3d_wldmap_find_tex(m, 31));
    {   /* set replaces the one with the same code; remove takes it away */
        G3DWldTex t = *g3d_wldmap_find_tex(m, 1000); t.alpha = 0.5f;
        g3d_wldmap_set_tex(m, &t);
        CHECK(m->ntex == 3 && g3d_wldmap_find_tex(m, 1000)->alpha == 0.5f);
        G3DWldMap *c = g3d_wldmap_new(0.025f); g3d_wldmap_set_tex(c, &t);
        CHECK(g3d_wldmap_remove_tex(c, 1000) && c->ntex == 0 && !g3d_wldmap_remove_tex(c, 1000));
        g3d_wldmap_free(c);
    }
    CHECK(g3d_wldmap_save(m, "test_wld_format.wld"));
    G3DWldMap *f = g3d_wldmap_load("test_wld_format.wld", 0);
    CHECK(f && same_map(m, f));
    g3d_wldmap_free(f);
    FILE *tmp = fopen("test_wld_format.wld.tmp", "rb");
    CHECK(!tmp);                                          /* the temporary file is gone */
    if (tmp) fclose(tmp);
    remove("test_wld_format.wld");

    /* 2. cut anywhere: refused or read up to the cut, never a crash */
    for (long n = 0; n < na; n++) { G3DWldMap *c = g3d_wldmap_read(a, n, 0); g3d_wldmap_free(c); }
    /* every byte changed: the same */
    for (long i = 8; i < na; i++) {
        unsigned char keep = a[i];
        a[i] ^= 0xA5;
        G3DWldMap *c = g3d_wldmap_read(a, na, 0);
        g3d_wldmap_free(c);
        a[i] = keep;
    }
    free(a);
    g3d_wldmap_free(m);

    /* 3. other versions: unknown blocks, longer records (newer fields) and shorter ones (older) */
    Buf w; memset(&w, 0, sizeof(w));
    put(&w, "wld\x1a\x0d\x0a\x02\x00", 8);
    long at = begin(&w, "XTRA"); u32(&w, 123); end(&w, at);
    at = begin(&w, "INFO"); u32(&w, 1); u32(&w, 40);                  /* the INFO of the first version: no fpg */
    f32(&w, 0.05f); u32(&w, 9); { char t[32] = "viejo"; put(&w, t, 32); } end(&w, at);
    long capa = begin(&w, "CAPA");
    at = begin(&w, "HEAD"); u32(&w, 1); u32(&w, 36 + 4);
    { char name[32] = "Sotano"; put(&w, name, 32); } f32(&w, -3.0f); u32(&w, 0xDEADBEEF); end(&w, at);
    at = begin(&w, "NUEV"); u32(&w, 7); end(&w, at);
    at = begin(&w, "VERT"); u32(&w, 2); u32(&w, 16 + 8);
    f64(&w, 1.5); f64(&w, -2.25); f64(&w, 99.0); f64(&w, 3.0); f64(&w, 4.0); f64(&w, 99.0); end(&w, at);
    at = begin(&w, "SECT"); u32(&w, 1); u32(&w, 8); f32(&w, 0.5f); f32(&w, 2.5f); end(&w, at);
    at = begin(&w, "WALL"); u32(&w, 1); u32(&w, 16);
    u32(&w, 0); u32(&w, 1); u32(&w, 0); u32(&w, 5); end(&w, at);     /* back = 5: no such sector -> the void */
    end(&w, capa);
    G3DWldMap *o = g3d_wldmap_read(w.b, w.n, 0);
    CHECK(o && o->nlayer == 1);
    if (o && o->nlayer == 1) {
        const G3DWldLayer *l = &o->layer[0];
        CHECK(!strcmp(l->name, "Sotano") && l->elevation == -3.0f);
        CHECK(l->nvert == 2 && l->vert[0].x == 1.5 && l->vert[0].z == -2.25 && l->vert[1].x == 3.0 && l->vert[1].z == 4.0);
        CHECK(l->nsector == 1 && l->sector[0].floor_h == 0.5f && l->sector[0].ceil_h == 2.5f);
        CHECK(l->sector[0].floor_tex == 0 && l->sector[0].ceil_tex == 0 && l->sector[0].tag == 0 && l->sector[0].key == 0);
        CHECK(l->nwall == 1 && l->wall[0].v1 == 1 && l->wall[0].front == 0 && l->wall[0].back == -1 && l->wall[0].mid == 0);
        CHECK(o->texel == 0.05f && o->sky == 9 && !strcmp(o->title, "viejo") && o->fpg[0] == 0);
    }
    g3d_wldmap_free(o);

    /* 4. not a .wld, or a version that does not exist yet */
    CHECK(!g3d_wldmap_read((const unsigned char *)"hola mundo, esto no es un mapa", 30, 0));
    w.b[6] = 3;
    CHECK(!g3d_wldmap_read(w.b, w.n, 0));
    /* a list that says it has more than it holds */
    memset(&w, 0, sizeof(w));
    put(&w, "wld\x1a\x0d\x0a\x02\x00", 8);
    capa = begin(&w, "CAPA");
    at = begin(&w, "VERT"); u32(&w, 1000000); u32(&w, 16); f64(&w, 1.0); f64(&w, 2.0); end(&w, at);
    end(&w, capa);
    CHECK(!g3d_wldmap_read(w.b, w.n, 0));

    printf("%s\n", fails ? "test_wld_format: FAILED" : "test_wld_format: OK");
    return fails ? 1 : 0;
}
