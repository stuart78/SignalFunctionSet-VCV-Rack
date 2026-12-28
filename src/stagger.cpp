// Stagger -- a stereo delay with sixteen delay lines, one for each harmonic of
// a note. Every line has its own time in steps, its own feedback and its own
// level, and SELECT chooses which harmonics are sent to the delay.
//
//   band[n]        = bandpass(in, n * f0), 4-pole, WIDTH * f0 wide
//   line[n][now]   = feedback[n] * line[n][now - T(n)]
//   line[n][now-c] += band[n]
//   out            = dry + sum of line[n][now - T(n)]
//
// Three things the design depends on:
//
// 1. The filter comes before the delay. The filters move with V/OCT, and an echo
//    of an old note would not fit them any more.
// 2. The filters are late by c = 2 / (pi * WIDTH * f0) seconds, the same for
//    every harmonic, so a band is written c samples back in its line. Echoes
//    then land on the clock, and so does every repeat after them.
// 3. An odd/even offset is on by default: odd harmonics repeat every 2 steps and
//    even ones every 3, so the fundamental and the octave, which are the loudest,
//    play two against three. That was the best sound of the prototype.
//
// Design in docs/stagger-design.md; checked by tools/stagger-harness.cpp.
#include "plugin.hpp"
#include "panel-style.hpp"
#include "preview.hpp"
#include "waveguide.hpp"
#include "fastmath.hpp"
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>

using simd::float_4;

static const int SD_N = 16;              // harmonics
static const int SD_G = SD_N / 4;        // the same in groups of four
static const int SD_CTL = 16;            // samples between control updates
static const int SD_MAXSTEP = 16;
static const float SD_TMAX = 5.f;        // the longest delay, seconds
static const float SD_CEIL = 5.f;        // V: a line's feedback is turned down above this
static const float SD_FADE = 0.02f;      // crossfade when a line's time changes, seconds

// CLOCK's ratios. The knob turns toward longer steps, as it does without a clock.
struct SdRatio { float mult; const char* name; };
static const int SD_NRATIO = 17;
static const SdRatio SD_RATIO[SD_NRATIO] = {{1 / 16.f, "x16"}, {1 / 12.f, "x12"}, {1 / 8.f, "x8"}, {1 / 6.f, "x6"}, {1 / 4.f, "x4"},
	{1 / 3.f, "x3"}, {1 / 2.f, "x2"}, {2 / 3.f, "x1.5"}, {1.f, "x1"}, {3 / 2.f, "/1.5"}, {2.f, "/2"}, {3.f, "/3"}, {4.f, "/4"},
	{6.f, "/6"}, {8.f, "/8"}, {12.f, "/12"}, {16.f, "/16"}};

// SELECT's sets. Bit n-1 is harmonic n.
static constexpr uint32_t sdH(int n) { return 1u << (n - 1); }
struct SdSet { const char* name; uint32_t mask; };
static const int SD_NSET = 16;
static const SdSet SD_SET[SD_NSET] = {
	{"All", 0xFFFFu},
	{"Lowest four", 0xFu},
	{"Lowest eight", 0xFFu},
	{"Odd", 0x5555u},
	{"Even", 0xAAAAu},
	{"Octaves", sdH(1) | sdH(2) | sdH(4) | sdH(8) | sdH(16)},
	{"Octaves and fifths", sdH(1) | sdH(2) | sdH(3) | sdH(4) | sdH(6) | sdH(8) | sdH(12) | sdH(16)},
	{"Fifths", sdH(3) | sdH(6) | sdH(12)},
	{"Major chord", sdH(4) | sdH(5) | sdH(6) | sdH(8) | sdH(10) | sdH(12)},
	{"Seventh chord", sdH(4) | sdH(5) | sdH(6) | sdH(7)},
	{"Every third", sdH(3) | sdH(6) | sdH(9) | sdH(12) | sdH(15)},
	{"Every fifth", sdH(5) | sdH(10) | sdH(15)},
	{"Primes", sdH(2) | sdH(3) | sdH(5) | sdH(7) | sdH(11) | sdH(13)},
	{"Pairs", 0x3333u},
	{"Three neighbours", sdH(7) | sdH(8) | sdH(9)},
	{"Highest eight", 0xFF00u},
};

static std::string sdTime(float sec) {
	return sec < 0.0995f ? string::f("%.1f ms", sec * 1000.f) : sec < 1.f ? string::f("%.0f ms", sec * 1000.f) : string::f("%.2f s", sec);
}

struct Stagger : Module {
	enum ParamId { TIME_PARAM, TILT_PARAM, ODDEVEN_PARAM, FEEDBACK_PARAM, BRIGHT_PARAM, MIX_PARAM,
		SELECT_PARAM, SHIFT_PARAM, WIDTH_PARAM, SPREAD_PARAM, TUNE_PARAM, NEW_PARAM, PARAMS_LEN };
	enum InputId { TIME_INPUT, TILT_INPUT, ODDEVEN_INPUT, FEEDBACK_INPUT, BRIGHT_INPUT, MIX_INPUT,
		SELECT_INPUT, SHIFT_INPUT, WIDTH_INPUT, SPREAD_INPUT, VOCT_INPUT, NEW_INPUT,
		INL_INPUT, INR_INPUT, CLOCK_INPUT, INPUTS_LEN };
	enum OutputId { POLY_OUTPUT, OUTL_OUTPUT, OUTR_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	// ── what the screen edits, saved with the patch ──
	struct Bars {
		int steps[SD_N];           // 1..16, before TILT and ODD/EVEN
		float fb[SD_N], level[SD_N];   // 0..1; feedback is a share of the knob
		uint32_t custom;           // the set used when SELECT is on Custom
		int select;                // where SELECT was, for going back after NEW
		Bars() : custom(0xFFFFu), select(1) { for (int i = 0; i < SD_N; i++) { steps[i] = 2; fb[i] = level[i] = 1.f; } }
	};
	Bars bars, before;             // `before` is what NEW replaced
	bool canGoBack = false;
	bool steady = false;           // menu: loops are cut so a held note neither builds up nor cancels
	bool sameDecay = false;        // menu: feedback is adjusted so all lines last equally long

	// ── the bank: two state-variable bandpasses in series, four harmonics at a time ──
	float_4 ic[2][2][2][SD_G];     // channel, stage, state, group
	float_4 a1[SD_G], a2[SD_G], a3[SD_G], bk[SD_G];
	float f0 = 0.f, width = 0.f, bankSr = 0.f;
	float top[SD_N] = {};          // 0 where a harmonic is too high for the sample rate

	// ── the lines: interleaved stereo, all in one block ──
	struct Line {
		int T = 0, Tn = 0;         // the time being read, and the one being faded to
		float tf = 1.f;            // that fade, 1 = done
		int c = 0, cn = 0;         // how far back the band is written, and the same
		float cf = 1.f;
		float g = 0.f, env = 0.f;  // feedback, and the level of what comes back
		float duck = 1.f;          // the limiter's gain
		float gl = 1.f, gr = 1.f, mono = 0.f;     // the pan, and how far L and R are merged for it
		float glT = 1.f, grT = 1.f, monoT = 0.f;
		float side = 0.f;          // -1 left, +1 right, as last selected
		int64_t quiet = 1 << 30;   // samples since anything was in the line
		bool asleep = true;
		float pk = 0.f;            // loudest thing read or written this block
	};
	Line line[SD_N];
	float* buf = nullptr;
	int size = 0, mask = 0, now = 0;
	float sr = 0.f;

