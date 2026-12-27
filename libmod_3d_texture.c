/*
 * libmod_3d_texture.c - Texture Loading and Management Implementation
 *
 * Loads textures via SDL2_image and manages GPU texture objects
 */

#include "libmod_3d_texture.h"
#include "libmod_3d_log.h"
#include "libmod_3d_mem.h"
#include "libmod_3d_handle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include "SDL2/SDL_image.h"
#else
#include "libmod_ray_vita_gl.h"
#endif

static int g_an_count;
static void auto_normal_forget(G3DTexture *t);

/* ============================================================================
   TEXTURE LOADING
   ============================================================================
 */

#ifndef VITA
/* Convert an SDL surface to a G3DTexture (RGBA), freeing the surface. Shared by
   the file loader and the in-memory loader (embedded FBX textures). */
static G3DTexture *surface_to_g3d(SDL_Surface *surface, const char *name) {
    if (!surface) return NULL;

    /* Una PNG con paleta (8 bits, "indexada") decodifica con BytesPerPixel=1,
       igual que una en escala de grises -- pero ese byte no es un nivel de
       gris, es el INDICE de un color en la paleta. Tratado como gris (lo que
       hace el resto de esta funcion para channels==1), una paleta con pocos
       colores (indices bajos, 0..40 por ejemplo) sale casi negra sea cual sea
       el color real que apunte cada indice. Se convierte a RGBA primero, que
       ya resuelve la paleta a colores de verdad, y el resto de la funcion
       trabaja igual que con cualquier PNG/JPG sin paleta. */
    if (surface->format->palette) {
        SDL_Surface *conv = SDL_ConvertSurfaceFormat(surface, SDL_PIXELFORMAT_ABGR8888, 0);
        SDL_FreeSurface(surface);
        if (!conv) return NULL;
        surface = conv;
    }

    G3DTexture *texture = (G3DTexture *)malloc(sizeof(G3DTexture));

    g3d_handle_add(G3D_HT_G3DTexture, texture);
    if (!texture) {
        SDL_FreeSurface(surface);
        return NULL;
    }

    memset(texture, 0, sizeof(G3DTexture));

    texture->id = 1;  /* TODO: Use proper texture ID pool */
    strncpy(texture->name, name ? name : "tex", 63);
    texture->name[63] = '\0';
    strncpy(texture->filepath, name ? name : "tex", 255);
    texture->filepath[255] = '\0';

    texture->width = surface->w;
    texture->height = surface->h;
    texture->channels = surface->format->BytesPerPixel;

    /* Copy pixel data (convert to RGBA if needed). Walk rows using surface->pitch,
       not width*BytesPerPixel -- SDL pads each row's pitch up to a 4-byte
       boundary (e.g. a 413px-wide RGB24 row is 1239 bytes but the pitch is
       1240), so a linear walk of surface->pixels drifts by that padding on
       every row and smears the channels together over the image. This only
       bites odd-sized 3-byte-per-pixel (JPEG) surfaces since 4-byte-per-pixel
       ones are always already aligned. */
    uint32_t pixel_count = texture->width * texture->height;
    int pitch = surface->pitch;

    if (texture->channels == 3) {
        /* RGB -> RGBA conversion */
        texture->channels = 4;
        texture->data_size = pixel_count * 4;
        texture->data = (uint8_t *)malloc(texture->data_size);

        uint8_t *dst = texture->data;

        for (uint32_t y = 0; y < texture->height; y++) {
            uint8_t *src = (uint8_t *)surface->pixels + (size_t)y * pitch;
            for (uint32_t x = 0; x < texture->width; x++) {
                dst[0] = src[0];  /* R */
                dst[1] = src[1];  /* G */
                dst[2] = src[2];  /* B */
                dst[3] = 255;     /* A */

                src += 3;
                dst += 4;
            }
        }
    } else if (texture->channels == 4) {
        /* RGBA copy, row by row (pitch may still exceed width*4 in principle) */
        texture->data_size = pixel_count * 4;
        texture->data = (uint8_t *)malloc(texture->data_size);

        for (uint32_t y = 0; y < texture->height; y++) {
            memcpy(texture->data + (size_t)y * texture->width * 4,
                   (uint8_t *)surface->pixels + (size_t)y * pitch,
                   (size_t)texture->width * 4);
        }
    } else if (texture->channels == 1) {
        /* Grayscale -> RGBA */
        texture->channels = 4;
        texture->data_size = pixel_count * 4;
        texture->data = (uint8_t *)malloc(texture->data_size);

        uint8_t *dst = texture->data;

        for (uint32_t y = 0; y < texture->height; y++) {
            uint8_t *src = (uint8_t *)surface->pixels + (size_t)y * pitch;
            for (uint32_t x = 0; x < texture->width; x++) {
                dst[0] = dst[1] = dst[2] = src[0];  /* Gray → RGB */
                dst[3] = 255;                        /* A */

                src += 1;
                dst += 4;
            }
        }
    } else {
        g3d_log(G3D_LOG_ERROR, "Unsupported texture format (channels=%d)\n",
                texture->channels);
        free(texture->data);
        g3d_handle_del(texture);
        free(texture);
        SDL_FreeSurface(surface);
        return NULL;
    }

    SDL_FreeSurface(surface);

    g3d_log(G3D_LOG_DEBUG, "Texture loaded: %dx%d, RGBA\n", texture->width,
           texture->height);

    return texture;
}
#endif

