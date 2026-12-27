/*
 * libmod_3d_fx.c - humo, llamas y chispas (ver libmod_3d_fx.h).
 */
unsigned int g3d_ticks(void);   /* reloj de los efectos (escala y pausa: g3d_set_time_scale) */
#include "libmod_3d_fx.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_math.h"
#include <SDL.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef VITA
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#define FX_MAX 6144
typedef struct { float x, y, z, vx, vy, vz, rx, ry, rz, age, life, s0, s1, alpha, stretch, seed; int kind, pal, alive; } FxP;
static FxP g_fx[FX_MAX];
static int g_fx_head = 0;
static int g_fx_act[FX_MAX], g_fx_nact = 0;      /* huecos con particula viva: no se recorren los 6144 en cada fotograma */
static unsigned int g_fx_seed = 987654321u;
static float fxr(void) { g_fx_seed = g_fx_seed * 1103515245u + 12345u; return (float)((g_fx_seed >> 8) & 0xFFFF) / 65535.0f; }

void g3d_fx_emit(int kind, int pal, float x, float y, float z, float vx, float vy, float vz,
                 float life, float size0, float size1, float alpha, float stretch, float rvx, float rvy, float rvz) {
    if (!g_fx[g_fx_head].alive) g_fx_act[g_fx_nact++] = g_fx_head;      /* si seguia viva ya esta en la lista */
    FxP *p = &g_fx[g_fx_head]; g_fx_head = (g_fx_head + 1) % FX_MAX;
    p->x = x; p->y = y; p->z = z; p->vx = vx; p->vy = vy; p->vz = vz;
    p->age = 0; p->life = life > 0.02f ? life : 0.02f; p->s0 = size0; p->s1 = size1; p->alpha = alpha; p->stretch = stretch;
    p->rx = rvx; p->ry = rvy; p->rz = rvz; p->seed = fxr(); p->kind = kind; p->pal = pal; p->alive = 1;
}
void g3d_fx_clear(void) { memset(g_fx, 0, sizeof(g_fx)); g_fx_head = 0; g_fx_nact = 0; }

#ifndef VITA
#define VF 11   /* floats por vertice: pos3 uv2 p4 a2 */
static G3DShaderProgram *g_fx_shader = NULL;
static rhi_geometry *g_fx_geo = NULL; static rhi_buffer *g_fx_rvb = NULL;
static float *g_fx_buf = NULL;

static const char *fx_vert =
    "#version 330 core\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUV; layout(location=2) in vec4 aP; layout(location=3) in vec2 aA;\n"
    "uniform mat4 uVP; out vec2 vUV; out vec4 vP; out vec2 vA;\n"
    "void main(){ vUV=aUV; vP=aP; vA=aA; gl_Position = uVP * vec4(aPos,1.0); }\n";

