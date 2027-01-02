/*
 * libmod_3d_animator.c - Character animator (see libmod_3d_animator.h).
 *
 * Each layer has a current state (animation, time, speed and, if any, its synchronized blend partner) and the
 * state it comes from while the fade lasts; both advance together and are blended per node (lerp for translation and
 * scale, slerp for rotation). Layer 0 is the whole body; the others are blended on top with their weight and mask.
 * Then IK runs on the global transforms and finally the pose is closed (bones + skin on GPU or CPU).
 */
#include "libmod_3d_animator.h"
#include "libmod_3d_anim.h"
#include "libmod_3d_entity.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#define AN_MAX 1024

typedef struct { int anim, loop, banim; float time, speed, bw; } AnState;

typedef struct {
    AnState cur, prev;
    float fade, fade_dur;        /* crossfade prev -> cur: fade/fade_dur = weight of cur */
    float w, w_target, w_rate;   /* layer weight (layer 0 always 1) */
    float *mask;                 /* per node, 0..1; NULL = everything */
    int finished;
} AnLayer;

typedef struct {
    float palm[3], curl1, curl2; /* hand: tgt is then the way the fingers reach */
    int kind;                    /* 0 = apagado, 1 = dos huesos, 2 = mirar, 3 = aim, 4 = hand */
    int node;
    float tgt[3], pole[3], w, max_ang;
    int has_pole;
    Vec3 fwd;                    /* look-at: local axis of the node that points forward */
    int fwd_ok;
} AnIK;

typedef struct {
    G3DModel *m;
    int entity;
    int draw_ent;                /* the entity that draws the model (with its scale): the root or a child of G3D_MODEL_SPAWN */
    AnLayer L[G3D_ANIMATOR_LAYERS];
    AnIK ik[G3D_ANIMATOR_IK];
    int nodes;
    Vec3 *T1, *S1, *T2, *S2, *T3, *S3;
    Quat *R1, *R2, *R3;
    int root_motion;
    float rd[3];
} Animator;

static Animator *g_an[AN_MAX];

static Animator *get(int an) { return (an >= 0 && an < AN_MAX) ? g_an[an] : NULL; }
static AnLayer *layer_of(int an, int layer) {
    Animator *a = get(an);
    return (a && layer >= 0 && layer < G3D_ANIMATOR_LAYERS) ? &a->L[layer] : NULL;
}
static float dur(const G3DModel *m, int anim) {
    return (anim >= 0 && anim < m->animation_count) ? m->animations[anim].duration : 0.0f;
}
static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

int g3d_animator_create(G3DModel *model) {
    if (!model || model->node_count <= 0 || !model->node_cur_t || !model->node_global) return -1;
    int id = -1;
    for (int i = 1; i < AN_MAX; i++) if (!g_an[i]) { id = i; break; }
    if (id < 0) return -1;
    Animator *a = (Animator *)calloc(1, sizeof(Animator));
    if (!a) return -1;
    int n = model->node_count;
    a->m = model; a->entity = a->draw_ent = -1; a->nodes = n;
    a->T1 = (Vec3 *)malloc(sizeof(Vec3) * n); a->S1 = (Vec3 *)malloc(sizeof(Vec3) * n); a->R1 = (Quat *)malloc(sizeof(Quat) * n);
    a->T2 = (Vec3 *)malloc(sizeof(Vec3) * n); a->S2 = (Vec3 *)malloc(sizeof(Vec3) * n); a->R2 = (Quat *)malloc(sizeof(Quat) * n);
    a->T3 = (Vec3 *)malloc(sizeof(Vec3) * n); a->S3 = (Vec3 *)malloc(sizeof(Vec3) * n); a->R3 = (Quat *)malloc(sizeof(Quat) * n);
    if (!a->T1 || !a->S1 || !a->R1 || !a->T2 || !a->S2 || !a->R2 || !a->T3 || !a->S3 || !a->R3) {
        g_an[id] = a; g3d_animator_destroy(id); return -1;
    }
    for (int l = 0; l < G3D_ANIMATOR_LAYERS; l++) {
        AnLayer *L = &a->L[l];
        L->cur.anim = L->prev.anim = -1; L->cur.banim = L->prev.banim = -1;
        L->cur.speed = L->prev.speed = 1.0f; L->cur.loop = 1;
        L->w = L->w_target = 1.0f;
    }
    g_an[id] = a;
    return id;
}

void g3d_animator_destroy(int an) {
    Animator *a = get(an);
    if (!a) return;
    for (int l = 0; l < G3D_ANIMATOR_LAYERS; l++) free(a->L[l].mask);
    free(a->T1); free(a->S1); free(a->R1); free(a->T2); free(a->S2); free(a->R2); free(a->T3); free(a->S3); free(a->R3);
    free(a);
    g_an[an] = NULL;
}

void g3d_animator_destroy_model(G3DModel *model) {
    for (int i = 0; i < AN_MAX; i++) if (g_an[i] && g_an[i]->m == model) g3d_animator_destroy(i);
}

/* G3D_MODEL_SPAWN creates an empty root (position and rotation) and one child per submesh with the scale that gives the
   requested height: IK and root motion math must use the child's matrix, which is the one it is drawn with. */