	float_4 send[SD_G], sendTo[SD_G];     // what each band is multiplied by on its way in
	float_4 solo[SD_G], soloTo[SD_G];     // LISTEN's share of each band
	float soloAll = 0.f;
	std::atomic<int> listen{-1};          // the harmonic under the mouse on the LISTEN tab
	float_4 bandPk[SD_G];
	int64_t inQuiet = 1 << 30;
	float dry = 1.f, wet = 0.f, dryTo = 1.f, wetTo = 0.f;
	int ctl = 0;
	bool fresh = true;                    // the next control update sets values without gliding

	dsp::SchmittTrigger clockTrig, newTrig;
	dsp::BooleanTrigger newBtn{};
	double period = 0.0, sinceEdge = 0.0, odd = 0.0;   // samples; `odd` is an interval waiting for another like it
	bool seenEdge = false;
	double loadSec = 0.0;                 // the clock the patch was saved with, until one is measured
	uint32_t rng = 1;
	float u01() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (rng >> 8) * (1.f / 16777216.f); }

	// ── for the screen ──
	float stepSec = 0.125f;
	int ratio = -1;                       // the clock ratio in force, or -1 without a clock
	int setNow = 1;                       // 0 is Custom, else SD_SET[setNow - 1]
	uint32_t maskNow = 0xFFFFu;
	int stepsNow[SD_N], macro[SD_N];      // steps as heard, and what TILT and ODD/EVEN add
	float timeNow[SD_N], fbNow[SD_N], echoNow[SD_N], inNow[SD_N];

	struct TimeQ : ParamQuantity {
		std::string getDisplayValueString() override {
			Stagger* m = static_cast<Stagger*>(module);
			if (m && m->inputs[CLOCK_INPUT].isConnected()) {
				const SdRatio& r = SD_RATIO[ratioIdx(getValue())];
				return m->period > 0.0 && m->sr > 0.f ? string::f("clock %s (%s a step)", r.name, sdTime((float)(r.mult * m->period / m->sr)).c_str())
				                                      : string::f("clock %s", r.name);
			}
			return sdTime(freeTime(getValue()));
		}
		void setDisplayValueString(std::string s) override {
			Stagger* m = static_cast<Stagger*>(module);
			if (m && m->inputs[CLOCK_INPUT].isConnected()) {
				for (int i = 0; i < SD_NRATIO; i++) if (s == SD_RATIO[i].name) setValue(i / (float)(SD_NRATIO - 1));
				return;
			}
			float v = std::atof(s.c_str());
			if (v <= 0.f) return;
			if (s.find("ms") != std::string::npos || (s.find('s') == std::string::npos && v > 1.25f)) v *= 0.001f;
			setValue(clamp(std::log(v / 0.0125f) / std::log(100.f), 0.f, 1.f));
		}
	};
	static int ratioIdx(float k) { return clamp((int)std::lround(k * (SD_NRATIO - 1)), 0, SD_NRATIO - 1); }
	static float freeTime(float k) { return 0.0125f * std::pow(100.f, k); }

