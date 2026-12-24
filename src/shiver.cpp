// =============================================================================
// Shiver: a waterphone. Rods of different lengths stand round the rim of a
// steel pan with water in it, and are struck or bowed. The water swings about as
// the pan is tilted, and bends what is ringing.
//
// A gate strikes or bows the rod whose note is nearest V/OCT, or with V/OCT
// unpatched the one at the front; AROUND goes on round the rim from there, so the
// arrangement of the rods decides what a sweep of it plays. HEIGHT is how far up
// the rod, which decides which of its partials a bow sounds.
//
// The sound is src/shiver-engine.hpp. Design: docs/shiver-design.md.
// =============================================================================
#include "plugin.hpp"
#include "panel-style.hpp"
#include "preview.hpp"
#include "scales.hpp"
#include "scale-bus.hpp"
#include "root-cv.hpp"
#include "waveguide.hpp"
#include "peak-limiter.hpp"
#include "shiver-engine.hpp"
#include "solid-view.hpp"
#include <atomic>
#include <cmath>
#include <string>

static const int OH_NR = shiver::NR;
static const float OH_GAIN = 6.f;                 // volts for one unit of the engine
static const float OH_TILT = 0.6f;                // the most TILT leans it, radians
static const char* const OH_NOTES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

struct Shiver : Module {
	enum ParamId {
		SIZE_PARAM, RODS_PARAM, ORDER_PARAM, TUNING_PARAM, ROOT_PARAM, SCALE_PARAM,
		WATER_PARAM, TILTX_PARAM, TILTY_PARAM, SWAY_PARAM, BEND_PARAM, RING_PARAM,
		MALLET_PARAM, BOW_PARAM, HEIGHT_PARAM, AROUND_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		SIZE_INPUT, RODS_INPUT, ORDER_INPUT, TUNING_INPUT, ROOT_INPUT, SCALE_INPUT,
		WATER_INPUT, TILTX_INPUT, TILTY_INPUT, SWAY_INPUT, BEND_INPUT, RING_INPUT,
		MALLET_INPUT, BOW_INPUT, HEIGHT_INPUT, AROUND_INPUT,
		VOCT_INPUT, STRIKE_INPUT, BOWGATE_INPUT, VEL_INPUT, TAP_INPUT, RUB_INPUT,
		INPUTS_LEN
	};
	enum OutputId { WATERX_OUTPUT, WATERY_OUTPUT, LEFT_OUTPUT, RIGHT_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	shiver::Engine eng;
	sfs::PeakLimiter limiter;
	dsp::SchmittTrigger strikeTrig[16], bowTrig[16], tapTrig, rubTrig;
	int ctl = 0;
	int rootCv = sfs::ROOT_CV_VOCT;
	uint32_t seed = 1;

	// from the drawing
	std::atomic<uint32_t> clicked{0};                // a bit for each rod to strike
	std::atomic<int> taps{0}, mouseBow{-1};
	bool stripStrikes = false;                       // the strip strikes rods rather than bowing them
	std::atomic<float> mouseAt{0.5f};
	int tapsSeen = 0;
	sfs::Turn view{0.35f, 0.30f};
	// for the drawing
	std::atomic<int> last{-1};                       // the rod played last
	std::atomic<uint32_t> hits[OH_NR];               // how often each has been struck
	std::atomic<float> hitAt[OH_NR];

	struct WaterQ : ParamQuantity {
		std::string getDisplayValueString() override {
			Shiver* m = dynamic_cast<Shiver*>(module);
			float d = 1000.f * (m ? m->eng.maxDepth() : shiver::DEEP) * getValue() * getValue();
			return d < 0.05f ? "dry" : string::f("%.1f mm deep", d);
		}
	};
	struct RingQ : ParamQuantity {
		std::string getDisplayValueString() override { return string::f("%.2fx", shiver::Engine::ringMul(getValue())); }
	};
	struct HeightQ : ParamQuantity {
		std::string getDisplayValueString() override {
			float x = getValue();
			return string::f("%.0f%% of the way up (a bow sounds partial %d)", 100.f * x, partialAt(x) + 1);
		}
	};
	// the partial a bow sounds at a height, on a rod of middling length
	static int partialAt(float x) {
		int best = 0; float m = 0.f, w = 1.f;
		for (int k = 0; k < shiver::NM; k++, w *= 0.78f) { float a = std::fabs(shiver::tables().at(k, x)) * w; if (a > m) { m = a; best = k; } }
		return best;
	}

	Shiver() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		std::vector<std::string> size, order, tuning, mallet, scale;
		for (const shiver::Size& s : shiver::SIZES) size.push_back(s.name);
		for (const char* s : shiver::ORDER_NAME) order.push_back(s);
		for (const char* s : shiver::TUNING_NAME) tuning.push_back(s);
		for (const shiver::Mallet& s : shiver::MALLETS) mallet.push_back(s.name);
		for (int i = 0; i < sfs::NUM_SCALES; i++) scale.push_back(sfs::SCALES[i].longName);
		configSwitch(SIZE_PARAM, 0.f, shiver::NSIZE - 1, 1.f, "Size of the pan (a larger one has longer rods)", size);
		configParam(RODS_PARAM, 8.f, (float)OH_NR, 24.f, "Rods")->snapEnabled = true;
		configSwitch(ORDER_PARAM, 0.f, shiver::NORDER - 1, 0.f, "Arrangement (the order of the rods round the rim)", order);
		configSwitch(TUNING_PARAM, 0.f, shiver::NTUNING - 1, 0.f, "Tuning of the rods", tuning);
		configSwitch(ROOT_PARAM, 0.f, 11.f, 0.f, "Root (the longest rod's note)", std::vector<std::string>(OH_NOTES, OH_NOTES + 12));
		configSwitch(SCALE_PARAM, 0.f, sfs::NUM_SCALES - 1, 0.f, "Scale (used by the Scale and Clusters tunings)", scale);
		configParam<WaterQ>(WATER_PARAM, 0.f, 1.f, 0.55f, "Water");
		configParam(TILTX_PARAM, -1.f, 1.f, 0.f, "Tilt to the right", "°", 0.f, OH_TILT * 57.29578f);
		configParam(TILTY_PARAM, -1.f, 1.f, 0.f, "Tilt toward the front", "°", 0.f, OH_TILT * 57.29578f);
		configParam(SWAY_PARAM, 0.f, 1.f, 0.35f, "Sway (how much the hand holding it moves by itself)", "%", 0.f, 100.f);
		configParam(BEND_PARAM, 0.f, 1.f, 0.5f, "Bend (how far the pan and its water shift the pitch of the rods)", "%", 0.f, 100.f);
		configParam<RingQ>(RING_PARAM, 0.f, 1.f, 0.6f, "Ring (how long it sounds)");
		configSwitch(MALLET_PARAM, 0.f, shiver::NMALLET - 1, 1.f, "Mallet", mallet);
		configParam(BOW_PARAM, 0.f, 1.f, 0.35f, "Bow pressure (light is pure, heavy is rough)", "%", 0.f, 100.f);
		configParam<HeightQ>(HEIGHT_PARAM, 0.05f, 1.f, 0.5f, "Height on the rod where it is played");
		configParam(AROUND_PARAM, 0.f, 1.f, 0.f, "Around (places round the rim from the rod V/OCT chooses, or from the front)", " of a turn");

