# Stagger design

Built 2026-12-27, no longer hidden from 2026-12-30, as `src/stagger.cpp`, checked by `tools/stagger-harness.cpp`. **The first section describes the module as it is.** The rest is the proposal it started from; its measurements still apply, its list of controls does not.

## As built

**What was chosen by ear.** Of the prototype's six clips the user chose the fifth, `05-odd-even-feedback` (0:36 in the joined file): TIME 250 ms, even harmonics half as long again, feedback 60%, all sixteen harmonics at their own levels, mono. Odd harmonics repeat every 250 ms and even ones every 375 ms, two against three, and the fundamental and the octave are the loudest of each group. A new module is set up this way: 125 ms steps, 2 steps for every harmonic, ODD/EVEN +1, FEEDBACK 60%, BRIGHT 0, SPREAD 0, MIX 70% (dry at half the level of the echoes). On one note the module's echoes match the prototype's to 97 dB.

**Loops are left as they fall.** A repeat adds to a held note or cancels it, depending on the loop's length against the harmonic's cycle: -4 to +8 dB at 60% feedback over 2 ms of loop time. This was to be removed, and is not, because it is part of the chosen sound. The menu's **Steady level** moves every loop to a quarter cycle past a whole number of cycles (within 0.1 dB across the same range), which needs V/OCT to match the note.

**Time is in steps.** Every harmonic has 1 to 16 whole steps, so different harmonics form polyrhythms. TIME is the length of a step: 12.5 ms to 1.25 s, or with CLOCK patched one of seventeen ratios from x16 to /16, x1 in the middle. A volt on TIME is one ratio shorter with a clock and an octave shorter without one. TILT adds up to 12 steps toward one end, ODD/EVEN up to 8 to the even or the odd harmonics. A time over 5 s is halved until it fits.

**Choosing harmonics.** SELECT has sixteen sets and Custom, SHIFT moves the set and wraps it round, both with CV at 1 V a step. The numbers under the bars switch harmonics on and off and turn SELECT to Custom. A harmonic that is off takes in nothing new and finishes its echoes. NEW chooses 3 to 7 harmonics, those that are loud in the input more often, with a time and a feedback for each; the menu goes back to what was there before.

**Feedback** is the knob times each harmonic's own amount. A poly cable into the CV sets each harmonic, channel 1 for the first. The menu can make feedback set how long every harmonic lasts instead of the level of each repeat. A limiter in each loop turns it down above 5 V over 10 ms; reacting at once it bent the wave and was heard as clicks when TIME moved (-40 dB, now -51).

**The filter's delay is removed when a band is written**, not when it is read as in the prototype: the band goes into its line `2 / (pi * WIDTH * f0)` seconds back. A new note therefore does not move the echoes already in the lines.

**The screen** has a column for each harmonic and four tabs: TIME, FEEDBACK and LEVEL are drawn across to edit, LISTEN plays one harmonic by itself while the mouse is down. The orange line in a bar is how loud that harmonic's echoes are, the blue line under a number how loud the harmonic is in the input. The foot gives the time, the feedback and the seconds to 40 dB down for the harmonic under the mouse.

**Cost:** 0.3% of an M4 core.

**Not built:** pitch detection (V/OCT and TUNE only), CURVE, a tape glide when times change, and a path for everything above the sixteenth harmonic.

---

# The proposal

A stereo delay that gives each harmonic of a note its own delay time. "Stagger" is a working name. Prototype: `tools/stagger-proto.cpp` (free of Rack, prints the measurements below and renders listening WAVs).

## The request

An effect that applies different delays to different parts of the harmonic spectrum, building on Band (2026-12-27).

## Why it should exist

Spectral delays already exist in the Library: Frequency Domain's Delayed Reaction, and one inside TJB Audio's Grond. A spectral delay normally splits the sound at fixed frequencies, so the third harmonic of a low note and the third harmonic of a high note fall in different bands and get different delays.

Stagger splits by harmonic number. Harmonic 3 gets harmonic 3's delay on every note, so a melody keeps the same echo pattern as it moves. A single note comes back as its own harmonics, one after another.

In this plugin:

- **Band** isolates four harmonics and has no delay. Its POLY output into four delays is the patch version of this module, and the quickest way to test the idea.
- **Brigade** moves sound up through fixed bands.
- **Stray** changes where one full-range delay reads from.

## The model

Sixteen bandpass filters, each at `n · f0`. Each is followed by its own delay line and feedback loop. The delayed bands are summed, and MIX blends the sum with the dry input.

    in ──► bandpass at n·f0 ──► (+) ──► delay T(n) ──► pan ──► sum
                                 ▲          │
                                 └─ FEEDBACK┘

`T(n) = TIME · (1 + |TILT| · c(n) + ODD/EVEN if n is even)`

With `p = (n − 1) / 15`, `c(n) = p^CURVE` when TILT is positive and `(1 − p)^CURVE` when it is negative.

## Controls

| Control | Range | What it does |
|---|---|---|
| **TIME** | 20 ms to 2 s, or a ratio of CLOCK | The shortest delay |
| **TILT** | −3 to +3 | Positive: high harmonics arrive later. Negative: low harmonics arrive later. 0: all together |
| **CURVE** | 0.25 to 4 | Whether the times bunch up near the first harmonic or the last |
| **ODD/EVEN** | 0 to 1 | Extra delay on the even harmonics, as a fraction of TIME |
| **GRID** | off, or a division of TIME | Rounds every harmonic's time to the grid, so they arrive in rhythm |
| **FEEDBACK** | 0 to 100% | Level of each repeat |
| **WIDTH** | 0.05 to 1 × f0 | Bandwidth of every filter |
| **PAN** | 0 to 100% | Odd harmonics left, even harmonics right |
| **MIX** | 0 to 100% | Dry to wet |
| **TUNE** | as Band | Fundamental when nothing else sets it |

