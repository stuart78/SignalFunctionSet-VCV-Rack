// =============================================================================
// Harmonium: an Indian hand harmonium.
//
// Notes come from V/OCT + GATE or from a click on the keys. Every key plays
// each set of reeds whose stop is drawn: bass, male and female, an octave apart.
// Five drones and a coupler are worked from the front of the case or by gates.
// The air comes from a hand on the bellows (the module's own LFO, PUMP, or a
// drag on the drawing), with a steady pressure beside it.
//
// The sound is src/harmonium-engine.hpp, on the reeds and air Shruti uses
// (src/free-reed.hpp). Design: docs/harmonium-design.md.
// =============================================================================
#include "plugin.hpp"
#include "panel-style.hpp"
#include "preview.hpp"
#include "waveguide.hpp"
#include "root-cv.hpp"
#include "harmonium-engine.hpp"
#include "solid-view.hpp"
#include <atomic>
#include <cmath>
#include <string>

static const int HM_ND = harmonium::ND;
static const int HM_NK = harmonium::NK;
static const float HM_GAIN = 1.8f;          // volts for one unit of the engine
static const float HM_STEADY_MAX = 1.2f;    // kPa with PRESSURE fully up
static const char* const HM_NOTES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char* const HM_SARGAM[12] = {"Sa", "komal Re", "Re", "komal Ga", "Ga", "Ma", "tivra Ma", "Pa",
                                          "komal Dha", "Dha", "komal Ni", "Ni"};
static const int HM_DRONE[5] = {0, 5, 7, 11, 12};

struct Harmonium : Module {
	enum ParamId {
		RATE_PARAM, RESERVOIR_PARAM, STROKE_PARAM, PRESSURE_PARAM,
		BASS_PARAM, MALE_PARAM, FEMALE_PARAM,
		TREMOLO_PARAM, SPEED_PARAM,
		DETUNE_PARAM, TONE_PARAM, ROOT_PARAM,
		ENUMS(DRONE_PARAM, 5), COUPLER_PARAM,
		RELEASE_PARAM, DRONE_LEVEL_PARAM, NOISE_PARAM,      // on the context menu
		PARAMS_LEN
	};
	enum InputId {
		RATE_INPUT, RESERVOIR_INPUT, STROKE_INPUT, PRESSURE_INPUT,
		BASS_INPUT, MALE_INPUT, FEMALE_INPUT,
		TREMOLO_INPUT, SPEED_INPUT,
		DETUNE_INPUT, TONE_INPUT, ROOT_INPUT,
		PUMP_INPUT, VOCT_INPUT, GATE_INPUT,
		ENUMS(DRONE_INPUT, 5), COUPLER_INPUT,
		INPUTS_LEN
	};
	enum OutputId { PRESSURE_OUTPUT, LEFT_OUTPUT, RIGHT_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	harmonium::Engine eng;
	freereed::Pump bellows;
	dsp::SchmittTrigger stopTrig[HM_ND + 1], gateTrig[16];     // the drones, then the coupler
	int ctl = 0;
	int root = 0;                              // as it is now, knob and CV together

	std::atomic<bool> dragging{false};         // the bellows moved on the drawing
	std::atomic<float> dragTo{0.f};
	std::atomic<uint64_t> hand{0};             // keys the mouse is on
	sfs::Turn view{-0.40f, 0.68f};             // where the drawing is seen from

	// menu
	int note[HM_ND];                           // each drone, semitones above the root
	bool just = false;
	bool coupleUp = false;
	bool stopToggles = false;                  // a stop's jack: false draws it while high, true flips it on each trigger
	bool pump10 = false;
	bool uneven = true;
	int rootCv = sfs::ROOT_CV_VOCT;

	struct StrokeQ : ParamQuantity {
		std::string getDisplayValueString() override { return string::f("pushes at up to %.2f kPa", freereed::P_HAND * getValue()); }
	};
	struct ReservoirQ : ParamQuantity {
		std::string getDisplayValueString() override { return string::f("%.2f litres", 0.15f * std::pow(40.f, getValue())); }
	};
	struct PressureQ : ParamQuantity {
		std::string getDisplayValueString() override { return string::f("%.2f kPa", HM_STEADY_MAX * getValue()); }
	};
	struct StopQ : SwitchQuantity {
		std::string getLabel() override {
			Harmonium* m = dynamic_cast<Harmonium*>(module);
			int i = paramId - DRONE_PARAM;
			if (i >= HM_ND) return m && m->coupleUp ? "Coupler (each key also plays the one an octave above)" : "Coupler (each key also plays the one an octave below)";
			return m ? string::f("Drone %d, %s (%s)", i + 1, m->droneName(i).c_str(), HM_SARGAM[m->note[i] % 12]) : string::f("Drone %d", i + 1);
		}
		std::string getDescription() override {
			Harmonium* m = dynamic_cast<Harmonium*>(module);
			int i = paramId - DRONE_PARAM;
			if (m && !m->stopToggles && m->inputs[DRONE_INPUT + i].isConnected()) return "Its jack is patched, so the gate controls it";
			return i < HM_ND ? "Right-click to choose its note" : "";
		}
	};

