/*
 * g_rhi.h - capa de abstraccion del renderizado (RHI) de BennuGD2: la usan el 2D (libbggfx, con Vulkan) y libmod_3d
 *
 * Diseno a nivel de Vulkan/Metal, NO un espejo de la maquina de estados de GL: recursos inmutables y
 * comandos explicitos. El backend GL (libmod_3d_rhi_gl.c) lo implementa por debajo; un backend Vulkan
 * (PS5) lo implementara con los mismos tipos. Ver RHI_PLAN.md.
 *
 * Estado: fase 1 (backend GL sin cambio visible). Cubierto hasta ahora: buffers y geometrias (mesh.c), texturas 2D (texture.c, DDS de gltf.c).
 * Pendiente: texturas 3D/array/cubo, targets, shaders/pipelines, targets, pasadas, compute.
 */
#ifndef __G_RHI_H
#define __G_RHI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { RHI_BACKEND_GL = 0, RHI_BACKEND_VULKAN = 1 } rhi_backend_id;

/* ---- Buffers ---- */
typedef struct rhi_buffer rhi_buffer;
typedef enum { RHI_BUFFER_VERTEX = 0, RHI_BUFFER_INDEX, RHI_BUFFER_UNIFORM, RHI_BUFFER_STORAGE } rhi_buffer_kind;
typedef enum { RHI_USAGE_STATIC = 0, RHI_USAGE_DYNAMIC, RHI_USAGE_STREAM } rhi_usage;

/* ---- Geometria: un buffer de vertices con su layout (+ indices opcionales) ---- */
typedef struct rhi_geometry rhi_geometry;
typedef enum { RHI_ATTR_FLOAT = 0, RHI_ATTR_UBYTE, RHI_ATTR_USHORT, RHI_ATTR_UINT } rhi_attr_type;
typedef struct {
    uint8_t location;      /* layout(location = N) del shader */
    uint8_t components;    /* 1..4 */
    uint8_t type;          /* rhi_attr_type */
    uint8_t normalized;
    uint32_t offset;       /* bytes desde el inicio del vertice */
} rhi_vertex_attr;
#define RHI_MAX_VERTEX_ATTRS 8
#define RHI_MAX_VERTEX_BUFFERS 4
typedef struct {
    uint32_t stride;
    int attr_count;
    rhi_vertex_attr attrs[RHI_MAX_VERTEX_ATTRS];
    uint8_t per_instance;  /* 1 = los atributos avanzan una vez por instancia (divisor 1), no por vertice */
} rhi_vertex_layout;
typedef enum { RHI_INDEX_NONE = 0, RHI_INDEX_U16, RHI_INDEX_U32 } rhi_index_type;
typedef enum { RHI_TOPO_TRIANGLES = 0, RHI_TOPO_LINES, RHI_TOPO_POINTS, RHI_TOPO_TRIANGLE_STRIP,
               RHI_TOPO_PATCH3, RHI_TOPO_PATCH4 /* teselacion: parches de 3 o 4 puntos de control */ } rhi_topology;

/* ---- Texturas 2D ----
   El estado de muestreo viaja en el descriptor (en Vulkan sera un VkSampler cacheado por descriptor; en GL son los
   parametros de la textura). Los niveles se suben uno a uno (cadena propia) o se generan desde el 0. */
typedef struct rhi_texture rhi_texture;
typedef enum { RHI_FMT_RGBA8 = 0, RHI_FMT_BC1, RHI_FMT_BC2, RHI_FMT_BC3, RHI_FMT_BC5, RHI_FMT_BC7,
               RHI_FMT_RG8, RHI_FMT_R8, RHI_FMT_RGBA16F, RHI_FMT_D32F,
               RHI_FMT_R16F, RHI_FMT_R32F, RHI_FMT_RG16F, RHI_FMT_RGB16F, RHI_FMT_RGBA32F,
               RHI_FMT_R32UI /* entero sin signo: imagenes de computo con operaciones atomicas; se muestrea con usampler2D y filtro NEAREST */ } rhi_format;   /* los ultimos, solo como destino de render */
