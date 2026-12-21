/*
 * libmod_3d_anim.c - Skeletal animation playback (glTF), CPU skinning
 *
 * Each frame: evaluate the animation channels to set every node's local TRS,
 * compute node world transforms, build jointMatrix[j] = nodeWorld * inverseBind,
 * then for every skinned mesh recompute vertex positions/normals on the CPU
 * (linear blend skinning) and re-upload the VBO. This keeps the GPU vertex
 * format and all shaders (lighting, shadows) unchanged.
 */

#include "libmod_3d_anim.h"
#include "libmod_3d_mesh.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <ctype.h>

int g3d_model_animation_count(G3DModel *model) {
    return model ? model->animation_count : 0;
}

/* 1 si el modelo tiene esqueleto (skin). Los modelos CON esqueleto hay que
   animarlos cada frame o las matrices de joints quedan a cero y la malla se
   colapsa. Los que NO lo tienen no lo necesitan, y animarlos a ciegas los
   estropea: muchos modelos (p.ej. de Sketchfab) traen animaciones que mueven y
   escalan sus nodos, y reproducirlas sin querer descoloca las piezas. */
int g3d_model_is_skinned(G3DModel *model) {
    return model ? model->skinned : 0;
}

/* Name of animation `i` (empty string if out of range). For editor listings. */
const char *g3d_model_animation_name(G3DModel *model, int i) {
    if (!model || i < 0 || i >= model->animation_count) return "";
    return model->animations[i].name;
}

/* Numero de nodos/huesos y su nombre. Para que el editor pueda MOSTRAR la lista
   de huesos de un modelo, en vez de que el usuario tenga que adivinar el nombre
   al enganchar un arma. */
int g3d_model_node_count(G3DModel *model) {
    return model ? model->node_count : 0;
}
const char *g3d_model_node_name(G3DModel *model, int i) {
    if (!model || !model->node_name || i < 0 || i >= model->node_count) return "";
    return model->node_name[i] ? model->node_name[i] : "";
}

/* Find a node/bone by case-insensitive substring of its name (-1 if none).
   Same match as the BennuGD2 G3D_MODEL_NODE_FIND, exposed for the editor's
   live preview (weapon-in-hand) so it doesn't need the bgd layer. */
/* Nombre exacto sin mayusculas, tambien tras un prefijo "algo:" ("mixamorig:Head" vale para "head") */
static int node_name_exact(const char *a, const char *name) {
    const char *c = strrchr(a, ':');
    const char *v[2] = { a, c ? c + 1 : NULL };
    for (int k = 0; k < 2; k++) {
        const char *s = v[k], *q = name;
        if (!s) continue;
        while (*s && *q && tolower((unsigned char)*s) == tolower((unsigned char)*q)) { s++; q++; }
        if (!*s && !*q) return 1;
    }
    return 0;
}
int g3d_model_node_find(G3DModel *model, const char *name) {
    if (!model || !model->node_name || !name) return -1;
    /* primero el nombre exacto: "Head" no debe dar "HeadTop_End" ni "RightHand" el pulgar "RightHandThumb4" */
    for (int i = 0; i < model->node_count; i++)
        if (model->node_name[i] && node_name_exact(model->node_name[i], name)) return i;
    for (int i = 0; i < model->node_count; i++) {
        const char *a = model->node_name[i];
        if (!a) continue;
        for (const char *p = a; *p; p++) {              /* substring, case-insensitive */
            const char *s = p, *q = name; int ok = 1;
            while (*q) {
                if (!*s) { ok = 0; break; }
                int ca = *s, cb = *q;
                if (ca >= 'A' && ca <= 'Z') ca += 32;
                if (cb >= 'A' && cb <= 'Z') cb += 32;
                if (ca != cb) { ok = 0; break; }
                s++; q++;
            }
            if (ok) return i;
        }
    }
    return -1;
}

/* Animated world-space translation component (0=x,1=y,2=z) of a node/bone in
   MODEL space (node_global translation + skin_offset), updated by the last
   g3d_model_animate. World = char_pos + Ry(facing) * (scale * this + offset). */
float g3d_model_node_axis(G3DModel *model, int node, int comp) {
    if (!model || !model->node_global || node < 0 || node >= model->node_count ||
        comp < 0 || comp > 2) return 0.0f;
    return model->node_global[node].m[12 + comp] + model->skin_offset[comp];
}

/* Combined AABB of all the model's meshes (out_min/out_max are float[3]).
   Returns 1 on success. Lets the editor frame a model in a preview camera. */
#ifdef __vita__
void g3d_skin_terminar(void);
#endif
int g3d_model_bounds(G3DModel *model, float *out_min, float *out_max) {
#ifdef __vita__
    g3d_skin_terminar();
#endif
    if (!model || model->mesh_count == 0 || !out_min || !out_max) return 0;
    for (int k = 0; k < 3; k++) {
        out_min[k] = model->meshes[0].aabb_min[k];
        out_max[k] = model->meshes[0].aabb_max[k];
    }
    for (uint32_t i = 1; i < model->mesh_count; i++)
        for (int k = 0; k < 3; k++) {
            if (model->meshes[i].aabb_min[k] < out_min[k]) out_min[k] = model->meshes[i].aabb_min[k];
            if (model->meshes[i].aabb_max[k] > out_max[k]) out_max[k] = model->meshes[i].aabb_max[k];
        }
    return 1;
}

