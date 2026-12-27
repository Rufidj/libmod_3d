#!/usr/bin/env python3
"""Genera libmod_3d_fsr3_shaders.h: las pasadas de computo de AMD FSR 3.1 (FidelityFX SDK v1.1.4, licencia MIT, en ffx/)
reescritas al dialecto GLSL del RHI de libmod_3d, que compila igual en OpenGL 4.3 y, via glsl2spv, en Vulkan:

  - texturas separadas + sampler (texture2D, sampler2D(t, s)) -> sampler2D combinado (cada textura lleva su muestreo)
  - bloques de constantes (cbFSR3Upscaler...) -> uniformes sueltos (el backend Vulkan los junta en su bloque)
  - imagenes: binding = unidad de imagen propia de cada pasada (GL tiene 8), formatos de 8 bits -> 16f
  - las mips de SPD que una pasada no usa no se declaran (la piramide de luma solo usa la 5)

Cada pasada se preprocesa entera con glslangValidator -E (macros, #include, #if), asi el texto que llega al driver no
depende de guardas de inclusion. Se escribe tambien la tabla de enlaces de cada pasada (nombre GLSL -> recurso FSR).

Uso: gen_fsr3.py  (desde cualquier carpeta; escribe ../src/libmod_3d_fsr3_shaders.h)"""
import os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FFX = os.path.join(os.path.dirname(HERE), 'third_party', 'fsr3')
OUT = os.path.join(os.path.dirname(HERE), 'src', 'libmod_3d_fsr3_shaders.h')

# pasada -> (fichero, definiciones extra, mips de SPD que usa)
PASSES = [
    ('PREPARE_INPUTS',        'ffx_fsr3upscaler_prepare_inputs_pass.glsl',        {}, []),
    ('LUMA_PYRAMID',          'ffx_fsr3upscaler_luma_pyramid_pass.glsl',          {}, [5]),
    ('SHADING_CHANGE_PYRAMID','ffx_fsr3upscaler_shading_change_pyramid_pass.glsl', {}, [0, 1, 2, 3, 4, 5]),
    ('SHADING_CHANGE',        'ffx_fsr3upscaler_shading_change_pass.glsl',        {}, []),
    ('PREPARE_REACTIVITY',    'ffx_fsr3upscaler_prepare_reactivity_pass.glsl',    {}, []),
    ('LUMA_INSTABILITY',      'ffx_fsr3upscaler_luma_instability_pass.glsl',      {}, []),
    ('ACCUMULATE',            'ffx_fsr3upscaler_accumulate_pass.glsl',            {}, []),
    ('ACCUMULATE_SHARPEN',    'ffx_fsr3upscaler_accumulate_pass.glsl',            {'FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING': '1'}, []),
    ('RCAS',                  'ffx_fsr3upscaler_rcas_pass.glsl',                  {}, []),
]
COMMON_DEFS = {
    'FFX_GPU': '1', 'FFX_GLSL': '1', 'FFX_HALF': '0', 'FFX_SPD_NO_WAVE_OPERATIONS': '1', 'FFX_SKIP_EXT': '1',
    'FFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT': '1',
    'FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS': '1',
    'FFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS': '0',
    'FFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH': '0',
    'FFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE': '2',
    'FFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE': '2',
}
FMT = {'r8': 'r16f', 'rgba8': 'rgba16f', 'r11f_g11f_b10f': 'rgba16f'}
INT_TYPES = {'FfxInt32x2': 'vec2', 'FfxUInt32x2': 'vec2', 'FfxUInt32': 'float', 'FfxInt32': 'float'}


