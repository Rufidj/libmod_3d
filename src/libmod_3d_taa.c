/*
 * libmod_3d_taa.c - Antialiasing temporal (ver libmod_3d_taa.h).
 *
 * Reproyeccion: cada pixel se lleva al fotograma anterior con su profundidad (la mas cercana de sus 3x3 vecinos, para
 * que los bordes de lo que esta delante arrastren su propio movimiento) y las matrices de camara SIN desplazamiento:
 * prev_vp * inversa(cur_vp). Eso vale para todo lo quieto. Lo que se mueve por su cuenta (personajes, vehiculos, piezas
 * animadas) se redibuja en una textura de velocidad (desplazamiento en pantalla + distancia a la camara) con su matriz y
 * sus huesos de este fotograma y del anterior; el resolve la usa donde esa distancia coincide con la de la escena (si no,
 * el objeto esta tapado ahi y manda el movimiento de la camara). El recorte por vecinos queda de red de seguridad.
 *
 * Recorte: media y desviacion de los 3x3 vecinos en YCoCg; el historial se recorta (no se pinza) contra esa caja.
 * Todo se hace sobre el color comprimido c / (1 + max(c)), para que un brillo HDR suelto no domine la mezcla.
 */
#include "libmod_3d_taa.h"
#include "libmod_3d_log.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_rhi.h"
#include "libmod_3d_mesh.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static struct {
    int enabled, reset;
    float blend;
    int jitter_on;
    float jx, jy;                  /* desplazamiento de este fotograma en NDC */
    float jpx, jpy;                /* el mismo, en pixeles */
    unsigned int frame;
    int w, h;
    Mat4 cur_vp, prev_vp, view, raster_vp;
    float pa, pb; int persp;       /* fila z de la proyeccion, para pasar la profundidad a distancia */
    int have_prev;
    rhi_target *hist[2];
    int cur;                       /* el que se escribe este fotograma */
    rhi_geometry *geo; rhi_buffer *vb;
    G3DShaderProgram *sh, *vel_sh, *vel_skin_sh;
    rhi_target *vel;
    int failed, vel_failed;
    int ext, phases;               /* ext: otro resolve (FSR 3) usa el desplazamiento y los vectores; fases de la secuencia */
    int need_mv;                   /* alguien mas (motion blur) quiere los vectores aunque no haya TAA: matrices y notas sin desplazar */
    unsigned int vel_frame;        /* fotograma cuya textura de velocidad ya esta dibujada */
    rhi_target *mv; G3DShaderProgram *mv_sh;
} g_taa = { 0, 1, 0.1f };

void g3d_taa_set_enabled(int enable) {
    int e = enable ? 1 : 0;
    if (e != g_taa.enabled) g_taa.reset = 1;
    g_taa.enabled = e;
}
static int jitter_wanted(void) { return g3d_taa_enabled() || g_taa.ext; }
void g3d_taa_set_external(int on, int phases) {
    if ((on ? 1 : 0) != g_taa.ext) g_taa.reset = 1;
    g_taa.ext = on ? 1 : 0;
    g_taa.phases = phases > 0 ? phases : 8;
}
void g3d_taa_set_need_motion(int on) {
    if (on && !g_taa.need_mv) g_taa.have_prev = 0;
    g_taa.need_mv = on ? 1 : 0;
}
void g3d_taa_jitter_pixels(float *x, float *y) { if (x) *x = g_taa.jpx; if (y) *y = g_taa.jpy; }
int g3d_taa_take_reset(void) { int r = g_taa.reset || !g_taa.have_prev; g_taa.reset = 0; return r; }
int g3d_taa_enabled(void) {
    static int env = -1;
    if (env < 0) { const char *e = getenv("G3D_TAA"); env = e ? (atoi(e) ? 1 : 0) : -2; if (env == 1) g_taa.enabled = 1; if (env == 0) g_taa.enabled = 0; }
    if (env == 0) return 0;
    return g_taa.enabled && !g_taa.failed;
}
void g3d_taa_set_blend(float w) { g_taa.blend = w < 0.02f ? 0.02f : (w > 1.0f ? 1.0f : w); }
void g3d_taa_reset(void) { g_taa.reset = 1; }

static float halton(unsigned int i, unsigned int b) {
    float f = 1.0f, r = 0.0f;
    while (i > 0) { f /= (float)b; r += f * (float)(i % b); i /= b; }
    return r;
}

