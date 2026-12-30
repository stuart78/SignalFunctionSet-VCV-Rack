#include "plugin.hpp"
#include "panel-style.hpp"
#include "mix-link.hpp"
#include "mix-widgets.hpp"
#include "fastmath.hpp"

// ─── Booth: filter, compressor and limiter for a Desk ───────────────────────
// It has no audio jacks of its own: it reads the mix of the Desk it is linked to and
// hands it back, before that Desk's LEVEL (src/mix-link.hpp). Bypassed or deleted, the
// Desk uses its mix as it is.
//
// The filter comes first, then the compressor, then GAIN. LIMIT is done by the Desk
// itself, after its LEVEL, so that neither the outputs nor a recording go past 9.9 V.
//
// Compressor: both sides share one gain; peak level in dB, a 6 dB knee, and the smooth
// decoupled detector of Giannoulis, Massberg and Reiss (JAES 2012), which lets go
// slowly without letting ATTACK delay the release. 0 dB is 10 V.

static const float FN_KNEE = 6.f;

struct Booth : Module, mix::FinNode {
	enum ParamId { FILTER_PARAM, THRESH_PARAM, GAIN_PARAM, RATIO_PARAM, ATTACK_PARAM, RELEASE_PARAM, LIMIT_PARAM, PARAMS_LEN };
	enum InputId { FILTER_INPUT, THRESH_INPUT, SIDE_INPUT, INPUTS_LEN };
	enum OutputId { OUTPUTS_LEN };
	enum LightId { LIMIT_LIGHT, LIGHTS_LEN };

	float sr = 0.f, k = 0.f;
	float pos = 0.f, thresh = -12.f, gain = 0.f;
	float slope = 0.5f, ka = 0.f, kr = 0.f;         // 1 - 1/ratio, and the detector's coefficients
	float hold = 0.f, red = 0.f;                    // dB of gain reduction
	// the filter: a TPT state-variable, one pair of states a side
	float s1[2] = {}, s2[2] = {}, a1 = 1.f, a2 = 0.f, a3 = 0.f, damp = 1.f, wet = 0.f, posAt = 9.f;
	bool started = false, first = false;
	uint32_t seen = 0;
	const mix::DeskNode* desk = nullptr;
	float inDb = -96.f, redShown = 0.f;             // for the screen

	static float cutoff(float p) {
		return p < 0.f ? 20000.f * std::pow(60.f / 20000.f, -p) : 20.f * std::pow(8000.f / 20.f, p);
	}
	struct FilterQ : ParamQuantity {
		std::string getDisplayValueString() override {
			float v = getValue();
			if (std::fabs(v) < 0.005f) return "off";
			float f = cutoff(v);
			return (v < 0.f ? "lowpass " : "highpass ") + (f >= 1000.f ? string::f("%.1f kHz", f / 1000.f) : string::f("%.0f Hz", f));
		}
	};

	Booth() : mix::FinNode(this) {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam<FilterQ>(FILTER_PARAM, -1.f, 1.f, 0.f, "Filter (left lowpass, right highpass)");
		configParam(THRESH_PARAM, -40.f, 0.f, -12.f, "Threshold", " dB");
		configParam(GAIN_PARAM, 0.f, 24.f, 0.f, "Gain after the compressor", " dB");
		configParam(RATIO_PARAM, 0.f, 1.f, std::log(2.f) / std::log(20.f), "Ratio", ":1", 20.f, 1.f);
		configParam(ATTACK_PARAM, 0.f, 1.f, 2.f / 3.f, "Attack", " ms", 1000.f, 0.1f);
		configParam(RELEASE_PARAM, 0.f, 1.f, std::log(15.f) / std::log(100.f), "Release", " ms", 100.f, 10.f);
		configSwitch(LIMIT_PARAM, 0.f, 1.f, 0.f, "Limiter at 9.9 V, after the Desk's level (adds 64 samples of delay)", {"off", "on"});
		configInput(FILTER_INPUT, "Filter CV (±5 V is the whole range)");
		configInput(THRESH_INPUT, "Threshold CV (8 dB per volt)");
		configInput(SIDE_INPUT, "Sidechain (the compressor follows this instead of the mix)");
	}
	void onAdd(const AddEvent& e) override { mix::join(this, APP->engine); }
	void onRemove(const RemoveEvent& e) override { mix::leave(this); }
	bool untouched() {
		for (ParamQuantity* q : paramQuantities) if (q->getValue() != q->getDefaultValue()) return false;
		for (Input& i : inputs) if (i.isConnected()) return false;
		return true;
	}

