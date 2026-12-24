# Shruti design

Shruti is a shruti box: a wooden box with a bellows, and thirteen brass free
reeds that each sound while their valve is open. It has no keys. A player opens a
few valves and pumps, and the box gives a drone.

It was called Bellows while it was built, and was first planned as one module with several bellows instruments in it. The
user decided on 2026-12-22 that it stays a shruti box and that the others are
modules of their own.

The engine is `src/shruti-engine.hpp`, free of Rack, on the reeds, air and pump in
`src/free-reed.hpp`, which Harmonium shares. `tools/shruti-proto.cpp`
measures it and renders listening WAVs into `renders/shruti/`. The module is
`src/shruti.cpp` (28HP, released in 2.29.0), and `tools/shruti-harness.cpp` compiles it
against libRack.

## Decisions

- **The pump is an LFO, internal or external, with a steady pressure beside it.**
  RATE and STROKE set the internal pump. A cable in PUMP replaces it: voltage
  above 0 V pushes, and 5 V (or 10 V, from the menu) is a full push. PRESSURE
  adds a steady pressure to whichever is pumping, so the box can also be played
  from an envelope alone.
- **Every valve has its own jack and its own switch on the drawing.** The jacks
  repeat the valves' own pattern. While a jack is patched its gate opens
  and closes the valve and the switch waits, as Meter's enables do. A menu item
  makes each trigger flip the switch instead, and then both work together.
- **Notes are moved onto the box by octaves.** The box has one octave and its top
  note, thirteen semitones up from ROOT. A note above it lands on the top valve
  rather than the bottom one when either has the right name. With V/OCT patched
  and GATE not, the notes stay open.
- **Male is C3 to C4 and female is C4 to C5**, as shops list them. The third
  position of REGISTER sounds both.
- **ROOT moves the whole box**, so the first valve is always Sa. Just intonation
  (menu) is measured from it. The raised valves are the box's own accidentals (the
  second, fourth, seventh, ninth and eleventh) and stay raised at any ROOT.
- **A note has a release** (menu, 10 ms to 5 s, 0.5 s as it opens), the time to
  fall 40 dB. On a real box a valve stops its reed at once, and with gates that
  sounded cut off. While it closes, the reed's pressure falls only by half: starved
  completely, a reed drops below its threshold and stops short of a long release.