float g3d_model_animation_duration(G3DModel *model, int anim) {
    if (!model || anim < 0 || anim >= model->animation_count)
        return 0.0f;
    return model->animations[anim].duration;
}

/* Sample one channel at time t into out[] (3 floats for T/S, 4 for R). */
static void sample_channel(const G3DAnimChannel *c, float t, float *out) {
    int n = c->key_count;
    int comps = (c->path == 1) ? 4 : 3;
    if (n <= 0)
        return;
    if (t <= c->times[0]) {
        memcpy(out, c->values, comps * sizeof(float));
        return;
    }
    if (t >= c->times[n - 1]) {
        memcpy(out, c->values + (n - 1) * comps, comps * sizeof(float));
        return;
    }
    int k = 0;
    while (k < n - 1 && c->times[k + 1] < t)
        k++;
    const float *a = c->values + k * comps;
    const float *b = c->values + (k + 1) * comps;
    if (c->interp == 1) { /* step */
        memcpy(out, a, comps * sizeof(float));
        return;
    }
    float span = c->times[k + 1] - c->times[k];
    float f = (span > 1e-8f) ? (t - c->times[k]) / span : 0.0f;
    if (c->path == 1) {
        /* rotation: slerp */
        Quat qa = quat_make(a[0], a[1], a[2], a[3]);
        Quat qb = quat_make(b[0], b[1], b[2], b[3]);
        Quat q = quat_normalize(quat_slerp(qa, qb, f));
        out[0] = q.x; out[1] = q.y; out[2] = q.z; out[3] = q.w;
    } else {
        for (int i = 0; i < comps; i++)
            out[i] = a[i] + (b[i] - a[i]) * f;
    }
}

/* Recursively compute a node's world transform (memoised this frame). */
static Mat4 node_world(G3DModel *m, int n, char *done) {
    if (done[n])
        return m->node_global[n];
    Mat4 local = mat4_trs(m->node_cur_t[n], m->node_cur_r[n], m->node_cur_s[n]);
    if (m->node_parent[n] >= 0)
        m->node_global[n] = mat4_multiply(node_world(m, m->node_parent[n], done), local);
    else
        m->node_global[n] = local;
    done[n] = 1;
    return m->node_global[n];
}

#ifdef __vita__
#include <arm_neon.h>
/* El mismo skinning con NEON: en el Cortex-A9 la coma flotante normal es lenta y esto se llevaba ~10 ms por fotograma
   en una carrera. La caja de la malla se calcula en la misma pasada. */
