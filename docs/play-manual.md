# Play Manual

## Overview

Play is a **polyphonic multisample player**. It loads an `.sfz` or a DecentSampler `.dspreset` instrument and plays up to 16 notes at once, with velocity layers and crossfades, layered samples, round-robins, loops, and per-note tuning.

It's the other half of [Record](record-manual.md): load what Record captured and play it. But it isn't limited to that. It reads a practical subset of SFZ, so simple third-party SFZ libraries and DecentSampler presets work too.

Play is 12HP. (It was 16HP before version 2.27.2, so a patch made then opens with a gap beside it.)

## Loading an instrument

Click **LOAD INSTRUMENT** on the screen, or choose **Load instrument** from the context menu, and pick a file. Play holds a list of instruments; the **INSTR** knob (and its CV input) selects between them, so you can keep a drum kit, a bass, and a pad loaded at once and switch with a voltage.

The context menu lists what's loaded and lets you remove entries. Instrument paths are saved with the patch and reload automatically.

### Storing the instruments in the patch

By default a patch saves only where its instruments are, so it needs the same files in the same places when it is opened again. **Store instruments in the patch** (context menu, off by default) saves a copy of the instruments inside the patch file, and the patch then opens on another computer, or after the library has been moved or deleted. The menu shows how large the files are before you turn it on.

- Only the files the loaded instruments use are copied, including the ones an SFZ includes, each once, as they are: a FLAC stays a FLAC. The copy is made in the background, and the display shows its progress. Saving the patch waits for it to finish.
- A patch that has a copy always plays the copy, even where the original files exist, so it sounds the same everywhere. If you edit the original, **Store them again from the original files** replaces the copy.
- Turning the option off removes the copies the next time you save the patch. Copies whose original files are not on this computer are kept, because they are all there is.
- Rack packs the whole patch each time you save it, so saving a patch with several gigabytes in it is slow.
- Sharing such a patch shares the samples in it. Many sample libraries do not allow that, so check the licence first.

## Playing it

| Input | What it does |
|---|---|
| **V/OCT** | Pitch. Polyphonic, one note per channel. The nearest key chooses the samples, and the pitch follows the voltage for as long as the gate is high. |
| **GATE** | Note on/off. |
| **VEL** | Velocity, 0 to 10 V for 1 to 127. Sets the voice's level and picks the velocity layer. |
| **INSTR CV** | Select instrument. Polyphonic: each voice takes its instrument from its own channel, so a poly cable plays a different instrument per note. A mono cable selects for every voice. |
| **CTRL A / CTRL B CV** | Added to the knob above it: 10 V is the control's whole travel. Polyphonic: channel N moves the control for note N only. |
| **LEVEL CV** | VCA. Polyphonic: channel N is the level of voice N, so a poly envelope cable is one VCA per note. A mono cable is one VCA on the output, as before. |

**Outputs:** L / R.

By default L and R carry the mix of every note. With **LEFT and RIGHT outputs: One channel per GATE channel** in the context menu, they carry one channel for each GATE channel instead, so each note can go through its own VCA, filter or effect. A note played from the screen sounds on the channel the screen shows.

An SFZ file that does not set `amp_veltrack` follows velocity on a square law, which is the SFZ format's default (`amp_veltrack=100`). Before version 2.28.1 Play followed velocity linearly in that case, which made soft notes too loud. A patch saved before then keeps the linear response until **SFZ velocity when the file sets no amp_veltrack** is changed in the context menu. Instruments made by Record set `amp_veltrack` themselves and are not affected.

Polyphony comes from the V/OCT and GATE cable channels. Patch a polyphonic sequencer and you get one note per channel, up to 16. A **mono** cable broadcasts to all voices, so a single velocity cable applies to the whole chord rather than leaving voices 2+ silent.

