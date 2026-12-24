// =============================================================================
// Squeezebox: an accordion, a bandoneon and a concertina.
//
// Notes come from a V/OCT + GATE pair for each hand, or from a click on the
// keys. The arms' pressure is the loudness of everything that sounds, and VEL
// and ACCENT push the bellows at the start of a note. The air the reeds use
// moves the bellows, and they are turned between notes when they can be, at the
// end of their travel when they must be, on a trigger, or as often as SHAKE says.
//
// The sound is src/squeezebox-engine.hpp, on the reeds Shruti and Harmonium use
// (src/free-reed.hpp). Design: docs/squeezebox-design.md.
// =============================================================================
#include "plugin.hpp"
#include "panel-style.hpp"
#include "preview.hpp"
#include "waveguide.hpp"
#include "peak-limiter.hpp"
#include "squeezebox-engine.hpp"
#include "solid-view.hpp"
#include <atomic>
#include <cmath>
#include <string>

static const int SQ_NK = squeezebox::NK;
static const float SQ_GAIN = 1.65f;         // volts for one unit of the engine

static const char* const SQ_NOTES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

struct Squeezebox : Module {
	enum ParamId {
		TYPE_PARAM, REGISTER_PARAM,
		PRESSURE_PARAM, ACCENT_PARAM, SHAKE_PARAM,
		TREMOLO_PARAM, BEND_PARAM, TONE_PARAM, BALANCE_PARAM,
		RELEASE_PARAM, NOISE_PARAM,                 // on the context menu
		PARAMS_LEN
	};
	enum InputId {
		TYPE_INPUT, REGISTER_INPUT,
		PRESSURE_INPUT, ACCENT_INPUT, SHAKE_INPUT,
		TREMOLO_INPUT, BEND_INPUT, TONE_INPUT, BALANCE_INPUT,
		LVOCT_INPUT, LGATE_INPUT, VOCT_INPUT, GATE_INPUT, VEL_INPUT, TURN_INPUT,
		INPUTS_LEN
	};
	enum OutputId { TURN_OUTPUT, LEFT_OUTPUT, RIGHT_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	squeezebox::Engine eng;
	sfs::PeakLimiter limiter;            // reeds are pulses, so a chord pushed hard peaks far above its level
	dsp::SchmittTrigger gateTrig[2][16], turnTrig;
	dsp::PulseGenerator turnPulse;
	int ctl = 0, turnsSeen = 0, wasSign = 0;
	int kind = 0, reg = 0;                     // as they are now, knob and CV together

	std::atomic<bool> dragging{false};         // the bellows moved on the drawing
	std::atomic<float> dragTo{0.f};
	std::atomic<int> hand{-1};                 // the key the mouse is on: side * NK + key
	sfs::Turn view{0.62f, 0.42f};

	// menu
	bool signs = false;                        // PRESSURE's sign is the direction of the bellows

	static int registerAt(int kind, float x) {
		int n = squeezebox::SPEC[kind].nreg;
		return clamp((int)(x * n), 0, n - 1);
	}
	struct RegisterQ : ParamQuantity {
		std::string getDisplayValueString() override {
			Squeezebox* m = dynamic_cast<Squeezebox*>(module);
			int k = m ? m->kind : 0;
			return squeezebox::SPEC[k].reg[registerAt(k, getValue())].name;
		}
	};
	struct PressureQ : ParamQuantity {
		std::string getDisplayValueString() override { return string::f("%.2f kPa", squeezebox::Engine::kPa(getValue())); }
	};
	struct ShakeQ : ParamQuantity {
		std::string getDisplayValueString() override {
			float s = shakeHz(getValue());
			return s <= 0.f ? "only when the air runs out" : string::f("%.1f turns a second", s);
		}
	};
	static float shakeHz(float x) { return x < 0.03f ? 0.f : std::pow(14.f, x); }