static void skin_tramo(G3DMesh *mesh, const Mat4 *JM, int joint_count,
                       const float *off, uint32_t desde, uint32_t hasta, float *caja) {
    float32x4_t mn = vdupq_n_f32(1e30f), mx = vdupq_n_f32(-1e30f);
    const float o4[4] = { off[0], off[1], off[2], 0.0f };
    const float32x4_t vo = vld1q_f32(o4);
    for (uint32_t v = desde; v < hasta; v++) {
        const uint16_t *jin = &mesh->vjoints[v * 4];
        const float *w = &mesh->vweights[v * 4];
        float32x4_t c0, c1, c2, c3;
        if (w[0] + w[1] + w[2] + w[3] < 1e-6f) {          /* vertice sin pesos: pose de reposo */
            const float id[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
            c0 = vld1q_f32(id); c1 = vld1q_f32(id + 4); c2 = vld1q_f32(id + 8); c3 = vld1q_f32(id + 12);
        } else {
            const float *m = JM[jin[0] < joint_count ? jin[0] : 0].m;
            c0 = vmulq_n_f32(vld1q_f32(m), w[0]); c1 = vmulq_n_f32(vld1q_f32(m + 4), w[0]);
            c2 = vmulq_n_f32(vld1q_f32(m + 8), w[0]); c3 = vmulq_n_f32(vld1q_f32(m + 12), w[0]);
            for (int k = 1; k < 4; k++) {
                if (w[k] == 0.0f) continue;                  /* lo normal: uno o dos huesos por vertice */
                m = JM[jin[k] < joint_count ? jin[k] : 0].m;
                c0 = vmlaq_n_f32(c0, vld1q_f32(m), w[k]); c1 = vmlaq_n_f32(c1, vld1q_f32(m + 4), w[k]);
                c2 = vmlaq_n_f32(c2, vld1q_f32(m + 8), w[k]); c3 = vmlaq_n_f32(c3, vld1q_f32(m + 12), w[k]);
            }
        }
        const float *bp = &mesh->bind_pos[v * 3];
        const float *bn = &mesh->bind_nrm[v * 3];
        float32x4_t p = vaddq_f32(c3, vo);
        p = vmlaq_n_f32(p, c0, bp[0]); p = vmlaq_n_f32(p, c1, bp[1]); p = vmlaq_n_f32(p, c2, bp[2]);
        float32x4_t n = vmulq_n_f32(c0, bn[0]);
        n = vmlaq_n_f32(n, c1, bn[1]); n = vmlaq_n_f32(n, c2, bn[2]);
        n = vsetq_lane_f32(0.0f, n, 3);
        float32x4_t q = vmulq_f32(n, n);
        float32x2_t l = vadd_f32(vget_low_f32(q), vget_high_f32(q));
        l = vpadd_f32(l, l);
        l = vmax_f32(l, vdup_n_f32(1e-12f));
        float32x2_t r = vrsqrte_f32(l);
        r = vmul_f32(r, vrsqrts_f32(vmul_f32(l, r), r));      /* un paso de Newton */
        n = vmulq_lane_f32(n, r, 0);
        float *op = mesh->vertices[v].position, *on = mesh->vertices[v].normal;
        vst1_f32(op, vget_low_f32(p)); vst1q_lane_f32(op + 2, p, 2);
        vst1_f32(on, vget_low_f32(n)); vst1q_lane_f32(on + 2, n, 2);
        mn = vminq_f32(mn, p); mx = vmaxq_f32(mx, p);
    }
    float t[4];
    vst1q_f32(t, mn); caja[0] = t[0]; caja[1] = t[1]; caja[2] = t[2];
    vst1q_f32(t, mx); caja[3] = t[0]; caja[4] = t[1]; caja[5] = t[2];
}

/* Reparto entre nucleos. La Vita da tres al programa y el juego solo usaba uno: las mallas se trocean y las mueven dos
   hilos (nucleos 1 y 2) mientras el principal sigue con el script. g3d_skin_terminar() (antes de dibujar, o antes de
   tocar o liberar una malla) espera, ayuda con lo que quede y sube los vertices a la GPU, que solo se puede desde aqui.
   El dibujado NO espera a los de su fotograma (g3d_skin_fotograma): pinta la pose del anterior, y la tanda se recoge al
   encargar la siguiente. Cuesta un fotograma de retraso en la animacion y quita 2-4 ms de espera. */
#include <pthread.h>
#include <psp2/kernel/threadmgr.h>
#define PIEL_TROZO   1500          /* vertices por trabajo */
#define PIEL_TRABAJOS 256
#define PIEL_MALLAS    96
#define PIEL_HUESOS   128
typedef struct { G3DMesh *mesh; Mat4 *jm; int huesos; float off[3]; uint32_t desde, hasta; float caja[6]; } PielTrabajo;
static PielTrabajo piel_t[PIEL_TRABAJOS];
static struct { G3DMesh *mesh; int primero, n; } piel_m[PIEL_MALLAS];
static Mat4 piel_jm[PIEL_MALLAS][PIEL_HUESOS];       /* copia de los huesos: el juego puede cambiarlos mientras se calcula */
static int piel_puestos = 0, piel_cogidos = 0, piel_hechos = 0, piel_mallas = 0, piel_hilos = -1;
static int piel_pasada = 0;      /* la tanda pendiente ya ha visto un dibujado */
static pthread_mutex_t piel_cerrojo = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t piel_hay = PTHREAD_COND_INITIALIZER, piel_fin = PTHREAD_COND_INITIALIZER;

static void piel_hacer_uno(void) {                  /* entra y sale con el cerrojo cogido */
    PielTrabajo *w = &piel_t[piel_cogidos++];
    pthread_mutex_unlock(&piel_cerrojo);
    skin_tramo(w->mesh, w->jm, w->huesos, w->off, w->desde, w->hasta, w->caja);
    pthread_mutex_lock(&piel_cerrojo);
    if (++piel_hechos == piel_puestos) pthread_cond_broadcast(&piel_fin);
}
static void *piel_hilo(void *nucleo) {
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), (intptr_t)nucleo == 1 ? SCE_KERNEL_CPU_MASK_USER_1 : SCE_KERNEL_CPU_MASK_USER_2);
    pthread_mutex_lock(&piel_cerrojo);
    for (;;) {
        while (piel_cogidos >= piel_puestos) pthread_cond_wait(&piel_hay, &piel_cerrojo);
        piel_hacer_uno();
    }
    return NULL;
}
static void piel_arrancar(void) {
    piel_hilos = 0;
    for (intptr_t k = 1; k <= 2; k++) { pthread_t h; if (!pthread_create(&h, NULL, piel_hilo, (void *)k)) { pthread_detach(h); piel_hilos++; } }
}

void g3d_skin_terminar(void) {
    if (!piel_mallas) return;
    pthread_mutex_lock(&piel_cerrojo);
    while (piel_cogidos < piel_puestos) piel_hacer_uno();
    while (piel_hechos < piel_puestos) pthread_cond_wait(&piel_fin, &piel_cerrojo);
    piel_puestos = piel_cogidos = piel_hechos = 0;
    pthread_mutex_unlock(&piel_cerrojo);
    for (int i = 0; i < piel_mallas; i++) {
        G3DMesh *mesh = piel_m[i].mesh;
        const PielTrabajo *w = &piel_t[piel_m[i].primero];
        for (int c = 0; c < 3; c++) { mesh->aabb_min[c] = w->caja[c]; mesh->aabb_max[c] = w->caja[3 + c]; }
        for (int k = 1; k < piel_m[i].n; k++)
            for (int c = 0; c < 3; c++) {
                if (w[k].caja[c] < mesh->aabb_min[c]) mesh->aabb_min[c] = w[k].caja[c];
                if (w[k].caja[3 + c] > mesh->aabb_max[c]) mesh->aabb_max[c] = w[k].caja[3 + c];
            }
        g3d_mesh_update_gpu(mesh);
    }
    piel_mallas = 0;
    piel_pasada = 0;
}

