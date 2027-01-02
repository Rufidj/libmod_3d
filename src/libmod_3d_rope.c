/*
 * libmod_3d_rope.c - Ropes (Verlet + fixed distances), drawn as a tube.
 *
 * The little sister of cloth: the same particles and the same rules,
 * but in a single row. It is drawn as a tube with few sides instead of a line,
 * because a one-pixel line vanishes edge-on and receives no light.
 */

#include "libmod_3d_rope.h"
#include "libmod_3d_cloth.h"     /* shares the pushes (g3d_push_apply) */
#include "libmod_3d_mesh.h"
#include "libmod_3d_entity.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_material.h"
#include "libmod_3d_texture.h"
#include "libmod_3d_math.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <SDL.h>
#include "g3d.h"            /* g3d_model_spawn */

#define MAX_ROPES 32
#define LADOS     6          /* tube sides: with 6 it already looks round */
#define ITERS     6          /* with the end-to-end sweep a few are enough */
#define SWING_G   12.0f      /* the pendulum of who hangs: a little quicker than true, it reads better */
#define STEP      0.4f       /* how far a hand reaches along a level rope */
#define MD        57295.78f  /* millidegrees in a radian */


/* who hangs from a rope */
typedef struct {
    int held, level;
    float wait;                          /* just let go: not taken again at once */
    float s;                             /* how far along the rope */
    Vec3 hand, before, down, vel;        /* where held, where a step ago, hands to feet, let-go speed */
    float dt;
    /* level: across it, the swing round it, and how far the weight drags it down */
    float px, pz, angle, spin, depth, depth_v, w, side;
    float angle_0, spin_0, s_0;          /* a step ago, to undo it */
    float hs[2], from[2], to[2], ht[2];  /* the hands along it */
    int trav, lead; float trav_t, dir, lean;
    int brach; float advance;             /* a stroke going along, and how far the body goes in it */
    Vec3 front;                          /* the way he faces, level */
    float face, want, turn;              /* hanging rope: where he faces, where he wants to, regrips made so far */
    float feet;                          /* hanging rope: how far under the hands the feet clamp it (0: they do not) */
    float grip_to;                       /* how far under the hands it is taut now: it goes to 'feet' little by little */
    Vec3 last_down;                      /* the line the rope was laid on a frame ago */
    int laid;                            /* the rope has been laid at least once since it was taken */
} Hang;

typedef struct {
    int active;
    int n;                   /* particulas */
    float *carga;            /* weight hanging at each point (consumed every frame) */
    float seg;               /* length of each segment */
    float radio;
    Vec3 *pos, *prev, *pinPos;
    unsigned char *pinned;
    G3DMesh *mesh;
    int entity, material;
    Vec3 wind; float windStr;
    float gravity, damp;
    /* properties */
    int grabbable, swing, full_turn, climbable, solid;
    float push, max_angle, climb, hang_len, floor;
    float *sag0;             /* its drop at each point when it was grabbed */
    int *piece;              /* the entities of the model that draws it */
    float piece_len;         /* how much of that model goes to a segment: stretched to fit it */
    float piece_hang;        /* what it has beyond that at each end, overlapping its neighbour */
    Hang h;
} Rope;

static Rope g_ropes[MAX_ROPES];

static Rope *get(int id) {
    if (id < 0 || id >= MAX_ROPES || !g_ropes[id].active) return NULL;
    return &g_ropes[id];
}

int g3d_rope_create(float ax, float ay, float az,
                    float bx, float by, float bz,
                    int segmentos, float grosor, float holgura) {
    int id = -1;
    for (int i = 1; i < MAX_ROPES; i++) if (!g_ropes[i].active) { id = i; break; }
    if (id < 0) return -1;
    if (segmentos < 2) segmentos = 2;
    if (segmentos > 400) segmentos = 400;
    if (grosor <= 0.0f) grosor = 0.05f;
    if (holgura < 0.0f) holgura = 0.0f;

    Rope *r = &g_ropes[id];
    memset(r, 0, sizeof(*r));
    r->n = segmentos + 1;
    r->radio = grosor;
    r->gravity = 9.8f;
    r->damp = 0.995f;
    r->swing = r->full_turn = r->climbable = r->solid = 1;
    r->push = 1.0f; r->max_angle = 70000.0f; r->climb = 1.1f; r->hang_len = 1.9f; r->floor = -1.0e9f;

    Vec3 a = vec3_make(ax, ay, az), b = vec3_make(bx, by, bz);
    Vec3 ab = vec3_sub(b, a);
    float dist = sqrtf(ab.x * ab.x + ab.y * ab.y + ab.z * ab.z);
    if (dist < 1e-4f) { ab = vec3_make(0.0f, -1.0f, 0.0f); dist = 1.0f; }
    /* the rope is LONGER than the distance between its ends: that is why it sags */
    r->seg = (dist * (1.0f + holgura)) / segmentos;

    r->pos    = (Vec3 *)malloc(r->n * sizeof(Vec3));
    r->prev   = (Vec3 *)malloc(r->n * sizeof(Vec3));
    r->pinPos = (Vec3 *)malloc(r->n * sizeof(Vec3));
    r->pinned = (unsigned char *)calloc(r->n, 1);
    r->carga  = (float *)calloc(r->n, sizeof(float));
    r->sag0   = (float *)calloc(r->n, sizeof(float));
    for (int i = 0; i < r->n; i++) {
        float t = (float)i / (r->n - 1);
        Vec3 p = vec3_add(a, vec3_scale(ab, t));
        /* it starts near the sag its spare length gives, so that it does not fall and bounce:
           for a shallow curve, about span * sqrt(3 slack / 8) in the middle */
        float level = 1.0f - fabsf(ab.y) / dist;            /* a hanging one has nowhere to sag */
        p.y -= sinf(t * 3.14159265f) * dist * fminf(0.5f, sqrtf(holgura * 0.375f)) * level;
        r->pos[i] = r->prev[i] = r->pinPos[i] = p;
    }
    /* both ends pinned: the normal case for a stretched rope */
    r->pinned[0] = 1;
    r->pinned[r->n - 1] = 1;

    /* ---- the mesh: a ring of SIDES vertices per particle ---- */
    int nv = r->n * LADOS;
    int ni = (r->n - 1) * LADOS * 6;
    G3DVertex *verts = (G3DVertex *)calloc(nv, sizeof(G3DVertex));
    uint32_t *idx = (uint32_t *)malloc((size_t)ni * sizeof(uint32_t));
    int ic = 0;
    for (int i = 0; i < r->n - 1; i++)
        for (int l = 0; l < LADOS; l++) {
            int l2 = (l + 1) % LADOS;
            int a0 = i * LADOS + l,  a1 = i * LADOS + l2;
            int b0 = (i + 1) * LADOS + l, b1 = (i + 1) * LADOS + l2;
            idx[ic++] = a0; idx[ic++] = b0; idx[ic++] = a1;
            idx[ic++] = a1; idx[ic++] = b0; idx[ic++] = b1;
        }
    r->mesh = g3d_mesh_create("rope", verts, nv, idx, ic);
    free(verts); free(idx);
    if (!r->mesh) { free(r->pos); free(r->prev); free(r->pinPos); free(r->pinned); free(r->carga); free(r->sag0); return -1; }
    g3d_mesh_upload_gpu(r->mesh);

    r->material = g3d_material_impl_create();
    g3d_material_impl_set_color(r->material, 1, 1, 1, 1);

    int scene = g3d_scene_impl_get_active();
    r->entity = g3d_entity_impl_spawn(scene, 0, 0, 0, 0);
    G3DEntity *ent = g3d_entity_impl_get(r->entity);
    if (ent) { ent->mesh = r->mesh; ent->material_id = r->material; }

    r->active = 1;
    return id;
}

