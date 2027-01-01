/*
 * libmod_3d_flow.c - Flowing water (waterfalls / rivers) implementation
 */

unsigned int g3d_ticks(void);   /* effects clock (scale and pause: g3d_set_time_scale) */
#include "libmod_3d_flow.h"
#include "libmod_3d_water_field.h"
#include "libmod_3d_water.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_math.h"
#include "libmod_3d_terrain.h"
#include "libmod_3d_chunkterrain.h"   /* g3d_heightfield_height */
#include "libmod_3d_scene.h"
#include "libmod_3d_scenefile.h"   /* g3d_scene_heightfield */
#include "libmod_3d_light.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_water.h"   /* g3d_water_add_ripple_source (splash at the foot) */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include <SDL.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#define G3D_MAX_FLOWS 64
#define FLOW_COLS 8
#define FLOW_ROWS 24

/* ---- shaders ----------------------------------------------------------- */

static const char *flow_vert =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec2 uv;\n"  /* normalized 0..1 (x across, y down) */
    "layout(location = 2) in float turb;\n" /* per-vertex turbulence (steepness) */
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "out vec2 vUV;\n"
    "out float vTurb;\n"
    "out vec3 vWorldPos;\n"
    "void main() {\n"
    "    vUV = uv;\n"
    "    vTurb = turb;\n"
    "    vWorldPos = position;\n"
    "    gl_Position = uProjection * uView * vec4(position, 1.0);\n"
    "}\n";