void g3d_animator_set_entity(int an, int entity) {
    Animator *a = get(an);
    if (!a) return;
    a->entity = a->draw_ent = entity;
    G3DEntity *e = entity >= 0 ? g3d_entity_impl_get(entity) : NULL;
    if (!e || e->mesh) return;
    G3DMesh *lo = a->m->meshes, *hi = a->m->meshes + a->m->mesh_count;
    for (int id = entity + 1; id <= entity + (int)a->m->mesh_count + 64; id++) {
        G3DEntity *c = g3d_entity_impl_get(id);
        if (c && c->parent_id == entity && (G3DMesh *)c->mesh >= lo && (G3DMesh *)c->mesh < hi) { a->draw_ent = id; return; }
    }
}

int g3d_animator_find(int an, const char *name) {
    Animator *a = get(an);
    if (!a || !name || !*name) return -1;
    size_t ln = strlen(name);
    for (int i = 0; i < a->m->animation_count; i++) {
        const char *h = a->m->animations[i].name;
        for (; *h; h++) {
            size_t k = 0;
            while (k < ln && h[k] && tolower((unsigned char)h[k]) == tolower((unsigned char)name[k])) k++;
            if (k == ln) return i;
        }
    }
    return -1;
}

void g3d_animator_play(int an, int layer, int anim, float fade, int loop) {
    Animator *a = get(an);
    AnLayer *L = layer_of(an, layer);
    if (!L) return;
    if (anim >= a->m->animation_count) anim = -1;
    if (anim == L->cur.anim && anim >= 0 && !L->finished) { L->cur.loop = loop; return; }
    if (fade > 0.0f && L->cur.anim >= 0) {
        L->prev = L->cur;
        L->fade = 0.0f; L->fade_dur = fade;
    } else {
        L->prev.anim = -1; L->fade = L->fade_dur = 0.0f;
    }
    float sp = L->cur.speed;
    L->cur.anim = anim; L->cur.loop = loop; L->cur.banim = -1; L->cur.bw = 0.0f; L->cur.speed = sp;
    L->cur.time = sp < 0.0f ? dur(a->m, anim) : 0.0f;
    L->finished = 0;
}

void g3d_animator_set_speed(int an, int layer, float speed) { AnLayer *L = layer_of(an, layer); if (L) L->cur.speed = speed; }

void g3d_animator_blend(int an, int layer, int anim_b, float weight) {
    Animator *a = get(an);
    AnLayer *L = layer_of(an, layer);
    if (!L) return;
    L->cur.banim = (anim_b >= 0 && anim_b < a->m->animation_count) ? anim_b : -1;
    L->cur.bw = clampf(weight, 0.0f, 1.0f);
}

void g3d_animator_mask(int an, int layer, int node) {
    Animator *a = get(an);
    AnLayer *L = layer_of(an, layer);
    if (!L) return;
    free(L->mask); L->mask = NULL;
    if (node < 0 || node >= a->nodes) return;
    L->mask = (float *)calloc(a->nodes, sizeof(float));
    if (!L->mask) return;
    for (int n = 0; n < a->nodes; n++)          /* the node and everything hanging from it */
        for (int p = n, guard = 0; p >= 0 && guard < a->nodes; p = a->m->node_parent[p], guard++)
            if (p == node) { L->mask[n] = 1.0f; break; }
}

void g3d_animator_weight(int an, int layer, float weight, float fade) {
    AnLayer *L = layer_of(an, layer);
    if (!L || layer == 0) return;
    L->w_target = clampf(weight, 0.0f, 1.0f);
    if (fade <= 0.0f) { L->w = L->w_target; L->w_rate = 0.0f; }
    else L->w_rate = fabsf(L->w_target - L->w) / fade;
}

float g3d_animator_time(int an, int layer) { AnLayer *L = layer_of(an, layer); return L ? L->cur.time : 0.0f; }
int g3d_animator_finished(int an, int layer) { AnLayer *L = layer_of(an, layer); return L ? L->finished : 0; }
int g3d_animator_current(int an, int layer) { AnLayer *L = layer_of(an, layer); return L ? L->cur.anim : -1; }
void g3d_animator_root_motion(int an, int on) { Animator *a = get(an); if (a) a->root_motion = on ? 1 : 0; }
float g3d_animator_root_delta(int an, int comp) { Animator *a = get(an); return (a && comp >= 0 && comp < 3) ? a->rd[comp] : 0.0f; }

