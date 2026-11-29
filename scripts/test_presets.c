/* Presets + randomizers. Links against zikzik.c (x86).
 *  1. Every preset: single-note level with makeup forced to 1 -> the makeup
 *     to bake (same convention as Init: 0.5 / perceptual level), plus the
 *     level reached with the CURRENTLY baked makeup (must match Init +-TOL)
 *     and a post-release tail check (no runaway).
 *  2. 300 random sounds (Rnd Sound, plus Rnd FX on every other one):
 *     finite, decaying, and their level spread vs Init. Also fits
 *     RND_COUPLE_DUCK (makeup pull-down per unit of Couple).
 *  3. Buttons: a press changes the sound only after the fade, never fires
 *     from state text, and preset scrolling by knob lands on the new preset.
 * --bake prints the preset makeup column to paste into PRESETS[]. Not shipped. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

typedef struct {
    uint32_t api_version;
    void* (*create_instance)(const char *, const char *);
    void  (*destroy_instance)(void *);
    void  (*on_midi)(void *, const uint8_t *, int, int);
    void  (*set_param)(void *, const char *, const char *);
    int   (*get_param)(void *, const char *, char *, int);
    int   (*get_error)(void *, char *, int);
    void  (*render_block)(void *, int16_t *, int);
} plugin_api_v2_t;
extern plugin_api_v2_t* move_plugin_init_v2(const void *);

#define N_PRESETS 31
#define TOL 3.0          /* dB: preset level vs Init after baking */
#define NOTE 55
static int failures = 0;

static void render(plugin_api_v2_t *a, void *i, int blocks) { int16_t b[256]; while (blocks--) a->render_block(i, b, 128); }

/* Perceptual level (dB) of a single held note, then the post-release tail RMS. */
static double note_level(plugin_api_v2_t *a, void *i, double *tail) {
    char m[64]; double pk, rms, tpk, trms;
    uint8_t on[3] = {0x90, NOTE, 100}, off[3] = {0x80, NOTE, 0};
    a->on_midi(i, on, 3, 0);
    a->get_param(i, "__meter", m, 64);
    render(a, i, 345);                                   /* 1 s held */
    a->get_param(i, "__meter", m, 64); sscanf(m, "%lf %lf", &pk, &rms);
    a->on_midi(i, off, 3, 0);
    render(a, i, 1720);                                  /* 5 s after release */
    a->get_param(i, "__meter", m, 64);
    render(a, i, 35);
    a->get_param(i, "__meter", m, 64); sscanf(m, "%lf %lf", &tpk, &trms);
    if (tail) *tail = trms;
    if (!isfinite(pk) || !isfinite(rms)) return 999.0;
    return 20.0 * log10(fmax(pk / 0.42, rms / 0.13) + 1e-12);
}

static int cmpd(const void *x, const void *y) {
    double a = *(const double *)x, b = *(const double *)y; return (a < b) ? -1 : (a > b);
}

