/*
 * libmod_3d_water_shaders.h - GLSL for the water surface, one source per stage
 *
 * There is ONE shader body per stage, shared by every quality tier. The tier is
 * expressed as #defines in a preamble built at runtime (see water_shader_build
 * in libmod_3d_water_render.c), so the ultra and the phone paths cannot drift
 * apart the way four hand-maintained copies would.
 *
 * Preamble symbols the bodies rely on:
 *   G3D_TIER        0..3 (low/mid/high/ultra)
 *   WATER_TESS      1 when compiled into a tessellation pipeline
 *   WATER_IBL       1 when a prefiltered environment cubemap is bound
 *   WATER_SSR       1 to ray-march screen-space reflections
 *   WATER_SPECTRUM  1 when FFT displacement/normal/foam maps are bound
 *
 * Vertex layout of the grid: position.xz are world coordinates on the water
 * plane; position.y is unused. Everything else (surface level, depth, flow) is
 * read from uFieldTex, so the grid never has to be rebuilt when the water moves.
 */

#ifndef __LIBMOD_3D_WATER_SHADERS_H
#define __LIBMOD_3D_WATER_SHADERS_H

/* ---------------------------------------------------------------------------
   Shared helpers: field sampling, wave synthesis, BRDF.
   Injected into every stage that needs them.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_common =
    "uniform sampler2D uFieldTex;\n"   /* rgba = level, depth, flowX, flowZ */
    /* .xy = world xz of the field's lower corner, .zw = its extent. One vec4
       because the uniform helpers do not carry a vec2 setter. */
    "uniform vec4  uFieldOriginSize;\n"
    /* The wake (libmod_3d_water_wake.c): height and foam of the waves of what moves through the water, in a zone that
       follows the boat. .xy = origin, .z = side, .w = cell (0 = none) */
    "uniform sampler2D uWakeTex;\n"
    "uniform vec4  uWake;\n"
    "uniform vec3  uCameraPos;\n"    /* every stage needs it: LOD, culling, view */
    "uniform float uSeaLevel;\n"       /* level outside the field; -1e30 = none */
    "uniform float uTime;\n"
    "uniform vec4 uCurl;\n"
    "uniform float uDepthOnly;\n"
    "uniform float uWaveAmp;\n"
    "uniform float uWaveLen;\n"
    "uniform float uWaveSpeed;\n"
    "uniform float uChoppy;\n"
    /* ---- Inland water ------------------------------------------------
       A lake, a pool or a river has no OCEAN SWELL: waves grow with the
       open distance the wind blows over (the fetch), and over a hundred meters of
       water there is no room for more than ripples. With the same waves as the sea, a pool
       breaks into foam from edge to edge. Whatever is not at sea level is taken
       as inland water and its waves are scaled by uInlandWaves. */
    "uniform float uInlandWaves;\n"
    "float waterOpenness(float level) {\n"
    "    if (uSeaLevel < -1.0e29) return 0.0;\n"
    "    return 1.0 - smoothstep(0.4, 1.5, abs(level - uSeaLevel));\n"
    "}\n"
    "float waterWaveScale(float level) {\n"
    "    return mix(uInlandWaves, 1.0, waterOpenness(level));\n"
    "}\n"
    "\n"
    /* ---- Beach surf ---------------------------------------------------
       Real shore waves are not just chop: they SHOAL (grow and slow as the
       bottom rises), turn to face the beach, break into a white line, then run
       up the sand and drain back. */
    "uniform float uSurfAmount;\n"   /* 0 = off                              */
    "uniform float uSurfFreq;\n"     /* bands per unit of depth              */
    "uniform float uSurfSpeed;\n"
    "uniform float uSurfRunup;\n"    /* how far up the sand the swash reaches */
    "\n"
    /* Phase of the incoming swell at a point, driven by DEPTH rather than by
       distance. That one choice does most of the work: lines of equal phase are
       lines of equal depth, which near any shore run parallel to it, so the
       crests bend to face the beach on their own -- refraction, without tracing
       a single ray or storing a distance field. It also makes the waves crowd
       together as the bottom rises, exactly as shoaling does. */
    "uniform float uSurfHeight;\n"   /* crest height of the shore swell      */
    "uniform vec2  uSurfDir;\n"      /* where the swell comes from (unit xz) */
    "\n"
    /* Phase of the shore swell at a world position.
       Two phases blended by depth. Out at sea the swell travels the way the wind
       sends it; as it feels the bottom it turns to follow the depth contours,
       which near any shore means turning to face the beach. That blend IS
       refraction -- it is why waves arrive roughly parallel to the sand however
       they set off, and it costs one mix instead of a wave-tracing pass. */
    "float beachPhaseAt(vec2 p, float depth, float t) {\n"
    /* NEGATIVE depth term. A crest sits where the phase is constant, so with
       +depth*k the crest would have to move to ever DEEPER water as time runs:
       the surf would roll out to sea. Shoreward motion needs the depth term to
       fall as time rises. */
    "    float depPhase = -depth * uSurfFreq;\n"
    /* Out at sea the swell has a world-space wavelength, not a depth-space one.
       Roughly ten depth-bands' worth is a believable swell for a beach and keeps
       both parts driven by the single spacing control. */
    "    float dirPhase = dot(p, uSurfDir) * (uSurfFreq * 0.1);\n"
    /* The handover has to happen across the depths the player can SEE. Blending
       from 1 to 9 units put the whole surf zone (under ~4) on the depth term
       alone, so turning the direction dial changed nothing anywhere it mattered.
       From half a unit to five, the outer surf still shows the angle the swell
       arrives at and it straightens as it refracts inshore -- which is exactly
       what a real beach looks like. */
    /* Added, not mixed: blending two phases by depth adds a term with the slope of the blend, which turned the crests
       round and sent them out to sea across the whole transition. The sum only ever grows towards the beach. */
    "    return depPhase + dirPhase - t * uSurfSpeed;\n"
    "}\n"
    "\n"
    /* 0 = long swell, 1 = small waves packed close together */
    "float surfShort() { return smoothstep(0.3, 0.7, uSurfFreq); }\n"

    /* Shape of a shoaling wave. A shore wave is NOT a sine: as the bottom rises
       the crest peaks up and the troughs flatten out (a cnoidal profile), and
       that sharp crest over a long flat trough is most of what makes surf read
       as surf rather than as ripples. */
    "float surfProfile(float ph) {\n"
    "    float s = sin(ph * 6.2831853);\n"
    "    return 1.3 * pow(0.5 + 0.5 * s, mix(4.0, 2.4, surfShort())) - 0.3;\n"
    "}\n"
    "\n"
    /* Crest height at a point. Green's law: as depth falls the same energy is
       packed into a shorter, taller wave, roughly as depth^(-1/4). Capped at the
       breaker limit, because past that the wave topples instead of growing. */
    /* How close the wave here is to toppling: crest height against the breaker
       limit of 0.78*depth. 1 means it is breaking right now. */
    "/* Short, small waves on a wide shelf drew a comb of identical parallel lines. Two things break it: each crest bends and\n"
    "   comes in pieces (only when they are packed, w below), and the swell of small waves only exists near the shore. */\n"
    "float surfBend(float u, float w, float t) {\n"
    "    return 0.22 * sin(u * 0.083 + 1.7 * sin(u * 0.031)) + 0.10 * sin(u * 0.21 - t * 0.17)\n"
    "         + surfShort() * 0.25 * sin(u * 0.17 + 0.2 * w + 1.5 * sin(u * 0.06 - 0.09 * w));\n"
    "}\n"
    "/* how much of this crest is here; cyc = phase with the bend, whole numbers change in the trough */\n"
    "float surfGroup(float u, float depth, float cyc) {\n"
    "    float near = mix(1.0, 1.0 - smoothstep(uSurfHeight + 0.5, 3.0 * uSurfHeight + 1.6, depth), surfShort());\n"
    "    float i = floor(cyc + 0.25);\n"
    "    float k = mix(i, i + 1.0, smoothstep(0.55, 1.0, fract(cyc + 0.25)));\n"
    "    float v = sin(u * 0.22 + k * 2.4 + 1.9 * sin(u * 0.047 + k * 4.1));\n"
    "    return near * mix(1.0, 0.05 + 1.15 * smoothstep(-0.4, 0.85, v), surfShort());\n"
    "}\n"
    "float surfBreakiness(float depth) {\n"
    "    if (uSurfAmount <= 0.0 || uSurfHeight <= 0.0 || depth <= 0.0) return 0.0;\n"
    "    float amp = uSurfHeight * uSurfAmount / pow(max(depth, 0.45), 0.25);\n"
    "    return clamp(amp / max(0.78 * depth, 0.05), 0.0, 1.5);\n"
    "}\n"
    "\n"
    "float surfHeightAt(vec2 p, float depth, float t) {\n"
    "    if (uSurfAmount <= 0.0 || uSurfHeight <= 0.0 || depth <= 0.0) return 0.0;\n"
    "    float amp = uSurfHeight * uSurfAmount / pow(max(depth, 0.45), 0.25);\n"
    "    amp = min(amp, 0.78 * depth);\n"
    /* no taller than the spacing allows: closer crests are both unreal and finer than the mesh can draw */
    "    amp = min(amp, 0.6 / max(uSurfFreq * uSurfFreq, 0.001));\n"
    /* real crests are neither straight nor all alike: bend them and vary their height along the shore */
    "    float u = p.x * uSurfDir.y - p.y * uSurfDir.x;\n"
    "    float bend = surfBend(u, dot(p, uSurfDir), t);\n"
    "    float height = 0.72 + 0.28 * sin(u * 0.057 + 2.0 * sin(u * 0.023 + t * 0.11));\n"
    "    float cyc = beachPhaseAt(p, depth, t) + bend;\n"
    "    return surfProfile(cyc) * amp * height * surfGroup(u, depth, cyc);\n"
    "}\n"
    "\n"
    "/* The state of the surf wave over a point: x = how far past the breaker limit it is (about 1 = toppling),\n"
    "   y = 0..1 closeness to the crest, z = the height the crest has here. */\n"
    "vec3 surfState(vec2 p, float depth, float t) {\n"
    "    if (uSurfAmount <= 0.0 || uSurfHeight <= 0.0 || depth <= 0.0) return vec3(0.0);\n"
    "    float u = p.x * uSurfDir.y - p.y * uSurfDir.x;\n"
    "    float bend = surfBend(u, dot(p, uSurfDir), t);\n"
    "    float height = 0.72 + 0.28 * sin(u * 0.057 + 2.0 * sin(u * 0.023 + t * 0.11));\n"
    "    float raw = uSurfHeight * uSurfAmount / pow(max(depth, 0.45), 0.25);\n"
    "    float amp = min(min(raw, 0.78 * depth), 0.6 / max(uSurfFreq * uSurfFreq, 0.001)) * height;\n"
    "    float br = raw / max(0.78 * depth, 0.05) * (0.55 + 0.45 * height);\n"
    "    float cyc = beachPhaseAt(p, depth, t) + bend;\n"
    "    float crest = 0.5 + 0.5 * sin(cyc * 6.2831853);\n"
    "    float g = surfGroup(u, depth, cyc);\n"
    "    br *= g; amp *= g;\n"
    "    return vec3(br, crest, amp);\n"
    "}\n"
    "float surfNoise(vec2 p) {\n"
    "    vec2 i = floor(p), f = fract(p);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    float a = fract(sin(dot(i, vec2(127.1, 311.7))) * 43758.55);\n"
    "    float b = fract(sin(dot(i + vec2(1.0, 0.0), vec2(127.1, 311.7))) * 43758.55);\n"
    "    float c = fract(sin(dot(i + vec2(0.0, 1.0), vec2(127.1, 311.7))) * 43758.55);\n"
    "    float d = fract(sin(dot(i + vec2(1.0, 1.0), vec2(127.1, 311.7))) * 43758.55);\n"
    "    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
    "}\n"
    "vec2 waterFieldUV(vec2 worldXZ) {\n"
    "    return (worldXZ - uFieldOriginSize.xy) / uFieldOriginSize.zw;\n"
    "}\n"
    "\n"
    /* Surface level, depth and flow at a world position. Outside the field the
       sea (if any) continues to the horizon with infinite depth, which is what
       makes an ocean and a lake the same code path. */
    "vec2 waterWake(vec2 p) {\n"
    "    if (uWake.w <= 0.0) return vec2(0.0);\n"
    "    vec2 uv = (p - uWake.xy) / uWake.z;\n"
    "    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec2(0.0);\n"
    "    vec2 e = min(uv, 1.0 - uv);\n"
    "    return textureLod(uWakeTex, uv, 0.0).rg * smoothstep(0.0, 0.04, min(e.x, e.y));\n"
    "}\n"
    "\n"
    "vec4 waterSampleField(vec2 worldXZ) {\n"
    "    vec2 uv = waterFieldUV(worldXZ);\n"
    "    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {\n"
    "        if (uSeaLevel < -1.0e29) return vec4(0.0, -1.0, 0.0, 0.0);\n"
    /* past the border the sea keeps the depth it had at the nearest cell of the field */
    "        vec2 half_cell = 0.5 / vec2(textureSize(uFieldTex, 0));\n"
    "        float last = texture(uFieldTex, clamp(uv, half_cell, 1.0 - half_cell)).y;\n"
    "        return vec4(uSeaLevel, last > 0.0 ? last : 100.0, 0.0, 0.0);\n"
    "    }\n"
    "    return texture(uFieldTex, uv);\n"
    "}\n"
    "\n"
    /* ---- Falling water ------------------------------------------------
       A waterfall used to be a separate pass: quads hung over the drop, one
       per cell, each blending over the one behind it. Seventy of them in a
       settled scene, and anything that had to be drawn around multiplied them
       again -- which is how a cliff with a rock on it turned into milk.
       Now the SURFACE MESH goes over the edge itself. Where the water surface
       drops steeply the same tessellated grid stops behaving like a surface:
       it drops the waves, turns to face downhill, stands clear of the rock and
       is shaded as a curtain. One mesh, one blend, and the join from river to
       fall to pool cannot show a seam because there is nothing to join.
       The tessellation control stage gives those patches their subdivision in
       proportion to the DROP, so the sheet has real geometry down its length
       rather than two stretched triangles. */
    "uniform float uFieldCell;\n"    /* world units between field cells        */
    "uniform float uFallSlope;\n"    /* level drop per unit that counts as fall */
    "uniform float uFallDrop;\n"     /* smallest total drop worth a curtain    */
    "\n"
    /* The field AT THE CELL, not between cells.
       Everything else samples this texture bilinearly, which is right for a
       surface but poison for a decision: halfway between a lake and the bank
       behind it the interpolation invents metres of water climbing the slope,
       and a detector that believes it hangs a curtain down every shoreline
       that has high ground behind it. Reading the texel centre asks the
       simulation what is there instead of asking its interpolation. */
    "vec4 waterSampleCell(vec2 p) {\n"
    "    vec2 uv = waterFieldUV(p);\n"
    "    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))\n"
    "        return waterSampleField(p);\n"
    "    vec2 ts = 1.0 / vec2(textureSize(uFieldTex, 0));\n"
    "    return texture(uFieldTex, (floor(uv / ts) + 0.5) * ts);\n"
    "}\n"
    "\n"
    /* Water level at p, or `here` where p is DRY. A dry cell stores the GROUND
       height, not a water level, so a gradient taken against one measures the
       bank rather than the water -- which beside any shore with relief reads as
       a huge drop and would drape the hillside in curtains. */
    "float waterWetLevel(vec2 p, float here) {\n"
    "    vec4 f = waterSampleCell(p);\n"
    "    return f.y > 0.0 ? f.x : here;\n"
    "}\n"
    "\n"
    /* Gradient of the water SURFACE: .xy points uphill, .z is the slope. */
    "vec3 waterLevelSlope(vec2 p, float here) {\n"
    "    float e = max(uFieldCell, 0.05);\n"
    "    float gx = waterWetLevel(p + vec2(e, 0.0), here)\n"
    "             - waterWetLevel(p - vec2(e, 0.0), here);\n"
    "    float gz = waterWetLevel(p + vec2(0.0, e), here)\n"
    "             - waterWetLevel(p - vec2(0.0, e), here);\n"
    "    vec2 g = vec2(gx, gz) / (2.0 * e);\n"
    "    return vec3(g, length(g));\n"
    "}\n"
    "\n"
    /* How much the water at p is FALLING rather than flowing, 0..1, plus the
       cascade it belongs to.
       The walk up finds the ledge it left and the walk down from there finds
       where it lands, so every point of one cascade gets the SAME top and
       bottom. That is what lets foam keep building and streaks keep
       accelerating over the whole drop: measured per cell instead, each cell
       restarts its own 0..1 ramp and a tall fall reads as a staircase.
       `slope` comes back too, because how far the sheet has to stand off the
       rock depends on how steep the rock is. */
    "float waterFallAt(vec2 p, float level, out vec2 dir, out float top,\n"
    "                  out float bot, out float slope) {\n"
    "    dir = vec2(0.0); top = level; bot = level; slope = 0.0;\n"
    "    vec3 s = waterLevelSlope(p, level);\n"
    "    if (s.z < uFallSlope * 0.5) return 0.0;\n"
    "    slope = s.z;\n"
    "    dir = -s.xy / max(s.z, 1.0e-4);\n"
    "    float st = max(uFieldCell, 0.05);\n"
    "\n"
    "    vec2 q = p; float ql = level;\n"
    "    for (int i = 0; i < 8; i++) {\n"
    "        vec3 gs = waterLevelSlope(q, ql);\n"
    "        if (gs.z < uFallSlope * 0.5) break;\n"
    "        vec2 nq = q + (gs.xy / max(gs.z, 1.0e-4)) * st;\n"
    "        vec4 nf = waterSampleCell(nq);\n"
    "        if (nf.y <= 0.0 || nf.x < ql) break;\n"   /* left the water, or stopped climbing */
    "        q = nq; ql = nf.x;\n"
    "    }\n"
    "    top = ql;\n"
    "\n"
    /* And DOWN to where it lands -- from p, NOT from the ledge just found. The
       ledge is the last place the surface is still flat, so a descent starting
       there breaks on its very first test and every fall comes out zero units
       tall. That silently switched the whole effect off. */
    "    vec2 r = p; float rl = level;\n"
    "    for (int i = 0; i < 12; i++) {\n"
    "        vec3 gs = waterLevelSlope(r, rl);\n"
    "        if (gs.z < uFallSlope * 0.5) break;\n"
    "        vec2 nr = r - (gs.xy / max(gs.z, 1.0e-4)) * st;\n"
    "        vec4 nf = waterSampleCell(nr);\n"
    "        if (nf.y <= 0.0 || nf.x > rl) break;\n"
    "        r = nr; rl = nf.x;\n"
    "    }\n"
    "    bot = rl;\n"
    "\n"
    "    float steep = smoothstep(uFallSlope, uFallSlope * 2.5, s.z);\n"
    "    float tall  = smoothstep(uFallDrop * 0.5, uFallDrop, top - bot);\n"
    "    return steep * tall;\n"
    "}\n"
    "\n"
    /* Sum of Gerstner waves. Returns the displacement in .xyz; the caller adds
       it to the flat surface point. `scale` fades the whole thing out in shallow
       water so waves do not punch through the shore. Tier 0/1 use this as the
       only wave source; tier 2+ layers the FFT cascades on top. */
    "vec3 waterGerstner(vec2 p, float scale, out vec3 nrm, out float crest) {\n"
    "    vec3 disp = vec3(0.0);\n"
    "    nrm = vec3(0.0, 1.0, 0.0);\n"
    "    crest = 0.0;\n"
    "    if (scale <= 0.001 || uWaveAmp <= 0.0) return disp;\n"
    "    vec2 dirs[4] = vec2[](normalize(vec2( 1.00,  0.35)),\n"
    "                          normalize(vec2(-0.45,  1.00)),\n"
    "                          normalize(vec2( 0.70, -0.60)),\n"
    "                          normalize(vec2(-0.80, -0.30)));\n"
    "    float amp = uWaveAmp * scale;\n"
    "    float len = uWaveLen;\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "        float k = 6.2831853 / max(len, 0.05);\n"
    /*     Steepness is bounded so the wave can never fold back on itself and
           turn inside out, which is what a raw Gerstner Q does at high amplitude. */
    "        float Q = uChoppy * 0.55 / (k * amp * 4.0 + 0.001);\n"
    "        float ph = dot(dirs[i], p) * k + uTime * uWaveSpeed * (1.0 + float(i) * 0.3);\n"
    "        float c = cos(ph), s = sin(ph);\n"
    "        disp.x += Q * amp * dirs[i].x * c;\n"
    "        disp.z += Q * amp * dirs[i].y * c;\n"
    "        disp.y += amp * s;\n"
    "        nrm.x  -= dirs[i].x * (k * amp * c);\n"
    "        nrm.z  -= dirs[i].y * (k * amp * c);\n"
    "        nrm.y  -= Q * (k * amp * s);\n"
    "        crest  += s * amp;\n"
    "        amp *= 0.55;\n"
    "        len *= 0.62;\n"
    "    }\n"
    "    nrm = normalize(nrm);\n"
    "    crest = clamp(crest / (uWaveAmp * scale * 1.8 + 0.001), -1.0, 1.0);\n"
    "    return disp;\n"
    "}\n"
    "\n"
    "#if WATER_SPECTRUM\n"
    "uniform sampler2DArray uDisplacement;\n"
    "uniform sampler2DArray uDerivative;\n"
    "uniform vec4 uTileSizes;\n"      /* world size of each cascade's tile */
    "uniform float uSpectrumScale;\n"
    "\n"
    /* Sum the FFT cascades. Each one tiles at its own size, so together they
       never repeat at any scale the eye can catch -- which is the entire reason
       for using several instead of one big transform. `scale` fades the whole
       field out in shallow water, exactly like the Gerstner path.
       Returns displacement; writes the surface slope and the folding amount
       (1 - Jacobian), which is where a real wave is breaking. */
    "vec3 waterSpectrum(vec2 p, float scale, float lod, out vec2 slope, out float fold) {\n"
    "    vec3 disp = vec3(0.0);\n"
    "    slope = vec2(0.0);\n"
    "    fold = 0.0;\n"
    "    if (scale <= 0.001) return disp;\n"
    "    for (int c = 0; c < 3; c++) {\n"
    "        float tile = (c == 0) ? uTileSizes.x : ((c == 1) ? uTileSizes.y : uTileSizes.z);\n"
    "        if (tile <= 0.0) continue;\n"
    "        vec2 uv = p / tile;\n"
    /*     Vertex and tessellation stages have no screen-space derivatives, so the
           mip has to be chosen explicitly. Smaller cascades need a coarser level
           at the same distance, because they tile far more often per pixel. */
    "        float cl = max(lod - log2(max(tile, 1.0)) + 6.0, 0.0);\n"
    "        disp  += textureLod(uDisplacement, vec3(uv, float(c)), cl).xyz;\n"
    "        vec3 dv = textureLod(uDerivative, vec3(uv, float(c)), cl).xyz;\n"
    "        slope += dv.xy;\n"
    "        fold  += max(0.0, 1.0 - dv.z);\n"
    "    }\n"
    "    disp *= scale * uSpectrumScale;\n"
    "    slope *= scale * uSpectrumScale;\n"
    "    fold *= scale;\n"
    "    return disp;\n"
    "}\n"
    "\n"
    /* Fragment-side slope, sampled with the AUTOMATIC mip level.
     *
     * This is what removes the shimmer on distant water. Interpolating a normal
     * computed per vertex cannot help: by then each pixel already covers many
     * waves, and whichever one the vertex happened to land on flickers as the
     * camera moves. Letting the hardware pick the mip from screen-space
     * derivatives averages exactly the waves the pixel really covers. */
    "vec2 waterSpectrumSlopeAuto(vec2 p, float scale) {\n"
    "    vec2 slope = vec2(0.0);\n"
    "    if (scale <= 0.001) return slope;\n"
    "    for (int c = 0; c < 3; c++) {\n"
    "        float tile = (c == 0) ? uTileSizes.x : ((c == 1) ? uTileSizes.y : uTileSizes.z);\n"
    "        if (tile <= 0.0) continue;\n"
    "        slope += texture(uDerivative, vec3(p / tile, float(c))).xy;\n"
    "    }\n"
    "    return slope * scale * uSpectrumScale;\n"
    "}\n"
    /* Crest height and folding per PIXEL, also with the automatic mip. Taken per
       vertex they turned the whitecaps into diamonds the size of the grid cells,
       and they stopped dead where the fine grid around the camera gives way to the
       coarse one (whose vertices are too far apart to land on a crest). */
    "float waterSpectrumFoamAuto(vec2 p, float scale, out float height) {\n"
    "    float fold = 0.0; height = 0.0;\n"
    "    if (scale <= 0.001) return fold;\n"
    "    for (int c = 0; c < 3; c++) {\n"
    "        float tile = (c == 0) ? uTileSizes.x : ((c == 1) ? uTileSizes.y : uTileSizes.z);\n"
    "        if (tile <= 0.0) continue;\n"
    "        vec3 q = vec3(p / tile, float(c));\n"
    /* Only the short cascades count toward the crest: the long swell lifts whole
       stretches of sea at once, and an absolute height threshold then paints the
       entire stretch white while the swell passes under it. */
    "        if (c > 0) height += texture(uDisplacement, q).y;\n"
    "        fold += max(0.0, 1.0 - texture(uDerivative, q).z);\n"
    "    }\n"
    "    height *= scale * uSpectrumScale;\n"
    "    return fold * scale;\n"
    "}\n"
    "#endif\n"
    "\n"
    /* The one entry point the geometry stages call. Which wave model backs it is
       a tier decision made once, here, so the vertex and tessellation paths stay
       identical to each other and neither has to know about cascades. */
    /* Adds the shore swell on top of whatever the open-sea model produced. The
       normal comes from real finite differences of the crest height, because the
       phase depends on the DEPTH -- which varies with position in a way no
       analytic derivative here can know without reading the field anyway. */
    "vec3 waterSurfAdd(vec2 p, float t, inout vec3 nrm) {\n"
    "    if (uSurfAmount <= 0.0 || uSurfHeight <= 0.0) return vec3(0.0);\n"
    "    vec4 f0 = waterSampleField(p);\n"
    "    float d0 = f0.y;\n"
    "    if (d0 <= 0.0 || waterOpenness(f0.x) < 0.5) return vec3(0.0);\n"   /* no breakers on a lake */
    "    const float e = 0.9;\n"
    "    float h0 = surfHeightAt(p, d0, t);\n"
    "    float hx = surfHeightAt(p + vec2(e, 0.0), waterSampleField(p + vec2(e, 0.0)).y, t);\n"
    "    float hz = surfHeightAt(p + vec2(0.0, e), waterSampleField(p + vec2(0.0, e)).y, t);\n"
    "    nrm = normalize(nrm + vec3(-(hx - h0) / e, 0.0, -(hz - h0) / e));\n"
    /* A shoaling crest pitches FORWARD, toward the beach -- the face steepens
       while the back stays gentle. Leaning the crest along the travel direction
       is what sells that, and it is the same trick Gerstner uses. */
    /* ...and as it nears breaking it CURLS. The throw grows sharply with how
       close the crest is to the breaker limit, so the lip runs ahead of the
       water beneath it and overhangs the trough. That is a real fold in the
       surface -- the same thing the Jacobian detects for foam -- and it is what
       separates a plunging breaker from a wave that merely leans. */
    /* ...and near breaking the LIP PITCHES OVER: forward AND down, so it ends up
     * hanging past the trough instead of sitting on top of it.
     *
     * A height field cannot hold a tube -- inside a barrel one ground position
     * has two water heights, and this stores one. What it CAN do is fold: the
     * displacement is horizontal as well as vertical, so vertices overtake one
     * another and the sheet laps over itself. Throwing the very top of the crest
     * along an arc (forward, then down) is what turns a leaning wave into an
     * overhanging one. It reads as a barrel from the beach and from inside; it
     * is not the photograph, because the spray and the thin translucent lip in
     * one of those need particles, not geometry.
     *
     * Only the top of the crest is thrown -- the water below it stays put, which
     * is precisely what makes the lip run ahead and curl. */
    "    /* lean the crest the way it travels (+uSurfDir, up the beach); the overhang itself is the curl ribbon's job */\n"
    "    vec2 lean = uSurfDir * max(h0, 0.0) * 0.35;\n"
    "    vec3 st = surfState(p, d0, t);\n"
    "    float roll = smoothstep(1.5, 2.4, st.x) * pow(st.y, 2.0);\n"
    "    if (roll > 0.001) {\n"
    "        vec2 q = p - uSurfDir * t * 2.5;\n"
    "        float lumps = 0.65 * surfNoise(q * 0.8) + 0.35 * surfNoise(q * 1.9 + vec2(t * 1.3, -t));\n"
    "        h0 += roll * st.z * (0.15 + 0.75 * lumps);\n"
    "    }\n"
    "    return vec3(lean.x, h0, lean.y);\n"
    "}\n"
    "\n"
    "vec3 waterSurface(vec2 p, float scale, out vec3 nrm, out float crest,\n"
    "                  out float fold) {\n"
    "    scale *= waterWaveScale(waterSampleField(p).x);\n"
    "#if WATER_SPECTRUM\n"
    "    vec2 slope;\n"
    /* Distance-based mip for the geometry. Displacing far-away vertices from
       level 0 makes the silhouette crawl as much as the shading does. */
    "    float dist = distance(uCameraPos.xz, p);\n"
    "    float lod = log2(max(dist, 1.0)) - 2.0;\n"
    /* Flatten the waves out toward the horizon. Mip-mapping fixes the SHADING,
       but near-grazing angles are a geometry problem: each pixel there spans a
       huge stretch of surface, and displaced vertices tear the silhouette into
       vertical streaks that no amount of filtering can smooth. A real sea reads
       as flat at the horizon anyway, so fading the displacement out is both the
       cheap fix and the correct look. */
    "    float far = 1.0 - smoothstep(180.0, 600.0, dist);\n"
    "    vec3 disp = waterSpectrum(p, scale * far, max(lod, 0.0), slope, fold);\n"
    "    nrm = normalize(vec3(-slope.x, 1.0, -slope.y));\n"
    "    disp += waterSurfAdd(p, uTime, nrm);\n"
    "    crest = clamp(disp.y * 1.6, -1.0, 1.0);\n"
    "    disp.y += waterWake(p).x;\n"
    "    return disp;\n"
    "#else\n"
    "    fold = 0.0;\n"
    "    vec3 g = waterGerstner(p, scale, nrm, crest);\n"
    "    g += waterSurfAdd(p, uTime, nrm);\n"
    "    g.y += waterWake(p).x;\n"
    "    return g;\n"
    "#endif\n"
    "}\n";