G3DTexture *g3d_texture_load_impl(const char *filepath) {
    if (!filepath) {
        g3d_log(G3D_LOG_ERROR, "No filepath provided for texture\n");
        return NULL;
    }
    g3d_log(G3D_LOG_DEBUG, "Loading texture: %s\n", filepath);
#ifndef VITA
    SDL_Surface *surface = IMG_Load(filepath);
    if (!surface) {
        g3d_log(G3D_LOG_ERROR, "Failed to load texture: %s\n", IMG_GetError());
        return NULL;
    }
    return surface_to_g3d(surface, filepath);
#else
    /* VITA: Stub */
    G3DTexture *texture = (G3DTexture *)malloc(sizeof(G3DTexture));
    g3d_handle_add(G3D_HT_G3DTexture, texture);
    memset(texture, 0, sizeof(G3DTexture));
    strncpy(texture->filepath, filepath, 255);
    return texture;
#endif
}

/* Load a texture from an in-memory encoded image (PNG/JPG/etc. bytes), e.g. a
   texture embedded inside an FBX. NULL on failure. */
G3DTexture *g3d_texture_load_mem(const char *name, const void *data, unsigned long size) {
#ifndef VITA
    if (!data || size == 0) return NULL;
    SDL_RWops *rw = SDL_RWFromConstMem(data, (int)size);
    if (!rw) return NULL;
    SDL_Surface *surface = IMG_Load_RW(rw, 1);   /* 1 = free the RWops */
    if (!surface) {
        g3d_log(G3D_LOG_ERROR, "embedded texture decode failed: %s\n", IMG_GetError());
        return NULL;
    }
    g3d_log(G3D_LOG_DEBUG, "embedded texture '%s' %dx%d\n", name ? name : "?", surface->w, surface->h);
    return surface_to_g3d(surface, name);
#else
    (void)name; (void)data; (void)size; return NULL;
#endif
}

G3DTexture *g3d_texture_create_from_data(const char *name, uint32_t width,
                                          uint32_t height, uint32_t channels,
                                          uint8_t *data) {
    G3DTexture *texture = (G3DTexture *)malloc(sizeof(G3DTexture));
    g3d_handle_add(G3D_HT_G3DTexture, texture);
    if (!texture)
        return NULL;

    memset(texture, 0, sizeof(G3DTexture));

    strncpy(texture->name, name, 63);
    texture->name[63] = '\0';

    texture->width = width;
    texture->height = height;
    texture->channels = channels;
    texture->data_size = width * height * channels;

    if (data) {
        texture->data = (uint8_t *)malloc(texture->data_size);
        if (!texture->data) {
            g3d_handle_del(texture);
            free(texture);
            return NULL;
        }
        memcpy(texture->data, data, texture->data_size);
    }

    return texture;
}

/* ============================================================================
   GPU UPLOAD
   ============================================================================
 */

