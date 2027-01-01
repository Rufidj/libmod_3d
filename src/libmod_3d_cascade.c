/*
 * libmod_3d_cascade.c - Scenery waterfalls: layered curtain, mist and foam at the foot
 *
 * Why neither the water field nor G3D_FLOW is enough: a height field can only lay water over the terrain,
 * so a fall is water glued to a ramp; and a flat translucent sheet, tilted from the edge to the pool, reads as
 * a veil. Water that really falls is THROWN off the edge (parabola), is white because it is full of air, breaks
 * into jets that stretch as they accelerate, frays at the sides and disappears into a cloud of spray that hides
 * the impact with the pool. That is what is drawn here, all on the GPU except building the meshes once.
 */

#include "libmod_3d_cascade.h"
#include "libmod_3d_log.h"
#include "libmod_3d_shader.h"
#include "libmod_3d_math.h"
#include "libmod_3d_renderer.h"
#include "libmod_3d_sky.h"
#include "libmod_3d_water_field.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <SDL.h>

#ifndef VITA

#define CA_ROWS   28          /* rows of each curtain layer (denser at the top: they follow the fall time) */
#define CA_COLS   10
#define CA_LAYERS 3
#define CA_PUFFS  34          /* mist clouds per waterfall */
#define CA_G      9.81f
#define CA_SLICES 6           /* boxes the volume of a fall is marched in, each tight round its piece of the arc */

/* ---- sombreadores ------------------------------------------------------------------------------------------- */

/* Common: value noise, fbm, scene depth and fog */
#define CA_COMMON \
    "float hash(vec2 p){ return fract(sin(dot(p, vec2(127.1,311.7)))*43758.5453); }\n" \
    "float vnoise(vec2 p){ vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);\n" \
    "  float a=hash(i), b=hash(i+vec2(1,0)), c=hash(i+vec2(0,1)), d=hash(i+vec2(1,1));\n" \
    "  return mix(mix(a,b,f.x), mix(c,d,f.x), f.y); }\n" \
    "float fbm(vec2 p){ float s=0.0, a=0.5; for(int i=0;i<4;i++){ s+=a*vnoise(p); p=p*2.03+vec2(1.7,9.2); a*=0.5;} return s; }\n" \
    "uniform sampler2D uDepthTex;\n" \
    "uniform int uHasDepth;\n" \
    "uniform mat4 uInvViewProj;\n" \
    "uniform vec3 uCamPos;\n" \
    "uniform int uFogEnabled;\n" \
    "uniform vec3 uFogColor;\n" \
    "uniform float uFogStart;\n" \
    "uniform float uFogEnd;\n" \
    /* how much free space is left behind the fragment up to the opaque surface (rock, pool bottom): with it the water \
       fades instead of being cut by a hard line */ \
    "float soft(vec4 clip, vec3 wpos, float range){\n" \
    "  if (uHasDepth == 0) return 1.0;\n" \
    "  vec2 uv = clip.xy / clip.w * 0.5 + 0.5;\n" \
    "  float d = texture(uDepthTex, uv).r;\n" \
    "  vec4 w = uInvViewProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);\n" \
    "  vec3 sp = w.xyz / w.w;\n" \
    "  return clamp((length(sp - uCamPos) - length(wpos - uCamPos)) / range, 0.0, 1.0);\n" \
    "}\n" \
    "vec3 fog(vec3 c, vec3 wpos){\n" \
    "  if (uFogEnabled == 0) return c;\n" \
    "  float f = clamp((length(wpos - uCamPos) - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);\n" \
    "  return mix(c, uFogColor, f);\n" \
    "}\n"

static const char *ca_vert =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec3 attr;\n"
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "out vec3 vAttr;\n"
    "out vec3 vWorld;\n"
    "out vec4 vClip;\n"
    "void main() {\n"
    "    vAttr = attr; vWorld = position;\n"
    "    vClip = uProjection * uView * vec4(position, 1.0);\n"
    "    gl_Position = vClip;\n"
    "}\n";

/* CURTAIN. attr = (u across 0..1, s top to bottom 0..1 = fall time, meters across) */
static const char *ca_curtain_frag =
    "#version 330 core\n"
    "in vec3 vAttr;\n"
    "in vec3 vWorld;\n"
    "in vec4 vClip;\n"
    "out vec4 FragColor;\n"
    CA_COMMON
    "uniform float uTime;\n"
    "uniform float uFallT;\n"        /* seconds it takes to fall */
    "uniform float uCaudal;\n"
    "uniform float uLayer;\n"        /* 0 nucleo, 1 chorros, 2 hebras */
    "uniform vec3 uColor;\n"
    "uniform vec3 uOut;\n"           /* where the water leaves towards (horizontal) */
    "uniform vec3 uSunDir;\n"
    "uniform vec3 uSunColor;\n"
    "uniform vec3 uAmbient;\n"
    "void main() {\n"
    "    float u = vAttr.x, s = vAttr.y, xm = vAttr.z;\n"
    /*  The pattern is GLUED to the water: the vertical coordinate is the moment that water jumped off the edge (s*T -
        t). As rows follow time and not meters, the clumps at the top (slow) look round and at the bottom
        (fast) stretch into jets, which is exactly what water does as it accelerates. */
    "    float tc = s * uFallT - uTime;\n"
    "    float n1 = fbm(vec2(xm * 0.85 + uLayer * 13.1, tc * 2.4));\n"
    "    float n2 = fbm(vec2(xm * 2.6 + 4.0 + uLayer * 7.3, tc * 5.0 + 2.0));\n"
    "    float streak = n1 * 0.62 + n2 * 0.38;\n"
    "    float thr = mix(0.40, 0.56, uLayer * 0.5) - 0.12 * (uCaudal - 1.0);\n"
    "    float dens = smoothstep(thr, thr + 0.24, streak);\n"
    /*  the top edge is smooth transparent water that turns white within a few meters */
    "    float lip = 1.0 - smoothstep(0.0, 0.10, s);\n"
    "    float aer = smoothstep(0.03, 0.32, s);\n"
    /*  broken sides, more and more as it falls */
    "    float e = min(u, 1.0 - u) * 2.0;\n"
    "    float rough = fbm(vec2(xm * 0.5 + 9.0, tc * 1.3)) * (0.20 + 0.65 * s);\n"
    "    float edgeA = smoothstep(0.0, 0.22, e - rough * 0.55);\n"
    "    float a = mix(dens, 0.62, lip);\n"
    /*  the core is never fully transparent: between jets there is still (milky) spray */
    "    if (uLayer < 0.5) a = max(a, (0.20 + 0.22 * aer) * clamp(uCaudal, 0.3, 1.5));\n"
    "    a *= edgeA;\n"
    "    a *= (uLayer < 0.5) ? 1.0 : ((uLayer < 1.5) ? 0.78 : 0.42);\n"
    "    a *= 1.0 - smoothstep(0.84, 1.0, s) * 0.8;\n"          /* at the bottom it dissolves into the mist */
    "    if (a < 0.01) discard;\n"
    /*  color: clear water at the top, white (full of air) as it falls */
    "    vec3 white = vec3(0.96, 0.98, 1.0);\n"
    "    vec3 base = mix(uColor * 0.85, white, clamp(aer * (0.40 + 0.85 * streak), 0.0, 1.0));\n"
    /*  light: water scatters, so it does not go dark in the shade; against the light it glows (the sun goes through it) */
    "    vec3 N = normalize(uOut + vec3(0.0, 0.35, 0.0));\n"
    "    vec3 V = normalize(uCamPos - vWorld);\n"
    "    vec3 L = normalize(uSunDir);\n"
    "    float wrap = clamp((dot(N, L) + 0.7) / 1.7, 0.0, 1.0);\n"
    "    float back = pow(clamp(dot(-V, L), 0.0, 1.0), 4.0) * 0.9;\n"
    "    vec3 light = uAmbient * 1.7 + uSunColor * (0.30 + 0.50 * wrap + back);\n"
    "    vec3 col = base * light;\n"
    "    col += uSunColor * pow(max(dot(reflect(-L, N), V), 0.0), 48.0) * (0.3 + lip);\n"   /* highlight on the smooth edge */
    "    a *= soft(vClip, vWorld, 1.6);\n"
    "    FragColor = vec4(fog(col, vWorld), clamp(a, 0.0, 1.0));\n"
    "}\n";

