# Panel design

Panels are code. Geometry is generated from the widget constructor; text is drawn
at runtime in Figtree from `src/panel-style.hpp`. Nothing is hand-placed, so
nothing can drift out of step with the module.

## Why not Illustrator

**Rack ignores `<text>` in a panel SVG.** Every label therefore had to be
outlined to paths — Chance carries 84 text paths, Band 106 — so changing one
word meant reopening Illustrator and re-outlining. Drawing labels at runtime
removes that entirely: text stays text, the font is one line, and a moved
control takes its label with it.

## What is actually visible

Rack draws each component on top of its own footprint, so **anything in the SVG
the size of a knob or a jack is hidden underneath it**. Effort spent detailing
those shapes is wasted. What the player sees is:

- the faceplate
- the **plates** — dark insets that group a section
- the **screens**
- the **labels**
- any mark that falls *outside* a component's footprint

Reticules are the exception that proves it: they are drawn at 99% precisely so a
sliver stays visible around the component.

## The grid

**One grid, one unit: 1HP (5.08mm), in BOTH axes.** Controls sit on
intersections, stated as `hp(n)` rather than loose millimetres, so a layout
scales with the panel and reads as a layout in the source. A panel is 128.5mm =
25.29HP, so there are **25 usable rows and the 1.5mm remainder is left at the
foot** — never distributed.

Jacks are 8.03mm and trimpots 6.05mm, so neighbours need **2 cells** between
them. A pot and the jack that modulates it share a row two cells apart, joined by
a hairline — and **the jack then needs no label**, because the line already says
what it is:

```cpp
addParam(createParamCentered<Trimpot>(mm2px(Vec(potX, hp(6))), …));
addInput(createInputCentered<PJ301MPort>(mm2px(Vec(cvX, hp(6))), …));
lbl->pair(potX, hp(6), "SPREAD");     // label + the connecting line
```

**Prefer trimpots.** Large pots eat two rows and a lot of width for no gain; the
plugin's density suits trimpots, and the grid assumes them.

## Palette

| Token | Value | Use |
|---|---|---|
| `PANEL` | `#f0f0f0` | faceplate |
| `INK` | `#231f20` | labels on the faceplate |
| `INK_SOFT` | `#6a6a78` | pot-position notes, ranges |
| `PLATE` | `#1a1a1a` | dark inset grouping a section |
| `PLATE_INK` | `#e8e8f0` | labels on a plate |
| `HAIRLINE` | `#b2b2b2` | reticules, connectors |
| `SCREEN_BG` | `#1a1a32` | what displays clear to |

The screen palette (`SCREEN_BLUE`, `SCREEN_HOT`, …) is shared by every display
widget so the modules read as one instrument.

## Dark panels

Every panel follows Rack's "Use dark panels if available" (View menu,
`settings::preferDarkPanels`). The dark style is our own, not Fundamental's
inverted plate: a medium-dark faceplate (`#3a3a3e`), plates that stay black
(`#0d0d0e`) with white labels, and screens with less blue in them (`#1c1c22`),
whose dim tones are lighter so cells, grids and inactive tabs keep their
contrast. Both palettes are `sfs::Theme` in `src/panel-style.hpp`.

What a module needs:

- `setPanel(sfs::themedPanel("<name>"))`, which loads `res/<name>.svg` and
  `res/dark/<name>.svg`. Never edit the dark file: `python3 tools/panel_dark.py`
  makes it from the light one, mapping each colour by its role. It refuses a
  colour it does not know; give the colour a role there, or list it under
  `"keep"` in `tools/panel-layout/<key>.json` if it is the same in both modes.
