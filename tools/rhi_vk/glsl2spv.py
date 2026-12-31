#!/usr/bin/env python3
"""GLSL (libmod_3d, GL style with loose uniforms) -> Vulkan SPIR-V + metadata.

Input: folder dumped with G3D_DUMP_SHADERS (files <hash>.{vert,tesc,tese,frag,comp} + programs.txt).
For each program: preprocesses each stage, collects the loose `uniform`s of all stages, puts them in ONE std140 block
(set 0, binding 0) shared by the stages, puts samplers/images in set 1 with their own binding, compiles with glslangValidator
and writes <output>/<key>.<stage>.spv, <key>.json and <key>.meta (block offsets + bindings; the .meta is what the C backend
reads), where key = the 5 hashes joined. The Vulkan backend resolves rhi_uniform_*(name) with it (no reflection at run time).
Usage: glsl2spv.py <dump_folder> <output_folder>
"""
import sys, os, re, json, subprocess, hashlib

EXT = ['vert', 'tesc', 'tese', 'frag', 'comp']
STAGE = {'vert': 'vert', 'tesc': 'tesc', 'tese': 'tese', 'frag': 'frag', 'comp': 'comp'}
SIZES = {  # type: (size, alignment) in std140 for a loose value
    'float': (4, 4), 'int': (4, 4), 'uint': (4, 4), 'bool': (4, 4),
    'vec2': (8, 8), 'ivec2': (8, 8), 'uvec2': (8, 8),
    'vec3': (12, 16), 'ivec3': (12, 16), 'uvec3': (12, 16),
    'vec4': (16, 16), 'ivec4': (16, 16), 'uvec4': (16, 16),
    'mat3': (48, 16), 'mat4': (64, 16), 'mat2': (32, 16),
}
OPAQUE = re.compile(r'^(sampler|isampler|usampler|image|iimage|uimage)')
# storage images (compute): layout(format, binding = unit) [readonly|writeonly...] uniform image2D name;
IMG = re.compile(r'(?<![\w])layout[ \t]*\(([^)]*)\)[ \t]*((?:(?:readonly|writeonly|coherent|restrict|volatile|highp|mediump|lowp)[ \t]+)*)uniform[ \t]+(?:(?:highp|mediump|lowp)[ \t]+)?([iu]?image\w+)[ \t]+(\w+)[ \t]*;')
# storage buffers (SSBO): layout(std430, binding = unit) [readonly|writeonly...] buffer Name { ... } [instance];
SSBO = re.compile(r'(?<![\w])layout[ \t]*\(([^)]*)\)[ \t]*((?:(?:readonly|writeonly|coherent|restrict|volatile)[ \t]+)*)buffer[ \t]+(\w+)[ \t]*\{')
DECL = re.compile(r'(?<![\w])uniform[ \t]+(?:(?:highp|mediump|lowp)[ \t]+)?(\w+)[ \t]+([^;{}]+);')
IFACE = re.compile(r'(?<![\w])([ \t]*)((?:layout[ \t]*\([^)]*\)[ \t]*)?(?:(?:flat|smooth|noperspective|centroid|patch)[ \t]+)*)(in|out)([ \t]+)((?:highp|mediump|lowp)[ \t]+)?(\w+)([ \t]+)(\w+)((?:\[[^\]]*\])?)[ \t]*;', re.M)
IFBLOCK = re.compile(r'(?<![\w])([ \t]*)((?:patch[ \t]+)?(?:in|out))[ \t]+(\w+)[ \t]*\{([^}]*)\}')
LOCSZ = {'mat4': 4, 'mat3': 3, 'mat2': 2}
# declarations with their own 'set = 2' (ray tracing: instance table and reflection textures, set by the
# backend): passed through as is, without moving them into the common block or set 1
SET2 = re.compile(r'layout[ \t]*\([^)]*\bset[ \t]*=[ \t]*2\b[^)]*\)[^;{]*(?:\{[^}]*\}[^;]*)?;')

def run(cmd, inp=None):
    r = subprocess.run(cmd, input=inp, capture_output=True, text=True)
    return r.returncode, r.stdout, r.stderr