void g3d_taa_frame_begin(int w, int h, Mat4 view, Mat4 proj) {
    if ((!jitter_wanted() && !g_taa.need_mv) || w <= 0 || h <= 0) { g_taa.jitter_on = 0; return; }
    if (w != g_taa.w || h != g_taa.h) g_taa.reset = 1;
    g_taa.frame++;
    /* 8 posiciones: buen reparto, ciclo corto. Al reescalar hacen falta mas (FSR: 8 x escala^2) para cubrir los pixeles de salida */
    unsigned int nf = (g_taa.ext && g_taa.phases > 0) ? (unsigned int)g_taa.phases : 8u;
    unsigned int k = (g_taa.frame % nf) + 1;
    g_taa.jpx = halton(k, 2) - 0.5f;
    g_taa.jpy = halton(k, 3) - 0.5f;
    if (!jitter_wanted()) g_taa.jpx = g_taa.jpy = 0.0f;   /* solo vectores: la camara tal cual */
    g_taa.jx = 2.0f * g_taa.jpx / (float)w;
    g_taa.jy = 2.0f * g_taa.jpy / (float)h;
    g_taa.prev_vp = g_taa.cur_vp;
    g_taa.cur_vp = mat4_multiply(proj, view);
    g_taa.view = view;
    g_taa.raster_vp = g_taa.cur_vp;
    g_taa.jitter_on = 1;
}
void g3d_taa_jitter_off(void) { g_taa.jitter_on = 0; }
void g3d_taa_set_raster_proj(Mat4 p) {
    if (!g_taa.jitter_on) return;
    g_taa.raster_vp = mat4_multiply(p, g_taa.view);
    g_taa.pa = p.m[10]; g_taa.pb = p.m[14]; g_taa.persp = p.m[11] != 0.0f;
}

/* ---- Vectores de movimiento por objeto ---- */
typedef struct {
    unsigned int frame;            /* ultimo fotograma en que se anoto (0 = nunca) */
    Mat4 model;
    float *bones[2]; int nb, cur;  /* huesos del ultimo fotograma anotado y del anterior: 3 filas (vec4) por hueso, son afines */
} MotionRec;
typedef struct {
    G3DMesh *mesh; G3DModel *skin;
    Mat4 model, prev;
    const float *bones_prev; int nb;
} MotionItem;
static MotionRec *g_rec; static int g_rec_n;
static MotionItem *g_items; static int g_items_n, g_items_cap;
static unsigned int g_items_frame;

int g3d_taa_motion_on(void) {
    static int env = -1;               /* G3D_TAA_VEL=0: sin vectores por objeto (para comparar) */
    if (env < 0) { const char *e = getenv("G3D_TAA_VEL"); env = (e && atoi(e) == 0) ? 0 : 1; }
    return env && g_taa.jitter_on && !g_taa.vel_failed;
}

static int mat_differs(const Mat4 *a, const Mat4 *b) {
    for (int i = 0; i < 16; i++) if (fabsf(a->m[i] - b->m[i]) > 1e-6f) return 1;
    return 0;
}