def transform_callbacks(src):
    """callbacks_glsl.h de AMD -> nuestro dialecto"""
    # 1) bloques de constantes -> uniformes sueltos
    def block(m):
        name, body, inst = m.group(1), m.group(2), m.group(3)
        out, fields = [], []
        for t, f in re.findall(r'(\w+)\s+(\w+)\s*;', body):
            ut = INT_TYPES.get(t, {'FfxFloat32': 'float', 'FfxFloat32x2': 'vec2', 'FfxFloat32x4': 'vec4',
                                    'FfxUInt32x4': 'uvec4'}.get(t, t))
            out.append('uniform %s %s_%s;' % (ut, inst, f))
            fields.append((f, t, ut))
        block.fields[inst] = fields
        return '\n'.join(out)
    block.fields = {}
    src = re.sub(r'layout\s*\(\s*set\s*=\s*0\s*,\s*binding\s*=\s*\w+\s*,\s*std140\s*\)\s*uniform\s+(\w+)\s*\{([^}]*)\}\s*(\w+)\s*;',
                 block, src)
    for inst, fields in block.fields.items():
        for f, t, ut in fields:
            rep = '%s_%s' % (inst, f) if ut not in ('vec2', 'float') or t.startswith('FfxFloat') else '%s(%s_%s)' % (t, inst, f)
            src = re.sub(r'\b%s\.%s\b' % (inst, f), rep, src)
    # 2) samplers sueltos fuera; texturas -> sampler2D combinados
    src = re.sub(r'layout\s*\(\s*set\s*=\s*0\s*,\s*binding\s*=\s*100[01]\s*\)\s*uniform\s+sampler\s+\w+\s*;', '', src)
    src = re.sub(r'layout\s*\(\s*set\s*=\s*0\s*,\s*binding\s*=\s*\w+\s*\)\s*uniform\s+utexture2D\s+(\w+)\s*;', r'uniform usampler2D \1;', src)
    src = re.sub(r'layout\s*\(\s*set\s*=\s*0\s*,\s*binding\s*=\s*\w+\s*\)\s*uniform\s+texture2D\s+(\w+)\s*;', r'uniform sampler2D \1;', src)
    src = re.sub(r'sampler2D\s*\(\s*(\w+)\s*,\s*s_\w+\s*\)', r'\1', src)
    # 3) imagenes: unidad de la pasada (G3D_IMG_<recurso>) y formato que GL admite
    def img(m):
        bind, fmt, qual, ty, name = m.group(1), m.group(2), m.group(3) or '', m.group(4), m.group(5)
        fmt = (fmt or '').strip()
        fmt = FMT.get(fmt, fmt) or 'rgba16f'
        res = bind.replace('FSR3UPSCALER_BIND_UAV_', '')
        return 'layout(%s, binding = G3D_IMG_%s) %suniform %s %s;' % (fmt, res, qual, ty, name)
    src = re.sub(r'layout\s*\(\s*set\s*=\s*0\s*,\s*binding\s*=\s*(FSR3UPSCALER_BIND_UAV_\w+)\s*(?:,\s*(\w+)\s*)?(?:/\*[^*]*\*/\s*)?\)\s*((?:(?:coherent|writeonly|readonly)\s+)*)uniform\s+(u?image2D)\s+(\w+)\s*;',
                 img, src)
    # 4) mips de SPD: cada una solo si la pasada la enlaza
    src = re.sub(r'#if defined\(FSR3UPSCALER_BIND_UAV_SPD_MIPS_LEVEL_0\)\s*&&\s*\\\s*\n(\s*defined\(FSR3UPSCALER_BIND_UAV_SPD_MIPS_LEVEL_\d\)\s*&&\s*\\\s*\n)*\s*defined\(FSR3UPSCALER_BIND_UAV_SPD_MIPS_LEVEL_5\)',
                 '#if defined(FSR3UPSCALER_BIND_UAV_SPD_MIPS_LEVEL_5)', src)
    for n in range(6):
        src = re.sub(r'(layout\([^)]*G3D_IMG_SPD_MIPS_LEVEL_%d\)[^;]*;)' % n, r'#ifdef G3D_IMG_SPD_MIPS_LEVEL_%d\n\1\n#endif' % n, src)
        src = re.sub(r'(\n\s*)(LOAD|STORE)\(%d\);' % n, r'\1\n#ifdef G3D_IMG_SPD_MIPS_LEVEL_%d\n\2(%d);\n#endif' % (n, n), src)
    return src


def table(src_cb):
    """recurso -> nombre GLSL de su textura (SRV) o imagen (UAV) en las callbacks ya transformadas"""
    srv, uav = {}, {}
    for m in re.finditer(r'#if\s+defined\s*\(?\s*(FSR3UPSCALER_BIND_(SRV|UAV)_\w+)\s*\)?([\s\S]*?)#endif', src_cb):
        bind, kind, body = m.group(1), m.group(2), m.group(3)
        res = bind.replace('FSR3UPSCALER_BIND_%s_' % kind, '')
        if kind == 'SRV':
            n = re.search(r'uniform\s+u?sampler2D\s+(\w+)\s*;', body)
            if n: srv[res] = n.group(1)
    for n in re.finditer(r'G3D_IMG_(\w+)\)\s*(?:\w+\s+)*uniform\s+u?image2D\s+(\w+)\s*;', src_cb):
        uav[n.group(1)] = n.group(2)
    return srv, uav