static const char *flow_frag =
    "#version 330 core\n"
    "in vec2 vUV;\n"                  /* x across 0..1, y DOWN the fall 0..1 */
    "in float vTurb;\n"
    "in vec3 vWorldPos;\n"
    "uniform sampler2D uTex;\n"
    "uniform int uHasTex;\n"
    "uniform float uTime;\n"
    "uniform float uSpeed;\n"
    "uniform float uTiling;\n"
    "uniform vec3 uColor;\n"          /* deep water colour */
    "uniform vec3 uCameraPos;\n"
    "uniform vec3 uLightDir;\n"
    "uniform vec3 uLightColor;\n"
    "uniform int uClipOn;\n"
    "uniform float uClipY;\n"
    "uniform vec3 uSkyColor;\n"        /* what flat water mirrors at a grazing angle */
    "uniform float uReflect;\n"
    "uniform float uFoam;\n"          /* foam multiplier per waterfall */
    "out vec4 FragColor;\n"
    /* --- procedural value noise (does not depend on a texture) --- */
    "float hash(vec2 p){ return fract(sin(dot(p, vec2(127.1,311.7)))*43758.5453); }\n"
    "float vnoise(vec2 p){ vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);\n"
    "  float a=hash(i), b=hash(i+vec2(1,0)), c=hash(i+vec2(0,1)), d=hash(i+vec2(1,1));\n"
    "  return mix(mix(a,b,f.x), mix(c,d,f.x), f.y); }\n"
    "float fbm(vec2 p){ float s=0.0, a=0.5; for(int i=0;i<3;i++){ s+=a*vnoise(p); p*=2.0; a*=0.5;} return s; }\n"
    "void main() {\n"
    "    if (uClipOn == 1 && vWorldPos.y < uClipY) discard;\n"
    "    float across = vUV.x;\n"
    "    float down = vUV.y;\n"
    "    float sc = max(uTiling, 1.0);\n"
    "    float t = uTime * max(uSpeed, 0.5);\n"
    // VERTICAL falling jets: noise stretched in Y, moving fast downwards.
    "    float j1 = fbm(vec2(across*7.0, down*sc*1.6 - t*3.0));\n"
    "    float j2 = fbm(vec2(across*15.0 + 3.7, down*sc*3.0 - t*5.0));\n"
    "    float streak = mix(j1, j2, 0.5);\n"
    // The waterfall's own texture (optional): scrolls down and adds detail
    "    vec3 texCol = vec3(1.0);\n"
    "    if (uHasTex == 1) {\n"
    "        vec3 tx = texture(uTex, vec2(across*2.0, down*sc - t*2.0)).rgb;\n"
    "        streak = mix(streak, dot(tx, vec3(0.333)), 0.5);\n"
    "        texCol = tx;\n"
    "    }\n"
    // Thin vertical lines (the threads of water) modulated by the noise.
    "    float threads = 0.5 + 0.5*sin(across*46.0 + j1*7.0);\n"
    // --- BROKEN edge: cuts the sides with waviness, so it is NOT a flat ribbon ---
    "    float wob = fbm(vec2(down*sc*2.2 - t*3.5, across*3.0)) * 0.16;\n"
    "    float ex = abs(across - 0.5) + wob;\n"
    "    if (ex > 0.5) discard;\n"                                   // silueta irregular
    "    float side = smoothstep(0.5, 0.4, ex);\n"                   // blends the sides
    // --- Foam: at the top (where the edge breaks), at the bottom (impact) and from turbulence ---
    "    float topFoam  = smoothstep(0.14, 0.0, down);\n"
    "    float baseFoam = smoothstep(0.72, 1.0, down);\n"
    "    float turbFoam = smoothstep(0.5, 1.0, vTurb) * 0.6;\n"
    "    float foam = max(max(topFoam, baseFoam), turbFoam);\n"
    "    foam *= (0.45 + 0.75*streak) * max(uFoam, 0.0);\n"
    "    foam = clamp(foam, 0.0, 1.0);\n"
    // --- Color: deep water -> clear, and to white in the foam ---
    "    vec3 deep = uColor;\n"
    "    vec3 shallow = clamp(uColor*1.6 + 0.15, 0.0, 1.0);\n"
    "    vec3 water = mix(deep, shallow, 0.35 + 0.5*streak);\n"
    "    water *= (0.8 + 0.35*threads);\n"                           // threads of water
    "    if (uHasTex == 1) water = mix(water, water * texCol * 1.6, 0.5);\n"  // texture tint
    "    vec3 col = mix(water, vec3(1.0), foam);\n"
    // sun glint on the crests of the jets
    "    col += uLightColor * pow(clamp(streak,0.0,1.0), 6.0) * 0.35;\n"
    // --- Alpha: semi-transparent body, opaque in the foam, with threads ---
    "    float alpha = (0.5 + 0.45*streak) * side;\n"
    "    alpha = max(alpha, foam * 0.95);\n"
    // The sky in the flat stretches, seen at a grazing angle: ripples break it up so it is no mirror; falls keep none
    "    vec3 N = normalize(cross(dFdx(vWorldPos), dFdy(vWorldPos)));\n"
    "    float flatness = smoothstep(0.75, 0.97, abs(N.y)) * (1.0 - smoothstep(0.35, 0.6, vTurb));\n"
    "    float r1 = fbm(vWorldPos.xz * 1.3 + vec2(t*0.6, -t*0.9));\n"
    "    float r2 = fbm(vWorldPos.xz * 2.9 - vec2(t*1.1, t*0.4));\n"
    "    vec3 Nw = normalize(vec3((r1 - 0.45)*0.35, 1.0, (r2 - 0.45)*0.35));\n"
    "    vec3 V = normalize(uCameraPos - vWorldPos);\n"
    "    float fres = 0.03 + 0.97 * pow(1.0 - clamp(dot(V, Nw), 0.0, 1.0), 4.0);\n"
    "    float mirror = fres * flatness * uReflect;\n"
    "    col = mix(col, uSkyColor, mirror);\n"
    "    alpha = max(alpha, mirror * side);\n"
    "    FragColor = vec4(col, clamp(alpha, 0.0, 1.0));\n"
    "}\n";

/* ---- state ------------------------------------------------------------- */

typedef struct {
    struct rhi_geometry *geo; struct rhi_buffer *rvb, *rib;
    int index_count;
    float speed;
    float tiling;
    /* the waterfall's OWN style (captured from the global one when created) */
    float color[3];
    unsigned int tex;
    float foam;
    int active;
} FlowQuad;

static struct {
    int initialized;
    G3DShaderProgram *shader;
    unsigned int tex_handle;
    float color[3];
    float foam;             /* current foam multiplier (to capture) */
    float speed_mul;        /* current speed multiplier */
    float arc;              /* forward bow of the next sheet (0 = straight) */
    int clip_on;
    float clip_y;
    FlowQuad quads[G3D_MAX_FLOWS];
    int count;
} g_flow = {0};