#ifdef __vita__
static unsigned char g_vita_huecos[4096];
int g3d_vita_textura_con_huecos(unsigned int handle) { return g_vita_huecos[handle & 4095]; }
#endif
int g3d_texture_upload_gpu(G3DTexture *texture) {
    if (!texture || !texture->data)
        return 0;

    if (texture->gpu_uploaded)
        return 1;  /* Already uploaded */

#ifndef VITA
    /* Filtro trilineal con mipmaps: quita el aliasing de minificacion (el "ruido" de una textura detallada en bucle
       hacia el horizonte). */
    {
        rhi_texture_desc d = { RHI_FMT_RGBA8, texture->width, texture->height, 0,
                               { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, RHI_MIP_LINEAR, RHI_WRAP_REPEAT, RHI_WRAP_REPEAT } };
        texture->rhi = rhi_texture_create(&d);
        rhi_texture_upload_level(texture->rhi, 0, texture->width, texture->height, texture->data, 0);
        rhi_texture_generate_mips(texture->rhi);
        texture->gl_handle = rhi_gl_texture_id(texture->rhi);   /* espejo transitorio */
    }
#ifdef __vita__
    {   /* se apunta si la textura tiene huecos (alfa < 128) */
        size_t n = (size_t)texture->width * texture->height, k;
        for (k = 0; k < n && texture->data[k * 4 + 3] >= 128; k++) ;
        g_vita_huecos[texture->gl_handle & 4095] = k < n;
    }
#endif

    texture->gpu_uploaded = 1;

    g3d_log(G3D_LOG_DEBUG, "Texture uploaded to GPU (handle=%u)\n", texture->gl_handle);

    return 1;
#else
    texture->gpu_uploaded = 1;
    return 1;
#endif
}

/* ============================================================================
   DEFERRED UPLOAD (glTF): the CPU work of a mip chain (box filter) runs on
   worker threads; only the GL calls stay on the thread that owns the context.
   The driver's glGenerateMipmap is single-threaded and slow on PS5, so this
   path replaces it for batches of textures.
   ============================================================================
 */

#ifndef VITA
#define G3D_MIP_MAX_LEVELS 16
#define G3D_MIP_THREADS 4

typedef struct {
    G3DTexture *tex;
    uint32_t nlev;
    uint32_t lw[G3D_MIP_MAX_LEVELS], lh[G3D_MIP_MAX_LEVELS];
    uint8_t *lev[G3D_MIP_MAX_LEVELS];   /* lev[0] is tex->data (not owned) */
} PendingTex;

typedef struct { int start, step; } MipWorkArg;

static PendingTex *g_pending = NULL;
static int g_npending = 0, g_pending_cap = 0;

/* Box-filter the full chain into owned buffers. Pure CPU, thread-safe. */
static void build_mip_chain(PendingTex *p) {
    G3DTexture *t = p->tex;
    uint32_t w = t->width, h = t->height;
    const uint8_t *src = t->data;

    p->nlev = 1;
    p->lw[0] = w; p->lh[0] = h; p->lev[0] = t->data;

    while ((w > 1 || h > 1) && p->nlev < G3D_MIP_MAX_LEVELS) {
        uint32_t nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
        uint8_t *dst = (uint8_t *)malloc((size_t)nw * nh * 4);
        if (!dst) break;
        for (uint32_t y = 0; y < nh; y++) {
            uint32_t sy0 = y * 2, sy1 = sy0 + 1 < h ? sy0 + 1 : h - 1;
            for (uint32_t x = 0; x < nw; x++) {
                uint32_t sx0 = x * 2, sx1 = sx0 + 1 < w ? sx0 + 1 : w - 1;
                const uint8_t *a = src + ((size_t)sy0 * w + sx0) * 4;
                const uint8_t *b = src + ((size_t)sy0 * w + sx1) * 4;
                const uint8_t *c = src + ((size_t)sy1 * w + sx0) * 4;
                const uint8_t *d = src + ((size_t)sy1 * w + sx1) * 4;
                uint8_t *o = dst + ((size_t)y * nw + x) * 4;
                for (int k = 0; k < 4; k++)
                    o[k] = (uint8_t)((a[k] + b[k] + c[k] + d[k] + 2) / 4);
            }
        }
        p->lev[p->nlev] = dst;
        p->lw[p->nlev] = nw; p->lh[p->nlev] = nh;
        p->nlev++;
        src = dst; w = nw; h = nh;
    }
}

static int mip_worker(void *arg) {
    MipWorkArg *a = (MipWorkArg *)arg;
    for (int i = a->start; i < g_npending; i += a->step)
        build_mip_chain(&g_pending[i]);
    return 0;
}

