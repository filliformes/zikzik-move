# Zikzik — Claude Code context

## What this is
Polyphonic **physical-modeling sound-design instrument** for Ableton Move (Schwung
`sound_generator`, `plugin_api_v2`, C). The focused sibling of **Fizzik**
(`C:\Users\filli\Projects\fizzik-move`, `filliformes/fizzik-move`): same engine family,
built from Fizzik 0.2.0's DSP, shaped by user feedback (Neuro, Nov 2026: "too many
controls, it's a sound-design piece, start in Init, resonators first, only a reverb").
New objects and the Material control are tried **here first**; porting to Fizzik later
is a separate decision.

## Layout (7 pages, 8 knobs each; root = Reson A)
1. **Reson A** (root): a_model (Object), a_struct, a_decay, a_mat (Material), a_pos, a_tone, a_tune, a_tension
2. **Reson B**: b_* (same eight)
3. **Voice**: couple, balance, glide, spread, amp_attack, amp_release, comp, level
4. **Exciter**: exc_mix, exc_crackle, exc_color, exc_reso, exc_attack, exc_decay, vel_level, vel_color
5. **FX**: rev_mix, rev_size, rev_damp, filter, dist_amt, dist_tone, dist_type, lim_ceil
6. **Aftertouch** (level key `Touch`): at_preset, at_bright, at_bow, at_cutoff (shown "AT Filter"), at_vib, at_bend, at_vrate, at_curve
7. **Randomize** (level key `Random`, added at the user's request after Neuro's "Init only"
   brief): preset (K1: Init + 30), rnd_sound, rnd_a, rnd_b, rnd_obj, rnd_exc, rnd_voice, rnd_fx

No LFOs, no MPE, no delay/chorus/EQ. Starts on **Init** = preset 0: `apply_init` (twin
String/Wood, mat 0.4, couple 0) + its patch `rev_mix=0;spread=0`. Init is dry and centred at the
user's request; the other presets were tuned on the old base (reverb 0.15, spread 0.3 from
`apply_init`), so change the Init PATCH, not `apply_init`, or every preset shifts.

## Presets + randomizers
- `PRESETS[]` = {name, makeup, patch}; patch = Init + "key=value;..." overrides (enums by name),
  applied by `apply_kv_list` → `set_param` (the same parser the state blob uses). Presets keep
  the user's `lim_ceil`. Makeups baked by `scripts/test_presets.c --bake` (relative to Init so
  every preset lands at Init's level); bake again after any engine/level change.
- Fizzik's restore rules, kept exactly: by-key `set_param("preset")` applies IMMEDIATELY and is
  a no-op when already current (the host echoes it after restoring state; a deferred apply
  stomped saved sounds in Fizzik 0.1.1). The knob path (`knob_N_adjust`) defers to the fade.
  `preset` is FIRST in chain_params; state = `preset=<name>
__makeup=<v>
` + fields.
- Triggers: PDESC kind 4 → `{"type":"enum","options":["idle","trigger"],"access":"write"}`
  (Schwung v1.0+ fire-on button; the plugin skill's older "any non-zero turn" advice is
  superseded). Fire on "trigger" or nonzero; get_param → "0"; never in state; `apply_kv_list`
  ignores `rnd_*` so state/preset text can't fire one.
- Changes land at the silent bottom of a fade (`rnd_phase`: out ~18 ms → apply → hold ~22 ms →
  in ~70 ms); re-fires during a fade are ignored; `reset_voice_coupling` after resonator changes.
- Randomizers (`rnd_reso/rnd_object/rnd_exciter/rnd_voice/rnd_fx`) are constrained (Beam/Plate/
  String structure soft, decay ≥0.45, B tune from {0,0,-12,-7,-5,5,7,12}, couple ≤0.45, comp
  ≤0.25, ≈45% of FX rolls have no distortion) and never touch lim_ceil, level or AT. RNG is
  re-mixed with `frame_count` at each press so sessions differ. Random sounds get
  `makeup = INIT_MAKEUP × RND_LEVEL × (1 − RND_COUPLE_DUCK × couple)` (1.10 / 0.28, fitted over
  300 sounds); result: median +0.7 dB vs Init, 10–90 % −4.5…+6.9 dB, ~1 % outliers to +17 dB
  (Membrane/Plate at unusual positions, objects tuned far off) that the limiter catches.

