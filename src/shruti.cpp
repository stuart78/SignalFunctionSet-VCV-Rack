// =============================================================================
// Shruti: a shruti box, a hand-pumped drone of thirteen free reeds.
//
// The box has a bellows on either side. The back one is the pump: a hand (the
// module's own LFO, or PUMP) pushes its air into the front one, the reservoir,
// whose board carries the valves and can be pushed too. Every
// open valve lets some of it out through its reed. Thirteen valves cover one
// octave and its top note. A valve opens by a click on the drawing, by its own
// jack, or by a note at V/OCT + GATE, moved by octaves onto the box.
//
// The sound is src/shruti-engine.hpp, which runs without Rack and is measured
// and rendered by tools/shruti-proto.cpp. Design: docs/shruti-design.md.
// =============================================================================
#include "plugin.hpp"
#include "panel-style.hpp"
#include "preview.hpp"
#include "waveguide.hpp"
#include "root-cv.hpp"
#include "shruti-engine.hpp"
#include "solid-view.hpp"
#include <atomic>
#include <cmath>
#include <string>

static const int SH_NV = shruti::NV;
static const float SH_GAIN = 3.2f;          // volts for one unit of the engine
static const float SH_SQUEEZE = 0.6f;       // kPa a hand on the front board adds
static const float SH_STEADY_MAX = 1.2f;    // kPa with PRESSURE fully up
static const char* const SH_NOTES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char* const SH_DEGREE[13] = {"Sa", "komal Re", "Re", "komal Ga", "Ga", "Ma", "tivra Ma", "Pa",
                                          "komal Dha", "Dha", "komal Ni", "Ni", "high Sa"};

struct Shruti : Module {
	enum ParamId {
		RATE_PARAM, STROKE_PARAM, RESERVOIR_PARAM, PRESSURE_PARAM,
		ROOT_PARAM, REGISTER_PARAM, DETUNE_PARAM, TONE_PARAM, NOISE_PARAM,
		ENUMS(VALVE_PARAM, 13),
		RELEASE_PARAM, TAP_BALANCE_PARAM,          // on the context menu
		PARAMS_LEN
	};
	enum InputId {
		RATE_INPUT, STROKE_INPUT, RESERVOIR_INPUT, PRESSURE_INPUT,
		ROOT_INPUT, REGISTER_INPUT, DETUNE_INPUT, TONE_INPUT, NOISE_INPUT,
		PUMP_INPUT, VOCT_INPUT, GATE_INPUT,
		ENUMS(VALVE_INPUT, 13),
		TAP_INPUT, VEL_INPUT, WHERE_INPUT,
		INPUTS_LEN
	};
	enum OutputId { TAP_OUTPUT, LEFT_OUTPUT, RIGHT_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	shruti::Engine eng;
	shruti::Pump bellows;
	dsp::SchmittTrigger valveTrig[SH_NV], gateTrig[16];
	int ctl = 0;
	int bank = 0, root = 0;       // as they are now, knob and CV together

	// the pump board dragged on the drawing
	std::atomic<bool> dragging{false};
	std::atomic<float> dragTo{0.f};
	sfs::Turn view{0.52f, 0.36f};             // where the drawing is seen from
	std::atomic<float> press{0.f};   // how hard the front board is pushed in, 0..1

	// taps on the front board
	dsp::SchmittTrigger tapTrig[16];
	std::atomic<int> clicks{0};               // taps by mouse, with where the last one landed
	std::atomic<float> clickX{0.5f}, clickY{0.5f};
	int clicksDone = 0;
	float tapMix = 1.f;                       // how much of the knock is in LEFT and RIGHT
	float tapX = 0.5f, tapY = 0.5f, tapGlow = 0.f;    // the last tap, for the drawing

	// menu
	bool just = false;
	int perNote = 1;
	bool valveToggles = false;    // a valve's jack: false opens it while high, true flips it on each trigger
	bool pump10 = false;          // a full push at PUMP is 10 V rather than 5 V
	bool uneven = true;
	int rootCv = sfs::ROOT_CV_VOCT;

	struct StrokeQ : ParamQuantity {
		std::string getDisplayValueString() override { return string::f("pushes at up to %.2f kPa", shruti::P_HAND * getValue()); }
	};
	struct BalanceQ : ParamQuantity {
		std::string getDisplayValueString() override {
			float b = getValue();
			return string::f("wood %.0f%%, air %.0f%%", 100.f * std::min(1.f, 1.f - b), 100.f * std::min(1.f, 1.f + b));
		}
		void setDisplayValueString(std::string s) override {}
	};
	struct ReservoirQ : ParamQuantity {
		std::string getDisplayValueString() override { return string::f("%.2f litres", 0.15f * std::pow(40.f, getValue())); }
	};
	struct PressureQ : ParamQuantity {
		std::string getDisplayValueString() override { return string::f("%.2f kPa", SH_STEADY_MAX * getValue()); }
	};
	struct ValveQ : SwitchQuantity {
		std::string getLabel() override {
			Shruti* m = dynamic_cast<Shruti*>(module);
			int v = paramId - VALVE_PARAM;
			return string::f("Valve %d, %s (%s)", v + 1, m ? m->noteName(v).c_str() : "", SH_DEGREE[v]);
		}
		std::string getDescription() override {
			Shruti* m = dynamic_cast<Shruti*>(module);
			if (m && !m->valveToggles && m->inputs[VALVE_INPUT + paramId - VALVE_PARAM].isConnected())
				return "Its jack is patched, so the gate opens and closes it";
			return "";
		}
	};