/* VOLUME. The water as a body instead of sheets: each pixel walks its ray through a box round a piece of the fall,
   gathering the density of a slab that follows the parabola and is broken by noise that travels with the water.
   attr = unused. Fall coordinates: a = along the way it leaves, b = across, h = metres below the edge. */
static const char *ca_volume_frag =
    "#version 330 core\n"
    "in vec3 vAttr;\n"
    "in vec3 vWorld;\n"
    "in vec4 vClip;\n"
    "out vec4 FragColor;\n"
    CA_COMMON
    "uniform float uTime;\n"
    "uniform vec3 uEdge;\n"
    "uniform vec3 uOut;\n"
    "uniform vec3 uBoxMin;\n"      /* in fall coordinates (a, h, b) */
    "uniform vec3 uBoxMax;\n"
    "uniform float uSpeed;\n"      /* horizontal, leaving the edge */
    "uniform float uWidth;\n"
    "uniform float uDrop;\n"
    "uniform float uThick;\n"
    "uniform vec3 uHit;\n"        /* whoever stands under the fall: (a, h, b) of the top of the head */
    "uniform float uHitR;\n"      /* 0 = nobody */
    "uniform float uCaudal;\n"
    "uniform vec3 uColor;\n"
    "uniform vec3 uSunDir;\n"
    "uniform vec3 uSunColor;\n"
    "uniform vec3 uAmbient;\n"
    "float hash3(vec3 p){ return fract(sin(dot(p, vec3(127.1,311.7,74.7)))*43758.5453); }\n"
    "float noise3(vec3 p){ vec3 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);\n"
    "  return mix(mix(mix(hash3(i), hash3(i+vec3(1,0,0)), f.x), mix(hash3(i+vec3(0,1,0)), hash3(i+vec3(1,1,0)), f.x), f.y),\n"
    "             mix(mix(hash3(i+vec3(0,0,1)), hash3(i+vec3(1,0,1)), f.x), mix(hash3(i+vec3(0,1,1)), hash3(i+vec3(1,1,1)), f.x), f.y), f.z); }\n"
    "vec3 local(vec3 w){ vec3 d = w - uEdge; return vec3(dot(d.xz, uOut.xz), -d.y, dot(d.xz, vec2(-uOut.z, uOut.x))); }\n"
    /* density at q = (a, h, b); detail 0 is the cheap one for the shadow */
    "float water(vec3 q, int detail){\n"
    "  float h = q.y;\n"
    "  if (h < -0.3 || h > uDrop) return 0.0;\n"
    "  float hh = max(h, 0.05);\n"
    "  float t = sqrt(2.0 * hh / 9.81);\n"
    "  float slope = uSpeed / sqrt(2.0 * 9.81 * hh);\n"
    "  float far = (q.x - uSpeed * t) / sqrt(1.0 + slope * slope);\n"    /* from the arc, square to it */
    "  float down = h / uDrop;\n"
    "  float thick = uThick * (0.55 + 1.0 * sqrt(down));\n"
    "  float half_ = uWidth * 0.5 * (1.0 + 0.4 * sqrt(down));\n"
    "  float tc = t - uTime;\n"                                          /* the same water lower down, later */
    "  float side = noise3(vec3(q.z > 0.0 ? 3.0 : 17.0, tc * 2.2, 5.0));\n"   /* its sides come and go */
    "  half_ *= mix(1.0, 0.55 + 0.95 * side, smoothstep(0.0, 0.3, down));\n"
    "  float foot = smoothstep(uDrop - 3.5, uDrop, h);\n"               /* at the bottom it bursts and spreads */
    "  thick *= 1.0 + 0.8 * foot; half_ *= 1.0 + 0.1 * foot;\n"
    "  float across = abs(q.z) / half_;\n"
    "  float out_ = length(vec2(far / thick, mix(across * across, across, foot)));\n"
    "  if (out_ > 1.45 || q.x < -0.4) return 0.0;\n"
    "  float n = noise3(vec3(q.z * 1.9, far * 1.5, tc * 3.6));\n"
    "  if (detail > 0) n = n * 0.6 + 0.4 * noise3(vec3(q.z * 4.3 + 9.0, far * 3.5, tc * 12.0));\n"
    "  float ragged = mix(0.25, 1.0, smoothstep(0.0, 0.45, down));\n"    /* whole at the lip, torn below */
    "  float d = 0.68 - out_ * 0.72 + (n - 0.5) * 3.2 * ragged;\n"
    "  d -= 0.5 * foot * foot;\n"
    "  float ends = smoothstep(-0.3, 0.1, h) * (1.0 - smoothstep(uDrop - 1.2, uDrop, h + (n - 0.5) * 1.6));\n"
    "  float dens = clamp(d * 2.2, 0.0, 1.0);\n"
    /*  round him the water parts: a gap under his head, following the arc, and what he throws aside */
    "  if (uHitR > 0.0 && h > uHit.y - 0.7) {\n"
    "    float t_hit = sqrt(2.0 * max(uHit.y, 0.05) / 9.81);\n"
    "    float from = length(vec2(q.x - uHit.x - uSpeed * (t - t_hit), q.z - uHit.z)) + (n - 0.5) * 0.5;\n"
    "    float under = h - uHit.y;\n"
    "    float r = uHitR * (1.0 + 0.15 * clamp(under, 0.0, 3.0));\n"
    "    dens *= mix(1.0, smoothstep(r * 0.65, r * 1.3, from), smoothstep(-0.25, 0.25, under));\n"
    "    float thrown = from - r - 0.15;\n"
    "    dens += exp(-thrown * thrown * 9.0 - under * under * 4.0) * clamp((n - 0.35) * 2.5, 0.0, 1.0);\n"
    "  }\n"
    "  return clamp(dens, 0.0, 1.0) * ends * clamp(uCaudal, 0.2, 2.0);\n"
    "}\n"
    "void main() {\n"
    "    vec3 rd = normalize(vWorld - uCamPos);\n"
    "    vec3 o = local(uCamPos);\n"
    "    vec3 d = local(uCamPos + rd) - o;\n"
    "    d = vec3(abs(d.x) < 1e-5 ? 1e-5 : d.x, abs(d.y) < 1e-5 ? 1e-5 : d.y, abs(d.z) < 1e-5 ? 1e-5 : d.z);\n"
    "    vec3 t0 = (uBoxMin - o) / d, t1 = (uBoxMax - o) / d;\n"
    "    vec3 lo = min(t0, t1), hi = max(t0, t1);\n"
    "    float enter = max(max(max(lo.x, lo.y), lo.z), 0.0);\n"
    "    float leave = min(min(hi.x, hi.y), hi.z);\n"
    /*  only the far side of the box draws: that way it also works from inside */
    "    if (length(vWorld - uCamPos) < leave - 0.05) discard;\n"
    "    float wall = 1e9;\n"
    "    if (uHasDepth != 0) {\n"
    "        vec2 uv = vClip.xy / vClip.w * 0.5 + 0.5;\n"
    "        float z = texture(uDepthTex, uv).r;\n"
    "        vec4 w = uInvViewProj * vec4(uv * 2.0 - 1.0, z * 2.0 - 1.0, 1.0);\n"
    "        wall = length(w.xyz / w.w - uCamPos);\n"
    "        leave = min(leave, wall);\n"
    "    }\n"
    "    if (leave <= enter) discard;\n"
    "    float step_ = max((leave - enter) / 48.0, 0.06);\n"
    "    float t = enter + step_ * hash(gl_FragCoord.xy);\n"
    "    vec3 sun = local(uCamPos + normalize(uSunDir)) - o;\n"
    "    vec3 white = vec3(0.95, 0.98, 1.0);\n"
    "    float back = pow(clamp(dot(rd, normalize(uSunDir)), 0.0, 1.0), 4.0) * 0.6;\n"
    "    vec3 sum = vec3(0.0);\n"
    "    float through = 1.0;\n"
    "    for (int i = 0; i < 48; i++) {\n"
    "        if (t >= leave || through < 0.03) break;\n"
    "        vec3 q = o + d * t;\n"
    "        float dens = water(q, 1) * clamp((wall - t) / 0.8, 0.0, 1.0);\n"
    "        if (uHitR > 0.0) {\n"                 /* the water between the eye and him thins: he stays in sight */
    "            vec3 to = vec3(uHit.x, uHit.y + 0.8, uHit.z) - o;\n"
    "            float far_ = length(to);\n"
    "            float on = dot(q - o, to / far_);\n"
    "            if (on < far_ + 0.3) dens *= mix(0.02, 1.0, smoothstep(1.3, 3.0, length(q - o - to / far_ * on)));\n"
    "        }\n"
    "        if (dens > 0.01) {\n"
    "            float shade = exp(-(water(q + sun * 0.35, 0) + water(q + sun * 0.9, 0)) * 1.1);\n"
    "            float air = smoothstep(0.02, 0.4, q.y / uDrop);\n"
    "            vec3 base = mix(uColor, white, air * 0.55 + 0.45 * shade * dens);\n"
    "            vec3 light = uAmbient * 1.5 + uSunColor * (0.15 + 0.75 * shade + back);\n"
    "            float a = 1.0 - exp(-dens * step_ * 2.6);\n"
    "            sum += base * light * a * through;\n"
    "            through *= 1.0 - a;\n"
    "        }\n"
    "        t += step_;\n"
    "    }\n"
    "    float alpha = 1.0 - through;\n"
    "    if (alpha < 0.01) discard;\n"
    "    FragColor = vec4(fog(sum / alpha, uCamPos + rd * enter), alpha);\n"
    "}\n";