	Squeezebox() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configSwitch(TYPE_PARAM, 0.f, 2.f, 0.f, "Type", {"Accordion", "Bandoneon", "Concertina"});
		configParam<RegisterQ>(REGISTER_PARAM, 0.f, 1.f, 0.6f, "Register (which reeds sound)");
		configParam<PressureQ>(PRESSURE_PARAM, 0.f, 1.f, 0.5f, "Pressure (how hard the bellows are pushed: the loudness)");
		configParam(ACCENT_PARAM, 0.f, 1.f, 0.3f, "Accent (an extra push as each note starts)", "%", 0.f, 100.f);
		configParam<ShakeQ>(SHAKE_PARAM, 0.f, 1.f, 0.f, "Shake (how often the bellows change direction, heard on held notes)");
		configParam(TREMOLO_PARAM, 0.f, 7.f, 3.f, "Tremolo (beating between paired reeds)", " Hz at A4");
		configParam(BEND_PARAM, 0.f, 1.f, 0.f, "Bend (down, on notes below C6)", " cents", 0.f, -25.f);
		configParam(TONE_PARAM, 0.f, 1.f, 0.6f, "Tone", "%", 0.f, 100.f);
		configParam(BALANCE_PARAM, -1.f, 1.f, 0.f, "Balance (left hand to right hand)", "%", 0.f, 100.f);
		configParam(RELEASE_PARAM, 0.f, 1.f, std::log(30.f) / std::log(500.f), "Release", " s", 500.f, 0.01f);
		configParam(NOISE_PARAM, 0.f, 1.f, 0.3f, "Air and key noise", "%", 0.f, 100.f);
		configInput(TYPE_INPUT, "Type (1 V per instrument)");
		configInput(REGISTER_INPUT, "Register (±5 V = the whole range)");
		setSigns(false);
		configInput(ACCENT_INPUT, "Accent (±5 V = the whole range)");
		configInput(SHAKE_INPUT, "Shake (±5 V = the whole range)");
		configInput(TREMOLO_INPUT, "Tremolo (±5 V = the whole range)");
		configInput(BEND_INPUT, "Bend (0-10 V = the whole range)");
		configInput(TONE_INPUT, "Tone (±5 V = the whole range)");
		configInput(BALANCE_INPUT, "Balance (±5 V = the whole range)");
		configInput(LVOCT_INPUT, "Left hand V/OCT (polyphonic, to the nearest key)");
		configInput(LGATE_INPUT, "Left hand gate (polyphonic)");
		configInput(VOCT_INPUT, "Right hand V/OCT (polyphonic; notes too low for it go to the left hand)");
		configInput(GATE_INPUT, "Right hand gate (polyphonic)");
		configInput(VEL_INPUT, "Velocity (polyphonic, 0-10 V: how hard the bellows are pushed for the newest note)");
		configInput(TURN_INPUT, "Turn (a trigger changes the direction of the bellows)");
		configOutput(TURN_OUTPUT, "Turn (a trigger each time the bellows change direction)");
		configOutput(LEFT_OUTPUT, "Left");
		configOutput(RIGHT_OUTPUT, "Right");
	}
	void setSigns(bool on) {
		signs = on;
		configInput(PRESSURE_INPUT, on ? "Bellows (±5 V: above 0 V draws them out, below presses them in, and the knob sets the most)"
		                              : "Pressure (0-10 V = the whole range, added to the knob)");
	}
	void onSampleRateChange(const SampleRateChangeEvent& e) override { eng.setSampleRate(e.sampleRate); limiter.setSampleRate(e.sampleRate); }
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		setSigns(false);
		view.reset();
		eng.reset();
	}
	float knob(int p, int in, float perVolt = 0.1f) { return clamp(params[p].getValue() + inputs[in].getVoltage() * perVolt, 0.f, 1.f); }

	void controls() {
		squeezebox::Controls& C = eng.C;
		kind = clamp((int)std::lround(params[TYPE_PARAM].getValue() + inputs[TYPE_INPUT].getVoltage()), 0, squeezebox::KINDS - 1);
		reg = registerAt(kind, knob(REGISTER_PARAM, REGISTER_INPUT));
		C.kind = kind; C.reg = reg;
		if (signs && inputs[PRESSURE_INPUT].isConnected()) {
			float v = inputs[PRESSURE_INPUT].getVoltage();
			C.pressure = std::min(1.f, std::fabs(v) / 5.f) * params[PRESSURE_PARAM].getValue();
			if (std::fabs(v) > 0.05f) wasSign = v > 0.f ? 1 : -1;
			C.sign = wasSign;
		} else {
			C.pressure = knob(PRESSURE_PARAM, PRESSURE_INPUT);
			C.sign = wasSign = 0;
		}
		C.accent = knob(ACCENT_PARAM, ACCENT_INPUT);
		C.shake = shakeHz(knob(SHAKE_PARAM, SHAKE_INPUT));
		C.beats = clamp(params[TREMOLO_PARAM].getValue() + 0.7f * inputs[TREMOLO_INPUT].getVoltage(), 0.f, 7.f);
		C.bend = knob(BEND_PARAM, BEND_INPUT);
		C.tone = knob(TONE_PARAM, TONE_INPUT);
		float b = clamp(params[BALANCE_PARAM].getValue() + 0.2f * inputs[BALANCE_INPUT].getVoltage(), -1.f, 1.f);
		C.gain[squeezebox::LEFT] = std::min(1.f, 1.f - b);
		C.gain[squeezebox::RIGHT] = std::min(1.f, 1.f + b);
		C.release = 0.01f * std::pow(500.f, params[RELEASE_PARAM].getValue());
		C.air = params[NOISE_PARAM].getValue();
		C.held = dragging.load(); C.to = dragTo.load();

		bool key[2][SQ_NK] = {};
		auto play = [&](int side, int k, float vel) {
			if (!C.key[side][k] && !key[side][k]) eng.strike(vel);
			key[side][k] = true;
		};
		int h = hand.load();
		if (h >= 0) play(h / SQ_NK, h % SQ_NK, 1.f);
		for (int s = 0; s < 2; s++) {
			Input& vo = inputs[s ? VOCT_INPUT : LVOCT_INPUT]; Input& ga = inputs[s ? GATE_INPUT : LGATE_INPUT];
			bool gated = ga.isConnected();
			int ng = ga.getChannels(), n = gated ? std::max(ng, vo.getChannels()) : vo.getChannels();
			for (int c = 0; c < std::min(n, 16); c++) {
				// a mono gate plays every note on the V/OCT cable
				if (gated && !gateTrig[s][ng == 1 ? 0 : c].isHigh()) continue;
				squeezebox::Place q = squeezebox::place(kind, s, 12.f * vo.getPolyVoltage(c));
				play(q.side, q.key, inputs[VEL_INPUT].isConnected() ? 0.1f * inputs[VEL_INPUT].getPolyVoltage(c) : 1.f);
			}
		}
		std::memcpy(C.key, key, sizeof key);
	}

	void process(const ProcessArgs& args) override {
		// every trigger runs every sample, so a gate shorter than a control step is still seen
		for (int s = 0; s < 2; s++) {
			Input& ga = inputs[s ? GATE_INPUT : LGATE_INPUT];
			int ng = ga.getChannels();
			for (int c = 0; c < 16; c++) gateTrig[s][c].process(c < ng ? ga.getVoltage(c) : 0.f, 0.1f, 1.f);
		}
		if (turnTrig.process(inputs[TURN_INPUT].getVoltage(), 0.1f, 1.f)) eng.turnNow();
		if (ctl-- <= 0) { ctl = freereed::BLOCK - 1; controls(); }
		float l, r;
		eng.next(l, r);
		if (eng.turns != turnsSeen) { turnsSeen = eng.turns; turnPulse.trigger(1e-3f); }
		outputs[TURN_OUTPUT].setVoltage(turnPulse.process(args.sampleTime) ? 10.f : 0.f);
		l *= SQ_GAIN; r *= SQ_GAIN;
		limiter.run(l, r);
		outputs[LEFT_OUTPUT].setVoltage(sfs::softClip(l, 7.5f, 2.5f));
		outputs[RIGHT_OUTPUT].setVoltage(sfs::softClip(r, 7.5f, 2.5f));
	}

	json_t* dataToJson() override {
		json_t* r = json_object();
		json_object_set_new(r, "signs", json_boolean(signs));
		view.toJson(r);
		return r;
	}
	void dataFromJson(json_t* r) override {
		if (json_t* j = json_object_get(r, "signs")) setSigns(json_boolean_value(j));
		view.fromJson(r);
	}
};

