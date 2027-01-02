/* Two-bone IK: the foot reaches its target and, when a pole is given, the knee goes to the side of the pole.
 * The model is a bare chain of three nodes (hip, knee, foot): no meshes, no GPU. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "g3d.h"
#include "libmod_3d_animator.h"
#include "libmod_3d_mesh.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static int parent[3] = { -1, 0, 1 };
static Vec3 base_t[3], cur_t[3], base_s[3], cur_s[3];
static Quat base_r[3], cur_r[3];
static Mat4 global[3];

static Vec3 at(int n) { return vec3_make(global[n].m[12], global[n].m[13], global[n].m[14]); }

/* How far the knee is towards the pole, seen across the line from hip to foot */
static float towards(Vec3 pole)
{
    Vec3 hip = at(0), line = vec3_sub(at(2), hip);
    line = vec3_scale(line, 1.0f / sqrtf(vec3_dot(line, line)));
    Vec3 knee = vec3_sub(at(1), hip), aim = vec3_sub(pole, hip);
    knee = vec3_sub(knee, vec3_scale(line, vec3_dot(knee, line)));
    aim = vec3_sub(aim, vec3_scale(line, vec3_dot(aim, line)));
    float l = sqrtf(vec3_dot(knee, knee) * vec3_dot(aim, aim));
    return l > 1e-9f ? vec3_dot(knee, aim) / l : 0.0f;
}

/* a left arm hanging by the side, as the hand solver takes it: shoulder, elbow, wrist and two finger joints */
static void test_hand(void)
{
    static int par[5] = { -1, 0, 1, 2, 3 };
    static Vec3 bt[5], ct[5], bs[5], cs[5];
    static Quat br[5], cr[5];
    static Mat4 gl[5];
    G3DModel m;
    memset(&m, 0, sizeof(m));
    bt[0] = vec3_make(0.2f, 1.4f, 0.0f); bt[1] = vec3_make(0.0f, -0.3f, 0.0f); bt[2] = vec3_make(0.0f, -0.27f, 0.0f);
    bt[3] = vec3_make(0.0f, -0.08f, 0.0f); bt[4] = vec3_make(0.0f, -0.04f, 0.0f);
    for (int n = 0; n < 5; n++) { br[n] = quat_identity(); bs[n] = vec3_make(1.0f, 1.0f, 1.0f); }
    memcpy(ct, bt, sizeof(ct)); memcpy(cr, br, sizeof(cr)); memcpy(cs, bs, sizeof(cs));
    m.node_count = 5; m.node_parent = par;
    m.node_base_t = bt; m.node_base_r = br; m.node_base_s = bs;
    m.node_cur_t = ct; m.node_cur_r = cr; m.node_cur_s = cs;
    m.node_global = gl; m.root_node = -1;

    int an = g3d_animator_create(&m);
    CHECK(an >= 0);
    /* the wrist up and ahead of the shoulder; fingers asked straight ahead, which would fold the wrist over */
    const float ahead[3] = { 0.0f, 0.0f, 1.0f }, inward[3] = { -1.0f, 0.0f, 0.0f };
    g3d_animator_ik(an, 0, 2, 0.2f, 1.9f, 0.2f, 1.0f);
    g3d_animator_ik_pole(an, 0, 1.0f, 1.4f, 0.2f);
    g3d_animator_hand(an, 1, 2, ahead, inward, 1.0f, 1.0f, 0.5f, 1.0f);
    g3d_animator_update(an, 0.0f);
    Vec3 e = vec3_make(gl[1].m[12], gl[1].m[13], gl[1].m[14]), w = vec3_make(gl[2].m[12], gl[2].m[13], gl[2].m[14]);
    Vec3 f = vec3_make(gl[3].m[12], gl[3].m[13], gl[3].m[14]), d = vec3_make(gl[4].m[12], gl[4].m[13], gl[4].m[14]);
    Vec3 fore = vec3_normalize(vec3_sub(w, e)), hand = vec3_normalize(vec3_sub(f, w)), tip = vec3_normalize(vec3_sub(d, f));
    Vec3 miss = vec3_sub(w, vec3_make(0.2f, 1.9f, 0.2f));
    CHECK(sqrtf(vec3_dot(miss, miss)) <= 0.002f);               /* the wrist stays where the IK left it */
    CHECK(acosf(vec3_dot(fore, hand)) <= 0.51f);                /* and bends no more than allowed */
    CHECK(fabsf(acosf(vec3_dot(hand, tip)) - 1.0f) <= 0.01f);   /* the fingers closed as asked */
    CHECK(vec3_dot(tip, vec3_make(-1.0f, 0.0f, 0.0f)) > 0.3f);  /* towards the palm */
    g3d_animator_destroy(an);
}

