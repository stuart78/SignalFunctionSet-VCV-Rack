# Harmonium design

Harmonium is an Indian hand harmonium: 42 keys (three and a half octaves, C to F),
three sets of brass free reeds, five drones, a coupler, and a bellows worked by hand
at the back. The user chose it on 2026-12-22 as the module after Shruti, with
Squeezebox (accordion, bandoneon, concertina) to follow.

The engine is `src/harmonium-engine.hpp`, free of Rack. The reeds, the air and the
pump are `src/free-reed.hpp`, which it shares with Shruti; they are described in
[shruti-design.md](shruti-design.md). `tools/harmonium-proto.cpp` measures the engine
and renders listening WAVs into `renders/harmonium/`. The module is
`src/harmonium.cpp` (32HP, released in 2.29.0), and `tools/harmonium-harness.cpp` compiles it
against libRack.

## Decisions

- **Notes come from V/OCT + GATE, polyphonic, to the nearest key.** A harmonium
  cannot bend a note. Notes past either end of the keyboard move onto it by octaves.
  There is no velocity: how hard a key is pressed changes nothing on the instrument,
  and the bellows set the loudness of everything that is sounding.
- **BASS, MALE and FEMALE are knobs, not switches.** On the instrument a stop can be
  drawn part of the way, and here that makes them a mix of the three octaves. Bass
  and male are drawn as the module opens, the usual two sets.
- **The drones and the coupler are stops on the drawing**, each with a jack. A
  patched jack works its stop and the click waits, as on Shruti's valves; the menu
  can make each trigger flip it instead.
- **A drone is a note above ROOT**, chosen by right-click from two octaves. On a real
  harmonium the drones are fixed, often on the black keys, and the player picks a key
  that suits them. As they open they are Sa, Ma, Pa, Ni and high Sa.
- **ROOT moves the drones and just intonation, not the keys**, because the melody
  already arrives at its own pitch.
- **The coupler plays the key an octave below**, or above from the menu. Both are
  described for real instruments. The coupled key goes down on the drawing too.
- **All the drones are off as it opens.** Shruti opens sounding because it has no
  keys. This one waits for a note.
- **Release is 0.15 s** (menu, 10 ms to 5 s), shorter than Shruti's 0.5 because
  melodies are played on it.

## What differs from Shruti's engine

- One valve for each key, shared by the three sets. A stop scales the air to its set.
- The bass set speaks slowest (110 ms on middle C, against 46 for male and 18 for
  female), because a reed's start depends on its frequency.
- Each set's chamber has its own lowpass: 3.2 kHz, 8 kHz, 16 kHz.
- **The tremolo is a flap turned by the air**, so it runs faster with more pressure
  (3.6 beats a second at 0.4 kPa, 5.6 at 1.0) and stops with the bellows. SPEED sets
  its rate at 0.8 kPa. It shakes the air to every reed.
- A reed uses 0.55 of the air a Shruti reed does, and the pump's valve passes more.
  With Shruti's figures a triad with the coupler emptied the bellows between strokes.
- The case has lower and flatter resonances (330, 900 and 2300 Hz).

The air at the settings it opens with, 0.6 strokes a second:

| Sounding | Pressure | Level swing |
|---|---|---|
| one key | 0.77 to 0.92 kPa | 2.4 dB |
| a triad | 0.62 to 0.86 | 3.6 dB |
| a triad and two drones | 0.54 to 0.83 | 5.1 dB |
| a triad with the coupler | 0.37 to 0.78 | 9.1 dB |
| four keys, three sets, coupler, five drones | 0.10 to 0.71 | 29.1 dB |

**Estimates:** the chamber tones, the flap, the case, the air each reed uses and the
level of each set. None of it was measured from an instrument.

## Stopping

The reservoir goes on feeding the reeds after the pumping stops. On a real instrument
sellers ask for [four seconds or more on a chord](https://www.maharajamusicals.com/pages/harmonium-buying-guide),
and one maker gives [ten seconds for a bass key with one stop and over twenty for a high one](https://www.in2guitar.com/bhava.html).
Left to run down, one drone here lasts about 10 seconds at the default RESERVOIR and
over a minute at the largest.

With a cable in PUMP the player has stopped once the voltage is steady and too low to
sound a reed (under about 1 V): at 0 V, a little either side of it, or held below it
(`Pump::driven`, in `src/free-reed.hpp`, so Shruti does the same). The air is then let
out, and the instrument is silent within 4 seconds. The
first version asked for less than 0.05 V, and a small offset kept a drone going for
over 20 seconds. An LFO as slow as 0.1 Hz is seen to be moving and loses nothing. With
no cable in PUMP the internal pump runs.

## The drawing

A solid object in perspective, in the style of Wheel: each face is a grey set by which
way it points, with hairline edges, and orange only for what sounds. The drawing code
is `src/solid-view.hpp`, shared with Shruti. Each key is a solid that goes down at the
front when it is played, and each stop is a turned knob on a stem that comes out of
the case. Clicking plays a key and dragging slides along the keys. The bellows are
dragged to pump. Dragging anywhere else turns the instrument, and a double-click
there puts the view back. The view is saved with the patch.

nanovg has no depth buffer, so the solids are painted back to front: a solid goes
before another when a plane separates them and the eye is on the other one's side
(`Scene`), and the folds of the bellows are ordered the same way by planes through
their hinge (`paintBellows`). The harness runs the drawing from 1296 views and compares
what is seen at 1.3 million points with the nearest face there. Its first version only
checked that every pair had an order, and missed a bellows drawn wrongly from the end
of the case. It also checks that the picture stays inside its area, and that the mouse finds each key
where it is painted.

## Checks

`tools/harmonium-proto.cpp`: pitch of each set over the keyboard, folding, speech
times, the table above, coupler, drones, tremolo, just intonation, no clicks with
every control thrown about. `tools/harmonium-harness.cpp`: notes, stops by click, gate
and trigger, the bellows four ways, every key under the mouse, saving, levels, random
voltages, sample rates, cost (0.2% of an M4 core idle, 0.3% for a triad, 1.7% for 16
keys with everything drawn).

Sources: [Indian harmonium](https://www.wikipedia.org/wiki/Indian_harmonium),
[parts of a harmonium](https://chandrakantha.com/?p=11599).