def preprocess(src, ext):
    # -E preprocesses (macros, #if); done through a temporary file
    tmp = os.path.join(os.environ.get('TMPDIR') or '/tmp', '_g2s_%d.%s' % (os.getpid(), ext))
    open(tmp, 'w').write(src)
    rc, out, err = run(['glslangValidator', '-E', '-S', STAGE[ext], tmp])
    if not os.environ.get('G3D_SPV_KEEP'): os.unlink(tmp)
    if rc != 0:
        raise RuntimeError('preprocess %s: %s%s' % (ext, out, err))
    return out

def parse_decls(pp):
    """-> list [(type, name, count|0, span)] of loose uniforms in the preprocessed text"""
    res = []
    for m in DECL.finditer(pp):
        t = m.group(1)
        for part in m.group(2).split(','):
            part = part.strip()
            mm = re.match(r'^(\w+)\s*(?:\[\s*(\d+)\s*\])?$', part)
            if not mm:
                raise RuntimeError('unsupported uniform: %s' % m.group(0).strip())
            res.append((t, mm.group(1), int(mm.group(2)) if mm.group(2) else 0))
    return res

def modernize(pp, e):
    """GLSL 1.x / ES 1.00 (attribute, varying, texture2D...) -> 1.30+ syntax, which is what the rest understands"""
    m = re.search(r'^[ \t]*#version[ \t]+(\d+)', pp, re.M)
    ver = int(m.group(1)) if m else 110
    if ver < 130 or ver == 100:
        if e == 'vert':
            pp = re.sub(r'(?<![\w])attribute(?![\w])', 'in', pp)
            pp = re.sub(r'(?<![\w])varying(?![\w])', 'out', pp)
        else:
            pp = re.sub(r'(?<![\w])varying(?![\w])', 'in', pp)
    for old, new in (('texture2DLod', 'textureLod'), ('textureCubeLod', 'textureLod'), ('texture2DProj', 'textureProj'),
                     ('texture2D', 'texture'), ('textureCube', 'texture'), ('texture3D', 'texture'), ('shadow2D', 'texture')):
        pp = re.sub(r'(?<![\w])' + old + r'(?=\s*\()', new, pp)
    if e == 'frag':
        pp = re.sub(r'gl_FragData\s*\[\s*0\s*\]', 'gl_FragColor', pp)
    return pp