def main():
    tmp = tempfile.mkdtemp(prefix='g3dfsr3_')
    inc = os.path.join(tmp, 'inc'); os.makedirs(os.path.join(inc, 'fsr3upscaler'))
    cb = transform_callbacks(open(os.path.join(FFX, 'gpu', 'fsr3upscaler', 'ffx_fsr3upscaler_callbacks_glsl.h')).read())
    open(os.path.join(inc, 'fsr3upscaler', 'ffx_fsr3upscaler_callbacks_glsl.h'), 'w').write(cb)
    srv_names, uav_names = table(cb)
    out = ['/* libmod_3d_fsr3_shaders.h - GENERADO por tools/gen_fsr3.py: no editar.',
           '   AMD FidelityFX Super Resolution 3.1 (FidelityFX SDK v1.1.4), Copyright (C) 2024 Advanced Micro Devices, Inc.,',
           '   licencia MIT (third_party/fsr3/LICENSE.txt). Pasadas reescritas al GLSL del RHI de libmod_3d. */',
           '#ifndef LIBMOD_3D_FSR3_SHADERS_H', '#define LIBMOD_3D_FSR3_SHADERS_H', '',
           'typedef struct { const char *glsl, *res; int unit, level; } G3DFsr3Bind;   /* level: mip de SPD (imagenes) */',
           'typedef struct { const char *name; const char *src; int ntex, nimg; G3DFsr3Bind tex[16], img[8]; int lx, ly; } G3DFsr3Pass;', '']
    entries = []
    total = 0
    for pid, fname, extra, spd in PASSES:
        p = open(os.path.join(FFX, 'passes', fname)).read()
        srvs = re.findall(r'#define\s+FSR3UPSCALER_BIND_SRV_(\w+)\s', p)
        uavs = re.findall(r'#define\s+FSR3UPSCALER_BIND_UAV_(\w+)\s', p)
        imgs = []
        for u in uavs:
            if u.startswith('SPD_MIPS_LEVEL_') and int(u[-1]) not in spd:
                continue
            imgs.append(u)
        if len(imgs) > 8:
            sys.exit('%s: %d imagenes (GL admite 8)' % (pid, len(imgs)))
        defs = dict(COMMON_DEFS); defs.update(extra)
        for i, u in enumerate(imgs): defs['G3D_IMG_' + u] = str(i)
        p2 = re.sub(r'#version.*|#extension.*', '', p)
        pf = os.path.join(tmp, pid + '.comp'); open(pf, 'w').write('#version 450\n#extension GL_GOOGLE_include_directive : require\n' + p2)
        cmd = ['glslangValidator', '-E', '-S', 'comp', '-I' + inc, '-I' + os.path.join(FFX, 'gpu'), '-I' + os.path.join(FFX, 'gpu', 'fsr3upscaler')]
        cmd += ['-D%s=%s' % kv for kv in defs.items()] + [pf]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit('%s: preprocesado fallido\n%s%s' % (pid, r.stdout[-3000:], r.stderr[-3000:]))
        body = []
        for ln in r.stdout.splitlines():
            s = ln.strip()
            if not s or s.startswith('#line') or s.startswith('#version') or s.startswith('#extension') or s.startswith('#pragma'):
                continue
            body.append(ln.rstrip())
        lx = re.search(r'local_size_x\s*=\s*(\d+)', '\n'.join(body)); ly = re.search(r'local_size_y\s*=\s*(\d+)', '\n'.join(body))
        src = '#version 430 core\n' + '\n'.join(body) + '\n'
        total += len(src)
        var = 'g3d_fsr3_src_' + pid.lower()
        out.append('static const char %s[] =' % var)
        for ln in src.splitlines():
            out.append('    "%s\\n"' % ln.replace('\\', '\\\\').replace('"', '\\"'))
        out.append(';')
        tex = []
        for s in srvs:
            if s in srv_names and re.search(r'\b%s\b' % srv_names[s], src):
                tex.append((srv_names[s], s))
        img = [(uav_names.get(u, '?'), u, i, int(u[-1]) if u.startswith('SPD_MIPS_LEVEL_') else 0) for i, u in enumerate(imgs)]
        for g, u, i, l in img:
            if g == '?': sys.exit('%s: no encuentro la imagen de %s' % (pid, u))
        if len(tex) > 16: sys.exit('%s: demasiadas texturas' % pid)
        entries.append((pid, var, tex, img, int(lx.group(1)) if lx else 8, int(ly.group(1)) if ly else 8))
    out.append('')
    out.append('enum { ' + ', '.join('G3D_FSR3_%s' % e[0] for e in entries) + ', G3D_FSR3_PASS_COUNT };')
    out.append('static const G3DFsr3Pass g3d_fsr3_passes[G3D_FSR3_PASS_COUNT] = {')
    for pid, var, tex, img, lx, ly in entries:
        t = ', '.join('{ "%s", "%s", %d, 0 }' % (g, r, i) for i, (g, r) in enumerate(tex)) or '{ 0 }'
        m = ', '.join('{ "%s", "%s", %d, %d }' % (g, r, u, l) for g, r, u, l in img) or '{ 0 }'
        out.append('    { "%s", %s, %d, %d, { %s }, { %s }, %d, %d },' % (pid, var, len(tex), len(img), t, m, lx, ly))
    out.append('};')
    out.append('#endif')
    open(OUT, 'w').write('\n'.join(out) + '\n')
    print('%s: %d pasadas, %d KB de GLSL' % (OUT, len(entries), total // 1024))


if __name__ == '__main__':
    main()