void g3d_taa_motion_note(int id, void *mesh, Mat4 model, void *skin_model) {
    if (!g3d_taa_motion_on() || id < 0 || !mesh) return;
    unsigned int fr = g_taa.frame;
    if (g_items_frame != fr) { g_items_frame = fr; g_items_n = 0; }
    if (id >= g_rec_n) {
        int n = g_rec_n ? g_rec_n : 64;
        while (n <= id) n *= 2;
        MotionRec *r = (MotionRec *)realloc(g_rec, sizeof(MotionRec) * (size_t)n);
        if (!r) return;
        memset(r + g_rec_n, 0, sizeof(MotionRec) * (size_t)(n - g_rec_n));
        g_rec = r; g_rec_n = n;
    }
    MotionRec *r = &g_rec[id];
    if (r->frame == fr) return;                      /* ya anotada este fotograma (otra pasada la dibujo antes) */
    int seguido = r->frame != 0 && r->frame + 1 == fr;
    Mat4 prev = seguido ? r->model : model;
    r->model = model;
    r->frame = fr;

    G3DModel *mo = (G3DModel *)skin_model;
    const float *bprev = NULL; int nb = 0, huesos_cambian = 0;
    if (mo && mo->joint_matrix && mo->joint_count > 0) {
        nb = mo->joint_count < G3D_SKIN_MAX_BONES ? mo->joint_count : G3D_SKIN_MAX_BONES;
        if (r->nb != nb) {
            for (int k = 0; k < 2; k++) { free(r->bones[k]); r->bones[k] = (float *)malloc(sizeof(float) * 12 * (size_t)nb); }
            if (!r->bones[0] || !r->bones[1]) { free(r->bones[0]); free(r->bones[1]); r->bones[0] = r->bones[1] = NULL; r->nb = 0; return; }
            r->nb = nb; seguido = 0;
        }
        int nuevo = r->cur ^ 1;
        float *dst = r->bones[nuevo];
        for (int j = 0; j < nb; j++) {
            const float *m = mo->joint_matrix[j].m;
            for (int f = 0; f < 3; f++) { dst[j*12 + f*4] = m[f]; dst[j*12 + f*4 + 1] = m[4 + f]; dst[j*12 + f*4 + 2] = m[8 + f]; dst[j*12 + f*4 + 3] = m[12 + f]; }
        }
        if (seguido) {
            bprev = r->bones[r->cur];
            huesos_cambian = memcmp(bprev, r->bones[nuevo], sizeof(float) * 12 * (size_t)nb) != 0;
        } else bprev = r->bones[nuevo];
        r->cur = nuevo;
    }
    if (!mat_differs(&prev, &model) && !huesos_cambian) return;   /* quieta: basta el movimiento de la camara */

    if (g_items_n == g_items_cap) {
        int n = g_items_cap ? g_items_cap * 2 : 64;
        MotionItem *it = (MotionItem *)realloc(g_items, sizeof(MotionItem) * (size_t)n);
        if (!it) return;
        g_items = it; g_items_cap = n;
    }
    MotionItem *it = &g_items[g_items_n++];
    it->mesh = (G3DMesh *)mesh; it->skin = mo; it->model = model; it->prev = prev;
    it->bones_prev = bprev; it->nb = nb;
}

#define TAA_STR2(x) #x
#define TAA_STR(x) TAA_STR2(x)
#define VEL_OUT \
    "out vec4 vCur; out vec4 vPrev;\n" \
    "uniform mat4 uModel; uniform mat4 uPrevModel; uniform mat4 uRasterVP; uniform mat4 uCurVP; uniform mat4 uPrevVP;\n"
static const char *vel_vert =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    VEL_OUT
    "void main(){\n"
    "  vec4 wp = uModel * vec4(position, 1.0);\n"
    "  gl_Position = uRasterVP * wp; vCur = uCurVP * wp; vPrev = uPrevVP * (uPrevModel * vec4(position, 1.0));\n"
    "}\n";
static const char *vel_skin_vert =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 7) in vec4 joints;\n"
    "layout(location = 8) in vec4 weights;\n"
    "uniform mat4 uBones[" TAA_STR(G3D_SKIN_MAX_BONES) "];\n"
    "uniform vec4 uBonesPrev[%d];\n"   /* 3 filas por hueso: asi cabe junto a uBones en 1024 registros */
    "uniform vec3 uSkinOffset; uniform int uBoneCount;\n"
    VEL_OUT
    "void main(){\n"
    "  float ws = weights.x + weights.y + weights.z + weights.w;\n"
    "  ivec4 ji = clamp(ivec4(joints + 0.5), ivec4(0), ivec4(uBoneCount - 1));\n"
    "  vec4 p = vec4(position, 1.0);\n"
    "  vec3 pc = p.xyz, pp = p.xyz;\n"
    "  if (ws >= 1e-5) {\n"
    "    pc = ((weights.x * uBones[ji.x] + weights.y * uBones[ji.y] + weights.z * uBones[ji.z] + weights.w * uBones[ji.w]) / ws * p).xyz;\n"
    "    vec4 r0 = vec4(0.0), r1 = vec4(0.0), r2 = vec4(0.0);\n"
    "    for (int k = 0; k < 4; k++) { int b = ji[k] * 3; float wk = weights[k] / ws;\n"
    "      r0 += wk * uBonesPrev[b]; r1 += wk * uBonesPrev[b + 1]; r2 += wk * uBonesPrev[b + 2]; }\n"
    "    pp = vec3(dot(r0, p), dot(r1, p), dot(r2, p));\n"
    "  }\n"
    "  vec4 wp = uModel * vec4(pc + uSkinOffset, 1.0);\n"
    "  gl_Position = uRasterVP * wp; vCur = uCurVP * wp; vPrev = uPrevVP * (uPrevModel * vec4(pp + uSkinOffset, 1.0));\n"
    "}\n";