static const char *fx_frag =
    "#version 330 core\n"
    "in vec2 vUV; in vec4 vP; in vec2 vA; out vec4 F;\n"
    "float hash(vec2 p){ return fract(sin(dot(p, vec2(127.1,311.7))) * 43758.5453); }\n"
    "float vn(vec2 p){ vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);\n"
    "  return mix(mix(hash(i),hash(i+vec2(1,0)),f.x), mix(hash(i+vec2(0,1)),hash(i+vec2(1,1)),f.x), f.y); }\n"
    "float fbm(vec2 p){ float s=0.0,a=0.5; for(int i=0;i<4;i++){ s+=a*vn(p); p=p*2.03+vec2(1.7,9.2); a*=0.5; } return s; }\n"
    "void main(){\n"
    "  float age=vP.x, seed=vP.y; int kind=int(vP.z+0.5); int pal=int(vP.w+0.5);\n"
    "  float alpha=vA.x; float stretched=vA.y;\n"
    "  vec2 p = vUV*2.0-1.0;\n"
    "  if (kind==0) {\n"                                   /* ---- humo ---- */
    "    float r = length(p);\n"
    "    float n = fbm(p*1.7 + vec2(seed*17.0, seed*9.0 + age*1.2));\n"
    "    float a = smoothstep(1.0, 0.10, r + (n-0.5)*0.95);\n"
    "    vec3 base = (pal==1) ? vec3(0.12,0.115,0.12) : vec3(0.70,0.70,0.72);\n"
    "    vec3 col = base * (0.78 + 0.34*n) * (1.0 - 0.18*smoothstep(-0.6,0.9,p.y));\n"   /* mas oscuro abajo */
    "    F = vec4(col, a*alpha);\n"
    "  } else if (kind==3) {\n"                            /* ---- agua pulverizada ---- */
    "    float r = length(p);\n"
    "    float n = fbm(p*2.4 + vec2(seed*13.0, seed*7.0 - age*0.8));\n"
    "    float gotas = smoothstep(0.62, 0.95, vn(p*9.0 + seed*31.0));\n"      /* gotas sueltas en el borde */
    "    float a = smoothstep(1.0, 0.15, r + (n-0.5)*1.2);\n"
    "    a = max(a * (0.55 + 0.6*n), gotas * smoothstep(1.0, 0.5, r) * 0.8);\n"
    "    vec3 col = (pal==1) ? vec3(0.80,0.86,0.92) : vec3(0.93,0.97,1.0);\n"
    "    col *= (0.86 + 0.24*n) * (1.0 - 0.12*smoothstep(-0.5,0.9,p.y));\n"
    "    F = vec4(col, a*alpha*(pal==1 ? 0.55 : 0.9));\n"
    "  } else if (kind==1) {\n"                            /* ---- llama ---- */
    "    float body;\n"
    "    float n = fbm(p*2.2 + vec2(seed*23.0 - age*3.5, seed*5.0));\n"
    "    if (stretched > 0.5) {\n"                         /* lengua: ancha en el origen (x=0), fina en la punta (x=1) */
    "      float t = vUV.x; float w = pow(max(1.0-t,0.0),0.7)*0.95 + 0.04;\n"
    "      float dd = abs(p.y)/w;\n"
    "      body = smoothstep(1.0, 0.25, dd + (n-0.5)*0.7) * smoothstep(0.0,0.07,t) * smoothstep(1.0,0.55,t);\n"
    "    } else {\n"
    "      body = smoothstep(1.0, 0.2, length(p) + (n-0.5)*0.8);\n"
    "    }\n"
    "    float T = clamp(body * (1.05 - age*0.9) * (0.75 + 0.5*n), 0.0, 1.0);\n"
    "    vec3 c0, c1, c2;\n"
    "    if (pal==1) { c0=vec3(0.05,0.18,1.0); c1=vec3(0.15,0.65,1.0); c2=vec3(0.85,0.95,1.0); }\n"
    "    else if (pal==2) { c0=vec3(0.45,0.05,0.9); c1=vec3(0.85,0.30,1.0); c2=vec3(1.0,0.88,1.0); }\n"
    "    else { c0=vec3(1.0,0.10,0.02); c1=vec3(1.0,0.62,0.05); c2=vec3(1.0,0.96,0.72); }\n"
    "    vec3 col = mix(c0, c1, smoothstep(0.12,0.50,T));\n"
    "    col = mix(col, c2, smoothstep(0.62,1.0,T));\n"
    "    float a = clamp(T*1.5,0.0,1.0) * alpha;\n"
    "    F = vec4(col*a*1.25, a*0.50);\n"                  /* ONE, ONE_MINUS_SRC_ALPHA: brilla pero no se quema en blanco */
    "  } else {\n"                                         /* ---- chispa ---- */
    "    float r = (stretched > 0.5) ? length(vec2(p.x*0.9, p.y*2.2)) : length(p);\n"
    "    float core = clamp(1.0 - r, 0.0, 1.0);\n"
    "    vec3 c;\n"
    "    if (pal==1) c=vec3(0.30,0.60,1.0); else if (pal==2) c=vec3(1.0,0.55,0.10); else if (pal==3) c=vec3(0.85,0.35,1.0); else if (pal==4) c=vec3(1.0,0.18,0.12); else if (pal==5) c=vec3(0.25,1.0,0.35); else if (pal==6) c=vec3(1.0,1.0,1.0); else c=vec3(1.0,0.92,0.55);\n"
    "    vec3 col = mix(c, vec3(1.0), core*core*0.7);\n"
    "    float a = core*core * alpha * (1.0-age*0.6);\n"
    "    F = vec4(col*a*1.4, a*0.55);\n"
    "  }\n"
    "}\n";

