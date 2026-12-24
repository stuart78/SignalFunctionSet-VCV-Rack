// =============================================================================
// Churn: a cube of liquid as a source of modulation. The cube is a rigid body that
// is turned by torque, shaken and kicked; the liquid in it is simulated, and probes in
// it measure its speed, its pressure and which way it is going.
//
// Every output comes from one body of liquid, so they are all related: a kick reaches
// all of them, and each one is changed by where it is.
//
// The simulation is src/churn-engine.hpp. Design: docs/churn-design.md.
// =============================================================================
#include "plugin.hpp"
#include "panel-style.hpp"
#include "preview.hpp"
#include "churn-engine.hpp"
#include "solid-view.hpp"
#include <atomic>
#include <cmath>
#include <string>

static const int CH_PROBES = 4, CH_GRID = 16, CH_KINDS = 6;      // speed, pressure, x, y, z, wet
static const int CH_SLOTS = 32, CH_BACK = 12;                    // steps kept for the drawing, and how long a path is
static const int CH_TRACE = 200;
static const float CH_TORQUE = 2.f;

static std::string chLiquidName(float k) {
	int p = (int)std::lround(100.f * (k <= 1.f ? k : k - 1.f));
	if (k <= 1.f) return p <= 1 ? "Water" : p >= 99 ? "Glycerine" : string::f("Water, %d%% glycerine", p);
	return p <= 1 ? "Glycerine" : p >= 99 ? "Jelly" : string::f("Glycerine, %d%% jelly", p);
}
static float chSide(float v) { return 0.1f * std::pow(10.f, 4.f * v); }                      // metres
static std::string chSideName(float v) { float m = chSide(v); return m < 0.995f ? string::f("%.0f cm", 100.f * m) : m < 9.95f ? string::f("%.1f m", m) : string::f("%.0f m", m); }
static float chUnit(float v) { return std::sqrt(chSide(v) / 9.81f); }                        // seconds
static float chInertia(float v) { return 0.1f * std::pow(100.f, v); }
static float chSquare(float v) { return 3.f * v * v; }                                       // friction and righting
static float chLevel(float v) { return std::exp2(5.f * v); }

struct Churn : Module {
	enum ParamId {
		LIQUID_PARAM, SIZE_PARAM, FILL_PARAM, SHAKE_PARAM, KICK_PARAM, RESET_PARAM,
		TORQUEX_PARAM, TORQUEY_PARAM, TORQUEZ_PARAM, INERTIA_PARAM, FRICTION_PARAM, RIGHTING_PARAM,
		LEVEL_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		LIQUID_INPUT, SIZE_INPUT, FILL_INPUT, SHAKE_INPUT, KICK_INPUT, RESET_INPUT,
		TORQUEX_INPUT, TORQUEY_INPUT, TORQUEZ_INPUT, INERTIA_INPUT, FRICTION_INPUT, RIGHTING_INPUT,
		LEVEL_INPUT,
		INPUTS_LEN
	};
	enum OutputId { PROBE_OUTPUT, GRID_OUTPUT = PROBE_OUTPUT + CH_PROBES * CH_KINDS, OUTPUTS_LEN = GRID_OUTPUT + CH_KINDS };
	enum LightId { LIGHTS_LEN };

	churn::Engine eng;
	dsp::SchmittTrigger kickTrig, resetTrig;
	dsp::BooleanTrigger kickButton, resetButton;
	bool kickDue = false, resetDue = false;
	double phase = 0.0;                                     // how far the present step is through its time
	int done = 0, pieces = 60, ctl = 0;
	bool whole = false;                                     // its work is finished early
	float was[CH_PROBES + CH_GRID][CH_KINDS] = {}, now[CH_PROBES + CH_GRID][CH_KINDS] = {};
	bool wet[CH_PROBES + CH_GRID] = {};

	std::atomic<float> probe[CH_PROBES][3];
	// a hand turning the cube, from the drawing
	std::atomic<bool> hand{false};
	std::atomic<float> handX{0.f}, handY{0.f}, handZ{0.f};

	// For the drawing: where every particle and the cube were at each of the last steps. The
	// drawing reads the newest fourteen, which stay as they are for another eighteen steps.
	struct Slot { uint16_t x[churn::MAXP][3]; int n; churn::Quat q; };
	std::vector<Slot> slots;
	std::atomic<uint32_t> published{0};
	std::atomic<float> progress{0.f};
	float trace[CH_PROBES][CH_TRACE] = {};
	std::atomic<uint32_t> traced{0};
	sfs::Turn view{0.62f, 0.36f};