/* xy = desplazamiento en UV desde el fotograma anterior, z = distancia a la camara (o profundidad en ortografica), w = 1 */
static const char *vel_frag =
    "#version 330 core\n"
    "in vec4 vCur; in vec4 vPrev; out vec4 F;\n"
    "uniform float uPersp;\n"
    "void main(){\n"
    "  vec2 c = vCur.xy / vCur.w, p = vPrev.xy / max(abs(vPrev.w), 1e-6) * sign(vPrev.w);\n"
    "  F = vec4((c - p) * 0.5, uPersp > 0.5 ? vCur.w : gl_FragCoord.z, 1.0);\n"
    "}\n";

static int vel_init(void) {
    if (g_taa.vel_sh) return 1;
    if (g_taa.vel_failed) return 0;
    g_taa.vel_sh = g3d_shader_create(vel_vert, vel_frag);
    {   /* el tamano va como numero literal (glsl2spv no evalua expresiones en los corchetes) */
        static char src[4096];
        snprintf(src, sizeof src, vel_skin_vert, G3D_SKIN_MAX_BONES * 3);
        g_taa.vel_skin_sh = g3d_shader_create(src, vel_frag);
    }
    if (!g_taa.vel_sh) { g3d_log(G3D_LOG_WARN, "TAA: no velocity pass (camera motion only)\n"); g_taa.vel_failed = 1; return 0; }
    return 1;
}

/* Dibuja lo que se movio en la textura de velocidad; 0 = no hay nada (el resolve no la mira) */
static int motion_pass(int w, int h) {
    if (g_items_frame != g_taa.frame || g_items_n == 0 || !g_taa.have_prev || !vel_init()) return 0;
    if (g_taa.vel_frame == g_taa.frame && g_taa.vel && w == g_taa.w && h == g_taa.h) return 1;   /* ya dibujada (TAA y motion blur a la vez) */
    if (g_taa.vel && (w != g_taa.w || h != g_taa.h)) { rhi_target_destroy(g_taa.vel); g_taa.vel = NULL; }
    if (!g_taa.vel) {
        rhi_target_desc td = { 0 };
        td.width = (uint32_t)w; td.height = (uint32_t)h; td.color_format = RHI_FMT_RGBA16F; td.has_depth = 1;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_NEAREST; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        g_taa.vel = rhi_target_create(&td);
        if (!g_taa.vel) { g_taa.vel_failed = 1; return 0; }
    }
    rhi_begin_pass(g_taa.vel, 0, 0, w, h, RHI_CLEAR_COLOR | RHI_CLEAR_DEPTH, 0.0f, 0.0f, 0.0f, 0.0f);
    rhi_set_depth_test(1); rhi_set_depth_write(1); rhi_set_depth_func(RHI_DEPTH_LEQUAL);
    rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE);
    G3DShaderProgram *activo = NULL;
    for (int i = 0; i < g_items_n; i++) {
        MotionItem *it = &g_items[i];
        G3DMesh *m = it->mesh;
        rhi_geometry *geo = NULL;
        G3DShaderProgram *sh = g_taa.vel_sh;
        if (it->skin && it->bones_prev && g_taa.vel_skin_sh) {   /* tambien si se deforma en la CPU: misma pose */
            geo = g3d_mesh_skin_geometry(m, 1);
            if (geo) sh = g_taa.vel_skin_sh;
        }
        if (!geo) geo = m->rhi_geo;
        if (!geo || m->index_count == 0) continue;
        if (sh != activo) {
            g3d_shader_use(sh); activo = sh;
            g3d_shader_set_mat4(sh, "uRasterVP", g_taa.raster_vp);
            g3d_shader_set_mat4(sh, "uCurVP", g_taa.cur_vp);
            g3d_shader_set_mat4(sh, "uPrevVP", g_taa.prev_vp);
            g3d_shader_set_float(sh, "uPersp", g_taa.persp ? 1.0f : 0.0f);
        }
        g3d_shader_set_mat4(sh, "uModel", it->model);
        g3d_shader_set_mat4(sh, "uPrevModel", it->prev);
        if (sh == g_taa.vel_skin_sh) {
            G3DModel *mo = it->skin;
            g3d_shader_set_mat4_array(sh, "uBones", mo->joint_matrix, it->nb);
            rhi_uniform_vec4_array(sh->rhi, "uBonesPrev", it->nb * 3, it->bones_prev);
            g3d_shader_set_int(sh, "uBoneCount", it->nb);
            g3d_shader_set_vec3(sh, "uSkinOffset", vec3_make(mo->skin_offset[0], mo->skin_offset[1], mo->skin_offset[2]));
        }
        rhi_draw_indexed(geo, RHI_TOPO_TRIANGLES, m->index_count, 0);
    }
    rhi_geometry_unbind();
    g_taa.vel_frame = g_taa.frame;
    return 1;
}