#ifdef __vita__
/* PS Vita: el shader de arriba calcula ruido de cuatro capas en cada pixel y la grafica se hundia (a 12 fps) en cuanto se
   juntaban karts derrapando: las volutas son grandes y se amontonan. Aqui el ruido sale ya hecho de una textura (una sola
   lectura por pixel) y el humo y lo que brilla llevan cada uno su shader, sin elegir en cada pixel. */
static G3DShaderProgram *g_fx_humo = NULL;
static GLuint g_fx_ruido = 0;
static const char *fx_humo_vita =
    "#version 330 core\n"
    "in vec2 vUV; in vec4 vP; in vec2 vA; out vec4 F; uniform sampler2D uRuido;\n"
    "void main(){\n"
    "  vec2 p = vUV*2.0-1.0;\n"
    "  float n = texture(uRuido, vUV*0.42 + vec2(vP.y*7.0, vP.y*3.0 + vP.x*0.3)).r;\n"
    "  float a = 1.0 - smoothstep(0.10, 1.0, length(p) + (n-0.5)*0.95);\n"
    "  float negro = step(0.5, vP.w);\n"
    "  vec3 col = mix(vec3(0.70,0.70,0.72), vec3(0.12,0.115,0.12), negro) * (0.78 + 0.34*n) * (1.0 - 0.14*vUV.y);\n"
    "  F = vec4(col, a*vA.x);\n"
    "}\n";
static const char *fx_brillo_vita =
    "#version 330 core\n"
    "in vec2 vUV; in vec4 vP; in vec2 vA; out vec4 F; uniform sampler2D uRuido;\n"
    "void main(){\n"
    "  float age = vP.x; float seed = vP.y; float pal = vP.w; vec2 p = vUV*2.0-1.0;\n"
    "  if (vP.z < 1.5) {\n"
    "    float n = texture(uRuido, vUV*0.55 + vec2(seed*11.0 - age*1.6, seed*5.0)).r;\n"
    "    float body;\n"
    "    if (vA.y > 0.5) { float t = vUV.x; float w = (1.0-t)*0.95 + 0.04; body = (1.0 - smoothstep(0.25, 1.0, abs(p.y)/w + (n-0.5)*0.7)) * smoothstep(0.0,0.07,t) * (1.0 - smoothstep(0.55,1.0,t)); }\n"
    "    else body = 1.0 - smoothstep(0.2, 1.0, length(p) + (n-0.5)*0.8);\n"
    "    float T = clamp(body * (1.05 - age*0.9) * (0.75 + 0.5*n), 0.0, 1.0);\n"
    "    vec3 c0 = vec3(1.0,0.10,0.02); vec3 c1 = vec3(1.0,0.62,0.05); vec3 c2 = vec3(1.0,0.96,0.72);\n"
    "    if (pal > 1.5) { c0 = vec3(0.45,0.05,0.9); c1 = vec3(0.85,0.30,1.0); c2 = vec3(1.0,0.88,1.0); }\n"
    "    else if (pal > 0.5) { c0 = vec3(0.05,0.18,1.0); c1 = vec3(0.15,0.65,1.0); c2 = vec3(0.85,0.95,1.0); }\n"
    "    vec3 col = mix(mix(c0, c1, smoothstep(0.12,0.50,T)), c2, smoothstep(0.62,1.0,T));\n"
    "    float a = clamp(T*1.5,0.0,1.0) * vA.x;\n"
    "    F = vec4(col*a*1.25, a*0.50);\n"
    "  } else {\n"
    "    vec2 q = vec2(p.x*0.9, p.y*mix(1.0, 2.2, vA.y)); float core = clamp(1.0 - dot(q,q), 0.0, 1.0);\n"
    "    vec3 c = vec3(1.0,0.92,0.55);\n"
    "    if (pal > 5.5) c = vec3(1.0,1.0,1.0); else if (pal > 4.5) c = vec3(0.25,1.0,0.35); else if (pal > 3.5) c = vec3(1.0,0.18,0.12); else if (pal > 2.5) c = vec3(0.85,0.35,1.0); else if (pal > 1.5) c = vec3(1.0,0.55,0.10); else if (pal > 0.5) c = vec3(0.30,0.60,1.0);\n"
    "    float a = core*core * vA.x * (1.0-age*0.6);\n"
    "    F = vec4(mix(c, vec3(1.0), core*core*0.7)*a*1.4, a*0.55);\n"
    "  }\n"
    "}\n";