/* ---- Estado de pipeline y pasadas ----
   Todo el estado fijo de un draw viaja en una estructura (en Vulkan sera parte del pipeline, cacheado por valor). Inicializada
   a ceros equivale al estado por omision de GL: sin prueba de profundidad, escritura de profundidad y color activas, sin mezcla,
   sin cull, relleno solido, sin scissor. */
typedef enum { RHI_DEPTH_LESS = 0, RHI_DEPTH_LEQUAL, RHI_DEPTH_ALWAYS } rhi_depth_func;
typedef enum { RHI_CULL_NONE = 0, RHI_CULL_BACK, RHI_CULL_FRONT } rhi_cull;
typedef enum { RHI_BLEND_NONE = 0,
               RHI_BLEND_ALPHA,        /* SRC_ALPHA, 1-SRC_ALPHA */
               RHI_BLEND_ADD,          /* SRC_ALPHA, 1 */
               RHI_BLEND_PREMUL,       /* 1, 1-SRC_ALPHA */
               RHI_BLEND_ONE_ONE,      /* 1, 1 */
               RHI_BLEND_ONE_SRCALPHA, /* 1, SRC_ALPHA */
               RHI_BLEND_CUSTOM        /* factores y operaciones separados de color y alfa: campos bf[] y bop[] */ } rhi_blend;
typedef enum { RHI_BF_ZERO = 0, RHI_BF_ONE, RHI_BF_SRC_COLOR, RHI_BF_ONE_MINUS_SRC_COLOR, RHI_BF_SRC_ALPHA, RHI_BF_ONE_MINUS_SRC_ALPHA,
               RHI_BF_DST_ALPHA, RHI_BF_ONE_MINUS_DST_ALPHA, RHI_BF_DST_COLOR, RHI_BF_ONE_MINUS_DST_COLOR, RHI_BF_SRC_ALPHA_SATURATE } rhi_blend_factor;
typedef enum { RHI_BOP_ADD = 0, RHI_BOP_SUBTRACT, RHI_BOP_REVERSE_SUBTRACT, RHI_BOP_MIN, RHI_BOP_MAX } rhi_blend_op;
typedef struct {
    uint8_t depth_test;
    uint8_t depth_write_off;     /* 1 = no escribe profundidad */
    uint8_t depth_func;          /* rhi_depth_func */
    uint8_t cull;                /* rhi_cull */
    uint8_t front_cw;            /* 1 = las caras frontales son las de sentido horario (camara con y invertida) */
    uint8_t blend;               /* rhi_blend */
    uint8_t bf[4];               /* RHI_BLEND_CUSTOM: factores src_rgb, dst_rgb, src_alpha, dst_alpha (rhi_blend_factor) */
    uint8_t bop[2];              /* RHI_BLEND_CUSTOM: operacion rgb y alfa (rhi_blend_op) */
    uint8_t color_write_off;     /* 1 = no escribe color (pasada de profundidad) */
    uint8_t wireframe;
    uint8_t scissor;             /* 1 = usa scissor_rect {x, y, w, h} */
    float bias_factor, bias_units;   /* desplazamiento de profundidad (polygon offset); 0,0 = ninguno */
    int scissor_rect[4];
} rhi_state;
typedef enum { RHI_ACCESS_READ = 0, RHI_ACCESS_WRITE, RHI_ACCESS_READ_WRITE } rhi_access;
typedef enum { RHI_FILTER_NEAREST = 0, RHI_FILTER_LINEAR } rhi_filter;
typedef enum { RHI_MIP_NONE = 0, RHI_MIP_LINEAR } rhi_mip_mode;      /* RHI_MIP_LINEAR = trilineal */
typedef enum { RHI_WRAP_REPEAT = 0, RHI_WRAP_CLAMP, RHI_WRAP_BORDER_WHITE } rhi_wrap;   /* BORDER_WHITE: fuera de la textura lee 1.0 (sombras) */
typedef struct {
    rhi_filter min_filter, mag_filter;
    rhi_mip_mode mip_mode;
    rhi_wrap wrap_u, wrap_v;
} rhi_sampler_desc;
typedef struct {
    rhi_format format;
    uint32_t width, height;
    uint32_t mip_levels;      /* niveles que tendra la textura; 0 = cadena completa (se genera) */
    rhi_sampler_desc sampler;
    /* Texturas de datos (formatos float): se reservan enteras (todos los niveles) al crearlas. */
    uint32_t layers;          /* > 1: array 2D de `layers` capas */
    uint8_t cube;             /* 1: cubemap (6 caras cuadradas width x width) */
    uint8_t storage;          /* 1: se escribe desde compute como imagen (rhi_texture_bind_image) */
} rhi_texture_desc;

