# Churn

A cube of liquid as a source of modulation. The cube is turned, shaken and kicked, the
liquid in it is simulated, and probes measure what the liquid is doing. Built
2026-12-23, released in 2.29.0.

## What was asked for

The request (2026-12-23) was a liquid simulation for modulation only: a cube of
different liquids, agitated by shaking and rotating, with velocity, pressure and direction
measured at several probes, drawn so that it would look right in a scientific paper. After
the prototype the user chose the drawing of paths, asked for rotational inertia that can be
applied by CV, and kept three liquids: water, glycerine and jelly.

## The liquid

About 2000 particles when the cube is half full, on a grid of 10 x 10 x 10 cells (FLIP).
The particles carry the motion, and the grid works out the pressure that keeps the volume
the same. The liquid can therefore splash, break up and climb the walls.

Everything is worked out in units of the cube: its side is 1, gravity is 1, and time is in
units of sqrt(side / g). SIZE only changes how many seconds one unit is. A half-full 10 cm
cube of water swings about 2.5 times a second and a 1 km cube about once in 40 seconds.
A small cube costs more, because it needs more steps a second.

LIQUID goes along one line:

| | thickness | springiness | after a kick |
|---|---|---|---|
| water | 0.0003 | none | swings for about 15 units |
| glycerine | 0.012 | none | one soft swing, still after about 5 units |
| jelly | 0.012 | 0.5 | wobbles more than twice as fast as water swings |

The thicknesses are chosen for how they move in this grid. They are not the measured
viscosities of those liquids in a cube of a given size.

Oil on water, honey, mud and cornflour were also tried. Oil on water was close to water,
honey hardly moved, mud behaved exactly like honey at every strength of shaking, and
cornflour was between water and glycerine except when it was kicked.

## The cube

It is a rigid body. TURN X, Y and Z are torques about the axes of the room. The cube stores
angular momentum, so:

- with no torque it carries on turning until FRICTION stops it;
- a high INERTIA makes it slow to start and slow to stop;
- if INERTIA is lowered while it turns, it turns faster, and that stirs the liquid as well.

RIGHTING is a spring toward upright. With it up, a steady torque leans the cube, and an LFO
rocks it. The spring and the inertia give the cube a rocking rate of its own (0.47 Hz with
the knobs at their defaults and a 1 m cube). An LFO near that rate can tip it right over.
With RIGHTING at zero it stays wherever it is left.

The liquid does not push back on the cube, which a real one would do.

SHAKE pushes the cube to and fro at the rate the liquid itself swings at that FILL, in a
direction that wanders, so a new module moves by itself. KICK is one push of 1.2 g, in a
different direction each time. RESET puts the cube level and still and pours the liquid
again.

## The outputs

Each of the four probes has SPEED (0-10 V), PRESSURE (0-10 V, 10 V is the floor of a full
cube standing still), X, Y and Z (±5 V, along the cube's own axes) and WET (10 V while the
probe is in the liquid). LEVEL sets how large SPEED, X, Y and Z are; they are rounded off
smoothly as they near their limits. The GRID row carries the same six readings from a
fixed lattice of 4 x 4 places, 30% of the way up, as 16 channels.

A kick starts every probe moving at once, because pressure acts through the whole liquid
immediately. They differ in what they do after that. Going from 4 probes to 19 adds little
that is independent: water gives about 6 unrelated signals with 4 probes and 7 with 19.
GRID is therefore a family of related signals, as Field's outputs are.

## The drawing

Each particle is a line along its last twelve steps, darker where it is faster (lighter on
the dark panel). Dragging the cube turns it by hand, and it carries on turning if it is let
go while moving. Dragging a probe moves it in the plane of the picture. Shift-drag turns the
view. While a GRID output is patched, its sixteen places are marked with small crosses.

## Work per sample

One step is 0.2 to 0.3 ms of work at half full, too much for one sample, so it is cut into about 65
pieces that are spread over the time the step stands for. The outputs move in a straight
line from one step's readings to the next, one step late (4 ms at 10 cm, 13 ms at 1 m).
