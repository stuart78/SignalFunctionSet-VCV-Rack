# Browser preview pattern for display widgets

## Why

The VCV Library generates module thumbnails by running `Rack --screenshot 1.0`, which instantiates each module's widget **with no underlying Module** — `ModuleWidget->module` is `NULL`. Any display widget that early-returns on `!module` produces an empty dark slab in the browser, telling new users nothing about what the module does. Compare a Beat thumbnail showing a populated step grid vs. one showing a blank rectangle: the difference is whether the screenshot tells the module's story or hides it.

## The pattern

Every display widget that draws content based on module state must implement a `drawPreview(args)` method that paints a representative scene using hardcoded values, then route the `!module` case through it.

```cpp
struct MyDisplay : Widget {            // or OpaqueWidget
    MyModule* module = nullptr;
    std::shared_ptr<Font> font;

    void drawLayer(const DrawArgs& args, int layer) override;
    void drawPreview(const DrawArgs& args);   // module==NULL fallback
};

void MyDisplay::drawLayer(const DrawArgs& args, int layer) {
    if (layer != 1) {                   // not the emissive layer — pass through
        Widget::drawLayer(args, layer);
        return;
    }
    if (!module) {                      // browser screenshot
        drawPreview(args);
        return;
    }
    // ... existing live render path that reads from module->...
}

void MyDisplay::drawPreview(const DrawArgs& args) {
    // Paint a representative scene with hardcoded values.
    // No access to module->anything.
    // Use the same palette and layout helpers as drawLayer so the preview
    // looks like a real screenshot of the live module.
}
```

## What to put in the preview

The screenshot is the user's first impression. Show what the module *does*, not just that it has a display. Concrete examples from this codebase:

| Module | Preview content |
|---|---|
| Beat | Step grid with kick on 0/4/8/12, ghost hits, accent rings, STEPS tab selected, pattern 1 selected, repeats=4 |
| Note | Pitch matrix with an ascending melody in Major scale, STEPS mode, pattern 1 active |
| Wave | Live 2-peak wave preview + 3 filled snapshot cells (sine, 2-peak, triangle) with playhead pointer |
| Phase | Two synthesized waveform shapes (drum + pad) with loop handles + playheads |
| Meter | "120.0 BPM", "4/4", "BAR 1", populated subdivision tick rows, position tracker on beat 1 |
| Swell | Three stacked rises decaying over time on the scope |
| Overtone | Fundamental + harmonics 2–4 with composite waveform |
| Intone | "Ah" vowel formant spectrum (F1=730, F2=1090, F3=2440…) |
| Muse | Slider/tap table with 8 representative positions, lit LEDs across bits, "E4" status |
| Swing | Pendulum mid-swing pose, two sector arcs lit, fading tip trail |

## Mechanical rules

1. **Use the same palette constants and layout helpers as `drawLayer`.** This is what makes the preview look like a real screenshot. `computeLayout()` is module-independent — call it.
2. **Hardcode all state.** No globals, no static `Module*`. Just constant arrays / scalars right inside the function. Easier to tweak when the screenshot needs adjusting.
3. **Pick a scene that shows the module's character.** A blank or near-empty preview is worse than no preview. If the module's character is "sequenced patterns," show a pattern. If it's "evolving spectra," show a spectrum mid-evolution.
4. **Lazy font load works fine in preview** — the same pattern as `drawLayer`.

## Testing

```bash
./build.sh dev
# Or for stable testing, point at the prod plugin:
~/path/to/Rack --screenshot 1.0
ls ~/Library/Application\ Support/Rack2/screenshots/SignalFunctionSet-dev/
open ~/Library/Application\ Support/Rack2/screenshots/SignalFunctionSet-dev/Beat.png
```

The screenshot tool writes one PNG per registered module. The PNG should show the populated preview, not a dark slab.

## When this applies

**Any new module with a custom `drawLayer` widget gets a `drawPreview` from day one.** Treat it as a required part of the display widget contract, alongside lazy font loading and the `layer != 1` check.

Modules without displays (just panel knobs/jacks, no NanoVG widget) don't need this — Rack's screenshot of the panel SVG is sufficient.

## The better pattern: draw a real instance

A `drawPreview()` is a second drawing of the same screen, and a second drawing
drifts. Sigma's stand-in was still drawing bars an hour after the live view had
become an area; Chime's passed a `preview` flag into its column drawer that
also meant "dim", so every tube in the thumbnail was dark; Trace's was four
sines of one width on a module whose whole point is that the width varies.

`src/preview.hpp` replaces the stand-in with the module itself. Build an
instance outside the engine, give it something to react to, run it, and let
the live path draw it:

```cpp
#include "preview.hpp"

// a NEW instance every call: the display owns it, never a static
static Chime* chimePreview() {
    Chime* pm = new Chime();
    int64_t f = 0;
    sfs::previewRun(*pm, 2.5f, f);       // two and a half seconds of the default patch
    return pm;
}

struct ChimeDisplay : Widget {
    Chime* module = nullptr;
    sfs::PreviewInstance<Chime> preview;              // the thumbnail's instance
    void step() override { preview.step(); Widget::step(); }   // frees it once unused
    void draw(const DrawArgs& args) override {
        if (!module) { module = preview.draw(chimePreview); draw(args); module = nullptr; return; }
        // the live path, unchanged
    }
};
```

Inputs are patched by setting `Port::channels` directly (`sfs::previewConnect`),
since `setChannels()` is a no-op on a port the engine has not connected; Sigma
holds a gate at 10 V, Kit fires its eight instruments a seventh of a second
apart, Trace publishes mouse samples through `uiPublish()` so the ink is laid by
the real brush. Nothing touches `APP->engine`: the instance is private to the
UI thread and never registered.

**The instance is short-lived** (since 2.27.1). `sfs::PreviewInstance` builds it
when the display draws with `module == NULL` and deletes it four frames after
the last draw. Every layer drawn in one frame (`draw()` and `drawLayer()`)
shares one instance. Rack's browser (`ModelBox` in `src/app/Browser.cpp`) draws
each thumbnail into a `FramebufferWidget` and redraws it only when that
framebuffer is dirty, on a zoom change for example, so an instance is built
about once per redraw, not once per frame. A hidden browser is still stepped,
so the instances are freed after the browser closes too.

It was a static, never freed, until 2.27.1, and that was wrong twice over:

- **A thread in a static instance crashed Rack at exit.** Diapason's
  constructor starts its room worker. The thumbnail's instance was never
  deleted, so the worker was still running when Rack unloaded the plugin, and
  Rack crashed on quit with a stack of `??` (reported on Linux after opening
  the module browser). Deleting the instance runs its destructor, which stops
  the thread. A builder that does not need a thread should still stop it at
  once (`cisternPreview()`, `diapasonPreview()`).
- **It held every browsed module in memory for the session**, whether or not
  the module was ever placed. Nineteen modules use this pattern.

A widget whose `step()` reads the instance must use `get()` or the
possibly-null `m` there and `draw()` only from draw, or reading it every frame
keeps it alive (Cistern).

### The budget

A thumbnail is built on the UI thread the first time the browser shows the
module and again after every zoom change, and a user with a large library
scrolls past hundreds of modules. So every builder has a budget, in
`preview.hpp`: **5 ms a rebuild**, and **20 ms for the first build**, which may
also fill a once-per-session cache that the real module shares (Garamut's
air-column tables, Battery's template file, Cistern's room geometry, Kit's
calibrated hat). Register the builder with `SFS_PREVIEW(Name, builder)` after
it, and time them all with

```bash
tools/perf/build.sh && BENCH_PREVIEWS=1 tools/perf/build/bench all .
```

which `tools/static-check.sh` runs at release time. Timings move with the
machine's load (a load average of 240 doubled every figure), so judge them on a
quiet machine.

In 2.27.0 the nineteen builders took about 1.4 s together and Cistern 0.6 s on
its own. Three changes brought the first builds to about 70 ms in all and every
rebuild under 3 ms:

- **Run the warm-up at a low sample rate.** A warm-up that only has to move
  what the screen draws (birds, drops, cycles, ink, a ringing head) covers the
  same seconds in a fraction of the samples: `previewRun(m, seconds, frame,
  sr)`. It works where the module takes its rate from `ProcessArgs`; Diapason's
  engine takes it from `onSampleRateChange`, so its builder sets it too. Rates
  in use: Flock 2 kHz, Trace and Wake 1 kHz, Canopy 6 kHz, Chime, Concrete,
  Battery, Spool and Diapason 8 kHz, Carillon and Kit 12 kHz.
- **Do not compute what the screen only reports.** Cistern's thumbnail no longer
  traces its room: the decay figures it shows are written into the builder.
- **Cache what is the same every time.** A calibrated hi-hat depends only on
  the sample rate, so Kit builds one per rate and copies it (bit-identical, and
  real Kits with two hats build faster too).

Two things to check before adopting it for a module: that `process()` does not
reach for `APP->engine` (Kit's `onSampleRateChange()` does, so the preview
never calls it and the sample rate arrives through `ProcessArgs`), and that the
warm-up is short enough not to stall the browser the first time the thumbnail
is drawn. A few hundred thousand samples of a light module is fine; a second of
a sixteen-voice additive synth is fine; a minute of anything is not.