// ── the browser preview: a chord on the accordion, bellows well out ──
static Squeezebox* squeezeboxPreview() {
	const float SR = 12000.f;
	Squeezebox* m = new Squeezebox();
	Module::SampleRateChangeEvent e; e.sampleRate = SR; e.sampleTime = 1.f / SR;
	m->onSampleRateChange(e);
	sfs::previewConnect(m->inputs[Squeezebox::VOCT_INPUT], 3);
	sfs::previewConnect(m->inputs[Squeezebox::LVOCT_INPUT], 2);
	const float R[3] = {0.f, 4.f / 12.f, 9.f / 12.f}, L[2] = {-15.f / 12.f, -8.f / 12.f};
	for (int c = 0; c < 3; c++) m->inputs[Squeezebox::VOCT_INPUT].setVoltage(R[c], c);
	for (int c = 0; c < 2; c++) m->inputs[Squeezebox::LVOCT_INPUT].setVoltage(L[c], c);
	m->eng.open = 0.6f;
	int64_t frame = 0;
	sfs::previewRun(*m, 0.4f, frame, SR);
	return m;
}
SFS_PREVIEW(Squeezebox, squeezeboxPreview);

// ── layout, mm ──
static const float SQ_CX[9] = {12.7f, 25.4f, 38.1f, 50.8f, 63.5f, 76.2f, 88.9f, 101.6f, 114.3f};
static const float SQ_YK = 93.98f, SQ_YC = 105.41f, SQ_YF = 120.65f;
static const float SQ_RULE = 82.55f, SQ_WIDE = 127.f;

struct SqPal { NVGcolor ink, soft, wood, cloth, white, black, knob, slot, shade; };
static inline SqPal sqPal() {
	const sfs::Theme& T = sfs::theme();
	if (sfs::dark())
		return {T.ink, T.inkSoft, nvgRGB(0x6C, 0x6C, 0x74), nvgRGB(0x58, 0x58, 0x60), nvgRGB(0xD6, 0xD6, 0xDC), nvgRGB(0x2A, 0x2A, 0x30), nvgRGB(0xB4, 0xB4, 0xBC), nvgRGB(0x26, 0x26, 0x2A), nvgRGBA(0, 0, 0, 0x0A)};
	return {T.ink, T.inkSoft, nvgRGB(0xE2, 0xE2, 0xE9), nvgRGB(0xC6, 0xC6, 0xD0), nvgRGB(0xFF, 0xFF, 0xFF), nvgRGB(0x4C, 0x4C, 0x55), nvgRGB(0xF4, 0xF4, 0xF8), nvgRGB(0x8A, 0x8A, 0x94), nvgRGBA(0x20, 0x20, 0x38, 0x05)};
}
static const NVGcolor SQ_HOT = nvgRGB(0xEC, 0x65, 0x2E);

// ── the shapes ──
// The bellows run across the drawing (x) and an open one curves a little, as they
// do on a knee, so every fold lies in a plane through one line below the instrument
// and those planes give the painting order. Each end has axes of its own: u away
// from the bellows, y up, z to the front. Sizes in the drawing's own units.
struct SqShape {
	float hy, hz, cut;                // half the height and depth, and the corner taken off
	float box;                        // how thick an end is
	float shut, wide;                 // the bellows, closed and open
	float R;                          // from the line they curve about
	int folds;
};
static const SqShape SQ_SHAPE[3] = {
	{33.f, 14.f, 3.0f, 14.f, 8.f, 50.f, 170.f, 13},
	{18.f, 18.f, 2.0f, 13.f, 7.f, 66.f, 80.f, 14},
	{15.f, 13.f, 0.f, 8.f, 5.f, 40.f, 90.f, 7}};

struct SqFrame {
	typedef sfs::V3 V3;
	V3 o, u, y;
	V3 to(V3 q) const { return o + u * q.x + y * q.y + V3(0, 0, q.z); }
	V3 from(V3 p) const { V3 d = p - o; return V3(d.dot(u), d.dot(y), d.z); }
};

// An accordion's keyboard stands out from the right-hand end, face to the front
static const float SQ_KEY_U = 17.5f, SQ_KEY_W = 2.62f;      // a white key: length and width
static const float SQ_BED_Z = 7.6f, SQ_KEY_Z = 10.4f, SQ_BLACK_Z = 12.2f;
static const int SQ_WH[12] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};

struct SqueezeboxDisplay : OpaqueWidget {
	typedef sfs::V3 V3;
	Squeezebox* module = nullptr;
	sfs::PreviewInstance<Squeezebox> preview;
	enum { NONE, KEYS, BELLOWS, TURN };
	int held = NONE;
	bool hover = false;
	float grab = 0.f, drag = 0.f;
	Vec pos, along;
	float dip[2][SQ_NK] = {};