/* ---------------------------------------------------------------------------
   Vertex stage.
   With tessellation it is a pass-through: displacing before the patch is
   subdivided would only move the corners. Without it, this is where the surface
   is built.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_vert =
    "layout(location = 0) in vec3 position;\n"
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "\n"
    "#if WATER_TESS\n"
    "out vec2 tcWorldXZ;\n"
    "void main() {\n"
    "    tcWorldXZ = position.xz;\n"
    "}\n"
    "#else\n"
    "out vec3  vWorldPos;\n"
    "out vec3  vNormal;\n"
    "out vec4  vClip;\n"
    "out float vDepth;\n"
    "out vec2  vFlow;\n"
    "out float vCrest;\n"
    "out float vFold;\n"
    "out float vBaseY;\n"    /* water level before the waves                 */
    "out float vFall;\n"     /* 0..1 how much this point is falling water   */
    "out float vFallV;\n"    /* where it is down the WHOLE cascade, 0..1    */
    "out float vFallH;\n"    /* total height of that cascade                */
    "out vec2  vFallDir;\n"  /* which way it is going down                  */
    /* Without tessellation the grid is drawn twice: coarse over the whole world and fine around the camera
       (xy = offset, z = scale); narrow rivers fell between the coarse one's vertices. */
    "uniform vec4 uGridXform;\n"
    "out vec2  vGridXZ;\n"
    /* The fine wake mesh: at its edge (uWakeMorph.y meters) each vertex goes where the surrounding grid would put it
       (squares of uWakeMorph.x with origin at uWakeLattice, triangles a-d-b and b-d-e), and inwards to
       its exact place: no step between the two. uWakeMorph.z = 1 only when drawing the wake mesh. */
    "uniform vec4 uWakeMorph;\n"
    "uniform vec4 uWakeLattice;\n"
    "vec3 waterGridPoint(vec2 g) {\n"
    "    vec4 f = waterSampleField(g);\n"
    "    vec3 n; float cr, fo;\n"
    "    vec3 d = waterSurface(g, clamp(f.y / 1.5, 0.0, 1.0), n, cr, fo);\n"
    "    return vec3(g.x, f.x, g.y) + d;\n"
    "}\n"
    "/* Curl ribbon (uCurl.x > 0.5): position.x runs along one crest, position.z from the crest to the tip of the lip.\n"
    "   uCurl.y = number of the crest, uCurl.z = half length along the shore. */\n"
    "out float vCurlTip;\n"
    "void curlVertex() {\n"
    "    vec2 dir = uSurfDir;\n"
    "    vec2 side = vec2(dir.y, -dir.x);\n"
    "    float u = (position.x - 0.5) * 2.0 * uCurl.z;\n"
    "    float s = position.z;\n"
    "    \n"
    "    float lo = -uCurl.z, hi = uCurl.z, target = uCurl.y + 0.25;\n"
    "    /* the phase only grows towards the beach: bisect for this crest */\n"
    "    vec2 p = dir * lo + side * u;\n"
    "    float glo = beachPhaseAt(p, waterSampleField(p).y, uTime) + surfBend(u, lo, uTime) - target;\n"
    "    p = dir * hi + side * u;\n"
    "    float ghi = beachPhaseAt(p, waterSampleField(p).y, uTime) + surfBend(u, hi, uTime) - target;\n"
    "    for (int i = 0; i < 14; i++) {\n"
    "        float mid = 0.5 * (lo + hi);\n"
    "        p = dir * mid + side * u;\n"
    "        if (beachPhaseAt(p, waterSampleField(p).y, uTime) + surfBend(u, mid, uTime) - target > 0.0) hi = mid; else lo = mid;\n"
    "    }\n"
    "    p = dir * (0.5 * (lo + hi)) + side * u;\n"
    "    vec4 f = waterSampleField(p);\n"
    "    float d = f.y;\n"
    "    float raw = uSurfHeight * uSurfAmount / pow(max(d, 0.45), 0.25);\n"
    "    float height = 0.72 + 0.28 * sin(u * 0.057 + 2.0 * sin(u * 0.023 + uTime * 0.11));\n"
    "    float amp = min(min(raw, 0.78 * d), 0.6 / max(uSurfFreq * uSurfFreq, 0.001)) * height;\n"
    "    /* how far past the breaker limit: it starts to pitch, curls over, and collapses */\n"
    "    float br = raw / max(0.78 * d, 0.001) * (0.55 + 0.45 * height);\n"
    "    float curl = smoothstep(0.62, 1.15, br) * (1.0 - smoothstep(1.9, 2.9, br));\n"
    "    if (glo > 0.0 || ghi < 0.0 || d <= 0.3 || waterOpenness(f.x) < 0.5) { curl = 0.0; s = 0.0; }\n"
    "    vec3 root = waterGridPoint(p);\n"
    "    float turn = max(curl * 3.7, 0.001);\n"
    "    float len = amp * 1.7 * curl * (1.0 + 0.10 * s * sin(u * 0.9 + uTime * 2.3));\n"
    "    float r = len / turn;\n"
    "    float a = turn * s;\n"
    "    vec3 fwd = vec3(dir.x, 0.0, dir.y);\n"
    "    vec3 wp = root + fwd * (r * sin(a)) - vec3(0.0, r * (1.0 - cos(a)), 0.0);\n"
    "    float impact = smoothstep(1.15, 1.7, br) * (1.0 - smoothstep(2.3, 3.6, br));\n"
    "    if (glo > 0.0 || ghi < 0.0 || d <= 0.3) impact = 0.0;\n"
    "    if (uCurl.x > 1.5) {\n"
    "        /* the bank of water thrown up where the lip lands: rounded and thick, one shell per draw (uCurl.w) */\n"
    "        s = position.z;\n"
    "        float lay = uCurl.w / 3.0;\n"
    "        float ang = 3.14159265 * s;\n"
    "        float big = surfNoise(vec2(u * 0.4 + lay * 7.0, uTime * 1.3));\n"
    "        float lump = 1.0 + (surfNoise(vec2(u * 1.3 + lay * 13.0, s * 7.0 - uTime * 2.4)) - 0.5) * (0.5 + 0.6 * lay);\n"
    "        float tall = amp * impact * (0.75 + 0.9 * big) * (0.75 + 0.45 * lay);\n"
    "        float thick = amp * impact * (0.55 + 0.45 * lay);\n"
    "        wp = root + fwd * (amp * 0.75 - cos(ang) * thick * lump);\n"
    "        vec4 under = waterSampleField(wp.xz);\n"
    "        wp.y = under.x + surfHeightAt(wp.xz, under.y, uTime) - 0.2 + sin(ang) * tall * lump;\n"
    "        vNormal = normalize(-fwd * cos(ang) + vec3(0.0, sin(ang) + 0.2, 0.0));\n"
    "    }\n"
    "    vNormal = normalize(fwd * sin(a) + vec3(0.0, cos(a), 0.0));\n"
    "    vWorldPos = wp;\n"
    "    vDepth = max(d, 0.0);\n"
    "    vFlow = vec2(u, impact);\n"
    "    vCrest = 0.0;\n"
    "    vFold = uCurl.w / 3.0;\n"
    "    vBaseY = f.x;\n"
    "    vFall = 0.0;\n"
    "    vFallV = 0.0;\n"
    "    vFallH = 0.0;\n"
    "    vFallDir = vec2(0.0);\n"
    "    vGridXZ = wp.xz;\n"
    "    vCurlTip = (glo > 0.0 || ghi < 0.0) ? -1000.0 : (uCurl.x > 1.5 ? sin(3.14159265 * s) : s * curl);\n"
    "    gl_Position = uProjection * uView * vec4(wp, 1.0);\n"
    "    vClip = gl_Position;\n"
    "}\n"
    "void main() {\n"
    "    if (uCurl.x > 0.5) { curlVertex(); return; }\n"
    "    vCurlTip = 0.0;\n"
    "    vec2 gxz = position.xz * uGridXform.z + uGridXform.xy;\n"
    "    vGridXZ = gxz;\n"
    "    vec4 f = waterSampleField(gxz);\n"
    "    vDepth = f.y;\n"
    "    vFlow  = f.zw;\n"
    /* Waves fade out as the water gets shallow, so the surface meets the shore
       flat instead of stabbing through the beach. */
    "    float shoal = clamp(f.y / 1.5, 0.0, 1.0);\n"
    "    vec3 nrm; float crest;\n"
    "    vec3 disp = waterSurface(gxz, shoal, nrm, crest, vFold);\n"
    "    vBaseY = f.x;\n"
    "    vec2 fdir; float ftop, fbot, fslope;\n"
    "    vFall = waterFallAt(gxz, f.x, fdir, ftop, fbot, fslope);\n"
    "    vFallH = max(ftop - fbot, 0.0);\n"
    "    vFallV = (vFallH > 0.001) ? clamp((ftop - f.x) / vFallH, 0.0, 1.0) : 0.0;\n"
    "    vFallDir = fdir;\n"
    /* Stand the sheet a little clear of the rock. Do NOT try to hang it
       vertically from the lip instead: the terrain is a height field too, so
       the cliff is the same one-cell ramp the water is on, and a vertical
       curtain dropped from the ledge goes straight INSIDE the hillside and
       disappears. Stepping downhill by clearance/slope lifts the sheet off the
       face by a fixed distance whatever the angle, which is all it needs. */
    "    vec2 pw = gxz + fdir * (vFall * 0.15 / max(fslope, 0.5));\n"
    "    vec3 wp = vec3(pw.x, f.x, pw.y) + disp * (1.0 - vFall);\n"
    /* Falling water faces DOWNHILL, not up: shading it with the wave normal
       lights a vertical sheet as if it were a pond. */
    "    vec3 fnrm = normalize(vec3(fdir.x * fslope, 1.0, fdir.y * fslope));\n"
    "    vNormal = normalize(mix(nrm, fnrm, vFall));\n"
    "    if (uWakeMorph.z > 0.5) {\n"
    "        vec2 q = (gxz - uWake.xy) / uWake.z;\n"
    "        float ed = min(min(q.x, 1.0 - q.x), min(q.y, 1.0 - q.y)) * uWake.z;\n"
    "        float m = smoothstep(0.0, uWakeMorph.y, ed);\n"
    "        if (m < 0.999) {\n"
    "            float c = uWakeMorph.x;\n"
    "            vec2 l = (gxz - uWakeLattice.xy) / c;\n"
    "            vec2 i0 = floor(l); vec2 fr = l - i0;\n"
    "            vec2 g0 = uWakeLattice.xy + i0 * c;\n"
    "            vec3 A = waterGridPoint(g0), B = waterGridPoint(g0 + vec2(c, 0.0)), D = waterGridPoint(g0 + vec2(0.0, c));\n"
    "            vec3 cw;\n"
    "            if (fr.x + fr.y <= 1.0) cw = A + (B - A) * fr.x + (D - A) * fr.y;\n"
    "            else { vec3 E = waterGridPoint(g0 + vec2(c, c)); cw = E + (D - E) * (1.0 - fr.x) + (B - E) * (1.0 - fr.y); }\n"
    "            wp = mix(cw, wp, m);\n"
    "        }\n"
    "    }\n"
    "    vCrest = crest;\n"
    "    vWorldPos = wp;\n"
    "    gl_Position = uProjection * uView * vec4(wp, 1.0);\n"
    "    vClip = gl_Position;\n"
    "}\n"
    "#endif\n";