	struct LiquidQ : ParamQuantity { std::string getDisplayValueString() override { return chLiquidName(getValue()); } };
	struct SizeQ : ParamQuantity {
		std::string getDisplayValueString() override { return chSideName(getValue()); }
		std::string getUnit() override { return string::f(" (half full, water swings once in %.2g s)", 2.f * M_PI / std::sqrt(M_PI * std::tanh(M_PI * 0.5f)) * chUnit(getValue())); }
	};

	static churn::V place(int i) {
		return churn::V((i % 4 + 0.5f) / 4.f, 0.3f, (i / 4 + 0.5f) / 4.f);
	}
	Churn() : slots(CH_SLOTS) {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam<LiquidQ>(LIQUID_PARAM, 0.f, 2.f, 0.f, "Liquid");
		configParam<SizeQ>(SIZE_PARAM, 0.f, 1.f, 0.25f, "Size of the cube, which sets how slowly everything moves:");
		configParam(FILL_PARAM, 0.05f, 0.9f, 0.5f, "How full it is", "%", 0.f, 100.f);
		configParam(SHAKE_PARAM, 0.f, 1.f, 0.65f, "Shake (it is pushed to and fro at the pace the liquid swings)", "%", 0.f, 100.f);
		configButton(KICK_PARAM, "Kick");
		configButton(RESET_PARAM, "Reset (levels and stops the cube and refills it)");
		configParam(TORQUEX_PARAM, -1.f, 1.f, 0.f, "Torque about X (tips it toward the front, or the back)", "%", 0.f, 100.f);
		configParam(TORQUEY_PARAM, -1.f, 1.f, 0.f, "Torque about Y (spins it upright)", "%", 0.f, 100.f);
		configParam(TORQUEZ_PARAM, -1.f, 1.f, 0.f, "Torque about Z (tips it to the left, or the right)", "%", 0.f, 100.f);
		configParam(INERTIA_PARAM, 0.f, 1.f, 0.5f, "Rotational inertia (lowered while it turns, the cube turns faster)", "x", 100.f, 0.1f);
		configParam(FRICTION_PARAM, 0.f, 1.f, 0.5f, "Friction (how soon it stops turning)", "%", 0.f, 100.f);
		configParam(RIGHTING_PARAM, 0.f, 1.f, 0.55f, "Righting (how strongly it swings back upright; at 0% it stays as it is left)", "%", 0.f, 100.f);
		configParam(LEVEL_PARAM, 0.f, 1.f, 0.4f, "Level of SPEED, X, Y and Z", "x", 32.f);
		static const char* CV[13] = {"Liquid", "Size", "Fill", "Shake", "Kick (trigger)", "Reset (trigger)", "Torque about X", "Torque about Y", "Torque about Z", "Rotational inertia", "Friction", "Righting", "Level"};
		for (int i = 0; i < 13; i++) configInput(i, i == KICK_INPUT || i == RESET_INPUT ? CV[i] : i >= TORQUEX_INPUT && i <= TORQUEZ_INPUT ? string::f("%s (±5 V = all of it, each way)", CV[i]) : string::f("%s (±5 V = the whole range)", CV[i]));
		static const char* KIND[CH_KINDS] = {"speed (0-10 V)", "pressure (0-10 V)", "x: to the cube's right (±5 V)", "y: toward the cube's top (±5 V)", "z: toward the cube's front (±5 V)", "wet (10 V while it is in the liquid)"};
		for (int k = 0; k < CH_KINDS; k++) {
			for (int i = 0; i < CH_PROBES; i++) configOutput(i * CH_KINDS + k, string::f("Probe %c %s", 'A' + i, KIND[k]));
			configOutput(GRID_OUTPUT + k, string::f("Grid %s, 16 channels: four rows of four from the back, 30%% of the way up", KIND[k]));
		}
		placeProbes();
		publish();
	}
	void placeProbes() {
		static const float P[CH_PROBES][3] = {{.2f, .25f, .3f}, {.8f, .25f, .35f}, {.35f, .45f, .75f}, {.7f, .1f, .8f}};
		for (int i = 0; i < CH_PROBES; i++) for (int a = 0; a < 3; a++) probe[i][a] = P[i][a];
	}
	void onReset(const ResetEvent& e) override { Module::onReset(e); placeProbes(); view.reset(); resetDue = true; }

