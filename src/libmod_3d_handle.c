/*
 * libmod_3d_handle.c - Registry of live objects (see libmod_3d_handle.h).
 *
 * An open addressing hash set keyed by address (value = type), plus a dense
 * list of the live models, used to accept meshes that are elements of a
 * model's mesh array (those arrays are allocated in one block and reallocated
 * while loading, so their elements are not registered one by one).
 */
#include "libmod_3d_handle.h"
#include "libmod_3d_log.h"
#include "g_rhi.h"
#include "libmod_3d_mesh.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOT_EMPTY ((uintptr_t)0)
#define SLOT_DEAD  ((uintptr_t)1)   /* removed: keeps the probe chain going */

typedef struct { uintptr_t key; int type; } Slot;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static Slot     *g_slots;
static size_t    g_cap;             /* power of two */
static size_t    g_used;            /* live + dead slots */
static size_t    g_live;
static G3DModel **g_models;
static size_t    g_model_count, g_model_cap;

static size_t hash_ptr(uintptr_t p) {
    uint64_t x = (uint64_t)p;
    x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33;
    return (size_t)x;
}

static Slot *find(uintptr_t key) {
    if (!g_cap) return NULL;
    size_t m = g_cap - 1, i = hash_ptr(key) & m;
    for (;;) {
        Slot *s = &g_slots[i];
        if (s->key == SLOT_EMPTY) return NULL;
        if (s->key == key) return s;
        i = (i + 1) & m;
    }
}

static int grow(void) {
    size_t ncap = g_cap ? g_cap * 2 : 1024;
    if (g_live * 4 < g_cap) ncap = g_cap;      /* mostly dead slots: rehash in place */
    Slot *ns = (Slot *)calloc(ncap, sizeof(Slot));
    if (!ns) return 0;
    for (size_t i = 0; i < g_cap; i++) {
        uintptr_t k = g_slots[i].key;
        if (k == SLOT_EMPTY || k == SLOT_DEAD) continue;
        size_t j = hash_ptr(k) & (ncap - 1);
        while (ns[j].key != SLOT_EMPTY) j = (j + 1) & (ncap - 1);
        ns[j] = g_slots[i];
    }
    free(g_slots);
    g_slots = ns; g_cap = ncap; g_used = g_live;
    return 1;
}

static void model_list_add(G3DModel *m) {
    if (g_model_count == g_model_cap) {
        size_t nc = g_model_cap ? g_model_cap * 2 : 64;
        G3DModel **n = (G3DModel **)realloc(g_models, nc * sizeof(*n));
        if (!n) return;                         /* its meshes just will not validate */
        g_models = n; g_model_cap = nc;
    }
    g_models[g_model_count++] = m;
}

static void model_list_del(const G3DModel *m) {
    for (size_t i = 0; i < g_model_count; i++)
        if (g_models[i] == m) { g_models[i] = g_models[--g_model_count]; return; }
}

void g3d_handle_add(int type, const void *p) {
    if (!p || type <= G3D_HT_NONE || type >= G3D_HT_COUNT) return;
    uintptr_t key = (uintptr_t)p;
    pthread_mutex_lock(&g_lock);
    Slot *s = find(key);
    if (s) {                                    /* same address again (re-registered) */
        if (s->type == G3D_HT_G3DModel && type != G3D_HT_G3DModel) model_list_del((const G3DModel *)p);
        if (s->type != G3D_HT_G3DModel && type == G3D_HT_G3DModel) model_list_add((G3DModel *)p);
        s->type = type;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if ((g_used + 1) * 4 >= g_cap * 3 && !grow()) { pthread_mutex_unlock(&g_lock); return; }
    size_t m = g_cap - 1, i = hash_ptr(key) & m;
    while (g_slots[i].key != SLOT_EMPTY && g_slots[i].key != SLOT_DEAD) i = (i + 1) & m;
    if (g_slots[i].key == SLOT_EMPTY) g_used++;
    g_slots[i].key = key; g_slots[i].type = type;
    g_live++;
    if (type == G3D_HT_G3DModel) model_list_add((G3DModel *)p);
    pthread_mutex_unlock(&g_lock);
}

void g3d_handle_del(const void *p) {
    if (!p) return;
    pthread_mutex_lock(&g_lock);
    Slot *s = find((uintptr_t)p);
    if (s) {
        if (s->type == G3D_HT_G3DModel) model_list_del((const G3DModel *)p);
        s->key = SLOT_DEAD; s->type = 0;
        g_live--;
    }
    pthread_mutex_unlock(&g_lock);
}

static int valid_locked(int type, const void *p) {
    Slot *s = find((uintptr_t)p);
    if (s) return s->type == type;
    if (type != G3D_HT_G3DMesh) return 0;
    /* element of the mesh array of a live model */
    uintptr_t a = (uintptr_t)p;
    for (size_t i = 0; i < g_model_count; i++) {
        const G3DModel *m = g_models[i];
        if (!m->meshes || !m->mesh_count) continue;
        uintptr_t b = (uintptr_t)m->meshes, e = b + (uintptr_t)m->mesh_count * sizeof(G3DMesh);
        if (a >= b && a < e && (a - b) % sizeof(G3DMesh) == 0) return 1;
    }
    return 0;
}

int g3d_handle_valid(int type, const void *p) {
    if (!p) return 0;
    pthread_mutex_lock(&g_lock);
    int ok = valid_locked(type, p);
    pthread_mutex_unlock(&g_lock);
    return ok;
}

static const char *type_name(int type) {
    switch (type) {
    case G3D_HT_G3DModel:       return "model";
    case G3D_HT_G3DMesh:        return "mesh";
    case G3D_HT_G3DTexture:     return "texture";
    case G3D_HT_G3DCamera:      return "camera";
    case G3D_HT_G3DLvl:         return "level";
    case G3D_HT_G3DPaintCanvas: return "paint canvas";
    }
    return "object";
}

/* Name for the message: the C function without the "_bgd" of the wrapper (g3d_model_mesh_bgd -> g3d_model_mesh).
   It is not always the program's name (G3D_LOAD_GLTF is g3d_model_load_gltf), but it is never a made-up one. */
static void program_name(const char *fn, char *out, size_t n) {
    size_t k = 0;
    if (!strncmp(fn, "g3dn_", 5)) {             /* typed function of native C (bgd3/gen_native.py) */
        if (n > 4) { memcpy(out, "g3d_", 4); k = 4; }
        fn += 5;
    }
    const char *end = strstr(fn, "_bgd");
    size_t len = end ? (size_t)(end - fn) : strlen(fn);
    if (k + len >= n) len = n - 1 - k;
    memcpy(out + k, fn, len);
    out[k + len] = 0;
}

void *g3d_handle_get(int type, int64_t value, const char *fn) {
    if (value == 0 || value == -1) return NULL; /* "none" and the -1 of a failed load (tagged pointers are < 0) */
    void *p = (void *)(intptr_t)value;
    if (g3d_handle_valid(type, p)) return p;
    char name[96];
    program_name(fn ? fn : "?", name, sizeof name);
    g3d_raise(G3D_ERR_INVALID_HANDLE, "%s: %lld is not a valid %s (already freed, or not a %s)",
              name, (long long)value, type_name(type), type_name(type));
    return NULL;
}

/* ---------------------------------------------------------------- errors */

/* bgc_rt_error_raise: bgdcore/rterror.h, included by libmod_3d_handle.h in BennuGD3 */

static char g_last_error[256];
static int  g_strict;

const char *g3d_last_error(void) { return g_last_error; }
void g3d_set_strict(int on) { g_strict = on ? 1 : 0; }
int  g3d_strict(void) { return g_strict; }

void g3d_raise(int code, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_error, sizeof g_last_error, fmt, ap);
    va_end(ap);
#ifdef __BGD3__
    bgc_rt_error_raise(code, g_last_error);
#else
    /* BennuGD2 has no module errors: say it on stderr, each message once */
    (void)code;
    static char seen[16][96];
    static int nseen;
    for (int i = 0; i < nseen; i++) if (!strncmp(seen[i], g_last_error, sizeof seen[i] - 1)) return;
    if (nseen >= 16) return;                    /* enough said */
    strncpy(seen[nseen], g_last_error, sizeof seen[nseen] - 1); nseen++;
    if (g3d_log_on(G3D_LOG_ERROR)) fprintf(stderr, "G3D error: %s\n", g_last_error);
#endif
}

