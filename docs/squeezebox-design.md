# Squeezebox design

Squeezebox is an accordion, a bandoneon and a concertina in one module, chosen by
TYPE. The user agreed on 2026-12-22 that they belong together: they share the reeds
and the way the bellows work, and differ in their notes, sets of reeds and bodies.

The engine is `src/squeezebox-engine.hpp`, free of Rack. The reeds are
`src/free-reed.hpp`, shared with Shruti and Harmonium and described in
[shruti-design.md](shruti-design.md). `tools/squeezebox-proto.cpp` measures the engine
and renders listening WAVs into `renders/squeezebox/`. The module is
`src/squeezebox.cpp` (25HP, released in 2.29.0), and `tools/squeezebox-harness.cpp` compiles it
against libRack.

## The bellows

Shruti and Harmonium pump a reservoir, which smooths the pressure. A squeezebox has
none, so the pressure at the reeds is what the arms put on the bellows, and it is the
loudness of every note that is sounding.

- **PRESSURE is how hard the arms push**, 0 to 1.4 kPa. VEL scales it for the newest
  note, and ACCENT adds a push at the start of each note that fades over 85 ms.
- **The air the reeds use moves the bellows**, and at the end of their travel they
  have to be turned. A triad lasts 3.8 s on the accordion in Musette, 6 s on the
  bandoneon and 5 s on the concertina.
- **They are turned between notes when they can be**: once they are past 72% of their
  travel, or a SHAKE turn is nearly due, the next gap or the start of the next note is
  used. **A turn there is not heard.** Notes that are dying away finish on the tongues
  they had, and the new note starts at full pressure.
- **Under held notes with no new one starting**, a turn the air needs lowers the level
  by about 5 dB for a moment and the notes keep going. One that is asked for, by SHAKE,
  TURN or the sign of PRESSURE, fades the notes that are down to nothing in 10 ms, and
  then the other tongues start as a new note does. They are back in 20 to 30 ms at
  middle C and 40 to 90 in the bass.
- The version before that lowered and raised the pressure around such a turn. The
  pressure follows the arms late, so the reeds changed tongues while they were only
  4 to 14 dB down, and then needed 40 to 170 ms to come back. With SHAKE near 8 a
  second (the user's patch: a MIDI line in each hand) held notes never got back to
  their level, and what was heard was bursts of very different loudness.
- **A note that was let go fades on a pressure of its own.** It used to follow the
  bellows, so with a long RELEASE every ACCENT made all the fading notes louder again
  and every turn stopped them.
- A turn that is nearly due is used up by the start of any note, whether or not others
  are held over it. The first version only did this with every key up, so overlapping
  lines with 100% gates had a gap at each turn: 17 in 11 s in the user's patch
  (Descant on both hands, SHAKE at 3.6 a second), and none now.
- The first version dipped the pressure at every turn, starting 30 ms after a key was
  let go. A note that started during the dip sounded for a moment, stopped and started
  again, and the user heard it as clicks. With SHAKE at 2 a second it broke 39 of 76
  notes. The proto now checks 990 short notes turned three ways.
- **A key's reeds start together**, since one push of air starts them. Left to run on
  from the last note, two tremolo reeds could cancel just as a note began.
- **TURN** (trigger) turns them, **SHAKE** turns them up to 14 times a second, and the
  **TURN out** sends a trigger at each turn.
- The menu can make the sign of the voltage at PRESSURE set the direction. A voltage
  that stays when the bellows run out goes on sounding: they turn and carry on.
- Dragged by hand on the drawing, the speed sets the pressure.

**Notes and polyphony.** Every key is its own set of reeds, so different keys sound
together, in both hands, including those still fading over RELEASE. The same key played
again uses the same reeds and does not add to itself.

**Level.** Reeds that start together are pulses that fall together, so the peaks stand
far above the level: two notes at full PRESSURE reached 14.8 V before the output stage,
which bends the wave above 6 V. Two all-pass filters (257 and 1209 Hz, found by a search
over 72 signals) lower the peaks by 2.3 dB without changing any harmonic's level, the
gain is 1.7 dB lower, and a limiter that looks 1.3 ms ahead keeps peaks under 7 V. It does
nothing below about half PRESSURE, and full PRESSURE is still the loudest setting.

## The three instruments

| | Accordion | Bandoneon | Concertina |
|---|---|---|---|
| right hand | F3 to A6, piano keys | A3 to A6, buttons | G3 to C7, shared |
| left hand | C2 to B4, single notes | C2 to B4 | between the two hands |
| registers | eleven | four | three |
| opens with | Musette | Octaves | Single reeds |
| body | open right end, softer left | nasal, left end muffled | small and bright |

- **A note one hand does not have goes to the other**, and one that neither has moves
  by octaves. One cable into R V/OCT plays the whole instrument.
- **The accordion's left hand is a free bass**: a button for each note, with its own
  pair of reeds an octave apart. Chord buttons would need chords the patch can already
  send.
- **The English concertina** has the scale of C going from hand to hand, each sharp or
  flat beside its natural.
- **Real bandoneons play a different note on the push and the draw** from most buttons.
  Here a note is the same both ways, since V/OCT names the note and not the button, and
  the buttons go up in order.
- **TREMOLO is a beat rate at A4** (0 to 7 Hz, dry to wet). It doubles every octave and
  a half. Musette has one set tuned up and one down by the same amount.
- **BEND** lowers the pitch by up to 25 cents and the level by about 5 dB, less in the
  octave below C6 and not at all from C6 up.

REGISTER is one knob over the registers the instrument has, so it means something else
when TYPE changes. Its name is on the drawing.

## The drawing

A solid object in perspective (`src/solid-view.hpp`), turned by dragging, like Shruti
and Harmonium. The bellows curve about a line below the instrument, as they do on a
knee, so every fold and both ends lie in planes through that line, and those planes
give the painting order. The accordion is seen as an audience sees it, with the
keyboard on the left; the other two are seen as their player sees them. Clicking plays
a key or a button, dragging the bellows pumps them, and dragging anywhere else turns
the instrument.

The harness compares what is seen with the nearest face from 972 views of each. At
59 of 1.66 million points they differ by more than a millimetre, along the edges of
folds, whose faces are slightly twisted.

## Measured and estimated

From sources: the ranges, the registers
([Accordion reed ranks and switches](https://en.wikipedia.org/wiki/Accordion_reed_ranks_and_switches)),
the bandoneon's octave pairs and muffled left side
([Understanding the bandoneon](https://www.omarcaccia.com/understanding-the-bandoneon-a-guide-for-composers/)),
the concertina's layout ([English concertina](https://en.wikipedia.org/wiki/English_concertina)),
the bend (25 cents with bellows and finger, none from C6: *Accordion acoustics: a study
on pitch bending*, Acoustics in Practice 2021), and the tremolo's range and its
doubling every octave and a half (Hergert, *Celeste ranks in organs and accordions*,
Forum Acusticum 2023).

**Estimates:** the pressures, the air each stroke contains, how long a turn lasts, the
speech times (middle C in 35, 24 and 28 ms), the bodies, and how bright the steel reeds
are. No source gave them.

## Checks

`tools/squeezebox-proto.cpp`: tuning over the range, registers, beat rates, stroke
lengths, turns, shake, pressure, accent, bend, stereo, no clicks with every control
thrown about, and the renders. `tools/squeezebox-harness.cpp`: the module (notes from
both pairs of jacks, registers, the bellows four ways, the drawing, saving, levels,
random voltages, sample rates). Cost: 0.4% of an M4 core idle, 0.6% for a triad in
Musette, 1.9% for 16 keys in Master.