	float knob(int p, int in, float per = 0.f) {
		ParamQuantity* q = paramQuantities[p];
		float span = per > 0.f ? per : 0.1f * (q->maxValue - q->minValue), v = params[p].getValue() + inputs[in].getVoltage() * span;
		return std::isfinite(v) ? clamp(v, q->minValue, q->maxValue) : q->minValue;
	}
	void controls() {
		churn::Controls& C = eng.C;
		C.liquid = knob(LIQUID_PARAM, LIQUID_INPUT);
		C.fill = knob(FILL_PARAM, FILL_INPUT);
		float s = knob(SHAKE_PARAM, SHAKE_INPUT);
		C.shake = 0.4f * s * s;
		for (int a = 0; a < 3; a++) C.torque[a] = CH_TORQUE * knob(TORQUEX_PARAM + a, TORQUEX_INPUT + a, 0.2f);
		C.inertia = chInertia(knob(INERTIA_PARAM, INERTIA_INPUT));
		C.friction = chSquare(knob(FRICTION_PARAM, FRICTION_INPUT));
		C.righting = chSquare(knob(RIGHTING_PARAM, RIGHTING_INPUT));
		C.hand = hand;
		churn::V h(handX.exchange(0.f), handY.exchange(0.f), handZ.exchange(0.f));
		C.handTurn = C.hand ? C.handTurn + h : churn::V();
		if (resetDue) { eng.reset(); resetDue = false; }
		if (kickDue) { eng.strike(); kickDue = false; }
	}
	// what the probes read, in volts, and the picture
	void publish() {
		float g = chLevel(knob(LEVEL_PARAM, LEVEL_INPUT));
		for (int i = 0; i < CH_PROBES + CH_GRID; i++) {
			churn::V x = i < CH_PROBES ? churn::V(probe[i][0], probe[i][1], probe[i][2]) : place(i - CH_PROBES);
			churn::Reading r = eng.read(x);
			for (int k = 0; k < CH_KINDS; k++) was[i][k] = now[i][k];
			now[i][0] = 10.f * std::tanh(0.6f * g * r.speed);
			now[i][1] += 0.4f * (std::min(10.f, 10.f * r.pressure) - now[i][1]);
			for (int a = 0; a < 3; a++) now[i][2 + a] = 5.f * std::tanh(g * r.v[a]);
			wet[i] = r.wet > (wet[i] ? 0.35f : 0.6f);
			now[i][5] = wet[i] ? 10.f : 0.f; was[i][5] = now[i][5];
		}
		uint32_t n = published.load();
		Slot& s = slots[n % CH_SLOTS];
		s.n = (int)eng.ps.size(); s.q = eng.q;
		for (int i = 0; i < s.n; i++) for (int a = 0; a < 3; a++) s.x[i][a] = (uint16_t)(eng.ps[i].x[a] * 65535.f);
		published = n + 1;
		if (n % 3 == 0) { uint32_t t = traced.load(); for (int i = 0; i < CH_PROBES; i++) trace[i][t % CH_TRACE] = now[i][0]; traced = t + 1; }
	}

	void process(const ProcessArgs& args) override {
		if (kickTrig.process(inputs[KICK_INPUT].getVoltage(), 0.1f, 1.f) | kickButton.process(params[KICK_PARAM].getValue() > 0.f)) kickDue = true;
		if (resetTrig.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f) | resetButton.process(params[RESET_PARAM].getValue() > 0.f)) resetDue = true;

		if (ctl <= 0) { ctl = 32; perStep = args.sampleTime / (churn::DT * chUnit(knob(SIZE_PARAM, SIZE_INPUT))); }
		ctl--;
		// The step's work is spread over the time it stands for, so no sample does much of it.
		phase += perStep;
		for (int guard = 0; ; guard++) {
			if (!whole && done == 0) controls();
			while (!whole && (phase >= 1.0 || done < phase * (pieces + 2))) { whole = eng.work(); done++; }
			if (phase < 1.0) break;
			publish(); pieces = done; done = 0; whole = false;
			phase = guard < 8 ? phase - 1.0 : 0.0;
		}
		if ((ctl & 3) == 0) {
			float f = (float)phase; progress.store(f, std::memory_order_relaxed);
			for (int i = 0; i < CH_PROBES; i++) for (int k = 0; k < CH_KINDS; k++) outputs[i * CH_KINDS + k].setVoltage(was[i][k] + (now[i][k] - was[i][k]) * f);
			for (int k = 0; k < CH_KINDS; k++) {
				Output& o = outputs[GRID_OUTPUT + k]; if (!o.isConnected()) continue;
				o.setChannels(CH_GRID);
				for (int i = 0; i < CH_GRID; i++) { const int j = CH_PROBES + i; o.setVoltage(was[j][k] + (now[j][k] - was[j][k]) * f, i); }
			}
		}
	}
	double perStep = 0.0;

	json_t* dataToJson() override {
		json_t* r = json_object();
		json_t* a = json_array();
		for (int i = 0; i < CH_PROBES; i++) for (int k = 0; k < 3; k++) json_array_append_new(a, json_real(probe[i][k]));
		json_object_set_new(r, "probes", a);
		view.toJson(r);
		return r;
	}
	void dataFromJson(json_t* r) override {
		json_t* a = json_object_get(r, "probes");
		if (json_is_array(a) && json_array_size(a) == CH_PROBES * 3)
			for (int i = 0; i < CH_PROBES * 3; i++) { float v = (float)json_number_value(json_array_get(a, i)); if (std::isfinite(v)) probe[i / 3][i % 3] = clamp(v, 0.02f, 0.98f); }
		view.fromJson(r);
		resetDue = true;
	}
};