	void step() override { preview.step(); move(module, 0.4f); OpaqueWidget::step(); }
	void move(Squeezebox* m, float k) {
		if (!m) return;
		for (int s = 0; s < 2; s++) for (int i = 0; i < SQ_NK; i++) dip[s][i] += ((m->eng.down[s][i] ? 1.f : 0.f) - dip[s][i]) * k;
	}

	// ── geometry ──
	// Which way along x a hand's end lies. An accordion is seen as an audience sees
	// it, keyboard on the left, and the other two as their player does.
	static float endOf(int kind, int side) { return (side == squeezebox::RIGHT) == (kind != squeezebox::ACCORDION) ? 1.f : -1.f; }
	static float half(int kind, float open) { const SqShape& S = SQ_SHAPE[kind]; return 0.5f * (S.shut + (S.wide - S.shut) * open) / S.R; }
	static SqFrame frame(int kind, float x, float open) {
		const SqShape& S = SQ_SHAPE[kind];
		float a = half(kind, open);
		return {V3(x * std::sin(a) * S.R, std::cos(a) * S.R - S.R, 0.f), V3(x * std::cos(a), -std::sin(a), 0.f), V3(x * std::sin(a), std::cos(a), 0.f)};
	}
	// a section through an instrument, corners in order round it: y and z
	static const std::vector<Vec>& section(int kind) {
		static const std::vector<Vec> P[3] = {make(0), make(1), make(2)};
		return P[kind];
	}
	static std::vector<Vec> make(int kind) {
		const SqShape& S = SQ_SHAPE[kind];
		if (kind == squeezebox::CONCERTINA) return {Vec(S.hy, 0), Vec(S.hy / 2, S.hz), Vec(-S.hy / 2, S.hz), Vec(-S.hy, 0), Vec(-S.hy / 2, -S.hz), Vec(S.hy / 2, -S.hz)};
		float y = S.hy, z = S.hz, c = S.cut;
		return {Vec(y, z - c), Vec(y - c, z), Vec(c - y, z), Vec(-y, z - c), Vec(-y, c - z), Vec(c - y, -z), Vec(y - c, -z), Vec(y, c - z)};
	}
	static sfs::Eye eyeFor(Squeezebox* m) {
		int kind = m ? m->eng.kind : 0;
		std::vector<V3> pts;
		for (float open : {0.f, 1.f}) for (int s = 0; s < 2; s++) {
			SqFrame F = frame(kind, s ? 1.f : -1.f, open);
			for (const Vec& c : section(kind)) for (float u : {0.f, SQ_SHAPE[kind].box + 1.6f}) pts.push_back(F.to(V3(u, c.x, c.y)));
			if (kind == squeezebox::ACCORDION && !s) for (int i = 0; i < 4; i++) pts.push_back(F.to(V3(SQ_SHAPE[0].box + SQ_KEY_U + 0.6f, i & 1 ? 32.f : -32.f, i & 2 ? SQ_BLACK_Z : 5.f)));
		}
		float low = 1e9f;                       // and room for the shadow
		for (const V3& p : pts) low = std::min(low, p.y);
		for (size_t i = 0, n = pts.size(); i < n; i++) for (float d : {-4.f, 4.f}) pts.push_back(V3(pts[i].x, low, pts[i].z + d));
		sfs::Turn home(0.62f, 0.42f);
		const sfs::Turn& t = m ? m->view : home;
		sfs::Eye e;
		e.set(t.yaw, t.el, V3(kind == squeezebox::ACCORDION ? -6.f : 0.f, kind == squeezebox::BANDONEON ? -5.f : 0.f, 0.f), 280.f);
		// as large as fits, and a little lower where it would cover the words
		for (int i = 0; i < 24; i++) {
			float top = 14.f + 0.25f * i;
			e.fit(pts, Rect(mm2px(Vec(7.62f, top)), mm2px(Vec(SQ_WIDE - 15.24f, SQ_RULE - 3.5f - top))));
			std::vector<Vec> q;
			for (const V3& p : pts) q.push_back(e.p(p));
			q = sfs::hullOf(q);
			bool clear = true;
			for (float x : {8.f, 16.f, 26.f, SQ_WIDE - 20.f, SQ_WIDE - 9.f}) clear = clear && !sfs::insidePoly(q, mm2px(Vec(x, 19.f)));
			if (clear) break;
		}
		return e;
	}