void g3d_flow_set_clip(float y) {
    g_flow.clip_on = 1;
    g_flow.clip_y = y;
}

static void flow_lazy_init(void) {
    if (g_flow.initialized)
        return;
    g_flow.shader = g3d_shader_create(flow_vert, flow_frag);
    g_flow.color[0] = 0.6f; g_flow.color[1] = 0.78f; g_flow.color[2] = 0.85f;
    g_flow.foam = 1.0f; g_flow.speed_mul = 1.0f;
    g_flow.initialized = 1;
}

void g3d_flow_set_texture(unsigned int gl_handle) {
    g_flow.tex_handle = gl_handle;
}

void g3d_flow_set_color(float r, float g, float b) {
    g_flow.color[0] = r; g_flow.color[1] = g; g_flow.color[2] = b;
}

/* Foam intensity and speed multiplier of the NEXT waterfall. */
void g3d_flow_set_foam(float foam) { g_flow.foam = foam; }
void g3d_flow_set_speed(float mul) { g_flow.speed_mul = mul > 0.0f ? mul : 1.0f; }
/* Forward bow (arc) of the NEXT sheet. 0 = straight. */
void g3d_flow_set_arc(float arc) { g_flow.arc = arc; }

#ifndef VITA
/* Upload an interleaved (xyz, uv, turb) vertex grid as a flow quad. Returns id. */
static int flow_register(const float *vdata, int vcount, int cols, int rows,
                         float speed, float tiling) {
    if (g_flow.count >= G3D_MAX_FLOWS)
        return -1;
    int vcols = cols + 1;
    int icount = cols * rows * 6;
    unsigned short *idata =
        (unsigned short *)malloc((size_t)icount * sizeof(unsigned short));
    if (!idata)
        return -1;
    int t = 0;
    for (int j = 0; j < rows; j++) {
        for (int i = 0; i < cols; i++) {
            unsigned short a = (unsigned short)(j * vcols + i);
            unsigned short b = (unsigned short)(j * vcols + i + 1);
            unsigned short c = (unsigned short)((j + 1) * vcols + i);
            unsigned short d = (unsigned short)((j + 1) * vcols + i + 1);
            idata[t++] = a; idata[t++] = c; idata[t++] = b;
            idata[t++] = b; idata[t++] = c; idata[t++] = d;
        }
    }

    const int stride = 6; /* xyz, uv, turb */
    FlowQuad *q = &g_flow.quads[g_flow.count];
    {
        rhi_vertex_layout lay = {0};
        lay.stride = stride * sizeof(float); lay.attr_count = 3;
        lay.attrs[0] = (rhi_vertex_attr){0, 3, RHI_ATTR_FLOAT, 0, 0};
        lay.attrs[1] = (rhi_vertex_attr){1, 2, RHI_ATTR_FLOAT, 0, 3 * sizeof(float)};
        lay.attrs[2] = (rhi_vertex_attr){2, 1, RHI_ATTR_FLOAT, 0, 5 * sizeof(float)};
        q->rvb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, (size_t)vcount * stride * sizeof(float), vdata);
        q->rib = rhi_buffer_create(RHI_BUFFER_INDEX, RHI_USAGE_STATIC, (size_t)icount * sizeof(unsigned short), idata);
        q->geo = rhi_geometry_create(&lay, q->rvb, q->rib, RHI_INDEX_U16);
    }

    q->index_count = icount;
    q->speed = speed * (g_flow.speed_mul > 0.0f ? g_flow.speed_mul : 1.0f);
    q->tiling = tiling;
    /* captures the current style as this waterfall's own */
    q->color[0] = g_flow.color[0]; q->color[1] = g_flow.color[1]; q->color[2] = g_flow.color[2];
    q->tex = g_flow.tex_handle;
    q->foam = g_flow.foam > 0.0f ? g_flow.foam : 1.0f;
    q->active = 1;
    free(idata);
    return ++g_flow.count;
}
#endif

