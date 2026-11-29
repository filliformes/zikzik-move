/**
 * Zikzik — polyphonic physical-modeling sound-design instrument for Ableton
 * Move (Schwung). Author: Filliformes. License: MIT.
 *
 * A focused sibling of Fizzik (same engine family): two coupled physical
 * resonators per voice, eight objects (String, Beam, Plate, Membrane, Tube,
 * Block, Bar, Bowl) and a continuous Material control (Rubber .. Metal) that
 * sets each object's damping law. Six pages, no presets page: it starts on
 * Init and you build the sound.
 *
 * Signal flow:
 *   per voice: Exciter -> resonators A,B in parallel, cross-coupled (Couple)
 *              -> balance -> amp env -> pan
 *   master:    polyphony compensation -> Filter (LP) -> Distortion -> Reverb
 *              -> Compressor -> Level -> safety soft-clip -> lookahead limiter
 *
 * DSP reimplemented from public references (J.O. Smith PASP digital
 * waveguides; Tolonen/Valimaki tension modulation; RBJ band-pass modal
 * synthesis; Rayleigh ring modes; free-free Euler-Bernoulli beam modes).
 * No source copied. Inspired by MechanOdd (odoare / FX-Mechanics).
 *
 * The parameter table (PDESC) is the single source of truth: chain_params and
 * ui_hierarchy are generated from it at runtime, and src/module.json is
 * written from that output by scripts/sync_module_json.py.
 *
 * API: plugin_api_v2_t. 44100 Hz, 128-frame blocks, stereo interleaved int16.
 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>

/* ── Constants ───────────────────────────────────────────────────────────────── */

#define SR            44100.0f
#define SR_INV        (1.0f / SR)
#define TWO_PI        6.283185307179586f
#define PI            3.141592653589793f

#define MAX_VOICES    6
#define DELAY_MAX     2048      /* single-loop waveguide, min ~21.5 Hz */
#define N_ALLPASS     4         /* dispersion sections */
#define MAX_MODES     24        /* modal bank size */
#define MAX_CAND      256       /* modal candidate scratch */
#define LIM_LA        96        /* ~2.2 ms limiter lookahead */

#define REF_FREQ      261.626f  /* middle C — pitch normalization reference */

#define MODEL_STRING   0
#define MODEL_BEAM     1
#define MODEL_PLATE    2
#define MODEL_MEMBRANE 3
#define MODEL_TUBE     4
#define MODEL_BLOCK    5
#define MODEL_BAR      6
#define MODEL_BOWL     7
#define N_MODELS       8
static const char *MODEL_NAMES[N_MODELS] = {
    "String", "Beam", "Plate", "Membrane", "Tube", "Block", "Bar", "Bowl"
};

/* Material: the Material knob (0..1) interpolates between six anchors.
 *   loss  — multiplies the base damping (higher = shorter ring)
 *   slope — extra damping that grows with mode number (higher = darker)
 *   power — how steeply that extra damping grows
 *   grain — random detune of the upper modes (stone is irregular)
 *   tilt  — spectral tilt of the mode amplitudes (negative = darker) */
#define N_MAT 6
static const char *MAT_NAMES[N_MAT] = { "Rubber", "Plastic", "Wood", "Stone", "Glass", "Metal" };
static const float MAT_TAB[N_MAT][5] = {
    /* Rubber  */ { 7.0f, 3.00f, 1.3f, 0.005f, -0.90f },
    /* Plastic */ { 3.5f, 2.00f, 1.2f, 0.004f, -0.60f },
    /* Wood    */ { 2.0f, 1.20f, 1.1f, 0.010f, -0.35f },
    /* Stone   */ { 1.5f, 1.50f, 1.2f, 0.035f, -0.20f },
    /* Glass   */ { 0.6f, 0.60f, 1.0f, 0.000f,  0.00f },
    /* Metal   */ { 0.5f, 0.08f, 0.9f, 0.003f,  0.10f },
};

/* Level trims, one per object x material anchor (Material interpolates
 * along the row), measured with scripts/bake_trims.py (single note, Init
 * otherwise): every combination centred on String/Wood. The String row is
 * unused (the waveguide levels itself). Re-bake after changing any object's
 * modes, MAT_TAB, the auto-level reference or the strike weighting. */
static const float LEVEL_TRIM[N_MODELS][N_MAT] = {
    /*              Rubber   Plastic  Wood     Stone    Glass    Metal */
    /* String   */ { 1.0000f, 1.0000f, 1.0000f, 1.0000f, 1.0000f, 1.0000f },
    /* Beam     */ { 0.1734f, 0.1985f, 0.2877f, 0.2687f, 0.4175f, 0.9270f },
    /* Plate    */ { 0.1615f, 0.2109f, 0.2762f, 0.3227f, 0.5280f, 0.8595f },
    /* Membrane */ { 0.4460f, 0.6983f, 0.7940f, 0.8938f, 1.2018f, 1.3029f },
    /* Tube     */ { 0.1903f, 0.2543f, 0.2449f, 0.2166f, 0.3709f, 0.5840f },
    /* Block    */ { 0.4053f, 0.4676f, 0.5564f, 0.5894f, 0.7609f, 0.7955f },
    /* Bar      */ { 0.1407f, 0.1687f, 0.2155f, 0.2064f, 0.4375f, 0.8216f },
    /* Bowl     */ { 0.1620f, 0.1960f, 0.2659f, 0.2390f, 0.3436f, 0.4573f },
};

#define N_DIST 4
static const char *DIST_NAMES[N_DIST] = { "Drive", "Fuzz", "Fold", "Crush" };

#define N_AT_PRESET 10
static const char *AT_PRESET_NAMES[N_AT_PRESET] = {
    "Off", "Gentle", "Brighten", "Bow", "Swell", "Vibrato", "Expressive", "Cello", "Wild", "Sforzato"
};
/* {bright, bow, cutoff, vib, bend, vrate, curve} — curve<0.5 soft, >0.5 hard */
static const float AT_PRESETS[N_AT_PRESET][7] = {
    {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.50f, 0.50f},   /* Off        */
    {0.40f,0.10f,0.25f,0.10f,0.0f, 0.50f, 0.40f},   /* Gentle     */
    {0.80f,0.0f, 0.50f,0.0f, 0.0f, 0.50f, 0.50f},   /* Brighten   */
    {0.30f,0.70f,0.20f,0.0f, 0.0f, 0.50f, 0.50f},   /* Bow        */
    {0.40f,0.50f,0.30f,0.15f,0.05f,0.45f, 0.60f},   /* Swell      */
    {0.10f,0.0f, 0.10f,0.70f,0.0f, 0.60f, 0.40f},   /* Vibrato    */
    {0.60f,0.40f,0.40f,0.30f,0.10f,0.50f, 0.50f},   /* Expressive */
    {0.50f,0.60f,0.30f,0.40f,0.10f,0.40f, 0.55f},   /* Cello      */
    {0.80f,0.60f,0.60f,0.50f,0.30f,0.55f, 0.70f},   /* Wild       */
    {0.90f,0.30f,0.70f,0.20f,0.20f,0.50f, 0.80f},   /* Sforzato   */
};

/* Pages, in the order the jog wheel visits them. Page 0 is the root level. */
#define N_PAGES 7
static const char *PAGE_LEVEL[N_PAGES] = { "root", "ResonB", "Voice", "Exciter", "FX", "Touch", "Random" };
static const char *PAGE_LABEL[N_PAGES] = { "Reson A", "Reson B", "Voice", "Exciter", "FX", "Aftertouch", "Randomize" };
static const char *PAGE_KEYS[N_PAGES][8] = {
    { "a_model","a_struct","a_decay","a_mat","a_pos","a_tone","a_tune","a_tension" },
    { "b_model","b_struct","b_decay","b_mat","b_pos","b_tone","b_tune","b_tension" },
    { "couple","balance","glide","spread","amp_attack","amp_release","comp","level" },
    { "exc_mix","exc_crackle","exc_color","exc_reso","exc_attack","exc_decay","vel_level","vel_color" },
    { "rev_mix","rev_size","rev_damp","filter","dist_amt","dist_tone","dist_type","lim_ceil" },
    { "at_preset","at_bright","at_bow","at_cutoff","at_vib","at_bend","at_vrate","at_curve" },
    { "preset","rnd_sound","rnd_a","rnd_b","rnd_obj","rnd_exc","rnd_voice","rnd_fx" },
};

/* ── Small helpers ───────────────────────────────────────────────────────────── */