	Shruti() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(RATE_PARAM, 0.f, 1.f, std::log(7.f) / std::log(80.f), "Pumping rate (used while PUMP is unpatched)", " strokes/s", 80.f, 0.05f);
		configParam<StrokeQ>(STROKE_PARAM, 0.f, 1.f, 0.75f, "Stroke (how hard the pump is pushed)");
		configParam<ReservoirQ>(RESERVOIR_PARAM, 0.f, 1.f, 0.5f, "Reservoir (a small one follows every stroke, a large one evens them out)");
		configParam<PressureQ>(PRESSURE_PARAM, 0.f, 1.f, 0.f, "Steady pressure, added to the pump's");
		configSwitch(ROOT_PARAM, 0.f, 11.f, 0.f, "Root (the lowest valve's note)", std::vector<std::string>(SH_NOTES, SH_NOTES + 12));
		configSwitch(REGISTER_PARAM, 0.f, 2.f, 0.f, "Register", {"Male (from C3)", "Female (from C4)", "Both"});
		configParam(DETUNE_PARAM, 0.f, 30.f, 3.f, "Detune (how far the reeds are out of tune with each other)", " cents");
		configParam(TONE_PARAM, 0.f, 1.f, 0.6f, "Tone (how far the lid is open)", "%", 0.f, 100.f);
		configParam(NOISE_PARAM, 0.f, 1.f, 0.3f, "Air noise", "%", 0.f, 100.f);
		for (int v = 0; v < SH_NV; v++)
			configSwitch<ValveQ>(VALVE_PARAM + v, 0.f, 1.f, (v == 0 || v == 7 || v == 12) ? 1.f : 0.f, string::f("Valve %d", v + 1), {"Closed", "Open"});
		configParam(RELEASE_PARAM, 0.f, 1.f, std::log(50.f) / std::log(500.f), "Release", " s", 500.f, 0.01f);
		configParam<BalanceQ>(TAP_BALANCE_PARAM, -1.f, 1.f, 0.f, "A tap is");
		configInput(RATE_INPUT, "Pumping rate (1 V per doubling)");
		configInput(STROKE_INPUT, "Stroke (±5 V = the whole range)");
		configInput(RESERVOIR_INPUT, "Reservoir (±5 V = the whole range)");
		configInput(PRESSURE_INPUT, "Steady pressure (0-10 V = the whole range)");
		configInput(ROOT_INPUT, sfs::ROOT_CV_QUANTIZED_NAME);
		configInput(REGISTER_INPUT, "Register (1 V per position)");
		configInput(DETUNE_INPUT, "Detune (±5 V = the whole range)");
		configInput(TONE_INPUT, "Tone (±5 V = the whole range)");
		configInput(NOISE_INPUT, "Air noise (±5 V = the whole range)");
		configInput(PUMP_INPUT, "Pump (replaces the internal LFO: above 0 V pushes, 5 V is a full push)");
		configInput(VOCT_INPUT, "V/OCT (polyphonic, moved by octaves onto the box)");
		configInput(GATE_INPUT, "Gate (polyphonic: opens the valve of its V/OCT channel's note)");
		for (int v = 0; v < SH_NV; v++) configInput(VALVE_INPUT + v, string::f("Valve %d", v + 1));
		configInput(TAP_INPUT, "Tap the front board (polyphonic: a tap per trigger)");
		configInput(VEL_INPUT, "How hard the tap is (0-10 V, 7 V while unpatched)");
		configInput(WHERE_INPUT, "Where the tap lands (0 V the middle, 10 V the edge)");
		configOutput(TAP_OUTPUT, "Tap (the knock on the wood alone; while patched it is left out of LEFT and RIGHT)");
		configOutput(LEFT_OUTPUT, "Left");
		configOutput(RIGHT_OUTPUT, "Right");
	}

	std::string noteName(int v) {
		int k = root + v;
		return string::f("%s%d", SH_NOTES[k % 12], (bank == 1 ? 4 : 3) + k / 12);
	}