int g3d_flow_add(float tx, float ty, float tz, float bx, float by, float bz,
                 float width, float speed, float tiling) {
    flow_lazy_init();
    if (!g_flow.shader)
        return -1;
#ifndef VITA
    int cols = FLOW_COLS, rows = FLOW_ROWS;
    int vcols = cols + 1, vrows = rows + 1;
    int vcount = vcols * vrows;
    float *vdata = (float *)malloc((size_t)vcount * 6 * sizeof(float));
    if (!vdata)
        return -1;

    /* Free-falling sheet: turbulence from how vertical the drop is */
    float dropy = fabsf(ty - by);
    float horiz = sqrtf((bx - tx) * (bx - tx) + (bz - tz) * (bz - tz)) + 0.001f;
    float turb = dropy / (dropy + horiz);     /* 0 flat .. 1 vertical */
    turb = 0.35f + 0.65f * turb;

    float hw = width * 0.5f;
    /* HORIZONTAL direction of the fall (where the water flies towards) and its
       perpendicular (the width of the sheet). The width is perpendicular to the fall
       (not always along X), and the sheet is PUSHED forward as it goes down, so it
       hangs IN FRONT of the slope and the terrain does not hide it. */
    float dxh = bx - tx, dzh = bz - tz;
    float hlen = sqrtf(dxh*dxh + dzh*dzh);
    float hx, hz;
    if (hlen > 0.05f) { hx = dxh/hlen; hz = dzh/hlen; }
    else { hx = 0.0f; hz = 1.0f; }          /* pure vertical fall: default orientation */
    float px = -hz, pz = hx;                  /* perpendicular en XZ = ancho */
    /* Clearance from the slope: CONSTANT (the whole jet in front of the cliff, not
       only the base) + a bit more as it falls, so the rounded shoulder of the edge
       does not hide the top part (that was the "cut"). */
    float fwd = width * 0.5f + 1.0f;
    int k = 0;
    for (int j = 0; j < vrows; j++) {
        float fv = (float)j / (float)rows;
        float cx = tx + (bx - tx) * fv;
        float cy = ty + (by - ty) * fv;
        float cz = tz + (bz - tz) * fv;
        float pushf = fwd * (0.55f + 0.45f * fv);   /* some clearance already at the top */
        /* ARC: parabolic bow (max at the center), in the fall direction, so the water
           leaves the edge and falls curving instead of straight. */
        pushf += g_flow.arc * 4.0f * fv * (1.0f - fv);
        cx += hx * pushf;
        cz += hz * pushf;
        for (int i = 0; i < vcols; i++) {
            float fu = (float)i / (float)cols;
            float ox = (fu - 0.5f) * 2.0f * hw;
            vdata[k++] = cx + px * ox;
            vdata[k++] = cy;
            vdata[k++] = cz + pz * ox;
            vdata[k++] = fu;
            vdata[k++] = fv;
            vdata[k++] = turb;
        }
    }
    int id = flow_register(vdata, vcount, cols, rows, speed, tiling);
    free(vdata);
    return id;
#else
    return -1;
#endif
}

/* HAND-PLACED waterfall (its own tool): from the edge (tx,ty,tz) to the base
   (bx,?,bz). The base Y goes on the water SURFACE if there is a lake/river below
   (to blend with it), otherwise on the terrain. Puts a splash ring at the foot.
   Uses the current flow style (color/texture/foam/speed). */
