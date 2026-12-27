/* What was scattered must survive saving and loading, EXACTLY.
   This is where work really gets lost: scatter a thousand trees and on reopening
   the scene nine hundred appear, or shifted half a meter, or all the same
   size. Here it is checked position by position, not by count -- a correct
   count with wrong positions is exactly the bug that goes unseen until
   the work is already lost.

   Building instance groups needs GL and real models, so that
   is not tested here: this measures the data, which is what gets saved. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include "libmod_3d_scatter.h"
extern void g3d_scatter_set_kind_solid(const char*,int);
extern int  g3d_scatter_get_kind_solid(int);

#define PATH "_scatter_test.bin"

static int fails = 0;
static void check(const char *w, int ok, const char *d) {
    printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", w, d && *d ? " -- " : "", d ? d : "");
    if (!ok) fails++;
}

/* Reproducible scatter: the same values before and after. */
static void place(int n) {
    for (int i = 0; i < n; i++) {
        float t = (float)i;
        const char *asset = (i % 3 == 0) ? "Assets/tree.glb"
                          : (i % 3 == 1) ? "Assets/rock.glb"
                                         : "Assets/palm.glb";
        g3d_scatter_add(asset,
                        sinf(t * 0.7f) * 180.0f,
                        cosf(t * 0.3f) * 12.0f,
                        cosf(t * 1.1f) * 180.0f,
                        fmodf(t * 37.0f, 360.0f),
                        0.6f + 0.9f * fabsf(sinf(t * 0.13f)));
    }
}