	void onSampleRateChange(const SampleRateChangeEvent& e) override { eng.setSampleRate(e.sampleRate); }
	void setPumpRange(bool ten) {
		pump10 = ten;
		inputInfos[PUMP_INPUT]->name = string::f("Pump (replaces the internal LFO: above 0 V pushes, %d V is a full push, and coming to rest near 0 V lets the air out)", ten ? 10 : 5);
	}
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		just = false; perNote = 1; valveToggles = false; uneven = true;
		view.reset();
		setPumpRange(false);
		sfs::rootCvSet(this, ROOT_INPUT, rootCv, sfs::ROOT_CV_VOCT);
		eng.reset();
	}

	float knob(int p, int in, float perVolt = 0.1f) {
		return clamp(params[p].getValue() + inputs[in].getVoltage() * perVolt, 0.f, 1.f);
	}

	void tap(float vel, float x, float y) {
		eng.tap(vel, x, y);
		if (vel > 0.f) { tapX = x; tapY = y; tapGlow = vel; }
	}

	void pump(float dt) {
		if (dragging.load()) bellows.dragged(dragTo.load(), dt);
		else if (inputs[PUMP_INPUT].isConnected())
			{
			float v = inputs[PUMP_INPUT].getVoltage(), u = clamp(v / (pump10 ? 10.f : 5.f), 0.f, 1.25f);
			bellows.driven(u, dt, v, freereed::P_HAND * eng.C.stroke * u);
		}
		else
			bellows.free(0.05f * std::pow(80.f, params[RATE_PARAM].getValue()) * std::exp2(inputs[RATE_INPUT].getVoltage()), dt, uneven ? 1.f : 0.f);
		eng.C.push = bellows.push; eng.C.intake = bellows.intake; eng.C.letOut = bellows.stopped;
	}

	void controls(float dt) {
		shruti::Controls& C = eng.C;
		C.stroke = knob(STROKE_PARAM, STROKE_INPUT);
		C.reservoir = knob(RESERVOIR_PARAM, RESERVOIR_INPUT);
		C.steady = SH_STEADY_MAX * knob(PRESSURE_PARAM, PRESSURE_INPUT);
		C.tone = knob(TONE_PARAM, TONE_INPUT);
		C.air = knob(NOISE_PARAM, NOISE_INPUT);
		C.detune = clamp(params[DETUNE_PARAM].getValue() + 3.f * inputs[DETUNE_INPUT].getVoltage(), 0.f, 30.f);
		int rs = (int)std::lround(params[ROOT_PARAM].getValue() + sfs::rootCvSemis(inputs[ROOT_INPUT].getVoltage(), rootCv));
		root = ((rs % 12) + 12) % 12;
		bank = clamp((int)std::lround(params[REGISTER_PARAM].getValue() + inputs[REGISTER_INPUT].getVoltage()), 0, 2);
		C.release = 0.01f * std::pow(500.f, params[RELEASE_PARAM].getValue());
		C.squeeze = SH_SQUEEZE * press.load();
		float bal = params[TAP_BALANCE_PARAM].getValue();
		C.knock = std::min(1.f, 1.f - bal); C.jolt = std::min(1.f, 1.f + bal);
		tapGlow *= std::exp(-dt / 0.12f);
		C.root = (float)root; C.bank = bank;
		C.just = just; C.perNote = perNote;

		bool open[SH_NV];
		for (int v = 0; v < SH_NV; v++)
			open[v] = inputs[VALVE_INPUT + v].isConnected() && !valveToggles
			        ? valveTrig[v].isHigh() : params[VALVE_PARAM + v].getValue() > 0.5f;
		bool gated = inputs[GATE_INPUT].isConnected();
		int n = gated ? std::max(inputs[GATE_INPUT].getChannels(), inputs[GATE_INPUT].getChannels() > 0 ? inputs[VOCT_INPUT].getChannels() : 0)
		              : inputs[VOCT_INPUT].getChannels();
		float lo = (float)root + (bank == 1 ? 0.f : -12.f);  // semitones from C4
		for (int c = 0; c < std::min(n, 16); c++) {
			// a mono gate opens the valve of every note on the V/OCT cable
			if (gated && !gateTrig[inputs[GATE_INPUT].getChannels() == 1 ? 0 : c].isHigh()) continue;
			open[shruti::foldToValve(12.f * inputs[VOCT_INPUT].getPolyVoltage(c), lo)] = true;
		}
		for (int v = 0; v < SH_NV; v++) C.open[v] = open[v];
		pump(dt);
	}

	void process(const ProcessArgs& args) override {
		// every trigger runs every sample, so a gate shorter than a control step is still seen
		for (int v = 0; v < SH_NV; v++)
			if (valveTrig[v].process(inputs[VALVE_INPUT + v].getVoltage(), 0.1f, 1.f) && valveToggles)
				params[VALVE_PARAM + v].setValue(params[VALVE_PARAM + v].getValue() > 0.5f ? 0.f : 1.f);
		int ng = inputs[GATE_INPUT].getChannels();
		for (int c = 0; c < 16; c++) gateTrig[c].process(c < ng ? inputs[GATE_INPUT].getVoltage(c) : 0.f, 0.1f, 1.f);
		int nt = inputs[TAP_INPUT].getChannels();
		for (int c = 0; c < 16; c++)
			if (tapTrig[c].process(c < nt ? inputs[TAP_INPUT].getVoltage(c) : 0.f, 0.1f, 1.f)) {
				float w = inputs[WHERE_INPUT].isConnected() ? clamp(0.1f * inputs[WHERE_INPUT].getPolyVoltage(c), 0.f, 1.f) : 0.3f;
				tap(inputs[VEL_INPUT].isConnected() ? clamp(0.1f * inputs[VEL_INPUT].getPolyVoltage(c), 0.f, 1.f) : 0.7f, 0.5f + 0.45f * w, 0.5f - 0.42f * w);
			}
		int k = clicks.load();
		if (k != clicksDone) { clicksDone = k; tap(0.8f, clickX.load(), clickY.load()); }
		if (ctl-- <= 0) { ctl = shruti::BLOCK - 1; controls(shruti::BLOCK * args.sampleTime); }
		float l, r, tl, tr;
		eng.next(l, r, tl, tr);
		// the knock leaves the mix while it has a cable of its own, over 5 ms
		tapMix += ((outputs[TAP_OUTPUT].isConnected() ? 0.f : 1.f) - tapMix) * std::min(1.f, args.sampleTime / 0.005f);
		l += tapMix * tl; r += tapMix * tr;
		outputs[LEFT_OUTPUT].setVoltage(sfs::softClip(SH_GAIN * l));
		outputs[RIGHT_OUTPUT].setVoltage(sfs::softClip(SH_GAIN * r));
		outputs[TAP_OUTPUT].setVoltage(sfs::softClip(SH_GAIN * 0.5f * (tl + tr)));
	}

	json_t* dataToJson() override {
		json_t* r = json_object();
		json_object_set_new(r, "just", json_boolean(just));
		json_object_set_new(r, "perNote", json_integer(perNote));
		json_object_set_new(r, "valveToggles", json_boolean(valveToggles));
		json_object_set_new(r, "pump10", json_boolean(pump10));
		json_object_set_new(r, "uneven", json_boolean(uneven));
		sfs::rootCvToJson(r, rootCv);
		view.toJson(r);
		return r;
	}
	void dataFromJson(json_t* r) override {
		json_t* j;
		if ((j = json_object_get(r, "just"))) just = json_boolean_value(j);
		if ((j = json_object_get(r, "perNote"))) perNote = clamp((int)json_integer_value(j), 1, 2);
		if ((j = json_object_get(r, "valveToggles"))) valveToggles = json_boolean_value(j);
		if ((j = json_object_get(r, "pump10"))) setPumpRange(json_boolean_value(j));
		if ((j = json_object_get(r, "uneven"))) uneven = json_boolean_value(j);
		sfs::rootCvFromJson(r, this, ROOT_INPUT, rootCv);
		view.fromJson(r);
	}
};

