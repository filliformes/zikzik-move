/* Object x material sweep. Links against zikzik.c (x86).
 * Every object (8) at every material anchor (6), from Init otherwise, single
 * note 48 (130.8 Hz), held 1 s:
 *   - level: perceptual level = max(peak/0.42, rms/0.13) in dB (Filliformes
 *     calibration convention), pre-limiter, makeup forced to 1
 *   - stability: post-release tail must die (no runaway feedback)
 *   - pitch: the strongest DFT peak in 0.7..1.4 x f0 must sit within 3 % of f0
 *     (the object's fundamental is the played note)
 *   - balance: with the baked trims, every object x material must land within
 *     +-LEVEL_TOL dB of String/Wood
 * --fit prints the level grid decomposed into a per-object offset and a
 * per-material curve (strings fitted separately from the modal objects):
 * paste those into MODEL_TRIM / MAT_TRIM_MODAL / MAT_TRIM_STRING. Not shipped. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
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

static const char *OBJ[8] = { "String","Beam","Plate","Membrane","Tube","Block","Bar","Bowl" };
static const char *MAT[6] = { "Rubber","Plastic","Wood","Stone","Glass","Metal" };
#define NOTE 48
#define F0   130.8128f
#define CAP  22050                 /* 0.5 s of left-channel samples for the DFT */
#define LEVEL_TOL 4.0              /* dB, vs String/Wood, after trims */

static float capbuf[CAP];

static void meter(plugin_api_v2_t *a, void *i, double *pk, double *rms) {
    char m[64]; a->get_param(i, "__meter", m, 64); sscanf(m, "%lf %lf", pk, rms);
}

static double goertzel(float f) {   /* Hann-windowed DFT magnitude at f */
    double w = 2.0 * M_PI * f / 44100.0, c = 2.0 * cos(w), s1 = 0, s2 = 0;
    for (int n = 0; n < CAP; n++) {
        double win = 0.5 - 0.5 * cos(2.0 * M_PI * n / (CAP - 1));
        double s = capbuf[n] * win + c * s1 - s2; s2 = s1; s1 = s;
    }
    return sqrt(s1 * s1 + s2 * s2 - c * s1 * s2);
}