void g3d_rope_pin(int rope, int extremo, int fijo) {
    Rope *r = get(rope); if (!r) return;
    int i = extremo ? r->n - 1 : 0;
    r->pinned[i] = fijo ? 1 : 0;
    if (fijo) r->pinPos[i] = r->pos[i];
}

void g3d_rope_pin_move(int rope, int punto, float x, float y, float z) {
    Rope *r = get(rope); if (!r) return;
    if (punto < 0 || punto >= r->n) return;
    r->pinned[punto] = 1;
    r->pinPos[punto] = vec3_make(x, y, z);
}

void g3d_rope_load(int rope, int punto, float peso) {
    Rope *r = get(rope); if (!r) return;
    if (punto < 0 || punto >= r->n || peso <= 0.0f) return;
    r->carga[punto] += peso;
}

void g3d_rope_set_wind(int rope, float x, float y, float z, float strength) {
    Rope *r = get(rope); if (!r) return;
    r->wind = vec3_make(x, y, z); r->windStr = strength;
}

void g3d_rope_set_texture(int rope, unsigned int gl_handle) {
    Rope *r = get(rope); if (!r) return;
    G3DMaterial *m = g3d_material_impl_get(r->material);
    if (!m) return;
    /* same as cloth: the GL handle is wrapped in a light texture so that
       drawing can pick it up */
    static G3DTexture wrap[MAX_ROPES];
    wrap[rope].gl_handle = gl_handle;
    wrap[rope].gpu_uploaded = 1;
    m->albedo_texture = gl_handle ? &wrap[rope] : NULL;
}

int g3d_rope_points(int rope) { Rope *r = get(rope); return r ? r->n : 0; }

int g3d_rope_point(int rope, int punto, float *x, float *y, float *z) {
    Rope *r = get(rope); if (!r) return 0;
    if (punto < 0 || punto >= r->n) return 0;
    if (x) *x = r->pos[punto].x;
    if (y) *y = r->pos[punto].y;
    if (z) *z = r->pos[punto].z;
    return 1;
}

/* ------------------------------------------------------------------ hanging from it */

static float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static float rest_length(const Rope *r) { return r->seg * (r->n - 1); }
static float span_of(const Rope *r) {
    Vec3 d = vec3_sub(r->pinPos[r->n - 1], r->pinPos[0]);
    return sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
}

/* the point at 's' of the straight line between the two ends of a level rope */
static Vec3 on_span(const Rope *r, float s) {
    return vec3_add(r->pinPos[0], vec3_scale(vec3_sub(r->pinPos[r->n - 1], r->pinPos[0]), s / span_of(r)));
}

/* how far a weight at 's' drags a level rope down: it barely stretches, so it goes
   where its two straight halves allow */
static float loaded_drop(const Rope *r, float s) {
    float len = span_of(r), total = rest_length(r);
    if (total < len * 1.03f) total = len * 1.03f;
    float a = s * total / len, b = total - a;
    float along = (a * a - b * b + len * len) / (2.0f * len);
    return sqrtf(fmaxf(0.0f, a * a - along * along));
}

/* the point at 's' of a held level rope */
static Vec3 level_point(const Rope *r, float s) {
    const Hang *h = &r->h;
    float len = span_of(r);
    float part = (s < h->s) ? s / fmaxf(0.1f, h->s) : (len - s) / fmaxf(0.1f, len - h->s);   /* 1 at the weight */
    part = clampf(part, 0.0f, 1.0f);
    float at = clampf(s / len, 0.0f, 1.0f) * (r->n - 1);
    int i = (int)at; if (i > r->n - 2) i = r->n - 2;
    float sag = r->sag0[i] + (r->sag0[i + 1] - r->sag0[i]) * (at - i);
    float side = h->side * part * h->w;
    Vec3 p = on_span(r, s);
    p.y -= sag * (1.0f - h->w) + h->depth * part * h->w;
    p.x += h->px * side; p.z += h->pz * side;
    return p;
}

int g3d_rope_grab(float x, float y, float z, float vx, float vy, float vz, float reach, float heading) {
    int best = 0; float best_d = reach, best_s = 0.0f;
    for (int id = 1; id < MAX_ROPES; id++) {
        Rope *r = get(id);
        if (!r || !r->grabbable || r->h.held || r->h.wait > 0.0f || !r->pinned[0]) continue;
        int level = r->pinned[r->n - 1];
        float len = level ? span_of(r) : rest_length(r);
        for (int i = 0; i < r->n; i++) {
            float s = level ? len * i / (r->n - 1) : r->seg * i;
            if (s < (level ? 0.6f : 1.0f) || (level && s > len - 0.6f)) continue;
            float dx = r->pos[i].x - x, dy = r->pos[i].y - y, dz = r->pos[i].z - z;
            float d = sqrtf(dx * dx + dy * dy * 0.5f + dz * dz);
            if (d < best_d) { best_d = d; best = id; best_s = s; }
        }
    }
    if (!best) return 0;
    Rope *r = &g_ropes[best]; Hang *h = &r->h;
    memset(h, 0, sizeof(*h));
    h->held = 1; h->laid = 0; h->level = r->pinned[r->n - 1]; h->s = best_s; h->dt = 1.0f / 60.0f;
    h->front = vec3_make(sinf(heading / MD), 0.0f, cosf(heading / MD));
    h->face = h->want = heading / MD;
    h->ht[0] = h->ht[1] = 1.0f;
    if (h->level) {
        Vec3 ab = vec3_sub(r->pinPos[r->n - 1], r->pinPos[0]);
        float d = sqrtf(ab.x * ab.x + ab.z * ab.z);
        if (d < 1e-5f) d = 1.0f;
        h->px = -ab.z / d; h->pz = ab.x / d;
        /* who holds it keeps facing the way it was going (or looking, if it came straight up) */
        float t = vx * h->px + vz * h->pz;
        if (fabsf(t) < 0.4f) t = h->front.x * h->px + h->front.z * h->pz;
        if (t > 0.0f) { h->px = -h->px; h->pz = -h->pz; }          /* the front is -(px,pz) */
        h->spin = (vx * h->px + vz * h->pz) / r->hang_len;
        h->face = h->want = atan2f(-h->px, -h->pz);
        h->front = vec3_make(sinf(h->face), 0.0f, cosf(h->face));
        float len = span_of(r);
        h->s = clampf(h->s, 0.6f, len - 0.6f);
        for (int i = 0; i < r->n; i++) r->sag0[i] = on_span(r, len * i / (r->n - 1)).y - r->pos[i].y;
        float at = h->s / len * (r->n - 1);
        int i = (int)at; if (i > r->n - 2) i = r->n - 2;
        h->depth = r->sag0[i] + (r->sag0[i + 1] - r->sag0[i]) * (at - i);
        h->depth_v = fmaxf(0.0f, -vy) * 0.4f;                      /* falling onto it, it gives faster */
        h->hs[0] = h->hs[1] = h->from[0] = h->from[1] = h->to[0] = h->to[1] = h->s;
        h->ht[0] = h->ht[1] = 1.0f;
        h->hand = level_point(r, h->s);
        h->down = vec3_make(0.0f, -1.0f, 0.0f);
    } else {
        float at = h->s / r->seg;
        int i = (int)at; if (i > r->n - 2) i = r->n - 2;
        h->hand = vec3_add(r->pos[i], vec3_scale(vec3_sub(r->pos[i + 1], r->pos[i]), at - i));
        h->before = vec3_make(h->hand.x - vx * h->dt, h->hand.y, h->hand.z - vz * h->dt);
        Vec3 d = vec3_sub(h->hand, r->pinPos[0]);
        float l = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
        h->down = (l > 1e-5f) ? vec3_scale(d, 1.0f / l) : vec3_make(0.0f, -1.0f, 0.0f);
    }
    return best;
}