// ── the browser preview: a real box part way through its second stroke ──
static Shruti* shrutiPreview() {
	const float SR = 12000.f;
	Shruti* m = new Shruti();
	Module::SampleRateChangeEvent e; e.sampleRate = SR; e.sampleTime = 1.f / SR;
	m->onSampleRateChange(e);
	m->uneven = false;
	int64_t frame = 0;
	m->params[Shruti::RATE_PARAM].setValue(0.68f);          // a stroke a second: less to run
	sfs::previewRun(*m, 1.22f, frame, SR);
	return m;
}
SFS_PREVIEW(Shruti, shrutiPreview);

// ── layout, mm ──
// The valves are laid out as on a real box: eight naturals in a row and the five
// accidentals raised between them. The jacks repeat the pattern.
static const float SH_KX[13] = {0.f, 0.5f, 1.f, 1.5f, 2.f, 3.f, 3.5f, 4.f, 4.5f, 5.f, 5.5f, 6.f, 7.f};
static const float SH_ACC[13] = {0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f};
static const float SH_JX0 = 17.78f, SH_JDX = 15.24f;          // the jacks
static const float SH_YN = 76.2f, SH_RAISE = 5.08f;           // the naturals, and the accidentals above them
static inline Vec shJack(int v) { return Vec(SH_JX0 + SH_JDX * SH_KX[v], SH_YN - SH_RAISE * SH_ACC[v]); }
static const float SH_CX[9] = {10.16f, 25.4f, 40.64f, 55.88f, 71.12f, 86.36f, 101.6f, 116.84f, 132.08f};
static const float SH_YK = 93.98f, SH_YC = 105.41f, SH_YF = 120.65f;
static const float SH_RULE = 82.55f;
// the drawing
static const float SH_W = 142.24f;
// The box itself, mm, x across it, y up from the table, z toward the front
static const float SH_BX = 39.f, SH_BH = 37.f, SH_BZ = 6.5f;  // half its width, its height, half its depth
static const float SH_BT = 1.8f;                              // how thick the two boards are
static const float SH_VDX = 8.8f;                             // between two naturals
static const float SH_VN = 19.5f, SH_VA = 28.5f;              // the pivots' height on the board
static const float SH_TAB = 6.2f, SH_VW = 1.7f, SH_VT = 1.5f; // a valve: pivot to hole, half its width, its thickness
static const int SH_HOLES = 5;                                // where the air comes in, a row across the back board
static const float SH_HOLE_DX = 9.f;
static const float SH_AB = 0.42f, SH_AF = 0.34f;              // how far each board swings, radians

struct ShPal { NVGcolor ink, soft, wood, cloth, tab, knob, hollow, shade; };
static inline ShPal shPal() {
	const sfs::Theme& T = sfs::theme();
	if (sfs::dark())
		return {T.ink, T.inkSoft, nvgRGB(0x6C, 0x6C, 0x74), nvgRGB(0x58, 0x58, 0x60), nvgRGB(0x8E, 0x8E, 0x97), nvgRGB(0xC2, 0xC2, 0xCA), nvgRGB(0x26, 0x26, 0x2A), nvgRGBA(0, 0, 0, 0x0A)};
	return {T.ink, T.inkSoft, nvgRGB(0xE2, 0xE2, 0xE9), nvgRGB(0xC6, 0xC6, 0xD0), nvgRGB(0xF6, 0xF6, 0xFA), nvgRGB(0x5A, 0x5A, 0x64), nvgRGB(0x4A, 0x4A, 0x52), nvgRGBA(0x20, 0x20, 0x38, 0x05)};
}
static const NVGcolor SH_HOT = nvgRGB(0xEC, 0x65, 0x2E);

// The shruti box as a solid thing that can be turned: the case, and a board on
// either side of it. The back board is the pump: it is hinged along the bottom and
// swings with the strokes. The front one closes the reservoir and carries the
// valves: it is hinged along the top, and its foot stands further out the more air
// there is. Both can be dragged, and a drag anywhere else turns the box.
struct ShrutiDisplay : OpaqueWidget {
	typedef sfs::V3 V3;
	Shruti* module = nullptr;
	sfs::PreviewInstance<Shruti> preview;
	enum { NONE, BACK, FRONT, TURN };
	int hover = NONE, held = NONE, stuck = 0;
	float grab = 0.f, drag = 0.f;
	Vec along;
	float flap = 0.f;                             // how far the leather behind the intake holes has lifted
	float swing[SH_NV] = {};                      // how far each valve is drawn swung aside, on its way to where it is

	void step() override { preview.step(); move(module, 0.35f); OpaqueWidget::step(); }
	void move(Shruti* m, float k) {
		if (!m) return;
		flap += (clamp(m->eng.C.intake, 0.f, 1.f) - flap) * k;
		for (int v = 0; v < SH_NV; v++) swing[v] += ((m->eng.C.open[v] ? 1.f : 0.f) - swing[v]) * k;
	}