/* ---------------------------------------------------------------------------
   Tessellation control: pick a subdivision level per patch, and cull.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_tcs =
    "layout(vertices = 4) out;\n"
    "in  vec2 tcWorldXZ[];\n"
    "out vec2 teWorldXZ[];\n"
    "uniform float uTessNear;\n"   /* distance at which we use max subdivision */
    "uniform float uTessFar;\n"
    "uniform float uTessMax;\n"
    "\n"
    "float tessForEdge(vec2 a, vec2 b) {\n"
    "    vec2 mid = (a + b) * 0.5;\n"
    "    float d = distance(uCameraPos.xz, mid);\n"
    /* the triangles keep their size on screen: full subdivision up to uTessNear, then 1/distance (the old t^2 curve
       kept nearly all of it at 100 m, triangles of a pixel); none past uTessFar */
    "    float lvl = clamp(uTessMax * uTessNear / max(d, uTessNear), 1.0, uTessMax);\n"
    "    if (d > uTessFar) lvl = 1.0;\n"
    /* A falling sheet needs its subdivision in the VERTICAL, and how much it
       needs has nothing to do with how far away it is: one patch can span a
       thirty-unit cliff, and the distance rule would hand that drop two
       stretched triangles. Ask for roughly one row of vertices per half unit
       of fall instead. Both patches sharing this edge measure the same two
       endpoints, so the seam still matches and no crack opens. */
    "    vec4 fa = waterSampleCell(a);\n"
    "    vec4 fb = waterSampleCell(b);\n"
    "    if (fa.y > 0.0 && fb.y > 0.0) {\n"
    "        float drop = abs(fa.x - fb.x);\n"
    "        lvl = max(lvl, clamp(drop / 0.5, 1.0, 48.0));\n"
    "    }\n"
    "    return lvl;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "    teWorldXZ[gl_InvocationID] = tcWorldXZ[gl_InvocationID];\n"
    "    if (gl_InvocationID == 0) {\n"
    /*     A patch with no water under ANY corner is dry: setting its outer
           levels to zero discards the whole patch before it ever reaches the
           rasteriser, which is what lets a river cost only the cells it covers
           instead of the whole map. */
    "        float d0 = waterSampleField(tcWorldXZ[0]).y;\n"
    "        float d1 = waterSampleField(tcWorldXZ[1]).y;\n"
    "        float d2 = waterSampleField(tcWorldXZ[2]).y;\n"
    "        float d3 = waterSampleField(tcWorldXZ[3]).y;\n"
    "        float wet = max(max(d0, d1), max(d2, d3));\n"
    /*     With a sea the grid is stretched over four times the map, so a patch is
           ~270 units across and a whole lake fits inside one without touching
           any of its corners: looking at the corners alone threw such lakes away.
           Look inside too (7x7, ~1/8 of a patch apart) before calling it dry. */
    "        if (wet <= 0.0) {\n"
    "            for (int j = 1; j < 8 && wet <= 0.0; j++)\n"
    "                for (int i = 1; i < 8; i++) {\n"
    "                    vec2 qa = mix(tcWorldXZ[0], tcWorldXZ[1], float(i) / 8.0);\n"
    "                    vec2 qb = mix(tcWorldXZ[3], tcWorldXZ[2], float(i) / 8.0);\n"
    "                    wet = max(wet, waterSampleField(mix(qa, qb, float(j) / 8.0)).y);\n"
    "                }\n"
    "        }\n"
    "        if (wet <= 0.0) {\n"
    "            gl_TessLevelOuter[0] = 0.0;\n"
    "            gl_TessLevelOuter[1] = 0.0;\n"
    "            gl_TessLevelOuter[2] = 0.0;\n"
    "            gl_TessLevelOuter[3] = 0.0;\n"
    "            gl_TessLevelInner[0] = 0.0;\n"
    "            gl_TessLevelInner[1] = 0.0;\n"
    "            return;\n"
    "        }\n"
    /*     Shared edges must get identical levels from both patches or cracks
           open along the seam, so each level comes only from that edge's two
           endpoints -- never from the patch centre. */
    "        float e0 = tessForEdge(tcWorldXZ[3], tcWorldXZ[0]);\n"
    "        float e1 = tessForEdge(tcWorldXZ[0], tcWorldXZ[1]);\n"
    "        float e2 = tessForEdge(tcWorldXZ[1], tcWorldXZ[2]);\n"
    "        float e3 = tessForEdge(tcWorldXZ[2], tcWorldXZ[3]);\n"
    "        gl_TessLevelOuter[0] = e0;\n"
    "        gl_TessLevelOuter[1] = e1;\n"
    "        gl_TessLevelOuter[2] = e2;\n"
    "        gl_TessLevelOuter[3] = e3;\n"
    "        gl_TessLevelInner[0] = max(e1, e3);\n"
    "        gl_TessLevelInner[1] = max(e0, e2);\n"
    /*     A shore (some corner dry): the inside needs vertices close enough to
           draw the edge of the water, ~8 units, or a small lake in a big patch
           is two triangles. Only the INNER levels: the outer ones must stay
           as they are so the seam with the next patch still matches. */
    "        if (min(min(d0, d1), min(d2, d3)) <= 0.0) {\n"
    "            float shore = clamp(distance(tcWorldXZ[0], tcWorldXZ[1]) / 8.0, 1.0, 32.0);\n"
    "            gl_TessLevelInner[0] = max(gl_TessLevelInner[0], shore);\n"
    "            gl_TessLevelInner[1] = max(gl_TessLevelInner[1], shore);\n"
    "        }\n"
    "    }\n"
    "}\n";