		configInput(SIZE_INPUT, "Size (1 V per size)");
		configInput(RODS_INPUT, "Rods (±5 V = the whole range)");
		configInput(ORDER_INPUT, "Arrangement (1 V each)");
		configInput(TUNING_INPUT, "Tuning (1 V each)");
		configInput(ROOT_INPUT, sfs::ROOT_CV_QUANTIZED_NAME);
		configInput(SCALE_INPUT, "Scale (1 V per scale, or Key's SCALE out)");
		configInput(WATER_INPUT, "Water (±5 V = the whole range)");
		configInput(TILTX_INPUT, "Tilt to the right (±5 V = all the way each side)");
		configInput(TILTY_INPUT, "Tilt toward the front (±5 V = all the way each side)");
		configInput(SWAY_INPUT, "Sway (±5 V = the whole range)");
		configInput(BEND_INPUT, "Bend (±5 V = the whole range)");
		configInput(RING_INPUT, "Ring (±5 V = the whole range)");
		configInput(MALLET_INPUT, "Mallet (1 V each)");
		configInput(BOW_INPUT, "Bow pressure (±5 V = the whole range)");
		configInput(HEIGHT_INPUT, "Height on the rod (polyphonic, ±5 V = the whole range)");
		configInput(AROUND_INPUT, "Around (polyphonic, 10 V = once round the rim)");
		configInput(VOCT_INPUT, "V/OCT (polyphonic, to the nearest rod)");
		configInput(STRIKE_INPUT, "Strike (polyphonic: a trigger strikes a rod)");
		configInput(BOWGATE_INPUT, "Bow (polyphonic: the rod V/OCT chooses is bowed while its gate is high, with nothing needed at STRIKE)");
		configInput(VEL_INPUT, "Velocity (polyphonic, 0-10 V: how hard it is struck, or how fast it is bowed)");
		configInput(TAP_INPUT, "Tap (a trigger taps the floor of the pan)");
		configInput(RUB_INPUT, "Rub (a rubber ball rubs the floor of the pan while this is high)");
		configOutput(WATERX_OUTPUT, "Water, left to right (±5 V = the most TILT can do)");
		configOutput(WATERY_OUTPUT, "Water, back to front (±5 V = the most TILT can do)");
		configOutput(LEFT_OUTPUT, "Left");
		configOutput(RIGHT_OUTPUT, "Right");
		for (int i = 0; i < OH_NR; i++) { hits[i] = 0; hitAt[i] = 0.5f; }
	}

	void onSampleRateChange(const SampleRateChangeEvent& e) override { eng.setSampleRate(e.sampleRate); limiter.setSampleRate(e.sampleRate); ctl = 0; }
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		sfs::rootCvSet(this, ROOT_INPUT, rootCv, sfs::ROOT_CV_VOCT);
		seed = 1; last = -1; stripStrikes = false;
		view.reset();
		eng.reset();
	}
	float knob(int p, int in, float perVolt = 0.1f) { return clamp(params[p].getValue() + inputs[in].getVoltage() * perVolt, 0.f, 1.f); }
	int choice(int p, int in, int n) { return clamp((int)std::lround(params[p].getValue() + inputs[in].getVoltage()), 0, n - 1); }

	// ── which rod, and how, on each channel ──
	int rodFor(int c) {
		int r = inputs[VOCT_INPUT].isConnected() ? eng.nearest(12.f * inputs[VOCT_INPUT].getPolyVoltage(c)) : eng.along(eng.rodAt[0], 0);
		float a = params[AROUND_PARAM].getValue() + 0.1f * inputs[AROUND_INPUT].getPolyVoltage(c);
		return eng.along(r, (int)std::lround((a - std::floor(a)) * eng.n));
	}
	float heightFor(int c) { return clamp(params[HEIGHT_PARAM].getValue() + 0.1f * inputs[HEIGHT_INPUT].getPolyVoltage(c), 0.05f, 1.f); }
	float velFor(int c) { return inputs[VEL_INPUT].isConnected() ? clamp(0.1f * inputs[VEL_INPUT].getPolyVoltage(c), 0.f, 1.f) : 0.75f; }
	void strike(int rod, float vel, float at) {
		eng.strike(rod, vel, at);
		if (vel > 0.f) { hitAt[rod] = at; hits[rod]++; last = rod; }
	}

	void controls() {
		shiver::Controls& C = eng.C;
		C.size = choice(SIZE_PARAM, SIZE_INPUT, shiver::NSIZE);
		C.rods = clamp((int)std::lround(params[RODS_PARAM].getValue() + 2.4f * inputs[RODS_INPUT].getVoltage()), 8, OH_NR);
		C.order = choice(ORDER_PARAM, ORDER_INPUT, shiver::NORDER);
		C.tuning = choice(TUNING_PARAM, TUNING_INPUT, shiver::NTUNING);
		C.seed = seed;
		int rs = (int)std::lround(params[ROOT_PARAM].getValue() + sfs::rootCvSemis(inputs[ROOT_INPUT].getVoltage(), rootCv));
		C.root = (float)(((rs % 12) + 12) % 12);
		sfs::BusScale sc = sfs::busResolve(inputs[SCALE_INPUT], (int)std::lround(params[SCALE_PARAM].getValue()));
		// one period of it, rising: the harmonic series is written climbing past its own
		int n = std::min(sc.size, 128);
		for (int i = 0; i < n; i++) C.iv[i] = sc.period > 0.f && sc.intervals[i] >= sc.period ? std::fmod(sc.intervals[i], sc.period) : sc.intervals[i];
		std::sort(C.iv, C.iv + n);
		int w = 0;
		for (int i = 0; i < n; i++) if (w == 0 || C.iv[i] - C.iv[w - 1] > 0.01f) C.iv[w++] = C.iv[i];
		C.nScale = w; C.period = sc.period;

		C.water = knob(WATER_PARAM, WATER_INPUT);
		C.tiltX = OH_TILT * clamp(params[TILTX_PARAM].getValue() + 0.2f * inputs[TILTX_INPUT].getVoltage(), -1.5f, 1.5f);
		C.tiltY = OH_TILT * clamp(params[TILTY_PARAM].getValue() + 0.2f * inputs[TILTY_INPUT].getVoltage(), -1.5f, 1.5f);
		C.sway = knob(SWAY_PARAM, SWAY_INPUT);
		C.bend = knob(BEND_PARAM, BEND_INPUT);
		C.ring = knob(RING_PARAM, RING_INPUT);
		C.mallet = choice(MALLET_PARAM, MALLET_INPUT, shiver::NMALLET);
		C.press = knob(BOW_PARAM, BOW_INPUT);
		C.rub = rubTrig.isHigh() ? velFor(0) : 0.f;

		std::memset(C.bow, 0, sizeof C.bow);
		int nb = inputs[BOWGATE_INPUT].getChannels();
		int m = nb == 1 ? std::max(1, inputs[VOCT_INPUT].getChannels()) : nb;      // one gate bows every note on the V/OCT cable
		for (int c = 0; c < std::min(m, 16); c++) if (bowTrig[nb == 1 ? 0 : c].isHigh()) bow(rodFor(c), velFor(c), heightFor(c));
		int h = mouseBow.load();
		if (h >= 0 && h < eng.n) bow(h, 0.75f, mouseAt.load());
	}
	void bow(int rod, float vel, float at) {
		if (vel <= 0.f) return;
		if (vel > eng.C.bow[rod]) { eng.C.bow[rod] = vel; eng.C.at[rod] = at; }
		last = rod;
	}

	void process(const ProcessArgs& args) override {
		// every trigger runs every sample, so a gate shorter than a control step is still seen
		int nb = inputs[BOWGATE_INPUT].getChannels(), ns = inputs[STRIKE_INPUT].getChannels();
		for (int c = 0; c < 16; c++) bowTrig[c].process(c < nb ? inputs[BOWGATE_INPUT].getVoltage(c) : 0.f, 0.1f, 1.f);
		rubTrig.process(inputs[RUB_INPUT].getVoltage(), 0.1f, 1.f);
		if (ctl-- <= 0) { ctl = shiver::BLOCK - 1; controls(); }
		if (eng.n > 0) {
			for (int c = 0; c < 16; c++) if (strikeTrig[c].process(c < ns ? inputs[STRIKE_INPUT].getVoltage(c) : 0.f, 0.1f, 1.f)) {
				int m = ns == 1 ? std::max(1, inputs[VOCT_INPUT].getChannels()) : c + 1;      // one trigger strikes every note on the V/OCT cable
				for (int k = c; k < std::min(m, 16); k++) strike(rodFor(k), velFor(k), heightFor(k));
			}
			if (uint32_t k = clicked.exchange(0)) for (int r = 0; r < eng.n; r++) if (k >> r & 1) strike(r, 0.8f, mouseAt.load());
		}
		if (tapTrig.process(inputs[TAP_INPUT].getVoltage(), 0.1f, 1.f)) eng.tap(velFor(0));
		int t = taps.load();
		if (t != tapsSeen) { tapsSeen = t; eng.tap(0.8f); }

		float l, r;
		eng.next(l, r);
		l *= OH_GAIN; r *= OH_GAIN;
		limiter.run(l, r);
		const float V = 5.f / std::tan(OH_TILT);
		outputs[WATERX_OUTPUT].setVoltage(clamp(V * eng.sx, -10.f, 10.f));
		outputs[WATERY_OUTPUT].setVoltage(clamp(V * eng.sy, -10.f, 10.f));
		outputs[LEFT_OUTPUT].setVoltage(sfs::softClip(l, 7.5f, 2.5f));
		outputs[RIGHT_OUTPUT].setVoltage(sfs::softClip(r, 7.5f, 2.5f));
	}

	static std::string noteName(float hz) {
		float s = 12.f * std::log2(hz / 261.6256f);
		int n = (int)std::lround(s), c = (int)std::lround(100.f * (s - n));
		std::string t = string::f("%s%d", OH_NOTES[((n % 12) + 12) % 12], 4 + (int)std::floor(n / 12.f));
		return c ? t + string::f(" %+d", c) : t;
	}

	json_t* dataToJson() override {
		json_t* r = json_object();
		json_object_set_new(r, "seed", json_integer(seed));
		sfs::rootCvToJson(r, rootCv);
		view.toJson(r);
		json_object_set_new(r, "stripStrikes", json_boolean(stripStrikes));
		return r;
	}
	void dataFromJson(json_t* r) override {
		if (json_t* j = json_object_get(r, "seed")) seed = (uint32_t)json_integer_value(j);
		sfs::rootCvFromJson(r, this, ROOT_INPUT, rootCv);
		view.fromJson(r);
		if (json_t* j = json_object_get(r, "stripStrikes")) stripStrikes = json_boolean_value(j);
	}
};

