# RHI test bench (phase 1: identical screenshots on PC)
1. `cmake --build build/linux-gnu --target mod_3d`, `tools/rhi_check/shots.sh ref` (reference, BEFORE migrating).
2. Migrate, rebuild, `tools/rhi_check/shots.sh new`.
3. `[SKIP_TOP=170] python3 tools/rhi_check/cmp.py ref new` (SKIP_TOP ignores the sky: the clouds depend on the clock and dominate the noise): the mean difference per screenshot must stay within the noise (~0.014 measured
   between two screenshots of the SAME build; the menu has clouds/time). Practical threshold: <= 0.03.
It launches the menu of a test game (the author's Karts) with SDL_AUDIODRIVER=dummy and BGD_SHOT=45 (up to 12 screenshots in /tmp/shot_N.bmp).
It does not cover paths the menu does not use (update_gpu of terrain/cloth, Vita sectors): test them separately when migrating their callers.
