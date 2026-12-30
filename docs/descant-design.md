# Descant: counterpoint from one sequence

Status, 2026-12-22: the module is built (`src/descant.cpp`, 32HP, code-drawn panel). The generator is `src/descant-engine.hpp`, free of Rack. The user has listened to the generator's renders and said the lines sound good; those were made with continuous controls, before the named settings below. Released in 2.29.0.

## What was decided

- **One source sequence.** It is drawn on the screen in Incquencer's sequence editor (length, notes, note lengths, velocity), or recorded into that editor from V/OCT, GATE and VEL inputs.
- **Three generated voices**, each with its own V/OCT, GATE and VEL outputs.
- **EOC** (2026-12-30, issue #25): a 1 ms trigger each time the sequence starts again, a BAR that brings it back to the start included, and not on the first step after a RESET. The voices loop with the sequence, so it is one trigger and not one per line.
- **Three controls, moved by the user**: RHYTHM, INDEPENDENCE and TENSION, each with a CV.
- **ROOT and SCALE inputs.** The key is given, never guessed from the notes.
- **CLOCK and BAR inputs.**
- **Named settings instead of continuous knobs**, because it was hard to say where a knob was. The name of each setting is on the screen above its knob.
- **NEW**, a button and a gate input: the same rules, with new random draws.
- **New lines come in at the next bar or the next repeat of the phrase**, chosen on the screen, and the screen shows that they are coming.
- **Imitation is set per voice.**

## The generator

The whole loop is known in advance. Each voice is the cheapest path through every pitch it could play at each of its notes, over the closed loop, looking at three notes at a time so that a dissonance can be judged by how it is approached and how it is left. The voices are written outside in: 1 above the source, 2 the bass, 3 between them. Each one hears the source and the voices before it, so changing voice 1 can change 2 and 3.

One chord of the scale is worked out for every half bar, from the source alone. The voices lean towards its notes on strong beats. This is an estimate of the harmony inside the given key.

| Setting | RHYTHM | INDEPENDENCE | TENSION |
|---|---|---|---|
| 1 | as written: the source's own rhythm | follows: moves the same way as the source | consonant: no dissonance |
| 2 | 2 against 1 | loosely: moves the opposite way in about 45% of moves | in passing: dissonance between the beats |
| 3 | 4 against 1: one voice runs at a time | against: moves the opposite way | on some beats: about 28% of them |
| 4 | tied over: notes tied over the beat | its own way: a shape of its own | on most beats: about 81% of them |
| 5 | mixed: runs, ties, uneven figures and breaths | | |

- **One voice runs at a time.** Where an earlier voice is busy, a later one stays slower. Without this all three became busy together.
- **Figures repeat.** Rhythm is drawn by position in the bar, so a figure comes back in every bar. The last bar draws its own.
- **Lines depend only on the settings and the seeds**, not on what was played before. Setting a control back brings the old lines back exactly.
- **One seed per beat.** A new seed on one beat changes about 7% of the music, against 54% for all of them. The menu's "NEW rewrites" uses this: every beat, half of them or a quarter.
- **Imitation** is a mode per voice: the source again, later and transposed, or upside down. Every delay and transposition is tried and the best one kept, and notes that still clash are moved. About 78% of the notes stay as they were.

## Measured (`tools/descant-proto.cpp`, three tunes)

- With every control at its first setting there are no dissonances and no parallel fifths or octaves in 2196 notes.
- RHYTHM, on the slow tune: at "4 against 1" a voice runs on 78% of beats, at "2 against 1" on none. At "tied over" a voice is tied over 94% of half bars.
- Moving against the source: 15% of moves at "follows", 88% at "against".
- Dissonant notes on the beat: 0%, 9%, 28% and 81% over TENSION's four settings. Fewer than 1% of dissonances are not left by step.
- Writing all three voices takes about 4 ms for four bars and 18 ms for eight chromatic bars.

## Known limits

- Scales whose degrees climb past one octave (the harmonic series) must be folded first, as Incquencer does.

- A voice's range is fixed relative to the source's average pitch. Each line has an octave shift on the screen, which is applied when it is played and is not known to the generator, so shifted voices can cross.
- The scale list's short names are used on the screen, as in Incquencer.

## The module

- **Writing.** A worker thread looks at the settings every 4 ms and writes a new set of lines when anything has changed. The audio thread is given the finished set through an atomic pointer, and an old set is freed a second after it was last used.
- **Waiting.** A finished set waits for the boundary. Until then ALL LINES draws the notes that are coming as outlines over the dimmed notes that are playing, a line marked NEW shows where they come in, the box at the foot counts down ("NEW LINES IN 3 BARS"), and the NEW button's light blinks. If a control is turned back before the boundary, nothing is coming any more. With no clock running, new lines are used at once.
- **At a bar in the middle of the phrase**, a note that the new lines have under way starts there. If it is the same note that is already sounding, it carries on without a new gate.
- **NEW** is the only random part. The seeds are saved, so a patch opens with the same lines. The menu can go back to the lines before NEW, and a voice's own menu can write a new line for that voice.
- **ROOT** transposes every line at once and writes nothing again. **SCALE** moves playing notes into the new scale at once, and new lines written for that scale follow at the boundary.
- **Recording.** What comes in at V/OCT, GATE and VEL is written over the sequence at the step it is played on, and steps on which nothing is played are cleared. A note is put on the step it was played nearest to. **REC GATE** records while it is high: it starts and ends at the nearest step, and the rest of the sequence is left as it was. Kept high, it goes on recording, and what has been played is used each time the sequence comes round. **The REC button** starts at the next bar and records one pass of the sequence; pressed again it stops there and keeps what was played. A RESET or a clock that stops does not lose a recording either. If no notes came in, nothing changes and the screen says so. The sequence keeps its length. The input is passed to the SEQ outputs while recording, the recording is played from the next step, and the voices written for it come in at the next bar, even when new lines are set to wait for the phrase. The replacement can be undone. (The first version waited for the phrase to start, needed a whole pass, and threw the recording away when REC was pressed a second time, so it seemed not to work.)
- **CLOCK** is one pulse a sixteenth. **BAR** lines the sequence up with the bar, and two bars of the same length in a row set the time signature. A sequence that is not a whole number of bars long is left to run against the bar.
- **SCALE starts on Major**, not at the bottom of the list, for the reason Canon does: the lines are written in degrees of a scale.
- The sequence type, the scale folding, the clipboard and the undo helpers were moved out of Incquencer into `src/iq-seq.hpp` and are shared, so a sequence can be copied from one module and pasted into the other.

`tools/descant-harness.cpp` checks playback, the changeover at a phrase and at a bar, NEW, the CVs, ROOT and SCALE, BAR early and late, recording played up to 37% of a step off the clock, 600 REC gates of different starts, lengths and timing, saving, the editor, the worker thread and cost (0.15% of an M4 core).

## Open

- Whether the lines should also change by themselves over time, and a lock for that.
- The name.