static Churn* churnPreview() {
	Churn* m = new Churn;
	m->eng.q.turn(churn::V(0.1f, 0.f, -0.45f));               // leaning, so the liquid is on its way down
	int64_t frame = 0;
	sfs::previewRun(*m, 0.23f, frame, 2000.f);
	return m;
}
SFS_PREVIEW(Churn, churnPreview);

// ── the panel, in mm ─────────────────────────────────────────────────────────
static const float CH_WIDE = 172.72f, CH_RULE = 94.615f;
static const float CH_X0 = 10.16f, CH_XP = 12.7f, CH_YK = 106.68f, CH_YC = 118.11f;
static const float CH_PX = 111.76f, CH_PY = 45.72f, CH_PP = 10.16f;          // the plate's first jack
static const float CH_DX = 5.08f, CH_DY = 11.43f, CH_DW = 91.44f, CH_DH = 81.28f;   // the drawing
static const float CH_TX = 103.f, CH_TY = 13.97f, CH_TW = 64.64f, CH_TP = 5.08f;      // the traces

struct ChPal { NVGcolor paper, ink, soft, slow, mid, fast, probe[CH_PROBES]; };
static const ChPal& chPal() {
	static const ChPal L = {nvgRGB(0xF0, 0xF0, 0xF0), nvgRGB(0x2B, 0x2B, 0x30), nvgRGB(0x8A, 0x8A, 0x94), nvgRGB(0x8F, 0xB9, 0xD2), nvgRGB(0x3C, 0x78, 0xAC), nvgRGB(0x1E, 0x30, 0x60),
		{nvgRGB(0x00, 0x97, 0xDE), nvgRGB(0x2E, 0x9E, 0x6B), nvgRGB(0xEC, 0x65, 0x2E), nvgRGB(0x7A, 0x5C, 0xC0)}};
	static const ChPal D = {nvgRGB(0x3A, 0x3A, 0x3E), nvgRGB(0xDA, 0xDA, 0xE0), nvgRGB(0x92, 0x92, 0x9C), nvgRGB(0x5C, 0x7F, 0x9A), nvgRGB(0x74, 0xB4, 0xE0), nvgRGB(0xE4, 0xF4, 0xFF),
		{nvgRGB(0x2C, 0xB0, 0xF0), nvgRGB(0x4C, 0xC4, 0x8C), nvgRGB(0xF4, 0x7A, 0x44), nvgRGB(0xA8, 0x8E, 0xEC)}};
	return sfs::dark() ? D : L;
}
// over the black plate, which is the same in both
static NVGcolor chOnPlate(int i) { static const NVGcolor C[CH_PROBES] = {nvgRGB(0x2C, 0xB0, 0xF0), nvgRGB(0x4C, 0xC4, 0x8C), nvgRGB(0xF4, 0x7A, 0x44), nvgRGB(0xA8, 0x8E, 0xEC)}; return C[i]; }

static void chText(NVGcontext* vg, Vec p, const std::string& s, float mm, NVGcolor c, int align, bool bold = false) {
	std::shared_ptr<Font> f = bold ? sfs::panelFontBold() : sfs::panelFont();
	if (!f) return;
	nvgFontFaceId(vg, f->handle); nvgFontSize(vg, mm2px(mm) * sfs::NVG_EM); nvgTextLetterSpacing(vg, 0.f);
	nvgFillColor(vg, c); nvgTextAlign(vg, align); nvgText(vg, p.x, p.y, s.c_str(), NULL);
}

struct ChurnDisplay : OpaqueWidget {
	typedef sfs::V3 V3;
	Churn* module = nullptr;
	sfs::PreviewInstance<Churn> preview;
	enum { NONE, CUBE, PROBE, VIEW };
	int held = NONE, which = -1, over = -1;
	float depth = 0.f;                                        // of the probe that is held, from the eye
	Vec pos;
	sfs::Eye eye;
	churn::Quat q;
	// one lot of paths to a shade and a depth, so there are few strokes
	enum { FAR = 3, SHADES = 5, POINTS = CH_BACK / 2 + 1 };
	std::vector<Vec> lots[FAR][SHADES];

	void step() override { preview.step(); OpaqueWidget::step(); }