	// A point on a board swung out by a, h from its hinge
	static V3 backRim(float x, float h, float a) { return V3(x, h * std::cos(a), -SH_BZ - h * std::sin(a)); }
	static V3 frontRim(float x, float h, float a) { return V3(x, SH_BH - h * std::cos(a), SH_BZ + h * std::sin(a)); }
	static V3 frontUp(float a) { return V3(0.f, std::cos(a), -std::sin(a)); }
	static V3 frontOut(float a) { return V3(0.f, std::sin(a), std::cos(a)); }
	static V3 backOut(float a) { return V3(0.f, -std::sin(a), -std::cos(a)); }
	static float backAngle(Shruti* m) { return 0.05f + (SH_AB - 0.05f) * (1.f - clamp(m->bellows.board, 0.f, 1.f)); }
	static float frontAngle(Shruti* m) {
		return 0.06f + (SH_AF - 0.06f) * clamp(m->eng.V / m->eng.Vmax, 0.f, 1.f) * (1.f - 0.5f * m->press.load())
		     - 0.03f * std::min(1.f, 1.5f * m->eng.jolt);
	}
	static void boardOf(bool front, float a, V3* c) {
		V3 t = front ? frontOut(a) * SH_BT : backOut(a) * SH_BT;
		for (int i = 0; i < 8; i++) {
			float x = i & 1 ? SH_BX : -SH_BX;
			c[i] = front ? frontRim(x, i & 2 ? 0.f : SH_BH, a) + (i & 4 ? t : V3()) : backRim(x, i & 2 ? SH_BH : 0.f, a) + (i & 4 ? V3() : t);
		}
	}
	static sfs::Box3 caseBox() { return {V3(-SH_BX, 0.f, -SH_BZ), V3(SH_BX, SH_BH, SH_BZ)}; }

	static sfs::Eye eyeFor(Shruti* m) {
		static const std::vector<V3> pts = []() {
			std::vector<V3> v;
			for (int i = 0; i < 8; i++) v.push_back(caseBox().c(i));
			for (float x : {-SH_BX, SH_BX}) {
				v.push_back(backRim(x, SH_BH, SH_AB) + V3(0.f, 0.5f, -SH_BT)); v.push_back(backRim(x, SH_BH, 0.05f) + V3(0.f, 0.f, -SH_BT));
				v.push_back(frontRim(x, SH_BH, SH_AF) + V3(0.f, 0.f, SH_BT)); v.push_back(V3(x, SH_BH, SH_BZ + 4.f));
			}
			return v;
		}();
		sfs::Turn home(0.52f, 0.36f);
		const sfs::Turn& t = m ? m->view : home;
		sfs::Eye e;
		e.set(t.yaw, t.el, V3(0.f, 0.5f * SH_BH, 0.f), 210.f);
		e.fit(pts, Rect(mm2px(Vec(18.4f, 14.f)), mm2px(Vec(SH_W - 39.6f, 46.4f))));
		return e;
	}

	// ── a valve: a flat tab turning on a knob, over its hole ──
	static V3 pivot(int v, float a) {
		return frontRim(SH_VDX * (SH_KX[v] - 3.5f), SH_BH - (SH_ACC[v] > 0.f ? SH_VA : SH_VN), a) + frontOut(a) * SH_BT;
	}
	static std::vector<V3> tabOf(int v, float a, float open) {
		float t = 0.64f * open;
		V3 c = pivot(v, a), u = frontUp(a), x(1.f, 0.f, 0.f), d = u * -std::cos(t) - x * std::sin(t), s = x * std::cos(t) - u * std::sin(t);
		std::vector<V3> q;
		for (int e = 0; e < 2; e++) for (int i = 0; i <= 8; i++) {
			float g = (float)M_PI * i / 8.f;
			q.push_back(c + d * (e ? SH_TAB : 0.f) + s * (SH_VW * std::cos(g) * (e ? 1.f : -1.f)) + d * (SH_VW * std::sin(g) * (e ? 1.f : -1.f)));
		}
		return q;
	}
	// the valve's outline on the picture, knob and hole included; empty while the board faces away
	static std::vector<Vec> valveShape(Shruti* m, int v, float open) {
		float a = m ? frontAngle(m) : 0.2f;
		sfs::Eye e = eyeFor(m);
		std::vector<Vec> q;
		V3 n = frontOut(a);
		if (!e.faces(n, pivot(v, a))) return q;
		for (const V3& t : tabOf(v, a, open)) { q.push_back(e.p(t)); q.push_back(e.p(t + n * SH_VT)); }
		for (const V3& t : sfs::SolidPainter::ring(pivot(v, a) + n * (SH_VT + 2.4f), n, 1.5f, 8)) q.push_back(e.p(t));
		for (const V3& t : sfs::SolidPainter::ring(pivot(v, a) - frontUp(a) * SH_TAB, n, 1.4f, 8)) q.push_back(e.p(t));
		return sfs::hullOf(q);
	}

