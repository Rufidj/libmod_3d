/*
 * Global illumination with ray traced probes (see libmod_3d_gi.h). A simplified DDGI:
 *  - grid of nx*ny*nz probes, spacing s, around the camera. A probe lives at world cell c (position c*s) and is stored at
 *    c mod n (toroidal): when the camera moves only the probes that enter the grid start from zero, nothing is copied;
 *  - storage: an RGBA32F texture (nx*nz) x (ny*4): per probe three texels with the L1 harmonics of R, G and B (L0, L1x,
 *    L1y, L1z of the irradiance divided by pi, the convention of the engine's IBL) and one with its state (world cell,
 *    w: 1 = lit, 2 = buried in geometry, anything else = not ready). Two textures: read last frame's, write this one's;
 *  - every frame every probe shoots `rays` rays (spherical Fibonacci, randomly rotated each frame) against the TLAS. A hit
 *    gives albedo * (sun with a shadow ray + own light + the previous probes at that point: more bounces), a miss gives
 *    the sky (IBL prefiltered map, or the flat ambient). Rays that hit back faces mean the probe is inside something:
 *    with more than a quarter of them it is switched off (it would light the other side of the wall);
 *  - the ray traced PBR (patch g3d_gi_frag_decl / libmod_3d_shader.c) mixes the 8 probes around the point, weighted by
 *    distance and by whether the probe is in front of the surface.
 */
#include "libmod_3d_gi.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_ibl.h"
#include "libmod_3d_log.h"
#include "libmod_3d_rhi.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int g3d_dev_cfg_pub(const char *key, int def);
extern int g3d_rt_enabled(void);

static struct {
    int want, failed;
    G3DShaderProgram *cs;
    rhi_texture *tex[2]; int cur, tw, th;
    int n[3]; float spacing; int rays;
    int gmin[3]; int ready;
    unsigned int frame;
} G = { -1, 0, NULL, { NULL, NULL }, 0, 0, 0, { 24, 8, 24 }, 4.0f, 24, { 0, 0, 0 }, 0, 0 };

void g3d_gi_set(int on) { G.want = on ? 1 : 0; }
int g3d_gi_wanted(void) {
    if (G.want < 0) { const char *e = getenv("G3D_GI"); G.want = e ? atoi(e) != 0 : g3d_dev_cfg_pub("gi", 0) != 0; }
    return G.want;
}
static void free_tex(void) {
    for (int i = 0; i < 2; i++) if (G.tex[i]) { rhi_texture_destroy(G.tex[i]); G.tex[i] = NULL; }
    G.ready = 0;
}
void g3d_gi_set_grid(float spacing, int nx, int ny, int nz) {
    if (spacing > 0.05f) G.spacing = spacing;
    if (nx > 1 && ny > 1 && nz > 1 && nx * nz <= 16384 && ny * 4 <= 16384 && nx * ny * nz <= 262144) {
        if (nx != G.n[0] || ny != G.n[1] || nz != G.n[2]) free_tex();
        G.n[0] = nx; G.n[1] = ny; G.n[2] = nz;
    }
    G.ready = 0;
}
void g3d_gi_set_rays(int rays) { G.rays = rays < 4 ? 4 : rays > 256 ? 256 : rays; }