/* ---------------------------------------------------------------------------
   Tessellation evaluation: this is where the surface actually gets its shape.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_tes =
    "layout(quads, fractional_odd_spacing, ccw) in;\n"
    "in vec2 teWorldXZ[];\n"
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "out vec3  vWorldPos;\n"
    "out vec3  vNormal;\n"
    "out vec4  vClip;\n"
    "out float vDepth;\n"
    "out vec2  vFlow;\n"
    "out float vCrest;\n"
    "out float vFold;\n"
    "out float vBaseY;\n"
    "out float vFall;\n"
    "out float vFallV;\n"
    "out float vFallH;\n"
    "out vec2  vFallDir;\n"
    "\n"
    "void main() {\n"
    "    vec2 a = mix(teWorldXZ[0], teWorldXZ[1], gl_TessCoord.x);\n"
    "    vec2 b = mix(teWorldXZ[3], teWorldXZ[2], gl_TessCoord.x);\n"
    "    vec2 p = mix(a, b, gl_TessCoord.y);\n"
    "\n"
    "    vec4 f = waterSampleField(p);\n"
    "    vDepth = f.y;\n"
    "    vFlow  = f.zw;\n"
    "    float shoal = clamp(f.y / 1.5, 0.0, 1.0);\n"
    "    vec3 nrm; float crest;\n"
    "    vec3 disp = waterSurface(p, shoal, nrm, crest, vFold);\n"
    /* Where the water is falling this is not a surface any more but a curtain:
       it stands clear of the rock, it carries no waves, and it faces downhill.
       See the vertex stage for why it is not hung vertically from the lip. */
    "    vBaseY = f.x;\n"
    "    vec2 fdir; float ftop, fbot, fslope;\n"
    "    vFall = waterFallAt(p, f.x, fdir, ftop, fbot, fslope);\n"
    "    vFallH = max(ftop - fbot, 0.0);\n"
    "    vFallV = (vFallH > 0.001) ? clamp((ftop - f.x) / vFallH, 0.0, 1.0) : 0.0;\n"
    "    vFallDir = fdir;\n"
    "    vec2 pw = p + fdir * (vFall * 0.15 / max(fslope, 0.5));\n"
    "    vec3 wp = vec3(pw.x, f.x, pw.y) + disp * (1.0 - vFall);\n"
    "    vec3 fnrm = normalize(vec3(fdir.x * fslope, 1.0, fdir.y * fslope));\n"
    "    vNormal = normalize(mix(nrm, fnrm, vFall));\n"
    "    vCrest = crest;\n"
    "    vWorldPos = wp;\n"
    "    gl_Position = uProjection * uView * vec4(wp, 1.0);\n"
    "    vClip = gl_Position;\n"
    "}\n";