	int over(Vec p) const {
		if (!module) return NONE;
		sfs::Eye e = eyeFor(module);
		sfs::SolidPainter P(nullptr, e);
		V3 b[12], f[12], c[8];
		boardOf(false, backAngle(module), b); boardOf(true, frontAngle(module), f);
		for (int i = 0; i < 4; i++) { b[8 + i] = V3(i & 1 ? SH_BX : -SH_BX, i & 2 ? SH_BH : 0.f, -SH_BZ); f[8 + i] = V3(b[8 + i].x, b[8 + i].y, SH_BZ); }
		for (int i = 0; i < 8; i++) c[i] = caseBox().c(i);
		bool inB = sfs::insidePoly(P.outline(b, 12), p), inF = sfs::insidePoly(P.outline(f, 12), p), inC = sfs::insidePoly(P.outline(c, 8), p);
		if (e.e.z > 0.f) return inF ? FRONT : inC || !inB ? NONE : BACK;
		return inB ? BACK : inC || !inF ? NONE : FRONT;
	}
	// where on the front board's face a point of the picture is, 0..1 each way
	static bool onFace(Shruti* m, Vec p, float& x, float& y) {
		sfs::Eye e = eyeFor(m);
		float a = frontAngle(m);
		V3 n = frontOut(a), o = frontRim(0.f, SH_BH, a) + n * SH_BT, d = e.dir(p);
		if (!e.faces(n, o) || std::fabs(d.dot(n)) < 1e-6f) return false;
		V3 q = e.e + d * ((o - e.e).dot(n) / d.dot(n)) - o;
		x = q.x / (2.f * SH_BX) + 0.5f; y = q.dot(frontUp(a)) / SH_BH;
		return x >= 0.f && x <= 1.f && y >= 0.f && y <= 1.f;
	}
	void onHover(const HoverEvent& e) override { hover = over(e.pos); OpaqueWidget::onHover(e); }
	void onLeave(const LeaveEvent& e) override { hover = NONE; }
	void onButton(const ButtonEvent& e) override {
		if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_PRESS && (e.mods & RACK_MOD_MASK) == 0 && e.pos.y > mm2px(11.f)) {
			int o = over(e.pos);
			held = o == NONE ? TURN : o;
			drag = 0.f; grab = module->bellows.board;
			module->dragTo = grab;
			sfs::Eye eye = eyeFor(module);
			// the way the held edge goes on the screen as its board closes
			along = o == BACK ? eye.p(backRim(0, SH_BH, 0.05f)).minus(eye.p(backRim(0, SH_BH, SH_AB)))
			                  : eye.p(frontRim(0, SH_BH, 0.06f)).minus(eye.p(frontRim(0, SH_BH, SH_AF)));
			if (along.norm() < mm2px(6.f)) along = Vec(0.f, (o == FRONT) == (eye.e.z > 0.f) ? -mm2px(8.f) : mm2px(8.f));
			float x, y;
			if (o == FRONT && onFace(module, e.pos, x, y)) {     // a press on the front board is also a tap, where it lands
				module->clickX = x; module->clickY = y;
				module->clicks++;
			}
			e.consume(this);
			return;
		}
		Widget::onButton(e);          // the strip with the title still moves the module
	}
	void onDragStart(const DragStartEvent& e) override { if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && held == BACK) module->dragging = true; }
	void onDragMove(const DragMoveEvent& e) override {
		if (!module) return;
		Vec d = e.mouseDelta.div(getAbsoluteZoom());
		if (held == TURN) { module->view.drag(d); return; }
		drag += d.dot(along) / along.square();
		if (held == BACK) module->dragTo = clamp(grab + drag, 0.f, 1.f);
		if (held == FRONT) module->press = clamp(drag, 0.f, 1.f);
	}
	void onDragEnd(const DragEndEvent& e) override { if (module) { module->dragging = false; module->press = 0.f; } held = NONE; }
	void onDoubleClick(const DoubleClickEvent& e) override { if (module && held == TURN) module->view.reset(); }

	void draw(const DrawArgs& args) override {
		if (!module) { module = preview.draw(shrutiPreview); move(module, 1.f); draw(args); module = nullptr; return; }
		body(args.vg, sfs::panelFont());
	}
	void body(NVGcontext* vg, std::shared_ptr<Font> font) {
		Shruti* m = module;
		const ShPal C = shPal();
		const shruti::Engine& E = m->eng;
		sfs::Eye eye = eyeFor(m);
		sfs::SolidPainter P(vg, eye);
		int hot = held != NONE ? held : hover;
		float af = frontAngle(m), ab = backAngle(m);

		{
			std::vector<V3> foot;
			for (float x : {-SH_BX, SH_BX}) { foot.push_back(V3(x, 0.f, -SH_BZ - SH_BT)); V3 q = frontRim(x, SH_BH, af); foot.push_back(V3(x, 0.f, q.z)); }
			P.shadow(foot, C.shade);
		}
		sfs::Scene S;
		S.add({V3(-SH_BX, 0.f, -SH_BZ - 30.f), V3(SH_BX, SH_BH + 1.f, -SH_BZ)}, [&]() {
			V3 c[8]; boardOf(false, ab, c);
			NVGcolor b = hot == BACK ? nvgLerpRGBA(C.wood, SH_HOT, 0.45f) : C.wood;
			sfs::paintBellows(P, backRim, SH_BX - 1.f, SH_BH - 0.6f, ab, 4, C.cloth, [&]() { P.hexa(c, b); intakes(P, eye, C, ab); });
		});
		S.add(caseBox(), [&]() { P.box(caseBox(), C.wood); });
		S.add({V3(-SH_BX, 0.f, SH_BZ), V3(SH_BX, SH_BH + 1.f, SH_BZ + 30.f)}, [&]() {
			V3 c[8]; boardOf(true, af, c);
			sfs::paintBellows(P, frontRim, SH_BX - 1.f, SH_BH - 0.6f, af, 4, C.cloth, [&]() { P.hexa(c, C.wood); valves(P, eye, m, C, af); });
		});
		stuck = S.paint(eye);

		// ── the words ──
		if (!font || font->handle < 0) return;
		nvgFontFaceId(vg, font->handle);
		nvgTextLetterSpacing(vg, 0.f);
		float xl = mm2px(7.62f), xr = mm2px(SH_W - 7.62f), y1 = mm2px(14.6f), y2 = mm2px(17.9f);
		nvgFontSize(vg, mm2px(sfs::NVG_EM * sfs::TYPE_NOTE));
		nvgFillColor(vg, C.soft);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		nvgText(vg, xl, y1, "REGISTER", NULL);
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
		nvgText(vg, xr, y1, "AIR", NULL);
		nvgFontSize(vg, mm2px(sfs::NVG_EM * sfs::TYPE_LABEL));
		nvgFillColor(vg, C.ink);
		nvgText(vg, xr, y2, string::f("%.2f kPa", E.p).c_str(), NULL);
		static const char* const RN[3] = {"Male", "Female", "Both"};
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		nvgText(vg, xl, y2, RN[clamp(m->bank, 0, 2)], NULL);
		nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BASELINE);
		for (int v = 0; v < SH_NV; v++) {
			nvgFillColor(vg, E.C.open[v] ? C.ink : C.soft);
			Vec j = shJack(v);
			nvgText(vg, mm2px(j.x), mm2px(j.y - sfs::LABEL_GAP_JACK), m->noteName(v).c_str(), NULL);
		}
	}

	// The holes in the pump's board that its air comes in by. A strip of leather
	// inside covers them, and lifts away while the board is drawn back.
	static V3 intakeAt(int i, float a) { return backRim(SH_HOLE_DX * (i - 0.5f * (SH_HOLES - 1)), 0.52f * SH_BH, a) + backOut(a) * SH_BT; }
	void intakes(sfs::SolidPainter& P, const sfs::Eye& eye, const ShPal& C, float a) {
		if (!eye.faces(backOut(a), intakeAt(0, a))) return;
		for (int i = 0; i < SH_HOLES; i++)
			P.hole(intakeAt(i, a), backOut(a), 2.5f, SH_BT * (0.6f + 1.2f * flap), sfs::SolidPainter::times(C.wood, 0.62f),
			       nvgLerpRGBA(sfs::SolidPainter::times(C.cloth, 0.62f), C.hollow, flap));
	}

	// everything on the front board's face
	void valves(sfs::SolidPainter& P, const sfs::Eye& eye, Shruti* m, const ShPal& C, float a) {
		V3 n = frontOut(a), up = frontUp(a);
		if (!eye.faces(n, pivot(0, a))) return;
		if (m->tapGlow > 0.01f)                          // where the last tap landed
			P.disc(frontRim(2.f * SH_BX * (m->tapX - 0.5f), SH_BH * (1.f - m->tapY), a) + n * SH_BT, n, 2.6f, nvgTransRGBAf(SH_HOT, clamp(m->tapGlow, 0.f, 1.f)));
		int order[SH_NV];
		float dist[SH_NV];
		for (int v = 0; v < SH_NV; v++) { order[v] = v; dist[v] = (pivot(v, a) - eye.e).len(); }
		std::sort(order, order + SH_NV, [&](int i, int j) { return dist[i] > dist[j]; });
		for (int v = 0; v < SH_NV; v++) {
			NVGcolor floor = nvgLerpRGBA(C.hollow, SH_HOT, clamp(m->eng.level[v], 0.f, 1.f));
			P.hole(pivot(v, a) - up * SH_TAB, n, 1.5f, 0.7f, sfs::SolidPainter::times(floor, 0.7f), floor);
		}
		for (int i = 0; i < SH_NV; i++) {
			int v = order[i];
			std::vector<V3> t = tabOf(v, a, swing[v]);
			std::vector<Vec> sh;                         // the tab's shadow on the board
			for (const V3& q : t) { sh.push_back(eye.p(q)); sh.push_back(eye.p(q + V3(0.9f, 0.f, 0.f) - up * 0.7f)); }
			sh = sfs::hullOf(sh);
			P.path(sh.data(), (int)sh.size()); nvgFillColor(P.vg, nvgRGBA(0x18, 0x18, 0x28, 0x24)); nvgFill(P.vg);
			P.slab(t, n * SH_VT, C.tab);
			const sfs::SolidPainter::Turned knob[4] = {{0.f, 0.8f}, {0.8f, 0.8f}, {1.3f, 1.5f}, {2.4f, 1.3f}};
			P.turned(pivot(v, a) + n * SH_VT, n, knob, 4, C.knob);
		}
	}
};