static AnIK *ik_of(int an, int slot) {
    Animator *a = get(an);
    return (a && slot >= 0 && slot < G3D_ANIMATOR_IK) ? &a->ik[slot] : NULL;
}
void g3d_animator_ik(int an, int slot, int node, float x, float y, float z, float weight) {
    AnIK *k = ik_of(an, slot);
    if (!k) return;
    if (k->kind != 1 || k->node != node) k->has_pole = 0;
    k->kind = 1; k->node = node; k->tgt[0] = x; k->tgt[1] = y; k->tgt[2] = z; k->w = clampf(weight, 0.0f, 1.0f);
}
void g3d_animator_ik_pole(int an, int slot, float x, float y, float z) {
    AnIK *k = ik_of(an, slot);
    if (!k) return;
    k->pole[0] = x; k->pole[1] = y; k->pole[2] = z; k->has_pole = 1;
}
void g3d_animator_look_at(int an, int slot, int node, float x, float y, float z, float weight, float max_angle) {
    AnIK *k = ik_of(an, slot);
    if (!k) return;
    if (k->kind != 2 || k->node != node) k->fwd_ok = 0;
    k->kind = 2; k->node = node; k->tgt[0] = x; k->tgt[1] = y; k->tgt[2] = z;
    k->w = clampf(weight, 0.0f, 1.0f); k->max_ang = max_angle > 0.0f ? max_angle : 3.14159265f;
}
void g3d_animator_aim(int an, int slot, int node, float x, float y, float z, float weight) {
    AnIK *k = ik_of(an, slot);
    if (!k) return;
    k->kind = 3; k->node = node; k->tgt[0] = x; k->tgt[1] = y; k->tgt[2] = z;
    k->w = clampf(weight, 0.0f, 1.0f);
}
void g3d_animator_hand(int an, int slot, int node, const float *fingers, const float *palm,
                       float curl1, float curl2, float max_bend, float weight) {
    AnIK *k = ik_of(an, slot);
    if (!k) return;
    k->kind = 4; k->node = node;
    for (int i = 0; i < 3; i++) { k->tgt[i] = fingers[i]; k->palm[i] = palm[i]; }
    k->curl1 = curl1; k->curl2 = curl2; k->max_ang = max_bend; k->w = clampf(weight, 0.0f, 1.0f);
}
void g3d_animator_ik_off(int an, int slot) { AnIK *k = ik_of(an, slot); if (k) k->kind = 0; }

/* ---- muestreo ---- */

/* Pose of a state (with its synchronized partner) in T/R/S; Tb/Rb/Sb as scratch. */
static void sample_state(Animator *a, const AnState *st, Vec3 *T, Quat *R, Vec3 *S, Vec3 *Tb, Quat *Rb, Vec3 *Sb) {
    G3DModel *m = a->m;
    g3d_anim_sample(m, st->anim, st->time, st->loop, T, R, S);
    if (st->banim < 0 || st->bw <= 0.001f) return;
    float da = dur(m, st->anim), db = dur(m, st->banim);
    float ph = da > 1e-6f ? st->time / da : 0.0f;              /* the same point of the cycle in both */
    g3d_anim_sample(m, st->banim, ph * db, st->loop, Tb, Rb, Sb);
    float w = st->bw;
    for (int n = 0; n < a->nodes; n++) {
        T[n] = vec3_lerp(T[n], Tb[n], w);
        S[n] = vec3_lerp(S[n], Sb[n], w);
        R[n] = quat_slerp(R[n], Rb[n], w);
    }
}

/* Advances a state; returns how many loops it made (for root motion) and sets *fin if a one-shot animation ended. */
static int advance(Animator *a, AnState *st, float dt, int *fin) {
    float da = dur(a->m, st->anim);
    if (st->anim < 0 || da <= 1e-6f) return 0;
    float d = da;
    if (st->banim >= 0) d = da + (dur(a->m, st->banim) - da) * st->bw;   /* duration of the blended cycle */
    float adv = dt * st->speed * (d > 1e-6f ? da / d : 1.0f);
    st->time += adv;
    int vueltas = 0;
    if (st->loop) {
        while (st->time >= da) { st->time -= da; vueltas++; }
        while (st->time < 0.0f) { st->time += da; vueltas--; }
    } else {
        if (st->time >= da) { st->time = da; if (fin) *fin = 1; }
        if (st->time <= 0.0f && st->speed < 0.0f) { st->time = 0.0f; if (fin) *fin = 1; }
    }
    return vueltas;
}

/* Local displacement of the root bone between t0 and t1 with `vueltas` complete cycles in between */
static Vec3 root_disp(G3DModel *m, int anim, int root, float t0, float t1, int vueltas) {
    if (anim < 0) return vec3_make(0, 0, 0);
    Vec3 d = vec3_sub(g3d_anim_node_translation(m, anim, root, t1), g3d_anim_node_translation(m, anim, root, t0));
    if (vueltas) {
        float da = dur(m, anim);
        Vec3 ciclo = vec3_sub(g3d_anim_node_translation(m, anim, root, da), g3d_anim_node_translation(m, anim, root, 0.0f));
        d = vec3_add(d, vec3_scale(ciclo, (float)vueltas));
    }
    return d;
}
static Vec3 state_root_disp(Animator *a, const AnState *st, float t0, int vueltas) {
    G3DModel *m = a->m;
    int r = m->root_node;
    Vec3 d = root_disp(m, st->anim, r, t0, st->time, vueltas);
    if (st->banim >= 0 && st->bw > 0.001f) {
        float da = dur(m, st->anim), db = dur(m, st->banim);
        float k = da > 1e-6f ? db / da : 0.0f;
        d = vec3_lerp(d, root_disp(m, st->banim, r, t0 * k, st->time * k, vueltas), st->bw);
    }
    return d;
}