/* MIST. position = center of the foot; attr = (corner x, corner y, seed). Each cloud lives in a loop: born at the foot,
   it rises, spreads and fades. */
static const char *ca_mist_vert =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec3 attr;\n"
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "uniform float uTime;\n"
    "uniform float uDrop;\n"
    "uniform float uWidth;\n"
    "uniform float uMist;\n"
    "uniform vec3 uOut;\n"
    "out vec3 vAttr;\n"
    "out float vLife;\n"
    "out vec3 vWorld;\n"
    "out vec4 vClip;\n"
    "void main() {\n"
    "    float seed = attr.z;\n"
    "    float life = fract(uTime * 0.075 * (0.75 + 0.5 * fract(seed * 7.13)) + seed);\n"
    "    vec3 side = vec3(-uOut.z, 0.0, uOut.x);\n"
    "    float across = (fract(seed * 3.71) - 0.5) * uWidth * 1.1;\n"
    /* the big ones (uMist > 1) raise a much taller column of spray, visible from afar */ \
    "    float big = clamp(uMist - 1.0, 0.0, 1.5);\n"
    "    float h = clamp(uDrop, 4.0, 60.0 + 70.0 * big);\n"
    "    vec3 c = position + side * across * (1.0 + life * 0.7)\n"
    "           + uOut * (1.0 + life * h * 0.30 * (0.6 + 0.8 * fract(seed * 5.3)))\n"
    "           + vec3(0.0, -0.6 + life * h * (0.40 + 0.35 * big * fract(seed * 2.9)), 0.0);\n"
    "    float size = (uWidth * 0.16 + h * 0.045) * (0.40 + life * 1.4) * (0.6 + 0.4 * uMist);\n"
    "    vec3 right = vec3(uView[0][0], uView[1][0], uView[2][0]);\n"
    "    vec3 up    = vec3(uView[0][1], uView[1][1], uView[2][1]);\n"
    "    vec3 p = c + (right * attr.x + up * attr.y) * size;\n"
    "    vAttr = attr; vLife = life; vWorld = p;\n"
    "    vClip = uProjection * uView * vec4(p, 1.0);\n"
    "    gl_Position = vClip;\n"
    "}\n";