int main(void)
{
    G3DModel m;
    memset(&m, 0, sizeof(m));
    /* a leg hanging from 2 m, the knee a little forward (+z) */
    base_t[0] = vec3_make(0.0f, 2.0f, 0.0f);
    base_t[1] = vec3_make(0.0f, -1.0f, 0.05f);
    base_t[2] = vec3_make(0.0f, -1.0f, -0.05f);
    for (int n = 0; n < 3; n++) { base_r[n] = quat_identity(); base_s[n] = vec3_make(1.0f, 1.0f, 1.0f); }
    m.node_count = 3;
    m.node_parent = parent;
    m.node_base_t = base_t; m.node_base_r = base_r; m.node_base_s = base_s;
    m.node_cur_t = cur_t; m.node_cur_r = cur_r; m.node_cur_s = cur_s;
    m.node_global = global;
    m.root_node = -1;

    int an = g3d_animator_create(&m);
    CHECK(an >= 0);

    /* targets below, to the front, to a side; poles all round, the awkward ones too (opposite the rest bend) */
    const float targets[4][3] = { { 0.0f, 0.6f, 0.0f }, { 0.0f, 0.9f, 0.8f }, { 0.7f, 0.8f, -0.3f }, { -0.5f, 1.2f, 0.4f } };
    const float poles[6][3] = { { 0, 0, 5 }, { 0, 0, -5 }, { 5, 0, 0 }, { -5, 0, 0 }, { 3, 0, -3 }, { -3, 0, 3 } };
    for (int t = 0; t < 4; t++)
        for (int p = 0; p < 6; p++) {
            /* no animation is playing: the game, or this test, puts the pose back every frame */
            memcpy(cur_t, base_t, sizeof(cur_t)); memcpy(cur_r, base_r, sizeof(cur_r)); memcpy(cur_s, base_s, sizeof(cur_s));
            Vec3 pole = vec3_make(poles[p][0], 1.3f + poles[p][1], poles[p][2]);
            g3d_animator_ik(an, 0, 2, targets[t][0], targets[t][1], targets[t][2], 1.0f);
            g3d_animator_ik_pole(an, 0, pole.x, pole.y, pole.z);
            g3d_animator_update(an, 0.0f);
            Vec3 miss = vec3_sub(at(2), vec3_make(targets[t][0], targets[t][1], targets[t][2]));
            float side = towards(pole);
            if (sqrtf(vec3_dot(miss, miss)) > 0.002f || side < 0.99f)
                printf("target %d pole %d: miss %.4f, knee towards pole %.3f\n", t, p, sqrtf(vec3_dot(miss, miss)), side);
            CHECK(sqrtf(vec3_dot(miss, miss)) <= 0.002f);
            CHECK(side >= 0.99f);
        }

    /* aim: the bone from node 1 to node 2 points at the target */
    for (int t = 0; t < 4; t++) {
        memcpy(cur_t, base_t, sizeof(cur_t)); memcpy(cur_r, base_r, sizeof(cur_r)); memcpy(cur_s, base_s, sizeof(cur_s));
        g3d_animator_ik_off(an, 0);
        g3d_animator_aim(an, 1, 1, targets[t][0], targets[t][1], targets[t][2], 1.0f);
        g3d_animator_update(an, 0.0f);
        Vec3 bone = vec3_sub(at(2), at(1)), want = vec3_sub(vec3_make(targets[t][0], targets[t][1], targets[t][2]), at(1));
        float on = vec3_dot(bone, want) / sqrtf(vec3_dot(bone, bone) * vec3_dot(want, want));
        if (on < 0.999f) printf("aim %d: %.4f\n", t, on);
        CHECK(on >= 0.999f);
    }

    g3d_animator_destroy(an);
    test_hand();
    if (!fails) printf("ok\n");
    return fails ? 1 : 0;
}