	Harmonium() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(RATE_PARAM, 0.f, 1.f, std::log(12.f) / std::log(80.f), "Pumping rate (used while PUMP is unpatched)", " strokes/s", 80.f, 0.05f);
		configParam<ReservoirQ>(RESERVOIR_PARAM, 0.f, 1.f, 0.7f, "Reservoir (a small one follows every stroke, a large one evens them out)");
		configParam<StrokeQ>(STROKE_PARAM, 0.f, 1.f, 0.8f, "Stroke (how hard the bellows are pushed)");
		configParam<PressureQ>(PRESSURE_PARAM, 0.f, 1.f, 0.f, "Steady pressure, added to the pump's");
		configParam(BASS_PARAM, 0.f, 1.f, 1.f, "Bass stop (reeds an octave below the keys)", "%", 0.f, 100.f);
		configParam(MALE_PARAM, 0.f, 1.f, 1.f, "Male stop (reeds at the keys' own pitch)", "%", 0.f, 100.f);
		configParam(FEMALE_PARAM, 0.f, 1.f, 0.f, "Female stop (reeds an octave above the keys)", "%", 0.f, 100.f);
		configParam(TREMOLO_PARAM, 0.f, 1.f, 0.f, "Tremolo depth", "%", 0.f, 100.f);
		configParam(SPEED_PARAM, 0.f, 1.f, 0.5f, "Tremolo speed (faster with more air)", " Hz at 0.8 kPa", 9.f, 5.f / 3.f);
		configParam(DETUNE_PARAM, 0.f, 30.f, 3.f, "Detune (between the sets of reeds)", " cents");
		configParam(TONE_PARAM, 0.f, 1.f, 0.6f, "Tone (how far the case is open)", "%", 0.f, 100.f);
		configSwitch(ROOT_PARAM, 0.f, 11.f, 0.f, "Root (of the drones and of just intonation)", std::vector<std::string>(HM_NOTES, HM_NOTES + 12));
		for (int i = 0; i < HM_ND + 1; i++)
			configSwitch<StopQ>(DRONE_PARAM + i, 0.f, 1.f, 0.f, i < HM_ND ? string::f("Drone %d", i + 1) : "Coupler", {"In", "Drawn"});
		configParam(RELEASE_PARAM, 0.f, 1.f, std::log(15.f) / std::log(500.f), "Release", " s", 500.f, 0.01f);
		configParam(DRONE_LEVEL_PARAM, 0.f, 1.f, 0.7f, "Drone level", "%", 0.f, 100.f);
		configParam(NOISE_PARAM, 0.f, 1.f, 0.3f, "Air and key noise", "%", 0.f, 100.f);
		configInput(RATE_INPUT, "Pumping rate (1 V per doubling)");
		static const char* const CV[10] = {"Reservoir", "Stroke", "", "Bass stop", "Male stop", "Female stop", "Tremolo depth", "Tremolo speed", "", "Tone"};
		for (int i = 0; i < 10; i++) if (CV[i][0]) configInput(RESERVOIR_INPUT + i, std::string(CV[i]) + " (±5 V = the whole range)");
		configInput(PRESSURE_INPUT, "Steady pressure (0-10 V = the whole range)");
		configInput(DETUNE_INPUT, "Detune (±5 V = the whole range)");
		configInput(ROOT_INPUT, sfs::ROOT_CV_QUANTIZED_NAME);
		setPumpRange(false);
		configInput(VOCT_INPUT, "V/OCT (polyphonic, to the nearest key)");
		configInput(GATE_INPUT, "Gate (polyphonic: plays the key of its V/OCT channel's note)");
		for (int d = 0; d < HM_ND; d++) { configInput(DRONE_INPUT + d, string::f("Drone %d", d + 1)); note[d] = HM_DRONE[d]; }
		configInput(COUPLER_INPUT, "Coupler");
		configOutput(PRESSURE_OUTPUT, "Air pressure (10 V = 1.6 kPa)");
		configOutput(LEFT_OUTPUT, "Left");
		configOutput(RIGHT_OUTPUT, "Right");
	}

