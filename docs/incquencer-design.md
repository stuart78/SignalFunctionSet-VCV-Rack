# Incquencer

A set of short sequences and up to eight players who each move through it at their own pace, after the way Terry Riley's *In C* is performed. Built 2026-12-04, hidden. Slug `Incquencer`, 34HP, `src/incquencer.cpp`.

The 53 patterns of *In C* are Riley's and under copyright. The module ships sixteen of our own and holds up to 64, which is enough for someone to enter the score by hand.

## The set

- 1 to 64 sequences, numbered in order. Each is 1 to 8 bars, in steps of a sixteenth, up to 160 steps in 5/4.
- A sequence is one line: a note starts on a step, with a pitch, a length in steps and a velocity. Putting a note down shortens the one it lands in and replaces the ones it covers.
- Pitches are stored as semitones from the root and put on the scale as they play, so changing SCALE changes nothing that was written. The screen draws each note where it will sound, with one row per degree of the scale.
- Lengths move in bars by default. The menu also allows beats and steps, which is what gives *In C* its shifting downbeats.

## Moving through it

A player repeats its sequence and decides whether to move on only at the end of a pass. In order, the decision reads:

1. Was it sent to a particular sequence (right-click on the map)? It goes there.
2. Is GATHER on? It moves on if it is behind the front, and stays if it is not.
3. Is it on the last sequence? What happens is the menu's "At the last sequence".
4. Has it finished its stay, or been told to move by NEXT or by its relation? Is it SPREAD or more behind the front? Then it is ready to move, subject to step 5.
5. Does its relation, or the lead, keep it back? Would it be more than SPREAD ahead of the player furthest back? Then it waits, and the map draws a white bar at the end of its cell.

**STAY** is a time in bars, changed into whole passes when the decision is made, so STAY at 8 bars is eight passes of a 1-bar sequence and two of a 4-bar one. Counted in passes directly, an 8-bar sequence would last eight times as long as a 1-bar one. **VARY** multiplies each stay by a random factor, up to 4 either way. **REST** is the chance that a player sits out a pass.

**SPREAD** is the most sequences between the front and the back. At 0 everyone is on the lead's sequence.

## Relations

Each player can be tied to a **lower-numbered** player. That restriction means players can never wait for each other in a circle, and that settling them in number order settles everything in one go.

| Relation | Rule |
|---|---|
| FREE | Moves on in its own time |
| BEHIND | Stays at least BY sequences behind. 0 means it never passes the other |
| AHEAD | Moves on until it is BY ahead, then in its own time |
| FOLLOW | Moves on BY passes after the other does |
| TOGETHER | Is always on the other's sequence |
| APART | Keeps at least BY sequences away |
| CANON | Plays what the other played BY beats ago, at its own octave |

Each player also has PACE (its own multiple of STAY), SPEED (/4, /2, x1, x2) and OCT. A line of text beside each row says what the settings mean.

### Who counts for SPREAD

A player kept back by its own relation is left out of the count of who is furthest back. Otherwise one player set to stay five behind would stop everyone at SPREAD 3. The player who is furthest back is either free to move, in which case SPREAD makes it move at the end of every pass, or is not counted. That is why no combination of settings can leave everyone waiting. The harness runs 3000 random ensembles and requires every player to keep moving.

### CANON

A canon player has no position of its own. Every half step of the clock, each player writes what it played into a history of 256 entries, and the canon player reads the entry from BY beats ago. It repeats the other's rests, speed and moves exactly, and a canon of a canon works. Positions are stored with their lap included: without that, a player tied to a canon player stopped after the first time round.

## The lead

Player 1 is the lead and has four switches:

- **No one passes** (on): no player goes past the lead's sequence, except one set to be AHEAD of the lead.
- **Ignores SPREAD** (off): the lead is not held back by the player furthest back.
- **Never rests** (on).
- **Moves on NEXT** (off): the lead moves only when NEXT is pressed, so the whole ensemble can be conducted by hand.

NEXT is polyphonic: channel N moves player N. The button and a mono cable move the lead. While GATHER is on, NEXT moves the whole group on by one.

## The end

- **Wait for everyone, then start again together** (default). EOC fires on the step they start again.
- **Go round without waiting.** The last sequence is followed by the first, and distances are counted across laps. EOC fires when the player furthest back finishes a lap.
- **Stay on it.** EOC fires once, when everyone has finished a stay there.
- **Wait for everyone, then each player stops.** Players drop out one at a time, as in *In C*. EOC fires on the last one out, and RESET starts again.

Once the player a BEHIND or APART player is tied to reaches the last sequence, the rule is dropped so everyone can arrive.

## Timing

CLOCK is one pulse per sixteenth. The engine runs in half steps, so x2 has somewhere to land: one on the pulse and one half a measured period later. If a pulse arrives before its half step was due, the half step is counted but not played. A player returning from x2 waits for the next pulse.

Every random choice is a hash of (seed, player, pass number). "After a reset: the same choices again" keeps the seed, and a run repeats exactly.

## Outputs

V/OCT, GATE, VEL, POS and MOVE are polyphonic with one channel per player. POS is 0 V on the first sequence and 10 V on the last. MOVE is a trigger when that player changes sequence. EOC is mono. Gate length is a share of each note's own length, 75% by default.

## Writing sequences for you

"Generate N new sequences" makes each sequence a small change to the one before (a note moves, splits, drops out or is added, or the sequence doubles or halves in length), with a fresh one about a fifth of the time. Neighbouring sequences share most of their notes, so players a few apart sound together. It writes in the scale in force, or in major when that scale has more than nine notes.

## The screen

Three tabs. SEQUENCE is the piano roll and velocity for one sequence, with three octaves of most scales in view (two of Chromatic). PLAYERS has a row for each player and its relation. MAP has a row for each player and a column for each sequence: where everyone is, how far through their stay, and who is waiting.

SEQUENCE and PLAYERS have a strip 3.6 mm high above them, which is the map in small: a cell for each sequence, with a line in it for each player on that sequence, the lead's at the top. A click on a cell of the strip or a column of the map opens that sequence, a drag goes through them, and a right-click opens the sequence's menu. The whole map was above both tabs at first and used 40% of the screen.

## Incquencer Out

A 13HP expander that sits to the right and gives each player its own row of jacks: V/OCT, GATE, VEL, POS and MOVE. It carries the same signals as the polyphonic outputs, one sample later. `src/incquencerout.cpp`, `src/incquencer-messages.hpp`.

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

Imports, the menus and edits on the screen can be undone with Rack's own undo. The module is saved before and after, so an undo also puts its knobs back to where they were then. The players keep their places.

## Left out for now

- Recording a sequence from V/OCT and GATE.
- Courses other than straight through (backwards, or in a random order). Every relation here is a distance along one line, and would need rethinking.

## Checks

`tools/incquencer-harness.cpp` compiles the module against libRack: notes, lengths and pitches, every scale, speeds, STAY and VARY, SPREAD over uneven ensembles, each relation's rule, the lead's switches, 3000 random ensembles for players who stop moving, GATHER, each ending, entries, MUTE, RUN, RESET and the seed, the generator, mouse editing, undo, Incquencer Out, MIDI files (including 200,000 damaged ones), saving and cost (0.2% of an M4 core).