int main(int argc, char **argv) {
    int bake = (argc > 1 && strcmp(argv[1], "--bake") == 0);
    plugin_api_v2_t *a = move_plugin_init_v2(0);
    char name[64], v[64];
    double init_lvl = 0, tail, init_makeup = 1.0;
    {   /* Init's makeup, as the DSP reports it in the state blob */
        static char st[4096]; void *i = a->create_instance("/tmp", "");
        a->get_param(i, "state", st, sizeof(st));
        const char *mp = strstr(st, "__makeup="); if (mp) init_makeup = atof(mp + 9);
        a->destroy_instance(i);
    }

    /* ── 1. presets ── */
    double bake_mk[N_PRESETS];
    printf("%-15s %8s %8s %9s\n", "preset", "rawdB", "vsInit", "tail");
    for (int p = 0; p < N_PRESETS; p++) {
        char idx[8]; snprintf(idx, sizeof(idx), "%d", p);
        /* raw, makeup forced to 1 */
        void *i = a->create_instance("/tmp", "");
        a->set_param(i, "preset", idx); render(a, i, 60);
        a->get_param(i, "preset", name, sizeof(name));
        a->set_param(i, "__makeup", "1.0");
        double raw = note_level(a, i, NULL);
        a->destroy_instance(i);
        bake_mk[p] = 0.5 / pow(10.0, raw / 20.0);
        /* as shipped, with the baked makeup */
        i = a->create_instance("/tmp", "");
        a->set_param(i, "preset", idx); render(a, i, 60);
        double lvl = note_level(a, i, &tail);
        a->destroy_instance(i);
        if (p == 0) init_lvl = lvl;
        printf("%-15s %8.1f %+8.1f %9.5f\n", name, raw, lvl - init_lvl, tail);
        if (tail > 0.003) { failures++; printf("  FAIL tail not dying\n"); }
        if (!bake && fabs(lvl - init_lvl) > TOL) { failures++; printf("  FAIL level %+.1f dB vs Init\n", lvl - init_lvl); }
    }
    if (bake) {
        printf("\nmakeup column for PRESETS[] (in order):\n");
        for (int p = 0; p < N_PRESETS; p++) printf("%.2ff%s", bake_mk[p], (p % 8 == 7) ? "\n" : ", ");
        printf("\n");
    }

    /* ── 2. random sounds ── */
    enum { NR = 300 };
    static double rl[NR];
    double sx = 0, sy = 0, sxx = 0, sxy = 0; int nfit = 0;
    for (int k = 0; k < NR; k++) {
        void *i = a->create_instance("/tmp", "");
        render(a, i, 1 + k);                         /* different frame count -> different sound */
        a->set_param(i, "rnd_sound", "trigger");
        render(a, i, 40);                            /* fade out, apply, fade in */
        if (k & 1) { a->set_param(i, "rnd_fx", "trigger"); render(a, i, 40); }
        a->get_param(i, "couple", v, sizeof(v)); double cpl = atof(v);
        /* level as shipped (generic makeup) */
        rl[k] = note_level(a, i, &tail) - init_lvl;
        if (rl[k] > 500) { failures++; printf("FAIL random %d non-finite\n", k); }
        if (tail > 0.003) { failures++; printf("FAIL random %d tail %.4f\n", k, tail); }
        /* For the fit: what the level would be at Init's makeup (undo the
         * random-sound gain the DSP applied, read back from the state blob). */
        static char st[4096];
        a->get_param(i, "state", st, sizeof(st));
        const char *mp = strstr(st, "__makeup=");
        double mk = mp ? atof(mp + 9) : init_makeup;
        a->destroy_instance(i);
        double lin = pow(10.0, rl[k] / 20.0) / (mk / init_makeup);
        sx += cpl; sy += 1.0 / lin; sxx += cpl * cpl; sxy += cpl / lin; nfit++;
    }
    qsort(rl, NR, sizeof(double), cmpd);
    printf("\nrandom sounds vs Init: 10%% %+.1f dB | median %+.1f | 90%% %+.1f | min %+.1f max %+.1f\n",
           rl[NR / 10], rl[NR / 2], rl[NR * 9 / 10], rl[0], rl[NR - 1]);
    double slope = (nfit * sxy - sx * sy) / (nfit * sxx - sx * sx);
    double icpt  = (sy - slope * sx) / nfit;
    printf("fit: ideal random-sound gain = Init x %.3f x (1 - %.3f x couple)  (RND_LEVEL, RND_COUPLE_DUCK)\n",
           icpt, -slope / icpt);
    /* A randomizer cannot be calibrated per sound; guard the distribution. About
     * 1 in 100 random sounds still lands 13-17 dB hot (unusual strike positions
     * on Membrane/Plate, objects tuned far from the note); the Ceiling limiter
     * catches those. */
    if (fabs(rl[NR / 2]) > 2.0) { failures++; printf("FAIL random median %+.1f dB off Init\n", rl[NR / 2]); }
    if (rl[NR / 10] < -7.0 || rl[NR * 9 / 10] > 7.0) { failures++; printf("FAIL random 10-90%% spread too wide\n"); }
    if (rl[0] < -18.0 || rl[NR - 1] > 18.0) { failures++; printf("FAIL random outlier (min %+.1f max %+.1f)\n", rl[0], rl[NR - 1]); }

    /* ── 3. buttons, state, knob scrolling ── */
    {
        void *i = a->create_instance("/tmp", "");
        char before[4096], after[4096];
        render(a, i, 10);
        a->get_param(i, "state", before, sizeof(before));
        a->set_param(i, "rnd_obj", "trigger");
        a->get_param(i, "state", after, sizeof(after));
        if (strcmp(before, after) != 0) { failures++; printf("FAIL randomize applied before the fade\n"); }
        render(a, i, 40);
        a->get_param(i, "state", after, sizeof(after));
        if (strcmp(before, after) == 0) { failures++; printf("FAIL Rnd Objects changed nothing\n"); }
        if (strstr(after, "rnd_")) { failures++; printf("FAIL triggers leaked into state\n"); }
        a->set_param(i, "state", "a_decay=0.5\nrnd_sound=1\nrnd_a=trigger");
        render(a, i, 40);
        a->get_param(i, "a_decay", v, sizeof(v));
        a->get_param(i, "state", before, sizeof(before));
        a->set_param(i, "state", before);
        render(a, i, 40);
        a->get_param(i, "state", after, sizeof(after));
        if (strcmp(before, after) != 0) { failures++; printf("FAIL state text fired a randomizer / no round-trip\n"); }
        a->set_param(i, "_level", "Random");
        a->set_param(i, "knob_1_adjust", "3");
        render(a, i, 40);
        a->get_param(i, "preset", name, sizeof(name));
        if (strcmp(name, "Marimba") != 0) { failures++; printf("FAIL knob scroll landed on '%s' (want Marimba, Init + 3)\n", name); }
        a->get_param(i, "a_model", v, sizeof(v));
        if (strcmp(v, "Bar") != 0) { failures++; printf("FAIL knob-selected preset not applied (a_model %s)\n", v); }
        a->destroy_instance(i);
    }

    if (failures) { printf("%d FAILURE(S)\n", failures); return 1; }
    printf("all preset + randomizer tests passed\n");
    return 0;
}
