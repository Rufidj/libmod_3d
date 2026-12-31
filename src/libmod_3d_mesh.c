/*
 * libmod_3d_mesh.c - Mesh Structures and GPU Buffer Management
 *
 * Manages vertex/index data and GPU buffer objects (VAO, VBO, EBO)
 */

#include "libmod_3d_mesh.h"
#include "libmod_3d_log.h"
#include "libmod_3d_handle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <math.h>
#include <SDL.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#else
#include "libmod_ray_vita_gl.h"
#endif

/* ============================================================================
   MESH CREATION
   ============================================================================
 */

G3DMesh *g3d_mesh_create(const char *name, G3DVertex *vertices,
                         uint32_t vertex_count, uint32_t *indices,
                         uint32_t index_count) {
    G3DMesh *mesh = (G3DMesh *)malloc(sizeof(G3DMesh));
    if (!mesh)
        return NULL;
    g3d_handle_add(G3D_HT_G3DMesh, mesh);

    memset(mesh, 0, sizeof(G3DMesh));

    mesh->id = 1;  /* TODO: Use proper mesh ID pool */
    strncpy(mesh->name, name, 63);
    mesh->name[63] = '\0';

    /* Copy vertex data */
    mesh->vertices = (G3DVertex *)malloc(vertex_count * sizeof(G3DVertex));
    if (!mesh->vertices) {
        g3d_handle_del(mesh);
        free(mesh);
        return NULL;
    }
    memcpy(mesh->vertices, vertices, vertex_count * sizeof(G3DVertex));
    mesh->vertex_count = vertex_count;

    /* Copy index data */
    mesh->indices = (uint32_t *)malloc(index_count * sizeof(uint32_t));
    if (!mesh->indices) {
        free(mesh->vertices);
        g3d_handle_del(mesh);
        free(mesh);
        return NULL;
    }
    memcpy(mesh->indices, indices, index_count * sizeof(uint32_t));
    mesh->index_count = index_count;

    /* Initialize material (will be set later) */
    mesh->material_id = -1;
    mesh->anim_node = -1;   /* static by default (not a node-animated submesh) */

    /* Calculate bounds */
    g3d_mesh_calculate_bounds(mesh);

    g3d_log(G3D_LOG_DEBUG, "Mesh created: %s (%u vertices, %u indices)\n", name,
           vertex_count, index_count);

    return mesh;
}

/* ============================================================================
   BOUNDS CALCULATION
   ============================================================================
 */

void g3d_mesh_calculate_bounds(G3DMesh *mesh) {
    if (!mesh || mesh->vertex_count == 0) {
        return;
    }

    /* Initialize bounds */
    mesh->aabb_min[0] = mesh->vertices[0].position[0];
    mesh->aabb_min[1] = mesh->vertices[0].position[1];
    mesh->aabb_min[2] = mesh->vertices[0].position[2];

    mesh->aabb_max[0] = mesh->vertices[0].position[0];
    mesh->aabb_max[1] = mesh->vertices[0].position[1];
    mesh->aabb_max[2] = mesh->vertices[0].position[2];

    /* Find min/max for each axis */
    for (uint32_t i = 1; i < mesh->vertex_count; i++) {
        for (int axis = 0; axis < 3; axis++) {
            float pos = mesh->vertices[i].position[axis];

            if (pos < mesh->aabb_min[axis])
                mesh->aabb_min[axis] = pos;
            if (pos > mesh->aabb_max[axis])
                mesh->aabb_max[axis] = pos;
        }
    }
}

/* ============================================================================
   GPU UPLOAD (VAO/VBO/EBO)
   ============================================================================
 */

#include <time.h>
static double g3d_mesh_prof_now(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}
#ifdef __vita__
/* ---- SECTORS: the whole geometry of a big map (thousands of 128 m chunks) does not fit in GPU memory. It stays in
   the program's memory (collision uses it) and each chunk is uploaded when the camera gets close and released when it
   has been far for a while. At most BUDGET new bytes per frame (what is right next to it always goes in): far things
   may appear late. */
