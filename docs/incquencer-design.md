# Incquencer

A set of short sequences and up to eight channels that each move through it at their own pace, after the way Terry Riley's *In C* is performed. Built 2026-12-04, shipped in 2.28.0. Slug `Incquencer`, 34HP, `src/incquencer.cpp`.

The 53 patterns of *In C* are Riley's and under copyright. The module ships sixteen of our own and holds up to 64, which is enough for someone to enter the score by hand.

## The set

- 1 to 64 sequences, numbered in order. Each is 1 to 8 bars, in steps of a sixteenth, up to 160 steps in 5/4.
- A sequence is one line: a note starts on a step, with a pitch, a length in steps and a velocity. Putting a note down shortens the one it lands in and replaces the ones it covers.
- Pitches are stored as semitones from the root and put on the scale as they play, so changing SCALE changes nothing that was written. The screen draws each note where it will sound, with one row per degree of the scale.
- Lengths move in bars by default. The menu also allows beats and steps, which is what gives *In C* its shifting downbeats.

## Channels

Each of the eight channels is switched on or off by its number, on the ARRANGEMENT or the CHANNELS tab. There was a knob for how many played, until 2026-12-11, which could only add and remove them from the end. A channel that is off has no place in the set, and comes back in at the next bar line, on the sequence of the channel furthest back. Right-click its number to mute it instead: it is silent and keeps moving. The MUTE jack does the same. The cables carry as many channels as the highest one that is on.

Channel 1 is the lead. With it switched off there is no lead, and the rest carry on.

## Moving through it

A channel repeats its sequence and decides whether to move on only at the end of a pass. In order, the decision reads:

1. Was it sent to a particular sequence (right-click on the arrangement)? It goes there.
2. Is GATHER on? It moves on if it is behind the front, and stays if it is not.
3. Is it on the last sequence? What happens is the menu's "At the last sequence".
4. Has it finished its stay, or been told to move by NEXT or by its relation? Is it SPREAD or more behind the front? Then it is ready to move, subject to step 5.
5. Does its relation, or the lead, keep it back? Would it be more than SPREAD ahead of the channel furthest back? Then it waits, and the arrangement draws a white bar at the end of its cell.

**Each sequence says how many times it is played** (PLAY N TIMES in the SEQUENCE header, 1-64). A sequence nobody has set plays as many times as make 8 bars, so eight times for a 1-bar sequence and twice for a 4-bar one, which is what the old global STAY knob did at its default. The count is a number of passes rather than a time, because a pattern is written to be heard a certain number of times.

**FOLLOW** is bipolar. At its centre a channel plays a sequence exactly that many times. To the left it moves on early and to the right it stays longer, by an amount drawn for each stay between the count itself and the knob's limit, which is a quarter of the count at one end and 4 times at the other. The tooltip gives the limit ("up to 2.0x the times a sequence says"), and the screen shows the result for each channel as `3/11`: the third repeat of eleven. Until 2026-12-11 there were two knobs, FOLLOW for the chance of keeping to the count and VARY for how far a channel strayed either way. Neither said in which direction, and what VARY did could not be seen. A new module is at +50%, since at the centre all channels move together.

A channel at x2 makes twice as many passes and x1/2 half as many, so a count lasts the same time at every SPEED. **REST** is the chance that a channel sits out a pass.

**SPREAD** is the most sequences between the front and the back. At 0 everyone is on the lead's sequence.

## Relations

Each channel can be tied to a **lower-numbered** channel. That restriction means channels can never wait for each other in a circle, and that settling them in number order settles everything in one go.

| On the screen | Rule |
|---|---|
| IN ITS OWN TIME | Moves on when its count is done |
| STAYS BEHIND | Stays at least BY sequences behind. 0 means it never passes the other |
| STAYS AHEAD OF | Moves on until it is BY ahead, then in its own time |
| MOVES AFTER | Moves on BY passes after the other does |
| MOVES WITH | Is always on the other's sequence |
| KEEPS APART FROM | Keeps at least BY sequences away |
| COPIES | A canon: plays what the other played BY beats ago, at its own octave |