/* ---- Destinos de render (targets) ----
   Un target es una textura de color (que luego se muestrea) mas, opcionalmente, un buffer de profundidad propio que no se
   muestrea. El target es dueno de ambos. En Vulkan sera una pasada de dibujo dinamica (dynamic rendering). */
typedef struct rhi_target rhi_target;
typedef struct {
    uint32_t width, height;
    rhi_format color_format;     /* RGBA8, RG8, R8, RG16F, RGBA16F, o D32F = solo profundidad muestreable (sombras) */
    uint8_t has_depth;           /* 1 = profundidad D24 propia */
    rhi_sampler_desc sampler;    /* como se muestrea el color despues */
    uint8_t depth_sampled;       /* 1 = esa profundidad es una textura muestreable (SSAO, nubes); implica has_depth */
} rhi_target_desc;
#define RHI_CLEAR_COLOR 1
#define RHI_CLEAR_DEPTH 2

/* ---- Programas de shader ----
   Fuente GLSL (backend GL). El backend Vulkan compilara el mismo GLSL a SPIR-V en tiempo de compilacion y resolvera por
   reflexion los uniformes sueltos `rhi_uniform_*(nombre)` a un bloque de uniformes que sube antes de cada draw: asi los
   ~1.900 usos actuales no cambian de forma. Un programa de compute lleva solo `compute`. */
typedef struct rhi_program rhi_program;
uint64_t rhi_shader_hash(const char *src);   /* FNV-1a 64: clave del SPIR-V precompilado */
typedef struct {
    const char *vertex, *tess_control, *tess_eval, *fragment, *compute;
} rhi_program_desc;