- `sfs::Jack` (Rack's `ThemedPJ301MPort`) for every jack.
- `sfs::PanelLabels`, which draws in the theme's colours.
- Screens draw with `sfs::SCREEN_BG / PURP / PMID / DIM / TEXT`, which follow
  the theme. A namespace-scope `static const NVGcolor` copy of one of them
  freezes the light value; make it a `#define` instead.
- Anything drawn on the faceplate in code (Wheel, Flock, Carillon, Canopy,
  Drift's scope) takes its colours from a light and a dark palette, with the
  light values unchanged. A literal `#f0f0f0` fill that hides something is the
  faceplate and must follow the theme.

`./tools/static-check.sh` fails on a panel that is not themed and on dark art
that is missing or out of date. `Rack -t` screenshots are always light whatever
the setting; render dark ones with `SFS_PREFER_DARK=1` in the environment.

## Type

**Figtree**, bundled in `res/fonts/` under the SIL Open Font License (licence
included). Loaded with `asset::plugin`, not `asset::system`.

**One label size.** `TYPE_LABEL` 3.3mm — smaller than the 6mm the old mono face
used, because Figtree's x-height is much larger and reads bigger at the same
nominal size. Only two other sizes exist: `TYPE_NOTE` 2.5mm for annotations that
mark what a pot position means, and `TYPE_TITLE` 5.6mm for the module name.

Labels are **above** their control, uppercase, centred, with a little letter
spacing. The gap is measured to the *middle* of the text, not its baseline
(`NVG_ALIGN_MIDDLE`), and is a constant per control type — so callers state the
*control's* position and never a label position:

```cpp
lbl->knob(x, y, "RATE");     // 5.6mm above the knob centre
lbl->trim(x, y, "CURVE");    // 4.4mm — trimpots are smaller
lbl->jack(x, y, "CLOCK");
lbl->add(x, y, "AUDIO", sfs::PanelLabels::ON_PLATE);   // light ink on a plate
lbl->note(x, y, "BOW ←→ STRIKE");
lbl->title(4.5f, 7.f, "CHIME");
```

Prefer **trimpots to large pots** — they leave room for the layout to breathe,
and the plugin's density suits them.

## Marks

**A bipolar knob gets a short line above it at zero**: `lbl->zeroMark(x, y, r)`,
where `r` is the knob's radius (5.3 mm for a Rogan1P, 8.78 for a Rogan3PS, 3.0
for a trimpot). The line fits under a label at the standard gap. It marks the
top of the knob's travel, so it is only right for a range that is the same size
either side of zero.

Jacks normalled down a column get `lbl->chevronDown(x, y)` halfway between each
pair.

## Plates

Declared in `PLATES` in `tools/panel_reticules.py`, on the grid via `hp()`.
Grouping is design intent, so it is stated rather than inferred.

**A plate should extend about a cell past its outermost control** — enough to
read as a region rather than a box, but not so far that it runs the width of the
panel and stops meaning anything.

Outputs belong on a plate. Leave a row between a plate and a screen so the two
read as separate objects, and remember any label inside a plate needs `ON_PLATE`
ink or it will be dark-on-dark.

## Two things that bite

**A screen's internal columns must land on the controls beneath them.** A display
that divides its own width into N columns puts centre *c* at `x + (c+0.5)·w/N`,
which will not coincide with controls on the grid unless the box is chosen for
it. For N columns on a 2-cell pitch starting at `hp(a)`, the display must be
`hp(a-1)` wide `hp(2N)` — Chime's eight columns at hp(8)…hp(22) need a display
at hp(7), 16 cells wide.

**Add the label layer before any component.** Children draw in insertion order,
so a `PanelLabels` added last paints its connecting hairlines *over* the knobs
and jacks they join. Add it immediately after `setPanel` and populate it
afterwards — the items are read at draw time, not at insertion.

## Generating

```bash
python3 tools/panel_reticules.py            # every registered panel
```

See `panel-reticules.md` for the reticule rules (99%, one shape, single layer)
and the 72dpi-vs-75dpi trap, and `figma-template.md` for laying a panel out
before the code exists — a ¼HP grid in Rack's own units, with the component
sizes and label gaps to scale.

## Screen type

Screens are set in **Share Tech Mono**, not in Figtree. Two faces, two jobs: the
faceplate is print and the screen is a readout, and a readout wants a mono face
so that a changing number does not shuffle the characters either side of it. It
ships with Rack, so load it from Rack's own res rather than bundling a second
copy that can disagree:

```cpp
font = sfs::screenFontFace();       // Rack's res/fonts/ShareTechMono-Regular.ttf
```

On-screen text then follows the same rule as panel labels: **one size**. Note and
Beat draw every string at `9.f * s` on their 174-unit-wide display, which is
**2.38 mm** of physical height — so that is the number, and it lives in
`panel-style.hpp` as `sfs::TYPE_SCREEN` with a `sfs::screenFont()` helper.

```cpp
sfs::screenFont(vg, font);                          // the one size
sfs::screenFont(vg, font, sfs::TYPE_SCREEN_SMALL);  // dense rows only
```

Two things to avoid, both of which happened:

* **Do not size text as a fraction of the display's own height.** It looks right
  in isolation and comes out a different size on every module, because displays
  are different heights. Key and Loom each invented their own and drifted from
  Note.
* **Do not draw screen text in `panelFont()`.** It is Figtree, the panel face.
  Key, Loom, Slide and OP MORPH all reached for it because it was the font the
  style header already offered, and their screens came out in the wrong face at
  a size that had been measured against a different one.
* **Do not set letter spacing.** Note and Beat set none; tracking makes the same
  nominal size read as a different face.

`TYPE_SCREEN_SMALL` (1.90 mm) is the screen's counterpart to `TYPE_NOTE` and is
for rows that genuinely will not fit — check first, because eight columns across
a 28HP display still fits the full size.

## Images in widgets

Rack's `Window::loadImage()` header says it plainly:

> Do not store this reference across screen frames, as the Window may have
> changed, invalidating the Image.

Take it literally. Call it inside `draw()` and let the returned `shared_ptr` go
out of scope at the end of the frame — the Window's cache is the owner, and the
call is a map lookup, run once per dirty framebuffer.

Holding it as a widget member **crashes on quit**. Rack destroys the Window
before the Scene, so a widget still holding the last reference runs `~Image()`
— and therefore `glDeleteTextures` — through a NanoVG context that no longer
exists. It is a clean segfault in `glnvg__renderDeleteTexture`, it only happens
at shutdown, and nothing about the running module hints at it.

(A PNG is worth reaching for at all because nanosvg implements no SVG filters,
so a drop shadow on component artwork is silently dropped.)

## Figma exports

A Figma export and a Rack panel are the same picture in two coordinate systems,
and the conversion fails the same three ways every time — all three silent until
you render. **`.claude/skills/figma-panel/` automates the checks**; run
`scripts/figma_panel.py normalize|grid|check` rather than re-deriving them.

1. **Figma writes a pixel artboard.** `width="1320"` is read by Rack at 75dpi as
   447mm, so the module renders ~88HP wide. The header needs mm, snapped to the
   HP grid. `res/slice.svg` is the reference.
2. **Figma outlines its text, and Rack renders outlined paths.** It ignores only
   `<text>`, which is why the half-remembered rule misleads. A widget that also
   calls `PanelLabels` prints every label twice, half a millimetre out. When the
   art carries text, the widget carries none — see `src/slice.cpp`, `src/kit.cpp`.
3. **The guide circles are the spec.** Stroked `#B2B2B2`; their centres are the
   control positions and their drawn diameters say which component was intended.

Do NOT run `tools/panel_reticules.py` over a fresh export. That tool is for
panels laid out **from code**; an export already carries its screens and plates
as flattened paths, and regenerating adds a second copy on top.

## The transport row

The bottom row is performance data in and out, and nothing else: `GATE`,
`V/OCT`, `VEL` first and in that order, then whatever else the instrument is
played with, then its outputs on a dark plate at the right. Per-parameter CV
belongs above, beside the control it modulates — ideally a full row in the same
order as the controls it feeds, so a cable hangs under the thing it changes and
the pairing needs no label.
