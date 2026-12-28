/*
 * libmod_3d_sprite.c - 2D sprites in the 3D world (see libmod_3d_sprite.h).
 *
 * The quad is built in the shader from the center, the "right" and "up" of the
 * facing mode and the anchor point, so a sprite is ONE draw of 4
 * vertices without touching buffers. It is drawn with depth test on and
 * depth writes, and with alpha test (discard): that makes the sprite
 * sit in the scene like any other solid object, without sorting transparencies.
 */
#include "libmod_3d_sprite.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_math.h"
#include "libmod_3d_light.h"
#include "libmod_3d_renderer.h"

#include <SDL.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SPRITE_MAX 4096

typedef struct {
    int   used;
    int   visible;
    int   scene;
    float x, y, z;
    float ox, oy, oz, oyaw;       /* origin and rotation (radians, Y axis) of the group (a map placed in the world): x,y,z are rotated and added when drawing */
    unsigned int tex;
    int   px_w, px_h;             /* size of the WHOLE graphic, in pixels */
    float uscale, vscale;         /* in case the texture comes padded to a power of two */
    int   cell_x, cell_y, cell_w, cell_h;   /* crop inside the graphic (0 = whole) */
    int   cols, rows, frame;      /* sprite sheet grid */
    float height;                 /* height in world units (0 = use ppu) */
    float ppu;                    /* pixels per world unit */
    float anchor_x, anchor_y;
    int   billboard;
    float cutout;
    float r, g, b, a;
    int   flip_x;
    float scale;                  /* the 'size' local (1.0 = 100%) */
    int   shadow;
    int   smooth;                 /* 0 = pixel art (nearest), 1 = suavizado */
    int   lit;                    /* 1 = affected by the scene light */
    int   snap;                   /* 1 = snap to screen pixel (pixel art) */
} Sprite;

static Sprite g_spr[SPRITE_MAX];
static float g_spr_org[4] = { 0, 0, 0, 0 };   /* origin and rotation given to sprites created from now on (see g3d_sprite_set_origin) */
void g3d_sprite_set_origin(float x, float y, float z, float yaw) { g_spr_org[0] = x; g_spr_org[1] = y; g_spr_org[2] = z; g_spr_org[3] = yaw; }
/* world position of a sprite (with its group's origin and rotation) */
static void spr_world(const Sprite *s, float *wx, float *wy, float *wz) {
    float c = cosf(s->oyaw), n = sinf(s->oyaw);
    *wx = s->ox + s->x * c + s->z * n; *wy = s->oy + s->y; *wz = s->oz - s->x * n + s->z * c;
}
static int    g_spr_top = 0;      /* one above the last one used */
static int    g_spr_n   = 0;

#ifndef VITA
static G3DShaderProgram *g_shader = NULL;
static G3DShaderProgram *g_shader_depth = NULL;
static rhi_geometry *g_geo = NULL; static rhi_buffer *g_rvb = NULL;
/* Own samplers: filtering is NOT changed on the texture, which is the same one
   BennuGD2 uses to draw in 2D and must not be changed behind its back. */
static GLuint g_smp_nearest = 0, g_smp_linear = 0;

static const char *spr_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 aCorner;\n"            /* (0,0) top-left .. (1,1) bottom-right */
    "uniform vec3 uCenter; uniform vec3 uRight; uniform vec3 uUp;\n"
    "uniform vec2 uSize; uniform vec2 uAnchor; uniform vec4 uUV; uniform float uFlip;\n"
    "uniform vec3 uSnap;\n"
    "uniform mat4 uViewProj;\n"
    "out vec2 vUV;\n"
    "void main(){\n"
    "  float cx = mix(aCorner.x, 1.0 - aCorner.x, uFlip);\n"
    "  vUV = vec2(mix(uUV.x, uUV.z, cx), mix(uUV.y, uUV.w, aCorner.y));\n"
    "  vec3 wp = uCenter + uRight * ((aCorner.x - uAnchor.x) * uSize.x)\n"
    "                    + uUp    * ((uAnchor.y - aCorner.y) * uSize.y);\n"
    "  vec4 pos = uViewProj * vec4(wp, 1.0);\n"
    /* Pixel snapping: a pixel art sprite that falls between screen pixels
       shimmers when moving (the drawing's lines jump from one pixel to another). Its
       screen position is rounded to whole pixels and the dancing stops.
       uSnap = 0 disables it (useful if the sprite is big or rotated). */
    "  if (uSnap.x > 0.5 && pos.w > 0.0) {\n"
    "      vec2 px = (pos.xy / pos.w) * 0.5 * uSnap.yz;\n"
    "      px = floor(px + 0.5);\n"
    "      pos.xy = (px / (0.5 * uSnap.yz)) * pos.w;\n"
    "  }\n"
    "  gl_Position = pos;\n"
    "}\n";

