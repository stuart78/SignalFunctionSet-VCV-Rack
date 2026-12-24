# Shiver

A waterphone (26HP, hidden). The user asked for "a waterphone", with control of the
arrangement of the rods, the water level, the orientation of the instrument, and
strikes with a mallet or a bow. Built 2026-12-23. Not yet listened to.

The user chose the name (2026-12-23), for the instrument's use in horror soundtracks.
It was built as Ocean Harp, another name for a waterphone. "Waterphone" was a
registered trademark of Richard Waters (registered 1973, shown as expired 2004), and
his successor still sells instruments under it, so it is used only to describe this one.

## The instrument

Richard Waters' US patent 3,896,696 (1975) describes a hollow steel body with a
thin, flexible floor, a top that narrows to an open neck, metal rods of graded
lengths fixed round the rim, and a little water lying on the floor. It is struck,
or bowed at different points along a rod for different harmonics. It gives no
dimensions. Makers' and sellers' pages add these:

- pans of 7, 12, 14 and 16 inches; bronze or brass rods
- 20 to 200 ml of water, or six ounces, or a litre for a 35 cm one
- more water lowers the sound, and moving it bends the sound
- a bow near the foot of a rod sounds high, near the middle lower, near the tip the
  bass, which on the longest rods is below hearing

No measurements of one were found. Rod diameter (3.2 mm), floor thickness, losses,
how firmly the rim joins rods to pan, and what each radiates are ESTIMATES.

## The model (`src/shiver-engine.hpp`)

**Rods** are bars fixed at one end, eight modes each, at 1, 6.27, 17.5, 34.4... The
note of a rod is its SECOND partial: the first is 32 semitones lower and the pan
hardly radiates it. Tuning, V/OCT and the readout all mean the second partial.

**The pan's floor** is a clamped circular plate: the 32 lowest modes, then eight
more pairs up to about 4 kHz when dry. Stopping at 32 left a hard edge at 1.4 kHz.

**They push on each other through the rim**, both ways, so a rod whose partial lies
near one of the pan's is moved off its own frequency, and that is the bend. BEND is
how much comes back from pan to rods. It never reaches nothing: with no way back the
pan keeps all a rod gives it, and a rod on one of the pan's notes was 30 dB louder
than its neighbour. The level is evened out across the knob as well. The rim's
stretch is stored as a square, (rod + pan)², which cannot go negative. The first
version left out the pan's own share of it and ran away when the joint was firm.
The modes above a rod's partial pull it down by about 27 cents at the default, so
the rods are tuned up by the same amount, as a maker tunes them in place.

**Water** is added mass on each mode where that mode moves, d / (1 + kd) deep. The
surface is a plane that swings like a pendulum toward level, at the first sloshing
frequency of a round tank (0.2 to 0.9 Hz in the 12 inch pan), and enough height is
found every 64 samples to contain all of it. A tilt moves the pan's modes by up to
about 400 cents.

**The bow** is friction that falls with speed, applied at a point on the rod. Which
partial it sounds comes from where that point is. Left to itself it often chose the
fourth or sixth at the middle, so the force is lowpassed a little above the partial
wanted there (`sounding()`), which stands in for the give of the hair; pressure
raises the limit, and the sound gets rougher. A bow also grips harder until the rod
moves (`GRIP`): without that a light one needed 0.3 to 1 s to be heard, and from a
sequencer's gates it seemed not to work at all. **Mallets** are a raised-cosine push
of 1.8 ms (felt) to 0.13 ms (steel). A little of both goes straight down the rod to
the pan, or attacks are too clean.

## Measured (`tools/shiver-proto.cpp`, 12 inch, defaults)

- struck rods within 9 dB of each other, notes within 62 cents of their own
- a bow at the middle sounds the second partial on 22 of 24 rods, at the tip the
  first on all 24, half way up within 0.35 s
- a struck note moves over 22 cents on average with BEND at half (70 at most), 30
  at full, and 7 at zero

Bowed loudness differs by up to 20 dB from rod to rod, because the pan answers some
frequencies far more than others.

Partials the sample rate cannot carry are left out, with room for the stiffness the
joint adds. Rack runs as low as 11025 Hz, and the 7 inch pan blew up there and at
22050 Hz before that. The limiter hid it, so the harness also runs the bare engine at
every rate.

## Arrangement and what CV can do

Rods are numbered by pitch and keep their sound when the arrangement changes.
ORDER only says where each stands: Graded, Two runs (low at the front, rising both
ways to the back), Three runs, Low by high, Scattered. V/OCT picks a rod by pitch.
AROUND goes round the rim from there, or from the front with V/OCT unpatched, so a
ramp into AROUND with triggers at STRIKE, or a gate at BOW, plays the arrangement.
The order is also heard in the stereo image, in which rods a soft mallet touches
either side, and in which rods stand over the water.

TUNING: By length (each rod is cut the same amount shorter, 3.3 octaves, close to
what makers describe), Scale, Overtones, Clusters (fours, a few hertz apart).

TILT X and TILT Y are the orientation and SWAY is a hand that never stays still.
WATER X and WATER Y give out where the water is, which lags and overshoots the tilt.

## The drawing

Solid and turnable, Wheel's style (`src/solid-view.hpp`). The pan is solid steel. It
was smoked glass at first so that the water could be seen, but the user found that the
layers could not be told apart, so the water is on the strip instead. Click a rod to strike it at that
height; click the pan to tap it, drag it to tilt.

The bow is a real one: a stick that bends toward the hair, a frog and a head. It and the
mallets lie outside the ring of rods, beyond a plane with every rod on its other side,
so each is painted before all the rods or after all of them (`before()`), never sorted
among them by distance.

Under it is a **strip**: the rim cut at the front and laid out flat, in AROUND's
order, with height on the strip as height on the rod. The water stands behind the
rods at the height it has against the wall there (on a curve, so that a
few millimetres show and a steep slope still fits), so its level, its slope and its
swing are all seen. The waves on it are drawn, not heard: they are a wave equation
round the rim, stirred as the sheet tips and by the floor's vibration. The sound uses
the flat sheet. Dragging along it bows each rod
in turn without striking any, or strikes every rod passed when STRIKE is chosen over
it. The user asked for it (2026-12-23): in the drawing alone a bow always began with a
strike, and a miss turned the view. The rods stand in from the strip's ends, and
a press out there, or a little beyond the strip, sounds nothing until it reaches one: a
bow is drawn on from outside and off again. A miss above the strip does nothing. The knob for
bow pressure is labelled PRESS, since the gate at the foot is BOW.

## Not done

- the note of the water itself splashing
- turning the whole instrument round while a mallet stays still
- a rod has one plane of vibration; a real one has two, slightly apart