/* GL side of one texture: all levels from the prepared chain. Main thread only. */
static void upload_prepared(PendingTex *p) {
    G3DTexture *t = p->tex;
    {
        rhi_texture_desc d = { RHI_FMT_RGBA8, p->lw[0], p->lh[0], p->nlev,
                               { RHI_FILTER_LINEAR, RHI_FILTER_LINEAR, p->nlev > 1 ? RHI_MIP_LINEAR : RHI_MIP_NONE, RHI_WRAP_REPEAT, RHI_WRAP_REPEAT } };
        t->rhi = rhi_texture_create(&d);
        for (uint32_t l = 0; l < p->nlev; l++)
            rhi_texture_upload_level(t->rhi, l, p->lw[l], p->lh[l], p->lev[l], 0);
        t->gl_handle = rhi_gl_texture_id(t->rhi);   /* espejo transitorio */
    }
    t->gpu_uploaded = 1;
    for (uint32_t l = 1; l < p->nlev; l++) free(p->lev[l]);
}
#endif

/* Queue a texture for the next g3d_texture_flush_pending(). Until then it has
   CPU data only (gl_handle == 0), so it must not be bound before the flush. */
void g3d_texture_defer_upload(G3DTexture *tex) {
    if (!tex || !tex->data || tex->gpu_uploaded) return;
#ifdef __vita__
    /* vitaGL solo reserva niveles de mipmap hasta que el lado MENOR llega a 1; subir la cadena completa a mano en una
       textura no cuadrada escribe fuera de la reserva y pisa otras texturas. Aqui los genera vitaGL. */
    g3d_texture_upload_gpu(tex);
    return;
#endif
#ifndef VITA
    if (g_npending == g_pending_cap) {
        int cap = g_pending_cap ? g_pending_cap * 2 : 256;
        PendingTex *n = (PendingTex *)realloc(g_pending, (size_t)cap * sizeof *n);
        if (!n) { g3d_texture_upload_gpu(tex); return; }
        g_pending = n; g_pending_cap = cap;
    }
    memset(&g_pending[g_npending], 0, sizeof g_pending[0]);
    g_pending[g_npending++].tex = tex;
#else
    g3d_texture_upload_gpu(tex);
#endif
}

/* Build every queued mip chain on worker threads, then upload on this thread. */
void g3d_texture_flush_pending(void) {
#ifndef VITA
    if (g_npending == 0) return;
    int nthreads = g_npending < G3D_MIP_THREADS ? g_npending : G3D_MIP_THREADS;
    SDL_Thread *th[G3D_MIP_THREADS] = {0};
    MipWorkArg arg[G3D_MIP_THREADS];
    for (int k = 0; k < nthreads; k++) {
        arg[k].start = k; arg[k].step = nthreads;
        th[k] = SDL_CreateThread(mip_worker, "g3d_mip", &arg[k]);
        if (!th[k]) mip_worker(&arg[k]);   /* no thread: do it here */
    }
    for (int k = 0; k < nthreads; k++)
        if (th[k]) SDL_WaitThread(th[k], NULL);
    for (int i = 0; i < g_npending; i++)
        upload_prepared(&g_pending[i]);
#endif
    g_npending = 0;
}

void g3d_texture_bind(G3DTexture *texture, int texture_unit) {
    if (!texture || !texture->gpu_uploaded)
        return;

#ifndef VITA
    if (texture->rhi) { rhi_texture_bind(texture->rhi, texture_unit); return; }
    glActiveTexture(GL_TEXTURE0 + texture_unit);      /* handle GL puesto a mano por otro modulo */
    glBindTexture(GL_TEXTURE_2D, texture->gl_handle);
#endif
}

void g3d_texture_free(G3DTexture *texture) {
    if (!texture)
        return;
    if (g_an_count) auto_normal_forget(texture);

#ifndef VITA
    if (texture->rhi) {
        rhi_texture_destroy(texture->rhi);
        texture->rhi = NULL;
    } else if (texture->gl_handle) {
        glDeleteTextures(1, &texture->gl_handle);
    }
#endif

    if (texture->data) {
        free(texture->data);
    }

    g3d_handle_del(texture);
    free(texture);
}