// ── the browser preview: tilted, with a few rods ringing ──
static Shiver* shiverPreview() {
	const float SR = 12000.f;
	Shiver* m = new Shiver();
	Module::SampleRateChangeEvent e; e.sampleRate = SR; e.sampleTime = 1.f / SR;
	m->onSampleRateChange(e);
	m->params[Shiver::TILTX_PARAM].setValue(0.35f);
	m->params[Shiver::RODS_PARAM].setValue(20.f);
	int64_t frame = 0;
	sfs::previewRun(*m, 0.1f, frame, SR);
	m->eng.sx = 0.24f;
	for (int r : {3, 8, 14}) m->strike(r, 1.f, 0.5f);
	sfs::previewRun(*m, 0.05f, frame, SR);
	return m;
}
SFS_PREVIEW(Shiver, shiverPreview);

// ── layout, mm ──
static const float OH_WIDE = 132.08f, OH_RULE = 83.82f;
static const float OH_LX[2] = {8.89f, 19.05f};                                      // the settings on the left, a trimpot and its jack to a row
static const float OH_LY = 20.32f, OH_LP = 11.43f;
static const float OH_X0 = 8.89f, OH_XP = 12.7f;                                    // the ten columns below
static const float OH_YK = 94.62f, OH_YC = 106.05f, OH_YF = 120.65f;
static const float OH_DX = 26.67f, OH_DB = 64.f;                                    // the drawing's left edge and its foot
static const float OH_SX = 30.48f, OH_SW = 96.52f, OH_SY = 68.58f, OH_SH = 12.7f;   // the strip under it: the rim laid out flat
static const float OH_LEAD = 5.08f, OH_RX = OH_SX + OH_LEAD, OH_RW = OH_SW - 2.f * OH_LEAD;   // the rods stand in from its ends, so a bow can come on from outside them
static const float OH_WX[2] = {30.48f, 40.64f}, OH_WY = 67.1f;                      // BOW and STRIKE over it

struct OhPal { NVGcolor ink, soft, steel, rod, water, shade, wood, frog, hair; };
static inline OhPal ohPal() {
	const sfs::Theme& T = sfs::theme();
	if (sfs::dark()) return {T.ink, T.inkSoft, nvgRGB(0x74, 0x74, 0x7C), nvgRGB(0xB0, 0xB0, 0xB8), nvgRGB(0x4A, 0x82, 0xA4), nvgRGBA(0, 0, 0, 0x0A), nvgRGB(0xA4, 0x6C, 0x4C), nvgRGB(0x18, 0x18, 0x1C), nvgRGB(0xE4, 0xDE, 0xD0)};
	return {T.ink, T.inkSoft, nvgRGB(0xDC, 0xDC, 0xE4), nvgRGB(0xA2, 0xA2, 0xAE), nvgRGB(0x74, 0xAC, 0xCE), nvgRGBA(0x20, 0x20, 0x38, 0x05), nvgRGB(0x84, 0x50, 0x36), nvgRGB(0x2C, 0x2C, 0x32), nvgRGB(0xFA, 0xF6, 0xEA)};
}
static const NVGcolor OH_HOT = nvgRGB(0xEC, 0x65, 0x2E);

// ── its shape, in the drawing's own units: the rim is 30 from the middle ──
static const float OH_RF = 26.f, OH_RR = 30.f, OH_YR = 10.f;        // the floor's radius, the rim's, and the rim's height
static const float OH_RN = 3.5f, OH_YS = 21.f, OH_YN = 62.f;        // the neck, where it leaves the top, and its end
static const float OH_LONG = 54.f;                                  // the longest rod at ROOT = C
static const float OH_PIVOT = 24.f;                                 // it leans about a point this high