/* ---------------------------------------------------------------------------
   Fragment: the photorealistic surface.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_frag =
    "in vec3  vWorldPos;\n"
    "uniform int  uHullN;\n"         /* boats: no sea inside their hulls */
    "uniform vec4 uHull[4];\n"       /* centre x, z and unit heading      */
    "uniform vec4 uHullSize[4];\n"   /* half length, half beam            */
    "in vec3  vNormal;\n"
    "in vec4  vClip;\n"
    "in float vDepth;\n"
    "in vec2  vFlow;\n"
    "in float vCrest;\n"
    "in float vFold;\n"
    "in float vBaseY;\n"
    "in float vFall;\n"
    "in float vFallV;\n"
    "in float vFallH;\n"
    "in vec2  vFallDir;\n"
    "out vec4 FragColor;\n"
    "\n"
    "uniform vec3  uSunDir;\n"       /* points FROM the surface TO the sun */
    "uniform vec3  uSunColor;\n"
    "uniform vec3  uAmbient;\n"
    "uniform mat4  uInvViewProj;\n"
    "uniform mat4  uViewProj;\n"
    "uniform vec2  uScreenSize;\n"
    "\n"
    "uniform sampler2D uSceneTex;\n"   /* opaque colour, for refraction + SSR   */
    "uniform sampler2D uDepthTex;\n"   /* opaque depth,  for thickness + SSR    */
    "uniform int   uHasScene;\n"
    "\n"
    "uniform vec3  uAbsorption;\n"     /* per-channel extinction, 1/metre       */
    "uniform vec3  uScatterColor;\n"   /* colour of light scattered back out    */
    "uniform float uRoughness;\n"
    "uniform float uRefractStrength;\n"
    "uniform float uFoamAmount;\n"
    "uniform float uFoamMaxCover;\n"
    "uniform sampler2D uFoamTex;\n"
    "uniform sampler2DArray uDetailTex;\n"   /* RG ripple slope, B foam lace, A ripple height (tileable); layer per style */
    "uniform int  uStyleN;\n"          /* styles in use; 1 = only the default one */
    "uniform vec4 uStyleAbs[8];\n"     /* absorption rgb, roughness */
    "uniform vec4 uStyleSca[8];\n"     /* scatter rgb, foam amount */
    "uniform vec4 uStyleDet[8];\n"     /* ripple strength, ripple scale, detail layer */
    "uniform vec3 uStyleClass;\n"      /* style of the sea, of lakes, of rivers */
    "uniform int  uStyleZones;\n"
    "uniform sampler2D uStyleMap0;\n"  /* zone weights of styles 0-3 */
    "uniform sampler2D uStyleMap1;\n"  /* zone weights of styles 4-7 */
    "uniform float uOpacity;\n"
    "uniform float uFallFoam;\n"     /* aeration down a waterfall */
    "uniform float uFallMist;\n"     /* the glow where it lands   */
    "uniform int   uDebug;\n"        /* G3D_WATER_DEBUG: 1 foam (shore, crest+breaking, persistent), 2 impact (boil, foam, n) */
    "\n"
    "uniform int   uFogEnabled;\n"
    "uniform vec3  uFogColor;\n"
    "uniform float uFogStart;\n"
    "uniform float uFogEnd;\n"
    "\n"
    "#if WATER_IBL\n"
    "uniform samplerCube uPrefilter;\n"
    "uniform float uPrefilterMips;\n"
    "uniform int   uHasIBL;\n"
    "#endif\n"
    "\n"
    /* --- small helpers --------------------------------------------------- */
    "float hash12(vec2 p) {\n"
    "    vec3 p3 = fract(vec3(p.xyx) * 0.1031);\n"
    "    p3 += dot(p3, p3.yzx + 33.33);\n"
    "    return fract((p3.x + p3.y) * p3.z);\n"
    "}\n"
    "\n"
    "float valueNoise(vec2 p) {\n"
    "    vec2 i = floor(p), f = fract(p);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    return mix(mix(hash12(i), hash12(i + vec2(1, 0)), f.x),\n"
    "               mix(hash12(i + vec2(0, 1)), hash12(i + vec2(1, 1)), f.x), f.y);\n"
    "}\n"
    "\n"
    /* World position of the opaque surface behind a screen pixel, from the
       depth buffer. Everything about thickness and shorelines depends on this. */
    "vec3 worldFromDepth(vec2 uv, float rawDepth) {\n"
    "    vec4 ndc = vec4(uv * 2.0 - 1.0, rawDepth * 2.0 - 1.0, 1.0);\n"
    "    vec4 w = uInvViewProj * ndc;\n"
    "    return w.xyz / w.w;\n"
    "}\n"
    "\n"
    /* GGX specular for a single directional light. */
    "float specGGX(vec3 N, vec3 V, vec3 L, float rough) {\n"
    "    vec3 H = normalize(V + L);\n"
    "    float a = max(rough * rough, 0.002);\n"
    "    float a2 = a * a;\n"
    "    float NdotH = max(dot(N, H), 0.0);\n"
    "    float NdotV = max(dot(N, V), 1e-4);\n"
    "    float NdotL = max(dot(N, L), 0.0);\n"
    "    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;\n"
    /* Water is very smooth, so a2 is tiny and d collapses to ~0 right on the
       specular peak. Unguarded, D goes to infinity there; multiplying that by a
       light colour with a zero channel yields 0*inf = NaN, which shows up as
       BLACK SPECKLES scattered over the wave crests. Clamp the denominator and
       cap the peak: infinite energy from a point highlight is unphysical anyway,
       and the cap is what stops fireflies. */
    "    float D = a2 / max(3.14159265 * d * d, 1.0e-7);\n"
    "    float k = a * 0.5;\n"
    "    float gv = NdotV / max(NdotV * (1.0 - k) + k, 1.0e-5);\n"
    "    float gl = NdotL / max(NdotL * (1.0 - k) + k, 1.0e-5);\n"
    "    return min(D * gv * gl * NdotL, 40.0);\n"
    "}\n"
    "\n"
    /* Detail ripples, from uDetailTex (built by the renderer: RG = slope of an FFT ripple spectrum, B = foam
       lace). Two copies are carried downstream at the speed of the water and cross-faded, each reset while it is
       invisible -- the flow-map trick, so the surface travels without stretching. A second, finer and rotated
       scale breaks the tile, and a slow drift keeps still water alive. Being a texture it is filtered by its
       mips: distant water calms down instead of shimmering. */
    "const mat2 kDetailRot = mat2(0.80, -0.60, 0.60, 0.80);\n"
    "vec2 detailSample(vec2 q, vec2 jit, vec2 ls) {\n"     /* ls = layer, 1/scale */
    "    vec2 d = uTime * vec2(0.021, 0.013);\n"
    "    q *= ls.y;\n"
    "    vec2 a = texture(uDetailTex, vec3(q * (1.0 / 6.0) + jit + d, ls.x)).rg - 0.5;\n"
    "    vec2 b = texture(uDetailTex, vec3(kDetailRot * q * (1.0 / 2.3) - jit - d * 1.7, ls.x)).rg - 0.5;\n"
    "    return (a + 0.65 * (kDetailRot * b)) * (1.0 / 0.14);\n"   /* 0.14 = one sigma of slope in the texture */
    "}\n"
    "vec3 detailNormal(vec2 p, vec2 flow, float strength, vec2 ls) {\n"
    "    float t = uTime * 0.5;\n"
    "    float ph0 = fract(t), ph1 = fract(t + 0.5);\n"
    "    float w = abs(0.5 - ph0) * 2.0;\n"                          /* weight of layer 1: 1 when layer 0 resets */
    "    vec2 j0 = vec2(0.31, 0.17) * floor(t), j1 = vec2(0.23, 0.41) * floor(t + 0.5) + 0.5;\n"
    "    vec2 s0 = detailSample(p - flow * ph0 * 2.0, j0, ls);\n"
    "    vec2 s1 = detailSample(p - flow * ph1 * 2.0, j1, ls);\n"
    "    vec2 sl = (s0 * (1.0 - w) + s1 * w) * inversesqrt((1.0 - w) * (1.0 - w) + w * w);\n"   /* blending two fields flattens them */
    "    sl *= 0.11 * strength;\n"
    "    return normalize(vec3(-sl.x, 1.0, -sl.y));\n"
    "}\n"
    "\n"
    /* The texture of white water: the foam lace of uDetailTex carried by the current (same two-phase trick, its
       own period so it never pulses with the ripples), plus a finer pass of it for the bubbles. */
    "float flowLace(vec2 p, vec2 flow, vec2 ls) {\n"
    "    float t = uTime * 0.6;\n"
    "    float ph0 = fract(t), ph1 = fract(t + 0.5);\n"
    "    float w = abs(0.5 - ph0) * 2.0;\n"
    "    vec2 j0 = vec2(0.37, 0.13) * floor(t), j1 = vec2(0.19, 0.29) * floor(t + 0.5) + 0.5;\n"
    "    vec2 q0 = (p - flow * ph0 / 0.6) * ls.y, q1 = (p - flow * ph1 / 0.6) * ls.y;\n"
    "    float a = texture(uDetailTex, vec3(q0 * (1.0 / 3.5) + j0, ls.x)).b;\n"
    "    float b = texture(uDetailTex, vec3(q1 * (1.0 / 3.5) + j1, ls.x)).b;\n"
    "    float fa = texture(uDetailTex, vec3(kDetailRot * q0 * (1.0 / 1.3) - j0, ls.x)).b;\n"
    "    float fb = texture(uDetailTex, vec3(kDetailRot * q1 * (1.0 / 1.3) - j1, ls.x)).b;\n"
    "    float n = max(a, 0.6 * fa) * (1.0 - w) + max(b, 0.6 * fb) * w;\n"
    "    return clamp(n * (1.0 + 0.6 * (1.0 - abs(w * 2.0 - 1.0))), 0.0, 1.0);\n"   /* the cross-fade dims it: give it back */
    "}\n"
    "\n"
    /* ---- Impact of the waterfalls (G3D_CASCADE_*) with the pool ----------------
       Where a waterfall lands the water is not still: the stream enters with air,
       the pool BOILS at the center (churned water, white and turquoise from the
       bubbles), ring waves go out and break as they move away, and the foam
       opens into shreds that fall apart. All analytic, stateless: a
       radial transport with two crossed phases (the flow map trick) carries the
       foam outwards without the pattern stretching. */
    "uniform int  uImpactN;\n"
    "uniform vec4 uImpact[8];\n"    /* xyz = center of the foot, w = impact radius */
    "uniform vec4 uImpactK[8];\n"   /* x = flow, y = foam, zw = half width of the curtain (vector) */
    "void waterImpacts(vec2 p, float level, out vec2 slope, out float foam, out float churn) {\n"
    "    slope = vec2(0.0); foam = 0.0; churn = 0.0;\n"
    "    for (int i = 0; i < 8; i++) {\n"
    "        if (i >= uImpactN) break;\n"
    "        vec4 c = uImpact[i]; vec4 k = uImpactK[i];\n"
    "        if (abs(level - c.y) > 3.0) continue;\n"   /* other water (the river above) */
    /*     the stream falls along a LINE (the curtain's width), not at a point */
    "        vec2 d = p - c.xz;\n"
    "        float l2 = dot(k.zw, k.zw);\n"
    "        float ta = l2 > 1.0e-4 ? clamp(dot(d, k.zw) / l2, -1.0, 1.0) : 0.0;\n"
    "        d -= k.zw * ta;\n"
    "        float r = length(d);\n"
    "        float R0 = max(c.w, 0.5);\n"
    "        float reach = R0 * (2.4 + 1.6 * k.x);\n"
    "        if (r > reach * 1.5) continue;\n"
    "        vec2 dir = d / max(r, 1.0e-3);\n"
    "        float seed = float(i) * 17.31;\n"
    /*     the boil */
    "        float core = exp(-(r * r) / (R0 * R0) * 1.2);\n"
    "        churn = max(churn, core * clamp(k.x, 0.3, 1.6));\n"
    "        vec2 bq = p * 1.7 + vec2(uTime * 1.9, -uTime * 1.3) + seed;\n"
    "        float b0 = valueNoise(bq), bx = valueNoise(bq + vec2(0.35, 0.0)), bz = valueNoise(bq + vec2(0.0, 0.35));\n"
    "        slope += vec2(b0 - bx, b0 - bz) * 2.2 * core * k.x;\n"
    /*     outgoing rings; the phase is warped with noise so they are not compass circles */
    "        float wob = valueNoise(dir * 2.3 + vec2(uTime * 0.21, seed)) * 2.5;\n"
    "        float wl = 1.1 + 0.12 * R0;\n"
    "        float ph = r * 6.2831853 / wl - uTime * 4.5 + wob;\n"
    "        float ring = exp(-r / (reach * 0.55)) * smoothstep(R0 * 0.4, R0 * 1.2, r);\n"
    "        slope += dir * cos(ph) * 0.30 * k.x * ring;\n"
    /*     foam: shreds dragged outwards; faster nearby, more and more broken */
    "        float sp = 0.9 + 0.9 * k.x;\n"
    "        float t0 = fract(uTime * 0.12), t1 = fract(uTime * 0.12 + 0.5);\n"
    "        float w = abs(0.5 - t0) * 2.0;\n"
    /*     noise in WORLD coordinates dragged outwards: with only the distance to the line, the
           pattern does not change across and comes out in straight stripes */
    "        vec2 q0 = p - dir * (t0 * sp * 8.3);\n"
    "        vec2 q1 = p - dir * (t1 * sp * 8.3);\n"
    "        float n0 = valueNoise(q0 * 0.55 + seed) * 0.62 + valueNoise(q0 * 1.6 + seed + 3.7) * 0.38;\n"
    "        float n1 = valueNoise(q1 * 0.55 + seed + 9.1) * 0.62 + valueNoise(q1 * 1.6 + seed + 1.3) * 0.38;\n"
    "        float n = mix(n0, n1, w);\n"
    "        float cover = 1.0 - smoothstep(R0 * 0.5, reach, r);\n"
    /*     away from the center the foam opens into LACE (thin threads with water in between), not blotches:
           the noise ridges (1-|2n-1|) give that net pattern; near the boil it fills in */
    "        float lace = 1.0 - abs(n * 2.0 - 1.0);\n"
    "        float fl = smoothstep(0.90 - 0.14 * cover, 0.975 - 0.05 * cover, lace);\n"
    "        float fb = smoothstep(0.70, 0.86, n) * cover * cover * cover;\n"
    "        float f = max(fl * (0.45 + 0.55 * cover), fb);\n"
    "        f *= smoothstep(reach * 1.5, reach * 0.8, r);\n"
    /*     the boil: almost all white but broken, with green water holes that open and close */
    "        float hv = valueNoise(p * 0.9 + vec2(uTime * 0.7, -uTime * 0.5) + seed) * 0.6 + n * 0.4;\n"
    "        f = max(f, smoothstep(0.25, 0.9, core) * smoothstep(0.25, 0.55, hv));\n"
    "        foam = max(foam, clamp(f * k.y, 0.0, 1.0));\n"
    "    }\n"
    "}\n"
    "\n"
    "#if WATER_SSR\n"
    /* Screen-space reflection. Marches the reflected ray in world space,
       projecting each step to compare against the depth buffer. Returns 0 in
       .a when nothing was hit, so the caller can fall back to the sky. */
    "vec4 traceSSR(vec3 origin, vec3 dir) {\n"
    "    const int STEPS = 24;\n"
    "    float stride = 0.6;\n"
    "    vec3 p = origin;\n"
    "    for (int i = 0; i < STEPS; i++) {\n"
    "        p += dir * stride;\n"
    "        stride *= 1.18;\n"           /* coarser as it travels: cheap distance LOD */
    "        vec4 proj = uViewProj * vec4(p, 1.0);\n"
    "        if (proj.w <= 0.0) break;\n"
    "        vec3 ndc = proj.xyz / proj.w;\n"
    "        vec2 uv = ndc.xy * 0.5 + 0.5;\n"
    "        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;\n"
    "        float sceneD = texture(uDepthTex, uv).r;\n"
    "        float rayD = ndc.z * 0.5 + 0.5;\n"
    /* Covering the ray on screen is not being hit by it: something much nearer than the ray (a rock or a lamp in
       front of the viewer) would be mirrored in water behind it. The surface found has to be where the ray is. */
    "        if (rayD > sceneD + 1.0e-5) {\n"
    "            vec3 found = worldFromDepth(uv, sceneD);\n"
    "            if (dot(found - origin, dir) <= 0.0 || length(found - p) > stride * 1.5 + 0.4) continue;\n"
    /*         Hit. Fade near the screen edges, or reflections pop as objects
               leave the frame. */
    "            vec2 edge = smoothstep(vec2(0.0), vec2(0.12), uv)\n"
    "                      * smoothstep(vec2(0.0), vec2(0.12), 1.0 - uv);\n"
    "            float fade = edge.x * edge.y;\n"
    "            return vec4(texture(uSceneTex, uv).rgb, fade);\n"
    "        }\n"
    "    }\n"
    "    return vec4(0.0);\n"
    "}\n"
    "#endif\n"
    "\n"
    "#if !WATER_TESS\n"
    "in vec2  vGridXZ;\n"
    "#if !WATER_TESS\n"
    "in float vCurlTip;\n"
    "#endif\n"
    "uniform vec4 uGridHole;\n"     /* the coarse one does not paint where the fine one is: xy = center, z = half side (0 = no hole) */
    "uniform vec4 uWakeHole;\n"     /* nor either of them where the wake mesh is (same) */
    "#endif\n"
    "void main() {\n"
    "#if !WATER_TESS\n"
    "    if (uCurl.x > 0.5 && vCurlTip < -0.5) discard;\n"
    "    if (uCurl.x > 1.5) {\n"
    "        vec2 q = vec2(vFlow.x, vWorldPos.y);\n"
    "        float n = 0.6 * surfNoise(q * vec2(1.8, 2.2) - vec2(0.0, uTime * 3.0))\n"
    "                + 0.4 * surfNoise(q * vec2(5.0, 6.0) - vec2(uTime, uTime * 4.5));\n"
    "        float bubbles = surfNoise(q * 14.0 + vec2(uTime * 2.0, -uTime * 6.0));\n"
    "        float solid = smoothstep(vFold * 0.5 - 0.22, vFold * 0.5 + 0.1, n);\n"
    "        float al = clamp(vFlow.y * 1.6, 0.0, 1.0) * solid * (0.99 - 0.32 * vFold) * smoothstep(0.0, 0.5, vCurlTip);\n"
    "        if (al < 0.02) discard;\n"
    "        float white = smoothstep(0.02, 0.6, vCurlTip + (n - 0.5) * 1.1);\n"
    "        vec3 water = vec3(0.10, 0.33, 0.38);\n"
    "        vec3 froth = vec3(0.93, 0.96, 0.98) * (0.82 + 0.22 * clamp(vNormal.y, 0.0, 1.0));\n"
    "        vec3 col = mix(water, froth, white) + vec3(0.16) * smoothstep(0.72, 0.95, bubbles) * (0.4 + white);\n"
    "        FragColor = vec4(col, al);\n"
    "        return;\n"
    "    }\n"
    "#endif\n"
    "#if !WATER_TESS\n"
    "    if (uGridHole.z > 0.0 && abs(vGridXZ.x - uGridHole.x) < uGridHole.z && abs(vGridXZ.y - uGridHole.y) < uGridHole.z) discard;\n"
    "    if (uWakeHole.z > 0.0 && abs(vGridXZ.x - uWakeHole.x) < uWakeHole.z && abs(vGridXZ.y - uWakeHole.y) < uWakeHole.z) discard;\n"
    "#endif\n"
    /* Dry ground: the field says there is no water here. */
    "    if (vDepth <= 0.0) discard;\n"
    /* And dry ground the INTERPOLATION invented. A dry cell reports the level
       of the water beside it, so that the sheet stays flat up to the shore
       instead of diving into the bank. Where two bodies of water at very
       different heights are separated by a dry ridge only a cell or two wide --
       a lake at the foot of a cliff with a stream on the plateau above, which
       is an ordinary thing to build -- each side of that ridge reports its own
       water, and the surface stretched between them is pure invention: a wall
       twenty units tall standing on the rock, or, where the ridge is ragged and
       one lone cell sides with the lake, a white SPIKE stabbing through the
       river. There is no level such a cell could report that would not produce
       one or the other: borrow the far water and you get the wall, keep your own
       ground and you get a spike the other way. A height field simply cannot
       hold two waters that close together at that distance apart.
       So the drawing refuses it instead. */
    "    vec4 fcell = waterSampleCell(vWorldPos.xz);\n"
    "    if (fcell.y <= 0.0) discard;\n"
    /* How far the surface may stray from the water level of the cell it stands
       over: as much as the water itself falls in one cell, plus a little. That
       keeps a WATERFALL, whose neighbouring cells really are metres apart, and
       throws away the bridge, whose neighbours are the same lake. Compared
       before the waves are added, so a big swell can never punch holes in the
       sea by being tall. */
    "    float cellSlope = waterLevelSlope(vWorldPos.xz, fcell.x).z;\n"
    "    if (abs(vBaseY - fcell.x) > 1.5 + cellSlope * max(uFieldCell, 0.05) * 1.5)\n"
    "        discard;\n"
    /* Inside a boat's hull there is no sea: an ellipse with blunt ends. */
    "    for (int i = 0; i < uHullN; i++) {\n"
    "        vec2 d = vWorldPos.xz - uHull[i].xy;\n"
    "        vec2 q = abs(vec2(dot(d, uHull[i].zw), dot(d, vec2(uHull[i].w, -uHull[i].z)))) / uHullSize[i].xy;\n"
    "        if (q.x * q.x * q.x + q.y * q.y * q.y < 1.0) discard;\n"
    "    }\n"
    "    if (uDepthOnly > 0.5) { FragColor = vec4(0.0); return; }\n"
    "\n"
    "    vec3 V = normalize(uCameraPos - vWorldPos);\n"
    "    vec2 screenUV = (vClip.xy / vClip.w) * 0.5 + 0.5;\n"
    "\n"
    /* Ripple detail fades with distance so the surface does not turn into
       aliased noise at the horizon. */
    "    float viewDist = length(uCameraPos - vWorldPos);\n"
    "    float detailFade = clamp(1.0 - viewDist / 220.0, 0.0, 1.0);\n"
    "    float shoal = clamp(vDepth / 1.5, 0.0, 1.0);\n"
    /* The spectral cascades already carry genuine small-scale waves, so the
       procedural ripples only need to fill in below the finest cascade. Leaving
       them at full strength there would bury the FFT detail under noise. */
    "#if WATER_SPECTRUM\n"
    "    float detailAmt = 0.45;\n"
    "#else\n"
    "    float detailAmt = 1.6;\n"
    "#endif\n"
    /* A river is glassy in its pools and broken in its rapids: the ripples grow with the speed of the water (inland
       water only; the sea has its own waves). */
    "    float flowSpeed = length(vFlow);\n"
    "    float inland = 1.0 - waterOpenness(vBaseY);\n"
    "    float flowRough = mix(1.0, mix(0.55, 2.4, smoothstep(0.25, 2.2, flowSpeed)), inland);\n"
    /* --- style of this pixel: zones painted over the field, then its class (sea / lake / river) --------- */
    "    int sA = 0, sB = 0; float wA = 1.0, wB = 0.0;\n"      /* the two strongest styles, for the detail */
    "    vec3 wAbs = uStyleAbs[0].rgb, wSca = uStyleSca[0].rgb; float wRough = uStyleAbs[0].w, wFoam = uStyleSca[0].w;\n"
    "    if (uStyleN > 1) {\n"
    "        float sw[8];\n"
    "        for (int i = 0; i < 8; i++) sw[i] = 0.0;\n"
    "        float zt = 0.0;\n"
    "        if (uStyleZones != 0) {\n"
    "            vec2 fu = waterFieldUV(vWorldPos.xz);\n"
    "            vec4 z0 = texture(uStyleMap0, fu), z1 = texture(uStyleMap1, fu);\n"
    "            float zs = dot(z0, vec4(1.0)) + dot(z1, vec4(1.0));\n"
    "            float k = 1.0 / max(zs, 1.0);\n"
    "            sw[0] = z0.x * k; sw[1] = z0.y * k; sw[2] = z0.z * k; sw[3] = z0.w * k;\n"
    "            sw[4] = z1.x * k; sw[5] = z1.y * k; sw[6] = z1.z * k; sw[7] = z1.w * k;\n"
    "            zt = min(zs, 1.0);\n"
    "        }\n"
    "        float op = waterOpenness(vBaseY), rv = smoothstep(0.35, 1.2, flowSpeed), rest = 1.0 - zt;\n"
    "        sw[int(uStyleClass.x)] += rest * op;\n"
    "        sw[int(uStyleClass.y)] += rest * (1.0 - op) * (1.0 - rv);\n"
    "        sw[int(uStyleClass.z)] += rest * (1.0 - op) * rv;\n"
    "        wAbs = vec3(0.0); wSca = vec3(0.0); wRough = 0.0; wFoam = 0.0; wA = -1.0; wB = -1.0;\n"
    "        for (int i = 0; i < 8; i++) {\n"
    "            if (i >= uStyleN) break;\n"
    "            float w = sw[i];\n"
    "            wAbs += w * uStyleAbs[i].rgb; wRough += w * uStyleAbs[i].w;\n"
    "            wSca += w * uStyleSca[i].rgb; wFoam += w * uStyleSca[i].w;\n"
    "            if (w > wA) { wB = wA; sB = sA; wA = w; sA = i; } else if (w > wB) { wB = w; sB = i; }\n"
    "        }\n"
    "    }\n"
    "    float dStr = detailAmt * detailFade * mix(0.4, 1.0, shoal) * flowRough;\n"
    "    vec4 dA = uStyleDet[sA];\n"
    "    vec3 dn = detailNormal(vWorldPos.xz, vFlow, dStr * dA.x, vec2(dA.z, 1.0 / dA.y));\n"
    "    if (wB > 0.02 && sB != sA) {\n"
    "        vec4 dB = uStyleDet[sB];\n"
    "        vec3 dn2 = detailNormal(vWorldPos.xz, vFlow, dStr * dB.x, vec2(dB.z, 1.0 / dB.y));\n"
    "        dn = normalize(mix(dn, dn2, wB / (wA + wB)));\n"
    "    }\n"
    "    vec3 base = vNormal;\n"
    "#if WATER_SPECTRUM\n"
    /* Rebuild the wave normal here rather than using the interpolated one: the
       automatic mip level is chosen per pixel, so distant water averages its
       waves instead of flickering between them. */
    "    vec2 sl = waterSpectrumSlopeAuto(vWorldPos.xz, shoal * waterWaveScale(vBaseY));\n"
    "    base = normalize(vec3(-sl.x, 1.0, -sl.y));\n"
    "#endif\n"
    /* the slope of the beach surf, per pixel: rebuilding the normal from the spectrum drops the one the vertices
       carry, and a wave lit as flat water cannot be seen however tall it is */
    "    if (uCurl.x < 0.5 && uSurfAmount > 0.0 && uSurfHeight > 0.0 && waterOpenness(vBaseY) > 0.5) {\n"
    "        const float e = 0.35;\n"
    "        vec2 p = vWorldPos.xz;\n"
    "        float h0 = surfHeightAt(p, waterSampleField(p).y, uTime);\n"
    "        float hx = surfHeightAt(p + vec2(e, 0.0), waterSampleField(p + vec2(e, 0.0)).y, uTime);\n"
    "        float hz = surfHeightAt(p + vec2(0.0, e), waterSampleField(p + vec2(0.0, e)).y, uTime);\n"
    "        float near = 1.0 - smoothstep(45.0, 110.0, viewDist);\n"    /* far bands only alias */
    "        base = normalize(base + near * vec3(-(hx - h0) / e, 0.0, -(hz - h0) / e));\n"
    "    }\n"
    "    if (uCurl.x > 0.5) base = normalize(vNormal);\n"
    "    float fCrest = vCrest, fFold = vFold;\n"
    "#if WATER_SPECTRUM\n"
    "    {\n"
    "        float hS, sc = shoal * waterWaveScale(vBaseY) * (1.0 - smoothstep(180.0, 600.0, distance(uCameraPos.xz, vWorldPos.xz)));\n"
    "        fFold = waterSpectrumFoamAuto(vWorldPos.xz, sc, hS) * (1.0 - vFall);\n"
    "        fCrest = clamp(hS * 2.6, -1.0, 1.0);\n"
    "    }\n"
    "#endif\n"
    "    vec3 N = normalize(base + vec3(dn.x, 0.0, dn.z) / dn.y);\n"
    "    vec2 impSlope; float impFoam, impChurn;\n"
    "    waterImpacts(vWorldPos.xz, vBaseY, impSlope, impFoam, impChurn);\n"
    "    impFoam *= 1.0 - vFall; impChurn *= 1.0 - vFall;\n"
    "    N = normalize(N + vec3(-impSlope.x, 0.0, -impSlope.y));\n"
    /* the wake: slope of its waves (one-cell differences) and its foam */
    "    vec2 wk = vec2(0.0);\n"
    "    if (uWake.w > 0.0) {\n"
    "        float c = uWake.w;\n"
    "        wk = waterWake(vWorldPos.xz);\n"
    "        float gx = waterWake(vWorldPos.xz + vec2(c, 0.0)).x - waterWake(vWorldPos.xz - vec2(c, 0.0)).x;\n"
    "        float gz = waterWake(vWorldPos.xz + vec2(0.0, c)).x - waterWake(vWorldPos.xz - vec2(0.0, c)).x;\n"
    "        N = normalize(N + vec3(-gx, 0.0, -gz) / (2.0 * c));\n"
    "    }\n"
    "    if (dot(N, V) < 0.0) N = reflect(N, V);\n"   /* never shade a back-face */
    /* Averaging the normal threw away sub-pixel wave detail; that detail was
       spreading the highlight, so put the energy back as roughness. Without
       this the distant sea turns into a mirror and the sun glint aliases into
       hard sparkling dots -- the classic specular-aliasing giveaway. */
    "    float roughDist = wRough + 0.28 * (1.0 - detailFade) + 0.20 * impChurn + 0.10 * inland * smoothstep(0.8, 2.5, flowSpeed);\n"
    /* the remembered foam (see the foam pass): on inland water it is the white water of the river */
    "    float persist = texture(uFoamTex, waterFieldUV(vWorldPos.xz)).r;\n"
    "    float lace = flowLace(vWorldPos.xz, vFlow, vec2(dA.z, 1.0 / dA.y));\n"
    "    if (wB > 0.02 && sB != sA) lace = mix(lace, flowLace(vWorldPos.xz, vFlow, vec2(uStyleDet[sB].z, 1.0 / uStyleDet[sB].y)), wB / (wA + wB));\n"
    "    float thr = 0.92 - 0.72 * lace;\n"
    "    float whiteWater = smoothstep(thr - 0.10, thr + 0.06, persist) * inland * detailFade;\n"
    "    float aerate = smoothstep(0.35, 0.85, persist) * inland;\n"
    "\n"
    /* --- how much water the view ray travels through ---------------------- */
    "    float column = vDepth;\n"
    "    vec3 bottomWorld = vWorldPos - vec3(0.0, vDepth, 0.0);\n"
    "    if (uHasScene != 0) {\n"
    "        float sceneD = texture(uDepthTex, screenUV).r;\n"
    "        bottomWorld = worldFromDepth(screenUV, sceneD);\n"
    /*     Distance along the VIEW RAY, not straight down: at a grazing angle you
           are looking through far more water than the vertical depth, which is
           exactly why a shallow sea still reads as deep blue toward the horizon. */
    "        column = max(length(bottomWorld - vWorldPos), 0.0);\n"
    "    }\n"
    "\n"
    /* --- refraction ------------------------------------------------------- */
    "    vec3 refracted;\n"
    "    float bendScale = clamp(column * 0.12, 0.0, 1.0) * uRefractStrength;\n"
    "    vec2 refrUV = screenUV + N.xz * bendScale * 0.06;\n"
    "    float usedColumn = column;\n"
    "    if (uHasScene != 0) {\n"
    "        float rd = texture(uDepthTex, refrUV).r;\n"
    "        vec3 rw = worldFromDepth(refrUV, rd);\n"
    /*     If the offset lands on something IN FRONT of the water, that pixel is
           not underwater and bending it in would smear a foreground object
           across the surface. Fall back to the straight sample. */
    "        if (dot(rw - vWorldPos, V) > 0.0) {\n"
    "            refrUV = screenUV;\n"
    "        } else {\n"
    "            usedColumn = max(length(rw - vWorldPos), 0.0);\n"
    "        }\n"
    "        refracted = texture(uSceneTex, refrUV).rgb;\n"
    "    } else {\n"
    "        refracted = wSca;\n"
    "    }\n"
    "\n"
    /* --- Beer-Lambert absorption ------------------------------------------ */
    /* Water does not have a "colour"; it absorbs red first, then green, and
       blue last. Letting the depth drive per-channel extinction is what gives
       the real turquoise-to-deep-blue gradient instead of a flat blue tint. */
    "    vec3 T = exp(-wAbs * usedColumn);\n"
    "    vec3 body = refracted * T + wSca * (1.0 - T);\n"
    /* Water full of bubbles at the foot of a waterfall: light bounces off the air and
       comes out clear and turquoise, the bottom is less visible. */
    "    vec3 aerated = (wSca * 2.0 + vec3(0.08, 0.11, 0.11)) * (uSunColor * 0.35 + uAmbient * 1.0);\n"
    "    body = mix(body, aerated, clamp(max(impChurn, aerate * 0.8) * 0.75, 0.0, 0.85));\n"
    "\n"
    /* --- reflection -------------------------------------------------------- */
    "    vec3 R = reflect(-V, N);\n"
    "    R.y = abs(R.y);\n"                 /* keep it out of the ground */
    "    vec3 reflection = wSca * 1.5 + uAmbient;\n"
    "#if WATER_IBL\n"
    "    if (uHasIBL != 0) {\n"
    "        float lod = roughDist * uPrefilterMips;\n"
    "        reflection = textureLod(uPrefilter, R, lod).rgb;\n"
    "    }\n"
    "#endif\n"
    "#if WATER_SSR\n"
    "    if (uHasScene != 0) {\n"
    "        vec4 ssr = traceSSR(vWorldPos, R);\n"
    "        reflection = mix(reflection, ssr.rgb, ssr.a);\n"
    "    }\n"
    "#endif\n"
    "\n"
    /* --- Fresnel ----------------------------------------------------------- */
    /* F0 = 0.02 is water's real reflectance at normal incidence. It is why water
       looks transparent underfoot and mirror-like toward the horizon. */
    "    float NdotV = max(dot(N, V), 0.0);\n"
    "    float F = 0.02 + 0.98 * pow(1.0 - NdotV, 5.0);\n"
    "\n"
    /* --- sun specular + subsurface scattering ------------------------------ */
    "    vec3 L = normalize(uSunDir);\n"
    "    float spec = specGGX(N, V, L, max(roughDist, 0.02));\n"
    /* x2 is the sea's sun path; on a river the ripples tilt so many facets toward the sun that the same gain
       burns the rapids into one white smear, and white water scatters instead of mirroring */
    "    vec3 specular = uSunColor * spec * mix(2.0, 0.7, inland) * (1.0 - 0.8 * whiteWater);\n"
    "\n"
    /* Light that entered the wave, bounced around inside and came back out
       toward the viewer. Strongest looking INTO the sun through a raised crest,
       which is the glow that makes waves look like water and not glass. */
    "    float sss = pow(clamp(dot(V, -normalize(L + N * 0.6)), 0.0, 1.0), 4.0);\n"
    "    sss *= clamp(fCrest * 0.5 + 0.5, 0.0, 1.0) * shoal;\n"
    "    vec3 scatter = wSca * uSunColor * sss * 1.4;\n"
    "\n"
    "    vec3 color = mix(body, reflection, F) + specular + scatter;\n"
    "\n"
    /* --- foam --------------------------------------------------------------- */
    /* Two sources: the thin rim where water meets solid geometry, and the
       crests of steep waves. Both are modulated by noise so the line never
       reads as a clean geometric band. */
    "    float foamNoise = valueNoise(vWorldPos.xz * 1.6 + vec2(uTime * 0.25, uTime * 0.17));\n"
    /* Shoreline foam comes from TWO independent measures of shallowness, and the
       stronger wins.
        - the field's own water depth, which is always available and is what
          actually defines the shore;
        - the thickness of water along the view ray, which additionally catches
          foam against anything else standing in the water (rocks, hulls, piers).
       Relying only on the second, as this did at first, means no shoreline foam
       at all whenever the scene depth capture is unavailable. */
    /* A shore is where the water EDGE is, and the edge is where depth changes
       fast -- not merely where the water happens to be thin. Keying foam on
       thinness alone paints an entire flooded plain white, because a shallow
       sheet spread over flat ground is thin everywhere. Sampling the depth a
       little away and taking the gradient distinguishes the two: it is large at
       a real waterline and near zero across a uniform film. */
    "    float dHere = vDepth;\n"
    "    vec4 fX = waterSampleField(vWorldPos.xz + vec2(2.0, 0.0));\n"
    "    vec4 fZ = waterSampleField(vWorldPos.xz + vec2(0.0, 2.0));\n"
    "    float dX = fX.y, dZ = fZ.y;\n"
    "    float depthGrad = (abs(dX - dHere) + abs(dZ - dHere)) * 0.5;\n"
    "    float atEdge = smoothstep(0.05, 0.45, depthGrad);\n"
    "    float rimField = 1.0 - clamp(vDepth / 0.9, 0.0, 1.0);\n"
    "    float shoreFoam = smoothstep(0.18, 0.85, rimField * (0.7 + 0.5 * foamNoise)) * atEdge;\n"
    "    if (uHasScene != 0) {\n"
    "        float rim = 1.0 - clamp(column / 1.1, 0.0, 1.0);\n"
    "        shoreFoam = max(shoreFoam,\n"
    "                        smoothstep(0.25, 0.95, rim * (0.65 + 0.5 * foamNoise)) * atEdge);\n"
    /*     Against things that are NOT the terrain (cliffs, islets, piers, hulls modelled on top): the field is deep
           and uniform there, so atEdge never fires. Water that is deep by the field but thin along the view ray is
           water touching an object: a band of foam that breathes, like water lapping at the rock. */
    "        float deepF = smoothstep(0.8, 1.6, vDepth);\n"
    "        float lap = 0.75 + 0.35 * sin(uTime * 1.7 + foamNoise * 6.0);\n"
    "        float rimObj = 1.0 - clamp(column / (2.0 * lap), 0.0, 1.0);\n"
    "        shoreFoam = max(shoreFoam, smoothstep(0.25, 0.9, rimObj * (0.6 + 0.6 * foamNoise)) * deepF);\n"
    "    }\n"
    /* Surf rolls along the shore rather than sitting still. Driven by the noise
       field, NOT by a plain sine of world position: a clean sine is coherent
       across the whole map and shows up as regular parallel stripes over every
       water surface in the scene. */
    "    float surge = valueNoise(vWorldPos.xz * 0.12 - vec2(uTime * 0.35, uTime * 0.2));\n"
    "    shoreFoam *= 0.55 + 0.75 * surge;\n"
    /* Running water does not keep a white rim along its banks (it is carried away): that rule is for lakes and the
       sea. In a narrow shallow river every pixel is "near the edge", and it painted the whole channel milky. */
    "    shoreFoam *= 1.0 - 0.8 * smoothstep(0.15, 0.7, flowSpeed) * inland;\n"
    /* Breaking surf. A wave topples when its height passes roughly 0.78 of the
       water depth, so the white line appears where the crest is large compared
       with what is left under it -- which is why breakers form on the bar and
       not out at sea, and why they hug the shoreline's shape. */
    "    float surfFoam = 0.0;\n"
    "    if (uSurfAmount > 0.0 && vDepth > 0.0 && waterOpenness(vBaseY) > 0.5) {\n"
    "        float fu = vWorldPos.x * uSurfDir.y - vWorldPos.z * uSurfDir.x;\n"
    "        float ph = beachPhaseAt(vWorldPos.xz, vDepth, uTime) + surfBend(fu, dot(vWorldPos.xz, uSurfDir), uTime);\n"
    "        float band = sin(ph * 6.2831853);\n"
    "        float crest = max(band, 0.0);\n"
    /*     A white line riding the crest where the wave is at the breaker limit, with some left behind it. */
    "        float top = pow(0.5 + 0.5 * band, 4.0);\n"
    "        float breaking = smoothstep(0.75, 1.05, surfBreakiness(vDepth));\n"
    "        float line = smoothstep(0.55, 0.9, top) + 0.3 * smoothstep(0.0, 1.0, crest);\n"
    "        surfFoam = breaking * min(line, 1.0) * (0.75 + 0.5 * foamNoise) * surfGroup(fu, vDepth, ph);\n"
    "    }\n"
    "    float crestFoam = smoothstep(0.86, 1.08, fCrest * (0.7 + 0.5 * foamNoise));\n"
    "    crestFoam = max(crestFoam, surfFoam);\n"
    "    float surfWhite = 0.0;\n"
    "    if (uCurl.x < 0.5 && waterOpenness(vBaseY) > 0.5) {\n"
    "        vec3 st = surfState(vWorldPos.xz, vDepth, uTime);\n"
    "        float gone = smoothstep(1.35, 2.2, st.x);\n"
    "        if (gone > 0.0) {\n"
    "            vec2 q = vWorldPos.xz - uSurfDir * uTime * 2.5;\n"
    "            float n = 0.6 * surfNoise(q * 1.3) + 0.4 * surfNoise(q * 3.7 + vec2(uTime, -uTime * 0.7));\n"
    "            float body = smoothstep(0.25, 0.8, st.y);\n"
    "            float trail = 0.45 * smoothstep(0.35, 0.75, n);\n"
    "            surfWhite = gone * max(body * smoothstep(0.15, 0.6, n + 0.25 * body), trail);\n"
    "        }\n"
    "    }\n"
    "#if !WATER_TESS\n"
    "    if (uCurl.x > 0.5) surfWhite = smoothstep(0.35, 0.95, vCurlTip + (surfNoise(vec2(vFlow.x * 1.8, vCurlTip * 6.0 - uTime * 2.0)) - 0.5) * 0.7);\n"
    "#endif\n"
    /* Foam from the Jacobian: where the horizontal displacement has folded the
       surface over itself, the wave is physically breaking. This tracks the real
       geometry rather than a height threshold, so foam appears on the faces that
       are actually pitching forward instead of on every high point. */
    "    float breakFoam = smoothstep(0.75, 1.35, fFold * (0.6 + 0.7 * foamNoise));\n"
    /* The remembered foam is the dominant term where a wave has already gone
       through; the instantaneous ones only add the sharp edges on top. */
    "    float cov = 1.0 - (1.0 - clamp(shoreFoam,  0.0, 1.0))\n"
    "                    * (1.0 - clamp(crestFoam,  0.0, 1.0))\n"
    "                    * (1.0 - clamp(breakFoam,  0.0, 1.0))\n"
    "                    * (1.0 - clamp(persist * 0.45 * (1.0 - inland), 0.0, 1.0));\n"
    "    float foam = min(cov * wFoam, uFoamMaxCover);\n"
    "    foam = max(foam, impFoam * 0.92);\n"
    "    foam = max(foam, whiteWater * 0.97 * clamp(wFoam / 0.55, 0.0, 1.5));\n"
    "    foam = max(foam, smoothstep(0.05, 0.9, wk.y * (0.55 + 0.9 * foamNoise)) * 0.95);\n"
    "    foam = max(foam, clamp(surfWhite, 0.0, 1.0) * 0.96);\n"
    "    vec3 foamColor = (uSunColor * 0.5 + uAmbient) * (0.85 + 0.15 * foamNoise);\n"
    "    color = mix(color, foamColor, foam);\n"
    "\n"
    /* --- opacity ------------------------------------------------------------ */
    /* Thin water at the shore must fade out, or the sheet ends in a hard line
       on the sand. Foam and glancing angles both push it back to opaque. */
    "    float alpha = clamp(column / 0.45, 0.0, 1.0);\n"
    "    alpha = max(alpha, F);\n"
    "    alpha = max(alpha, foam);\n"
    /* Where the water is FALLING this same mesh is the curtain, so it must not
       fade out -- it used to, because a separate pass hung quads over the drop
       and two transparent surfaces on the same pixels wash each other out. One
       mesh needs no such truce; the fade now only applies to steep water we did
       NOT recognise as a fall. */
    /* Only WET neighbours count. In a dry cell the field texture stores the
       GROUND height, not a water level, so comparing against one measures the
       bank rather than the water -- and beside any shore with relief that reads
       as a huge drop and fades the water away. With ponds among hills nearly
       every pixel is within a couple of units of high dry ground, which made the
       water vanish completely. */
    "    float lg = (abs(fX.x - vBaseY) + abs(fZ.x - vBaseY)) * 0.5;\n"
    "    alpha *= 1.0 - 0.9 * smoothstep(1.2, 3.5, lg) * (1.0 - vFall);\n"
    "\n"
    /* --- falling water ------------------------------------------------------ */
    /* The curtain, drawn by the surface itself. Everything here is keyed on the
       position within the WHOLE cascade, never on this cell: a fall measured
       per cell restarts its foam ramp and its scroll speed at every step, which
       is exactly what makes a tall drop read as a staircase. */
    "    if (vFall > 0.002) {\n"
    "        float drop = max(vFallH, 0.5);\n"
    /*     Water accelerates as it falls, so the streaks must too -- a constant
           scroll speed is the giveaway that reads as a moving texture instead of
           falling water. Distance under gravity goes as t^2, hence the sqrt. */
    "        float fspeed = sqrt(2.0 * 9.81 * drop) * 0.25;\n"
    /*     Across the fall, a WORLD coordinate: the streaks then run continuously
           over a wide curtain instead of repeating per patch. */
    "        vec2 across = vec2(-vFallDir.y, vFallDir.x);\n"
    "        vec2 fuv = vec2(dot(vWorldPos.xz, across),\n"
    "                        vFallV * drop - uTime * fspeed);\n"
    "        float s1 = valueNoise(vec2(fuv.x * 1.7, fuv.y * 0.6));\n"
    "        float s2 = valueNoise(vec2(fuv.x * 3.9, fuv.y * 1.1) + 31.7);\n"
    "        float streak = s1 * 0.65 + s2 * 0.35;\n"
    /*     Coherent at the lip, aerated by the time it lands. */
    "        float breakup = smoothstep(0.15, 1.0, vFallV);\n"
    "        float ffoam = clamp((streak * 0.55 + 0.25) * breakup * uFallFoam, 0.0, 0.85);\n"
    "        ffoam = max(ffoam, smoothstep(0.8, 1.0, vFallV) * 0.6 * uFallFoam);\n"
    "        vec3 flight = uSunColor * 0.75 + uAmbient;\n"
    "        vec3 fbody = wSca * (0.7 + 0.6 * streak) + flight * 0.18;\n"
    "        vec3 fcolor = mix(fbody, flight * (0.85 + 0.15 * streak), ffoam);\n"
    "        float mist = smoothstep(0.82, 1.0, vFallV) * uFallMist;\n"
    "        fcolor = mix(fcolor, flight * 0.95, mist * 0.6);\n"
    /*     A single sheet can afford to be nearly opaque. The old quad curtains
           could not: a tall cascade was several of them deep along the view ray
           and they stacked into flat white, so their alpha had to be held down
           to 0.72 and the water looked like gauze. */
    "        float falpha = clamp(mix(0.42, 0.92, breakup) * (0.8 + 0.3 * streak),\n"
    "                             0.0, 1.0);\n"
    "        falpha = max(falpha, ffoam);\n"
    "        color = mix(color, fcolor, vFall);\n"
    "        alpha = mix(alpha, falpha, vFall);\n"
    "    }\n"
    "    alpha *= uOpacity;\n"
    "    if (uHasScene == 0) alpha = max(alpha, 0.7);\n"
    "\n"
    /* --- fog ---------------------------------------------------------------- */
    "    if (uFogEnabled != 0) {\n"
    "        float fogT = clamp((viewDist - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);\n"
    "        color = mix(color, uFogColor, fogT);\n"
    "    }\n"
    "    color = g3dAerial(vWorldPos - uCameraPos, color);\n"   /* the physical sky's air (G3D_SET_ATMOSPHERE) */
    "\n"
    "    if (uDebug == 1) { FragColor = vec4(shoreFoam, max(crestFoam, breakFoam), persist, 1.0); return; }\n"
    "    if (uDebug == 3) { FragColor = vec4(surfFoam, smoothstep(0.86, 1.08, fCrest * (0.7 + 0.5 * foamNoise)), breakFoam, 1.0); return; }\n"
    "    if (uDebug == 4) { FragColor = vec4(persist, whiteWater, clamp(flowSpeed / 3.0, 0.0, 1.0), 1.0); return; }\n"
    "    if (uDebug == 2) { FragColor = vec4(impChurn, impFoam, float(uImpactN) / 8.0, 1.0); return; }\n"
    "    FragColor = vec4(color, alpha);\n"
    "}\n";

