/*
 * libmod_3d_cloud_glsl.h - shared GLSL for world-space low clouds.
 *
 * Used by BOTH the renderer's fullscreen volumetric cloud pass and the scene
 * shader's cloud-shadow term, so the density field they sample is identical.
 *
 * The host shader must ALSO declare: uniform float uTime; uniform vec3 uSunDir;
 */
#ifndef __LIBMOD_3D_CLOUD_GLSL_H
#define __LIBMOD_3D_CLOUD_GLSL_H

#define G3D_CLOUD_GLSL \
    "uniform float uCloudCover; uniform float uCloudSpeed;\n" \
    "uniform float uCloudBase;  uniform float uCloudThick;\n" \
    "uniform vec4 uCloudHole0A; uniform vec4 uCloudHole0B; uniform vec4 uCloudHole1A; uniform vec4 uCloudHole1B;\n" \
    "float holeDist(vec3 p, vec4 A, vec4 B){ vec3 ab=B.xyz-A.xyz; float h=clamp(dot(p-A.xyz,ab)/max(dot(ab,ab),1e-4),0.0,1.0);\n" \
    "  return length(p-A.xyz-ab*h); }\n" \
    "/* holes punched through the clouds (g3d_cloud_hole): a tube from A.xyz to B.xyz of radius A.w, ragged by 'n' */\n" \
    "float cloudHoles(vec3 p, float n){ float k=1.0;\n" \
    "  if (uCloudHole0A.w>0.0){ float r=uCloudHole0A.w*(0.75+0.5*n); k*=smoothstep(r*0.55,r*1.05,holeDist(p,uCloudHole0A,uCloudHole0B)); }\n" \
    "  if (uCloudHole1A.w>0.0){ float r=uCloudHole1A.w*(0.75+0.5*n); k*=smoothstep(r*0.55,r*1.05,holeDist(p,uCloudHole1A,uCloudHole1B)); }\n" \
    "  return k; }\n" \
    "/* glow of the edges of a hole while it is hot (B.w): the fire that went through lights them from inside */\n" \
    "float cloudHoleHeat(vec3 p){ float h=0.0;\n" \
    "  if (uCloudHole0A.w>0.0 && uCloudHole0B.w>0.0) h+=uCloudHole0B.w*(1.0-smoothstep(uCloudHole0A.w*0.8,uCloudHole0A.w*2.2,holeDist(p,uCloudHole0A,uCloudHole0B)));\n" \
    "  if (uCloudHole1A.w>0.0 && uCloudHole1B.w>0.0) h+=uCloudHole1B.w*(1.0-smoothstep(uCloudHole1A.w*0.8,uCloudHole1A.w*2.2,holeDist(p,uCloudHole1A,uCloudHole1B)));\n" \
    "  return h; }\n" \
    "/* cloud shadow on the scene: the transmittance map made by the cloud pass (g3d_renderer_cloud_shadow_pass),\n" \
    "   looked up where the ray towards the sun from wp crosses height 0. uCloudShadowArea: centre x, z, 1/size, strength */\n" \
    "uniform sampler2D uCloudShadowTex; uniform vec4 uCloudShadowArea;\n" \
    "float cloudShadow(vec3 wp){\n" \
    "  if (uCloudShadowArea.w<=0.0) return 1.0; vec3 s=normalize(uSunDir); if (s.y<0.03) return 1.0;\n" \
    "  vec2 g=wp.xz-s.xz*(wp.y/s.y); vec2 uv=(g-uCloudShadowArea.xy)*uCloudShadowArea.z+0.5;\n" \
    "  if (uv.x<0.0||uv.y<0.0||uv.x>1.0||uv.y>1.0) return 1.0;\n" \
    "  return mix(1.0, texture(uCloudShadowTex, uv).r, uCloudShadowArea.w); }\n"