static inline float clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}
static inline float map_exp(float x, float lo, float hi) { /* x in 0..1 */
    return lo * powf(hi / lo, clampf(x, 0.0f, 1.0f));
}
static inline float note_to_freq(float note) {
    return 440.0f * powf(2.0f, (note - 69.0f) / 12.0f);
}
static inline float sanitize(float x) { return isfinite(x) ? x : 0.0f; }
static inline float soft_limit(float x) { /* ceiling ~+12 dBFS (coupling guard) */
    if (!isfinite(x)) return 0.0f;
    const float c = 4.0f;
    return c * tanhf(x * (1.0f / c));
}
static inline float out_limit(float x) {
    /* Safety soft-clip with real headroom: linear through normal program,
     * bounds pathological peaks at ±2. The lookahead brickwall after it is
     * the actual ceiling. */
    if (!isfinite(x)) return 0.0f;
    return 2.0f * tanhf(x * 0.5f);
}
/* Bounded Padé tanh. */
static inline float ftanh(float x) {
    if (x < -3.0f) return -1.0f;
    if (x >  3.0f) return  1.0f;
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

/* xorshift RNG -> [0,1) */
static inline float randf(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *s = x ? x : 0x1234567u;
    return (float)(x & 0x00FFFFFF) / (float)0x01000000;
}
static inline float randbi(uint32_t *s) { return randf(s) * 2.0f - 1.0f; }
/* Deterministic hash -> [-1,1): the same object always gets the same grain. */
static inline float hash_bi(uint32_t i) {
    uint32_t x = i * 2654435761u ^ 0x9E3779B9u;
    x ^= x >> 15; x *= 0x2C1B3C6Du; x ^= x >> 12;
    return (float)(x & 0xFFFF) / 32768.0f - 1.0f;
}

/* ── Biquad (one modal mode, RBJ constant 0 dB band-pass) ────────────────────── */

typedef struct { float b0, b1, b2, a1, a2, z1, z2; } biquad_t;

static inline float biquad_process(biquad_t *f, float x) {
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}
static void biquad_bandpass(biquad_t *f, float freq, float Q) {
    float w0 = TWO_PI * freq * SR_INV;
    float cw = cosf(w0), sw = sinf(w0);
    float alpha = sw / (2.0f * Q);
    float a0 = 1.0f + alpha;
    f->b0 =  alpha / a0;
    f->b1 =  0.0f;
    f->b2 = -alpha / a0;
    f->a1 = -2.0f * cw / a0;
    f->a2 = (1.0f - alpha) / a0;
}

/* ── TPT state-variable LPF (exciter color, resonant) ────────────────────────── */

typedef struct { float ic1, ic2; } svf_t;
static inline float svf_lp(svf_t *s, float x, float cutoff, float reso) {
    float g = tanf(PI * clampf(cutoff, 20.0f, 18000.0f) * SR_INV);
    float k = 2.0f - 1.9f * clampf(reso, 0.0f, 1.0f);   /* damping: reso->high Q */
    float a1 = 1.0f / (1.0f + g * (g + k));
    float a2 = g * a1;
    float v1 = a1 * s->ic1 + a2 * (x - s->ic2);
    float v2 = s->ic2 + g * v1;
    s->ic1 = 2.0f * v1 - s->ic1;
    s->ic2 = 2.0f * v2 - s->ic2;
    return v2;   /* lowpass */
}
/* Same TPT lowpass with coefficients precomputed per block (master Filter). */
static inline float svf_lp_pre(svf_t *s, float x, float g, float a1, float a2) {
    float v1 = a1 * s->ic1 + a2 * (x - s->ic2);
    float v2 = s->ic2 + g * v1;
    s->ic1 = 2.0f * v1 - s->ic1 + 1e-20f;
    s->ic2 = 2.0f * v2 - s->ic2;
    return v2;
}

/* ── DC blocker (one-pole highpass ~8 Hz) ────────────────────────────────────── */

typedef struct { float x1, y1; } dcblk_t;
static inline float dcblk(dcblk_t *d, float x) {
    if (!isfinite(x)) { d->x1 = d->y1 = 0.0f; return 0.0f; }
    float y = x - d->x1 + 0.9989f * d->y1;   /* R for ~8 Hz @ 44.1k */
    d->x1 = x; d->y1 = y;
    return y;
}

/* ── Waveguide string (single loop, dispersive, tension-modulated) ───────────── */

typedef struct {
    float dl[DELAY_MAX];
    int   wpos;
    float lp;                        /* loop one-pole LP state */
    float ap[N_ALLPASS];             /* dispersion allpass state */
    float len, target_len;           /* fractional loop length (smoothed) */
    float apc, target_apc;           /* dispersion coeff (smoothed) */
    float fb_gain, fb_cut, lpc;      /* pitch-normalized loop feedback + LP coeff */
    float pos;                       /* pickup position 0..1 */
    float energy;                    /* smoothed loop energy (tension) */
    float alpha;                     /* tension coupling */
    int   snap;                      /* jump geometry (note start) */
} waveguide_t;

static void wg_reset(waveguide_t *w) {
    memset(w->dl, 0, sizeof(w->dl));
    w->wpos = 0; w->lp = 0.0f; w->energy = 0.0f;
    memset(w->ap, 0, sizeof(w->ap));
    w->snap = 1;
}

/* Fractional read from the delay line, `age` samples behind the write head. */
static inline float wg_read(waveguide_t *w, float age) {
    if (age < 1.0f) age = 1.0f;
    if (age > DELAY_MAX - 2) age = DELAY_MAX - 2;
    float rp = (float)w->wpos - age;
    while (rp < 0.0f) rp += DELAY_MAX;
    int i0 = (int)rp;
    float frac = rp - (float)i0;
    int i1 = i0 + 1; if (i1 >= DELAY_MAX) i1 -= DELAY_MAX;
    return w->dl[i0] + frac * (w->dl[i1] - w->dl[i0]);
}

/* Group delay of a 1st-order allpass (a + z^-1)/(1 + a z^-1) at w. */
static inline float ap_group_delay(float a, float w) {
    return (1.0f - a * a) / (1.0f + 2.0f * a * cosf(w) + a * a);
}

/* Set target coefficients for the played frequency + knob values. */
static void wg_set(waveguide_t *w, float f0, float dispersion, float decay,
                   float tone, float damp, float tension) {
    f0 = clampf(f0, 21.5f, SR * 0.45f);
    float w0 = TWO_PI * f0 * SR_INV;
    float roundtrip = SR / f0;

    /* Feedback gain: pitch-normalized so T60 is constant across the range. */
    float g01 = 0.950f + 0.0495f * clampf(decay, 0.0f, 1.0f);   /* 0.950 .. 0.9995 */
    w->fb_gain = powf(g01, REF_FREQ / f0);

    /* Loop LP cutoff from Tone, reduced by damping, scaled to a fixed harmonic ratio. */
    float cut = map_exp(tone, 500.0f, 15000.0f) * (1.0f - 0.75f * clampf(damp, 0.0f, 1.0f));
    cut = clampf(cut * (f0 / REF_FREQ), 80.0f, SR * 0.45f);
    w->fb_cut = cut;
    w->lpc = 1.0f - expf(-TWO_PI * cut * SR_INV);

    /* Dispersion allpass coeff (negative -> stiffness/inharmonicity). */
    float ap = -0.85f * clampf(dispersion, 0.0f, 1.0f);
    float max_disp = 0.6f * roundtrip;
    float r = max_disp / (float)N_ALLPASS;
    float acap = fminf(0.0f, (1.0f - r) / (1.0f + r));
    if (ap < acap) ap = acap;
    w->target_apc = ap;

    float disp_delay = (float)N_ALLPASS * ap_group_delay(ap, w0);
    /* The loop lowpass also delays the fundamental; without this a dark
     * (soft-material) string plays flat, up to ~60 cents at Rubber. */
    float pole = 1.0f - w->lpc;
    float lp_delay = atan2f(pole * sinf(w0), 1.0f - pole * cosf(w0)) / w0;
    w->target_len = fmaxf(8.0f, roundtrip - disp_delay - lp_delay - 1.0f);

    w->alpha = map_exp(clampf(tension, 0.0f, 1.0f) + 1e-4f, 0.02f, 6.0f) - 0.02f; /* 0..~6 */

    if (w->snap) { w->len = w->target_len; w->apc = w->target_apc; w->snap = 0; }
}

static inline float wg_process(waveguide_t *w, float input) {
    w->len += 0.02f * (w->target_len - w->len);
    w->apc += 0.02f * (w->target_apc - w->apc);

    /* Tension modulation: raise pitch (shorten loop) with loop energy. */
    float k = 1.0f + w->alpha * w->energy;
    k = clampf(k, 1.0f, 4.0f);
    float Leff = w->len / sqrtf(k);

    float out = wg_read(w, Leff);
    w->energy += 0.0045f * (out * out - w->energy);   /* ~5 ms */

    /* Pickup-position comb (position-dependent timbre, pitch unaffected). */
    float tap = wg_read(w, clampf(w->pos, 0.02f, 0.98f) * Leff);
    float pickup = out - tap;

    w->lp += w->lpc * (out - w->lp) + 1e-20f;   /* denormal guard */
    float v = w->fb_gain * w->lp;

    for (int j = 0; j < N_ALLPASS; j++) {
        float in = v - w->apc * w->ap[j];
        float y  = w->apc * in + w->ap[j];
        w->ap[j] = in;
        v = y;
    }

    w->dl[w->wpos] = sanitize(v + input);
    w->wpos++; if (w->wpos >= DELAY_MAX) w->wpos = 0;

    return pickup * 0.45f;   /* trim: waveguide runs hot vs modal */
}

/* ── Modal resonator (every object except String) ────────────────────────────── */

typedef struct {
    biquad_t f[MAX_MODES];
    float    amp0[MAX_MODES];      /* mode gain before the Tone tilt */
    float    amp[MAX_MODES];       /* live mode gain (Tone applied) */
    float    mratio[MAX_MODES];    /* mode freq / f0 (pitch-invariant) */
    float    mq[MAX_MODES];        /* mode Q (pitch-invariant) */
    float    norm;                 /* RMS level normalization */
    float    gpeak;                /* peak gain at resonance (for the coupling loop) */
    int      n;
    /* change-detection signature */
    int   model;
    float f0, mstruct, mdecay, mmat, mpos, mtone;
} modal_t;

static void modal_reset(modal_t *m) {
    for (int i = 0; i < MAX_MODES; i++) { m->f[i].z1 = m->f[i].z2 = 0.0f; }
    m->n = 0; m->norm = 1.0f;
    m->f0 = -1.0f;   /* force recompute */
}

/* Cheap pitch-only retune: rescale mode frequencies, keep filter states + norm,
 * so a ringing note glides in pitch under vibrato/bend instead of glitching. */
static void modal_retune(modal_t *m, float f0) {
    float nyq = SR * 0.49f;
    for (int k = 0; k < m->n; k++)
        biquad_bandpass(&m->f[k], clampf(m->mratio[k] * f0, 20.0f, nyq), m->mq[k]);
    m->f0 = f0;
}

/* Tone on modal objects = a spectral tilt (cheap: no rebuild, no re-measure).
 * Energy-preserving so brightening doesn't read as a volume change. */
static void modal_tone(modal_t *m, float tone) {
    float t = (clampf(tone, 0.0f, 1.0f) - 0.5f) * 1.6f;   /* ±0.8 tilt exponent */
    float e0 = 0.0f, e1 = 0.0f;
    for (int k = 0; k < m->n; k++) {
        float a = m->amp0[k] * powf(m->mratio[k], t);
        m->amp[k] = a;
        e0 += m->amp0[k] * m->amp0[k];
        e1 += a * a;
    }
    float tn = (e1 > 1e-20f) ? sqrtf(e0 / e1) : 1.0f;
    float amax = 0.0f;
    for (int k = 0; k < m->n; k++) { m->amp[k] *= tn; if (fabsf(m->amp[k]) > amax) amax = fabsf(m->amp[k]); }
    /* Each RBJ band-pass peaks at unity, so the bank's resonant gain is its
     * largest mode gain times the normalization. */
    m->gpeak = fmaxf(amax * m->norm, 1e-3f);
    m->mtone = tone;
}

typedef struct { float freq, amp; } cand_t;
/* In-place insertion sort by frequency. Not qsort: this runs on the audio
 * thread, and glibc's qsort allocates a scratch buffer for arrays over 1 KB
 * (ours is up to 2 KB). At most 256 nearly-ordered candidates, a few rebuilds
 * per block. */
static void cand_sort(cand_t *c, int n) {
    for (int i = 1; i < n; i++) {
        cand_t x = c[i];
        int j = i - 1;
        while (j >= 0 && c[j].freq > x.freq) { c[j + 1] = c[j]; j--; }
        c[j + 1] = x;
    }
}

static void mat_params(float mat, float out[5]) {
    float x = clampf(mat, 0.0f, 1.0f) * (float)(N_MAT - 1);
    int i = (int)x; if (i >= N_MAT - 1) i = N_MAT - 2;
    float t = x - (float)i;
    for (int k = 0; k < 5; k++) out[k] = MAT_TAB[i][k] + t * (MAT_TAB[i + 1][k] - MAT_TAB[i][k]);
}

/* Free-free beam eigenvalues (beta_n L) for the first four modes; beyond that
 * beta_n ~ (2n+1) pi / 2. */
static const float BAR_BETA[4] = { 4.7300f, 7.8532f, 10.9956f, 14.1372f };

static void modal_recompute(modal_t *m, int model, float f0, float mstruct,
                            float mdecay, float mmat, float mpos, float tone) {
    m->model = model; m->f0 = f0; m->mstruct = mstruct;
    m->mdecay = mdecay; m->mmat = mmat; m->mpos = mpos;

    float nyq = SR * 0.49f;
    float mp[5]; mat_params(mmat, mp);
    float loss = mp[0], slope = mp[1], pw = mp[2], grain = mp[3], tilt = mp[4];
    /* Decay = T60 of the fundamental (pitch-normalized, like the string), the
     * material scales the loss. */
    float t60   = map_exp(mdecay, 0.05f, 15.0f);
    float zeta0 = 6.9078f / (TWO_PI * fmaxf(f0, 20.0f) * t60) * loss;
    float s  = clampf(mstruct, 0.0f, 1.0f);
    float xo = clampf(0.1f + 0.85f * mpos, 0.02f, 0.98f);

    cand_t cand[MAX_CAND];
    int nc = 0;

    if (model == MODEL_BEAM) {
        /* Pinned bar, structure morphs string-like -> stiff beam. */
        float in = 0.15f;
        for (int nn = 1; nn <= MAX_CAND && nc < MAX_CAND; nn++) {
            float fn = f0 * (float)nn * sqrtf((1.0f - s) + s * (float)nn * (float)nn);
            cand[nc].freq = fn; cand[nc].amp = 2.0f * sinf(nn * PI * in) * sinf(nn * PI * xo); nc++;
            if (fn > nyq) break;
        }
    } else if (model == MODEL_TUBE) {
        /* Air column: closed at one end (odd harmonics, hollow) -> open both
         * ends (all harmonics). Upper modes go slightly flat (end correction). */
        float xi = 0.12f + 0.85f * mpos;
        for (int nn = 1; nn <= MAX_CAND && nc < MAX_CAND; nn++) {
            float r = (2.0f * nn - 1.0f) * (1.0f - s) + (float)nn * s;
            r = r / (1.0f + 0.004f * (r - 1.0f));
            float fr = f0 * r;
            cand[nc].freq = fr;
            cand[nc].amp  = sinf(r * PI * 0.5f * xi) / sqrtf(r);
            nc++;
            if (fr > nyq) break;
        }
    } else if (model == MODEL_BLOCK) {
        /* Solid 3D block: dense box modes, cube -> irregular slab. */
        float A = 1.0f + 0.6f * s, B = 1.0f + 1.8f * s;
        float base = sqrtf(1.0f + 1.0f / (A * A) + 1.0f / (B * B));
        for (int l = 1; l <= 6; l++)
            for (int mm = 1; mm <= 6; mm++)
                for (int nn = 1; nn <= 6 && nc < MAX_CAND; nn++) {
                    float fl = (float)l, fm = (float)mm / A, fn = (float)nn / B;
                    float fr = f0 * sqrtf(fl * fl + fm * fm + fn * fn) / base;
                    /* Struck and heard away from the edges, and centred on the
                     * deep axis (which mutes the first overtone, ~1.3 f0, that
                     * otherwise outranks the fundamental), so the pitch leads. */
                    float phi = (sinf(l * PI * 0.43f) * sinf(mm * PI * 0.38f) * sinf(nn * PI * 0.50f))
                              * (sinf(l * PI * (0.25f + 0.5f * mpos)) * sinf(mm * PI * 0.41f) * sinf(nn * PI * 0.47f));
                    cand[nc].freq = fr; cand[nc].amp = phi * 8.0f / sqrtf(fr / f0); nc++;
                }
        grain += 0.025f * s;
    } else if (model == MODEL_BAR) {
        /* Free-free bar. Structure tunes the overtones: natural (1 : 2.76 :
         * 5.40) -> xylophone (1 : 3 : 6) -> marimba (1 : 4 : 10). Position
         * moves the strike from the bar's end to its centre. */
        const float rn2 = 2.7565f, rn3 = 5.4039f;
        float r2, r3;
        if (s < 0.5f) { float u = s * 2.0f; r2 = rn2 + u * (3.0f - rn2); r3 = rn3 + u * (6.0f - rn3); }
        else          { float u = (s - 0.5f) * 2.0f; r2 = 3.0f + u; r3 = 6.0f + 4.0f * u; }
        float ui = (0.05f + 0.45f * mpos) - 0.5f;   /* strike, relative to the centre */
        float uo = -0.28f;                          /* fixed listening point */
        for (int nn = 1; nn <= MAX_CAND && nc < MAX_CAND; nn++) {
            float beta = (nn <= 4) ? BAR_BETA[nn - 1] : (2.0f * nn + 1.0f) * PI * 0.5f;
            float rn = (beta / BAR_BETA[0]) * (beta / BAR_BETA[0]);
            float r = (nn == 1) ? 1.0f : (nn == 2) ? r2 : (nn == 3) ? r3 : rn * (r3 / rn3);
            float fr = f0 * r;
            float si = (nn & 1) ? cosf(beta * ui) : sinf(beta * ui);
            float so = (nn & 1) ? cosf(beta * uo) : sinf(beta * uo);
            cand[nc].freq = fr; cand[nc].amp = 2.0f * si * so; nc++;
            if (fr > nyq) break;
        }
    } else if (model == MODEL_BOWL) {
        /* Bowl / bell rim: Rayleigh ring modes m = 2,3,4... Each mode is a
         * near-degenerate pair; Structure splits the pair (beating shimmer),
         * Position sets the strike angle, so where you hit sets the beats. */
        const float g2 = 2.0f * 3.0f / 2.2360680f;
        float delta = 0.012f * s;
        float ths = PI * mpos, thp = 0.9f;
        for (int mm = 2; mm < 2 + MAX_MODES / 2 && nc < MAX_CAND - 1; mm++) {
            float fm = (float)mm;
            float r = (fm * (fm * fm - 1.0f) / sqrtf(fm * fm + 1.0f)) / g2;
            float w = 1.0f / sqrtf(fm - 1.0f);
            cand[nc].freq = f0 * r * (1.0f - 0.5f * delta);
            cand[nc].amp  = 2.0f * w * cosf(fm * ths) * cosf(fm * thp); nc++;
            cand[nc].freq = f0 * r * (1.0f + 0.5f * delta);
            cand[nc].amp  = 2.0f * w * sinf(fm * ths) * sinf(fm * thp); nc++;
        }
    } else {
        /* Plate / Membrane: 2D rectangular modes. */
        float aspect = 1.0f + 4.0f * s;   /* 1..5 */
        float inX = 0.15f, inY = 0.15f;
        float outY = 0.55f;
        int kmax = (int)ceilf(sqrtf((float)MAX_MODES)) + 3;
        int mmax = kmax;
        int nmax = (int)ceilf(kmax * aspect) + 2;
        float dplate = 1.0f + 1.0f / (aspect * aspect);
        float dmemb  = sqrtf(dplate);
        for (int mm = 1; mm <= mmax && nc < MAX_CAND; mm++) {
            for (int nn = 1; nn <= nmax && nc < MAX_CAND; nn++) {
                float fm = (float)mm, fnn = (float)nn / aspect;
                float fr = (model == MODEL_PLATE) ? f0 * (fm * fm + fnn * fnn) / dplate
                                                  : f0 * sqrtf(fm * fm + fnn * fnn) / dmemb;
                float phi = (2.0f * sinf(mm * PI * inX) * sinf(nn * PI * inY))
                          * (2.0f * sinf(mm * PI * xo)  * sinf(nn * PI * outY));
                cand[nc].freq = fr; cand[nc].amp = phi; nc++;
            }
        }
    }

    cand_sort(cand, nc);

    m->n = 0;
    for (int i = 0; i < nc && m->n < MAX_MODES; i++) {
        float fr = cand[i].freq;
        if (fr < 20.0f || fr > nyq) continue;
        float ratio = (f0 > 0.0f) ? (fr / f0) : 1.0f;
        if (m->n > 0 && grain > 0.0f) {
            /* Irregularity grows with the mode's distance from the
             * fundamental, so pitch stays put while the overtones roughen. */
            ratio *= 1.0f + grain * hash_bi((uint32_t)m->n * 7919u + (uint32_t)model)
                                  * fminf(1.0f, (ratio - 1.0f) * 0.5f);
            fr = ratio * f0;
            if (fr > nyq) continue;
        }
        float zeta = zeta0 * (1.0f + slope * powf(fmaxf(ratio - 1.0f, 0.0f), pw));
        zeta = clampf(zeta, 2.5e-4f, 0.99f);
        float Q = clampf(1.0f / (2.0f * zeta), 0.5f, 2000.0f);
        biquad_bandpass(&m->f[m->n], fr, Q);
        float gc = clampf(sqrtf(0.02f / zeta), 0.5f, 16.0f);   /* narrow modes catch less energy */
        m->amp0[m->n]   = cand[i].amp * gc * powf(fmaxf(ratio, 1e-3f), tilt);
        m->mratio[m->n] = ratio;
        m->mq[m->n]     = Q;
        m->n++;
    }

    /* Auto-level: drive a fixed reference noise burst through the bank (on a
     * scratch copy of the filter states, so a ringing note is undisturbed)
     * and normalize the windowed RMS to a target. */
    float sz1[MAX_MODES], sz2[MAX_MODES];
    for (int k = 0; k < m->n; k++) { sz1[k] = m->f[k].z1; sz2[k] = m->f[k].z2;
                                     m->f[k].z1 = 0.0f; m->f[k].z2 = 0.0f; }
    /* Reference = a short noise burst lowpassed at ~1.5 kHz, shaped like a
     * real strike. White noise over-weights bright upper modes the exciter
     * barely reaches, which made hard materials normalize far too quiet. */
    uint32_t seed = 0x2545F491u;
    double sumsq = 0.0;
    float ref_lp = 0.0f;
    const float ref_c = 1.0f - expf(-TWO_PI * 1500.0f * SR_INV);
    const int MW = 4096;                 /* ~93 ms — captures the ring, not just the onset */
    for (int smp = 0; smp < MW; smp++) {
        float in = 0.0f;
        if (smp < 256) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
                         in = (float)(seed & 0xFFFF) / 32768.0f - 1.0f; }
        ref_lp += ref_c * (in - ref_lp);
        in = ref_lp;
        float y = 0.0f;
        for (int k = 0; k < m->n; k++) y += m->amp0[k] * biquad_process(&m->f[k], in);
        sumsq += (double)y * (double)y;
    }
    for (int k = 0; k < m->n; k++) { m->f[k].z1 = sz1[k]; m->f[k].z2 = sz2[k]; }
    float rms = (float)sqrt(sumsq / (double)MW);
    float xm = clampf(mmat, 0.0f, 1.0f) * (float)(N_MAT - 1);
    int im = (int)xm; if (im >= N_MAT - 1) im = N_MAT - 2;
    const float *tr = LEVEL_TRIM[model];
    float trim = tr[im] + (xm - (float)im) * (tr[im + 1] - tr[im]);
    m->norm = 0.18f / (rms + 1e-9f) * trim;
    modal_tone(m, tone);
}