/* Inverse of an affine matrix (3x3 + translation). mat4_inverse gives the identity below G3D_EPSILON of determinant,
   and Mixamo rigs carry scales of 0.0017 (det ~5e-9): here only a true 0 is rejected. */
static Mat4 affine_inverse(Mat4 M) {
    const float *a = M.m;
    float c00 = a[5] * a[10] - a[9] * a[6], c01 = a[9] * a[2] - a[1] * a[10], c02 = a[1] * a[6] - a[5] * a[2];
    float det = a[0] * c00 + a[4] * c01 + a[8] * c02;
    Mat4 r = mat4_identity();
    if (det == 0.0f || det != det) return r;
    float id = 1.0f / det;
    r.m[0] = c00 * id; r.m[1] = c01 * id; r.m[2] = c02 * id;
    r.m[4] = (a[8] * a[6] - a[4] * a[10]) * id; r.m[5] = (a[0] * a[10] - a[8] * a[2]) * id; r.m[6] = (a[4] * a[2] - a[0] * a[6]) * id;
    r.m[8] = (a[4] * a[9] - a[8] * a[5]) * id; r.m[9] = (a[8] * a[1] - a[0] * a[9]) * id; r.m[10] = (a[0] * a[5] - a[4] * a[1]) * id;
    r.m[12] = -(r.m[0] * a[12] + r.m[4] * a[13] + r.m[8] * a[14]);
    r.m[13] = -(r.m[1] * a[12] + r.m[5] * a[13] + r.m[9] * a[14]);
    r.m[14] = -(r.m[2] * a[12] + r.m[6] * a[13] + r.m[10] * a[14]);
    return r;
}

/* ---- IK ---- */

/* Game point -> node space (that of node_global, without the model recentering) */
static Vec3 to_model(Animator *a, const float *p) {
    Vec3 v = vec3_make(p[0], p[1], p[2]);
    if (a->draw_ent >= 0) {
        Mat4 w = g3d_entity_impl_get_world_matrix(a->draw_ent);
        v = mat4_transform_point(affine_inverse(w), v);
    }
    return vec3_make(v.x - a->m->skin_offset[0], v.y - a->m->skin_offset[1], v.z - a->m->skin_offset[2]);
}
static Vec3 gpos(const G3DModel *m, int n) { return vec3_make(m->node_global[n].m[12], m->node_global[n].m[13], m->node_global[n].m[14]); }
static Vec3 vnorm(Vec3 v) { float l = sqrtf(vec3_dot(v, v)); return l > 1e-8f ? vec3_scale(v, 1.0f / l) : v; }
static float vlen(Vec3 v) { return sqrtf(vec3_dot(v, v)); }
static float angle_between(Vec3 a, Vec3 b) { return acosf(clampf(vec3_dot(vnorm(a), vnorm(b)), -1.0f, 1.0f)); }

/* World rotation -> local rotation of a node whose global rotation is gr: local' = local * (gr^-1 * g * gr) */
static Quat local_from_global(Quat local, Quat gr, Quat g) {
    return quat_normalize(quat_multiply(local, quat_multiply(quat_conjugate(gr), quat_multiply(g, gr))));
}
/* The shortest rotation that takes direction u to v */
static Quat from_to(Vec3 u, Vec3 v) {
    Vec3 ax = vec3_cross(u, v);
    float ang = angle_between(u, v);
    if (ang < 1e-6f || vlen(ax) < 1e-12f) return quat_identity();
    return quat_from_axis_angle(vnorm(ax), ang);
}

/* Two bones, in two steps: (1) bend the knee/elbow until the hip-foot distance equals hip-target
   (or the maximum, with the leg straight, if it does not reach); (2) rotate the hip so the foot points to the target. The knee
   bends in the plane formed by the leg and the pole (if none, the plane it was already bent in). */