int g3d_waterfall_add(float tx, float ty, float tz, float bx, float bz, float width, float arc) {
    float by = ty;
#ifndef VITA
    /* With the unified field, a placed waterfall becomes a SPRING at the lip:
       water then really flows over the ledge and the curtain, the pool at the
       bottom and the stream leaving it all follow from the simulation. A ribbon
       mesh here would just be a flat sheet pinned in mid-air, unconnected to any
       of the water around it. */
    if (g3d_water_ensure_field()) {
        /* Tagged, so g3d_flow_clear() can retire exactly these. The editor
           rebuilds its water on every edit, and an untagged spring per rebuild
           accumulates without bound -- which floods the whole map. */
        float rate = width > 0.5f ? width * 0.6f : 0.6f;
        int spring = g3d_waterfield_add_spring_tagged(tx, tz, rate, G3D_WF_TAG_WATERFALL);
        return spring >= 0 ? spring + 1 : -1;
    }

    /* base: terrain at (bx,bz), or the water surface if any (higher) */
    const float *H = NULL; int side = 0; float ws = 0.0f;
    if (g3d_scene_heightfield(&H, &side, &ws) && side >= 2)
        by = g3d_heightfield_height(H, side, ws, bx, bz);
    float wl = g3d_water_level_at(bx, bz);
    if (wl > by) by = wl;                       /* lands in the water -> blends */
#endif
    float drop = ty - by; if (drop < 0.1f) drop = 0.1f;
    float til = drop * 0.4f; if (til < 1.0f) til = 1.0f;
    g3d_flow_set_arc(arc);
    int id = g3d_flow_add(tx, ty + 0.3f, tz, bx, by, bz, width, 2.5f, til);
    g3d_flow_set_arc(0.0f);                       /* do not affect other sheets */
    g3d_water_add_ripple_source(bx, bz, 1.3f);   /* splash in the pool */
    return id;
}

int g3d_flow_add_river(void *terrain_mesh, float x0, float z0, float x1,
                       float z1, float width, float y_offset, float speed,
                       float tiling) {
    flow_lazy_init();
    if (!g_flow.shader || !terrain_mesh)
        return -1;
#ifndef VITA
    G3DMesh *terrain = (G3DMesh *)terrain_mesh;
    int cols = FLOW_COLS, rows = FLOW_ROWS * 2; /* more rows: follow contours */
    int vcols = cols + 1, vrows = rows + 1;
    int vcount = vcols * vrows;
    float *vdata = (float *)malloc((size_t)vcount * 6 * sizeof(float));
    if (!vdata)
        return -1;

    /* Direction along the river (XZ) and the perpendicular for the width */
    float dx = x1 - x0, dz = z1 - z0;
    float dlen = sqrtf(dx * dx + dz * dz);
    if (dlen < 1e-4f) dlen = 1e-4f;
    dx /= dlen; dz /= dlen;
    float px = -dz, pz = dx; /* perpendicular in XZ */
    float hw = width * 0.5f;
    float seg = dlen / (float)rows; /* world length between rows */

    int k = 0;
    for (int j = 0; j < vrows; j++) {
        float fv = (float)j / (float)rows;
        float cx = x0 + (x1 - x0) * fv;
        float cz = z0 + (z1 - z0) * fv;

        /* Local slope along the flow at this row -> turbulence (steep = foam) */
        float fa = (j > 0) ? (float)(j - 1) / (float)rows : 0.0f;
        float fb = (j < rows) ? (float)(j + 1) / (float)rows : 1.0f;
        float ya = g3d_terrain_get_height(terrain, x0 + (x1 - x0) * fa,
                                          z0 + (z1 - z0) * fa);
        float yb = g3d_terrain_get_height(terrain, x0 + (x1 - x0) * fb,
                                          z0 + (z1 - z0) * fb);
        float slope = fabsf(yb - ya) / (2.0f * seg + 1e-4f);
        float turb = slope / (slope + 0.6f); /* 0 flat .. ->1 steep */

        for (int i = 0; i < vcols; i++) {
            float fu = (float)i / (float)cols;
            float ox = (fu - 0.5f) * 2.0f * hw;
            float wx = cx + px * ox;
            float wz = cz + pz * ox;
            /* Conform to the terrain surface: sample its height + offset */
            float wy = g3d_terrain_get_height(terrain, wx, wz) + y_offset;
            vdata[k++] = wx;
            vdata[k++] = wy;
            vdata[k++] = wz;
            vdata[k++] = fu;
            vdata[k++] = fv;
            vdata[k++] = turb;
        }
    }
    int id = flow_register(vdata, vcount, cols, rows, speed, tiling);
    free(vdata);
    return id;
#else
    return -1;
#endif
}