	Stagger() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam<TimeQ>(TIME_PARAM, 0.f, 1.f, 0.5f, "Step length");
		getParamQuantity(TIME_PARAM)->description = "12.5 ms to 1.25 s, or a division or multiple of the clock when CLOCK is patched";
		configParam(TILT_PARAM, -1.f, 1.f, 0.f, "Tilt", " steps", 0.f, 12.f);
		getParamQuantity(TILT_PARAM)->description = "Right adds steps to the high harmonics, left adds them to the low ones";
		configParam(ODDEVEN_PARAM, -8.f, 8.f, 1.f, "Odd/even offset", " steps");
		getParamQuantity(ODDEVEN_PARAM)->snapEnabled = true;
		getParamQuantity(ODDEVEN_PARAM)->description = "Right adds steps to the even harmonics, left adds them to the odd ones";
		configParam(FEEDBACK_PARAM, 0.f, 1.f, 0.6f, "Feedback", "%", 0.f, 100.f);
		getParamQuantity(FEEDBACK_PARAM)->description = "Multiplied by each harmonic's own amount on the screen";
		configParam(BRIGHT_PARAM, 0.f, 1.f, 0.f, "Boost high harmonics", " dB at harmonic 16", 0.f, 24.f);
		configParam(MIX_PARAM, 0.f, 1.f, 0.7f, "Mix", "% wet", 0.f, 100.f);
		std::vector<std::string> names = {"Custom"};
		for (const SdSet& s : SD_SET) names.push_back(s.name);
		configSwitch(SELECT_PARAM, 0.f, SD_NSET, 1.f, "Harmonics sent to the delay", names);
		configParam(SHIFT_PARAM, -8.f, 8.f, 0.f, "Shift the selection", " harmonics");
		getParamQuantity(SHIFT_PARAM)->snapEnabled = true;
		configParam(WIDTH_PARAM, 0.05f, 1.f, 0.15f, "Filter width", " x the fundamental");
		getParamQuantity(WIDTH_PARAM)->description = "Narrow separates the harmonics, wide responds faster";
		configParam(SPREAD_PARAM, 0.f, 1.f, 0.f, "Spread", "%", 0.f, 100.f);
		getParamQuantity(SPREAD_PARAM)->description = "Pans the selected harmonics alternately left and right";
		configParam(TUNE_PARAM, -4.f, 4.f, 0.f, "Fundamental", " Hz", 2.f, dsp::FREQ_C4);
		configButton(NEW_PARAM, "New selection, times and feedback");
		configInput(TIME_INPUT, "Step length (up is shorter: 1V/oct, or 1V per clock ratio)");
		configInput(TILT_INPUT, "Tilt (±5V)");
		configInput(ODDEVEN_INPUT, "Odd/even offset (1V per step)");
		configInput(FEEDBACK_INPUT, "Feedback (10%/V; a poly cable sets each harmonic, channel 1 = harmonic 1)");
		configInput(BRIGHT_INPUT, "Boost high harmonics (10%/V)");
		configInput(MIX_INPUT, "Mix (10%/V)");
		configInput(SELECT_INPUT, "Selection (1V per set)");
		configInput(SHIFT_INPUT, "Shift the selection (1V per harmonic)");
		configInput(WIDTH_INPUT, "Filter width (10%/V)");
		configInput(SPREAD_INPUT, "Spread (10%/V)");
		configInput(VOCT_INPUT, "V/OCT of the note coming in");
		configInput(NEW_INPUT, "New trigger");
		configInput(INL_INPUT, "Left");
		configInput(INR_INPUT, "Right (copies left when unpatched)");
		configInput(CLOCK_INPUT, "Clock");
		configOutput(POLY_OUTPUT, "Echoes of each harmonic (16 channels)");
		configOutput(OUTL_OUTPUT, "Left");
		configOutput(OUTR_OUTPUT, "Right");
		rng = random::u32() | 1u;
		for (int i = 0; i < SD_N; i++) { stepsNow[i] = i % 2 ? 3 : 2; macro[i] = i % 2; timeNow[i] = fbNow[i] = echoNow[i] = inNow[i] = 0.f; }
		clearBank();
	}
	~Stagger() override { std::free(buf); }
	Stagger(const Stagger&) = delete;
	Stagger& operator=(const Stagger&) = delete;

	void clearBank() {
		for (auto& ch : ic) for (auto& st : ch) for (auto& s : st) for (float_4& v : s) v = 0.f;
		for (int g = 0; g < SD_G; g++) { a1[g] = a2[g] = a3[g] = bk[g] = 0.f; send[g] = sendTo[g] = solo[g] = soloTo[g] = bandPk[g] = 0.f; }
	}
	void setRate(float rate) {
		int n = 1;
		while (n < (int)(SD_TMAX * rate) + 64) n <<= 1;
		std::free(buf);
		buf = (float*)std::calloc((size_t)n * 2 * SD_N, sizeof(float));   // pages are only touched as the lines fill
		size = buf ? n : 0; mask = n - 1; now = 0;
		if (sr > 0.f) period *= rate / sr;
		if (loadSec > 0.0) { period = loadSec * rate; loadSec = 0.0; }
		sr = rate; seenEdge = false; odd = 0.0;
		for (Line& l : line) l = Line();
		clearBank();
		fresh = true; ctl = 0; f0 = 0.f;
	}
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		bars = Bars(); canGoBack = false; steady = sameDecay = false;
		silence();
	}
	// forget every echo
	void silence() {
		if (buf) std::memset(buf, 0, (size_t)size * 2 * SD_N * sizeof(float));
		for (Line& l : line) { l.quiet = 1 << 30; l.asleep = true; l.env = 0.f; }
	}

	float cv(int in, float perVolt) { return inputs[in].isConnected() ? inputs[in].getVoltage() * perVolt : 0.f; }

	// ── NEW ──
	// Three to seven harmonics, with those that are loud in the input more likely
	// to be chosen, and a time and a feedback for each.
	void makeNew() {
		before = bars;
		before.select = (int)std::lround(params[SELECT_PARAM].getValue());
		canGoBack = true;
		float w[SD_N], most = 0.f;
		for (int i = 0; i < SD_N; i++) most = std::max(most, inNow[i]);
		for (int i = 0; i < SD_N; i++) w[i] = 0.15f + (most > 0.01f ? std::sqrt(inNow[i] / most) : 1.f / std::sqrt(i + 1.f));
		static const int ST[8] = {1, 2, 3, 3, 4, 5, 6, 8};
		uint32_t m = 0;
		int k = 3 + (int)(u01() * 5.f);
		while (k > 0) {
			float sum = 0.f;
			for (int i = 0; i < SD_N; i++) if (!(m >> i & 1)) sum += w[i];
			float r = u01() * sum;
			int pick = 0;
			for (int i = 0; i < SD_N; i++) if (!(m >> i & 1)) { pick = i; r -= w[i]; if (r <= 0.f) break; }
			m |= 1u << pick;
			k--;
		}
		for (int i = 0; i < SD_N; i++) {
			bars.steps[i] = ST[(int)(u01() * 8.f) & 7];
			bars.fb[i] = 0.4f + 0.6f * u01();
		}
		bars.custom = m;
		params[SELECT_PARAM].setValue(0.f);
	}
	void goBack() {
		if (!canGoBack) return;
		Bars t = bars;
		t.select = (int)std::lround(params[SELECT_PARAM].getValue());
		bars = before; before = t;
		params[SELECT_PARAM].setValue((float)bars.select);
	}
	// The screen's numbers edit Custom, starting from the set in force.
	void setOn(int n, bool on) {
		if (setNow != 0 || params[SELECT_PARAM].getValue() != 0.f) { bars.custom = maskNow; params[SELECT_PARAM].setValue(0.f); setNow = 0; }
		if (on) bars.custom |= 1u << n; else bars.custom &= ~(1u << n);
		maskNow = bars.custom;
	}

	// ── every SD_CTL samples ──
	void tuneBank(float f, float wd) {
		if (f == f0 && wd == width && bankSr == sr) return;
		f0 = f; width = wd; bankSr = sr;
		float lim = std::min(20000.f, 0.45f * sr);
		for (int i = 0; i < SD_N; i++) {
			float n = i + 1.f, hz = n * f0, h = std::min(hz, lim) / sr * 0.5f;
			top[i] = clamp((lim - hz) / (0.15f * lim), 0.f, 1.f);
			float g = sfs::fastSin2Pi(h) / sfs::fastCos2Pi(h);
			float k = 1.f / std::max(0.5f, n / width);
			float d = 1.f / (1.f + g * (g + k));
			a1[i / 4].s[i % 4] = d; a2[i / 4].s[i % 4] = g * d; a3[i / 4].s[i % 4] = g * g * d; bk[i / 4].s[i % 4] = k;
		}
	}
	void control() {
		// time
		float k = params[TIME_PARAM].getValue(), tcv = cv(TIME_INPUT, 1.f);
		if (inputs[CLOCK_INPUT].isConnected() && period > 0.0) {
			float want = ratioIdx(k) - tcv;
			// a voltage halfway between two ratios stays with the one in force
			if (ratio < 0 || std::fabs(want - ratio) > 0.6f || tcv == 0.f) ratio = clamp((int)std::lround(want), 0, SD_NRATIO - 1);
			stepSec = SD_RATIO[ratio].mult * (float)(period / sr);
		}
		else { ratio = -1; stepSec = freeTime(k) * (tcv != 0.f ? std::exp2(-tcv) : 1.f); }
		stepSec = clamp(stepSec, 0.0005f, SD_TMAX);

		// the selection
		setNow = clamp((int)std::lround(params[SELECT_PARAM].getValue() + cv(SELECT_INPUT, 1.f)), 0, SD_NSET);
		uint32_t m = setNow ? SD_SET[setNow - 1].mask : bars.custom;
		int sh = ((int)std::lround(params[SHIFT_PARAM].getValue() + cv(SHIFT_INPUT, 1.f)) % SD_N + SD_N) % SD_N;
		m = ((m << sh) | (m >> (SD_N - sh))) & 0xFFFFu;
		maskNow = m;

		float f = dsp::FREQ_C4 * std::exp2(clamp(params[TUNE_PARAM].getValue() + cv(VOCT_INPUT, 1.f), -5.f, 6.f));
		tuneBank(f, clamp(params[WIDTH_PARAM].getValue() + cv(WIDTH_INPUT, 0.1f), 0.05f, 1.f));
		float late = 2.f / ((float)M_PI * width * f0) * sr;

		float tilt = clamp(params[TILT_PARAM].getValue() + cv(TILT_INPUT, 0.2f), -1.f, 1.f) * 12.f;
		int oe = clamp((int)std::lround(params[ODDEVEN_PARAM].getValue() + cv(ODDEVEN_INPUT, 1.f)), -8, 8);
		float bright = clamp(params[BRIGHT_PARAM].getValue() + cv(BRIGHT_INPUT, 0.1f), 0.f, 1.f);
		float spread = clamp(params[SPREAD_PARAM].getValue() + cv(SPREAD_INPUT, 0.1f), 0.f, 1.f);
		float fbK = params[FEEDBACK_PARAM].getValue();
		bool fbPoly = inputs[FEEDBACK_INPUT].getChannels() > 1;
		float fbCv = fbPoly ? 0.f : cv(FEEDBACK_INPUT, 0.1f);
		int solo1 = listen;
		int rank = 0;
		float gSlew = fresh ? 1.f : 0.03f;

		for (int i = 0; i < SD_N; i++) {
			Line& l = line[i];
			bool on = m >> i & 1;
			sendTo[i / 4].s[i % 4] = on ? bars.level[i] * top[i] * std::pow(i + 1.f, bright) : 0.f;
			soloTo[i / 4].s[i % 4] = i == solo1 ? top[i] * std::sqrt(i + 1.f) : 0.f;

			// time: whole steps, halved until they fit in the line
			float p = i / (float)(SD_N - 1);
			macro[i] = (int)std::lround(tilt >= 0.f ? tilt * p : -tilt * (1.f - p)) + (i % 2 ? std::max(oe, 0) : std::max(-oe, 0));
			stepsNow[i] = clamp(bars.steps[i] + macro[i], 1, SD_MAXSTEP);
			float sec = stepsNow[i] * stepSec;
			while (sec > SD_TMAX) sec *= 0.5f;
			sec = std::max(sec, 0.001f);
			timeNow[i] = sec;
			float want = sec * sr, tol = std::max(0.0003f * sr, 0.0005f * want);
			if (steady) {
				// a quarter of a cycle past a whole number of them, so that a held
				// note's repeats neither add up nor cancel
				float per = sr / ((i + 1.f) * f0);
				want = std::max((std::round(want / per - 0.25f) + 0.25f) * per, 1.25f * per);
				tol = std::max(1.f, 0.06f * per);
			}
			int T = clamp((int)std::lround(want), 2, size - 8);
			if (fresh) { l.T = l.Tn = T; l.tf = 1.f; }
			else if (l.tf >= 1.f && std::fabs((float)(T - l.T)) >= tol) {
				if (l.asleep) l.T = l.Tn = T; else { l.Tn = T; l.tf = 0.f; }
			}
			// where the band is written: `late` samples back, but never at or past the read
			int c = std::min((int)late, std::min(l.T, l.Tn) - 1);
			if (fresh || l.asleep) { l.c = l.cn = c; l.cf = 1.f; }
			else if (l.cf >= 1.f && std::abs(c - l.c) > 4) { l.cn = c; l.cf = 0.f; }

			// feedback
			float g = clamp(fbK + (fbPoly ? inputs[FEEDBACK_INPUT].getPolyVoltage(i) * 0.1f : fbCv), 0.f, 1.f) * bars.fb[i];
			if (sameDecay && g > 0.f && g < 1.f) g = std::pow(g, sec / (2.f * stepSec));
			fbNow[i] = g;
			l.g += (g - l.g) * gSlew;

			// pan: alternately left and right through the harmonics that are on. One
			// that is switched off stays where it was while its echoes finish
			if (on) l.side = rank++ & 1 ? 1.f : -1.f;
			float a = l.side * spread;
			l.glT = (float)M_SQRT2 * std::cos((a + 1.f) * (float)M_PI / 4.f);
			l.grT = (float)M_SQRT2 * std::sin((a + 1.f) * (float)M_PI / 4.f);
			l.monoT = 0.5f * spread;
			l.gl += (l.glT - l.gl) * gSlew; l.gr += (l.grT - l.gr) * gSlew; l.mono += (l.monoT - l.mono) * gSlew;

			// a line with nothing left in it is skipped until its band wakes it
			float in = bandPk[i / 4].s[i % 4];
			bool sounding = in * std::max(send[i / 4].s[i % 4], sendTo[i / 4].s[i % 4]) > 1e-5f;
			if (sounding || l.pk > 1e-5f) { l.quiet = 0; l.asleep = false; }
			else if (!l.asleep && (l.quiet += SD_CTL) > size + 64) { l.asleep = true; l.env = 0.f; }
			echoNow[i] = std::max(l.pk, echoNow[i] * 0.996f);
			inNow[i] = std::max(in * top[i], inNow[i] * 0.9985f);
			l.pk = 0.f;
		}
		for (float_4& b : bandPk) b = 0.f;
		float mx = clamp(params[MIX_PARAM].getValue() + cv(MIX_INPUT, 0.1f), 0.f, 1.f);
		dryTo = mx >= 1.f ? 0.f : std::cos(0.5f * (float)M_PI * mx);
		wetTo = mx <= 0.f ? 0.f : std::sin(0.5f * (float)M_PI * mx);
		if (fresh) {
			dry = dryTo; wet = wetTo;
			for (int g = 0; g < SD_G; g++) send[g] = sendTo[g];
		}
		fresh = false;
	}

	void clock() {
		if (!inputs[CLOCK_INPUT].isConnected()) { seenEdge = false; odd = 0.0; return; }
		sinceEdge += 1.0;
		if (!clockTrig.process(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f)) return;
		if (seenEdge && sinceEdge < 20.0 * sr) {
			// The gap across a stopped clock is not a tempo: an interval over twice
			// or under half the last has to come twice
			bool jump = period > 0.0 && (sinceEdge > 2.0 * period || sinceEdge < 0.5 * period);
			if (!jump || (odd > 0.0 && std::fabs(sinceEdge - odd) < 0.1 * odd)) { period = sinceEdge; odd = 0.0; }
			else odd = sinceEdge;
		}
		seenEdge = true;
		sinceEdge = 0.0;
	}

	float_4 filter(int ch, int g, float_4 x) {
		for (int s = 0; s < 2; s++) {
			float_4 &i1 = ic[ch][s][0][g], &i2 = ic[ch][s][1][g];
			// the gain goes on the input, where the state smooths a change of WIDTH
			float_4 v3 = bk[g] * x - i2;
			float_4 v1 = a1[g] * i1 + a2[g] * v3;
			float_4 v2 = i2 + a2[g] * i1 + a3[g] * v3;
			i1 = 2.f * v1 - i1;
			i2 = 2.f * v2 - i2;
			x = v1;
		}
		return x;
	}

	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sr) setRate(args.sampleRate);
		if (!buf) return;
		clock();
		if (newTrig.process(inputs[NEW_INPUT].getVoltage(), 0.1f, 1.f) | newBtn.process(params[NEW_PARAM].getValue() > 0.5f)) makeNew();
		if (ctl <= 0) { ctl = SD_CTL; control(); }
		ctl--;

		float inL = inputs[INL_INPUT].getVoltageSum();
		bool stereo = inputs[INR_INPUT].isConnected();
		float inR = stereo ? inputs[INR_INPUT].getVoltageSum() : inL;
		if (!std::isfinite(inL)) inL = 0.f;
		if (!std::isfinite(inR)) inR = 0.f;

		// the bank, skipped once two seconds of silence have rung out of it
		if (std::fabs(inL) > 1e-6f || std::fabs(inR) > 1e-6f) inQuiet = 0; else inQuiet++;
		float_4 bl[SD_G], br[SD_G];
		float listenL = 0.f, listenR = 0.f;
		const float slew = 200.f * args.sampleTime;       // 5 ms
		if (inQuiet < (int64_t)(2.f * sr)) {
			for (int g = 0; g < SD_G; g++) {
				bl[g] = filter(0, g, inL);
				if (stereo) br[g] = filter(1, g, inR);
				else {
					br[g] = bl[g];
					for (int s = 0; s < 2; s++) { ic[1][s][0][g] = ic[0][s][0][g]; ic[1][s][1][g] = ic[0][s][1][g]; }
				}
				bandPk[g] = simd::fmax(bandPk[g], simd::fmax(simd::fabs(bl[g]), simd::fabs(br[g])));
			}
		}
		else for (int g = 0; g < SD_G; g++) bl[g] = br[g] = 0.f;
		bool listening = listen >= 0;
		soloAll += ((listening ? 1.f : 0.f) - soloAll) * slew;
		if (listening || soloAll > 1e-4f) for (int g = 0; g < SD_G; g++) {
			solo[g] += (soloTo[g] - solo[g]) * slew;
			float_4 l = bl[g] * solo[g], r = br[g] * solo[g];
			listenL += l.s[0] + l.s[1] + l.s[2] + l.s[3]; listenR += r.s[0] + r.s[1] + r.s[2] + r.s[3];
		}
		for (int g = 0; g < SD_G; g++) {
			send[g] += (sendTo[g] - send[g]) * slew;
			bl[g] *= send[g]; br[g] *= send[g];
		}

		// the lines
		float wL = 0.f, wR = 0.f;
		bool poly = outputs[POLY_OUTPUT].isConnected();
		const float dT = args.sampleTime / SD_FADE, envFall = 1.f - 20.f * args.sampleTime;   // 50 ms
		now = (now + 1) & mask;
		for (int i = 0; i < SD_N; i++) {
			Line& l = line[i];
			if (l.asleep) { if (poly) outputs[POLY_OUTPUT].setVoltage(0.f, i); continue; }
			float* b = buf + (size_t)i * 2 * size;
			// every line has its own place in its ring, or sixteen reads a power of
			// two apart evict one another from the cache
			int at = (now + i * 1031) & mask;
			const float* a = b + 2 * ((at - l.T) & mask);
			float yl = a[0], yr = a[1];
			if (l.tf < 1.f) {
				const float* n = b + 2 * ((at - l.Tn) & mask);
				float k = l.tf * l.tf * (3.f - 2.f * l.tf);
				yl += (n[0] - yl) * k; yr += (n[1] - yr) * k;
				if ((l.tf += dT) >= 1.f) { l.tf = 1.f; l.T = l.Tn; }
			}
			float mag = std::max(std::fabs(yl), std::fabs(yr));
			l.env = std::max(mag, l.env * envFall);
			// turned down over 10 ms rather than clipped, so a band stays a sine
			l.duck += ((l.env > SD_CEIL ? SD_CEIL / l.env : 1.f) - l.duck) * 0.5f * slew;
			float g = l.g * l.duck;
			b[2 * at] = yl * g; b[2 * at + 1] = yr * g;
			float fl = bl[i / 4].s[i % 4], fr = br[i / 4].s[i % 4];
			float* w = b + 2 * ((at - l.c) & mask);
			if (l.cf < 1.f) {
				float* w2 = b + 2 * ((at - l.cn) & mask);
				float k = l.cf * l.cf * (3.f - 2.f * l.cf);
				w[0] += fl * (1.f - k); w[1] += fr * (1.f - k);
				w2[0] += fl * k; w2[1] += fr * k;
				if ((l.cf += dT) >= 1.f) { l.cf = 1.f; l.c = l.cn; }
			}
			else { w[0] += fl; w[1] += fr; }
			l.pk = std::max(l.pk, mag);
			float d = (yr - yl) * l.mono;
			float ol = (yl + d) * l.gl, orr = (yr - d) * l.gr;
			wL += ol; wR += orr;
			if (poly) outputs[POLY_OUTPUT].setVoltage(0.5f * (yl + yr), i);
		}
		if (poly) outputs[POLY_OUTPUT].setChannels(SD_N);

		dry += (dryTo - dry) * slew; wet += (wetTo - wet) * slew;
		float oL = inL * dry + sfs::softClip(wL, 8.f, 4.f) * wet, oR = inR * dry + sfs::softClip(wR, 8.f, 4.f) * wet;
		if (soloAll > 1e-4f) { oL += (listenL - oL) * soloAll; oR += (listenR - oR) * soloAll; }
		outputs[OUTL_OUTPUT].setVoltage(oL);
		outputs[OUTR_OUTPUT].setVoltage(oR);
	}

	json_t* dataToJson() override {
		json_t* r = json_object();
		json_t *s = json_array(), *f = json_array(), *l = json_array();
		for (int i = 0; i < SD_N; i++) {
			json_array_append_new(s, json_integer(bars.steps[i]));
			json_array_append_new(f, json_real(bars.fb[i]));
			json_array_append_new(l, json_real(bars.level[i]));
		}
		json_object_set_new(r, "steps", s);
		json_object_set_new(r, "feedback", f);
		json_object_set_new(r, "level", l);
		json_object_set_new(r, "custom", json_integer(bars.custom));
		json_object_set_new(r, "steady", json_boolean(steady));
		json_object_set_new(r, "sameDecay", json_boolean(sameDecay));
		if (period > 0.0 && sr > 0.f) json_object_set_new(r, "clockSec", json_real(period / sr));
		return r;
	}
	void dataFromJson(json_t* r) override {
		json_t *s = json_object_get(r, "steps"), *f = json_object_get(r, "feedback"), *l = json_object_get(r, "level");
		for (int i = 0; i < SD_N; i++) {
			if (json_t* j = json_array_get(s, i)) bars.steps[i] = clamp((int)json_integer_value(j), 1, SD_MAXSTEP);
			if (json_t* j = json_array_get(f, i)) bars.fb[i] = clamp((float)json_number_value(j), 0.f, 1.f);
			if (json_t* j = json_array_get(l, i)) bars.level[i] = clamp((float)json_number_value(j), 0.f, 1.f);
		}
		if (json_t* j = json_object_get(r, "custom")) bars.custom = (uint32_t)json_integer_value(j) & 0xFFFFu;
		if (json_t* j = json_object_get(r, "steady")) steady = json_boolean_value(j);
		if (json_t* j = json_object_get(r, "sameDecay")) sameDecay = json_boolean_value(j);
		if (json_t* j = json_object_get(r, "clockSec")) {
			double sec = clamp((float)json_number_value(j), 0.f, 20.f);
			loadSec = sec;
		}
	}
};