/* ---- Tabla de operaciones de un backend ---- */
typedef struct {
    const char *name;
    rhi_buffer *(*buffer_create)(rhi_buffer_kind kind, rhi_usage usage, size_t size, const void *data);
    void (*buffer_update)(rhi_buffer *b, size_t offset, size_t size, const void *data);
    void (*buffer_destroy)(rhi_buffer *b);
    rhi_geometry *(*geometry_create)(const rhi_vertex_layout *layout, rhi_buffer *vertices, rhi_buffer *indices, rhi_index_type index_type);
    rhi_geometry *(*geometry_create_multi)(const rhi_vertex_layout *layouts, rhi_buffer *const *vbs, int n, rhi_buffer *indices, rhi_index_type index_type);
    void (*buffer_respecify)(rhi_buffer *b, size_t size, const void *data);
    void (*draw_indexed_instanced)(rhi_geometry *g, rhi_topology topo, uint32_t index_count, uint32_t first_index, uint32_t instance_count);
    void (*geometry_destroy)(rhi_geometry *g);
    void (*draw_indexed)(rhi_geometry *g, rhi_topology topo, uint32_t index_count, uint32_t first_index);
    void (*draw)(rhi_geometry *g, rhi_topology topo, uint32_t first_vertex, uint32_t vertex_count);
    void (*geometry_unbind)(void);
    rhi_texture *(*texture_create)(const rhi_texture_desc *d);
    void (*texture_upload_level)(rhi_texture *t, uint32_t level, uint32_t w, uint32_t h, const void *data, size_t size);
    void (*texture_generate_mips)(rhi_texture *t);
    void (*texture_bind)(rhi_texture *t, int unit);
    void (*texture_update)(rhi_texture *t, uint32_t level, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *data);
    void (*texture_bind_image)(rhi_texture *t, int unit, rhi_access access, uint32_t level, int layered);
    void (*texture_destroy)(rhi_texture *t);
    rhi_target *(*target_create)(const rhi_target_desc *d);
    void (*target_destroy)(rhi_target *t);
    void (*target_bind)(rhi_target *t);
    rhi_target *(*target_create_view)(void);
    void (*target_attach)(rhi_target *t, rhi_texture *tex, uint32_t level, uint32_t layer);
    void (*viewport)(int x, int y, int w, int h);
    void (*clear)(int flags, float r, float g, float b, float a);
    rhi_program *(*program_create)(const rhi_program_desc *d, char *error, size_t error_size);
    void (*program_destroy)(rhi_program *p);
    void (*program_use)(rhi_program *p);
    int (*program_uniform_location)(rhi_program *p, const char *name);
    void (*uniform_mat4)(rhi_program *p, const char *name, const float *m, int count);
    void (*uniform_mat3)(rhi_program *p, const char *name, const float *m);
    void (*uniform_f)(rhi_program *p, const char *name, int n, const float *v);
    void (*uniform_i)(rhi_program *p, const char *name, int v);
    void (*dispatch)(rhi_program *p, int gx, int gy, int gz);
    void (*image_barrier)(void);
    void (*uniform_v4)(rhi_program *p, const char *name, int count, const float *v);
    void (*uniform_u4)(rhi_program *p, const char *name, const uint32_t *v);
    rhi_texture *(*capture)(rhi_texture *prev, rhi_format fmt, int x, int y, int w, int h);
    void (*set_state)(const rhi_state *s, const rhi_state *prev);
    void (*read_viewport)(int v[4]);
    uint32_t (*texture_id)(const rhi_texture *t);
    uint32_t (*target_fbo)(const rhi_target *t);
    void (*bind_fbo)(uint32_t id);
    uint32_t (*current_fbo)(void);
    void (*bind_tex_id)(uint32_t id, int unit);
    uint32_t (*buffer_id)(const rhi_buffer *b);
    uint32_t (*geometry_vao)(const rhi_geometry *g);
    rhi_texture *(*target_color)(rhi_target *t);
    rhi_texture *(*target_depth)(rhi_target *t);
    void (*read_state)(rhi_state *out);      /* lee el estado real de la API (solo GL; en Vulkan no hace nada) */
    void (*texture_set_sampler)(rhi_texture *t, const rhi_sampler_desc *sd);
    int (*program_attrib_location)(rhi_program *p, const char *name);   /* entrada del shader de vertices por nombre; -1 = no esta */
} rhi_backend_ops;

/* Elige el backend (por omision GL). Hay que llamarlo antes de crear recursos. 0 = ok, -1 = no esta disponible. */
int rhi_select_backend(rhi_backend_id id);
const char *rhi_backend_name(void);
rhi_backend_id rhi_backend_current(void);
int rhi_backend_ready(void);                                   /* 0 = aun no hay backend (GL sin libmod_3d cargado) */
/* Los backends que no viven en libbggfx se registran al cargar su modulo (libmod_3d registra el de GL). */
void rhi_register_backend(rhi_backend_id id, const rhi_backend_ops *ops);

rhi_buffer *rhi_buffer_create(rhi_buffer_kind kind, rhi_usage usage, size_t size, const void *data);
void rhi_buffer_update(rhi_buffer *b, size_t offset, size_t size, const void *data);
void rhi_buffer_destroy(rhi_buffer *b);

