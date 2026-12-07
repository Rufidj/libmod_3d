#!/bin/bash
# uso: shots.sh NOMBRE  -> captura el menu de KartsJuego (BGD_SHOT) en shots/NOMBRE_k.bmp
mkdir -p ${SHOTS_DIR:-/tmp/rhi_shots}; N=$1; rm -f /tmp/shot_*.bmp
cd ~/Escritorio/KartsJuego
BGD_BIN=~/BennuGD2/build/linux-gnu/bin
SDL_AUDIODRIVER=dummy BGD_SHOT=${SHOT_EVERY:-45} LD_LIBRARY_PATH=${LIBDIR:-$BGD_BIN} $BGD_BIN/bgdi main.dcb $BGD_ARGS > ${SHOTS_DIR:-/tmp/rhi_shots}/$N.log 2>&1 &
P=$!
for i in $(seq 1 40); do sleep 1; [ -f /tmp/shot_5.bmp ] && break; done
kill $P 2>/dev/null; sleep 1; kill -9 $P 2>/dev/null
for f in /tmp/shot_*.bmp; do cp $f ${SHOTS_DIR:-/tmp/rhi_shots}/${N}_$(basename $f .bmp | sed s/shot_//).bmp; done
ls ${SHOTS_DIR:-/tmp/rhi_shots} | grep "^$N" | wc -l