/* Antes de dibujar. Si la tanda es de este fotograma se deja trabajando; si ya se quedo sin recoger (nadie ha animado
   nada desde el dibujado anterior) se recoge ahora. */
void g3d_skin_fotograma(void) {
    if (!piel_mallas) return;
    if (piel_pasada) g3d_skin_terminar();
    else piel_pasada = 1;
}

static void skin_mesh(G3DMesh *mesh, const Mat4 *JM, int joint_count,
                      const float *off) {
    if (!mesh->vertex_count) return;
    if (piel_hilos < 0) piel_arrancar();
    if (piel_pasada) g3d_skin_terminar();                          /* la tanda anterior, antes de empezar otra */
    int n = (int)((mesh->vertex_count + PIEL_TROZO - 1) / PIEL_TROZO);
    for (int i = 0; i < piel_mallas; i++) if (piel_m[i].mesh == mesh) { g3d_skin_terminar(); break; }   /* la misma, otra vez */
    if (piel_mallas >= PIEL_MALLAS || piel_puestos + n > PIEL_TRABAJOS) g3d_skin_terminar();
    if (!piel_hilos || joint_count > PIEL_HUESOS || n > PIEL_TRABAJOS || !mesh->piel_lista) {   /* sin hilos, enorme, o la primera vez (no hay pose anterior que pintar): aqui mismo */
        mesh->piel_lista = 1;
        float caja[6];
        skin_tramo(mesh, JM, joint_count, off, 0, mesh->vertex_count, caja);
        for (int c = 0; c < 3; c++) { mesh->aabb_min[c] = caja[c]; mesh->aabb_max[c] = caja[3 + c]; }
        g3d_mesh_update_gpu(mesh);
        return;
    }
    Mat4 *jm = piel_jm[piel_mallas];
    memcpy(jm, JM, (size_t)joint_count * sizeof(Mat4));
    pthread_mutex_lock(&piel_cerrojo);
    piel_m[piel_mallas].mesh = mesh; piel_m[piel_mallas].primero = piel_puestos; piel_m[piel_mallas].n = n;
    piel_mallas++;
    for (int k = 0; k < n; k++) {
        PielTrabajo *w = &piel_t[piel_puestos];
        w->mesh = mesh; w->jm = jm; w->huesos = joint_count;
        w->off[0] = off[0]; w->off[1] = off[1]; w->off[2] = off[2];
        w->desde = (uint32_t)k * PIEL_TROZO;
        w->hasta = w->desde + PIEL_TROZO < mesh->vertex_count ? w->desde + PIEL_TROZO : mesh->vertex_count;
        piel_puestos++;
    }
    pthread_cond_broadcast(&piel_hay);
    pthread_mutex_unlock(&piel_cerrojo);
}
#else
/* Linear blend skinning of one mesh using the current joint matrices. */
static void skin_mesh(G3DMesh *mesh, const Mat4 *JM, int joint_count,
                      const float *off) {
    for (uint32_t v = 0; v < mesh->vertex_count; v++) {
        uint16_t j[4];
        const uint16_t *jin = &mesh->vjoints[v * 4];
        for (int k = 0; k < 4; k++)
            j[k] = (jin[k] < joint_count) ? jin[k] : 0;  /* clamp bad indices */
        const float *w = &mesh->vweights[v * 4];
        float wsum = w[0] + w[1] + w[2] + w[3];

        float sm[16];
        if (wsum < 1e-6f) {
            /* unweighted vertex: keep bind pose */
            for (int i = 0; i < 16; i++) sm[i] = 0.0f;
            sm[0] = sm[5] = sm[10] = sm[15] = 1.0f;
        } else {
            for (int i = 0; i < 16; i++) {
                sm[i] = w[0] * JM[j[0]].m[i] + w[1] * JM[j[1]].m[i] +
                        w[2] * JM[j[2]].m[i] + w[3] * JM[j[3]].m[i];
            }
        }

        const float *bp = &mesh->bind_pos[v * 3];
        const float *bn = &mesh->bind_nrm[v * 3];

        /* column-major: pos.x = m0*x + m4*y + m8*z + m12 */
        float px = sm[0]*bp[0] + sm[4]*bp[1] + sm[8]*bp[2]  + sm[12];
        float py = sm[1]*bp[0] + sm[5]*bp[1] + sm[9]*bp[2]  + sm[13];
        float pz = sm[2]*bp[0] + sm[6]*bp[1] + sm[10]*bp[2] + sm[14];
        mesh->vertices[v].position[0] = px + off[0];
        mesh->vertices[v].position[1] = py + off[1];
        mesh->vertices[v].position[2] = pz + off[2];

        float nx = sm[0]*bn[0] + sm[4]*bn[1] + sm[8]*bn[2];
        float ny = sm[1]*bn[0] + sm[5]*bn[1] + sm[9]*bn[2];
        float nz = sm[2]*bn[0] + sm[6]*bn[1] + sm[10]*bn[2];
        float nl = sqrtf(nx*nx + ny*ny + nz*nz);
        if (nl < 1e-6f) nl = 1.0f;
        mesh->vertices[v].normal[0] = nx / nl;
        mesh->vertices[v].normal[1] = ny / nl;
        mesh->vertices[v].normal[2] = nz / nl;
    }
    g3d_mesh_calculate_bounds(mesh);
    g3d_mesh_update_gpu(mesh);
}
#endif