static void solve_two_bone(Animator *a, AnIK *k) {
    G3DModel *m = a->m;
    int c = k->node, b = c >= 0 ? m->node_parent[c] : -1, r = b >= 0 ? m->node_parent[b] : -1;
    if (r < 0) return;
    Vec3 pa = gpos(m, r), pb = gpos(m, b), pc = gpos(m, c), t = to_model(a, k->tgt);
    float lab = vlen(vec3_sub(pb, pa)), lcb = vlen(vec3_sub(pc, pb));
    if (lab < 1e-6f || lcb < 1e-6f) return;
    float eps = 1e-4f * (lab + lcb);
    float lat = clampf(vlen(vec3_sub(t, pa)), fabsf(lab - lcb) + eps, lab + lcb - eps);
    /* bending plane */
    Vec3 ca = vec3_sub(pc, pa);
    /* the knee opens in the plane the leg is bent in now (the pole only chooses the side, in step 3): an axis
       across any other plane does not give the wanted angle and the foot misses its target */
    Vec3 d = vec3_sub(pb, pa);
    Vec3 axis = vec3_cross(ca, d);
    if (vlen(axis) < 1e-4f * vlen(ca) * (vlen(d) + 1e-6f) && k->has_pole)         /* straight leg: towards the pole */
        axis = vec3_cross(ca, vec3_sub(to_model(a, k->pole), pa));
    if (vlen(axis) < 1e-6f * vlen(ca) * (vlen(d) + 1e-6f)) axis = vec3_cross(vec3_sub(t, pa), vec3_make(0, 0, 1));   /* recta: hacia delante */
    if (vlen(axis) < 1e-12f) axis = vec3_make(1, 0, 0);
    axis = vnorm(axis);
    /* (1) the knee angle that gives that distance (law of cosines) */
    float want = acosf(clampf((lab * lab + lcb * lcb - lat * lat) / (2.0f * lab * lcb), -1.0f, 1.0f));
    float now = angle_between(vec3_sub(pa, pb), vec3_sub(pc, pb));
    Vec3 cb = vec3_sub(pc, pb), ab = vec3_sub(pa, pb);
    Quat g1 = quat_from_axis_angle(axis, now - want);
    Vec3 cb1 = quat_rotate_vec3(g1, cb);
    if (fabsf(angle_between(ab, cb1) - want) > fabsf(angle_between(ab, quat_rotate_vec3(quat_conjugate(g1), cb)) - want)) {
        g1 = quat_conjugate(g1);                                  /* it was the other direction */
        cb1 = quat_rotate_vec3(g1, cb);
    }
    Quat a_gr = quat_normalize(mat4_get_rotation(m->node_global[r]));
    Quat b_gr = quat_normalize(mat4_get_rotation(m->node_global[b]));
    Quat nb = local_from_global(m->node_cur_r[b], b_gr, g1);
    /* (2) aim: with the knee already bent the foot would end at pb + cb1 */
    Quat g2 = from_to(vec3_sub(vec3_add(pb, cb1), pa), vec3_sub(t, pa));
    Quat na = local_from_global(m->node_cur_r[r], a_gr, g2);
    m->node_cur_r[r] = k->w >= 0.999f ? na : quat_slerp(m->node_cur_r[r], na, k->w);
    m->node_cur_r[b] = k->w >= 0.999f ? nb : quat_slerp(m->node_cur_r[b], nb, k->w);
    if (!k->has_pole) return;
    /* (3) with hip and foot in place the knee can still be anywhere on a circle around the line between them:
       swivel the whole leg around that line until the knee is on the side of the pole */
    g3d_anim_globals(m);
    Vec3 hip = gpos(m, r), line = vnorm(vec3_sub(gpos(m, c), hip));
    Vec3 knee = vec3_sub(gpos(m, b), hip), aim = vec3_sub(to_model(a, k->pole), hip);
    knee = vec3_sub(knee, vec3_scale(line, vec3_dot(knee, line)));
    aim = vec3_sub(aim, vec3_scale(line, vec3_dot(aim, line)));
    if (vlen(knee) < eps || vlen(aim) < eps) return;            /* straight leg, or the pole on the line: any side will do */
    Quat swivel = quat_from_axis_angle(line, atan2f(vec3_dot(vec3_cross(knee, aim), line), vec3_dot(knee, aim)) * k->w);
    m->node_cur_r[r] = local_from_global(m->node_cur_r[r], quat_normalize(mat4_get_rotation(m->node_global[r])), swivel);
}

/* Look-at: the node axis that points to the model's front (+Z) in the rest pose is rotated towards the target */
static void solve_look_at(Animator *a, AnIK *k) {
    G3DModel *m = a->m;
    int n = k->node;
    if (n < 0 || n >= m->node_count) return;
    Quat gr = quat_normalize(mat4_get_rotation(m->node_global[n]));
    if (!k->fwd_ok) {
        Quat bind = gr;
        for (int j = 0; j < m->joint_count; j++)
            if (m->joint_node[j] == n) { bind = quat_normalize(mat4_get_rotation(affine_inverse(m->inverse_bind[j]))); break; }
        k->fwd = vnorm(quat_rotate_vec3(quat_conjugate(bind), vec3_make(0, 0, 1)));
        k->fwd_ok = 1;
    }
    Vec3 cur = quat_rotate_vec3(gr, k->fwd);
    Vec3 want = vec3_sub(to_model(a, k->tgt), gpos(m, n));
    if (vlen(want) < 1e-6f) return;
    float ang = angle_between(cur, want);
    Vec3 axis = vec3_cross(cur, want);
    if (ang < 1e-4f || vlen(axis) < 1e-8f) return;
    if (ang > k->max_ang) ang = k->max_ang;
    Quat r = quat_from_axis_angle(quat_rotate_vec3(quat_conjugate(gr), vnorm(axis)), ang * k->w);
    m->node_cur_r[n] = quat_normalize(quat_multiply(m->node_cur_r[n], r));
}