#define VITA_RESIDENTES  4096
#define PRESUPUESTO      (384 * 1024)
static G3DMesh *g_res[VITA_RESIDENTES];
static int g_nres = 0, g_presupuesto = 0;
static unsigned int g_fotograma = 0;

static void sector_soltar(int i) {
    G3DMesh *m = g_res[i];
    rhi_geometry_destroy(m->rhi_geo); rhi_buffer_destroy(m->rhi_vb); rhi_buffer_destroy(m->rhi_ib);
    m->rhi_geo = NULL; m->rhi_vb = m->rhi_ib = NULL;
    m->vao = m->vbo = m->ebo = 0; m->gpu_uploaded = 0;
    g_res[i] = g_res[--g_nres];
}

void g3d_vita_sectores_fotograma(unsigned int fotograma) {
    g_fotograma = fotograma; g_presupuesto = PRESUPUESTO;
    if (fotograma % 20 == 0)
        for (int i = g_nres - 1; i >= 0; i--) if (fotograma - g_res[i]->ultimo_uso > 60) sector_soltar(i);
    if (fotograma % 300 == 0 && g_nres) g3d_log(G3D_LOG_DEBUG, "sectors in GPU memory: %d\n", g_nres);
}

int g3d_vita_sector_pedir(G3DMesh *m, int al_lado) {
    m->ultimo_uso = g_fotograma;
    if (m->gpu_uploaded) return 1;
    if ((!al_lado && g_presupuesto <= 0) || g_nres >= VITA_RESIDENTES) return 0;
    g_presupuesto -= (int)(m->vertex_count * sizeof(G3DVertex) + m->index_count * sizeof(uint32_t));
    g3d_mesh_upload_gpu(m);
    g_res[g_nres++] = m;
    return 1;
}
#endif

int g3d_mesh_upload_gpu(G3DMesh *mesh) {
    if (!mesh || mesh->gpu_uploaded)
        return 1;  /* Already uploaded */
    Uint32 up_t0 = SDL_GetTicks();
    double T[8]; int ti = 0; T[ti++] = g3d_mesh_prof_now();

#ifndef VITA
    /* Buffers and geometry through the RHI (the GL backend does the same as the former direct code) */
    {
        static const rhi_vertex_layout layout = { sizeof(G3DVertex), 3, {
            { 0, 3, RHI_ATTR_FLOAT, 0, offsetof(G3DVertex, position) },
            { 1, 3, RHI_ATTR_FLOAT, 0, offsetof(G3DVertex, normal) },
            { 2, 2, RHI_ATTR_FLOAT, 0, offsetof(G3DVertex, texcoord) } } };
        mesh->rhi_vb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, mesh->vertex_count * sizeof(G3DVertex), mesh->vertices);
        T[ti++] = g3d_mesh_prof_now();   /* 1: VBO */
        mesh->rhi_ib = rhi_buffer_create(RHI_BUFFER_INDEX, RHI_USAGE_STATIC, mesh->index_count * sizeof(uint32_t), mesh->indices);
        T[ti++] = g3d_mesh_prof_now();   /* 2: EBO */
        mesh->rhi_geo = rhi_geometry_create(&layout, mesh->rhi_vb, mesh->rhi_ib, RHI_INDEX_U32);
        T[ti++] = g3d_mesh_prof_now();   /* 3: geometria */
        mesh->vbo = rhi_gl_buffer_id(mesh->rhi_vb);        /* espejo transitorio */
        mesh->ebo = rhi_gl_buffer_id(mesh->rhi_ib);
        mesh->vao = rhi_gl_geometry_vao(mesh->rhi_geo);
    }
    { static int n = 0; if (n++ < 12) g3d_log(G3D_LOG_DEBUG, "PROF upload#%d v=%u i=%u: vbo=%.1f ebo=%.1f geometry=%.1f ms\n", n, mesh->vertex_count, mesh->index_count, T[1]-T[0], T[2]-T[1], T[3]-T[2]); }

    mesh->gpu_uploaded = 1;
    if (mesh->sector) return 1;             /* hundreds are uploaded while driving: not logged */

    g3d_log(G3D_LOG_DEBUG, "TIMING upload v=%u i=%u bytes=%u ms=%u\n", mesh->vertex_count, mesh->index_count,
           (unsigned)(mesh->vertex_count * sizeof(G3DVertex) + mesh->index_count * sizeof(uint32_t)),
           (unsigned)(SDL_GetTicks() - up_t0));
    g3d_log(G3D_LOG_DEBUG, "Mesh uploaded to GPU (VAO=%u, VBO=%u, EBO=%u)\n", mesh->vao,
           mesh->vbo, mesh->ebo);

    return 1;