/* evaluation of the probes, shared by the PBR and by the update (bounces) */
#define GI_EVAL \
"vec3 giPMod(ivec3 a, ivec3 d) { return vec3(a) - vec3(d) * floor(vec3(a) / vec3(d)); }\n" \
"vec3 giSH(ivec2 t, vec3 n) {\n" \
"    vec4 b = vec4(0.282095, 0.325735 * n);\n"   /* (2/3) * 0.488603: cosine lobe of the L1 band, irradiance / pi */ \
"    return max(vec3(dot(texelFetch(GI_TEX, t, 0), b), dot(texelFetch(GI_TEX, t + ivec2(0, 1), 0), b), dot(texelFetch(GI_TEX, t + ivec2(0, 2), 0), b)), vec3(0.0));\n" \
"}\n" \
"vec4 giIrr(vec3 P, vec3 N) {\n" \
"    float s = GI_GRID.w; vec3 q = (P + N * (0.3 * s)) / s; vec3 c0 = floor(q); vec3 f = q - c0;\n" \
"    ivec3 g = ivec3(GI_GRID.xyz), d = ivec3(GI_DIMS.xyz);\n" \
"    vec3 sum = vec3(0.0); float wsum = 0.0, cov = 0.0;\n" \
"    for (int k = 0; k < 8; k++) {\n" \
"        ivec3 o = ivec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);\n" \
"        ivec3 cell = ivec3(c0) + o;\n" \
"        if (any(lessThan(cell, g)) || any(greaterThanEqual(cell, g + d))) continue;\n" \
"        ivec3 si = ivec3(giPMod(cell, d));\n" \
"        ivec2 t = ivec2(si.x + si.z * d.x, si.y * 4);\n" \
"        vec4 st = texelFetch(GI_TEX, t + ivec2(0, 3), 0);\n" \
"        if (st.w < 0.5) continue;\n"   /* not ready yet */ \
"        vec3 tri = mix(vec3(1.0) - f, f, vec3(o)); cov += tri.x * tri.y * tri.z;\n" \
"        if (st.w > 1.5) continue;\n"   /* buried in geometry: it covers the point (no sky here) but gives no light */ \
"        vec3 toP = vec3(cell) * s - P; float lp = length(toP);\n" \
"        float wrap = lp > 1e-4 ? (dot(toP / lp, N) + 1.0) * 0.5 : 1.0;\n" \
"        float w = tri.x * tri.y * tri.z * (wrap * wrap + 0.05);\n" \
"        sum += w * giSH(t, N); wsum += w;\n" \
"    }\n" \
"    return vec4(wsum > 1e-5 ? sum / wsum : vec3(0.0), cov);\n" \
"}\n"

const char g3d_gi_frag_decl[] =
"uniform int uGIOn;\n"
"uniform vec4 uGIGrid;\n"      /* xyz: first cell of the grid, w: spacing */
"uniform vec4 uGIDims;\n"      /* xyz: probes per axis */
"uniform sampler2D uGIProbes;\n"
"#define GI_TEX uGIProbes\n#define GI_GRID uGIGrid\n#define GI_DIMS uGIDims\n"
GI_EVAL;