	static V3 v3(churn::V a) { return V3(a.x, a.y, a.z); }
	static churn::V cv(V3 a) { return churn::V(a.x, a.y, a.z); }
	V3 room(churn::V x) const { return v3(q.to(x - churn::V(.5f, .5f, .5f))); }
	Vec at(churn::V x) const { return eye.p(room(x)); }
	void look() {
		eye.set(module->view.yaw, module->view.el, V3(), 4.2f);
		eye.k = mm2px(0.5f * CH_DH - 1.5f) / 0.2108f;               // whichever way the cube is turned, it fits
		eye.o = box.size.div(2.f);
		uint32_t n = module->published.load();
		if (n < 2) { q = module->slots[0].q; return; }
		const churn::Quat a = module->slots[(n - 2) % CH_SLOTS].q, b = module->slots[(n - 1) % CH_SLOTS].q;
		float t = module->progress.load(), s = a.w * b.w + a.v.dot(b.v) < 0.f ? -1.f : 1.f;
		q.w = a.w + (s * b.w - a.w) * t; q.v = a.v + (b.v * s - a.v) * t;
		float l = std::sqrt(q.w * q.w + q.v.dot(q.v)); q.w /= l; q.v = q.v * (1.f / l);
	}
	churn::V probe(int i) const { return churn::V(module->probe[i][0], module->probe[i][1], module->probe[i][2]); }
	int find(Vec p) {
		if (!module) return -1;
		look();
		int best = -1; float d = mm2px(3.2f);
		for (int i = 0; i < CH_PROBES; i++) { float e = at(probe(i)).minus(p).norm(); if (e < d) { d = e; best = i; } }
		return best;
	}
	void onHover(const HoverEvent& e) override { if (held == NONE) over = find(e.pos); OpaqueWidget::onHover(e); }
	void onLeave(const LeaveEvent& e) override { over = -1; OpaqueWidget::onLeave(e); }
	void onButton(const ButtonEvent& e) override {
		if (module && e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_PRESS) {
			pos = e.pos; which = over = find(pos);
			held = which >= 0 ? PROBE : (e.mods & GLFW_MOD_SHIFT) ? VIEW : CUBE;
			if (held == PROBE) depth = (room(probe(which)) - eye.e).dot(eye.f);
			if (held == CUBE) module->hand = true;
			e.consume(this);
			return;
		}
		OpaqueWidget::onButton(e);
	}
	static void add(std::atomic<float>& a, float x) { float v = a.load(); while (!a.compare_exchange_weak(v, v + x)) {} }
	void onDragMove(const DragMoveEvent& e) override {
		if (!module || held == NONE) return;
		drag(e.mouseDelta.div(getAbsoluteZoom()));
	}
	void drag(Vec d) {
		pos = pos.plus(d);
		look();
		if (held == VIEW) module->view.drag(d);
		if (held == CUBE) { V3 t = (eye.u * d.x + eye.r * d.y) * 0.011f; add(module->handX, t.x); add(module->handY, t.y); add(module->handZ, t.z); }
		if (held == PROBE) {                                          // it moves in the plane of the picture, inside the cube
			churn::V x = q.from(cv(eye.e + eye.dir(pos) * depth)) + churn::V(.5f, .5f, .5f);
			for (int a = 0; a < 3; a++) module->probe[which][a] = clamp(x[a], 0.02f, 0.98f);
		}
	}
	void letGo() { if (module) module->hand = false; held = NONE; which = -1; }
	void onDragEnd(const DragEndEvent& e) override { letGo(); OpaqueWidget::onDragEnd(e); }
	void onDoubleClick(const DoubleClickEvent& e) override { if (module && over < 0) module->view.reset(); OpaqueWidget::onDoubleClick(e); }