static inline float modal_process(modal_t *m, float input) {
    float y = 0.0f;
    for (int k = 0; k < m->n; k++)
        y += m->amp[k] * biquad_process(&m->f[k], input);
    return y * m->norm;
}

/* ── Resonator wrapper (model selectable) ────────────────────────────────────── */

typedef struct {
    int model;
    waveguide_t wg;
    modal_t     modal;
} resonator_t;

static void reso_reset(resonator_t *r) {
    wg_reset(&r->wg);
    modal_reset(&r->modal);
}

/* Update coefficients each block. f0 already includes the resonator's tune.
 * `rebuild_budget` rate-limits expensive full modal rebuilds per block (a
 * smoothed knob sweep over 6 voices would otherwise rebuild 12 banks in one
 * 2.9 ms block); over-budget rebuilds defer a block. Initial builds bypass it. */
static void reso_set(resonator_t *r, int model, float f0, float mstruct,
                     float decay, float mat, float pos, float tone, float tension,
                     int *rebuild_budget) {
    if (model != r->model) {
        r->model = model;
        if (model == MODEL_STRING) wg_reset(&r->wg);
        else                        modal_reset(&r->modal);
    }
    if (model == MODEL_STRING) {
        /* Material on the string: softer = darker loop + shorter ring, harder
         * = brighter + longer (Wood at 0.4 is the neutral string). */
        float mt = clampf(mat, 0.0f, 1.0f);
        float dec = clampf(decay, 0.0f, 1.0f) * clampf(0.4f + 1.5f * mt, 0.0f, 1.0f);
        if (mt > 0.6f) dec += (1.0f - dec) * 0.5f * (mt - 0.6f) / 0.4f;
        wg_set(&r->wg, f0, mstruct, dec, tone, 1.0f - mt, tension);
        r->wg.pos = clampf(0.02f + 0.9f * pos, 0.02f, 0.98f);
    } else {
        modal_t *m = &r->modal;
        int initial = (m->f0 < 0.0f);
        int struct_dirty = initial
            || fabsf(m->mstruct - mstruct) > 1e-3f
            || fabsf(m->mdecay - decay)   > 1e-3f
            || fabsf(m->mmat - mat)       > 1e-3f
            || fabsf(m->mpos - pos)       > 1e-3f;
        if (struct_dirty && (initial || *rebuild_budget > 0)) {
            if (!initial) (*rebuild_budget)--;
            modal_recompute(m, model, f0, mstruct, decay, mat, pos, tone);
        } else {
            if (!initial && fabsf(m->f0 - f0) > 0.01f) modal_retune(m, f0);
            if (!initial && fabsf(m->mtone - tone) > 1e-3f) modal_tone(m, tone);
        }
    }
}

/* Peak gain at resonance, for normalizing the coupling loop. String: the loop
 * resonance 1/(1-g) times the pickup comb at the fundamental times the trim. */
static inline float reso_gain(const resonator_t *r) {
    if (r->model == MODEL_STRING) {
        float comb = 2.0f * fabsf(sinf(PI * r->wg.pos));
        return fmaxf(0.45f * comb / fmaxf(1.0f - r->wg.fb_gain, 1e-4f), 1e-3f);
    }
    return (r->modal.f0 < 0.0f) ? 1.0f : r->modal.gpeak;
}

static inline float reso_process(resonator_t *r, float input) {
    return (r->model == MODEL_STRING) ? wg_process(&r->wg, input)
                                      : modal_process(&r->modal, input);
}

/* ── Exciter ─────────────────────────────────────────────────────────────────── */

typedef struct {
    float env;
    int   stage;          /* 0 attack, 1 decay, 2 done */
    float mphase;         /* mallet single-cycle phase */
    int   mallet_on;
    svf_t svf;
    uint32_t rng;
} exciter_t;

static void exciter_note_on(exciter_t *e) {
    e->env = 0.0f; e->stage = 0; e->mphase = 0.0f; e->mallet_on = 1;
}

/* The strike's two parts come out separately, because the objects hear them
 * differently: a modal object is leveled against broadband excitation, so the
 * mallet (one sine cycle at the note's pitch, reaching only the fundamental)
 * and a dark noise burst both under-excite it, while a string is the opposite
 * way round. The voice weights each part per resonator (see render_block).
 * The Color filter shapes the noise and crackle; the mallet stays a pure cycle. */
static inline void exciter_process(exciter_t *e, float freq, float mix, float crackle,
                                   float color_cut, float reso, float attack_ms,
                                   float decay_ms, float *noise_out, float *mallet_out) {
    *noise_out = 0.0f; *mallet_out = 0.0f;
    if (e->stage == 0) {
        e->env += 1.0f / (attack_ms * 0.001f * SR);
        if (e->env >= 1.0f) { e->env = 1.0f; e->stage = 1; }
    } else if (e->stage == 1) {
        e->env -= 1.0f / (decay_ms * 0.001f * SR);
        if (e->env <= 0.0f) { e->env = 0.0f; e->stage = 2; }
    }
    if (e->stage == 2 && e->mallet_on == 0) return;

    float noise = (1.0f - mix) * randbi(&e->rng);
    if (crackle > 0.0001f) {
        float p = crackle * 0.03f;
        if (randf(&e->rng) < p) noise += randbi(&e->rng) * 1.5f;
    }
    float mallet = 0.0f;
    if (e->mallet_on) {
        mallet = mix * sinf(TWO_PI * e->mphase);
        e->mphase += freq * SR_INV;
        if (e->mphase >= 1.0f) e->mallet_on = 0;
    }
    *noise_out  = svf_lp(&e->svf, noise, color_cut, reso) * e->env;
    *mallet_out = mallet * e->env;
}

/* Per-object weighting of the strike's parts (measured: with equal weights a
 * modal object lost ~15 dB going noise -> mallet and ~13 dB going bright ->
 * dark; a string gained ~5 dB toward the mallet). */
/* Mallet weight per object, measured so a mallet-only strike is as loud as a
 * noise-only one (averaged over the six materials). */
static const float MALLET_GAIN[N_MODELS] = {
    /* String Beam   Plate  Membrane Tube   Block  Bar    Bowl */
       0.531f, 2.53f, 3.11f, 0.749f, 1.306f, 0.292f, 2.239f, 1.103f
};
#define COLOR_REF_HZ       2191.0f   /* Init's Color (0.5) */

/* ── Voice ───────────────────────────────────────────────────────────────────── */

typedef struct {
    int    active;
    int    note;
    float  velocity;
    float  freq, freq_target;      /* glide */
    exciter_t exc;
    resonator_t A, B;
    dcblk_t dcA, dcB;
    float  prevA, prevB;           /* 1-sample coupling feedback (guarded) */
    float  amp_env;
    int    amp_stage;              /* 0 attack, 1 hold, 2 release */
    float  pan_l, pan_r;
    int    silent;                 /* consecutive near-silent samples */
    int    held;
    float  pressure, pressure_sm;  /* poly aftertouch (target, smoothed) */
    float  _pr_shaped;             /* curve-shaped pressure (per block) */
    float  vib_phase;              /* per-voice vibrato LFO phase */
    uint32_t bow_rng;              /* re-excitation noise */
    float  couple_k;               /* coupling feedback gain (per block, loop-normalized) */
    float  egA_n, egA_m, egB_n, egB_m;   /* per-resonator strike weights: noise, mallet */
} voice_t;

/* ── Parameters ──────────────────────────────────────────────────────────────── */

typedef struct {
    int   a_model; float a_struct, a_decay, a_mat, a_pos, a_tone; int a_tune; float a_tension;
    int   b_model; float b_struct, b_decay, b_mat, b_pos, b_tone; int b_tune; float b_tension;
    float couple, balance, glide, spread, amp_attack, amp_release, comp, level;
    float exc_mix, exc_crackle, exc_color, exc_reso, exc_attack, exc_decay, vel_level, vel_color;
    float rev_mix, rev_size, rev_damp, filter, dist_amt, dist_tone; int dist_type; float lim_ceil;
    int   at_preset; float at_bright, at_bow, at_cutoff, at_vib, at_bend, at_vrate, at_curve;
} params_t;

/* kind: 0 float 0..1, 1 int (min..max), 2 enum (index into opts), 3 the preset
 * selector (not a params_t field: options = PRESETS[].name), 4 a fire-on
 * trigger (access:"write" — the host draws a button; not stored, not in state).
 * `viz` is a raw JSON fragment appended to the chain_params entry. */