int main(int argc, char **argv) {
    int fit = (argc > 1 && strcmp(argv[1], "--fit") == 0);
    plugin_api_v2_t *a = move_plugin_init_v2(0);
    int16_t buf[256];
    int failures = 0;
    double lvl[8][6];

    printf("%-9s %-8s %7s %7s %7s %9s %7s\n", "object", "material", "peak", "lvl", "vsRef", "tail", "pitch%");
    for (int o = 0; o < 8; o++) {
        for (int mt = 0; mt < 6; mt++) {
            void *i = a->create_instance("/tmp", "");
            char mv[16]; snprintf(mv, sizeof(mv), "%.2f", mt / 5.0);
            a->set_param(i, "a_model", OBJ[o]); a->set_param(i, "b_model", OBJ[o]);
            a->set_param(i, "a_mat", mv);       a->set_param(i, "b_mat", mv);
            a->set_param(i, "rev_mix", "0");    a->set_param(i, "__makeup", "1.0");
            for (int b = 0; b < 40; b++) a->render_block(i, buf, 128);
            uint8_t on[3] = {0x90, NOTE, 100}, off[3] = {0x80, NOTE, 0};
            a->on_midi(i, on, 3, 0);
            char m[64]; a->get_param(i, "__meter", m, 64);       /* reset */
            int cap = 0;
            for (int b = 0; b < 345; b++) {                        /* 1 s held */
                a->render_block(i, buf, 128);
                for (int s = 0; s < 256 && cap < CAP; s += 2) capbuf[cap++] = buf[s] / 32767.0f;
            }
            double pk, rms; meter(a, i, &pk, &rms);
            a->on_midi(i, off, 3, 0);
            for (int b = 0; b < 1035; b++) a->render_block(i, buf, 128);   /* 3 s after release */
            a->get_param(i, "__meter", m, 64);
            for (int b = 0; b < 35; b++) a->render_block(i, buf, 128);
            double tpk, trms; meter(a, i, &tpk, &trms);
            a->destroy_instance(i);

            float best_f = 0; double best_m = -1;
            for (float f = 0.7f * F0; f <= 1.4f * F0; f += 0.002f * F0) {
                double mag = goertzel(f);
                if (mag > best_m) { best_m = mag; best_f = f; }
            }
            double pitch_err = 100.0 * (best_f - F0) / F0;
            lvl[o][mt] = 20.0 * log10(fmax(pk / 0.42, rms / 0.13) + 1e-12);
            double vs = lvl[o][mt] - lvl[0][2];
            printf("%-9s %-8s %7.3f %7.1f %+7.1f %9.5f %+7.2f\n", OBJ[o], MAT[mt], pk, lvl[o][mt],
                   (o == 0 && mt < 2) ? 0.0 : vs, trms, pitch_err);

            if (!(pk > 0.002)) { failures++; printf("  FAIL silent\n"); }
            if (!isfinite(pk) || pk > 50.0) { failures++; printf("  FAIL blew up\n"); }
            if (trms > 0.002) { failures++; printf("  FAIL tail %.5f, not dying after release\n", trms); }
            if (fabs(pitch_err) > 3.0) { failures++; printf("  FAIL fundamental off by %.1f %%\n", pitch_err); }
        }
    }
    /* String's first two rows were printed before the reference existed. */
    for (int mt = 0; mt < 2; mt++)
        if (fabs(lvl[0][mt] - lvl[0][2]) > LEVEL_TOL && !fit) { failures++; printf("FAIL String/%s level %+.1f dB\n", MAT[mt], lvl[0][mt] - lvl[0][2]); }
    for (int o = 0; o < 8; o++)
        for (int mt = 0; mt < 6; mt++) {
            double d = lvl[o][mt] - lvl[0][2];
            if (fabs(d) > LEVEL_TOL && !fit && !(o == 0 && mt < 2)) { failures++; printf("FAIL %s/%s level %+.1f dB (tolerance %.0f)\n", OBJ[o], MAT[mt], d, LEVEL_TOL); }
        }

    if (fit) {
        /* lvl(o,m) ~ obj(o) + mat(m): object offset = row mean, material curve =
         * mean residual over the modal objects (o >= 1); String on its own. */
        double rowmean[8], matmodal[6] = {0};
        for (int o = 0; o < 8; o++) { rowmean[o] = 0; for (int mt = 0; mt < 6; mt++) rowmean[o] += lvl[o][mt] / 6.0; }
        for (int mt = 0; mt < 6; mt++) for (int o = 1; o < 8; o++) matmodal[mt] += (lvl[o][mt] - rowmean[o]) / 7.0;
        printf("\nadditional gain to bake (current trims stay; multiply in):\n");
        printf("object (vs String row mean):\n");
        for (int o = 0; o < 8; o++) printf("  %-9s %+5.1f dB -> x%.3f\n", OBJ[o], rowmean[o] - rowmean[0], pow(10.0, -(rowmean[o] - rowmean[0]) / 20.0));
        printf("material, modal objects:\n");
        for (int mt = 0; mt < 6; mt++) printf("  %-8s %+5.1f dB -> x%.3f\n", MAT[mt], matmodal[mt], pow(10.0, -matmodal[mt] / 20.0));
        printf("material, String:\n");
        for (int mt = 0; mt < 6; mt++) printf("  %-8s %+5.1f dB -> x%.3f\n", MAT[mt], lvl[0][mt] - rowmean[0], pow(10.0, -(lvl[0][mt] - rowmean[0]) / 20.0));
        double worst = 0;
        for (int o = 1; o < 8; o++) for (int mt = 0; mt < 6; mt++) {
            double resid = lvl[o][mt] - rowmean[o] - matmodal[mt];
            if (fabs(resid) > fabs(worst)) worst = resid;
        }
        printf("worst residual after both corrections: %+.1f dB\n", worst);
        /* Per-cell corrections for scripts/bake_trims.py (multiplied into
         * LEVEL_TRIM), and the worst cell as it stands. */
        double worst_cell = 0;
        for (int o = 1; o < 8; o++) {
            printf("TRIMROW %d", o);
            for (int mt = 0; mt < 6; mt++) {
                double d = lvl[o][mt] - lvl[0][2];
                if (fabs(d) > fabs(worst_cell)) worst_cell = d;
                printf(" %.4f", pow(10.0, -d / 20.0));
            }
            printf("\n");
        }
        printf("worst cell: %+.1f dB\n", worst_cell);
        return 0;
    }
    if (failures) { printf("%d FAILURE(S)\n", failures); return 1; }
    printf("all objects x materials passed\n");
    return 0;
}