/* Aim: the line from the node to its first child is rotated towards the target */
static void solve_aim(Animator *a, AnIK *k) {
    G3DModel *m = a->m;
    int n = k->node, c = 0;
    while (c < m->node_count && m->node_parent[c] != n) c++;
    if (n < 0 || n >= m->node_count || c == m->node_count) return;
    Quat gr = quat_normalize(mat4_get_rotation(m->node_global[n]));
    Vec3 cur = vec3_sub(gpos(m, c), gpos(m, n)), want = vec3_sub(to_model(a, k->tgt), gpos(m, n));
    if (vlen(cur) < 1e-6f || vlen(want) < 1e-6f) return;
    Vec3 axis = vec3_cross(cur, want);
    if (vlen(axis) < 1e-6f * vlen(cur) * vlen(want)) return;     /* already on it (or straight away from it) */
    Quat r = quat_from_axis_angle(quat_rotate_vec3(quat_conjugate(gr), vnorm(axis)), angle_between(cur, want) * k->w);
    m->node_cur_r[n] = quat_normalize(quat_multiply(m->node_cur_r[n], r));
}

/* ---- the hand and the arm behind it ---- */

/* The angle that takes a to b, both seen across 'axis', turning about it */
static float about(Vec3 axis, Vec3 a, Vec3 b) {
    a = vec3_sub(a, vec3_scale(axis, vec3_dot(a, axis)));
    b = vec3_sub(b, vec3_scale(axis, vec3_dot(b, axis)));
    return atan2f(vec3_dot(vec3_cross(a, b), axis), vec3_dot(a, b));
}
/* The rotation that takes direction r0 to t0 and, as near as it can go about it, r1 to t1 */
static Quat frame_to(Vec3 r0, Vec3 r1, Vec3 t0, Vec3 t1) {
    r0 = vnorm(r0); t0 = vnorm(t0);
    Quat q = from_to(r0, t0);
    return quat_normalize(quat_multiply(quat_from_axis_angle(t0, about(t0, quat_rotate_vec3(q, r1), t1)), q));
}
static void base_global(const G3DModel *m, int n, Vec3 *p, Quat *r) {
    *p = vec3_make(0, 0, 0); *r = quat_identity();
    for (; n >= 0; n = m->node_parent[n]) {
        *p = vec3_add(m->node_base_t[n], quat_rotate_vec3(m->node_base_r[n], *p));
        *r = quat_normalize(quat_multiply(m->node_base_r[n], *r));
    }
}
static void turn_node(G3DModel *m, int n, Quat local, float w) {
    m->node_cur_r[n] = w >= 0.999f ? quat_normalize(local) : quat_slerp(m->node_cur_r[n], quat_normalize(local), w);
}

/* A hand set the way a person would have it, with the shoulder, elbow and wrist where the IK left them: the upper arm
 * rolled so that the elbow bends as an elbow, what the palm has to turn shared between shoulder, elbow and wrist (and
 * no further than an arm goes), the wrist bent at most k->max_ang, and the fingers closed from the hand. The rest pose
 * of the model is taken to face +Z, arms down, elbows folding forwards and palms towards the body. */
