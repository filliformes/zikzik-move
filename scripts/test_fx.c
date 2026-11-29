/* FX tests. Links against zikzik.c (x86). On a sustained (bowed) Init chord:
 *  - Distortion, all 4 types x 3 amounts: finite, bounded pre-limiter, and
 *    the auto-gain keeps the level within +-LEVEL_TOL dB of the clean chord.
 *  - Filter closed: darker/quieter but alive and stable.
 *  - Worst case: max couple + max fuzz + max reverb + max comp + max level +
 *    max ceiling on the hottest objects stays finite and under the ceiling.
 * Not shipped. */
#include <stdio.h>
#include <stdint.h>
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

#define LEVEL_TOL 5.0
static int failures = 0;
static const char *TYPES[4] = { "Drive", "Fuzz", "Fold", "Crush" };

static void *mk(plugin_api_v2_t *a) {
    void *i = a->create_instance("/tmp", "");
    a->set_param(i, "at_preset", "Off");
    a->set_param(i, "at_bow", "1.0");      /* full pressure below -> steady bowed sustain */
    a->set_param(i, "rev_mix", "0");
    return i;
}
static void chord(plugin_api_v2_t *a, void *i) {
    static const int notes[4] = { 48, 55, 60, 64 };
    for (int n = 0; n < 4; n++) {
        uint8_t on[3] = {0x90, (uint8_t)notes[n], 100}, at[3] = {0xA0, (uint8_t)notes[n], 127};
        a->on_midi(i, on, 3, 0); a->on_midi(i, at, 3, 0);
    }
}
/* Pre-limiter peak/rms over `blocks` after `settle`, plus the int16 output peak. */
static void measure(plugin_api_v2_t *a, void *i, int settle, int blocks, double *pk, double *rms, int *outpk) {
    int16_t b[256]; char m[64];
    for (int k = 0; k < settle; k++) a->render_block(i, b, 128);
    a->get_param(i, "__meter", m, 64);
    *outpk = 0;
    for (int k = 0; k < blocks; k++) {
        a->render_block(i, b, 128);
        for (int s = 0; s < 256; s++) { int x = abs((int)b[s]); if (x > *outpk) *outpk = x; }
    }
    a->get_param(i, "__meter", m, 64); sscanf(m, "%lf %lf", pk, rms);
}

int main(void) {
    plugin_api_v2_t *a = move_plugin_init_v2(0);
    double pk, rms, ref_rms; int opk;

    void *i = mk(a); chord(a, i); measure(a, i, 200, 172, &pk, &ref_rms, &opk); a->destroy_instance(i);
    printf("clean chord            rms %.4f\n", ref_rms);
    if (!(ref_rms > 0.005)) { failures++; printf("FAIL clean chord silent\n"); }

    static const char *AMT[3] = { "0.30", "0.70", "1.00" };
    for (int t = 0; t < 4; t++)
        for (int k = 0; k < 3; k++) {
            i = mk(a);
            a->set_param(i, "dist_type", TYPES[t]); a->set_param(i, "dist_amt", AMT[k]);
            chord(a, i); measure(a, i, 200, 172, &pk, &rms, &opk); a->destroy_instance(i);
            double d = 20.0 * log10((rms + 1e-12) / ref_rms);
            printf("%-5s %s             rms %.4f  %+5.1f dB  pre-lim peak %.3f\n", TYPES[t], AMT[k], rms, d, pk);
            if (!isfinite(rms) || !isfinite(pk)) { failures++; printf("  FAIL non-finite\n"); }
            if (pk > 4.0) { failures++; printf("  FAIL pre-limiter peak %.2f\n", pk); }
            if (fabs(d) > LEVEL_TOL) { failures++; printf("  FAIL level jump %+.1f dB\n", d); }
        }

    i = mk(a); a->set_param(i, "filter", "0.0");
    chord(a, i); measure(a, i, 200, 172, &pk, &rms, &opk); a->destroy_instance(i);
    printf("filter closed          rms %.4f  %+5.1f dB\n", rms, 20.0 * log10((rms + 1e-12) / ref_rms));
    if (!(rms > 1e-5) || !(rms < ref_rms)) { failures++; printf("  FAIL closed filter dead or not darker\n"); }

    static const char *HOT[3] = { "Bowl", "Block", "Tube" };
    for (int h = 0; h < 3; h++) {
        i = mk(a);
        a->set_param(i, "a_model", HOT[h]); a->set_param(i, "b_model", HOT[h]);
        a->set_param(i, "couple", "1.0"); a->set_param(i, "dist_amt", "1.0"); a->set_param(i, "dist_type", "Fuzz");
        a->set_param(i, "rev_mix", "1.0"); a->set_param(i, "rev_size", "1.0"); a->set_param(i, "comp", "1.0");
        a->set_param(i, "level", "1.0"); a->set_param(i, "lim_ceil", "1.0");
        chord(a, i); measure(a, i, 200, 690, &pk, &rms, &opk); a->destroy_instance(i);
        printf("worst case %-6s      out peak %.3f FS  pre-lim peak %.2f\n", HOT[h], opk / 32767.0, pk);
        if (!isfinite(pk) || opk > (int)(0.99f * 32767.0f) + 2) { failures++; printf("  FAIL exceeded ceiling / non-finite\n"); }
    }

    if (failures) { printf("%d FAILURE(S)\n", failures); return 1; }
    printf("all FX tests passed\n");
    return 0;
}