// Each valve on the drawing is a switch, so it has a tooltip, undo and MIDI
// mapping like any other. The drawing itself is ShrutiDisplay's.
struct ShrutiValve : app::Switch {
	std::vector<Vec> shape;                  // its outline, from the corner of the box around it
	// around the valve as it is drawn, and away while the front board is turned from view
	void place(const ShrutiDisplay* d) {
		int v = paramId - Shruti::VALVE_PARAM;
		shape = ShrutiDisplay::valveShape(d->module, v, d->swing[v]);
		visible = shape.size() > 2;
		if (!visible) return;
		Vec lo = shape[0], hi = shape[0];
		for (const Vec& q : shape) { lo = lo.min(q); hi = hi.max(q); }
		box.pos = lo; box.size = hi.minus(lo);
		for (Vec& q : shape) q = q.minus(lo);
	}
	// two valves' boxes overlap in some views, their outlines hardly at all
	void onHover(const HoverEvent& e) override { if (sfs::insidePoly(shape, e.pos)) Switch::onHover(e); }
	void onButton(const ButtonEvent& e) override { if (sfs::insidePoly(shape, e.pos)) Switch::onButton(e); }
};

struct ShrutiSlider : ui::Slider {
	ShrutiSlider(Quantity* q) { quantity = q; box.size.x = 220.f; }
};

struct ShrutiWidget : ModuleWidget {
	ShrutiValve* valve[SH_NV] = {};
	ShrutiDisplay* disp = nullptr;

	// the switches follow the front board as it moves
	void placeValves() { for (int v = 0; v < SH_NV; v++) valve[v]->place(disp); }
	void step() override { ModuleWidget::step(); placeValves(); }