/* Compute joint matrices from the current node TRS and skin all meshes. */
#ifdef __vita__
/* PS Vita: mover la malla en la CPU es caro (unas decimas de ms por cada mil vertices). Cada modelo la rehace un
   fotograma si y otro no; los huesos (y lo que cuelga de ellos) si se actualizan siempre. */
static int vita_saltar_piel(const G3DModel *model) {
    static struct { const G3DModel *m; unsigned char saltar; } t[64];
    static unsigned nuevos = 0;      /* los modelos se reparten: unos en los fotogramas pares y otros en los impares */
    unsigned h = ((unsigned)(uintptr_t)model >> 4) & 63;
    if (t[h].m != model) { t[h].m = model; t[h].saltar = (unsigned char)(nuevos++ & 1); }
    static unsigned char hecho[64];
    if (t[h].saltar && !hecho[h]) t[h].saltar = 0;
    hecho[h] = 1;
    int r = t[h].saltar;
    t[h].saltar = !r;
    return r;
}
#endif
/* ---- Skinning por GPU (por defecto en PC y consolas con Vulkan/GL; no en la Vita) ----
   La malla se sube una vez en su pose de reposo y el shader la deforma con model->joint_matrix: animar cuesta solo calcular
   los huesos. Se queda en la CPU si: G3D_GPU_SKIN=0, el modelo tiene mas de G3D_SKIN_MAX_BONES huesos, el renderer no tiene
   los shaders (con trazado de rayos, tambien su variante con rayos). La BLAS de esas mallas sale de g3d_skin_rt_positions. */
extern int g3d_renderer_gpu_skin_ok(void);
static int skin_gpu_ok(const G3DModel *model) {
#if defined(VITA) || defined(__vita__)
    (void)model;
    return 0;
#else
    static int env = -1;
    if (env < 0) { const char *e = getenv("G3D_GPU_SKIN"); env = e ? atoi(e) != 0 : 1; }
    if (!env || model->joint_count <= 0 || model->joint_count > G3D_SKIN_MAX_BONES) return 0;
    return g3d_renderer_gpu_skin_ok();
#endif
}

/* Trazado de rayos con la malla deformada en la GPU: la BLAS necesita las posiciones en la CPU. Solo posiciones (ni
   normales, ni caja, ni subida a la GPU), y libmod_3d_rt.c lo pide solo cuando va a reajustar la BLAS. */
void g3d_skin_rt_positions(G3DMesh *mesh) {
    const G3DModel *mo = (const G3DModel *)mesh->skin_model;
    if (!mo || !mesh->bind_pos || !mesh->vjoints || !mesh->vweights || !mesh->vertices || mo->joint_count <= 0) return;
    const Mat4 *JM = mo->joint_matrix;
    const int jc = mo->joint_count;
    const float o0 = mo->skin_offset[0], o1 = mo->skin_offset[1], o2 = mo->skin_offset[2];
    for (uint32_t v = 0; v < mesh->vertex_count; v++) {
        const uint16_t *jin = &mesh->vjoints[v * 4];
        const float *w = &mesh->vweights[v * 4];
        const float *bp = &mesh->bind_pos[v * 3];
        float *op = mesh->vertices[v].position;
        float ws = w[0] + w[1] + w[2] + w[3];
        if (ws < 1e-6f) { op[0] = bp[0] + o0; op[1] = bp[1] + o1; op[2] = bp[2] + o2; continue; }
        float x = 0.0f, y = 0.0f, z = 0.0f;
        for (int k = 0; k < 4; k++) {
            if (w[k] == 0.0f) continue;                    /* lo normal: uno o dos huesos por vertice */
            const float *m = JM[jin[k] < jc ? jin[k] : 0].m;
            x += w[k] * (m[0] * bp[0] + m[4] * bp[1] + m[8] * bp[2] + m[12]);
            y += w[k] * (m[1] * bp[0] + m[5] * bp[1] + m[9] * bp[2] + m[13]);
            z += w[k] * (m[2] * bp[0] + m[6] * bp[1] + m[10] * bp[2] + m[14]);
        }
        ws = 1.0f / ws;                                    /* como el shader: pesos normalizados */
        op[0] = x * ws + o0; op[1] = y * ws + o1; op[2] = z * ws + o2;
    }
}

/* Caja de la malla sin tocar vertices: cada hueso arrastra sus vertices a una distancia fija de su origen (la de la pose de
   reposo, escalada por el hueso), asi que basta con los origenes de los huesos de este fotograma, cada uno con su radio. */