int main(void) {
    char buf[220];
    const int N = 1500;

    g3d_scatter_clear();
    place(N);
    snprintf(buf, sizeof buf, "%d planted, %d species",
             g3d_scatter_count(), g3d_scatter_kinds());
    check("the scatter is registered", g3d_scatter_count() == N && g3d_scatter_kinds() == 3, buf);

    printf("1. save and load again\n");
    int saved = g3d_scatter_save(PATH);
    snprintf(buf, sizeof buf, "%d written", saved);
    check("it is saved whole", saved == N, buf);

    /* Exact copy of what was scattered, per species, to compare after reloading. */
    static float ref[3][600][5];
    static int   refn[3] = { 0, 0, 0 };
    for (int k = 0; k < g3d_scatter_kinds(); k++) {
        refn[k] = g3d_scatter_kind_count(k);
        for (int i = 0; i < refn[k] && i < 600; i++)
            g3d_scatter_get(k, i, ref[k][i]);
    }
    static char refname[3][64];
    for (int k = 0; k < 3; k++)
        snprintf(refname[k], sizeof refname[k], "%s", g3d_scatter_kind_asset(k));

    int loaded = g3d_scatter_load(PATH, 0.0f);
    snprintf(buf, sizeof buf, "%d read of %d", loaded, N);
    check("all of them come back", loaded == N, buf);
    snprintf(buf, sizeof buf, "%d species", g3d_scatter_kinds());
    check("and the same species", g3d_scatter_kinds() == 3, buf);

    printf("2. and they come back IN THEIR PLACE\n");
    int moved = 0, misnamed = 0; float worst = 0.0f;
    for (int k = 0; k < g3d_scatter_kinds() && k < 3; k++) {
        const char *nm = g3d_scatter_kind_asset(k);
        if (!nm || strcmp(nm, refname[k]) != 0) misnamed++;
        int n = g3d_scatter_kind_count(k);
        if (n != refn[k]) { moved += 1000; continue; }
        for (int i = 0; i < n && i < 600; i++) {
            float g[5];
            g3d_scatter_get(k, i, g);
            for (int c = 0; c < 5; c++) {
                float d = fabsf(g[c] - ref[k][i][c]);
                if (d > worst) worst = d;
                if (d > 1e-4f) moved++;
            }
        }
    }
    snprintf(buf, sizeof buf, "%d values moved, maximum deviation %.6f", moved, worst);
    check("each tree returns to its exact place", moved == 0, buf);
    snprintf(buf, sizeof buf, "%d species with a changed name", misnamed);
    check("and with its own model, not another one's", misnamed == 0, buf);

    printf("3. each species with ITS wind\n");
    g3d_scatter_clear();
    for (int i = 0; i < 30; i++) g3d_scatter_add("Assets/pino.glb", i, 0, 0, 0, 1.0f);
    for (int i = 0; i < 30; i++) g3d_scatter_add("Assets/roca.glb", 0, 0, i, 0, 1.0f);
    g3d_scatter_set_kind_wind("Assets/pino.glb", 0.8f);
    g3d_scatter_set_kind_wind("Assets/roca.glb", 0.0f);
    g3d_scatter_save(PATH);
    g3d_scatter_load(PATH, 1.0f);
    float wpino = -1, wroca = -1;
    for (int k = 0; k < g3d_scatter_kinds(); k++) {
        const char *nm = g3d_scatter_kind_asset(k);
        if (nm && strstr(nm, "pino")) wpino = g3d_scatter_get_kind_wind(k);
        if (nm && strstr(nm, "roca")) wroca = g3d_scatter_get_kind_wind(k);
    }
    snprintf(buf, sizeof buf, "pine=%.2f (set 0.80)  rock=%.2f (set 0.00)", wpino, wroca);
    check("wind comes back per species", fabsf(wpino - 0.8f) < 1e-4f && wroca == 0.0f, buf);
    check("and the rock does not sway", wroca == 0.0f, NULL);

    printf("3b. and with ITS draw distance\n");
    g3d_scatter_set_kind_distance("Assets/pino.glb", 600.0f);
    g3d_scatter_set_kind_distance("Assets/roca.glb", 90.0f);
    g3d_scatter_save(PATH);
    g3d_scatter_load(PATH, 1.0f);
    float dpino = -1, droca = -1;
    for (int k = 0; k < g3d_scatter_kinds(); k++) {
        const char *nm = g3d_scatter_kind_asset(k);
        if (nm && strstr(nm, "pino")) dpino = g3d_scatter_get_kind_distance(k);
        if (nm && strstr(nm, "roca")) droca = g3d_scatter_get_kind_distance(k);
    }
    snprintf(buf, sizeof buf, "pine=%.0f (set 600)  rock=%.0f (set 90)", dpino, droca);
    check("distance comes back per species",
          fabsf(dpino - 600.0f) < 0.5f && fabsf(droca - 90.0f) < 0.5f, buf);

    printf("3c. and the solid flag\n");
    g3d_scatter_set_kind_solid("Assets/pino.glb", 1);
    g3d_scatter_set_kind_solid("Assets/roca.glb", 0);
    g3d_scatter_save(PATH);
    g3d_scatter_load(PATH, 1.0f);
    int spino = -1, sroca = -1;
    for (int k = 0; k < g3d_scatter_kinds(); k++) {
        const char *nm = g3d_scatter_kind_asset(k);
        if (nm && strstr(nm, "pino")) spino = g3d_scatter_get_kind_solid(k);
        if (nm && strstr(nm, "roca")) sroca = g3d_scatter_get_kind_solid(k);
    }
    snprintf(buf, sizeof buf, "pine=%d (set 1)  rock=%d (set 0)", spino, sroca);
    check("solidity comes back per species", spino == 1 && sroca == 0, buf);

    printf("4. a scatter in the previous format still opens\n");
    {
        /* Old format file, written by hand: no per-species wind. */
        FILE *o = fopen("_scatter_v1.bin", "wb");
        unsigned int nk = 1, len = 15, cnt = 2;
        fwrite("G3DSCAT1", 1, 8, o); fwrite(&nk, 4, 1, o);
        fwrite(&len, 4, 1, o); fwrite("Assets/pino.glb", 1, 15, o); fwrite(&cnt, 4, 1, o);
        float pl[10] = { 1,2,3,4,5,  6,7,8,9,10 };
        fwrite(pl, sizeof(float), 10, o); fclose(o);
    }
    int old = g3d_scatter_load("_scatter_v1.bin", 1.0f);
    snprintf(buf, sizeof buf, "%d read, %d species", old, g3d_scatter_kinds());
    check("the previous format does not break", old == 2 && g3d_scatter_kinds() == 1, buf);

    printf("5. a scene without scatter does not carry the previous one\n");
    g3d_scatter_clear();
    snprintf(buf, sizeof buf, "%d planted", g3d_scatter_count());
    check("clearing leaves the field empty", g3d_scatter_count() == 0, buf);
    /* Saving with nothing deletes the file: otherwise the next scene would load
       this one's vegetation. */
    g3d_scatter_save(PATH);
    FILE *f = fopen(PATH, "rb");
    check("saving empty deletes the file", f == NULL, f ? "still there" : "deleted");
    if (f) fclose(f);
    int none = g3d_scatter_load(PATH, 0.0f);
    snprintf(buf, sizeof buf, "%d read", none);
    check("and loading without a file is not an error", none == 0, buf);

    printf("\n%s (%d failure%s)\n", fails ? "FAILURES" : "ALL OK", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
