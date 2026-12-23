// Stray -- a stereo delay that does not always read from the same place.
//
// The buffer is SPAN times longer than the delay. Normally each side reads at
// the set delay, as any delay does. At every opportunity (EVERY) there is a
// CHANCE that a side reads from another point in the buffer instead, and it
// gets there by a crossfade (FADE), never a jump. Feedback is taken from
// whatever is being read, so what a side found further back is written again;
// the menu can take it from the set delay instead, which keeps every note.
//
//   out[s]   = Σ heads  weight · buffer[s][now − delay]
//   write[s] = in[s] + softClip(tone(out[s] · FEEDBACK))
//
// Three things the design depends on:
//
// 1. Points lie on the delay's own grid (whole repeats by default, or halves,
//    thirds, quarters, eighths of it), so material that was in time stays in
//    time wherever it is read from.
// 2. A scheduled crossfade ENDS on the opportunity rather than starting there,
//    so a note on the beat is heard whole from the new point.
// 3. The level through a crossfade is worked out from how alike the two points
//    are. Feedback fills the buffer with copies of the same sound: between two
//    copies an equal-power fade is 3 dB too loud in the middle, and between two
//    unrelated sounds a linear one is 3 dB too quiet. The weights are linear and
//    the sum is divided by sqrt(Σw² + ρ(1 − Σw²)), with ρ the correlation
//    measured over the fade as it starts.
//
// Design in docs/stray-design.md; checked by tools/stray-harness.cpp.
#include "plugin.hpp"
#include "panel-style.hpp"
#include "preview.hpp"
#include "waveguide.hpp"
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

static const int SY_HEADS = 6;           // read heads per side
static const int SY_BIN = 64;            // samples per display peak
static const int SY_CTL = 16;            // samples between control updates
static const float SY_TMAX = 10.f;       // longest delay, seconds
static const float SY_BUFSEC = 43.f;     // shortest buffer, seconds
static const float SY_JUMPFADE = 0.05f;  // longest fade for a move made by hand
static const float SY_TIMEFADE = 0.03f;  // fade when the delay time itself changes

// 1 stays in the middle, so a new module under a clock repeats on the pulse
static const int SY_NRATIO = 19;
static const float SY_RATIO[SY_NRATIO] = {1 / 8.f, 1 / 6.f, 1 / 4.f, 1 / 3.f, 3 / 8.f, 1 / 2.f, 5 / 8.f, 2 / 3.f, 3 / 4.f, 1.f,
	5 / 4.f, 4 / 3.f, 3 / 2.f, 2.f, 5 / 2.f, 3.f, 4.f, 6.f, 8.f};
static const char* const SY_RATIO_NAME[SY_NRATIO] = {"1/8", "1/6", "1/4", "1/3", "3/8", "1/2", "5/8", "2/3", "3/4", "1",
	"5/4", "4/3", "3/2", "2", "5/2", "3", "4", "6", "8"};
static const int SY_NEVERY = 9;
static const double SY_EVERY[SY_NEVERY] = {4.0, 2.0, 1.0, 0.625, 0.5, 0.375, 1.0 / 3.0, 0.25, 0.125};
static const int SY_NPOINTS = 6;
static const double SY_GRID[SY_NPOINTS] = {1.0, 0.5, 1.0 / 3.0, 0.25, 0.125, 0.0};

static inline double syClamp(double x, double a, double b) { return x < a ? a : (x > b ? b : x); }
static std::string syTimeText(float sec) {
	return sec < 1.f ? string::f("%.0f ms", sec * 1000.f) : string::f("%.2f s", sec);
}

struct Stray : Module {
	enum ParamId { TIME_PARAM, SPAN_PARAM, CHANCE_PARAM, FADE_PARAM, EVERY_PARAM, POINTS_PARAM,
		FEEDBACK_PARAM, TONE_PARAM, STEREO_PARAM, MIX_PARAM, FREEZE_PARAM, JUMP_PARAM, PARAMS_LEN };
	enum InputId { TIME_INPUT, SPAN_INPUT, CHANCE_INPUT, FADE_INPUT, EVERY_INPUT, POINTS_INPUT,
		FEEDBACK_INPUT, TONE_INPUT, STEREO_INPUT, MIX_INPUT, FREEZE_INPUT, JUMP_INPUT,
		INL_INPUT, INR_INPUT, CLOCK_INPUT, INPUTS_LEN };
	enum OutputId { MOVE_OUTPUT, POINT_OUTPUT, OUTL_OUTPUT, OUTR_OUTPUT, OUTPUTS_LEN };
	enum LightId { FREEZE_LIGHT, LIGHTS_LEN };

	// one place in the buffer being read
	struct Head {
		bool on = false;
		double mult = 1.0;        // where it reads, in delays (1 = the set delay)
		double d = 0.0;           // the same in samples
		bool gliding = false;     // d is moving, so reads are interpolated
		float w0 = 0.f, w = 0.f;  // weight when the present fade began, and now
	};
	struct Side {
		Head h[SY_HEADS];
		int cur = 0;              // the head being read, or being faded to
		float fade = 1.f, dfade = 0.f;   // progress of the present fade, 0..1
		float rho = 0.f, rhoA = 0.f, rhoTo = 0.f;   // correlation across it, through two slews
		double tgt = 1.0;         // the point chosen, in delays
		double shown = 1.0;       // the point as POINT reports it
		bool moved = false;       // a scheduled move is waiting for its boundary
		int retime = 0;           // samples before a time change may fade again
		float lp = 0.f, hp = 0.f; // feedback filters
		dsp::PulseGenerator movePulse;
	};
	// 0 and 1 are what is heard, L and R. 2 and 3 read the set delay only, for
	// the feedback, and run when the menu takes the feedback from there.
	Side side[4];

	// The buffer: interleaved stereo, a power of two long, with the largest
	// sample of every SY_BIN beside it for the screen. The screen reads it from
	// the UI thread through `tape`, so one replaced by a sample rate change is
	// kept until the module goes rather than freed under it.
	struct Tape {
		float* buf; float* pk;
		int64_t size, mask;
		explicit Tape(int64_t n) : buf((float*)std::calloc((size_t)n * 2, sizeof(float))),
			pk((float*)std::calloc((size_t)(n / SY_BIN) * 2, sizeof(float))), size(n), mask(n - 1) {}
		~Tape() { std::free(buf); std::free(pk); }
		Tape(const Tape&) = delete;
		Tape& operator=(const Tape&) = delete;
	};
	std::vector<std::unique_ptr<Tape>> tapes;
	std::atomic<Tape*> tape{nullptr};
	float* buf = nullptr;               // the present tape's, for the audio thread
	float* pk = nullptr;
	int64_t size = 0, mask = 0;
	float binPk[2] = {0.f, 0.f};
	int64_t now = 0;                    // samples written since the buffer was made
	int64_t written = 0;                // samples written since it was last cleared
	float sr = 0.f;

	// control values, refreshed every SY_CTL samples
	int ctl = 0;
	double T = 15000.0;                 // the delay, samples
	double S = 15000.0;                 // time between opportunities, samples
	double ivBeats = 1.0;               // the same in clock pulses
	int span = 4, every = 2, points = 0, ratio = 9;
	double grid = 1.0;
	float chance = 0.5f, stereo = 0.5f, fadeSec = 0.025f;
	float fbTo = 0.f, mixTo = 0.f, lpTo = 1.f, hpTo = 0.f;
	float fb = 0.f, mix = -1.f, lpA = 1.f, hpB = 0.f, dryG = 1.f, wetG = 0.f;

