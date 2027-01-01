/*
 * libmod_3d_handle.c - Registry of live objects (see libmod_3d_handle.h).
 *
 * A hash table keyed by address (value = type), with a list per bucket. The meshes that
 * are elements of a model's mesh array are registered when the program asks for
 * them (G3D_MODEL_MESH, G3D_MODEL_SUBMESH) and removed with the model.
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

/* A list per bucket, as the instances of bgdcore: a lookup only walks the objects with its own hash */
#define HASH_SIZE 1048576u          /* power of two: mask 0xFFFFF, 8 MB of heads (only the touched pages use RAM) */

typedef struct Node { uintptr_t key; int type; struct Node *next; } Node;

static char g_last_error[256];
static int  g_strict;
static int  g_check = 1;            /* G3D_SET_CHECK */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static Node *g_bucket[HASH_SIZE];

/* The hash of the instances of bgdcore: malloc gives addresses that are multiples of 16, so those 4 bits are dropped */
#define HASH_PTR(p)  ((size_t)((((uint64_t)(uintptr_t)(p)) >> 4) & (HASH_SIZE - 1)))

/* the link that points to the node of this address (to read it or unlink it), or to the NULL at the end of its list */
static inline Node **find(uintptr_t key) {
    Node **link = &g_bucket[HASH_PTR(key)];
    while (*link && (*link)->key != key) link = &(*link)->next;
    return link;
}

void g3d_handle_add(int type, const void *p) {
    if (!p || type <= G3D_HT_NONE || type >= G3D_HT_COUNT) return;
    uintptr_t key = (uintptr_t)p;
    pthread_mutex_lock(&g_lock);
    Node **link = find(key);
    if (*link) {                                /* same address again (re-registered) */
        (*link)->type = type;
    } else {
        Node *n = (Node *)malloc(sizeof(Node));
        Node **head = &g_bucket[HASH_PTR(key)];  /* new ones go first */
        if (n) { n->key = key; n->type = type; n->next = *head; *head = n; }
    }
    pthread_mutex_unlock(&g_lock);
}

void g3d_handle_del(const void *p) {
    if (!p) return;
    pthread_mutex_lock(&g_lock);
    Node **link = find((uintptr_t)p);
    Node *n = *link;
    if (n) { *link = n->next; free(n); }
    pthread_mutex_unlock(&g_lock);
}

int g3d_handle_valid(int type, const void *p) {
    if (!p) return 0;
    pthread_mutex_lock(&g_lock);
    Node *n = *find((uintptr_t)p);
    int ok = n && n->type == type;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

void g3d_handle_del_meshes(const void *model) {
    const G3DModel *m = (const G3DModel *)model;
    if (!m || !m->meshes) return;
    for (uint32_t i = 0; i < m->mesh_count; i++) g3d_handle_del(&m->meshes[i]);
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
    if (!g_check) return p;                       /* the program answers for its identifiers */
    if (g3d_handle_valid(type, p)) return p;
    char name[96];
    program_name(fn ? fn : "?", name, sizeof name);
    /* not an error of the program: the function just returns false. G3D_ERROR() tells why, and only a
       program that asked for it (G3D_SET_STRICT) gets it raised. */
    snprintf(g_last_error, sizeof g_last_error, "%s: %lld is not a valid %s (already freed, or not a %s)",
             name, (long long)value, type_name(type), type_name(type));
    if (g_strict) {
        char msg[sizeof g_last_error];
        memcpy(msg, g_last_error, sizeof msg);
        g3d_raise(G3D_ERR_INVALID_HANDLE, "%s", msg);
    }
    return NULL;
}

/* ---------------------------------------------------------------- errors */

/* bgc_rt_error_raise: bgdcore/rterror.h, included by libmod_3d_handle.h in BennuGD3 */

const char *g3d_last_error(void) { return g_last_error; }
void g3d_set_check(int on) { g_check = on ? 1 : 0; }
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
#ifdef __ANDROID__      /* stdout/stderr of an app go nowhere: to logcat (adb logcat -s g3d) */
    { extern int __android_log_print(int, const char *, const char *, ...); (void)out;
      __android_log_print(level <= G3D_LOG_ERROR ? 6 : level == G3D_LOG_WARN ? 5 : 4, "g3d", "%s%s", prefix[level], line); }
#else
    fprintf(out, "%s%s\n", prefix[level], line);
#endif
}

void g3d_out_of_memory(unsigned long bytes, const char *file, int line) {
    g3d_log(G3D_LOG_ERROR, "out of memory (%lu bytes) at %s:%d", bytes, file, line);
    if (!g3d_log_on(G3D_LOG_ERROR)) fprintf(stderr, "G3D error: out of memory (%lu bytes) at %s:%d\n", bytes, file, line);
    abort();
}