/* Desplaza la imagen jx, jy en NDC: con la proyeccion de OpenGL (w = -z) basta con restar en la tercera columna */
void g3d_taa_apply_jitter(Mat4 *p) {
    if (!g_taa.jitter_on || !p) return;
    if (p->m[11] != 0.0f) { p->m[8] -= g_taa.jx; p->m[9] -= g_taa.jy; }   /* perspectiva */
    else { p->m[12] += g_taa.jx; p->m[13] += g_taa.jy; }                  /* ortografica */
}

static const char *taa_vert =
    "#version 330 core\n"
    "layout(location=0) in vec2 p;\n"
    "out vec2 vUV;\n"
    "void main(){ vUV = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";

static const char *taa_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uCur; uniform sampler2D uHist; uniform sampler2D uDepth; uniform sampler2D uVel;\n"
    "uniform int uUseVel; uniform vec3 uProjZ;\n"
    "uniform mat4 uReproj; uniform vec2 uTexel; uniform vec2 uJitter; uniform int uReset; uniform float uBlend;\n"
    /* ok(): fuera NaN/Inf (max(NaN, 0) no esta definido en GLSL: NVIDIA da 0, AMD lo deja pasar y un solo pixel
       envenenaba el historial hasta dejar la pantalla en negro) */
    "vec3 ok(vec3 c){ return (any(isnan(c)) || any(isinf(c))) ? vec3(0.0) : max(c, vec3(0.0)); }\n"
    "vec3 comp(vec3 c){ return c / (1.0 + max(c.r, max(c.g, c.b))); }\n"
    "vec3 decomp(vec3 c){ return c / max(1.0 - max(c.r, max(c.g, c.b)), 1e-4); }\n"
    "vec3 toY(vec3 c){ return vec3(0.25*c.r + 0.5*c.g + 0.25*c.b, 0.5*c.r - 0.5*c.b, -0.25*c.r + 0.5*c.g - 0.25*c.b); }\n"
    "vec3 fromY(vec3 y){ return vec3(y.x + y.y - y.z, y.x + y.z, y.x - y.y - y.z); }\n"
    /* recorta el historial hacia el centro de la caja (mejor que pinzar: no cambia el tono) */
    "vec3 clipBox(vec3 mn, vec3 mx, vec3 h){\n"
    "  vec3 c = 0.5 * (mx + mn), e = 0.5 * (mx - mn) + 1e-5;\n"
    "  vec3 v = h - c; vec3 a = abs(v / e); float m = max(a.x, max(a.y, a.z));\n"
    "  return m > 1.0 ? c + v / m : h;\n"
    "}\n"
    /* historial con filtro Catmull-Rom de 5 lecturas: el bilineal emborrona un poco en cada fotograma y se acumula */
    "vec3 histCR(vec2 uv){\n"
    "  vec2 sz = 1.0 / uTexel; vec2 sp = uv * sz; vec2 tc = floor(sp - 0.5) + 0.5; vec2 f = sp - tc;\n"
    "  vec2 w0 = f*(-0.5 + f*(1.0 - 0.5*f)), w1 = 1.0 + f*f*(-2.5 + 1.5*f), w2 = f*(0.5 + f*(2.0 - 1.5*f)), w3 = f*f*(-0.5 + 0.5*f);\n"
    "  vec2 w12 = w1 + w2; vec2 o12 = w2 / w12;\n"
    "  vec2 t0 = (tc - 1.0) * uTexel, t3 = (tc + 2.0) * uTexel, t12 = (tc + o12) * uTexel;\n"
    "  vec3 r = texture(uHist, vec2(t12.x, t0.y)).rgb * w12.x * w0.y\n"
    "         + texture(uHist, vec2(t0.x, t12.y)).rgb * w0.x * w12.y\n"
    "         + texture(uHist, t12).rgb * w12.x * w12.y\n"
    "         + texture(uHist, vec2(t3.x, t12.y)).rgb * w3.x * w12.y\n"
    "         + texture(uHist, vec2(t12.x, t3.y)).rgb * w12.x * w3.y;\n"
    "  float ws = w12.x*w0.y + w0.x*w12.y + w12.x*w12.y + w3.x*w12.y + w12.x*w3.y;\n"
    "  return ok(r / ws);\n"
    "}\n"
    "void main(){\n"
    "  vec2 uv = vUV;\n"
    "  vec3 m1 = vec3(0.0), m2 = vec3(0.0); vec3 cc = vec3(0.0);\n"
    "  float dmin = 1.0; vec2 best = uv;\n"
    "  for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {\n"
    "    vec2 o = vec2(float(x), float(y)) * uTexel;\n"
    "    vec3 s = toY(comp(ok(texture(uCur, uv + o).rgb)));\n"
    "    m1 += s; m2 += s * s;\n"
    "    if (x == 0 && y == 0) cc = s;\n"
    "    float d = texture(uDepth, uv + o).r;\n"
    "    if (d < dmin) { dmin = d; best = uv + o; }\n"
    "  }\n"
    "  vec3 mu = m1 / 9.0, sg = sqrt(abs(m2 / 9.0 - mu * mu));\n"
    "  vec3 mn = mu - 1.25 * sg, mx = mu + 1.25 * sg;\n"
    "  vec4 pc = uReproj * vec4(best * 2.0 - 1.0, dmin * 2.0 - 1.0, 1.0);\n"
    "  vec2 puv = pc.xy / pc.w * 0.5 + 0.5 + (uv - best);\n"
    /* objeto que se mueve por su cuenta: su propio vector, si es el que se ve en ese pixel (misma distancia) */
    "  if (uUseVel == 1) {\n"
    "    vec4 mv = texture(uVel, best);\n"
    "    if (mv.a > 0.5) {\n"
    "      float ls = uProjZ.z > 0.5 ? uProjZ.y / (dmin * 2.0 - 1.0 + uProjZ.x) : dmin;\n"
    "      float tol = uProjZ.z > 0.5 ? 0.02 * ls + 0.01 : 0.001;\n"
    "      if (abs(mv.z - ls) < tol) { puv = uv - mv.xy; pc.w = 1.0; }\n"
    "    }\n"
    "  }\n"
    "  if (uReset == 1 || pc.w <= 0.0 || any(lessThan(puv, vec2(0.0))) || any(greaterThan(puv, vec2(1.0)))) {\n"
    "    F = vec4(decomp(fromY(cc)), 1.0); return;\n"
    "  }\n"
    "  vec3 h = toY(comp(histCR(puv)));\n"
    "  h = clipBox(mn, mx, h);\n"
    "  float w = uBlend;\n"
    "  F = vec4(ok(decomp(fromY(mix(h, cc, w)))), 1.0);\n"
    "}\n";