	// ── the keys ──
	static bool isBlack(int k) { return (0x54A >> (k % 12)) & 1; }
	static bool piano(int kind, int side) { return kind == squeezebox::ACCORDION && side == squeezebox::RIGHT; }
	// A key of the accordion, in its end's axes. The low notes are at the top. Its
	// far tip goes in, and it hinges where it meets the box.
	static void keyOf(int k, float d, V3* c) {
		bool b = isBlack(k);
		float w = 7 * (k / 12) + SQ_WH[k % 12] - 10;             // white keys from the lowest F
		float top = 12.f * SQ_KEY_W - w * SQ_KEY_W, y1 = b ? top - SQ_KEY_W + 0.8f : top - 0.07f, y0 = b ? y1 - 1.6f : top - SQ_KEY_W + 0.07f;
		float u0 = SQ_SHAPE[0].box + 0.1f, u1 = u0 + (b ? 11.f : SQ_KEY_U);
		float z1 = b ? SQ_BLACK_Z : SQ_KEY_Z, z0 = b ? SQ_KEY_Z : SQ_BED_Z + 0.9f, f = (b ? 1.0f : 1.7f) * d;
		for (int i = 0; i < 8; i++) c[i] = V3(i & 1 ? u1 : u0, i & 2 ? y1 : y0, (i & 4 ? z1 : z0) - (i & 1 ? (i & 4 ? f : b ? 0.f : std::min(f, 0.8f)) : 0.f));
	}
	// Where a button stands on the face of its end: y and z. The bandoneon's own order
	// is irregular; here the notes go up row by row.
	static Vec buttonAt(int kind, int side, int k) {
		if (kind == squeezebox::ACCORDION) { int r = k % 3, c = k / 3; return Vec(25.f - 4.5f * c - 1.5f * r, 4.6f * (r - 1)); }
		if (kind == squeezebox::BANDONEON) {
			int i = k - squeezebox::SPEC[kind].lo[side], r = i / 7, c = i % 7;
			float z = (c - 3 + (r & 1 ? 0.25f : -0.25f)) * 4.1f;
			return Vec(-11.5f + 4.7f * r - 0.022f * z * z + 1.f, z);
		}
		static const int WH[12] = {0, 0, 1, 2, 2, 3, 3, 4, 4, 5, 6, 6};
		int w = (7 * (k / 12) + WH[k % 12] - 11) / 2;            // natural notes under this hand, from its lowest
		float z = w & 1 ? 1.55f : -1.55f;
		if (isBlack(k)) z *= 3.f;
		return Vec(8.4f - 2.8f * (w / 2) - (w & 1 ? 0.7f : 0.f), z);
	}
	static float buttonR(int kind) { return kind == squeezebox::ACCORDION ? 1.5f : kind == squeezebox::BANDONEON ? 1.6f : 1.05f; }
	static float buttonH(int kind) { return kind == squeezebox::BANDONEON ? 1.5f : 1.2f; }

	static void whiteOrder(V3 eye, int* order, int& n) {
		n = 0;
		float dist[SQ_NK];
		for (int k = 17; k <= 57; k++) { V3 c[8]; keyOf(k, 0.f, c); dist[k] = std::fabs(0.5f * (c[0].y + c[2].y) - eye.y); order[n++] = k; }
		std::sort(order, order + n, [&](int a, int b) { return dist[a] > dist[b]; });
	}
	std::vector<Vec> boxOutline(const sfs::Eye& e, int kind, const SqFrame& F) const {
		std::vector<Vec> q;
		for (const Vec& c : section(kind)) for (float u : {0.f, SQ_SHAPE[kind].box}) q.push_back(e.p(F.to(V3(u, c.x, c.y))));
		return sfs::hullOf(q);
	}
	// the key under the mouse, side * NK + key, or -1
	int keyAt(const sfs::Eye& e, Vec p) const {
		int kind = module->eng.kind;
		for (int s = 0; s < 2; s++) {
			SqFrame F = frame(kind, endOf(kind, s), module->eng.open);
			V3 at = F.from(e.e);
			if (piano(kind, s)) {
				if (at.z < SQ_BLACK_Z) continue;
				// the box and the other end can stand in front of the keys
				SqFrame G = frame(kind, endOf(kind, s ^ 1), module->eng.open);
				if (at.x < 0.f && (sfs::insidePoly(boxOutline(e, kind, F), p) || sfs::insidePoly(boxOutline(e, kind, G), p) || onFolds(e, p))) continue;
				int order[SQ_NK], n;
				whiteOrder(at, order, n);
				sfs::SolidPainter P(nullptr, e);
				for (int pass = 1; pass >= 0; pass--) for (int i = n - 1; i >= 0; i--) {
					int k = order[i];
					if (isBlack(k) != (pass == 1)) continue;
					V3 c[8]; keyOf(k, dip[s][k], c);
					for (V3& q : c) q = F.to(q);
					if (sfs::insidePoly(P.outline(c, 8), p)) return s * SQ_NK + k;
				}
				continue;
			}
			if (at.x < SQ_SHAPE[kind].box + buttonH(kind)) continue;       // its face is turned away
			float best = 1.6f; int hit = -1;
			for (int k = 0; k < SQ_NK; k++) if (squeezebox::has(squeezebox::SPEC[kind], s, k)) {
				Vec b = buttonAt(kind, s, k);
				V3 c = F.to(V3(SQ_SHAPE[kind].box + buttonH(kind), b.x, b.y));
				Vec q = e.p(c), dy = e.p(c + F.y * buttonR(kind)).minus(q), dz = e.p(c + V3(0, 0, buttonR(kind))).minus(q), d = p.minus(q);
				float det = dy.x * dz.y - dy.y * dz.x;
				if (std::fabs(det) < 1e-4f) continue;
				float a = (d.x * dz.y - d.y * dz.x) / det, g = (dy.x * d.y - dy.y * d.x) / det, r = std::sqrt(a * a + g * g);
				if (r < best) { best = r; hit = s * SQ_NK + k; }
			}
			if (hit >= 0) return hit;
		}
		return -1;
	}
	V3 crease(int kind, int i, const Vec& c) const {
		const SqShape& S = SQ_SHAPE[kind];
		int n = 2 * S.folds;
		float a = half(kind, module->eng.open) * (2.f * i / n - 1.f), k = i & 1 ? 0.98f : 0.86f;
		return V3(std::sin(a) * (S.R + c.x * k), std::cos(a) * (S.R + c.x * k) - S.R, c.y * k);
	}
	bool onFolds(const sfs::Eye& e, Vec p) const {
		int kind = module->eng.kind, n = 2 * SQ_SHAPE[kind].folds;
		for (int i = 0; i < n; i += 2) {
			std::vector<Vec> q;
			for (const Vec& c : section(kind)) for (int j = 0; j < 3; j++) q.push_back(e.p(crease(kind, i + j, c)));
			if (sfs::insidePoly(sfs::hullOf(q), p)) return true;
		}
		return false;
	}
	bool onBellows(const sfs::Eye& e, Vec p) const {
		if (!module || !onFolds(e, p)) return false;
		int kind = module->eng.kind;
		for (float x : {-1.f, 1.f}) if (x * e.e.x > 0.f && sfs::insidePoly(boxOutline(e, kind, frame(kind, x, module->eng.open)), p)) return false;
		return true;
	}

