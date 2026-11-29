# Zikzik

**Physical-modeling sound-design instrument** for [Ableton Move](https://www.ableton.com/move/),
built on the [Schwung](https://github.com/charlesvestal/schwung) framework.

Zikzik is the focused sibling of [Fizzik](https://github.com/filliformes/fizzik-move): the
same coupled-resonator engine, fewer controls, more objects. Each note strikes **two
simulated objects** at once — strings, beams, plates, membranes, tubes, blocks, bars, bowls —
made of a **material** you sweep from rubber to metal. A **Couple** knob cross-feeds the two
objects, so a struck tube can ring a metal bowl, or a stone block can rattle a string.

It's built for sounds rather than melodies: thuds, rattles, scrapes, bells, struck rubble,
and — with the distortion — properly horrible noises.

Zikzik starts on **Init**, a plain, dry wooden string, and you build from there. When you want a
starting point or a surprise, the last page holds **30 presets** and seven **Randomize**
buttons. Save your own sounds with Schwung's user presets.

---

## Quick start

1. Install via the Schwung Module Store (or `MOVE_HOST=move.local ./scripts/install.sh`),
   power-cycle the Move, and add **Zikzik** as a sound generator.
2. You land on **Reson A**. Turn **Object** (knob 1) and **Material** (knob 4) and play.
3. Do the same on **Reson B**, then raise **Couple** on the **Voice** page.
4. **Press into a held pad**: polyphonic aftertouch can bow, brighten and bend each note.
5. On **FX**, add a room with the reverb, or wreck it all with the distortion.
6. On the last page, **Randomize**, browse presets or roll new sounds.

---

## Pages

Jog wheel moves between pages; knobs 1–8 edit the current page.

### 1 · Reson A (home) and 2 · Reson B — the two objects

| # | Param | What it does |
|---|---|---|
| 1 | **Object** | String · Beam · Plate · Membrane · Tube · Block · Bar · Bowl |
| 2 | **Structure** | The object's shape (see below) |
| 3 | **Decay** | How long it rings |
| 4 | **Material** | Rubber → Plastic → Wood → Stone → Glass → Metal |
| 5 | **Position** | Where it's struck (and, on Bowl, where the beats fall) |
| 6 | **Tone** | Brightness |
| 7 | **Tune** | ±24 semitones |
| 8 | **Tension** | Hard hits bend the pitch up, like a slack string (String only) |

**Objects and what Structure does to them:**

| Object | Sounds like | Structure |
|---|---|---|
| **String** | Plucked or bowed string | Stiffness (piano-like inharmonicity) |
| **Beam** | Rod, tine, kalimba | String-like → stiff rod |
| **Plate** | Sheet, bell plate, gong | Square → long and thin |
| **Membrane** | Drum head | Square → long and thin |
| **Tube** | Pipe, plastic tube, bottle | Closed end (hollow, odd harmonics) → open both ends |
| **Block** | Stone, brick, wood block | Cube → irregular slab |
| **Bar** | Xylophone / marimba bar | Free bar → xylophone tuning → marimba tuning |
| **Bowl** | Singing bowl, bell | No beating → wide shimmering beats |

**Material** is continuous, so any point between two names is a blend. Softer
materials (rubber, plastic) are dull and short, and wood is warm. Stone is dense and slightly
irregular, glass is pure and long, and metal rings longest with bright, shimmering overtones.
Every object works with every material: a rubber bell, a glass drum, a metal tube.

### 3 · Voice

| # | Param | What it does |
|---|---|---|
| 1 | **Couple** | Cross-feeds A and B into each other. Up to ~85% the two interact and always die away; above that they feed back and sustain on their own. The knob behaves the same whatever the objects |
| 2 | **Balance** | A vs B in the mix |
| 3 | **Glide** | Portamento |
| 4 | **Spread** | Per-note stereo placement |
| 5 | **Attack** | Amplitude attack |
| 6 | **Release** | Amplitude release |
| 7 | **Comp** | Glue compressor |
| 8 | **Level** | Output volume |

### 4 · Exciter — the strike

| # | Param | What it does |
|---|---|---|
| 1 | **Exc Mix** | Noise burst ↔ mallet tick |
| 2 | **Crackle** | Random impulse clicks |
| 3 | **Color** | Strike filter: dark thud ↔ bright snap |
| 4 | **Exc Reso** | Resonance of that filter |
| 5 | **Exc Atk** | Burst attack |
| 6 | **Exc Dec** | Burst length: long = bowed or scraped |
| 7 | **Vel Level** | How much velocity changes loudness |
| 8 | **Vel Color** | How much velocity brightens the strike |

Exciter changes are heard on the **next** note. They change the *character* of the strike, not
its loudness: Exc Mix, Color and the burst length are level-matched for every object.

### 5 · FX

| # | Param | What it does |
|---|---|---|
| 1 | **Reverb** | Reverb mix: the room your objects sound in |
| 2 | **Rev Size** | Room size |
| 3 | **Rev Damp** | Darker reverb tail |
| 4 | **Filter** | Global lowpass, the quick way to tame a screechy resonance |
| 5 | **Distort** | Distortion amount |
| 6 | **Dist Tone** | Dark ↔ bright distortion |
| 7 | **Dist Type** | **Drive** (warm saturation) · **Fuzz** (asymmetric hard clip) · **Fold** (wavefolder) · **Crush** (bit + sample-rate reduction) |
| 8 | **Ceiling** | Output limiter ceiling |

The distortion is **level-matched**: pushing Distort changes the character, not the volume.
The **Ceiling** defaults low for headphone safety, so raise it for more level.

### 6 · Aftertouch — press into the sound

Move's pads send **polyphonic aftertouch**: each held note responds to its own finger.

| # | Param | What it does |
|---|---|---|
| 1 | **AT Preset** | 10 curated feels (sets the seven depths below at once) |
| 2 | **AT Bright** | Pressure brightens the pressed note |
| 3 | **AT Bow** | Pressure re-excites the note, so plucks bloom into bowed sustains |
| 4 | **AT Filter** | Peak pressure opens the global Filter |
| 5 | **AT Vib** | Pressure vibrato (per note) |
| 6 | **AT Bend** | Pressure bends pitch up |
| 7 | **AT Vib Rate** | Vibrato speed, 3–9 Hz |
| 8 | **AT Curve** | Soft (sensitive) ↔ hard (needs a push) |

**AT Presets:** Off · Gentle · Brighten · Bow · Swell · Vibrato · Expressive (default) ·
Cello · Wild · Sforzato. Channel aftertouch and a MIDI keyboard's pitch-bend wheel
(±2 semitones) also work.

### 7 · Randomize

| # | Param | What it does |
|---|---|---|
| 1 | **Preset** | Init + 30 presets (below) |
| 2 | **Rnd Sound** | New sound: both objects, the exciter and the voice |
| 3 | **Rnd Reson A** | New object for Reson A (object, material, shape, tuning) |
| 4 | **Rnd Reson B** | Same, for Reson B |
| 5 | **Rnd Objects** | Only swap the two objects and their materials, keeping everything else |
| 6 | **Rnd Exciter** | New strike (heard on the next note) |
| 7 | **Rnd Voice** | New coupling, balance, spread, envelope and compression |
| 8 | **Rnd FX** | New reverb, filter and distortion |

Knobs 2–8 are **buttons**: click to fire. Presets and randomizers fade out, swap and fade back
in, so they never click. The randomizers are tuned to stay usable and never touch **Ceiling**,
**Level** or the Aftertouch setup. Presets keep your Ceiling too.

Every preset is level-matched to Init. Random sounds are level-matched as a whole: most land
within a few dB of Init. The occasional one comes out much louder, and the Ceiling limiter
catches it.

**Presets:** Init · Rubble · PlasticPipes · Marimba · Vibes · SingingBowl · GlassDrum ·
RubberBand · WoodBlocks · StoneHarp · BottleTree · TinRoof · Gong · Wreckage · Crusher ·
Scrape · Kalimba · Thumpbox · GlassHarmonica · Didgeridoo · BrokenToy · DarkMatter · Chimes ·
Bamboo · Cellar · Bell · Feedback · Hollow · Junkyard · Koto · Abyss

---

## Recipes

- **Rubble:** Block + Stone on both, Couple ~40%, Fuzz at 60%, Filter down a little.
- **Struck plastic pipes:** Tube + Plastic, Structure low (closed, hollow), short Exc Dec.
- **Marimba:** Bar + Wood, Structure max, Position toward the centre.
- **Singing bowl:** Bowl + Metal, Structure ~50%, AT Preset *Bow*, then hold and press.
- **Glass drum:** Membrane + Glass, long Decay, Reverb up.
- **Detuned interaction:** Reson B Tune +7, Couple ~35% for instant complexity.

---

## Installing

Install from the **Schwung Module Store** (on the Move, or with the Schwung Manager on your
computer), then power-cycle the Move and add **Zikzik** as a sound generator in a slot.

To install by hand, unpack `zikzik-module.tar.gz` from the
[latest release](https://github.com/filliformes/zikzik-move/releases/latest) into
`/data/UserData/schwung/modules/sound_generators/` on the Move and power-cycle it.

## Building from source

```bash
./scripts/build.sh                      # Docker ARM64 cross-compile -> dist/
MOVE_HOST=move.local ./scripts/install.sh
```

Requires Docker. Single C file, no dependencies. Power-cycle the Move after installing so it
reloads the module metadata.

The parameter table in `src/dsp/zikzik.c` is the single source of truth: the DSP serves its
own page layout and parameter list, and `module.json` is generated from them. After changing
parameters or pages:

```bash
python scripts/sync_module_json.py
```

### Offline tests

The DSP links natively, so behaviour is checked without a Move:

```bash
./scripts/native.sh "gcc -O2 -ffast-math -o /tmp/t scripts/test_objects.c src/dsp/zikzik.c -lm && /tmp/t"
```

| Test | Checks |
|---|---|
| `test_objects.c` | All 8 objects × 6 materials: in tune, stable after release, level-matched (`python scripts/bake_trims.py` re-measures and re-bakes the level grid) |
| `test_presets.c` | Every preset level-matched to Init and dying after release; 300 random sounds checked for level and stability; buttons, fades and preset scrolling (`--bake` prints the preset levels) |
| `test_fx.c` | Each distortion type stays level-matched; the Filter stays stable; extreme settings stay under the ceiling |
| `test_state.c` | Saved tracks and user presets restore exactly |
| `test_levels.c` | Init's loudness calibration |

---

## Changelog

**0.1.0** — first release: 8 objects × continuous Material, coupled resonators,
Distortion + Reverb + Filter, poly aftertouch, 30 presets and seven randomizers.

## Credits

A sibling of **Fizzik**, which was inspired by **MechanOdd** by [odoare](https://github.com/odoare)
(FX-Mechanics). The idea of crossing objects with materials was prompted by Giorgio
Sancristoforo's *Substantia*. All algorithms reimplemented from published references:
J.O. Smith, *Physical Audio Signal Processing* (CCRMA); Tolonen/Välimäki/Karjalainen,
tension-modulation nonlinearity; RBJ Audio-EQ Cookbook; Rayleigh ring modes; free-free
Euler-Bernoulli beam modes. Built with [Schwung](https://github.com/charlesvestal/schwung)
by Charles Vestal. Design feedback from Neuro.

By **Filliformes**.

## License

MIT — see [LICENSE](LICENSE).