#else
    mesh->gpu_uploaded = 1;
    return 1;
#endif
}

/* ============================================================================
   RENDERING
   ============================================================================
 */

void g3d_mesh_render(G3DMesh *mesh) {
    if (!mesh || !mesh->gpu_uploaded || mesh->index_count == 0)
        return;

#ifndef VITA
    rhi_draw_indexed(mesh->rhi_geo, RHI_TOPO_TRIANGLES, mesh->index_count, 0);
    rhi_geometry_unbind();
#endif
}

/* Re-upload vertex data to an already-uploaded mesh (after editing positions/
   normals on the CPU). g3d_mesh_upload_gpu would no-op once uploaded. */
void g3d_mesh_update_gpu(G3DMesh *mesh) {
    if (!mesh || !mesh->gpu_uploaded || !mesh->vertices)
        return;
#ifndef VITA
    rhi_buffer_update(mesh->rhi_vb, 0, mesh->vertex_count * sizeof(G3DVertex), mesh->vertices);
#endif
}

#ifndef VITA
/* GPU skinning: the mesh in its rest pose with bones and weights, interleaved in a single buffer of 64 bytes per vertex
   (position, normal, uv, bones, weights -> attributes 0, 1, 2, 7, 8; the same as skinned instances). Created the first
   time it is needed; skin_geo_pos is the same without normal or uv, for the shadow passes. NULL = not possible. */
static const rhi_vertex_layout LAY_SKIN_MESH = { 64, 5, {
    { 0, 3, RHI_ATTR_FLOAT, 0, 0 }, { 1, 3, RHI_ATTR_FLOAT, 0, 12 }, { 2, 2, RHI_ATTR_FLOAT, 0, 24 },
    { 7, 4, RHI_ATTR_FLOAT, 0, 32 }, { 8, 4, RHI_ATTR_FLOAT, 0, 48 } }, 0 };
static const rhi_vertex_layout LAY_SKIN_MESH_POS = { 64, 3, {
    { 0, 3, RHI_ATTR_FLOAT, 0, 0 }, { 7, 4, RHI_ATTR_FLOAT, 0, 32 }, { 8, 4, RHI_ATTR_FLOAT, 0, 48 } }, 0 };