Every control except GRID and TUNE has a CV input.

**Inputs:** L, R (L is copied to R when R is unpatched), V/OCT, CLOCK.
**Outputs:** L, R, POLY (16 channels, one harmonic each, summed to mono).

No harmonic has its own knob. Single harmonics are edited on the screen, as an offset from the curve.

Times are limited to 5 s after TILT and ODD/EVEN. That is 31 MB of delay memory in stereo at 48 kHz.

## The screen

Band's harmonic axis, 1 to 16 from left to right, with delay time as the height. Each harmonic is a bar with its current level shown as brightness, so a note can be seen arriving. Horizontal lines mark the grid. Dragging a bar offsets that harmonic, and double-clicking clears the offset. f0 is shown at the bottom left, with AUTO when it is detected.

## Decisions that came from measuring

**The filter comes before the delay.** One shared delay line read by sixteen filters would need a sixteenth of the memory. But the filters move when the pitch changes, and then an old echo no longer fits them. After a change from 110 to 147 Hz, the old note's third repeat drops 12 dB with the delay first, and its fundamental drops 24 dB. With the filter first it does not change.

**Every harmonic is late by the same amount.** WIDTH is a fraction of f0, so all the filters have the same bandwidth in Hz. The delay a filter adds at its centre is `stages / (π · WIDTH · f0)`, which does not depend on n. At 110 Hz, WIDTH 0.15 and 4-pole, that is 38.6 ms, and all the harmonics tested reach half level within 0.4 ms of each other. The times on the screen are therefore the real differences between harmonics.

**That lateness is subtracted from the first echo.** Uncompensated, the middle of a 120 ms note's echo is 36 ms late at 110 Hz and 66 ms late at 55 Hz, which is audible against a clock. The first read is made earlier by the formula above. The error falls to 2.5 ms at 110 Hz and under 1 ms from 220 Hz up. At 55 Hz the echo is 11 ms early. Later repeats use the full time. If T(n) is shorter than the lateness, that echo stays late.

**4-pole filters, WIDTH 0.15.** The next harmonic is 43 dB down in 4-pole and 22 dB down in 2-pole. With all times equal, the sixteen bands add back up to within 0.2 dB of the original harmonics.

**A wide WIDTH does not restore the full sound.** At WIDTH 1 in 4-pole, neighbouring bands partly cancel and harmonics drop by up to 6 dB. Noise and sharp attacks reach the output through MIX. WIDTH trades separation for speed: a band reaches half level in 32 ms at 0.15, 10 ms at 0.5 and 5 ms at 1.

**V/OCT is better than detection.** The detector needs 32 to 96 ms after a note change (mean 52 to 76, depending on the interval). Until then the filters are on the old note's harmonics and the new note's attack is lost. V/OCT overrides detection when patched, as on Helix. In AUTO, the plan is to delay the input to the filters by about 90 ms and subtract that from T(n) as well. This has not been prototyped.

**Sixteen harmonics.** They contain 96.3% of a saw's power. Four contain 86.5% and eight 92.9%. Sixteen is also the channel limit of a poly cable.

**Cost is small.** 32 filters and delay lines cost about 0.5% of a core in the prototype, on a cloud machine and without modulation. It needs measuring again in Rack.

## Feedback

Each harmonic repeats at its own time by default, so the harmonics drift further apart with every repeat. A menu item sets every loop to TIME instead, and then the first pattern repeats unchanged.

With separate loops, equal feedback does not give equal decay. At 60%, TIME 250 ms and TILT +3, after 4 s the first harmonic has repeated 16 times and is 71 dB down. The sixteenth has repeated 4 times and is 18 dB down, so high harmonics last longest. A menu item, "Same decay time", sets each loop's gain from its own length.

## Time changes

A menu item sets whether a time change crossfades (default) or glides like tape, as on Stray. In a glide each harmonic moves by a different amount, so each bends to a different pitch and the note becomes inharmonic while TILT moves. With GRID on, a harmonic crossfades when it reaches the next grid line.

## What can be reused

- `src/pitchtrack.hpp`: the detector taken from Band, already shared by Helix and Spool.
- `sfs::SVF` in `src/waveguide.hpp`. Its `bandpass()` must be multiplied by 1/Q for 0 dB at the centre. Band's biquads should not be copied, because these filters move with V/OCT.
- Band's harmonic axis and spectrum, for the screen.
- Stray's clock ratios and crossfaded reads.

## Limits

- One fundamental at a time. A chord gives the filters no single f0. Polyphony would need a bank per voice, and at 5 s each stereo voice adds 31 MB.
- Inharmonic sounds (bells, drums) mostly fall between the filters.
- Above about 1.4 kHz, the top harmonics pass the filters' upper limit. Those bands fade out.

## Order of work

1. Listen to the prototype's WAVs, and to Band's POLY output into four delays. Stop here if the pattern is not musical.
2. Module with TIME, TILT, CURVE, ODD/EVEN, FEEDBACK, WIDTH and MIX, V/OCT only. Hidden.
3. `tools/stagger-harness.cpp`, repeating the measurements above on the module.
4. CLOCK and GRID, then AUTO, then the screen's editing.
5. Panel, manual and launch checklist.

## Open

- The name. It has not been checked against the Library.
- Whether the high harmonics are loud enough to be heard as separate notes. In a saw the sixteenth is 24 dB below the first. A LEVEL TILT control may be needed.
- Whether a seventeenth path, for everything above the sixteenth harmonic, should follow the last band's time.
- Whether separate loops or a common loop is the better default.
- Defaults. None of this has been judged by ear.