static int taa_init(void) {
    if (g_taa.sh) return 1;
    if (g_taa.failed) return 0;
    g_taa.sh = g3d_shader_create(taa_vert, taa_frag);
    if (!g_taa.sh) { g3d_log(G3D_LOG_WARN, "TAA: cannot create the shader, disabled\n"); g_taa.failed = 1; return 0; }
    static const float TRI[] = { -1, -1, 3, -1, -1, 3 };
    int c2[1] = { 2 };
    g_taa.geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, TRI, sizeof(TRI), 1, c2, &g_taa.vb);
    return 1;
}

static void ensure_history(int w, int h) {
    if (g_taa.hist[0] && w == g_taa.w && h == g_taa.h) return;
    for (int i = 0; i < 2; i++) { rhi_target_destroy(g_taa.hist[i]); g_taa.hist[i] = NULL; }
    rhi_target_desc td = { 0 };
    td.width = (uint32_t)w; td.height = (uint32_t)h; td.color_format = RHI_FMT_RGBA16F;
    td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_LINEAR; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
    for (int i = 0; i < 2; i++) g_taa.hist[i] = rhi_target_create(&td);
    g_taa.w = w; g_taa.h = h; g_taa.reset = 1;
}

/* Vectores de pantalla completa para un resolve externo (FSR 3): uv_anterior - uv en cada pixel, de la camara o del objeto */
static const char *mv_frag =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 F;\n"
    "uniform sampler2D uDepth; uniform sampler2D uVel; uniform int uUseVel; uniform mat4 uReproj; uniform vec3 uProjZ;\n"
    "void main(){\n"
    "  float d = texture(uDepth, vUV).r;\n"
    "  vec4 pc = uReproj * vec4(vUV * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);\n"
    "  vec2 mv = pc.w > 0.0 ? pc.xy / pc.w * 0.5 + 0.5 - vUV : vec2(0.0);\n"
    "  if (uUseVel == 1) {\n"
    "    vec4 v = texture(uVel, vUV);\n"
    "    if (v.a > 0.5) {\n"
    "      float ls = uProjZ.z > 0.5 ? uProjZ.y / (d * 2.0 - 1.0 + uProjZ.x) : d;\n"
    "      float tol = uProjZ.z > 0.5 ? 0.02 * ls + 0.01 : 0.001;\n"
    "      if (abs(v.z - ls) < tol) mv = -v.xy;\n"
    "    }\n"
    "  }\n"
    "  F = vec4(mv, 0.0, 1.0);\n"
    "}\n";