/* ---------------------------------------------------------------------------
   Waterfalls.
   A height field cannot express falling water: a cliff becomes a steep ramp one
   cell wide, which reads as water sliding down a slope. Where the field detects
   a real drop it emits a VERTICAL sheet, drawn with this shader instead of the
   surface one -- falling water is not a surface seen from above but a curtain
   seen edge-on, so it wants vertical streaks, foam that builds on the way down,
   and mist where it lands, none of which the surface shader has any notion of.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_fall_vert =
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec3 attribs;\n"   /* u across, v down, fall height */
    "uniform mat4 uView;\n"
    "uniform mat4 uProjection;\n"
    "out vec3  vWorldPos;\n"
    "out vec2  vUV;\n"
    "out float vFallHeight;\n"
    "void main() {\n"
    "    vWorldPos = position;\n"
    "    vUV = attribs.xy;\n"
    "    vFallHeight = attribs.z;\n"
    "    gl_Position = uProjection * uView * vec4(position, 1.0);\n"
    "    gl_Position.z -= 0.0001 * gl_Position.w;\n"   /* keep it off the cliff face */
    "}\n";

static const char *g3d_water_glsl_fall_frag =
    "in vec3  vWorldPos;\n"
    "in vec2  vUV;\n"
    "in float vFallHeight;\n"
    "out vec4 FragColor;\n"
    "uniform float uTime;\n"
    "uniform vec3  uCameraPos;\n"
    "uniform vec3  uSunColor;\n"
    "uniform vec3  uAmbient;\n"
    "uniform vec3  uScatterColor;\n"
    "uniform float uFoamAmount;\n"
    "uniform float uFoamMaxCover;\n"
    "uniform sampler2D uFoamTex;\n"
    "uniform float uMist;\n"
    "uniform int   uFogEnabled;\n"
    "uniform vec3  uFogColor;\n"
    "uniform float uFogStart;\n"
    "uniform float uFogEnd;\n"
    "\n"
    "float hash12(vec2 p) {\n"
    "    vec3 p3 = fract(vec3(p.xyx) * 0.1031);\n"
    "    p3 += dot(p3, p3.yzx + 33.33);\n"
    "    return fract((p3.x + p3.y) * p3.z);\n"
    "}\n"
    "float valueNoise(vec2 p) {\n"
    "    vec2 i = floor(p), f = fract(p);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    return mix(mix(hash12(i), hash12(i + vec2(1, 0)), f.x),\n"
    "               mix(hash12(i + vec2(0, 1)), hash12(i + vec2(1, 1)), f.x), f.y);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "    float drop = max(vFallHeight, 0.5);\n"
    /* Water accelerates as it falls, so the streaks must too -- a constant
       scroll speed is the giveaway that reads as a moving texture rather than
       falling water. Distance under gravity goes as t^2, hence the sqrt. */
    "    float fallSpeed = sqrt(2.0 * 9.81 * drop) * 0.25;\n"
    "    float v = vUV.y;\n"
    /* vUV.x is a WORLD coordinate across the fall, so the streaks run
       continuously over every sheet that makes up a wide curtain. */
    "    vec2 uv = vec2(vUV.x, v * drop - uTime * fallSpeed);\n"
    "\n"
    /* Streaks: noise stretched hard along the fall direction. */
    "    float s1 = valueNoise(vec2(uv.x * 1.7, uv.y * 0.6));\n"
    "    float s2 = valueNoise(vec2(uv.x * 3.9, uv.y * 1.1) + 31.7);\n"
    "    float streak = s1 * 0.65 + s2 * 0.35;\n"
    "\n"
    /* The sheet breaks up as it descends: coherent at the lip, aerated toward
       the bottom. Deliberately short of saturating -- letting foam reach 1 turns
       the whole lower half into flat white, and several sheets seen through one
       another then blow out completely. */
    "    float breakup = smoothstep(0.15, 1.0, v);\n"
    "    float foam = clamp((streak * 0.55 + 0.25) * breakup * uFoamAmount, 0.0, 0.8);\n"
    "    foam = max(foam, smoothstep(0.8, 1.0, v) * 0.55 * uFoamAmount);\n"
    "\n"
    "    vec3 light = uSunColor * 0.75 + uAmbient;\n"
    "    vec3 body = uScatterColor * (0.7 + 0.6 * streak) + light * 0.18;\n"
    "    vec3 color = mix(body, light * (0.85 + 0.15 * streak), foam);\n"
    "\n"
    /* Mist where it lands: a soft glow at the foot of the sheet. */
    "    float mist = smoothstep(0.82, 1.0, v) * uMist;\n"
    "    color = mix(color, light * 0.95, mist * 0.6);\n"
    "\n"
    /* Thin and see-through at the lip, dense and white further down; the mist
       fades out again so the base does not end on a hard edge. */
    /* Kept well below opaque on purpose: a tall cascade is many sheets deep
       along the view ray, and near-opaque ones stack into a flat white wall. */
    "    float alpha = mix(0.28, 0.72, breakup);\n"
    "    alpha = max(alpha, foam * 0.8);\n"
    "    alpha *= 1.0 - smoothstep(0.93, 1.0, v) * 0.55;\n"
    "    alpha = clamp(alpha * (0.75 + 0.35 * streak), 0.0, 1.0);\n"
    "\n"
    "    if (uFogEnabled != 0) {\n"
    "        float d = length(uCameraPos - vWorldPos);\n"
    "        float fogT = clamp((d - uFogStart) / max(uFogEnd - uFogStart, 0.001), 0.0, 1.0);\n"
    "        color = mix(color, uFogColor, fogT);\n"
    "    }\n"
    "    FragColor = vec4(color, alpha);\n"
    "}\n";