// The thumbnail: a low note with its harmonics on different steps. Run at a low
// rate, which is enough for sixteen harmonics of 110 Hz.
static Stagger* staggerPreview() {
	Stagger* m = new Stagger();
	const float rate = 8000.f;
	static const int S[SD_N] = {2, 3, 4, 6, 3, 5, 8, 4, 6, 9, 5, 7, 11, 8, 6, 12};
	for (int i = 0; i < SD_N; i++) { m->bars.steps[i] = S[i]; m->bars.level[i] = 1.f; }
	m->bars.custom = 0x5B7Fu;
	m->params[Stagger::SELECT_PARAM].setValue(0.f);
	m->params[Stagger::ODDEVEN_PARAM].setValue(0.f);
	m->params[Stagger::TUNE_PARAM].setValue(-1.25f);
	m->params[Stagger::BRIGHT_PARAM].setValue(0.7f);
	m->params[Stagger::TIME_PARAM].setValue(0.3f);
	sfs::previewConnect(m->inputs[Stagger::INL_INPUT], 1);
	int64_t frame = 0;
	Module::ProcessArgs a = sfs::previewArgs(0, rate);
	float ph = 0.f;
	for (int i = 0; i < (int)(0.7f * rate); i++) {
		ph += 110.f / rate; ph -= std::floor(ph);
		m->inputs[Stagger::INL_INPUT].setVoltage(i < 0.35f * rate ? 10.f * ph - 5.f : 0.f);
		a.frame = frame++;
		m->process(a);
	}
	return m;
}
SFS_PREVIEW(Stagger, staggerPreview);