void *g3d_taa_motion_vectors(void *depth, int w, int h) {
    g_taa.jitter_on = 0;
    if ((!g_taa.ext && !g_taa.need_mv) || !depth || w <= 0 || h <= 0) { if (!g3d_taa_enabled()) g_taa.have_prev = 0; return NULL; }
    if (!taa_init()) return NULL;
    if (!g_taa.mv_sh) { g_taa.mv_sh = g3d_shader_create(taa_vert, mv_frag); if (!g_taa.mv_sh) { g_taa.failed = 1; return NULL; } }
    if (!g_taa.mv || w != g_taa.w || h != g_taa.h) {
        rhi_target_destroy(g_taa.mv); g_taa.mv = NULL;
        if (g_taa.vel) { rhi_target_destroy(g_taa.vel); g_taa.vel = NULL; }
        rhi_target_desc td = { 0 };
        td.width = (uint32_t)w; td.height = (uint32_t)h; td.color_format = RHI_FMT_RG16F;
        td.sampler.min_filter = td.sampler.mag_filter = RHI_FILTER_NEAREST; td.sampler.wrap_u = td.sampler.wrap_v = RHI_WRAP_CLAMP;
        g_taa.mv = rhi_target_create(&td);
        g_taa.w = w; g_taa.h = h; g_taa.reset = 1;
        if (!g_taa.mv) return NULL;
    }
    int use_vel = g_taa.have_prev && motion_pass(w, h);
    Mat4 reproj = mat4_multiply(g_taa.prev_vp, mat4_inverse(g_taa.cur_vp));
    rhi_set_depth_test(0); rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE);
    rhi_target_bind(g_taa.mv);
    rhi_viewport(0, 0, w, h);
    g3d_shader_use(g_taa.mv_sh);
    rhi_texture_bind((rhi_texture *)depth, 0);                                              g3d_shader_set_int(g_taa.mv_sh, "uDepth", 0);
    rhi_texture_bind(use_vel ? rhi_target_color(g_taa.vel) : (rhi_texture *)depth, 1);     g3d_shader_set_int(g_taa.mv_sh, "uVel", 1);
    g3d_shader_set_int(g_taa.mv_sh, "uUseVel", use_vel);
    g3d_shader_set_vec3(g_taa.mv_sh, "uProjZ", vec3_make(g_taa.pa, g_taa.pb, g_taa.persp ? 1.0f : 0.0f));
    g3d_shader_set_mat4(g_taa.mv_sh, "uReproj", reproj);
    rhi_draw(g_taa.geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();
    g_taa.have_prev = 1;
    return rhi_target_color(g_taa.mv);
}