	void knobs(float dt) {
		slope = 1.f - std::pow(20.f, -params[RATIO_PARAM].getValue());
		ka = 1.f - std::exp(-dt / (1e-4f * std::pow(1000.f, params[ATTACK_PARAM].getValue())));
		kr = 1.f - std::exp(-dt / (1e-2f * std::pow(100.f, params[RELEASE_PARAM].getValue())));
		lights[LIMIT_LIGHT].setBrightness(params[LIMIT_PARAM].getValue());
	}
	void filter(float& l, float& r) {
		if (pos != posAt) {
			posAt = pos;
			float g = std::tan((float)M_PI * std::min(cutoff(pos), sr * 0.45f) / sr);
			damp = 1.f / (0.707f + 0.6f * std::fabs(pos));       // a little resonance towards the ends
			a1 = 1.f / (1.f + g * (g + damp)); a2 = g * a1; a3 = g * a2;
			wet = std::min(std::fabs(pos) / 0.05f, 1.f);         // the middle is the sound untouched
		}
		float* x[2] = {&l, &r};
		for (int c = 0; c < 2; c++) {
			float in = *x[c], v3 = in - s2[c], v1 = a1 * s1[c] + a2 * v3, v2 = s2[c] + a2 * s1[c] + a3 * v3;
			s1[c] = 2.f * v1 - s1[c]; s2[c] = 2.f * v2 - s2[c];
			*x[c] = in + ((pos < 0.f ? v2 : in - damp * v1 - v2) - in) * wet;
		}
		if (!std::isfinite(s1[0] + s2[0] + s1[1] + s2[1])) s1[0] = s1[1] = s2[0] = s2[1] = 0.f;
	}
	// dB of reduction for a level, before the detector
	static float curve(float db, float th, float sl) {
		float over = db - th;
		if (2.f * over <= -FN_KNEE) return 0.f;
		if (2.f * over < FN_KNEE) return sl * (over + 0.5f * FN_KNEE) * (over + 0.5f * FN_KNEE) / (2.f * FN_KNEE);
		return sl * over;
	}

	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sr) { sr = args.sampleRate; k = 1.f - std::exp(-args.sampleTime / 0.005f); posAt = 9.f; }
		if (args.frame % 32 == 0 || !started) knobs(args.sampleTime);
		runFade(args.sampleTime);
		if (net) {
			uint32_t v = net->version.load(std::memory_order_acquire);
			if (v != seen) { seen = v; desk = net->deskOf(this, false); first = desk && net->boothOf(desk, false) == this; }
		}
		else desk = nullptr;
		float kk = started ? k : 1.f;
		mix::slew(pos, clamp(params[FILTER_PARAM].getValue() + inputs[FILTER_INPUT].getVoltage() * 0.2f, -1.f, 1.f), kk);
		mix::slew(thresh, clamp(params[THRESH_PARAM].getValue() + inputs[THRESH_INPUT].getVoltage() * 8.f, -60.f, 0.f), kk);
		mix::slew(gain, params[GAIN_PARAM].getValue(), kk);
		started = true;
		const mix::DeskMsg* m = desk && first ? desk->out.read(args.frame) : nullptr;
		if (!m) { redShown = 0.f; inDb = -96.f; return; }
		float l = m->mix[0], r = m->mix[1];
		run(l, r);
		// linking to another Desk fades between that mix and what it does to it
		mix::FinMsg& o = out.write(args.frame);
		o.main[0] = m->mix[0] + (l - m->mix[0]) * fade;
		o.main[1] = m->mix[1] + (r - m->mix[1]) * fade;
		o.limit = params[LIMIT_PARAM].getValue() > 0.5f;
	}
	void run(float& l, float& r) {
		filter(l, r);
		float a = inputs[SIDE_INPUT].isConnected() ? std::fabs(inputs[SIDE_INPUT].getVoltageSum()) : std::max(std::fabs(l), std::fabs(r));
		float db = 6.0206f * sfs::fastLog2(a * 0.1f + 1.6e-5f);
		float c = curve(db, thresh, slope);
		hold = std::max(c, hold - hold * kr + c * kr);
		red += (hold - red) * ka;
		float g = sfs::fastExp2((gain - red) / 6.0206f);
		l *= g; r *= g;
		inDb = db > inDb ? db : inDb + (db - inDb) * 0.0005f;
		redShown = red;
	}

	json_t* dataToJson() override { json_t* j = json_object(); linkToJson(j); return j; }
	void dataFromJson(json_t* j) override { linkFromJson(j); }
};