	// ── the mouse ──
	void onHover(const HoverEvent& e) override { hover = module && onBellows(eyeFor(module), e.pos); OpaqueWidget::onHover(e); }
	void onLeave(const LeaveEvent& e) override { hover = false; }
	void onButton(const ButtonEvent& e) override {
		if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_PRESS && (e.mods & RACK_MOD_MASK) == 0 && e.pos.y > mm2px(11.f)) {
			sfs::Eye eye = eyeFor(module);
			int k = keyAt(eye, e.pos);
			held = k >= 0 ? KEYS : onBellows(eye, e.pos) ? BELLOWS : TURN;
			pos = e.pos; drag = 0.f; grab = module->eng.open;
			module->dragTo = grab;
			if (held == KEYS) module->hand = k;
			// Pulled away from the middle on either side, they open: the way that end goes
			// on the screen from closed to open.
			int kind = module->eng.kind;
			float x = e.pos.minus(eye.p(V3())).dot(eye.p(V3(10, 0, 0)).minus(eye.p(V3()))) < 0.f ? -1.f : 1.f;
			along = eye.p(frame(kind, x, 1.f).o).minus(eye.p(frame(kind, x, 0.f).o));
			if (along.norm() < mm2px(8.f)) along = Vec(x * mm2px(20.f), 0.f);
			e.consume(this);
			return;
		}
		Widget::onButton(e);          // the strip with the title still moves the module
	}
	void onDragStart(const DragStartEvent& e) override { if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && held == BELLOWS) module->dragging = true; }
	void onDragMove(const DragMoveEvent& e) override {
		if (!module) return;
		Vec d = e.mouseDelta.div(getAbsoluteZoom());
		if (held == KEYS) { pos = pos.plus(d); module->hand = keyAt(eyeFor(module), pos); }
		if (held == BELLOWS) { drag += d.dot(along) / along.square(); module->dragTo = clamp(grab + drag, 0.f, 1.f); }
		if (held == TURN) module->view.drag(d);
	}
	void onDragEnd(const DragEndEvent& e) override { if (module) { module->dragging = false; module->hand = -1; } held = NONE; }
	void onDoubleClick(const DoubleClickEvent& e) override { if (module && held == TURN) module->view.reset(); }

	// ── the drawing ──
	void draw(const DrawArgs& args) override {
		if (!module) { module = preview.draw(squeezeboxPreview); move(module, 1.f); draw(args); module = nullptr; return; }
		body(args.vg, sfs::panelFont());
	}
	void body(NVGcontext* vg, std::shared_ptr<Font> font) {
		Squeezebox* m = module;
		const SqPal C = sqPal();
		const squeezebox::Engine& E = m->eng;
		int kind = E.kind;
		const SqShape& S = SQ_SHAPE[kind];
		sfs::Eye eye = eyeFor(m);
		sfs::SolidPainter P(vg, eye);
		float open = E.open;

		{	// its shadow, on a table under the lowest corner
			std::vector<V3> foot; float low = 1e9f;
			for (float x : {-1.f, 1.f}) for (const Vec& c : section(kind)) for (float u : {0.f, S.box}) { foot.push_back(frame(kind, x, open).to(V3(u, c.x, c.y))); low = std::min(low, foot.back().y); }
			for (V3& f : foot) f.y = low;
			P.shadow(foot, C.shade);
		}
		// Pieces along the curve: one end, the folds, the other end. The plane between two
		// neighbours passes through the line they curve about, so the eye's own angle about
		// it says which is behind.
		int n = 2 * S.folds;
		float at = std::atan2(eye.e.x, eye.e.y + S.R), a = half(kind, open);
		int here = 0;
		while (here <= n && at > a * (2.f * here / n - 1.f)) here++;
		NVGcolor cloth = held == BELLOWS || hover ? nvgLerpRGBA(C.cloth, SQ_HOT, 0.35f) : C.cloth;
		auto piece = [&](int i) {
			if (i == 0) end(P, kind, -1.f, E, C);
			else if (i == n + 1) end(P, kind, 1.f, E, C);
			else fold(P, kind, i - 1, cloth);
		};
		for (int i = 0; i < here; i++) piece(i);
		for (int i = n + 1; i > here; i--) piece(i);
		piece(here);

		if (!font || font->handle < 0) return;
		nvgFontFaceId(vg, font->handle); nvgTextLetterSpacing(vg, 0.f);
		float x[2] = {mm2px(7.62f), mm2px(SQ_WIDE - 7.62f)};
		std::string val[2] = {squeezebox::SPEC[kind].reg[clamp(m->reg, 0, squeezebox::SPEC[kind].nreg - 1)].name, string::f("%.2f kPa", E.p)};
		for (int i = 0; i < 2; i++) {
			nvgTextAlign(vg, (i ? NVG_ALIGN_RIGHT : NVG_ALIGN_LEFT) | NVG_ALIGN_BASELINE);
			nvgFontSize(vg, mm2px(sfs::NVG_EM * sfs::TYPE_NOTE));
			nvgFillColor(vg, C.soft);
			nvgText(vg, x[i], mm2px(14.6f), i ? "AIR" : "REGISTER", NULL);
			nvgFontSize(vg, mm2px(sfs::NVG_EM * sfs::TYPE_LABEL));
			nvgFillColor(vg, C.ink);
			nvgText(vg, x[i], mm2px(17.9f), val[i].c_str(), NULL);
		}
	}
	void fold(sfs::SolidPainter& P, int kind, int i, NVGcolor cloth) {
		const std::vector<Vec>& sec = section(kind);
		V3 core;
		for (const Vec& c : sec) core = core + (crease(kind, i, c) + crease(kind, i + 1, c)) * (0.5f / sec.size());
		// Its faces are a little twisted, since the bellows curve, so one seen edge on can
		// leave a gap: the outline goes behind them.
		std::vector<Vec> all;
		for (const Vec& c : sec) for (int k = 0; k < 2; k++) all.push_back(P.eye.p(crease(kind, i + k, c)));
		all = sfs::hullOf(all);
		P.fill(all.data(), (int)all.size(), sfs::SolidPainter::times(cloth, 0.78f), 1.f);
		for (size_t j = 0; j < sec.size(); j++) {
			const Vec &c = sec[j], &d = sec[(j + 1) % sec.size()];
			V3 q[4] = {crease(kind, i, c), crease(kind, i, d), crease(kind, i + 1, d), crease(kind, i + 1, c)};
			P.face(q, 4, core, sfs::SolidPainter::times(cloth, i & 1 ? 0.90f : 1.f), 0.9f);
		}
	}
	void end(sfs::SolidPainter& P, int kind, float x, const squeezebox::Engine& E, const SqPal& C) {
		int s = endOf(kind, squeezebox::RIGHT) == x ? squeezebox::RIGHT : squeezebox::LEFT;
		SqFrame F = frame(kind, x, E.open);
		V3 at = F.from(P.eye.e);
		bool keys = piano(kind, s), beyond = at.x > SQ_SHAPE[kind].box;
		if (keys && !beyond) keyboard(P, F, at, E, C);
		wood(P, kind, s, F, at, E, C);
		if (keys && beyond) keyboard(P, F, at, E, C);
	}
	void quad(sfs::SolidPainter& P, const SqFrame& F, V3 a, V3 b, V3 c, V3 d, NVGcolor col) {
		Vec q[4] = {P.eye.p(F.to(a)), P.eye.p(F.to(b)), P.eye.p(F.to(c)), P.eye.p(F.to(d))};
		P.path(q, 4); nvgFillColor(P.vg, col); nvgFill(P.vg);
	}
	void wood(sfs::SolidPainter& P, int kind, int s, const SqFrame& F, V3 at, const squeezebox::Engine& E, const SqPal& C) {
		const SqShape& S = SQ_SHAPE[kind];
		const std::vector<Vec>& sec = section(kind);
		V3 mid = F.to(V3(S.box / 2, 0, 0));
		std::vector<V3> in, out;
		for (size_t j = 0; j < sec.size(); j++) {
			const Vec &c = sec[j], &d = sec[(j + 1) % sec.size()];
			V3 q[4] = {F.to(V3(0, c.x, c.y)), F.to(V3(0, d.x, d.y)), F.to(V3(S.box, d.x, d.y)), F.to(V3(S.box, c.x, c.y))};
			P.face(q, 4, mid, C.wood);
			in.push_back(q[0]); out.push_back(q[3]);
		}
		P.face(in.data(), (int)in.size(), mid, C.wood);
		P.face(out.data(), (int)out.size(), mid, C.wood);
		// slots for the sound, in the front of a box that has them there
		if (kind != squeezebox::CONCERTINA && at.z > S.hz) {
			int rows = kind == squeezebox::ACCORDION ? 9 : 5;
			float tall = S.hy - 6.f, u0 = 3.f, u1 = S.box - 3.f;
			for (int i = 0; i < rows; i++) {
				float y = tall * (2.f * i / (rows - 1) - 1.f);
				quad(P, F, V3(u0, y - 0.7f, S.hz), V3(u1, y - 0.7f, S.hz), V3(u1, y + 0.7f, S.hz), V3(u0, y + 0.7f, S.hz), C.slot);
			}
		}
		if (piano(kind, s) || at.x <= S.box) return;
		if (kind == squeezebox::CONCERTINA) {                // fretwork round the buttons
			for (int i = 0; i < 6; i++) for (int j = 0; j < 3; j++) {
				Vec a = sec[i].mult(0.80f), b = sec[(i + 1) % 6].mult(0.80f), c = a.plus(b.minus(a).mult(j / 3.f));
				std::vector<Vec> q;
				for (const V3& v : sfs::SolidPainter::ring(F.to(V3(S.box, c.x, c.y)), F.u, j ? 0.85f : 1.25f, 14)) q.push_back(P.eye.p(v));
				P.path(q.data(), (int)q.size()); nvgFillColor(P.vg, C.slot); nvgFill(P.vg);
			}
		}
		// the furthest button first
		std::vector<std::pair<float, int>> order;
		for (int k = 0; k < SQ_NK; k++) if (squeezebox::has(squeezebox::SPEC[kind], s, k)) {
			Vec b = buttonAt(kind, s, k);
			order.push_back({-(V3(S.box, b.x, b.y) - at).len(), k});
		}
		std::sort(order.begin(), order.end());
		for (auto& q : order) {
			int k = q.second;
			Vec b = buttonAt(kind, s, k);
			float lv = clamp(E.level[s][k], 0.f, 1.f), lit = E.down[s][k] ? 0.35f + 0.65f * lv : 0.65f * lv;
			bool dark = kind == squeezebox::CONCERTINA ? isBlack(k) : kind == squeezebox::ACCORDION && isBlack(k);
			P.slab(sfs::SolidPainter::ring(F.to(V3(S.box, b.x, b.y)), F.u, buttonR(kind), 14), F.u * (buttonH(kind) * (1.f - 0.65f * dip[s][k])),
				nvgLerpRGBA(dark ? C.black : C.knob, SQ_HOT, lit));
		}
	}
	void hexa(sfs::SolidPainter& P, const SqFrame& F, const V3* c, NVGcolor col, float edge) {
		// SolidPainter numbers corners 1 x, 2 y, 4 z, as here
		V3 w[8];
		for (int i = 0; i < 8; i++) w[i] = F.to(c[i]);
		P.hexa(w, col, edge);
	}
	void keyboard(sfs::SolidPainter& P, const SqFrame& F, V3 at, const squeezebox::Engine& E, const SqPal& C) {
		float u0 = SQ_SHAPE[0].box, y = 12.f * SQ_KEY_W + 0.4f;
		V3 bed[8];
		for (int i = 0; i < 8; i++) bed[i] = V3(i & 1 ? u0 + SQ_KEY_U + 0.4f : u0, i & 2 ? y : -y, i & 4 ? SQ_BED_Z : SQ_BED_Z - 5.f);
		int order[SQ_NK], n;
		whiteOrder(at, order, n);
		auto row = [&](bool black) {
			for (int i = 0; i < n; i++) {
				int k = order[i];
				if (isBlack(k) != black) continue;
				V3 c[8]; keyOf(k, dip[squeezebox::RIGHT][k], c);
				float lv = clamp(E.level[squeezebox::RIGHT][k], 0.f, 1.f), lit = E.down[squeezebox::RIGHT][k] ? 0.35f + 0.65f * lv : 0.65f * lv;
				hexa(P, F, c, nvgLerpRGBA(black ? C.black : C.white, SQ_HOT, lit), black ? 1.35f : 0.8f);
			}
		};
		bool front = at.z > SQ_BED_Z;
		if (front) hexa(P, F, bed, C.wood, 0.86f);
		bool over = at.z > SQ_KEY_Z;
		row(!over); row(over);
		if (!front) hexa(P, F, bed, C.wood, 0.86f);
	}
};

