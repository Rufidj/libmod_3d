#!/usr/bin/env python3
"""Genera lo que hace falta para usar libmod_3d desde BennuGD3 en C nativo (bgd3c -t c), sin tocar BennuGD3:

  libmod_3d.bgdn       manifiesto: cada funcion llama a `g3dn_<funcion>( $0, $1, $s2 ... )`, con firma C (ver
                       typed() mas abajo); solo las que devuelven cadena van por `@wrap`. El @init rellena los
                       desplazamientos de las locales con $loc() y arranca el modulo.
  g3d_native_wrap.c    compila libmod_3d.c tal cual (G3D_NATIVE: INSTANCE = bgc_instance, cadenas = punteros)
                       y define las g3dn_* (los cuerpos de los envoltorios reescritos) y los `bgdn_w_*` que quedan.

Uso: gen_native.py <carpeta de salida> <carpeta de libg3dnative para @libdir: ruta, o '${DIR}/..' si va junto al bin>"""
import os, re, sys

here = os.path.dirname(os.path.abspath(__file__))
g3d = os.path.join(os.path.dirname(here), 'src')
out, libdir = sys.argv[1], sys.argv[2]
if not libdir.startswith('$'):   # '${DIR}/..' = relativa a la carpeta del .bgdn (bgd3c la expande)
    libdir = os.path.abspath(libdir)
os.makedirs(out, exist_ok=True)

exp = open(os.path.join(g3d, 'libmod_3d_exports.h'), encoding='latin-1').read()
table = exp[exp.index('functions_exports'):]
table = table[:table.index('};')]
table = re.sub(r'/\*.*?\*/', '', table, flags=re.S)
table = re.sub(r'//[^\n]*', '', table)
funcs = re.findall(r'FUNC\(\s*"([A-Z_0-9]+)"\s*,\s*"([A-Z]*)"\s*,\s*(\w+)\s*,\s*(\w+)\s*\)', table)

src = open(os.path.join(g3d, 'libmod_3d.c'), encoding='latin-1').read()
fix = src[src.index('locals_fixup )[] = {'):]
fix = fix[:fix.index('};')]
fix = re.sub(r'/\*.*?\*/', '', fix, flags=re.S)
locs = re.findall(r'\{\s*"([\w.]+)"', fix)

syms = sorted({f[3] for f in funcs})

# ---------------------------------------------------------------------------------------------------------------
# Funciones con firma C: cada envoltorio `int64_t x_bgd(INSTANCE *my, int64_t *params)` se reescribe de forma
# mecanica como `T g3dn_x([bgc_instance *my,] T0 p0, T1 p1, ...)` con los tipos de su firma (I/P -> int64_t,
# F -> float, S -> const char *), igual que hizo BennuGD3 con sus modulos (scripts/bgd3/native/typed_wraps.py):
#   *(float *)&params[k] -> pk   string_get(params[k]) -> pk   string_discard(params[k]); -> (lo hace bgd3c)
#   params[k] -> pk              retorno float empaquetado (G3D_RF, *(int32_t *)&v) -> float de verdad
# La plantilla del .bgdn llama a g3dn_x( [me, ]$0, $1, $s2 ): el C generado pasa argumentos con su tipo, sin
# array. Lo que no se puede reescribir con seguridad (pasa `params` entero, varias firmas, definido dos veces bajo
# #ifdef) va por un adaptador con firma C (abajo); lo que devuelve cadena, por @wrap. El cuerpo es el mismo texto
# que usa el interprete.
# ---------------------------------------------------------------------------------------------------------------
def wrapper_bodies(text):
    bodies = {}; seen = {}
    for m in re.finditer(r'^int64_t (\w+_bgd)\(INSTANCE \*my, int64_t \*params\)\s*\{', text, re.M):
        i = m.end(); depth = 1; j = i
        while depth and j < len(text):
            c = text[j]
            if c == '{': depth += 1
            elif c == '}': depth -= 1
            j += 1
        bodies[m.group(1)] = text[i:j - 1]
        seen[m.group(1)] = seen.get(m.group(1), 0) + 1
    # definido mas de una vez (#ifdef USE_JOLT ... #else stub): no se sabe cual compila, se queda por @wrap
    return {k: v for k, v in bodies.items() if seen[k] == 1}

bodies = wrapper_bodies(src)
sigs_of = {}
for name, sig, rt, s in funcs: sigs_of.setdefault(s, set()).add(sig)
CT = {'F': 'float', 'S': 'const char *'}

