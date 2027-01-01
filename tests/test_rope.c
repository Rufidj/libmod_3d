/* Ropes (libmod_3d_rope.c): on the CPU, no window. Checks the properties, hanging from a hanging rope and from a level
   one (swing, climb, hand over hand, round the top), letting go, and that a body pushes only a solid rope. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <SDL.h>
#include "g_rhi.h"
#include "libmod_3d_scene.h"
#include "libmod_3d_rope.h"
#include "libmod_3d_cloth.h"

static int fails = 0;
static void check(const char *w, int ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", w); if (!ok) fails++; }

/* ---- a fake GPU: the ropes only need their buffers to exist ---- */
static rhi_buffer *fb_create(rhi_buffer_kind k, rhi_usage u, size_t size, const void *data) {
    (void)k; (void)u; (void)data; return (rhi_buffer *)calloc(1, size ? size : 1);
}
static void fb_update(rhi_buffer *b, size_t off, size_t size, const void *data) { (void)b; (void)off; (void)size; (void)data; }
static rhi_geometry *fb_geo(const rhi_vertex_layout *l, rhi_buffer *v, rhi_buffer *i, rhi_index_type t) {
    (void)l; (void)v; (void)i; (void)t; return (rhi_geometry *)calloc(1, 16);
}
static uint32_t fb_id(const rhi_buffer *b) { (void)b; return 0; }
static uint32_t fb_vao(const rhi_geometry *g) { (void)g; return 0; }
static rhi_backend_ops fake;

#define DT (1.0f / 60.0f)
#define G(id, what) g3d_rope_get(id, what)

static void run(int id, int frames) { for (int i = 0; i < frames; i++) g3d_rope_update(id, DT); }

/* a hanging rope: 6 m from a beam at (0,10,0) */
static int hanging(void) {
    int id = g3d_rope_create(0, 10, 0, 0, 4, 0, 15, 0.05f, 0.0f);
    g3d_rope_pin(id, 1, 0);
    return id;
}
/* a level one: 12 m along x at height 10, a little slack */
static int level(void) { return g3d_rope_create(0, 10, 0, 12, 10, 0, 30, 0.05f, 0.006f); }

/* across the level rope the way it is already swinging: its swing goes along -(front) */
static void pump_level(int id) {
    float front_z = cosf(G(id, G3D_ROPE_FACE) / 57295.78f);
    g3d_rope_hang(id, 0, (G(id, G3D_ROPE_SPIN) >= 0.0f) == (front_z < 0.0f) ? 1.0f : -1.0f, 0, DT);
}

/* swings in time with itself: pushes the way it is already going */
static float pump(int id, int frames) {
    float most = 0.0f, last = G(id, G3D_ROPE_HAND_X);
    for (int i = 0; i < frames; i++) {
        float x = G(id, G3D_ROPE_HAND_X);
        g3d_rope_hang(id, x >= last ? 1.0f : -1.0f, 0.0f, 0.0f, DT);
        last = x;
        g3d_rope_update(id, DT);
        if (fabsf(x) > most) most = fabsf(x);
    }
    return most;
}