rhi_geometry *g3d_mesh_skin_geometry(G3DMesh *m, int solo_pos) {
    if (!m || !m->skinned || !m->bind_pos || !m->bind_nrm || !m->vjoints || !m->vweights || !m->vertex_count) return NULL;
    if (!m->skin_vb) {
        if (!m->gpu_uploaded && !g3d_mesh_upload_gpu(m)) return NULL;   /* the index buffer is the mesh's */
        if (!m->rhi_ib) return NULL;
        uint32_t vc = m->vertex_count;
        float *buf = (float *)malloc((size_t)vc * 16 * sizeof(float));
        if (!buf) return NULL;
        for (uint32_t v = 0; v < vc; v++) {
            float *o = &buf[v * 16];
            o[0] = m->bind_pos[v * 3 + 0]; o[1] = m->bind_pos[v * 3 + 1]; o[2] = m->bind_pos[v * 3 + 2];
            o[3] = m->bind_nrm[v * 3 + 0]; o[4] = m->bind_nrm[v * 3 + 1]; o[5] = m->bind_nrm[v * 3 + 2];
            o[6] = m->vertices[v].texcoord[0]; o[7] = m->vertices[v].texcoord[1];
            for (int k = 0; k < 4; k++) { o[8 + k] = (float)m->vjoints[v * 4 + k]; o[12 + k] = m->vweights[v * 4 + k]; }
        }
        m->skin_vb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, (size_t)vc * 16 * sizeof(float), buf);
        free(buf);
        if (!m->skin_vb) return NULL;
        m->skin_geo = rhi_geometry_create(&LAY_SKIN_MESH, m->skin_vb, m->rhi_ib, RHI_INDEX_U32);
        m->skin_geo_pos = rhi_geometry_create(&LAY_SKIN_MESH_POS, m->skin_vb, m->rhi_ib, RHI_INDEX_U32);
    }
    return solo_pos ? m->skin_geo_pos : m->skin_geo;
}
#endif
#ifndef VITA
static const rhi_vertex_layout LAY_LM_MESH = { sizeof(G3DVertex), 3, {
    { 0, 3, RHI_ATTR_FLOAT, 0, offsetof(G3DVertex, position) },
    { 1, 3, RHI_ATTR_FLOAT, 0, offsetof(G3DVertex, normal) },
    { 2, 2, RHI_ATTR_FLOAT, 0, offsetof(G3DVertex, texcoord) } }, 0 };
static const rhi_vertex_layout LAY_LM_UV = { 8, 1, { { 3, 2, RHI_ATTR_FLOAT, 0, 0 } }, 0 };
rhi_geometry *g3d_mesh_lm_geometry(G3DMesh *m) {
    if (!m || !m->lm_uv || !m->lightmap || !m->vertex_count) return NULL;
    if (!m->lm_geo) {
        if (!m->gpu_uploaded && !g3d_mesh_upload_gpu(m)) return NULL;
        if (!m->rhi_vb || !m->rhi_ib) return NULL;
        if (!m->lm_vb) m->lm_vb = rhi_buffer_create(RHI_BUFFER_VERTEX, RHI_USAGE_STATIC, (size_t)m->vertex_count * 8, m->lm_uv);
        if (!m->lm_vb) return NULL;
        rhi_vertex_layout l[2] = { LAY_LM_MESH, LAY_LM_UV };
        rhi_buffer *v[2] = { m->rhi_vb, m->lm_vb };
        m->lm_geo = rhi_geometry_create_multi(l, v, 2, m->rhi_ib, RHI_INDEX_U32);
    }
    return m->lm_geo;
}
#else
rhi_geometry *g3d_mesh_lm_geometry(G3DMesh *m) { (void)m; return NULL; }
#endif

void g3d_mesh_update_indices_gpu(G3DMesh *mesh) {
    if (!mesh || !mesh->gpu_uploaded || !mesh->indices)
        return;
#ifndef VITA
    rhi_buffer_update(mesh->rhi_ib, 0, mesh->index_count * sizeof(uint32_t), mesh->indices);
#endif
}

/* ============================================================================
   LOD - MESH SIMPLIFICATION (vertex clustering)
   ============================================================================
   Overlay a uniform grid on the mesh AABB, collapse every vertex in a cell to
   one representative (the average), drop triangles that degenerate. Simple,
   deterministic, dependency-free; quality is fine for distant LOD. `grid` = the
   number of cells along the longest axis (smaller = more aggressive). Returns a
   new GPU-uploaded mesh, or NULL. */