void *g3d_taa_resolve(void *hdr_color, void *depth, int w, int h) {
    g_taa.jitter_on = 0;
    if (g_taa.ext) return NULL;                 /* resuelve otro (FSR 3) */
    if (!g3d_taa_enabled() || !hdr_color || !depth || w <= 0 || h <= 0) { if (!g_taa.need_mv) g_taa.have_prev = 0; return NULL; }
    if (!taa_init()) return NULL;
    ensure_history(w, h);
    if (!g_taa.hist[0] || !g_taa.hist[1]) return NULL;
    int reset = g_taa.reset || !g_taa.have_prev;
    int dst = g_taa.cur ^ 1, src = g_taa.cur;
    Mat4 reproj = mat4_multiply(g_taa.prev_vp, mat4_inverse(g_taa.cur_vp));
    int use_vel = !reset && motion_pass(w, h);

    rhi_set_depth_test(0); rhi_set_blend(RHI_BLEND_NONE); rhi_set_cull(RHI_CULL_NONE);
    rhi_target_bind(g_taa.hist[dst]);
    rhi_viewport(0, 0, w, h);
    g3d_shader_use(g_taa.sh);
    rhi_texture_bind((rhi_texture *)hdr_color, 0);                g3d_shader_set_int(g_taa.sh, "uCur", 0);
    rhi_texture_bind(rhi_target_color(g_taa.hist[src]), 1);       g3d_shader_set_int(g_taa.sh, "uHist", 1);
    rhi_texture_bind((rhi_texture *)depth, 2);                    g3d_shader_set_int(g_taa.sh, "uDepth", 2);
    rhi_texture_bind(use_vel ? rhi_target_color(g_taa.vel) : (rhi_texture *)depth, 3);   /* siempre algo enlazado (Vulkan) */
    g3d_shader_set_int(g_taa.sh, "uVel", 3);
    g3d_shader_set_int(g_taa.sh, "uUseVel", use_vel);
    g3d_shader_set_vec3(g_taa.sh, "uProjZ", vec3_make(g_taa.pa, g_taa.pb, g_taa.persp ? 1.0f : 0.0f));
    g3d_shader_set_mat4(g_taa.sh, "uReproj", reproj);
    g3d_shader_set_vec2(g_taa.sh, "uTexel", 1.0f / (float)w, 1.0f / (float)h);
    g3d_shader_set_vec2(g_taa.sh, "uJitter", g_taa.jpx, g_taa.jpy);
    g3d_shader_set_int(g_taa.sh, "uReset", reset);
    g3d_shader_set_float(g_taa.sh, "uBlend", g_taa.blend);
    rhi_draw(g_taa.geo, RHI_TOPO_TRIANGLES, 0, 3);
    rhi_geometry_unbind();

    g_taa.cur = dst;
    g_taa.reset = 0;
    g_taa.have_prev = 1;
    return rhi_target_color(g_taa.hist[dst]);
}

void g3d_taa_shutdown(void) {
    for (int i = 0; i < 2; i++) { rhi_target_destroy(g_taa.hist[i]); g_taa.hist[i] = NULL; }
    if (g_taa.sh) { g3d_shader_free(g_taa.sh); g_taa.sh = NULL; }
    if (g_taa.vel_sh) { g3d_shader_free(g_taa.vel_sh); g_taa.vel_sh = NULL; }
    if (g_taa.vel_skin_sh) { g3d_shader_free(g_taa.vel_skin_sh); g_taa.vel_skin_sh = NULL; }
    rhi_target_destroy(g_taa.vel); g_taa.vel = NULL; g_taa.vel_failed = 0;
    rhi_target_destroy(g_taa.mv); g_taa.mv = NULL;
    if (g_taa.mv_sh) { g3d_shader_free(g_taa.mv_sh); g_taa.mv_sh = NULL; }
    for (int i = 0; i < g_rec_n; i++) { free(g_rec[i].bones[0]); free(g_rec[i].bones[1]); }
    free(g_rec); g_rec = NULL; g_rec_n = 0;
    free(g_items); g_items = NULL; g_items_n = g_items_cap = 0; g_items_frame = 0;
    rhi_geometry_destroy(g_taa.geo); rhi_buffer_destroy(g_taa.vb); g_taa.geo = NULL; g_taa.vb = NULL;
    g_taa.w = g_taa.h = 0; g_taa.have_prev = 0; g_taa.reset = 1; g_taa.failed = 0;
}