int g3d_flow_add_path(const float *pts, int n, float width, float y_offset,
                      float speed, float tiling) {
    flow_lazy_init();
    if (!g_flow.shader || !pts || n < 2)
        return -1;
#ifndef VITA
    int cols = FLOW_COLS;
    int vcols = cols + 1, vrows = n, rows = n - 1;
    int vcount = vcols * vrows;
    float *vdata = (float *)malloc((size_t)vcount * 6 * sizeof(float));
    if (!vdata)
        return -1;
    float hw = width * 0.5f;

    /* total length for normalized UV.v along the river */
    float total = 0.0f;
    for (int j = 0; j < n - 1; j++) {
        float ddx = pts[(j + 1) * 3] - pts[j * 3];
        float ddz = pts[(j + 1) * 3 + 2] - pts[j * 3 + 2];
        total += sqrtf(ddx * ddx + ddz * ddz);
    }
    if (total < 1e-4f) total = 1e-4f;

    float cum = 0.0f;
    int k = 0;
    for (int j = 0; j < n; j++) {
        float cx = pts[j * 3], cy = pts[j * 3 + 1], cz = pts[j * 3 + 2];
        /* flow direction = average of the adjacent segments (smooth bends) */
        float dx = 0.0f, dz = 0.0f;
        if (j > 0)     { dx += cx - pts[(j - 1) * 3]; dz += cz - pts[(j - 1) * 3 + 2]; }
        if (j < n - 1) { dx += pts[(j + 1) * 3] - cx; dz += pts[(j + 1) * 3 + 2] - cz; }
        float dl = sqrtf(dx * dx + dz * dz); if (dl < 1e-4f) dl = 1e-4f;
        dx /= dl; dz /= dl;
        float px = -dz, pz = dx;  /* perpendicular in XZ */

        float turb = 0.2f;
        if (j > 0) {
            float dy = fabsf(cy - pts[(j - 1) * 3 + 1]);
            float sx = cx - pts[(j - 1) * 3], sz = cz - pts[(j - 1) * 3 + 2];
            float seg = sqrtf(sx * sx + sz * sz) + 1e-4f;
            float slope = dy / seg;
            turb = slope / (slope + 0.6f);
            cum += seg;
        }
        float fv = cum / total;

        for (int i = 0; i < vcols; i++) {
            float fu = (float)i / (float)cols;
            float ox = (fu - 0.5f) * 2.0f * hw;
            vdata[k++] = cx + px * ox;
            vdata[k++] = cy + y_offset;
            vdata[k++] = cz + pz * ox;
            vdata[k++] = fu;
            vdata[k++] = fv;
            vdata[k++] = turb;
        }
    }
    int id = flow_register(vdata, vcount, cols, rows, speed, tiling);
    free(vdata);
    return id;
#else
    (void)pts; (void)n; (void)width; (void)y_offset; (void)speed; (void)tiling;
    return -1;
#endif
}

/* From the edge of a drop, follows the terrain DOWNHILL (steepest slope) to the
   base of the cliff (where it flattens) or to the water. So the waterfall reaches
   the bottom even if the river only peeks over the edge. Returns the foot. */
static void trace_fall_base(const float *H, int side, float ws, float width,
                            float x, float y, float z,
                            float *ox, float *oy, float *oz) {
    float st = width * 0.4f; if (st < 0.5f) st = 0.5f;
    float cx = x, cy = y, cz = z;
    int wasSteep = 0;
    for (int k = 0; k < 200; k++) {
        /* if there is water above the terrain here, the fall lands on it */
        float wl = g3d_water_level_at(cx, cz);
        if (wl > cy) { cy = wl; break; }
        /* looks for the direction (of 8) that drops the most */
        float bestDrop = 0.0f, bnx = cx, bnz = cz, bny = cy;
        for (int d = 0; d < 8; d++) {
            float a = (float)d * 0.7853982f;   /* 45 deg */
            float nx = cx + cosf(a) * st, nz = cz + sinf(a) * st;
            float ny = g3d_heightfield_height(H, side, ws, nx, nz);
            float drop = cy - ny;
            if (drop > bestDrop) { bestDrop = drop; bnx = nx; bnz = nz; bny = ny; }
        }
        float slope = bestDrop / st;                 /* ~tan(pendiente) */
        if (slope > 0.6f) wasSteep = 1;              /* already on the cliff (>~30 deg) */
        if (wasSteep && slope < 0.30f) break;        /* after the cliff it flattens -> base */
        if (slope < 0.04f) break;                    /* seguridad: terreno plano */
        cx = bnx; cy = bny; cz = bnz;
    }
    *ox = cx; *oy = cy; *oz = cz;
}

