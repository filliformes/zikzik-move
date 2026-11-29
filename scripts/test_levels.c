/* Init level calibration. Links against zikzik.c (x86).
 * Measures Init's single-note and 4-voice-chord level with makeup forced to 1
 * and prints the makeup to bake for it (Filliformes convention, shared with
 * Fizzik: baked = 0.5 x min(0.42/peak, 0.13/rms), single-note peak ~0.21).
 * Also reports the level reached with the currently baked value. Not shipped. */
#include <stdio.h>
#include <stdint.h>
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

static void play(plugin_api_v2_t *a, int force_unity, int chord, double *pk, double *rms) {
    int16_t buf[256]; char m[64];
    void *i = a->create_instance("/tmp", "");
    if (force_unity) a->set_param(i, "__makeup", "1.0");
    for (int b = 0; b < 40; b++) a->render_block(i, buf, 128);
    static const int notes[4] = { 48, 55, 60, 64 };
    for (int n = 0; n < (chord ? 4 : 1); n++) { uint8_t on[3] = {0x90, (uint8_t)notes[n], 100}; a->on_midi(i, on, 3, 0); }
    a->get_param(i, "__meter", m, 64);
    for (int b = 0; b < 345; b++) a->render_block(i, buf, 128);
    a->get_param(i, "__meter", m, 64); sscanf(m, "%lf %lf", pk, rms);
    a->destroy_instance(i);
}

int main(void) {
    plugin_api_v2_t *a = move_plugin_init_v2(0);
    double pk, rms, cpk, crms;
    play(a, 1, 0, &pk, &rms);
    play(a, 1, 1, &cpk, &crms);
    double sugg = fmin(0.42 / pk, 0.13 / rms);
    printf("Init raw (makeup 1): note peak %.4f rms %.4f | 4-voice chord peak %.4f\n", pk, rms, cpk);
    printf("Init makeup to bake: %.2f  (0.5 x %.2f)\n", 0.5 * sugg, sugg);
    play(a, 0, 0, &pk, &rms);
    play(a, 0, 1, &cpk, &crms);
    printf("with baked makeup  : note peak %.3f | chord peak %.3f (pre-limiter)\n", pk, cpk);
    return 0;
}