	std::string droneName(int d) const {
		int k = root + note[d];
		return string::f("%s%d", HM_NOTES[k % 12], 3 + k / 12);
	}
	void onSampleRateChange(const SampleRateChangeEvent& e) override { eng.setSampleRate(e.sampleRate); }
	void setPumpRange(bool ten) {
		pump10 = ten;
		configInput(PUMP_INPUT, string::f("Pump (replaces the internal LFO: above 0 V pushes, %d V is a full push, and coming to rest near 0 V lets the air out)", ten ? 10 : 5));
	}
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		for (int d = 0; d < HM_ND; d++) note[d] = HM_DRONE[d];
		just = coupleUp = stopToggles = false; uneven = true;
		setPumpRange(false);
		sfs::rootCvSet(this, ROOT_INPUT, rootCv, sfs::ROOT_CV_VOCT);
		view.reset();
		eng.reset();
	}

	float knob(int p, int in, float perVolt = 0.1f) {
		return clamp(params[p].getValue() + inputs[in].getVoltage() * perVolt, 0.f, 1.f);
	}
	bool drawn(int i) {
		return inputs[DRONE_INPUT + i].isConnected() && !stopToggles ? stopTrig[i].isHigh() : params[DRONE_PARAM + i].getValue() > 0.5f;
	}

	void controls(float dt) {
		harmonium::Controls& C = eng.C;
		C.reservoir = knob(RESERVOIR_PARAM, RESERVOIR_INPUT);
		C.stroke = knob(STROKE_PARAM, STROKE_INPUT);
		C.steady = HM_STEADY_MAX * knob(PRESSURE_PARAM, PRESSURE_INPUT);
		for (int s = 0; s < 3; s++) C.stop[s] = knob(BASS_PARAM + s, BASS_INPUT + s);
		C.tremolo = knob(TREMOLO_PARAM, TREMOLO_INPUT);
		C.tremHz = 5.f / 3.f * std::pow(9.f, knob(SPEED_PARAM, SPEED_INPUT));
		C.detune = clamp(params[DETUNE_PARAM].getValue() + 3.f * inputs[DETUNE_INPUT].getVoltage(), 0.f, 30.f);
		C.tone = knob(TONE_PARAM, TONE_INPUT);
		int rs = (int)std::lround(params[ROOT_PARAM].getValue() + sfs::rootCvSemis(inputs[ROOT_INPUT].getVoltage(), rootCv));
		root = ((rs % 12) + 12) % 12;
		C.root = (float)root; C.just = just;
		C.release = 0.01f * std::pow(500.f, params[RELEASE_PARAM].getValue());
		C.droneLevel = params[DRONE_LEVEL_PARAM].getValue();
		C.air = params[NOISE_PARAM].getValue();
		for (int d = 0; d < HM_ND; d++) { C.drone[d] = drawn(d); C.note[d] = note[d]; }
		C.coupler = drawn(HM_ND); C.couple = coupleUp ? 12 : -12;

		uint64_t keys = hand.load();
		bool gated = inputs[GATE_INPUT].isConnected();
		int ng = inputs[GATE_INPUT].getChannels();
		int n = gated ? std::max(ng, inputs[VOCT_INPUT].getChannels()) : inputs[VOCT_INPUT].getChannels();
		for (int c = 0; c < std::min(n, 16); c++) {
			// a mono gate plays the key of every note on the V/OCT cable
			if (gated && !gateTrig[ng == 1 ? 0 : c].isHigh()) continue;
			keys |= 1ull << harmonium::keyFor(12.f * inputs[VOCT_INPUT].getPolyVoltage(c));
		}
		for (int k = 0; k < HM_NK; k++) C.key[k] = (keys >> k) & 1;

		if (dragging.load()) bellows.dragged(dragTo.load(), dt);
		else if (inputs[PUMP_INPUT].isConnected())
			{
			float v = inputs[PUMP_INPUT].getVoltage(), u = clamp(v / (pump10 ? 10.f : 5.f), 0.f, 1.25f);
			bellows.driven(u, dt, v, freereed::P_HAND * C.stroke * u);
		}
		else
			bellows.free(0.05f * std::pow(80.f, params[RATE_PARAM].getValue()) * std::exp2(inputs[RATE_INPUT].getVoltage()), dt, uneven ? 1.f : 0.f);
		C.letOut = bellows.stopped;
		C.push = bellows.push; C.intake = bellows.intake;
	}

	void process(const ProcessArgs& args) override {
		// every trigger runs every sample, so a gate shorter than a control step is still seen
		for (int i = 0; i < HM_ND + 1; i++)
			if (stopTrig[i].process(inputs[DRONE_INPUT + i].getVoltage(), 0.1f, 1.f) && stopToggles)
				params[DRONE_PARAM + i].setValue(params[DRONE_PARAM + i].getValue() > 0.5f ? 0.f : 1.f);
		int ng = inputs[GATE_INPUT].getChannels();
		for (int c = 0; c < 16; c++) gateTrig[c].process(c < ng ? inputs[GATE_INPUT].getVoltage(c) : 0.f, 0.1f, 1.f);
		if (ctl-- <= 0) { ctl = freereed::BLOCK - 1; controls(freereed::BLOCK * args.sampleTime); }
		float l, r;
		eng.next(l, r);
		outputs[LEFT_OUTPUT].setVoltage(sfs::softClip(HM_GAIN * l));
		outputs[RIGHT_OUTPUT].setVoltage(sfs::softClip(HM_GAIN * r));
		outputs[PRESSURE_OUTPUT].setVoltage(eng.p * (10.f / freereed::P_MAX));
	}

	json_t* dataToJson() override {
		json_t* r = json_object();
		json_t* a = json_array();
		for (int d = 0; d < HM_ND; d++) json_array_append_new(a, json_integer(note[d]));
		json_object_set_new(r, "drones", a);
		json_object_set_new(r, "just", json_boolean(just));
		json_object_set_new(r, "coupleUp", json_boolean(coupleUp));
		json_object_set_new(r, "stopToggles", json_boolean(stopToggles));
		json_object_set_new(r, "pump10", json_boolean(pump10));
		json_object_set_new(r, "uneven", json_boolean(uneven));
		sfs::rootCvToJson(r, rootCv);
		view.toJson(r);
		return r;
	}
	void dataFromJson(json_t* r) override {
		json_t* j;
		if ((j = json_object_get(r, "drones")))
			for (int d = 0; d < HM_ND; d++) if (json_t* v = json_array_get(j, d)) note[d] = clamp((int)json_integer_value(v), 0, harmonium::DRONE_MAX);
		if ((j = json_object_get(r, "just"))) just = json_boolean_value(j);
		if ((j = json_object_get(r, "coupleUp"))) coupleUp = json_boolean_value(j);
		if ((j = json_object_get(r, "stopToggles"))) stopToggles = json_boolean_value(j);
		if ((j = json_object_get(r, "pump10"))) setPumpRange(json_boolean_value(j));
		if ((j = json_object_get(r, "uneven"))) uneven = json_boolean_value(j);
		sfs::rootCvFromJson(r, this, ROOT_INPUT, rootCv);
		view.fromJson(r);
	}
};