G3DMesh *g3d_mesh_simplify(const G3DMesh *src, int grid) {
    if (!src || !src->vertices || src->vertex_count == 0 || src->index_count < 3)
        return NULL;
    if (grid < 2)  grid = 2;
    if (grid > 48) grid = 48;

    float mn[3], mx[3];
    for (int k = 0; k < 3; k++) { mn[k] = src->aabb_min[k]; mx[k] = src->aabb_max[k]; }
    float ext[3];
    float longest = 1e-6f;
    for (int k = 0; k < 3; k++) { ext[k] = mx[k] - mn[k]; if (ext[k] > longest) longest = ext[k]; }
    float cell = longest / (float)grid;
    if (cell < 1e-6f) cell = 1e-6f;

    int gx = (int)(ext[0] / cell) + 1;
    int gy = (int)(ext[1] / cell) + 1;
    int gz = (int)(ext[2] / cell) + 1;
    long ncells = (long)gx * gy * gz;

    int *cellmap = (int *)malloc(sizeof(int) * ncells);           /* cell -> new index */
    if (!cellmap) return NULL;
    for (long i = 0; i < ncells; i++) cellmap[i] = -1;

    uint32_t vc = src->vertex_count;
    uint32_t *remap = (uint32_t *)malloc(sizeof(uint32_t) * vc);   /* old vert -> new index */
    /* accumulators, at most vc new vertices */
    double *ax = (double *)calloc(vc, sizeof(double));
    double *ay = (double *)calloc(vc, sizeof(double));
    double *az = (double *)calloc(vc, sizeof(double));
    double *anx = (double *)calloc(vc, sizeof(double));
    double *any = (double *)calloc(vc, sizeof(double));
    double *anz = (double *)calloc(vc, sizeof(double));
    double *au = (double *)calloc(vc, sizeof(double));
    double *av = (double *)calloc(vc, sizeof(double));
    int *acnt = (int *)calloc(vc, sizeof(int));
    if (!remap || !ax || !ay || !az || !anx || !any || !anz || !au || !av || !acnt) {
        free(cellmap); free(remap); free(ax); free(ay); free(az);
        free(anx); free(any); free(anz); free(au); free(av); free(acnt); return NULL;
    }

    uint32_t newv = 0;
    for (uint32_t v = 0; v < vc; v++) {
        const G3DVertex *s = &src->vertices[v];
        int cx = (int)((s->position[0] - mn[0]) / cell); if (cx < 0) cx = 0; if (cx >= gx) cx = gx - 1;
        int cy = (int)((s->position[1] - mn[1]) / cell); if (cy < 0) cy = 0; if (cy >= gy) cy = gy - 1;
        int cz = (int)((s->position[2] - mn[2]) / cell); if (cz < 0) cz = 0; if (cz >= gz) cz = gz - 1;
        long ci = ((long)cz * gy + cy) * gx + cx;
        int ni = cellmap[ci];
        if (ni < 0) { ni = (int)newv++; cellmap[ci] = ni; }
        remap[v] = (uint32_t)ni;
        ax[ni] += s->position[0]; ay[ni] += s->position[1]; az[ni] += s->position[2];
        anx[ni] += s->normal[0]; any[ni] += s->normal[1]; anz[ni] += s->normal[2];
        au[ni] += s->texcoord[0]; av[ni] += s->texcoord[1];
        acnt[ni]++;
    }

    G3DVertex *nv = (G3DVertex *)malloc(sizeof(G3DVertex) * newv);
    for (uint32_t i = 0; i < newv; i++) {
        float inv = acnt[i] ? 1.0f / acnt[i] : 1.0f;
        nv[i].position[0] = (float)(ax[i] * inv); nv[i].position[1] = (float)(ay[i] * inv); nv[i].position[2] = (float)(az[i] * inv);
        float nx = (float)anx[i], ny = (float)any[i], nz = (float)anz[i];
        float nl = sqrtf(nx*nx + ny*ny + nz*nz); if (nl < 1e-6f) nl = 1.0f;
        nv[i].normal[0] = nx/nl; nv[i].normal[1] = ny/nl; nv[i].normal[2] = nz/nl;
        nv[i].texcoord[0] = (float)(au[i] * inv); nv[i].texcoord[1] = (float)(av[i] * inv);
    }

    uint32_t *ni_idx = (uint32_t *)malloc(sizeof(uint32_t) * src->index_count);
    uint32_t nic = 0;
    for (uint32_t i = 0; i + 2 < src->index_count; i += 3) {
        uint32_t a = remap[src->indices[i]], b = remap[src->indices[i+1]], c = remap[src->indices[i+2]];
        if (a != b && b != c && a != c) { ni_idx[nic++] = a; ni_idx[nic++] = b; ni_idx[nic++] = c; }
    }

    free(cellmap); free(remap);
    free(ax); free(ay); free(az); free(anx); free(any); free(anz); free(au); free(av); free(acnt);

    G3DMesh *out = NULL;
    if (newv > 0 && nic >= 3)
        out = g3d_mesh_create("lod", nv, newv, ni_idx, nic);
    free(nv); free(ni_idx);
    if (out) g3d_mesh_upload_gpu(out);
    return out;
}