typedef struct {
    const char *key; const char *name; int kind; float mn, mx, step; size_t off;
    const char *const *opts; int nopts; const char *viz;
} pdesc_t;
#define PF(k,nm,fld,viz)          { k, nm, 0, 0, 1, 0.01f, offsetof(params_t, fld), NULL, 0, viz }
#define PI_(k,nm,mn,mx,fld)       { k, nm, 1, mn, mx, 1, offsetof(params_t, fld), NULL, 0, NULL }
#define PE(k,nm,names,cnt,fld)    { k, nm, 2, 0, (cnt) - 1, 1, offsetof(params_t, fld), names, cnt, NULL }
#define PSEL(k,nm)                { k, nm, 3, 0, 0, 1, 0, NULL, 0, NULL }
#define PTRIG(k,nm)               { k, nm, 4, 0, 1, 1, 0, NULL, 0, NULL }
#define IS_FIELD(d)               ((d)->kind <= 2)

/* Order = chain_params order. The preset selector comes FIRST (an ordered
 * per-key restore must apply it before the individual params, or it would
 * stomp them), then the triggers, then the fields in page order. at_preset
 * sits before the seven depths it sets, for the same reason. */
static const pdesc_t PDESC[] = {
    PSEL("preset","Preset"),
    PTRIG("rnd_sound","Rnd Sound"), PTRIG("rnd_a","Rnd Reson A"), PTRIG("rnd_b","Rnd Reson B"),
    PTRIG("rnd_obj","Rnd Objects"), PTRIG("rnd_exc","Rnd Exciter"), PTRIG("rnd_voice","Rnd Voice"),
    PTRIG("rnd_fx","Rnd FX"),

    PE("a_model","Object A",MODEL_NAMES,N_MODELS,a_model),
    PF("a_struct","Structure A",a_struct,NULL), PF("a_decay","Decay A",a_decay,NULL),
    PF("a_mat","Material A",a_mat,NULL), PF("a_pos","Position A",a_pos,NULL),
    PF("a_tone","Tone A",a_tone,NULL), PI_("a_tune","Tune A",-24,24,a_tune),
    PF("a_tension","Tension A",a_tension,NULL),

    PE("b_model","Object B",MODEL_NAMES,N_MODELS,b_model),
    PF("b_struct","Structure B",b_struct,NULL), PF("b_decay","Decay B",b_decay,NULL),
    PF("b_mat","Material B",b_mat,NULL), PF("b_pos","Position B",b_pos,NULL),
    PF("b_tone","Tone B",b_tone,NULL), PI_("b_tune","Tune B",-24,24,b_tune),
    PF("b_tension","Tension B",b_tension,NULL),

    PF("couple","Couple",couple,NULL), PF("balance","Balance",balance,NULL),
    PF("glide","Glide",glide,NULL), PF("spread","Spread",spread,NULL),
    PF("amp_attack","Attack",amp_attack,"{\"group\":\"amp\",\"role\":\"attack\",\"kind\":\"envelope\"}"),
    PF("amp_release","Release",amp_release,"{\"group\":\"amp\",\"role\":\"release\"}"),
    PF("comp","Comp",comp,NULL), PF("level","Level",level,"{\"kind\":\"fader\"}"),

    PF("exc_mix","Exc Mix",exc_mix,NULL), PF("exc_crackle","Crackle",exc_crackle,NULL),
    PF("exc_color","Color",exc_color,"{\"group\":\"excf\",\"role\":\"cutoff\",\"kind\":\"filter\"}"),
    PF("exc_reso","Exc Reso",exc_reso,"{\"group\":\"excf\",\"role\":\"resonance\"}"),
    PF("exc_attack","Exc Atk",exc_attack,"{\"group\":\"burst\",\"role\":\"attack\",\"kind\":\"envelope\"}"),
    PF("exc_decay","Exc Dec",exc_decay,"{\"group\":\"burst\",\"role\":\"decay\"}"),
    PF("vel_level","Vel Level",vel_level,"false"), PF("vel_color","Vel Color",vel_color,NULL),

    PF("rev_mix","Reverb",rev_mix,NULL), PF("rev_size","Rev Size",rev_size,NULL),
    PF("rev_damp","Rev Damp",rev_damp,NULL), PF("filter","Filter",filter,NULL),
    PF("dist_amt","Distort",dist_amt,NULL), PF("dist_tone","Dist Tone",dist_tone,NULL),
    PE("dist_type","Dist Type",DIST_NAMES,N_DIST,dist_type), PF("lim_ceil","Ceiling",lim_ceil,NULL),

    PE("at_preset","AT Preset",AT_PRESET_NAMES,N_AT_PRESET,at_preset),
    PF("at_bright","AT Bright",at_bright,NULL), PF("at_bow","AT Bow",at_bow,NULL),
    PF("at_cutoff","AT Filter",at_cutoff,NULL), PF("at_vib","AT Vib",at_vib,NULL),
    PF("at_bend","AT Bend",at_bend,NULL), PF("at_vrate","AT Vib Rate",at_vrate,NULL),
    PF("at_curve","AT Curve",at_curve,NULL),
};
static const int N_PDESC = (int)(sizeof(PDESC) / sizeof(PDESC[0]));

/* ── Simple stereo Schroeder reverb ──────────────────────────────────────────── */

#define NCOMB 4
#define NAP   2
static const int COMB_LEN[NCOMB] = { 1557, 1617, 1491, 1422 };
static const int AP_LEN[NAP]     = { 225, 556 };

typedef struct {
    float comb[NCOMB][1700];
    int   ci[NCOMB];
    float clp[NCOMB];
    float ap[NAP][600];
    int   ai[NAP];
} reverb_ch_t;

static float reverb_ch(reverb_ch_t *r, float x, float fb, float damp) {
    float acc = 0.0f;
    for (int c = 0; c < NCOMB; c++) {
        int L = COMB_LEN[c];
        float y = r->comb[c][r->ci[c]];
        r->clp[c] = y * (1.0f - damp) + r->clp[c] * damp + 1e-20f;   /* denormal guard */
        r->comb[c][r->ci[c]] = x + r->clp[c] * fb;
        r->ci[c]++; if (r->ci[c] >= L) r->ci[c] = 0;
        acc += y;
    }
    acc *= 0.25f;
    for (int a = 0; a < NAP; a++) {
        int L = AP_LEN[a];
        float bufv = r->ap[a][r->ai[a]];
        float y = -acc + bufv;
        r->ap[a][r->ai[a]] = acc + bufv * 0.5f;
        r->ai[a]++; if (r->ai[a] >= L) r->ai[a] = 0;
        acc = y;
    }
    return acc;
}

/* ── Instance ────────────────────────────────────────────────────────────────── */

/* Reference makeup: a single String/Wood note at the shared Filliformes level
 * (single-note peak ~0.21, scripts/test_levels.c). The random-sound gain below
 * is fitted against it. The Init preset carries its own value (it is dry). */
#define REF_MAKEUP 6.37f
/* Random sounds: makeup = Init's x RND_LEVEL x (1 - RND_COUPLE_DUCK x couple),
 * fitted over 300 random sounds by scripts/test_presets.c. */
#define RND_LEVEL       1.10f
#define RND_COUPLE_DUCK 0.28f

typedef struct {
    params_t p;
    params_t sm;                    /* 20 ms-smoothed shadow of p (analog-style) */
    voice_t  v[MAX_VOICES];
    int      current_page;
    float    makeup;
    reverb_ch_t rvL, rvR;
    float    rev_send_lp;
    svf_t    fltL, fltR;            /* master Filter (LP) */
    /* Distortion: DC blockers, tone LP, auto-gain, crusher hold. */
    dcblk_t  ddcL, ddcR;
    float    dlpL, dlpR;
    float    dist_gain, dist_dry_e, dist_wet_e;
    int      crush_cnt; float crushL, crushR;
    float    comp_env;
    float    limL[LIM_LA], limR[LIM_LA]; int lim_pos; float lim_gain;
    float    poly_gain;             /* n_eff^-0.35, smoothed (see render_block) */
    /* Presets + randomizers: the change is applied at the silent bottom of a
     * fade (out ~18 ms, hold ~22 ms, in ~70 ms) so it never clicks. */
    int      preset_idx, pending_preset, pending_rnd, rnd_phase, rnd_hold;
    float    rnd_gain;
    uint32_t rng, frame_count;
    float    bend_n, bend_sm;      /* pitch bend wheel: target (-1..1), smoothed (st) */
    /* Hidden metering (offline level calibration): pre-clamp peak/RMS. */
    double   meter_sumsq; float meter_peak; long meter_cnt;
} zikzik_t;

static const pdesc_t *find_pdesc(const char *key) {
    for (int i = 0; i < N_PDESC; i++)
        if (strcmp(PDESC[i].key, key) == 0) return &PDESC[i];
    return NULL;
}
static inline float *pf_ptr(params_t *p, const pdesc_t *d) { return (float *)((char *)p + d->off); }
static inline int   *pi_ptr(params_t *p, const pdesc_t *d) { return (int *)((char *)p + d->off); }

/* Aftertouch preset -> the seven at_* depth params. */
static void apply_at_preset(zikzik_t *inst, int idx) {
    idx = (idx < 0) ? 0 : (idx >= N_AT_PRESET ? N_AT_PRESET - 1 : idx);
    const float *a = AT_PRESETS[idx];
    inst->p.at_bright=a[0]; inst->p.at_bow=a[1]; inst->p.at_cutoff=a[2];
    inst->p.at_vib=a[3]; inst->p.at_bend=a[4]; inst->p.at_vrate=a[5]; inst->p.at_curve=a[6];
    inst->p.at_preset = idx;
}

/* Init: a neutral starting point — twin plain wooden strings, no coupling, a
 * touch of room, no distortion. */
static void apply_init(zikzik_t *inst) {
    params_t *p = &inst->p;
    p->a_model = MODEL_STRING; p->a_struct = 0.2f; p->a_decay = 0.8f; p->a_mat = 0.4f;
    p->a_pos = 0.3f; p->a_tone = 0.6f; p->a_tune = 0; p->a_tension = 0.0f;
    p->b_model = MODEL_STRING; p->b_struct = 0.2f; p->b_decay = 0.8f; p->b_mat = 0.4f;
    p->b_pos = 0.3f; p->b_tone = 0.6f; p->b_tune = 0; p->b_tension = 0.0f;
    p->couple = 0.0f; p->balance = 0.5f; p->glide = 0.0f; p->spread = 0.3f;
    p->amp_attack = 0.01f; p->amp_release = 0.4f; p->comp = 0.0f; p->level = 0.6f;
    p->exc_mix = 0.5f; p->exc_crackle = 0.0f; p->exc_color = 0.5f; p->exc_reso = 0.3f;
    p->exc_attack = 0.01f; p->exc_decay = 0.25f; p->vel_level = 0.5f; p->vel_color = 0.3f;
    p->rev_mix = 0.15f; p->rev_size = 0.55f; p->rev_damp = 0.4f; p->filter = 1.0f;
    p->dist_amt = 0.0f; p->dist_tone = 0.5f; p->dist_type = 0;
    /* Hearing safety: low default ceiling (~-3.5 dB); raise it for more level. */
    p->lim_ceil = 0.35f;
    apply_at_preset(inst, 6);   /* Expressive */
}

/* ── Presets ─────────────────────────────────────────────────────────────────── */

/* Each preset = Init + a list of overrides (the same key=value form as the
 * state blob, enums by name) + a makeup gain baked by scripts/test_presets.c
 * (single-note level matched to Init). Presets never touch the output
 * Ceiling, so the user's hearing-safety setting survives. Index 0 = Init. */