// ── the browser preview: a chord over two drones ──
static Harmonium* harmoniumPreview() {
	const float SR = 12000.f;
	Harmonium* m = new Harmonium();
	Module::SampleRateChangeEvent e; e.sampleRate = SR; e.sampleTime = 1.f / SR;
	m->onSampleRateChange(e);
	m->uneven = false;
	m->params[Harmonium::DRONE_PARAM + 0].setValue(1.f);
	m->params[Harmonium::DRONE_PARAM + 2].setValue(1.f);
	m->hand = (1ull << 16) | (1ull << 19) | (1ull << 24);
	m->params[Harmonium::RATE_PARAM].setValue(0.68f);
	int64_t frame = 0;
	sfs::previewRun(*m, 1.22f, frame, SR);
	return m;
}
SFS_PREVIEW(Harmonium, harmoniumPreview);

// ── layout, mm ──
static const float HM_CX[12] = {11.43f, 24.13f, 36.83f, 49.53f, 62.23f, 74.93f, 87.63f, 100.33f, 113.03f, 125.73f, 138.43f, 151.13f};
static const float HM_YK = 93.98f, HM_YC = 105.41f, HM_YF = 120.65f;
static const float HM_RULE = 82.55f;
// the drawing
static const float HM_WIDE = 162.56f;
// The instrument itself, mm, x across it, y up from the table, z toward its player
static const float HM_BX = 64.f, HM_BZ = 20.f;                // half its width and depth
static const float HM_BED = 11.f, HM_LID = 19.5f;             // the key bed, and the higher part behind the keys
static const float HM_KZ0 = -2.f, HM_KZ1 = 17.4f, HM_BKZ1 = 9.2f;    // the keys' back and front, and a black one's front
static const float HM_KW = 4.76f, HM_KY = 15.6f, HM_BKY = 18.2f;     // a white key's width, and the tops of both kinds
static const float HM_KX0 = -12.5f * HM_KW;
static const float HM_DIP = 2.2f;                             // how far a key's front goes down
static const float HM_BH = 18.5f, HM_BMAX = 0.72f;            // the bellows: height, and widest swing, radians
static const float HM_SX[6] = {-52.f, -34.f, -16.f, 2.f, 20.f, 41.f};       // the stops across the front
static const float HM_SY = 5.6f, HM_PULL = 6.f;

struct HmPal { NVGcolor ink, soft, wood, cloth, white, black, knob, slot, shade; };
static inline HmPal hmPal() {
	const sfs::Theme& T = sfs::theme();
	if (sfs::dark())
		return {T.ink, T.inkSoft, nvgRGB(0x6C, 0x6C, 0x74), nvgRGB(0x58, 0x58, 0x60), nvgRGB(0xD6, 0xD6, 0xDC), nvgRGB(0x2A, 0x2A, 0x30), nvgRGB(0xB4, 0xB4, 0xBC), nvgRGB(0x26, 0x26, 0x2A), nvgRGBA(0, 0, 0, 0x0A)};
	return {T.ink, T.inkSoft, nvgRGB(0xE2, 0xE2, 0xE9), nvgRGB(0xC6, 0xC6, 0xD0), nvgRGB(0xFF, 0xFF, 0xFF), nvgRGB(0x4C, 0x4C, 0x55), nvgRGB(0xF4, 0xF4, 0xF8), nvgRGB(0x8A, 0x8A, 0x94), nvgRGBA(0x20, 0x20, 0x38, 0x05)};
}
static const NVGcolor HM_HOT = nvgRGB(0xEC, 0x65, 0x2E);

// The harmonium as a solid thing that can be turned. A press on a key plays it
// and a drag slides along the keys, the bellows are dragged to pump, and a drag
// anywhere else turns the instrument.
struct HarmoniumDisplay : OpaqueWidget {
	typedef sfs::V3 V3;
	Harmonium* module = nullptr;
	sfs::PreviewInstance<Harmonium> preview;
	enum { NONE, KEYS, BELLOWS, TURN };
	int held = NONE, stuck = 0;
	bool hover = false;
	float grab = 0.f, drag = 0.f;
	Vec pos, along;
	float dip[HM_NK] = {}, pull[HM_ND + 1] = {};      // where each key and stop is drawn, on its way to where it is

	void step() override { preview.step(); move(module, 0.4f); OpaqueWidget::step(); }
	void move(Harmonium* m, float k) {
		if (!m) return;
		for (int i = 0; i < HM_NK; i++) dip[i] += ((m->eng.down[i] ? 1.f : 0.f) - dip[i]) * k;
		for (int i = 0; i < HM_ND + 1; i++) pull[i] += (((i < HM_ND ? m->eng.C.drone[i] : m->eng.C.coupler) ? 1.f : 0.f) - pull[i]) * k;
	}