// ── the screen ──
// A column for each harmonic. The tabs choose what its bar shows and what
// dragging edits; the numbers under the bars switch harmonics on and off
// whichever tab is open.
struct StaggerDisplay : OpaqueWidget {
	Stagger* module = nullptr;
	sfs::PreviewInstance<Stagger> preview;
	std::shared_ptr<Font> font;
	enum { TIME, FEEDBACK, LEVEL, LISTEN, TABS };
	int tab = TIME;
	int hover = -1, last = -1;
	float lastY = 0.f;
	enum { NONE, BARS, NUMBERS, SOLO } drag = NONE;
	bool paint = false;
	Vec at;
	json_t* oldJ = nullptr;
	~StaggerDisplay() override { if (oldJ) json_decref(oldJ); }

	void step() override { preview.step(); OpaqueWidget::step(); }
	float x0() const { return mm2px(2.5f); }
	float cw() const { return (box.size.x - 2.f * x0()) / SD_N; }
	float y0() const { return mm2px(7.6f); }
	float y1() const { return box.size.y - mm2px(10.2f); }
	float nh() const { return mm2px(4.f); }
	int colAt(float x) const { return clamp((int)std::floor((x - x0()) / cw()), 0, SD_N - 1); }
	float tabX(int t) const { static const float X[TABS + 1] = {2.5f, 10.5f, 23.f, 32.1f, 41.f}; return mm2px(X[t]); }