void g3d_river_add_waterfalls(const float *pts, int n, const float *H,
                              int side, float ws, float width) {
    if (!pts || n < 2 || !H) return;
    /* Samples DENSELY along the riverbed (not only between the clicked points, which
       may be far apart): so a cliff is detected wherever the river crosses it. On each
       steep stretch a falling water sheet is added (g3d_flow_add), which the flow
       pass draws with foam depending on how vertical it is. */
    float step = width * 0.6f; if (step < 1.0f) step = 1.0f;
    /* Walks DENSELY and gathers each CONTIGUOUS falling stretch into ONE sheet (from
       the top edge to the foot), instead of many loose quads (which left gaps). The
       foot lands on the WATER SURFACE if there is a lake/river below, so it blends
       well; and a splash ring is put there. */
    int inRun = 0;
    float topx = 0, topy = 0, topz = 0;         /* top edge of the fall */
    float px = 0, py = 0, pz = 0;               /* punto denso anterior */
    int first = 1;
    for (int i = 0; i < n; i++) {
        float ax = pts[i * 3], az = pts[i * 3 + 2];
        float bx, bz; int sub;
        if (i < n - 1) {
            bx = pts[(i + 1) * 3]; bz = pts[(i + 1) * 3 + 2];
            float dx = bx - ax, dz = bz - az;
            sub = (int)(sqrtf(dx*dx + dz*dz) / step); if (sub < 1) sub = 1;
        } else { bx = ax; bz = az; sub = 0; }
        for (int s = (i == 0 ? 0 : 1); s <= sub; s++) {
            float t = (sub > 0) ? (float)s / sub : 0.0f;
            float x = ax + (bx - ax) * t, z = az + (bz - az) * t;
            float y = g3d_heightfield_height(H, side, ws, x, z);
            if (!first) {
                float drop = py - y;
                float horiz = sqrtf((x-px)*(x-px) + (z-pz)*(z-pz)) + 1e-4f;
                int steep = (drop > 1.2f && drop > horiz * 0.6f);
                if (steep && !inRun) { inRun = 1; topx = px; topy = py; topz = pz; }
                if (!steep && inRun) {
                    /* end of the fall: from the EDGE (topx) follows the cliff downhill to
                       the real BASE and emits ONE sheet. */
                    float bx2, by2, bz2;
                    trace_fall_base(H, side, ws, width, topx, topy, topz, &bx2, &by2, &bz2);
                    float dropT = topy - by2;
                    if (dropT > 1.5f) {   /* a real fall, not a little ramp */
                        float til = dropT * 0.4f; if (til < 1.0f) til = 1.0f;
                        g3d_flow_add(topx, topy + 0.3f, topz, bx2, by2, bz2, width, 2.5f, til);
                        g3d_water_add_ripple_source(bx2, bz2, 1.3f);
                    }
                    inRun = 0;
                }
            }
            px = x; py = y; pz = z; first = 0;
        }
    }
    if (inRun) {   /* the fall goes on to the end of the river: trace down to the base */
        float bx2, by2, bz2;
        trace_fall_base(H, side, ws, width, topx, topy, topz, &bx2, &by2, &bz2);
        float dropT = topy - by2;
        if (dropT > 1.5f) {
            float til = dropT * 0.4f; if (til < 1.0f) til = 1.0f;
            g3d_flow_add(topx, topy + 0.3f, topz, bx2, by2, bz2, width, 2.5f, til);
            g3d_water_add_ripple_source(bx2, bz2, 1.3f);
        }
    }
}