def build_program(srcs):
    pps = {e: modernize(preprocess(s, e), e) for e, s in srcs.items()}
    keep = []
    def guarda(m):
        keep.append(m.group(0)); return '__G3D_SET2_%d__' % (len(keep) - 1)
    pps = {e: SET2.sub(guarda, t) for e, t in pps.items()}
    block, opaque, seen, accel = [], [], {}, []
    imgs = {}   # name -> (type, format, unit, qualifiers)
    for e in EXT:
        if e not in pps: continue
        for m in IMG.finditer(pps[e]):
            lay = [x.strip() for x in m.group(1).split(',')]
            fmt = next((x for x in lay if '=' not in x), None)
            unit = next((int(x.split('=')[1]) for x in lay if x.replace(' ', '').startswith('binding=')), 0)
            quals = ' '.join(q for q in m.group(2).split() if q not in ('highp', 'mediump', 'lowp'))
            imgs[m.group(4)] = (m.group(3), fmt, unit, quals)
        pps[e] = IMG.sub('', pps[e])
        for (t, n, c) in parse_decls(pps[e]):
            if n in seen:
                if seen[n] != (t, c): raise RuntimeError('uniform %s with two types' % n)
                continue
            seen[n] = (t, c)
            if t == 'accelerationStructureEXT': accel.append(n)   # ray tracing: the frame's TLAS (set by the backend)
            else: (opaque if OPAQUE.match(t) else block).append((t, n, c))
    # offsets std140
    off, entries = 0, []
    decl = []
    for (t, n, c) in block:
        if t not in SIZES: raise RuntimeError('type %s' % t)
        sz, al = SIZES[t]
        if c:
            al = 16
            stride = (sz + 15) // 16 * 16 if not t.startswith('mat') else sz
            off = (off + al - 1) // al * al
            entries.append({'name': n, 'type': t, 'count': c, 'offset': off, 'stride': stride})
            off += stride * c
            decl.append('    %s %s[%d];' % (t, n, c))
        else:
            off = (off + al - 1) // al * al
            entries.append({'name': n, 'type': t, 'count': 0, 'offset': off, 'stride': 0})
            off += sz
            decl.append('    %s %s;' % (t, n))
    size = (off + 15) // 16 * 16
    binds = []
    decl_op = []
    for i, (t, n, c) in enumerate(opaque):
        binds.append({'name': n, 'type': t, 'count': c, 'binding': i})
        decl_op.append('layout(set = 1, binding = %d) uniform %s %s%s;' % (i, t, n, '[%d]' % c if c else ''))
    for j, (n, (t, fmt, unit, quals)) in enumerate(sorted(imgs.items(), key=lambda kv: kv[1][2])):
        bnd = len(opaque) + j
        binds.append({'name': n, 'type': t, 'count': 0, 'binding': bnd, 'unit': unit, 'image': 1})
        decl_op.append('layout(set = 1, binding = %d%s) %suniform %s %s;' % (bnd, ', ' + fmt if fmt else '', quals + ' ' if quals else '', t, n))
    for j, n in enumerate(accel):
        bnd = len(binds)
        binds.append({'name': n, 'type': 'accelerationStructureEXT', 'count': 0, 'binding': bnd, 'accel': 1})
        decl_op.append('layout(set = 1, binding = %d) uniform accelerationStructureEXT %s;' % (bnd, n))
    # storage buffers: declared where they are (only the stages that use them), moved to set 1 with their own binding.
    # Not the ones that already say their set (the ray tracing table, set 2) nor buffer_reference types (pointers).
    def plain_ssbo(m):
        lay = m.group(1).replace(' ', '')
        return 'buffer_reference' not in lay and 'set=' not in lay
    ssbo = {}   # block name -> binding in set 1
    for e in EXT:
        if e not in pps: continue
        for m in SSBO.finditer(pps[e]):
            nm = m.group(3)
            if nm in ssbo or not plain_ssbo(m): continue
            lay = [x.strip() for x in m.group(1).split(',')]
            unit = next((int(x.split('=')[1]) for x in lay if x.replace(' ', '').startswith('binding=')), 0)
            ssbo[nm] = len(binds)
            binds.append({'name': nm, 'type': 'buffer', 'count': 0, 'binding': ssbo[nm], 'unit': unit, 'ssbo': 1})
    def ssbo_sub(m):
        if not plain_ssbo(m): return m.group(0)
        lay = [x.strip() for x in m.group(1).split(',') if not x.replace(' ', '').startswith('binding=') and not x.replace(' ', '').startswith('set=')]
        return 'layout(%s) %sbuffer %s {' % (', '.join(lay + ['set = 1', 'binding = %d' % ssbo[m.group(3)]]), m.group(2), m.group(3))
    pps = {e: SSBO.sub(ssbo_sub, t) for e, t in pps.items()}
    rq = any('GL_EXT_ray_query' in t for t in pps.values())   # ray queries: GLSL 460 and SPIR-V 1.4+ (Vulkan 1.2)
    header = ''
    if decl:
        header += 'layout(std140, set = 0, binding = 0) uniform G3DParams {\n' + '\n'.join(decl) + '\n};\n'
    header += '\n'.join(decl_op) + '\n'
    # locations of the interfaces between stages, by name (ES/GL-330 ones do not have them)
    locs, nxt, fouts = {}, [0], {}
    def iface(e, txt):
        def f(m):
            if 'location' in m.group(2): return m.group(0)
            io, ty, nm, arr = m.group(3), m.group(6), m.group(8), m.group(9)
            if e == 'frag' and io == 'out':
                if nm not in fouts: fouts[nm] = len(fouts)
                loc = fouts[nm]
            else:
                if nm not in locs:
                    locs[nm] = nxt[0]; nxt[0] += LOCSZ.get(ty, 1)
                loc = locs[nm]
            q = m.group(2)
            return '%slayout(location = %d) %s%s%s%s%s%s%s%s;' % (m.group(1), loc, q, io, m.group(4), m.group(5) or '', ty, m.group(7), nm, arr)
        def fb(m):
            nm = m.group(3)
            if nm not in locs:
                locs[nm] = nxt[0]; nxt[0] += max(1, m.group(4).count(';'))
            return '%slayout(location = %d) %s %s {%s}' % (m.group(1), locs[nm], m.group(2), nm, m.group(4))
        txt = IFBLOCK.sub(fb, txt)
        txt = txt.replace('gl_VertexID', 'gl_VertexIndex').replace('gl_InstanceID', 'gl_InstanceIndex')
        if e == 'frag' and 'gl_FragColor' in txt:
            txt = txt.replace('gl_FragColor', 'g3d_FragColor')
            txt = re.sub(r'(void\s+main)', 'layout(location = 0) out vec4 g3d_FragColor;\n\\1', txt, count=1)
        return IFACE.sub(f, txt)
    out = {}
    for e in EXT:
        if e not in pps: continue
        pp = pps[e]
        txt = iface(e, DECL.sub('', pp))
        # after #version / #extension, before the rest
        lines = txt.split('\n')
        pos = 0
        for i, l in enumerate(lines):
            if l.startswith('#version') or l.startswith('#extension'): pos = i + 1
        ver = '#version 460\n' if rq else '#version 450\n'
        body = '\n'.join(l for l in lines if not l.startswith('#version'))
        body = re.sub(r'^(#extension.*\n)', r'\1', body, flags=re.M)
        # #extension lines must come before anything else
        exts = ''.join(l + '\n' for l in body.split('\n') if l.startswith('#extension'))
        if rq and 'GL_EXT_ray_query' not in exts: exts += '#extension GL_EXT_ray_query : require\n'   # the TLAS goes in the common header
        body = '\n'.join(l for l in body.split('\n') if not l.startswith('#extension'))
        last = 'tese' if 'tese' in pps else 'vert'
        if e == last:   # GL: clip z in [-w,w]; Vulkan: [0,w]. Remapped at the end of main so the shaders are not touched.
            body = re.sub(r'void\s+main\s*\(\s*(?:void)?\s*\)', 'void g3d_main()', body, count=1)
            body += '\nvoid main() { g3d_main(); gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5; }\n'
        for k, d in enumerate(keep): body = body.replace('__G3D_SET2_%d__' % k, d)
        out[e] = ver + exts + header + body
    meta = {'block_size': size, 'uniforms': entries, 'samplers': binds, 'rq': rq}
    return out, meta