	static sfs::Eye eyeFor(Harmonium* m) {
		static const std::vector<V3> pts = []() {
			std::vector<V3> v;
			for (int i = 0; i < 8; i++) v.push_back(V3(i & 1 ? HM_BX : -HM_BX, i & 2 ? HM_LID : 0.f, i & 4 ? HM_BZ : -HM_BZ));
			for (float x : {-HM_BX, HM_BX}) for (float a : {0.3f, HM_BMAX}) v.push_back(rim(x, HM_BH + 1.f, a));
			for (int i = 0; i < 6; i++) v.push_back(V3(HM_SX[i], HM_SY - 2.f, HM_BZ + HM_PULL + 3.f));
			return v;
		}();
		sfs::Turn home(-0.40f, 0.68f);
		const sfs::Turn& t = m ? m->view : home;
		sfs::Eye e;
		e.set(t.yaw, t.el, V3(0.f, 9.f, -3.f), 260.f);
		// as large as fits, and a little lower where it would cover the AIR reading
		for (int i = 0; i < 24; i++) {
			float top = 14.f + 0.25f * i;
			e.fit(pts, Rect(mm2px(Vec(7.62f, top)), mm2px(Vec(HM_WIDE - 15.24f, HM_RULE - 3.f - top))));
			std::vector<Vec> q;
			for (const V3& p : pts) q.push_back(e.p(p));
			q = sfs::hullOf(q);
			if (!sfs::insidePoly(q, mm2px(Vec(HM_WIDE - 20.f, 19.f))) && !sfs::insidePoly(q, mm2px(Vec(HM_WIDE - 9.f, 19.f)))) break;
		}
		return e;
	}
	// the bellows, hinged along the foot of the case's back
	static V3 rim(float x, float h, float a) { return V3(x, 0.6f + h * std::cos(a), -HM_BZ - h * std::sin(a)); }
	static float swing(Harmonium* m) { return 0.10f + (HM_BMAX - 0.10f) * (1.f - clamp(m->bellows.board, 0.f, 1.f)); }
	static void boardOf(float a, V3* c) {
		V3 t(0.f, -std::sin(a) * 1.8f, -std::cos(a) * 1.8f);
		for (int i = 0; i < 8; i++) c[i] = rim(i & 1 ? HM_BX - 1.f : 1.f - HM_BX, i & 2 ? HM_BH + 0.6f : 0.f, a) + (i & 4 ? V3() : t);
	}
	static V3 stopAt(int i, float out) { return V3(HM_SX[i], HM_SY, HM_BZ + 0.8f + HM_PULL * out); }