rhi_geometry *rhi_geometry_create(const rhi_vertex_layout *layout, rhi_buffer *vertices, rhi_buffer *indices, rhi_index_type index_type);
/* Varios buffers de vertices (n <= RHI_MAX_VERTEX_BUFFERS): p. ej. la malla (por vertice) + matrices (por instancia). */
rhi_geometry *rhi_geometry_create_multi(const rhi_vertex_layout *layouts, rhi_buffer *const *vbs, int n, rhi_buffer *indices, rhi_index_type index_type);
/* Cambia el tamano y el contenido del buffer (en Vulkan sera un buffer nuevo; las geometrias que lo usan se actualizan solas). */
void rhi_buffer_respecify(rhi_buffer *b, size_t size, const void *data);
void rhi_draw_indexed_instanced(rhi_geometry *g, rhi_topology topo, uint32_t index_count, uint32_t first_index, uint32_t instance_count);
/* Atajo: geometria de solo floats entrelazados (attr 0..n-1 con comps[i] componentes), sin indices. Devuelve tambien el buffer. */
rhi_geometry *rhi_geometry_create_floats(rhi_usage usage, const void *data, size_t bytes, int n_attrs, const int *comps, rhi_buffer **vb_out);
/* Geometria sin atributos: los vertices los genera el shader con gl_VertexID (triangulo de pantalla, gotas...). */
rhi_geometry *rhi_geometry_create_empty(void);
void rhi_geometry_destroy(rhi_geometry *g);
void rhi_draw_indexed(rhi_geometry *g, rhi_topology topo, uint32_t index_count, uint32_t first_index);
void rhi_draw(rhi_geometry *g, rhi_topology topo, uint32_t first_vertex, uint32_t vertex_count);
/* Los draw dejan la geometria enlazada (varios draw seguidos no pagan un unbind cada uno); al terminar una tanda de draws se
   llama a esto. Equivale al glBindVertexArray(0) que cerraba cada bucle de dibujo. */
void rhi_geometry_unbind(void);

rhi_texture *rhi_texture_create(const rhi_texture_desc *d);
/* data: pixeles RGBA8 o bloques comprimidos; size = bytes del nivel (solo lo usan los formatos comprimidos) */
void rhi_texture_upload_level(rhi_texture *t, uint32_t level, uint32_t w, uint32_t h, const void *data, size_t size);
void rhi_texture_generate_mips(rhi_texture *t);
/* Sube una region de un nivel y una capa (o cara de cubo 0..5). data: floats (formatos float) o RGBA8; NULL = no sube nada. */
void rhi_texture_update(rhi_texture *t, uint32_t level, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *data);
/* Enlaza un nivel como imagen de compute en la unidad `unit`; layered = todas las capas del array. */
void rhi_texture_bind_image(rhi_texture *t, int unit, rhi_access access, uint32_t level, int layered);
/* Cambia el muestreo de una textura ya creada (el 2D de libbggfx cambia filtro/wrap de las imagenes en caliente). */
void rhi_texture_set_sampler(rhi_texture *t, const rhi_sampler_desc *sd);
void rhi_texture_bind(rhi_texture *t, int unit);   /* provisional: en Vulkan se enlazara por descriptor set */
void rhi_texture_destroy(rhi_texture *t);
/* Tamano en bytes de un nivel comprimido (bloques de 4x4) */
size_t rhi_format_level_size(rhi_format f, uint32_t w, uint32_t h);

rhi_target *rhi_target_create(const rhi_target_desc *d);      /* NULL si el framebuffer queda incompleto */
void rhi_target_destroy(rhi_target *t);
rhi_texture *rhi_target_depth(rhi_target *t);                 /* la profundidad muestreable (NULL si no se pidio) */
rhi_texture *rhi_target_color(rhi_target *t);                 /* la textura de color, para muestrearla */
void rhi_target_bind(rhi_target *t);
/* Target sin textura propia: se le engancha un nivel/cara de una textura existente (cubemap del IBL, capas de sombras...).
   rhi_target_attach deja el target activo. Destruir el target no destruye la textura. */