def strip_c_comments(b):
    return re.sub(r'/\*.*?\*/', '', re.sub(r'//[^\n]*', '', b, flags=0), flags=re.S)

def typed(wrapper, sig, rt):
    """(codigo de la funcion, usa my) o (None, motivo)"""
    if rt == 'TYPE_STRING': return None, 'devuelve cadena'
    if len(sigs_of[wrapper]) > 1: return None, 'varias firmas'
    if wrapper not in bodies: return None, 'sin cuerpo o con varios'
    b = strip_c_comments(bodies[wrapper])
    b = re.sub(r'\(\s*void\s*\)\s*params\s*;', '', b)
    if re.search(r'\bp\d+\b', b): return None, 'nombres pN ocupados'
    for k, L in enumerate(sig):
        if L == 'F':
            b = re.sub(r'\*\s*\(\s*float\s*\*\s*\)\s*&\s*params\[\s*%d\s*\]' % k, 'p%d' % k, b)
            b = re.sub(r'\bF\(\s*%d\s*\)' % k, 'p%d' % k, b)          # #define F(i) de libmod_3d.c
        elif L == 'S':
            b = re.sub(r'\s*string_discard\s*\(\s*params\[\s*%d\s*\]\s*\)\s*;' % k, '', b)
            b = re.sub(r'(\(\s*const\s+char\s*\*\s*\)\s*)?string_get\s*\(\s*params\[\s*%d\s*\]\s*\)' % k, 'p%d' % k, b)
        else:
            b = re.sub(r'params\[\s*%d\s*\]' % k, 'p%d' % k, b)
    if re.search(r'\bparams\b', b) or re.search(r'\bF\(\s*\d+\s*\)', b): return None, 'usa params entero'
    if re.search(r'\bstring_(get|discard|new|use)\b', b): return None, 'cadenas'
    ret = 'int64_t'
    if rt == 'TYPE_FLOAT':
        ret = 'float'
        b = re.sub(r'return\s*\(\s*int64_t\s*\)\s*\*\s*\(\s*int32_t\s*\*\s*\)\s*&\s*(\w+)\s*;', r'return \1;', b)
        b = re.sub(r'return\s*\*\s*\(\s*int32_t\s*\*\s*\)\s*&\s*(\w+)\s*;', r'return \1;', b)
        b = re.sub(r'return\s+G3D_RF\s*\(', 'return (', b)
        if re.search(r'int32_t\s*\*|G3D_RF', b): return None, 'retorno float raro'
    elif rt not in ('TYPE_INT', 'TYPE_QWORD'):
        return None, 'retorno ' + rt
    usa_my = bool(re.search(r'\bmy\b', b))
    ps = (['bgc_instance * my'] if usa_my else []) + ['%s p%d' % (CT.get(L, 'int64_t'), k) for k, L in enumerate(sig)]
    base = wrapper[:-4] if wrapper.endswith('_bgd') else wrapper
    proto = '%s g3dn_%s( %s )' % (ret, base[4:] if base.startswith('g3d_') else base, ', '.join(ps) or 'void')
    return (proto, b, usa_my), None

typed_ok = {}; typed_no = {}
for name, sig, rt, s in funcs:
    if s in typed_ok or s in typed_no: continue
    r, why = typed(s, sig, rt)
    if r: typed_ok[s] = r
    else: typed_no[s] = why

# Lo que no se pudo reescribir tambien tiene firma C, por un adaptador: arma el array y llama al MISMO envoltorio
# (el que compile, si hay #ifdef). Una por firma: (nombre del envoltorio, firma) -> funcion. Las que reciben o
# devuelven cadenas siguen por @wrap: el envoltorio libera sus cadenas y bgd3c tambien lo haria.
adapters = {}
for name, sig, rt, s in funcs:
    if s in typed_ok or (s, sig) in adapters or 'S' in sig or rt not in ('TYPE_INT', 'TYPE_QWORD', 'TYPE_FLOAT'):
        continue
    base = s[:-4] if s.endswith('_bgd') else s
    fn = 'g3dn_%s' % (base[4:] if base.startswith('g3d_') else base)
    if len(sigs_of[s]) > 1: fn += '_' + (sig.lower() or 'v')
    ps = ['bgc_instance * my'] + ['%s p%d' % (CT.get(L, 'int64_t'), k) for k, L in enumerate(sig)]
    ret = 'float' if rt == 'TYPE_FLOAT' else 'int64_t'
    fill = ''.join(('memcpy( &a[%d], &p%d, sizeof( float ) ); ' if L == 'F' else 'a[%d] = p%d; ') % (k, k) for k, L in enumerate(sig))
    body = ' int64_t a[%d] = { 0 }; %sint64_t r = %s( my, a ); ' % (max(1, len(sig)), fill, s)
    body += 'float f; memcpy( &f, &r, sizeof f ); return f; ' if ret == 'float' else 'return r; '
    adapters[(s, sig)] = ('%s %s( %s )' % (ret, fn, ', '.join(ps)), body, True)