static void solve_hand(Animator *a, AnIK *k) {
    G3DModel *m = a->m;
    int n = k->node;
    if (n < 0 || n >= m->node_count) return;
    int b = m->node_parent[n], r = b >= 0 ? m->node_parent[b] : -1, c = r >= 0 ? m->node_parent[r] : -1;
    if (r < 0) return;
    int f = 0, g = 0;                                            /* the finger joints: first child, and its own */
    while (f < m->node_count && m->node_parent[f] != n) f++;
    if (f == m->node_count) return;
    while (g < m->node_count && m->node_parent[g] != f) g++;

    Vec3 Sr, Er, Wr, Fr, Gr = vec3_make(0, 0, 0);
    Quat Bu, Bf, Bh, Bg, Bx = quat_identity();
    base_global(m, r, &Sr, &Bu); base_global(m, b, &Er, &Bf); base_global(m, n, &Wr, &Bh); base_global(m, f, &Fr, &Bg);
    if (g < m->node_count) base_global(m, g, &Gr, &Bx);
    Vec3 hinge_r = vec3_make(-1, 0, 0), palm_r = vec3_make(Wr.x > 0.0f ? -1.0f : 1.0f, 0, 0);
    Vec3 ar = vec3_sub(Er, Sr), br = vec3_sub(Wr, Er), hr = vec3_sub(Fr, Wr);

    Vec3 S = gpos(m, r), E = gpos(m, b), W = gpos(m, n);
    Vec3 up = vnorm(vec3_sub(E, S)), fore = vnorm(vec3_sub(W, E));
    Quat Gu = quat_normalize(mat4_get_rotation(m->node_global[r]));
    /* the hinge the elbow is bent about */
    /* (with it straight, or nearly, the one it would have bending towards the pole of its IK: never a chance one) */
    Vec3 rest = quat_rotate_vec3(quat_multiply(Gu, quat_conjugate(Bu)), hinge_r);
    for (int i = 0; i < G3D_ANIMATOR_IK; i++)
        if (a->ik[i].kind == 1 && a->ik[i].node == n && a->ik[i].has_pole) {
            Vec3 d = vec3_sub(to_model(a, a->ik[i].pole), S);
            d = vec3_sub(d, vec3_scale(up, vec3_dot(d, up)));
            if (vlen(d) > 1e-5f) rest = vec3_cross(vnorm(d), up);
        }
    Vec3 hinge = vec3_add(vec3_cross(up, fore), vec3_scale(rest, 0.25f));
    Quat Ru = frame_to(ar, hinge_r, up, hinge), Rf = frame_to(br, hinge_r, fore, hinge);

    const float o[3] = { 0, 0, 0 };
    Vec3 O = to_model(a, o);
    Vec3 u = vnorm(vec3_sub(to_model(a, k->tgt), O)), palm = vnorm(vec3_sub(to_model(a, k->palm), O));
    float bend = angle_between(fore, u);
    if (bend > k->max_ang) u = vnorm(quat_rotate_vec3(quat_from_axis_angle(vnorm(vec3_cross(fore, u)), k->max_ang), fore));
    /* how far the palm has to turn about the forearm from where the bent arm leaves it */
    Quat swing = from_to(u, fore);
    Vec3 neutral = quat_rotate_vec3(Rf, palm_r);
    float turn = clampf(about(fore, neutral, quat_rotate_vec3(swing, palm)), -1.9f, 1.9f);
    Ru = quat_multiply(quat_from_axis_angle(up, turn / 3.0f), Ru);
    Rf = quat_multiply(quat_from_axis_angle(fore, turn * 2.0f / 3.0f), Rf);
    Vec3 face = quat_rotate_vec3(quat_from_axis_angle(fore, turn), neutral);
    face = quat_rotate_vec3(quat_conjugate(swing), vec3_sub(face, vec3_scale(fore, vec3_dot(face, fore))));
    Quat Rh = frame_to(hr, palm_r, u, face);

    Quat up_parent = c >= 0 ? quat_normalize(mat4_get_rotation(m->node_global[c])) : quat_identity();
    Quat Nu = quat_normalize(quat_multiply(Ru, Bu)), Nf = quat_normalize(quat_multiply(Rf, Bf)),
         Nh = quat_normalize(quat_multiply(Rh, Bh));
    turn_node(m, r, quat_multiply(quat_conjugate(up_parent), Nu), k->w);
    turn_node(m, b, quat_multiply(quat_conjugate(Nu), Nf), k->w);
    turn_node(m, n, quat_multiply(quat_conjugate(Nf), Nh), k->w);

    /* the fingers, from the hand: towards the palm */
    Vec3 curl = vnorm(vec3_cross(hr, palm_r));
    turn_node(m, f, quat_multiply(quat_from_axis_angle(quat_rotate_vec3(quat_conjugate(Bh), curl), k->curl1), m->node_base_r[f]), k->w);
    if (g < m->node_count)
        turn_node(m, g, quat_multiply(quat_from_axis_angle(quat_rotate_vec3(quat_conjugate(Bg), curl), k->curl2), m->node_base_r[g]), k->w);
}

/* Only the 3x3 part of a matrix (columns) times a vector */
static Vec3 mat3_mul(const float *g, Vec3 v) {
    return vec3_make(g[0] * v.x + g[4] * v.y + g[8] * v.z, g[1] * v.x + g[5] * v.y + g[9] * v.z, g[2] * v.x + g[6] * v.y + g[10] * v.z);
}
/* Global of a node from the working pose (node_global is not up to date in the middle of blending) */
static Mat4 chain_global(G3DModel *m, int n) {
    Mat4 g = mat4_identity();
    for (int guard = 0; n >= 0 && guard < m->node_count; n = m->node_parent[n], guard++)
        g = mat4_multiply(mat4_trs(m->node_cur_t[n], m->node_cur_r[n], m->node_cur_s[n]), g);
    return g;
}

/* ---- the frame ---- */

float g3d_animator_node_pos(int an, int node, int axis) {
    Animator *a = get(an);
    if (!a || node < 0 || node >= a->nodes || axis < 0 || axis > 2) return 0.0f;
    g3d_anim_globals(a->m);
    Vec3 p = vec3_make(a->m->node_global[node].m[12], a->m->node_global[node].m[13], a->m->node_global[node].m[14]);
    if (a->draw_ent >= 0) {
        Mat4 w = g3d_entity_impl_get_world_matrix(a->draw_ent);
        p = vec3_add(mat3_mul(w.m, p), vec3_make(w.m[12], w.m[13], w.m[14]));
    }
    return axis == 0 ? p.x : (axis == 1 ? p.y : p.z);
}