int main(void) {
    memset(&fake, 0, sizeof(fake));
    fake.buffer_create = fb_create; fake.buffer_update = fb_update; fake.geometry_create = fb_geo;
    fake.buffer_id = fb_id; fake.geometry_vao = fb_vao;
    rhi_register_backend(RHI_BACKEND_GL, &fake);
    rhi_select_backend(RHI_BACKEND_GL);
    g3d_scene_impl_set_active(g3d_scene_impl_create("rope"));

    printf("properties\n");
    int v = hanging();
    run(v, 30);
    check("ids start at 1", v > 0);
    check("not grabbable unless said", g3d_rope_grab(0, 7, 0, 0, 0, 0, 1.0f, 0) == 0);
    check("set and get", g3d_rope_set(v, G3D_ROPE_GRABBABLE, 1) == 1 && G(v, G3D_ROPE_GRABBABLE) == 1.0f);
    check("unknown property and rope are refused", g3d_rope_set(v, 999, 1) == 0 && g3d_rope_set(30, G3D_ROPE_SWING, 1) == 0);

    printf("hanging rope\n");
    check("out of reach is not grabbed", g3d_rope_grab(5, 7, 0, 0, 0, 0, 1.0f, 0) == 0);
    check("grabbed within reach", g3d_rope_grab(0.2f, 7, 0, 0, 0, 0, 1.0f, 0) == v && G(v, G3D_ROPE_HELD) == 1.0f);
    float s = G(v, G3D_ROPE_ALONG);
    check("held at the height of the hands", fabsf(G(v, G3D_ROPE_HAND_Y) - 7.0f) < 0.5f);
    float few = pump(v, 120), more = pump(v, 600);
    printf("    swing after 2 s %.2f, later %.2f\n", few, more);
    check("pushing in time builds the swing over several goes", more > few * 1.5f && few > 0.01f);
    check("no higher than the top angle", -G(v, G3D_ROPE_DOWN_Y) >= cosf(70000.0f / 57295.78f) - 0.01f);
    float r = sqrtf(G(v, G3D_ROPE_HAND_X) * G(v, G3D_ROPE_HAND_X) + powf(G(v, G3D_ROPE_HAND_Y) - 10.0f, 2.0f));
    check("the hands stay on the circle of the rope", fabsf(r - s) < 0.01f);
    float x, y, z;
    g3d_rope_point(v, (int)(s / 0.4f) + 3, &x, &y, &z);
    check("the rope runs on below the hands", y < G(v, G3D_ROPE_HAND_Y));
    {   /* under the knees it has weight of its own: it lags behind the swing, and keeps its length */
        int n = g3d_rope_points(v), first = (int)((s + 1.3f) / 0.4f) + 1;
        float bend = 0.0f, stretch = 0.0f, last = G(v, G3D_ROPE_HAND_X);
        for (int f = 0; f < 400; f++) {
            float hx = G(v, G3D_ROPE_HAND_X);
            g3d_rope_hang(v, hx >= last ? 1.0f : -1.0f, 0, 0, DT);
            last = hx;
            g3d_rope_update(v, DT);
            float ax, ay, az, bx, by, bz;
            for (int i = first; i < n; i++) {
                g3d_rope_point(v, i - 1, &ax, &ay, &az); g3d_rope_point(v, i, &bx, &by, &bz);
                float e = fabsf(sqrtf((ax - bx) * (ax - bx) + (ay - by) * (ay - by) + (az - bz) * (az - bz)) - 0.4f);
                if (e > stretch) stretch = e;
            }
            g3d_rope_point(v, n - 1, &bx, &by, &bz);
            float off = fabsf((bx - G(v, G3D_ROPE_HAND_X)) * G(v, G3D_ROPE_DOWN_Y) - (by - G(v, G3D_ROPE_HAND_Y)) * G(v, G3D_ROPE_DOWN_X));
            if (off > bend) bend = off;
        }
        printf("    loose end: %.2f m off the line of the swing, stretch %.3f\n", bend, stretch);
        check("the loose end swings on its own", first < n - 1 && bend > 0.1f);
        check("and does not stretch", stretch < 0.03f);
    }
    {   /* turning round the rope: only when asked, little by little, a hand at a time */
        float from = G(v, G3D_ROPE_FACE), off[2] = {0, 0}, both = 0.0f;
        for (int f = 0; f < 30; f++) { g3d_rope_hang(v, 0, 0, 0, DT); g3d_rope_update(v, DT); }
        check("he keeps facing the same way", fabsf(G(v, G3D_ROPE_FACE) - from) < 1.0f);
        g3d_rope_set(v, G3D_ROPE_HEADING, from + 180000.0f);
        g3d_rope_hang(v, 0, 0, 0, DT);
        check("does not turn in one go", fabsf(G(v, G3D_ROPE_FACE) - from) < 5000.0f);
        for (int f = 0; f < 120; f++) {
            g3d_rope_hang(v, 0, 0, 0, DT); g3d_rope_update(v, DT);
            float a = G(v, G3D_ROPE_HAND0_MOVE), b = G(v, G3D_ROPE_HAND1_MOVE);
            if (a < 1.0f) off[0] = 1; if (b < 1.0f) off[1] = 1;
            if (a < 1.0f && b < 1.0f) both = 1;
        }
        float left = fmodf(fabsf(G(v, G3D_ROPE_FACE) - from), 360000.0f);
        check("gets to face the other way", fabsf(left - 180000.0f) < 1500.0f);
        check("with both hands in turn, never both off", off[0] && off[1] && !both);
        check("and ends with both on the rope", G(v, G3D_ROPE_HAND0_MOVE) == 1.0f && G(v, G3D_ROPE_HAND1_MOVE) == 1.0f);
        g3d_rope_set(v, G3D_ROPE_HEADING, 90000.0f);            /* to +x, for the body below */
        for (int f = 0; f < 120; f++) { g3d_rope_hang(v, 0, 0, 0, DT); g3d_rope_update(v, DT); }
    }
    {   /* the feet clamp it: taut from the hands to them */
        float hx, hy, ax, ay, az, worst = 0.0f;
        g3d_rope_set(v, G3D_ROPE_FEET, 1.6f);
        for (int f = 0; f < 60; f++) {
            g3d_rope_hang(v, 0, 0, 0, DT);
            g3d_rope_update(v, DT);
        }
        hx = G(v, G3D_ROPE_HAND_X); hy = G(v, G3D_ROPE_HAND_Y);
        for (int i = (int)ceilf(G(v, G3D_ROPE_ALONG) / 0.4f); i < g3d_rope_points(v); i++) {
            if (0.4f * i - G(v, G3D_ROPE_ALONG) > 1.6f) break;
            g3d_rope_point(v, i, &ax, &ay, &az);
            /* how far from the line that runs from the anchor through the hands */
            float dx = G(v, G3D_ROPE_DOWN_X), dy = G(v, G3D_ROPE_DOWN_Y), dz = G(v, G3D_ROPE_DOWN_Z), ox, oy, oz;
            g3d_rope_point(v, 0, &ox, &oy, &oz);
            float l = (ax - ox) * dx + (ay - oy) * dy + (az - oz) * dz;
            float off = sqrtf((ax - ox - dx * l) * (ax - ox - dx * l) + (ay - oy - dy * l) * (ay - oy - dy * l) + (az - oz - dz * l) * (az - oz - dz * l));
            if (off > worst) worst = off;
        }
        check("clamped by the feet it runs straight down to them", worst < 0.02f && hy > ay);
        {   /* climbing, the rope stays where it is: the hands go along it */
            int k = (int)(G(v, G3D_ROPE_ALONG) / 0.4f) + 1;
            float was = G(v, G3D_ROPE_ALONG), slid = 0.0f, x0, y0, z0;
            g3d_rope_point(v, 0, &x0, &y0, &z0);                     /* the anchor */
            for (int f = 0; f < 30; f++) {
                g3d_rope_hang(v, 0, 0, 0.5f, DT);
                g3d_rope_update(v, DT);
                g3d_rope_point(v, k, &ax, &ay, &az);
                float e = fabsf(sqrtf((ax - x0) * (ax - x0) + (ay - y0) * (ay - y0) + (az - z0) * (az - z0)) - 0.4f * k);
                if (e > slid) slid = e;                                  /* its distance along the rope */
            }
            printf("    climbed %.2f m, a point of the rope ran %.3f\n", was - G(v, G3D_ROPE_ALONG), slid);
            check("and does not run as he climbs", was - G(v, G3D_ROPE_ALONG) > 0.2f && slid < 0.01f);
            for (int f = 0; f < 30; f++) { g3d_rope_hang(v, 0, 0, -0.5f, DT); g3d_rope_update(v, DT); }
        }
        g3d_rope_set(v, G3D_ROPE_FEET, 0.0f);
    }
    {
        int n = g3d_rope_points(v);
        float near = 1.0e9f, ax, ay, az;
        for (int i = 0; i < n; i++) {
            g3d_rope_point(v, i, &ax, &ay, &az);
            float e = fabsf(ax - G(v, G3D_ROPE_HAND_X)) + fabsf(ay - G(v, G3D_ROPE_HAND_Y)) + fabsf(az - G(v, G3D_ROPE_HAND_Z));
            if (e < near) near = e;
        }
        check("a point of the rope is in the hands", near < 0.001f);
    }
    for (int i = 0; i < 60; i++) { g3d_rope_hang(v, 0, 0, 1.0f, DT); g3d_rope_update(v, DT); }
    check("climbs", G(v, G3D_ROPE_ALONG) < s - 1.0f);
    g3d_rope_set(v, G3D_ROPE_CLIMBABLE, 0); s = G(v, G3D_ROPE_ALONG);
    for (int i = 0; i < 30; i++) g3d_rope_hang(v, 0, 0, 1.0f, DT);
    check("not climbable: stays where it was grabbed", G(v, G3D_ROPE_ALONG) == s);
    pump(v, 240);
    g3d_rope_release(v);
    float vx = G(v, G3D_ROPE_VX), vy = G(v, G3D_ROPE_VY);
    check("let go with the speed of the swing", G(v, G3D_ROPE_HELD) == 0.0f && sqrtf(vx * vx + vy * vy) > 0.3f);
    check("not taken again at once", g3d_rope_grab(x, y, z, 0, 0, 0, 5.0f, 0) != v);
    run(v, 60);
    g3d_rope_point(v, 10, &x, &y, &z);
    check("the released rope swings free and stays its length", sqrtf(x * x + (y - 10) * (y - 10) + z * z) <= 4.05f);
    g3d_rope_set(v, G3D_ROPE_SWING, 0);
    g3d_rope_grab(x, y, z, 0, 0, 0, 1.0f, 0);
    check("swing off: pushing does nothing", G(v, G3D_ROPE_HELD) == 1.0f);
    g3d_rope_destroy(v);

    printf("at rest\n");
    {   /* a loose hanging rope in a light wind leans a little, all of it in a line: no bends */
        int w = hanging();
        g3d_rope_set_wind(w, 1.0f, 0.0f, 0.6f, 0.25f);
        g3d_rope_set(w, G3D_ROPE_DAMPING, 0.985f);
        float worst = 0.0f, ex = 0.0f, ey = 0.0f, ez = 0.0f;
        for (int f = 0; f < 600; f++) {
            g3d_rope_update(w, DT);
            float px, py, pz;
            int n = g3d_rope_points(w);
            g3d_rope_point(w, n - 1, &ex, &ey, &ez);
            for (int i = 1; i < n - 1; i++) {
                float t = (float)i / (n - 1);
                g3d_rope_point(w, i, &px, &py, &pz);
                float d = sqrtf((px - ex * t) * (px - ex * t) + (pz - ez * t) * (pz - ez * t));
                if (d > worst) worst = d;
            }
            if (f == 599) printf("    first 10 s: worst bend %.3f, tip %.2f m down\n", worst, 10.0f - ey);
        }
        check("hangs nearly in a line, and does not stretch", worst < 0.15f && ey > 3.9f);
        g3d_rope_destroy(w);
    }

    printf("level rope\n");
    int h = level();
    g3d_rope_set(h, G3D_ROPE_GRABBABLE, 1);
    g3d_rope_point(h, 15, &x, &y, &z);
    float born = 10.0f - y;
    run(h, 180);
    g3d_rope_point(h, 15, &x, &y, &z);
    float rest = 10.0f - y;
    check("sags a little on its own", rest > 0.2f && rest < 1.2f);
    check("is born near that sag, it does not fall into it", fabsf(born - rest) < 0.3f);
    check("grabbed in the middle", g3d_rope_grab(x, y, z, 0, 0, 2.0f, 1.0f, 0) == h && G(h, G3D_ROPE_LEVEL) == 1.0f);
    check("faces the way it was going", cosf(G(h, G3D_ROPE_FACE) / 57295.78f) > 0.9f);
    for (int i = 0; i < 240; i++) { g3d_rope_hang(h, 0, 0, 0, DT); g3d_rope_update(h, DT); }
    float held = 10.0f - G(h, G3D_ROPE_HAND_Y);
    printf("    sag at rest %.2f, with the weight %.2f\n", rest, held);
    check("gives under the weight", held > rest + 0.3f);
    g3d_rope_point(h, 15, &x, &y, &z);
    check("the rope goes through the hands", fabsf(10.0f - y - held) < 0.15f);
    s = G(h, G3D_ROPE_ALONG);
    for (int i = 0; i < 180; i++) { g3d_rope_hang(h, 0, 0, 1.0f, DT); g3d_rope_update(h, DT); }
    check("goes along it hand over hand", G(h, G3D_ROPE_ALONG) > s + 0.8f);
    check("two hands on the rope", fabsf(G(h, G3D_ROPE_HAND0_X) - G(h, G3D_ROPE_HAND1_X)) > 0.1f);
    int turned = 0; float before = 0.0f;
    for (int i = 0; i < 1800 && !turned; i++) {
        pump_level(h);
        g3d_rope_update(h, DT);
        float a = G(h, G3D_ROPE_ANGLE);
        if (fabsf(a - before) > 300000.0f) turned = 1;
        before = a;
    }
    check("with enough swing it goes round the top", turned);
    g3d_rope_set(h, G3D_ROPE_FULL_TURN, 0);
    float most = 0.0f;
    for (int i = 0; i < 900; i++) {
        pump_level(h);
        if (i > 60 && fabsf(G(h, G3D_ROPE_ANGLE)) > most) most = fabsf(G(h, G3D_ROPE_ANGLE));
    }
    check("full turn off: stops at the top angle", most <= 70100.0f && most > 60000.0f);
    g3d_rope_release(0);
    run(h, 600);
    g3d_rope_point(h, 15, &x, &y, &z);
    check("springs back to its rest", fabsf(10.0f - y - rest) < 0.2f);

    printf("bodies\n");
    float y0 = y, z0 = z;
    for (int i = 0; i < 5; i++) { g3d_cloth_push_capsule(x + 0.2f, y0 - 1, z0, x + 0.2f, y0 + 1, z0, 0.35f); g3d_rope_update(h, DT); }
    float x1, y1, z1;
    g3d_rope_point(h, 15, &x1, &y1, &z1);
    check("a solid rope gives way", fabsf(x1 - x) + fabsf(z1 - z0) > 0.05f);
    {   /* a hanging one with a body in it keeps its segments: nothing gaps */
        int w = hanging();
        run(w, 30);
        for (int i = 0; i < 20; i++) { g3d_cloth_push_capsule(-0.3f + 0.03f * i, 5, 0, -0.3f + 0.03f * i, 7, 0, 0.3f); g3d_rope_update(w, DT); }
        float worst = 0.0f, px, py, pz, qx, qy, qz;
        for (int i = 1; i < g3d_rope_points(w); i++) {
            g3d_rope_point(w, i - 1, &px, &py, &pz); g3d_rope_point(w, i, &qx, &qy, &qz);
            float e = fabsf(sqrtf((px - qx) * (px - qx) + (py - qy) * (py - qy) + (pz - qz) * (pz - qz)) - 0.4f);
            if (e > worst) worst = e;
        }
        check("pushed, its segments keep their length", worst < 0.02f);
        g3d_rope_destroy(w);
        SDL_Delay(100);
    }
    SDL_Delay(100);
    run(h, 300);
    g3d_rope_set(h, G3D_ROPE_SOLID, 0);
    g3d_rope_point(h, 15, &x, &y, &z);
    g3d_cloth_push(x, y, z + 0.1f, 0.35f);
    run(h, 1);
    g3d_rope_point(h, 15, &x1, &y1, &z1);
    check("one that is not solid does not", fabsf(z1 - z) < 0.02f);

    {   /* swinging one way after having drifted across it: it ends up in the line he pushes along */
        g3d_rope_release(0);
        int id = g3d_rope_create(60, 20, 0, 60, 10, 0, 50, 0.05f, 0.0f);
        g3d_rope_pin(id, 1, 0);
        g3d_rope_set(id, G3D_ROPE_GRABBABLE, 1.0f);
        g3d_rope_grab(60, 14, 0, 0, 0, 4.0f, 1.0f, 90000.0f);          /* taken with speed along z */
        float last = 60.0f, far = 0.0f, aside = 0.0f;
        for (int f = 0; f < 480; f++) {
            float x = G(id, G3D_ROPE_HAND_X);
            g3d_rope_hang(id, x >= last ? 1.0f : -1.0f, 0, 0, DT); g3d_rope_update(id, DT);
            last = x;
            if (f > 240) { far = fmaxf(far, fabsf(G(id, G3D_ROPE_HAND_X) - 60.0f)); aside = fmaxf(aside, fabsf(G(id, G3D_ROPE_HAND_Z))); }
        }
        printf("    pushed along x: %.2f m that way, %.2f aside\n", far, aside);
        check("it swings the way it is pushed", far > 1.0f && aside < far * 0.1f);
        g3d_rope_release(0);
    }
    {   /* on the level rope: turning to face along it, and going hand over hand that way */
        g3d_rope_release(0);
        int id = level();
        g3d_rope_set(id, G3D_ROPE_GRABBABLE, 1.0f);
        run(id, 120);
        float x, y, z; g3d_rope_point(id, 14, &x, &y, &z);
        g3d_rope_grab(x, y, z, 0, 0, 0, 1.0f, 0.0f);
        float across = G(id, G3D_ROPE_FACE);
        g3d_rope_set(id, G3D_ROPE_HEADING, 90000.0f);                 /* +x, the way the rope goes */
        for (int f = 0; f < 90; f++) { g3d_rope_hang(id, 0, 0, 0, DT); g3d_rope_update(id, DT); }
        check("on the level rope he turns to face along it", fabsf(G(id, G3D_ROPE_FACE) - 90000.0f) < 1500.0f);
        float s = G(id, G3D_ROPE_ALONG);
        int leads = 0, last = -1, both = 0;
        for (int f = 0; f < 120; f++) {
            g3d_rope_hang(id, 0, 0, 1.0f, DT); g3d_rope_update(id, DT);
            float a = G(id, G3D_ROPE_HAND0_MOVE), b = G(id, G3D_ROPE_HAND1_MOVE);
            if (a < 1.0f && b < 1.0f) both = 1;
            int moving = (a < 1.0f) ? 0 : ((b < 1.0f) ? 1 : -1);
            if (moving >= 0 && moving != last) { leads++; last = moving; }
        }
        check("and goes along it a hand past the other", G(id, G3D_ROPE_ALONG) - s > 0.9f && leads >= 3 && !both);
        g3d_rope_set(id, G3D_ROPE_HEADING, across + 180000.0f);
        for (int f = 0; f < 120; f++) { g3d_rope_hang(id, 0, 0, 0, DT); g3d_rope_update(id, DT); }
        float left = fmodf(fabsf(G(id, G3D_ROPE_FACE) - across), 360000.0f);
        check("and turns to face the other side", fabsf(left - 180000.0f) < 1500.0f);
        g3d_rope_release(0);
    }
    {   /* held near the top of a long rope and swung: the long tail under him follows, it does not snake */
        g3d_rope_release(0);
        int id = g3d_rope_create(40, 20, 0, 40, 8, 0, 60, 0.05f, 0.0f);
        g3d_rope_pin(id, 1, 0);
        g3d_rope_set(id, G3D_ROPE_GRABBABLE, 1.0f);
        run(id, 60);
        g3d_rope_grab(40, 17.5f, 0, 0, 0, 0, 1.0f, 90000.0f);
        float wave = 0.0f, mean = 0.0f, jerk = 0.0f, last = 40.0f, p1[3] = {0}, p2[3] = {0};
        float shiver = 0.0f, q1[256][3] = {{0}}, q2[256][3] = {{0}};
        for (int f = 0; f < 900; f++) {
            float hx = G(id, G3D_ROPE_HAND_X);
            float push = (f < 500) ? ((hx >= last) ? 1.0f : -1.0f) : 0.0f;
            last = hx;
            g3d_rope_hang(id, push, 0, 0, DT);
            g3d_rope_update(id, DT);
            int n = g3d_rope_points(id), first = (int)((G(id, G3D_ROPE_ALONG) + 0.95f) / 0.2f) + 1;
            float a[3], b[3], p[3], worst = 0.0f;
            g3d_rope_point(id, first, &a[0], &a[1], &a[2]); g3d_rope_point(id, n - 1, &b[0], &b[1], &b[2]);
            float c[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, cc = c[0] * c[0] + c[1] * c[1] + c[2] * c[2];
            for (int i = first; i < n; i++) {
                g3d_rope_point(id, i, &p[0], &p[1], &p[2]);
                float d[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]}, l = (d[0] * c[0] + d[1] * c[1] + d[2] * c[2]) / cc;
                float e = sqrtf((d[0] - c[0] * l) * (d[0] - c[0] * l) + (d[1] - c[1] * l) * (d[1] - c[1] * l) + (d[2] - c[2] * l) * (d[2] - c[2] * l));
                if (e > worst) worst = e;
            }
            if (f > 2) { float j = sqrtf((b[0] - 2 * p1[0] + p2[0]) * (b[0] - 2 * p1[0] + p2[0]) + (b[1] - 2 * p1[1] + p2[1]) * (b[1] - 2 * p1[1] + p2[1]));
                         if (f > 30 && j > jerk) jerk = j; }
            for (int k = 0; k < 3; k++) { p2[k] = p1[k]; p1[k] = b[k]; }
            {   /* the quick shiver: how differently each point speeds up from its two neighbours */
                float acc[256][3], sum = 0.0f;
                for (int i = first; i < n; i++) {
                    g3d_rope_point(id, i, &p[0], &p[1], &p[2]);
                    for (int k = 0; k < 3; k++) { acc[i][k] = p[k] - 2 * q1[i][k] + q2[i][k]; q2[i][k] = q1[i][k]; q1[i][k] = p[k]; }
                }
                for (int i = first + 1; i < n - 1; i++) {
                    float e = 0.0f;
                    for (int k = 0; k < 3; k++) { float d = acc[i][k] - (acc[i - 1][k] + acc[i + 1][k]) * 0.5f; e += d * d; }
                    sum += sqrtf(e) / (n - first);
                }
                if (f > 30) shiver += sum / 870.0f;
            }
            if (f > 30) { mean += worst / 870.0f; if (worst > wave) wave = worst; }
        }
        printf("    quick shiver %.5f\n", shiver);
        printf("    long tail: bends %.2f m at most, %.2f on average; tip jerk %.3f\n", wave, mean, jerk);
        check("a long tail moves in slow waves, without shiver or jerks", wave > 0.5f && shiver < 0.0005f && jerk < 0.05f);
    }

    printf(fails ? "FAILED: %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