static void skin_gpu_bounds(G3DMesh *mesh, const G3DModel *model) {
    int jc = model->joint_count;
    if (!mesh->skin_jrad) {
        mesh->skin_jrad = (float *)malloc((size_t)jc * sizeof(float));
        if (!mesh->skin_jrad) return;
        Vec3 *jb = (Vec3 *)malloc((size_t)jc * sizeof(Vec3));   /* origen de cada hueso en la pose de reposo */
        if (!jb) { free(mesh->skin_jrad); mesh->skin_jrad = NULL; return; }
        for (int j = 0; j < jc; j++) {
            Mat4 b = mat4_inverse(model->inverse_bind[j]);
            jb[j] = vec3_make(b.m[12], b.m[13], b.m[14]);
            mesh->skin_jrad[j] = -1.0f;                            /* -1 = no mueve ningun vertice de esta malla */
        }
        for (uint32_t v = 0; v < mesh->vertex_count; v++) {
            const float *p = &mesh->bind_pos[v * 3];
            for (int k = 0; k < 4; k++) {
                int j = mesh->vjoints[v * 4 + k];
                if (j >= jc || mesh->vweights[v * 4 + k] <= 0.0f) continue;
                float dx = p[0] - jb[j].x, dy = p[1] - jb[j].y, dz = p[2] - jb[j].z;
                float d = sqrtf(dx * dx + dy * dy + dz * dz);
                if (d > mesh->skin_jrad[j]) mesh->skin_jrad[j] = d;
            }
        }
        free(jb);
    }
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    for (int j = 0; j < jc; j++) {
        float r = mesh->skin_jrad[j];
        if (r < 0.0f) continue;
        const float *m = model->joint_matrix[j].m;
        float s0 = m[0] * m[0] + m[1] * m[1] + m[2] * m[2], s1 = m[4] * m[4] + m[5] * m[5] + m[6] * m[6], s2 = m[8] * m[8] + m[9] * m[9] + m[10] * m[10];
        float s = s0 > s1 ? s0 : s1; if (s2 > s) s = s2;
        r = r * sqrtf(s) * 1.05f + 0.01f;
        /* origen del hueso en este fotograma = la matriz de piel aplicada a su origen en reposo; es la traslacion del nodo */
        const float *g = model->node_global[model->joint_node[j]].m;
        float c[3] = { g[12] + model->skin_offset[0], g[13] + model->skin_offset[1], g[14] + model->skin_offset[2] };
        for (int a = 0; a < 3; a++) {
            if (c[a] - r < mn[a]) mn[a] = c[a] - r;
            if (c[a] + r > mx[a]) mx[a] = c[a] + r;
        }
    }
    if (mn[0] > mx[0]) return;                                     /* ningun hueso con vertices: se queda la caja que tenia */
    for (int a = 0; a < 3; a++) { mesh->aabb_min[a] = mn[a]; mesh->aabb_max[a] = mx[a]; }
}

/* Mueve las mallas con piel del modelo: en la GPU (solo la caja) o en la CPU */
static void skin_meshes(G3DModel *model) {
    int gpu = skin_gpu_ok(model);
    for (uint32_t i = 0; i < model->mesh_count; i++) {
        G3DMesh *mesh = &model->meshes[i];
        if (!mesh->skinned || !mesh->bind_pos || !mesh->vjoints) continue;
        mesh->skin_model = model;
        if (gpu && mesh->bind_nrm && mesh->vweights) {
            mesh->skin_gpu = 1;
            skin_gpu_bounds(mesh, model);
            continue;
        }
        mesh->skin_gpu = 0;
        skin_mesh(mesh, model->joint_matrix, model->joint_count, model->skin_offset);
    }
}

static void apply_pose(G3DModel *model) {
    char *done = (char *)calloc(model->node_count, 1);
    if (!done)
        return;
    for (int n = 0; n < model->node_count; n++)
        node_world(model, n, done);
    free(done);

    for (int j = 0; j < model->joint_count; j++)
        model->joint_matrix[j] =
            mat4_multiply(model->node_global[model->joint_node[j]], model->inverse_bind[j]);

    /* GPU skinning: bone matrices are computed above; the vertex shader does the
       per-vertex work. Skip the expensive CPU skin + per-frame VBO re-upload. */
    if (model->gpu_skin)
        return;
#ifdef __vita__
    if (vita_saltar_piel(model)) return;
#endif
    skin_meshes(model);
}

void g3d_model_set_gpu_skin(G3DModel *model, int enable) {
    if (model) model->gpu_skin = enable ? 1 : 0;
}

void g3d_model_set_lock_root(G3DModel *model, int enable) {
    if (model)
        model->lock_root = enable ? 1 : 0;
}

/* Un modelo se puede animar si tiene nodos con su pose: lleve esqueleto (personajes) o no (puertas, aspas, toldos: solo
   animacion de nodos). Antes se exigia 'skinned' y los modelos sin esqueleto ignoraban animate/animate_blend/rest_pose, de modo
   que solo g3d_model_animate_all los movia (y todas las animaciones a la vez). apply_pose() ya tolera 0 articulaciones. */
static int model_animable(const G3DModel *model) {
    return model && model->node_count > 0 && model->node_cur_t && model->node_cur_r && model->node_cur_s &&
           model->node_base_t && model->node_global;
}