	ShrutiWidget(Shruti* module) {
		setModule(module);
		setPanel(sfs::themedPanel("shruti"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("SHRUTI");

		disp = new ShrutiDisplay();
		disp->module = module;
		disp->box.size = Vec(box.size.x, mm2px(SH_YN - 5.f));
		addChild(disp);
		for (int v = 0; v < SH_NV; v++) {
			valve[v] = createParam<ShrutiValve>(Vec(), module, Shruti::VALVE_PARAM + v);
			addParam(valve[v]);
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SH_JX0 + SH_JDX * SH_KX[v], SH_YN - SH_RAISE * SH_ACC[v])), module, Shruti::VALVE_INPUT + v));
		}
		placeValves();
		lbl->divider(5.08f, SH_RULE, SH_W - 5.08f, SH_RULE);

		static const char* KN[9] = {"RATE", "STROKE", "RESERVOIR", "PRESSURE", "ROOT", "REGISTER", "DETUNE", "TONE", "AIR NOISE"};
		for (int i = 0; i < 9; i++) {
			lbl->rogan(SH_CX[i], SH_YK, KN[i]);
			lbl->link(SH_CX[i], SH_YK, SH_CX[i], SH_YC);
			addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SH_CX[i], SH_YK)), module, Shruti::RATE_PARAM + i));
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SH_CX[i], SH_YC)), module, Shruti::RATE_INPUT + i));
		}
		lbl->divider(63.5f, 85.09f, 63.5f, 124.46f);

		lbl->jack(SH_CX[0], SH_YF, "PUMP");
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SH_CX[0], SH_YF)), module, Shruti::PUMP_INPUT));
		static const char* TN[3] = {"TAP", "VEL", "WHERE"};
		for (int i = 0; i < 3; i++) {
			lbl->jack(SH_CX[1 + i], SH_YF, TN[i]);
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SH_CX[1 + i], SH_YF)), module, Shruti::TAP_INPUT + i));
		}
		lbl->jack(SH_CX[4], SH_YF, "V/OCT");
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SH_CX[4], SH_YF)), module, Shruti::VOCT_INPUT));
		lbl->jack(SH_CX[5], SH_YF, "GATE");
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SH_CX[5], SH_YF)), module, Shruti::GATE_INPUT));
		lbl->jackOnPlate(SH_CX[6], SH_YF, "TAP");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SH_CX[6], SH_YF)), module, Shruti::TAP_OUTPUT));
		lbl->jackOnPlate(SH_CX[7], SH_YF, "LEFT");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SH_CX[7], SH_YF)), module, Shruti::LEFT_OUTPUT));
		lbl->jackOnPlate(SH_CX[8], SH_YF, "RIGHT");
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SH_CX[8], SH_YF)), module, Shruti::RIGHT_OUTPUT));
	}

	// sets every valve at once, as one undo step
	static void setValves(Shruti* m, uint32_t mask) {
		history::ComplexAction* h = new history::ComplexAction;
		h->name = "set valves";
		for (int v = 0; v < SH_NV; v++) {
			float was = m->params[Shruti::VALVE_PARAM + v].getValue(), to = (mask >> v) & 1 ? 1.f : 0.f;
			if (was == to) continue;
			history::ParamChange* c = new history::ParamChange;
			c->moduleId = m->id; c->paramId = Shruti::VALVE_PARAM + v; c->oldValue = was; c->newValue = to;
			h->push(c);
			m->params[Shruti::VALVE_PARAM + v].setValue(to);
		}
		if (h->isEmpty()) delete h; else APP->history->push(h);
	}

	void appendContextMenu(Menu* menu) override {
		Shruti* m = dynamic_cast<Shruti*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(new ShrutiSlider(m->paramQuantities[Shruti::RELEASE_PARAM]));
		menu->addChild(new ShrutiSlider(m->paramQuantities[Shruti::TAP_BALANCE_PARAM]));
		menu->addChild(createSubmenuItem("Open valves", "", [=](Menu* sub) {
			struct P { const char* name; uint32_t mask; };
			static const P PR[6] = {
				{"Sa and high Sa", (1u << 0) | (1u << 12)},
				{"Sa, Pa, high Sa (root and fifth)", (1u << 0) | (1u << 7) | (1u << 12)},
				{"Sa, Ma, high Sa (root and fourth)", (1u << 0) | (1u << 5) | (1u << 12)},
				{"Sa, Ga, Pa, high Sa (major)", (1u << 0) | (1u << 4) | (1u << 7) | (1u << 12)},
				{"Sa, komal Ga, Pa, high Sa (minor)", (1u << 0) | (1u << 3) | (1u << 7) | (1u << 12)},
				{"None", 0u}};
			for (int i = 0; i < 6; i++) sub->addChild(createMenuItem(PR[i].name, "", [=]() { setValves(m, PR[i].mask); }));
		}));
		menu->addChild(createIndexSubmenuItem("Tuning", {"Equal temperament", "Just intonation, from the root"},
			[=]() { return (size_t)m->just; }, [=](size_t i) { m->just = i == 1; }));
		menu->addChild(createIndexSubmenuItem("Reeds per note", {"One", "Two (DETUNE is the distance between them)"},
			[=]() { return (size_t)(m->perNote - 1); }, [=](size_t i) { m->perNote = (int)i + 1; }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("A valve's jack", {"Opens it while the gate is high", "Opens or closes it on each trigger"},
			[=]() { return (size_t)m->valveToggles; }, [=](size_t i) { m->valveToggles = i == 1; }));
		menu->addChild(createIndexSubmenuItem("PUMP input: a full push is", {"5 V", "10 V"},
			[=]() { return (size_t)m->pump10; }, [=](size_t i) { m->setPumpRange(i == 1); }));
		sfs::rootCvMenu(menu, m, Shruti::ROOT_INPUT, m->rootCv);
		menu->addChild(createBoolPtrMenuItem("Uneven strokes from the internal LFO", "", &m->uneven));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Click a valve to open or close it. Click the front board to tap it."));
		menu->addChild(createMenuLabel("Drag the back board to pump, or the front one to press the air out."));
		menu->addChild(createMenuLabel("Drag anywhere else to turn the box (double-click: back)."));
	}
};

Model* modelShruti = createModel<Shruti, ShrutiWidget>("Shruti");