/* the hands of a hanging rope, back on the circle of the rope above them */
static void to_radius(Rope *r) {
    Hang *h = &r->h;
    Vec3 d = vec3_sub(h->hand, r->pinPos[0]);
    float l = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    if (l < 1e-5f) { d = vec3_make(0.0f, -1.0f, 0.0f); l = 1.0f; }
    d = vec3_scale(d, 1.0f / l);
    float low = -cosf(clampf(r->max_angle, 0.0f, 170000.0f) / MD);   /* no higher than that */
    if (d.y > low) {
        float k = sqrtf(d.x * d.x + d.z * d.z);
        if (k > 1e-5f) { float f = sqrtf(1.0f - low * low) / k; d.x *= f; d.z *= f; d.y = low; }
    }
    h->hand = vec3_add(r->pinPos[0], vec3_scale(d, h->s));
    h->down = d;
}

static void hang_vertical(Rope *r, float ax, float az, float move, float dt) {
    Hang *h = &r->h;
    if (r->climbable) h->s -= clampf(move, -1.0f, 1.0f) * r->climb * dt;
    h->s = clampf(h->s, 1.0f, rest_length(r));
    /* the legs give a small push the way they are thrown: with the swing it grows. Not pushing, he lets it die */
    float d = sqrtf(ax * ax + az * az);
    float keep = !r->swing ? 0.96f : 1.0f - ((d > 0.001f) ? 0.06f : 0.9f) * dt;
    Vec3 v = vec3_scale(vec3_sub(h->hand, h->before), keep);
    h->before = h->hand;
    if (r->swing && d > 0.001f) {
        float f = 1.5f * r->push * fminf(1.0f, d) / d * dt * dt;
        v.x += ax * f; v.z += az * f;
        /* and hold him to that line: what he drifts across it dies, instead of carrying him round in ovals */
        float tx = -az / d, tz = ax / d, across = (v.x * tx + v.z * tz) * fminf(1.0f, 3.0f * dt);
        v.x -= tx * across; v.z -= tz * across;
    }
    v.y -= SWING_G * dt * dt;
    h->hand = vec3_add(h->hand, v);
    to_radius(r);
}

/* Round a hanging rope he does not spin like a weathercock: he goes round it a regrip at a time, one hand letting go
   and taking it again while the other holds, and stops with both on it. */
static void turn_round(Hang *h, float dt) {
    const float rate = 3.5f, each = 1.05f;       /* radians a second, and radians to a regrip */
    float left = atan2f(sinf(h->want - h->face), cosf(h->want - h->face));
    float part = h->turn - floorf(h->turn);
    if (fabsf(left) > 0.01f) {
        float by = fminf(fabsf(left), rate * dt);
        h->face += (left > 0.0f) ? by : -by;
        h->turn += by / each;
    } else if (part > 0.001f) {                  /* there: the hand that is off goes back */
        h->turn = fminf(ceilf(h->turn), h->turn + rate / each * dt);
    }
    part = h->turn - floorf(h->turn);
    int hand = (int)floorf(h->turn) & 1;
    h->ht[hand] = (part > 0.001f) ? part : 1.0f;
    h->ht[1 - hand] = 1.0f;
    h->front = vec3_make(sinf(h->face), 0.0f, cosf(h->face));
}