void g3d_model_rest_pose(G3DModel *model) {
    if (!model_animable(model))
        return;
    for (int n = 0; n < model->node_count; n++) {
        model->node_cur_t[n] = model->node_base_t[n];
        model->node_cur_r[n] = model->node_base_r[n];
        model->node_cur_s[n] = model->node_base_s[n];
    }
    apply_pose(model);
}

/* Sample one animation at `time` into the given local-TRS arrays (starting from
   the model's base pose for nodes the animation doesn't touch). */
static void sample_pose(G3DModel *model, int anim, float time, int loop,
                        Vec3 *T, Quat *R, Vec3 *S) {
    for (int n = 0; n < model->node_count; n++) {
        T[n] = model->node_base_t[n];
        R[n] = model->node_base_r[n];
        S[n] = model->node_base_s[n];
    }
    if (anim < 0 || anim >= model->animation_count)
        return;

    G3DAnimation *A = &model->animations[anim];
    float t = time;
    if (A->duration > 1e-6f) {
        if (loop)            t = fmodf(time, A->duration);
        else if (t > A->duration) t = A->duration;
    }
    if (t < 0.0f) t = 0.0f;

    for (int c = 0; c < A->channel_count; c++) {
        G3DAnimChannel *ch = &A->channels[c];
        if (ch->node < 0 || ch->node >= model->node_count)
            continue;
        float val[4];
        sample_channel(ch, t, val);
        if (ch->path == 0)      T[ch->node] = vec3_make(val[0], val[1], val[2]);
        else if (ch->path == 1) R[ch->node] = quat_make(val[0], val[1], val[2], val[3]);
        else if (ch->path == 2) S[ch->node] = vec3_make(val[0], val[1], val[2]);
    }
}

void g3d_model_animate(G3DModel *model, int anim, float time, int loop) {
    if (!model_animable(model))
        return;

    sample_pose(model, anim, time, loop,
                model->node_cur_t, model->node_cur_r, model->node_cur_s);

    /* Strip root motion: keep the skeleton root translation at its base so the
       character animates in place instead of wandering off-screen. */
    if (model->lock_root && model->root_node >= 0)
        model->node_cur_t[model->root_node] = model->node_base_t[model->root_node];

    apply_pose(model);
}

/* Play every animation of the model simultaneously and recompute node world
   transforms. Works with no skin (pure node TRS: awnings, fans, doors...) and
   also drives skinning when a skin is present. */
void g3d_model_animate_all(G3DModel *model, float time, int loop) {
    if (!model || model->node_count <= 0 || model->animation_count <= 0)
        return;

    /* Start from the base pose, then let each clip write its own channels. The
       clips in a scene like Bistro target disjoint nodes, so applying them in
       sequence composes them correctly. */
    for (int n = 0; n < model->node_count; n++) {
        model->node_cur_t[n] = model->node_base_t[n];
        model->node_cur_r[n] = model->node_base_r[n];
        model->node_cur_s[n] = model->node_base_s[n];
    }
    for (int a = 0; a < model->animation_count; a++) {
        G3DAnimation *A = &model->animations[a];
        float t = time;
        if (A->duration > 1e-6f) {
            if (loop)                 t = fmodf(time, A->duration);
            else if (t > A->duration) t = A->duration;
        }
        if (t < 0.0f) t = 0.0f;
        for (int c = 0; c < A->channel_count; c++) {
            G3DAnimChannel *ch = &A->channels[c];
            if (ch->node < 0 || ch->node >= model->node_count)
                continue;
            float val[4];
            sample_channel(ch, t, val);
            if (ch->path == 0)      model->node_cur_t[ch->node] = vec3_make(val[0], val[1], val[2]);
            else if (ch->path == 1) model->node_cur_r[ch->node] = quat_make(val[0], val[1], val[2], val[3]);
            else if (ch->path == 2) model->node_cur_s[ch->node] = vec3_make(val[0], val[1], val[2]);
        }
    }

    /* Node world transforms (used by node-animated submeshes at render time). */
    char *done = (char *)calloc(model->node_count, 1);
    if (!done) return;
    for (int n = 0; n < model->node_count; n++)
        node_world(model, n, done);
    free(done);

    /* If the model is also skinned, update joint matrices and skin the meshes. */
    if (model->skinned && model->joint_count > 0) {
        for (int j = 0; j < model->joint_count; j++)
            model->joint_matrix[j] =
                mat4_multiply(model->node_global[model->joint_node[j]], model->inverse_bind[j]);
        if (!model->gpu_skin
#ifdef __vita__
            && !vita_saltar_piel(model)
#endif
        )
            skin_meshes(model);
    }
}

/* ---- Capas de animacion: varias animaciones A LA VEZ, cada una con su propio tiempo ----
   g3d_model_animate solo reproduce una y devuelve el resto de nodos a su pose base, asi que no se puede tener un portal girando
   (bucle) y una puerta abriendose (una vez) en el mismo modelo. Con capas:
       g3d_model_pose_begin(m);                 // todos los nodos a su pose base
       g3d_model_pose_add(m, portales, t1, 1);  // cada llamada escribe SOLO los nodos de esa animacion
       g3d_model_pose_add(m, puerta, t2, 0);
       g3d_model_pose_apply(m);                 // calcula las transformaciones finales (y el esqueleto si lo hay)
   Si dos animaciones tocan el mismo nodo gana la ultima que se anade. */