/* Stochastic pruning (Cook, Halstead, Planck, Ryu 2007) for foliage: vertex clustering melts alpha-cut leaves into solid
   blobs (the shadow of a tree turned into a dark stain). Instead keep a random `keep` fraction of the leaves -- the
   connected islands of triangles -- whole, and grow each kept one by 1/sqrt(keep) about its centre, so the canopy
   covers the same area and stays dappled. Only for real foliage: with fewer than 48 islands (a barrel, a rock, a
   frond) it returns NULL and the caller clusters as always -- thinning a solid would punch holes in it.
   Deterministic for a given seed. */
static uint32_t prune_find(uint32_t *p, uint32_t x) { while (p[x] != x) { p[x] = p[p[x]]; x = p[x]; } return x; }
G3DMesh *g3d_mesh_prune(const G3DMesh *src, float keep, unsigned int seed) {
    if (!src || !src->vertices || !src->indices || src->vertex_count == 0 || src->index_count < 3) return NULL;
    if (keep >= 1.0f) keep = 1.0f;
    if (keep < 0.02f) keep = 0.02f;
    uint32_t vc = src->vertex_count, nt = src->index_count / 3;
    uint32_t *par = (uint32_t *)malloc(sizeof(uint32_t) * vc);
    uint32_t *comp = (uint32_t *)malloc(sizeof(uint32_t) * nt);
    if (!par || !comp) { free(par); free(comp); return NULL; }
    for (uint32_t v = 0; v < vc; v++) par[v] = v;
    for (uint32_t t = 0; t < nt; t++) {
        uint32_t a = prune_find(par, src->indices[t * 3]);
        for (int k = 1; k < 3; k++) { uint32_t b = prune_find(par, src->indices[t * 3 + k]); if (a != b) par[b] = a; }
    }
    uint32_t nroots = 0;
    for (uint32_t v = 0; v < vc; v++) if (par[v] == v) nroots++;
    if (nroots < 48) { free(par); free(comp); return NULL; }
    for (uint32_t t = 0; t < nt; t++) comp[t] = prune_find(par, src->indices[t * 3]);
    /* centre of each island (indexed by its root vertex) */
    uint32_t nc = vc;
    float *cen = (float *)calloc((size_t)nc * 4, sizeof(float));
    if (!cen) { free(par); free(comp); return NULL; }
    for (uint32_t t = 0; t < nt; t++) for (int k = 0; k < 3; k++) {
        const float *p = src->vertices[src->indices[t * 3 + k]].position;
        float *c = &cen[(size_t)comp[t] * 4];
        c[0] += p[0]; c[1] += p[1]; c[2] += p[2]; c[3] += 1.0f;
    }
    float grow = powf(keep, -0.42f);   /* a little under 1/sqrt: kept leaves overlap their neighbours less than the originals did, so full compensation read denser */
    G3DVertex *nv = (G3DVertex *)malloc(sizeof(G3DVertex) * (size_t)nt * 3);
    uint32_t *ni = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)nt * 3);
    uint32_t n = 0;
    if (nv && ni) for (uint32_t t = 0; t < nt; t++) {
        uint32_t h = comp[t] * 2654435761u ^ seed * 40503u;   /* same verdict for the whole island */
        h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
        if ((float)(h & 0xffffff) / 16777216.0f >= keep) continue;
        const float *c = &cen[(size_t)comp[t] * 4];
        float inv = c[3] > 0.0f ? 1.0f / c[3] : 1.0f;
        for (int k = 0; k < 3; k++) {
            G3DVertex v = src->vertices[src->indices[t * 3 + k]];
            for (int a = 0; a < 3; a++) v.position[a] = c[a] * inv + (v.position[a] - c[a] * inv) * grow;
            nv[n] = v; ni[n] = n; n++;
        }
    }
    free(par); free(comp); free(cen);
    G3DMesh *out = NULL;
    if (n >= 3) out = g3d_mesh_create("pruned", nv, n, ni, n);
    free(nv); free(ni);
    if (out) g3d_mesh_upload_gpu(out);
    return out;
}