Voices are pitched by resampling: the ratio is derived from the note's distance from the region's `pitch_keycenter`, plus any `tune`, plus the sample rate difference. 
**V/OCT moves a held note** (context menu, on in a new module): glides, vibrato and pitches between the keys all work, on every layer of the note. It stops following when the gate falls, so a sequencer moving on does not bend the release. Samples set to play at one pitch (drums, usually) are not bent. Off, V/OCT is rounded to a semitone and read once as the note starts, which is how Play worked before version 2.27.2 and how patches from before still work.

**Amp envelope** (context menu):

- **The instrument's own** (the default in a new module): the delay, attack, hold, decay, sustain and release its file states, in the times it states. An instrument that states none gets a 2 ms attack and a 30 ms release.
- **Off**: always the 2 ms attack and 30 ms release.
- **Default ADSR**: a 5 ms attack and a 200 ms release.

A patch from before version 2.27.2 keeps the envelope it was saved with. If it used the instrument's own, it also keeps the longer times Play gave them then, until you choose an envelope again.

## Note-off behaviour

By default **note-off releases the voice**: the gate controls the note's duration, like any normal instrument. This matters more than it sounds: if one-shots ignored note-off, a melodic sequence would keep adding notes until the oldest were cut off to make room.

For drums and other play-through material, the context menu has **One-shot (play through)**, which lets samples run to their natural end regardless of gate length. An SFZ that marks its samples `loop_mode=one_shot` does this by itself, so a drum kit rings out from a 1 ms trigger.

Looped regions loop for as long as the note is held.

## Controls and articulations

Many instruments have controls of their own. An SFZ answers to MIDI controllers such as the mod wheel, and a DecentSampler preset has knobs, menus and buttons on its own panel. Play lists the ones it can act on, and **CTRL A** and **CTRL B** each turn one of them.

- The bottom of the screen shows which control each knob turns and its value. Click a line to choose another, or right-click the knob.
- Play picks the first two itself: the mod wheel if the instrument uses it, then controls that fade layers in and out, and volume, pan and pedals last.
- **All controls** in the context menu has a slider for each control, so the ones that are not on a knob can be set too. **Put them back where the instrument starts** resets them all.
- The knobs show the instrument on the screen. Each instrument keeps its own positions and its own choice of controls, and they are saved with the patch.
- Level, pan and tuning move while a note is held. A control that switches samples on or off, or changes the envelope, acts from the next note.

A control starts where the file says it starts. If an instrument makes no sound there (some SFZ libraries wait for a mod wheel that starts at zero), Play sounds every layer until you move a control.

**Articulations.** Some libraries hold several ways of playing, such as sustained, plucked and tremolo, and choose between them with keys below the playing range, called keyswitches. Play shows the articulation in use on the bottom line of the screen. Click it to choose another, use **Articulation** in the context menu, or send the keyswitch note to V/OCT and GATE. An articulation can also be put on CTRL A or CTRL B, and a CV then steps through them, with a polyphonic CV giving each note its own.

Play loads only the samples that the controls can reach, so a large library with many articulations loads the one in use. Choosing another loads its samples in the background, and they sound once they have loaded.

## The display

The **INSTRUMENTS** tab lists what is loaded. Click a row to select it, and point at a row to show the cross that removes it. The number on each row is how many samples it plays, or how many have loaded so far. The line above the list has the selected instrument's name and the number of voices sounding.

The **GRID** tab is a pad grid of 12 by 8. Mapped notes are blue and playing notes are cyan, so the instrument's range and any gaps in it are visible.

The pads are playable: click one and Play sounds it with nothing patched, which is a quick way to check an instrument.

Grid layouts (context menu **Grid view → Layout**): Chromatic 4ths, In-Key (with Root + Scale menus), and Chromatic grid with shaded accidental columns.

**Screen shows** (context menu): which polyphonic channel's instrument the screen follows, channel 1 by default. With a polyphonic INSTR cable each voice can be on its own instrument; the list's selection, the grid's key map, the playing marks and the on-screen audition all belong to the chosen channel's instrument. Notes playing on other instruments are counted but not marked on its keys.

## Supported formats

### SFZ

A practical subset of SFZ:

- **Mapping:** `sample`, `key` / `lokey` / `hikey`, `lovel` / `hivel`, `pitch_keycenter`, `pitch_keytrack`, `default_path`. Keys can be note names or numbers.
- **Sound:** `volume` (and `global_`, `master_`, `group_volume`), `amplitude`, `pan`, `tune`, `transpose`, `offset`, `end`, `amp_veltrack`, `amp_velcurve_N`, `ampeg_delay` / `attack` / `hold` / `decay` / `sustain` / `release`, `loop_mode` / `loop_start` / `loop_end` / `loop_crossfade`. Loop points that the file does not state are read from the WAV.
- **Crossfades:** `xfin_lovel` / `xfin_hivel` / `xfout_lovel` / `xfout_hivel` with `xf_velcurve`, and the same for keys (`xfin_lokey` and so on, with `xf_keycurve`).
- **Turns:** `seq_length` / `seq_position`, `lorand` / `hirand`.
- **Cutting off:** `group` / `off_by` with `off_mode` and `off_time`, so a closed hi-hat stops the open one.
- **Split files:** `#include` and `#define`.
- **Samples inside the file:** `<sample> name=... data=...`, so a single `.sfz` can hold the instrument and its audio.

Opcodes cascade from global to master to group to region.

- **Controllers:** `locc` / `hicc` conditions, `xfin_` and `xfout_` controller crossfades, and controllers on volume, amplitude, pan, tuning and the envelope times, with `curvecc`, `<curve>`, `set_cc` and `label_cc`. See [Controls and articulations](#controls-and-articulations).
- **Keyswitches:** `sw_lokey` / `sw_hikey`, `sw_last`, `sw_default`, `sw_label`.

Not supported yet: release samples (`trigger=release`) and filters.

### DecentSampler

`.dspreset` files, `.dsbundle` folders and `.dslibrary` packs. Attributes cascade from `groups` to `group` to `sample`; following the DecentSampler convention, **tuning and volume accumulate** across levels while everything else overrides. Sample start and end, pan, loops and their crossfades, envelopes, round-robins and `silencedByTags` are read.

A preset's knobs, menus and buttons are read where they act on volume, pan, tuning, the envelope, velocity tracking or which groups sound, and become [controls](#controls-and-articulations). The preset starts as it opens in DecentSampler.

Not supported: effects, filters and modulators.

## Layers and round-robins

Every region that matches a note's key and velocity sounds together: two microphones, a chorus made of two detuned copies, or two dynamic layers crossfading into each other. One note can sound up to 16 regions.

Regions with a round-robin position take turns instead. Each counts the notes that reach it and plays on its own turn. Random sets (`lorand` / `hirand`, or DecentSampler's `seqMode="random"`) draw once per note, so all the microphones of a take agree. In DecentSampler a `seqPosition` with no `seqMode` does not take turns, because the format's default is to play them all.

Record writes `seq_length` / `seq_position` when you capture with round-robins enabled.

Before version 2.27.2 Play sounded only one region per note and alternated between the ones that matched, so instruments with layered samples sound fuller, and can be louder, in patches made before then.

## Patch ideas

**Moving stops**: load an instrument whose controls fade its layers, such as an organ with one control per stop. Put two stops on CTRL A and CTRL B and patch a slow LFO into each CV, so the mix moves while a chord is held.

**An articulation per note**: put the articulation on CTRL A and patch a polyphonic CV into its input, so a chord can have one note plucked and the others sustained.

**Play back what you sampled**: Record a granular patch to disk, load the `.sfz` here, and play it polyphonically from Note or a keyboard for a fraction of the CPU.

**Switchable kit**: load several instruments and sequence the INSTR CV to change instrument per section (Arrange's PHRASE out works well here).

**Velocity-layered drums**: a kit captured with several velocity layers, in One-shot mode, driven from Beat's velocity output.

**Sampled pad with real loops**: capture a slow evolving voice with Record's loop detection on; Play holds the loop for as long as the note sustains.
