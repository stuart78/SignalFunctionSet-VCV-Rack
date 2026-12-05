# Stray: a stereo delay that reads from more than one place

16HP, built 2026-12-03, unhidden for the release after 2.27.2, in `src/stray.cpp`. Harness: `tools/stray-harness.cpp` (`render DIR` writes listening WAVs).

## The request

A stereo delay whose buffer is several times longer than the set delay, and which crossfades between different points in that buffer instead of always reading from one fixed point, so the delay becomes less predictable.

## How it works

The buffer is SPAN times the delay time. Each side normally reads at the set delay. At every opportunity (EVERY, one repeat by default) there is a CHANCE that a side reads from another point instead. It changes over with a crossfade (FADE). At CHANCE 0 the module is an ordinary stereo delay.

- **TIME** is 20 ms to 5 s, or a ratio of the pulse (1/8 to 8, with 3/8 and 5/8) with CLOCK patched. The CV is 1 V per octave and a higher voltage is a shorter delay.
- **POINTS** sets where it can read from: whole repeats (default), halves, thirds, quarters, eighths, or anywhere. On a grid, material that was in time stays in time wherever it is read from.
- **STEREO** is the chance that the right side makes its own choice. At 0 both sides read from the same point.
- **FREEZE** stops recording and loops whole repeats of what is there, while the choosing carries on.
- **JUMP** moves to another point at once, whatever CHANCE is.
- Holding the mouse on the screen holds that side (the top half is L) at the point under it.
- **MOVE** sends a trigger when a side changes point, and **POINT** is the point as 0 to 10 V across the buffer. Both have two channels, L and R.

The menu sets what happens when it does not move to another point (go back to the set delay, or stay where it is), where the feedback comes from, whether a time change crossfades or glides like tape, and whether feedback goes to the other side.

## Decisions that came from measuring

**A scheduled crossfade ends on the opportunity.** The next point is chosen FADE before the boundary and the fade finishes on it, so a note on the beat is heard whole from the new point. A fade that started on the beat would cover the attack. MOVE fires on the boundary, and the harness finds it there to the sample.

**The level through a fade depends on how alike the two points are.** Feedback fills the buffer with copies of the same sound. Between two copies an equal-power fade is 3 dB too loud in the middle, and between unrelated sounds a linear fade is 3 dB too quiet. The weights are linear, the sum is divided by `sqrt(Σw² + ρ(1 − Σw²))`, and ρ is the correlation between the two points, measured over 64 places in the fade as it starts. The middle of a fade measures 0.00 dB for a repeating tone, −0.19 dB for noise and −0.03 dB for copies of one noise loop.

**One read point does not hear every note.** A pluck into silence is heard only if some head passes over it. At the default settings 19% of single plucks are never echoed on either side, and 31% on a given side, because a head somewhere else in the buffer misses them and the feedback never gets them. With a continuous part this is not noticeable, and with sparse notes it is. The menu's "Feedback comes from: the set delay" gives the feedback its own pair of heads at the set delay, so every note keeps repeating in the buffer and the harness finds none lost. The default is the point being read, because then what is heard is also what is written again.

**It never reads from before the recording began.** Points further back than what has been recorded are left out of the choice, or the first seconds would be full of gaps.

**A steady clock does not bend the pitch.** A measured pulse wanders by a sample, which is sixteen samples at sixteen repeats back. Heads read on whole samples and ignore an error under 0.2 ms. A small error beyond that is taken up at 0.05% (under a cent), and a larger one crossfades over 30 ms.

**FREEZE loops without a click.** It writes the sample from one loop ago instead of the input, crossfading between the two over 10 ms as it starts, so the loop's join is part of the recording and every later pass is a copy. After a minute the loop is bit-identical. The screen marks the point where the loop starts over with a thin line and a diamond, and it scrolls with the waveform. When FREEZE goes off, recording carries on from wherever the loop had got to: the new sound (and the feedback) is faded in over 10 ms at NOW, straight after the loop's last sample, and the loop stays in the buffer behind it until it is more than SPAN delays old. A patch loaded with FREEZE on records one delay first, since the buffer is not saved.

Feedback at 100% keeps the wet signal under 12 V: a soft clip in the loop and another on the wet signal. Cost is 0.15 to 0.25% of an M4 core.

## Open

- The name, and the defaults (CHANCE 50%, SPAN 4, STEREO 50%), have not been judged by ear yet.
- TONE is in the feedback only, so the first echo is always as bright as the input.
