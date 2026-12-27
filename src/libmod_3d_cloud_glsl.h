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
    "float h13(vec3 p){ p=fract(p*0.3183099+0.1); p*=17.0; return fract(p.x*p.y*p.z*(p.x+p.y+p.z)); }\n" \
    "float vn3(vec3 p){ vec3 i=floor(p), f=fract(p); f=f*f*f*(f*(f*6.0-15.0)+10.0);\n" \
    "  return mix(mix(mix(h13(i+vec3(0,0,0)),h13(i+vec3(1,0,0)),f.x), mix(h13(i+vec3(0,1,0)),h13(i+vec3(1,1,0)),f.x),f.y),\n" \
    "             mix(mix(h13(i+vec3(0,0,1)),h13(i+vec3(1,0,1)),f.x), mix(h13(i+vec3(0,1,1)),h13(i+vec3(1,1,1)),f.x),f.y), f.z); }\n" \
    "float fbm3(vec3 p){ float s=0.0,a=0.5; for(int i=0;i<3;i++){ s+=a*vn3(p); p*=2.03; a*=0.5; } return s; }\n" \
    "float lowCloudDensity(vec3 p){\n" \
    "  /* slow fields per zone: base height, coverage and shape vary; 'col' says where cumulus towers grow\n" \
    "     (up to ~3.6x the thickness, narrowing into rounded domes) and where it stays a flat layer */\n" \
    "  vec2 wind = vec2(uTime*uCloudSpeed*0.03, uTime*uCloudSpeed*0.012);\n" \
    "  vec2 q = p.xz*0.0021 + wind*0.04;\n" \
    "  float r1=vn3(vec3(q,1.3)), r3=vn3(vec3(q*0.8+11.0,3.1));\n" \
    "  float col=smoothstep(0.35,0.85,vn3(vec3(p.xz*0.009+wind*0.18,4.2)));\n" \
    "  float yb=uCloudBase + (r1-0.5)*uCloudThick*0.6 + (vn3(vec3(p.xz*0.035,7.7))-0.5)*uCloudThick*0.7;\n" \
    "  float hgt=uCloudThick*(0.45+3.4*col*col);\n" \
    "  vec3 wp = vec3(p.x*0.010, p.y*0.0065, p.z*0.010) + vec3(wind.x, 0.0, wind.y) + vec3((r3-0.5)*6.0, 0.0, (r1-0.5)*6.0);\n" \
    "  float base=fbm3(wp); float det=fbm3(wp*(4.5+2.0*r3)+2.7)*0.5;\n" \
    "  det+=(1.0-abs(2.0*fbm3(wp*24.0+9.1)-1.0))*0.2;\n" \
    "  float h=clamp((p.y-yb)/max(hgt,0.001),0.0,1.0);\n" \
    "  float grad=smoothstep(0.0,0.14,h)*(1.0-smoothstep(0.75,1.0,h));\n" \
    "  float cov=clamp(uCloudCover+(r3-0.5)*0.3+col*0.2,0.0,1.0)*(1.0-0.6*h*h*col);\n" \
    "  float d0=base-(1.0-cov*0.9);\n" \
    "  float d=(d0-det*(1.0-clamp(d0*2.5,0.0,1.0)))*grad*cloudHoles(p,base); return clamp(d*8.0,0.0,1.0); }\n" \
    "float cloudShadow(vec3 wp){\n" \
    "  if (uCloudCover<=0.0) return 1.0; vec3 s=normalize(uSunDir); if (s.y<0.05) return 1.0;\n" \
    "  float t0=(uCloudBase-0.3*uCloudThick-wp.y)/s.y, t1=(uCloudBase+4.0*uCloudThick-wp.y)/s.y; if (t1<=0.0) return 1.0; t0=max(t0,0.0);\n" \
    "  float acc=0.0; float dt=(t1-t0)/3.0; for(int i=0;i<3;i++) acc+=lowCloudDensity(wp+s*(t0+(float(i)+0.5)*dt));\n" \
    "  return mix(1.0, exp(-acc*dt*0.06), 0.85); }\n"

#endif /* __LIBMOD_3D_CLOUD_GLSL_H */