static const char gi_cs_src[] =
"#version 460\n"
"#extension GL_EXT_ray_query : require\n"
"#extension GL_EXT_buffer_reference : require\n"
"#extension GL_EXT_buffer_reference_uvec2 : require\n"
"#extension GL_EXT_nonuniform_qualifier : require\n"
"layout(local_size_x = 64) in;\n"
"layout(rgba32f, binding = 0) writeonly uniform image2D uOut;\n"
"uniform sampler2D uPrev;\n"
"uniform samplerCube uPrefilter;\n"
"uniform accelerationStructureEXT uTLAS;\n"
"uniform vec4 uGrid;\n"        /* xyz first cell, w spacing */
"uniform vec4 uDims;\n"        /* xyz probes per axis, w hysteresis */
"uniform vec4 uSunDir;\n"      /* xyz towards the sun */
"uniform vec4 uSunCol;\n"      /* rgb color * intensity */
"uniform vec4 uAmb;\n"         /* rgb flat ambient, w: 1 = there is an IBL */
"uniform vec4 uMisc;\n"        /* x frame, y rays, z IBL intensity, w prefiltered levels */
"#define GI_TEX uPrev\n#define GI_GRID uGrid\n#define GI_DIMS uDims\n"
GI_EVAL
"layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer RTF { float v[]; };\n"
"layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer RTU { uint v[]; };\n"
"struct RTInst { uvec2 pos; uvec2 idx; uvec2 uv; uint tex; uint color; uint flags; uint em0; uint em1; uint p2; };\n"
"layout(std430, set = 2, binding = 0) readonly buffer RTInstBuf { RTInst rtInst[]; };\n"
"layout(set = 2, binding = 1) uniform sampler2D uRTTex[4096];\n"
"vec3 rtPos(uvec2 a, uint i) { RTF p = RTF(a); return vec3(p.v[i * 3u], p.v[i * 3u + 1u], p.v[i * 3u + 2u]); }\n"
"vec2 rtUV(uvec2 a, uint i) { RTF p = RTF(a); return vec2(p.v[i * 2u], p.v[i * 2u + 1u]); }\n"
"uint hash(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }\n"
"vec3 sky(vec3 d) { return uAmb.w > 0.5 ? textureLod(uPrefilter, d, max(uMisc.w - 2.0, 0.0)).rgb * uMisc.z : uAmb.rgb; }\n"
"void main() {\n"
"    ivec3 d = ivec3(uDims.xyz);\n"
"    int id = int(gl_GlobalInvocationID.x);\n"
"    if (id >= d.x * d.y * d.z) return;\n"
"    ivec3 si = ivec3(id % d.x, id / (d.x * d.z), (id / d.x) % d.z);\n"
"    ivec3 g = ivec3(uGrid.xyz);\n"
"    ivec3 cell = g + ivec3(giPMod(si - g, d));\n"
"    float s = uGrid.w;\n"
"    vec3 pp = vec3(cell) * s;\n"
"    ivec2 t = ivec2(si.x + si.z * d.x, si.y * 4);\n"
"    vec4 st = texelFetch(uPrev, t + ivec2(0, 3), 0);\n"
"    bool valid = (abs(st.w - 1.0) < 0.25 || abs(st.w - 2.0) < 0.25) && all(equal(ivec3(st.xyz), cell));\n"
/* a random rotation per frame and probe (the rays do not repeat: the average converges) */
"    uint h = hash(uint(id) * 9781u + uint(uMisc.x) * 6271u);\n"
"    float a1 = float(h & 0xFFFFu) / 65535.0 * 6.2831853, a2 = float(h >> 16) / 65535.0 * 2.0 - 1.0;\n"
"    vec3 ax = normalize(vec3(sqrt(1.0 - a2 * a2) * cos(a1), a2, sqrt(1.0 - a2 * a2) * sin(a1)));\n"
"    float ang = float(hash(h) & 0xFFFFu) / 65535.0 * 6.2831853, ca = cos(ang), sa = sin(ang);\n"
"    mat3 rot = mat3(ca) + sa * mat3(0.0, ax.z, -ax.y, -ax.z, 0.0, ax.x, ax.y, -ax.x, 0.0) + (1.0 - ca) * outerProduct(ax, ax);\n"
"    int R = int(uMisc.y);\n"
"    vec4 shR = vec4(0.0), shG = vec4(0.0), shB = vec4(0.0); int back = 0;\n"
"    vec3 L = normalize(uSunDir.xyz);\n"
"    for (int i = 0; i < R; i++) {\n"
"        float z = 1.0 - (2.0 * float(i) + 1.0) / float(R), r = sqrt(max(1.0 - z * z, 0.0)), ph = float(i) * 2.39996323;\n"
"        vec3 dir = rot * vec3(r * cos(ph), z, r * sin(ph));\n"
"        vec3 rad;\n"
"        rayQueryEXT rq;\n"
"        rayQueryInitializeEXT(rq, uTLAS, gl_RayFlagsOpaqueEXT, 0xFF, pp, 0.02 * s, dir, 400.0);\n"
"        while (rayQueryProceedEXT(rq)) {}\n"
"        if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) rad = sky(dir);\n"
"        else {\n"
"            float th = rayQueryGetIntersectionTEXT(rq, true);\n"
"            RTInst it = rtInst[rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true)];\n"
"            uint pr = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));\n"
"            vec2 bc = rayQueryGetIntersectionBarycentricsEXT(rq, true);\n"
"            RTU ix = RTU(it.idx);\n"
"            uint i0 = ix.v[pr * 3u], i1 = ix.v[pr * 3u + 1u], i2 = ix.v[pr * 3u + 2u];\n"
"            vec3 hn = -dir; bool fr = true;\n"
"            if (it.pos != uvec2(0u)) {\n"
"                vec3 a = rtPos(it.pos, i0), b = rtPos(it.pos, i1), c = rtPos(it.pos, i2);\n"
"                mat4x3 o2w = rayQueryGetIntersectionObjectToWorldEXT(rq, true);\n"
"                vec3 gn = mat3(o2w) * cross(b - a, c - a);\n"
"                if (dot(gn, gn) > 1e-20) { hn = normalize(gn); fr = dot(hn, dir) < 0.0; }\n"
"            }\n"
"            if (!fr && th < s * 1.5) { back++; rad = vec3(0.0); }\n"   /* the inside of something, close by: the probe is buried */
"            else {\n"
"                if (dot(hn, dir) > 0.0) hn = -hn;\n"
"                vec4 mc = unpackUnorm4x8(it.color);\n"
"                vec3 alb = mc.rgb * mc.rgb;\n"
"                if (it.tex != 0xFFFFFFFFu && it.uv != uvec2(0u)) {\n"
"                    vec2 uv = rtUV(it.uv, i0) * (1.0 - bc.x - bc.y) + rtUV(it.uv, i1) * bc.x + rtUV(it.uv, i2) * bc.y;\n"
"                    alb *= textureLod(uRTTex[nonuniformEXT(it.tex)], uv, clamp(log2(1.0 + th * 0.25), 0.0, 9.0)).rgb;\n"
"                }\n"
"                vec3 hp = pp + dir * th;\n"
"                if ((it.flags & 1u) != 0u) rad = alb;\n"   /* screens: their image */
"                else {\n"
"                    float ndl = max(dot(hn, L), 0.0);\n"
"                    if (ndl > 0.0 && dot(uSunCol.rgb, uSunCol.rgb) > 0.0) {\n"
"                        rayQueryEXT sq;\n"
"                        rayQueryInitializeEXT(sq, uTLAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, 0xFF, hp + hn * 0.03, 0.0, L, 2000.0);\n"
"                        while (rayQueryProceedEXT(sq)) {}\n"
"                        if (rayQueryGetIntersectionTypeEXT(sq, true) != gl_RayQueryCommittedIntersectionNoneEXT) ndl = 0.0;\n"
"                    } else ndl = 0.0;\n"
"                    vec4 gi = giIrr(hp, hn);\n"   /* last frame's probes: the light that already bounced once (or more) */
"                    rad = alb * (uSunCol.rgb * ndl + gi.rgb) + vec3(unpackHalf2x16(it.em0), unpackHalf2x16(it.em1).x) * alb;\n"
"                }\n"
"            }\n"
"        }\n"
"        vec4 b = vec4(0.282095, 0.488603 * dir);\n"
"        shR += rad.r * b; shG += rad.g * b; shB += rad.b * b;\n"
"    }\n"
"    float k = 12.5663706 / float(R);\n"   /* 4 pi / rays */
"    shR *= k; shG *= k; shB *= k;\n"
"    float hy = uDims.w;\n"
"    if (valid) {\n"
"        shR = mix(shR, texelFetch(uPrev, t, 0), hy);\n"
"        shG = mix(shG, texelFetch(uPrev, t + ivec2(0, 1), 0), hy);\n"
"        shB = mix(shB, texelFetch(uPrev, t + ivec2(0, 2), 0), hy);\n"
"    }\n"
"    imageStore(uOut, t, shR); imageStore(uOut, t + ivec2(0, 1), shG); imageStore(uOut, t + ivec2(0, 2), shB);\n"
"    imageStore(uOut, t + ivec2(0, 3), vec4(vec3(cell), back * 4 > R ? 2.0 : 1.0));\n"
"}\n";