	void begin() { if (oldJ) json_decref(oldJ); oldJ = APP && APP->engine ? APP->engine->moduleToJson(module) : nullptr; }
	void commit(const char* what) {
		if (!oldJ) return;
		history::ModuleChange* h = new history::ModuleChange;
		h->name = what;
		h->moduleId = module->id;
		h->oldModuleJ = oldJ;
		h->newModuleJ = APP->engine->moduleToJson(module);
		oldJ = nullptr;
		APP->history->push(h);
	}
	void setBar(int i, float y) {
		if (i < 0 || i >= SD_N) return;
		float v = clamp((y1() - y) / (y1() - y0()), 0.f, 1.f);
		if (tab == TIME) {
			// the bar shows the steps as heard, so what TILT and ODD/EVEN add comes off
			int s = clamp((int)std::ceil(v * SD_MAXSTEP), 1, SD_MAXSTEP);
			module->bars.steps[i] = clamp(s - module->macro[i], 1, SD_MAXSTEP);
		}
		else if (tab == FEEDBACK) module->bars.fb[i] = v > 0.98f ? 1.f : v;
		else if (tab == LEVEL) module->bars.level[i] = v > 0.98f ? 1.f : v;
	}
	void press(Vec p) {
		last = colAt(p.x); lastY = p.y;
		if (drag == SOLO) module->listen = last;
		else if (drag == NUMBERS) module->setOn(last, paint);
		else if (drag == BARS) setBar(last, p.y);
	}
	void moveTo(Vec p) {
		int c = colAt(p.x);
		if (drag == SOLO) module->listen = c;
		else {
			// a fast drag crosses several columns in one event
			int d = c > last ? 1 : -1, n = std::abs(c - last);
			for (int k = n ? 1 : 0; k <= n; k++) {
				float y = n ? lastY + (p.y - lastY) * k / n : p.y;
				if (drag == NUMBERS) module->setOn(last + d * k, paint); else setBar(last + d * k, y);
			}
		}
		last = c; lastY = p.y; hover = c;
	}
	void onButton(const ButtonEvent& e) override {
		if (!module) { OpaqueWidget::onButton(e); return; }
		if (e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_PRESS) {
			e.consume(this);
			drag = NONE;
			if (e.pos.y < mm2px(6.f)) {
				for (int t = 0; t < TABS; t++) if (e.pos.x >= tabX(t) - mm2px(1.f) && e.pos.x < tabX(t + 1) - mm2px(1.f)) tab = t;
				return;
			}
			at = e.pos;
			if (e.pos.y > y1() + mm2px(0.4f)) {
				if (e.pos.y > y1() + nh() + mm2px(1.4f)) return;
				begin(); drag = NUMBERS; paint = !(module->maskNow >> colAt(e.pos.x) & 1);
			}
			else if (tab == LISTEN) drag = SOLO;
			else { begin(); drag = BARS; }
			press(e.pos);
			return;
		}
		if (e.button == GLFW_MOUSE_BUTTON_RIGHT && e.action == GLFW_PRESS) {
			e.consume(this);
			ui::Menu* menu = createMenu();
			shapes(menu);
			return;
		}
		OpaqueWidget::onButton(e);
	}
	void onDragMove(const DragMoveEvent& e) override {
		if (!module || drag == NONE) return;
		at = at.plus(e.mouseDelta.div(getAbsoluteZoom()));
		moveTo(at);
	}
	void onDragEnd(const DragEndEvent& e) override {
		if (module) {
			module->listen = -1;
			if (drag == BARS) commit(tab == TIME ? "edit harmonic times" : tab == FEEDBACK ? "edit harmonic feedback" : "edit harmonic levels");
			if (drag == NUMBERS) commit("select harmonics");
		}
		drag = NONE;
	}
	void onDoubleClick(const DoubleClickEvent& e) override {
		// the first click of the two moved the bar; the second puts it back to where a new one starts
		if (!module || drag != BARS || last < 0) return;
		if (tab == TIME) module->bars.steps[last] = 2;
		if (tab == FEEDBACK) module->bars.fb[last] = 1.f;
		if (tab == LEVEL) module->bars.level[last] = 1.f;
	}
	void onHover(const HoverEvent& e) override {
		hover = e.pos.y >= y0() && e.pos.y <= y1() + nh() + mm2px(1.4f) ? colAt(e.pos.x) : -1;
		OpaqueWidget::onHover(e);
	}
	void onLeave(const LeaveEvent& e) override { hover = -1; OpaqueWidget::onLeave(e); }

