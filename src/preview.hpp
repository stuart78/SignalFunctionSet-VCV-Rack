#pragma once
// A BROWSER THUMBNAIL DRAWN BY THE LIVE DISPLAY CODE.
//
// The Library's screenshot and the module browser build every widget with
// `module == NULL`, and the pattern in docs/conventions/browser-preview-pattern.md
// was to draw a stand-in: a synthetic spectrum, four uniform ribbons, a row of
// tubes at hand-picked angles. A stand-in is a second drawing of the same screen,
// and it drifts -- Sigma's was still bars an hour after the live view stopped
// being, and Chime's had every tube dimmed because the flag that meant "preview"
// also meant "dark".
//
// The alternative is to draw a REAL instance: build the module outside the
// engine, run it for a second or two with something to react to (a note held,
// a kit struck, a hand on the paper), then point the display at it and let the
// live path draw what it would draw on a running patch. Nothing here touches
// the engine; the instance is private to the UI thread.
//
// The instance is SHORT-LIVED (2.27.1): a display owns a PreviewInstance, which
// builds it when the display draws with module == NULL and deletes it a few
// frames after the last draw. Rack's browser renders each thumbnail into a
// framebuffer and redraws it only when that framebuffer is dirty (a zoom
// change, say), so the instance is built about once per redraw, not per frame.
// Until 2.27.1 the instance was static and never freed, which held every
// browsed module's memory for the rest of the session and left Diapason's room
// worker thread running when Rack unloaded the plugin at exit: a crash on quit
// after the browser had been opened. Deleting the instance runs its destructor,
// which stops any thread it started.
//
// A builder function (xxxPreview()) returns a NEW instance each call and the
// display never keeps it anywhere else. A widget whose step() reads the
// instance must not rebuild it there: use get() from draw() and events, and
// `m` (which may be null) from step().
#include <rack.hpp>
#include <vector>

namespace sfs {

static const float PREVIEW_SR = 48000.f;

inline rack::engine::Module::ProcessArgs previewArgs(int64_t frame = 0, float sr = PREVIEW_SR) {
	rack::engine::Module::ProcessArgs a;
	a.sampleRate = sr;
	a.sampleTime = 1.f / sr;
	a.frame = frame;
	return a;
}

// Run `seconds` of audio through the module with its inputs as they are.
// `frame` carries across calls so a module counting frames sees time pass.
// A warm-up that only has to move what the screen shows (birds, drops, a
// paper loop) can run at a low `sr`: a module that takes its rate from
// ProcessArgs then covers the same seconds in a fraction of the samples. Use
// the same rate for every call on one instance, and check the thumbnail.
inline void previewRun(rack::engine::Module& m, float seconds, int64_t& frame, float sr = PREVIEW_SR) {
	rack::engine::Module::ProcessArgs a = previewArgs(0, sr);
	int n = (int)(seconds * sr);
	for (int i = 0; i < n; i++) { a.frame = frame++; m.process(a); }
}

// Patch a cable into an input of a module that is not in the engine.
// Port::setChannels() is a no-op on an unconnected port, so the field is set.
inline void previewConnect(rack::engine::Port& p, int channels) {
	p.channels = (uint8_t)channels;
}

// Every thumbnail builder registers itself here (SFS_PREVIEW), so
// tools/perf/bench can time them all: BENCH_PREVIEWS=1 bench. A thumbnail is
// built the first time the browser shows the module and again after a zoom
// change, on the UI thread, so it has a budget (PREVIEW_BUDGET_MS) and the
// release check fails a builder over it. A REBUILD (what every zoom change
// costs) gets 5 ms. The FIRST build gets 20 ms, because it may also fill a
// once-per-session cache the real module shares (Garamut's air-column tables,
// Battery's template file, Cistern's room geometry, Kit's calibrated hat), which
// any use of the module pays anyway.
static const double PREVIEW_BUDGET_MS = 5.0, PREVIEW_FIRST_BUDGET_MS = 20.0;
struct PreviewEntry { const char* name; void (*buildAndFree)(); };
inline std::vector<PreviewEntry>& previewRegistry() {
	static std::vector<PreviewEntry> r;
	return r;
}
struct PreviewReg {
	PreviewReg(const char* name, void (*f)()) { previewRegistry().push_back({name, f}); }
};
#define SFS_PREVIEW(NAME, BUILDER) \
	static sfs::PreviewReg sfsPreviewReg_##NAME(#NAME, []() { delete BUILDER(); })

// The thumbnail instance a display draws when module == NULL. draw() builds
// it if need be and marks it used; step() frees it once it has gone unused for
// a few frames. Call draw() from draw()/drawLayer(), step() from step().
template <class M>
struct PreviewInstance {
	M* m = nullptr;
	int idle = 0;
	PreviewInstance() {}
	PreviewInstance(const PreviewInstance&) = delete;
	PreviewInstance& operator=(const PreviewInstance&) = delete;
	~PreviewInstance() { delete m; }
	M* draw(M* (*make)()) {
		if (!m) m = make();
		idle = 0;
		return m;
	}
	// the instance without marking it used (built if there is none)
	M* get(M* (*make)()) {
		if (!m) { m = make(); idle = 0; }
		return m;
	}
	void step() {
		if (m && ++idle > 3) { delete m; m = nullptr; }
	}
};

} // namespace sfs
