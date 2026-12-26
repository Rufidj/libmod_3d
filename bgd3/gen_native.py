#!/usr/bin/env python3
"""Genera lo que hace falta para usar libmod_3d desde BennuGD3 en C nativo (bgd3c -t c), sin tocar BennuGD3:

  libmod_3d.bgdn       manifiesto: cada funcion va por `@wrap` al envoltorio del modulo (el mismo de bgd3i),
                       el @init rellena los desplazamientos de las locales con $loc() y arranca el modulo.
  g3d_native_wrap.c    compila libmod_3d.c tal cual (G3D_NATIVE: INSTANCE = bgc_instance, cadenas = punteros)
                       y da un punto de entrada publico `bgdn_w_<envoltorio>` por cada funcion.

Uso: gen_native.py <carpeta de salida> <carpeta de libg3dnative para @libdir: ruta, o '${DIR}/..' si va junto al bin>"""
import os, re, sys

here = os.path.dirname(os.path.abspath(__file__))
g3d = os.path.dirname(here)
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

with open(os.path.join(out, 'g3d_native_wrap.c'), 'w') as f:
    f.write('/* generado por bgd3/gen_native.py: no editar */\n#define G3D_NATIVE 1\n#include "%s"\n\n' % os.path.join(g3d, 'libmod_3d.c'))
    for s in syms:
        f.write('int64_t bgdn_w_%s( bgc_instance * me, int64_t * p ) { return %s( me, p ); }\n' % (s, s))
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
        f.write('@helper bgdn_w_%s\nint64_t bgdn_w_%s( bgc_instance * me, int64_t * p );\n@end\n' % (s, s))
    f.write('\n')
    for name, sig, _t, s in funcs:
        f.write('%-34s %-12s : @wrap %s\n' % (name, sig or '-', s))
print('%d funciones, %d envoltorios, %d locales' % (len(funcs), len(syms), len(locs)))