typedef struct { const char *name; float makeup; const char *patch; } preset_t;
#define N_PRESETS 31
static const preset_t PRESETS[N_PRESETS] = {
    { "Init", 7.07f, "rev_mix=0;spread=0" },   /* bare: no room, centred */
    { "Rubble", 1.670f,
      "a_model=Block;a_mat=0.6;a_struct=0.7;a_decay=0.45;b_model=Block;b_mat=0.55;b_struct=0.3;b_tune=-5;"
      "b_decay=0.4;couple=0.4;exc_mix=0.2;exc_crackle=0.35;exc_decay=0.3;dist_amt=0.6;dist_type=Fuzz;"
      "dist_tone=0.4;filter=0.75;rev_mix=0.2" },
    { "PlasticPipes", 6.103f,
      "a_model=Tube;a_struct=0.1;a_mat=0.2;a_decay=0.6;b_model=Tube;b_struct=0.9;b_mat=0.25;b_tune=12;"
      "balance=0.35;exc_mix=0.7;exc_decay=0.15;exc_color=0.55;rev_mix=0.25" },
    { "Marimba", 16.270f,
      "a_model=Bar;a_struct=1.0;a_mat=0.4;a_pos=0.9;a_decay=0.55;b_model=Bar;b_struct=1.0;b_mat=0.42;"
      "b_pos=0.7;b_decay=0.5;exc_mix=0.85;exc_color=0.45;exc_decay=0.12;rev_mix=0.2;amp_release=0.5" },
    { "Vibes", 23.598f,
      "a_model=Bar;a_struct=1.0;a_mat=1.0;a_decay=0.75;a_pos=0.85;b_model=Bar;b_struct=1.0;b_mat=0.95;"
      "b_decay=0.7;exc_mix=0.9;exc_color=0.5;exc_decay=0.1;rev_mix=0.3;amp_release=0.65;at_preset=Vibrato" },
    { "SingingBowl", 11.470f,
      "a_model=Bowl;a_struct=0.5;a_mat=1.0;a_decay=0.9;a_pos=0.3;b_model=Bowl;b_struct=0.3;b_mat=0.9;"
      "b_tune=12;b_decay=0.85;balance=0.3;exc_mix=0.8;exc_color=0.4;rev_mix=0.35;rev_size=0.7;"
      "amp_release=0.75;at_preset=Bow" },
    { "GlassDrum", 6.849f,
      "a_model=Membrane;a_mat=0.8;a_decay=0.8;a_struct=0.3;b_model=Membrane;b_mat=0.85;b_struct=0.6;"
      "b_tune=7;exc_mix=0.6;exc_decay=0.2;rev_mix=0.4;rev_size=0.7" },
    { "RubberBand", 8.931f,
      "a_model=String;a_mat=0.0;a_tension=0.6;a_decay=0.7;b_model=String;b_mat=0.05;b_tension=0.5;"
      "b_tune=-12;exc_mix=0.7;exc_decay=0.2;rev_mix=0.1" },
    { "WoodBlocks", 8.764f,
      "a_model=Block;a_mat=0.4;a_struct=0.2;a_decay=0.4;b_model=Block;b_mat=0.45;b_struct=0.6;b_tune=7;"
      "exc_mix=0.85;exc_color=0.6;exc_decay=0.08;rev_mix=0.15" },
    { "StoneHarp", 8.620f,
      "a_model=String;a_mat=0.6;a_decay=0.85;b_model=Block;b_mat=0.6;couple=0.3;balance=0.35;"
      "exc_mix=0.5;rev_mix=0.3" },
    { "BottleTree", 7.918f,
      "a_model=Tube;a_struct=0.0;a_mat=0.8;a_decay=0.75;b_model=Tube;b_struct=0.0;b_mat=0.85;b_tune=5;"
      "exc_mix=0.3;exc_color=0.35;exc_decay=0.6;rev_mix=0.35;at_preset=Bow" },
    { "TinRoof", 9.043f,
      "a_model=Plate;a_mat=1.0;a_struct=0.7;a_decay=0.6;b_model=Plate;b_mat=0.95;b_struct=0.4;b_tune=-7;"
      "exc_mix=0.1;exc_crackle=0.6;exc_decay=0.3;rev_mix=0.3" },
    { "Gong", 6.114f,
      "a_model=Plate;a_mat=1.0;a_struct=0.2;a_decay=0.95;a_tune=-12;b_model=Bowl;b_mat=1.0;b_struct=0.6;"
      "b_tune=-12;couple=0.25;exc_mix=0.6;exc_color=0.35;exc_decay=0.35;rev_mix=0.4;rev_size=0.8;"
      "amp_release=0.8" },
    { "Wreckage", 1.292f,
      "a_model=Plate;a_mat=0.9;a_struct=0.9;b_model=Block;b_mat=0.65;b_tune=-11;couple=0.5;exc_mix=0.15;"
      "exc_crackle=0.4;dist_amt=0.75;dist_type=Fold;dist_tone=0.45;filter=0.7;rev_mix=0.3;rev_size=0.8" },
    { "Crusher", 3.864f,
      "a_model=Block;a_mat=1.0;b_model=Beam;b_mat=0.9;b_struct=0.7;couple=0.35;dist_amt=0.65;"
      "dist_type=Crush;dist_tone=0.5;filter=0.8;exc_mix=0.4" },
    { "Scrape", 5.223f,
      "a_model=String;a_mat=0.95;a_struct=0.6;b_model=Plate;b_mat=0.9;couple=0.3;exc_mix=0.0;"
      "exc_attack=0.6;exc_decay=0.85;exc_color=0.4;exc_crackle=0.25;amp_attack=0.4;amp_release=0.6;"
      "rev_mix=0.35;at_preset=Cello" },
    { "Kalimba", 5.457f,
      "a_model=Beam;a_struct=0.5;a_mat=0.95;a_decay=0.6;b_model=Bar;b_struct=0.0;b_mat=0.4;b_tune=12;"
      "balance=0.3;exc_mix=0.9;exc_decay=0.08;rev_mix=0.2" },
    { "Thumpbox", 1.203f,
      "a_model=Membrane;a_mat=0.0;a_tune=-12;a_decay=0.6;b_model=Block;b_mat=0.2;b_tune=-12;exc_mix=0.9;"
      "exc_color=0.3;exc_decay=0.1;dist_amt=0.3;dist_type=Drive;rev_mix=0.1" },
    { "GlassHarmonica", 7.495f,
      "a_model=Bowl;a_mat=0.8;a_struct=0.2;a_decay=0.9;b_model=Bowl;b_mat=0.8;b_struct=0.4;b_tune=12;"
      "exc_mix=0.0;exc_attack=0.5;exc_decay=0.8;exc_color=0.35;amp_attack=0.5;amp_release=0.7;"
      "rev_mix=0.45;at_preset=Bow" },
    { "Didgeridoo", 15.279f,
      "a_model=Tube;a_struct=0.0;a_mat=0.35;a_tune=-24;a_decay=0.7;b_model=Tube;b_struct=0.2;b_mat=0.3;"
      "b_tune=-12;couple=0.2;exc_mix=0.1;exc_decay=0.9;exc_attack=0.3;exc_color=0.35;amp_attack=0.3;"
      "at_preset=Swell" },
    { "BrokenToy", 5.357f,
      "a_model=Bar;a_mat=0.2;a_struct=0.5;b_model=Beam;b_mat=0.3;b_tune=13;exc_mix=0.8;exc_decay=0.1;"
      "dist_amt=0.45;dist_type=Crush;dist_tone=0.6;rev_mix=0.2" },
    { "DarkMatter", 1.258f,
      "a_model=Membrane;a_mat=0.95;a_tune=-24;a_decay=0.85;b_model=Plate;b_mat=0.75;b_tune=-17;couple=0.45;"
      "exc_mix=0.3;exc_color=0.3;dist_amt=0.55;dist_type=Fuzz;dist_tone=0.3;filter=0.6;rev_mix=0.5;"
      "rev_size=0.9;amp_release=0.85" },
    { "Chimes", 9.288f,
      "a_model=Beam;a_struct=0.85;a_mat=1.0;a_decay=0.85;b_model=Tube;b_struct=1.0;b_mat=1.0;b_tune=12;"
      "balance=0.35;exc_mix=0.8;exc_color=0.6;exc_decay=0.08;rev_mix=0.35;amp_release=0.75" },
    { "Bamboo", 9.778f,
      "a_model=Tube;a_struct=1.0;a_mat=0.45;a_decay=0.45;b_model=Tube;b_struct=0.8;b_mat=0.4;b_tune=7;"
      "exc_mix=0.85;exc_decay=0.1;exc_color=0.6;rev_mix=0.2" },
    { "Cellar", 4.043f,
      "a_model=Block;a_mat=0.6;a_struct=0.5;a_tune=-12;b_model=Membrane;b_mat=0.6;b_tune=-12;couple=0.2;"
      "exc_mix=0.5;exc_decay=0.2;rev_mix=0.55;rev_size=0.75;rev_damp=0.75;filter=0.7" },
    { "Bell", 18.330f,
      "a_model=Bowl;a_struct=0.8;a_mat=1.0;a_decay=0.8;a_pos=0.6;b_model=Plate;b_mat=1.0;b_struct=0.1;"
      "b_tune=12;balance=0.3;exc_mix=0.85;exc_color=0.55;exc_decay=0.1;rev_mix=0.35;amp_release=0.8" },
    { "Feedback", 1.849f,
      "a_model=String;a_mat=0.7;a_decay=0.9;b_model=Tube;b_mat=0.8;b_tune=12;couple=0.55;exc_mix=0.4;"
      "dist_amt=0.4;dist_type=Drive;rev_mix=0.3;at_preset=Wild" },
    { "Hollow", 3.775f,
      "a_model=Tube;a_struct=0.3;a_mat=0.5;a_decay=0.85;b_model=Membrane;b_mat=0.5;b_tune=7;couple=0.25;"
      "exc_mix=0.0;exc_attack=0.55;exc_decay=0.8;exc_color=0.3;amp_attack=0.55;amp_release=0.75;"
      "rev_mix=0.45;at_preset=Swell" },
    { "Junkyard", 1.682f,
      "a_model=Plate;a_mat=0.65;a_struct=1.0;b_model=Block;b_mat=0.9;b_struct=1.0;b_tune=6;couple=0.45;"
      "exc_mix=0.2;exc_crackle=0.5;exc_decay=0.25;dist_amt=0.5;dist_type=Fuzz;rev_mix=0.25" },
    { "Koto", 11.381f,
      "a_model=String;a_struct=0.35;a_mat=0.45;a_decay=0.75;a_pos=0.15;a_tension=0.25;b_model=Bar;"
      "b_mat=0.4;b_struct=0.0;b_tune=12;balance=0.25;exc_mix=0.75;exc_decay=0.08;rev_mix=0.2" },
    { "Abyss", 2.038f,
      "a_model=Bowl;a_mat=0.6;a_struct=1.0;a_tune=-24;a_decay=0.9;b_model=Tube;b_mat=0.6;b_struct=0.0;"
      "b_tune=-19;couple=0.4;exc_mix=0.2;exc_decay=0.6;dist_amt=0.6;dist_type=Fold;dist_tone=0.3;"
      "filter=0.55;rev_mix=0.55;rev_size=0.95;amp_release=0.9" },
};

static void set_param(void *instance, const char *key, const char *val);

/* Apply a "key=value;key=value" list (newlines also accepted) through
 * set_param, so presets, the state blob and the host share one parser.
 * No allocation: this runs on the audio thread. */
static void apply_kv_list(zikzik_t *inst, const char *pp) {
    while (*pp) {
        const char *eol = pp;
        while (*eol && *eol != '\n' && *eol != ';') eol++;
        const char *eq = (const char *)memchr(pp, '=', eol - pp);
        if (eq && eq > pp) {
            char k[48], v[64];
            int kl = (int)(eq - pp), vl = (int)(eol - eq - 1);
            if (kl > 0 && kl < (int)sizeof(k) && vl >= 0 && vl < (int)sizeof(v)) {
                memcpy(k, pp, kl); k[kl] = 0; memcpy(v, eq + 1, vl); v[vl] = 0;
                /* Never recurse into state, never fire a randomizer from text. */
                if (strcmp(k, "state") != 0 && strncmp(k, "rnd_", 4) != 0) set_param(inst, k, v);
            }
        }
        if (!*eol) break;
        pp = eol + 1;
    }
}

static void apply_preset(zikzik_t *inst, int idx) {
    idx = (idx < 0) ? 0 : (idx >= N_PRESETS ? N_PRESETS - 1 : idx);
    float ceil_keep = inst->p.lim_ceil;
    apply_init(inst);
    apply_kv_list(inst, PRESETS[idx].patch);
    inst->p.lim_ceil = ceil_keep;
    inst->makeup = PRESETS[idx].makeup;
    inst->preset_idx = idx;
}

/* ── Randomizers ─────────────────────────────────────────────────────────────── */
/* Tuned to stay usable: decay never dead, tone never piercing, B tuned around
 * A (at most an octave up, mostly at or below), coupling below
 * self-oscillation. They never touch the Ceiling, Level or Aftertouch. */

static void rnd_object(zikzik_t *inst, int isB) {
    uint32_t *r = &inst->rng;
    int mdl = (int)(randf(r) * N_MODELS); if (mdl >= N_MODELS) mdl = N_MODELS - 1;
    float mat = randf(r);
    if (!isB) { inst->p.a_model = mdl; inst->p.a_mat = mat; }
    else      { inst->p.b_model = mdl; inst->p.b_mat = mat; }
}
static void rnd_reso(zikzik_t *inst, int isB) {
    uint32_t *r = &inst->rng;
    rnd_object(inst, isB);
    int mdl = isB ? inst->p.b_model : inst->p.a_model;
    /* Beam and Plate partials climb ~n^2 and scream fast; a very stiff string
     * turns bell-like and hot. Keep those structures soft. */
    float str = (mdl == MODEL_BEAM || mdl == MODEL_PLATE || mdl == MODEL_STRING)
              ? randf(r) * randf(r) * 0.6f : randf(r);
    float dec  = 0.45f + 0.40f * randf(r);
    float pos  = (mdl == MODEL_STRING) ? 0.12f + 0.33f * randf(r)   /* high pos combs to silence */
                                       : 0.10f + 0.80f * randf(r);
    float tone = (mdl == MODEL_STRING) ? 0.25f + 0.30f * randf(r) : 0.30f + 0.30f * randf(r);
    static const int TUNE_A[6] = { 0, 0, 0, 0, -12, -12 };
    static const int TUNE_B[8] = { 0, 0, -12, -7, -5, 5, 7, 12 };
    int tune = isB ? TUNE_B[(int)(randf(r) * 7.999f)] : TUNE_A[(int)(randf(r) * 5.999f)];
    float tens = (mdl == MODEL_STRING) ? randf(r) * 0.35f : 0.0f;
    if (!isB) { inst->p.a_struct=str; inst->p.a_decay=dec; inst->p.a_pos=pos; inst->p.a_tone=tone;
                inst->p.a_tune=tune; inst->p.a_tension=tens; }
    else      { inst->p.b_struct=str; inst->p.b_decay=dec; inst->p.b_pos=pos; inst->p.b_tone=tone;
                inst->p.b_tune=tune; inst->p.b_tension=tens; }
}
static void rnd_exciter(zikzik_t *inst) {
    uint32_t *r = &inst->rng;
    inst->p.exc_mix     = 0.15f + 0.70f * randf(r);
    inst->p.exc_crackle = randf(r) * randf(r) * 0.4f;
    inst->p.exc_color   = 0.32f + 0.38f * randf(r);          /* bright noise = screech fuel */
    inst->p.exc_reso    = randf(r) * 0.35f;                  /* a resonant strike whistles */
    inst->p.exc_attack  = randf(r) * randf(r) * 0.3f;
    inst->p.exc_decay   = 0.10f + 0.70f * randf(r);
    inst->p.vel_level   = randf(r) * 0.6f; inst->p.vel_color = randf(r) * 0.6f;
}
static void rnd_voice(zikzik_t *inst) {
    uint32_t *r = &inst->rng;
    inst->p.couple  = randf(r) * 0.45f;                      /* below self-oscillation */
    inst->p.balance = 0.25f + 0.50f * randf(r);
    inst->p.glide   = (randf(r) < 0.15f) ? 0.2f + 0.3f * randf(r) : 0.0f;
    inst->p.spread  = 0.10f + 0.70f * randf(r);
    inst->p.amp_attack  = (randf(r) < 0.2f) ? 0.3f + 0.3f * randf(r) : randf(r) * 0.1f;
    inst->p.amp_release = 0.25f + 0.50f * randf(r);
    inst->p.comp    = randf(r) * 0.25f;                      /* its make-up gain adds level */
}
static void rnd_fx(zikzik_t *inst) {
    uint32_t *r = &inst->rng;
    inst->p.rev_mix  = randf(r) * randf(r) * 0.6f;
    inst->p.rev_size = 0.30f + 0.55f * randf(r);
    inst->p.rev_damp = 0.35f + 0.45f * randf(r);             /* bright tails = screech */
    inst->p.filter   = 0.60f + 0.40f * randf(r);
    if (randf(r) < 0.45f) inst->p.dist_amt = 0.0f;
    else {
        inst->p.dist_amt  = 0.15f + 0.50f * randf(r);
        inst->p.dist_type = (int)(randf(r) * 3.999f);
        inst->p.dist_tone = 0.25f + 0.35f * randf(r);
    }
}
/* Random sounds have no baked level: use Init's, pulled down as coupling
 * rises (coupling feeds both resonators). Fitted by scripts/test_presets.c. */