/* ============================================================================
   NORMAL MAPS AUTOMATICOS (relieve sacado de la textura de color)
   ============================================================================
   Muchos modelos (todos los de KartsJuego, por ejemplo) solo traen la textura de
   color: sin normal map el shader ilumina cada cara como un plano perfecto y el
   asfalto, la piedra o los ladrillos se ven pintados. Aqui se fabrica uno: la
   luminancia hace de altura (lo claro sobresale, lo oscuro -juntas, grietas- se
   hunde), se suaviza 3x3 para no convertir el ruido de la foto en granulado y se
   deriva con Sobel. La altura se normaliza por el contraste de la textura, asi
   una textura apagada y otra muy contrastada dan un relieve parecido.
   Las texturas lisas (un color, degradados suaves) no reciben normal map.
   Fuerza global: g3d_texture_auto_normal_set() / variable G3D_AUTO_NORMAL
   (0 = desactivado). Se aplica al CARGAR, no a lo ya cargado. */

#ifdef __vita__
static float g_auto_normal = 0.0f;     /* poca memoria: apagado salvo que se pida */
#else
static float g_auto_normal = 1.0f;
#endif
static int g_auto_normal_env = 0;

typedef struct { G3DTexture *alb, *nrm; } AutoNormalEntry;
static AutoNormalEntry *g_an = NULL;
static int g_an_count = 0;
static int g_an_cap = 0;

void g3d_texture_auto_normal_set(float strength) {
    g_auto_normal_env = 1;              /* el script manda sobre la variable de entorno */
    g_auto_normal = strength < 0.0f ? 0.0f : strength;
}

float g3d_texture_auto_normal_get(void) {
    if (!g_auto_normal_env) {
        g_auto_normal_env = 1;
        const char *e = getenv("G3D_AUTO_NORMAL");
        if (e && *e) { g_auto_normal = (float)atof(e); if (g_auto_normal < 0.0f) g_auto_normal = 0.0f; }
    }
    return g_auto_normal;
}

static void auto_normal_remember(G3DTexture *alb, G3DTexture *nrm) {
    if (g_an_count == g_an_cap) {
        int cap = g_an_cap ? g_an_cap * 2 : 64;
        AutoNormalEntry *n = (AutoNormalEntry *)realloc(g_an, (size_t)cap * sizeof *n);
        if (!n) return;
        g_an = n; g_an_cap = cap;
    }
    g_an[g_an_count].alb = alb; g_an[g_an_count].nrm = nrm; g_an_count++;
}

/* Al liberar una textura de color se libera tambien su normal map generado (y se
   olvida la pareja: otra textura podria reutilizar la misma direccion). */
static void auto_normal_forget(G3DTexture *t) {
    for (int i = 0; i < g_an_count; i++) {
        if (g_an[i].alb != t && g_an[i].nrm != t) continue;
        G3DTexture *nrm = (g_an[i].alb == t) ? g_an[i].nrm : NULL;
        g_an[i] = g_an[--g_an_count];
        if (nrm) g3d_texture_free(nrm);
        return;
    }
}