	// ready-made shapes, in the screen's menu and the module's
	void shapes(ui::Menu* menu) {
		Stagger* m = module;
		auto edit = [=](const char* what, std::function<void(int)> f) {
			begin();
			for (int i = 0; i < SD_N; i++) f(i);
			commit(what);
		};
		menu->addChild(createSubmenuItem("Times", "", [=](ui::Menu* s) {
			s->addChild(createMenuItem("2 steps each", "", [=]() { edit("set times", [=](int i) { m->bars.steps[i] = 2; }); }));
			s->addChild(createMenuItem("As many steps as the harmonic's number", "", [=]() { edit("set times", [=](int i) { m->bars.steps[i] = i + 1; }); }));
			s->addChild(createMenuItem("The same in reverse", "", [=]() { edit("set times", [=](int i) { m->bars.steps[i] = SD_N - i; }); }));
			s->addChild(createMenuItem("2, 3, 4, 5, repeated", "", [=]() { edit("set times", [=](int i) { m->bars.steps[i] = 2 + i % 4; }); }));
			s->addChild(createMenuItem("One step longer every octave", "", [=]() { edit("set times", [=](int i) { m->bars.steps[i] = 1 + (int)std::floor(std::log2(i + 1.f) + 1e-4f); }); }));
			s->addChild(createMenuItem("Random", "", [=]() { edit("set times", [=](int i) { m->bars.steps[i] = 1 + (int)(random::uniform() * 8.f); }); }));
		}));
		menu->addChild(createSubmenuItem("Feedback", "", [=](ui::Menu* s) {
			s->addChild(createMenuItem("The same for every harmonic", "", [=]() { edit("set feedback", [=](int i) { m->bars.fb[i] = 1.f; }); }));
			s->addChild(createMenuItem("Less for high harmonics", "", [=]() { edit("set feedback", [=](int i) { m->bars.fb[i] = 1.f - 0.8f * i / (SD_N - 1); }); }));
			s->addChild(createMenuItem("Less for low harmonics", "", [=]() { edit("set feedback", [=](int i) { m->bars.fb[i] = 0.2f + 0.8f * i / (SD_N - 1); }); }));
			s->addChild(createMenuItem("Random", "", [=]() { edit("set feedback", [=](int i) { m->bars.fb[i] = 0.3f + 0.7f * random::uniform(); }); }));
		}));
		menu->addChild(createMenuItem("All levels to full", "", [=]() { edit("set levels", [=](int i) { m->bars.level[i] = 1.f; }); }));
		menu->addChild(createMenuItem("Go back to before NEW", "", [=]() { begin(); m->goBack(); commit("go back to before NEW"); }, !m->canGoBack));
	}

	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, mm2px(1.27f));
		nvgFillColor(args.vg, sfs::SCREEN_BG);
		nvgFill(args.vg);
	}
	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer == 1) {
			Stagger* live = module;
			if (!module) module = preview.get(staggerPreview);
			if (module) paintScreen(args.vg);
			module = live;
		}
		OpaqueWidget::drawLayer(args, layer);
	}
	static std::string lasts(float g, float sec) {
		if (g <= 0.001f) return "one echo";
		if (g >= 0.9995f) return "never fades";
		float t = sec * -40.f / (20.f * std::log10(g));       // to 40 dB down
		return t < 10.f ? string::f("fades in %.1f s", t) : string::f("fades in %.0f s", t);
	}
	void paintScreen(NVGcontext* vg) {
		Stagger* m = module;
		if (!font || font->handle < 0) font = sfs::screenFontFace();
		if (!font || font->handle < 0) return;
		const float W = box.size.x, H = box.size.y, X0 = x0(), C = cw(), Y0 = y0(), Y1 = y1(), gap = mm2px(0.45f);
		sfs::screenFont(vg, font);
		nvgSave(vg);
		nvgScissor(vg, 0, 0, W, H);

		static const char* NAME[TABS] = {"TIME", "FEEDBACK", "LEVEL", "LISTEN"};
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		for (int t = 0; t < TABS; t++) {
			nvgFillColor(vg, t == tab ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM);
			nvgText(vg, tabX(t), mm2px(4.2f), NAME[t], NULL);
			if (t == tab) {
				nvgBeginPath(vg);
				nvgRect(vg, tabX(t), mm2px(5.1f), nvgTextBounds(vg, 0, 0, NAME[t], NULL, NULL), mm2px(0.3f));
				nvgFillColor(vg, sfs::SCREEN_BLUE); nvgFill(vg);
			}
		}
		std::string st = sdTime(m->stepSec) + " a step";
		if (m->ratio >= 0) st = string::f("CLOCK %s  ", SD_RATIO[m->ratio].name) + st;
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, m->ratio >= 0 ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM);
		nvgText(vg, W - X0, mm2px(4.2f), st.c_str(), NULL);

		// a rule every four steps on TIME, every quarter otherwise
		for (int k = 1; k <= 4; k++) {
			float y = Y1 - (Y1 - Y0) * k / 4.f;
			nvgBeginPath(vg); nvgMoveTo(vg, X0, y); nvgLineTo(vg, W - X0, y);
			nvgStrokeColor(vg, sfs::SCREEN_PURP); nvgStrokeWidth(vg, 0.6f); nvgStroke(vg);
		}
		int solo = m->listen;
		for (int i = 0; i < SD_N; i++) {
			float x = X0 + i * C + gap, w = C - 2.f * gap;
			bool on = m->maskNow >> i & 1;
			// how loud this harmonic's echoes are now, over 48 dB
			float e = clamp(1.f + 20.f * std::log10(std::max(m->echoNow[i], 1e-6f) / 4.f) / 48.f, 0.f, 1.f);
			float in = clamp(1.f + 20.f * std::log10(std::max(m->inNow[i], 1e-6f) / 5.f) / 60.f, 0.f, 1.f);
			float h = tab == TIME ? m->stepsNow[i] / (float)SD_MAXSTEP : tab == FEEDBACK ? m->fbNow[i] : tab == LEVEL ? m->bars.level[i] : in;
			NVGcolor col = nvgLerpRGBA(on ? sfs::SCREEN_DEEP : sfs::SCREEN_PURP, on ? sfs::SCREEN_BLUE : sfs::SCREEN_PMID, 0.35f + 0.65f * e);
			if (tab == LISTEN) col = i == solo ? sfs::SCREEN_HOT : on ? sfs::SCREEN_BLUE : sfs::SCREEN_PMID;
			float bh = std::max(h * (Y1 - Y0), 0.8f);
			nvgBeginPath(vg); nvgRect(vg, x, Y1 - bh, w, bh);
			nvgFillColor(vg, col); nvgFill(vg);
			if (tab != LISTEN && e > 0.01f) {
				// the echo level, rising up the bar
				nvgBeginPath(vg); nvgRect(vg, x, Y1 - bh * e, w, mm2px(0.45f));
				nvgFillColor(vg, sfs::SCREEN_HOT); nvgFill(vg);
			}
			if (tab == FEEDBACK) {
				// the harmonic's own share of the knob
				float y = Y1 - m->bars.fb[i] * (Y1 - Y0);
				nvgBeginPath(vg); nvgRect(vg, x, y, w, mm2px(0.3f));
				nvgFillColor(vg, on ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM); nvgFill(vg);
			}
			sfs::screenFont(vg, font, sfs::TYPE_SCREEN_SMALL);
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BASELINE);
			if (tab == TIME) {
				nvgFillColor(vg, on ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM);
				bool inside = bh > (Y1 - Y0) - mm2px(2.4f);
				nvgText(vg, x + 0.5f * w, inside ? Y1 - bh + mm2px(1.9f) : Y1 - bh - mm2px(0.6f), string::f("%d", m->stepsNow[i]).c_str(), NULL);
			}
			// the switch: its number, lit when on, with the input's level along the foot
			float ny = Y1 + mm2px(1.f);
			nvgBeginPath(vg); nvgRoundedRect(vg, x, ny, w, nh(), mm2px(0.4f));
			nvgFillColor(vg, on ? sfs::SCREEN_DEEP : sfs::SCREEN_PURP); nvgFill(vg);
			if (in > 0.f) {
				nvgBeginPath(vg); nvgRect(vg, x, ny + nh() - mm2px(0.5f), w * in, mm2px(0.5f));
				nvgFillColor(vg, sfs::SCREEN_BLUE); nvgFill(vg);
			}
			if (i == hover) {
				nvgBeginPath(vg); nvgRoundedRect(vg, x, ny, w, nh(), mm2px(0.4f));
				nvgStrokeColor(vg, sfs::SCREEN_TEXT); nvgStrokeWidth(vg, 0.8f); nvgStroke(vg);
			}
			sfs::screenFont(vg, font);
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, on ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM);
			nvgText(vg, x + 0.5f * w, ny + mm2px(2.75f), string::f("%d", i + 1).c_str(), NULL);
		}

		// the foot: the harmonic under the mouse, or the selection
		float fy = H - mm2px(1.7f);
		std::string s;
		if (hover >= 0) {
			int i = hover;
			float hz = (i + 1) * m->f0;
			if (tab == LISTEN) s = string::f("%d: %.0f Hz. Hold the mouse to hear it alone", i + 1, hz);
			else if (tab == LEVEL) s = string::f("%d: %.0f Hz, level %.0f%%", i + 1, hz, 100.f * m->bars.level[i]);
			else s = string::f("%d: %s, feedback %.0f%%, %s", i + 1, sdTime(m->timeNow[i]).c_str(), 100.f * m->fbNow[i], lasts(m->fbNow[i], m->timeNow[i]).c_str());
		}
		else s = m->setNow ? SD_SET[m->setNow - 1].name : "Custom";
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, sfs::SCREEN_TEXT);
		nvgText(vg, X0, fy, s.c_str(), NULL);
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, sfs::SCREEN_DIM);
		static const char* NOTE[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
		if (m->f0 > 0.f) {
			int k = (int)std::lround(12.f * std::log2(m->f0 / dsp::FREQ_C4)) + 48;
			nvgText(vg, W - X0, fy, string::f("%.1f Hz  %s%d", m->f0, NOTE[((k % 12) + 12) % 12], (int)std::floor(k / 12.f)).c_str(), NULL);
		}
		nvgRestore(vg);
	}
};