static void hang_level(Rope *r, float ax, float az, float move, float dt) {
    Hang *h = &r->h;
    float len = span_of(r);
    h->angle_0 = h->angle; h->spin_0 = h->spin; h->s_0 = h->s;
    float d = sqrtf(ax * ax + az * az);
    float push = (r->swing && d > 0.001f) ? (ax * h->px + az * h->pz) / d : 0.0f;
    h->spin -= SWING_G / r->hang_len * sinf(h->angle) * dt;
    /* in time with the swing it builds up, over several goes, until it carries round */
    if (fabsf(push) > 0.5f) h->spin += ((push > 0.0f ? 1.4f : -1.4f) * r->push - h->spin * 0.1f) * dt;
    else h->spin -= h->spin * 0.25f * dt;
    h->spin = clampf(h->spin, -7.0f, 7.0f);
    h->angle += h->spin * dt;
    if (r->full_turn) {
        if (h->angle > 3.14159265f) h->angle -= 6.2831853f;
        if (h->angle < -3.14159265f) h->angle += 6.2831853f;
    } else {
        float top = clampf(r->max_angle, 0.0f, 170000.0f) / MD;
        if (fabsf(h->angle) > top) { h->angle = clampf(h->angle, -top, top); h->spin = 0.0f; }
    }
    /* what the rope feels: the weight, and the pull of the circle gone round */
    float pull = clampf(cosf(h->angle) * 0.7f + 0.3f + h->spin * h->spin * r->hang_len / 40.0f, -0.4f, 1.3f);
    h->depth_v += ((loaded_drop(r, h->s) * pull - h->depth) * 70.0f - h->depth_v * 7.0f) * dt;
    h->depth += h->depth_v * dt;
    h->side += (sinf(h->angle) * 0.25f - h->side) * fminf(1.0f, dt * 8.0f);
    h->w = fminf(1.0f, h->w + dt * 6.0f);
    h->hand = level_point(r, h->s);

    /* along it, hand over hand: the hand on that side reaches out to make room, the
       body swings under it, and the other closes up */
    Vec3 ab = vec3_sub(r->pinPos[r->n - 1], r->pinPos[0]);
    float span = sqrtf(ab.x * ab.x + ab.z * ab.z);
    if (span < 1e-5f) span = 1.0f;
    float cx = ab.x / span, cz = ab.z / span;                     /* the way along it, level */
    /* the holder faces one of four ways: across it, to either side, or along it; the nearest to what is asked */
    {
        float ways[4] = { atan2f(-h->px, -h->pz), atan2f(h->px, h->pz), atan2f(cx, cz), atan2f(-cx, -cz) };
        float best = -2.0f, want = h->want;
        for (int i = 0; i < 4; i++) {
            float n = cosf(ways[i] - want);
            if (n > best) { best = n; h->want = ways[i]; }
        }
    }
    if (h->trav == 0) turn_round(h, dt);
    int turning = cosf(h->want - h->face) < 0.9999f || h->turn - floorf(h->turn) > 0.001f;
    float facing = sinf(h->want) * cx + cosf(h->want) * cz;      /* 1, -1: along it; 0: across */
    int along = fabsf(facing) > 0.7f;
    float fs = facing > 0.0f ? 1.0f : -1.0f;
    float sgn = (-cosf(h->want) * cx + sinf(h->want) * cz > 0.0f) ? 1.0f : -1.0f;   /* its right along it */
    if (h->trav == 0) h->brach = 0;
    if (h->trav == 0 && !turning) {
        if (along && r->climbable && fabsf(move) > 0.5f && fabsf(h->angle) < 0.7f) {
            /* going along it facing that way: the hand behind passes the other one and takes hold ahead */
            float p = move > 0.0f ? 1.0f : -1.0f;
            int back = (h->hs[0] * p < h->hs[1] * p) ? 0 : 1;
            float to = h->hs[1 - back] + p * 0.3f, mid = (to + h->hs[1 - back]) * 0.5f;
            if (to > 0.45f && to < len - 0.45f) {
                h->brach = 1; h->trav = 1; h->trav_t = 0.0f; h->dir = p; h->lead = back;
                h->advance = mid - h->s;
                h->from[back] = h->hs[back]; h->to[back] = to; h->ht[back] = 0.0f;
            }
        } else if (!along && r->climbable && fabsf(move) > 0.5f && fabsf(h->angle) < 0.7f) {
            float p = move > 0.0f ? 1.0f : -1.0f;
            if (h->s + p * STEP > 0.6f && h->s + p * STEP < len - 0.6f) {
                h->trav = 1; h->trav_t = 0.0f; h->dir = p;
                h->lead = (p * sgn > 0.0f) ? 1 : 0;
                h->from[h->lead] = h->hs[h->lead]; h->to[h->lead] = h->hs[h->lead] + p * STEP; h->ht[h->lead] = 0.0f;
            }
        }
    }
    {
        if (h->trav == 0) {                                      /* settled: each hand on its own side of the */
            /* body as it is turned now, so the arms never cross; one before the other once it faces along */
            float rc = -cosf(h->face) * cx + sinf(h->face) * cz;  /* how much its right lies along it */
            float ff = sinf(h->face) * cx + cosf(h->face) * cz >= 0.0f ? 1.0f : -1.0f;
            int ahead = (h->hs[0] * ff > h->hs[1] * ff) ? 0 : 1;
            for (int i = 0; i < 2; i++) {
                float dest = h->s + (i == 0 ? -0.22f : 0.22f) * rc;
                if (!turning) dest += (i == ahead ? 0.15f : -0.15f) * ff * (1.0f - fabsf(rc));
                h->hs[i] += (dest - h->hs[i]) * fminf(1.0f, dt * (turning ? 20.0f : 6.0f));
                h->from[i] = h->to[i] = h->hs[i]; h->ht[i] = turning ? h->ht[i] : 1.0f;
            }
        }
    }

    h->lean = 0.0f;
    if (h->trav > 0 && h->brach) {
        const float time = 0.45f;
        float step = fminf(dt, time - h->trav_t);
        h->trav_t += dt;
        float p = fminf(1.0f, h->trav_t / time);
        h->ht[h->lead] = p;
        h->hs[h->lead] = h->from[h->lead] + (h->to[h->lead] - h->from[h->lead]) * p * p * (3.0f - 2.0f * p);
        h->s = clampf(h->s + h->advance * step / time, 0.6f, len - 0.6f);
        h->lean = sinf(p * 3.14159265f) * (h->lead ? 1.0f : -1.0f);    /* the hips turn with the reach */
        if (p >= 1.0f) h->trav = 0;
    } else if (h->trav > 0) {
        float time = (h->trav == 2) ? 0.24f : 0.3f;
        h->trav_t += dt;
        float p = fminf(1.0f, h->trav_t / time);
        int hand = (h->trav == 3) ? 1 - h->lead : h->lead;
        if (h->trav != 2) {
            h->ht[hand] = p;
            h->hs[hand] = h->from[hand] + (h->to[hand] - h->from[hand]) * p * p * (3.0f - 2.0f * p);
        }
        /* the body: a little after the first hand, most of the way on the swing */
        h->s = clampf(h->s + h->dir * (h->trav == 2 ? 0.24f : 0.08f) * dt / time, 0.6f, len - 0.6f);
        h->lean = (h->trav == 1 ? p * 0.6f : (h->trav == 2 ? 0.6f + 0.4f * sinf(p * 3.14159265f) - 0.2f * p
                                                           : 0.4f * (1.0f - p))) * h->dir * sgn;
        if (p >= 1.0f) {
            h->trav++; h->trav_t = 0.0f;
            if (h->trav == 3) {
                hand = 1 - h->lead;
                h->from[hand] = h->hs[hand]; h->to[hand] = h->hs[h->lead] - h->dir * 0.44f; h->ht[hand] = 0.0f;
            }
            if (h->trav > 3) h->trav = 0;
        }
    }
    h->down = vec3_make(h->px * sinf(h->angle), -cosf(h->angle), h->pz * sinf(h->angle));
}

void g3d_rope_hang(int rope, float push_x, float push_z, float move, float dt) {
    Rope *r = get(rope);
    if (!r || !r->h.held || dt <= 0.0f) return;
    if (dt > 0.05f) dt = 0.05f;
    r->h.dt = dt;
    if (r->h.level) hang_level(r, push_x, push_z, move, dt);
    else { turn_round(&r->h, dt); hang_vertical(r, push_x, push_z, move, dt); }
}

void g3d_rope_hang_push(int rope, float x, float z) {
    Rope *r = get(rope);
    if (!r || !r->h.held) return;
    Hang *h = &r->h;
    if (h->level) {
        /* the rope cannot give way sideways: the step is undone, and the swing is spent */
        h->angle = h->angle_0; h->spin = -h->spin_0 * 0.3f; h->s = h->s_0;
        h->hand = level_point(r, h->s);
        h->down = vec3_make(h->px * sinf(h->angle), -cosf(h->angle), h->pz * sinf(h->angle));
        return;
    }
    float d = sqrtf(x * x + z * z);
    if (d < 0.0001f) return;
    float nx = x / d, nz = z / d;
    float vx = h->hand.x - h->before.x, vz = h->hand.z - h->before.z;
    float vn = vx * nx + vz * nz;
    if (vn < 0.0f) { vx -= nx * vn * 1.3f; vz -= nz * vn * 1.3f; }
    h->hand.x += x; h->hand.z += z;
    to_radius(r);
    h->before.x = h->hand.x - vx; h->before.z = h->hand.z - vz;
}