rhi_target *rhi_target_create_view(void);
void rhi_target_attach(rhi_target *t, rhi_texture *tex, uint32_t level, uint32_t layer);                          /* NULL = la pantalla (framebuffer por omision) */
void rhi_viewport(int x, int y, int w, int h);
void rhi_clear(int flags, float r, float g, float b, float a);


void rhi_set_state(const rhi_state *s);
/* Cambios de un solo campo, uno a uno como las llamadas GL que sustituyen (aplican siempre, sin comparar): permiten migrar el
   codigo antiguo mecanicamente. En Vulkan solo marcan el estado pendiente, que se hornea en el pipeline del siguiente draw. */
void rhi_set_depth_test(int on);
void rhi_set_depth_write(int on);
void rhi_set_depth_func(rhi_depth_func f);
void rhi_set_cull(rhi_cull c);
void rhi_set_front_cw(int cw);
void rhi_set_blend(rhi_blend b);
void rhi_set_blend_custom(rhi_blend_factor src_rgb, rhi_blend_factor dst_rgb, rhi_blend_factor src_a, rhi_blend_factor dst_a, rhi_blend_op op_rgb, rhi_blend_op op_a);
void rhi_set_color_write(int on);
void rhi_set_wireframe(int on);
void rhi_set_depth_bias(float factor, float units);
void rhi_set_scissor(int on, int x, int y, int w, int h);
void rhi_get_state(rhi_state *out);        /* el ultimo estado fijado (para guardar y restaurar) */
void rhi_get_viewport(int v[4]);           /* el ultimo viewport fijado (tras rhi_state_sync, el real) */
void rhi_state_sync(void);                 /* relee el estado real (GL) tras codigo ajeno: llamar al empezar un fotograma 3D */
void rhi_state_invalidate(void);           /* codigo ajeno (2D, SDL_gpu) toco el estado: el siguiente rhi_set_state lo aplica entero */
/* Una pasada: activa el target (NULL = pantalla), fija el viewport y limpia lo pedido. */
void rhi_begin_pass(rhi_target *t, int vx, int vy, int vw, int vh, int clear_flags, float r, float g, float b, float a);

/* Devuelve NULL y rellena `error` (texto del compilador/enlazador) si falla. */
rhi_program *rhi_program_create(const rhi_program_desc *d, char *error, size_t error_size);
void rhi_program_destroy(rhi_program *p);
void rhi_program_use(rhi_program *p);                 /* provisional: en Vulkan se enlazara con el pipeline */
int rhi_program_uniform_location(rhi_program *p, const char *name);   /* GL: ubicacion; Vulkan: >= 0 si el uniforme o sampler existe */
int rhi_program_attrib_location(rhi_program *p, const char *name);    /* ubicacion de una entrada del shader de vertices, -1 = no esta */
void rhi_uniform_mat4(rhi_program *p, const char *name, const float *m, int count);   /* count matrices 4x4 columna-mayor */
void rhi_uniform_mat3(rhi_program *p, const char *name, const float *m);              /* 9 floats */
void rhi_uniform_float(rhi_program *p, const char *name, float x);
void rhi_uniform_vec2(rhi_program *p, const char *name, float x, float y);
void rhi_uniform_vec3(rhi_program *p, const char *name, float x, float y, float z);
void rhi_uniform_vec4(rhi_program *p, const char *name, float x, float y, float z, float w);
void rhi_uniform_vec4_array(rhi_program *p, const char *name, int count, const float *v);   /* count vec4 seguidos */
void rhi_uniform_uvec4(rhi_program *p, const char *name, const uint32_t *v);                /* uvec4 */
void rhi_uniform_int(rhi_program *p, const char *name, int v);                        /* tambien samplers (unidad de textura) */
void rhi_dispatch(rhi_program *p, int gx, int gy, int gz);   /* compute: el programa ya esta en uso */
/* Copia el rectangulo (x,y,w,h) del target activo a una textura propia (la escena opaca para refraccion, o su profundidad con
   RHI_FMT_D32F). Pasa NULL la primera vez; devuelve la textura, que se reutiliza (y se reasigna si cambia tamano/formato).
   Formatos: RGBA8, RGBA16F o D32F. En Vulkan sera un vkCmdCopyImage entre pasadas. */