struct OhFrame {                                                    // the instrument's own axes, leaning
	typedef sfs::V3 V3;
	V3 o, x, y, z;
	static V3 square(V3 v, V3 to) { return (v - to * v.dot(to)).unit(); }
	// down on the right by tx, down at the front by ty
	OhFrame(float tx, float ty) : x(std::cos(tx), -std::sin(tx), 0.f), z(square(V3(0.f, -std::sin(ty), std::cos(ty)), x)) {
		y = z.cross(x);
		o = V3(0.f, OH_PIVOT, 0.f) - y * OH_PIVOT;
	}
	V3 to(V3 q) const { return o + x * q.x + y * q.y + z * q.z; }
	V3 from(V3 p) const { V3 d = p - o; return V3(d.dot(x), d.dot(y), d.dot(z)); }
};

struct ShiverDisplay : OpaqueWidget {
	typedef sfs::V3 V3;
	Shiver* module = nullptr;
	sfs::PreviewInstance<Shiver> preview;
	enum { NONE, ROD, PAN, TURN, STRIP };
	enum { FRESH = -99 };                       // no place yet: the button has just gone down
	int held = NONE, over = -1, lastPlace = FRESH;
	bool overPan = false, moved = false;
	Vec pos;
	float swing[OH_NR] = {};                    // each mallet's recoil, 1 as it lands
	uint32_t seen[OH_NR] = {};
	float stroke = 0.f;                         // where the bow is along itself
	// Waves on the water round the wall, over the flat sheet the engine tips to and fro. They
	// are only drawn: the sound has the sheet.
	enum { NW = 96 };
	float wave[NW] = {}, waveV[NW] = {}, sheet[NW] = {}, travel = 0.f;
	uint32_t dice = 0x2545F491u;
	bool sheetSet = false;
	double lastTime = 0.0;

	void step() override {
		preview.step();
		move(module);
		OpaqueWidget::step();
	}
	void move(Shiver* m) {
		if (!m) return;
		for (int i = 0; i < OH_NR; i++) { uint32_t h = m->hits[i].load(); if (h != seen[i]) { seen[i] = h; swing[i] = 1.f; } else swing[i] *= 0.86f; }
		stroke += 0.035f;
		double now = system::getTime();
		waves(m->eng, clamp((float)(now - lastTime), 0.f, 0.05f));
		lastTime = now;
	}
	static float sheetAt(const shiver::Engine& E, float t) { return E.depth / shiver::SIZES[E.C.size].a + E.sx * std::sin(t) + E.sy * std::cos(t); }
	static float angleOf(const shiver::Engine& E, int i) { return 2.f * (float)M_PI * (i / (float)NW - 0.5f / std::max(1, E.n)); }
	void waves(const shiver::Engine& E, float dt) {
		if (dt <= 0.f) return;
		// a shallow wave's speed, in places a second round the rim
		float a = shiver::SIZES[E.C.size].a, c = std::sqrt(9.81f * clamp(E.level, 0.002f, 0.03f)) / (2.f * (float)M_PI * a) * NW;
		travel = std::fmod(travel + dt * c * 2.f * (float)M_PI / NW, 2.f * (float)M_PI);        // how far round a wave has gone
		float buzz = 9.f * std::pow(clamp(E.floorE, 0.f, 1.f), 0.35f);         // the floor shakes it
		int sub = 2 + (int)(dt * c * 2.f);
		float h = dt / sub;
		for (int i = 0; i < NW; i++) {
			float t = angleOf(E, i), s = sheetAt(E, t), was = sheetSet ? sheet[i] : s;
			sheet[i] = s;
			// the sheet does not tip evenly, and what pushes it goes round with the waves, so they build
			float uneven = std::sin(2.f * (t - travel)) + std::sin(3.f * (t + travel) + 1.f) + std::sin(5.f * (t - travel) + 2.f) + 1.3f * std::sin(8.f * (t + travel) + 3.f) + 1.6f * std::sin(13.f * (t - travel) + 4.f);
			dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5;
			waveV[i] += 1.8f * clamp(s - was, -0.1f, 0.1f) * uneven + buzz * dt * ((dice >> 8) * (2.f / 16777216.f) - 1.f);
		}
		sheetSet = true;
		for (int k = 0; k < sub; k++) {
			float next[NW];
			for (int i = 0; i < NW; i++) {
				int l = (i + NW - 1) % NW, u = (i + 1) % NW;
				next[i] = waveV[i] + h * (c * c * (wave[l] + wave[u] - 2.f * wave[i]) - 1.1f * waveV[i] - 6.f * wave[i] + 2.5f * (waveV[l] + waveV[u] - 2.f * waveV[i]));
			}
			float mean = 0.f;
			for (int i = 0; i < NW; i++) { waveV[i] = next[i]; wave[i] = clamp(wave[i] + h * next[i], -0.16f, 0.16f); mean += wave[i] / NW; }
			for (float& x : wave) x -= mean;                                 // what rises somewhere has left somewhere else
		}
	}

	// ── geometry ──
	static OhFrame frameOf(Shiver* m) { return OhFrame(m->eng.tx, m->eng.ty); }
	static float rodLength(const shiver::Engine& E, int i) {
		float c = 261.6256f * std::exp2((float)shiver::SIZES[E.C.size].octave);
		return OH_LONG * std::sqrt(c / std::max(20.f, E.hz[i]));
	}
	static V3 foot(const shiver::Engine& E, int i) { float a = E.angle[i]; return V3(OH_RR * std::sin(a), OH_YR, OH_RR * std::cos(a)); }
	static V3 along(const shiver::Engine& E, int i, float x) { V3 f = foot(E, i); f.y += x * rodLength(E, i); return f; }
	static sfs::Eye eyeFor(Shiver* m) {
		static const std::vector<V3> pts = []() {
			std::vector<V3> v;
			for (float tx : {-0.25f, 0.f, 0.25f}) for (float ty : {-0.2f, 0.2f}) {
				OhFrame F(tx, ty);
				for (int i = 0; i < 12; i++) { float a = i * (float)M_PI / 6.f; V3 d(std::sin(a), 0.f, std::cos(a)); v.push_back(F.to(d * OH_RF)); v.push_back(F.to(d * OH_RR + V3(0, OH_YR + OH_LONG, 0))); }
			}
			return v;
		}();
		sfs::Turn home(0.35f, 0.30f);
		const sfs::Turn& t = m ? m->view : home;
		sfs::Eye e;
		e.set(t.yaw, t.el, V3(0.f, 32.f, 0.f), 260.f);
		e.fit(pts, Rect(mm2px(Vec(OH_DX - 1.f, 13.5f)), mm2px(Vec(OH_WIDE - OH_DX - 4.f, OH_DB - 13.5f))));
		return e;
	}
	static float gap(Vec p, Vec a, Vec b, float& x) {
		Vec d = b.minus(a);
		x = clamp(p.minus(a).dot(d) / std::max(1e-6f, d.square()), 0.f, 1.f);
		return p.minus(a.plus(d.mult(x))).norm();
	}
	// the rod under the mouse, nearer ones first where two cross, and how far up it
	int rodAt(Vec p, float& at) const {
		const shiver::Engine& E = module->eng;
		OhFrame F = frameOf(module);
		sfs::Eye e = eyeFor(module);
		int best = -1; float bd = 1e9f;
		for (int i = 0; i < E.n; i++) {
			float x, g = gap(p, e.p(F.to(foot(E, i))), e.p(F.to(along(E, i, 1.f))), x);
			float d = (F.to(foot(E, i)) - e.e).dot(e.f);
			if (g < mm2px(1.3f) && g + 0.02f * d < bd) { bd = g + 0.02f * d; best = i; at = std::max(0.05f, x); }
		}
		return best;
	}
	bool onPan(Vec p) const {
		OhFrame F = frameOf(module);
		sfs::Eye e = eyeFor(module);
		std::vector<Vec> q;
		for (int i = 0; i < 24; i++) { float a = i * (float)M_PI / 12.f; V3 d(std::sin(a), 0.f, std::cos(a)); q.push_back(e.p(F.to(d * OH_RF))); q.push_back(e.p(F.to(d * OH_RR + V3(0, OH_YR, 0)))); }
		return sfs::insidePoly(sfs::hullOf(q), p);
	}