void g3d_rope_release(int rope) {
    if (!rope) { for (int id = 1; id < MAX_ROPES; id++) g3d_rope_release(id); return; }
    Rope *r = get(rope);
    if (!r || !r->h.held) return;
    Hang *h = &r->h;
    if (h->level) {
        float v = h->spin * r->hang_len;
        h->vel = vec3_make(h->px * v * cosf(h->angle), v * sinf(h->angle), h->pz * v * cosf(h->angle));
    } else {
        h->vel = vec3_scale(vec3_sub(h->hand, h->before), 1.0f / h->dt);
    }
    h->held = 0; h->wait = 0.8f;
}

/* the closest points of segments p0-p1 and q0-q1, as their parameters */
static void closest(Vec3 p0, Vec3 p1, Vec3 q0, Vec3 q1, float *s, float *t) {
    Vec3 d1 = vec3_sub(p1, p0), d2 = vec3_sub(q1, q0), r = vec3_sub(p0, q0);
    float a = vec3_dot(d1, d1), e = vec3_dot(d2, d2), f = vec3_dot(d2, r);
    if (a < 1e-9f) { *s = 0.0f; *t = e > 1e-9f ? clampf(f / e, 0.0f, 1.0f) : 0.0f; return; }
    float c = vec3_dot(d1, r);
    if (e < 1e-9f) { *t = 0.0f; *s = clampf(-c / a, 0.0f, 1.0f); return; }
    float b = vec3_dot(d1, d2), den = a * e - b * b;
    *s = den > 1e-9f ? clampf((b * f - c * e) / den, 0.0f, 1.0f) : 0.0f;
    *t = (b * *s + f) / e;
    if (*t < 0.0f) { *t = 0.0f; *s = clampf(-c / a, 0.0f, 1.0f); }
    else if (*t > 1.0f) { *t = 1.0f; *s = clampf((b - c) / a, 0.0f, 1.0f); }
}

/* Gives every stretch of the p[0..n-1] its length back, p[0] held, all at once: what each joint has to pull is found
   solving the whole chain together (a tridiagonal system). Nothing is left to add up over the steps, and no speed is
   made out of the correction, as happens when the points are moved one after another. */
static void keep_lengths(Vec3 *p, int n, float seg) {
    Vec3 dir[512];
    float diag[512], off[512], rhs[512];
    int m = n - 1;                                      /* stretches */
    if (m < 1 || m > 511) return;
    for (int k = 0; k < m; k++) {
        Vec3 d = vec3_sub(p[k + 1], p[k]);
        float l = sqrtf(vec3_dot(d, d));
        dir[k] = (l > 1e-6f) ? vec3_scale(d, 1.0f / l) : vec3_make(0.0f, -1.0f, 0.0f);
        diag[k] = (k == 0) ? 1.0f : 2.0f;               /* the held point does not give */
        rhs[k] = seg - l;
    }
    for (int k = 0; k + 1 < m; k++) off[k] = -vec3_dot(dir[k], dir[k + 1]);
    for (int k = 1; k < m; k++) {                       /* down the chain */
        float w = off[k - 1] / diag[k - 1];
        diag[k] -= w * off[k - 1];
        rhs[k] -= w * rhs[k - 1];
        if (diag[k] < 0.05f) diag[k] = 0.05f;           /* folded flat back on itself */
    }
    rhs[m - 1] /= diag[m - 1];
    for (int k = m - 2; k >= 0; k--) rhs[k] = (rhs[k] - off[k] * rhs[k + 1]) / diag[k];   /* and back up */
    for (int i = 1; i < n; i++) {
        p[i] = vec3_add(p[i], vec3_scale(dir[i - 1], rhs[i - 1]));
        if (i < m) p[i] = vec3_sub(p[i], vec3_scale(dir[i], rhs[i]));
    }
}

static void swing_tail(Rope *r, int loose, float low, float dt) {
    const int steps = 24;
    const float step = dt / steps;
    const float drag = 1.0f - 2.5f * step;                   /* the air and its own stiffness: it hangs, it does not whirl */
    const float rub = 0.3f;                                   /* the strands or links against one another */
    int from = loose - 1;
    Vec3 *x = r->pos, *was = r->prev;
    Vec3 top0 = was[from], top1 = x[from];                        /* what it hangs from moves during the frame */
    for (int i = loose; i < r->n; i++) was[i] = vec3_sub(x[i], vec3_scale(vec3_sub(x[i], was[i]), 1.0f / steps));
    for (int s = 1; s <= steps; s++) {
        x[from] = vec3_add(top0, vec3_scale(vec3_sub(top1, top0), (float)s / steps));
        for (int i = loose; i < r->n; i++) {
            Vec3 v = vec3_scale(vec3_sub(x[i], was[i]), drag);
            was[i] = x[i];
            x[i] = vec3_add(x[i], v);
            x[i].y -= r->gravity * step * step;
        }
        for (int it = 0; it < 2; it++) keep_lengths(x + from, r->n - from, r->seg);
        for (int i = loose; i < r->n; i++) {                      /* off the ground */
            if (x[i].y < low) { x[i].y = low; was[i] = vec3_add(was[i], vec3_scale(vec3_sub(x[i], was[i]), 0.5f)); }
        }
        for (int i = loose; i + 1 < r->n; i++) {                  /* neighbours rub: only what differs is lost */
            Vec3 vb = vec3_sub(x[i - 1], was[i - 1]), vi = vec3_sub(x[i], was[i]), va = vec3_sub(x[i + 1], was[i + 1]);
            if (i == loose) vb = vec3_scale(vec3_sub(top1, top0), 1.0f / steps);
            Vec3 by = vec3_scale(vec3_sub(vec3_scale(vec3_add(vb, va), 0.5f), vi), rub);
            was[i] = vec3_sub(was[i], by);
        }
    }
    x[from] = top1; was[from] = top0;
    for (int i = loose; i < r->n; i++) was[i] = vec3_sub(x[i], vec3_scale(vec3_sub(x[i], was[i]), (float)steps));
}

/* the shape of a held rope. Drawn tight down to the hands, and on down to the feet when they clamp it. What is under
   that swings free, simulated: pushing it out of the body cracked it like a whip, so the body does not touch it. */