	// timing
	double slotPos = 0.0;
	int64_t slot = 0, decided = 0;
	dsp::SchmittTrigger clockTrig, jumpTrig, freezeTrig;
	dsp::BooleanTrigger jumpBtn{};   // braced: cppcheck cannot see the SDK's own initialiser
	bool clocked = false, skipped = false;
	double period = 0.0, sinceEdge = 0.0;
	int64_t beats = 0;
	bool seenEdge = false;
	bool jumpWait = false;

	// freeze
	float frz = 0.f;                    // 0 recording, 1 looping what is there
	int64_t frzLen = 0, frzAt = 0;      // the loop's length, and when it began
	bool frozen = false;

	// clearing: the wet signal ramps down, the buffer is forgotten, it ramps up
	std::atomic<bool> clearReq{false};
	float gate = 1.f;

	// the screen holds a side at a point while the mouse is down (0 = not held)
	std::atomic<float> held[2];
	float heldWas[2] = {0.f, 0.f};

	// menu
	int homeMode = 0;        // when it does not stray: 0 back to the set delay, 1 stay
	int timeMode = 0;        // when the delay time changes: 0 crossfade, 1 tape
	bool cross = false;      // feedback goes to the other side
	int fbFrom = 0;          // feedback is taken from: 0 the point being read, 1 the set delay
	int fbWas = 0;