// Two drawings on the faceplate. Above, what the filter does from 20 Hz to 20 kHz.
// Below, the compressor's curve from -48 to 0 dB with a dot where the mix is now, and
// beside it how far it is being turned down.
struct BoothDisplay : Widget {
	Booth* module = nullptr;
	float u() { return mm2px(1.f); }
	void draw(const DrawArgs& args) override {
		float th = -18.f, sl = 0.75f, in = -9.f, red = 6.5f, p = -0.32f;
		if (module) { th = module->thresh; sl = module->slope; in = module->inDb; red = module->redShown; p = module->pos; }
		drawFilter(args.vg, p);
		drawCurve(args.vg, th, sl, in, red);
	}
	void drawFilter(NVGcontext* vg, float p) {
		const sfs::Theme& T = sfs::theme();
		float w = box.size.x, h = 13.97f * u(), y0 = h * 6.f / 42.f;     // +6 to -36 dB
		float fc = Booth::cutoff(p), damp = 1.f / (0.707f + 0.6f * std::fabs(p)), wet = std::min(std::fabs(p) / 0.05f, 1.f);
		auto Y = [&](int i) {
			float r = 20.f * std::pow(1000.f, i / 80.f) / fc, d2 = (1.f - r * r) * (1.f - r * r) + damp * damp * r * r;
			float m = (p < 0.f ? 1.f : r * r) / std::sqrt(d2);
			return y0 - 20.f * std::log10(1.f + (m - 1.f) * wet + 1e-6f) * h / 42.f;
		};
		nvgSave(vg);
		nvgIntersectScissor(vg, -1.f, 0.f, w + 2.f, h);
		nvgBeginPath(vg);
		nvgMoveTo(vg, 0, h);
		for (int i = 0; i <= 80; i++) nvgLineTo(vg, w * i / 80.f, std::min(Y(i), h));
		nvgLineTo(vg, w, h);
		nvgFillColor(vg, mix::pal().faint);
		nvgFill(vg);
		nvgBeginPath(vg);
		for (int i = 0; i <= 80; i++) { if (i) nvgLineTo(vg, w * i / 80.f, Y(i)); else nvgMoveTo(vg, 0.f, Y(i)); }
		nvgStrokeColor(vg, T.ink); nvgStrokeWidth(vg, 0.35f * u()); nvgLineJoin(vg, NVG_ROUND);
		nvgStroke(vg);
		nvgRestore(vg);
		mix::rule(vg, 0, h, w, h, T.rule);
		if (std::fabs(p) < 0.005f || !mix::setFont(vg, sfs::TYPE_NOTE)) return;
		std::string s = fc >= 1000.f ? string::f("%.1f kHz", fc / 1000.f) : string::f("%.0f Hz", fc);
		// under the line, on the side the filter leaves alone
		nvgTextAlign(vg, (p < 0.f ? NVG_ALIGN_LEFT : NVG_ALIGN_RIGHT) | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, T.inkSoft);
		nvgText(vg, p < 0.f ? 1.f * u() : w - 1.f * u(), h - 1.1f * u(), s.c_str(), NULL);
	}
	void drawCurve(NVGcontext* vg, float th, float sl, float in, float red) {
		const sfs::Theme& T = sfs::theme();
		float y0 = 17.78f * u(), s = box.size.y - y0;
		auto X = [&](float db) { return s * clamp(1.f + db / 48.f, 0.f, 1.f); };
		auto Y = [&](float db) { return y0 + s * clamp(-db / 48.f, 0.f, 1.f); };
		for (int i = 0; i <= 4; i++) {
			NVGcolor c = i == 0 || i == 4 ? T.rule : mix::pal().faint;
			mix::rule(vg, X(-12.f * (4 - i)), y0, X(-12.f * (4 - i)), y0 + s, i == 0 ? T.rule : mix::pal().faint);
			mix::rule(vg, 0, Y(-12.f * i), s, Y(-12.f * i), i == 4 ? c : mix::pal().faint);
		}
		nvgBeginPath(vg);
		for (int i = 0; i <= 48; i++) {
			float d = -48.f + i, o = d - Booth::curve(d, th, sl);
			if (i) nvgLineTo(vg, X(d), Y(o)); else nvgMoveTo(vg, X(d), Y(o));
		}
		nvgStrokeColor(vg, T.ink); nvgStrokeWidth(vg, 0.35f * u()); nvgLineJoin(vg, NVG_ROUND);
		nvgStroke(vg);
		if (in > -48.f) {
			in = std::min(in, 0.f);
			nvgBeginPath(vg);
			nvgCircle(vg, X(in), Y(in - Booth::curve(in, th, sl)), 0.9f * u());
			nvgFillColor(vg, sfs::SCREEN_HOT);
			nvgFill(vg);
		}
		// gain reduction, down from the top, to 24 dB
		float bx = s + 3.8f * u(), bw = 1.7f * u();
		nvgBeginPath(vg); nvgRect(vg, bx, y0, bw, s); nvgFillColor(vg, mix::pal().track); nvgFill(vg);
		nvgBeginPath(vg); nvgRect(vg, bx, y0, bw, s * clamp(red / 24.f, 0.f, 1.f)); nvgFillColor(vg, sfs::SCREEN_HOT); nvgFill(vg);
		for (int i = 0; i <= 4; i++) mix::rule(vg, bx + bw + 0.45f * u(), y0 + s * i / 4.f, bx + bw + 1.25f * u(), y0 + s * i / 4.f, T.rule);
		if (!mix::setFont(vg, 1.8f)) return;
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, T.inkSoft);
		for (int i = 0; i <= 4; i++) nvgText(vg, box.size.x, y0 + s * i / 4.f + 0.62f * u(), string::f("%d", 6 * i).c_str(), NULL);
	}
};