	// ── the strip: the rim cut at the front and laid out flat, left to right as AROUND goes ──
	static float tall(const shiver::Engine& E, int i) { return mm2px(OH_SH - 1.f) * (0.45f + 0.55f * E.len[i] / E.len[0]); }
	static float stripX(const shiver::Engine& E, int place) { return mm2px(OH_RX + OH_RW * (place + 0.5f) / E.n); }
	static bool onStrip(Vec p) { return Rect(mm2px(Vec(OH_DX - 2.f, OH_SY - 0.5f)), mm2px(Vec(OH_WIDE - OH_DX + 2.f, OH_SH + 1.f))).contains(p); }
	// -1 off the left end of the rods, and as many as there are off the right
	int stripPlace(Vec p) const { return clamp((int)std::floor((p.x / mm2px(1.f) - OH_RX) / OH_RW * module->eng.n), -1, module->eng.n); }
	void findStrip(Vec p) {
		const shiver::Engine& E = module->eng;
		int k = stripPlace(p);
		overPan = false; over = k >= 0 && k < E.n ? E.rodAt[k] : -1;
		if (over >= 0) module->mouseAt = clamp((mm2px(OH_SY + OH_SH) - p.y) / tall(E, over), 0.05f, 1.f);
	}
	// bows the rod under the mouse, or strikes every one it has passed
	void playStrip() {
		int k = stripPlace(pos);
		findStrip(pos);
		if (!module->stripStrikes) { module->mouseBow = over; return; }
		if (k == lastPlace) return;
		uint32_t m = 0;
		int step = lastPlace == FRESH || k > lastPlace ? 1 : -1;
		for (int i = lastPlace == FRESH ? k : lastPlace + step; ; i += step) { if (i >= 0 && i < module->eng.n) m |= 1u << module->eng.rodAt[i]; if (i == k) break; }
		module->clicked.fetch_or(m);
		lastPlace = k;
	}
	static int wordAt(Vec p) {
		Vec q = p.div(mm2px(1.f));
		if (q.y < OH_WY - 3.f || q.y > OH_WY + 1.f) return -1;
		return q.x >= OH_WX[0] - 1.f && q.x < OH_WX[1] - 1.f ? 0 : q.x >= OH_WX[1] - 1.f && q.x < OH_WX[1] + 11.f ? 1 : -1;
	}