	static bool isBlack(int k) { return (0x54A >> (k % 12)) & 1; }
	// A key's eight corners. Its back edge stays where it is and its front goes down.
	static void keyOf(int k, float d, V3* c) {
		static const int WH[12] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};
		bool b = isBlack(k);
		float x = HM_KX0 + (7 * (k / 12) + WH[k % 12]) * HM_KW, x0 = b ? x + HM_KW - 1.4f : x + 0.12f, x1 = b ? x0 + 2.8f : x + HM_KW - 0.12f;
		float z1 = b ? HM_BKZ1 : HM_KZ1, top = b ? HM_BKY : HM_KY, foot = b ? HM_KY : HM_BED + 0.6f;
		float f = HM_DIP * d * (z1 - HM_KZ0) / (HM_KZ1 - HM_KZ0);
		for (int i = 0; i < 8; i++) c[i] = V3(i & 1 ? x1 : x0, (i & 2 ? top : foot) - (i & 4 ? (i & 2 ? f : b ? 0.f : std::min(f, 0.5f)) : 0.f), i & 4 ? z1 : HM_KZ0);
		if (b) { c[6].z -= 0.9f; c[7].z -= 0.9f; }       // a black key's front slopes
	}
	static sfs::Box3 lidBox() { return {V3(-HM_BX, HM_BED, -HM_BZ), V3(HM_BX, HM_LID, HM_KZ0)}; }

	// the furthest from the eye along the keyboard first
	static void keyOrder(const sfs::Eye& eye, int* order) {
		float dist[HM_NK];
		for (int k = 0; k < HM_NK; k++) { V3 c[8]; keyOf(k, 0.f, c); order[k] = k; dist[k] = std::fabs(0.5f * (c[0].x + c[1].x) - eye.e.x); }
		std::sort(order, order + HM_NK, [&](int a, int b) { return dist[a] > dist[b]; });
	}
	int keyAt(const sfs::Eye& e, Vec p) const {
		// from behind, the back of the case is in the way
		if (e.e.z < HM_KZ0) {
			sfs::SolidPainter P(nullptr, e);
			V3 c[8]; for (int i = 0; i < 8; i++) c[i] = lidBox().c(i);
			if (sfs::insidePoly(P.outline(c, 8), p)) return -1;
		}
		// as they are painted, the last one first
		int order[HM_NK];
		keyOrder(e, order);
		sfs::SolidPainter P(nullptr, e);
		for (int pass = 1; pass >= 0; pass--) for (int i = HM_NK - 1; i >= 0; i--) {
			int k = order[i];
			V3 c[8]; keyOf(k, dip[k], c);
			if (isBlack(k) == (pass == 1) && sfs::insidePoly(P.outline(c, 8), p)) return k;
		}
		return -1;
	}
	bool onBellows(const sfs::Eye& e, Vec p) const {
		if (!module) return false;
		sfs::SolidPainter P(nullptr, e);
		V3 c[12]; boardOf(swing(module), c);
		for (int i = 0; i < 4; i++) c[8 + i] = rim(i & 1 ? HM_BX : -HM_BX, i & 2 ? HM_BH : 0.f, 0.f);
		if (!sfs::insidePoly(P.outline(c, 12), p)) return false;
		if (e.e.z < -HM_BZ) return true;
		V3 q[8], l[8];
		for (int i = 0; i < 8; i++) { q[i] = sfs::Box3{V3(-HM_BX, 0, -HM_BZ), V3(HM_BX, HM_BED, HM_BZ)}.c(i); l[i] = lidBox().c(i); }
		return !sfs::insidePoly(P.outline(q, 8), p) && !sfs::insidePoly(P.outline(l, 8), p);
	}
	void onHover(const HoverEvent& e) override { hover = module && onBellows(eyeFor(module), e.pos); OpaqueWidget::onHover(e); }
	void onLeave(const LeaveEvent& e) override { hover = false; }
	void onButton(const ButtonEvent& e) override {
		if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_PRESS && (e.mods & RACK_MOD_MASK) == 0 && e.pos.y > mm2px(11.f)) {
			sfs::Eye eye = eyeFor(module);
			int k = keyAt(eye, e.pos);
			held = k >= 0 ? KEYS : onBellows(eye, e.pos) ? BELLOWS : TURN;
			pos = e.pos; drag = 0.f; grab = module->bellows.board;
			module->dragTo = grab;
			if (held == KEYS) module->hand = 1ull << k;
			// the way the board's top edge goes on the screen as it closes
			along = eye.p(rim(0, HM_BH, 0.10f)).minus(eye.p(rim(0, HM_BH, HM_BMAX)));
			if (along.norm() < mm2px(6.f)) along = Vec(0.f, eye.e.z > 0.f ? mm2px(8.f) : -mm2px(8.f));
			e.consume(this);
			return;
		}
		Widget::onButton(e);          // the strip with the title still moves the module
	}
	void onDragStart(const DragStartEvent& e) override { if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && held == BELLOWS) module->dragging = true; }
	void onDragMove(const DragMoveEvent& e) override {
		if (!module) return;
		Vec d = e.mouseDelta.div(getAbsoluteZoom());
		if (held == KEYS) {
			pos = pos.plus(d);
			int k = keyAt(eyeFor(module), pos);
			module->hand = k >= 0 ? 1ull << k : 0ull;
		}
		if (held == BELLOWS) {
			drag += d.dot(along) / along.square();
			module->dragTo = clamp(grab + drag, 0.f, 1.f);
		}
		if (held == TURN) module->view.drag(d);
	}
	void onDragEnd(const DragEndEvent& e) override { if (module) { module->dragging = false; module->hand = 0ull; } held = NONE; }
	void onDoubleClick(const DoubleClickEvent& e) override { if (module && held == TURN) module->view.reset(); }

	void draw(const DrawArgs& args) override {
		if (!module) { module = preview.draw(harmoniumPreview); move(module, 1.f); draw(args); module = nullptr; return; }
		body(args.vg, sfs::panelFont());
	}
	void body(NVGcontext* vg, std::shared_ptr<Font> font) {
		Harmonium* m = module;
		const HmPal C = hmPal();
		const harmonium::Engine& E = m->eng;
		sfs::Eye eye = eyeFor(m);
		sfs::SolidPainter P(vg, eye);
		bool type = font && font->handle >= 0;
		if (type) { nvgFontFaceId(vg, font->handle); nvgTextLetterSpacing(vg, 0.f); }
		float a = swing(m);

		{
			std::vector<V3> foot;
			for (int i = 0; i < 4; i++) foot.push_back(V3(i & 1 ? HM_BX : -HM_BX, 0.f, i & 2 ? HM_BZ : -HM_BZ));
			P.shadow(foot, C.shade);
		}
		sfs::Scene S;
		S.add({V3(-HM_BX, 0, -HM_BZ), V3(HM_BX, HM_BED, HM_BZ)}, [&]() {
			P.box({V3(-HM_BX, 0, -HM_BZ), V3(HM_BX, HM_BED, HM_BZ)}, C.wood);
			if (!type || !eye.faces(V3(0, 0, 1), V3(0, 0, HM_BZ))) return;
			for (int i = 0; i < HM_ND + 1; i++) {        // each stop's name on the wood beside it
				P.onto(V3(HM_SX[i] + 3.4f, HM_SY - 0.9f, HM_BZ), V3(1, 0, 0), V3(0, -1, 0));
				nvgFontSize(vg, sfs::NVG_EM * 2.6f);
				nvgFillColor(vg, pull[i] > 0.5f ? C.ink : C.soft);
				nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
				nvgText(vg, 0.f, 0.f, i == HM_ND ? "COUPLER" : m->droneName(i).c_str(), NULL);
				nvgRestore(vg);
			}
		});
		S.add(lidBox(), [&]() {
			P.box(lidBox(), C.wood);
			// three slots for the sound, cut into the top
			for (int i = 0; i < 3; i++) {
				float z0 = -HM_BZ + 3.4f + 4.7f * i, z1 = z0 + 2.0f, x = HM_BX - 9.f, zf = eye.e.z > z0 ? z0 : z1;
				Vec q[4] = {eye.p(V3(-x, HM_LID, z0)), eye.p(V3(x, HM_LID, z0)), eye.p(V3(x, HM_LID, z1)), eye.p(V3(-x, HM_LID, z1))};
				P.fill(q, 4, C.slot, 0.9f);
				std::vector<Vec> wall = {eye.p(V3(-x, HM_LID, zf)), eye.p(V3(x, HM_LID, zf)), eye.p(V3(x, HM_LID - 1.1f, zf)), eye.p(V3(-x, HM_LID - 1.1f, zf))};
				wall = sfs::SolidPainter::clip(wall, std::vector<Vec>(q, q + 4));
				if (wall.size() > 2) { P.path(wall.data(), (int)wall.size()); nvgFillColor(vg, sfs::SolidPainter::times(C.wood, 0.72f)); nvgFill(vg); }
			}
		});
		for (float s : {-1.f, 1.f}) {                    // the blocks at either end of the keys
			float x = HM_KX0 + 25.f * HM_KW + 0.3f;
			sfs::Box3 b = {V3(s < 0 ? -HM_BX : x, HM_BED, HM_KZ0), V3(s < 0 ? -x : HM_BX, HM_KY + 1.4f, HM_BZ)};
			S.add(b, [&P, &C, b]() { P.box(b, C.wood); });
		}
		float kx = -HM_KX0 + 0.3f;
		sfs::Box3 rail = {V3(-kx, HM_BED, HM_KZ1 + 0.5f), V3(kx, HM_BED + 2.f, HM_BZ)};
		S.add(rail, [&]() { P.box(rail, C.wood); });
		S.add({V3(-kx, HM_BED, HM_KZ0), V3(kx, HM_BKY, HM_KZ1 + 0.5f)}, [&]() { keys(P, eye, E, C, kx); });
		for (int i = 0; i < HM_ND + 1; i++) {
			S.add({V3(HM_SX[i] - 2.6f, HM_SY - 2.6f, HM_BZ), V3(HM_SX[i] + 2.6f, HM_SY + 2.6f, HM_BZ + HM_PULL + 5.f)}, [&, i]() {
				float out = 0.8f + HM_PULL * pull[i], lv = i == HM_ND ? pull[i] : clamp(E.dlevel[i], 0.f, 1.f);
				const sfs::SolidPainter::Turned stem[2] = {{0.f, 0.75f}, {out, 0.75f}};
				const sfs::SolidPainter::Turned knob[5] = {{0.f, 0.9f}, {0.7f, 2.1f}, {1.7f, 2.35f}, {2.4f, 2.0f}, {2.7f, 1.3f}};
				V3 o(HM_SX[i], HM_SY, HM_BZ), z(0, 0, 1);
				NVGcolor col = nvgLerpRGBA(C.knob, HM_HOT, lv);
				bool front = eye.e.z > HM_BZ;
				if (!front) P.turned(o + z * out, z, knob, 5, col);
				P.turned(o, z, stem, 2, C.soft);
				if (front) P.turned(o + z * out, z, knob, 5, col);
			});
		}
		S.add({V3(-HM_BX, 0, -HM_BZ - 30.f), V3(HM_BX, HM_LID, -HM_BZ)}, [&]() {
			V3 c[8]; boardOf(a, c);
			NVGcolor b = held == BELLOWS || hover ? nvgLerpRGBA(C.wood, HM_HOT, 0.45f) : C.wood;
			sfs::paintBellows(P, rim, HM_BX - 2.f, HM_BH - 0.6f, a, 5, C.cloth, [&]() { P.hexa(c, b); });
		});
		stuck = S.paint(eye);
		if (!type) return;

		// ── the words ──
		float xr = mm2px(HM_WIDE - 7.62f);
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
		nvgFontSize(vg, mm2px(sfs::NVG_EM * sfs::TYPE_NOTE));
		nvgFillColor(vg, C.soft);
		nvgText(vg, xr, mm2px(14.6f), "AIR", NULL);
		nvgFontSize(vg, mm2px(sfs::NVG_EM * sfs::TYPE_LABEL));
		nvgFillColor(vg, C.ink);
		nvgText(vg, xr, mm2px(17.9f), string::f("%.2f kPa", E.p).c_str(), NULL);
	}

	void keys(sfs::SolidPainter& P, const sfs::Eye& eye, const harmonium::Engine& E, const HmPal& C, float kx) {
		Vec bed[4] = {eye.p(V3(-kx, HM_BED, HM_KZ0)), eye.p(V3(kx, HM_BED, HM_KZ0)), eye.p(V3(kx, HM_BED, HM_KZ1 + 0.5f)), eye.p(V3(-kx, HM_BED, HM_KZ1 + 0.5f))};
		P.fill(bed, 4, C.slot);
		int order[HM_NK];
		keyOrder(eye, order);
		for (int pass = 0; pass < 2; pass++) {
			for (int i = 0; i < HM_NK; i++) {
				int k = order[i];
				if (isBlack(k) != (pass == 1)) continue;
				V3 c[8]; keyOf(k, dip[k], c);
				// a key goes down whether or not there is air for its reeds
				float lit = (E.down[k] ? 0.35f + 0.65f * clamp(E.level[k], 0.f, 1.f) : 0.65f * clamp(E.level[k], 0.f, 1.f));
				P.hexa(c, nvgLerpRGBA(pass ? C.black : C.white, HM_HOT, lit), pass ? 1.35f : 0.8f);
			}
			if (pass) break;
			for (int k = 0; k < HM_NK; k++) if (isBlack(k)) {       // a black key's shadow on the white ones
				V3 c[8]; keyOf(k, 0.f, c);
				Vec q[4] = {eye.p(c[1]), eye.p(c[1] + V3(1.1f, 0, 0.5f)), eye.p(c[5] + V3(1.1f, 0, 0.9f)), eye.p(c[4] + V3(0.4f, 0, 0.9f))};
				std::vector<Vec> h = {q[0], q[1], q[2], q[3], eye.p(c[4]), eye.p(c[5])};
				h = sfs::hullOf(h);
				P.path(h.data(), (int)h.size());
				nvgFillColor(P.vg, nvgRGBA(0x18, 0x18, 0x28, 0x26)); nvgFill(P.vg);
			}
		}
	}
};