static const char *ca_mist_frag =
    "#version 330 core\n"
    "in vec3 vAttr;\n"
    "in float vLife;\n"
    "in vec3 vWorld;\n"
    "in vec4 vClip;\n"
    "out vec4 FragColor;\n"
    CA_COMMON
    "uniform float uTime;\n"
    "uniform float uMist;\n"
    "uniform vec3 uSunColor;\n"
    "uniform vec3 uAmbient;\n"
    "uniform vec3 uSunDir;\n"
    "void main() {\n"
    "    vec2 q = vAttr.xy;\n"
    "    float r = length(q);\n"
    "    if (r > 1.0) discard;\n"
    /* wisps, not balls: the noise cuts the outline and drifts upwards */
    "    float n = fbm(q * 1.9 + vAttr.z * 31.0 + vec2(0.0, -uTime * 0.15));\n"
    "    float puff = smoothstep(1.0, 0.0, r + (0.5 - n) * 0.7);\n"
    "    puff *= puff;\n"
    "    float a = puff * pow(sin(vLife * 3.14159), 0.8) * 0.26 * uMist;\n"
    "    a *= soft(vClip, vWorld, 4.0);\n"
    "    if (a < 0.004) discard;\n"
    "    vec3 col = vec3(0.93, 0.96, 1.0) * (uAmbient * 1.6 + uSunColor * 0.55);\n"
    /* RAINBOW: with the sun behind, the spray seen at ~42 degrees from the antisolar point gets tinted
       (red outside, violet inside). Only with sun and where the mist is dense. */
    "    vec3 vd = normalize(vWorld - uCamPos);\n"
    "    float ang = degrees(acos(clamp(dot(vd, -normalize(uSunDir)), -1.0, 1.0)));\n"
    "    float o = (ang - 41.0) / 1.1;\n"
    "    vec3 rb = clamp(vec3(1.2 - abs(o - 1.1), 1.2 - abs(o - 0.1), 1.2 - abs(o + 0.9)), 0.0, 1.0);\n"
    "    float band = (1.0 - smoothstep(1.4, 2.4, abs(o))) * clamp(normalize(uSunDir).y * 4.0 + 0.3, 0.0, 1.0) * clamp(uMist - 0.8, 0.0, 1.0);\n"
    "    col = mix(col, rb * uSunColor * 1.6, band * 0.75);\n"
    "    a = min(a * (1.0 + band * 0.8), 1.0);\n"
    "    FragColor = vec4(fog(col, vWorld), a);\n"
    "}\n";

/* FOOT. Horizontal disc over the pool; attr = (local x, z in meters, radius) */
static const char *ca_foam_frag =
    "#version 330 core\n"
    "in vec3 vAttr;\n"
    "in vec3 vWorld;\n"
    "in vec4 vClip;\n"
    "out vec4 FragColor;\n"
    CA_COMMON
    "uniform float uTime;\n"
    "uniform float uFoam;\n"
    "uniform vec3 uSunColor;\n"
    "uniform vec3 uAmbient;\n"
    "void main() {\n"
    "    vec2 p = vAttr.xy;\n"
    "    float R = vAttr.z;\n"
    "    float r = length(p) / R;\n"
    "    if (r > 1.0) discard;\n"
    "    float rings = 0.5 + 0.5 * sin(length(p) * 1.6 - uTime * 4.2);\n"
    "    float n = fbm(p * 0.55 + vec2(uTime * 0.25, -uTime * 0.18));\n"
    "    float n2 = fbm(p * 1.4 - vec2(uTime * 0.4, uTime * 0.1) + 7.0);\n"
    /* foam in wisps (not a plate): moving noise, denser at the center, and ripples leaving the impact */
    "    float foam = smoothstep(0.50, 0.80, n * 0.55 + n2 * 0.45 + (1.0 - r) * 0.35);\n"
    "    float a = foam * (1.0 - smoothstep(0.35, 1.0, r)) * 0.60 * uFoam;\n"
    "    a += rings * smoothstep(0.65, 0.85, n2) * (1.0 - r) * 0.25 * uFoam;\n"
    "    if (a < 0.01) discard;\n"
    "    vec3 col = vec3(0.95, 0.97, 1.0) * (uAmbient * 1.6 + uSunColor * 0.7);\n"
    "    FragColor = vec4(fog(col, vWorld), clamp(a, 0.0, 1.0));\n"
    "}\n";

/* ---- estado ------------------------------------------------------------------------------------------------- */

typedef struct {
    int active, dirty;
    float x, y, z, dx, dz, width, drop;
    float caudal, mist, foam;
    float thick;                   /* 0 = drawn as sheets; else a body of water this thick (half, m) */
    float box_min[CA_SLICES][3], box_max[CA_SLICES][3];   /* (a, h, b) */
    int n_volume;
    float hit[3], hit_r;           /* the obstacle, in the world; radius 0 = none */
    float color[3];
    float fall_t;                  /* seconds of fall */
    float launch;                  /* m/s at which it is thrown off the edge; 0 = from the flow */
    float land[3];                 /* where it falls (center of the foot) */
    struct rhi_geometry *geo; struct rhi_buffer *vb;
    int n_curtain, n_mist, n_foam; /* vertices of each part (in that order in the buffer) */
} Cascade;

static struct {
    int inited, failed;
    G3DShaderProgram *curtain, *mist, *foam, *volume;
    Cascade c[G3D_MAX_CASCADES];
    int curtains_done;             /* the curtains were already drawn this frame (before the copy for the water) */
} CA;

static void ca_free_geo(Cascade *c) {
    if (c->geo) rhi_geometry_destroy(c->geo);
    if (c->vb) rhi_buffer_destroy(c->vb);
    c->geo = NULL; c->vb = NULL;
}

