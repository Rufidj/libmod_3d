/* Erosion must CARVE, not smooth.
   Averaging also changes the terrain and leaves it "smooth" too, so it is
   easy to pass off smoothing as erosion. What tells them apart:
     - it lowers where water runs and RAISES where it pools (deposition)
     - material moves, it does not vanish: volume is conserved
     - slopes get furrowed: fine structure appears that was not there before
     - and it does not blow up: no NaN or runaway peaks
   It is always compared against the SAME starting terrain. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "libmod_3d_erosion.h"

#define S  129
#define WS 400.0f

static float base[S*S], work[S*S], smooth[S*S];
static int fails = 0;

static void check(const char *w, int ok, const char *d) {
    printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", w, d && *d ? " -- " : "", d ? d : "");
    if (!ok) fails++;
}

/* A cone with smooth noise: a mountain with long slopes, which is where
   erosion has something to do. */
static void build(void) {
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            float x = (float)i - S/2, z = (float)j - S/2;
            float r = sqrtf(x*x + z*z) / (S * 0.5f);
            float h = 60.0f * (1.0f - r);
            if (h < 0.0f) h = 0.0f;
            h += 4.0f * sinf(i * 0.21f) * cosf(j * 0.17f)
               + 2.0f * sinf(i * 0.07f + 1.3f) * sinf(j * 0.11f);
            base[j*S + i] = h;
        }
}

static double volume(const float *h) {
    double v = 0; for (int i = 0; i < S*S; i++) v += h[i]; return v;
}

/* Small scale "roughness": how far each cell departs from the mean of its
   neighbours. A ravine raises it; smoothing lowers it. It is the measure that separates
   eroding from averaging. */
static double detail(const float *h) {
    double sum = 0; int n = 0;
    for (int j = 1; j < S-1; j++)
        for (int i = 1; i < S-1; i++) {
            int c = j*S + i;
            double avg = 0.25 * (h[c-1] + h[c+1] + h[c-S] + h[c+S]);
            sum += fabs(h[c] - avg); n++;
        }
    return n ? sum / n : 0.0;
}

int main(void) {
    char buf[220];
    build();
    for (int i = 0; i < S*S; i++) work[i] = base[i];

    G3DErosionParams p;
    g3d_erosion_defaults(&p);
    int steps = g3d_erosion_run(work, S, WS, 120, &p);
    snprintf(buf, sizeof buf, "%d iterations", steps);
    check("erosion runs", steps == 120, buf);

    printf("1. nothing breaks\n");
    int bad = 0; float mx = -1e9f, mn = 1e9f;
    for (int i = 0; i < S*S; i++) {
        if (!isfinite(work[i])) bad++;
        if (work[i] > mx) mx = work[i];
        if (work[i] < mn) mn = work[i];
    }
    snprintf(buf, sizeof buf, "%d broken values, range %.1f..%.1f (before %.1f..%.1f)",
             bad, mn, mx, 0.0f, 64.0f);
    check("no NaN nor runaway peaks", bad == 0 && mx < 200.0f && mn > -200.0f, buf);

    printf("2. material moves, it does not vanish\n");
    double v0 = volume(base), v1 = volume(work);
    snprintf(buf, sizeof buf, "volume %.0f -> %.0f (%.2f%% difference)",
             v0, v1, 100.0 * fabs(v1 - v0) / v0);
    check("volume is conserved", fabs(v1 - v0) < v0 * 0.02, buf);

    printf("3. it carves, it does not average\n");
    /* The same terrain, smoothed until it changes as much as erosion: if
       erosion only smoothed, both measures would go the same way. */
    for (int i = 0; i < S*S; i++) smooth[i] = base[i];
    for (int it = 0; it < 6; it++) {
        static float t[S*S];
        for (int j = 1; j < S-1; j++)
            for (int i = 1; i < S-1; i++) {
                int c = j*S + i;
                t[c] = 0.2f * (smooth[c] + smooth[c-1] + smooth[c+1] + smooth[c-S] + smooth[c+S]);
            }
        for (int j = 1; j < S-1; j++)
            for (int i = 1; i < S-1; i++) smooth[j*S+i] = t[j*S+i];
    }
    double d0 = detail(base), de = detail(work), ds = detail(smooth);
    snprintf(buf, sizeof buf, "detail: original=%.4f  eroded=%.4f  smoothed=%.4f",
             d0, de, ds);
    /* The good discriminant is not "more than smoothing" but the SIGN: carving
       adds fine structure (rises above the original) and averaging removes it. */
    check("erosion adds detail", de > d0, buf);
    check("and smoothing removes it (control)", ds < d0, buf);

    printf("4. lowers the top and deposits at the bottom\n");
    /* High belt (slope) against the flat land outside. */
    double up_d = 0, low_d = 0; int nu = 0, nl = 0;
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            float x = (float)i - S/2, z = (float)j - S/2;
            float r = sqrtf(x*x + z*z) / (S * 0.5f);
            float d = work[j*S+i] - base[j*S+i];
            if (r > 0.15f && r < 0.5f) { up_d += d; nu++; }      /* ladera */
            else if (r > 0.85f)        { low_d += d; nl++; }     /* at the foot */
        }
    up_d /= (nu ? nu : 1); low_d /= (nl ? nl : 1);
    snprintf(buf, sizeof buf, "slope %+.3f   foot %+.3f", up_d, low_d);
    check("the slope loses and the foot gains", up_d < 0.0 && low_d > 0.0, buf);

    printf("5. thermal erosion removes impossible spikes\n");
    for (int i = 0; i < S*S; i++) work[i] = base[i];
    work[(S/2)*S + S/2] += 80.0f;             /* an absurd spike */
    g3d_erosion_thermal(work, S, WS, 60, 0.35f);
    float spike = work[(S/2)*S + S/2] - base[(S/2)*S + S/2];
    snprintf(buf, sizeof buf, "spike of +80.0 -> +%.1f", spike);
    check("the spike collapses", spike < 30.0f, buf);

    printf("\n%s (%d failure%s)\n", fails ? "FAILURES" : "ALL OK", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