## Single source of truth: the PDESC table
`PDESC[]` in `src/dsp/zikzik.c` (key, name, kind float/int/enum, options, viz JSON) +
`PAGE_KEYS`/`PAGE_LEVEL`/`PAGE_LABEL` generate **both** served JSONs at runtime
(`emit_chain_params`, `emit_ui_hierarchy`). `src/module.json`'s `ui_hierarchy` +
`chain_params` are WRITTEN from that output:
```bash
python scripts/sync_module_json.py          # after any param/page change
python scripts/sync_module_json.py --check  # CI-style guard
```
Never hand-edit those two module.json sections. PDESC order = chain_params order = state
order; `at_preset` must stay BEFORE the seven depths (restore applies it, then the saved
depths overwrite).

## Engine
Per voice: Exciter → resonators A, B (parallel, Couple cross-feed: 1-sample delay →
sanitize → DC-block → tanh soft-limit) → balance → amp env → pan.

**Couple is loop-normalized** (`couple_k = couple_loop / sqrt(gA·gB)`, per voice per block):
`reso_gain` estimates each resonator's resonant peak gain (modal: `gpeak` = max mode gain ×
norm, set in `modal_tone`; String: 0.45·2|sin(π·pos)|/(1−fb_gain)). Knob → loop gain:
0..0.85 → 0..0.95 (always decays), 0.85..1 → 0.95..1.6 (deliberate self-oscillation, bounded by
the soft limiter). Raw Fizzik-style couple self-oscillated at ~0.25 on some object pairs, came
out 20–30 dB hot and never released (found by test_presets).

**Strike weighting.** `exciter_process` outputs noise (through the Color SVF, × burst-length
compensation `exc_level`) and mallet (pure cycle) separately; each resonator mixes them as
`noise·egN + mallet·egM`: modal egN = COLOR_REF_HZ/cut (Color compensation), egM =
`MALLET_GAIN[model]` (measured: mallet-only = noise-only level, averaged over materials);
String egN = 1. `exc_level = (3.86 ms / burst)^0.35` on the noise only (energy grows with burst
length; the mallet's doesn't). Result: Exc Mix / Color / Exc Dec move any object's level by
≤ ±5 dB (were ±25). An equal-power mix crossfade was tried and was worse (noise and mallet add
coherently at the fundamental): keep it linear.
Master: polyphony compensation (n_eff^-0.35) → **Filter** (Butterworth LP, 80 Hz–19.5 kHz,
+ AT Filter) → **Distortion** → **Reverb** (Schroeder) → **Comp** → Level → `out_limit`
(2·tanh(x/2) safety clip) → lookahead brickwall (`lim_ceil` = the real ceiling).

### Objects (`MODEL_*`, 8)
String = waveguide (Fizzik's: dispersion allpasses, pitch-normalized feedback, pickup comb,
tension modulation). All others = modal bank (≤24 RBJ band-pass biquads), candidates by object:
- **Beam** f_n = f0·n·√((1−s)+s·n²) · **Plate** Kirchhoff (m²+n²/a²) · **Membrane** √(m²+n²/a²)
- **Tube** ratios lerp(2n−1, n, s) (closed → open) with end-correction flattening
- **Block** 3D box √(l²+(m/A)²+(n/B)²), A=1+0.6s, B=1+1.8s, + extra grain 0.025·s. Strike
  and pickup are centred on the deep axis (0.50 / 0.47) to mute the (1,1,2) mode at ~1.3 f0,
  which otherwise outranked the fundamental (mis-pitched Glass/Metal by +30 %)
- **Bar** free-free beam β: natural (1:2.76:5.40) → xylophone (1:3:6) → marimba (1:4:10)
- **Bowl** Rayleigh ring m(m²−1)/√(m²+1), m=2..13, each mode a split PAIR (δ=0.012·s →
  beating); strike angle π·pos, pickup 0.9 rad, so Position moves the beats

### Material (`MAT_TAB`, 6 anchors, knob interpolates)
Rubber, Plastic, Wood, Stone, Glass, Metal → {loss, slope, power, grain, tilt}.
Modal damping: ζ_n = ζ0·loss·(1 + slope·(ratio−1)^power), ζ0 = 6.9078/(2π f0 T60),
T60 = map_exp(decay, 0.05, 15 s) — Decay is the fundamental's T60, pitch-normalized like the
string. Grain = deterministic per-mode detune (`hash_bi`), scaled by distance from f0, so pitch
holds while overtones roughen. Tilt = amp × ratio^tilt.
On String, Material maps to loop damping (1−mat) and decay scaling (Wood 0.4 = neutral).

### Tone on modal objects
`modal_tone`: spectral tilt ratio^((tone−0.5)·1.6), energy-preserving, applied WITHOUT a rebuild
(aftertouch brightness changes it every block). `amp0` = pre-tilt gains, `amp` = live.