static void put(float *v, int *n, float x, float y, float z, float a, float b, float cc) {
    float *p = &v[(*n) * 6];
    p[0] = x; p[1] = y; p[2] = z; p[3] = a; p[4] = b; p[5] = cc;
    (*n)++;
}

/* The three meshes of a waterfall in a single buffer (position + 3 values per vertex). */
/* Launch speed: that of the flow (a river reaching the edge) or the one set with g3d_cascade_set_launch (a
 * jet that arcs over whatever is below, a road for example). */
static float ca_v0(const Cascade *c) { return c->launch > 0.0f ? c->launch : 1.0f + 1.4f * c->caudal; }

static void ca_build(Cascade *c) {
    ca_free_geo(c);
    float dl = sqrtf(c->dx * c->dx + c->dz * c->dz);
    float ox = dl > 1e-4f ? c->dx / dl : 0.0f, oz = dl > 1e-4f ? c->dz / dl : 1.0f;
    float px = -oz, pz = ox;                          /* across */
    float T = sqrtf(2.0f * fmaxf(c->drop, 0.5f) / CA_G);
    float v0 = ca_v0(c);                              /* speed at which it leaves the edge */
    c->fall_t = T;
    c->land[0] = c->x + ox * v0 * T * 1.1f;
    c->land[1] = c->y - c->drop;
    c->land[2] = c->z + oz * v0 * T * 1.1f;

    int nc = CA_LAYERS * CA_ROWS * CA_COLS * 6, nm = CA_PUFFS * 6, nf = 6, nv = CA_SLICES * 36;
    float *v = (float *)malloc((size_t)(nc + nm + nf + nv) * 6 * sizeof(float));
    if (!v) return;
    int n = 0;
    static const float wscale[CA_LAYERS] = { 0.80f, 1.00f, 1.14f };   /* nucleo, chorros, hebras */
    static const float vscale[CA_LAYERS] = { 1.00f, 1.10f, 1.25f };
    static const float fwd[CA_LAYERS]    = { 0.00f, 0.35f, 0.85f };
    for (int L = 0; L < CA_LAYERS; L++) {
        for (int j = 0; j < CA_ROWS; j++) {
            for (int i = 0; i < CA_COLS; i++) {
                for (int k = 0; k < 6; k++) {
                    static const int di[6] = { 0, 1, 1, 0, 1, 0 }, dj[6] = { 0, 0, 1, 0, 1, 1 };
                    float u = (float)(i + di[k]) / CA_COLS, s = (float)(j + dj[k]) / CA_ROWS;
                    float t = s * T;
                    float a = (u - 0.5f) * c->width * wscale[L] * (1.0f + 0.45f * s * s);   /* it spreads as it falls */
                    float out = v0 * vscale[L] * t + fwd[L] * (0.25f + s);
                    float y = c->y - 0.5f * CA_G * t * t;
                    put(v, &n, c->x + px * a + ox * out, y, c->z + pz * a + oz * out, u, s, a + L * 3.1f);
                }
            }
        }
    }
    c->n_curtain = n;
    for (int q = 0; q < CA_PUFFS; q++) {              /* clouds: 6 vertices with the same seed */
        float seed = (float)q / CA_PUFFS + 0.137f * (float)(q % 5);
        static const float cx[6] = { -1, 1, 1, -1, 1, -1 }, cy[6] = { -1, -1, 1, -1, 1, 1 };
        for (int k = 0; k < 6; k++) put(v, &n, c->land[0], c->land[1], c->land[2], cx[k], cy[k], seed - floorf(seed));
    }
    c->n_mist = n - c->n_curtain;
    {
        float R = c->width * 0.75f + c->drop * 0.12f;
        static const float cx[6] = { -1, 1, 1, -1, 1, -1 }, cz[6] = { -1, -1, 1, -1, 1, 1 };
        for (int k = 0; k < 6; k++)
            put(v, &n, c->land[0] + cx[k] * R, c->land[1] + 0.06f, c->land[2] + cz[k] * R, cx[k] * R, cz[k] * R, R);
    }
    c->n_foam = n - c->n_curtain - c->n_mist;
    for (int q = 0; q < CA_SLICES; q++) {             /* the boxes of the volume */
        float h0 = c->drop * (float)(q * q) / (CA_SLICES * CA_SLICES);
        float h1 = c->drop * (float)((q + 1) * (q + 1)) / (CA_SLICES * CA_SLICES);
        int last = h1 > c->drop - 3.5f;                /* the foot spreads */
        float thick = c->thick * (0.55f + sqrtf(h1 / c->drop)) * (last ? 3.0f : 1.35f);
        float half = c->width * 0.5f * (1.0f + 0.4f * sqrtf(h1 / c->drop)) * (last ? 2.8f : 2.0f);
        float *lo = c->box_min[q], *hi = c->box_max[q];
        float a0 = v0 * sqrtf(2.0f * h0 / CA_G), a1 = v0 * sqrtf(2.0f * h1 / CA_G);
        float s0 = v0 / sqrtf(2.0f * CA_G * fmaxf(h0, 0.3f));      /* the arc is flat near the lip: wider there */
        lo[0] = fmaxf(-0.4f, a0 - thick * sqrtf(1.0f + s0 * s0)); hi[0] = a1 + thick * 1.4f;
        lo[1] = q == 0 ? -0.3f - c->thick : h0; hi[1] = h1;
        lo[2] = -half; hi[2] = half;
        static const int face[36] = { 0,1,3, 0,3,2,  4,6,7, 4,7,5,  0,4,5, 0,5,1,  2,3,7, 2,7,6,  0,2,6, 0,6,4,  1,5,7, 1,7,3 };
        for (int k = 0; k < 36; k++) {
            int m = face[k];
            float a = m & 1 ? hi[0] : lo[0], h = m & 2 ? hi[1] : lo[1], b = m & 4 ? hi[2] : lo[2];
            put(v, &n, c->x + ox * a + px * b, c->y - h, c->z + oz * a + pz * b, 0.0f, 0.0f, 0.0f);
        }
    }
    c->n_volume = n - c->n_curtain - c->n_mist - c->n_foam;
    int comps[2] = { 3, 3 };
    c->geo = rhi_geometry_create_floats(RHI_USAGE_STATIC, v, (size_t)n * 6 * sizeof(float), 2, comps, &c->vb);
    free(v);
    c->dirty = 0;
}

static Cascade *ca_get(int id) {
    if (id < 0 || id >= G3D_MAX_CASCADES || !CA.c[id].active) return NULL;
    return &CA.c[id];
}