// Each stop on the drawing is a switch, so it has a tooltip, undo and MIDI
// mapping like any other. The drawing itself is HarmoniumDisplay's.
struct HarmoniumStop : app::Switch {
	float r = 1.f;
	// over its knob as it is now, and away while the front of the case is turned from view
	void place(const HarmoniumDisplay* d) {
		int i = paramId - Harmonium::DRONE_PARAM;
		sfs::Eye e = HarmoniumDisplay::eyeFor(d->module);
		sfs::V3 c = HarmoniumDisplay::stopAt(i, d->pull[i]) + sfs::V3(0, 0, 1.4f);
		Vec p = e.p(c);
		r = std::max(mm2px(1.6f), 1.25f * p.minus(e.p(c + sfs::V3(0, 2.35f, 0))).norm());
		box.size = Vec(2.f * r, 2.f * r);
		box.pos = p.minus(Vec(r, r));
		visible = e.e.z > HM_BZ + 8.f;
	}
	void appendContextMenu(Menu* menu) override {
		Harmonium* m = dynamic_cast<Harmonium*>(module);
		int d = paramId - Harmonium::DRONE_PARAM;
		if (!m || d >= HM_ND) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Note"));
		for (int n = 0; n <= harmonium::DRONE_MAX; n++) {
			int k = m->root + n;
			menu->addChild(createCheckMenuItem(string::f("%s%d", HM_NOTES[k % 12], 3 + k / 12), HM_SARGAM[n % 12],
				[=]() { return m->note[d] == n; }, [=]() { m->note[d] = n; }));
		}
	}
};