static const char *spr_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uTex; uniform vec4 uTint; uniform float uCutout;\n"
    "uniform vec3 uLuz;\n"                     /* scene light (ambient + sun) */
    "void main(){\n"
    "  vec4 c = texture(uTex, vUV);\n"
    "  if (c.a < uCutout) discard;\n"          /* alpha test: neither blending nor sorting */
    "  F = vec4(c.rgb * uTint.rgb * uLuz, c.a * uTint.a);\n"
    "}\n";

static const char *spr_frag_depth =
    "#version 330 core\n"
    "in vec2 vUV;\n"
    "uniform sampler2D uTex; uniform float uCutout;\n"
    "void main(){ if (texture(uTex, vUV).a < uCutout) discard; }\n";

static void ensure_gl(void) {
    if (g_geo) return;
    g_shader       = g3d_shader_create(spr_vert, spr_frag);
    g_shader_depth = g3d_shader_create(spr_vert, spr_frag_depth);
    /* corners: (0,0) top-left of the graphic, (1,1) bottom-right */
    float quad[8] = { 0.0f,1.0f,  1.0f,1.0f,  0.0f,0.0f,  1.0f,0.0f };
    { int comps[1] = {2}; g_geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, quad, sizeof(quad), 1, comps, &g_rvb); }

    glGenSamplers(1, &g_smp_nearest);
    glSamplerParameteri(g_smp_nearest, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(g_smp_nearest, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glSamplerParameteri(g_smp_nearest, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(g_smp_nearest, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenSamplers(1, &g_smp_linear);
    glSamplerParameteri(g_smp_linear, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(g_smp_linear, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(g_smp_linear, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(g_smp_linear, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
#endif

/* --------------------------------------------------------------------------- */

static Sprite *get(int id) {
    if (id < 0 || id >= SPRITE_MAX || !g_spr[id].used) return NULL;
    return &g_spr[id];
}

int g3d_sprite_create(int scene_id, float x, float y, float z) {
    for (int i = 1; i < SPRITE_MAX; i++) {
        if (g_spr[i].used) continue;
        Sprite *s = &g_spr[i];
        memset(s, 0, sizeof(*s));
        s->used = 1; s->visible = 1; s->scene = scene_id;
        s->x = x; s->y = y; s->z = z;
        s->ox = g_spr_org[0]; s->oy = g_spr_org[1]; s->oz = g_spr_org[2]; s->oyaw = g_spr_org[3];
        s->anchor_x = 0.5f; s->anchor_y = 1.0f;   /* feet at x,y,z */
        s->billboard = G3D_SPRITE_CYLINDRICAL;
        s->cutout = 0.5f;
        s->r = s->g = s->b = s->a = 1.0f;
        s->ppu = 32.0f;                           /* 32 px = 1 unit, until told otherwise */
        s->scale = 1.0f;
        s->shadow = 1;
        s->lit = 1;                               /* make it belong to the world */
        s->snap = 1;                              /* steady pixel art, no shimmering */
        s->uscale = s->vscale = 1.0f;
        if (i >= g_spr_top) g_spr_top = i + 1;
        g_spr_n++;
        return i;
    }
    return -1;
}

void g3d_sprite_destroy(int id) {
    Sprite *s = get(id);
    if (!s) return;
    s->used = 0;
    g_spr_n--;
    while (g_spr_top > 0 && !g_spr[g_spr_top - 1].used) g_spr_top--;
}

void g3d_sprites_clear(void) {
    memset(g_spr, 0, sizeof(g_spr));
    g_spr_top = 0; g_spr_n = 0;
}

int g3d_sprite_count(void) { return g_spr_n; }
int g3d_sprite_alive(int id) { return get(id) != NULL; }

void g3d_sprite_set_position(int id, float x, float y, float z) {
    Sprite *s = get(id); if (!s) return;
    s->x = x; s->y = y; s->z = z;
}

void g3d_sprite_get_position(int id, float *x, float *y, float *z) {
    Sprite *s = get(id); if (!s) return;
    if (x) *x = s->x; if (y) *y = s->y; if (z) *z = s->z;
}

void g3d_sprite_set_texture(int id, unsigned int gl_tex, int px_w, int px_h,
                            float uscale, float vscale) {
    Sprite *s = get(id); if (!s) return;
    s->tex = gl_tex; s->px_w = px_w; s->px_h = px_h;
    s->uscale = uscale; s->vscale = vscale;
}

/* Crop in pixels inside the graphic. With w or h at 0 the whole graphic is used
   (which is what happens with an FPG, where each frame is already its own graphic). */
void g3d_sprite_set_cell(int id, int x, int y, int w, int h) {
    Sprite *s = get(id); if (!s) return;
    s->cell_x = x; s->cell_y = y; s->cell_w = w; s->cell_h = h;
    s->cols = s->rows = 0;
}

/* Grid sprite sheet: columns x rows inside the SAME graphic. */
void g3d_sprite_set_grid(int id, int cols, int rows) {
    Sprite *s = get(id); if (!s) return;
    s->cols = cols > 0 ? cols : 0;
    s->rows = rows > 0 ? rows : 0;
}

void g3d_sprite_set_frame(int id, int frame) {
    Sprite *s = get(id); if (!s) return;
    s->frame = frame < 0 ? 0 : frame;
}

/* Effective crop (in pixels) of the current frame. */
static void sprite_cell(const Sprite *s, int *x, int *y, int *w, int *h) {
    if (s->cols > 0 && s->rows > 0 && s->px_w > 0 && s->px_h > 0) {
        int cw = s->px_w / s->cols, ch = s->px_h / s->rows;
        int n  = s->frame % (s->cols * s->rows);
        *x = (n % s->cols) * cw;  *y = (n / s->cols) * ch;
        *w = cw; *h = ch;
        return;
    }
    if (s->cell_w > 0 && s->cell_h > 0) {
        *x = s->cell_x; *y = s->cell_y; *w = s->cell_w; *h = s->cell_h;
        return;
    }
    *x = 0; *y = 0; *w = s->px_w; *h = s->px_h;
}

void g3d_sprite_set_height(int id, float h) { Sprite *s = get(id); if (s) s->height = h; }
void g3d_sprite_set_pixels_per_unit(int id, float p) { Sprite *s = get(id); if (s && p > 0.0f) s->ppu = p; }
void g3d_sprite_set_anchor(int id, float ax, float ay) { Sprite *s = get(id); if (s) { s->anchor_x = ax; s->anchor_y = ay; } }
void g3d_sprite_set_billboard(int id, int m) { Sprite *s = get(id); if (s) s->billboard = m; }
void g3d_sprite_set_cutout(int id, float t) { Sprite *s = get(id); if (s) s->cutout = t; }
void g3d_sprite_set_flip(int id, int f) { Sprite *s = get(id); if (s) s->flip_x = f ? 1 : 0; }
void g3d_sprite_set_scale(int id, float sc) { Sprite *s = get(id); if (s && sc > 0.0f) s->scale = sc; }
void g3d_sprite_set_visible(int id, int v) { Sprite *s = get(id); if (s) s->visible = v ? 1 : 0; }
void g3d_sprite_set_shadow(int id, int on) { Sprite *s = get(id); if (s) s->shadow = on ? 1 : 0; }
void g3d_sprite_set_smooth(int id, int on) { Sprite *s = get(id); if (s) s->smooth = on ? 1 : 0; }
void g3d_sprite_set_lit(int id, int on) { Sprite *s = get(id); if (s) s->lit = on ? 1 : 0; }
void g3d_sprite_set_snap(int id, int on) { Sprite *s = get(id); if (s) s->snap = on ? 1 : 0; }

void g3d_sprite_set_tint(int id, float r, float g, float b, float a) {
    Sprite *s = get(id); if (!s) return;
    s->r = r; s->g = g; s->b = b; s->a = a;
}

/* Quad size in world units. */
static void sprite_size(const Sprite *s, float *w, float *h) {
    int cx, cy, cw, ch;
    sprite_cell(s, &cx, &cy, &cw, &ch);
    float pw = (float)(cw > 0 ? cw : 1);
    float ph = (float)(ch > 0 ? ch : 1);
    if (s->height > 0.0f) {
        *h = s->height * s->scale;
        *w = *h * (pw / ph);
    } else {
        *h = (ph / s->ppu) * s->scale;
        *w = (pw / s->ppu) * s->scale;
    }
}

int g3d_sprite_direction(int id, float angle_rad, int ndirs, G3DCamera *camera) {
    Sprite *s = get(id);
    if (!s || !camera || ndirs <= 0) return 0;
    /* Heading from the camera to the sprite, with the same convention the engine uses
       for 'angle': 0 = +Z, turning towards +X. */
    float wx_, wy_, wz_; spr_world(s, &wx_, &wy_, &wz_);
    float vx = wx_ - camera->position.x;
    float vz = wz_ - camera->position.z;
    float camh = atan2f(vx, vz);
    float twopi = (float)(2.0 * M_PI);
    /* rel = 0 when the sprite faces the camera -> pose 0 = front */
    float rel = angle_rad - camh + (float)M_PI;
    rel = fmodf(rel, twopi);
    if (rel < 0.0f) rel += twopi;
    int idx = (int)floorf(rel / twopi * (float)ndirs + 0.5f);
    return idx % ndirs;
}

/* --------------------------------------------------------------------------- */

#ifndef VITA
/* Draws all sprites with the shader already active. */
/* How much light there is at a point: ambient, the sun (directional lights) and
   now also nearby torches/spotlights (point/spot) -- before, only
   the sun counted, so a real torch did not light the
   HD-2D characters even though it lit normal 3D objects. A
   billboard has no real normal, so it is applied flat -- that is
   what HD-2D games do -- but this way the character darkens at night with
   the day cycle (or lights up next to a torch), instead of staying
   bright like a sticker. */
static Vec3 luz_de_la_escena(Vec3 pos) {
    Vec3 luz;
    float amb[3] = { 0.0f, 0.0f, 0.0f }, ai = 0.0f;
    g3d_renderer_get_ambient(amb, &ai);
    luz = vec3_make(amb[0] * ai, amb[1] * ai, amb[2] * ai);
    luz = vec3_scale(luz, 0.4f);
    {
        int n = 0, *ids = g3d_light_impl_get_all(&n), i;
        for (i = 0; i < n; i++) {
            G3DLight *l = g3d_light_impl_get(ids[i]);
            if (!l || !l->active) continue;
            if (l->type == 0) {   /* the sun: does not depend on where the sprite is */
                luz.x += l->color[0] * l->intensity * 0.70f;
                luz.y += l->color[1] * l->intensity * 0.70f;
                luz.z += l->color[2] * l->intensity * 0.70f;
                continue;
            }
            /* point or spot: fades with distance, same as
               normal 3D objects (same att = (1 - dist/range)^2). */
            Vec3 toL = vec3_sub(l->position, pos);
            float dist = sqrtf(toL.x * toL.x + toL.y * toL.y + toL.z * toL.z);
            float range = (l->range > 0.01f) ? l->range : 20.0f;
            float att = 1.0f - dist / range;
            if (att <= 0.0f) continue;
            att = att * att;
            if (l->type == 2 && dist > 0.0001f) {   /* spot: the cone too */
                Vec3 dir = vec3_normalize(l->direction);
                Vec3 toLn = vec3_scale(toL, 1.0f / dist);
                float theta = -(dir.x * toLn.x + dir.y * toLn.y + dir.z * toLn.z);
                float outer = (l->cone_angle > 0.5f) ? l->cone_angle : 40.0f;
                float cos_out = cosf(outer * 0.5f * 3.14159265f / 180.0f);
                float cos_in = cosf(outer * 0.5f * 0.75f * 3.14159265f / 180.0f);
                float spotF = (theta - cos_out) / fmaxf(cos_in - cos_out, 0.0001f);
                if (spotF < 0.0f) spotF = 0.0f; if (spotF > 1.0f) spotF = 1.0f;
                att *= spotF;
                if (att <= 0.0f) continue;
            }
            luz.x += l->color[0] * l->intensity * att * 0.70f;
            luz.y += l->color[1] * l->intensity * att * 0.70f;
            luz.z += l->color[2] * l->intensity * att * 0.70f;
        }
    }
    /* Capped at 1: on a normal day the sprite shows ITS color (not washed out) and only
       darkens when the scene goes dark. */
    if (luz.x > 1.0f) luz.x = 1.0f;
    if (luz.y > 1.0f) luz.y = 1.0f;
    if (luz.z > 1.0f) luz.z = 1.0f;
    return luz;
}

static void draw_all(G3DShaderProgram *sh, Mat4 vp, Vec3 right, Vec3 up,
                     int only_shadow, int billboard_filter) {
    g3d_shader_use(sh);
    g3d_shader_set_mat4(sh, "uViewProj", vp);
    g3d_shader_set_vec3(sh, "uRight", right);
    g3d_shader_set_vec3(sh, "uUp", up);
    g3d_shader_set_int(sh, "uTex", 0);
    glActiveTexture(GL_TEXTURE0);
    for (int i = 0; i < g_spr_top; i++) {
        Sprite *s = &g_spr[i];
        if (!s->used || !s->visible || !s->tex) continue;
        if (only_shadow && !s->shadow) continue;
        if (billboard_filter >= 0 && s->billboard != billboard_filter) continue;
        float w, h; sprite_size(s, &w, &h);
        float wcx_, wcy_, wcz_; spr_world(s, &wcx_, &wcy_, &wcz_);
        g3d_shader_set_vec3(sh, "uCenter", vec3_make(wcx_, wcy_, wcz_));
        g3d_shader_set_vec2(sh, "uSize", w, h);
        g3d_shader_set_vec2(sh, "uAnchor", s->anchor_x, s->anchor_y);
        {   /* frame crop -> texture coordinates */
            int cx, cy, cw, ch;
            sprite_cell(s, &cx, &cy, &cw, &ch);
            float fw = (float)(s->px_w > 0 ? s->px_w : 1);
            float fh = (float)(s->px_h > 0 ? s->px_h : 1);
            float us = s->uscale > 0.0f ? s->uscale : 1.0f;
            float vs = s->vscale > 0.0f ? s->vscale : 1.0f;
            g3d_shader_set_vec4(sh, "uUV",
                vec4_make(cx / fw * us, cy / fh * vs,
                          (cx + cw) / fw * us, (cy + ch) / fh * vs));
        }
        g3d_shader_set_float(sh, "uFlip", s->flip_x ? 1.0f : 0.0f);
        {   GLint vp4[4] = { 0, 0, 0, 0 };
            rhi_get_viewport(vp4);
            g3d_shader_set_vec3(sh, "uSnap",
                                vec3_make((s->snap && !only_shadow) ? 1.0f : 0.0f,
                                          (float)(vp4[2] > 0 ? vp4[2] : 1),
                                          (float)(vp4[3] > 0 ? vp4[3] : 1)));
        }
        g3d_shader_set_float(sh, "uCutout", s->cutout);
        if (!only_shadow) {
            g3d_shader_set_vec4(sh, "uTint", vec4_make(s->r, s->g, s->b, s->a));
            g3d_shader_set_vec3(sh, "uLuz", s->lit ? luz_de_la_escena(vec3_make(wcx_, wcy_, wcz_))
                                                   : vec3_make(1.0f, 1.0f, 1.0f));
        }
        glBindSampler(0, s->smooth ? g_smp_linear : g_smp_nearest);
        rhi_texture_bind_gl((GLuint)s->tex, 0);
        rhi_draw(g_geo, RHI_TOPO_TRIANGLE_STRIP, 0, 4);
    }
    rhi_geometry_unbind();
    /* The sampler is ALWAYS unbound. If it stays bound to unit 0, everything
       drawn later in the frame (terrain, sky, water, the HDR
       resolve) is sampled with the sprite's filter -- which is exactly what happened:
       the whole world came out pixelated by the sprites' 'nearest'. */
    glBindSampler(0, 0);
}
#endif

void g3d_sprites_render(G3DCamera *camera, int flip_y) {
#ifndef VITA
    if (!camera || g_spr_n == 0) return;
    ensure_gl();
    if (!g_shader) return;

    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 vp = mat4_multiply(proj, view);

    Vec3 fwd = g3d_camera_get_forward(camera);
    /* Cylindrical: the sprite stays upright even if the camera looks from above.
       Spherical: it fully faces the camera (effects, items). */
    Vec3 up_c    = vec3_make(0.0f, 1.0f, 0.0f);
    /* cross(fwd, up) and NOT cross(up, fwd): the other way round the sprite is mirrored
       (it went unnoticed with fire because a mirrored flame looks the same). */
    Vec3 right_c = vec3_normalize(vec3_cross(fwd, up_c));
    Vec3 right_s = vec3_make(view.m[0], view.m[4], view.m[8]);
    Vec3 up_s    = vec3_make(view.m[1], view.m[5], view.m[9]);

    /* State is saved and restored on exit: this pass runs IN THE MIDDLE of the
       frame, and whatever is left set affects everything that comes after. */
    rhi_state prev; rhi_get_state(&prev);

    rhi_set_depth_test(1);
    rhi_set_depth_write(1);        /* opaque: writes depth and sorts itself */
    rhi_set_blend(RHI_BLEND_NONE);
    rhi_set_cull(RHI_CULL_NONE);

    /* Two passes, one per mode, to avoid reorienting sprite by sprite. */
    draw_all(g_shader, vp, right_c, up_c, 0, G3D_SPRITE_CYLINDRICAL);
    draw_all(g_shader, vp, right_s, up_s, 0, G3D_SPRITE_SPHERICAL);
    glBindTexture(GL_TEXTURE_2D, 0);

    rhi_set_blend((rhi_blend)prev.blend);
    rhi_set_cull((rhi_cull)prev.cull);
    rhi_set_depth_test(prev.depth_test);
    rhi_set_depth_write(!prev.depth_write_off);
#else
    (void)camera; (void)flip_y;
#endif
}

void g3d_sprites_render_depth(const float *light_view_proj16) {
#ifndef VITA
    if (!light_view_proj16 || g_spr_n == 0) return;
    ensure_gl();
    if (!g_shader_depth) return;
    Mat4 vp;
    memcpy(vp.m, light_view_proj16, 16 * sizeof(float));
    /* For the shadow the quad faces the light, which is what cuts the
       silhouette; upright, like the sprite. */
    Vec3 up = vec3_make(0.0f, 1.0f, 0.0f);
    Vec3 lf = vec3_make(-light_view_proj16[2], -light_view_proj16[6], -light_view_proj16[10]);
    if (vec3_length(lf) < 1e-5f) lf = vec3_make(0.0f, 0.0f, 1.0f);
    lf = vec3_normalize(lf);
    Vec3 right = vec3_cross(lf, up);
    if (vec3_length(right) < 1e-4f) right = vec3_make(1.0f, 0.0f, 0.0f);
    right = vec3_normalize(right);
    rhi_state prev; rhi_get_state(&prev);
    rhi_set_cull(RHI_CULL_NONE);
    draw_all(g_shader_depth, vp, right, up, 1, -1);
    rhi_set_cull((rhi_cull)prev.cull);
#else
    (void)light_view_proj16;
#endif
}

void g3d_sprites_shutdown(void) {
#ifndef VITA
    if (g_geo) { rhi_geometry_destroy(g_geo); g_geo = NULL; }
    if (g_rvb) { rhi_buffer_destroy(g_rvb); g_rvb = NULL; }
    if (g_smp_nearest) { glDeleteSamplers(1, &g_smp_nearest); g_smp_nearest = 0; }
    if (g_smp_linear)  { glDeleteSamplers(1, &g_smp_linear);  g_smp_linear = 0; }
    if (g_shader) { g3d_shader_free(g_shader); g_shader = NULL; }
    if (g_shader_depth) { g3d_shader_free(g_shader_depth); g_shader_depth = NULL; }
#endif
    g3d_sprites_clear();
}