def main():
    d, o = sys.argv[1], sys.argv[2]
    os.makedirs(o, exist_ok=True)
    progs = sorted(set(l.strip() for l in open(os.path.join(d, 'programs.txt')) if l.strip()))
    ok = bad = 0
    for line in progs:
        hs = line.split()
        key = '_'.join(hs)
        srcs = {}
        for e, h in zip(EXT, hs):
            if int(h, 16): srcs[e] = open(os.path.join(d, '%s.%s' % (h, e))).read()
        try:
            vk, meta = build_program(srcs)
            for e, txt in vk.items():
                p = os.path.join(o, '%s.%s' % (key, e))
                open(p, 'w').write(txt)
                rc, out, err = run(['glslangValidator', '-V', '--target-env', 'vulkan1.2' if meta.get('rq') else 'vulkan1.1', '-S', STAGE[e], p, '-o', p + '.spv'])
                if rc != 0: raise RuntimeError('compile %s: %s%s' % (e, out, err))
            json.dump(meta, open(os.path.join(o, key + '.json'), 'w'), indent=1)
            with open(os.path.join(o, key + '.meta'), 'w') as mf:   # simple text format for the C backend
                mf.write('block %d\n' % meta['block_size'])
                for u in meta['uniforms']: mf.write('u %s %s %d %d %d\n' % (u['name'], u['type'], u['count'], u['offset'], u['stride']))
                for sm in meta['samplers']:
                    if sm.get('accel'): mf.write('a %s %d\n' % (sm['name'], sm['binding']))
                    elif sm.get('ssbo'): mf.write('b %s %d %d\n' % (sm['name'], sm['binding'], sm['unit']))
                    elif sm.get('image'): mf.write('i %s %s %d %d\n' % (sm['name'], sm['type'], sm['binding'], sm['unit']))
                    else: mf.write('s %s %s %d %d\n' % (sm['name'], sm['type'], sm['count'], sm['binding']))
            ok += 1
        except Exception as ex:
            bad += 1
            print('FAIL', key, str(ex)[:600])
    print('programs: %d ok, %d failed' % (ok, bad))

main()