	uint32_t rng = 1;
	float u01() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (rng >> 8) * (1.f / 16777216.f); }

	struct TimeQ : ParamQuantity {
		std::string getDisplayValueString() override {
			Stray* m = static_cast<Stray*>(module);
			int r = clamp((int)std::lround(getValue() * (SY_NRATIO - 1)), 0, SY_NRATIO - 1);
			if (m && m->clocked) return string::f("%s of the clock's pulse", SY_RATIO_NAME[r]);
			return syTimeText(0.02f * std::pow(250.f, getValue()));
		}
		void setDisplayValueString(std::string s) override {
			Stray* m = static_cast<Stray*>(module);
			if (m && m->clocked) {
				for (int i = 0; i < SY_NRATIO; i++) if (s == SY_RATIO_NAME[i]) setValue(i / (float)(SY_NRATIO - 1));
				return;
			}
			float v = std::atof(s.c_str());
			if (v <= 0.f) return;
			if (s.find("ms") != std::string::npos || (s.find('s') == std::string::npos && v > 5.f)) v *= 0.001f;
			setValue(clamp(std::log(v / 0.02f) / std::log(250.f), 0.f, 1.f));
		}
	};
	struct FadeQ : ParamQuantity {
		std::string getDisplayValueString() override {
			Stray* m = static_cast<Stray*>(module);
			if (!m || m->sr <= 0.f) return ParamQuantity::getDisplayValueString();
			return string::f("%.3g ms", 1000.f * fadeFor(getValue(), m->S / m->sr));
		}
	};
	struct ToneQ : ParamQuantity {
		std::string getDisplayValueString() override {
			float v = getValue();
			if (std::fabs(v) < 0.005f) return "Neutral";
			return v < 0.f ? string::f("Highs cut above %.0f Hz", lpHz(v)) : string::f("Lows cut below %.0f Hz", hpHz(v));
		}
	};
	static float lpHz(float v) { return 18000.f * std::pow(400.f / 18000.f, clamp(-v, 0.f, 1.f)); }
	static float hpHz(float v) { return 5.f * std::pow(2000.f / 5.f, clamp(v, 0.f, 1.f)); }
	// FADE runs from 2 ms to the whole time between opportunities
	static float fadeFor(float k, float interval) {
		const float lo = 0.002f;
		return interval <= lo ? interval : lo * std::pow(interval / lo, clamp(k, 0.f, 1.f));
	}

	Stray() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam<TimeQ>(TIME_PARAM, 0.f, 1.f, 0.5f, "Delay time");
		getParamQuantity(TIME_PARAM)->description = "20 ms to 5 s, or a ratio of the clock when CLOCK is patched";
		configParam(SPAN_PARAM, 1.f, 16.f, 4.f, "Buffer length", " x the delay time");
		getParamQuantity(SPAN_PARAM)->snapEnabled = true;
		configParam(CHANCE_PARAM, 0.f, 1.f, 0.5f, "Chance of reading from another point", "%", 0.f, 100.f);
		getParamQuantity(CHANCE_PARAM)->description = "At 0% this is an ordinary delay";
		configParam<FadeQ>(FADE_PARAM, 0.f, 1.f, 0.5f, "Crossfade");
		getParamQuantity(FADE_PARAM)->description = "From 2 ms up to the whole time between moves";
		configSwitch(EVERY_PARAM, 0.f, SY_NEVERY - 1, 2.f, "May move every",
			{"4 repeats", "2 repeats", "Repeat", "5/8 repeat", "1/2 repeat", "3/8 repeat", "1/3 repeat", "1/4 repeat", "1/8 repeat"});
		configSwitch(POINTS_PARAM, 0.f, SY_NPOINTS - 1, 0.f, "Points it can read from",
			{"Whole repeats", "Half repeats", "Third repeats", "Quarter repeats", "Eighth repeats", "Anywhere"});
		configParam(FEEDBACK_PARAM, 0.f, 1.f, 0.45f, "Feedback", "%", 0.f, 100.f);
		configParam<ToneQ>(TONE_PARAM, -1.f, 1.f, 0.f, "Feedback tone");
		configParam(STEREO_PARAM, 0.f, 1.f, 0.5f, "Chance of the right side choosing for itself", "%", 0.f, 100.f);
		getParamQuantity(STEREO_PARAM)->description = "At 0% both sides always read from the same point";
		configParam(MIX_PARAM, 0.f, 1.f, 0.4f, "Mix", "% wet", 0.f, 100.f);
		configSwitch(FREEZE_PARAM, 0.f, 1.f, 0.f, "Freeze", {"Off", "On"});
		getParamQuantity(FREEZE_PARAM)->description = "Stops recording and loops the buffer";
		configButton(JUMP_PARAM, "Jump to another point now");
		configInput(TIME_INPUT, "Delay time (1V/oct, up is shorter)");
		configInput(SPAN_INPUT, "Buffer length (1V per repeat)");
		configInput(CHANCE_INPUT, "Chance (10%/V)");
		configInput(FADE_INPUT, "Crossfade (10%/V)");
		configInput(EVERY_INPUT, "May move every (1V per step)");
		configInput(POINTS_INPUT, "Points (1V per step)");
		configInput(FEEDBACK_INPUT, "Feedback (10%/V)");
		configInput(TONE_INPUT, "Feedback tone (±5V)");
		configInput(STEREO_INPUT, "Stereo (10%/V)");
		configInput(MIX_INPUT, "Mix (10%/V)");
		configInput(FREEZE_INPUT, "Freeze gate");
		configInput(JUMP_INPUT, "Jump trigger");
		configInput(INL_INPUT, "Left");
		configInput(INR_INPUT, "Right (copies left when unpatched)");
		configInput(CLOCK_INPUT, "Clock");
		configOutput(MOVE_OUTPUT, "Move trigger (2 channels: left, right)");
		configOutput(POINT_OUTPUT, "Point being read, 0 to 10V across the buffer (2 channels: left, right)");
		configOutput(OUTL_OUTPUT, "Left");
		configOutput(OUTR_OUTPUT, "Right");
		held[0] = 0.f; held[1] = 0.f;
		rng = random::u32() | 1u;
	}

	void makeBuffer(float rate) {
		int64_t n = 1;
		while (n < (int64_t)(SY_BUFSEC * rate)) n <<= 1;
		if (n > size) {       // a longer one than the rate needs is simply kept
			// calloc, so the pages are only touched as the buffer fills
			std::unique_ptr<Tape> t(new Tape(n));
			if (t->buf && t->pk) {
				buf = t->buf; pk = t->pk; size = t->size; mask = t->mask;
				tape = t.get();
				tapes.push_back(std::move(t));
			}
		}
		sr = rate;
		period = 0.0; seenEdge = false;
		startOver();
	}
	// Nothing is recorded and both sides read at the set delay.
	void startOver() {
		written = 0;
		frz = 0.f; frozen = false;
		slotPos = 0.0; slot = decided = 0;
		sinceEdge = 0.0; beats = 0;
		jumpWait = false;
		ctl = 0; mix = -1.f;
		for (int s = 0; s < 4; s++) {
			Side& q = side[s];
			for (int i = 0; i < SY_HEADS; i++) q.h[i] = Head();
			q.cur = 0; q.fade = 1.f; q.dfade = 0.f; q.rho = q.rhoA = q.rhoTo = 0.f;
			q.tgt = q.shown = 1.0; q.moved = false; q.retime = 0;
			q.lp = q.hp = 0.f;
			q.h[0].on = true; q.h[0].w = q.h[0].w0 = 1.f; q.h[0].d = 0.0;   // set on the first control update
		}
	}
	void onSampleRateChange(const SampleRateChangeEvent& e) override { makeBuffer(e.sampleRate); }
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		homeMode = 0; timeMode = 0; cross = false; fbFrom = 0;
		startOver();
	}

	double maxDelay() const { return (double)size - 8.0; }
	// the furthest back a point may lie, in samples
	double reach() const { return std::min((double)span * T, maxDelay()); }
	double samplesFor(double mult) const { return syClamp(std::round(mult * T), 8.0, maxDelay()); }

	float cv(int in, float perVolt) { return inputs[in].isConnected() ? inputs[in].getVoltage() * perVolt : 0.f; }

	void control() {
		float k = params[TIME_PARAM].getValue();
		float tcv = inputs[TIME_INPUT].isConnected() ? inputs[TIME_INPUT].getVoltage() : 0.f;
		if (clocked) {
			int r = clamp((int)std::lround(k * (SY_NRATIO - 1)), 0, SY_NRATIO - 1);
			if (tcv != 0.f) {
				float want = std::log2(SY_RATIO[r]) - tcv, best = 1e9f;
				int b = r;
				for (int i = 0; i < SY_NRATIO; i++) {
					// the ratio in force is favoured a little, so a voltage between two does not flicker
					float e = std::fabs(std::log2(SY_RATIO[i]) - want) - (i == ratio ? 0.03f : 0.f);
					if (e < best) { best = e; b = i; }
				}
				r = b;
			}
			ratio = r;
			T = (double)SY_RATIO[r] * period;
		}
		else T = 0.02 * std::pow(250.0, (double)k) * std::exp2(-(double)tcv) * sr;
		T = syClamp(T, 0.001 * sr, (double)SY_TMAX * sr);

		span = clamp((int)std::lround(params[SPAN_PARAM].getValue() + cv(SPAN_INPUT, 1.f)), 1, 16);
		every = clamp((int)std::lround(params[EVERY_PARAM].getValue() + cv(EVERY_INPUT, 1.f)), 0, SY_NEVERY - 1);
		points = clamp((int)std::lround(params[POINTS_PARAM].getValue() + cv(POINTS_INPUT, 1.f)), 0, SY_NPOINTS - 1);
		grid = SY_GRID[points];
		// Opportunities closer together than 20 ms are thinned by doubling, which
		// keeps them on the grid.
		double iv = SY_EVERY[every];
		while (iv * T < 0.02 * sr) iv *= 2.0;
		S = iv * T;
		double ib = clocked ? iv * (double)SY_RATIO[ratio] : 1.0;
		if (ib != ivBeats) { ivBeats = ib; if (clocked) anchor(); }

		chance = clamp(params[CHANCE_PARAM].getValue() + cv(CHANCE_INPUT, 0.1f), 0.f, 1.f);
		stereo = clamp(params[STEREO_PARAM].getValue() + cv(STEREO_INPUT, 0.1f), 0.f, 1.f);
		fadeSec = fadeFor(params[FADE_PARAM].getValue() + cv(FADE_INPUT, 0.1f), (float)(S / sr));
		fbTo = clamp(params[FEEDBACK_PARAM].getValue() + cv(FEEDBACK_INPUT, 0.1f), 0.f, 1.f);
		mixTo = clamp(params[MIX_PARAM].getValue() + cv(MIX_INPUT, 0.1f), 0.f, 1.f);
		float tone = clamp(params[TONE_PARAM].getValue() + cv(TONE_INPUT, 0.2f), -1.f, 1.f);
		lpTo = tone < -0.005f ? 1.f - std::exp(-2.f * (float)M_PI * std::min(lpHz(tone), 0.45f * sr) / sr) : 1.f;
		hpTo = 1.f - std::exp(-2.f * (float)M_PI * hpHz(tone) / sr);
		if (mix < 0.f) { mix = mixTo; fb = fbTo; lpA = lpTo; hpB = hpTo; setMix(); }
	}
	// equal power; fully dry is exactly the input
	void setMix() {
		dryG = mix <= 0.f ? 1.f : mix >= 1.f ? 0.f : std::cos(0.5f * (float)M_PI * mix);
		wetG = mix <= 0.f ? 0.f : std::sin(0.5f * (float)M_PI * mix);
	}

	// Number the opportunities from where the clock is now, without moving.
	void anchor() {
		slotPos = clockBeats() / ivBeats;
		slot = (int64_t)std::floor(slotPos + 1e-6);
		decided = slot;
		for (int s = 0; s < 2; s++) side[s].moved = false;
	}
	double clockBeats() const {
		double f = period > 0.0 ? sinceEdge / period : 0.0;
		return (double)beats + std::min(f, 1.0 - 1e-4);   // never past the next pulse before it arrives
	}

	// ── reading ──
	float at(int s, int64_t d) const { return d > written ? 0.f : buf[(((now - d) & mask) << 1) + (s & 1)]; }
	float read(int s, const Head& h) const {
		if (!h.gliding) return at(s, (int64_t)h.d);
		int64_t i = (int64_t)h.d;
		float t = (float)(h.d - (double)i);
		float ym = at(s, i - 1), y0 = at(s, i), y1 = at(s, i + 1), y2 = at(s, i + 2);
		float c1 = 0.5f * (y1 - ym), c2 = ym - 2.5f * y0 + 2.f * y1 - 0.5f * y2, c3 = 0.5f * (y2 - ym) + 1.5f * (y0 - y1);
		return ((c3 * t + c2) * t + c1) * t + y0;
	}
	// How alike the material at two delays is, over the next `len` samples. What
	// has not been recorded yet cannot be read, so a delay shorter than the fade
	// is measured over what there is.
	float correlation(int s, double da, double db, float len) {
		const int N = 64;
		int64_t a = (int64_t)da, b = (int64_t)db;
		float L = std::min(len, (float)std::min(a, b) - 1.f);
		if (L < 1.f) return 0.f;
		float aa = 1e-9f, bb = 1e-9f, ab = 0.f;
		for (int j = 0; j < N; j++) {
			int64_t i = (int64_t)(((float)j + u01()) * (L / N));
			float x = at(s, a - i), y = at(s, b - i);
			aa += x * x; bb += y * y; ab += x * y;
		}
		return clamp(ab / std::sqrt(aa * bb), 0.f, 1.f);
	}

	int freeHead(const Side& q) const {
		for (int i = 0; i < SY_HEADS; i++) if (!q.h[i].on) return i;
		return -1;
	}
	// Crossfade a side to a point over `len` samples. False if every head is busy.
	bool fadeTo(int s, double mult, float len) {
		Side& q = side[s];
		int n = freeHead(q);
		if (n < 0) return false;
		Head& h = q.h[n];
		h = Head();
		h.mult = mult; h.d = samplesFor(mult); h.on = true;
		len = std::max(len, 8.f);
		int big = q.cur;
		float sum2 = 0.f;
		for (int i = 0; i < SY_HEADS; i++) if (q.h[i].on) {
			q.h[i].w0 = q.h[i].w;
			sum2 += q.h[i].w * q.h[i].w;
			if (i != n && q.h[i].w > q.h[big].w) big = i;
		}
		q.rhoTo = correlation(s, q.h[big].d, h.d, len);
		if (sum2 > 0.999f) q.rho = q.rhoA = q.rhoTo;      // one head alone: ρ has no effect yet
		q.cur = n;
		q.fade = 0.f; q.dfade = 1.f / len;
		return true;
	}

	// ── choosing ──
	bool same(double a, double b) const { return std::fabs(a - b) < 1e-3; }
	// A point other than the one being read, and other than the set delay unless
	// `home` allows it. Only what has been recorded counts, or an early choice
	// would read silence.
	double pick(double from, bool home) {
		double lim = std::min(reach(), (double)written) / T + 1e-4;
		if (grid <= 0.0) {
			double lo = std::max(0.1, 0.002 * sr / T);
			return lim > lo ? lo + (lim - lo) * u01() : 1.0;
		}
		int n = (int)std::floor(lim / grid);
		for (int pass = 0; pass < 2; pass++) {
			int c = 0;
			for (int k = 1; k <= n; k++) {
				double m = k * grid;
				if ((!home && same(m, 1.0)) || (pass == 0 && same(m, from))) continue;
				c++;
			}
			if (!c) continue;
			int r = std::min((int)(u01() * c), c - 1);
			for (int k = 1; k <= n; k++) {
				double m = k * grid;
				if ((!home && same(m, 1.0)) || (pass == 0 && same(m, from))) continue;
				if (r-- == 0) return m;
			}
		}
		return 1.0;
	}
	double choose(int s, bool force) {
		double from = side[s].tgt;
		if (force) return pick(from, true);
		if (u01() < chance) return pick(from, false);
		if (homeMode == 1 && from * T <= reach() + 1.0) return from;
		return 1.0;
	}
	// Both sides choose: L always, R for itself with probability STEREO.
	void decide(bool force, float len, bool atBoundary) {
		double l = choose(0, force);
		double r = u01() < stereo ? choose(1, force) : l;
		// a side held on the screen stays where it is, and the other does not follow it
		if (held[0].load() > 0.f) l = side[0].tgt;
		if (held[1].load() > 0.f) r = side[1].tgt;
		double want[2] = {l, r};
		for (int s = 0; s < 2; s++) {
			Side& q = side[s];
			if (same(want[s], q.tgt)) continue;
			if (!fadeTo(s, want[s], len)) continue;
			q.tgt = want[s];
			if (atBoundary) q.moved = true;
			else announce(s);
		}
	}
	void announce(int s) {
		side[s].moved = false;
		side[s].shown = side[s].tgt;
		side[s].movePulse.trigger(1e-3f);
	}

	// Keep every head where its point is now that the delay time may have changed.
	void follow(int s) {
		Side& q = side[s];
		if (q.retime > 0) q.retime -= SY_CTL;
		if (timeMode == 1) {
			for (int i = 0; i < SY_HEADS; i++) if (q.h[i].on && !q.h[i].gliding && std::fabs(samplesFor(q.h[i].mult) - q.h[i].d) >= 1.0) q.h[i].gliding = true;
			return;
		}
		for (int i = 0; i < SY_HEADS; i++) {
			Head& h = q.h[i];
			if (!h.on || i != q.cur) continue;
			double e = std::fabs(samplesFor(h.mult) - h.d);
			double big = std::max(0.001 * sr, 0.003 * h.d);
			if (e > big) {
				if (q.retime <= 0 && fadeTo(s, h.mult, SY_TIMEFADE * sr)) q.retime = (int)(SY_TIMEFADE * sr);
				return;
			}
			// a clock's measured period wanders by a sample or so: leave that alone
			if (e > 0.0002 * sr) h.gliding = true;
		}
	}
	void glide(Head& h, float sampleTime) {
		double to = samplesFor(h.mult), e = to - h.d;
		double v = timeMode == 1 ? syClamp(e * (double)sampleTime / 0.15, -1.0, 0.75) : syClamp(e, -0.0005, 0.0005);
		if (std::fabs(e) <= 0.0005 || (timeMode == 1 && std::fabs(e) < 0.5)) {
			// land on a whole sample: the last of it is far below a sample's worth of motion
			double st = syClamp(e, -0.0005, 0.0005);
			h.d += st;
			if (std::fabs(to - h.d) < 1e-9) { h.d = to; h.gliding = false; }
			return;
		}
		h.d += v;
	}

	// One side's sound: its heads, mixed.
	float heads(int s, float sampleTime) {
		Side& q = side[s];
		if (q.fade < 1.f) {
			q.fade = std::min(q.fade + q.dfade, 1.f);
			float f = q.fade * q.fade * (3.f - 2.f * q.fade);
			for (int i = 0; i < SY_HEADS; i++) {
				Head& h = q.h[i];
				if (!h.on) continue;
				h.w = i == q.cur ? f : h.w0 * (1.f - f);
				if (q.fade >= 1.f && i != q.cur) h.on = false;
			}
		}
		const float rg = std::min(sampleTime * 400.f, 1.f);
		q.rhoA += rg * (q.rhoTo - q.rhoA);
		q.rho += rg * (q.rhoA - q.rho);
		float y = 0.f, s2 = 0.f;
		for (int i = 0; i < SY_HEADS; i++) {
			Head& h = q.h[i];
			if (!h.on) continue;
			if (h.gliding) glide(h, sampleTime);
			y += h.w * read(s, h);
			s2 += h.w * h.w;
		}
		if (s2 < 0.9999f) y /= std::sqrt(s2 + q.rho * (1.f - s2));
		return y * gate;
	}

	void process(const ProcessArgs& args) override {
		if (!buf || sr != args.sampleRate) makeBuffer(args.sampleRate);
		if (!buf) return;

		// ── the clock ──
		bool wasClocked = clocked;
		if (inputs[CLOCK_INPUT].isConnected()) {
			sinceEdge += 1.0;
			if (clockTrig.process(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f)) {
				if (seenEdge) {
					// one long gap is a clock that stopped; two are a slower clock
					bool gap = period > 0.0 && sinceEdge > 2.5 * period && !skipped;
					if (!gap) {
						bool near = period > 0.0 && std::fabs(sinceEdge - period) < 0.02 * period;
						period = near ? period + 0.2 * (sinceEdge - period) : sinceEdge;
					}
					skipped = gap;
					beats++;
				}
				seenEdge = true;
				sinceEdge = 0.0;
			}
			clocked = period > 0.0;
		}
		else { clocked = false; period = 0.0; seenEdge = false; skipped = false; beats = 0; sinceEdge = 0.0; }
		if (clocked != wasClocked) ctl = 0;

		if (ctl <= 0) {
			ctl = SY_CTL;
			control();
			if (clocked && !wasClocked) anchor();
			if (!clocked && wasClocked) { slotPos -= std::floor(slotPos); slot = decided = 0; }
			if (fbFrom != fbWas) {       // set the feedback's own heads at the present delay
				fbWas = fbFrom;
				for (int s = 2; s < 4; s++) { for (int i = 0; i < SY_HEADS; i++) side[s].h[i] = Head(); side[s].cur = 0; side[s].fade = 1.f; side[s].h[0].on = true; side[s].h[0].w = 1.f; }
			}
			for (int s = 0; s < (fbFrom ? 4 : 2); s++) {
				Side& q = side[s];
				if (q.h[q.cur].d <= 0.0) q.h[q.cur].d = samplesFor(1.0);
				follow(s);
			}
		}
		ctl--;

		// ── opportunities ──
		if (clocked) slotPos = clockBeats() / ivBeats;
		else slotPos += 1.0 / S;
		int64_t n = (int64_t)std::floor(slotPos + 1e-6);
		double left = ((double)(n + 1) - slotPos) * S;
		float fadeLen = fadeSec * sr;
		if (n > slot) {
			// the boundary: usually the fade to it is just finishing
			slot = n;
			if (decided < n) { decided = n; decide(false, std::min(fadeLen, SY_TIMEFADE * sr), false); }
			for (int s = 0; s < 2; s++) if (side[s].moved) announce(s);
		}
		if (decided <= n && left <= (double)fadeLen + 1.0) {
			decided = n + 1;
			decide(false, (float)left, true);
		}

		// ── moves made by hand ──
		bool j = jumpTrig.process(inputs[JUMP_INPUT].getVoltage(), 0.1f, 1.f);
		j |= jumpBtn.process(params[JUMP_PARAM].getValue() > 0.5f);
		if (j) jumpWait = true;
		if (jumpWait && freeHead(side[0]) >= 0 && freeHead(side[1]) >= 0) {
			jumpWait = false;
			decide(true, std::min(fadeLen, SY_JUMPFADE * sr), false);
		}
		for (int s = 0; s < 2; s++) {
			float hold = held[s].load(std::memory_order_relaxed);
			if (hold != heldWas[s]) {
				if (hold <= 0.f) heldWas[s] = hold;
				else if (side[s].fade >= 1.f || freeHead(side[s]) >= 2) {
					heldWas[s] = hold;
					if (!same(hold, side[s].tgt) && fadeTo(s, hold, std::min(fadeLen, SY_JUMPFADE * sr))) {
						side[s].tgt = hold;
						announce(s);
					}
				}
			}
		}

		// ── freeze ──
		bool want = params[FREEZE_PARAM].getValue() > 0.5f || inputs[FREEZE_INPUT].getVoltage() >= 1.f;
		lights[FREEZE_LIGHT].setBrightness(want ? 1.f : 0.f);
		if (want && !frozen && frz <= 0.f && (double)written >= T) {
			// whole repeats of what has been recorded
			double reps = std::min((double)span, std::floor(std::min((double)written, maxDelay()) / T));
			frzLen = (int64_t)std::round(std::max(reps, 1.0) * T);
			frzAt = now;
			frozen = true;
		}
		if (!want) frozen = false;
		float df = args.sampleTime / 0.01f;
		frz = frozen ? std::min(frz + df, 1.f) : std::max(frz - df, 0.f);

		// ── settings glide ──
		const float g = std::min(args.sampleTime * 200.f, 1.f);   // 5 ms
		if (fb != fbTo) { fb += g * (fbTo - fb); if (std::fabs(fb - fbTo) < 1e-5f) fb = fbTo; }
		if (lpA != lpTo) { lpA += g * (lpTo - lpA); if (std::fabs(lpA - lpTo) < 1e-6f) lpA = lpTo; }
		if (hpB != hpTo) { hpB += g * (hpTo - hpB); if (std::fabs(hpB - hpTo) < 1e-8f) hpB = hpTo; }
		if (mix != mixTo) { mix += g * (mixTo - mix); if (std::fabs(mix - mixTo) < 1e-5f) mix = mixTo; setMix(); }

		// ── read ──
		float wet[4];
		for (int s = 0; s < 2; s++) wet[s] = heads(s, args.sampleTime);
		for (int s = 2; s < 4; s++) wet[s] = fbFrom ? heads(s, args.sampleTime) : wet[s - 2];

		// ── write ──
		float in[2];
		in[0] = inputs[INL_INPUT].getVoltageSum();
		in[1] = inputs[INR_INPUT].isConnected() ? inputs[INR_INPUT].getVoltageSum() : in[0];
		int64_t w = (now & mask) << 1;
		const int64_t fadeIn = (int64_t)(0.003f * args.sampleRate);
		for (int s = 0; s < 2; s++) {
			Side& q = side[s];
			float x = wet[2 + (cross ? 1 - s : s)] * fb;
			q.lp += lpA * (x - q.lp);
			q.hp += hpB * (q.lp - q.hp);
			float v = in[s] + sfs::softClip(q.lp - q.hp);
			if (!std::isfinite(v)) { v = 0.f; q.lp = q.hp = 0.f; }
			if (frz > 0.f) {
				float f = frz * frz * (3.f - 2.f * frz);
				float loop = at(s, frzLen);
				v = frz >= 1.f ? loop : v + f * (loop - v);
			}
			if (written < fadeIn) v *= (float)written / (float)fadeIn;   // a recording that starts mid-note starts softly
			buf[w + s] = v;
			binPk[s] = std::max(binPk[s], std::fabs(v));
		}
		now++;
		if (written < size) written++;
		if ((now & (SY_BIN - 1)) == 0) {
			size_t b = (size_t)(((now - 1) & mask) / SY_BIN);
			for (int s = 0; s < 2; s++) { pk[2 * b + s] = binPk[s]; binPk[s] = 0.f; }
		}

		// ── clearing ──
		if (clearReq.load(std::memory_order_relaxed)) {
			gate -= args.sampleTime / 0.005f;
			if (gate <= 0.f) { gate = 0.f; written = 0; frz = 0.f; frozen = false; for (int s = 0; s < 2; s++) side[s].lp = side[s].hp = 0.f;
				clearReq = false; }
		}
		else if (gate < 1.f) gate = std::min(gate + args.sampleTime / 0.005f, 1.f);

		outputs[OUTL_OUTPUT].setVoltage(in[0] * dryG + sfs::softClip(wet[0], 8.f, 4.f) * wetG);
		outputs[OUTR_OUTPUT].setVoltage(in[1] * dryG + sfs::softClip(wet[1], 8.f, 4.f) * wetG);
		outputs[MOVE_OUTPUT].setChannels(2);
		outputs[POINT_OUTPUT].setChannels(2);
		for (int s = 0; s < 2; s++) {
			outputs[MOVE_OUTPUT].setVoltage(side[s].movePulse.process(args.sampleTime) ? 10.f : 0.f, s);
			outputs[POINT_OUTPUT].setVoltage(clamp(10.f * (float)(side[s].shown / (double)span), 0.f, 10.f), s);
		}
	}

	void processBypass(const ProcessArgs& args) override {
		float l = inputs[INL_INPUT].getVoltageSum();
		outputs[OUTL_OUTPUT].setVoltage(l);
		outputs[OUTR_OUTPUT].setVoltage(inputs[INR_INPUT].isConnected() ? inputs[INR_INPUT].getVoltageSum() : l);
		outputs[MOVE_OUTPUT].setChannels(2);
		outputs[MOVE_OUTPUT].clearVoltages();
	}

	json_t* dataToJson() override {
		json_t* r = json_object();
		json_object_set_new(r, "homeMode", json_integer(homeMode));
		json_object_set_new(r, "timeMode", json_integer(timeMode));
		json_object_set_new(r, "cross", json_boolean(cross));
		json_object_set_new(r, "fbFrom", json_integer(fbFrom));
		return r;
	}
	void dataFromJson(json_t* r) override {
		if (json_t* j = json_object_get(r, "homeMode")) homeMode = clamp((int)json_integer_value(j), 0, 1);
		if (json_t* j = json_object_get(r, "timeMode")) timeMode = clamp((int)json_integer_value(j), 0, 1);
		if (json_t* j = json_object_get(r, "cross")) cross = json_boolean_value(j);
		if (json_t* j = json_object_get(r, "fbFrom")) fbFrom = clamp((int)json_integer_value(j), 0, 1);
	}
};