/* Cached low-poly LOD, generated on first use. Returns the mesh itself if it is
   too small to bother simplifying, so callers can always use the result. */
G3DMesh *g3d_mesh_lod(G3DMesh *mesh) {
    if (!mesh) return NULL;
    if (mesh->lod) return (G3DMesh *)mesh->lod;
    G3DMesh *l = (mesh->vertex_count >= 48) ? g3d_mesh_simplify(mesh, 12) : NULL;
    if (l) { memcpy(l->emissive, mesh->emissive, sizeof(l->emissive)); memcpy(l->gloss, mesh->gloss, sizeof(l->gloss)); }
    mesh->lod = l ? l : mesh;   /* cache (self if not simplifiable) */
    return (G3DMesh *)mesh->lod;
}

/* ============================================================================
   CLEANUP
   ============================================================================
 */

void g3d_mesh_free(G3DMesh *mesh) {
    if (!mesh)
        return;
#ifdef __vita__
    {   extern void g3d_skin_terminar(void); g3d_skin_terminar(); }
    for (int i = g_nres - 1; i >= 0; i--) if (g_res[i] == mesh) sector_soltar(i);
#endif

    {   extern void g3d_rt_mesh_free(G3DMesh *m); g3d_rt_mesh_free(mesh); }   /* its BLAS, if it has one */
#ifndef VITA
    rhi_geometry_destroy(mesh->rhi_geo);
    rhi_buffer_destroy(mesh->rhi_vb);
    rhi_buffer_destroy(mesh->rhi_ib);
    mesh->rhi_geo = NULL; mesh->rhi_vb = mesh->rhi_ib = NULL; mesh->vao = mesh->vbo = mesh->ebo = 0;
    rhi_geometry_destroy(mesh->skin_geo);
    rhi_geometry_destroy(mesh->skin_geo_pos);
    rhi_buffer_destroy(mesh->skin_vb);
    mesh->skin_geo = mesh->skin_geo_pos = NULL; mesh->skin_vb = NULL;
    rhi_geometry_destroy(mesh->lm_geo);
    rhi_buffer_destroy(mesh->lm_vb);
    mesh->lm_geo = NULL; mesh->lm_vb = NULL;
#endif
    free(mesh->skin_jrad);
    free(mesh->lm_uv); mesh->lm_uv = NULL;

    if (mesh->vertices)
        free(mesh->vertices);
    if (mesh->indices)
        free(mesh->indices);
    free(mesh->bind_pos);
    free(mesh->bind_nrm);
    free(mesh->vjoints);
    free(mesh->vweights);
    free(mesh->terrain_holes);
    free(mesh->phys_pos);
    free(mesh->auto_l);

    g3d_handle_del(mesh);
    free(mesh);
}