### Tuning fix (also affects Fizzik — not ported)
`wg_set` subtracts the loop one-pole LP's phase delay at f0 from the loop length. Without it
the string plays flat: −1.4 % (~24 cents) at the neutral setting, −3.6 % at Rubber. Fizzik's
waveguide still has this bug.

## Level calibration (measured, baked)
- Modal auto-level: reference burst = 256 samples of noise **lowpassed at 1.5 kHz** (white
  noise over-weighted bright upper modes the exciter barely reaches → hard materials came out
  up to 17 dB too quiet), window RMS normalized to 0.18.
- `LEVEL_TRIM[8][6]`: one measured trim per object × material anchor (interpolated along the
  Material knob; String row unused). `python scripts/bake_trims.py --passes 2` measures
  (test_objects --fit → `TRIMROW` lines) and multiplies the corrections in; all 48 cells land
  within 0.05 dB of String/Wood. An additive object + material model left 5 dB residuals once
  the strike weighting existed, hence the full grid. **Re-bake** after touching any object's
  modes, `MAT_TAB`, the auto-level reference, `MALLET_GAIN` or the strike weighting.
- `REF_MAKEUP` 6.37 = the reference single-note level (String/Wood with the old 0.15 reverb)
  that the random-sound gain is fitted against. The Init preset carries its own 7.07 (it's
  dry), from `scripts/test_levels.c` (Filliformes convention: 0.5 × min(0.42/peak, 0.13/rms)
  → single-note peak 0.21). After engine changes re-bake Init, then the presets
  (`test_presets --bake`, relative to Init).
- RT safety: the modal candidate sort is an in-place insertion sort, NOT `qsort` (glibc's
  qsort mallocs a scratch buffer above 1 KB; ours is 2 KB, on the audio thread). Fizzik still
  calls qsort.
- Distortion auto-gain: block-rate dry/wet energy match × (1 + 0.4·amount); amount fades the
  wet path in over its first 15 % (no engage click).

## Tests (native, no Move needed)
```bash
./scripts/native.sh "gcc -O2 -ffast-math -o /tmp/t scripts/test_objects.c src/dsp/zikzik.c -lm && /tmp/t"
```
(`native.sh` builds/uses the `zikzik-native` image from `scripts/Dockerfile.native`.)
`test_objects` (8×6 grid: pitch within 3 %, tail dies, level ±4 dB), `test_presets` (every
preset at Init's level and releasing; 300 random sounds: median ±2 dB, 10–90 % within ±7 dB,
extremes −18…+18, all releasing; buttons fire only after the fade, never from state, knob
scrolling), `test_fx` (distortion
level-matched, filter stable, worst case under ceiling), `test_state` (exact round-trip incl.
preset + tweaks + host echo and a random sound's makeup; garbage-safe; -1 on small
buffer/unknown key), `test_levels` (Init makeup).
Pitch is checked with a Hann-windowed DFT peak search in 0.7–1.4 × f0 on note 48.

## Critical constraints (Schwung)
- Everything runs on the audio callback: no malloc/printf/locks/file I/O in ANY entry point.
- `plugin_api_v2_t` has 8 fields incl. `get_error` (= NULL).
- `get_param("ui_hierarchy")` MUST be served (synths get no module.json fallback).
- `get_param` returns −1 for unknown keys; enums return the option NAME; `set_param` takes
  name or index. State = newline `key=value`, enums as indices.
- module.json is cached at host startup — **power-cycle the Move** after changing it.

## Build & deploy
```bash
./scripts/build.sh                       # Docker ARM64 → dist/zikzik-module.tar.gz
MOVE_HOST=move.local ./scripts/install.sh
```
CI (`.github/workflows/release.yml`, ubuntu-22.04) = version check → build → GitHub release
→ release.json. Public repo `filliformes/zikzik-move` (default branch `master`); **v0.1.0**
released and verified (tarball version + ARM64 dsp.so + release.json). Catalog entry submitted
as charlesvestal/schwung#736 (subcategory `physical-modeling`, tag `polyphonic`,
min_host_version 1.0.0 for the access:"write" triggers + viz). Release = bump `version` in
`src/module.json`, commit, `git tag -a vX.Y.Z`, push branch + tag. Keep README, `src/help.json`
and this file in sync before every release.

## Provenance
Inspired by MechanOdd (odoare / FX-Mechanics) via Fizzik; object × material idea prompted by
Giorgio Sancristoforo's Substantia (studied from its public description only). All DSP from
published math. Attribution: **Filliformes**. MIT.