static const float FN_X1 = 7.62f, FN_X2 = 20.32f, FN_X3 = 33.02f;
static const float FN_KNOB_Y = 73.66f, FN_CV_Y = 86.36f, FN_TRIM_Y = 101.6f, FN_FOOT_Y = 120.65f;

struct BoothWidget : ModuleWidget {
	BoothWidget(Booth* module) {
		setModule(module);
		setPanel(sfs::themedPanel<mix::Panel>("booth"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title(2.54f, mix::TITLE_Y, "BOOTH");
		lbl->rogan(FN_X1, FN_KNOB_Y, "FILTER");
		lbl->zeroMark(FN_X1, FN_KNOB_Y, 5.315f);
		lbl->rogan(FN_X3, FN_KNOB_Y, "THRESH");
		lbl->add(FN_X2, FN_KNOB_Y - sfs::LABEL_GAP_ROGAN, "GAIN");
		lbl->link(FN_X1, FN_KNOB_Y, FN_X1, FN_CV_Y);
		lbl->link(FN_X3, FN_KNOB_Y, FN_X3, FN_CV_Y);
		lbl->divider(2.54f, 92.71f, 38.1f, 92.71f);
		lbl->trim(FN_X1, FN_TRIM_Y, "RATIO");
		lbl->trim(FN_X2, FN_TRIM_Y, "ATTACK");
		lbl->trim(FN_X3, FN_TRIM_Y, "RELEASE");
		lbl->divider(2.54f, 109.22f, 38.1f, 109.22f);
		lbl->jack(FN_X1, FN_FOOT_Y, "SIDE IN");
		lbl->jack(FN_X3, FN_FOOT_Y, "LIMIT");

		mix::LinkLine* to = new mix::LinkLine(module, "Main", true, true);
		to->box.pos = mm2px(Vec(2.54f, mix::NAME_Y));
		to->box.size = mm2px(Vec(35.56f, 4.445f));
		addChild(to);
		BoothDisplay* disp = new BoothDisplay();
		disp->module = module;
		disp->box.pos = mm2px(Vec(2.54f, 17.78f));
		disp->box.size = mm2px(Vec(35.56f, 43.18f));
		addChild(disp);

		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(FN_X1, FN_KNOB_Y)), module, Booth::FILTER_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(FN_X2, FN_KNOB_Y)), module, Booth::GAIN_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(FN_X3, FN_KNOB_Y)), module, Booth::THRESH_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(FN_X1, FN_CV_Y)), module, Booth::FILTER_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(FN_X3, FN_CV_Y)), module, Booth::THRESH_INPUT));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(FN_X1, FN_TRIM_Y)), module, Booth::RATIO_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(FN_X2, FN_TRIM_Y)), module, Booth::ATTACK_PARAM));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(FN_X3, FN_TRIM_Y)), module, Booth::RELEASE_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(FN_X1, FN_FOOT_Y)), module, Booth::SIDE_INPUT));
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<YellowLight>>>(
			mm2px(Vec(FN_X3, FN_FOOT_Y)), module, Booth::LIMIT_PARAM, Booth::LIMIT_LIGHT));
	}
	void step() override {
		if (Booth* m = getModule<Booth>()) {
			mix::uiStep(m, this, nullptr);
			if (!m->untouched()) m->follow = false;
		}
		ModuleWidget::step();
	}
	void appendContextMenu(Menu* menu) override {
		if (Booth* m = getModule<Booth>()) mix::appendDeskMenu(menu, m);
	}
};

Model* modelBooth = createModel<Booth, BoothWidget>("Booth");