- **The box is drawn from photographs** ([Commons](https://commons.wikimedia.org/w/index.php?search=shruti+box&title=Special:MediaSearch&type=image)):
  a case with a board on either side. The back one is the pump, hinged along the
  bottom. The front one carries the valves and closes the reservoir. It is hinged
  along the top, and its foot stands further out the more air there is. Dragging it inward adds up to 0.6 kPa while
  there is air behind it.
- **It is a solid object in perspective that can be turned** (`src/solid-view.hpp`,
  shared with Harmonium; the look is Wheel's). Every valve is a thick tab with a
  turned knob over a real hole. Dragging anywhere except the two boards and the
  valves turns the box, and a double-click there puts the view back. The view is
  saved with the patch.
- **The back board has the holes its air comes in by**, with a strip of leather behind
  them that lifts while the board is drawn back. Five in a row is an estimate; the
  sound of the air coming in was there already.
- The valves are Rack parameters, so they have undo, MIDI mapping and presets.

## The air

Pressures are in kPa. The hand pushes at up to 1.3 kPa times STROKE. A one-way
valve lets air into the reservoir while the hand's pressure is the higher, and
springs press on the reservoir, so its pressure rises with the air in it. Each
sounding reed lets air out in proportion to the square root of the pressure.

Nothing sets how deep the swell is. It follows from the size of the RESERVOIR
(0.15 to 6 litres) and from how many valves are open. Measured at 0.35 strokes a
second, STROKE 75%:

| Reservoir | 1 valve | 3 valves | 13 valves |
|---|---|---|---|
| smallest | falls to 0 between strokes | falls to 0 | falls to 0 |
| middle (0.95 l) | 0.61 to 0.89 kPa | 0.30 to 0.84 | 0 to 0.64 |
| largest | 0.72 to 0.81 | 0.61 to 0.72 | 0.21 to 0.50 |

The internal pump pushes for 55% of its cycle and draws air for the rest. Each
stroke differs by up to 10% in length and force (menu: Uneven strokes).

A cable at PUMP that stays high keeps pushing after a real pump would be empty.
That is a deliberate departure, so a held gate gives a held sound.

## The reeds

From J. P. Cottingham and colleagues' measurements of harmonium-type reeds
([The motion of air-driven free reeds](https://www.cs.bu.edu/fac/snyder/TablatureWeb/BERLIN1.PDF),
[Variation of frequency with blowing pressure](https://www.cs.bu.edu/fac/snyder/TablatureWeb/BERLIN2.PDF)):

- a reed starts at about 0.2 kPa, and normal playing pressure is about 0.8 kPa;
- above that its swing is large and nearly constant;
- the tongue moves almost as a sine, and the sound pressure is closer to a pulse,
  because the tongue uncovers its slot twice in each cycle;
- the pitch falls about linearly as pressure rises over the playing range;
- the start of a note also contains the tongue's second mode, 6.27 times higher.

The engine computes the open area of the slot through one cycle, for seventeen
sizes of swing, and the sound is the rate of change of the flow. So a reed just
starting is close to a sine and gains harmonics as its swing grows. The slot is
only so wide, and the flow stops growing once the tongue is clear of it. Without
that limit the spectrum was dull (centroid 420 Hz on a 220 Hz note, 770 with it).

A reed that is moving keeps going below the pressure that started it, and every
reed has its own threshold, so when the pumping stops they fall silent one after
another. Pitch falls 25 cents per kPa. That is gentler than the C3 reed Cottingham
plotted, and it makes a stroke at the default settings move the pitch by about
13 cents.

**Estimates, not measurements:** the air a reed uses, the reservoir and pump
volumes, how fast a reed starts (about 50 ms at normal pressure on A3), the spread
between reeds, and the box's three resonances (430, 1150 and 2700 Hz).

## Taps

Players tap the front board for a rhythm over the drone. TAP (polyphonic) does it
by trigger, with VEL for how hard and WHERE for the place, 0 V the middle and 10 V
a corner. A click on the front board taps it at that spot. One tap does two
things, and the menu slider "A tap is" sets the balance between them:

- **The wood.** The board is a thin plank with twelve bending modes, its
  frequencies worked out for 32 x 22 cm of 6 mm teak (155 Hz to 2.9 kHz). A tap
  rings each by the mode's own shape at the spot it lands on, so the middle is low
  and the edge is bright. A harder tap is shorter and so brighter. Less air in the
  box stiffens the lowest mode by up to 18%.
- **The air.** The board squeezes the air behind it, by up to 0.9 kPa in the
  middle and less toward the edge, there in 4 ms and gone in about 100. Every open
  reed gets louder and a little flatter with it. With no air in the box or no
  valve open, this half does nothing.

The board's losses, the finger's contact time and the size of the squeeze are
ESTIMATES. The knock is added after the lid, since the board faces the room.

The TAP out carries the knock alone, in mono. While it is patched the knock is left
out of LEFT and RIGHT. The squeeze a tap gives the air stays there, since it is heard
in the reeds; the menu slider sets how much of each a tap has. This output was the air
pressure until the user replaced it.

## Checks

`tools/shruti-proto.cpp`: threshold, pitch and brightness against pressure, the
table above, reeds stopping one at a time, folding, no clicks with every control
thrown about, no aliasing above -140 dB at the highest note.
`tools/shruti-harness.cpp`: every valve by switch, gate, trigger and note, three
registers, the pump four ways, saving, levels (1.3 V rms as it opens, under 10 V
with everything open and blown hard), release, taps, random voltages, sample rates. 0.29% of an
M4 core as it opens, 1.1% with all 52 reeds.

## Other bellows instruments

Each is a module of its own, on `src/free-reed.hpp`. The user settled the list on
2026-12-22: **Harmonium** ([harmonium-design.md](harmonium-design.md)), then **Squeezebox**.
The rest were judged not essential. What each would need:

| Instrument | Same as the shruti box | New |
|---|---|---|
| Indian harmonium | reeds, pump, reservoir | 3 octaves of keys, 2 or 3 reed banks, drone stops, octave coupler, tremolo |
| Reed organ | reeds | foot pedals, suction, a steady reservoir, stops and a swell |
| Concertina | reeds | no reservoir, so pressure follows the hand; a chamber per reed |
| Accordion | reeds | the same, plus detuned reed pairs (musette) and register switches |
| Bandoneon | reeds | the same, with octave pairs and a hard, fast attack |
| Diatonic button accordion | reeds | a different note on push and draw |
| Regal | pump, reservoir | beating reeds in short pipes |
| Portative organ | pump, reservoir | flue pipes (Diapason has them) whose pitch rises with pressure |
| Uilleann or small pipes | pump, reservoir (the bag) | reeds driving a bore, drones and a chanter |