/* ruido de cuatro capas, de 64x64 y que se repite sin costuras */
static void fx_crear_ruido(void) {
    static unsigned char px[64 * 64 * 4];
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            float s = 0.0f, a = 0.5f;
            for (int o = 0, lado = 4; o < 4; o++, lado *= 2, a *= 0.5f) {
                float fx = x * lado / 64.0f, fy = y * lado / 64.0f;
                int ix = (int)fx, iy = (int)fy; fx -= ix; fy -= iy;
                fx = fx * fx * (3.0f - 2.0f * fx); fy = fy * fy * (3.0f - 2.0f * fy);
                float v[4];
                for (int k = 0; k < 4; k++) {
                    unsigned h = (unsigned)((ix + (k & 1)) % lado) * 374761393u + (unsigned)((iy + (k >> 1)) % lado) * 668265263u + (unsigned)o * 2246822519u;
                    h = (h ^ (h >> 13)) * 1274126177u; v[k] = ((h >> 16) & 255) / 255.0f;
                }
                s += a * ((v[0] + (v[1] - v[0]) * fx) * (1.0f - fy) + (v[2] + (v[3] - v[2]) * fx) * fy);
            }
            unsigned char *d = &px[(y * 64 + x) * 4];
            d[0] = d[1] = d[2] = (unsigned char)(s * 255.0f); d[3] = 255;
        }
    glGenTextures(1, &g_fx_ruido); glBindTexture(GL_TEXTURE_2D, g_fx_ruido);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindTexture(GL_TEXTURE_2D, 0);
}
#endif

static void ensure_fx_gl(void) {
    if (g_fx_shader) return;
#ifdef __vita__
    g_fx_humo = g3d_shader_create(fx_vert, fx_humo_vita);
    g_fx_shader = g3d_shader_create(fx_vert, fx_brillo_vita);
    fx_crear_ruido();
    (void)fx_frag;
#else
    g_fx_shader = g3d_shader_create(fx_vert, fx_frag);
#endif
    g_fx_buf = (float *)malloc(sizeof(float) * VF * 6 * FX_MAX);
    { int comps[4] = {3, 2, 4, 2}; g_fx_geo = rhi_geometry_create_floats(RHI_USAGE_DYNAMIC, NULL, sizeof(float) * VF * 6 * FX_MAX, 4, comps, &g_fx_rvb); }
}

static float *g_depth_ref;
static int cmp_depth(const void *a, const void *b) {   /* de lejos a cerca */
    float da = g_depth_ref[*(const int *)a], db = g_depth_ref[*(const int *)b];
    return (da < db) - (da > db);
}