// ── the panel ── 20HP
static const float SD_SX = 5.08f, SD_SY = 10.16f, SD_SW = 91.44f, SD_SH = 43.18f;
static const float SD_X[6] = {11.43f, 27.178f, 42.926f, 58.674f, 74.422f, 90.17f};
static const float SD_Y1 = 64.77f, SD_Y1J = 76.2f;
static const float SD_Y2 = 92.71f, SD_Y2J = 104.14f;
static const float SD_RULE = 81.915f;
static const float SD_FX[6] = {11.43f, 22.86f, 34.29f, 66.04f, 78.105f, 90.17f};
static const float SD_YF = 120.015f;

struct StaggerWidget : ModuleWidget {
	StaggerDisplay* disp = nullptr;
	StaggerWidget(Stagger* module) {
		setModule(module);
		setPanel(sfs::themedPanel("stagger"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("STAGGER");

		disp = new StaggerDisplay();
		disp->module = module;
		disp->box.pos = mm2px(Vec(SD_SX, SD_SY));
		disp->box.size = mm2px(Vec(SD_SW, SD_SH));
		addChild(disp);

		// the delay
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[0], SD_Y1)), module, Stagger::TIME_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[0], SD_Y1J)), module, Stagger::TIME_INPUT));
		lbl->rogan(SD_X[0], SD_Y1, "TIME");
		lbl->link(SD_X[0], SD_Y1, SD_X[0], SD_Y1J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[1], SD_Y1)), module, Stagger::ODDEVEN_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[1], SD_Y1J)), module, Stagger::ODDEVEN_INPUT));
		lbl->rogan(SD_X[1], SD_Y1, "ODD/EVEN");
		lbl->zeroMark(SD_X[1], SD_Y1, 5.315f);
		lbl->link(SD_X[1], SD_Y1, SD_X[1], SD_Y1J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[2], SD_Y1)), module, Stagger::TILT_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[2], SD_Y1J)), module, Stagger::TILT_INPUT));
		lbl->rogan(SD_X[2], SD_Y1, "TILT");
		lbl->zeroMark(SD_X[2], SD_Y1, 5.315f);
		lbl->link(SD_X[2], SD_Y1, SD_X[2], SD_Y1J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[3], SD_Y1)), module, Stagger::FEEDBACK_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[3], SD_Y1J)), module, Stagger::FEEDBACK_INPUT));
		lbl->rogan(SD_X[3], SD_Y1, "FEEDBACK");
		lbl->link(SD_X[3], SD_Y1, SD_X[3], SD_Y1J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[4], SD_Y1)), module, Stagger::BRIGHT_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[4], SD_Y1J)), module, Stagger::BRIGHT_INPUT));
		lbl->rogan(SD_X[4], SD_Y1, "BRIGHT");
		lbl->link(SD_X[4], SD_Y1, SD_X[4], SD_Y1J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[5], SD_Y1)), module, Stagger::MIX_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[5], SD_Y1J)), module, Stagger::MIX_INPUT));
		lbl->rogan(SD_X[5], SD_Y1, "MIX");
		lbl->link(SD_X[5], SD_Y1, SD_X[5], SD_Y1J);
		lbl->divider(SD_SX, SD_RULE, SD_SX + SD_SW, SD_RULE);

		// which harmonics, and where they are
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[0], SD_Y2)), module, Stagger::SELECT_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[0], SD_Y2J)), module, Stagger::SELECT_INPUT));
		lbl->rogan(SD_X[0], SD_Y2, "SELECT");
		lbl->link(SD_X[0], SD_Y2, SD_X[0], SD_Y2J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[1], SD_Y2)), module, Stagger::SHIFT_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[1], SD_Y2J)), module, Stagger::SHIFT_INPUT));
		lbl->rogan(SD_X[1], SD_Y2, "SHIFT");
		lbl->zeroMark(SD_X[1], SD_Y2, 5.315f);
		lbl->link(SD_X[1], SD_Y2, SD_X[1], SD_Y2J);
		addParam(createParamCentered<VCVButton>(mm2px(Vec(SD_X[2], SD_Y2)), module, Stagger::NEW_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[2], SD_Y2J)), module, Stagger::NEW_INPUT));
		lbl->rogan(SD_X[2], SD_Y2, "NEW");
		lbl->link(SD_X[2], SD_Y2, SD_X[2], SD_Y2J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[3], SD_Y2)), module, Stagger::SPREAD_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[3], SD_Y2J)), module, Stagger::SPREAD_INPUT));
		lbl->rogan(SD_X[3], SD_Y2, "SPREAD");
		lbl->link(SD_X[3], SD_Y2, SD_X[3], SD_Y2J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[4], SD_Y2)), module, Stagger::WIDTH_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[4], SD_Y2J)), module, Stagger::WIDTH_INPUT));
		lbl->rogan(SD_X[4], SD_Y2, "WIDTH");
		lbl->link(SD_X[4], SD_Y2, SD_X[4], SD_Y2J);
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SD_X[5], SD_Y2)), module, Stagger::TUNE_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_X[5], SD_Y2J)), module, Stagger::VOCT_INPUT));
		lbl->rogan(SD_X[5], SD_Y2, "V/OCT");
		lbl->link(SD_X[5], SD_Y2, SD_X[5], SD_Y2J);

		// the foot: inputs left, outputs on the plate
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_FX[0], SD_YF)), module, Stagger::INL_INPUT));
		lbl->jack(SD_FX[0], SD_YF, "IN L");
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_FX[1], SD_YF)), module, Stagger::INR_INPUT));
		lbl->jack(SD_FX[1], SD_YF, "IN R");
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SD_FX[2], SD_YF)), module, Stagger::CLOCK_INPUT));
		lbl->jack(SD_FX[2], SD_YF, "CLOCK");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SD_FX[3], SD_YF)), module, Stagger::POLY_OUTPUT));
		lbl->jackOnPlate(SD_FX[3], SD_YF, "POLY");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SD_FX[4], SD_YF)), module, Stagger::OUTL_OUTPUT));
		lbl->jackOnPlate(SD_FX[4], SD_YF, "OUT L");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SD_FX[5], SD_YF)), module, Stagger::OUTR_OUTPUT));
		lbl->jackOnPlate(SD_FX[5], SD_YF, "OUT R");
	}

	void appendContextMenu(Menu* menu) override {
		Stagger* m = dynamic_cast<Stagger*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		disp->shapes(menu);
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Repeats of a held note", {"May add up or cancel", "Steady level (V/OCT must match the note exactly)"},
			[=]() { return m->steady ? 1 : 0; }, [=](size_t i) { m->steady = i == 1; }));
		menu->addChild(createIndexSubmenuItem("Feedback sets", {"The level of each repeat (longer times last longer)", "How long every harmonic lasts"},
			[=]() { return m->sameDecay ? 1 : 0; }, [=](size_t i) { m->sameDecay = i == 1; }));
	}
};

Model* modelStagger = createModel<Stagger, StaggerWidget>("Stagger");