G3DTexture *g3d_texture_auto_normal(G3DTexture *alb) {
    float strength = g3d_texture_auto_normal_get();
    if (!alb || strength <= 0.0f) return NULL;
    for (int i = 0; i < g_an_count; i++)
        if (g_an[i].alb == alb) return g_an[i].nrm;     /* NULL tambien se recuerda: textura lisa */

    G3DTexture *out = NULL;
    uint32_t w = alb->width, h = alb->height;
    /* solo RGBA sin comprimir (una DDS trae bloques BCn, no pixeles) y de un tamano con detalle */
    if (alb->data && alb->channels == 4 && w >= 32 && h >= 32 && alb->data_size == (size_t)w * h * 4) {
        size_t n = (size_t)w * h;
        float *lum = (float *)malloc(n * sizeof(float));
        float *hgt = (float *)malloc(n * sizeof(float));
        if (lum && hgt) {
            double sum = 0.0, sum2 = 0.0;
            const uint8_t *p = alb->data;
            for (size_t i = 0; i < n; i++, p += 4) {
                float l = (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) * (1.0f / 255.0f);
                lum[i] = l; sum += l; sum2 += (double)l * l;
            }
            double mean = sum / n, var = sum2 / n - mean * mean;
            float sd = var > 0.0 ? (float)sqrt(var) : 0.0f;
            if (sd >= 0.012f) {                          /* por debajo: color liso, sin relieve que sacar */
                /* suavizado 3x3 con repeticion (las texturas se repiten en bucle) */
                for (uint32_t y = 0; y < h; y++) {
                    uint32_t ym = (y + h - 1) % h, yp = (y + 1) % h;
                    for (uint32_t x = 0; x < w; x++) {
                        uint32_t xm = (x + w - 1) % w, xp = (x + 1) % w;
                        float s = lum[ym*w+xm] + 2*lum[ym*w+x] + lum[ym*w+xp]
                                + 2*lum[y*w+xm] + 4*lum[y*w+x] + 2*lum[y*w+xp]
                                + lum[yp*w+xm] + 2*lum[yp*w+x] + lum[yp*w+xp];
                        hgt[y*w+x] = s * (1.0f / 16.0f);
                    }
                }
                /* altura en unidades de contraste; el tamano de la textura escala la
                   pendiente para que 512 y 2048 del mismo material den el mismo relieve */
                float res = (float)(w > h ? w : h) / 512.0f;
                if (res < 0.5f) res = 0.5f; else if (res > 4.0f) res = 4.0f;
                float k = strength * 0.45f * res / (sd < 0.04f ? 0.04f : sd);
                uint8_t *nd = (uint8_t *)malloc(n * 4);
                if (nd) {
                    for (uint32_t y = 0; y < h; y++) {
                        uint32_t ym = (y + h - 1) % h, yp = (y + 1) % h;
                        for (uint32_t x = 0; x < w; x++) {
                            uint32_t xm = (x + w - 1) % w, xp = (x + 1) % w;
                            /* Sobel: gx = dh/du (u crece hacia la derecha), gy = dh/dv (v crece
                               hacia abajo en la imagen, igual que el eje B del marco del shader) */
                            float gx = (hgt[ym*w+xp] + 2*hgt[y*w+xp] + hgt[yp*w+xp])
                                     - (hgt[ym*w+xm] + 2*hgt[y*w+xm] + hgt[yp*w+xm]);
                            float gy = (hgt[yp*w+xm] + 2*hgt[yp*w+x] + hgt[yp*w+xp])
                                     - (hgt[ym*w+xm] + 2*hgt[ym*w+x] + hgt[ym*w+xp]);
                            float nx = -gx * k * 0.125f, ny = -gy * k * 0.125f, nz = 1.0f;
                            float il = 1.0f / sqrtf(nx*nx + ny*ny + nz*nz);
                            uint8_t *o = nd + ((size_t)y * w + x) * 4;
                            o[0] = (uint8_t)((nx * il * 0.5f + 0.5f) * 255.0f + 0.5f);
                            o[1] = (uint8_t)((ny * il * 0.5f + 0.5f) * 255.0f + 0.5f);
                            o[2] = (uint8_t)((nz * il * 0.5f + 0.5f) * 255.0f + 0.5f);
                            o[3] = 255;
                        }
                    }
                    out = (G3DTexture *)calloc(1, sizeof(G3DTexture));
                    g3d_handle_add(G3D_HT_G3DTexture, out);
                    if (out) {
                        out->id = 1;
                        snprintf(out->name, sizeof(out->name), "auto_normal");
                        out->width = w; out->height = h; out->channels = 4;
                        out->data = nd; out->data_size = n * 4;
                        g3d_texture_defer_upload(out);
                    } else free(nd);
                }
            }
        }
        free(lum); free(hgt);
    }
    auto_normal_remember(alb, out);
    return out;
}

/* Altura aproximada para el relieve por paralaje (POM) sacada del brillo de la textura de color: lo oscuro (juntas,
   grietas) queda hondo y lo claro alto. Normalizada por el contraste de la textura y suavizada 3x3 (en bucle, las texturas
   se repiten). Se recuerda por textura; NULL si no hay pixeles RGBA o el color es liso. Va en .r (RGBA). */