/* Escribe el quad de una particula y devuelve los floats escritos. */
static int emit_quad(float *o, const FxP *p, float size, float alpha, Vec3 cR, Vec3 cU) {
    float u = p->age / p->life;
    Vec3 A = cR, B = cU; float la = size, lb = size; float st = 0.0f;
    if ((p->kind == 1 && p->stretch > 0.01f) || (p->kind == 2 && p->stretch > 0.01f)) {
        float sp = sqrtf(p->vx * p->vx + p->vy * p->vy + p->vz * p->vz);
        if (sp > 0.05f) {
            Vec3 v = vec3_make(p->vx / sp, p->vy / sp, p->vz / sp);
            Vec3 f = vec3_cross(cR, cU);                      /* hacia donde mira la camara (o su inverso, da igual) */
            Vec3 w = vec3_cross(v, f); float wl = sqrtf(w.x * w.x + w.y * w.y + w.z * w.z);
            if (wl > 0.02f) {
                A = v; B = vec3_make(w.x / wl, w.y / wl, w.z / wl);
                la = size * (1.0f + p->stretch); lb = size; st = 1.0f;
            }
        }
    }
    if (st < 0.5f && p->kind == 0) {                      /* el humo gira despacio */
        float ang = p->seed * 6.2832f + u * (p->seed - 0.5f) * 3.0f, c = cosf(ang), s = sinf(ang);
        A = vec3_make(cR.x * c + cU.x * s, cR.y * c + cU.y * s, cR.z * c + cU.z * s);
        B = vec3_make(-cR.x * s + cU.x * c, -cR.y * s + cU.y * c, -cR.z * s + cU.z * c);
    }
    static const float cx[6] = { -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, -0.5f };
    static const float cy[6] = { -0.5f, -0.5f, 0.5f, -0.5f, 0.5f, 0.5f };
    for (int k = 0; k < 6; k++) {
        float ox = cx[k], oy = cy[k];
        /* en estirado el centro del quad se adelanta media longitud: el origen de la llama queda en x=0 */
        float px = p->x + A.x * ox * la + B.x * oy * lb + (st > 0.5f ? A.x * la * 0.5f : 0.0f);
        float py = p->y + A.y * ox * la + B.y * oy * lb + (st > 0.5f ? A.y * la * 0.5f : 0.0f);
        float pz = p->z + A.z * ox * la + B.z * oy * lb + (st > 0.5f ? A.z * la * 0.5f : 0.0f);
        o[0] = px; o[1] = py; o[2] = pz; o[3] = ox + 0.5f; o[4] = oy + 0.5f;
        o[5] = u; o[6] = p->seed; o[7] = (float)p->kind; o[8] = (float)p->pal; o[9] = alpha; o[10] = st;
        o += VF;
    }
    return VF * 6;
}
#endif