int g3d_cascade_add(float x, float y, float z, float dx, float dz, float width, float drop) {
    for (int i = 1; i < G3D_MAX_CASCADES; i++) {
        Cascade *c = &CA.c[i];
        if (c->active) continue;
        memset(c, 0, sizeof(*c));
        c->active = 1; c->dirty = 1;
        c->x = x; c->y = y; c->z = z; c->dx = dx; c->dz = dz;
        c->width = width > 0.5f ? width : 0.5f;
        c->drop = drop > 0.5f ? drop : 0.5f;
        c->caudal = 1.0f; c->mist = 1.0f; c->foam = 1.0f;
        c->color[0] = 0.55f; c->color[1] = 0.72f; c->color[2] = 0.76f;
        return i;
    }
    return -1;
}

void g3d_cascade_set_style(int id, float caudal, float niebla, float espuma) {
    Cascade *c = ca_get(id); if (!c) return;
    c->caudal = fminf(fmaxf(caudal, 0.1f), 2.5f);
    c->mist = fmaxf(niebla, 0.0f);
    c->foam = fmaxf(espuma, 0.0f);
    c->dirty = 1;                                     /* the flow changes the parabola */
}

void g3d_cascade_set_volume(int id, float thickness) {
    Cascade *c = ca_get(id); if (!c) return;
    c->thick = fminf(fmaxf(thickness, 0.0f), 4.0f);
    c->dirty = 1;
}

void g3d_cascade_set_obstacle(int id, float x, float y, float z, float radius) {
    Cascade *c = ca_get(id); if (!c) return;
    c->hit[0] = x; c->hit[1] = y; c->hit[2] = z;
    c->hit_r = fmaxf(radius, 0.0f);
}

void g3d_cascade_set_launch(int id, float speed) {
    Cascade *c = ca_get(id); if (!c) return;
    c->launch = fmaxf(speed, 0.0f);
    c->dirty = 1;
}

void g3d_cascade_set_color(int id, float r, float g, float b) {
    Cascade *c = ca_get(id); if (!c) return;
    c->color[0] = r; c->color[1] = g; c->color[2] = b;
}

void g3d_cascade_remove(int id) {
    Cascade *c = ca_get(id); if (!c) return;
    ca_free_geo(c); c->active = 0;
}

void g3d_cascade_clear(void) {
    for (int i = 0; i < G3D_MAX_CASCADES; i++) if (CA.c[i].active) g3d_cascade_remove(i);
}

int g3d_cascade_count(void) {
    int n = 0;
    for (int i = 0; i < G3D_MAX_CASCADES; i++) n += CA.c[i].active;
    return n;
}

static void ca_common_uniforms(G3DShaderProgram *sh, G3DCamera *cam, Mat4 view, Mat4 proj, Mat4 invvp,
                               int has_depth, const float sc[3], const float amb[3], float t) {
    g3d_shader_use(sh);
    g3d_shader_set_mat4(sh, "uView", view);
    g3d_shader_set_mat4(sh, "uProjection", proj);
    g3d_shader_set_mat4(sh, "uInvViewProj", invvp);
    g3d_shader_set_vec3(sh, "uCamPos", cam->position);
    g3d_shader_set_float(sh, "uTime", t);
    g3d_shader_set_vec3(sh, "uSunColor", vec3_make(sc[0], sc[1], sc[2]));
    g3d_shader_set_vec3(sh, "uAmbient", vec3_make(amb[0], amb[1], amb[2]));
    g3d_shader_set_int(sh, "uHasDepth", has_depth);
    if (has_depth) { g3d_renderer_bind_scene_depth(2); g3d_shader_set_int(sh, "uDepthTex", 2); }
    int fen = 0; Vec3 fcol = vec3_make(0.7f, 0.78f, 0.88f); float fst = 0.0f, fnd = 1.0f;
    g3d_renderer_get_fog(&fen, &fcol, &fst, &fnd);
    g3d_shader_set_int(sh, "uFogEnabled", fen);
    g3d_shader_set_vec3(sh, "uFogColor", fcol);
    g3d_shader_set_float(sh, "uFogStart", fst);
    g3d_shader_set_float(sh, "uFogEnd", fnd);
}

/* What both calls of the frame share: shaders, matrices, light and meshes up to date. 0 = nothing to draw. */
typedef struct { Mat4 view, proj, invvp; float t; int has_depth; float sd[3], sc[3], amb[3]; } CaFrame;

static int ca_begin(G3DCamera *camera, int flip_y, CaFrame *F) {
    if (!camera || CA.failed) return 0;
    int any = 0;
    for (int i = 0; i < G3D_MAX_CASCADES; i++) any |= CA.c[i].active;
    if (!any) return 0;
    if (!CA.inited) {
        CA.curtain = g3d_shader_create(ca_vert, ca_curtain_frag);
        CA.mist = g3d_shader_create(ca_mist_vert, ca_mist_frag);
        CA.foam = g3d_shader_create(ca_vert, ca_foam_frag);
        CA.volume = g3d_shader_create(ca_vert, ca_volume_frag);
        if (!CA.curtain || !CA.mist || !CA.foam || !CA.volume) { CA.failed = 1; g3d_log(G3D_LOG_ERROR, "cascade: shader failed\n"); return 0; }
        CA.inited = 1;
    }
    F->view = g3d_camera_get_view(camera);
    F->proj = g3d_camera_get_projection(camera);
    if (flip_y) { F->proj.m[1] = -F->proj.m[1]; F->proj.m[5] = -F->proj.m[5]; F->proj.m[9] = -F->proj.m[9]; F->proj.m[13] = -F->proj.m[13]; }
    F->invvp = mat4_inverse(mat4_multiply(F->proj, F->view));
    F->t = (float)g3d_ticks() / 1000.0f;
    F->has_depth = g3d_renderer_scene_depth_texture() != 0;
    /* a body of water marches its own rays: it needs this frame's depth to stop at the ground */
    for (int i = 0; i < G3D_MAX_CASCADES; i++)
        if (CA.c[i].active && CA.c[i].thick > 0.0f) { F->has_depth = g3d_renderer_fresh_scene_depth(); break; }
    memset(F->sd, 0, sizeof F->sd); memset(F->sc, 0, sizeof F->sc); memset(F->amb, 0, sizeof F->amb);
    g3d_sky_get_sun(F->sd, F->sc);
    g3d_sky_get_ambient(F->amb);
    if (F->sd[0] * F->sd[0] + F->sd[1] * F->sd[1] + F->sd[2] * F->sd[2] < 1e-6f) { F->sd[0] = 0.35f; F->sd[1] = 0.82f; F->sd[2] = 0.45f; }
    if (F->sc[0] + F->sc[1] + F->sc[2] < 1e-4f && F->amb[0] + F->amb[1] + F->amb[2] < 1e-4f) {
        F->sc[0] = 1.0f; F->sc[1] = 0.97f; F->sc[2] = 0.92f; F->amb[0] = 0.22f; F->amb[1] = 0.27f; F->amb[2] = 0.33f;
    }
    for (int i = 0; i < G3D_MAX_CASCADES; i++) if (CA.c[i].active && CA.c[i].dirty) ca_build(&CA.c[i]);
    rhi_set_blend(RHI_BLEND_ALPHA);
    rhi_set_depth_test(1);
    rhi_set_depth_write(0);
    rhi_set_cull(RHI_CULL_NONE);
    return 1;
}