static void generic_makeup(zikzik_t *inst) {
    inst->makeup = REF_MAKEUP * RND_LEVEL * (1.0f - RND_COUPLE_DUCK * inst->p.couple);
}

enum { RND_NONE, RND_SOUND, RND_A, RND_B, RND_OBJ, RND_EXC, RND_VOICE, RND_FX };
static const char *RND_KEYS[8] = { "", "rnd_sound", "rnd_a", "rnd_b", "rnd_obj", "rnd_exc", "rnd_voice", "rnd_fx" };

static void do_rnd(zikzik_t *inst, int which) {
    inst->rng ^= inst->frame_count * 2654435761u;   /* a different sequence every session */
    if (!inst->rng) inst->rng = 0xC0FFEEu;
    switch (which) {
        case RND_SOUND: rnd_reso(inst, 0); rnd_reso(inst, 1); rnd_exciter(inst); rnd_voice(inst); break;
        case RND_A:     rnd_reso(inst, 0); break;
        case RND_B:     rnd_reso(inst, 1); break;
        case RND_OBJ:   rnd_object(inst, 0); rnd_object(inst, 1); break;
        case RND_EXC:   rnd_exciter(inst); break;
        case RND_VOICE: rnd_voice(inst); break;
        case RND_FX:    rnd_fx(inst); break;
        default: return;
    }
    if (which != RND_FX) generic_makeup(inst);   /* the FX path is level-matched already */
}

/* Clear each voice's coupling feedback + DC blockers so newly tuned
 * resonators don't get a kick from the old loop state. */
static void reset_voice_coupling(zikzik_t *inst) {
    for (int i = 0; i < MAX_VOICES; i++) {
        voice_t *v = &inst->v[i];
        v->prevA = v->prevB = 0.0f;
        v->dcA.x1 = v->dcA.y1 = 0.0f; v->dcB.x1 = v->dcB.y1 = 0.0f;
    }
}

/* Ignore re-fires while a fade is running (one change per ~110 ms). */
static void trigger_rnd(zikzik_t *inst, int which) {
    if (inst->rnd_phase != 0) return;
    inst->pending_rnd = which; inst->rnd_phase = 1;
}
/* Knob scrolling: show the new name now, apply at the silent point. Rapid
 * scrolling retargets the pending index; the latest one wins. */
static void trigger_preset(zikzik_t *inst, int idx) {
    idx = (idx < 0) ? 0 : (idx >= N_PRESETS ? N_PRESETS - 1 : idx);
    inst->preset_idx = idx;
    inst->pending_preset = idx;
    if (inst->rnd_phase == 0 || inst->rnd_phase == 2) inst->rnd_phase = 1;
}
static void apply_pending(zikzik_t *inst) {
    int had_preset = (inst->pending_preset >= 0);
    if (had_preset) { apply_preset(inst, inst->pending_preset); inst->pending_preset = -1; }
    int which = inst->pending_rnd;
    if (which) do_rnd(inst, which);
    if (had_preset || (which != RND_NONE && which != RND_EXC && which != RND_FX))
        reset_voice_coupling(inst);
    inst->pending_rnd = RND_NONE;
}

static void *create_instance(const char *module_dir, const char *json_defaults) {
    (void)module_dir; (void)json_defaults;
    zikzik_t *inst = (zikzik_t *)calloc(1, sizeof(zikzik_t));
    if (!inst) return NULL;
    apply_init(inst);
    inst->pending_preset = -1;
    inst->rnd_gain = 1.0f;
    inst->rng = 0xC0FFEEu;
    apply_preset(inst, 0);       /* Init */
    inst->sm = inst->p;          /* prime smoothed shadow (no startup glide) */
    inst->lim_gain = 1.0f;
    inst->poly_gain = 1.0f;
    inst->dist_gain = 1.0f;
    inst->current_page = 0;
    for (int i = 0; i < MAX_VOICES; i++) {
        voice_t *v = &inst->v[i];
        v->exc.rng = 0x1000u + (uint32_t)i * 2654435761u;
        v->bow_rng = 0x7F4A7C15u + (uint32_t)i * 40503u;
        v->A.model = -1; v->B.model = -1;
        reso_reset(&v->A); reso_reset(&v->B);
        v->pan_l = v->pan_r = 0.70710678f;
    }
    return inst;
}

static void destroy_instance(void *instance) { free(instance); }

/* ── MIDI ────────────────────────────────────────────────────────────────────── */

static void voice_start(zikzik_t *inst, voice_t *v, int note, float vel) {
    v->active = 1; v->held = 1;
    v->note = note; v->velocity = vel;
    v->freq_target = note_to_freq((float)note);
    v->freq = v->freq_target;
    v->amp_env = 0.0f; v->amp_stage = 0;
    v->prevA = v->prevB = 0.0f;
    v->pressure = 0.0f; v->pressure_sm = 0.0f; v->vib_phase = 0.0f;
    v->silent = 0;
    v->dcA.x1 = v->dcA.y1 = v->dcB.x1 = v->dcB.y1 = 0.0f;
    exciter_note_on(&v->exc);
    v->A.wg.snap = 1; v->B.wg.snap = 1;
    reso_reset(&v->A); reso_reset(&v->B);
    float sp = clampf(inst->p.spread, 0.0f, 1.0f);
    float pan = ((float)(note % 7) / 6.0f - 0.5f) * sp;   /* -0.5..0.5 */
    v->pan_l = cosf((pan * 0.5f + 0.5f) * (PI * 0.5f));
    v->pan_r = sinf((pan * 0.5f + 0.5f) * (PI * 0.5f));
}

static void on_midi(void *instance, const uint8_t *msg, int len, int source) {
    (void)source;
    zikzik_t *inst = (zikzik_t *)instance;
    if (len < 2) return;
    uint8_t status = msg[0] & 0xF0;
    if (status == 0xD0) {                 /* channel aftertouch (2 bytes) */
        float pr = msg[1] / 127.0f;
        for (int i = 0; i < MAX_VOICES; i++)
            if (inst->v[i].active && inst->v[i].held) inst->v[i].pressure = pr;
        return;
    }
    if (len < 3) return;
    if (status == 0xE0) {                 /* pitch bend wheel, ±2 semitones */
        inst->bend_n = (float)(((int)msg[2] << 7 | (int)msg[1]) - 8192) / 8192.0f;
        return;
    }
    int note = msg[1];
    int vel  = msg[2];
    if (status == 0x90 && vel > 0) {
        /* Free voice, else steal the quietest (released voices first). */
        int slot = -1;
        for (int i = 0; i < MAX_VOICES; i++) if (!inst->v[i].active) { slot = i; break; }
        if (slot < 0) {
            float best = 1e9f;
            for (int i = 0; i < MAX_VOICES; i++) {
                float score = inst->v[i].amp_env + (inst->v[i].held ? 10.0f : 0.0f);
                if (score < best) { best = score; slot = i; }
            }
        }
        voice_start(inst, &inst->v[slot], note, vel / 127.0f);
    } else if (status == 0x80 || (status == 0x90 && vel == 0)) {
        for (int i = 0; i < MAX_VOICES; i++)
            if (inst->v[i].active && inst->v[i].held && inst->v[i].note == note) {
                inst->v[i].held = 0;
                if (inst->v[i].amp_stage < 2) inst->v[i].amp_stage = 2;
            }
    } else if (status == 0xA0) {          /* polyphonic aftertouch (per note) */
        float pr = vel / 127.0f;
        for (int i = 0; i < MAX_VOICES; i++)
            if (inst->v[i].active && inst->v[i].held && inst->v[i].note == note)
                inst->v[i].pressure = pr;
    }
}

/* ── Parameter I/O ───────────────────────────────────────────────────────────── */

/* Enum: option name, else a numeric index; anything else is ignored. */
static int parse_enum_val(const pdesc_t *d, const char *val, int *out) {
    for (int i = 0; i < d->nopts; i++) if (strcmp(val, d->opts[i]) == 0) { *out = i; return 1; }
    char *end; long li = strtol(val, &end, 10);
    if (end == val) return 0;
    *out = (li < 0) ? 0 : (li >= d->nopts ? d->nopts - 1 : (int)li);
    return 1;
}

static void set_one(zikzik_t *inst, const pdesc_t *d, const char *val) {
    if (!IS_FIELD(d)) return;
    if (d->kind == 2) {
        int idx;
        if (!parse_enum_val(d, val, &idx)) return;
        if (strcmp(d->key, "at_preset") == 0) apply_at_preset(inst, idx);
        else *pi_ptr(&inst->p, d) = idx;
    } else if (d->kind == 1) {
        *pi_ptr(&inst->p, d) = (int)clampf((float)atoi(val), d->mn, d->mx);
    } else {
        *pf_ptr(&inst->p, d) = clampf((float)atof(val), d->mn, d->mx);
    }
}

static int page_of_level(const char *val) {
    if (strcmp(val, "Zikzik") == 0 || strcmp(val, "ResonA") == 0 || strcmp(val, "Reson A") == 0) return 0;
    for (int i = 0; i < N_PAGES; i++) if (strcmp(val, PAGE_LEVEL[i]) == 0) return i;
    return -1;
}

static void set_param(void *instance, const char *key, const char *val) {
    zikzik_t *inst = (zikzik_t *)instance;
    if (!inst || !key || !val) return;

    if (strcmp(key, "_level") == 0 || strcmp(key, "current_level") == 0) {
        int pg = page_of_level(val);
        if (pg >= 0) inst->current_page = pg;
        return;
    }

    /* Knob overlay: knob_N_adjust (page-aware, relative). */
    if (strncmp(key, "knob_", 5) == 0 && strstr(key, "_adjust")) {
        int idx = atoi(key + 5) - 1;
        if (idx < 0 || idx >= 8) return;
        const pdesc_t *d = find_pdesc(PAGE_KEYS[inst->current_page][idx]);
        if (!d) return;
        int delta = atoi(val);
        if (d->kind == 3) { trigger_preset(inst, inst->preset_idx + delta); return; }
        if (d->kind == 4) {
            for (int w = 1; w < 8; w++)
                if (delta != 0 && strcmp(d->key, RND_KEYS[w]) == 0) trigger_rnd(inst, w);
            return;
        }
        if (d->kind == 2 && strcmp(d->key, "at_preset") == 0) {
            apply_at_preset(inst, inst->p.at_preset + delta);
        } else if (d->kind != 0) {
            int *iv = pi_ptr(&inst->p, d);
            *iv = (int)clampf((float)(*iv + delta), d->mn, d->mx);
        } else {
            float *fv = pf_ptr(&inst->p, d);
            *fv = clampf(*fv + (float)delta * d->step, d->mn, d->mx);
        }
        return;
    }

    /* Hidden calibration hook: override the makeup gain. */
    if (strcmp(key, "__makeup") == 0) { inst->makeup = (float)atof(val); return; }

    /* State restore: newline-separated key=value, preset first (see get_param). */
    if (strcmp(key, "state") == 0) { apply_kv_list(inst, val); return; }

    /* Preset by key (menu edit / host restore). Applied IMMEDIATELY: a
     * deferred apply would fire after the host has restored the individual
     * params and stomp a saved sound back to the factory preset (Fizzik's
     * 0.1.1 bug). Re-selecting the current preset is a no-op for the same
     * reason: the host echoes the saved name after "state" has set it. */
    if (strcmp(key, "preset") == 0) {
        int idx = -1;
        for (int i = 0; i < N_PRESETS; i++) if (strcmp(val, PRESETS[i].name) == 0) { idx = i; break; }
        if (idx < 0) {
            char *end; long li = strtol(val, &end, 10);
            if (end == val) return;   /* neither a name nor an index */
            idx = (int)li;
        }
        idx = (idx < 0) ? 0 : (idx >= N_PRESETS ? N_PRESETS - 1 : idx);
        if (idx == inst->preset_idx) return;
        apply_preset(inst, idx);
        reset_voice_coupling(inst);
        if (inst->rnd_phase == 0 || inst->rnd_phase == 2) inst->rnd_phase = 1;   /* the fade masks the jump */
        return;
    }

    /* Fire-on buttons: the host sends "trigger" once per press. */
    if (strncmp(key, "rnd_", 4) == 0) {
        if (strcmp(val, "trigger") == 0 || atoi(val) != 0)
            for (int w = 1; w < 8; w++) if (strcmp(key, RND_KEYS[w]) == 0) trigger_rnd(inst, w);
        return;
    }

    const pdesc_t *d = find_pdesc(key);
    if (d) set_one(inst, d, val);
}