// A real instance for the browser thumbnail: a few plucked notes into an
// 0.3 s delay, run at a low rate so it costs about a millisecond.
static Stray* strayPreview() {
	Stray* m = new Stray();
	const float R = 6000.f;
	m->rng = 20u;
	m->params[Stray::FEEDBACK_PARAM].setValue(0.6f);
	m->params[Stray::CHANCE_PARAM].setValue(0.9f);
	m->params[Stray::STEREO_PARAM].setValue(1.f);
	m->params[Stray::FADE_PARAM].setValue(0.75f);
	sfs::previewConnect(m->inputs[Stray::INL_INPUT], 1);
	sfs::previewConnect(m->inputs[Stray::INR_INPUT], 1);
	int64_t frame = 0;
	static const float AT[5] = {0.05f, 0.36f, 0.52f, 1.0f, 1.31f};
	float env[2] = {0.f, 0.f};
	Module::ProcessArgs a = sfs::previewArgs(0, R);
	for (int i = 0; i < (int)(1.62f * R); i++) {
		for (int k = 0; k < 5; k++) if (i == (int)(AT[k] * R)) env[k & 1] = 1.f;
		for (int s = 0; s < 2; s++) {
			env[s] *= 0.9988f;
			m->inputs[Stray::INL_INPUT + s].setVoltage(6.f * (env[s] + 0.3f * env[1 - s]) * std::sin(0.23f * i));
		}
		a.frame = frame++;
		m->process(a);
	}
	return m;
}
SFS_PREVIEW(Stray, strayPreview);