struct SqueezeboxSlider : ui::Slider {
	SqueezeboxSlider(Quantity* q) { quantity = q; box.size.x = 220.f; }
};

struct SqueezeboxWidget : ModuleWidget {
	SqueezeboxWidget(Squeezebox* module) {
		setModule(module);
		setPanel(sfs::themedPanel("squeezebox"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("SQUEEZEBOX");

		SqueezeboxDisplay* disp = new SqueezeboxDisplay();
		disp->module = module;
		disp->box.size = Vec(box.size.x, mm2px(SQ_RULE));
		addChild(disp);
		lbl->divider(5.08f, SQ_RULE, SQ_WIDE - 5.08f, SQ_RULE);

		static const char* KN[9] = {"TYPE", "REGISTER", "PRESSURE", "ACCENT", "SHAKE", "TREMOLO", "BEND", "TONE", "BALANCE"};
		for (int i = 0; i < 9; i++) {
			lbl->rogan(SQ_CX[i], SQ_YK, KN[i]);
			lbl->link(SQ_CX[i], SQ_YK, SQ_CX[i], SQ_YC);
			addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(SQ_CX[i], SQ_YK)), module, Squeezebox::TYPE_PARAM + i));
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SQ_CX[i], SQ_YC)), module, Squeezebox::TYPE_INPUT + i));
		}
		lbl->zeroMark(SQ_CX[8], SQ_YK, 5.3f);
		lbl->divider(31.75f, 88.9f, 31.75f, 109.22f);
		lbl->divider(69.85f, 88.9f, 69.85f, 109.22f);

		static const char* IN[6] = {"L V/OCT", "L GATE", "R V/OCT", "R GATE", "VEL", "TURN"};
		for (int i = 0; i < 6; i++) {
			lbl->jack(SQ_CX[i], SQ_YF, IN[i]);
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(SQ_CX[i], SQ_YF)), module, Squeezebox::LVOCT_INPUT + i));
		}
		static const char* ON[3] = {"TURN", "LEFT", "RIGHT"};
		for (int i = 0; i < 3; i++) {
			lbl->jackOnPlate(SQ_CX[6 + i], SQ_YF, ON[i]);
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(SQ_CX[6 + i], SQ_YF)), module, Squeezebox::TURN_OUTPUT + i));
		}
	}
	void appendContextMenu(Menu* menu) override {
		Squeezebox* m = dynamic_cast<Squeezebox*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(new SqueezeboxSlider(m->paramQuantities[Squeezebox::RELEASE_PARAM]));
		menu->addChild(new SqueezeboxSlider(m->paramQuantities[Squeezebox::NOISE_PARAM]));
		menu->addChild(createSubmenuItem("Register", "", [=](Menu* sub) {
			const squeezebox::Spec& S = squeezebox::SPEC[m->kind];
			for (int i = 0; i < S.nreg; i++)
				sub->addChild(createCheckMenuItem(S.reg[i].name, "", [=]() { return m->reg == i; },
					[=]() { m->params[Squeezebox::REGISTER_PARAM].setValue((i + 0.5f) / squeezebox::SPEC[m->kind].nreg); }));
		}));
		menu->addChild(createIndexSubmenuItem("PRESSURE input", {"0-10 V, added to the knob", "±5 V, and its sign sets the direction of the bellows"},
			[=]() { return (size_t)m->signs; }, [=](size_t i) { m->setSigns(i == 1); }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Click the keys or buttons to play, and drag the bellows to pump them."));
		menu->addChild(createMenuLabel("Drag anywhere else to turn the instrument (double-click: back)."));
	}
};

Model* modelSqueezebox = createModel<Squeezebox, SqueezeboxWidget>("Squeezebox");