static void ca_end(void) {
    rhi_geometry_unbind();
    rhi_set_depth_write(1);
    rhi_set_blend(RHI_BLEND_NONE);
}

static void ca_draw_curtains(G3DCamera *camera, const CaFrame *F) {
    ca_common_uniforms(CA.curtain, camera, F->view, F->proj, F->invvp, F->has_depth, F->sc, F->amb, F->t);
    g3d_shader_set_vec3(CA.curtain, "uSunDir", vec3_make(F->sd[0], F->sd[1], F->sd[2]));
    for (int i = 0; i < G3D_MAX_CASCADES; i++) {
        Cascade *c = &CA.c[i];
        if (!c->active || !c->geo || c->thick > 0.0f) continue;
        float dl = sqrtf(c->dx * c->dx + c->dz * c->dz);
        g3d_shader_set_vec3(CA.curtain, "uOut", dl > 1e-4f ? vec3_make(c->dx / dl, 0.0f, c->dz / dl) : vec3_make(0, 0, 1));
        g3d_shader_set_float(CA.curtain, "uFallT", c->fall_t);
        g3d_shader_set_float(CA.curtain, "uCaudal", c->caudal);
        g3d_shader_set_vec3(CA.curtain, "uColor", vec3_make(c->color[0], c->color[1], c->color[2]));
        int per = CA_ROWS * CA_COLS * 6;
        for (int L = CA_LAYERS - 1; L >= 0; L--) {    /* outside in: the strands stay in front of the core */
            g3d_shader_set_float(CA.curtain, "uLayer", (float)L);
            rhi_draw(c->geo, RHI_TOPO_TRIANGLES, (uint32_t)(L * per), (uint32_t)per);
        }
    }
}

static void ca_draw_volumes(G3DCamera *camera, const CaFrame *F) {
    ca_common_uniforms(CA.volume, camera, F->view, F->proj, F->invvp, F->has_depth, F->sc, F->amb, F->t);
    g3d_shader_set_vec3(CA.volume, "uSunDir", vec3_make(F->sd[0], F->sd[1], F->sd[2]));
    if (F->has_depth) rhi_set_depth_test(0);          /* the shader stops at the scene itself */
    for (int i = 0; i < G3D_MAX_CASCADES; i++) {
        Cascade *c = &CA.c[i];
        if (!c->active || !c->geo || c->thick <= 0.0f) continue;
        float dl = sqrtf(c->dx * c->dx + c->dz * c->dz);
        g3d_shader_set_vec3(CA.volume, "uOut", dl > 1e-4f ? vec3_make(c->dx / dl, 0.0f, c->dz / dl) : vec3_make(0, 0, 1));
        g3d_shader_set_vec3(CA.volume, "uEdge", vec3_make(c->x, c->y, c->z));
        g3d_shader_set_float(CA.volume, "uSpeed", ca_v0(c));
        g3d_shader_set_float(CA.volume, "uWidth", c->width);
        g3d_shader_set_float(CA.volume, "uDrop", c->drop);
        g3d_shader_set_float(CA.volume, "uThick", c->thick);
        {
            float ox = dl > 1e-4f ? c->dx / dl : 0.0f, oz = dl > 1e-4f ? c->dz / dl : 1.0f;
            float rx = c->hit[0] - c->x, rz = c->hit[2] - c->z;
            g3d_shader_set_vec3(CA.volume, "uHit", vec3_make(rx * ox + rz * oz, c->y - c->hit[1], -rx * oz + rz * ox));
            g3d_shader_set_float(CA.volume, "uHitR", c->hit_r);
        }
        g3d_shader_set_float(CA.volume, "uCaudal", c->caudal);
        g3d_shader_set_vec3(CA.volume, "uColor", vec3_make(c->color[0], c->color[1], c->color[2]));
        /* the pieces farthest from the eye first */
        float eye = c->y - camera->position.y;
        int order[CA_SLICES];
        for (int q = 0; q < CA_SLICES; q++) order[q] = q;
        for (int q = 1; q < CA_SLICES; q++)
            for (int k = q; k > 0; k--) {
                float da = fabsf((c->box_min[order[k]][1] + c->box_max[order[k]][1]) * 0.5f - eye);
                float db = fabsf((c->box_min[order[k - 1]][1] + c->box_max[order[k - 1]][1]) * 0.5f - eye);
                if (da <= db) break;
                int t = order[k]; order[k] = order[k - 1]; order[k - 1] = t;
            }
        int first = c->n_curtain + c->n_mist + c->n_foam;
        for (int k = 0; k < CA_SLICES; k++) {
            int q = order[k];
            g3d_shader_set_vec3(CA.volume, "uBoxMin", vec3_make(c->box_min[q][0], c->box_min[q][1], c->box_min[q][2]));
            g3d_shader_set_vec3(CA.volume, "uBoxMax", vec3_make(c->box_max[q][0], c->box_max[q][1], c->box_max[q][2]));
            rhi_draw(c->geo, RHI_TOPO_TRIANGLES, (uint32_t)(first + q * 36), 36);
        }
    }
    rhi_set_depth_test(1);
}

/* The pool belongs to the water field: the impact is drawn by the surface itself (g3d_cascade_impacts), and the foam
   disc on top of it here only covered it. */
static int ca_lands_in_field(const Cascade *c) {
    if (!g3d_waterfield_active()) return 0;
    float l = g3d_waterfield_level_at(c->land[0], c->land[2]);
    return l > G3D_NO_WATER_TEST && fabsf(l - c->land[1]) < 3.0f;
}