static void held_shape(Rope *r, float dt) {
    Hang *h = &r->h;
    if (h->level) {
        float len = span_of(r);
        for (int i = 0; i < r->n; i++) r->pos[i] = r->prev[i] = level_point(r, len * i / (r->n - 1));
        return;
    }
    /* one point of the rope is in the hands, or it would cut the corner where it bends there */
    int grip = (int)ceilf(h->s / r->seg - 0.001f);
    if (grip < 1) grip = 1;
    if (grip > r->n - 1) grip = r->n - 1;
    float low = r->floor + r->radio;
    int loose = r->n;                            /* the first point under the waist, or under the feet */
    /* clamped, it is taut through the whole stretch the feet are on, or that one would swing off them */
    /* Neither taken nor let go at once: where the free tail starts moves along the rope, or it would jerk. */
    float reach = 3.0f * dt;                                /* metres it may move this step */
    if (h->laid) h->grip_to += clampf(h->feet - h->grip_to, -reach, reach);
    else h->grip_to = h->feet;
    /* always one stretch past where it is held, so that it goes through the hands or the feet whichever point it is */
    float taut = h->grip_to + r->seg * 0.999f;
    for (int i = 1; i < r->n; i++) {
        float below = r->seg * i - h->s;
        if (i > grip && below > taut) { loose = i; break; }
        /* One straight line from the anchor through the hands and on to the feet, each point at its own place along it:
           nothing runs along the rope as he climbs. One that was swinging free and is taken is brought onto the line
           over some frames, not snapped. */
        Vec3 at = vec3_add(r->pinPos[0], vec3_scale(h->down, r->seg * i)), p = at;
        if (h->laid) {
            Vec3 off = vec3_sub(r->pos[i], r->pinPos[0]);
            off = vec3_sub(off, vec3_scale(h->last_down, vec3_dot(off, h->last_down)));
            float far = sqrtf(vec3_dot(off, off)), by = fminf(far, far * 0.15f + 0.005f);
            if (by > 0.03f) by = 0.03f;
            if (far - by > 0.001f) p = vec3_add(at, vec3_scale(off, (far - by) / far));
        }
        r->prev[i] = r->pos[i]; r->pos[i] = p;   /* the speed is kept: what swings under it takes it up */
    }
    /* Below the waist it is a rope like any other, hung from the last point placed: simulated in many small steps,
       which keeps its length and lets long slow waves run down it without the shiver of a few big ones. */
    if (loose < r->n) swing_tail(r, loose, low, dt);
    h->last_down = h->down;
    h->laid = 1;
}

int g3d_rope_set(int rope, int what, float value) {
    if (!rope) {
        int any = 0;
        for (int id = 1; id < MAX_ROPES; id++) if (get(id)) any |= g3d_rope_set(id, what, value);
        return any;
    }
    Rope *r = get(rope); if (!r) return 0;
    switch (what) {
        case G3D_ROPE_GRABBABLE:   r->grabbable = value != 0.0f; break;
        case G3D_ROPE_SWING:       r->swing = value != 0.0f; break;
        case G3D_ROPE_FULL_TURN:   r->full_turn = value != 0.0f; break;
        case G3D_ROPE_CLIMBABLE:   r->climbable = value != 0.0f; break;
        case G3D_ROPE_SOLID:       r->solid = value != 0.0f; break;
        case G3D_ROPE_PUSH_FORCE:  r->push = value; break;
        case G3D_ROPE_MAX_ANGLE:   r->max_angle = value; break;
        case G3D_ROPE_CLIMB_SPEED: r->climb = value; break;
        case G3D_ROPE_HANG_LENGTH: if (value <= 0.0f) return 0; r->hang_len = value; break;
        case G3D_ROPE_FLOOR:       r->floor = value; break;
        case G3D_ROPE_HEADING:     r->h.want = value / MD; return 1;
        case G3D_ROPE_FEET:        r->h.feet = fmaxf(0.0f, value); return 1;
        case G3D_ROPE_DAMPING:     r->damp = clampf(value, 0.0f, 1.0f); break;
        case G3D_ROPE_ALONG:       if (!r->h.held || r->h.level) return 0; r->h.s = clampf(value, 1.0f, rest_length(r)); break;
        default: return 0;
    }
    return 1;
}

float g3d_rope_get(int rope, int what) {
    Rope *r = get(rope); if (!r) return 0.0f;
    Hang *h = &r->h;
    switch (what) {
        case G3D_ROPE_GRABBABLE:   return (float)r->grabbable;
        case G3D_ROPE_SWING:       return (float)r->swing;
        case G3D_ROPE_FULL_TURN:   return (float)r->full_turn;
        case G3D_ROPE_CLIMBABLE:   return (float)r->climbable;
        case G3D_ROPE_SOLID:       return (float)r->solid;
        case G3D_ROPE_PUSH_FORCE:  return r->push;
        case G3D_ROPE_MAX_ANGLE:   return r->max_angle;
        case G3D_ROPE_CLIMB_SPEED: return r->climb;
        case G3D_ROPE_HANG_LENGTH: return r->hang_len;
        case G3D_ROPE_FLOOR:       return r->floor;
        case G3D_ROPE_DAMPING:     return r->damp;
        case G3D_ROPE_HELD:        return (float)h->held;
        case G3D_ROPE_LEVEL:       return (float)(r->pinned[0] && r->pinned[r->n - 1]);
        case G3D_ROPE_ALONG:       return h->s;
        case G3D_ROPE_HAND_X:      return h->hand.x;
        case G3D_ROPE_HAND_Y:      return h->hand.y;
        case G3D_ROPE_HAND_Z:      return h->hand.z;
        case G3D_ROPE_DOWN_X:      return h->down.x;
        case G3D_ROPE_DOWN_Y:      return h->down.y;
        case G3D_ROPE_DOWN_Z:      return h->down.z;
        case G3D_ROPE_ANGLE:       return h->angle * MD;
        case G3D_ROPE_SPIN:        return h->spin * MD;
        case G3D_ROPE_VX:          return h->vel.x;
        case G3D_ROPE_VY:          return h->vel.y;
        case G3D_ROPE_VZ:          return h->vel.z;
        case G3D_ROPE_FACE:        return atan2f(h->front.x, h->front.z) * MD;
        case G3D_ROPE_LEAN:        return h->lean;
        case G3D_ROPE_HAND0_MOVE:  return h->ht[0];
        case G3D_ROPE_HAND1_MOVE:  return h->ht[1];
        default: break;
    }
    if (what >= G3D_ROPE_HAND0_X && what <= G3D_ROPE_HAND1_Z && h->held && h->level) {
        int k = what - G3D_ROPE_HAND0_X;
        Vec3 p = level_point(r, h->hs[k / 3]);
        return (k % 3 == 0) ? p.x : ((k % 3 == 1) ? p.y : p.z);
    }
    return 0.0f;
}

static void drop_pieces(Rope *r) {
    if (!r->piece) return;
    for (int i = 0; i < r->n - 1; i++) if (r->piece[i] >= 0) g3d_entity_destroy(r->piece[i]);
    free(r->piece); r->piece = NULL;
}