void g3d_model_pose_begin(G3DModel *model) {
    if (!model_animable(model))
        return;
    for (int n = 0; n < model->node_count; n++) {
        model->node_cur_t[n] = model->node_base_t[n];
        model->node_cur_r[n] = model->node_base_r[n];
        model->node_cur_s[n] = model->node_base_s[n];
    }
}

void g3d_model_pose_add(G3DModel *model, int anim, float time, int loop) {
    if (!model_animable(model) || anim < 0 || anim >= model->animation_count)
        return;
    G3DAnimation *A = &model->animations[anim];
    float t = time;
    if (A->duration > 1e-6f) {
        if (loop)                 t = fmodf(time, A->duration);
        else if (t > A->duration) t = A->duration;
    }
    if (t < 0.0f) t = 0.0f;
    for (int c = 0; c < A->channel_count; c++) {
        G3DAnimChannel *ch = &A->channels[c];
        if (ch->node < 0 || ch->node >= model->node_count)
            continue;
        float val[4];
        sample_channel(ch, t, val);
        if (ch->path == 0)      model->node_cur_t[ch->node] = vec3_make(val[0], val[1], val[2]);
        else if (ch->path == 1) model->node_cur_r[ch->node] = quat_make(val[0], val[1], val[2], val[3]);
        else if (ch->path == 2) model->node_cur_s[ch->node] = vec3_make(val[0], val[1], val[2]);
    }
}

void g3d_model_pose_apply(G3DModel *model) {
    if (!model_animable(model))
        return;
    apply_pose(model);
}

/* Cross-fade two animations: weight 0 = a0 only, 1 = a1 only. Blends per node
   (lerp translation/scale, slerp rotation). Great for idle<->walk<->run. */
void g3d_model_animate_blend(G3DModel *model, int a0, float t0,
                             int a1, float t1, float weight, int loop) {
    if (!model_animable(model))
        return;
    if (weight <= 0.001f) { g3d_model_animate(model, a0, t0, loop); return; }
    if (weight >= 0.999f) { g3d_model_animate(model, a1, t1, loop); return; }

    int nc = model->node_count;
    Vec3 *Tb = (Vec3 *)malloc(sizeof(Vec3) * nc);
    Quat *Rb = (Quat *)malloc(sizeof(Quat) * nc);
    Vec3 *Sb = (Vec3 *)malloc(sizeof(Vec3) * nc);
    if (!Tb || !Rb || !Sb) { free(Tb); free(Rb); free(Sb); return; }

    /* pose A into node_cur, pose B into the temp arrays, then blend */
    sample_pose(model, a0, t0, loop, model->node_cur_t, model->node_cur_r, model->node_cur_s);
    sample_pose(model, a1, t1, loop, Tb, Rb, Sb);
    for (int n = 0; n < nc; n++) {
        model->node_cur_t[n] = vec3_lerp(model->node_cur_t[n], Tb[n], weight);
        model->node_cur_s[n] = vec3_lerp(model->node_cur_s[n], Sb[n], weight);
        model->node_cur_r[n] = quat_slerp(model->node_cur_r[n], Rb[n], weight);
    }
    free(Tb); free(Rb); free(Sb);

    if (model->lock_root && model->root_node >= 0)
        model->node_cur_t[model->root_node] = model->node_base_t[model->root_node];

    apply_pose(model);
}

/* ---- Piezas para el animador (libmod_3d_animator.c) ---- */
/* La pose de una animacion en un instante, sobre la pose base (los nodos que no toca la animacion quedan en reposo). */
void g3d_anim_sample(G3DModel *model, int anim, float time, int loop, Vec3 *T, Quat *R, Vec3 *S) {
    if (model_animable(model)) sample_pose(model, anim, time, loop, T, R, S);
}
/* Posicion local del nodo en la animacion (solo su canal de traslacion; la base si no lo tiene). Para el root motion. */
Vec3 g3d_anim_node_translation(G3DModel *model, int anim, int node, float time) {
    Vec3 r = (node >= 0 && node < model->node_count) ? model->node_base_t[node] : vec3_make(0, 0, 0);
    if (anim < 0 || anim >= model->animation_count) return r;
    G3DAnimation *A = &model->animations[anim];
    for (int c = 0; c < A->channel_count; c++) {
        G3DAnimChannel *ch = &A->channels[c];
        if (ch->node != node || ch->path != 0) continue;
        float v[4];
        sample_channel(ch, time, v);
        return vec3_make(v[0], v[1], v[2]);
    }
    return r;
}
/* node_global a partir de la pose de trabajo (node_cur_*), sin tocar la piel: para resolver IK antes de cerrar la pose. */
void g3d_anim_globals(G3DModel *model) {
    if (!model_animable(model)) return;
    char *done = (char *)calloc(model->node_count, 1);
    if (!done) return;
    for (int n = 0; n < model->node_count; n++) node_world(model, n, done);
    free(done);
}
/* Cierra la pose de trabajo: transformaciones, matrices de los huesos y piel (CPU o GPU). */
void g3d_anim_finish(G3DModel *model) {
    if (model_animable(model)) apply_pose(model);
}