// ── the screen ──
// The buffer as it stands, NOW at the right and SPAN delays back at the left,
// L in the top half and R in the bottom. A line for every head, as bright as
// its share of the sound.
struct StrayDisplay : OpaqueWidget {
	Stray* module = nullptr;
	sfs::PreviewInstance<Stray> preview;
	void step() override { preview.step(); OpaqueWidget::step(); }
	std::shared_ptr<Font> font;
	int grab = -1;
	bool both = false;
	Vec grabPos;

	float x0() const { return mm2px(2.5f); }
	float x1() const { return box.size.x - mm2px(2.5f); }
	float y0() const { return mm2px(5.6f); }
	float y1() const { return box.size.y - mm2px(4.9f); }

	// the point under an x, in delays, on the grid in force
	double pointAt(float x) const {
		double lim = module->reach() / module->T;
		double m = syClamp((double)((x1() - x) / (x1() - x0())), 0.0, 1.0) * lim;
		if (module->grid > 0.0) {
			double g = module->grid;
			m = syClamp(std::round(m / g), 1.0, std::max(1.0, std::floor(lim / g + 1e-6))) * g;
		}
		return syClamp(m, 0.05, std::max(lim, 0.05));
	}
	void holdAt(Vec p) {
		float v = (float)pointAt(p.x);
		if (both) { module->held[0] = v; module->held[1] = v; }
		else module->held[grab] = v;
	}
	void letGo() {
		if (module && grab >= 0) { module->held[0] = 0.f; module->held[1] = 0.f; }
		grab = -1;
	}
	void onButton(const ButtonEvent& e) override {
		if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_PRESS && e.pos.y > y0() && e.pos.y < box.size.y) {
			grab = e.pos.y < 0.5f * (y0() + y1()) ? 0 : 1;
			both = module->stereo <= 0.f;
			grabPos = e.pos;
			holdAt(grabPos);
			e.consume(this);
			return;
		}
		Widget::onButton(e);
	}
	void onDragMove(const DragMoveEvent& e) override {
		if (!module || grab < 0) return;
		grabPos = grabPos.plus(e.mouseDelta.div(getAbsoluteZoom()));
		holdAt(grabPos);
	}
	void onDragEnd(const DragEndEvent& e) override { letGo(); }

	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, mm2px(1.27f));
		nvgFillColor(args.vg, sfs::SCREEN_BG);
		nvgFill(args.vg);
	}

	// The waveform as a filled envelope. Columns are whole groups of samples
	// counted from the start of time, so they keep their shape as they scroll.
	void wave(NVGcontext* vg, int s, float yMid, float half, NVGcolor col) {
		Stray* m = module;
		const Stray::Tape* tp = m->tape;
		if (!tp) return;
		double total = m->reach();
		int64_t now = m->now, oldest = now - std::min(m->written, tp->size - 2 * SY_BIN);
		double pxPer = (x1() - x0()) / total;
		double want = total / ((x1() - x0()) * 1.2);
		int64_t step = want >= SY_BIN ? (int64_t)std::ceil(want / SY_BIN) * SY_BIN : std::max((int64_t)std::ceil(want), (int64_t)1);
		int64_t first = ((int64_t)((double)now - total) / step - 1) * step;
		if (first < 0) first = 0;
		std::vector<Vec> top;
		for (int64_t t = first; t < now; t += step) {
			float p = 0.f;
			if (step >= SY_BIN) {
				for (int64_t b = t; b < t + step; b += SY_BIN)
					if (b >= oldest && b + SY_BIN <= now) p = std::max(p, tp->pk[2 * ((b & tp->mask) / SY_BIN) + s]);
			}
			else for (int64_t b = t; b < std::min(t + step, now); b++)
				if (b >= oldest) p = std::max(p, std::fabs(tp->buf[((b & tp->mask) << 1) + s]));
			float a = std::tanh(0.18f * p);            // 5 V is most of the height, louder bends over
			top.push_back(Vec(x1() - (float)(((double)now - ((double)t + 0.5 * step)) * pxPer), std::min(a, 1.f) * half));
		}
		if (top.size() < 2) return;
		nvgBeginPath(vg);
		nvgMoveTo(vg, top[0].x, yMid - top[0].y - 0.25f);
		for (size_t i = 1; i < top.size(); i++) nvgLineTo(vg, top[i].x, yMid - top[i].y - 0.25f);
		for (size_t i = top.size(); i-- > 0;) nvgLineTo(vg, top[i].x, yMid + top[i].y + 0.25f);
		nvgClosePath(vg);
		nvgFillColor(vg, col);
		nvgFill(vg);
	}

	static std::string multText(double m) {
		for (int d : {1, 2, 3, 4, 8}) {
			double n = m * d;
			if (std::fabs(n - std::round(n)) < 0.004) {
				int k = (int)std::lround(n);
				if (d == 1) return string::f("%d", k);
				return k / d ? string::f("%d %d/%d", k / d, k % d, d) : string::f("%d/%d", k, d);
			}
		}
		return string::f("%.2f", m);
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		if (!module) { module = preview.draw(strayPreview); drawLayer(args, layer); module = nullptr; return; }
		Stray* m = module;
		if (!m->tape.load() || m->sr <= 0.f) return;
		NVGcontext* vg = args.vg;
		if (!font || font->handle < 0) font = sfs::screenFontFace();
		bool hasFont = font && font->handle >= 0;
		float xa = x0(), xb = x1(), ya = y0(), yb = y1();
		float gap = mm2px(0.8f), hh = 0.5f * (yb - ya - gap);
		float mid[2] = {ya + 0.5f * hh, yb - 0.5f * hh};
		// The screen spans what can be reached: SPAN delays, or the whole buffer
		// when SPAN x TIME is longer than it (the header then says "longest").
		// Spanning SPAN delays regardless left part of the screen dark.
		double lim = m->reach() / m->T;
		bool capped = lim < m->span - 0.01;
		float perRep = (float)((xb - xa) / lim);
		NVGcolor sideCol[2] = {sfs::SCREEN_BLUE, sfs::SCREEN_HOT};

		nvgSave(vg);
		nvgScissor(vg, xa, ya, xb - xa, yb - ya);
		// where it may read: the points, with the set delay stronger
		if (m->grid > 0.0) {
			float dx = perRep * (float)m->grid;
			if (dx >= 3.f) {
				nvgBeginPath(vg);
				for (int k = 1; k <= (int)std::floor(lim / m->grid + 1e-6); k++) { float x = xb - k * dx; nvgMoveTo(vg, x, ya); nvgLineTo(vg, x, yb); }
				nvgStrokeColor(vg, sfs::SCREEN_PURP); nvgStrokeWidth(vg, 1.f); nvgStroke(vg);
			}
		}
		for (int s = 0; s < 2; s++) wave(vg, s, mid[s], 0.5f * hh, nvgTransRGBA(sideCol[s], 105));
		nvgBeginPath(vg); nvgMoveTo(vg, xb - perRep, ya); nvgLineTo(vg, xb - perRep, yb);
		nvgStrokeColor(vg, sfs::SCREEN_DIM); nvgStrokeWidth(vg, 1.f); nvgStroke(vg);
		nvgRestore(vg);

		// frozen: where the loop starts over, a line with a diamond between the halves
		int64_t fl = m->frzLen;
		if (m->frozen && fl > 0) {
			const int64_t first = (m->now - m->frzAt) % fl;       // how far back the last start is
			for (int64_t back = first; (double)back <= m->reach(); back += fl) {
				const double pos = (double)back;
				float x = xb - (float)(pos / m->T) * perRep, r = mm2px(0.9f), yc = 0.5f * (ya + yb);
				nvgBeginPath(vg); nvgMoveTo(vg, x, ya); nvgLineTo(vg, x, yb);
				nvgStrokeColor(vg, nvgTransRGBA(sfs::SCREEN_HOT, 170)); nvgStrokeWidth(vg, 0.8f); nvgStroke(vg);
				nvgBeginPath(vg); nvgMoveTo(vg, x, yc - r); nvgLineTo(vg, x + r, yc); nvgLineTo(vg, x, yc + r); nvgLineTo(vg, x - r, yc); nvgClosePath(vg);
				nvgFillColor(vg, sfs::SCREEN_HOT); nvgFill(vg);
			}
		}

		// the heads
		for (int s = 0; s < 2; s++) {
			float ty = s == 0 ? ya : yb - hh;
			for (int i = 0; i < SY_HEADS; i++) {
				const Stray::Head h = m->side[s].h[i];
				if (!h.on || h.w < 0.02f) continue;
				float x = clamp(xb - (float)(h.d / m->T) * perRep, xa, xb);
				nvgBeginPath(vg); nvgMoveTo(vg, x, ty); nvgLineTo(vg, x, ty + hh);
				nvgStrokeColor(vg, nvgTransRGBAf(sfs::SCREEN_TEXT, 0.15f + 0.85f * h.w));
				nvgStrokeWidth(vg, 1.2f); nvgStroke(vg);
				// a triangle at the outer edge, in the side's colour
				float r = mm2px(1.15f), e = s == 0 ? ty : ty + hh, dir = s == 0 ? 1.f : -1.f;
				nvgBeginPath(vg); nvgMoveTo(vg, x - r, e); nvgLineTo(vg, x + r, e); nvgLineTo(vg, x, e + dir * 1.5f * r); nvgClosePath(vg);
				nvgFillColor(vg, nvgTransRGBAf(sideCol[s], 0.1f + 0.9f * h.w)); nvgFill(vg);
			}
		}
		if (!hasFont) return;

		// header: the delay and the buffer; where each side is reading
		sfs::screenFont(vg, font, sfs::TYPE_SCREEN_SMALL);
		float hy = mm2px(2.9f);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, sfs::SCREEN_TEXT);
		float tsec = (float)(m->T / m->sr);
		std::string a = syTimeText(tsec);
		if (m->clocked) a += string::f(" (%s)", SY_RATIO_NAME[m->ratio]);
		float tx = nvgText(vg, xa, hy, a.c_str(), NULL);
		nvgFillColor(vg, sfs::SCREEN_DIM);
		nvgText(vg, tx, hy, string::f("  x %d = %s%s", m->span, syTimeText((float)(m->reach() / m->sr)).c_str(),
			capped ? " (longest)" : "").c_str(), NULL);
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
		std::string pr = "R " + multText(m->side[1].tgt), pl = "L " + multText(m->side[0].tgt);
		nvgFillColor(vg, sfs::SCREEN_HOT);
		nvgText(vg, xb, hy, pr.c_str(), NULL);
		nvgFillColor(vg, sfs::SCREEN_BLUE);
		nvgText(vg, xb - mm2px(11.f), hy, pl.c_str(), NULL);

		// foot: repeats back from now
		float fy = box.size.y - mm2px(2.4f);
		nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		int skip = perRep < mm2px(4.f) ? 2 : 1;
		// The left edge is SPAN, or a fraction of a delay when the buffer is the
		// limit; then only the whole delays are numbered, and one too close to
		// the edge for its number is left out.
		int last = capped ? (int)std::floor(lim + 1e-6) : m->span - 1;
		for (int k = 1; k <= last; k += (k == 1 && skip == 2) ? 1 : skip) {
			float x = xb - k * perRep;
			if (capped && x - mm2px(1.6f) < xa) break;
			nvgFillColor(vg, k == 1 ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM);
			nvgText(vg, x, fy, string::f("%d", k).c_str(), NULL);
		}
		if (!capped) {
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
			nvgFillColor(vg, m->span == 1 ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM);
			nvgText(vg, xa, fy, string::f("%d", m->span).c_str(), NULL);
		}
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, m->frozen ? sfs::SCREEN_HOT : sfs::SCREEN_DIM);
		nvgText(vg, xb, fy, m->frozen ? "FROZEN" : "NOW", NULL);
	}
};