static void place_pieces(Rope *r) {
    for (int i = 0; i < r->n - 1; i++) {
        Vec3 d = vec3_sub(r->pos[i + 1], r->pos[i]);
        float l = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
        if (l < 1e-6f || r->piece[i] < 0) continue;
        d = vec3_scale(d, 1.0f / l);
        Vec3 at = vec3_sub(r->pos[i], vec3_scale(d, r->piece_hang * l / r->piece_len));
        g3d_entity_impl_set_position(r->piece[i], at.x, at.y, at.z);
        if (r->pinned[r->n - 1] || d.y > 0.9f) {
            g3d_entity_impl_set_rotation(r->piece[i], acosf(clampf(d.y, -1.0f, 1.0f)), atan2f(d.x, d.z), 0.0f);
        } else {
            /* Hanging, it only tips over from plumb, by the shortest way: taking its turn from where it leans, as a
               level one does, would spin it on itself each time it passes near plumb. */
            Quat tip = { -d.z, 0.0f, d.x, 1.0f - d.y };          /* from (0,-1,0) to d: cross product, 1 + dot */
            float q = sqrtf(tip.x * tip.x + tip.z * tip.z + tip.w * tip.w);
            tip.x /= q; tip.z /= q; tip.w /= q;
            tip = quat_multiply(tip, quat_from_axis_angle(vec3_make(1.0f, 0.0f, 0.0f), 3.14159265f));
            g3d_entity_impl_set_rotation_quat(r->piece[i], tip.x, tip.y, tip.z, tip.w);
        }
        g3d_entity_impl_set_scale(r->piece[i], 1.0f, l / r->piece_len, 1.0f);
    }
}

int g3d_rope_set_model(int rope, void *model) {
    Rope *r = get(rope); if (!r) return 0;
    drop_pieces(r);
    G3DEntity *tube = g3d_entity_impl_get(r->entity);
    if (tube) tube->mesh = model ? NULL : r->mesh;
    if (!model) return 1;
    r->piece = (int *)malloc((r->n - 1) * sizeof(int));
    G3DModel *m = (G3DModel *)model;
    float low = 1.0e9f, high = -1.0e9f;
    for (uint32_t i = 0; i < m->mesh_count; i++) {
        low = fminf(low, m->meshes[i].aabb_min[1]); high = fmaxf(high, m->meshes[i].aabb_max[1]);
    }
    r->piece_len = (high - low > 0.001f) ? high - low : r->seg;
    r->piece_hang = 0.0f;
    int scene = g3d_scene_impl_get_active();
    for (int i = 0; i < r->n - 1; i++) r->piece[i] = g3d_model_spawn(scene, model, 0, 0, 0, 0.0f, 0.0f);
    place_pieces(r);
    return 1;
}

int g3d_rope_set_piece_length(int rope, float length) {
    Rope *r = get(rope); if (!r || !r->piece || length <= 0.001f) return 0;
    float height = r->piece_len + 2.0f * r->piece_hang;
    r->piece_len = length;
    r->piece_hang = (height - length) * 0.5f;
    place_pieces(r);
    return 1;
}

/* Brings two particles to their rest distance (half each, or all of it if
   the other one is pinned). */
static void satisfy(Rope *r, int a, int b) {
    Vec3 d = vec3_sub(r->pos[b], r->pos[a]);
    float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len < 1e-6f) return;
    float f = (len - r->seg) / len;
    Vec3 corr = vec3_scale(d, 0.5f * f);
    int pa = r->pinned[a], pb = r->pinned[b];
    if (!pa && !pb) { r->pos[a] = vec3_add(r->pos[a], corr); r->pos[b] = vec3_sub(r->pos[b], corr); }
    else if (!pa && pb) r->pos[a] = vec3_add(r->pos[a], vec3_scale(d, f));
    else if (pa && !pb) r->pos[b] = vec3_sub(r->pos[b], vec3_scale(d, f));
}

/* What passes moves the rope aside. It keeps its length afterwards (a model per segment
   would show the gaps), and only half of the shove becomes speed, or it flies off. */
static void push_out(Rope *r) {
    int first = 0;
    for (int i = 0; i < r->n; i++) {
        int moved = 0;
        /* half way to the point before too, or a thin body would slip between two of them */
        if (i > 0) {
            Vec3 mid = vec3_scale(vec3_add(r->pos[i - 1], r->pos[i]), 0.5f), m = mid;
            if (g3d_push_apply(&m.x, &m.y, &m.z)) {
                Vec3 by = vec3_sub(m, mid), half = vec3_scale(by, 0.5f);
                if (!r->pinned[i - 1]) { r->pos[i - 1] = vec3_add(r->pos[i - 1], by); r->prev[i - 1] = vec3_add(r->prev[i - 1], half); }
                if (!r->pinned[i]) { r->pos[i] = vec3_add(r->pos[i], by); r->prev[i] = vec3_add(r->prev[i], half); }
                moved = 1;
            }
        }
        if (!r->pinned[i]) {
            Vec3 p = r->pos[i];
            if (g3d_push_apply(&p.x, &p.y, &p.z)) {
                r->prev[i] = vec3_add(r->prev[i], vec3_scale(vec3_sub(p, r->pos[i]), 0.5f));
                r->pos[i] = p; moved = 1;
            }
        }
        if (moved && !first) first = i;
    }
    if (!first) return;
    /* from there to the loose end (or the other pinned one), each at its distance again */
    for (int i = first > 1 ? first - 1 : 1; i < r->n; i++) {
        if (r->pinned[i]) continue;
        Vec3 d = vec3_sub(r->pos[i], r->pos[i - 1]);
        float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
        if (len > 1e-6f) r->pos[i] = vec3_add(r->pos[i - 1], vec3_scale(d, r->seg / len));
    }
}