/* Bounded append into the caller's buffer; sets *ok = 0 on overflow. */
static void jcat(char *buf, int buf_len, int *n, int *ok, const char *fmt, const char *a, const char *b) {
    if (!*ok) return;
    int room = buf_len - *n;
    int w = (b) ? snprintf(buf + *n, room > 0 ? room : 0, fmt, a, b)
                : (a) ? snprintf(buf + *n, room > 0 ? room : 0, fmt, a)
                      : snprintf(buf + *n, room > 0 ? room : 0, "%s", fmt);
    if (w < 0 || w >= room) { *ok = 0; return; }
    *n += w;
}

static int emit_chain_params(char *buf, int buf_len) {
    int n = 0, ok = 1;
    char num[64];
    jcat(buf, buf_len, &n, &ok, "[", NULL, NULL);
    for (int i = 0; i < N_PDESC && ok; i++) {
        const pdesc_t *d = &PDESC[i];
        jcat(buf, buf_len, &n, &ok, i ? ",{\"key\":\"%s\",\"name\":\"%s\"" : "{\"key\":\"%s\",\"name\":\"%s\"", d->key, d->name);
        if (d->kind == 3) {
            jcat(buf, buf_len, &n, &ok, ",\"type\":\"enum\",\"options\":[", NULL, NULL);
            for (int o = 0; o < N_PRESETS; o++)
                jcat(buf, buf_len, &n, &ok, o ? ",\"%s\"" : "\"%s\"", PRESETS[o].name, NULL);
            jcat(buf, buf_len, &n, &ok, "]", NULL, NULL);
        } else if (d->kind == 4) {
            jcat(buf, buf_len, &n, &ok, ",\"type\":\"enum\",\"options\":[\"idle\",\"trigger\"],\"access\":\"write\"", NULL, NULL);
        } else if (d->kind == 2) {
            jcat(buf, buf_len, &n, &ok, ",\"type\":\"enum\",\"options\":[", NULL, NULL);
            for (int o = 0; o < d->nopts; o++)
                jcat(buf, buf_len, &n, &ok, o ? ",\"%s\"" : "\"%s\"", d->opts[o], NULL);
            jcat(buf, buf_len, &n, &ok, "]", NULL, NULL);
        } else if (d->kind == 1) {
            snprintf(num, sizeof(num), ",\"type\":\"int\",\"min\":%d,\"max\":%d,\"step\":1", (int)d->mn, (int)d->mx);
            jcat(buf, buf_len, &n, &ok, num, NULL, NULL);
        } else {
            jcat(buf, buf_len, &n, &ok, ",\"type\":\"float\",\"min\":0,\"max\":1,\"step\":0.01", NULL, NULL);
        }
        if (d->viz) jcat(buf, buf_len, &n, &ok, ",\"viz\":%s", d->viz, NULL);
        jcat(buf, buf_len, &n, &ok, "}", NULL, NULL);
    }
    jcat(buf, buf_len, &n, &ok, "]", NULL, NULL);
    return ok ? n : -1;
}

static int emit_ui_hierarchy(char *buf, int buf_len) {
    int n = 0, ok = 1;
    jcat(buf, buf_len, &n, &ok, "{\"modes\":null,\"levels\":{", NULL, NULL);
    for (int pg = 0; pg < N_PAGES && ok; pg++) {
        jcat(buf, buf_len, &n, &ok, pg ? ",\"%s\":{\"name\":\"%s\",\"knobs\":[" : "\"%s\":{\"name\":\"%s\",\"knobs\":[",
             PAGE_LEVEL[pg], PAGE_LABEL[pg]);
        for (int k = 0; k < 8; k++) jcat(buf, buf_len, &n, &ok, k ? ",\"%s\"" : "\"%s\"", PAGE_KEYS[pg][k], NULL);
        jcat(buf, buf_len, &n, &ok, "],\"params\":[", NULL, NULL);
        for (int k = 0; k < 8; k++) jcat(buf, buf_len, &n, &ok, k ? ",\"%s\"" : "\"%s\"", PAGE_KEYS[pg][k], NULL);
        /* The root level also lists the other pages, in jog-wheel order. */
        if (pg == 0)
            for (int sub = 1; sub < N_PAGES; sub++)
                jcat(buf, buf_len, &n, &ok, ",{\"level\":\"%s\",\"label\":\"%s\"}", PAGE_LEVEL[sub], PAGE_LABEL[sub]);
        jcat(buf, buf_len, &n, &ok, "]}", NULL, NULL);
    }
    jcat(buf, buf_len, &n, &ok, "}}", NULL, NULL);
    return ok ? n : -1;
}

/* Raw value of one param, as get_param / state report it. */
static int value_of(zikzik_t *inst, const pdesc_t *d, char *buf, int buf_len, int enum_as_name) {
    if (d->kind == 3) return snprintf(buf, buf_len, "%s", PRESETS[inst->preset_idx].name);
    if (d->kind == 4) return snprintf(buf, buf_len, "0");   /* a trigger has no value */
    if (d->kind == 2) {
        int idx = *pi_ptr(&inst->p, d);
        if (idx < 0 || idx >= d->nopts) idx = 0;
        return enum_as_name ? snprintf(buf, buf_len, "%s", d->opts[idx]) : snprintf(buf, buf_len, "%d", idx);
    }
    if (d->kind == 1) return snprintf(buf, buf_len, "%d", *pi_ptr(&inst->p, d));
    return snprintf(buf, buf_len, "%.5f", (double)*pf_ptr(&inst->p, d));
}

static int get_param(void *instance, const char *key, char *buf, int buf_len) {
    zikzik_t *inst = (zikzik_t *)instance;
    if (!inst || !key || !buf || buf_len <= 0) return -1;

    if (strcmp(key, "name") == 0) return snprintf(buf, buf_len, "Zikzik");

    if (strcmp(key, "__meter") == 0) {   /* hidden: "peak rms", resets on read */
        double rms = inst->meter_cnt ? sqrt(inst->meter_sumsq / (double)inst->meter_cnt) : 0.0;
        int r = snprintf(buf, buf_len, "%.5f %.5f", inst->meter_peak, rms);
        inst->meter_peak = 0.0f; inst->meter_sumsq = 0.0; inst->meter_cnt = 0;
        return r;
    }

    if (strcmp(key, "chain_params") == 0) return emit_chain_params(buf, buf_len);
    if (strcmp(key, "ui_hierarchy") == 0) return emit_ui_hierarchy(buf, buf_len);

    if (strncmp(key, "knob_", 5) == 0 && (strstr(key, "_name") || strstr(key, "_value"))) {
        int idx = atoi(key + 5) - 1;
        if (idx < 0 || idx >= 8) return -1;
        const pdesc_t *d = find_pdesc(PAGE_KEYS[inst->current_page][idx]);
        if (!d) return -1;
        if (strstr(key, "_name")) return snprintf(buf, buf_len, "%s", d->name);
        if (d->kind >= 2) return value_of(inst, d, buf, buf_len, 1);
        if (strcmp(d->key, "a_tune") == 0 || strcmp(d->key, "b_tune") == 0)
            return snprintf(buf, buf_len, "%+d st", *pi_ptr(&inst->p, d));
        if (strcmp(d->key, "a_mat") == 0 || strcmp(d->key, "b_mat") == 0) {
            int mi = (int)(*pf_ptr(&inst->p, d) * (float)(N_MAT - 1) + 0.5f);
            return snprintf(buf, buf_len, "%s", MAT_NAMES[mi < 0 ? 0 : (mi >= N_MAT ? N_MAT - 1 : mi)]);
        }
        return snprintf(buf, buf_len, "%d%%", (int)(*pf_ptr(&inst->p, d) * 100.0f + 0.5f));
    }

    if (strcmp(key, "state") == 0) {
        /* Preset FIRST (restoring it resets everything to that preset, then
         * the saved fields overwrite), then the makeup gain (random sounds
         * carry their own), then every field. Triggers are not state. */
        int n = snprintf(buf, buf_len, "preset=%s\n__makeup=%.5f\n",
                         PRESETS[inst->preset_idx].name, (double)inst->makeup);
        if (n < 0 || n >= buf_len) return -1;
        for (int i = 0; i < N_PDESC; i++) {
            if (!IS_FIELD(&PDESC[i])) continue;
            char v[32];
            value_of(inst, &PDESC[i], v, sizeof(v), 0);
            int w = snprintf(buf + n, buf_len - n, "%s=%s\n", PDESC[i].key, v);
            if (w < 0 || w >= buf_len - n) return -1;   /* never truncate state */
            n += w;
        }
        return n;
    }

    const pdesc_t *d = find_pdesc(key);
    if (d) return value_of(inst, d, buf, buf_len, 1);
    return -1;
}

/* ── Audio ───────────────────────────────────────────────────────────────────── */

static inline float dist_shape(int type, float x, float g) {
    switch (type) {
        case 1: {                                   /* Fuzz: asymmetric hard clip */
            float y = x * g + 0.15f;
            return y > 0.9f ? 0.9f : (y < -0.55f ? -0.55f : y);
        }
        case 2: return sinf(x * g * 1.4f);          /* Fold: sine wavefolder */
        default: return ftanh(x * g);               /* Drive: soft saturation */
    }
}