rhi_texture *rhi_capture(rhi_texture *prev, rhi_format fmt, int x, int y, int w, int h);
void rhi_image_barrier(void);                                /* escrituras de imagen de compute visibles para lecturas posteriores */
/* contadores de la cache de ubicaciones de uniformes (para el PERF del renderer) */
extern unsigned int rhi_uloc_gl_calls, rhi_uloc_full;

/* ---- Puente TRANSITORIO hacia el codigo que aun usa GL directamente ----
   Solo existen con el backend GL; desapareceran cuando los llamantes migren (ver RHI_PLAN.md). */
uint32_t rhi_gl_buffer_id(const rhi_buffer *b);
uint32_t rhi_gl_geometry_vao(const rhi_geometry *g);
uint32_t rhi_gl_texture_id(const rhi_texture *t);
void rhi_texture_bind_gl(uint32_t id, int unit);   /* transitorio: enlaza un id GL, por el RHI si lo conoce */
uint32_t rhi_gl_program_id(const rhi_program *p);
uint32_t rhi_gl_target_fbo(const rhi_target *t);   /* el renderer aun pasa FBOs GL crudos (fsr/smaa/mirror) */
void rhi_gl_target_bind_raw(uint32_t fbo);          /* equivale a glBindFramebuffer(GL_FRAMEBUFFER, fbo) */
uint32_t rhi_gl_target_current(void);               /* el FBO enlazado ahora */

extern const rhi_backend_ops rhi_gl_ops;
extern const rhi_backend_ops rhi_vk_ops;   /* solo si se compila con G3D_HAVE_VULKAN */
int rhi_vk_available(void);                 /* 0 = no hay cargador de Vulkan (libvulkan / vulkan-1.dll) en este equipo */
int rhi_vk_init(void *sdl_window);          /* SDL_Window creada con SDL_WINDOW_VULKAN; 0 = ok */
const char *rhi_vk_device_name(void);       /* la GPU elegida (tras rhi_vk_init) */
int rhi_vk_device_type(void);                /* VkPhysicalDeviceType del dispositivo elegido; -1 sin Vulkan */
int rhi_vk_has_compute(void);                /* compute con imagenes de almacenamiento */
int rhi_vk_has_tessellation(void);
int rhi_vk_max_texture_size(void);
void rhi_vk_set_vsync(int mode);       /* 1 = FIFO, 0 = sin esperar, -1 = adaptativa (como SDL_GL_SetSwapInterval) */
/* Trazado de rayos (Vulkan con VK_KHR_ray_query; ver vulkan/g_rhi_vk_rt.c). Los shaders lo usan con
   `uniform accelerationStructureEXT nombre;` + rayQueryEXT: el backend enlaza ahi la TLAS del fotograma. */