void g3d_flow_render_pass(G3DCamera *camera, int flip_y) {
    /* The unified field draws every fall itself (libmod_3d_water_falls.c), so
       any legacy ribbons still registered describe water that is already on
       screen. Drawing them too puts the old flat sheets in front of the new
       curtains, which is exactly the "old waterfalls keep showing up" symptom. */
    if (g3d_waterfield_active())
        return;

    if (!g_flow.initialized || !g_flow.shader || g_flow.count == 0 || !camera)
        return;

#ifndef VITA
    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) {
        proj.m[1] = -proj.m[1];
        proj.m[5] = -proj.m[5];
        proj.m[9] = -proj.m[9];
        proj.m[13] = -proj.m[13];
    }
    float time = (float)g3d_ticks() / 1000.0f;

    g3d_shader_use(g_flow.shader);
    g3d_shader_set_mat4(g_flow.shader, "uView", view);
    g3d_shader_set_mat4(g_flow.shader, "uProjection", proj);
    g3d_shader_set_float(g_flow.shader, "uTime", time);
    g3d_shader_set_vec3(g_flow.shader, "uColor",
                        vec3_make(g_flow.color[0], g_flow.color[1], g_flow.color[2]));
    g3d_shader_set_int(g_flow.shader, "uClipOn", g_flow.clip_on);
    g3d_shader_set_float(g_flow.shader, "uClipY", g_flow.clip_y);
    g3d_shader_set_vec3(g_flow.shader, "uCameraPos", camera->position);
    float sky[3] = { 0.0f, 0.0f, 0.0f };                 /* only a painted (gradient) sky says its colour */
    int has_sky = g3d_sky_horizon_color(sky);
    g3d_shader_set_vec3(g_flow.shader, "uSkyColor", vec3_make(sky[0], sky[1], sky[2]));
    g3d_shader_set_float(g_flow.shader, "uReflect", has_sky ? 1.0f : 0.0f);

    /* Sun direction / colour from the active scene's directional light */
    Vec3 ldir = vec3_make(-0.5f, -1.0f, -0.4f);
    Vec3 lcol = vec3_make(1.0f, 1.0f, 1.0f);
    int lc = 0;
    int *lids = g3d_scene_impl_get_lights(&lc);
    for (int i = 0; i < lc; i++) {
        G3DLight *l = g3d_light_impl_get(lids[i]);
        if (l && l->type == G3D_LIGHT_TYPE_DIRECTIONAL) {
            ldir = l->direction;
            lcol = vec3_make(l->color[0], l->color[1], l->color[2]);
            break;
        }
    }
    g3d_shader_set_vec3(g_flow.shader, "uLightDir", ldir);
    g3d_shader_set_vec3(g_flow.shader, "uLightColor", lcol);

    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_test(1);
    rhi_set_depth_write(0);
    rhi_set_cull(RHI_CULL_NONE);

    for (int i = 0; i < g_flow.count; i++) {
        FlowQuad *q = &g_flow.quads[i];
        if (!q->active)
            continue;
        g3d_shader_set_float(g_flow.shader, "uSpeed", q->speed);
        g3d_shader_set_float(g_flow.shader, "uTiling", q->tiling);
        g3d_shader_set_float(g_flow.shader, "uFoam", q->foam);
        g3d_shader_set_vec3(g_flow.shader, "uColor",
                            vec3_make(q->color[0], q->color[1], q->color[2]));
        if (q->tex) {
            rhi_texture_bind_gl(q->tex, 0);
            g3d_shader_set_int(g_flow.shader, "uTex", 0);
            g3d_shader_set_int(g_flow.shader, "uHasTex", 1);
        } else {
            g3d_shader_set_int(g_flow.shader, "uHasTex", 0);
        }
        rhi_draw_indexed(q->geo, RHI_TOPO_TRIANGLES, (uint32_t)q->index_count, 0);
    }
    rhi_geometry_unbind();

    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_NONE);
#endif
}

void g3d_flow_clear(void) {
    g3d_waterfield_clear_springs_tagged(G3D_WF_TAG_WATERFALL);
#ifndef VITA
    for (int i = 0; i < g_flow.count; i++) {
        FlowQuad *q = &g_flow.quads[i];
        rhi_geometry_destroy(q->geo); rhi_buffer_destroy(q->rvb); rhi_buffer_destroy(q->rib);
        q->active = 0;
        q->geo = NULL; q->rvb = q->rib = NULL;
    }
#endif
    g_flow.count = 0;
}

void g3d_flow_shutdown(void) {
    g3d_flow_clear();
    if (g_flow.shader) {
        g3d_shader_free(g_flow.shader);
        g_flow.shader = NULL;
    }
    g_flow.initialized = 0;
}