Each channel also has REPEATS (its own multiple of every count), SPEED (x1/4, x1/2, x1, x2), OCTAVE and GATE (a trigger of 1 to 10 ms, or a share of each note's own length; 100% by default, which goes low 1 ms before the next note). The context menu sets one gate length for every channel.

### Who counts for SPREAD

A channel kept back by its own relation is left out of the count of who is furthest back. Otherwise one channel set to stay five behind would stop everyone at SPREAD 3. The channel that is furthest back is either free to move, in which case SPREAD makes it move at the end of every pass, or is not counted. That is why no combination of settings can leave everyone waiting. The harness runs 3000 random ensembles and requires every channel to keep moving.

### CANON

A canon channel has no position of its own. Every half step of the clock, each channel writes what it played into a history of 256 entries, and the canon channel reads the entry from BY beats ago. It repeats the other's rests, speed and moves exactly, and a canon of a canon works. Positions are stored with their lap included: without that, a channel tied to a canon channel stopped after the first time round.

## The lead

Channel 1 is the lead and has four switches:

- **No channel passes it** (on): no channel goes past the lead's sequence, except one set to be AHEAD of the lead.
- **Ignores SPREAD** (off): the lead is not held back by the channel furthest back.
- **Never rests** (on).
- **Moves only on NEXT** (off): the lead moves only when NEXT is pressed, so the whole ensemble can be conducted by hand.

NEXT is polyphonic: cable channel N moves channel N. The button and a mono cable move the lead. While GATHER is on, NEXT moves the whole group on by one.

## The end

- **Wait for everyone, then start again together** (default). EOC fires on the step they start again.
- **Go round without waiting.** The last sequence is followed by the first, and distances are counted across laps. EOC fires when the channel furthest back finishes a lap.
- **Stay on it.** EOC fires once, when everyone has finished a stay there.
- **Wait for every channel to reach it, then each stops.** A channel that has finished there keeps playing until the last one arrives. EOC fires when the last one stops, and RESET starts again.
- **Each channel stops when it has finished it, without waiting.** The channels drop out one at a time, in the order they get there, until the last is playing alone. EOC and RESET as above.

Once the channel a BEHIND or APART channel is tied to reaches the last sequence, the rule is dropped so everyone can arrive.

## Timing

CLOCK is one pulse per sixteenth. The engine runs in half steps, so x2 has somewhere to land: one on the pulse and one half a measured period later. If a pulse arrives before its half step was due, the half step is counted but not played. A channel returning from x2 waits for the next pulse.

Every random choice is a hash of (seed, channel, pass number). "After a reset: the same choices again" keeps the seed, and a run repeats exactly.

## Outputs

V/OCT, GATE, VEL, POS and MOVE are polyphonic, with one cable channel for each channel. POS is 0 V on the first sequence and 10 V on the last. MOVE is a trigger when that channel changes sequence. EOC is mono. Gate length is set for each channel.

## Writing sequences for you

"Generate N new sequences" makes each sequence a small change to the one before (a note moves, splits, drops out or is added, or the sequence doubles or halves in length), with a fresh one about a fifth of the time. Neighbouring sequences share most of their notes, so channels a few apart sound together. It writes in the scale in force, or in major when that scale has more than nine notes.

## The screen

Three tabs.

- **ARRANGEMENT** has a row for each channel and a column for each sequence: where each channel is, how far through its stay, and which are waiting. Each column is headed by the sequence's notes in small. A new module opens here.
- **SEQUENCE** is the piano roll and velocity for one sequence, with three octaves of most scales in view (two of Chromatic). The strip above it has a cell for each sequence, with its notes in small and, under them, a line for each channel that is on it, the lead's at the top.
- **CHANNELS** has a row for each channel, which reads across as a sentence: 4, KEEPS APART FROM, CHANNEL 1, 2 SEQUENCES. Every value has an arrow at either end; it can also be dragged up and down, or clicked for a list. A cell that does nothing in that row is not drawn. The last column is what the channel is doing now. Under the rows are the lead's four switches and a line that says what the cell under the mouse does. The first version had plain boxes headed RELATION, TO, BY and PACE, with nothing to show that they could be changed and a description taking up the right half of the screen.

A click on a column of the arrangement or a cell of the strip opens that sequence, a drag goes through them, and a right-click opens the sequence's menu.

The length of the sequence, the number of times it is played and the number of sequences are sliders in the header, each with an arrow at either end for one more or one fewer. They were boxes dragged up and down, and nothing about them showed that they could be dragged.

The right end of every note in the roll is a grip, drawn as two short lines. Over it the grip lights; over the rest of the note the note is outlined, since dragging the body moves the note. While the end is dragged, the length is written beside it (`2 steps`, `3 beats`, `1 bar`). The velocity bar under a note runs the note's whole length rather than its first step.

## Incquencer Out

A 13HP expander that sits to the right and gives each channel its own row of jacks: V/OCT, GATE, VEL, POS and MOVE. It carries the same signals as the polyphonic outputs, one sample later. `src/incquencerout.cpp`, `src/incquencer-messages.hpp`.

## MIDI import

From the context menu, or by dropping files on the module. The reader is `src/midi-file.hpp`, which has no Rack in it.

After a file is chosen, a menu says what is in it and how many sequences each way of cutting it would give:

- the whole file into the sequence on screen (the first 8 bars);
- a sequence for each track;
- a sequence for each marker;
- a sequence for each bar, or for every 2, 4 or 8 bars.

With more than one track, the last three can be done from any one of them or from all of them together. The new sequences replace the set or are added to its end. Several files, or a folder, give a sequence each, in the order of the numbers in their names.

Bars are the file's own, so a score written with one pattern to the bar and a new time signature each time, as *In C* often is, comes in with every pattern at its right length.

What is changed on the way in, and reported on the screen afterwards:

- Times are rounded to the sixteenth.
- A sequence is one line, so a chord keeps its highest note. A grace note does not replace the note it leads to.
- Empty stretches, and a stretch the same as the one before it, are left out.
- Pitches are stored relative to the ROOT in force, so the file sounds as written. If SCALE is not Chromatic, notes outside it play on the nearest one that is in it, and the count is shown.

Replacing the set also sets the time signature, when the menu has it.

## Undo

Imports, the menus and edits on the screen can be undone with Rack's own undo. The module is saved before and after, so an undo also puts its knobs back to where they were then. The channels keep their places.

## Left out for now

- Recording a sequence from V/OCT and GATE.
- Courses other than straight through (backwards, or in a random order). Every relation here is a distance along one line, and would need rethinking.

## Checks

`tools/incquencer-harness.cpp` compiles the module against libRack: notes, lengths and pitches, every scale, speeds, the counts, FOLLOW, SPREAD over uneven ensembles, each relation's rule, the lead's switches, 3000 random ensembles for channels that stop moving, GATHER, each ending, entries, MUTE, RUN, RESET and the seed, the generator, mouse editing, undo, Incquencer Out, MIDI files (including 200,000 damaged ones), saving and cost (0.2% of an M4 core).