typedef struct rhi_blas rhi_blas;
int  rhi_vk_rt_supported(void);
rhi_blas *rhi_vk_blas_create(const float *pos, const float *uv, size_t stride, uint32_t nverts, const uint32_t *idx, uint32_t nidx, int dynamic);
void rhi_vk_blas_update(rhi_blas *b, const float *pos, size_t stride);   /* dinamica: posiciones nuevas, misma topologia */
void rhi_vk_blas_destroy(rhi_blas *b);
void rhi_vk_tlas_begin(void);
void rhi_vk_tlas_add(rhi_blas *b, const float *m16, uint32_t mask, int tex, uint32_t rgba, uint32_t flags, const float *emis3);   /* m16: 4x4 por columnas (Mat4); tex: rhi_vk_rt_texture_slot */
int  rhi_vk_rt_reflections(void);                                      /* hay tabla de instancias/texturas para los reflejos (set 2) */
int  rhi_vk_rt_texture_slot(rhi_texture *t);                           /* hueco de la textura en esa tabla (-1 si no cabe o no es 2D) */
void rhi_vk_tlas_build(void);                                          /* graba la TLAS (fuera de las pasadas) */
int  rhi_vk_rt_stats(int *blas_built, int *refits);                    /* instancias de la ultima TLAS; pone a 0 los contadores */
void rhi_vk_resize(void);                     /* la ventana cambio de tamano: la swapchain se rehace al empezar el siguiente fotograma */
int rhi_vk_screen_flip_h(void);             /* alto de la pantalla si el destino actual es ella (su origen de gl_FragCoord es arriba), si no 0 */
void rhi_vk_begin_frame(void);
void rhi_vk_screen_size(int *w, int *h);
int rhi_vk_read_pixels(rhi_texture *t, int x, int y, int w, int h, void *dst);   /* RGBA8, filas de arriba abajo; t NULL = la pantalla */
void rhi_vk_present(void);
void rhi_vk_shutdown(void);
/* Anfitrion con su propio Vulkan (BennuGD3 y su sdl-gpu): el 3D usa su dispositivo y pinta en una imagen propia RGBA8 que el
   anfitrion dibuja; rhi_vk_present la envia a su cola y la deja en VK_IMAGE_LAYOUT_GENERAL (no presenta). Los punteros son
   los objetos de Vulkan (VkInstance, VkPhysicalDevice, VkDevice, VkQueue, PFN_vkGetInstanceProcAddr, VkDeviceCreateInfo *). */
int  rhi_vk_host_device_request(void *instance, void *physical, void *get_instance_proc_addr, uint32_t api_version, void *device_create_info);
int  rhi_vk_init_host(void *instance, void *physical, void *device, void *queue, uint32_t queue_family, void *get_instance_proc_addr, int w, int h);
void rhi_vk_host_resize(int w, int h);
int  rhi_vk_host_screen(uint64_t *image, uint64_t *view, int *w, int *h);   /* la imagen de la pantalla del 3D; 0 = ok */
int  rhi_vk_is_host(void);
/* Acceso nativo, para bibliotecas que graban sus propias ordenes de Vulkan (reescaladores de terceros). Punteros = objetos de Vulkan. */
typedef struct { void *instance, *physical, *device, *queue; uint32_t queue_family; void *get_instance_proc_addr, *get_device_proc_addr;
                 int upscaler_exts; /* 1 = el dispositivo se creo con las extensiones que piden los reescaladores (DLSS) */ } rhi_vk_native_info;
int   rhi_vk_native(rhi_vk_native_info *out);                     /* 0 = ok */
int   rhi_vk_texture_native(rhi_texture *t, uint64_t *image, uint64_t *view, uint32_t *vk_format, uint32_t *w, uint32_t *h);
void *rhi_vk_external_begin(rhi_texture **read, int nread, rhi_texture **write, int nwrite);   /* VkCommandBuffer fuera de pasadas */
void  rhi_vk_external_end(void);

/* Console messages of the RHI, by level: 1 errors, 2 warnings (default), 3 info, 4 debug; 0 silent.
   The first call reads the G3D_LOG environment variable (0-4 or off, error, warn, info, debug). */
int   rhi_log_level(void);
int   rhi_set_log_level(int level);         /* returns the previous one */
void  rhi_log(int level, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

#ifdef __cplusplus
}
#endif
#endif