struct HarmoniumSlider : ui::Slider {
	HarmoniumSlider(Quantity* q) { quantity = q; box.size.x = 220.f; }
};

struct HarmoniumWidget : ModuleWidget {
	HarmoniumDisplay* disp = nullptr;
	HarmoniumStop* stop[6] = {};
	void step() override { ModuleWidget::step(); for (int i = 0; i < 6; i++) stop[i]->place(disp); }

	HarmoniumWidget(Harmonium* module) {
		setModule(module);
		setPanel(sfs::themedPanel("harmonium"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("HARMONIUM");

		disp = new HarmoniumDisplay();
		disp->module = module;
		disp->box.size = Vec(box.size.x, mm2px(HM_RULE));
		addChild(disp);
		for (int i = 0; i < 6; i++) {
			stop[i] = createParam<HarmoniumStop>(Vec(), module, Harmonium::DRONE_PARAM + i);
			stop[i]->place(disp);
			addParam(stop[i]);
		}
		lbl->divider(5.08f, HM_RULE, HM_WIDE - 5.08f, HM_RULE);

		static const char* KN[12] = {"RATE", "RESERVOIR", "STROKE", "PRESSURE", "BASS", "MALE", "FEMALE", "TREMOLO", "SPEED", "DETUNE", "TONE", "ROOT"};
		for (int i = 0; i < 12; i++) {
			lbl->rogan(HM_CX[i], HM_YK, KN[i]);
			lbl->link(HM_CX[i], HM_YK, HM_CX[i], HM_YC);
			addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(HM_CX[i], HM_YK)), module, Harmonium::RATE_PARAM + i));
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(HM_CX[i], HM_YC)), module, Harmonium::RATE_INPUT + i));
		}
		lbl->divider(55.88f, 88.9f, 55.88f, 109.22f);
		lbl->divider(93.98f, 88.9f, 93.98f, 109.22f);

		static const char* TN[9] = {"PUMP", "V/OCT", "GATE", "DRONE 1", "DRONE 2", "DRONE 3", "DRONE 4", "DRONE 5", "COUPLER"};
		for (int i = 0; i < 9; i++) {
			lbl->jack(HM_CX[i], HM_YF, TN[i]);
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(HM_CX[i], HM_YF)), module, Harmonium::PUMP_INPUT + i));
		}
		static const char* ON[3] = {"AIR", "LEFT", "RIGHT"};
		for (int i = 0; i < 3; i++) {
			lbl->jackOnPlate(HM_CX[9 + i], HM_YF, ON[i]);
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(HM_CX[9 + i], HM_YF)), module, Harmonium::PRESSURE_OUTPUT + i));
		}
	}

	void appendContextMenu(Menu* menu) override {
		Harmonium* m = dynamic_cast<Harmonium*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(new HarmoniumSlider(m->paramQuantities[Harmonium::RELEASE_PARAM]));
		menu->addChild(new HarmoniumSlider(m->paramQuantities[Harmonium::DRONE_LEVEL_PARAM]));
		menu->addChild(new HarmoniumSlider(m->paramQuantities[Harmonium::NOISE_PARAM]));
		menu->addChild(createIndexSubmenuItem("Tuning", {"Equal temperament", "Just intonation, from the root"},
			[=]() { return (size_t)m->just; }, [=](size_t i) { m->just = i == 1; }));
		menu->addChild(createIndexSubmenuItem("The coupler plays the key", {"An octave below", "An octave above"},
			[=]() { return (size_t)m->coupleUp; }, [=](size_t i) { m->coupleUp = i == 1; }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("A drone or coupler jack", {"Draws the stop while the gate is high", "Draws it or pushes it in on each trigger"},
			[=]() { return (size_t)m->stopToggles; }, [=](size_t i) { m->stopToggles = i == 1; }));
		menu->addChild(createIndexSubmenuItem("PUMP input: a full push is", {"5 V", "10 V"},
			[=]() { return (size_t)m->pump10; }, [=](size_t i) { m->setPumpRange(i == 1); }));
		sfs::rootCvMenu(menu, m, Harmonium::ROOT_INPUT, m->rootCv);
		menu->addChild(createBoolPtrMenuItem("Uneven strokes from the internal LFO", "", &m->uneven));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Click the keys to play and a stop to draw it. Right-click a drone for its note."));
		menu->addChild(createMenuLabel("Drag the bellows to pump, and anywhere else to turn the instrument (double-click: back)."));
	}
};

Model* modelHarmonium = createModel<Harmonium, HarmoniumWidget>("Harmonium");