void g3d_cascade_render_curtains(G3DCamera *camera, int flip_y) {
    CaFrame F;
    if (!ca_begin(camera, flip_y, &F)) return;
    ca_draw_curtains(camera, &F);
    ca_draw_volumes(camera, &F);
    ca_end();
    CA.curtains_done = 1;
}

int g3d_cascade_impacts(float *out, int max, float camx, float camz) {
    int n = 0;
    float dist[64];
    if (max > 64) max = 64;
    for (int i = 0; i < G3D_MAX_CASCADES && max > 0; i++) {
        Cascade *c = &CA.c[i];
        if (!c->active) continue;
        if (c->dirty) {                               /* the foot comes from the parabola: compute it without the mesh */
            float dl = sqrtf(c->dx * c->dx + c->dz * c->dz);
            float ox = dl > 1e-4f ? c->dx / dl : 0.0f, oz = dl > 1e-4f ? c->dz / dl : 1.0f;
            float T = sqrtf(2.0f * fmaxf(c->drop, 0.5f) / CA_G), v0 = ca_v0(c);
            c->land[0] = c->x + ox * v0 * T * 1.1f; c->land[1] = c->y - c->drop; c->land[2] = c->z + oz * v0 * T * 1.1f;
        }
        float ddx = c->land[0] - camx, ddz = c->land[2] - camz, d2 = ddx * ddx + ddz * ddz;
        int at = n;
        if (n == max) { if (d2 >= dist[n - 1]) continue; at = n - 1; } else n++;
        while (at > 0 && dist[at - 1] > d2) { dist[at] = dist[at - 1]; memcpy(&out[at * 8], &out[(at - 1) * 8], 8 * sizeof(float)); at--; }
        float dl = sqrtf(c->dx * c->dx + c->dz * c->dz);
        float ox = dl > 1e-4f ? c->dx / dl : 0.0f, oz = dl > 1e-4f ? c->dz / dl : 1.0f;
        float hw = c->width * 0.5f * (1.0f + 0.45f) * 0.8f;   /* the curtain spreads as it falls */
        float *o = &out[at * 8];
        dist[at] = d2;
        o[0] = c->land[0]; o[1] = c->land[1]; o[2] = c->land[2];
        o[3] = (3.0f + 0.10f * c->drop + 0.12f * c->width) * (0.6f + 0.4f * c->caudal);
        o[4] = c->caudal; o[5] = c->foam;
        o[6] = -oz * hw; o[7] = ox * hw;
    }
    return n;
}

void g3d_cascade_render(G3DCamera *camera, int flip_y) {
    CaFrame F;
    int curtains = !CA.curtains_done;
    CA.curtains_done = 0;
    if (!ca_begin(camera, flip_y, &F)) return;

    /* 1) foam at the foot (lowest), 2) curtains, 3) mist above everything */
    ca_common_uniforms(CA.foam, camera, F.view, F.proj, F.invvp, F.has_depth, F.sc, F.amb, F.t);
    for (int i = 0; i < G3D_MAX_CASCADES; i++) {
        Cascade *c = &CA.c[i];
        if (!c->active || !c->geo || c->foam <= 0.0f || ca_lands_in_field(c)) continue;
        g3d_shader_set_float(CA.foam, "uFoam", c->foam);
        rhi_draw(c->geo, RHI_TOPO_TRIANGLES, (uint32_t)(c->n_curtain + c->n_mist), (uint32_t)c->n_foam);
    }

    if (curtains) { ca_draw_curtains(camera, &F); ca_draw_volumes(camera, &F); }

    ca_common_uniforms(CA.mist, camera, F.view, F.proj, F.invvp, F.has_depth, F.sc, F.amb, F.t);
    g3d_shader_set_vec3(CA.mist, "uSunDir", vec3_make(F.sd[0], F.sd[1], F.sd[2]));
    for (int i = 0; i < G3D_MAX_CASCADES; i++) {
        Cascade *c = &CA.c[i];
        if (!c->active || !c->geo || c->mist <= 0.0f) continue;
        float dl = sqrtf(c->dx * c->dx + c->dz * c->dz);
        g3d_shader_set_vec3(CA.mist, "uOut", dl > 1e-4f ? vec3_make(c->dx / dl, 0.0f, c->dz / dl) : vec3_make(0, 0, 1));
        g3d_shader_set_float(CA.mist, "uDrop", c->drop);
        g3d_shader_set_float(CA.mist, "uWidth", c->width);
        g3d_shader_set_float(CA.mist, "uMist", c->mist);
        rhi_draw(c->geo, RHI_TOPO_TRIANGLES, (uint32_t)c->n_curtain, (uint32_t)c->n_mist);
    }
    ca_end();
}

void g3d_cascade_shutdown(void) {
    g3d_cascade_clear();
    if (CA.curtain) g3d_shader_free(CA.curtain);
    if (CA.mist) g3d_shader_free(CA.mist);
    if (CA.foam) g3d_shader_free(CA.foam);
    if (CA.volume) g3d_shader_free(CA.volume);
    CA.curtain = CA.mist = CA.foam = CA.volume = NULL;
    CA.inited = 0; CA.failed = 0;
}

#else /* VITA */

int  g3d_cascade_add(float x, float y, float z, float dx, float dz, float w, float d) { (void)x; (void)y; (void)z; (void)dx; (void)dz; (void)w; (void)d; return -1; }
void g3d_cascade_set_style(int id, float a, float b, float c) { (void)id; (void)a; (void)b; (void)c; }
void g3d_cascade_set_launch(int id, float s) { (void)id; (void)s; }
void g3d_cascade_set_volume(int id, float t) { (void)id; (void)t; }
void g3d_cascade_set_obstacle(int id, float x, float y, float z, float r) { (void)id; (void)x; (void)y; (void)z; (void)r; }
void g3d_cascade_set_color(int id, float r, float g, float b) { (void)id; (void)r; (void)g; (void)b; }
void g3d_cascade_remove(int id) { (void)id; }
void g3d_cascade_clear(void) {}
int  g3d_cascade_count(void) { return 0; }
void g3d_cascade_render(G3DCamera *c, int f) { (void)c; (void)f; }
void g3d_cascade_render_curtains(G3DCamera *c, int f) { (void)c; (void)f; }
int  g3d_cascade_impacts(float *o, int m, float x, float z) { (void)o; (void)m; (void)x; (void)z; return 0; }
void g3d_cascade_shutdown(void) {}

#endif