	// ── the mouse ──
	void find(Vec p) {
		if (module && module->eng.n > 0 && onStrip(p)) { findStrip(p); return; }
		if (p.y > mm2px(OH_WY - 3.f)) { over = -1; overPan = false; return; }
		float at = 0.5f; over = module ? rodAt(p, at) : -1; 
		if (over >= 0) module->mouseAt = at;
		overPan = module && over < 0 && onPan(p);
	}
	void onHover(const HoverEvent& e) override { find(e.pos); OpaqueWidget::onHover(e); }
	void onLeave(const LeaveEvent& e) override { over = -1; overPan = false; }
	void onButton(const ButtonEvent& e) override {
		if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_PRESS && (e.mods & RACK_MOD_MASK) == 0 && e.pos.y > mm2px(11.f) && e.pos.x > mm2px(OH_DX)) {
			find(e.pos);
			pos = e.pos; moved = false; lastPlace = FRESH;
			int w = wordAt(e.pos);
			if (w >= 0) { module->stripStrikes = w == 1; held = NONE; }
			else if (module->eng.n > 0 && onStrip(e.pos)) { held = STRIP; playStrip(); }
			else if (e.pos.y > mm2px(OH_WY - 3.f)) held = NONE;             // beside the strip, a miss does nothing
			else {
				held = over >= 0 ? ROD : overPan ? PAN : TURN;
				if (held == ROD) module->clicked.fetch_or(1u << over);
			}
			e.consume(this);
			return;
		}
		Widget::onButton(e);          // the strip with the title still moves the module
	}
	void onDragMove(const DragMoveEvent& e) override {
		if (!module) return;
		Vec d = e.mouseDelta.div(getAbsoluteZoom());
		pos = pos.plus(d);
		if (held == STRIP) playStrip();
		if (held == PAN) {
			// leans the way it is pushed on the screen
			sfs::Eye eye = eyeFor(module);
			V3 r = eye.r, t(-eye.f.x, 0.f, -eye.f.z); t = t.unit();
			Param &px = module->params[Shiver::TILTX_PARAM], &py = module->params[Shiver::TILTY_PARAM];
			px.setValue(clamp(px.getValue() + 0.012f * (d.x * r.x + d.y * t.x), -1.f, 1.f));
			py.setValue(clamp(py.getValue() + 0.012f * (d.x * r.z + d.y * t.z), -1.f, 1.f));
		}
		if (held == TURN) module->view.drag(d);
		moved = moved || d.norm() > 0.5f;
	}
	void onDragEnd(const DragEndEvent& e) override {
		if (module) { module->mouseBow = -1; if (held == PAN && !moved) module->taps++; }
		held = NONE;
	}
	void onDoubleClick(const DoubleClickEvent& e) override {
		if (!module) return;
		if (held == TURN) module->view.reset();
		if (held == PAN) { module->params[Shiver::TILTX_PARAM].setValue(0.f); module->params[Shiver::TILTY_PARAM].setValue(0.f); }
	}

	// ── the drawing ──
	void draw(const DrawArgs& args) override {
		if (!module) { module = preview.draw(shiverPreview); move(module); draw(args); module = nullptr; return; }
		body(args.vg, sfs::panelFont());
	}
	static V3 ringPoint(float r, float y, float a) { return V3(r * std::sin(a), y, r * std::cos(a)); }
	// A solid band round the axis between two radii and heights, with its outline. Only what
	// faces the eye is painted: it is steel, so nothing is seen through it.
	void band(sfs::SolidPainter& P, const OhFrame& F, float r0, float y0, float r1, float y1, NVGcolor col, float contrast, V3 at) {
		const int N = 48;
		float dr = r1 - r0, dy = y1 - y0, l = std::sqrt(dr * dr + dy * dy);
		std::vector<Vec> all;
		for (int i = 0; i < N; i++) for (int k = 0; k < 2; k++) all.push_back(P.eye.p(F.to(ringPoint(k ? r1 : r0, k ? y1 : y0, i * 2.f * (float)M_PI / N))));
		all = sfs::hullOf(all);
		P.path(all.data(), (int)all.size());
		nvgFillColor(P.vg, sfs::SolidPainter::times(col, 0.86f)); nvgFill(P.vg);
		nvgStrokeColor(P.vg, sfs::SolidPainter::times(col, 0.62f)); nvgStrokeWidth(P.vg, mm2px(0.32f)); nvgStroke(P.vg);
		for (int i = 0; i < N; i++) {
			float a = i * 2.f * (float)M_PI / N, b = (i + 1) * 2.f * (float)M_PI / N, m = 0.5f * (a + b);
			V3 n(std::sin(m) * dy / l, -dr / l, std::cos(m) * dy / l);
			if (n.dot(at - ringPoint(r0, y0, m)) <= 0.f) continue;
			Vec q[4] = {P.eye.p(F.to(ringPoint(r0, y0, a))), P.eye.p(F.to(ringPoint(r0, y0, b))), P.eye.p(F.to(ringPoint(r1, y1, b))), P.eye.p(F.to(ringPoint(r1, y1, a)))};
			// lit from the left on the screen
			NVGcolor c = sfs::SolidPainter::times(col, 0.88f - contrast * (F.x * std::sin(m) + F.z * std::cos(m)).dot(P.eye.r));
			P.path(q, 4); nvgFillColor(P.vg, c); nvgFill(P.vg);
			nvgStrokeColor(P.vg, c); nvgStrokeWidth(P.vg, 0.4f); nvgStroke(P.vg);       // no light between the pieces
		}
	}
	// the side of the rim nearer the eye
	void rim(sfs::SolidPainter& P, const OhFrame& F, NVGcolor c, V3 at) {
		float m = std::atan2(at.x, at.z);
		nvgBeginPath(P.vg);
		for (int i = 0; i <= 32; i++) {
			Vec q = P.eye.p(F.to(ringPoint(OH_RR, OH_YR, m + (float)M_PI * (i / 32.f - 0.5f))));
			if (i) nvgLineTo(P.vg, q.x, q.y); else nvgMoveTo(P.vg, q.x, q.y);
		}
		nvgStrokeColor(P.vg, c); nvgStrokeWidth(P.vg, mm2px(0.22f)); nvgStroke(P.vg);
	}
	void line(NVGcontext* vg, Vec a, Vec b, float w, NVGcolor c) {
		nvgBeginPath(vg); nvgMoveTo(vg, a.x, a.y); nvgLineTo(vg, b.x, b.y);
		nvgLineCap(vg, NVG_ROUND); nvgStrokeColor(vg, c); nvgStrokeWidth(vg, w); nvgStroke(vg); nvgLineCap(vg, NVG_BUTT);
	}
	void ball(NVGcontext* vg, Vec c, float r, NVGcolor col) {
		nvgBeginPath(vg); nvgCircle(vg, c.x, c.y, r); nvgFillColor(vg, col); nvgFill(vg);
		nvgStrokeColor(vg, sfs::SolidPainter::times(col, 0.7f)); nvgStrokeWidth(vg, mm2px(0.14f)); nvgStroke(vg);
	}
	void rod(sfs::SolidPainter& P, const OhFrame& F, const shiver::Engine& E, int i, const OhPal& C) {
		V3 f = F.to(foot(E, i));
		float px = P.eye.k / std::max(1.f, (f - P.eye.e).dot(P.eye.f));          // px to a unit, at its distance
		Vec a = P.eye.p(f), b = P.eye.p(F.to(along(E, i, 1.f)));
		NVGcolor c = rodColour(E, i, C);
		float w = 1.25f * px;
		line(P.vg, a, b, w, sfs::SolidPainter::times(c, 0.72f));
		Vec s(-0.22f * w, 0.f);
		line(P.vg, a.plus(s), b.plus(s), 0.45f * w, sfs::SolidPainter::times(c, 1.1f));
	}
	// The bow across a rod, drawn to and fro, and the mallet leaving it. Both lie outside the
	// ring of rods, beyond a plane that has every rod on its other side, so they are in front
	// of all of them or behind all of them, as the eye is on one side of that plane or the other.
	static bool before(const shiver::Engine& E, int i, V3 at) { return V3(std::sin(E.angle[i]), 0.f, std::cos(E.angle[i])).dot(at - foot(E, i)) > 0.f; }
	// A bow with the middle of its hair at m, lying along t: the stick is beyond the hair and
	// above it, as a player leans it, bends toward the hair in the middle, and has the frog
	// at one end and the head at the other.
	void bow(sfs::SolidPainter& P, const OhFrame& F, V3 m, V3 t, V3 out, bool front, const OhPal& C) {
		const float L = 29.f;
		V3 w = (out * 0.55f + V3(0, 0.83f, 0)).unit(), n = t.cross(w);
		auto at = [&](float u, float d, float side) { return F.to(m + t * u + w * d + n * side); };
		auto rise = [](float u) { float x = u / 29.f; return 1.9f + 1.5f * x * x + 0.3f * x; };      // from hair to stick
		auto thick = [&](V3 p) { return P.eye.k / std::max(1.f, (p - P.eye.e).dot(P.eye.f)); };
		auto block = [&](float u0, float u1, float top0, float top1, float half, NVGcolor c) {
			V3 v[8];
			for (int k = 0; k < 8; k++) { bool far = k & 1; v[k] = at(far ? u1 : u0, k & 2 ? (far ? top1 : top0) : -0.35f, k & 4 ? half : -half); }
			P.hexa(v, c);
		};
		auto hair = [&]() {
			Vec q[4] = {P.eye.p(at(-L + 1.f, 0.f, -0.7f)), P.eye.p(at(L - 6.f, 0.f, -0.7f)), P.eye.p(at(L - 6.f, 0.f, 0.7f)), P.eye.p(at(-L + 1.f, 0.f, 0.7f))};
			P.path(q, 4); nvgFillColor(P.vg, C.hair); nvgFill(P.vg);
			nvgStrokeColor(P.vg, sfs::SolidPainter::times(C.hair, 0.62f)); nvgStrokeWidth(P.vg, mm2px(0.12f)); nvgStroke(P.vg);
		};
		auto stick = [&]() {
			const int N = 16;
			for (int pass = 0; pass < 2; pass++) for (int k = 0; k < N; k++) {
				float a = -L + 2.f * L * k / N, b = -L + 2.f * L * (k + 1) / N, x = (k + 0.5f) / N;
				V3 p = at(a, rise(a), 0.f), q = at(b, rise(b), 0.f);
				float g = (0.75f + 0.45f * x) * thick(p);                        // thinner toward the head
				Vec up(0.f, pass ? -0.2f * g : 0.f);
				line(P.vg, P.eye.p(p).plus(up), P.eye.p(q).plus(up), pass ? 0.35f * g : g, sfs::SolidPainter::times(C.wood, pass ? 1.25f : 0.8f));
			}
			V3 e = at(L, rise(L), 0.f);
			line(P.vg, P.eye.p(e), P.eye.p(at(L + 1.8f, rise(L), 0.f)), 1.1f * thick(e), C.rod);      // the screw
		};
		if (!front) stick();
		if (front) hair();
		block(L - 7.f, L - 1.f, rise(L - 7.f), rise(L - 1.f), 0.75f, C.frog);
		block(-L, -L + 1.6f, rise(-L), rise(-L + 1.6f), 0.5f, C.wood);
		if (!front) hair();
		if (front) stick();
	}
	void playing(sfs::SolidPainter& P, const OhFrame& F, const shiver::Engine& E, int i, const OhPal& C) {
		if (E.bowN[i] <= 0.05f && swing[i] <= 0.04f) return;
		V3 f = F.to(foot(E, i));
		float px = P.eye.k / std::max(1.f, (f - P.eye.e).dot(P.eye.f));
		V3 t(std::cos(E.angle[i]), 0.f, -std::sin(E.angle[i])), out(std::sin(E.angle[i]), 0.f, std::cos(E.angle[i]));
		if (E.bowN[i] > 0.05f) {
			nvgSave(P.vg);
			nvgIntersectScissor(P.vg, mm2px(OH_DX - 1.f), mm2px(11.f), mm2px(OH_WIDE - OH_DX), mm2px(OH_WY - 14.2f));
			bow(P, F, along(E, i, E.C.at[i]) + out * 1.2f + t * (15.f * std::sin(stroke + i)), t, out, before(E, i, F.from(P.eye.e)), C);
			nvgRestore(P.vg);
		}
		if (swing[i] > 0.04f) {
			float k = 1.f - swing[i];
			V3 m = along(E, i, module->hitAt[i].load()) + out * (2.2f + 9.f * k);
			NVGcolor h = C.ink; h.a = std::min(1.f, 3.f * swing[i]);
			line(P.vg, P.eye.p(F.to(m)), P.eye.p(F.to(m + out * 14.f + V3(0, 3, 0))), 0.55f * px, h);
			NVGcolor g = OH_HOT; g.a = h.a;
			ball(P.vg, P.eye.p(F.to(m)), 1.9f * px, g);
		}
	}
	NVGcolor rodColour(const shiver::Engine& E, int i, const OhPal& C) const {
		float lv = clamp(1.3f * std::pow(E.energy[i], 0.35f) - 0.06f, 0.f, 1.f);       // a rod ringing in sympathy hardly shows
		NVGcolor c = nvgLerpRGBA(C.rod, OH_HOT, lv);
		return i == over ? nvgLerpRGBA(c, OH_HOT, 0.5f) : c;
	}
	void strip(NVGcontext* vg, const shiver::Engine& E, const OhPal& C) {
		float y0 = mm2px(OH_SY + OH_SH), cell = mm2px(OH_RW) / std::max(1, E.n);
		nvgBeginPath(vg); nvgRect(vg, mm2px(OH_SX), mm2px(OH_SY), mm2px(OH_SW), mm2px(OH_SH));
		NVGcolor bg = C.steel; bg.a = sfs::dark() ? 0.28f : 0.45f;
		nvgFillColor(vg, bg); nvgFill(vg);
		// the water against the wall behind them, all the way round
		if (E.level > 1e-5f) {
			const int EXT = (int)std::ceil(OH_LEAD / OH_RW * NW), M = NW + 2 * EXT;       // on round past the ends
			float top[NW * 2], H = mm2px(OH_SH);
			for (int i = 0; i <= M; i++) {
				float d = sheetAt(E, angleOf(E, i - EXT));
				d += wave[(i - EXT + NW) % NW] * clamp((d + 0.06f) / 0.1f, 0.f, 1.f);            // no waves on a dry floor
				top[i] = y0 - (d > 0.f ? H * (1.f - std::exp(-3.f * d)) : 0.f);    // shallow water drawn high, deep water never quite to the top
			}
			auto x = [&](int i) { return mm2px(clamp(OH_RX + OH_RW * (i - EXT) / NW, OH_SX, OH_SX + OH_SW)); };
			nvgBeginPath(vg); nvgMoveTo(vg, x(0), y0);
			for (int i = 0; i <= M; i++) nvgLineTo(vg, x(i), top[i]);
			nvgLineTo(vg, x(M), y0); nvgClosePath(vg);
			nvgFillColor(vg, C.water); nvgFill(vg);
			nvgBeginPath(vg);
			for (int i = 0, on = 0; i <= M; i++) { if (top[i] < y0) { if (on) nvgLineTo(vg, x(i), top[i]); else nvgMoveTo(vg, x(i), top[i]); on = 1; } else on = 0; }
			nvgStrokeColor(vg, sfs::SolidPainter::times(C.water, sfs::dark() ? 1.35f : 0.78f)); nvgStrokeWidth(vg, mm2px(0.2f)); nvgStroke(vg);
		}
		for (int k = 0; k < E.n; k++) {
			int i = E.rodAt[k];
			float x = stripX(E, k), h = tall(E, i), w = std::min(mm2px(0.9f), 0.4f * cell);
			nvgBeginPath(vg); nvgRect(vg, x - 0.5f * w, y0 - h, w, h);
			nvgFillColor(vg, rodColour(E, i, C)); nvgFill(vg);
		}
		for (int k = 0; k < E.n; k++) {                     // over every rod
			int i = E.rodAt[k];
			float x = stripX(E, k), h = tall(E, i);
			if (E.bowN[i] > 0.05f) {
				float y = y0 - h * E.C.at[i], d = 0.25f * cell * std::sin(stroke + i);
				line(vg, Vec(x - 1.1f * cell + d, y), Vec(x + 1.1f * cell + d, y), mm2px(0.55f), C.ink);
			}
			if (swing[i] > 0.04f) { NVGcolor g = OH_HOT; g.a = std::min(1.f, 3.f * swing[i]); ball(vg, Vec(x, y0 - h * module->hitAt[i].load()), mm2px(0.8f), g); }
		}
		if (held == STRIP && over < 0 && module && !module->stripStrikes) {     // the bow, off the end of the rods
			float x = clamp(pos.x, mm2px(OH_DX), mm2px(OH_WIDE - 1.f)), y = clamp(pos.y, mm2px(OH_SY), y0);
			line(vg, Vec(x - 1.1f * cell, y), Vec(x + 1.1f * cell, y), mm2px(0.55f), C.soft);
		}
		line(vg, Vec(mm2px(OH_SX), y0), Vec(mm2px(OH_SX + OH_SW), y0), mm2px(0.3f), sfs::SolidPainter::times(C.steel, 0.66f));
	}
	void body(NVGcontext* vg, std::shared_ptr<Font> font) {
		Shiver* m = module;
		const OhPal C = ohPal();
		const shiver::Engine& E = m->eng;
		OhFrame F = frameOf(m);
		sfs::Eye eye = eyeFor(m);
		sfs::SolidPainter P(vg, eye);
		V3 at = F.from(eye.e);

		{ std::vector<V3> s; for (int i = 0; i < 12; i++) { V3 q = F.to(ringPoint(0.8f * OH_RF, 0.f, i * (float)M_PI / 6.f)); s.push_back(V3(q.x, -8.f, q.z)); } P.shadow(s, C.shade); }

		float glow = clamp(1.2f * std::pow(E.floorE, 0.4f) - 0.2f, 0.f, 1.f) * 0.26f;
		NVGcolor steel = nvgLerpRGBA(C.steel, OH_HOT, glow);
		if (overPan || held == PAN) steel = nvgLerpRGBA(steel, OH_HOT, 0.15f);
		NVGcolor edge = sfs::SolidPainter::times(steel, 0.62f);
		auto pan = [&]() {
			band(P, F, OH_RF, 0.f, OH_RR, OH_YR, sfs::SolidPainter::times(steel, 0.9f), 0.16f, at);
			if (at.y < 0.f) P.disc(F.to(V3()), F.y, OH_RF, sfs::SolidPainter::times(steel, 0.68f));
			rim(P, F, edge, at);
		};
		auto top = [&]() {
			// above the rim: what stands behind the neck, the top of the pan, the neck, what stands before it
			std::vector<std::pair<float, int>> order;
			for (int i = 0; i < E.n; i++) order.push_back({-(foot(E, i) - at).len(), i});
			std::sort(order.begin(), order.end());
			float mid = -(V3(0, OH_YR, 0) - at).len();
			for (auto& q : order) if (!before(E, q.second, at)) playing(P, F, E, q.second, C);
			for (auto& q : order) if (q.first < mid) rod(P, F, E, q.second, C);
			band(P, F, OH_RR, OH_YR, OH_RN, OH_YS, steel, 0.13f, at);
			rim(P, F, edge, at);
			sfs::SolidPainter::Turned t[4] = {{0.f, OH_RN + 0.9f}, {OH_YN - OH_YS - 5.f, OH_RN}, {OH_YN - OH_YS - 1.f, OH_RN + 1.4f}, {OH_YN - OH_YS, OH_RN + 1.6f}};
			P.turned(F.to(V3(0, OH_YS, 0)), F.y, t, 4, C.steel);
			if (eye.faces(F.y, F.to(V3(0, OH_YN, 0)))) P.disc(F.to(V3(0, OH_YN, 0)), F.y, OH_RN + 0.4f, sfs::SolidPainter::times(C.steel, 0.45f));
			for (auto& q : order) if (q.first >= mid) rod(P, F, E, q.second, C);
			for (auto& q : order) if (before(E, q.second, at)) playing(P, F, E, q.second, C);
		};
		if (at.y > OH_YR) { pan(); top(); } else { top(); pan(); }

		strip(vg, E, C);

		if (!font || font->handle < 0) return;
		nvgFontFaceId(vg, font->handle); nvgTextLetterSpacing(vg, 0.f);
		int k = m->last.load();
		std::string name[2] = {"ROD", "WATER"}, val[2] = {k >= 0 && k < E.n ? Shiver::noteName(E.hz[k]) : "-", E.level < 5e-5f ? "dry" : string::f("%.1f mm", 1000.f * E.level)};
		float x[2] = {mm2px(OH_DX + 3.81f), mm2px(OH_WIDE - 5.08f)};
		for (int i = 0; i < 2; i++) {
			nvgTextAlign(vg, (i ? NVG_ALIGN_RIGHT : NVG_ALIGN_LEFT) | NVG_ALIGN_BASELINE);
			nvgFontSize(vg, mm2px(sfs::NVG_EM * sfs::TYPE_NOTE)); nvgFillColor(vg, C.soft);
			nvgText(vg, x[i], mm2px(15.2f), name[i].c_str(), NULL);
			nvgFontSize(vg, mm2px(sfs::NVG_EM * sfs::TYPE_LABEL)); nvgFillColor(vg, C.ink);
			nvgText(vg, x[i], mm2px(18.5f), val[i].c_str(), NULL);
		}
		// what the strip does: the one in force has a line under it
		static const char* WORD[2] = {"BOW", "STRIKE"};
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		for (int i = 0; i < 2; i++) {
			bool on = m->stripStrikes == (i == 1);
			nvgFillColor(vg, on ? C.ink : C.soft);
			float end = nvgText(vg, mm2px(OH_WX[i]), mm2px(OH_WY), WORD[i], NULL);
			if (on) line(vg, Vec(mm2px(OH_WX[i]), mm2px(OH_WY + 0.65f)), Vec(end, mm2px(OH_WY + 0.65f)), mm2px(0.3f), OH_HOT);
		}
	}
};