/* ---------------------------------------------------------------------------
   Caustics: the moving net of light on everything under the water.
   A full-screen pass, so no other shader in the engine has to know about it --
   it recovers each pixel's world position from the depth buffer, asks the field
   whether that point is submerged, and adds light where the surface above is
   focusing it. Compiled with the same common block, so it samples the field and
   the spectrum exactly the way the surface does.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_caustics_vert =
    "out vec2 vUV;\n"
    /* Full-screen triangle from gl_VertexID: no vertex buffer needed. */
    "void main() {\n"
    "    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    "    vUV = p;\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *g3d_water_glsl_caustics_frag =
    "in vec2 vUV;\n"
    "out vec4 FragColor;\n"
    "uniform sampler2D uDepthTex;\n"
    "uniform sampler2D uSceneTex;\n"   /* the bottom already lit: the caustic BRIGHTENS it, it does not paint it */
    "uniform int   uHasScene;\n"
    "uniform mat4  uInvViewProj;\n"
    "uniform vec3  uSunDir;\n"
    "uniform vec3  uSunColor;\n"
    "uniform vec3  uAbsorption;\n"
    "uniform float uStrength;\n"
    "uniform float uFlipY;\n"
    "uniform int   uVolN;\n"                    /* manual water volumes (g3d_water_volume_add) */
    "uniform vec4  uVol0, uVolY0, uVol1, uVolY1;\n"
    "\n"
    "float chash(vec2 p) {\n"
    "    vec3 p3 = fract(vec3(p.xyx) * 0.1031);\n"
    "    p3 += dot(p3, p3.yzx + 33.33);\n"
    "    return fract((p3.x + p3.y) * p3.z);\n"
    "}\n"
    "float cnoise(vec2 p) {\n"
    "    vec2 i = floor(p), f = fract(p);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    return mix(mix(chash(i), chash(i + vec2(1, 0)), f.x),\n"
    "               mix(chash(i + vec2(0, 1)), chash(i + vec2(1, 1)), f.x), f.y);\n"
    "}\n"
    /* The caustic net pattern at point 'entry' (where the light entered) */
    "float causticWeb(vec2 entry) {\n"
    "    const mat2 rot = mat2(0.6, -0.8, 0.8, 0.6);\n"
    "    vec2 e1 = entry * 0.42 + vec2(uTime * 0.30, uTime * 0.19);\n"
    "    vec2 e2 = entry * 0.47 - vec2(uTime * 0.23, uTime * 0.27);\n"
    "    float n1 = cnoise(e1) + 0.5 * cnoise(e1 * 2.1 + 17.0);\n"
    "    float n2 = cnoise(e2) + 0.5 * cnoise(e2 * 2.3 - 11.0);\n"
    "    float ridge = 1.0 - clamp(abs(n1 - n2) * 3.2, 0.0, 1.0);\n"
    "    return pow(ridge, 3.0);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "    float raw = texture(uDepthTex, vUV).r;\n"
    "    if (raw >= 0.9999) discard;\n"          /* sky: nothing to light */
    "\n"
    "    vec2 ndcUV = vUV;\n"
    "    if (uFlipY > 0.5) ndcUV.y = 1.0 - ndcUV.y;\n"
    "    vec4 ndc = vec4(ndcUV * 2.0 - 1.0, raw * 2.0 - 1.0, 1.0);\n"
    "    vec4 wp = uInvViewProj * ndc;\n"
    "    vec3 P = wp.xyz / wp.w;\n"
    "\n"
    "    vec4 f = waterSampleField(P.xz);\n"
    "    float level = f.x, wdepth = f.y;\n"
    /* inside a manual volume its lid is the surface; a tank's water is clear (absorbs a quarter) */
    "    float hk = 1.0, vk = 1.0;\n"
    "    if (uVolN > 0 && P.x > uVol0.x && P.x < uVol0.z && P.z > uVol0.y && P.z < uVol0.w && P.y < uVolY0.x && P.y > uVolY0.y)\n"
    "        { level = uVolY0.x; wdepth = uVolY0.x - uVolY0.y; hk = 0.25; vk = uVolY0.z; }\n"
    "    else if (uVolN > 1 && P.x > uVol1.x && P.x < uVol1.z && P.z > uVol1.y && P.z < uVol1.w && P.y < uVolY1.x && P.y > uVolY1.y)\n"
    "        { level = uVolY1.x; wdepth = uVolY1.x - uVolY1.y; hk = 0.25; vk = uVolY1.z; }\n"
    "    if (wdepth <= 0.0) discard;\n"          /* no water over this point */
    "    float h = level - P.y;\n"
    "    if (h <= 0.02) discard;\n"              /* the point is above the surface */
    "\n"
    /* Walk from the lit point back up to where the sun entered the water. Doing
       this instead of sampling straight overhead is what makes the pattern slide
       correctly as the sun moves, and what puts caustics on vertical faces. */
    "    vec3 L = normalize(uSunDir);\n"
    "    vec3 Lr = refract(-L, vec3(0.0, 1.0, 0.0), 1.0 / 1.333);\n"
    "    vec2 entry = P.xz - Lr.xz * (h / max(-Lr.y, 0.15));\n"
    "\n"
    /* Caustics are cast by the SMALL ripples, not by the swell.
     *
     * The obvious move is to derive them from the FFT cascades, but the spectrum
     * is dominated by long waves: a 40-metre swell is an extremely weak lens, and
     * the fine cascades carry almost no energy (rms 0.0005 against 0.6). Driving
     * the caustics from it yields a flat, invisible result. The fine ripples the
     * viewer actually SEES on the surface come from the procedural detail-normal
     * field, so the light they focus has to come from there too -- otherwise the
     * pattern on the bottom would not match the surface above it.
     *
     * Two drifting layers, and the RIDGES where they cancel give the familiar
     * interlocking web. */
    /* The two layers must differ CLEARLY in scale and orientation. Nearly equal
     * scales (0.42 against 0.47) beat against each other: broad regions appear
     * where both fields almost coincide, |n1-n2| collapses, and the whole area
     * saturates to white -- and because the beat drifts, that blanket sweeps
     * across the sea and the water flashes white every few seconds. Rotating one
     * layer and separating the scales leaves them no way to agree over more than
     * a filament at a time, which is what a caustic web actually is. */
    "    float focus = causticWeb(entry);\n"
    /* On steep faces (rocks, walls) the entry point barely changes with height and the net came out as
       vertical streaks: there it is drawn with the wall's own coordinates (along and up), and between one
       and the other it is blended by how vertical the face is (normal derived from depth). */
    "    vec3 Nf = cross(dFdx(P), dFdy(P));\n"
    "    if (dot(Nf, Nf) > 1.0e-10) {\n"
    "        Nf = normalize(Nf);\n"
    "        float vert = smoothstep(0.45, 0.85, 1.0 - abs(Nf.y));\n"
    "        if (vert > 0.0) {\n"
    "            vec2 T = normalize(vec2(-Nf.z, Nf.x) + vec2(1.0e-5, 0.0));\n"
    "            float fw = causticWeb(vec2(dot(P.xz, T), P.y * 1.15) + Lr.xz * 3.0);\n"
    "            focus = mix(focus, fw, vert);\n"
    "        }\n"
    "    }\n"
    "\n"
    /* Fades out with depth (the pattern blurs away) and in very shallow water
       (there is no lens left to focus anything). */
    /* Caustics need DEPTH to form: the surface is a lens, and a few centimetres
       of water give the refracted rays no distance to converge over. Fading them
       in only below 0.35 left a shallow shelf lit at full strength across its
       whole extent, which reads as a white sea rather than as a caustic web.
       Peak around a metre or two, then absorption takes over. */
    "    float byDepth = exp(-h * hk * 0.16) * smoothstep(0.15, 1.6, h);\n"
    /* Whatever colour the water has already absorbed cannot arrive down here. */
    "    vec3 tint = exp(-uAbsorption * h * hk);\n"
    /* This pass is added AFTER the surface, on top of it: whatever arrives
       here must go through the same as the bottom image the water already
       drew. Without this the veins were painted in full light on the surface and a
       ten meter pool looked like the floor of a swimming pool. */
    "    vec3 view = P - uCameraPos;\n"
    "    float viewLen = h * hk;\n"
    "    float fres = 0.0;\n"
    "    if (uCameraPos.y > level && view.y < -1.0e-4) {\n"
    "        float te = (level - uCameraPos.y) / view.y;\n"
    "        vec3 E = uCameraPos + view * te;\n"
    "        viewLen = length(P - E);\n"
    "        float ndv = clamp(-normalize(view).y, 0.0, 1.0);\n"
    "        fres = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);\n"
    "    }\n"
    "    vec3 Tview = exp(-uAbsorption * viewLen);\n"
    /* What a caustic does is concentrate the light that ALREADY falls on the bottom:
       it multiplies the bottom color (its albedo times the sunlight), it is not a
       white light. Without a captured scene, the sun color as before. */
    "    vec3 bed = uSunColor * 0.35;\n"
    "    if (uHasScene != 0) bed = texture(uSceneTex, vUV).rgb;\n"
    "    vec3 caustic = bed * tint * Tview * (1.0 - fres) * (focus * byDepth * uStrength * 1.6 * vk);\n"
    /* Hard ceiling. Caustics only ever ADD light, so nothing downstream can pull
       an over-bright result back; a single bad frame washes the sea out
       completely. Real caustics are a modest brightening over the sea bed. */
    "    // no cap\n"
    "\n"
    "    FragColor = vec4(caustic, 1.0);\n"
    "}\n";