void g3d_fx_render(G3DCamera *camera, int flip_y) {
#ifndef VITA
    if (!camera) return;
    static Uint32 last = 0; Uint32 now = g3d_ticks();
    float dt = last ? (now - last) / 1000.0f : 0.016f; last = now;
    if (dt > 0.05f) dt = 0.05f;

    int live = 0;
    for (int a = 0; a < g_fx_nact; a++) {
        FxP *p = &g_fx[g_fx_act[a]];
        p->age += dt; if (p->age >= p->life) { p->alive = 0; continue; }
        g_fx_act[live++] = g_fx_act[a];
        if (p->kind == 0)      { float d = 1.0f - 1.3f * dt; p->vx *= d; p->vy *= d; p->vz *= d; p->vy += 0.5f * dt; }
        else if (p->kind == 1) { float d = 1.0f - 2.2f * dt; p->vx *= d; p->vy *= d; p->vz *= d; p->vy += 1.6f * dt; }
        else if (p->kind == 3) {                          /* agua: cae (pal 1 = bruma, flota y se frena) */
            if (p->pal == 1) { float d = 1.0f - 1.4f * dt; p->vx *= d; p->vy *= d; p->vz *= d; p->vy -= 0.4f * dt; }
            else { float d = 1.0f - 0.35f * dt; p->vx *= d; p->vz *= d; p->vy -= 9.8f * dt; }
        }
        else                   { p->vy -= 9.8f * dt; }
        p->x += (p->vx + p->rx) * dt; p->y += (p->vy + p->ry) * dt; p->z += (p->vz + p->rz) * dt;
    }
    g_fx_nact = live;
    if (!live) return;

    ensure_fx_gl();
    if (!g_fx_shader) return;
    Mat4 view = g3d_camera_get_view(camera);
    Mat4 proj = g3d_camera_get_projection(camera);
    if (flip_y) { proj.m[1]=-proj.m[1]; proj.m[5]=-proj.m[5]; proj.m[9]=-proj.m[9]; proj.m[13]=-proj.m[13]; }
    Mat4 vp = mat4_multiply(proj, view);
    Vec3 cR = g3d_camera_get_right(camera), cU = g3d_camera_get_up(camera), cF = g3d_camera_get_forward(camera);

#ifdef __vita__
    if (!g_fx_humo) return;
    rhi_texture_bind_gl(g_fx_ruido, 0);
    g3d_shader_use(g_fx_humo);
    g3d_shader_set_mat4(g_fx_humo, "uVP", vp);
    g3d_shader_set_int(g_fx_humo, "uRuido", 0);
#else
    g3d_shader_use(g_fx_shader);
    g3d_shader_set_mat4(g_fx_shader, "uVP", vp);
#endif
    rhi_set_blend(RHI_BLEND_ALPHA); rhi_set_depth_test(1); rhi_set_depth_write(0); rhi_set_cull(RHI_CULL_NONE);

    /* ---- humo: de lejos a cerca, mezcla normal ---- */
    static int idx[FX_MAX]; static float dep[FX_MAX]; int n = 0;
    for (int a = 0; a < g_fx_nact; a++) { int i = g_fx_act[a]; if (g_fx[i].kind == 0 || g_fx[i].kind == 3) { dep[i] = g_fx[i].x * cF.x + g_fx[i].y * cF.y + g_fx[i].z * cF.z; idx[n++] = i; } }
    if (n) {
        g_depth_ref = dep; qsort(idx, n, sizeof(int), cmp_depth);
        float *o = g_fx_buf;
        for (int k = 0; k < n; k++) {
            FxP *p = &g_fx[idx[k]]; float u = p->age / p->life;
            float env = (u < 0.12f ? u / 0.12f : 1.0f - (u - 0.12f) / 0.88f);
            o += emit_quad(o, p, p->s0 + (p->s1 - p->s0) * u, p->alpha * env, cR, cU);
        }
        rhi_buffer_respecify(g_fx_rvb, (size_t)((char *)o - (char *)g_fx_buf), g_fx_buf);
        rhi_set_blend(RHI_BLEND_ALPHA);
        rhi_draw(g_fx_geo, RHI_TOPO_TRIANGLES, 0, (uint32_t)n * 6);
    }
    /* ---- llamas y chispas: mezcla "brillante" (premultiplicada, parte aditiva) ---- */
#ifdef __vita__
    g3d_shader_use(g_fx_shader);
    g3d_shader_set_mat4(g_fx_shader, "uVP", vp);
    g3d_shader_set_int(g_fx_shader, "uRuido", 0);
#endif
    n = 0; { float *o = g_fx_buf;
        for (int a = 0; a < g_fx_nact; a++) {
            FxP *p = &g_fx[g_fx_act[a]]; if (p->kind == 0 || p->kind == 3) continue;
            float u = p->age / p->life;
            float env = (u < 0.06f ? u / 0.06f : 1.0f);
            if (p->kind == 2) env = 1.0f;
            o += emit_quad(o, p, p->s0 + (p->s1 - p->s0) * u, p->alpha * env, cR, cU); n++;
        }
        if (n) {
            rhi_buffer_respecify(g_fx_rvb, (size_t)((char *)o - (char *)g_fx_buf), g_fx_buf);
            rhi_set_blend(RHI_BLEND_PREMUL);
            rhi_draw(g_fx_geo, RHI_TOPO_TRIANGLES, 0, (uint32_t)n * 6);
        }
    }
    rhi_geometry_unbind();
#ifdef __vita__
    glBindTexture(GL_TEXTURE_2D, 0);
#endif
    rhi_set_depth_write(1); rhi_set_blend(RHI_BLEND_ALPHA); rhi_set_blend(RHI_BLEND_NONE);
#else
    (void)camera; (void)flip_y;
#endif
}