// ── the panel ── 16HP
static const float SY_SX = 5.08f, SY_SY = 10.16f, SY_SW = 71.12f, SY_SH = 40.64f;
static const float SY_X[6] = {10.16f, 22.352f, 34.544f, 46.736f, 58.928f, 71.12f};
static const float SY_Y1 = 62.23f, SY_Y1J = 73.66f;
static const float SY_Y2 = 90.805f, SY_Y2J = 102.235f;
static const float SY_RULE = 80.01f;
static const float SY_FX[7] = {10.16f, 20.32f, 30.48f, 40.64f, 50.8f, 60.96f, 71.12f};
static const float SY_YF = 120.015f;

struct StrayWidget : ModuleWidget {
	StrayWidget(Stray* module) {
		setModule(module);
		setPanel(sfs::themedPanel("stray"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("STRAY");

		StrayDisplay* disp = new StrayDisplay();
		disp->module = module;
		disp->box.pos = mm2px(Vec(SY_SX, SY_SY));
		disp->box.size = mm2px(Vec(SY_SW, SY_SH));
		addChild(disp);

		// where it reads
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SY_X[0], SY_Y1)), module, Stray::TIME_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[0], SY_Y1J)), module, Stray::TIME_INPUT));
		lbl->rogan(SY_X[0], SY_Y1, "TIME");
		lbl->link(SY_X[0], SY_Y1, SY_X[0], SY_Y1J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SY_X[1], SY_Y1)), module, Stray::SPAN_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[1], SY_Y1J)), module, Stray::SPAN_INPUT));
		lbl->rogan(SY_X[1], SY_Y1, "SPAN");
		lbl->link(SY_X[1], SY_Y1, SY_X[1], SY_Y1J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SY_X[2], SY_Y1)), module, Stray::CHANCE_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[2], SY_Y1J)), module, Stray::CHANCE_INPUT));
		lbl->rogan(SY_X[2], SY_Y1, "CHANCE");
		lbl->link(SY_X[2], SY_Y1, SY_X[2], SY_Y1J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SY_X[3], SY_Y1)), module, Stray::FADE_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[3], SY_Y1J)), module, Stray::FADE_INPUT));
		lbl->rogan(SY_X[3], SY_Y1, "FADE");
		lbl->link(SY_X[3], SY_Y1, SY_X[3], SY_Y1J);
		addParam(createParamCentered<Trimpot>(mm2px(Vec(SY_X[4], SY_Y1)), module, Stray::EVERY_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[4], SY_Y1J)), module, Stray::EVERY_INPUT));
		lbl->rogan(SY_X[4], SY_Y1, "EVERY");
		lbl->link(SY_X[4], SY_Y1, SY_X[4], SY_Y1J);
		addParam(createParamCentered<Trimpot>(mm2px(Vec(SY_X[5], SY_Y1)), module, Stray::POINTS_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[5], SY_Y1J)), module, Stray::POINTS_INPUT));
		lbl->rogan(SY_X[5], SY_Y1, "POINTS");
		lbl->link(SY_X[5], SY_Y1, SY_X[5], SY_Y1J);
		lbl->divider(SY_SX, SY_RULE, SY_SX + SY_SW, SY_RULE);

		// the delay
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SY_X[0], SY_Y2)), module, Stray::FEEDBACK_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[0], SY_Y2J)), module, Stray::FEEDBACK_INPUT));
		lbl->rogan(SY_X[0], SY_Y2, "FEEDBACK");
		lbl->link(SY_X[0], SY_Y2, SY_X[0], SY_Y2J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SY_X[1], SY_Y2)), module, Stray::TONE_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[1], SY_Y2J)), module, Stray::TONE_INPUT));
		lbl->rogan(SY_X[1], SY_Y2, "TONE");
		lbl->link(SY_X[1], SY_Y2, SY_X[1], SY_Y2J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SY_X[2], SY_Y2)), module, Stray::STEREO_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[2], SY_Y2J)), module, Stray::STEREO_INPUT));
		lbl->rogan(SY_X[2], SY_Y2, "STEREO");
		lbl->link(SY_X[2], SY_Y2, SY_X[2], SY_Y2J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SY_X[3], SY_Y2)), module, Stray::MIX_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[3], SY_Y2J)), module, Stray::MIX_INPUT));
		lbl->rogan(SY_X[3], SY_Y2, "MIX");
		lbl->link(SY_X[3], SY_Y2, SY_X[3], SY_Y2J);
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<WhiteLight>>>(mm2px(Vec(SY_X[4], SY_Y2)), module, Stray::FREEZE_PARAM, Stray::FREEZE_LIGHT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[4], SY_Y2J)), module, Stray::FREEZE_INPUT));
		lbl->rogan(SY_X[4], SY_Y2, "FREEZE");
		lbl->link(SY_X[4], SY_Y2, SY_X[4], SY_Y2J);
		addParam(createParamCentered<VCVButton>(mm2px(Vec(SY_X[5], SY_Y2)), module, Stray::JUMP_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_X[5], SY_Y2J)), module, Stray::JUMP_INPUT));
		lbl->rogan(SY_X[5], SY_Y2, "JUMP");
		lbl->link(SY_X[5], SY_Y2, SY_X[5], SY_Y2J);

		// the foot: inputs left, outputs on the plate
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_FX[0], SY_YF)), module, Stray::INL_INPUT));
		lbl->jack(SY_FX[0], SY_YF, "IN L");
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_FX[1], SY_YF)), module, Stray::INR_INPUT));
		lbl->jack(SY_FX[1], SY_YF, "IN R");
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SY_FX[2], SY_YF)), module, Stray::CLOCK_INPUT));
		lbl->jack(SY_FX[2], SY_YF, "CLOCK");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SY_FX[3], SY_YF)), module, Stray::MOVE_OUTPUT));
		lbl->jackOnPlate(SY_FX[3], SY_YF, "MOVE");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SY_FX[4], SY_YF)), module, Stray::POINT_OUTPUT));
		lbl->jackOnPlate(SY_FX[4], SY_YF, "POINT");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SY_FX[5], SY_YF)), module, Stray::OUTL_OUTPUT));
		lbl->jackOnPlate(SY_FX[5], SY_YF, "OUT L");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SY_FX[6], SY_YF)), module, Stray::OUTR_OUTPUT));
		lbl->jackOnPlate(SY_FX[6], SY_YF, "OUT R");
	}

	void appendContextMenu(Menu* menu) override {
		Stray* m = dynamic_cast<Stray*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexPtrSubmenuItem("When it does not move to another point",
			{"Go back to the set delay", "Stay at the point it is reading"}, &m->homeMode));
		menu->addChild(createIndexPtrSubmenuItem("When the delay time changes",
			{"Crossfade (pitch does not change)", "Glide, as a tape delay (pitch bends)"}, &m->timeMode));
		menu->addChild(createIndexPtrSubmenuItem("Feedback comes from",
			{"The point being read (a note that no point reads is gone)", "The set delay (every note repeats)"}, &m->fbFrom));
		menu->addChild(createBoolPtrMenuItem("Feedback goes to the other side", "", &m->cross));
		menu->addChild(createMenuItem("Clear the buffer", "", [=]() { m->clearReq = true; }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Hold the mouse on the screen to read from that point"));
	}
};

Model* modelStray = createModel<Stray, StrayWidget>("Stray");