/* ---------------------------------------------------------------------------
   Swash: the sheet of water that runs UP the sand after a wave breaks, and the
   dark wet band it leaves as it drains back.
   This cannot live in the surface shader, because there IS no water surface over
   dry sand -- the field says the depth is zero and the fragment is discarded. So
   it is a screen-space pass, like the caustics: recover the sand from the depth
   buffer and decide, per pixel, whether the sea is currently over it.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_swash_frag =
    "in vec2 vUV;\n"
    "out vec4 FragColor;\n"
    "uniform sampler2D uDepthTex;\n"
    "uniform mat4  uInvViewProj;\n"
    "uniform vec3  uSunColor;\n"
    "uniform vec3  uAmbient;\n"
    "uniform float uFlipY;\n"
    "\n"
    "float shash(vec2 p) {\n"
    "    vec3 p3 = fract(vec3(p.xyx) * 0.1031);\n"
    "    p3 += dot(p3, p3.yzx + 33.33);\n"
    "    return fract((p3.x + p3.y) * p3.z);\n"
    "}\n"
    "float snoise2(vec2 p) {\n"
    "    vec2 i = floor(p), f = fract(p);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    return mix(mix(shash(i), shash(i + vec2(1, 0)), f.x),\n"
    "               mix(shash(i + vec2(0, 1)), shash(i + vec2(1, 1)), f.x), f.y);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "    if (uSurfAmount <= 0.0 || uSurfRunup <= 0.0) discard;\n"
    "    float raw = texture(uDepthTex, vUV).r;\n"
    "    if (raw >= 0.9999) discard;\n"
    "\n"
    "    vec2 ndcUV = vUV;\n"
    "    if (uFlipY > 0.5) ndcUV.y = 1.0 - ndcUV.y;\n"
    "    vec4 ndc = vec4(ndcUV * 2.0 - 1.0, raw * 2.0 - 1.0, 1.0);\n"
    "    vec4 wp = uInvViewProj * ndc;\n"
    "    vec3 P = wp.xyz / wp.w;\n"
    "\n"
    "    vec4 f = waterSampleField(P.xz);\n"
    "    if (f.y > 0.02) discard;\n"          /* already under water */
    "\n"
    /* Foam settles on the GROUND. Without this it is painted just the same on a tree's
       bark or on a sprite (which is a vertical plane), which is exactly what was
       seen: water glints on top of everything at the height of the
       shore. The normal is derived from depth, which is all there is here. */
    "    vec3 nrm = normalize(cross(dFdx(P), dFdy(P)));\n"
    "    if (abs(nrm.y) < 0.55) discard;\n"
    "\n"
    /* Height above the still water. With a sea, its level is the reference
       everywhere -- and it has to be, because the field texture only carries a
       meaningful surface level for dry cells within a cell or two of the water.
       Past that it stores the ground's own height, so measuring against it gives
       zero everywhere and the swash could never reach more than a metre or so up
       the beach. Without a sea (an inland lake) fall back to the field, and then
       require water genuinely nearby so dry ground elsewhere is not painted. */
    /* The swash only exists NEXT TO the water, so require some within a bounded
       radius. This has to be its own test rather than a consequence of the
       height check: on nearly flat ground every point for miles sits within the
       run-up height of sea level, and keying on height alone whitens the entire
       map once per wave. DEPTH is trustworthy on dry land (it is simply zero) --
       it is the surface LEVEL that is not, which is why the reference height
       still comes from the sea. */
    "    float near = 0.0;\n"
    "    for (int k = 0; k < 8; k++) {\n"
    "        float a = float(k) * 0.7853982;\n"
    "        vec2 dir = vec2(cos(a), sin(a));\n"
    "        near = max(near, waterSampleField(P.xz + dir * 4.0).y);\n"
    "        near = max(near, waterSampleField(P.xz + dir * 11.0).y);\n"
    "    }\n"
    "    if (near <= 0.02) discard;\n"       /* no water nearby: it does not reach here */
    "\n"
    "    float still = (uSeaLevel > -1.0e29) ? uSeaLevel : f.x;\n"
    "    float above = P.y - still;\n"
    "    if (above < -0.05 || above > uSurfRunup * 1.2) discard;\n"
    "\n"
    /* The tongue of water surges up and drains back. Broken along the shore by
       noise, because a swash edge is ragged, never a clean contour line. */
    "    float ragged = snoise2(P.xz * 0.13) * 0.35 + snoise2(P.xz * 0.42) * 0.15;\n"
    "    float surge = 0.5 + 0.5 * sin(beachPhaseAt(P.xz, 0.0, uTime) * 6.2831853);\n"
    "    float reach = uSurfRunup * (0.25 + 0.75 * surge) * (0.75 + ragged);\n"
    "\n"
    "    float covered = 1.0 - smoothstep(reach * 0.75, reach, above);\n"
    "    if (covered <= 0.001) discard;\n"
    "\n"
    /* Foam gathers at the leading lip of the tongue, and the sand it has just
       left stays dark and wet for a moment. */
    "    float lip = smoothstep(reach * 0.55, reach * 0.95, above) * covered;\n"
    "    vec3 light = uSunColor * 0.6 + uAmbient;\n"
    "    vec3 foam = light * (0.9 + 0.2 * snoise2(P.xz * 1.7 + uTime * 0.6));\n"
    "    vec3 wet = vec3(0.06, 0.09, 0.11);\n"
    "\n"
    "    vec3 col = mix(wet, foam, lip);\n"
    /* Well short of opaque. Wet sand is darker sand, not paint, and the foam is
       a thin lace over it -- at full opacity the beach turns into a white sheet
       every time a wave comes in. */
    "    float a = covered * mix(0.40, 0.72, lip) * clamp(uSurfAmount, 0.0, 1.0);\n"
    "    FragColor = vec4(col, a);\n"
    "}\n";

/* ---------------------------------------------------------------------------
   Underwater: what the world looks like from below the surface.
   Shares the caustics vertex stage. Above water the surface shader already
   applies absorption to whatever is seen THROUGH it, so this only runs when the
   camera itself is submerged -- otherwise the two would be applied twice to the
   same pixels.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_underwater_frag =
    "in vec2 vUV;\n"
    "out vec4 FragColor;\n"
    "uniform sampler2D uDepthTex;\n"
    "uniform mat4  uInvViewProj;\n"
    "uniform vec3  uSunDir;\n"
    "uniform vec3  uSunColor;\n"
    "uniform vec3  uAbsorption;\n"
    "uniform vec3  uScatterColor;\n"
    "uniform float uFlipY;\n"
    "uniform float uVisibility;\n"   /* how far you can see, world units */
    "uniform float uShafts;\n"
    "\n"
    "float uhash(vec2 p) {\n"
    "    vec3 p3 = fract(vec3(p.xyx) * 0.1031);\n"
    "    p3 += dot(p3, p3.yzx + 33.33);\n"
    "    return fract((p3.x + p3.y) * p3.z);\n"
    "}\n"
    "float unoise(vec2 p) {\n"
    "    vec2 i = floor(p), f = fract(p);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    return mix(mix(uhash(i), uhash(i + vec2(1, 0)), f.x),\n"
    "               mix(uhash(i + vec2(0, 1)), uhash(i + vec2(1, 1)), f.x), f.y);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "    float raw = texture(uDepthTex, vUV).r;\n"
    "    vec2 ndcUV = vUV;\n"
    "    if (uFlipY > 0.5) ndcUV.y = 1.0 - ndcUV.y;\n"
    "    vec4 ndc = vec4(ndcUV * 2.0 - 1.0, raw * 2.0 - 1.0, 1.0);\n"
    "    vec4 wp = uInvViewProj * ndc;\n"
    "    vec3 P = wp.xyz / wp.w;\n"
    "\n"
    /* Nothing was drawn here, so the ray runs to the visibility limit rather
       than to a surface -- otherwise open water would stay perfectly clear. */
    "    float dist = (raw >= 0.9999) ? uVisibility * 1.5 : distance(P, uCameraPos);\n"
    "\n"
    /* Beer-Lambert along the view ray. Per channel, so red disappears within a
       few units and the far distance goes blue-green -- the single strongest cue
       that the viewer is underwater rather than looking at a blue filter. */
    "    vec3 T = exp(-uAbsorption * dist * (12.0 / max(uVisibility, 1.0)));\n"
    "    vec3 fogged = uScatterColor * (1.0 - T);\n"
    "\n"
    /* Shafts of sunlight. The pattern rides the same drifting noise as the
       caustics, so the light on the bottom and the beams in the water agree. */
    "    float shaft = 0.0;\n"
    "    if (uShafts > 0.0) {\n"
    "        vec3 V = normalize(P - uCameraPos);\n"
    "        float toSun = max(dot(V, normalize(uSunDir)), 0.0);\n"
    "        vec2 sp = P.xz * 0.09 + vec2(uTime * 0.05, uTime * 0.03);\n"
    "        float n = unoise(sp) * 0.65 + unoise(sp * 2.3 + 9.0) * 0.35;\n"
    "        shaft = pow(toSun, 6.0) * smoothstep(0.45, 0.9, n)\n"
    "              * clamp(dist / max(uVisibility, 1.0), 0.0, 1.0) * uShafts;\n"
    "    }\n"
    "\n"
    /* Alpha carries the average opacity; the colour carries the tint. Doing the
       per-channel part inside the colour keeps this to one ordinary blend. */
    "    float a = clamp((1.0 - dot(T, vec3(0.3333))) , 0.0, 0.96);\n"
    "    vec3 col = fogged / max(1.0 - dot(T, vec3(0.3333)), 0.001);\n"
    "    col += uSunColor * shaft * 0.35;\n"
    "    FragColor = vec4(col, a);\n"
    "}\n";

/* ---------------------------------------------------------------------------
   Persistent foam.
   Foam that is purely a function of the wave phase appears and vanishes with the
   wave, and that is most of why shader water reads as shader water: real foam
   REMEMBERS. A wave breaks, leaves a white raft behind, the current stretches it
   out and it takes many seconds to dissolve. This keeps a field of it -- carried
   by the same flow the simulation already computes, decaying, and topped up
   wherever the surface is breaking.
   --------------------------------------------------------------------------- */
static const char *g3d_water_glsl_foam_comp =
    "layout(local_size_x = 16, local_size_y = 16) in;\n"
    "layout(r16f, binding = 0) writeonly uniform image2D uFoamOut;\n"
    "uniform sampler2D uFoamPrev;\n"
    "uniform int   uN;\n"
    "uniform float uDt;\n"
    "uniform float uDecay;\n"
    "uniform float uRiverFoam;\n"
    "\n"
    /* 0..1: how churned the water of this cell is, from the velocities and levels of its neighbours (one cell each way,
       so gradients are per metre whatever the cell size). A neighbour that is dry (bank, rock) does not count for the
       gradients: its "flow" is zero and its level is the ground, which would read as a wall of shear everywhere. */
    "float riverAeration(vec2 uv, float depth, vec2 flow, float level) {\n"
    "    if (depth < 0.02) return 0.0;\n"
    "    vec2 ts = 1.0 / vec2(textureSize(uFieldTex, 0));\n"
    "    float cell = uFieldOriginSize.z * ts.x;\n"
    "    vec4 l = texture(uFieldTex, uv - vec2(ts.x, 0.0)), r = texture(uFieldTex, uv + vec2(ts.x, 0.0));\n"
    "    vec4 d = texture(uFieldTex, uv - vec2(0.0, ts.y)), u = texture(uFieldTex, uv + vec2(0.0, ts.y));\n"
    "    vec4 c = vec4(level, depth, flow);\n"
    "    if (l.y <= 0.01) l = c; if (r.y <= 0.01) r = c; if (d.y <= 0.01) d = c; if (u.y <= 0.01) u = c;\n"
    "    vec2 dvx = (r.zw - l.zw) / (2.0 * cell), dvz = (u.zw - d.zw) / (2.0 * cell);\n"
    "    float speed = length(flow);\n"
    "    float froude = speed / sqrt(9.81 * max(depth, 0.02));\n"
    "    float conv  = max(-(dvx.x + dvz.y), 0.0);\n"
    "    float shear = length(vec4(dvx, dvz));\n"
    "    float slope = length(vec2(r.x - l.x, u.x - d.x)) / (2.0 * cell);\n"
    /* Thresholds from a mountain stream (median 1.8 m/s, Froude ~1): a fast sheet that is merely fast stays clear,
       only the most disturbed ~10-15% of it turns white -- what breaks the water is an obstacle or a sudden change. */
    "    float moving = smoothstep(0.35, 1.2, speed);\n"
    "    float a = smoothstep(1.0, 3.0, conv) * smoothstep(0.25, 0.9, speed);\n"
    "    a = max(a, smoothstep(2.8, 6.0, shear) * moving * 0.8);\n"
    "    a = max(a, smoothstep(1.8, 3.0, froude) * moving * 0.6);\n"
    "    a = max(a, smoothstep(0.3, 0.7, slope) * moving * 0.7);\n"
    "    return clamp(a, 0.0, 1.0) * (1.0 - waterOpenness(level));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "    ivec2 id = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (id.x >= uN || id.y >= uN) return;\n"
    "    vec2 uv = (vec2(id) + 0.5) / float(uN);\n"
    "    vec2 world = uFieldOriginSize.xy + uv * uFieldOriginSize.zw;\n"
    "\n"
    "    vec4 f = texture(uFieldTex, uv);\n"
    "    float depth = f.y;\n"
    "    vec2  flow  = f.zw;\n"
    "\n"
    /* Carried by the current: read from where this water CAME from. Sampling
       backwards along the flow is what makes a raft of foam stretch downstream
       instead of sitting still while the water moves under it. */
    "    vec2 back = uv - (flow * uDt) / uFieldOriginSize.zw;\n"
    "    float prev = texture(uFoamPrev, clamp(back, 0.0, 1.0)).r;\n"
    "\n"
    /* Decays over seconds, not frames, so it looks the same at any frame rate. */
    /* River white water is air beaten into the water and pops in a second or two; the rafts a breaking sea leaves
       behind last much longer. */
    "    float foam = prev * exp(-(uDecay + 1.3 * (1.0 - waterOpenness(f.x))) * uDt);\n"
    "\n"
    /* Topped up where the surface is breaking right now. */
    "    if (depth > 0.0) {\n"
    /*     White water of a river, from the flow itself (the momentum solver gives it real velocities): fast shallow
           water near or past critical (Froude ~1), water piling up and slowing hard (in front of a rock, a hydraulic
           jump: convergence), strong shear round obstacles, and water running down a steep stretch of surface. The
           foam born here is then carried by the current and decays, so it trails downstream as streaks. */
    "        foam = max(foam, uRiverFoam * riverAeration(uv, depth, flow, f.x));\n"
    "        float ph = beachPhaseAt(world, depth, uTime);\n"
    "        float crest = max(sin(ph * 6.2831853), 0.0);\n"
    "        float ratio = crest * surfBreakiness(depth);\n"
    "        float born = smoothstep(0.80, 1.25, ratio) * smoothstep(0.15, 0.6, depth) * waterOpenness(f.x);\n"
    "        foam = max(foam, born);\n"
    /*     A little is also churned up in the shallows, where the water is always
           disturbed even between waves. */
    "        foam = max(foam, (1.0 - smoothstep(0.0, 0.8, depth)) * 0.08 * waterOpenness(f.x));\n"
    "    } else {\n"
    "        foam = 0.0;\n"
    "    }\n"
    "    imageStore(uFoamOut, id, vec4(clamp(foam, 0.0, 1.0), 0.0, 0.0, 0.0));\n"
    "}\n";

#endif /* __LIBMOD_3D_WATER_SHADERS_H */