/* Density of the volumetric clouds (the cloud pass and its shadow map). Needs G3D_CLOUD_GLSL before (holes).
   Shape and detail from libmod_3d_clouds.c as 2D arrays (one layer per slice; the weather map is a plain 2D): texture x,y = world x,z; layer = world y.
   uClA: cover, base (m), thickness (m), density. uClB: type, 1/shape tile, 1/detail tile, 1/weather tile.
   uClWind: shape offset xz, weather offset xz (m). uClCenter: centre of the planet (below the camera). */
#define G3D_CLOUDVOL_GLSL \
    "uniform sampler2DArray uCloudShape; uniform sampler2DArray uCloudDetail; uniform sampler2D uCloudWeather;\n" \
    "uniform vec4 uClA; uniform vec4 uClB; uniform vec4 uClWind; uniform vec3 uClCenter;\n" \
    "const float CL_R = 6360000.0; const float CL_EXT = 0.045;\n" \
    "float clRemap(float v, float a, float b, float c, float d){ return c+(v-a)/(b-a)*(d-c); }\n" \
    "vec4 clTex3(sampler2DArray s, vec3 p, float n){ float z=fract(p.z)*n-0.5; float z0=floor(z); float f=z-z0;\n" \
    "  return mix(textureLod(s, vec3(p.xy, mod(z0,n)), 0.0), textureLod(s, vec3(p.xy, mod(z0+1.0,n)), 0.0), f); }\n" \
    "/* how much cloud there is at each height of the layer, by type: stratus thin and low, cumulus to the middle,\n" \
    "   cumulonimbus all the way up */\n" \
    "float clHeightGrad(float h, float t){\n" \
    "  vec4 st=vec4(0.0,0.06,0.10,0.22), cu=vec4(0.0,0.12,0.38,0.62), cb=vec4(0.0,0.08,0.78,1.0);\n" \
    "  vec4 g = t<0.5 ? mix(st,cu,t*2.0) : mix(cu,cb,t*2.0-1.0);\n" \
    "  return smoothstep(g.x,g.y,h)*(1.0-smoothstep(g.z,g.w,h)); }\n" \
    "float clDensity(vec3 p, float hf, bool detail){\n" \
    "  if (hf<0.0||hf>1.0) return 0.0;\n" \
    "  vec4 w = textureLod(uCloudWeather, (p.xz+uClWind.zw)*uClB.w, 0.0);\n" \
    "  float cov = clamp(uClA.x*1.1+(w.r-0.55)*0.9, 0.0, 1.0); if (cov<0.01) return 0.0;\n" \
    "  float type = clamp(uClB.x+(w.g-0.5)*0.5, 0.0, 1.0);\n" \
    "  float hg = clHeightGrad(hf, type); if (hg<=0.0) return 0.0;\n" \
    "  vec4 n = clTex3(uCloudShape, vec3(p.x+uClWind.x, p.z+uClWind.y, p.y)*uClB.y, 128.0);\n" \
    "  float fbm = n.g*0.625+n.b*0.25+n.a*0.125;\n" \
    "  float base = clRemap(n.r, fbm-1.0, 1.0, 0.0, 1.0)*hg;\n" \
    "  float c2 = cov*mix(1.0, 0.8, hf);\n" \
    "  float bc = clamp(clRemap(base, 1.0-c2, 1.0, 0.0, 1.0), 0.0, 1.0)*c2*cloudHoles(p, n.r);\n" \
    "  if (!detail || bc<=0.0) return bc*uClA.w;\n" \
    "  vec4 d = clTex3(uCloudDetail, vec3(p.x+uClWind.x*1.6, p.z+uClWind.y*1.6, p.y)*uClB.z, 32.0);\n" \
    "  float dfbm = d.r*0.625+d.g*0.25+d.b*0.125;\n" \
    "  float dm = mix(dfbm, 1.0-dfbm, clamp(hf*8.0, 0.0, 1.0));\n" \
    "  return max(clRemap(bc, dm*0.32, 1.0, 0.0, 1.0), 0.0)*uClA.w; }\n"

#endif /* __LIBMOD_3D_CLOUD_GLSL_H */
