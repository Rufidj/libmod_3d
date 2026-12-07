# Banco de pruebas del RHI (fase 1: capturas identicas en PC)
1. `cmake --build build/linux-gnu --target mod_3d`, `tools/rhi_check/shots.sh ref` (referencia, ANTES de migrar).
2. Migrar, recompilar, `tools/rhi_check/shots.sh nuevo`.
3. `[SKIP_TOP=170] python3 tools/rhi_check/cmp.py ref nuevo` (SKIP_TOP ignora el cielo: las nubes dependen del reloj y dominan el ruido): la diferencia media por captura debe quedar en el ruido (~0.014 medido
   entre dos capturas de la MISMA build; el menu tiene nubes/tiempo). Umbral practico: <= 0.03.
Lanza el menu de ~/Escritorio/KartsJuego con SDL_AUDIODRIVER=dummy y BGD_SHOT=45 (hasta 12 capturas en /tmp/shot_N.bmp).
No cubre rutas que el menu no usa (update_gpu de terreno/ropa, sectores de Vita): probarlas aparte al migrar sus llamantes.