static int setup(void) {
    if (G.failed) return 0;
    if (!G.cs) {
        G.cs = g3d_shader_create_compute(gi_cs_src);
        if (!G.cs) { G.failed = 1; g3d_log(G3D_LOG_WARN, "GI: the probe update shader did not build: GI off\n"); return 0; }
    }
    int tw = G.n[0] * G.n[2], th = G.n[1] * 4;
    if (!G.tex[0] || tw != G.tw || th != G.th) {
        free_tex();
        for (int i = 0; i < 2; i++) {
            rhi_texture_desc d; memset(&d, 0, sizeof d);
            d.format = RHI_FMT_RGBA32F; d.width = (uint32_t)tw; d.height = (uint32_t)th; d.mip_levels = 1; d.storage = 1;
            d.sampler.min_filter = d.sampler.mag_filter = RHI_FILTER_NEAREST; d.sampler.wrap_u = d.sampler.wrap_v = RHI_WRAP_CLAMP;
            G.tex[i] = rhi_texture_create(&d);
            if (!G.tex[i]) { free_tex(); G.failed = 1; g3d_log(G3D_LOG_WARN, "GI: no probe texture: GI off\n"); return 0; }
        }
        G.tw = tw; G.th = th; G.cur = 0;
        g3d_log(G3D_LOG_INFO, "GI: %dx%dx%d probes every %.2f\n", G.n[0], G.n[1], G.n[2], G.spacing);
    }
    return 1;
}