void g3d_rope_update(int rope, float dt) {
    Rope *r = get(rope); if (!r) return;
    if (dt <= 0.0f) dt = 1.0f / 60.0f;
    if (dt > 0.05f) dt = 0.05f;

    if (r->h.wait > 0.0f) r->h.wait -= dt;
    if (r->h.held) { held_shape(r, dt); goto draw; }

    /* ---- Verlet: gravity and wind ---- */
    for (int i = 0; i < r->n; i++) {
        if (r->pinned[i]) { r->pos[i] = r->prev[i] = r->pinPos[i]; continue; }
        Vec3 p = r->pos[i];
        Vec3 v = vec3_scale(vec3_sub(p, r->prev[i]), r->damp);
        /* gravity, wind and WHATEVER HANGS from this point */
        Vec3 acc = vec3_make(r->wind.x * r->windStr,
                             -r->gravity - r->carga[i] + r->wind.y * r->windStr,
                             r->wind.z * r->windStr);
        r->prev[i] = p;
        r->pos[i] = vec3_add(vec3_add(p, v), vec3_scale(acc, dt * dt));
    }

    /* ---- the distances, several passes ----
       Forwards AND BACKWARDS: sweeping in a single direction, the correction takes
       many passes to travel from one end to the other and the rope stretches -- a
       taut rope sagged more than one unit, like a slack cable. Alternating
       directions converges in far fewer iterations. */
    /* A rope with a loose end is left to these passes alone: the sweep below snaps each point
       to the one before without touching its speed, and a loose end turns that into a whip. */
    int loose = !r->pinned[r->n - 1];
    int passes = loose && r->n > ITERS ? r->n : ITERS;
    for (int it = 0; it < passes; it++) {
        for (int i = 0; i < r->n - 1; i++) satisfy(r, i, i + 1);
        for (int i = r->n - 2; i >= 0; i--) satisfy(r, i, i + 1);
        for (int i = 0; i < r->n; i++) if (r->pinned[i]) r->pos[i] = r->pinPos[i];
    }
    /* ---- and the end-to-end sweep (FABRIK) ----
       Pushing particle by particle converges very slowly on a chain: with 40
       iterations a TAUT rope still gave half a unit, like a slack cable. Walking
       the whole rope from one end and placing each particle at its exact
       distance from the previous one, the length holds in a single pass. It is
       done in both directions and repeated a couple of times. */
    for (int pas = 0; !loose && pas < 3; pas++) {
        if (r->pinned[r->n - 1]) r->pos[r->n - 1] = r->pinPos[r->n - 1];
        for (int i = r->n - 2; i >= 0; i--) {
            if (r->pinned[i]) { r->pos[i] = r->pinPos[i]; continue; }
            Vec3 d = vec3_sub(r->pos[i], r->pos[i + 1]);
            float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
            if (len < 1e-6f) continue;
            r->pos[i] = vec3_add(r->pos[i + 1], vec3_scale(d, r->seg / len));
        }
        if (r->pinned[0]) r->pos[0] = r->pinPos[0];
        for (int i = 1; i < r->n; i++) {
            if (r->pinned[i]) { r->pos[i] = r->pinPos[i]; continue; }
            Vec3 d = vec3_sub(r->pos[i], r->pos[i - 1]);
            float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
            if (len < 1e-6f) continue;
            r->pos[i] = vec3_add(r->pos[i - 1], vec3_scale(d, r->seg / len));
        }
    }

    /* ---- global length adjustment ----
       Measured: after solving, a taut rope of 20 measured 20.06 -- 0.3% too
       long. Looks like nothing, but on a nearly tight rope that 0.3% is 0.67 of sag:
       a catenary is that sensitive to length. No number of local passes removes
       it (40 iterations left it at 0.64), so it is corrected at once: the total
       length is measured and, if too long, ALL segments shrink by the same ratio,
       rebuilding from both ends and averaging (with both ends pinned, rebuilding
       from only one would leave the other out of place). */
    if (r->pinned[0] && r->pinned[r->n - 1]) {
        Vec3 a = r->pinPos[0], b = r->pinPos[r->n - 1];
        Vec3 ab = vec3_sub(b, a);
        float vano = sqrtf(ab.x * ab.x + ab.y * ab.y + ab.z * ab.z);
        float rest = r->seg * (r->n - 1);
        /* If the rope is NO longer than the span, the exact solution is the
           STRAIGHT line: there is no spare length to sag with. The solver
           always leaves a tiny bit of stretch (measured: 0.3%) and on a tight rope
           that tiny bit shows as half a unit of sag. Here it is brought to the
           straight line by PULLING, not pinning: wind and pushes move it away and it
           comes back, which is how a really tight rope behaves. */
        if (rest <= vano * 1.002f && vano > 1e-4f) {
            for (int i = 1; i < r->n - 1; i++) {
                if (r->pinned[i]) continue;
                float t = (float)i / (r->n - 1);
                Vec3 recta = vec3_add(a, vec3_scale(ab, t));
                /* Where weight hangs it is pulled LESS towards the straight line: that is why a
                   tight rope bends just where something hangs from it, and becomes
                   straight again when it is removed. */
                float k = 0.55f / (1.0f + r->carga[i] * 8.0f);
                r->pos[i] = vec3_add(vec3_scale(r->pos[i], 1.0f - k), vec3_scale(recta, k));
            }
        }
    }

    /* ---- whatever passes pushes it aside (the same pushes as cloth) ---- */
    g3d_push_caducar();
    if (r->solid) push_out(r);

    /* the load is consumed: whoever hangs something says so every frame, and if it
       stops saying so the rope recovers by itself */
    for (int i = 0; i < r->n; i++) r->carga[i] *= 0.5f;

draw:
    if (r->piece) { place_pieces(r); return; }
    /* ---- the tube: one ring per particle, oriented along the rope ---- */
    if (!r->mesh || !r->mesh->vertices) return;
    for (int i = 0; i < r->n; i++) {
        Vec3 t;
        if (i == 0)               t = vec3_sub(r->pos[1], r->pos[0]);
        else if (i == r->n - 1)   t = vec3_sub(r->pos[i], r->pos[i - 1]);
        else                      t = vec3_sub(r->pos[i + 1], r->pos[i - 1]);
        float tl = sqrtf(t.x * t.x + t.y * t.y + t.z * t.z);
        if (tl < 1e-6f) t = vec3_make(0, 1, 0); else t = vec3_scale(t, 1.0f / tl);
        /* any perpendicular side: if the rope is almost vertical, another
           reference is taken or the cross product goes to zero */
        Vec3 ref = (fabsf(t.y) > 0.9f) ? vec3_make(1, 0, 0) : vec3_make(0, 1, 0);
        Vec3 s = vec3_make(t.y * ref.z - t.z * ref.y,
                           t.z * ref.x - t.x * ref.z,
                           t.x * ref.y - t.y * ref.x);
        float sl = sqrtf(s.x * s.x + s.y * s.y + s.z * s.z);
        if (sl < 1e-6f) s = vec3_make(1, 0, 0); else s = vec3_scale(s, 1.0f / sl);
        Vec3 u = vec3_make(s.y * t.z - s.z * t.y,
                           s.z * t.x - s.x * t.z,
                           s.x * t.y - s.y * t.x);
        for (int l = 0; l < LADOS; l++) {
            float ang = (float)l / LADOS * 6.2831853f;
            float ca = cosf(ang), sa = sinf(ang);
            Vec3 nrm = vec3_add(vec3_scale(s, ca), vec3_scale(u, sa));
            Vec3 p = vec3_add(r->pos[i], vec3_scale(nrm, r->radio));
            G3DVertex *v = &r->mesh->vertices[i * LADOS + l];
            v->position[0] = p.x; v->position[1] = p.y; v->position[2] = p.z;
            v->normal[0] = nrm.x; v->normal[1] = nrm.y; v->normal[2] = nrm.z;
            v->texcoord[0] = (float)l / LADOS;
            v->texcoord[1] = (float)i * r->seg;   /* the texture repeats along it */
        }
    }
    /* The bounding box MUST be rebuilt: the mesh is born with all vertices at
       zero and, if not updated, visibility culling thinks the rope is at the
       world origin and discards it -- it was only seen when the origin was on
       screen, and in the game it was never seen. Cloth already did this. */
    g3d_mesh_calculate_bounds(r->mesh);
    g3d_mesh_update_gpu(r->mesh);
}

void g3d_rope_destroy(int rope) {
    Rope *r = get(rope); if (!r) return;
    /* Without this the rope stopped simulating but stayed drawn and still
       in the scene forever -- deleting it in the editor did not make it
       disappear until restarting. */
    drop_pieces(r);
    g3d_entity_impl_destroy(r->entity);
    free(r->sag0);
    free(r->pos); free(r->prev); free(r->pinPos); free(r->pinned); free(r->carga);
    r->active = 0;
}

void g3d_rope_shutdown(void) {
    for (int i = 0; i < MAX_ROPES; i++) if (g_ropes[i].active) g3d_rope_destroy(i);
}