with open(os.path.join(out, 'g3d_native_wrap.c'), 'w') as f:
    f.write('/* generado por bgd3/gen_native.py: no editar */\n#define G3D_NATIVE 1\n#include "%s"\n\n' % os.path.join(g3d, 'libmod_3d.c'))
    wrap_left = {s for name, sig, rt, s in funcs if s not in typed_ok and (s, sig) not in adapters}
    for s in syms:
        if s in wrap_left:
            f.write('int64_t bgdn_w_%s( bgc_instance * me, int64_t * p ) { return %s( me, p ); }\n' % (s, s))
    f.write('\n/* ---- funciones con firma C (ver typed() en gen_native.py) ---- */\n')
    for s in sorted(typed_ok):
        proto, body, _ = typed_ok[s]
        f.write('%s {%s}\n' % (proto, body))
    f.write('\n/* ---- adaptadores con firma C de los que no se pudieron reescribir ---- */\n#include <string.h>\n')
    for k in sorted(adapters):
        proto, body, _ = adapters[k]
        f.write('%s {%s}\n' % (proto, body))
    f.write('''
/* o[i] = desplazamiento de la local i de libmod_3d_locals_fixup (-1 = el programa no la tiene) */
void g3d_native_init( const int64_t * o ) {
    for ( int i = 0; libmod_3d_locals_fixup[i].var; i++ ) {
        libmod_3d_locals_fixup[i].data_offset = ( void * )( intptr_t ) o[i];
        libmod_3d_locals_fixup[i].size = o[i] < 0 ? -1 : 8;
    }
    libmod_3d_module_initialize();
}
void g3d_native_fini( void ) { libmod_3d_module_finalize(); }
''')

with open(os.path.join(out, 'libmod_3d.bgdn'), 'w') as f:
    f.write('# libmod_3d.bgdn - generado por bgd3/gen_native.py: no editar\n')
    # -rpath solo fuera de Windows (alli las DLL se buscan junto al .exe), como los modulos oficiales
    f.write('@libdir %s\n@lib g3dnative\n@ldflags[!windows] -Wl,-rpath,%s\n\n' % (libdir, libdir))
    f.write('@init\n    { void g3d_native_init( const int64_t * ); static const int64_t o[] = { %s }; g3d_native_init( o ); }\n@end\n\n' %
            ', '.join('$loc(%s)' % l for l in locs))
    f.write('@fini\n    { void g3d_native_fini( void ); g3d_native_fini(); }\n@end\n\n')
    for s in syms:
        if s in typed_ok:
            proto = typed_ok[s][0]
            f.write('@helper %s\n%s;\n@end\n' % (re.search(r'(g3dn_\w+)', proto).group(1), proto))
        if s in wrap_left:
            f.write('@helper bgdn_w_%s\nint64_t bgdn_w_%s( bgc_instance * me, int64_t * p );\n@end\n' % (s, s))
    for k in sorted(adapters):
        proto = adapters[k][0]
        f.write('@helper %s\n%s;\n@end\n' % (re.search(r'(g3dn_\w+)', proto).group(1), proto))
    f.write('\n')
    for name, sig, _t, s in funcs:
        if s in typed_ok or (s, sig) in adapters:
            proto, _b, usa_my = typed_ok[s] if s in typed_ok else adapters[(s, sig)]
            fn = re.search(r'(g3dn_\w+)', proto).group(1)
            args = (['me'] if usa_my else []) + [('$s%d' if L == 'S' else '$%d') % k for k, L in enumerate(sig)]
            f.write('%-34s %-12s : %s( %s )\n' % (name, sig or '-', fn, ', '.join(args)))
        else:
            f.write('%-34s %-12s : @wrap %s\n' % (name, sig or '-', s))
print('%d funciones, %d envoltorios, %d locales; firma C: %d reescritas + %d adaptadores; por @wrap: %d (%s)' % (
    len(funcs), len(syms), len(locs), len(typed_ok), len(adapters), len(wrap_left), ', '.join(sorted(wrap_left))))