static void render_block(void *instance, int16_t *out_lr, int frames) {
    zikzik_t *inst = (zikzik_t *)instance;
    params_t *p = &inst->p;   /* discrete params (objects, tunes, enums) read here */

    /* 20 ms smoothing of every continuous param; discrete ones copied. */
    const float scoef = 0.135f;
    for (int i = 0; i < N_PDESC; i++) {
        const pdesc_t *d = &PDESC[i];
        if (!IS_FIELD(d)) continue;
        if (d->kind != 0) *pi_ptr(&inst->sm, d) = *pi_ptr(&inst->p, d);
        else {
            float *sv = pf_ptr(&inst->sm, d);
            *sv += scoef * (*pf_ptr(&inst->p, d) - *sv);
        }
    }
    params_t *s = &inst->sm;
    inst->frame_count++;

    /* Voice. */
    /* Couple sets the coupling LOOP gain (normalized per voice by the two
     * resonators' peak gains below), so the knob means the same thing for
     * every object pair: 0..85% = interaction that always dies away (loop
     * gain up to 0.95), 85..100% = deliberately into self-oscillation (up to
     * 1.6, bounded by the loop's soft limiter). */
    float cpl_knob    = clampf(s->couple, 0.0f, 1.0f);
    float couple_loop = (cpl_knob <= 0.85f) ? 0.95f * cpl_knob / 0.85f
                                            : 0.95f + (cpl_knob - 0.85f) / 0.15f * 0.65f;
    float balance     = clampf(s->balance, 0.0f, 1.0f);
    float glide_ms    = map_exp(s->glide + 1e-4f, 1.0f, 500.0f) * (s->glide < 1e-3f ? 0.0f : 1.0f);
    float glide_coef  = (glide_ms > 0.5f) ? expf(-1.0f / (glide_ms * 0.001f * SR)) : 0.0f;
    float amp_atk_ms  = map_exp(s->amp_attack, 0.5f, 200.0f);
    float amp_rel_ms  = map_exp(s->amp_release, 20.0f, 3000.0f);
    float atk_inc     = 1.0f / (amp_atk_ms * 0.001f * SR);
    float rel_coef    = expf(-1.0f / (amp_rel_ms * 0.001f * SR));
    float level_gain  = s->level * s->level * 0.525f * inst->makeup;

    /* Exciter. */
    float exc_mix    = clampf(s->exc_mix, 0.0f, 1.0f);
    float exc_crk    = clampf(s->exc_crackle, 0.0f, 1.0f);
    float exc_atk_ms = map_exp(s->exc_attack, 0.2f, 40.0f);
    float exc_dec_ms = map_exp(s->exc_decay, 2.0f, 400.0f);
    /* Strike energy grows with the burst's length (~17 dB across the Exc Dec
     * range), which made the burst knobs a hidden volume control. Partially
     * compensate: a long scrape stays a little louder than a tap (exponent
     * 0.35 of the energy ratio), relative to Init's 0.2 ms / 7.5 ms burst. */
    float exc_len   = 0.5f * (exc_atk_ms + exc_dec_ms);
    float exc_level = clampf(powf(3.86f / exc_len, 0.35f), 0.3f, 2.5f);
    float exc_reso   = clampf(s->exc_reso, 0.0f, 1.0f);
    float vel_level  = clampf(s->vel_level, 0.0f, 1.0f);
    float vel_color  = clampf(s->vel_color, 0.0f, 1.0f);

    /* Aftertouch depths + peak pressure (drives the Filter). */
    float at_br=s->at_bright, at_bw=s->at_bow, at_ct=s->at_cutoff, at_vb=s->at_vib, at_bd=s->at_bend;
    float at_vhz=map_exp(s->at_vrate + 1e-4f, 3.0f, 9.0f), at_cv=s->at_curve;
    float maxpress = 0.0f;
    for (int vi = 0; vi < MAX_VOICES; vi++)
        if (inst->v[vi].active && inst->v[vi].pressure_sm > maxpress) maxpress = inst->v[vi].pressure_sm;

    /* Pitch bend wheel (block-rate, ~15 ms). */
    inst->bend_sm += 0.2f * (inst->bend_n * 2.0f - inst->bend_sm);

    /* Master Filter: 12 dB LP (Butterworth), cutoff 80 Hz .. 19.5 kHz. */
    float flt_fc = map_exp(clampf(s->filter + at_ct * maxpress, 0.0f, 1.0f), 80.0f, 19500.0f);
    float flt_g  = tanf(PI * flt_fc * SR_INV);
    float flt_a1 = 1.0f / (1.0f + flt_g * (flt_g + 1.41421356f));
    float flt_a2 = flt_g * flt_a1;

    /* Distortion. Amount fades the wet path in over its first 15% (no click
     * at engage) and raises the gain; auto-gain matches the wet level to the
     * dry level so the knob changes character, not loudness. */
    float dist_amt = clampf(s->dist_amt, 0.0f, 1.0f);
    int   dist_type = p->dist_type % N_DIST;
    float dist_mix = clampf(dist_amt / 0.15f, 0.0f, 1.0f);
    float dist_g   = (dist_type == 2) ? 1.0f + 12.0f * dist_amt * sqrtf(dist_amt)
                                      : 1.0f + 60.0f * dist_amt * dist_amt;
    float dist_lpc = 1.0f - expf(-TWO_PI * map_exp(s->dist_tone, 600.0f, 18000.0f) * SR_INV);
    float crush_q  = powf(2.0f, 15.0f - 12.0f * dist_amt);          /* 15 -> 3 bits */
    int   crush_hold = 1 + (int)(dist_amt * dist_amt * 30.0f);       /* rate reduction */
    int   dist_on = dist_amt > 0.0005f;
    float blk_dry_e = 0.0f, blk_wet_e = 0.0f;

    /* Reverb. */
    float rev_mix  = clampf(s->rev_mix, 0.0f, 1.0f);
    float rev_fb   = 0.60f + 0.38f * clampf(s->rev_size, 0.0f, 1.0f);   /* 0.60..0.98 */
    float rev_damp = 0.05f + 0.60f * clampf(s->rev_damp, 0.0f, 1.0f);   /* 0.05..0.65 */

    /* Compressor (by the Level knob) + limiter. */
    float comp_amt = clampf(s->comp, 0.0f, 1.0f);
    float comp_thr = 1.0f - comp_amt * 0.7f, comp_mkup = 1.0f + comp_amt * 1.2f;
    float lim_ceil = 0.5f + clampf(s->lim_ceil, 0.0f, 1.0f) * 0.49f;
    float lim_att = expf(-1.0f / (0.001f * SR)), lim_rel = expf(-1.0f / (0.15f * SR));

    /* Polyphony compensation: bus x n_eff^-0.35 (n_eff = summed amp
     * envelopes) so chords sit under the ceiling instead of parking the
     * limiter in constant gain reduction. Single notes are untouched. */
    float env_sum = 0.0f;
    for (int vi = 0; vi < MAX_VOICES; vi++)
        if (inst->v[vi].active) env_sum += inst->v[vi].amp_env;
    float n_eff = (env_sum < 1.0f) ? 1.0f : (env_sum > (float)MAX_VOICES ? (float)MAX_VOICES : env_sum);
    float pg_target = powf(n_eff, -0.35f);

    int rebuild_budget = 2;   /* max expensive modal rebuilds this block */

    for (int n = 0; n < frames; n++) {
        float mixL = 0.0f, mixR = 0.0f;

        for (int vi = 0; vi < MAX_VOICES; vi++) {
            voice_t *v = &inst->v[vi];
            if (!v->active) continue;

            v->pressure_sm += 0.0008f * (v->pressure - v->pressure_sm);   /* ~28 ms */

            if (glide_coef > 0.0f) v->freq += (v->freq_target - v->freq) * (1.0f - glide_coef);
            else                   v->freq = v->freq_target;

            /* Per-block resonator retune (aftertouch + bend). */
            if (n == 0) {
                float pr = v->pressure_sm;
                pr = (at_cv < 0.5f) ? powf(pr, 1.0f + (0.5f - at_cv) * 3.0f)
                                    : powf(pr, 1.0f / (1.0f + (at_cv - 0.5f) * 3.0f));
                v->vib_phase += at_vhz * (float)frames * SR_INV;
                if (v->vib_phase >= 1.0f) v->vib_phase -= 1.0f;
                float vib  = sinf(TWO_PI * v->vib_phase) * at_vb * pr;
                float semi = at_bd * pr * 2.0f + vib + inst->bend_sm;
                float pfac = powf(2.0f, semi / 12.0f);
                float fA = v->freq * pfac * powf(2.0f, (float)p->a_tune / 12.0f);
                float fB = v->freq * pfac * powf(2.0f, (float)p->b_tune / 12.0f);
                float aTone = clampf(s->a_tone + at_br * pr * 0.5f, 0.0f, 1.0f);
                float bTone = clampf(s->b_tone + at_br * pr * 0.5f, 0.0f, 1.0f);
                reso_set(&v->A, p->a_model % N_MODELS, fA, s->a_struct, s->a_decay, s->a_mat, s->a_pos,
                         aTone, s->a_tension, &rebuild_budget);
                reso_set(&v->B, p->b_model % N_MODELS, fB, s->b_struct, s->b_decay, s->b_mat, s->b_pos,
                         bTone, s->b_tension, &rebuild_budget);
                v->_pr_shaped = pr;
            }

            /* Exciter (velocity links) + aftertouch bow re-excitation. */
            float vcolor = clampf(s->exc_color + vel_color * (v->velocity - 0.5f), 0.0f, 1.0f);
            float color_cut = map_exp(vcolor, 300.0f, 16000.0f);
            float en, em;
            exciter_process(&v->exc, v->freq, exc_mix, exc_crk, color_cut, exc_reso, exc_atk_ms, exc_dec_ms, &en, &em);
            float strike = 1.0f - vel_level * (1.0f - v->velocity);
            en *= exc_level;   /* only the noise grows with the burst's length */
            float bow = randbi(&v->bow_rng) * at_bw * v->_pr_shaped * 0.35f;

            /* Coupled resonators (1-sample cross feedback, guarded). */
            if (n == 0) {
                v->couple_k = couple_loop / sqrtf(reso_gain(&v->A) * reso_gain(&v->B));
                float cgain = clampf(COLOR_REF_HZ / color_cut, 0.25f, 4.0f);
                v->egA_n = (v->A.model == MODEL_STRING) ? 1.0f : cgain;
                v->egA_m = MALLET_GAIN[v->A.model < 0 ? 0 : v->A.model];
                v->egB_n = (v->B.model == MODEL_STRING) ? 1.0f : cgain;
                v->egB_m = MALLET_GAIN[v->B.model < 0 ? 0 : v->B.model];
            }
            float inA = (en * v->egA_n + em * v->egA_m) * strike + bow + v->couple_k * v->prevB;
            float inB = (en * v->egB_n + em * v->egB_m) * strike + bow + v->couple_k * v->prevA;
            float gA = soft_limit(dcblk(&v->dcA, sanitize(reso_process(&v->A, inA))));
            float gB = soft_limit(dcblk(&v->dcB, sanitize(reso_process(&v->B, inB))));
            v->prevA = gA; v->prevB = gB;
            float mixed = (1.0f - balance) * gA + balance * gB;

            switch (v->amp_stage) {
                case 0: v->amp_env += atk_inc; if (v->amp_env >= 1.0f) { v->amp_env = 1.0f; v->amp_stage = 1; } break;
                case 2: v->amp_env *= rel_coef; if (v->amp_env < 0.0003f) v->amp_env = 0.0f; break;
                default: break;
            }
            float vout = mixed * v->amp_env;

            /* Free the voice after a released, near-silent stretch. */
            if (v->amp_stage == 2 && fabsf(vout) < 0.0008f) { if (++v->silent > 2205) v->active = 0; }
            else v->silent = 0;

            mixL += vout * v->pan_l;
            mixR += vout * v->pan_r;
        }

        inst->poly_gain += 0.0005f * (pg_target - inst->poly_gain);
        mixL *= inst->poly_gain;
        mixR *= inst->poly_gain;

        /* Filter. */
        mixL = svf_lp_pre(&inst->fltL, mixL, flt_g, flt_a1, flt_a2);
        mixR = svf_lp_pre(&inst->fltR, mixR, flt_g, flt_a1, flt_a2);

        /* Distortion. */
        if (dist_on) {
            float wL, wR;
            if (dist_type == 3) {                     /* Crush: bits + sample rate */
                if (++inst->crush_cnt >= crush_hold) {
                    inst->crush_cnt = 0;
                    inst->crushL = roundf(mixL * 2.0f * crush_q) / crush_q;
                    inst->crushR = roundf(mixR * 2.0f * crush_q) / crush_q;
                }
                wL = inst->crushL; wR = inst->crushR;
            } else {
                wL = dist_shape(dist_type, mixL, dist_g);
                wR = dist_shape(dist_type, mixR, dist_g);
            }
            inst->dlpL += dist_lpc * (dcblk(&inst->ddcL, wL) - inst->dlpL) + 1e-20f;
            inst->dlpR += dist_lpc * (dcblk(&inst->ddcR, wR) - inst->dlpR) + 1e-20f;
            blk_dry_e += mixL * mixL + mixR * mixR;
            blk_wet_e += inst->dlpL * inst->dlpL + inst->dlpR * inst->dlpR;
            float gw = inst->dist_gain;
            mixL += dist_mix * (inst->dlpL * gw - mixL);
            mixR += dist_mix * (inst->dlpR * gw - mixR);
        }

        float sigL = mixL, sigR = mixR;

        /* Reverb (mono send, stereo return); ~25 Hz HPF on the send so DC
         * can't pump the high-feedback combs. */
        if (rev_mix > 0.001f) {
            float send = (sigL + sigR) * 0.5f;
            inst->rev_send_lp += 0.0035f * (send - inst->rev_send_lp) + 1e-20f;
            send -= inst->rev_send_lp;
            sigL += reverb_ch(&inst->rvL, send, rev_fb, rev_damp) * rev_mix;
            sigR += reverb_ch(&inst->rvR, send, rev_fb, rev_damp) * rev_mix;
        }

        /* Compressor (feedforward, stereo-linked, ~4:1). */
        if (comp_amt > 0.001f) {
            float pk = fabsf(sigL) > fabsf(sigR) ? fabsf(sigL) : fabsf(sigR);
            inst->comp_env += ((pk > inst->comp_env) ? 0.01f : 0.0006f) * (pk - inst->comp_env);
            float cg = comp_mkup;
            if (inst->comp_env > comp_thr)
                cg *= (comp_thr + (inst->comp_env - comp_thr) * 0.25f) / (inst->comp_env + 1e-9f);
            sigL *= cg; sigR *= cg;
        }

        /* Preset / randomize fade: out (~18 ms) -> apply at silence, hold
         * (~22 ms, lets the new resonators' transient settle) -> in (~70 ms). */
        if (inst->rnd_phase == 1) {
            inst->rnd_gain += 0.005f * (0.0f - inst->rnd_gain);
            if (inst->rnd_gain < 0.02f) {
                inst->rnd_gain = 0.0f;
                apply_pending(inst);
                inst->rnd_hold = 960;
                inst->rnd_phase = 3;
            }
        } else if (inst->rnd_phase == 3) {
            inst->rnd_gain = 0.0f;
            if (--inst->rnd_hold <= 0) inst->rnd_phase = 2;
        } else if (inst->rnd_phase == 2) {
            inst->rnd_gain += 0.0014f * (1.0f - inst->rnd_gain);
            if (inst->rnd_gain > 0.995f) { inst->rnd_gain = 1.0f; inst->rnd_phase = 0; }
        }

        float outL = sigL * level_gain * inst->rnd_gain;
        float outR = sigR * level_gain * inst->rnd_gain;

        float ap = fabsf(outL) > fabsf(outR) ? fabsf(outL) : fabsf(outR);
        if (ap > inst->meter_peak) inst->meter_peak = ap;
        inst->meter_sumsq += (double)outL * outL + (double)outR * outR;
        inst->meter_cnt += 2;

        /* Safety soft-clip, then the lookahead brickwall (the real ceiling). */
        outL = out_limit(outL);
        outR = out_limit(outR);
        float lpk = fabsf(outL) > fabsf(outR) ? fabsf(outL) : fabsf(outR);
        float ltarget = (lpk > lim_ceil && lpk > 0.0f) ? lim_ceil / lpk : 1.0f;
        if (ltarget < inst->lim_gain) inst->lim_gain = lim_att * inst->lim_gain + (1.0f - lim_att) * ltarget;
        else                          inst->lim_gain = lim_rel * inst->lim_gain + (1.0f - lim_rel) * ltarget;
        float delL = inst->limL[inst->lim_pos], delR = inst->limR[inst->lim_pos];
        inst->limL[inst->lim_pos] = outL; inst->limR[inst->lim_pos] = outR;
        inst->lim_pos++; if (inst->lim_pos >= LIM_LA) inst->lim_pos = 0;
        outL = clampf(delL * inst->lim_gain, -lim_ceil, lim_ceil);
        outR = clampf(delR * inst->lim_gain, -lim_ceil, lim_ceil);
        out_lr[n * 2]     = (int16_t)(int32_t)(clampf(outL, -1.0f, 1.0f) * 32767.0f);
        out_lr[n * 2 + 1] = (int16_t)(int32_t)(clampf(outR, -1.0f, 1.0f) * 32767.0f);
    }

    /* Distortion auto-gain: steer toward dry/wet energy parity (+ a little
     * extra with amount, so it still feels like it's being pushed). Holds
     * through silence. */
    if (dist_on && blk_dry_e > 1e-7f && blk_wet_e > 1e-10f) {
        float tgt = clampf(sqrtf(blk_dry_e / blk_wet_e) * (1.0f + 0.4f * dist_amt), 0.05f, 4.0f);
        inst->dist_gain += 0.3f * (tgt - inst->dist_gain);
    }
}

/* ── API v2 export ───────────────────────────────────────────────────────────── */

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

__attribute__((visibility("default")))
plugin_api_v2_t* move_plugin_init_v2(const void *host) {
    (void)host;
    static plugin_api_v2_t api = {
        .api_version      = 2,
        .create_instance  = create_instance,
        .destroy_instance = destroy_instance,
        .on_midi          = on_midi,
        .set_param        = set_param,
        .get_param        = get_param,
        .get_error        = NULL,
        .render_block     = render_block,
    };
    return &api;
}