typedef struct { G3DTexture *alb, *hgt; } AutoHeightEntry;
static AutoHeightEntry *g_ah = NULL; static int g_ah_count = 0, g_ah_cap = 0;
G3DTexture *g3d_texture_auto_height(G3DTexture *alb) {
    if (!alb) return NULL;
    for (int i = 0; i < g_ah_count; i++) if (g_ah[i].alb == alb) return g_ah[i].hgt;
    G3DTexture *out = NULL;
    uint32_t w = alb->width, h = alb->height;
    if (alb->data && alb->channels == 4 && w >= 32 && h >= 32 && alb->data_size == (size_t)w * h * 4) {
        size_t n = (size_t)w * h;
        float *lum = (float *)malloc(n * sizeof(float));
        uint8_t *hd = (uint8_t *)malloc(n * 4);
        if (lum && hd) {
            double sum = 0.0, sum2 = 0.0;
            const uint8_t *p = alb->data;
            for (size_t i = 0; i < n; i++, p += 4) {
                float l = (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) * (1.0f / 255.0f);
                lum[i] = l; sum += l; sum2 += (double)l * l;
            }
            double mean = sum / n, var = sum2 / n - mean * mean;
            float sd = var > 0.0 ? (float)sqrt(var) : 0.0f;
            if (sd >= 0.012f) {
                float k = 1.0f / (4.0f * sd);                 /* media +- 2 desviaciones -> 0..1 */
                for (uint32_t y = 0; y < h; y++) {
                    uint32_t ym = (y + h - 1) % h, yp = (y + 1) % h;
                    for (uint32_t x = 0; x < w; x++) {
                        uint32_t xm = (x + w - 1) % w, xp = (x + 1) % w;
                        float b = (lum[ym*w+xm] + 2*lum[ym*w+x] + lum[ym*w+xp] + 2*lum[y*w+xm] + 4*lum[y*w+x] + 2*lum[y*w+xp]
                                 + lum[yp*w+xm] + 2*lum[yp*w+x] + lum[yp*w+xp]) * (1.0f / 16.0f);
                        float v = 0.5f + ((float)(b - mean)) * k;
                        v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
                        uint8_t q = (uint8_t)(v * 255.0f + 0.5f), *o = hd + ((size_t)y * w + x) * 4;
                        o[0] = o[1] = o[2] = q; o[3] = 255;
                    }
                }
                out = (G3DTexture *)calloc(1, sizeof(G3DTexture));
                g3d_handle_add(G3D_HT_G3DTexture, out);
                if (out) {
                    out->id = 1; snprintf(out->name, sizeof(out->name), "auto_height");
                    out->width = w; out->height = h; out->channels = 4; out->data = hd; out->data_size = n * 4; hd = NULL;
                    g3d_texture_defer_upload(out);
                    g3d_texture_flush_pending();
                }
            }
        }
        free(lum); free(hd);
    }
    if (g_ah_count >= g_ah_cap) { g_ah_cap = g_ah_cap ? g_ah_cap * 2 : 32; g_ah = (AutoHeightEntry *)G3D_XREALLOC(g_ah, (size_t)g_ah_cap * sizeof(*g_ah)); }
    if (g_ah) { g_ah[g_ah_count].alb = alb; g_ah[g_ah_count].hgt = out; g_ah_count++; }
    return out;
}

/* ============================================================================
   DEFAULT TEXTURES
   ============================================================================
 */

G3DTexture *g3d_texture_create_default_white(void) {
    /* Create 4x4 white texture */
    uint32_t size = 4;
    uint32_t pixel_count = size * size;
    uint8_t *data = (uint8_t *)malloc(pixel_count * 4);

    for (uint32_t i = 0; i < pixel_count; i++) {
        data[i * 4 + 0] = 255;  /* R */
        data[i * 4 + 1] = 255;  /* G */
        data[i * 4 + 2] = 255;  /* B */
        data[i * 4 + 3] = 255;  /* A */
    }

    G3DTexture *texture = g3d_texture_create_from_data("default_white", size,
                                                        size, 4, data);
    free(data);

    if (texture) {
        g3d_texture_upload_gpu(texture);
    }

    return texture;
}

G3DTexture *g3d_texture_create_default_normal(void) {
    /* Create 4x4 normal map (blue = up) */
    uint32_t size = 4;
    uint32_t pixel_count = size * size;
    uint8_t *data = (uint8_t *)malloc(pixel_count * 4);

    for (uint32_t i = 0; i < pixel_count; i++) {
        data[i * 4 + 0] = 128;  /* R (normal X) */
        data[i * 4 + 1] = 128;  /* G (normal Y) */
        data[i * 4 + 2] = 255;  /* B (normal Z, pointing up) */
        data[i * 4 + 3] = 255;  /* A */
    }

    G3DTexture *texture = g3d_texture_create_from_data("default_normal", size,
                                                        size, 4, data);
    free(data);

    if (texture) {
        g3d_texture_upload_gpu(texture);
    }

    return texture;
}