void g3d_load_failed(const char *fn, const char *path) {
    char name[96];
    program_name(fn ? fn : "?", name, sizeof name);
    if (g_strict) {
        g3d_raise(G3D_ERR_LOAD, "%s: cannot load '%s'", name, path ? path : "");
    } else {
        snprintf(g_last_error, sizeof g_last_error, "%s: cannot load '%s'", name, path ? path : "");
    }
}

/* ---------------------------------------------------------------- log */

static int g_log_level = -1;

static int parse_level(const char *e) {
    static const char *names[] = { "off", "error", "warn", "info", "debug" };
    if (e[0] >= '0' && e[0] <= '9') { int n = atoi(e); return n < 0 ? 0 : n > G3D_LOG_DEBUG ? G3D_LOG_DEBUG : n; }
    for (int i = 0; i <= G3D_LOG_DEBUG; i++) if (!strncmp(e, names[i], strlen(names[i]))) return i;
    return G3D_LOG_WARN;
}

int g3d_log_level(void) {
    if (g_log_level < 0) {
        const char *e = getenv("G3D_LOG");
        g_log_level = (e && *e) ? parse_level(e) : G3D_LOG_WARN;
    }
    return g_log_level;
}

int g3d_set_log_level(int level) {
    int old = g3d_log_level();
    g_log_level = level < 0 ? 0 : level > G3D_LOG_DEBUG ? G3D_LOG_DEBUG : level;
    rhi_set_log_level(g_log_level);                 /* the RHI under the engine says as much */
    return old;
}

static pthread_mutex_t g_log_mx = PTHREAD_MUTEX_INITIALIZER;

void g3d_log(int level, const char *fmt, ...) {
    if (level == G3D_LOG_ERROR) {                   /* errors are kept for G3D_ERROR() even when not shown */
        char msg[sizeof g_last_error];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(msg, sizeof msg, fmt, ap);
        va_end(ap);
        pthread_mutex_lock(&g_log_mx);
        memcpy(g_last_error, msg, sizeof msg);
        pthread_mutex_unlock(&g_log_mx);
    }
    if (!g3d_log_on(level)) return;
    static const char *prefix[] = { "", "G3D error: ", "G3D warning: ", "G3D: ", "G3D: " };
    FILE *out = level <= G3D_LOG_WARN ? stderr : stdout;
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    size_t n = strlen(line);
    while (n && line[n - 1] == '\n') line[--n] = 0;  /* the old messages carried their own newline */
    fprintf(out, "%s%s\n", prefix[level], line);
}

void g3d_out_of_memory(unsigned long bytes, const char *file, int line) {
    g3d_log(G3D_LOG_ERROR, "out of memory (%lu bytes) at %s:%d", bytes, file, line);
    if (!g3d_log_on(G3D_LOG_ERROR)) fprintf(stderr, "G3D error: out of memory (%lu bytes) at %s:%d\n", bytes, file, line);
    abort();
}