	static void line(NVGcontext* vg, Vec a, Vec b, float w, NVGcolor c, float dash = 0.f, float gap = 0.f) {
		nvgBeginPath(vg);
		if (dash <= 0.f) { nvgMoveTo(vg, a.x, a.y); nvgLineTo(vg, b.x, b.y); }
		else { Vec d = b.minus(a); float l = d.norm(); d = d.div(std::max(1e-3f, l)); for (int i = 0, n = (int)(l / (dash + gap)); i <= n; i++) { float s = i * (dash + gap); Vec p = a.plus(d.mult(s)), r = a.plus(d.mult(std::min(l, s + dash))); nvgMoveTo(vg, p.x, p.y); nvgLineTo(vg, r.x, r.y); } }
		nvgStrokeColor(vg, c); nvgStrokeWidth(vg, w); nvgStroke(vg);
	}
	// whether the face at the 0 or 1 end of an axis is seen from outside
	bool seen(int axis, int end) const {
		churn::V n, on(.5f, .5f, .5f); n[axis] = end ? 1.f : -1.f; on[axis] = (float)end;
		return eye.faces(v3(q.to(n)), room(on));
	}
	template <class F> void edges(F go) const {
		for (int a = 0; a < 3; a++) for (int i = 0; i < 4; i++) {
			int b = (a + 1) % 3, c = (a + 2) % 3; churn::V p, r; p[b] = r[b] = (float)(i & 1); p[c] = r[c] = (float)(i >> 1); r[a] = 1.f;
			go(p, r, seen(b, i & 1) || seen(c, i >> 1));
		}
	}
	void paths() {
		for (auto& d : lots) for (auto& s : d) s.clear();
		uint32_t n = module->published.load(); if (n < 2) return;
		float t = module->progress.load();
		int back = std::min<int>(CH_BACK, (int)n - 2) / 2;
		const Churn::Slot* s[2 * POINTS + 1]; int count = churn::MAXP;
		for (int j = 0; j <= 2 * back + 1; j++) { s[j] = &module->slots[(n - 1 - j) % CH_SLOTS]; count = std::min(count, s[j]->n); }
		const float k = 1.f / 65535.f;
		for (int i = 0; i < count; i++) {
			Vec p[POINTS]; churn::V x[POINTS]; int m = 0; float z = 0.f;
			for (int j = 0; j <= back; j++) {
				for (int a = 0; a < 3; a++) { float u = s[2 * j]->x[i][a], v = s[2 * j + 1]->x[i][a]; x[j][a] = (v + (u - v) * t) * k; }
				if (j && (x[j] - x[j - 1]).len() > 0.35f) break;             // poured in here, not moved here
				V3 w = room(x[j]); if (!j) z = w.dot(eye.f); p[m++] = eye.p(w);
			}
			if (m < 2) { x[1] = x[0]; p[m++] = p[0]; }
			float v = (x[0] - x[1]).len() / (2.f * churn::DT);
			// a particle that is still is a dot
			if (p[0].minus(p[m - 1]).norm() < 1.f) p[m - 1] = p[0].plus(Vec(1.f, 0.f));
			std::vector<Vec>& l = lots[clamp((int)((0.75f - z) / 1.5f * FAR), 0, FAR - 1)][clamp((int)(SHADES * std::sqrt(v / 0.9f)), 0, SHADES - 1)];
			for (int j = 0; j < POINTS; j++) l.push_back(p[std::min(j, m - 1)]);
		}
	}
	void draw(const DrawArgs& args) override {
		if (!module) { module = preview.draw(churnPreview); draw(args); module = nullptr; return; }
		NVGcontext* vg = args.vg;
		const ChPal& C = chPal();
		look();
		nvgSave(vg);
		nvgLineCap(vg, NVG_BUTT); nvgLineJoin(vg, NVG_BEVEL);
		edges([&](churn::V a, churn::V b, bool front) { if (!front) line(vg, at(a), at(b), mm2px(0.13f), C.soft, 2.2f, 2.8f); });
		paths();
		for (int d = 0; d < FAR; d++) for (int s = 0; s < SHADES; s++) {
			const std::vector<Vec>& l = lots[d][s]; if (l.empty()) continue;
			nvgBeginPath(vg);
			for (size_t i = 0; i < l.size(); i += POINTS) { nvgMoveTo(vg, l[i].x, l[i].y); for (int j = 1; j < POINTS; j++) if (j == 1 || l[i + j].x != l[i + j - 1].x || l[i + j].y != l[i + j - 1].y) nvgLineTo(vg, l[i + j].x, l[i + j].y); }
			float u = s / (SHADES - 1.f);
			NVGcolor c = u < .5f ? nvgLerpRGBA(C.slow, C.mid, 2.f * u) : nvgLerpRGBA(C.mid, C.fast, 2.f * u - 1.f);
			c.a = (0.55f + 0.22f * d) * (1.f - 0.5f * u);                       // fast ones are long, and lie over each other
			nvgStrokeColor(vg, c); nvgStrokeWidth(vg, 0.38f + 0.16f * d); nvgStroke(vg);
		}
		bool grid = false; for (int k = 0; k < CH_KINDS; k++) grid |= module->outputs[Churn::GRID_OUTPUT + k].isConnected();
		if (grid) for (int i = 0; i < CH_GRID; i++) { Vec p = at(Churn::place(i)); float r = mm2px(0.55f); line(vg, p.minus(Vec(r, 0)), p.plus(Vec(r, 0)), mm2px(0.18f), C.ink); line(vg, p.minus(Vec(0, r)), p.plus(Vec(0, r)), mm2px(0.18f), C.ink); }
		edges([&](churn::V a, churn::V b, bool front) { if (front) line(vg, at(a), at(b), mm2px(0.2f), C.ink); });
		axes(vg, C);
		for (int i = 0; i < CH_PROBES; i++) {
			churn::V x = probe(i); Vec p = at(x);
			line(vg, p, at(churn::V(x.x, 0.f, x.z)), mm2px(0.17f), C.probe[i], 1.6f, 2.f);
			nvgBeginPath(vg); nvgCircle(vg, p.x, p.y, mm2px(i == over ? 1.45f : 1.2f));
			nvgFillColor(vg, C.paper); nvgFill(vg); nvgStrokeColor(vg, C.probe[i]); nvgStrokeWidth(vg, mm2px(0.4f)); nvgStroke(vg);
			nvgFontBlur(vg, 3.f); for (int k = 0; k < 3; k++) chText(vg, p.plus(mm2px(Vec(1.9f, -1.3f))), std::string(1, 'A' + i), sfs::TYPE_LABEL * 1.25f, C.paper, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE, true);
			nvgFontBlur(vg, 0.f);
			chText(vg, p.plus(mm2px(Vec(1.9f, -1.3f))), std::string(1, 'A' + i), sfs::TYPE_LABEL, C.probe[i], NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE, true);
		}
		nvgRestore(vg);
		OpaqueWidget::draw(args);
	}
	// ticks and a letter on one edge for each direction
	void axes(NVGcontext* vg, const ChPal& C) const {
		for (int a = 0; a < 3; a++) {
			// the edge nearest the lower left of the picture that is seen, and only just
			int b = (a + 1) % 3, c = (a + 2) % 3, best = -1; float low = -1e9f;
			for (int i = 0; i < 4; i++) {
				if (seen(b, i & 1) == seen(c, i >> 1)) continue;              // on the outline of the cube
				churn::V m; m[a] = .5f; m[b] = (float)(i & 1); m[c] = (float)(i >> 1); Vec p = at(m);
				float s = p.y - (a == 1 ? 1.5f : 0.f) * p.x; if (s > low) { low = s; best = i; }
			}
			if (best < 0) continue;
			churn::V p; p[b] = (float)(best & 1); p[c] = (float)(best >> 1);
			Vec e0, e1; { churn::V r = p; e0 = at(r); r[a] = 1.f; e1 = at(r); }
			Vec n = e1.minus(e0).normalize(); n = Vec(-n.y, n.x); if (n.dot(e0.plus(e1).mult(0.5f).minus(eye.o)) < 0.f) n = n.neg();
			for (int k = 0; k <= 5; k++) { churn::V r = p; r[a] = k / 5.f; Vec s = at(r); line(vg, s, s.plus(n.mult(mm2px(0.9f))), mm2px(0.16f), C.ink); }
			Vec m = e0.plus(e1).mult(0.5f).plus(n.mult(mm2px(3.f)));
			chText(vg, m, std::string(1, 'X' + a), sfs::TYPE_LABEL, C.ink, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		}
	}
};

// what the four SPEED outs have been doing, and what is in the cube
struct ChurnTraces : TransparentWidget {
	Churn* module = nullptr;
	sfs::PreviewInstance<Churn> preview;
	void step() override { preview.step(); TransparentWidget::step(); }
	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		const ChPal& C = chPal();
		float liquid = module ? module->eng.C.liquid : 0.f, size = module ? clamp(module->knob(Churn::SIZE_PARAM, Churn::SIZE_INPUT), 0.f, 1.f) : 0.25f;
		chText(vg, mm2px(Vec(CH_DX, 14.4f)), chLiquidName(liquid), sfs::TYPE_LABEL, C.ink, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		chText(vg, mm2px(Vec(CH_DX, 17.6f)), chSideName(size) + " cube", sfs::TYPE_LABEL, C.soft, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		for (int i = 0; i < CH_PROBES; i++) {
			float y = mm2px(CH_TY + CH_TP * i + 4.3f), x0 = mm2px(CH_TX + 3.f), w = mm2px(CH_TW - 3.f), h = mm2px(4.f);
			chText(vg, Vec(mm2px(CH_TX), y), std::string(1, 'A' + i), sfs::TYPE_LABEL, C.probe[i], NVG_ALIGN_CENTER | NVG_ALIGN_BASELINE, true);
			nvgBeginPath(vg); nvgMoveTo(vg, x0, y); nvgLineTo(vg, x0 + w, y); nvgStrokeColor(vg, nvgTransRGBAf(C.soft, 0.5f)); nvgStrokeWidth(vg, mm2px(0.12f)); nvgStroke(vg);
			nvgBeginPath(vg);
			if (module) {
				uint32_t n = module->traced.load(); int k = std::min<int>(n, CH_TRACE - 1);
				for (int j = 0; j < k; j++) { float v = module->trace[i][(n - 1 - j) % CH_TRACE]; Vec p(x0 + w * (1.f - j / (CH_TRACE - 2.f)), y - h * clamp(v / 10.f, 0.f, 1.f)); j ? nvgLineTo(vg, p.x, p.y) : nvgMoveTo(vg, p.x, p.y); }
			} else for (int j = 0; j <= 160; j++) {                        // the browser: a kick, dying away
				float t = j * 0.15f, v = std::fabs(std::sin(0.68f * t + 0.5f * i)) * std::exp(-0.12f * t) * (0.9f - 0.13f * i); Vec p(x0 + w * j / 160.f, y - h * v); j ? nvgLineTo(vg, p.x, p.y) : nvgMoveTo(vg, p.x, p.y);
			}
			nvgLineJoin(vg, NVG_BEVEL); nvgStrokeColor(vg, C.probe[i]); nvgStrokeWidth(vg, mm2px(0.28f)); nvgStroke(vg);
			chText(vg, mm2px(Vec(CH_PX - 7.6f, CH_PY + CH_PP * i + 0.85f)), std::string(1, 'A' + i), sfs::TYPE_LABEL, chOnPlate(i), NVG_ALIGN_CENTER | NVG_ALIGN_BASELINE, true);
		}
		TransparentWidget::draw(args);
	}
};

struct ChurnWidget : ModuleWidget {
	ChurnWidget(Churn* module) {
		setModule(module);
		setPanel(sfs::themedPanel("churn"));
		ChurnDisplay* disp = new ChurnDisplay();
		disp->module = module;
		disp->box.pos = mm2px(Vec(CH_DX, CH_DY));
		disp->box.size = mm2px(Vec(CH_DW, CH_DH));
		addChild(disp);
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("CHURN");
		lbl->divider(5.08f, CH_RULE, CH_WIDE - 5.08f, CH_RULE);
		ChurnTraces* tr = new ChurnTraces();
		tr->module = module;
		tr->box.size = box.size;
		addChild(tr);

		static const char* KN[13] = {"LIQUID", "SIZE", "FILL", "SHAKE", "KICK", "RESET", "TURN X", "TURN Y", "TURN Z", "INERTIA", "FRICTION", "RIGHTING", "LEVEL"};
		for (int i = 0; i < 13; i++) {
			float x = CH_X0 + CH_XP * i; Vec p = mm2px(Vec(x, CH_YK));
			lbl->rogan(x, CH_YK, KN[i]);
			lbl->link(x, CH_YK, x, CH_YC);
			if (i == Churn::KICK_PARAM || i == Churn::RESET_PARAM) addParam(createParamCentered<VCVButton>(p, module, i));
			else addParam(createParamCentered<Rogan1PWhite>(p, module, i));
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(x, CH_YC)), module, i));
		}
		for (int i = 6; i < 9; i++) lbl->zeroMark(CH_X0 + CH_XP * i, CH_YK, 5.3f);
		for (float g : {5.5f, 11.5f}) lbl->divider(CH_X0 + CH_XP * g, 99.06f, CH_X0 + CH_XP * g, 122.555f);