void g3d_gi_frame(G3DCamera *cam, Vec3 sun_dir, Vec3 sun_rgb, Vec3 amb_rgb) {
    G.ready = 0;
    if (!cam || !g3d_gi_wanted() || !g3d_rt_enabled()) return;
#ifdef G3D_HAVE_VULKAN
    if (!rhi_vk_rt_reflections()) return;   /* the instance/texture table (set 2) is what shades the hits */
#else
    return;
#endif
    if (!setup()) return;
    /* the grid centered on the camera */
    float s = G.spacing;
    G.gmin[0] = (int)floorf(cam->position.x / s) - G.n[0] / 2;
    G.gmin[1] = (int)floorf(cam->position.y / s) - G.n[1] / 2;
    G.gmin[2] = (int)floorf(cam->position.z / s) - G.n[2] / 2;
    G.frame++;
    int ibl = g3d_ibl_bind(15, 16, 17);
    G3DShaderProgram *cs = G.cs;
    g3d_shader_use(cs);
    rhi_texture_bind(G.tex[G.cur], 26);
    g3d_shader_set_int(cs, "uPrev", 26);
    g3d_shader_set_int(cs, "uPrefilter", 16);
    rhi_texture_bind_image(G.tex[G.cur ^ 1], 0, RHI_ACCESS_WRITE, 0, 0);
    g3d_shader_set_vec4(cs, "uGrid", vec4_make((float)G.gmin[0], (float)G.gmin[1], (float)G.gmin[2], s));
    g3d_shader_set_vec4(cs, "uDims", vec4_make((float)G.n[0], (float)G.n[1], (float)G.n[2], 0.94f));
    Vec3 L = vec3_scale(vec3_normalize(sun_dir), -1.0f);
    g3d_shader_set_vec4(cs, "uSunDir", vec4_make(L.x, L.y, L.z, 0.0f));
    g3d_shader_set_vec4(cs, "uSunCol", vec4_make(sun_rgb.x, sun_rgb.y, sun_rgb.z, 0.0f));
    g3d_shader_set_vec4(cs, "uAmb", vec4_make(amb_rgb.x, amb_rgb.y, amb_rgb.z, ibl ? 1.0f : 0.0f));
    g3d_shader_set_vec4(cs, "uMisc", vec4_make((float)(G.frame & 0xFFFFF), (float)G.rays, ibl ? g3d_ibl_intensity() : 0.0f, ibl ? g3d_ibl_prefilter_mips() : 1.0f));
    int np = G.n[0] * G.n[1] * G.n[2];
    g3d_shader_dispatch(cs, (np + 63) / 64, 1, 1);
    g3d_shader_image_barrier();
    rhi_texture_bind(NULL, 26);
    G.cur ^= 1;
    G.ready = 1;
}

int g3d_gi_active(void) { return G.ready; }
void g3d_gi_values(float out[8]) {
    out[0] = (float)G.ready; out[1] = (float)G.gmin[0]; out[2] = (float)G.gmin[1]; out[3] = (float)G.gmin[2];
    out[4] = G.spacing; out[5] = (float)G.n[0]; out[6] = (float)G.n[1]; out[7] = (float)G.n[2];
}
void g3d_gi_bind_texture(void) { if (G.ready) rhi_texture_bind(G.tex[G.cur], G3D_GI_UNIT); }
void g3d_gi_set_uniforms(void *shader) {
    G3DShaderProgram *sh = (G3DShaderProgram *)shader;
    static int dbg = -1; if (dbg < 0) { const char *e = getenv("G3D_GI_DEBUG"); dbg = e ? atoi(e) : 0; if (dbg < 0 || dbg > 3) dbg = 0; }
    g3d_shader_set_int(sh, "uGIOn", G.ready ? 1 + dbg : 0);
    if (!G.ready) return;
    g3d_shader_set_vec4(sh, "uGIGrid", vec4_make((float)G.gmin[0], (float)G.gmin[1], (float)G.gmin[2], G.spacing));
    g3d_shader_set_vec4(sh, "uGIDims", vec4_make((float)G.n[0], (float)G.n[1], (float)G.n[2], 0.0f));
    g3d_shader_set_int(sh, "uGIProbes", G3D_GI_UNIT);
}
void g3d_gi_shutdown(void) {
    free_tex();
    if (G.cs) { g3d_shader_free(G.cs); G.cs = NULL; }
    G.failed = 0;
}
