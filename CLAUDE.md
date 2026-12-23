# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

This is a VCV Rack plugin called "Signal Function Set" that provides modular synthesizer modules. Currently shipping:

1. **Drift** — Phase-shifted LFO with offset, attenuation, and Lorenz-attractor chaos
2. **GSX** — Granular synthesis (Barry Truax GSX system, 1985-86)
3. **Fugue** — 8-step harmonic deviation sequencer with three CV/gate voices
4. **Fugue X** — Expander for Fugue: per-voice steps/range/sleep/probability
5. **Phase** — Dual sample looper with sleep-based phase drift + live recording; per-player LEVEL and DJ filter, POLY (A L/R, B L/R) and two-channel SYNC (loop-start triggers) outs
6. **Overtone** — Additive VCO with 8 togglable harmonics, even/odd filter, binary-mask CV
7. **Intone** — CHANT/FOF formant synthesis voice with vowel morphing
8. **Tine** — Tunable 3rd-order pingable resonator (Gamelan Resonator circuit)
9. **Meter** — Time-signature-aware musical clock with subdivision outputs and per-output swing. The two triplet outputs are **8T** (3 per quarter) and **16T** (6 per quarter); they were labelled QT and 8T until 2.28.1 (issue #24) and only the names changed, so the enum ids still say `QUARTER_TRIPLET`/`EIGHTH_TRIPLET` and `SUB_QTRIP`/`SUB_ETRIP`
10. **Meter X** (slug `MeterX`) — Expander for Meter: 24 PPQN clock, Run gate, and Bar / 2 / 4 / 8 / 16 / 32 / 64 / 128-bar trigger outputs, each with an activity LED. Reads Meter's clock over the expander bus (`src/meter-messages.hpp`)
11. **Beat** — Per-voice pattern sequencer (8×16) with on-screen step/velocity/accent/probability editing
12. **Note** — Monophonic CV/gate pattern sequencer with 12-note pitch matrix and scale/root selection
13. **Swell** — Ping-driven additive A/D envelope with stacked rises
14. **Shift** — 4-output CV shift register with per-lane delay/cascade modes
15. **Wave** — Polaroid wavetable voice *(WIP, hidden — not ready)*: live parametric shape + 8 FIFO snapshots + WANDER macro
16. **Vac** — Semi-stable A/R envelope with vactrol-like timing drift (log-symmetric STAB)
17. **Muse** — Faithful Triadex Muse recreation (Fredkin/Minsky 1972) — 4 theme + 4 interval sliders
18. **Gravity** — Multi-mode chaos engine (pendulum / gravity well / billiards / Hungry Man Pac-Man maze / LOGO Turtle / Pattern spirograph-rose generator) with X/Y, radius, angle, sector CVs and ray-crossing gates
19. **Band** — Harmonic bandpass bank: 4 bands each lock to an integer harmonic of a shared (auto-detected or 1V/oct) fundamental; per-band level/harmonic/enable + CV, spectrum display
20. **Cycle** (slug `Cycle`) — Bar-synced quad LFO: four channels (A-D) with morphable shape + depth, locked to a musical bar via clock + bar inputs (free-run Hz unpatched); global phase spread + stability; per-pair SHAPE/SCALE **link buttons** (a linked channel follows its group's leftmost leader, its own pot becomes an offset from the leader — circular values wrap, bounded ones clamp); per-channel uni/bipolar outs
21. **Operator** (slug `Operator`; the source is still `src/bell.cpp` and the class `Bell`, from before the rename) — DX7-style 6-operator FM voice on the msfa engine; loads .syx cartridges, polyphonic, AUDIO/VCO/ENV-follower outs, tabbed operators/envelope display
22. **OP ENV** (slug `OpEnv`) — standalone DX7 operator envelope generator; loads a voice's carrier EG, offsets all 8 rate/level attributes via trimpot/CV, V/oct rate scaling, LFO tremolo, "Release to 0V" option
23. **Arrange** (slug `Arrange`, formerly Phrase) — song-form / arrangement sequencer: a single horizontal chain of 8 phrases (bar-length sections) advancing linearly (next active, wraps). Each phrase carries a bar length (4×4 grid, 1-16), enable, root + scale + BPM (trimpots; **LED link dots between columns cascade BPM/root/scale independently per row, default linked** — a linked phrase inherits its group's leftmost leader's value exactly; break the link for independence), a **GATE out that stays high while that phrase plays** (row under the trimpots), and **4 channel enables** (colored bars on screen: blue/green/orange-red/purple). The 4 channels are per-instrument clock buses in a dark inset — each column has a clock-division trimpot (÷1..÷16, bar-aligned) above its divided CLOCK out, then BAR, RESET (fires on master reset + channel re-enable), and EOC (arrangement wrap) outs, all muted on phrases where the channel is off (instruments drop in/out per phrase); the master outs (BPM 0.01V/BPM → Meter's "BPM CV absolute", Root + Scale CV in Note convention, Phrase index 1V/phrase) sit at the inset's bottom. BAR in (advances the arrangement — Meter's BAR out) + CLOCK in (divided per channel) + RESET in/btn bottom-left. No master Bar/Clock outs — Meter is the source; instruments take the channel outs. 34HP. The arrangement brain above Beat/Note/Chance.
24. **Chance** (slug `Chance`) — Generative melodic walk sequencer (26HP, external clock): a seeded deterministic core melody + a BRANCH probability of straying to a neighbour (non-cascading, so the core always shows through); Markov note choice (`src/chance-markov.hpp`); GRAV/DRIFT = direction + move size; Rest/Hold/Leap/Ratchet shaping each with CV; **START/END** set the play window — trimpot + CV jack at 1V/step, and setting END *before* START plays the window backwards; GATE LEN + GLIDE live in the context menu (menu sliders) rather than on the panel; 8 seeded patterns (micro-waveform, per-step 3-state gates off/gate/tie, repeat count, normal-vs-reseed mode) rotating at cycle level; Harmony 2nd voice (fixed interval or Varied); on-screen editing (click a pattern to load it into the walk; gate edits apply immediately mid-cycle)
25. **Record** (slug `Record`) — Auto-sampler (16HP): drives any voice with V/OCT+GATE+VEL, records the stereo return across a note × velocity sweep, and writes WAVs + an `.sfz`. Audition mode, round-robins, loop-point detection, latency calibration, wait-for-silence, mono/stereo + 16/24/32-bit. **WAVs are written on the GUI thread** (`RecordWidget::step()`), never from `process()`
26. **Play** (slug `Play`) — Polyphonic multisample player (12HP, 16HP before 2.27.2): loads `.sfz` or DecentSampler `.dspreset` (both parsed inline in play.cpp) into a shared engine, 16 notes at once; velocity layers and crossfades, round-robins, loops-while-held, per-note tune; note-off releases by default (menu "One-shot (play through)" for drums); multi-instrument via INSTR knob/CV; poly V/OCT+GATE read with `getPolyVoltage`. **INSTR CV and LEVEL CV are polyphonic** (2026-09): `instrumentFor(chan)` / `levelFor(chan)` read each voice's own channel, so a poly INSTR cable plays one instrument per note and a poly LEVEL cable is a VCA per voice (`Voice::lvl`, refreshed every sample, folded into the voice gain; the output stage no longer applies LEVEL). `curInstrument` is the DISPLAYED channel's (`dispChan`, menu "Screen shows", saved), for the screen and the UI audition, and only voices on that instrument are marked on its keys; `noteOn()` still reads it, pointed at the channel's instrument for the call, because the harness extracts `noteOn` verbatim by signature. The **INSTR knob's travel is the instruments that are loaded** (`syncInstrParam()` re-sets `maxValue` on every structural change) and it reads back as `3/6 Kalimba` rather than a bare index — but it is configured **wide (0..15) and narrowed afterwards, never the other way round**, because `Module::paramsFromJson()` restores through `ParamQuantity`, which CLAMPS to the range in force, and it runs BEFORE `dataFromJson()` loads the instruments; configuring it narrow would clip the saved knob position on every patch load. Floored at 1, since `maxValue` must exceed `minValue`. **WAV + FLAC** samples (dr_wav / dr_flac, implementation TU in `src/dr_flac.cpp`), decoded to **int16** and loaded on a **background thread** (`startLoader()`; regions are silent until their `loaded` flag flips, and every structural change to `instruments` calls `joinLoader()` first) — third-party piano libraries run to gigabytes. SFZ compatibility: `\` path separators are translated, `trigger != attack` regions are dropped (Play has no release-trigger state), CC-gated ones follow their control, keyswitched libraries start on the `sw_default` articulation (the others are kept, see below), and `offset` / `end` / `pan` / `pitch_keytrack` / `amp_veltrack` / `global_volume` are honoured. **DecentSampler:** a `.dslibrary` is a **ZIP**, and Rack's only unarchiver runs `tar --zstd` — libRack exports no zlib or libarchive symbol either, so Play carries **miniz** (`src/miniz.c`, MIT, vendored beside dr_wav/dr_flac) and unzips the pack itself into `<Rack user dir>/SignalFunctionSet/dslibrary/`; archive entry names are validated against `..` and absolute paths before anything is written. A `.dsbundle` usually holds **several** `.dspreset`s (Marxophone 6, Phase8 25) and every one of them is loaded as its own instrument, sorted — taking "the first" meant the bundle loaded whichever patch the filesystem named first and said nothing about the rest; the patch stores one path per *load*, not per instrument (`Instrument::srcHead`), or reloading a 6-preset bundle comes back with 36. `start`/`end` are a **window into the file**, not decoration — libraries that record several takes in one pass and slice them afterwards carry their trims there, and they are written as floats. **Every failure used to be a log line the user never saw**: the module kept showing the instrument it already had, which is what "silently failing" looks like from the outside. `dispErr` now says it on the panel, over either tab (the old `dispInfo` only drew on the piano tab, so even "loading…" was invisible on the default grid). **Every region that matches a note sounds TOGETHER** (2026-12, issue #18): `pickLayers()` returns up to `PLAY_LAYERS` 16 regions, each a `Voice` from a pool of `PLAY_POOL` 64 sharing the note's `id`, and voices give way a whole note at a time, released first. Until then any overlap was treated as a round-robin, so a stereo pair alternated sides. Round-robins count per region (`seqCount`), a missing take is covered by the next, random sets draw once per note so every mic agrees. Velocity and key crossfades are `playXfade()`. Letting regions stack meant honouring what the old behaviour hid: `lorand`/`hirand`, `<master>`, CC conditions and CC gains at the controllers' STARTING values (`set_cc`), `sw_down`, `end=-1`, `amplitude`, and a DecentSampler preset's knobs, menus and buttons where they open (CTO starts with one of four voices up, BrokenPiano's menu picks two of four groups), both now through the controls below. DecentSampler's `seqMode` defaults to `always`, so positions without it all sound (Marxophone "Pick (Unison)" depends on it). `<region>sample=x` with nothing between, and `//` inside a sample path, both used to lose the region (12 of Serum's factory kits and instruments). **Embedded samples** (#19): `sfzTakeEmbedded()` cuts `<sample> name= data=` out before anything else reads the text, since the data holds spaces, `<` and `//`. **The rest of the 2.27.2 pass** (2026-12, from a survey of 75 free libraries): `#include`/`#define` (`sfzExpandFile()`, paths from the MAIN file's folder; 42 of the 75 use it and did not open), `loop_mode=one_shot` per region, `group`/`off_by` and DecentSampler tags (`cutOff()`, envelope stage 4; `end=-1` and `*silence` are `muteOnly` regions that only cut off), `amp_velcurve_N`, the WAV's own `smpl` loop, `loop_crossfade` (worked out at load into `xL`/`xR`, level held by the two pieces' measured correlation; let go inside the fade a sustain loop goes round once more, `inFade`). **`end` and `loop_end` are INCLUSIVE in SFZ** and are stored one past; Play and Record both had it wrong, so files headed "Generated by Signal Function Set" without "Record format 2" keep the old meaning, and their `one_shot` is read as no loop, because Record wrote that for every unlooped instrument. **The envelope defaults to the instrument's own** in a new module, straight attack and exp(-8) falls as ARIA (`ratio8`); times were read as time constants, about 8x too long, and a patch without `envExact` keeps that until the menu is used. **V/OCT follows a held note** (`followPitch`, `chanBend`), off for a patch without the key. **The instrument's controls** (CTRL A / CTRL B, knob + poly CV, appended): SFZ controllers, DecentSampler knobs, menus and buttons, and keyswitched articulations are all one `PlayCtl`, 0..1, starting where the file says; what a control does is a list of `PlayMod` on each region (gain, dB, on/off, pan, cents, envelope; linear, table, range, crossfade or menu option), evaluated by `playMix()` at note-on and every 16 samples for a sounding voice (`followControls()`), where only level, pan and pitch follow, smoothed over 5 ms; on/off and the envelope are settled at note-on. This REPLACED dropping the regions a control had switched off: every region is kept, and `wantRegions()` loads only those the controls can reach (what CTRL A and B turn counts as free), with `loadService()` loading more from the GUI thread when an articulation changes. `allSilent`: an instrument that makes no sound where its controls start plays every layer until one is moved. `unset`: a DecentSampler knob with no `value` does nothing until moved (Phase8's "Vel" read as 0 made it louder). The knobs are a VIEW onto the instrument on screen, as Kit's (`syncControls()`, `knobCtl[]`, so reassigning a knob does not write its old position into the new control); positions and assignments are saved per instrument (`"controls"`). CV is 10 V for the whole travel. Keyswitch notes set the articulation through GATE (`swKeys`). The screen's foot has a line per control (click to reassign) and one for the articulation. `tools/play-module-harness.cpp` must be built with -O2 or its CPU check fails. **2.28.1** (issues #22, #23): an SFZ file with no `amp_veltrack` follows velocity on the SFZ default, a square law (`SfzRegion::velSpec`, set at parse unless the file is an old Record one; applied only when the module's `velSpec` is on, saved, absent in a patch from before = linear); the menu's **LEFT and RIGHT outputs** can carry one channel per GATE channel (`polyOut`, `outN`, `chL/chR`; a screen note goes to `dispChan`), and the mix lines are left exactly as they were so the stereo out renders bit-identical. Still to do: release samples (`trigger=release`, `rt_decay`) and filters (`cutoff`, `resonance`, `fil_*`). **Store instruments in the patch** (#20, off by default): copied by a thread into `inst-<id>/` in the patch storage (definition as it is, samples as `sample-NNNN.ext`, `instrument.json` mapping one to the other, written as `tmp-` and renamed when complete); the copy WINS over the original when both exist; `onSave()` waits for it and removes copies nothing refers to (Rack calls `onSave` for a real save and a duplicate, not for autosave); switched off, a copy goes unless its original is missing; file names from a patch are checked by `plainName()`. `tools/play-module-harness.cpp` checks all of it against libRack. Verify with `tools/play-instrument-harness.py`, which extracts the parsers, the loader, `noteOn()` and the voice mixer **verbatim** from play.cpp and reports, per instrument, whether a note-on actually renders audible samples. The display **leads with an instrument list** (left tab, and where a new module opens) over a compact LOAD button pinned to the foot, in place of the 88-key map that used to be there — the map was a picture of what the grid already shows in colour, on a surface you could not play as well as the grid, while the thing you come to Play to do was buried in the right-click menu. Rows carry a per-instrument region/loaded count (the header only ever spoke for the selected one), click selects, the remove cross is drawn **only on the hovered row** so it cannot be misclicked, and the file dialog is deferred to `PlayDisplay::step()` — opened from inside an event handler it eats the mouse-release that belongs to the click that opened it and Rack is left thinking the button is down (Record defers its folder prompt for the same reason). The error strip sits under the **header**, because the foot belongs to the LOAD button and covering that covers what you need after a failed load. Two contrast rules learned on screen: every colour on a row must clear the ROW's background, not the screen's — the dim grey that reads as secondary on #1a1a2e vanishes into a selected row's blue — and the remove mark is **two strokes, not a glyph**, since a lowercase `x` occupies only the lower half of the font's ascender-to-descender band and `NVG_ALIGN_MIDDLE` centres the band. A NEW module opens on the list (`kbView = 0`), since a new Play has nothing in it; the browser thumbnail still draws the grid, because `module == NULL` never reads `kbView`
27. **Fill** (slug `Fill`) — Auto-playing 8-channel drum sequencer (32HP, external clock): loads every `res/patterns/*.json` bank (canonical file first, so its first set stays the default) plus user banks from `<Rack user dir>/SignalFunctionSet/patterns/`. One internal **pressure** value accumulates per bar and vents as a fill, driving both the intensity tier (sparse/main/lift, phrase-latched) and a seeded variation layer; the EXTRAS knob is a hard cap on engine-added notes and each set's `vary` limits how far its identity may bend. Playback is **clock-driven** (steps fire on CLOCK edges, `clocksPerBar` measured between BARs) so it freezes the moment the clock stops. Five-tab display (PATTERN · GENRE · REGION · USER · FAVS); favourites persist plugin-wide in `fill-favorites.json`; drum-patterns.com `.txt` exports import natively. Per-channel gate/velocity/accent + NUM/DEN outs feeding Meter's "Time signature CV absolute"
28. **Chime** (slug `Chime`) — Eight-note resonating drone machine (28HP), after a xylophone whose resonator tubes rotate beneath the bars: each note has a semi-free bidirectional LFO ("tube rotation") and blooms as its tube swings through centre. Excitation is a continuous **bow ↔ strike** blend (struck at every centre crossing — two per rotation, as the mechanism gives); RELATE sets how the eight rates relate (ramp / stepped / random / **ripple**, where a crossing excites its neighbours and blooms travel down the row); per-note weight = strike probability, per-note swing attenuator trades arc width for strike rate. Pitch **latches at note boundaries**, so retuning never bends a sounding note. 8 tube-LFO CV outs, 8 audio outs, stereo mix, poly V/OCT + GATE
29. **Crystal** (slug `Crystal`) — 3D echo chamber shaped like a real crystal (28HP). Sixteen habits built as intersections of half-spaces from symmetry-expanded Miller-index normals (cube {100}, octahedron {111}, dodecahedron {110}, sphalerite tetrahedron, pyrite {210} pyritohedron, quartz, the low-symmetry systems) ordered simple→complex, ending in four **clusters** — several whole crystals intergrown, so a ray can be trapped in one point or wander between them. Traced by **letting rays loose** (7 rays × 26 bounces per emitter, deterministic fan): every wall strike sheds an echo toward each of four interior listeners = the **quad outs**. Tracing runs on a worker (~50ms) and the audio thread adopts the tap set with a crossfade; per sample it reads a multitap delay, six recirculating "pockets" per emitter, and an FDN tail sized by Sabine on the crystal's own volume/area. CHAMBER keeps real acoustic timing, **DELAY** keeps the geometry's arrival ratios but stretches them to musical times (SIZE = delay time). Two emitters (stereo in → quad out) navigable by X/Y **velocity** CV; internal exciter is Chime's struck bar, so fully dry is a bare resonator. Rotation is camera-only

30. **Loom** (slug `Loom`) — Eight-string resonator (28HP). Each string is a digital waveguide: delay loop for pitch, in-loop lowpass, a 4-section allpass chain for stiffness, and a comb on the **output tap** for pluck position. Filter phase delay is evaluated **exactly at the string's fundamental**, not at DC, or the strings run sharp. **EXCITE is a continuous axis** — HAMMER · PLUCK · BOW · WIND as nodes; at a pure node the code path (including how many random numbers it draws) is identical to the single-exciter version, so pluck and hammer stay **bit-exact**. **Bow** = Smith friction curve, and three things make it work everywhere rather than only where it was tuned: (1) the curve's input is **normalised by the string's own envelope**, so its operating point does not drift with pitch/decay/damping; (2) a **pressure regulator** holds the string at a target amplitude — an unregulated friction model settled anywhere between silent and pinned to the clamp, taking up to 6 s to get there, and *every measurement taken before ~5 s is measuring the build-up, not the tone*; (3) the regulator drives **force, not bow speed**, because the friction curve is non-monotonic in speed and a controller pushing on speed sails past the peak. Bow speed sets loudness, not whether it speaks; **hair noise** is load-bearing (without it the string locks to its sub-octave). **WIND** is an aeolian harp: vortex shedding drives a *narrow* band that **moves with the gust** (Strouhal), so the harp climbs and falls between partials — fundamental ~26 dB down, dominant partial roams 3→8. A fixed band just sounds like a filtered bow. **DAMP is floored at 10× each string's own pitch**: as an absolute cutoff it filtered a high string below its second partial, and with so few partials left the pluck-position comb's null (near the 4.5th) removed what remained — a dark high bowed string made almost no sound. **COUPLE**: string *motion* (not the combed pickup, which peaks at +6 dB and howls in a loop) feeds a bridge bus; each string trades a band-limited fraction, `x += k·(bus − ownLowpassed)`. Only the transmitted band is damped, the in-phase mode has gain 1 (unconditionally stable). Ceiling **0.06** — 0.35 cost 89% of the sustain and bought *less* ring. Output is **soft-clipped** (linear to ±6 V, asymptotic to ±10): eight bowed strings have a crest factor no pluck approaches. Display is the instrument: PLAY strums with the mouse (Y = where along the string), six tabs edit one attribute per string by height. 8 gate ins + poly VEL, 8 string outs + stereo mix, 12 arpeggio patterns. **In Auto a mono GATE with no V/OCT steps the pattern** rather than strumming (2026-11: every gate strummed whatever pattern was selected), and takes over from the internal rate when CLOCK is unpatched; the Strum pattern still strums, and off Auto a mono gate still does. **GATE + V/OCT are polyphonic** (2026-10): in NEAREST each GATE channel is a note at the V/OCT channel beside it, on the nearest string no other channel is holding or still ringing (`nearestString()`, `chanStr[]`), so a chord or a picked pattern sounds on separate strings instead of re-plucking one; a STRUM is the whole instrument and stays on channel 1; VEL follows the GATE channel when GATE is poly. All sixteen gate triggers run every sample (0 V where the cable has no channel), because a Rack trigger first read high does not fire. Mono patches render bit-identical to before. `tools/loom-poly-harness.cpp`. **Known gap:** strings tuned near the very top (+36 st ≈ 523 Hz) bow much quieter than the rest.
31. **Key** (slug `Key`) — Quantizer that takes its key from the patch (14HP). Reads **ROOT** (1V/oct, semitone-quantized) and **SCALE** (1V per scale) in the plugin convention, so one key change travels to Arrange, Note, Chance, Muse, Fugue, Loom and this together. Four channels, each **polyphonic** (16ch), all sharing one key. **Each channel IS a scale** (columns MAIN / SUB 1 / SUB 2 / SUB 3; `subFor(c) = c`, and `SUB_PARAM` is retired in place since 2026-09, when a poly IN per channel made choosing redundant). Per channel: IN, TRIG, **OFFSET** (scale *degrees* by default, so +2 moves two steps up the scale and stays in key; semitones via the menu), OUT. (Per-channel **CHG** triggers were retired with the 2026-08 panel: the enum slots stay, because outputs serialise by index.) A **TRIG per channel** (polyphonic: trigger channel N resamples voice N, a narrower cable repeats its last channel) turns it into a sample-and-hold; the old global TRIG_INPUT is retired in place. **IN and TRIG both normal left to right**, and any new cable breaks the chain from that point (X.X. reads 1-1-3-3). The two together are the patch that motivated both: one pitch and one clock into channel 1, four sub-scales and offsets off the same line. **Three SUB-SCALES** filter the selection, stored as masks over the parent's **degree indices** rather than absolute pitches — so `{0,2,4}` is a triad in Major (C E G), still a triad in Minor (C D♯ G), and follows the root (D♯ G A♯ in E♭). A sub-scale is a *role within the key*, not a set of notes; an empty one falls back to the parent rather than muting. A menu option, **"Sub-scales may leave the key"** (off by default), makes the out-of-scale cells clickable so a sub-scale can carry an accidental. Those picks live in a **second store, `subChrom`, as semitone offsets from the root** rather than degree indices, because a note chosen for being outside the scale has no degree to be stored as: they transpose with ROOT and do *not* follow a SCALE change. A ring round the cell marks one on screen. The option is inert on a non-12-tone scale, where there is no chromatic to pick from. **Degrees are capped at `KEY_MAXDEG` = 256 and the sub-scale masks are `DegMask` (four 64-bit words), because the cap was hit twice** — 24, then 64, each time by a real Scala file (a 79-note MOS of 159-tET came in at 64 and lost its top quarter of the octave to one dead region) — and each time the mask type was the second limit hiding behind the first; a patch that stored one integer per mask still loads. In the strip state the sub-scale cells sit at the same pitch-linear x as the degree lines above them (uneven on a just scale, and correctly so) and are bars most of the row's height, and the footer names a note by degree and repeat (`31 (5)`) rather than the nearest 12-tone name. **Scala (.scl) files load** from the menu and occupy SCALE index `NUM_SCALES` (0..18 stay exactly the canonical list, so cross-module SCALE CV is unaffected); cents *and* ratios parse, and the **period need not be an octave** — Bohlen-Pierce comes in as 13 degrees repeating at 19.02 semitones (3/1). The parsed scale is saved into the patch alongside the path, so it survives the file moving — and **the file wins when it is still there**: `dataFromJson` re-parses the path when it resolves and only falls back to the saved copy, because a copy saved by an older build with a lower degree cap was truncated and reloaded truncated forever. Menu items **Sub-scales: every degree** (`DegMask::fill()`, and NOT a 32-bit constant — that dropped degrees 32–52 of Fokker's 53), **Reset sub-scales** and **Revert keyboard to the selected scale** act on the masks directly. **Nothing here is a 12-bit pitch mask**: Harmonic series, Pelog and Slendro carry fractional intervals and Scala can carry anything, so the quantizer works in "semitones within one period" against real floats. The screen has **two states, and shows one or the other** (`Key::chromaticKey()`): the **keyboard** when the period is 12 semitones and every degree lands within a cent of a semitone, otherwise the **region strip**. Harmonic series, Pelog, Slendro and every Scala file therefore get the strip, which is linear in pitch across one period so the gaps between its degree lines *are* the snap regions — the keyboard could only round them. The keyboard is drawn from **C whatever the root is** (you read a keyboard by its shape), 5 upper and 7 lower circles on a 13-slot grid whose gap is the missing black key between E and F, with the root marked by an inset dot. The three sub-scale rows sit under it as **12 chromatic cells aligned to their own note** in the keyboard state, and as **one cell per degree** in the strip state. Clicking a key forks a **custom mask**; clicking a sub-scale cell toggles the degree at that pitch class, or the chromatic pick when free mode is on. Screen geometry is transcribed from `design/Key/*.svg` in the design's own 760x480 units and scaled once, because the panel's screen is the same ratio. Hysteresis (menu, default 12 cents) is abandoned whenever the key *or the channel's sub-scale* changes, or a held note would survive outside its new scale. **Key is the master key control**: **ROOT OUT** (1V/oct) and **SCALE OUT** drive every other module's ROOT/SCALE inputs. SCALE OUT is **polyphonic** — channel 0 is the plain 1V-per-scale index every existing module already reads (they all call `getVoltage()`, which returns channel 0 regardless of channel count, so the extension is invisible to them), channel 1 is the period in volts, and channels 2+ are the degrees as 1V/oct offsets from the root. That is how a microtonal or Scala scale reaches another module at all: the index rides on channel 0 as a lossy summary (the nearest canonical scale by pitch-class content — Pelog resolves to Phrygian), and the real scale rides behind it. Key's own SCALE **input** reads the extension when present, so Keys chain and the whole key crosses intact, non-octave period and all; a stray poly cable is validated and rejected rather than misread. 14 degrees max (16 channels less index and period). See `docs/conventions/scales.md`.

32. **Slide** (slug `Slide`) — Electric lap steel (26HP). Eight waveguide strings stopped by a **steel bar** rather than frets. The bar is one rigid object lying across every string, so it moves them all by the same ratio and the tuning's intervals survive — which is why lap steel lives in 6th and 7th tunings (C6, E7, E13, A6): a straight bar is already a chord. **SLANT** angles the bar across the strings, the technique that gets major, minor and dominant voicings out of one tuning without retuning; it is the reason this is its own module rather than a glide mode on Loom. What makes it read as a slide rather than a pitch bend, in order: (1) **GLIDE is rate-based, not time-based** — a hand crosses the neck at roughly constant speed, so a twelfth takes 2.4× as long as a fifth; nearly every synth portamento is constant-time-per-interval and that is most of why synth glides don't sound like slides; (2) *(a SCRAPE model was tried twice — bandpassed noise, then an impulse train at the winding-crossing rate — and dropped: the physics is right and neither sounded like a bar on a string; the param is retired in place so indices do not move)*; (3) the **pickup is fixed in space** while the speaking length changes, so its position as a fraction of the string runs 14%→48% up the neck and the comb null walks from the 7th harmonic to the 2nd — the tone hollows as you climb (Loom's comb is a fixed fraction, right for a fretted instrument and wrong for this); (4) the bar is a **lossy, mass-loaded termination**, returning less treble than a fret clamping against wood; (5) vibrato is a **rocking** motion, wide and centred on the pitch rather than bending up to it. The "body" is a magnetic **pickup**, not a soundboard: a resonant lowpass (coil inductance against cable capacitance) with TONE moving the peak 1.6–6.2 kHz, then amp DRIVE. Display is a **fretboard lying flat** — strings horizontal, logarithmic fret spacing, the bar drawn as a line whose *angle* is the slant, and the segment behind the bar drawn dead. Drag the bar with the mouse; hover across the strings to pick them. Clocked fingerpicking **rolls** (forward, backward, alternating, pinch…) — and a **mono GATE is one stroke, never a strum**: the solved string in melody mode, otherwise one step of the selected roll, since an unbidden eight-string strum is something to ask for (pick the Strum pattern) rather than something that should happen to you. Poly GATE/VEL, stereo mix + 8-channel poly out. Shares `src/waveguide.hpp` with Loom. Signal chain: a **volume pedal** (SWELL per note, plus a VOL input) that swells in *past* the pick attack — the missing transient is what makes a steel cry, and it is the one thing a slide model can do that a portamento cannot fake; **COUPLE**, Loom's bridge bus ported over, for the sympathetic halo Slide previously had none of; and a menu **pickup character** where Horseshoe adds a broad midrange band under the coil resonance, because bark and honk is a wide lift and no single resonant lowpass makes one wherever you put its corner. **LEGATO REACH** (menu) is how far the bar will travel to keep a held note on the string it is already sounding on, in frets, before it gives up and crosses. It exists because a steel player does not lift the bar for a note that arrives while the last one is still ringing, they move it, and that is where the cry comes from. It also fixes a real bug: **nothing in Slide picks on a note change** (every `pick()` comes from a gate edge, a roll, the mouse or Slide X), so when the solver moved a held voice to another string, that string had no energy in it and the string still ringing got dragged to whatever pitch the new bar position gave it. Measured on a held C major scale in C6, the last three notes came out a third and a fifth flat. A forced cross now re-picks. The control is a **reach in frets, not a weight**: the first attempt lerped a stickiness factor into the cost and saturated by 0.5, so half the knob did nothing — the same failure as Slice's SHAPE. As a budget it sweeps properly, taking a leaping line from 7 string crossings to 0 and bar travel from 5 frets to 21 across its range, while a stepwise line correctly stays on one string above about 1 fret. 0 is the pre-2026-08 behaviour. Bar travel is an **S-curve scaled to the distance** — a fixed deceleration window makes a short move all ease and a long one a hard ramp with a nub on the end. Auto-play rolls carry **per-step accents** — the thumb is a heavier finger than the index, so bass strokes land harder and the stroke that starts a roll hardest; DYN brings in that shape first and note-to-note jitter second, because jitter alone humanises when the accents fall but not what shape they make.

33. **Slice** (slug `Slice`) — Cuts a stereo stream onto a grid and reworks each piece (22HP). Sixty seconds of audio go into a circular buffer (30 / 60 / 120s on the menu, which matters because REACH counts up to 32 bars and at 120 BPM that is 64 seconds — with the old 30s buffer two thirds of that knob's travel was unreachable; 120s costs 44MB at 48k and 176MB at 192k, per instance, which is why it is a choice). **Resizing hands the buffer over rather than reallocating in `process()`**: the UI thread builds the new vectors, the audio thread takes them with a `std::vector::swap` (a pointer exchange, no allocation), and the widget frees the old memory on the next frame; a grid of slices runs over it, 10ms to 1s each, free-running from LENGTH or measured from CLOCK (which then takes over, and the screen tags the readout CLK or LEN so you can see which is in charge). The clock rate runs /8 /4 /2 **x1** x2 x4 x8 with x1 dead centre. **WHAT happens and HOW OFTEN are two knobs, not one**: EFFECT picks one of seven (**cut · swap · delay · shuffle · reverse · repeat · pitch**) or MIXED to rotate through them, and **RATIO** says how often it fires, as one slice in N (1/2/3/4/6/8/12/16). Two earlier designs were wrong and are worth remembering: seven per-slice probability weights gave the same undifferentiated scatter at every setting, and replacing them with twelve named patterns welded the two questions together so most effects were stuck at one rate. The last slice of each group fires, so the effect lands on the approach to the downbeat. **It is zero-latency when it passes through**: a straight slice is read from the write head sample for sample, but you cannot reverse a slice you are still recording, so the transforms that need a finished one reach back a slot and work on THAT (reverse plays the previous slice backwards, pitch plays it slowed). **REPEAT stays live** — it plays the first 1/N as it arrives, then loops what it captured. It is also the only transform that splices *inside* a slice, so it is the only place a click can come from that the edge fades do not cover: the menu's **Repeat splice** is **Clean** (a 1.5ms raised cosine either side of the wrap, measured to cut the discontinuity from 5.9V to 2mV) or **Dirty** (leave it, because the click is most of what makes a stutter sound like a stutter rather than a loop). The splice fade is deliberately NOT the SHAPE curve: hiding a discontinuity inside a slice is a different job from shaping its edges, and it should not change character when the edge shape does. **WINDOW is how much of the slice is window**, expressed as a fade time: 5ms at the bottom, **half the slice** at the top, with the tooltip reading milliseconds rather than a percentage. It ran to a fixed 200ms ceiling until that ceiling turned out to be holding two different ideas apart. A fade is an *edge taper*, and the curve of an edge taper is nearly inaudible — the ear hears how long it is, not what shape it is. A window function is the *whole arc*, nought to one and back, and choosing between Hann and Gaussian only describes something real when the window spans the thing it is windowing. With the ceiling in place a 940ms slice at WINDOW maximum still kept a 540ms plateau, so the two half-curves never met: every setting was a Tukey window with a short taper, SHAPE only ever got to bend the taper, and five window functions were never allowed to be windows. That is why they all sounded the same. Clamped instead to half the slice, the top of the knob is a true window and the shapes separate completely — measured over a 940ms slice they run 19/29/36/42/55% of it above -20dB and 5.2dB apart in energy, where at a 48ms fade the same five sit within 0.004 of each other. WINDOW therefore sweeps from *declick* (SHAPE correctly irrelevant) to *grain envelope* (SHAPE decisive). Past half the slice the two fades would overlap and it would never reach full level, which is a volume drop rather than a window. It used to run from 1ms, which was wrong twice: a 1ms ramp is a quarter cycle at 261 Hz, so no curve is distinguishable from a hard edge down there — no curve was distinguishable from a hard edge, so the shape control had nothing to say at the bottom of its range — and the bottom of the knob was an unusable setting that looked like a legitimate one. There was briefly a longer floor for edges that gate to silence and a shorter one for edges that splice between two pieces of audio; the distinction is real, but 5ms serves both, so one number does it and there is no conditional left to get wrong. An edge with nothing to hide still gets no fade at all. **SHAPE picks the window, and there are only three of them.** The control was wrong three times, each one level deeper. Square returned 1.0 unconditionally, so one position of a *shape* control silently switched the whole envelope off — a hidden mode, not a shape, and it cost an afternoon of chasing a click that was a setting. Its replacement was *inaudible*: Gaussian(σ=0.4), Hann and smoothstep sat within 0.01 of each other. Respacing them by gain ratio did not help either, because a 27dB ratio between two silences is still silence — the honest metric is where a curve crosses into audibility, not how it compares with its neighbour. The actual mistake was a category error, and the fix is the WINDOW change above: a fade is an *edge taper* and the ear hears its length rather than its curvature, where a window function is the *whole arc* and its family name only describes something audible when the window spans the slice. Once they are genuinely windows, what separates them is **width, not pedigree**: Blackman, Hann, Sinc and Log are all wide smooth arcs, keeping 70/80/91/97% of the slice above -20dB, which is four names for one window. Gaussian stands apart only because its σ is narrowed to 0.22. So the set is three real widths and nothing that merely sounds like a fourth — **Gaussian** (47% of the slice loud, a blip in the middle of its slot), **Hann** (80%, the classic arc), **Log** (97%, nearly the whole slice with the corners taken off), a weakest gap of 17 points against 5.8 for the pair that was cut. Gaussian is shifted and rescaled so it truly reaches zero, since a Gaussian never does and starting at 0.044 is a step of 0.044; Log is a cubic attack, nearly immediate as a taper and near-rectangular as a window, and is the honest version of what Square was reached for. The screen header states the two fade lengths actually in force. DEPTH crossfades the altered slice against the straight one. **REACH is a COUNT, and the parameter itself is one** — 1..32, snapped, of steps or of bars once BAR is patched, with a `SliceReachQuantity` swapping the unit so the tooltip reads "8 steps" or "2 bars" rather than a percentage. One range and only the unit changing, because two ranges would leave three quarters of the travel dead in bar mode. As a percentage of thirty seconds the knob's whole lower half rounded to the same slice and no position on it named anything. Thirty-two bars at a slow tempo is still longer than the buffer, so the screen shows `7/32 bars` when the request is being capped rather than printing a reach that is not happening. **The screen is anchored to NOW**: the write head is the right-hand edge and the window is exactly REACH wide, with peaks read out of the buffer at whatever resolution that needs, the slice grid ticked along the foot, and a line back to where the current slice was fetched from. Drawing the whole buffer with a sweeping cursor showed where in an array you happened to be, which is a fact about the implementation. Under it, **one pane per channel, five seconds each, now at the right**, carrying both signals for that channel but drawn differently on purpose: **blue filled is what leaves the jack**, orange outline is what came in. Both were filled at first, and CUT at full depth then showed a fat orange waveform against complete silence — a display that draws a signal you cannot hear as though you can is worse than no display, so only the audible one is solid and the source it departed from is a line. The trace is the real output, post-DEPTH, not the pre-mix wet signal. Everything is drawn as a **filled envelope, the way Phase draws a sample** (peak along the top, back along the bottom, closed and filled); a column of separate bars reads as a bar chart rather than as a waveform. FREEZE stops the write head, and straight slices then loop the last REACH of audio (`frzPos`, running under every slice so straight slices stay continuous; the join where it goes round is declicked). LINK (menu; it came off the panel to make room for WINDOW) pairs the channels (default) or gives the right its own source. The panel departs from the plugin's pot-over-jack pairs: **screen on top, controls in the middle, every jack in two rows of eight at the foot** with the outputs on a plate — Slice has twelve inputs and only five modulate a knob, so pairing would scatter the audio and clock jacks among the controls. Verified against the real table: all eight effects fire at all eight rates, exactly 48/n times in 48 slices.

34. **Sigma** (slug `Sigma`) — Additive voice after the Crumar
GDS (16/32/64 partials, 16 voices). Named for the summation sign: nothing here
generates a waveform or filters anything away, the output is a sum of sines and
every control is a statement about what enters that sum. (Called `Prism` until
2026-08 — the wrong metaphor, since a prism *splits* a beam where this
*assembles* one, and `Prism` is already a plugin brand in the VCV Library.) The
GDS gave each oscillator a 16-stage amplitude *and* frequency envelope plus two
velocity-interpolated envelope sets — 512 breakpoints per voice, which is why it
needed a $30,000 computer to program. The bet here is that the behaviour
survives **two numbers per partial**, envelope **depth** and **rate**, because
what makes a struck tone sound struck is that high partials die *sooner*, not
merely quieter. **Every macro is a curve across the partial index**: TILT spreads
level, STRETCH spreads pitch (`f_n = n·f0·√(1+B·n²)`), WIDTH spreads pan, ENV
SPREAD spreads envelope start time so the tone blooms upward or the highs speak
first and the fundamental builds underneath. Velocity **morphs between two
complete spectra** rather than scaling one. Screen is five tabs over one shared
spectrum (LEVEL/SOFT/PITCH/DEPTH/RATE) plus a bipolar 4×6 mod matrix (LFO1-3 +
ENV → level/pitch/pan/tilt/stretch/cutoff), a one-cycle scope and a pan block.
Fourteen context-menu presets, grouped by the mechanism each exercises rather
than by timbre — a preset is the cheapest way to find out whether a control
works, and Marimba is what exposed the PITCH tab spanning two cents.
**The clicking was the note-on, not the attack**: `g = V.mEnv` is the VCA and a
note-on zeroed it outright, so retriggering a still-sounding voice threw the
output to silence in one sample — measured at 0.55–0.94 of full scale on
thirteen of fourteen presets. The envelope now re-attacks from where it already
is. Second cause: the ENV RATE spread was multiplying the **attack** as well as
the decay, though it means "highs die sooner" — a 64-partial Gong's top partial
opened in 92 µs, far under one cycle of anything it was playing, and an envelope
segment shorter than a cycle is a step. The spread is now confined to decay and
release. Verify with `tools/sigma-envelope-harness.py`, which extracts
`advance()`, `loadPreset()` and the note-on block **verbatim** from sigma.cpp and
fails loudly rather than testing a stale copy. **CPU (2026-10-21, `tools/sigma-bench.cpp`, every preset with a held chord and a melody stacking to 16 voices):** the per-partial envelopes are `sgEnvBlock()` (advance() with its divisions hoisted and its switch written as arithmetic: with `?:` the compiler loaded each stage's inputs behind a branch per partial) and the oscillators `sgOscBlock()` (a polynomial sine, no table gather), both restrict-pointer free functions kept out of line; an LFO with nothing routed to level/pitch/pan skips its per-partial sine; and an envelope routed ONLY to CUT re-evaluates just the lowpass gain per sample (`sgFilterBlock()`) instead of the whole per-partial resolve. 64 partials x 16 voices 12.2% → 8.2% of an M4 core, CS-80 6.4% → 2.0%; every preset renders within −125 dB of before except CS-80 (−58 dB, level and octave bands unchanged: its LFOs now update every 16 samples, as everywhere else). **A routed envelope forces a per-sample resolve only while it is FAST** (`SG_ENV_FAST`, the whole range in under 20 ms; issue #14, 2026-11): every attack, decay and release used to, and a mono gate's notes spend nearly all their time in those stages, so ENV->PAN with a 1.4 s release cost each ringing voice five times as much (13% of a core at 12 voices, now 2.8%, render within -83 dB). ENV routed ONLY to CUT keeps its cheap per-sample filter path at any speed, so Acid and every preset render bit-identical. **Voices** (menu, `maxVoices`, saved as `"voices"` only when below 16; issue #14): allocation searches only the first N voices, and a held voice taken by a newer note marks its old channel `chanVoice = -2`, which waits for its gate to fall rather than taking the voice straight back. At 16 the render is bit-identical to before. `tools/sigma-voices-harness.cpp`. Spec in `docs/sigma-design.md`.

35. **Wheel** (slug `Wheel`) — Drone instrument after the
hurdy-gurdy (42HP; wheel + globals on the left, six voice columns on the right,
`VCVSlider` faders as in Sigma). `res/wheel.svg` is the **designer's Figma export** and carries its own outlined
labels, so the widget places components only — NO `sfs::PanelLabels`. Its guides
are colour-coded: **pink #FFDFDF = jack, blue #C3E8FE = trimpot, green #C3FED5 =
latch, grey stroked rect = VCVSlider**, and the colour is scaffolding that MUST
be stripped before shipping (`figma_panel.py strip`; `grid` reporting 0 guide
circles is how you know). Two traps beyond the skill's own list: **normalize is
every time, not once** — the header reverted to raw px the moment the designer
re-saved, and Rack then read the module as 853mm wide and screenshotted blank;
and **the art's labels sit 7.7mm ABOVE their control**, which geometry alone
cannot tell you (each row is also 6.3mm below the previous control) — what
settles it is that five label rows for five control rows only works one way
round. Read the other way, four of ten per-voice positions come out wrong. Each
voice is a **three-sub-column block** at 1HP spacing: latch on the centre, then
DEG/LEVEL faders, PHASE(DECAY)/PRESS and OCTAVE/WAVE trims, and DEG/LVL,
PHASE/PRESS, GATE/WAVE jacks.
Per-voice **degree CV is 1V PER DEGREE, not 1V/oct**: a degree offset stays in
the key, and moving a drone by a semitone is not something a hurdy-gurdy can do. Five drone voices, of which **voice 1 is locked
to the root**, plus a **trompette**. The identity is that **one rosined wheel bows every
string at once**, so nothing is independent of anything: the wheel is eccentric,
its rosin uneven, and it has a **seam** where it was joined, and every revolution
imposes the SAME ripple of level and brightness on every voice together. Five
oscillators with five LFOs sound like an organ; five sharing one slightly
irregular modulator sound like one object being played by one person.
Sawtooth-anchored polyBLEP oscillators rather than waveguides — Loom already owns
bowed strings here, and the character comes from the wheel. **Hurdy-gurdy rhythm
is counted in strokes per turn** ("quatre coups par tour"), so CRANK is the tempo,
COUPS the subdivision, and the pattern is a clickable ring of slots on the rim;
CLOCK locks one revolution per pulse. **The dog fires on stroke STRENGTH, not on
d(speed)/dt** — the acceleration threshold this was designed with measured
unusable three ways (60% of the DOG knob dead, the weak strokes never firing at
any setting, and cranking *faster* silencing the dog, because closely-spaced
strokes land on a speed envelope that has not come back down). **Per-stroke
accents are load-bearing**: with every stroke identical DOG can only be a mute
switch, and the ±9% jitter turns each crossing into a band where a stroke fires
*sometimes*, so DOG sweeps buzz density continuously. A coup also **swells every
drone**, which is half of why the accent lands. **Two amplitude faults, both found by measuring rather than by
listening harder**: RIPPLE was scaled to a 1.5 dB wobble at its default and 3.5
dB at maximum (a full range of travel with almost no consequence over it), and
the dog fired correctly but *could not be heard* — the buzz chopped the
trompette's amplitude, which is right, and then left it at its drone level, one
voice of six. RIPPLE now runs to a 25 dB swing and takes brightness with it (the
more audible half of what wheel grip varies); the buzz gets a +10 dB surge, a
`tanh` drive and a lower rattle so it reads as a brrap. **The per-voice input is
a GATE, not an envelope** — on the instrument there IS no envelope, the string is
against the wheel or it is not, and the onset shape belongs to the wheel: `SWELL`
(8ms–1.2s) is that shape. **The onset is a hand, not an exponential**: a one-pole
slew starts at its MAXIMUM velocity, which is the one thing a hand cannot do, so
the contour is a minimum-jerk profile (Flash & Hogan 1985, `10t³−15t⁴+6t⁵`,
measured opening velocity 0.0000/sample against a one-pole's 0.0026), it
**overshoots and settles only when it moves fast** (+17.6% at an 8ms press,
+4.9% at 200ms — overshoot is mass, not intent, and it is the bite at the start
of the note), it is scaled to the distance moved, and it jitters ±12% so no two
presses are alike. Two contours, because they are two acts: the GATE is a hand
pressing (SWELL long, overshoots), the LATCH is shimming a string off the wheel
(discrete, 25ms, no overshoot) — folded into one, a slow gate made lifting a
string take a second. **The LED follows the LATCH, not the gate**, so a gated-off
string keeps its panel LED lit and goes dark only on the screen. **No per-voice 1V/oct**: the degree offset is the
authentic control, and ROOT/SCALE move all six together as a key change does.
**TEMPER** snaps the voices to just ratios — and it *looks* broken on a traditional voicing without being so: 12-TET is already within 2 cents of just at the fifth and exact at the octave, so on a drone setup of roots, octaves and fifths (which is what a hurdy-gurdy IS) only a third or sixth moves at all (±14–16 cents; measured, harness mode 6), and the readout therefore states what TEMPER is DOING (`JUST 14c` / `JUST 0c` / `EQUAL` / `SCALE`) rather than what it is set to. Beatless, as the instrument is tuned by ear, and it is also what
makes PHASE hold still (a 12-TET fifth is 1.4983, so relative phase rotates about
once a second and a static offset is inaudible); it goes **inert on a non-12-TET
scale**, as Key's free-sub-scale option does. SCALE reads **Key's polyphonic
scale bus**, so DEGREE wraps rather than clamps and OCT adds the *period* rather
than 12 semitones. Three ways to quieten a voice doing three different jobs:
LEVEL is the mix, **PRESS** is how hard that string sits on the wheel (timbre
before level — a barely-touching string slips and gives rosin instead of tone),
and **ON** is lifting it off, which is discrete because shimming a string is. The
per-voice **ENV drives PRESS**, not a VCA, because pressing a string onto a wheel
gives attack timbre. Display is a **literal perspective render** drawn on the faceplate with **no
screen** (which inverts the palette: the display blue is built to glow out of
#1a1a32 and vanishes on #f0f0f0, so it is the panel's greys with orange for a
buzz). **THE WHEEL'S PLANE IS PERPENDICULAR TO THE STRINGS and its axle is
PARALLEL to them** — the axle is the crank shaft up the instrument's long axis.
Not a stylistic point: bowing needs the contact surface to move ACROSS the
string, the rim's velocity lies in the wheel's plane, so a wheel turning in the
strings' own plane would rub ALONG them and never speak. Two earlier renders had
exactly that (a hamster wheel) and looked plausible. **Only the visible 117° arc
is drawn**, emerging through a slot in the soundboard — the rest of the wheel is
inside the body, and drawing the whole disc spent the picture's height on a part
nobody can see. It is a **solid** (tread band, filled near face, slot lip stroked
back over it), not a wireframe: a wireframe read as a cage, and with the far half
faded as a spiky mass. Strings are **parallel** (perspective spreads the near end
1.8x over the far one — no fan needed) and **not evenly spaced** (outer gaps
3.3x the inner, as on the instrument; an even comb is the one thing that
immediately looks synthetic). **Up is lifted and a lifted string stays visible**
at 0.42 alpha — drawing it as nearly-nothing says "gone" when it means "off the
wheel". Reading a viewpoint off a drawing needs two things and neither is the
transform: a circle only tells you its viewing angle by how much it is SQUASHED
(a 0.85-aspect ellipse read as seen-from-below however correct the maths), and
depth has to actually be DRAWN (a flat-coloured rim with the ramp clamped said
nothing about which side was nearer). The stroke pattern is a static unwrapped
strip, not marks on the rim (marks that turn with the wheel are moving click
targets), and **the strip IS the coup mechanism drawn**: bar height = that
stroke's strength from its metric position, dashed line across = the DOG
threshold, whisker = the stroke jitter, stub = a muted slot. It was a row of
identical ticks, which is why the mechanism read as arbitrary — TWO things take
strokes away (the pattern, and DOG thinning it by accent) and the strip showed
neither. Cranking faster grows every bar, so the technique is visible too.
Verify with `tools/wheel-dog-harness.py`, which extracts the crank/coup/dog block
and `rippleAt()` **verbatim** from wheel.cpp and fails loudly rather than testing
a stale copy. Spec in `docs/wheel-design.md`.

36. **Kit** (slug `Kit`) — Struck membrane, modelled mode by mode (22HP). A drum head is a 2D wave equation on a disc and its solutions are the Bessel modes `J_m(j_mn·r/R)·cos(mθ)`, so rather than run a mesh, `src/membrane.hpp` runs **one resonator per mode** — cheaper, and it puts every playable parameter in plain sight: strike position is a per-mode gain evaluated in closed form, and MUFFLE is the same evaluation used subtractively. **The one thing to know about the parameters:** for an ideal membrane `f = (c/2πR)·j_mn` with `c = √(T/σ)`, so radius and tension scale every mode by the same factor and leave the RATIOS untouched — SIZE and TENSION are acoustically one control, and shipping both would be shipping a duplicate. What breaks the scale invariance, and so what makes a small tight drum differ from a large slack one at the same pitch, is **bending stiffness (MATERIAL), the air cavity (AIR) and size-dependent damping**. Those are the reason SIZE is allowed to exist. AIR closes the BOTTOM rather than following the shell: at zero it is an open shell with a resonant head across it (tom, kick), wound up it bellies into a sealed bowl (kettledrum) — which is exactly what the harmonic series AIR imposes belongs to. Tooltips report **quantities, not percentages** (SIZE in inches and cm, EXCITER as "hard mallet, 3.4 ms contact", DECAY reading SIZE because it depends on it). **EIGHT INSTRUMENTS, ONE PANEL** (2026-09): `Kit::Inst inst[KIT_N]` each holds its own `sfs::Drum`, its own copy of every knob value (`v[PARAMS_LEN]`) and its own mic pair; the panel's knobs are a VIEW onto `inst[edit]`, pushed on a tab click (`editReq`, consumed in `process()` so knobs and slot switch together) and copied back every sample, so there is no change detection to get wrong. **Channel N of every cable is instrument N**: a poly GATE fires N from channel N (a MONO gate fires instrument 1 only, since one trigger firing eight drums is never what a mono cable means), and every other input reads `getPolyVoltage(N)` so a mono cable modulates all eight. **One poly OUT**: sixteen channels, instrument N on 2N/2N+1, which is exactly a cable, plus a stereo MIX pair on the old HEAD/WIRES ids (retained; outputs serialise by index) -- head and wires are summed per instrument. Pre-2026-09 patches load as instrument 1 with no migration: params were already restored, a mono gate still fires it, channel 0 is still its left, and the old L/R-on-0/1 stereo convention is instrument 1's pair. **Quiet drums cost nothing**: a drum whose energy has decayed out (below 2e-8 in the follower's units, after a 0.25 s hold past the strike so the mallet's pre-contact gap is not mistaken for silence) skips its mode bank, and the control-rate updates are staggered four samples apart. The screen's eight **tabs are the instruments drawn**: `drawHead3D` is parametrised by centre, radius and detail (12x36 for the main view, 8x24 for a tab) and the display's `S` pointer says which instrument is being drawn, so a struck instrument's tab rings while the main view keeps showing the one being edited; a level bar under each tab, on one baseline, is the kit's balance. `tools/kit-stereo-harness.py` extracts `struct Inst`, `pvc()`, `xin()`, `control(int)` and the strike line verbatim and still passes all three modes. **PolyKit In** (slug `PolyKitIn`, 35HP) is the expander to Kit's LEFT: fourteen columns (Kit's thirteen inputs, then `PK_PEDAL`, appended 2026-09 and the hi-hat pedal's ONLY CV, ±5 V over the knob) by eight rows (the instruments), every cell a mono jack, sent over `PolyKitMessage` each sample; inputs number column by column, so the PEDAL column's eight took the indices after the old 104. In Kit every per-instrument read goes through `xin(in, c, v)`: the expander's jack wins WHEN PATCHED, per jack, otherwise channel c of Kit's own poly cable, so a poly trigger from Fill and one hand-patched tension can coexist. The art is exactly 35 HP (2100 px); its background rectangle came out of Figma at the old 1953 px width and was widened to 2100 by hand. **STEREO** (menu, off by default) makes all three outs 2-channel polyphonic — L on 0, R on 1 — by tapping the head at **two points instead of one**. It is the first thing in Kit that makes the strike ANGLE audible: a disc is rotationally symmetric, so with one listening point only the radius is a tone control, and a second point breaks the symmetry. Mode k reads `J_m(j_mn·r_mic)·cos(m·(θ_mic − θ_strike))` — the same closed form the strike and the muffle already use. **Both mics sit at the same radius**, because an m = 0 mode is a **monopole**: no angular shape, so it reads identically at every point on the head and no placement can decorrelate it. Different radii therefore do not separate the monopoles, they only make one channel permanently 2.8 dB louder. And the monopoles are most of the sound — measured across the ten instruments, **69–93% of the energy is at m = 0**, which is worth about −12 dB of side with the fundamental dead centre. Honest (a drum's low thump IS mono in a real pair), but not an image. The image comes from putting the mics **in the air rather than on the skin**: each is at a different distance from the strike, so it gets its own arrival time and its own 1/r level, and on a struck instrument that transient cue is most of what the ear localises with. The drum therefore **moves when you move the strike** — measured at ±5.5 dB corner to corner — which no panner could fake. This is also the one place a drum's **absolute** size matters (everything else here is scale-invariant, which is the whole argument for SIZE and TENSION being one control): the speed of sound is not a ratio, so a 22-inch kick images far wider than a 6-inch splash. Three numbers are tuned by measurement, not taste (`tools/kit-stereo-harness.py`): the pair is **150° apart** (width flattens out past that) with its centre line **30° off the default strike**, because two points on a disc always have a perpendicular bisector and a strike along it is equidistant AND angularly symmetric — there are always two directions where the drum is dead centre, and that must not be where every instrument ships pointing; and the mics sit **0.7 radii up**, which is the level half of the image and almost none of the width. Level is matched to mono by **energy, not by the first sample** — the taps redistribute the strike across modes that ring for very different lengths, so an impulse match left the frame drum 7.9 dB loud. **The mics are dragged on the head**, not set from knobs — the panel has no free control, and more to the point how a pair sounds is a fact about where it is *relative to the strike*, which is the thing the screen is already showing. A press on a mark grabs it (tested before the strike, since the head is a play surface everywhere), the bottom line reads that mic's radius and angle while you hold it, and travel stops short of both the rim (every mode is nodal there) and dead centre (only monopoles exist there, so a mic in the middle is a mono mic wherever the other one is). Positions are saved with the patch; "Reset mic positions" restores the measured pair. Verified by `tools/kit-stereo-harness.py mouse`, which extracts the projection and the hit-test **verbatim** and requires the screen↔head round trip to be exact in both the flat and 3D views — this widget already inverted the flat projection once while the 3D view was showing. Delay and level latch at the **strike** and cross-fade over 2 ms; the mono path is **bit-identical** to what it was before stereo existed (harness mode `identity` puts both mics at the strike point and requires the stereo path to collapse exactly onto the mono one), and the two snare-wire sets run separate noise streams, since twenty strands are not one source. Mono sum loss is under 1.1 dB on every preset. The screen draws the head as it moves and you strike it with the mouse; TENSION redistributes the grid (taut pulls rings toward the rim), and the snare wires are **straight solid lines that buzz on strike** — a coil is the more accurate drawing and at this size it read as a braid round the shell, so the accurate one was the wrong one. **The default kit is Fill's eight channels in Fill's order** (KICK SNR CHH OHH LOW HIGH CLAP BELL; Closed hat, Open hat, Clap and Bell are presets added for it), so a poly cable from Fill plays the right drum on every channel; a right-click on a tab is that tab's own menu. Stereo pairs default ON now that the poly out always carries L/R. Ten of the fourteen instruments in the menu are the ones the engine was measured against, so they are also the fastest way to hear whether a change broke something. **V/OCT reference** (per instrument, `Inst::voctC4`, saved, off by default): off, 0 V is the drum as SIZE/TENSION tune it (the default kit spans 48 Hz kick to 309 Hz hats); on, 0 V = `dsp::FREQ_C4`, SIZE drops out of the pitch (keeps radius, decay, image) and TENSION is a ±fifth fine tune exact at centre. Only while that instrument's V/OCT is fed, so an unpatched jack cannot pull the kit to C4. **A retrigger adds to a ringing head**: `strike()` re-arms the mallet and re-latches the mic delays and never clears the mode bank, so a new hit meets a displaced head and two close hits can sum louder than one; no choke groups yet. **THE HI-HAT IS A SECOND ENGINE** (2026-09): `Inst::engine` is `HEAD` (`sfs::Drum`) or `HAT` (`sfs::Hat`, `src/kit-hat.hpp`), per instrument and saved; no "engine" key = a pre-hat patch, loaded as all membranes so it sounds as saved. The hat is round Q1 of `tools/hat-plate-harness.cpp` (two modal plates colliding at 8 points round a tilted rim, a statistical energy field above 5 kHz, loss that grows with amplitude; design and the seven listening rounds in `docs/kit-hat-design.md`), ported to flat arrays so the mode loops vectorise: 0.4 us/sample per ringing hat against the harness's 3.1. `Inst::useHat()` builds and calibrates it (~15 ms, it runs the model) BEFORE `engine` flips, so the audio thread never sees half a hat; it is rebuilt on a sample-rate change. **PEDAL_PARAM (appended) took HIT's place on the panel** — `STRIKE_PARAM` is retired in place, clicking the head strikes — and the art's HIT label was rebuilt as PEDAL from the art's own outlined glyphs (P from POLY OUT, D E A from DECAY, L from LEVEL). The Closed hat and Open hat presets are the hat engine, the same 14" pair differing only in PEDAL (`KitPreset` gained `engine, pedal`). Knobs on a hat: SIZE diameter (modes ∝ 1/D²), TENSION/V/OCT pitch, DECAY the clutch (max ring time), TONE brightness, EXCITER/WEIGHT the stick, MUFFLE a hand on the top plate, STRIKE X/Y bow or edge; AIR/COUPLE/RESO/BEND/wires ignored. The screen draws two plates on a rod (`drawHat3D`, top bell up, bottom bell down and tilted, gap from the engine's slewed pedal) in both views and on the tab; the mics are fixed and not drawn. Checks: `tools/kit-hat-check.cpp` (engine vs the Q1 reference on every measurement), the membrane harnesses skip hat presets, and every membrane preset renders identically to before the hat existed. **CPU (2026-09-24, `tools/kit-bench.cpp`)**: all eight ringing 7.0% → 2.6% of an M4 core, eight membranes (a 2.21.0 kit) 3.6% → 1.1%, idle 1.0% → 0.2%, with every membrane preset matching the old render to −85…−104 dB and the hat passing its reference check. What did it: the membrane's resonators are a flat `ModeBank` (decay folded into the rotation) so the stereo loop vectorises; `updateModes()`/`updateStrike()` are **memoised on their inputs** (the MetaModule port's idea, now on desktop) — a ringing drum only rescales for the bend, with a polynomial sin/cos, and the strike memo keys on `modesGen` because its level match reads `t60lo` (the MetaModule copy misses that and can leave the level stale after a DECAY/TONE change); **quiet instruments run `control()` every 1024 samples** (`Inst::ctlSet/ctlSpan`, the span passed to the hat's pedal slew); the hat's rim step is one gather/decide/scatter over **blocked contact shapes** (`hat4` vector extension, four modes by eight points) with a Gram matrix `G` reproducing the sequential model exactly, contact gaps computed when the pedal moves, and a 20 ms post-strike hold for hats (the membrane's 0.25 s covers its mallet's pre-contact gap, which a stick on a plate does not have). **Clap and Bell are still PROVISIONAL and known bad** (`tools/kit-voice-harness.py`): the mono pickup's double 1/ω tilt buries a plate's partials, nothing makes the clap's 3–4 bursts, and the bell's f0 tops out near 600 Hz with cowbell ratios. The fix is engine work, not presets — Stage 1 keyed to MATERIAL so every membrane stays bit-identical (contact stiffness includes the struck surface, output tilt follows MATERIAL, DECAY's stiffness multiplier raises the ceiling not the floor), Stage 2 per-instrument voice properties (strike count/spacing with jitter, noise band, octave) — and is waiting on a go. Mode table = zeros of `J_m` by bisection, reproducing 1, 1.594, 2.136, 2.296… to three decimals (the first generator scanned up from zero and "found" roots at x = 0.00002, because `J_m(0) = 0` for m ≥ 1 and rounding noise flips the sign there; `J_m` has no zeros below x = m)
37. **Trace** (slug `Trace`) — A paper loop and four brushes (34HP): draw four CVs, or let the patch draw them. Part Oramics, part chart recorder — the latter is why the read offsets are **per lane** rather than global. **Two things carry it, and neither is "a curve editor".** (1) **The transport is uncoupled from the brush.** Every draw-a-shape module is a static editor: you see the whole loop, edit it as an object, and playback is a cursor sweeping your artwork. Here the paper moves whether you are drawing or not, which makes it an instrument — and gives three behaviours for free, decided by nothing but where the mouse is: left of NOW you edit what just played, right of it you compose the future with lead time, on it you perform. (2) **Ink is a second dimension**: the brush lays down weight as well as position, so each lane carries two signals; ink accumulates over passes and pools where the line sits still, which makes the thickness track "how settled is this line" — sustains heavy, transitions light — with nobody drawing it. Events come from the **shape, not the value**: each lane classifies its slope as up/down/flat and fires on the transitions, so a scribble makes notes where it turns around and no quantization is involved. The paper is a **length, not a duration** — LENGTH sets how many cells go round, SPEED how fast they pass, so speeding up shortens the loop rather than compressing what is on it. **The brush cannot be down while the paper runs backwards**, stated as a state rule rather than "a direction change lifts the brush" because the state version already answers what happens if you press the mouse while reversed (nothing is written) where an edge rule has to answer that separately and gets it wrong: a brush writing onto paper moving the other way retraces over what it just laid down and the stroke eats itself. Per lane: range, smooth/stepped read, quantize, and **copy to another lane** — copying a shape then offsetting the heads is how you get phase-shifted reads of one gesture, so it is load-bearing. `WRITE_INPUT` and `WRITE_PARAM` are **retired in place**. See `docs/trace-design.md`
38. **OP MORPH** (slug `OpMorph`) — Expander for Operator (12HP): the DX7 routing as a matrix, and a field of them you travel across. Place it to the **right** of Operator. A DX7 algorithm is a stack machine over three buses, which is a fast way to evaluate something simpler — a table of "how much of operator i is added to operator j's PHASE" plus "how much of i reaches the output". All 32 evaluate in operator order 0→5 with every modulator strictly before what it modulates, so the table is **strictly upper triangular**: 15 modulation weights, 6 output weights (`src/msfa/fm_matrix.cc`, `w[6][7]` is `[src][dst]`). **The two column groups are both VCAs and feel nothing alike**: columns 0..5 feed a PHASE input so they are FM *index* (turning one up grows sidebands, it does not get louder), column 6 feeds the output bus and is a plain *level*. An operator with both modulates its neighbour AND is audible in its own right, which no DX7 algorithm does. **The field is a TORUS, not a square**: 16 slots on a 4×4 grid, X/Y bilinearly blending the four nearest, both axes wrapping — on a square, x=0 and x=1 hold different routings so wrapping past the edge jumps between two structures mid-note, a routing discontinuity, which is a click. **Only 11 of the 15 possible modulation edges appear in the 32 algorithms**; (0,4) (0,5) (1,4) (2,4) are structures Yamaha never shipped and no blend can reach them, because a blend only produces edges one of its endpoints already has — they are reachable by editing a slot's matrix. STEP does not replace the movement, it **quantizes** it: the path keeps running underneath and the clock snaps the output to the nearest slot, so whatever the turtle is drawing arrives on the beat (Linear is the exception — there a clock means one slot forward). Screen carries the Sigma matrix style (a ruled lattice, a dot riding a centreline rather than a bar with area) plus row/column names, because the OUT column's colour could not say what it meant
39. **Spool** (slug `Spool`) — Four short tapes, one transport, and no rewind (22HP). After the Mellotron and departing from it in the one place that matters: the tape is NOT sprung back when the gate falls, it stays where it stopped and the next note carries on from there, so a repeated stab walks through the loop. `REWIND_PARAM` ("New note starts": where the tape stopped / at the beginning) offers the authentic behaviour rather than imposing it. Four tapes A–D, five seconds each (`SP_MAXSEC`), loaded from WAV (summed to mono, resampled, capped) or RECORDED from a per-tape jack; **recordings are written into the patch storage directory** as 16-bit mono WAV (`tapeFile()`/`writeTape()`), because a path is not enough for audio that has no file behind it. **Eight heads per tape** (`SP_POLY`): a poly GATE is one head per channel and each head reads at the V/OCT of its own channel, sampled at note-on and followed while gated (`hd.voct`); the free head or the QUIETEST is taken. **The bookmark (`t.pos`) is dragged by the newest gated head only** and stops where that head was when its gate fell — what stops the tape is the gate, what stops the SOUND is the envelope, and a lap ends where it began. There was a full-pass rule ("a play always completes one lap") and it was wrong twice: it made every play a five-second lap and killed the offset between successive plays. **Pitch is varispeed**: V/OCT scales the read rate so pitch and period move together; ABS (`PMODE_PARAM`) measures the tape's pitch (`sfs::PitchTracker`, once at load by default — `DETECT_PARAM`, continuous tracking updated at 5 Hz and sampled vibrato at arbitrary phase) and retunes to the note relative to ROOT (the plugin's 12-note root). **`STRETCH_PARAM` (menu, "V/OCT changes: Pitch only") time-stretches instead**: the transport runs at 1x (ramp, sag and wow still on it) and `shiftRead()` moves the pitch on the way off the tape with two sweeping taps, clamped to two octaves either way. What makes it not warble is that on a pitched tape the taps are kept **a whole number of the tape's detected periods apart** (window 2kP, k the smallest giving ≥ 20 ms), so the handover crossfades two copies of one waveform at one phase — Lent's method, the pitch-synchronous half of PSOLA, as a sweep; measured in `tools/spool-stretch-harness.cpp` at the same level ripple as varispeed where a fixed 50 ms window ran 3–5× that. Unpitched tapes get a window **dithered 30–70 ms at every handover**, because two taps a fixed distance apart on one tape are a delayed copy of each other and that is a comb (flatness 0.77 at +1 oct, 0.99 dithered), and an equal-power fade rather than Hann. The window is only ever resized when a tap is silent (A carries the transport at phase 0.5, B at A's wrap), and within five cents of unity the pair walks to a single tap so a stopped sweep is not a comb. **One transport**: ATTACK/RELEASE (`LpTimeQuantity`, exponential, read as times; release default 290 ms because at 32 ms a retriggered mono gate never had two heads sounding and the module looked monophonic), RAMP (a rate ramp 0–60 ms, not a fade: the capstan getting up to speed, and what stops a resumed tape clicking), SAT, and WOW/FLUTTER shared because they are the motor (wow is two slow components — one sine is a vibrato). Each of A/R/RAMP has a CV input (`ATTACK_CV_INPUT`, `RELEASE_CV_INPUT`, `RAMP_CV_INPUT`, ±5 V full range, clamped BEFORE `knobTime()` because it is exponential and 1.5 on RELEASE is 90 s). Motor SAG (menu slider) flattens a chord by head count. **Density is normalised by the SUMMED ENVELOPES** of sounding heads, not by head count, which stepped. Mix pans A left to D right. Display: four lanes in the panel's own lane colours (`laneColour()`, read from `res/spool.svg`), white head marks (tape C's colour IS `SCREEN_HOT`), dim bookmark always drawn, letter + name, detected pitch as note and Hz. Panel is the designer's Figma export (`design/figma/spool-panel.svg`, no `sfs::PanelLabels`); layout constants `SP_SUB/SP_GLOB/SP_FOOT`. Renamed from Loop in 2026-09.
40. **Field** (slug `Field`) — Nineteen random voltages that are one thing (16HP). Nineteen jacks on a pointy-top hex grid (centre, ring of 6, ring of 12; `FD_JX/FD_JY` in mm, `FD_GX/FD_GY` in grid units, `FD_R` the ring radius) each reading ONE smooth random field (`FieldNoise`: 3D value noise, quintic fade, two octaves; value rather than gradient noise because its lattice period is exactly 1, so at one period per jack pitch neighbours are uncorrelated and that is the honest bottom of COHERENCE). **COHERENCE is measured, not guessed**: `k = 0.6·(0.05/0.6)^coh` was fitted by neighbour correlation across the grid, because the first range left the lower half of the knob dead. FLOW (0–4 jacks/s) and DIR (0–360°) always mean speed and direction; what they move is the ANIMATION (`enum FieldAnim`, snap knob + 1 V/mode `ANIM_INPUT`): Flow (window), Zoom (two-octave crossfade so it never runs out of detail), Spin, Random (per-jack windows), and then simulations on the cell graph (`fieldCells()`: 271 flat-top hex cells with six neighbours, `FD_SUB=4` subdivisions filling a `FD_PLATE_R=34.6` mm hex plate, `fieldJackCell()` maps a jack to its cell so **the outputs read the picture**): **Life** B2/S345 + 0.003 trickle (B2/S34 froze or died), **Rain/Wave** one leapfrog wave equation (c² 0.9, 200 steps/Hz, ≤6 per tick, **mean removed every step** — without it the surface drifted to 814 and saturated), rain drops vs crests from the edge facing DIR, coherence = damping inverted; **React** Gray–Scott (Du 0.25, Dv 0.125) along a measured feed/kill path `PF/PK` (coverage and blob count, not taste — the linear path saturated); **Cyclic** rock-paper-scissors with N = 4 + round(coh·4) states (capped at 8); **Sand** BTW sandpile, threshold 6; **Worley** 3–16 drifting seeds. BIAS tilts amplitude by `FD_R`; SMOOTH slews 0–2 s; TRIG makes it a S&H bank (poly: channel N holds jack N; mono holds all). RATE `fieldRateHz(r) = 0.002·10000^r` (eight minutes to 20 Hz; the bottom was raised after "rate zero could be much slower"). **No screen: the plate IS the display**, tiled cells clipped to the flat hex (`clipToFlatHex`) and drawn in the PANEL layer under the jacks — a light-layer draw came back on top of them, and painting outside the hex covered the art's labels. Palettes `FIELD_PALETTES[]` + Rainbow (`fieldColour`), menu only, saved with the patch. POLY out carries jacks 1–16. Panel is the designer's Figma export (`design/figma/field-panel.svg`, no `sfs::PanelLabels`); layout `FD_TX/FD_CVX/FD_FX` and rows `FD_Y_TRIM/FD_Y_CV/FD_Y_FOOT/FD_Y_POLY`.
41. **Flock** (slug `Flock`) — A murmuration as a microtonal granular voice (18HP). Up to 1024 persistent birds under Boids rules with seven topological neighbours (Ballerini), an arrive rule and velocity-matching alignment, in a unit cube of offsets round the roost; height × LATITUDE is pitch, and every call is a grain (cost is voices, `FL_MAXGRAINS` 64, not birds). LAG is each bird's slewed copy of the roost (`heard`), so a new pitch propagates through the flock. STRUCTURE = Gaussian wells at just ratios, QUANT snaps calls toward `FL_GRIDS`, VARIETY = per-bird voices and syllables. The listener pair stands `FL_LISTEN_D` = 0.5 from the roost, turns its head to the centroid, and pans each call by its **wrapped bearing divided by the flock's settled angular spread** (`spreadRef`, slewed 2 s, **held while the hawk is in the flock** or the startle normalises itself away); WIDTH tiers {0.8, 1.3, 2.2}. **Lead bird calls on the gate** (menu, default on): `bird[0]` calls unconditionally at the gate edge, because the gate is flight and calls are Poisson, so one bird had a random onset and three gates in four silent. Screenless display in Wheel's greys: perspective, the near face of the box not drawn (found by depth each frame), the floor's front edge always drawn, **drag to orbit the camera** (`camYaw`/`camTilt`, saved), double-click resets. Panel is the designer's Figma export (no `sfs::PanelLabels`); row B is in the ART's order (LENGTH RELEASE CHIRP VARIETY RATE QUANT); PITCH/DENS/HAWK outputs retired in place. `tools/flock-harness.cpp` compiles the module against libRack and measures cohesion, propagation, startle, stereo width, per-call pan, one-bird onset and cost. Design and every listening round in `docs/flock-design.md`.
42. **Flock In** (slug `FlockIn`) — 4HP expander to Flock's LEFT: stereo in (R normalled from L), ENV (grain peak position, 5–95%), REACH (50 ms–10 s, `fiReachSec`), FREEZE latch + gate, each with CV. A dumb sender: one `FlockInMessage` per sample (`src/flock-messages.hpp`); the 2^19-frame ring lives in Flock, and a sampled call reads it at `exp2((pitch − 12·octave)/12)` with its depth in the flock as the read offset. Designer's Figma export, no runtime labels.
43. **Canon** (slug `Canon`, called Round until 2026-09-21, shipped in 2.22.0) — Four arpeggiators reading one progression (26HP), Fugue's relative for chords. Four **sets** (`CanonSet`, up to six `CanonNote`s each stored as a **scale degree** or, when chosen off the scale, a free semitone from the root, exactly Key's sub-scale rule) shared by four **channels**; SET gate advances past empty sets, SET CV (1V/set) wins when patched, LEARN writes a held poly V/OCT into the current set (dedup by pitch class). Per channel GATE in (**normalled left to right**, a cable breaks the chain), PATTERN (snap, 8 families × 1/2 octaves: up, down, up-down, converge, diverge, pedal, random, as-played; `buildSequence()` verified against a hand table), WANDER (`wanderPick()`: stay 1−w, else chord tone 45% / extension 30% / colour 15% / rest 10%, rest only if `wanderRest`), OCTAVE (snap ±2), a per-channel **step offset** (menu, 0–11, `Ch::offset`, applied to where the channel reads and not where it counts, so offsets 0 1 2 3 on one clock play the chord as a block), a **V/OCT + GATE pair out, no poly** (user: poly is annoying to patch). **Harmonic lock** = Fugue's, across channels: three candidates, the most consonant with what the others sound wins (measured +0.19 mean pairwise consonance at WANDER 60%). **A channel keeps its index through a set change** (menu `restartOnSet` for the strict reading). `src/harmonic-tiers.hpp` is Fugue's tier tables and `intervalConsonance()` moved verbatim so the two cannot drift. Screen: four keyboards, the set in force framed, a marker per channel that STAYS on its last note (drawn only while gated they blinked with the clock) in the plugin's four channel colours `CN_CH_COL` (blue/green/orange/purple, as Trace and Spool), click a key to toggle a note, right-click a keyboard for THAT set's menu (play now, voicings via `applyVoicing()`, copy from the playing set, clear); **twenty chord progressions** in the menu (`progressions()`: degree-built triads/sevenths, three semitone-stated borrowed-chord ones, three minor ones that set SCALE to Natural minor); `canonPreview()` warms a real instance. **Notes sit at real pitches** (2026-10): `CanonNote::oct` (−2..+2 octaves from the root's, saved only when non-zero, so an old patch loads at 0 and renders bit-identical); `notePcSemis()` is the note within one period and `noteSemis()` adds the octave, so patterns order a set by real pitch, while WANDER substitutes by pitch class within the base note's octave as before; `noteRel()`/`noteAt()`/`toggleAt()` work in semitones from the root, and `toggleNote(s, pc)` survives as the root-octave case; LEARN keeps the octave each note was held in; the set menu moves a set up or down an octave (`shiftSet`) and has spread voicings (`Voicing::oct`). **The screen is a tab per set over ONE four-octave keyboard** (C3 to B6, 0 V = C4): four one-octave keyboards side by side read as one keyboard four octaves wide, so the sets looked like octaves. `Canon::viewSet` is the open tab (saved); it follows the set playing (`viewFollow`, menu) except for `CN_VIEW_HOLD` 5 s after a click on the screen; channel markers are drawn only when the open set is the one playing. **A set holds 16 notes** (`CN_MAXN`, 6 before). **Per-note, per-channel chance** (`CanonNote::prob[CN_CH]`, default 1, saved only when below 1): `buildSequence()` now also reports which note each entry is (`src`), and `step()` rests on a miss, drawing from the channel's rng ONLY when the chance is below 1, so a plain arpeggio renders bit-identical to before; with `missSkips` (menu "A note that misses its chance: plays the next note instead", saved) a miss moves on to the next entry within the same step, up to once round the pattern, then rests. Drawn as four rows of bars under the keyboard (`probRow`/`probCell`, narrow enough that a black key's bar and its neighbours' never meet), dragged vertically, double-click for full; the header's A-D legend went, since the rows name the channels in their colours. Panel is the **designer's Figma export** (2026-09-21; no `sfs::PanelLabels`, in `FINISHED`); the set in force is `nextCount + SETSEL_PARAM + SET CV` mod 4 (`resolveSet()`), so NEXT, the SET knob (appended) and the CV compose; the foot plate is GATE then V/OCT. `tools/canon-harness.cpp` checks patterns, set-change continuity, the lock margin, wander bounds, LEARN and gate normalling.
44. **Count** (slug `Count`, called Sieve until 2026-09-21, shipped in 2.22.0) — A narrow clock (8HP, the designer's Figma export, no `sfs::PanelLabels`, in `FINISHED`): BPM and STEPS (1–32) with CVs, CLOCK in at one pulse per beat (measured between edges, and **every edge lands `phase` exactly on its beat**, held back from the next beat until the pulse arrives) and RESET. Six outputs, each **DIV** (snapped `CT_DIVS`, /64..x64 including the odd 1.5, 3 and 5 each way, `CT_UNITY` = x1 in the middle) and **MASK** (`CtMask`, fifteen in knob order: all, odd, even, pairs xxoo, threes xxxo, fours xxxxoooo, front half, back half, Euclid 1/3, 7/16, 5/8, burst out, burst in, downbeat, none last as a mute; `ctBurst()` = runs of R..1 with single rests, R the largest that fits). **Each output counts its OWN pulses modulo STEPS** (`floor(phase × rate)`), so a x2 output runs the cycle at twice the speed; the Euclidean masks take their density from STEPS as a ratio (Bresenham `(i·k) mod n < k`, always hits step 0), which is why there is no second selector; **rotate each cycle** (`Out::rotStep`, cumulative: `rotNow = rot + rotStep × cycles`, the meaning the user expected of "rotate"), a fixed **offset** (`Out::rot`, whose menu shows the resulting row because a repeating mask offset by its period is a no-op) and gate length (half the pulse by default since 2.22.1, or a 5 ms trigger; saved per patch) are menu items. **RUN and RST** (2026-10, `RUN_PARAM`/`RESET_PARAM`/`RUN_LIGHT` appended): RUN is a latch, on by default so older patches play; stopped, `process()` returns early with the outputs low, the beat held and the clock trigger still processed (so an edge on resume is a real edge) but not counted, and the first edge after a stop does not measure a period (`skipMeasure`: the gap across the stop is not one); "Reset when RUN starts" (`resetOnRun`, saved). Panel: a narrow button column on the LEFT (RUN over RST, x 5.12), then CLOCK/RESET 13.93, BPM 24.08, STEPS 34.24, because four columns of jacks do not fit 8HP; positions are the designer's 2026-10 export, followed as drawn (within a row the jack, knobs and button sit up to 0.17 mm apart vertically: `CT_Y_RUN/CLOCK/KNOB`, `CT_Y_RST/CV`), guides stripped. The strip is 15 mm: tempo and steps, then a row of dots per output. **GATE trimpots** (2026-11, `GATE_PARAM` appended, the art's row numbers 1-6 deleted to make room; DIV MASK OUT now sit on the top section's columns `CT_X_BTN/BPM/STEPS` and GATE halfway between DIV and MASK, with the art's DIV, MASK and OUT headings moved by translate groups and the OUT plate narrowed about OUT with its right edge kept; the GATE heading is drawn by `PanelLabels` on the art's heading baseline): each output's gate is a share of its own pulse, read off its phase; fully left (`CT_GATE_TRIG`) is a trigger of the menu's width (`trigIdx`, 5 ms default), fully right the pulse less 1 ms; 50% default, so a new module sounds as before. A patch without `"gateTrims"` is set up from its `"gateMode"` (0 → all fully left). `tools/count-harness.cpp` checks every mask row, pulses per beat per DIV, the cycle length at x4, rotation, external-clock lock and the trimpots. Design in `docs/count-design.md`.
45. **Carillon** (slug `Carillon`, called Peal until 2026-09-25, shipped in 2.22.0) — A set of bells joined by rods (26HP, screenless, drawn on the faceplate from a foreshortened angle like Wheel and Flock). **A bell IS a note**: bell n is semitone n − 12 from ROOT, 25 unique semitones, whatever the layout; V/OCT folds by octaves into the two octaves and strikes THAT bell, felted or not (`bellForSemis()`; the old Tonnetz fold left notes with no bell and the old nearest-bell lookup skipped felted ones, so two notes of a melody struck one bell — the harness now strikes all 49 notes from −24 to +24 at two roots). Rods are stored by bell (`rodM[25×25]`, JSON `"rods"` pairs), so they survive a layout change. **Layouts are physical** (`relayout()`: Grid as a snake, Keyboard following the root, Ring (the default for a new module), Spiral, seeded Scatter), a path of 25 positions with a **tuning order** along it (by pitch, by fifths via the fixed path `PL_FIFTHS`, shuffled; the keyboard has none). **A crossing's time is the rod's length**: SPEED (4 s..10 ms) per neighbour spacing (`spacing` = median nearest-neighbour distance, `rodLen()`), and with CLOCK patched `rodPulses()` = max(1, round(length)) pulses, landing on the NEXT pulse for a neighbour (`pulseAt = pulseCount + pulses − 1`). **REACH is transmission** (`carillonTrans` = 0.95·k², split between the rods, conserved, fixed floor `PL_FLOOR` 2e-4) and **energy ripples outward** (never back down the rod it arrived on): 1/4/7/16/25 bells along the chain at REACH 0/.25/.5/.75/1. Rod presets on the path and pitches: chain, neighbours, star, octaves, fifths, clear. **17-partial bell** (`PL_RATIO/PL_DB/PL_T60`: hum/prime/tierce/quint/nominal + upper partials, doublets on hum, prime, tierce, nominal; levels as heard so no radiation tilt; T60 30 s hum to 0.8 s top; pitch-defining partials within 9 cents of true and each doublet's weak member either side, so the strike note is in tune; **SIZE never moves the pitch** (it detuned continuously, then jumped octaves; both retuned every bell from a knob, and octaves were tried a second time and lost): it is the set's WEIGHT, ring time 0.5x–2x (`carillonSizeRing`) and clapper contact (`carillonSizeContact`), and the register is a menu item (`regOct`: C2–C4 / C3–C5 / C4–C6, saved); **DAMP is a ring-time multiplier** (`carillonRing`: 4x as cast at 0, as cast at 27%, default 36%); mics use `1/sqrt(1+d)` and the outs are `sfs::softClip`ped, since the full 1/d law plus a clamp distorted front-row chords; **the L/R outs pass a limiter first** (`PL_LIMIT` 5 V, 1 ms look-ahead `PL_LOOK`, release 0.35 s), because at DAMP 0 tails ring for minutes and stack: a chord every half second at REACH 0.9 spent 31% of its time in the soft knee, to 9.4 V, which a user reported as heavy distortion; below 5 V it is only a 1 ms delay. POLY is not limited), **SHAPE crossfades two in-tune partial sets, it does not glide** (`PL_NM` = both sets per bell, `setGain` = cos/sin of SHAPE applied at the strike, `setOn` skips a set not struck since the bell rang out): the old frequency glide put the nominal at 3.3x on its way from 2.0 to 5.4 and moved the heard pitch; the harness now requires every strong spectral peak at SHAPE 0/.25/.5/.75/1 to sit on one of the two tables (the glide failed 5 of 6). Because partials no longer depend on SHAPE, `updateBell` is memoised on pitch, ring time and sample rate. The bar set (`PL_BAR_*`) alone takes the √f radiation tilt, BRIGHT tilts and shortens the raised-cosine mallet contact, and **the clapper's contact noise follows BRIGHT** (level ∝ BRIGHT², lowpassed 1.5–12 kHz, swelling over half the contact): at 0.3 of its level even on a soft mallet it was 8–12× the bell's own high end in the first 5 ms, heard by a user as a click "almost like a trigger sound"; rung-out bells (`quiet`) skip their modes. ROOT/SCALE FELT out-of-key bells (0.2 amplitude, 8× damping, still conduct; `unmask` lifts them). Two draggable mics (per-bell delay lines, 1/distance gain); POLY = the 16 loudest bells. Panel is the **designer's Figma export** (2026-09-27, `design/figma/carillon-panel.svg` with guides, `res/carillon.svg` stripped; outlined labels, so NO `sfs::PanelLabels`; in panel_reticules' `FINISHED`): trimpots `PL_PX` at 87.99 mm over CVs `PL_CVX` at 99.68 (the art puts each trimpot 0.17 mm right of its jack, followed as drawn), foot row TRIG (GATE_INPUT), V/OCT, VEL, CLOCK, then POLY, LEFT, RIGHT on the plate; the bell field `PL_DISP_*` is 3..129 x 11..79.5 mm, down to just above the trimpot labels. STRIKE/BELL inputs were removed 2026-09-27 and are retired in place. Display: **the view fits the layout** (`CarillonView(w, h, module)`: depth fitted so the farthest bell sits at 8% and the default mic row at 91%, width so the widest bell reaches 44% out, capped at 0.7 px down per px across at the nearest bells so the shallow keyboard is centred rather than stretched top-down; it reads only the bells, so dragging a mic never reframes; the floor grid fills the view); default mics sit `PL_MICGAP` in front of the layout's nearest bells and follow a layout change until dragged (`micsMoved`, saved; "Reset mic positions" restores the default). Circles (larger for lower notes, back to front, orange fill when struck, a ring while sounding, felted hollow), hit test = the bell the pointer is most nearly central in (`bellAt`), hover label drops below a bell that would clip the top; drag bell→bell lays/lifts a rod, click strikes, ant trails show impulses in flight. `tools/carillon-harness.cpp` checks V/OCT mapping, reach vs REACH and velocity, runaway, clocked and multi-pulse crossings, free-running length ratio, felts, resonance, mics, SHAPE/BRIGHT, hover + projection round-trip in every layout, and cost; `render DIR` writes listening WAVs. Design in `docs/carillon-design.md`. The Figma template sent out first carried a reference layer of the live bell field, drawn from the module's own projection, since the template tool cannot see what a faceplate display draws; do that again for any screenless module.
46. **Strata** (slug `Strata`, built 2026-10-02, shipped in 2.23.0) — A wavetable voice you travel through (24HP, code-drawn panel with `sfs::PanelLabels` until the Figma pass). Plays what WaveStack builds: a table is a **volume** of cols × rows × layers (each ≤ 16, ≤ 1024 frames, 2048 samples a frame), and the sound is one point in it. X/Y/Z knobs span the table, CVs add **1 V per cell**, clamp or wrap per axis (menu); X/Y/Z outs report the point read. **The `wt3d` chunk** carries the grid in a plain WAV (open spec in WaveStack's `docs/wt3d.md`, summary in `docs/strata-design.md`; WaveStack writes it on Serum-style exports and library saves); a file without one opens as a row (or squared up, menu), several files stack as layers **in the order given, layer 1 at the BOTTOM of the cube** (a folder is sorted by name first) and must share a grid. **Factory tables are sources too** (`factory:shapes` 1D 16 frames, `factory:harmonics` / `formant` / `sync` / `pulse` 8 x 8 each; `factorySources(1|2|3)`, a new module opens the 3D four-layer stack), so **Add a layer on top** (menu) works the same for a WAV or a factory layer, refused with the table kept when the grids differ, and Remove the top layer pops the last source. Loading is on a thread and the table is handed over by atomics. **Sequence**: up to 16 **waypoints** clicked onto the screen, CLOCK/RESET (nothing on the panel said CLOCK steps through on-screen waypoints, so the tooltips, menu and screen foot now say it), GLIDE **rate-based by default** (a long jump takes longer, as Slide's bar) or time-based, PATH straight or along grid lines. Shape macros WARP / FOLD / TILT / SYNC. **The read can be corrupted** (row 2, appended params/inputs): **RATE** is how many frames one cycle reads (`span` = 4^rate, 0.25x to 4x, 1x correct) and **START** where along the table it starts (0 to 1 frame), the table read as one stream of frames in file order, wrapping at its end (`frameS(sh, q)`, `valR/valL/dR/dL` one-sided at a seam), so a cycle neither starts nor ends where a frame does: the old frame-size-mismatch error, as a control. Every seam (the restart, each frame boundary crossed mid-cycle) goes through the same BLEP/BLAMP as sync, measured −50 to −81 dB; at 1x and 0 every formula reduces to the old read exactly (the restart step is `frame(0) - frameS(0, 1.0)`, which `readLevel` makes exactly zero). RATE also scales the mip choice. **CRUSH** (12 bits down to 1, continuous step) runs in the 4x stage after FOLD with its own first-order ADAA (`stCrushQ`/`stCrushF`, the staircase's antiderivative is a line between edges). **SHUFFLE** cuts the cycle into 2^k pieces (k to 6, crossfading between levels so the knob is smooth) and reorders them by a **tree**: at each depth every piece's halves swap or not by a coin hashed from the seed and the place (`permTab`, `buildPerms()`, the first cut always swaps), so a finer level only reorders inside the coarser one's pieces; `shufSeed` is saved, "New shuffle order" re-rolls it. The read is now generic: SHUFFLE's map then RATE/START's stream (`mapQ`, `readQ`/`slopeQ` from either side), and every seam (cuts, frame boundaries, wraps, the knee, restarts) is one `seam()` call, found **lazily** per sample in (qa, qb] since SHUFFLE alone can put 64 cuts in a cycle. **SHUFFLE's finest cuts give way on high notes** (`ST_SHUF_MIN` = 6 samples a piece), as the mips do: a cut inside a sample cannot be band-limited, and 64 pieces at 1760 Hz measured −28 dB. Measured −58 to −75 dB for SHUFFLE and −57 to −71 dB for CRUSH. **Aliasing is measured, not assumed** (`tools/strata-harness.cpp`): per-octave FFT mips with ≥ 8 samples per cycle of the top harmonic (4 aliased at −46 dB); WARP's knee, slave wraps and sync restarts are corrected by a **linear-phase BLEP + BLAMP** (`StrataBl`) because they are slope changes and Rack's min-phase minBLEP integrates to a residual that never returns to zero; FOLD (drive `stFoldGain` = 12^fold, up from a 4x top that barely folded) runs at **4x through two halfband stages (`StrataUp2`/`StrataDown2`) with first-order ADAA**, always in circuit so the latency never switches; at 12x the folder's slope multiplies the input's interpolation floor, so full FOLD on the brightest frame sits at −32 dB at 440 Hz; a 2 Hz DC blocker. Worst case is heavy sync/warp near Nyquist (−32 dB at 3911 Hz × 4.5), which no finite correction fixes. Screen is **split**: the left 36% draws the wave each voice plays, large, shaped by WARP/SYNC/FOLD in orange over the plain blended frame (`drawWaves()`: one wave mono, rows for 2-3 voices, a grid up to 4 x 4 for poly, each from its own point); the right is WaveStack's 3D view ported (`StrataView`, drag to orbit, saved) drawn as a **cube** (layers spread over the same height as the table's width and depth, frames shrinking when layers would collide, faint box edges, default view turned off square, `YAW0`/`PITCH0`) because layers packed one frame-height apart read as one slab, fitted to its pane with room for overshoot (fitting to the frames' nominal height cut the bottom layer off) and a point drawn for every voice. The columns are drawn up to 3x wider (`StrataView::kx`, display only, solved from the DEFAULT angle so orbiting does not reshape it) so the box fills a pane twice as wide as tall; frames carry **no hidden-line fill** (from below, each frame's opaque curtain blacked out bands of the layers behind it), brightness instead fades over one layer gap from the first voice's height (smoothstep, dimmer layers drawn first), and the axes are labelled X / Y / Z with their first and last cell on an outline edge of the box. **L/R mix** (outputs appended): two **listeners** in the cube (`lis[2][3]`, world units shared with the screen through `stWorldX/Y/Z`, saved), each voice `1/(1 + 1.5 d²)` loud at each, slewed 5 ms, soft-clipped; a one-layer table is a plane and the listeners' height is ignored. Dragged on the screen across the floor, shift-drag for height (3D only), hit-tested before the frames. **ROT X / ROT Y / ROT Z** (row 2, pot + CV, ±180°) turn the dragged pair about the cube's centre, vertical first, then X, then depth (`rotate`/`unrotate`, `lisNow` = where they are heard from); a drag is made in heard space and unrotated onto the dragged position, so it lands under the pointer at any turn. Panel: 47 mm screen, two rows of trimpot-over-jack pairs (row 2: RATE, START, CRUSH, SHUFFLE under WARP..SYNC, ROT X/Y/Z under X/Y/Z, `ST_PX2`; two vertical rules down both rows make three column groups), foot at 119.5 mm. **CPU (2026-10-22, `tools/strata-bench.cpp`):** 0.3% of an M4 core for one voice, 2.5% for sixteen, 15% for sixteen with every shape control up. With FOLD and CRUSH both at zero the x4 chain is linear, and up-and-down through the halfbands is one filter at 1x: `StrataLinear` measures its impulse response from the chain itself (48 taps, a 34.5-sample delay) and a voice runs that instead (`Voice::chain` false). Raising either knob refills the chain from the last 63 inputs, which leaves it in exactly the state it would have had running all along, and it keeps running 64 samples after both return to zero, so its filters empty before the hand-back; with FOLD or CRUSH up the output is bit-identical to before, otherwise within −116 dB, and switching mid-note within 4 µV. The two `log2`s a voice takes a sample are memoised on the pitch. Design in `docs/strata-design.md`.

47. **Cistern** (slug `Cistern`, built 2026-10-16, shipped in 2.23.0) — Reverb from real spaces (22HP, code-drawn panel with `sfs::PanelLabels` until the Figma pass). **Twelve spaces** (`cistern::SPACES[]`, SPACE trimpot + CV + menu): three BUILT from published dimensions by the engine's `Builder` and drawn as their own edges (the Fort Worden cistern of *Deep Listening*, round, 56.7 m x 4.27 m, square columns with flared capitals and footings under a beam grid as Centrum's photographs show, spacing and sizes ESTIMATED; and the **Buffalo Bayou Cistern**, Houston, 221 columns 25 ft tall as an inferred 13 x 17 grid at 20 ft, water floor, sloped wall skirt ESTIMATED, concrete set to land its measured 15-17 s; and the **Basilica Cistern**, Istanbul, 336 columns 9 m under brick cross vaults built as a groin-split height field; a zero-scatter material (water) stays a mirror whatever SCATTER says; big surfaces traced as planes/cylinders and only drawn as triangles, or a trace took 2.4 s), and nine photogrammetry scans (the Pantheon, Hintze Hall, Leake Street tunnel, an old church model, Lincoln's Inn undercroft, St Bartholomew-the-Less, St Peter Stourton, a mosque in Jordan, the Salt Tower) converted by **`tools/cistern-convert.cpp`** to their AIR: voxelised, holes under 0.8 m sealed, free space scored for ENCLOSURE (26 directions marched through the full-resolution walls) so a real opening (oculus, arcade, tunnel end) survives as an OPENING face that absorbs everything, surface nets + Taubin, faces classed floor/wall/ceiling, quantised into `res/spaces/*.bin` (5.6 MB; credits in `res/spaces/CREDITS.txt`, shipped, CC BY 4.0, and on screen behind a CREDITS button under the room size, which lists every scan with its link; any click closes it). **Scan scale is not consistent**: the Pantheon needed x1.72 and Leake Street x1.64 against published dimensions, and the oculus came back capped (`--cut`). **Engine `src/cistern-engine.hpp`, free of Rack**: early reflections ray-traced (two sources on two threads, BVH for scans, receiver sphere, three render bands, cardioids facing the sources' midpoint, the window stretched to cover the direct path), a 16-line FDN tail whose loss per pass is a **Jot attenuation filter** (flat gain + six shelves, solved in dB, 8 kHz target), each line fed its own **velvet-noise burst** behind six allpasses that SHORTEN in a fast-decaying room (a tail cannot decay faster than its diffusers ring), and a **calibrated handover** (diffuse-field level as the fallback where few rays arrive). Decay: Eyring with ISO 9613-1 air for the cistern, **measured from rays** for a scan (energy-weighted kept fraction per reflection + mean free path; matches Eyring exactly in a diffuse shoebox). The diffuse reflection is **Lambertian = normal + a point on the whole sphere** (flipping into the hemisphere first was a bug, 14% on the mean free path). Materials include aggregates for what smoothing removes (pews, carpet, furnished floor, coffers, plaster on lath), ESTIMATES per building type, not measurements. The round cistern wall FOCUSES at ~2R/c; **SCATTER** (one knob for every space, default 0.5) sets how hard. Two sources (one per input, R normalled to L) and a listener, positions kept **per space**, dragged in a **3D view at true proportions, thin SOLID lines in the display blue dimmed with distance** (translucent lines added into bright knots where they crossed): a scan as an architectural drawing (nine vertical sections across its long axis, one along it, and its footprint at the local floor; cut from the full surface, chained, short pieces dropped, Chaikin-smoothed), the cistern as its clean model's edges; drawn into a framebuffer, `paintRoom()` behind a sink so the harness's SVG previews are the same code. **Distance is musical by default** (menu, `musicalDistance()`: past 25 m extra distance counts logarithmically, applied by pulling a source's whole arrival pattern in, so 150 m is heard as 65 m; True available), and the room's decay is measured from its own reference point, never the dragged source (one dragged to Leake Street's open end read 0.1 s). **A SPACE change starts a new reverb and leaves the old one ringing out in its own room** (retargeting one tail between rooms was a seconds-long pitch bend); **a retrace within a room never cuts the tail** (40 ms crossfade of the early taps and feed, one tail retargeted, gains on what ENTERS); a moved source reuses the decay measurement (0.33 s in the Pantheon). Nothing is allocated in `process()`. Controls SPACE SIZE DECAY SCATTER HUMID MOVE MIX + CVs, FREEZE latch + gate. **Placement is heard** (2026-11, menu, on for a new module, off for a patch from before): **Level follows distance** takes the wet level from a second trace at the room's default positions (`assemble(..., levelFrom)`, at most +6 dB closer) instead of normalising every trace to the same level, and **MIX blends the room's own direct sound** (`Tap::direct`, `packedDirect`, `Reverb::dirL/dirR`) against its reverberation, centre = the room as traced, instead of the dry input, which was a second, undelayed direct sound that covered placement (18 dB of change cut to 3.5 dB at MIX 50%). **CPU (2026-10-22, `tools/cistern-bench.cpp`, every space in its steady state):** the early taps are most of it. They are packed per source by `pack()` on the worker (`PackedTap`: both ears' three band gains padded to four), so a tap is two four-wide multiply-adds (`cs4`, a vector extension) against the four floats a history sample occupies, and `early()` is skipped outright once the input has been silent longer than the program's longest delay (`Reverb::quietFor`: the band split underflows to exactly zero, so this is exact, and it covers a room ringing out after a SPACE change, which is only ever fed silence). Continuous input 7.9% → 3.6% of an M4 core in the cistern, 23% → 8.6% in Leake Street (1471 taps); with gaps in the input 2.2–2.7% everywhere but Leake Street (4.6%); every space renders within −111 dB of before. **Bench traps:** the worker publishes a space's readout (`dSpace`) BEFORE it hands over the new reverb, so wait for `rv` itself to change; and an old room rings out for as long as its own decay says, over 90 s of audio after the cistern (its low end is a 40 s T60), during which it costs its tail. Harnesses: `tools/cistern-harness.cpp` (engine on the cistern), `tools/cistern-spaces-harness.cpp` (every space: decay against the physics, positions, trace time), `tools/cistern-module-harness.cpp` (the real module against libRack); `tools/cistern-render.cpp --space <slug>` renders any WAV through any space. The perf bench cannot see it. **The tail (2026-11-27)** was most of the rest: sixteen `std::sin` a sample for the line modulation are now rotating phasors (renormalised every 4096 samples), the 96 double shelves run shelf by shelf across the lines from arrays (`sb0..sa2`, `sz1/sz2`) so they vectorise, and the velvet feed is grouped by line (each line's sum in the same order as before): 2.7-4.5% → 1.6-2.0% per space, Leake Street 6.0% → 4.0%, every space within -133 dB of the last commit's render. Design in `docs/cistern-design.md`.

48. **Hocket** (slug `Hocket`, built 2026-10-31) — One line dealt out across eight channels (22HP, code-drawn panel with `sfs::PanelLabels` until the Figma pass). **One engine, three lanes**, deliberately one module rather than a note router and an audio router: what decides who is next (pattern, ON buttons, COUNT, GROUP, STAY, the advance, RESET) is the same for both, and the patch that wants both would otherwise keep two modules in step by hand. **The advance** is GATE's rising edge, or TRIG's when TRIG is patched (a gate held across a trigger moves to the new channel); **GATE is normalled from TRIG**. **CV** is sampled when a channel takes a note and HELD after it (a voice still releasing stays in tune), following the input while that channel holds the gate (`cvTrack`, menu, saved). **Gate** reaches only the selected channel; a note that stays on a channel already holding a high gate (GROUP, STAY, legato) gets a 1 ms gap (`retrig[]`). **Audio** is stereo (IN L, IN R normalled from L; an L and R out per channel) and switched, both sides together, with a smoothstep crossfade, FADE 0.5 ms to 1 s (`0.5·2000^v` ms, default 2 ms). **The audio lane is a switch, not a hocket of voices**: one source has one tail, so a release and the next attack are already mixed when the switch happens -- said plainly in the design doc rather than hidden. **Channels in play** = the ON buttons, the first COUNT of those that are on (COUNT CV 1 V per channel); a channel switched OFF while selected lets go at once (COUNT dropping it does not). The ON button is an RGB latch: orange selected, blue in play, dim blue on but beyond COUNT. **Eleven patterns** (`HkPattern`, PATTERN CV 1 V per pattern): Up, Down, Pendulum (ends not repeated), Random, Random no repeat, Shuffle (each channel once per cycle, a cycle never starting where the last ended), Stride 3 / Stride 5 (where k shares a factor with the number in play the orbit closes on a subset, so each closed orbit moves on by one: 3 over 6 is 1 4 2 5 3 6), Converge (1 8 2 7...), Register (low notes to low channels over the range of the last 16 notes), Drunk. **GROUP** 1-8 notes per channel, **STAY** the chance a note stays (10%/V). **RESET** (jack only, no button) makes the NEXT note start the pattern (`fromTop`); the note sounding is not cut. Menu: "A new pitch under a held gate is a new note" (`legatoNotes`, off: a glide would deal notes). Rack's SchmittTrigger does not fire on a first sample read high, so a harness must start its inputs low. Screen: pattern and channels in play, then one lane per channel in output-row order, four seconds scrolling from the right, a band per selection and a bar per note (orange while it sounds), from two span rings (`selRing`, `noteRing`). `tools/hocket-harness.cpp` checks every pattern's order, the random patterns' rules, COUNT with a channel off, the stride over a shared factor, GROUP/STAY, CV hold and follow, legato and the gap, TRIG and its normalling, the crossfade, RESET and switching off. Design in `docs/hocket-design.md`.

49. **Concrète** (slug `Concrete`, called Reel while it was built, 2026-10-31; display names carry the accent, slugs stay ASCII) — Four lanes of samples on one tape loop (32HP, code-drawn with `sfs::PanelLabels` until the Figma pass). **Each lane's stereo out is on the panel**, L on the control row over R on the jack row, with the mix on its own plate at the right; the lane outputs are APPENDED to `OutputId` after the mix so old patches keep their cables. Plus **Concrète In** (slug `ConcreteIn`, 10HP, LEFT: per lane IN L/R with R normalled from L, a REC latch and a REC gate; **its rows are level with the screen's lanes**, `RI_Y0`/`RI_PITCH` worked out from `ConcreteDisplay`'s geometry, so change both together), over `src/concrete-messages.hpp`. Concrete Out (a RIGHT expander with the lane outs) was removed 2026-11-01 before release. The loop is 1-8 bars (BARS) with one playhead; a lane holds clips (`ConcreteClip`: a window `a..b` into a sample, placed at `t0` bars, speed, reverse, `fit`). **The rule: a lane plays the clip that started most recently at or before the playhead** (`pickClip()`), so a clip runs until its audio ends, the next clip starts, or **the loop end cuts it off** (no carry into bar 1, as on a real tape loop). **Putting a clip down is a splice** (`splice()`: drop, move, committed take): what it covers is replaced and anything it landed in the middle of carries on after it, from where that audio had got to; lengthening a clip is never destructive. Ctrl(Cmd)-drag on a clip's body drags a copy (spliced on release; the original stays) -- NOT Option, which Rack uses to pan. **Trims go finer with the Rack knob modifiers**: Ctrl (Cmd) 1/16, Ctrl+Shift 1/256, off the grid, with a magnified view of the audio round the edge at the mouse's own scale (`drawTrim()`) and the time in the sample. **Delete:** `ModuleWidget::onHoverKey` acts on Delete and Backspace, press and repeat, BEFORE it offers them to its children, so a child's `onHoverKey` never sees them and the module is removed; a screen that wants those keys must catch them in the ModuleWidget subclass (`ConcreteWidget::onHoverKey`) and in `onSelectKey` (the selected widget hears keys first). A clicked clip stays selected until the screen loses the selection. **The view is whole bars**: 1/2/4/ALL in the header (and Ctrl+scroll; plain scroll stays Rack's), on bar lines, paging with the playhead (menu), held three seconds after a hand touches it; an overview strip always shows the whole loop and is dragged to move the view; saved (`viewStart`/`viewLen`). Every second quarter note is shaded and every beat lined. **Curves are vector points** (`pts`, UI thread, saved as `"points"`), joined by straight lines and rendered into `curve[][][]` (256 a bar) for the audio thread by `renderCurve()`: click adds, drag moves (between its neighbours), double-click/right-click/Delete removes, two on one bar make a step and a third has no effect, so none is kept (`pruneCurve()`, `fullBarPoint()`); dragged, a point stays on its bar until 2.5 mm sideways, Shift holds it there. **Speed is varispeed** (x1/8..x8, pitch and length together); **Follow the tempo** keeps a clip `fit` bars long by working its speed out from the bar length every sample. Tempo: CLOCK x clocks per bar (counted between BARs, else the menu's 16), BAR alone, or BPM; **a clock drives the playhead** (each edge lands it on the grid, it never runs past the next clock, the first clock after a reset is the downbeat, BAR snaps to the nearest bar line) and **a clock that stops stops the tape** (1.5 periods). Voices read at their own rate, so a late clock moves the playhead, not the audio. **Every edge is a 3 ms fade** (a lane that should switch fades the old voice out in a ghost while the new fades in; a natural end fades before the last sample). Four **curves per lane** (VOL square law, FILTER = Phase's DJ filter, PAN as balance, **PITCH** = varispeed on the lane, ±12 st, `laneRate[]`, points on semitones while the snap is on), slewed 5 ms; chain clip → VOL → FILTER → PAN, mix soft-clipped. PITCH changes duration too, so a clip can run out before or be cut off short of its drawn end (the screen draws it without the curve); a voice started mid-clip integrates the curve (`pitchedBars()`). **Recording**: an armed lane with a cable records while the tape moves, monitors its input through its curves, and the take becomes a clip where it was made, spliced in; held across the loop end it splits into two takes. Two take buffers per lane (FREE → READY on the UI thread → REC → SEALED on the audio thread → committed on the UI thread); one READY while Concrete In is attached, the second allocated when the first starts recording, so nothing is allocated in `process()`. **Clips and curves are written by the UI thread only** (`uiService()`, called from `ConcreteWidget::step()`); a clip's `gen` changes with its mapping, samples are published by atomic pointer and freed a second after nothing refers to them. Takes are written into the patch storage as 16-bit stereo WAVs (`concrete-take-<id>.wav`); loaded samples are kept by path, and copied into the storage too with "Keep copies of loaded samples in the patch". `tools/concrete-harness.cpp` (checks against libRack, including Delete through Rack's real event routing, and the cost: 0.5% of an M4 core with four lanes playing and every curve moving). Design in `docs/concrete-design.md`.

50. **Canopy** (slug `Canopy`, called Tongue while it was built, 2026-11-03, shipped in 2.24.2) -- A steel tongue drum played by drops falling past leaves you place, or directly from GATE (28HP, code-drawn with `sfs::PanelLabels` until the Figma pass, drawn on the faceplate with no screen, so `NO_SCREEN_SLAB` in the reticule tool; a tight grid so the screen gets the room, foot jacks with inputs at the left and outputs at the right, and DROPS / LEAVES / DRUM groups above). The drops are real objects: spheres under gravity in a 3D volume, stepped at a fixed 2 kHz, appearing anywhere in a column as wide as the drum (SCATTER narrows it; X and Z move it and it narrows to stay over the drum, since at full SCATTER moving it only pushed drops against the edge and the drawn column did not move), bouncing off leaves and the shallow dome. **Every landing sounds**: all of the top is one piece of steel, so the tongue under a drop receives the whole hit, off a tongue the nearest ones receive part of it and the shell sounds louder, and on one its neighbours ring faintly (`hitDrum()`). **A leaf hit is silent.** **The tongue count follows the scale** (`tongueCount()`): two octaves of a scale of up to eight notes, one octave of a longer one, at most 16, so pentatonic gives the common ten; the lowest note is the big tongue in the middle and the rest go round it, rising up alternate sides from the front. A hit reads the clamped-free beam's own mode shapes at the point it lands. **MATERIAL is water, rubber, wood, glass, steel, or Mix**, where each drop chooses one and keeps it. It sets weight (level is mass^0.35 x speed), contact time (Hertz reduces to r x v^-1/5 once mass goes as r^3; the table's times are longer than real ones or every material would sound alike) and bounce. Water does not bounce: it breaks into pieces about half its radius that strike again, and a piece of 0.024 radii or more breaks again, so big goes to medium and then small. A drop is not removed where it sits: one settled for 1.5 s or in play for 15 s is released (`release()`), the hoop and the draught stop acting on it, it rolls off the rim and is removed below the view. **The paddles are leaves**, modelled as surfaces that the physics and the drawing both read (`canopyLeafShape()`, `leafLift()`, per slot and saved by slot): an arch along the length, a fold up from the midrib, a twist and a swept midrib over a **form** from the menu (Monstera by default, Beech, Maple, Ginkgo, Oak, Willow, All forms in turn): a distance from a centre point per angle (`formFromOutline()`), because a width along the midrib cannot draw a lobe that points anywhere but sideways, and read by the physics, so a small drop falls through a monstera's cut; so a contact on the face uses the surface's own slope and a drop runs along the fold and off an end. DENSITY (knob + CV, 0-12, default 3) sets how many are in play, with places spread by a low-discrepancy height and the golden angle so any first N spread through the column. They BEND: a damped spring about the stem, pushed down by a hit in proportion to mass, speed and distance from the stem, whose surface velocity counts in the bounce, so a drop on a leaf coming back up is thrown. A flat plank only redirected what landed on it and few drops met one; a leaf's size comes from its form, in real proportion against an assumed 45 cm drum (`CP_FORM_LEN`, monstera 30 cm, oak 15, maple 12, beech 10, willow 8, ginkgo 6; beech and monstera sourced, the others estimates), because on a 30 cm drum one mature monstera is as wide as the drum and five hid it; inertia rises with length cubed, and dragging an end only steers. **LEAF is leaf (the default: waxy, thin, springy), felt, rubber, wood, glass, steel, or Mix (a different material per leaf)** (`CP_LEAF_MAT`): a drop's bounce is multiplied by `give`, friction averages the two surfaces, `splash` decides whether water breaks up, and `hz`/`zeta` how it bends, so a glass marble rebounds 0.08 off felt and 1.03 off rubber. A leaf is silent, so its material reaches the sound only through where and how hard drops then land. **Friction has to be Coulomb**: taken as a fixed fraction per contact it ran on every physics step a drop lay on a surface and stopped it dead, and a drop too slow to leave the surface is rolling, with 15% of that grip. **DRIFT, TILT and SPEED** move each leaf round where it was put: two sines per axis at rates no two leaves share, so it never quite repeats, bounded by the knobs (position up to 0.42 drum radii, height 0.22, swing 1.1 radians, pitch 0.22 of the length); at zero a leaf stays exactly where it was put. The audio thread builds `live[]` from the published `home` bank and both the physics and the screen read `live`. **Hit rate**: a **draught** bends a thrown drop back over the drum from radius 0.86 on, rather than a wall it would visibly bounce off, and a hoop round the rim turns back one rolling off. 97-100% of drops reach the drum. **Level and noise**: the default settings average about 1 V rms against Loom in Auto at 1.55 V, and one glass marble peaks at 5.5 V against one Loom pluck at 7.7 V. A single hit's tail measured as clean sines; what was removed is an unfiltered white noise burst on every contact and most of the overtones on tongues rung through the body (their inharmonic partials piled up), and a tongue fades out over about 50 ms once 47 dB down. **GATE (poly) strikes a tongue directly**, with no drop: V/OCT picks the nearest tongue, folded by octaves into the drum, or channel N plays tongue N with V/OCT unpatched; VEL is how hard; MATERIAL and SIZE are the mallet. RATE counts down in gaps at the present rate, so turning it up acts at once. The mode ratios are ESTIMATES: little has been published on measured tongue drums. SCALE defaults to Pentatonic Minor rather than the bottom of the list, because a tongue drum a semitone apart does not sound like the instrument; like Canon, the voltage is therefore not the index on a new module. The screen is a perspective camera (`CanopyView`) on the same physics: two shells welded at the rim, the top a plain dome with a hoop, tongues cut in as thin U-shaped lines with slits, after a real drum, in flat fills and thin ink with no gradients or highlights (a drop is a circle, darker for heavier; a leaf is small flat facets shaded by which way each faces, with outline, midrib and veins); a drop's shadow on the dome so a height can be read. Drag a leaf to move it level, shift-drag for height, drag an end to steer it, drag empty space to orbit. **TYPE** (trimpot on the INSTRUMENT row, `INSTRUMENT_PARAM` + `INSTRUMENT_INPUT` 1 V per instrument, both appended; a patch from before it opens as the drum; a change fades the output out over 5 ms, switches, and fades back in): the tongue drum, or a **zither** (2026-11): graded strings running toward the viewer (low and long at the left) over a board that leans toward the viewer, `CP_Z_*`. Strings are modal, 12 harmonics each, excited by `sin(n pi xi)` at the point a drop hits (`startContactZ`), so a hit at the middle has no even harmonics. A drop wider than the 0.1 spacing **rests on two strings and rolls down them** (`stepZither`): while it touches a string it damps the harmonics that move most where it sits and SUSTAINS the rest, each harmonic pushed along in step with its own motion like an EBow, more for heavier and faster drops (`touchString`, `CP_Z_PUMP`, read by the audio loop through `zTouch/zDamp/zRub`); rubbing it with noise was accurate and unpleasant. The draught acts only on drops clear of the strings: acting on rolling ones it pulled them back up the strings, and they swung there for 15 s. One that falls between knocks the board. The drop column and the draught are scaled onto the string bed (`bedScale`), or most drops miss the strings. The voice arrays are `CP_VMODES` = 12 and the drum loops over its first `CP_MODES`, so every drum render is bit-identical to before the zither. The third TYPE is a **steel pan** (2026-11): a low-C tenor, C4 to E6, 29 pads in a concave bowl hung tilted toward the player (`cpPanY`, `CP_PAN_*`), so drops roll down across the pads to the low point and fade there (`CanopyDrop::fade`) rather than piling up. Outer ring the lowest octave, middle the next, five in the centre; round each ring the notes go in fifths and each octave lies straight inward (`layoutPan`). Each pad is tuned to fundamental, octave and twelfth with untuned partials above (estimates); a hit near a pad's edge brings out the upper partials (`startContactP`), and pads whose partials meet (fifth, octave, twelfth) ring with it. Contact is 0.3 of the table's, as a pan stick bounces straight off. A drop ROLLING on the pan sounds it (`rollPan`): crossing a pad's groove knocks that pad, and rolling over one is a run of small bumps, each a soft tap. The skirt is drawn after the pads and the drops in the bowl, so it hides the near part from a low camera. Menu **Steel pan tuning**: Chromatic, Tuned to the scale (each ring holds the scale's notes in order), or Chromatic with notes outside the scale damped (default, `panTuning`, saved). Voices are 32 (`CP_MAXN`; tongues and strings stay at 16, `CP_MAXT`), and with more than 16 notes POLY carries the 16 loudest (`polyMap`). The fourth TYPE is **singing bowls** (2026-11): one bowl per note of the scale over one octave (3 to 8, `layoutBowls`), the lowest and largest in the middle, the rest round it on cushions on a table; each drop picks a bowl with equal chance so the big one is not favoured. The shape is a hammered Himalayan bowl (`cpBowlOuter`: flat foot, belly, inturned mouth, round lip), and a drop meets its real cross-section (`cpBowlSection`), so it strikes the belly, the lip or the inside; the lip is frictionless and pushes a drop off, and the draught over the bowls acts only above the rims (a thin rim with friction, plus the draught, used to hold drops on it). The drawing shows only the wall that faces the camera, outlined at its lower edge. Then **wind chimes** (TYPE 4: tubes on a ring as free-free beams, with a clapper and sail; every piece a pendulum, `CpPend`, so one drop sets off a run of notes), **handpan** (5: a convex shell, ding plus eight dented fields in the makers' zigzag, using the pan's pads), **bonang** (6: kettle gongs in two rows on a frame following SCALE; the boss gives the note, the flat top a muted knock; partials ESTIMATED), and **marimba** and **balafon** (7 and 8: one bar engine, each bar with its own axis `ux/uz`; the marimba a chromatic two-octave keyboard laid in a CIRCLE, naturals as spokes on an outer ring and raised sharps on an inner one, tuned 1 : 4 : 9.9 with out-of-scale bars damped; the balafon one row of the scale on gourds whose membranes buzz above a threshold, a one-sided flattening of the note so the buzz is its own harmonics, not noise). Over the bonang and the bars a drop in flight is steered toward the nearest kettle or bar in the last 0.7 of its fall (`steer()`), since thrown drops otherwise fall through the gaps. Levels were set by how often the output limiter engages (`lim` measurement in the design doc), because long overlapping tails driving it were heard as distortion. Instruments 2 and up keep notes from C4 and V/OCT picks by absolute pitch (`padForNote`). The draughts over the chimes, the bonang and the bars act only on drops in flight (`CanopyDrop::air`). Five partials (1, 2.72, 5.12, 8.21, 11.92), each a pair split by `CP_BOWL_SPLIT` along a per-bowl axis `bAx`, so a hit on that line holds steady and one between beats (`bowlShape`). A drop rolling inside sustains the bowl through the zither's pump at a quarter strength (`touchBowl`). Water stays in a bowl (`T.water`), lowering its note and shortening its ring, and dries over `CP_BOWL_EVAP` s. The panel heading reads INSTRUMENT. **CV and TRIG out** (2026-11, at the left of the output plate, which was widened for them; outputs appended): every note struck, by a drop or by GATE, as a 1 ms trigger and a 1V/oct pitch held until that channel's next note (`noteOut()`, called from each instrument's hit at the voice the hit lands on, never the neighbours or the shell; hits under A = 0.05 send nothing). The pitch is the note as tuned, so water in a bowl is not counted. Channels and allocation are menu items, saved (`noteChans`, default 1; `noteMode` Rotate, or Reuse: a note struck again goes to the channel that carried it last). **RATE fully left is none at all** (`cpRate()`, `CanopyRateQ`): the bottom 4% of the knob ramps the old exponential curve (0.05 to 12 drops/s) down to zero, so Canopy can be played from GATE alone, and above that the curve is unchanged, so saved patches fall as before. RATE CV now moves the knob's position (a volt is one doubling, `/ log2(240)`), which is the same rate as the old multiply everywhere above the ramp and lets CV open a knob that is fully left. `tools/canopy-harness.cpp` checks all of it against libRack (0.8% of an M4 core in heavy rain on the drum, 1.6% on the zither); `render DIR` writes listening WAVs, the zither's as `zither-*`, the pan's as `pan-*`, the bowls' as `bowls-*`. Design in `docs/canopy-design.md`.

51. **Pole** (slug `Pole`, built 2026-11-14, hidden) -- A stereo filter of four pole pairs (20HP, code-drawn with `sfs::PanelLabels` until the Figma pass). Each pair is a TPT state-variable filter; pair i sits at `CUTOFF * 2^(SPREAD * pos_i + trim_i) + SHIFT` (`PO_POS` = -1.5 -0.5 0.5 1.5; `trim` dragged on the screen), so CUTOFF moves every pair by one ratio and SHIFT by one number of Hz (a harmonic layout goes inharmonic). WIDTH is bandwidth (right = wider), MODE moves only the zeros (LP > BP > HP > notch, continuous, `poModeW`), TOPOLOGY crossfades series to parallel (menu: four bands, or two chains of two), LAG makes each pair follow CUTOFF through its own staggered slew so a fast move fans them out, DRIVE saturates before each series stage. The prototype measured three things that set the design. Coincident resonances MULTIPLY in series, so each series pair shares its Q with the pairs it overlaps (`shareQ`: four gathered pairs of Q 8 rise 18.5 dB, not 72); series bandpasses spread apart lose up to 44 dB, so the level is corrected from the ANALYTIC response (`magAt`, exact for the TPT SVF via prewarped bilinear, matched by sines to 0.0002 dB) with the peak allowed to rise as sqrt(Q/0.707); and order is inaudible without DRIVE (-104 dB), so ORDER is a menu item -- except while coefficients move, which is why the pairs are placed BEFORE the first Q share-out (the first build was -35 dB from sixteen samples at the 8 Hz floor). **STEREO** (1 V per relation): Linked, Offset in octaves, Offset in Hz, Mirror (R opposite in log frequency about 1 kHz, AMOUNT moves the axis ±2 oct, knob and CV both mirrored, LP mirrored to HP by default), Spread (R's layout x (1 - 2 AMOUNT): gathered at 0.5, reversed at 1), Independent (the knobs are a view onto `val[edit]`, switched by L/R tabs on the screen, as Kit's instruments). Every CV input reads a 2-channel cable as L on 0 and R on 1, in any relation. Screen: the response after the level correction, L filled, R as a line when it differs, each pair a mark on its curve where it actually is. **Nothing reaches the filter in one step** (2026-11-15, user heard clicks): every setting glides through a 6 ms one-pole (`PO_GLIDE`) except CUTOFF's CV (FM); series order, parallel end and the stereo relation change under a 5 ms smoothstep duck, a new relation restarts R at its new settings with empty filters (`snapSide`); the level correction is two poles, each stage's rate set by its own direction of change. CUTOFF's CV has its own one-pole, 3 ms by default (menu: Off for audio-rate FM, 1, 3, 10 ms), because a zero-attack envelope opening a closed bandpass makes the signal stored in the filter's states ring at the new frequency (43 dB below the input above 8 kHz, 84 dB with 3 ms). **Starting points** (menu, `PO_PRESETS`) set the prototype renders' settings and show on the screen which control to move, because each render was made by moving one control. 1.0-1.2% of an M4 core. `tools/filter-proto.cpp` is the Rack-free prototype that rendered the listening WAVs; `tools/pole-harness.cpp` checks the curve against sines, the level across SPREAD, order, every stereo relation, LAG, stability under random CV and audio-rate FM, and cost. Design in `docs/pole-design.md`.

52. **Garamut** (slug `Garamut`, built 2026-11-22, shipped in 2.26.0) -- A slit drum (20HP, code-drawn with `sfs::PanelLabels` until the Figma pass): a hollow column with a slit, the wall either side of it a LIP with its own note. **GATE L / GATE R strike the left or right lip** (poly, one strike per rising edge per channel) at the height **Y** gives (knob + poly CV), with poly VEL; **every channel plays ONE shared drum**, so a strike can land on a lip that is already ringing. **ROLL** (poly gate) strikes at ROLL RATE for as long as it is high, two hands taking turns (`garamut::Roller`: second hand 8% lighter and a little off the spot, ±6% timing, ±5% velocity), on the lip that channel last struck, or alternating lips from the menu (`rollAlternates`, saved). The engine is `src/garamut-engine.hpp`, free of Rack: each lip is 18 modes (6 along the slit, clamped-clamped beam, x 3 across, clamped-free), orthotropic for wood, with 5% of a closed shell's curvature stiffness; the air is a Helmholtz resonator through the slit plus 3 Webster modes up the column (tabulated per SHAPE at startup), **driven by the lips one way** (the cavity's back-reaction is 0.5% of a lip's stiffness; a study of a Nigerian slit gong found the same). The mallet is Kit's Hertzian contact at 8 substeps a sample, reading the lip's own displacement. **An impulse goes into Re(y), the velocity**: the first build added it to Im(y) and created energy on every strike (a roll reached 113 V). **The mallet scales with SIZE** (mass ∝ H³, tip ∝ H), which is what keeps level flat across SIZE (it ran 33 dB before); SIZE is then a transposition that also changes ring time. **V/OCT and TUNE keep the mallet's mass and stiffen its contact by pitch²**, as the lip stiffens, so transposing is level-flat too (felt an octave up was 30 dB down). The output gain glides while the drum rings and snaps while it sleeps (a change made in silence used to leave the first strike at the old level). `MalletNow::tipR` was once never set and the SIZE scale multiplied the garbage on every update, NaN within half a second of turning SIZE; the harness now sweeps every control during a roll, and a non-finite output clears the drum. INTERVAL solves the right lip's thickness from `omega^2 = a h^2 + c`, exact to 0.00 cents. SHAPE runs square column → round → pear; MATERIAL cedar → hardwood → aluminium → steel (metal lips are thinner, or steel sits two octaves up); MALLET felt → rubber → wood → brass; SLIT lengthens the lips (lower) and widens the slit (air higher) together. **Screenless** (`NO_SCREEN_SLAB` in the reticule tool): the column is drawn on the faceplate in the panel's inks (`gmPal()`, light and dark) from the engine's own geometry, lips fill orange as they ring. **One mallet per channel** of GATE L / GATE R / ROLL (`chCount`, `chY`, `chSide`, `chHit`), always drawn, resting outside the column's outline on the lip it last struck; on each side the first rests closest and the rest fan out a step further each, alternately above and below it (the steps shrink so sixteen fit); each ring and the base run from the outline's right point to its left (`frontArc()`), since seen from above the outline's outermost points lie past the front-facing angles and a ring drawn over those alone left gaps at the corners; a stroke swings the head in to the lip. Click a lip to strike it (`GM_MOUSE`, the engine's 17th channel). `tools/garamut-proto.cpp` measures the engine and writes `renders/garamut/`; `tools/garamut-harness.cpp` checks the real module against libRack (1.9% of an M4 core with 16 channels rolling, 0.15% idle). Design in `docs/garamut-design.md`.

53. **Battery** (slug `Battery`, built 2026-11-23, shipped in 2.26.0) -- Polyphonic drum sequencer (34HP, code-drawn with `sfs::PanelLabels` until the Figma pass): eight lanes by up to 64 steps (four pages of 16, all eight lanes on screen), eight patterns. **A new module is blank**; the context menu's **Templates** loads 27 of Fill's sets (`btTplGroups()`, read once from `res/patterns/drum-patterns-v2.json` by `btLoadTemplates(path)`): the main groove into the pattern on screen, or every variation (sparse, main, lift, fill) into patterns 1 onward; Fill's `v`/`a`/`p`/`r` rows become velocity, full velocity, chance and ratchet (capped at 4), and its swing is shown beside the name since Battery has none (swing the clock). A step is on/off, VEL, ACCENT, CHANCE, ROUTE (the chance of the lane's B channel) and RATCH (1-4 hits inside the step); CHANCE is drawn first, then ROUTE once for the whole step. **Lane N is channel N (A) or N + 8 (B)** on the 16-channel GATE/VEL/V/OCT outs, and the same signals come split on 8-channel A and B outs, because Kit reads channel N as instrument N and has eight: one 16-channel cable into a Kit loses the B side. V/OCT is a note per lane and side (lane menu; default channel N = C4 + N semitones) for samplers that pick by pitch. Per lane and pattern: length, play order (FWD BACK PEND PING RAND DRNK, and **SER**: every step once in a shuffle, a new shuffle never starting on the step the last ended on), rate (/4 .. x4, placed from the measured CLOCK period and held short of the next pulse, as Count). **No running random generator**: every draw is `btHash(seed, lane, kind, pass, step)`, so **LOCK** freezes each lane's pass number at the pass playing (`Run::lockPass`, and `lockWalkStart` for the drunk walk) and that pass repeats exactly, a locked serialist keeps its permutation by not rebuilding it while `(pass, len)` is unchanged, NEW changes the seed, and a restart moves an unlocked lane's `passBase` on so a reset draws afresh. Seed and locked passes are saved. BIAS (knob + poly CV, ±5 V = ±100%) adds to every ROUTE. Patterns: (NEXT count + knob + CV) mod 8 as Canon, NEXT skips empty ones; a change waits for BAR when patched, else for the end of the longest lane **that has steps** (`masterLane()`, or an untouched 16-step lane would set every cycle), and restarts every lane; the menu's "When a new pattern starts" can instead start it on the next step with every lane keeping its position (`switchNow`). A BAR up to 5 ms before its clock waits for it (`barWait`), up to 5 ms after belongs to it. A hit on a still-high gate goes low 1 ms first (`gapT`). RUN latch + gate, RESET (next clock plays step 1), poly MUTE + a mute per lane on screen, EOC. **ACCENT** (2026-12, `BtStep::acc`, outputs appended) is a second gate on the 16/8/8-channel ACCENT outs, high exactly with the gate of an accented hit (every ratchet of it) and no change to the velocity; the plate's rows are now GATE VEL ACCENT V/OCT at 10.16 mm (`BT_OY`). Screen: tabs STEP VEL ACCENT CHANCE ROUTE RATCH (ACCENT is the last `BtTab`, since the open tab is saved by number; `BT_TAB_ORDER` draws it third), page tabs, lanes with length (drag) / order / rate (click), patterns along the foot (click edits, double-click plays next), right-click a lane for Euclidean fill, rotate, randomize, copy/paste/clear and the notes; right-click a page tab to copy, paste, clear or duplicate a page (all eight lanes; duplicating lengthens only lanes that end at that page's last step, `duplicatePage()`). `tools/battery-harness.cpp` checks it against libRack (0.29% of an M4 core). Design in `docs/battery-design.md`.

54. **Wake** (slug `Wake`, built 2026-11-23, shipped in 2.26.0; the user asked for "lightcycle", renamed because "light cycle" is TRON's and the plugin already has Cycle) -- Up to four cycles drive on a grid and leave trails (28HP, code-drawn with `sfs::PanelLabels` until the Figma pass). Grid 32/48/**64**/96 columns, rows from the screen's proportions (`wkRowsFor()`, Square 13/19/26/39), menu, a change clears the arena. **Grid shape** (menu, `shape`, saved; 2026-11-24): Square, **Hex** (6 headings, 60-degree turns, odd rows shifted half a cell) or **Triangle** (cells alternate down/up, `hasEdge()` by the parity of x + y, 3 neighbours, so every move is a turn). Everything goes through `stepRaw/stepFrom`, `left/right/back`, `nHead()` and floor coordinates `wxOf/wyOf` (neighbours 1 apart on every shape, `worldW/H`, wrap periods `periodW/H`); Square paths are kept exactly as they were. On Triangle "straight on" is the other way from the last turn (`lastSide`), a LINE turn is two same-side moves, and a key or TURN that lands on the wrong side queues the second move (`pendTurn`); Zigzag/Spiral count line turns. Hex and Triangle need even rows so an open edge lands on a matching cell. **A turn limit makes dead ends the flood fill cannot see** (the last cell of a shifted Hex row, entered heading east, has nothing ahead): every Hex lifetime was ~100 cells until `movesAhead()` (4 moves deep, turns as allowed) capped each candidate's room; `Cand::fill` keeps the raw count, since the fill-sharing shortcut must not copy a capped one. Six-heading intervals are `{N, E, E-N, -N, -E, N-E}` from the set's two, so Every cell is path-independent (Hex + fifth/major third = the Tonnetz). The screen builds the floor and the jagged rim from cell edges (`buildFloor()`, cached), and a Triangle bike points along its line, not each zigzag. **A step**: every due cycle `choose()`s on the board as it is, then due tails go (`popTail`), then all move at once, so a head may enter the cell a tail just left; a crash = an edge (Solid, default; Open wraps), any trail including its own, or two heads into one cell (both). On a crash: CRASH gate, trail removed (`dropTrail`, kept as a half-second ghost on screen), restart after the delay (menu, default 2 steps, counted from the step AFTER the crash) at a random free cell with 4 free ahead and 4 from any head. **Pitch** is a note of ROOT + SCALE (plugin convention: `root-cv.hpp`, `busResolve()` so Key's scale bus works, SCALE on Chromatic by default) inside RANGE (1-4 oct) above the root. **NOTES** (trimpot + 1 V/mode CV, global, `WkNotes`): Turns (each turn adds the new heading's interval, default N +12, S -12, E +7, W -7, five more sets in the menu; the semitone total `acc` is `busSnap`ped THEN folded, so it stays on the scale), Every cell (added at every move), Steps (`deg` +1 on a right turn, -1 on a left, wraps at RANGE), and four position modes that pick a degree of RANGE octaves + the top root (`posDegree()`): Column, Row, Room (`roomNow`, the flood fill `choose()` already made for the move taken, `roomFor[]`, against W*H) and Chase (Manhattan distance to the nearest head; alone = root). GATE fires per turn / per move / when the position degree changes, and at each start; 1 ms low before a retrigger (`WkGate`), half the cycle's own step or 5 ms. `noteSemis()` re-reads the scale every sample, so a scale change requantizes held notes. **Score**: +1 a cell, +50 (`WK_KILL`) when another cycle crashes into your trail; 0.01 V a point, wraps at 10 V (menu: holds); saved. **Styles** (STYLE trim + 1 V/style CV per cycle): Straight, Careful, Hunter, Random, Hugger, Zigzag, Spiral, Keys; "room" is a flood fill per candidate move, reused when a move lands in an area an earlier fill covered (`stamp[]`). An unsafe wish (under half the best room) falls back to Careful. **Keys** are RELATIVE turns on keys Rack only uses with Ctrl/Cmd (the user asked for keys that do not compete): click the screen (`setSelectedWidget`), Z/X turn the first Keys cycle left/right, comma/period the second (`keysCycle()`); per-cycle SPSC queue of -1/+1 (`pushKey`/`popKey`, 0 = empty); repeats and releases are consumed too; the arrows are left to Rack, which scrolls with them; nothing is taken while no cycle is on Keys. The harness drives them through Rack's real `EventState`. Rack's own key handling was read from libRack: Scene/RackWidget/ScrollWidget offer a key to their children first, and ModuleWidget acts first only on Ctrl/Cmd combinations, Delete/Backspace, F1 and F4. **Screen** (menu, `view`, default 3D): **3D** is a perspective camera (`Cam`, yaw + elevation orbiting the arena centre, dragged on the screen, double-click resets, `camYaw`/`camElev` saved, refitted to the arena every frame) drawing trails as semi-transparent walls (`WK_WALLH` 0.9 cells), the arena edge as a low wall, and each cycle as a motorcycle 1.9 cells long (a convex extruded side profile, only the faces toward the eye drawn, wheel rims in its colour) with a glow where the wall leaves it. **Walls are drawn as light (`NVG_LIGHTER`) and one panel per straight stretch** (`addTrail()` merges collinear cells): a panel per cell showed its seams as tiling, and depth-sorting the panels every frame made overlaps flicker as the order shuffled. Additive walls need no order among themselves; only the solid bikes are ordered, and the walls are binned into the gaps between them (`bin[]`) -- but a stretch is ordered ONLY against the bikes whose screen box it overlaps (`bikeBox()`), and where it overlaps one and passes it in depth it is cut at that bike's depth (`parts`). Binning whole stretches by their midpoint made long walls jump from behind a bike to in front of it as they grew, which the user saw as flicker (found frame by frame in their screen recording). The upper band of each wall is a second, brighter panel rather than a gradient, so it is lit in true perspective. Cycles are drawn between cells using `moveT`/`moveDur`, and a trail at its TRAIL limit shrinks smoothly at the tail (`tmaxNow`). **Flat** is the original top-down view. TRAIL 4..1024 cells or no limit (default). Per cycle: ON latch lit in its colour, TURN trigger, and right-click its name on the screen for style and speed (every 1-4 steps). RATE 0.5-32 steps/s or CLOCK one step per pulse; RESET clears arena and scores. `tools/wake-harness.cpp` checks it against libRack (0.58% of an M4 core, four cycles on 96 x 39 at 32 steps/s; Hex about a quarter more), including each shape's geometry, lines, key turns, intervals and lifetimes. Design in `docs/wake-design.md`.

55. **Diapason** (slug `Diapason`, built 2026-11-26, shipped in 2.27.0) -- A pipe organ in three divisions (40HP, screenless, code-drawn with `sfs::PanelLabels` until the Figma pass). Great, Swell and Pedal each have their own poly V/OCT + GATE and their own stops (17, plus the Swell tremulant), joined by three couplers (Swell to Great, Swell to Pedal, Great to Pedal). **The engine counts PIPES (rank x key), not voices**: a coupler plays the same pipe, so a key held through two routes sounds once, and drawing a stop under a held key makes its pipe speak. A pipe is three harmonic groups (fundamental, 2-3, 4+) read from band-limited half-octave tables, each with its own onset delay, rise and overshoot per family (principal octave-first, flute chiff, slow string, reed upper-first), plus a resonator noise burst; speech time is `12 ms + 10 periods`, and a settled pipe reads ONE summed table, which is what makes a full organ 1.7% of a core. Each division has a reservoir that sags under the air its speaking pipes draw (`WIND`), the tremulant shakes the Swell's, and the Swell is enclosed (SWELL pedal: -20 dB and a 700 Hz lowpass closed). Pipes alternate C side / C# side, larger further out. **The room is IN the module** (reversed 2026-11-26 after listening: no large organ is heard dry): ROOM picks one of Cistern's spaces by slug (`DP_ROOM_SLUG`, Old Church default) and runs `src/cistern-engine.hpp` on a worker that traces only on a ROOM or sample-rate change and hands over a whole Reverb through atomics, the last room ringing out; the case's two sides feed the room's two sources (`dpPlace()`: the space's source position, raised toward a gallery, up to 6 m wide); MIX is Cistern's direct-sound mix. A room adds about 2% of a core since the tail optimisation. **A room comes in within ~0.1 s**: its decay ships as a table (`DP_ROOM_DECAY`, written by `tools/diapason-rooms.cpp`, checked against the engine by the harness), the first trace is 3000 rays (`DP_RAYS_QUICK`), and the full 60000-ray trace is cross-faded in about 1.5 s later through Cistern's `Reverb::adopt` (`incoming`/`retired`); it took 2-4 s, playing dry. With ROOM off the menu can send the two sides to LEFT and RIGHT for a separate Cistern. Eight general pistons: `(NEXT count + knob + CV) mod 8`, a change draws that registration, SET stores, a loaded patch keeps its hand registration (`pistonInit` from the saved `piston`). Pitch is the nearest key (an organ cannot bend), folded into the compass (manuals C2-C7, pedal C2-G4); the menu split sends low GREAT notes to the Pedal. The faceplate draws the case: pedal towers, the Swell's shuttered boxes, the Great flats, a pipe orange while it speaks, click a pipe to play it. **The default drawing is 3D** (menu **Case drawing**, `view` 1): the organ as it would stand in a gallery (`draw3D()`, drag to turn it, double-click to reset, `view`/`camYaw`/`camElev` saved; clicking does not play in 3D, so the menu's Front view is the one to play from): each division on its own chest, a stop's pipes in one row across it, every pipe as long as its pitch makes it (open half a wavelength, stopped a quarter, diameters halving on the 16th semitone), the Great's ranks of 8' and above sharing each key's channel, the Swell in a box behind the Great whose shutters open with SWELL, the Pedal in two towers spread wide, C side left. `tools/diapason-case-svg.cpp` renders it to SVG from the real drawing code, for when Rack cannot open a window. Engine `src/diapason-engine.hpp` (free of Rack), `tools/diapason-proto.cpp` (engine checks + renders to `renders/diapason/`), `tools/diapason-harness.cpp` (the module against libRack, room included; `render DIR` writes the module's own output), `tools/diapason-presets.cpp` (writes `presets/Diapason/` from the real module; the plugin's first presets, and `build.sh dev` renames the plugin inside its copies). Spectra and speech are ESTIMATES. Design in `docs/diapason-design.md`.

56. **Stray** (slug `Stray`, built 2026-12-03, shipped in 2.28.0) -- A stereo delay that does not always read from the same place (16HP, code-drawn with `sfs::PanelLabels` until the Figma pass). The buffer is SPAN (1-16) times TIME (20 ms-5 s, or a ratio of CLOCK); each side reads at the set delay, and at every opportunity (EVERY, 4 repeats to 1/8) there is a CHANCE it crossfades (FADE) to another point on the POINTS grid (whole repeats to eighths, or anywhere). STEREO = the chance R chooses for itself; CHANCE 0 is an ordinary delay. **Scheduled fades END on the boundary** (decided FADE ahead) so an attack on the beat is whole. **Level through a fade**: linear weights over `sqrt(Σw² + ρ(1 − Σw²))`, ρ the correlation between the two points measured as the fade starts (`correlation()`), because feedback fills the buffer with copies and a fixed law is 3 dB wrong for one case or the other. Six heads a side, integer reads unless `gliding`. **A single read point misses notes** (31% of lone plucks never echo on a given side at the defaults): the menu's "Feedback comes from: the set delay" runs `side[2..3]`, the same engine reading the set delay only, and loses none. Points before the recording began are never chosen. FREEZE writes the sample from `frzLen` ago (10 ms crossfade in), so the loop is bit-identical for ever, `frzAt` marks its start on the screen, and coming off it writes the input straight after the loop; JUMP moves at once; the screen (waveform, NOW at the right, a line per head) holds a side at the point under the mouse. MOVE/POINT outs are 2-channel (L, R). The buffer is a `Tape` the screen reads through an atomic pointer; a replaced one is kept until the module goes. 0.2% of an M4 core. `tools/stray-harness.cpp` checks it against libRack, `render DIR` writes listening WAVs. Design in `docs/stray-design.md`.

57. **Incquencer** (slug `Incquencer`, built 2026-12-04, shipped in 2.28.0) -- A set of 1-64 short sequences (1-8 bars, monophonic, sixteenths) and up to eight channels (called players until 2026-12-11; the JSON key is still `"players"`), each moving through it at its own pace, after how *In C* is performed (34HP, code-drawn with `sfs::PanelLabels` until the Figma pass). **Riley's 53 patterns are copyright: ship only our own** (`IQ_STARTER`, sixteen). Each channel is switched on or off by its number on the screen (`IqChannel::on`; the PLAYERS knob and jack are retired in place, as are VARY's) and cables carry channels up to the highest one on (`countOn()`). A channel decides only at the end of a pass (`decide()`): each sequence says how many times it is played (`IqSeq::reps`, PLAY N TIMES in the header, 0 = as many as make 8 bars, saved as `"times"` only when set), and **FOLLOW** (`STAY_PARAM`, bipolar, +50% by default) keeps to that count at its centre, moves on early to the left and stays longer to the right, each stay drawing how much of it applies (`need()`, `4^(follow * u)`; the screen shows the result as `3/11`). It replaced a FOLLOW + VARY pair whose direction and effect could not be told. **SPREAD** is the most sequences between front and back (a channel at the front waits, one SPREAD behind moves every pass, 0 = all on the lead's). **Relations** (`IqRel`: FREE BEHIND AHEAD FOLLOW TOGETHER APART CANON; on screen as phrases, MOVES AFTER, COPIES...) are to a LOWER-numbered channel only, so no circles and index order settles them; a channel kept back by its own relation (`capped()`) is not counted as the back for SPREAD, which is what makes a deadlock impossible. CANON reads a 256-entry half-step history (`ring`) and has no position of its own; events carry the position WITH its lap, or a channel tied to a canon channel stopped after one lap. The lead (channel 1) has four switches: no one passes (default on), ignores SPREAD, never rests (on), moves on NEXT. NEXT is poly; GATHER brings everyone to the front channel's sequence, and NEXT then moves the group. Five endings (menu; `IQ_END_EACH` lets each channel stop as it finishes the last sequence), entries together or staggered, channels can be sent to a sequence from its menu. The engine runs in **half steps of the clock** (`halfTick()`) so x2 lands between pulses. Pitches are stored as semitones and snapped at playback; the roll has a row per degree (`iqFold()` keeps every scale in order). Draws are hashes of (seed, channel, pass). `generateSet()` writes each sequence as a small change to the last. Gate length is per channel (`IqChannel::gate`, 100% by default). Screen: tabs ARRANGEMENT (first, and where a new module opens: channels x sequences, each column headed by the sequence's notes in small, fill = how far through the stay, white bar = waiting), SEQUENCE (piano roll + velocity, under a strip of the same small notes with a line per channel, `thumb()`/`drawStrip()`) and CHANNELS (a row a channel that reads as a sentence, arrows at both ends of every value, drag or click for a list, a NOW column, the lead's switches, and a line of `help()` for the cell under the mouse); `IqTab` is saved by number and is not the drawn order. `tools/incquencer-harness.cpp` checks it against libRack (0.2% of an M4 core). **MIDI import** (menu or drop; `src/midi-file.hpp`, no Rack in it): the menu after choosing a file offers the whole file into one sequence, or a sequence per track, marker, bar or N bars (the file's own bars, so a score with a time signature per pattern comes in right), with the count of each; a folder gives a sequence a file in natural order; chords keep the top note, and what was dropped is said on the screen (`tell()`). Edits are undoable (`iqEdit()`, Rack's `history::ModuleChange`), which is why `dataFromJson` restarts the run only when nothing has played. Design in `docs/incquencer-design.md`.

58. **Incquencer Out** (slug `IncquencerOut`, shipped in 2.28.0) -- 13HP expander to Incquencer's RIGHT: a row of V/OCT, GATE, VEL, POS and MOVE jacks per channel, read from `IncquencerMessage` (`src/incquencer-messages.hpp`), 0 V when it stands alone.
61. **Shruti** (slug `Shruti`, called Bellows while it was built, 2026-12-22, hidden) -- A shruti box, and only that: other bellows instruments are to be modules of their own (the user, 2026-12-22) (28HP, screenless, code-drawn with `sfs::PanelLabels` until the Figma pass). Thirteen valves cover ROOT's octave and its top note: each is a Rack switch drawn on the box (`ShrutiValve` is an invisible overlay, `ShrutiDisplay` draws it); the jacks repeat the pattern of the valves, eight naturals and five raised accidentals, fixed at any ROOT. The box is drawn from photographs as a solid object in perspective, turned by dragging anywhere but the boards and valves (`src/solid-view.hpp`, shared with Harmonium: Wheel's look, `Eye`, `Turn` saved as `camYaw`/`camEl`, `SolidPainter`, and `Scene`, which orders solids by separating planes because nanovg has no depth buffer; `paintBellows` orders the folds by planes through the hinge; both harnesses compare the painted order with true distance from 1296 views; the back board has intake holes with a leather flap): the BACK board is the pump, hinged at the bottom, the FRONT one is hinged at the TOP, closes the reservoir and carries the valves, and pushing it in by mouse adds pressure (`press`, `Controls::squeeze`). RELEASE is a menu slider (`RELEASE_PARAM`, 10 ms to 5 s, default 0.5, time to -40 dB). A patched jack decides its valve (menu: or flips the switch on each trigger, `valveToggles`), and poly V/OCT + GATE opens valves too, folded by octaves (`foldToValve()`, a note from above lands on the top valve). The air is a pump (`Hand`, or PUMP: above 0 V pushes, 5 or 10 V full; or the back board dragged) through a one-way valve into a sprung RESERVOIR (0.15-6 l), emptied by the reeds, so the swell's depth follows from the reservoir and the valves open; PRESSURE adds a steady pressure in parallel. The reeds read a table of the slot's flow over one cycle for 17 swings of the tongue (`Tables`, shared, 4 ms to build), with Cottingham's measured threshold (0.2 kPa), playing pressure (0.8) and pitch falling with pressure; volumes, speech times and box resonances are ESTIMATES. REGISTER male C3 / female C4 / both; menu: just intonation, two reeds per note, open-valve sets. **TAP / VEL / WHERE** (appended; TAP poly) or a click on the front board taps it (`Engine::tap()`): the knock is twelve plate modes read at the spot (`Board`, added after the lid), and the jolt is a 100 ms squeeze of the air that every open reed follows; the menu slider sets the balance (`TAP_BALANCE_PARAM`); the TAP out (it was PRESSURE) carries the knock alone and, while patched, leaves it out of LEFT and RIGHT. `tools/shruti-proto.cpp` (engine, renders to `renders/shruti/`), `tools/shruti-harness.cpp` (module). Design in `docs/shruti-design.md`.

62. **Harmonium** (slug `Harmonium`, built 2026-12-22, hidden) -- An Indian hand harmonium (32HP, screenless, code-drawn with `sfs::PanelLabels` until the Figma pass). **`src/free-reed.hpp` is the reeds, air and pump it shares with Shruti** (`Reed::run`, `Air::blow`, `Hand`, `Pump`): re-run both protos and both harnesses after touching it. 42 keys (C3 to F6 in the male set), three sets an octave apart (BASS MALE FEMALE, knobs + CV, a stop drawn part way), one valve a key shared by the sets. V/OCT + GATE poly to the nearest key, folded onto the keyboard (`keyFor()`); no velocity, since the bellows set the loudness. Five drones and the coupler are switches on the drawing (`HarmoniumStop`), each with a jack (menu: gate or trigger); a drone's note is semitones above ROOT (right-click, `note[]`, saved), and ROOT moves only the drones and just intonation. The tremolo is a flap the air turns, so it speeds up with pressure. A reed uses `THRIFT` 0.55 of Shruti's air, or a triad with the coupler ran the bellows dry between strokes. PUMP steady and too low to sound a reed lets the air out (`Pump::stopped`, shared with Shruti; silent within 4 s), or one drone sounded for 10 s to over a minute; a real chord lasts 4 s or more. The drawing is a solid instrument that can be turned (`src/solid-view.hpp`): each key is a solid that dips, each stop a turned knob on a stem, and the mouse test follows the painting order (`keyOrder()`); click or slide along the keys (`hand`, a mask), drag the bellows. Chamber tones, flap, case and air use are ESTIMATES. `tools/harmonium-proto.cpp` (engine, renders to `renders/harmonium/`), `tools/harmonium-harness.cpp` (module). Next in the family: Squeezebox. Design in `docs/harmonium-design.md`.

## Build Commands

- `make` - Build the plugin (creates plugin.dylib)
- `make clean` - Clean build artifacts 
- `make dist` - Create distribution package
- `RACK_DIR=.. make` - Build with explicit Rack SDK path (default is two directories up)
- `RACK_DIR=.. make clean` - Clean with explicit Rack SDK path
- `RACK_DIR=.. make dist` - Create distribution with explicit Rack SDK path

The build system uses the VCV Rack plugin framework via `$(RACK_DIR)/plugin.mk`.

## Code Architecture

### Plugin Structure
- `src/plugin.hpp` — Main plugin header with model declarations
- `src/plugin.cpp` — Plugin initialization and model registration
- `src/quadlfo.cpp` — Drift
- `src/gsx.cpp` — GSX
- `src/fugue.cpp` — Fugue (`src/harmonic-tiers.hpp` = its deviation tiers and consonance score, shared with Canon)
- `src/fugue-expander.cpp` — Fugue X
- `src/phase.cpp` — Phase (`tools/phase-harness.cpp` = sync-out timing in every mode, level, DJ filter, poly out, and a default-settings render to compare against the previous commit)
- `src/overtone.cpp` — Overtone
- `src/intone.cpp` — Intone
- `src/tine.cpp` — Tine
- `src/meter.cpp` — Meter
- `src/meterx.cpp` — Meter X (expander; `src/meter-messages.hpp` = Meter ↔ Meter X bus)
- `src/beat.cpp` — Beat
- `src/note.cpp` — Note
- `src/swell.cpp` — Swell
- `src/shift.cpp` — Shift
- `src/wave.cpp` — Wave
- `src/vac.cpp` — Vac
- `src/muse.cpp` — Muse
- `src/gravity.cpp` — Gravity
- `src/band.cpp` — Band
- `src/cycle.cpp` — Cycle
- `src/chance.cpp` — Chance (`src/chance-markov.hpp` = note-choice tables)
- `src/record.cpp` — Record
- `src/play.cpp` — Play (`src/pushgrid.hpp` = shared pad grid, also used by Record; `tools/play-instrument-harness.py` = offline load-and-sound harness; `tools/play-module-harness.cpp` = the module against libRack: layers, crossfades, turns, voices, embedded samples, storage)
- `src/arrange.cpp` — Arrange
- `src/fill.cpp` — Fill (banks in `res/patterns/*.json`, format doc + generators in `patterns/`)
- `src/chime.cpp` — Chime
- `src/crystal.cpp` — Crystal
- `src/loom.cpp` — Loom (`tools/loom-poly-harness.cpp` = poly GATE + V/OCT against the real module)
- `src/slice.cpp` — Slice
- `src/sigma.cpp` — Sigma (`tools/sigma-envelope-harness.py` = offline envelope harness; `tools/sigma-bench.cpp` = CPU per preset with 16 voices ringing, and renders for comparing two builds)
- `src/wheel.cpp` — Wheel (`tools/wheel-dog-harness.py` = offline crank/dog harness)
- `src/kit.cpp` — Kit (`tools/kit-bench.cpp` = CPU benchmark against libRack; `src/kit-hat.hpp` = the two-plate hi-hat engine; `tools/hat-plate-harness.cpp` = its reference model and listening harness, `tools/kit-hat-check.cpp` = engine vs reference; `src/membrane.hpp` = the modal membrane, measurable without Rack; `tools/kit-stereo-harness.py` = offline stereo-image harness; `tools/kit-voice-harness.py` = renders every preset and measures decay and spectrum)
- `src/polykitin.cpp` — PolyKit In (`src/polykit-messages.hpp` = PolyKit In → Kit bus)
- `src/spool.cpp` — Spool (`tools/spool-stretch-harness.cpp` = compiles the real module against libRack and measures the time-stretched mode: pitch, level ripple, spectral flatness, loop length, cost)
- `src/flock.cpp` — Flock (panel is the designer's Figma export with outlined labels, no `sfs::PanelLabels`; PITCH/DENS/HAWK outputs retired in place; design in `docs/flock-design.md`, `tools/flock-harness.cpp` = compiles the real module against libRack and measures cohesion, propagation, startle, levels and cost)
- `src/flockin.cpp` — Flock In (designer's Figma export, no runtime labels; `src/flock-messages.hpp` = Flock In → Flock bus, one audio sample and three controls; the ring buffer lives in Flock)
- `src/field.cpp` — Field
- `src/carillon.cpp` — Carillon (was Peal; hidden, screenless; `tools/carillon-harness.cpp` = V/OCT mapping, reach, runaway, clocked and multi-pulse crossings, felts, resonance, mics, hover in every layout and cost against libRack; `render DIR` writes listening WAVs)
- `src/count.cpp` — Count (hidden; `tools/count-harness.cpp` = masks, rates, cycle, rotation and external clock against libRack)
- `src/canon.cpp` — Canon (hidden; `src/harmonic-tiers.hpp` = Fugue's tier tables shared with it; `tools/canon-harness.cpp` = compiles the module against libRack and checks patterns, set changes, the lock, wander, LEARN and normalling)
- `src/cistern.cpp` — Cistern (`src/cistern-engine.hpp` = the engine, free of Rack; `res/spaces/*.bin` = the scanned rooms, made by `tools/cistern-convert.cpp`; `tools/cistern-harness.cpp` = engine measurements, `tools/cistern-spaces-harness.cpp` = every space, `tools/cistern-module-harness.cpp` = the real module against libRack, `tools/cistern-render.cpp` = any WAV through any space, `tools/cistern-bench.cpp` = CPU per space in its steady state, with renders)
- `src/garamut.cpp` — Garamut (`src/garamut-engine.hpp` = the slit drum, free of Rack; `tools/garamut-proto.cpp` = engine measurements and listening renders; `tools/garamut-harness.cpp` = the real module against libRack)
- `src/battery.cpp` — Battery (`tools/battery-harness.cpp` = compiles the module against libRack and checks the play orders, serialist, chance, route, bias, LOCK/NEW, ratchets, rates, pattern changes, EOC, the channel layout and cost)
- `src/wake.cpp` — Wake (`tools/wake-harness.cpp` = compiles the module against libRack and checks pitch, crashes, scoring, trails, Keys, TURN/CLOCK/RESET, each style's life length and cost)
- `src/diapason.cpp` — Diapason (`src/diapason-engine.hpp` = the organ, free of Rack; `tools/diapason-proto.cpp` = engine checks and listening renders; `tools/diapason-harness.cpp` = the module against libRack; `tools/diapason-case-svg.cpp` = the 3D case drawing to SVG)
- `src/pole.cpp` — Pole (`tools/pole-harness.cpp` = compiles the module against libRack and checks the drawn curve against sines, level across SPREAD, order, the stereo relations, LAG, stability and cost; `tools/filter-proto.cpp` = the Rack-free prototype that renders listening WAVs)
- `src/stray.cpp` — Stray (`tools/stray-harness.cpp` = compiles the module against libRack and checks the plain delay, points, boundary timing, level through fades, clicks, clock, freeze, stability and cost)
- `src/incquencer.cpp` — Incquencer (`tools/incquencer-harness.cpp` = compiles the module against libRack and checks playback, the counts, FOLLOW, SPREAD, every relation, the lead, random ensembles, GATHER, endings, editing, undo, MIDI import, the expander and saving; `src/incquencerout.cpp` = Incquencer Out; `src/midi-file.hpp` = the MIDI file reader)
- `src/shruti.cpp` — Shruti (`src/shruti-engine.hpp` = the reeds and the air, free of Rack; `tools/shruti-proto.cpp` = its checks and listening renders; `tools/shruti-harness.cpp` = the module against libRack)
- `src/harmonium.cpp` — Harmonium (`src/harmonium-engine.hpp` = the instrument, free of Rack; `src/free-reed.hpp` = the reeds, air and pump it shares with Shruti; `tools/harmonium-proto.cpp` = its checks and listening renders; `tools/harmonium-harness.cpp` = the module against libRack)
- `src/solid-view.hpp` — solids drawn on the faceplate in perspective and turned by dragging, shared by Shruti and Harmonium
- `tools/offscreen-shot.cpp` — draws one module to a PNG with no window, for when the screen is locked and `Rack -t` cannot run
- `src/canopy.cpp` — Canopy (`tools/canopy-harness.cpp` = fall, tongue count and pitch, material, paddles, drift, GATE, hit rate, camera and cost against libRack, `render DIR` writes listening WAVs)
- `src/hocket.cpp` — Hocket (`tools/hocket-harness.cpp` = compiles the module against libRack and checks every pattern, the channels in play, GROUP/STAY, the three lanes, TRIG and RESET)
- `src/concrete.cpp` — Concrete (`src/concretein.cpp` = Concrète In, `src/concrete-messages.hpp` = its expander bus; `tools/concrete-harness.cpp` = compiles the module against libRack and checks clip timing, cut-offs, speed, splices, curves, CLOCK/BAR, recording, edge fades and cost)
- `src/strata.cpp` — Strata (`tools/strata-bench.cpp` = CPU over a grid of settings at 1 and 16 voices, with renders for comparing builds; `tools/strata-harness.cpp` = compiles the module against libRack and checks the `wt3d` grid, fallbacks and layers, factory tables and stacking a layer, the stereo placement, exact grid points, glide timing, aliasing per shape macro and cost)
- `src/fastmath.hpp` — Memo + polynomial sin/exp/exp2/log2/tanh/pow for the audio thread (see Performance)
- `tools/perf/` — CPU benchmark for every module, render mode, `compare.py` / `compare-stats.py` (see Performance)
- `src/preview.hpp` — browser thumbnails drawn from a real, warmed-up module instance (Sigma, Chime, Kit, Trace)
- `src/trace.cpp` — Trace
- `src/opmorph.cpp` — OP MORPH (`src/opmorph-messages.hpp` = Operator ↔ OP MORPH bus)
- `src/bell.cpp` — Operator (slug `Operator`; the file and class keep the old name Bell, with `src/bell_voice.cpp`, `src/bell_voice.h`, `src/bell_patches.h` and the vendored `src/msfa/` engine)
- `src/dr_wav.h` — Header-only WAV loader (Phase, Record, Play)
- `src/dr_flac.h` / `src/dr_flac.cpp` — Header-only FLAC loader + its implementation TU (Play)
- `src/miniz.h` / `src/miniz.c` — Vendored zip reader (MIT), so Play can unpack `.dslibrary`
- `src/fugue-messages.hpp` — Fugue ↔ Fugue X expander messages
- `docs/conventions/` — Cross-module conventions and required patterns

### Performance
**Measure before and after, and prove the sound did not move.** `tools/perf/` builds every module with the plugin's own flags against the installed libRack and times `process()` idle, under a generic stimulus (4 Hz gates, a V/OCT melody, noise on audio ins) and with eight channels on every gate and V/OCT; figures are % of one core at 48 kHz, which is what Rack's meter shows:

```bash
tools/perf/build.sh && tools/perf/build/bench            # every module, ~5 s
BENCH_CASE=poly8 BENCH_SECONDS=300 tools/perf/build/bench Kit &   # then: sample <pid> 5
```

An optimisation is verified by **render comparison against the last commit**: build the reference tree (`git archive HEAD src res | tar -x -C <dir>`, copy `tools/perf` in, `RACK_SDK=… <dir>/tools/perf/build.sh`), render both with `BENCH_RENDER=out.raw BENCH_CASE=stim bench <Slug>` (Rack's random generator is seeded, so both builds draw the same numbers), and run `tools/perf/compare.py ref.raw new.raw`. Where a change legitimately alters the random draws (a voice that sleeps skips its draws), a sample comparison is meaningless: render several seeds of each (`BENCH_SEED`) and run `tools/perf/compare-stats.py 'ref-*.raw' 'new-*.raw'`, which tests the MEAN level and octave bands against the spread between performances. Slide's sleeping strings looked like a 5.6 dB band change and were 0.22 dB against a 1 dB noise floor (that test was not enough: see below).

What the 2026-09-25 pass found and fixed (library busy total 20.0% → 14.7%): **libm in the per-sample loop** was 50-85% of eight modules. `src/fastmath.hpp` (the MetaModule port's helpers, fast on desktop too) gives `sfs::Memo`/`Memo2` for anything that only moves with a knob or the sample rate (exact), and `SFS_SIN2PI`/`SFS_COS2PI` (-108 dB), `SFS_EXP2` (0.003 cents), `SFS_EXP`/`SFS_TANH`/`SFS_POWABS`/`SFS_LOG2` (1e-4, for decays, saturation and shapes, not pitch). `sfs::SVF::set()` memoises its `tan`; `setFast()` is for a filter that really moves every sample. **Silent voices sleep** (Slide, Loom: below -80 dB, bridge-woken strings on probation; a pluck holds a string awake for a whole trip round its loop, since what it put in has not reached the pickup when the burst ends. Without that hold, v2.22.0 to v2.23.1 dropped notes: Loom gave 0.00 V on a 5 ms trigger below ~670 Hz, Slide on a lone note at any gate length. **Test a voice that sleeps from silence**: once one string rang the bridge kept the rest awake, so the busy stimulus measured Slide at +0.4 dB and passed. `tools/slide-pluck-harness.cpp` and `tools/loom-poly-harness.cpp` start from silence.) Constant per-voice factors are hoisted (Chime's partial decays, Flock's per-bird decays, Intone's per-grain `e^-alpha`), and oscillators that compute every wave shape compute only the two being blended (Wheel). Second pass the same day: Sigma resolves each partial's level, pitch and pan every 16 samples (the MetaModule port's scheme) EXCEPT while the envelope is routed in the matrix and in attack/decay/release, because Acid's 2 ms envelope sweeping a resonant cutoff three octaves jumped the peak half an octave per resolve (3 dB in an octave band; ramping made it worse, since the lag hurt the pluck); every preset now matches to -54 dB or better except Psychedelic Gong, which is phase-only (level identical, bands within 0.34 dB). GSX (double sin/cos per grain, pan gains per grain), Drift, Operator (output tanh), Crystal (exciter decays, loop tanh with slope 1 at zero), Spool. Gravity's chaotic core was deliberately left in double precision -- any change to it moves the trajectory -- so only output-side trig and knob maths changed. Library totals: idle 14.1% → 9.5%, busy 20.0% → 13.8%, poly8 30.9% → 21.8%. Peal (now Carillon) was left for later on purpose. Two measurement traps: Crystal is not deterministic run to run (its tracer is a worker thread), so compare it against a second run of the reference, not against zero; and PolyKit In's ~1% at poly8 is the benchmark writing 896 input channels a sample, not the module.

### Module Development Pattern
Each module follows the VCV Rack module pattern:
- Inherits from `Module` class
- Defines `ParamId`, `InputId`, `OutputId`, and `LightId` enums
- Implements `process()` method for audio processing
- Has corresponding widget class for UI

### Gate Length Convention
**Every output that sends musical gates offers the same lengths** (2026-11, asked for because full-length gates were hard to get out of most modules): `src/pulse-width.hpp`'s stored index, 1/2/5/10 ms triggers plus 10/12.5/25/50/75/87.5/100% of the step, through `sfs::addPulseWidthMenu(menu, &idx, label, true)`, fired with `sfs::firePulse(g, idx, periodSec)` on an `sfs::GatePulse`. The period is the step the gate was fired on, i.e. the time to the NEXT step on that output (under swing, a ratchet or a division, that step's own length). 100% is the step less 1 ms, and `GatePulse` guarantees the 1 ms low before every new gate: a gate re-fired while high goes low first, a gate that fell less than 1 ms ago still gets its full low, the gap counts toward the new gate's length, and gates count in double (a float countdown drifted by seconds on Meter X's 128-bar outs). Triggers count exactly as `dsp::PulseGenerator`, so the fixed widths are bit-identical to before. A module's default stays what it shipped with, and a module that had its own option maps its old key onto the shared index (Battery/Count/Wake read `gateMode` when `gateLen` is absent). Event-driven outputs with no step (Gravity, Canopy) offer timed lengths plus **held until the next event**. Not changed: Note, Fugue and MetaFugue, which already offered Trigger to 100% (their 100% is legato), and utility outs (reset, EOC, sync, state gates). Hocket passes its source's gate through.

### Launch Checklist
**Before a module goes from hidden to shipping, and before any release is
tagged, work through `docs/conventions/launch-checklist.md`.** Every item on it
was learned by getting it wrong once. It covers the panel, the browser preview,
metadata (a tag the Library does not recognise is rejected *after* you tag the
release), documentation, and the release steps.

**Static analysis is part of it, at release time.** The VCV Library runs
**cppcheck AND clang-tidy** on every submission and opens an issue with what it finds, so run it
before they do — when preparing a release, **not** on every dev build:

```bash
./tools/static-check.sh  # cppcheck + clang-tidy; exit status = findings
```

The first such report contained two real bugs that no amount of playing the
modules would have surfaced: Fill importing a bank with an uninitialised taste
struct, and a lookup table read one element past its end at a phase of exactly
1.0. Fix the *declaration* as well as the call site, and silence a false
positive rather than living with it — a checker that cries wolf on every
submission is how a real finding gets missed.

**No `thread_local` anywhere in the plugin** (`static-check.sh` fails on one).
On macOS a dylib with thread-local storage can never be unloaded, and Rack's
restart after a Library update runs `main()` again in the same process, so the
old plugin stayed in memory and the update loaded the OLD code against the NEW
plugin.json. Rack rejected it (a module in the manifest that the code does not
define), so users saw the update offered again, modules reported missing, and a
crash on the second update. One scratch vector in `cistern-engine.hpp` did this
from 2.23.0 to 2.28.0.

### Writing Conventions
**Tooltips, menus, manuals, docs and comments say what happens in literal terms.** No personified physics or bookkeeping metaphors ("the air takes the treble", "you pay for it"); treat **`takes` and `pays`** as red flags outside their plain literal sense. See **`docs/conventions/writing.md`**.

### Panel Conventions
**NEVER add virtual screws to a panel.** Signal Function Set faceplates omit the
`ScrewSilver`/`ScrewBlack` corner screws by design — do not call
`createWidget<ScrewSilver>(...)` (or any screw widget) in a `ModuleWidget`
constructor, for new modules or existing ones. This is intentional and applies
to every module in the plugin.

### Display Widget Conventions
**Any module with a custom NanoVG display widget MUST implement a `drawPreview()` method** for the browser screenshot (`ModuleWidget->module == NULL` during VCV Library thumbnail generation). Without it, the browser thumbnail shows an empty dark slab and tells nothing about what the module does. **The better form is no stand-in at all**: `src/preview.hpp` builds a real instance outside the engine, runs it for a second or two with something to react to, and the display swaps `module` to it for the one draw, so the thumbnail is the live code drawing a live state (Sigma with a preset and a note held, Chime after 2.5 s, Kit struck, Trace with four strokes laid through the real brush). **The instance is short-lived** (`sfs::PreviewInstance`, 2.27.1): built when the display draws with `module == NULL` and freed four frames after the last draw, never a static. A static instance held every browsed module in memory for the session and left Diapason's room worker running when Rack unloaded the plugin, which crashed Rack on quit. **Every builder has a budget**: 5 ms a rebuild, 20 ms the first build (`SFS_PREVIEW` registers it, `BENCH_PREVIEWS=1 tools/perf/build/bench all .` times them, `static-check.sh` runs it); warm-ups run at a low rate (`previewRun(..., sr)`), since in 2.27.0 the nineteen took 1.4 s together and Cistern's room trace 0.6 s alone. A hand-drawn stand-in is a second copy of the screen and it drifts: Sigma's was still bars an hour after the live view stopped being, and Chime's had every tube dark because the flag that meant preview also meant dim.

See **`docs/conventions/browser-preview-pattern.md`** for the full pattern, examples from every shipped module, and testing instructions. Treat this as a required part of the display widget contract from day one of any new module.

### Panel Design Conventions
Panels are **code**, not Illustrator files. Rack ignores `<text>` in a panel SVG, so labels are drawn at runtime in **Figtree** (bundled in `res/fonts/`, SIL OFL) from `src/panel-style.hpp` — which also holds the palette, the single label size (4.4mm), and the label gaps. Callers state a **control's** position and the header applies the gap, so a moved control takes its label with it.

Remember that Rack draws each component over its own footprint: anything in the SVG the size of a knob or jack is invisible. The visible design is the faceplate, the dark **plates** grouping sections, the screens, and the labels.

A panel redrawn or re-exported from **Figma** needs three fixed translations
(px artboard to mm, runtime labels off because the art outlines its own text,
guide circles read as the layout). Use the **`figma-panel` skill** —
`.claude/skills/figma-panel/scripts/figma_panel.py normalize|grid|check` —
rather than re-deriving them; each fault is silent until you render.

See **`docs/conventions/panel-design.md`**.

**Dark panels** (2026-11): every panel follows Rack's "Use dark panels if available". `setPanel(sfs::themedPanel("<name>"))` loads `res/<name>.svg` and `res/dark/<name>.svg`, the dark file GENERATED by `tools/panel_dark.py` (colour by role, refuses unknown colours; per-panel `keep`, plates and `roles` in `tools/panel-layout/<key>.json`, where `roles` re-assigns a colour the panel uses differently, by property if need be: Crystal's art draws its labels in black fill and its connectors in black stroke, which the global table reads as a plate); jacks are `sfs::Jack`; `PanelLabels` and the screen colours `SCREEN_BG/PURP/PMID/DIM/TEXT` follow `sfs::theme()`; faceplate drawings in code carry a light and a dark palette with the light values unchanged. Our own style, not Fundamental's: faceplate `#3a3a3e`, plates stay black, screens less blue. `Rack -t` is always light; render dark with `SFS_PREFER_DARK=1`. `static-check.sh` fails on an unthemed panel or stale dark art. Plan and audit in `docs/dark-mode-plan.md`.

**The code-drawn style is MEASURED off the designer's panels** (2026-10-05, canon/count/spool/field/flock/sigma/wheel/carillon), so a code panel and a finished one match and the Figma pass has less to redo: title Figtree **ExtraBold 2.71 mm**, one HP in (half on ≤8HP), **baseline 8.55 mm**; labels **Regular 2.37 mm, no tracking**, positioned by BASELINE (gaps trim 5.3, jack 5.8, knob 6.8); plate ink white; connectors and section **dividers** both `#A8A8B6` at 0.169 mm (`PanelLabels::divider()`; horizontals run between the screen's edges ~2 mm under the controls above, verticals part column groups from a quarter HP under the screen); screen **one HP in from either side, top at 2 HP, radius 1.27**; plates radius 1.35 reaching 25 HP; the **logo** (`tools/panel_logo.py`, 11 stroked paths copied from res/canon.svg, 14.33 × 2.54 mm, top 6.35, right margin 1 HP, `#4A4A4A` 0.127 mm) is written into PanelArt by `panel_reticules.py` and into the Figma template by `figma_panel_template.py`. **These are EM sizes and nanovg's font size is not an em**: it is ascender-to-descender, 1.2 em for Figtree, so PanelLabels hands nanovg `size × NVG_EM` (without it every label drew at 5/6 size, caught side by side with Canon). Put layout lines on the quarter-HP grid the designer draws on; the template tool flags anything off it.

**Panel knobs are white Rogans** (2026-11): `Rogan1PWhite` (10.63 mm) where a `RoundBlackKnob` was, `Rogan2PWhite` (11.6 mm) for a large one, `Rogan3PSWhite` (17.56 mm) for a huge one; trimpots and `RoundSmallBlackKnob` are unchanged. Two Rogan1Ps need at least 11.43 mm between centres, and a knob-to-jack pair is fine at 10.16. Label one with `PanelLabels::rogan()`, and add the labels layer BEFORE the controls so a link runs under them. A snapping Rogan needs nothing extra: `snapEnabled` (set by `configSwitch`) does what `RoundBlackSnapKnob` did.

### Panel Reticule Conventions
Panel SVGs carry **reticules** — the placement guides the art is drawn around. They are generated from the widget constructor by `tools/panel_reticules.py`, never hand-placed, so they cannot drift from the code:

```bash
python3 tools/panel_reticules.py            # every registered panel
```

**A panel in `FINISHED` is refused unless you pass `--force`**, named or not: the tool lays its own plate and screen over the art, which covered Slice's output labels in 2.24.0 and 2.24.1 because the plate was drawn on top of the white text. Controls are drawn at **99%** of the real component as a **single shape**; screens are **full size** filled with the display blue (`#1a1a32`). The tool owns only the `Screens` and `Reticules` layers and never touches the designer's artwork.

See **`docs/conventions/panel-reticules.md`** for the rules, the component size table, and the 72dpi-vs-75dpi coordinate-space trap.

### Scale Conventions
**Any module exposing a SCALE control MUST use the shared canonical list in `src/scales.hpp`** (namespace `sfs`) — never define its own scale table. The list is append-only; reordering breaks cross-module SCALE CV compatibility and saved patches. Note, Fugue, Fugue's MetaFugue variant, Muse, Chance, and Arrange all alias `sfs::Scale` / `sfs::SCALES[]`, so a SCALE CV (1V/scale) and ROOT CV (1V/oct, semitone-quantized) are interchangeable across all of them. (Fugue was migrated onto the canonical list in 2026-07; a `scaleCanonical` JSON flag + `LEGACY_SCALE_REMAP` translate pre-migration patches.)

**ROOT CV is 1V/oct, semitone-quantized, everywhere** (Fugue and MetaFugue read 1V per semitone until 2026-11). That is the default on every module with a musical ROOT input, and the context menu's **ROOT CV** item (`src/root-cv.hpp`, saved as `rootCv` only when changed) also offers 1 V per semitone and 0-10 V across the 12 notes, for hand-set voltages. It changes the input only: Key's and Note's ROOT outs stay 1V/oct. `tools/root-cv-harness.sh` checks every mode against the real modules. A plain SCALE index is ADDED to the knob, and every SCALE knob defaults to the bottom of the list (2026-11; six defaulted to Major), so on a new module the voltage is the index. Canon is the exception and stays on Major, reading one scale higher, because its chords are built from degrees and on Chromatic a triad is C D E. Wheel's default voices are degrees 7 and 4, the same fifth and third on Chromatic that 4 and 2 were on Major. The scale bus REPLACES the knob, and Key, Arrange and Note's relay all send it. `busScaleToOutput()` folds a scale that climbs past its period (the harmonic series), because the decoder rejects one that does not.

See **`docs/conventions/scales.md`** for the 19-scale list, struct fields (longName/shortName/museName, intervals/size, museSemis[8]), and how to add a scale.

### Drift Module Architecture
The Drift module implements:
- 4 phase-shifted LFO outputs (A, B, C, D)
- Lorenz attractor chaos system for each output
- Parameters: shape, stability, frequency, X spread, center, Y spread
- Inputs: CV control for all parameters
- Outputs: min/max values plus 4 LFO outputs

### Resources
- `res/` directory contains SVG panel designs
- `plugin.json` defines plugin metadata and module listings
- Panel SVGs are referenced by module widgets for UI rendering

## Development Notes

- The plugin uses VCV Rack SDK framework
- Module widgets are defined in the same file as the module implementation
- SVG panels in `res/` directory define the visual appearance
- Build artifacts go to `build/` and distribution files to `dist/`

## GSX - Granular Synthesis Module

### Overview
GSX is a fully implemented granular synthesis module that replicates the capabilities of Barry Truax's pioneering GSX system (1985-86). It generates dense textures from hundreds of short sound events called "grains," with real-time control over temporal, spectral, and spatial parameters.

### Implementation Status
**COMPLETE AND OPERATIONAL** - The module is fully functional and sounds very close to Barry Truax's original GSX system. All 9 parameters, 10 CV inputs, VCA control, and stereo outputs are working correctly.

### Technical Background
Granular synthesis operates in the "microsound" domain (typically 1-50ms grain durations) where changes in the time domain produce changes in the frequency/spectral domain. The module supports both quasi-synchronous granulation (which can produce pitch-like effects through amplitude modulation) and asynchronous/stochastic granulation (which creates evolving textures).

### Parameters

Each parameter has:
- Dedicated control knob
- CV input (±5V bipolar for all parameters, 0-5V unipolar for VCA)
- Range optimized for musical granular synthesis

#### 1. Frequency
- **Range**: 50 Hz to 2000 Hz
- **Default**: 130.81 Hz (C3)
- **Function**: Center frequency of generated grains
- **CV Input**: 1V/octave standard (±∞V, bipolar)
- **Notes**: Center frequency around which grains are generated; lower frequencies produce bass textures, higher frequencies create bright, piercing sounds. CV input multiplies frequency exponentially for musical pitch tracking.

#### 2. Streams
- **Range**: 1 to 20 streams
- **Default**: 10 streams
- **Function**: Number of simultaneous grain generators
- **CV Input**: ±5V = ±10 streams (bipolar)
- **Notes**: More streams = denser texture and smoother sound; fewer streams = individual grains more audible. Each stream independently generates up to 20 overlapping grains. Affects CPU load.

#### 3. Shape
- **Range**: 0.0 to 1.0 (Sine → Triangle → Sawtooth → Square)
- **Default**: 0.0 (Sine wave)
- **Function**: Grain waveform with continuous morphing
- **CV Input**: ±5V = full range (bipolar)
- **Notes**: 0.0=sine (mellow), 0.33=triangle, 0.66=sawtooth, 1.0=square (bright/rich harmonics). Smooth morphing between waveforms for complex timbres.

#### 4. Range
- **Range**: 0 Hz to 500 Hz
- **Default**: 100 Hz
- **Function**: Frequency deviation/bandwidth around center frequency
- **CV Input**: ±5V = ±500 Hz (bipolar)
- **Notes**: 0 Hz = all grains at same frequency; larger values = wider spectral spread and richer textures. Combined with Variation to control frequency randomness.

#### 5. Duration
- **Range**: 1 ms to 100 ms
- **Default**: 20 ms
- **Function**: Length of individual grains
- **CV Input**: ±5V = ±100 ms (bipolar)
- **Notes**: Shorter durations = percussive/granular quality; longer durations = smoother textures. Affects perceived timbre due to time-domain/frequency-domain relationship. Typical microsound domain is 1-50ms.

#### 6. Delay
- **Range**: 0.1 ms to 200 ms
- **Default**: 0.1 ms (minimum, Density is primary control)
- **Function**: Manual override for time between grains
- **CV Input**: ±5V = ±200 ms (bipolar)
- **Notes**: Overrides Density when >0.2ms. Lower values = dense/continuous texture; larger values = rhythmic/detached grains. Interacts with Duration to create amplitude modulation effects in quasi-synchronous mode.

#### 7. Density
- **Range**: 1 to 1000 grains per second (per stream)
- **Default**: 100 grains/sec
- **Function**: Primary control for grain generation rate
- **CV Input**: ±5V = ±1000 grains/sec (bipolar)
- **Notes**: Primary timing control (converted to delay internally: delay = 1/density). Higher density = more continuous sound; lower density = sparse, scattered grains. Each stream generates grains at this rate.

#### 8. Variation
- **Range**: 0% to 100%
- **Default**: 50%
- **Function**: Amount of stochastic variation applied to grain parameters
- **CV Input**: ±5V = ±100% (bipolar)
- **Notes**: 0% = quasi-synchronous (regular/pitched); 100% = fully asynchronous (stochastic cloud texture). Adds randomness to frequency (with Range), duration, timing, and spatial position. Uses exponential scaling below 30% for tighter control.

#### 9. Spread
- **Range**: 0% to 100%
- **Default**: 50%
- **Function**: Stereo width and spatial distribution
- **CV Input**: ±5V = ±100% (bipolar)
- **Notes**: 0% = mono (center); 100% = wide stereo. Controls random panning of individual grains across the stereo field using equal-power panning.

### Inputs/Outputs

#### VCA Input
- **Range**: 0-5V (unipolar)
- **Function**: Linear VCA control over final output
- **Notes**: 0V = silence, 5V = full volume. Applied after intelligent gain scaling. Use for envelope control, ducking, or external amplitude modulation.

#### Left Output
- Stereo left channel output
- VCV Rack level: ±10V
- Contains grain streams with equal-power panning

#### Right Output
- Stereo right channel output
- VCV Rack level: ±10V
- Contains grain streams with equal-power panning

### Synthesis Modes

#### Quasi-Synchronous Mode
- Achieved with low Variation and regular Delay values
- Creates pitch through amplitude modulation
- Grain duration determines modulation frequency (e.g., 20ms = 50Hz modulator)
- Can produce tonal effects despite being grain-based synthesis

#### Asynchronous Mode
- Achieved with high Variation values
- Creates stochastic, cloud-like textures
- No clear pitch relationship
- More typical "granular synthesis" sound

### Panel Layout (Implemented)
- **Width**: 3-column design at X positions: 10.16mm, 30.48mm, 50.8mm
- **Knobs (3 rows)**:
  - Row 1 (Y=28.69mm): Frequency, Streams, Shape
  - Row 2 (Y=59.17mm): Range, Duration, Delay
  - Row 3 (Y=89.65mm): Density, Variation, Spread
- **CV Inputs (positioned directly below knobs)**:
  - Row 1 (Y=41.39mm): Frequency CV, Streams CV, Shape CV
  - Row 2 (Y=71.87mm): Range CV, Duration CV, Delay CV
  - Row 3 (Y=102.35mm): Density CV, Variation CV, Spread CV
- **Bottom Row (Y=120.13mm)**: VCA input (10.16mm), Left output (40.64mm), Right output (50.8mm)
- **Panel**: res/gsx.svg

### Implementation Details

#### Core DSP Architecture (src/gsx.cpp)
- **20 streams** maximum (MAX_STREAMS = 20)
- **20 grains per stream** (GRAINS_PER_STREAM = 20) for dense textures
- Each grain has **separate envelope and waveform phases** (critical for correct sound):
  - `envelopePhase`: 0-1 over grain lifetime (controls Hann window)
  - `wavePhase`: 0-1, wraps continuously (oscillates at grain frequency)
- Sample rate: 48kHz (VCV Rack standard)

#### Grain Structure
```cpp
struct Grain {
    bool active;
    float envelopePhase;  // 0-1 over grain duration
    float wavePhase;      // 0-1, wraps for oscillation
    float frequency;      // Hz
    float duration;       // seconds
    float pan;           // 0=left, 1=right
};
```

#### Grain Envelope
- **Hann window** used for smooth grain envelope: `0.5 * (1 - cos(2π * phase))`
- Prevents clicks and artifacts
- Applied to grain amplitude based on `envelopePhase`

#### Waveform Generation
- Continuous morphing between 4 waveforms: Sine → Triangle → Sawtooth → Square
- Shape parameter (0-1) controls blend
- Each grain oscillates at its assigned frequency throughout its duration
- Waveform phase advances independently from envelope phase

#### Intelligent Gain Scaling
- Automatic gain compensation based on active grain count
- Formula: `gain = clamp(1.0 / sqrt(activeGrainCount * 0.5), 0.15, 1.0)`
- Prevents clipping with many grains while maintaining presence with few grains
- Scales from 1.0 (1 grain) to 0.15 (100+ grains)
- VCA gain applied after this scaling

#### Temporal Accuracy
- Sample-accurate grain timing for quasi-synchronous mode
- Density primary control: `delay = 1/density`
- Delay parameter overrides when >0.2ms
- Variation adds stochastic offset to timing (exponential scaling below 30%)

#### Spatial Distribution
- Per-grain random panning (not per-stream)
- Equal-power panning law: `leftGain = sqrt(1-pan)`, `rightGain = sqrt(pan)`
- Spread parameter controls width of random distribution

#### Stream Management
- Each stream independently schedules grains
- Round-robin grain allocation within each stream (up to 20 concurrent grains)
- No grain stealing - grains must finish naturally

### Parameter Interaction Examples

**Dense Texture (Cloud):**
- Streams: 15-20
- Duration: 10-30ms
- Delay: 0-5ms (or Density: 200-500 grains/sec)
- Variation: 60-100%
- Spread: 80-100%

**Quasi-Synchronous (Pitched):**
- Streams: 8-12
- Duration: 20ms (for 50Hz modulation)
- Delay: 20ms (matches duration)
- Variation: 5-15%
- Spread: 30-50%

**Sparse Granular (Detached grains):**
- Streams: 3-8
- Duration: 5-15ms
- Delay: 50-200ms
- Variation: 40-80%
- Spread: 60-100%

**Rhythmic Pulse:**
- Streams: 10-15
- Duration: 10-20ms
- Delay: 100-150ms (regular values)
- Variation: 0-10%
- Spread: 20-40%

### Historical Context
Based on Barry Truax's GSX system developed in 1985-86 for the DMX-1000 digital signal processor. First real-time granular synthesis implementation, used to create the seminal work "Riverrun" (1986). This VCV Rack implementation preserves the core algorithmic approach while adapting it to the modular synthesis paradigm with full voltage control.

### Sound Quality
The implemented module sounds **very close** to Barry Truax's original GSX system. The combination of proper envelope/waveform phase separation, Hann window envelopes, intelligent gain scaling, and per-grain random panning creates authentic granular textures in both quasi-synchronous and asynchronous modes.

### Development History
- Initial implementation with all 9 parameters and CV inputs
- Critical bug fix: Separated envelope phase from waveform phase (grains now oscillate at their frequency throughout their duration, not just one cycle)
- Added VCA input for external amplitude control
- Tuned variation scaling (exponential below 30% for quasi-synchronous mode)
- Optimized CV input ranges to ±5V standard (0-5V for VCA)
- Changed default frequency from A4 (440 Hz) to C3 (130.81 Hz)
- Implemented per-grain random panning for authentic stereo spread

### Possible Future Enhancements
- FM synthesis grain mode (add Modulation Index and C:M Ratio parameters)
- Sample-based grains (load audio files for grain source)
- Alternative envelope shapes (Gaussian, Tukey, custom)
- Grain reverse playback option
- Additional spatial modes (circular panning, motion paths)

## Phase - Dual Sample Looper

### Overview
Phase is a dual sample looper inspired by Steve Reich's phase compositions ("It's Gonna Rain," "Piano Phase"). Two loops play the same or different audio samples with independent "sleep" parameters that create gradual phase drift between the loops. Each loop has a mode switch choosing between **Sleep** (silence gap after each cycle) and **Rotate** (continuous content drift like tape machines at slightly different speeds). The module supports forward and reverse playback, per-loop panning, transient detection with clock-triggered jumps, WAV cue point support, adjustable loop regions, and a VCA anti-click mode.

### Implementation Status
**COMPLETE AND OPERATIONAL** - The module is fully functional with all parameters, CV inputs, waveform display, transient detection, and loop region controls working correctly.

### How Phase Drift Works
Each loop has a bipolar "sleep" parameter (-500ms to +500ms) and a mode switch:

**Sleep Mode (SLP):** After a loop completes one cycle, it waits the sleep duration before restarting. Positive values add silence; negative values cut the loop short. If Loop A has 10ms sleep and Loop B has 0ms, Loop A's effective period is `sample_length + 10ms` while Loop B's is just `sample_length`. They gradually drift apart.

**Rotate Mode (ROT):** The loop plays continuously with no gaps. The sleep parameter controls a tiny speed offset that causes the content to gradually rotate within the loop — like two tape machines running at slightly different speeds. The read position drifts by `sleepMs` worth of samples per loop cycle. This creates a subtle pitch shift proportional to the drift rate (e.g., 10ms over 5s = 0.2% = ~3.5 cents — inaudible). Negative sleep rotates in the opposite direction.

### Parameters

#### Per Loop (x2: Loop A and Loop B)

##### 1. Sleep
- **Range**: -500 to +500 ms
- **Default**: 0 ms
- **Function**: Controls phase drift amount and direction
- **CV Input**: ±5V, 50ms/V (bipolar)
- **Notes**: In Sleep mode: positive = silence gap, negative = loop ends early. In Rotate mode: positive = drift forward, negative = drift backward. This is the core phasing mechanism.

##### 2. Speed
- **Range**: -4x to +4x
- **Default**: 1x (center of knob is 0/stopped)
- **Function**: Playback speed and direction
- **CV Input**: ±5V, 0.8x/V (bipolar)
- **Notes**: Negative values play in reverse. 0 = stopped. Speed also affects the effective loop period, providing a second axis for phase drift. Center detent is at 0 (stopped), default is 1x.

##### 3. Pan
- **Range**: -1 (full left) to +1 (full right)
- **Default**: 0 (center)
- **Function**: Stereo panning position for this loop
- **CV Input**: ±5V, 0.2/V (bipolar)
- **Notes**: Uses equal-power panning law (cos/sin). Allows positioning each loop in the stereo field independently.

##### 4. Mode Switch (SLP/ROT)
- **Type**: CKSS toggle switch
- **Function**: Selects between Sleep mode (up) and Rotate mode (down) per loop

##### 5. Level (trimpot, appended 2026-09)
- **Range**: silent to +6 dB, square law (`gain = v²`, v 0..√2), default unity; reads in dB (`PhaseLevelQuantity`)
- **Function**: per-player volume, asked for by a user balancing two samples

##### 6. Filter (trimpot + CV, appended 2026-09)
- **Range**: -1 (lowpass, 20 kHz down to 60 Hz) · 0 (off) · +1 (highpass, 20 Hz up to 8 kHz), exponential sweep; CV ±5 V = the whole range
- **Function**: DJ-style filter (`DJFilter`, a TPT state-variable filter, so crossing the centre only swaps which output is read from the same state). Resonance rises from 0.707 to 1.3 away from the centre; within 5% of the centre the output crossfades to dry, since even a 20 kHz lowpass is not a wire. At the centre the output is the input exactly.

Per player the chain is **loop → level → filter → pan**; `processLoop()` returns the loop's mono voltage and `process()` does the rest, so the POLY out can carry each player alone. At default settings the stereo out matches the pre-2026-09 build to −144 dB (`tools/phase-harness.cpp` with `-DPHASE_RENDER`).

### Inputs

#### Per Loop (x2)
| Input | Range | Function |
|-------|-------|----------|
| Sleep CV | ±5V | Modulates sleep time (50ms/V) |
| Speed CV | ±5V | Modulates playback speed (0.8x/V) |
| Pan CV | ±5V | Modulates stereo pan (0.2/V) |
| CLK | Trigger | Jump playhead to next detected transient |
| START | 0-10V | Loop start position (0-100% of sample) |
| LEN | 0-10V | Loop length (0-100% of remaining sample after start) |
| FILTER CV | ±5V | Added to the Filter knob, ±5V = the whole range |

#### Global
| Input | Range | Function |
|-------|-------|----------|
| SYNC | Trigger | Reset both loops to their start positions |
| PLAY GATE | Gate | High (>=1V) = play, overrides button state |

### Outputs
| Output | Function |
|--------|----------|
| LEFT | Stereo left mix of both loops |
| RIGHT | Stereo right mix of both loops |
| POLY | 4 channels: A L, A R, B L, B R, each after its level, filter and pan (together they sum to LEFT/RIGHT exactly) |
| SYNC | 2 channels: a 1 ms trigger as A starts its loop, and as B does. It fires when the audio actually starts over: at the wrap, when a Sleep-mode silence ends, when an anti-click jump lands (1 ms after the wrap), on SYNC. Clock transient jumps are not starts. `LoopState::started/startPending` |

Note that with VCA (anti-click) mode on, a Sleep-mode loop's period is its length **plus 1 ms**: the fade-out holds the last sample before the jump. Existing behaviour; the SYNC out reports it faithfully.

### Controls

#### Play Button
- Green LED latch button
- Toggles play/stop state on click
- When PLAY GATE CV is connected, gate overrides the button state
- Module outputs silence when stopped

#### Sync Button
- Momentary push button
- Resets both loops to their start positions
- Works alongside the SYNC CV input (either triggers a reset)

### Waveform Display

The display occupies the top portion of the module and shows:
- **Top half**: Sample A waveform (blue)
- **Bottom half**: Sample B waveform (orange)
- **Playhead**: White vertical line showing current position per loop
- **Transient markers**: Subtle vertical lines spanning waveform height
- **Loop handles**: Draggable bracket-style start/end handles (solid filled, no transparency stacking)
- **Dim overlay**: Regions outside the active loop are darkened
- **Origin line**: Semi-transparent white line showing where the original sample start has drifted to in rotate mode
- **Rotated waveform**: In rotate mode, the waveform image rotates to match the audio content

#### Loop Region Handles
- Bracket-style handles with 1px vertical bar and horizontal ticks at top/bottom
- Start handles bracket right, end handles bracket left
- Drag sensitivity accounts for zoom level via `getAbsoluteZoom()`
- When START/LEN CV inputs are connected, they override the handle positions
- Loop regions are persisted with patch save/load

### Sample Loading

- Right-click menu: "Load Sample A" / "Load Sample B"
- WAV files supported (mono or stereo, any sample rate — resampled to 48kHz on load)
- Stereo files are mixed down to mono; stereo placement comes from the Pan control
- If only Sample A is loaded, it cascades to Sample B automatically
- Loading Sample B explicitly breaks the cascade
- "Clear Sample A" / "Clear Sample B" removes loaded samples
- Maximum sample length: 10 minutes (28,800,000 samples at 48kHz)
- File paths persist with patch save/load via JSON
- **WAV cue point support**: If the WAV file contains embedded cue points, they are used as transient markers instead of auto-detection. Cue positions are resampled if the file isn't 48kHz. Re-detect Transients from the context menu overrides cues with auto-detection.

### Transient Detection

#### Algorithm
Energy-based onset detection computed once per sample load:
1. RMS energy computed in 1024-sample windows with 256-sample hop
2. High-frequency emphasis via sample differencing (catches transients in noise)
3. Half-wave rectified onset detection function
4. Adaptive threshold based on local mean energy over 30-frame context window
5. Local peak picking with ±2 frame neighborhood
6. Minimum gap enforcement between detected transients
7. Absolute energy floor (0.005) prevents false triggers on quiet/silent passages

#### Context Menu Controls
- **Re-detect Transients**: Re-run detection with current settings (overrides WAV cue points)
- **Sensitivity**: High (0.15), Medium/default (0.7), Low (0.95) — maps to threshold range 1.0-12.0
- **Min Transient Gap**: 10ms (fast), 50ms (medium), 100ms/default (slow)

#### Clock Input Behavior
On rising edge of CLK input, the playhead jumps to the next transient after the current position (within the active loop region). If at the end, wraps to the first transient in the region.

### VCA Mode (Anti-Click)

- **Default**: Enabled
- **Context menu**: "VCA Mode (anti-click)" toggle
- When enabled, applies a 1ms attack/release envelope around all discontinuities:
  - Loop restarts (forward and reverse wrap-around)
  - Transient jumps via clock trigger
  - Sync resets
  - Sleep wake-up transitions
- Eliminates clicks from playhead discontinuities
- Implementation: fade-out (1ms) → execute jump → fade-in (1ms)

### Panel Layout (19HP = 96.52mm wide)

The panel was the designer's outlined art until 2026-11, when it was redrawn in code for dark panels like every legacy panel: labels are `sfs::PanelLabels`, the A/B letters and their coloured rules are drawn by `PhaseArt`, and the speed ticks are a Glyphs group in `res/phase.svg`. Controls did not move. All positions in mm, used with `mm2px()`:

```
WAVEFORM DISPLAY: position (2.54, 14), size 91.44mm x 24mm

LOOP A (B is the same, 27.94mm lower):
  Jacks  Y=50.8:  Clk(10.16)  Start(20.32)  Len(30.48)
  Row    Y=63.5:  LEVEL trim(10.16)  FILTER trim(20.32)  FILTER CV(30.48)
  Switch Y=53.34: Mode(43.18)
  Knobs  Y=53.34: Drift(55.88)  Speed(73.66)  Pan(88.9)   Rogan1PWhite (the Mutable caps; 1P is the largest that clears SPEED's ticks)
  CVs    Y=63.5:  Drift(55.88)  Speed(73.66)  Pan(88.9)

BOTTOM:
  Y=106.68: Play(10.16)  Sync(20.32)  RecA(35.56)  Link(50.79)  RecB(66.03)
  Y=116.84: PlayGate(10.16)  SyncCV(20.32)  GateA(35.56)  InA(45.72)  InB(55.88)  GateB(66.13)
  Output plate: POLY(78.74, 104.5)  SYNC(88.9, 104.5)  L(78.74, 116.84)  R(88.9, 116.84)
```

### Implementation Details

#### Core DSP (src/phase.cpp)
- **Double-precision playhead**: Prevents cumulative drift at fractional speeds over long playback
- **Linear interpolation**: Sub-sample accuracy for non-integer speed values
- **Mono mixdown on load**: Simplifies DSP; stereo placement via per-loop pan control
- **Precomputed waveform overview**: 512-point peak array per sample, no per-frame buffer scanning
- **Equal-power panning**: cos/sin law from bipolar [-1,+1] pan position
- **Continuous drift (rotate mode)**: Read position advances at `speed + (sleepSamples/regionLength)` per sample — no discrete jumps, no crossfade needed

#### Data Structures
```cpp
struct SampleData {
    vector<float> samples;        // Mono float samples at 48kHz
    size_t length;                // Number of samples
    string filePath, fileName;    // For persistence and display
    vector<size_t> transients;    // Precomputed transient positions
    vector<float> waveformMini;   // 512-point peak array for display
    bool loaded;
    bool hasCuePoints;            // true if transients from WAV cue chunk
    float loopStart, loopEnd;     // Normalized 0-1 loop region
};

struct LoopState {
    double playhead;              // Current position (double precision)
    bool sleeping;                // In post-loop silence
    float sleepRemaining;         // Sleep countdown in seconds
    SchmittTrigger clockTrigger;
    float envelope;               // VCA mode anti-click envelope (0-1)
    bool ramping;                 // In fade transition
    double jumpTarget;            // Deferred jump destination
    double rotationOffset;        // Accumulated drift in rotate mode
};
```

#### JSON Persistence
Saves and restores: file paths for both samples, explicit-B flag, play state, transient sensitivity, min gap, VCA mode, and loop start/end regions for both samples.

#### Dependencies
- **dr_wav.h**: Header-only WAV loader (included in src/, `#define DR_WAV_IMPLEMENTATION` in phase.cpp). Opened with `drwav_init_file_with_metadata()` to read cue points.
- **osdialog**: File open dialogs (provided by VCV Rack SDK)
- **NanoVG**: Waveform display drawing (provided by VCV Rack SDK)

### Patch Ideas

**Steve Reich Phase Drift:**
- Load same sample in both loops
- Sleep A: 5-10ms, Sleep B: 0ms
- Speed both at 1x
- Pan A left, Pan B right
- Listen as patterns gradually shift

**Tape Machine Drift (Rotate):**
- Load same sample, set both to Rotate mode
- Sleep A: 5ms, Sleep B: 0ms
- Continuous seamless drift with no gaps
- Content gradually rotates — subtle pitch shift adds to the effect

**Reverse Texture:**
- Speed A: 1x, Speed B: -0.5x
- Same sample, different loop regions
- High variation creates evolving textures

**Transient Slicer:**
- Load rhythmic material
- High sensitivity transient detection
- Clock both loops from an external sequencer at different rates
- Each clock pulse jumps to the next transient

**Granular-Style Scanning:**
- Use LFO on START CV to slowly scan through the sample
- Short LEN CV value for small loop windows
- Different LFO rates on A and B for complex interplay

**Bidirectional Drift:**
- Sleep A: +10ms, Sleep B: -10ms
- Loops drift in opposite directions simultaneously

## Meter - Musical Clock with Time Signature

### Overview
Meter is a musical clock module designed to be the master clock for a Beat-driven rhythm rig. Unlike most VCV clocks, it understands musical structure: time signature, bar boundaries, and beat subdivisions. Six gate outputs cover the common subdivisions (Bar, Quarter, Eighth, Sixteenth, Quarter Triplet, Eighth Triplet), each with independent enable and swing controls — so the user can shape the macro feel of an entire patch from one place. The intent is that one Meter drives many Beat instances, each per-instrument, each potentially using a different swung/unswung subdivision as its clock.

### Implementation Status
**COMPLETE AND OPERATIONAL** — all subdivision outputs, per-output enable + swing (with mockup-aligned blue/orange display), external clock sync, time signature CV, and reset out are working. Display shows BPM, time signature, bars-since-reset, sync indicator, plus per-output hit indicator rows with swing ghost markers and a position tracker.

### Parameters

| Param | Range | Default | Notes |
|---|---|---|---|
| BPM (huge knob) | 30–300 | 120 | Quarter notes per minute (DAW convention) |
| Numerator (snap knob) | 1–16 | 4 | Top of time signature |
| Denominator (config-switch) | indices 0–5 → 1, 2, 4, 8, 16, 32 | 2 (=4) | Bottom of time signature |
| Run (light latch) | momentary | — | Play/stop toggle |
| Reset (button) | momentary | — | Resets bar to 1, position to 0; fires Reset OUT |
| Per-output Enable (×6) | latch w/ green LED | on | Mute that subdivision output |
| Per-output Swing (×5, no swing on BAR) | -0.5 .. +0.5 | 0 | Standard convention: positive = off-beats delayed |

### Inputs
- **BPM CV** (~27 BPM/V)
- **Numerator CV / Denominator CV** (CV stepping)
- **Run gate** (overrides Run button when patched)
- **External clock** (overrides internal BPM; PPQN configurable via context menu: 1/2/4/8/12/16/24)
- Per-output **Enable CV** (×6, gate input that overrides the latch)
- Per-output **Swing CV** (×5, ±5V → ±50%)

### Outputs
All gate outputs are 1ms 10V pulses via `dsp::PulseGenerator`:
- **BAR** (downbeat per bar)
- **QUARTER** / **EIGHTH** / **SIXTEENTH**
- **QUARTER TRIPLET** / **EIGHTH TRIPLET**
- **RESET OUT** (1ms trigger; fires when the Reset button is pressed — Meter is the master, downstream modules receive reset via this jack)

### Display

Top status line:
- Left: current BPM (numeric)
- Sync indicator (right of BPM, only when EXT CLOCK is patched): small dot, dim orange at rest, flashes bright on each external clock pulse, decays over ~100ms
- Center (large): time signature `4/4`, with optional pending `→ 7/8` to the right when a change is queued
- Right: `BAR N` counter, increments on each bar wrap, resets to 1 on Reset

Six per-output hit indicator rows above the position tracker. Each row shows tick marks for that output's pulse positions across the bar, with:
- Swing ghosts (dim ticks at un-swung positions) plus connector lines from ghost → actual position
- A pulse flash that lerps blue → orange when the pulse fires (decays over ~100ms)
- Disabled rows render in dim purple

Position tracker at the bottom: one cell per sixteenth-note in the bar, with the current sixteenth highlighted orange, beat boundaries shown in mid-purple, and other cells dim purple.

### DSP Design

#### Per-subdivision phase accumulators
Each subdivision (Quarter, Eighth, Sixteenth, Quarter Triplet, Eighth Triplet) maintains its own `samplesSinceX` accumulator and `pulseCountX` counter. Per sample:
- `samplesPerQuarter = 60 * sampleRate / effectiveBpm`
- `eTarget = swingAdjustedPeriod(pulseCountX, basePeriod, activeSwing[X])`
- When `samplesSinceX >= eTarget`, fire the pulse, subtract eTarget, increment pulse count

#### Bar tracking
SIXTEENTH drives `sixteenthCount`. When it reaches `sixteenthsPerBar = numerator * 16 / denominator`, the bar wraps:
- `sixteenthCount = 0`
- `barsSinceReset++`
- BAR pulse fires
- Triplet phases reset to 0 (so triplets always realign with the downbeat)
- Pending swing values copied to active swing (per-bar latching — see "Swing latching" below)

#### Swing math
```cpp
// pulseCount = pulses already fired since reset.
// Next pulse to fire is pulse (pulseCount + 1).
// Off-beats are pulses 1, 3, 5... (odd index).
bool nextIsOffBeat = (pulseCount % 2) == 0;
return basePeriod * (nextIsOffBeat ? (1 + swing) : (1 - swing));
```
Each pair of (on-beat → off-beat → on-beat) periods sums to exactly 2*base, so on-beats always land on the grid regardless of swing amount. Swing range is ±0.5 (off-beat pulled all the way to the next on-beat at +0.5, all the way to the previous on-beat at -0.5).

#### Swing latching (CRITICAL)
Mid-period swing changes would corrupt the accumulator (the threshold being raced toward changes mid-race), causing notes to fire early or get swallowed. To prevent this:
- `pendingSwing[i]` is read from knob+CV every sample
- `activeSwing[i]` is what `swingAdjustedPeriod` actually uses
- On bar boundary (and on Reset), `activeSwing = pendingSwing`
- On the very first process call, also commit (so initial knob position takes effect immediately)
- Display reflects `pendingSwing` (so the visualization stays responsive while the audio waits for the bar boundary)

#### External clock sync
On each rising edge of EXT CLOCK:
- Measure samples since last pulse → `samplesPerQuarter = samples_between * ppqn`
- `measuredBpmRaw = clamp(60 * sampleRate / samplesPerQuarter, 30, 300)`
- One-pole LPF (coefficient 0.1) toward `measuredBpm`
- Sync indicator flash set to 1.0
- When EXT is connected and has a measurement, `effectiveBpm = measuredBpm`; otherwise `effectiveBpm = bpmKnob + bpmCV`

#### Pulse flash (display only)
Each output has a `pulseFlash[i]` brightness (0..1, decays over 100ms), `pulseFlashIdx[i]` (which tick within the bar most recently fired), and `pulseInBar[i]` (running counter, reset on bar wrap). When BAR fires on the same sample as another subdivision's downbeat, the flash indices for those subdivisions are post-corrected to point at tick 0 of the new bar (rather than the last tick of the old bar).

### Panel Layout (18HP = 91.44mm)

Two-column left side (x=8, x=22):
- BPM huge knob (centered between columns at x=15)
- Y=58: EXT clock | BPM CV
- Y=72: NUM knob | DEN knob
- Y=84: NUM CV | DEN CV
- Y=98: RUN latch | RST button
- Y=110: RUN gate (in) | RESET OUT (with dark plate behind)

Right side: 6 output rows at y=44, 57, 70, 83, 96, 109. Each row has:
- Enable button (latch+LED) at x=44
- Enable CV at x=53
- Swing trimpot at x=65 (omitted on BAR row)
- Swing CV at x=74 (omitted on BAR row)
- Output jack at x=86 (with dark plate behind for visual separation)

### Context Menu
- External Clock PPQN selector (1, 2, 4, 8, 12, 16, 24)
- "Apply time signature changes immediately" toggle (default off — changes queue for next bar)
- "Reset on play" toggle (default off — Run after Stop resumes from current position)
- "Detected: NN.N BPM" label when ext clock is connected and measuring

### Persistence
JSON saves: running state, ext clock PPQN index, applyTimeSigImmediately, resetOnPlay, outputEnabled[6], barsSinceReset.

## Beat - Per-Voice Pattern Sequencer

### Overview
Beat is a single-voice pattern sequencer designed to be paired with Meter (or any clock+bar source). One Beat instance = one drum/voice. Eight patterns × sixteen steps each, with per-step velocity, accent, and probability. Per-pattern length (1–16) and per-pattern repeat count (1–8 bars) define the macro structure. Most editing happens on the screen — the panel is a narrow 10HP with just the display + jacks.

### Implementation Status
**COMPLETE AND OPERATIONAL** — full edit modes (STEPS / VEL / ACC / PROB), drag-to-paint/scrub across all sequential elements, double-click to toggle pattern active state, on-screen length and repeat count controls, blue/orange Beat-design palette, connector rails between mode tabs/step-grid and pattern-selector/repeats-bar, and persistent state.

### Per-pattern Data (×8 patterns)
- `bool steps[16]` — gate on/off per step
- `float velocities[16]` — 0..1 per step (drives 0..10V VEL output)
- `bool accents[16]` — accent flag per step (drives 1ms ACC pulse)
- `float probabilities[16]` — 0..1 chance the step actually fires when reached
- `int length` — 1..16 (step count per loop)
- `int repeats` — 1..8 (number of bars to play this pattern before advancing)
- `bool active` — included in the pattern rotation

### Inputs
- **CLOCK** — advances the step counter
- **BAR** — advances to the next active pattern (with `repeats` honored)
- **RESET** — returns to first active pattern, step 0
- **MUTE** (gate ≥1V) — silences all three outputs

### Outputs
- **GATE** — 1ms 10V pulse on each fired step
- **VELOCITY** — sample-and-hold CV 0..10V (the previous step's velocity stays held until the next fire)
- **ACCENT** — 1ms 10V pulse on accented steps

### Display Layout (mockup-aligned)

Mockup uses a 174 × 155 unit display (= 46 × 41 mm). Internal coordinates use a `s = w / 174` scale factor for unit conversion. Display origin is at panel `(2.4, 12)` mm.

Top to bottom:
1. **Mode tabs row** (y=8, height 18): 4 cells of 38×18 at x = 7, 47, 87, 127 — `STEPS / VEL / ACC / PROB`. Selected tab = dark blue (`#0D5986`); inactive = dim purple.
2. **Top connector rail** at y=32 (between mode tabs and step grid) — horizontal `#0D5988` line spanning x=7..165, with a short vertical stem from the active mode tab's center.
3. **Step grid** (y=35..73): 2 rows × 8 cols of 18×18 cells. Cells colored:
   - Out of length → very dim (`#1A1A32`)
   - Active step → blue (`#0097DE`)
   - Active step + currently-playing → orange (`#EC652E`)
   - Inactive step at beat boundary (idx % 4 == 0) → mid purple (`#4A4A66`)
   - Inactive step elsewhere → dim purple (`#35354D`)
4. **Length dots** (y=75): 16 small 8×8 dots at x = 7+i*10. Lit (blue) for `i < length`, dim for the rest.
5. **PATTERN label** (y=103, baseline): white text matching mode tab font size, left-aligned.
6. **Pattern selector** (y=111..129): 8 cells of 18×18 with pattern numbers 1–8 slightly above center. Loop-count dots row at the bottom of each cell, centered horizontally — N dots where N = pattern's repeats. The dot at `currentBar - 1` lights bright on the playing pattern; others stay dim.
7. **Bottom connector rail** at y=134.5 (between pattern selector and repeats bar) — same style as the top rail, with a stem from the edit pattern's center.
8. **Repeats bar** (y=137..145): 8 cells of 18×8. Cell colors: orange for current playhead bar, blue for in-range cells (`i < reps`), dim purple for out-of-range.

### Edit Mode Behaviors

**STEPS mode**: Click toggles a step on/off. Drag paints subsequent cells with the same new state (only within current pattern length — drag won't extend length, but click can).

**VEL mode**: Click a cell to set velocity by Y position within the cell (top = 1.0, bottom = 0.0). Vertical drag adjusts further. Auto-enables the step. Cell renders a bottom-up white overlay sized to velocity (60% white in VEL mode, 10% white as a hint in STEPS/ACC modes — skipped entirely in PROB mode).

**ACC mode**: Click toggles the accent flag (auto-enables the step). Drag paints. Accent shows as an unfilled white circle at the cell center — full opacity in ACC mode, 10% opacity hint elsewhere.

**PROB mode**: Same vertical-drag behavior as VEL but writes to `probabilities[]`. Fired probabilistically in DSP via `random::uniform() >= probabilities[step]`. Renders a 60% white bottom-up overlay (only in PROB mode — no faint hints in other modes to avoid clutter).

### Pattern Selector Interactions
- **Left-click**: select for editing (also drag across cells to scrub edit pattern)
- **Double-click**: toggle pattern active/inactive (replaced the previous right-click for better discoverability)
- Inactive patterns are skipped in the rotation

### Length Dots / Repeats Bar Interactions
- **Click** any length dot → set length to that index + 1
- **Drag** across length dots → scrub length 1..16
- **Click** any repeats cell → set repeats to that index + 1
- **Drag** across repeats cells → scrub repeats 1..8
- Scroll-wheel over a pattern cell → adjust that pattern's repeats (alternative shortcut)

### DSP Logic

#### Bar / clock coincidence
Meter typically fires BAR and downbeat-EIGHTH/QUARTER/SIXTEENTH on the same sample. Beat collapses these into a single event: if BAR fired this sample OR if BAR voltage is currently high (still within its 1ms pulse window), CLOCK is suppressed. This handles either-direction sub-sample drift between Meter outputs.

#### Pattern advance
- BAR pulse: `currentBar++`. If `currentBar > repeats`, advance to `nextActivePattern(playPattern)` and `currentBar = 1`. Reset `playStep = 0`. Fire step.
- CLOCK pulse: `playStep = (playStep + 1) % length`. Fire step if active and probability check passes.

#### "Advance only on bar trigger" (default ON)
Context menu toggle. When ON (default), pattern advances only happen on BAR pulse — even if BAR isn't patched, the pattern just loops the same one indefinitely. When OFF (legacy fallback), pattern wrap also advances when BAR isn't connected.

#### Fire logic
```cpp
void fireStepIfActive() {
    if (!steps[playStep]) return;
    if (random::uniform() >= probabilities[playStep]) return;
    gatePulse.trigger(0.001f);
    currentVelocity = clamp(velocities[playStep], 0.f, 1.f);
    if (accents[playStep]) accentPulse.trigger(0.001f);
}
```

### Panel Layout (10HP)
- Display: x=2.4, y=12, 46mm × 41mm
- Inputs row at y=80: CLK (x=8), BAR (x=20), RST (x=32), MUTE (x=44)
- Outputs row at y=110 (with dark plates): GATE (x=10), VEL (x=25.4), ACC (x=40.8)

### Context Menu
- "Advance only on bar trigger" (default ON) — see DSP section above
- Patterns submenu:
  - Randomize current pattern steps (50% density, doesn't touch velocity/accent/probability)
  - Clear current pattern
  - Clear all patterns

### Persistence
JSON saves: editPattern, editMode, playPattern, playStep, currentBar, advanceOnBarOnly, and per-pattern: active, length, repeats, steps[16], velocities[16], accents[16], probabilities[16].

### Default State
On Initialize: only pattern 1 active (enable more via double-click or the per-cell right-click menu). `advanceOnBarOnly = true`. EditMode = STEPS, EditPattern = 0. Pattern selector right-click menu: Enable/Disable, Copy pattern, Paste pattern (clipboard shared across instances; paste preserves the target's active state). Same for Note.
- Creates expanding then contracting phase relationships