		static const char* KIND[CH_KINDS] = {"SPEED", "PRESS", "X", "Y", "Z", "WET"};
		for (int k = 0; k < CH_KINDS; k++) {
			lbl->jackOnPlate(CH_PX + CH_PP * k, CH_PY, KIND[k]);
			// written out, because the tool that draws the panel's guides reads one loop, not two
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(CH_PX + CH_PP * k, CH_PY + CH_PP * 0.f)), module, 0 * CH_KINDS + k));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(CH_PX + CH_PP * k, CH_PY + CH_PP * 1.f)), module, 1 * CH_KINDS + k));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(CH_PX + CH_PP * k, CH_PY + CH_PP * 2.f)), module, 2 * CH_KINDS + k));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(CH_PX + CH_PP * k, CH_PY + CH_PP * 3.f)), module, 3 * CH_KINDS + k));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(CH_PX + CH_PP * k, CH_PY + CH_PP * 4.f)), module, 4 * CH_KINDS + k));
		}
		lbl->add(CH_PX - 7.6f, CH_PY + CH_PP * 4 + 0.85f, "GRID", sfs::PanelLabels::ON_PLATE);
	}
	void appendContextMenu(Menu* menu) override {
		Churn* m = dynamic_cast<Churn*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Put the probes back where they started", "", [=]() { m->placeProbes(); }));
		menu->addChild(createMenuItem("Turn the view back", "", [=]() { m->view.reset(); }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Drag the cube to turn it by hand; let go while it is moving and it carries on."));
		menu->addChild(createMenuLabel("Drag a probe (A to D) to move it."));
		menu->addChild(createMenuLabel("Shift-drag to look from somewhere else (double-click: back)."));
	}
};

Model* modelChurn = createModel<Churn, ChurnWidget>("Churn");