struct ShiverWidget : ModuleWidget {
	ShiverWidget(Shiver* module) {
		setModule(module);
		setPanel(sfs::themedPanel("shiver"));
		ShiverDisplay* disp = new ShiverDisplay();
		disp->module = module;
		disp->box.size = Vec(box.size.x, mm2px(OH_RULE));
		addChild(disp);
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("SHIVER");
		lbl->divider(5.08f, OH_RULE, OH_WIDE - 5.08f, OH_RULE);

		static const char* SET[6] = {"SIZE", "RODS", "ORDER", "TUNING", "ROOT", "SCALE"};
		for (int i = 0; i < 6; i++) {
			lbl->trim(OH_LX[0], OH_LY + OH_LP * i, SET[i]);
			lbl->link(OH_LX[0], OH_LY + OH_LP * i, OH_LX[1], OH_LY + OH_LP * i);
			addParam(createParamCentered<Trimpot>(mm2px(Vec(OH_LX[0], OH_LY + OH_LP * i)), module, Shiver::SIZE_PARAM + i));
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(OH_LX[1], OH_LY + OH_LP * i)), module, Shiver::SIZE_INPUT + i));
		}
		static const char* KN[10] = {"WATER", "TILT X", "TILT Y", "SWAY", "BEND", "RING", "MALLET", "PRESS", "HEIGHT", "AROUND"};
		for (int i = 0; i < 10; i++) {
			float x = OH_X0 + OH_XP * i;
			lbl->rogan(x, OH_YK, KN[i]);
			lbl->link(x, OH_YK, x, OH_YC);
			addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(x, OH_YK)), module, Shiver::WATER_PARAM + i));
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(x, OH_YC)), module, Shiver::WATER_INPUT + i));
		}
		lbl->zeroMark(OH_X0 + OH_XP, OH_YK, 5.3f);
		lbl->zeroMark(OH_X0 + 2.f * OH_XP, OH_YK, 5.3f);
		lbl->divider(OH_X0 + 5.5f * OH_XP, 88.9f, OH_X0 + 5.5f * OH_XP, 110.49f);
		static const char* IN[6] = {"V/OCT", "STRIKE", "BOW", "VEL", "TAP", "RUB"};
		for (int i = 0; i < 6; i++) {
			lbl->jack(OH_X0 + OH_XP * i, OH_YF, IN[i]);
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(OH_X0 + OH_XP * i, OH_YF)), module, Shiver::VOCT_INPUT + i));
		}
		static const char* ON[4] = {"WATER X", "WATER Y", "LEFT", "RIGHT"};
		for (int i = 0; i < 4; i++) {
			lbl->jackOnPlate(OH_X0 + OH_XP * (6 + i), OH_YF, ON[i]);
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(OH_X0 + OH_XP * (6 + i), OH_YF)), module, Shiver::WATERX_OUTPUT + i));
		}
	}
	void appendContextMenu(Menu* menu) override {
		Shiver* m = dynamic_cast<Shiver*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("New scatter (for the Scattered arrangement)", "", [=]() { m->seed = random::u32(); }));
		sfs::rootCvMenu(menu, m, Shiver::ROOT_INPUT, m->rootCv);
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Drag along the strip to bow the rods, or to strike them (BOW and STRIKE choose)."));
		menu->addChild(createMenuLabel("Click a rod in the drawing to strike it."));
		menu->addChild(createMenuLabel("Click the pan to tap it, or drag it to tilt it (double-click: level)."));
		menu->addChild(createMenuLabel("Drag anywhere else to turn the drawing (double-click: back)."));
	}
};

Model* modelShiver = createModel<Shiver, ShiverWidget>("Shiver");