/* Like g3d_mesh_free for a mesh that lives INSIDE an array (those of a model): releases its data, not the struct. */
void g3d_mesh_release(G3DMesh *mesh) {
    if (!mesh) return;
    G3DMesh *copia = (G3DMesh *)malloc(sizeof(G3DMesh));
    if (!copia) return;
    if (mesh->lod) { g3d_mesh_free((G3DMesh *)mesh->lod); mesh->lod = NULL; }
#ifdef __vita__
    for (int i = 0; i < g_nres; i++) if (g_res[i] == mesh) { sector_soltar(i); break; }
#endif
    *copia = *mesh;
    memset(mesh, 0, sizeof(*mesh));
    g3d_mesh_free(copia);
}

/* ============================================================================
   MODEL API
   ============================================================================
 */

G3DModel *g3d_model_create(const char *name, const char *filepath) {
    G3DModel *model = (G3DModel *)malloc(sizeof(G3DModel));
    if (!model)
        return NULL;
    g3d_handle_add(G3D_HT_G3DModel, model);

    memset(model, 0, sizeof(G3DModel));

    model->id = 1;  /* TODO: Use proper model ID pool */
    strncpy(model->name, name, 63);
    model->name[63] = '\0';

    if (filepath) {
        strncpy(model->filepath, filepath, 255);
        model->filepath[255] = '\0';
    }

    return model;
}

void g3d_model_add_mesh(G3DModel *model, G3DMesh *mesh) {
    if (!model || !mesh)
        return;

    /* Allocate or realloc mesh array */
    g3d_handle_del_meshes(model);   /* the array may move */
    G3DMesh *new_meshes =
        (G3DMesh *)realloc(model->meshes,
                           (model->mesh_count + 1) * sizeof(G3DMesh));
    if (!new_meshes)
        return;

    model->meshes = new_meshes;
    model->meshes[model->mesh_count] = *mesh;
    model->mesh_count++;
}

void g3d_model_calculate_bounds(G3DModel *model) {
    if (!model || model->mesh_count == 0)
        return;

    /* Initialize from first mesh */
    G3DMesh *first_mesh = &model->meshes[0];
    model->aabb_min[0] = first_mesh->aabb_min[0];
    model->aabb_min[1] = first_mesh->aabb_min[1];
    model->aabb_min[2] = first_mesh->aabb_min[2];

    model->aabb_max[0] = first_mesh->aabb_max[0];
    model->aabb_max[1] = first_mesh->aabb_max[1];
    model->aabb_max[2] = first_mesh->aabb_max[2];

    /* Expand to encompass all meshes */
    for (uint32_t i = 1; i < model->mesh_count; i++) {
        G3DMesh *mesh = &model->meshes[i];

        for (int axis = 0; axis < 3; axis++) {
            if (mesh->aabb_min[axis] < model->aabb_min[axis])
                model->aabb_min[axis] = mesh->aabb_min[axis];
            if (mesh->aabb_max[axis] > model->aabb_max[axis])
                model->aabb_max[axis] = mesh->aabb_max[axis];
        }
    }
}

void g3d_model_free(G3DModel *model) {
    if (!model)
        return;
    {   extern void g3d_animator_destroy_model(G3DModel *m); g3d_animator_destroy_model(model); }
    {   extern void g3d_wld_model_freed(void *m); g3d_wld_model_freed(model); }   /* the doors of a .wld */

    g3d_handle_del(model);
    g3d_handle_del_meshes(model);
    for (uint32_t i = 0; i < model->mesh_count; i++) {
        g3d_mesh_release(&model->meshes[i]);
    }

    if (model->meshes)
        free(model->meshes);
    if (model->spawn_lod) { g3d_mesh_free(model->spawn_lod); model->spawn_lod = NULL; }
    free(model->fire_pts); model->fire_pts = NULL; model->fire_n = 0;

    free(model);
}