void g3d_animator_update(int an, float dt) {
    Animator *a = get(an);
    if (!a) return;
    G3DModel *m = a->m;
    int nn = a->nodes;
    a->rd[0] = a->rd[1] = a->rd[2] = 0.0f;
    Vec3 rdl = vec3_make(0, 0, 0);       /* root motion, in the space of the root bone's parent */

    for (int l = 0; l < G3D_ANIMATOR_LAYERS; l++) {
        AnLayer *L = &a->L[l];
        /* avanzar */
        float t0c = L->cur.time, t0p = L->prev.time;
        int vc = advance(a, &L->cur, dt, &L->finished);
        int vp = L->prev.anim >= 0 ? advance(a, &L->prev, dt, NULL) : 0;
        float f = 1.0f;
        if (L->prev.anim >= 0 && L->fade_dur > 0.0f) {
            L->fade += dt;
            f = L->fade / L->fade_dur;
            if (f >= 1.0f) { f = 1.0f; L->prev.anim = -1; }
        }
        if (l > 0 && L->w != L->w_target) {
            float s = L->w_rate * dt;
            if (L->w_rate <= 0.0f || fabsf(L->w_target - L->w) <= s) L->w = L->w_target;
            else L->w += L->w < L->w_target ? s : -s;
        }
        int has_cur = L->cur.anim >= 0, has_prev = L->prev.anim >= 0;
        if (!has_cur && !has_prev) continue;
        float lw = l == 0 ? 1.0f : L->w;
        if (lw <= 0.0005f) continue;

        if (l == 0 && a->root_motion && m->root_node >= 0) {
            Vec3 d = has_cur ? state_root_disp(a, &L->cur, t0c, vc) : vec3_make(0, 0, 0);
            if (has_prev) d = vec3_lerp(state_root_disp(a, &L->prev, t0p, vp), d, f);
            rdl = d;
        }

        /* the layer pose: layer 0 straight into the working pose; the others separately and then on top */
        Vec3 *T = l == 0 ? m->node_cur_t : a->T1; Quat *R = l == 0 ? m->node_cur_r : a->R1; Vec3 *S = l == 0 ? m->node_cur_s : a->S1;
        if (has_cur) sample_state(a, &L->cur, T, R, S, a->T2, a->R2, a->S2);
        if (has_prev) {
            sample_state(a, &L->prev, a->T3, a->R3, a->S3, a->T2, a->R2, a->S2);
            if (!has_cur) {          /* the layer is fading out: what remains is the previous one with the missing weight */
                memcpy(T, a->T3, sizeof(Vec3) * nn); memcpy(R, a->R3, sizeof(Quat) * nn); memcpy(S, a->S3, sizeof(Vec3) * nn);
                lw *= 1.0f - f;
            } else if (f < 1.0f) {
                for (int n = 0; n < nn; n++) {
                    T[n] = vec3_lerp(a->T3[n], T[n], f);
                    S[n] = vec3_lerp(a->S3[n], S[n], f);
                    R[n] = quat_slerp(a->R3[n], R[n], f);
                }
            }
        }
        if (l == 0) {
            if (m->root_node >= 0) {
                int r = m->root_node;
                if (a->root_motion) {              /* the horizontal advance is taken out of the pose and delivered separately */
                    /* "horizontal" is the XZ plane of the MODEL, not that of the bone's local axes: in Mixamo rigs
                       the parent (Armature) is rotated 90 degrees and the hip's local Z is the vertical */
                    Mat4 P = chain_global(m, m->node_parent[r]);
                    Vec3 dl = vec3_sub(m->node_cur_t[r], m->node_base_t[r]);
                    Vec3 dm = mat3_mul(P.m, dl);
                    dm.y = 0.0f;
                    Mat4 Pi = affine_inverse(P);
                    m->node_cur_t[r] = vec3_sub(m->node_cur_t[r], mat3_mul(Pi.m, dm));
                } else if (m->lock_root) m->node_cur_t[r] = m->node_base_t[r];
            }
            continue;
        }
        for (int n = 0; n < nn; n++) {
            float w = lw * (L->mask ? L->mask[n] : 1.0f);
            if (w <= 0.0005f) continue;
            m->node_cur_t[n] = vec3_lerp(m->node_cur_t[n], T[n], w);
            m->node_cur_s[n] = vec3_lerp(m->node_cur_s[n], S[n], w);
            m->node_cur_r[n] = quat_slerp(m->node_cur_r[n], R[n], w);
        }
    }

    int any_ik = 0;
    for (int i = 0; i < G3D_ANIMATOR_IK; i++) if (a->ik[i].kind && a->ik[i].w > 0.0f) any_ik = 1;
    if (any_ik || a->root_motion) g3d_anim_globals(m);
    for (int i = 0; i < G3D_ANIMATOR_IK; i++) {
        AnIK *k = &a->ik[i];
        if (!k->kind || k->w <= 0.0f || k->node < 0 || k->node >= nn) continue;
        if (k->kind == 1) solve_two_bone(a, k); else if (k->kind == 2) solve_look_at(a, k); else if (k->kind == 3) solve_aim(a, k); else solve_hand(a, k);
        g3d_anim_globals(m);                 /* the next one sees the result of this one */
    }

    if (a->root_motion && m->root_node >= 0) {
        /* from the space of the root bone's parent to the model's and, with an entity, to the world */
        int p = m->node_parent[m->root_node];
        Vec3 d = p >= 0 ? mat3_mul(m->node_global[p].m, rdl) : rdl;
        d.y = 0.0f;                          /* the vertical stays in the pose (jumps, crouching) */
        if (a->draw_ent >= 0) {
            Mat4 w = g3d_entity_impl_get_world_matrix(a->draw_ent);
            d = mat3_mul(w.m, d);
        }
        a->rd[0] = d.x; a->rd[1] = d.y; a->rd[2] = d.z;
    }

    g3d_anim_finish(m);
}
