#include "plugin.hpp"
#include "panel-style.hpp"
#include "mix-link.hpp"
#include "mix-widgets.hpp"

// ─── Return: one send of a Desk, out to an effect and back ───────────────────
// SEND carries everything the Desk's Stems send on this letter, and what comes back
// at RETURN goes into the Desk's mix. A submix without a Return for a letter passes
// that send on to the Desk it goes to (src/mix-link.hpp).

struct Return : Module, mix::RetNode {
	enum ParamId { SEND_PARAM, LEVEL_PARAM, MUTE_PARAM, PARAMS_LEN };
	enum InputId { L_INPUT, R_INPUT, LEVEL_INPUT, INPUTS_LEN };
	enum OutputId { L_OUTPUT, R_OUTPUT, OUTPUTS_LEN };
	enum LightId { MUTE_LIGHT, LIGHTS_LEN };

	float sr = 0.f, kKnob = 0.f, kCv = 0.f, decay = 0.f, level = 1.f, cv = 1.f, open = 1.f;
	bool started = false;
	uint32_t seen = 0;
	const mix::DeskNode* desk = nullptr;     // audio thread

	Return() : mix::RetNode(this) {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configSwitch(SEND_PARAM, 0.f, (float)(mix::SENDS - 1), 0.f, "Send", {"A", "B", "C"});
		configParam<mix::GainQuantity>(LEVEL_PARAM, 0.f, std::sqrt(2.f), 1.f, "Return level");
		configSwitch(MUTE_PARAM, 0.f, 1.f, 0.f, "Mute (what comes back; the send goes on)", {"off", "on"});
		for (ParamQuantity* q : paramQuantities) q->randomizeEnabled = false;
		configInput(L_INPUT, "Return left (from the effect)");
		configInput(R_INPUT, "Return right (the left input if nothing is patched)");
		configInput(LEVEL_INPUT, "Return level CV (0 to 10 V, multiplies the fader)");
		configOutput(L_OUTPUT, "Send left (to the effect)");
		configOutput(R_OUTPUT, "Send right (to the effect)");
	}
	void onAdd(const AddEvent& e) override { letter = chosen(); mix::join(this, APP->engine); }
	void onRemove(const RemoveEvent& e) override { mix::leave(this); }
	int chosen() { return clamp((int)std::lround(params[SEND_PARAM].getValue()), 0, mix::SENDS - 1); }

	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sr) {
			sr = args.sampleRate;
			kKnob = 1.f - std::exp(-args.sampleTime / 0.005f);
			kCv = 1.f - std::exp(-args.sampleTime / 0.001f);
			decay = mix::meterDecay(args.sampleTime);
		}
		int want = chosen();
		if (runFade(args.sampleTime, want != letter)) {
			letter = want;
			if (net) net->changed();      // after the letter, or a Desk could read the old one and keep it
		}
		if (net) {
			uint32_t v = net->version.load(std::memory_order_acquire);
			if (v != seen) { seen = v; desk = net->deskOf(this, false); }
		}
		else desk = nullptr;

		mix::slew(level, params[LEVEL_PARAM].getValue(), started ? kKnob : 1.f);
		mix::slew(cv, mix::levelCv(inputs[LEVEL_INPUT]), started ? kCv : 1.f);
		muted = params[MUTE_PARAM].getValue() > 0.5f;
		mix::slew(open, muted ? 0.f : 1.f, started ? kKnob : 1.f);
		started = true;
		if (args.frame % 256 == 0) lights[MUTE_LIGHT].setBrightness(muted ? 1.f : 0.f);

		const mix::DeskMsg* m = desk ? desk->out.read(args.frame) : nullptr;
		int s = letter;
		outputs[L_OUTPUT].setVoltage(m ? m->send[s][0] * fade : 0.f);
		outputs[R_OUTPUT].setVoltage(m ? m->send[s][1] * fade : 0.f);

		float l = inputs[L_INPUT].getVoltageSum(), r = inputs[R_INPUT].isConnected() ? inputs[R_INPUT].getVoltageSum() : l;
		float g = level * level * cv * open * fade;
		mix::RetMsg& b = out.write(args.frame);
		b.main[0] = l * g; b.main[1] = r * g;
		meter(b.main[0], b.main[1], decay);
	}

	json_t* dataToJson() override { json_t* j = json_object(); linkToJson(j); return j; }
	void dataFromJson(json_t* j) override { linkFromJson(j); }
};

// A, B and C down the left, each level with that send's knob on a Stem beside it.
struct SendPick : ParamWidget {
	int at() { ParamQuantity* q = getParamQuantity(); return q ? (int)std::lround(q->getValue()) : 0; }
	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		const sfs::Theme& T = sfs::theme();
		float h = box.size.y / 3.f, x = 0.5f * box.size.x;
		bool ok = mix::setFont(vg, sfs::TYPE_LABEL, true);
		nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BASELINE);
		for (int i = 0; i < 3; i++) {
			bool on = i == at();
			float y = (i + 0.5f) * h;
			nvgBeginPath(vg);
			nvgCircle(vg, x, y, mm2px(2.6f));
			if (on) { nvgFillColor(vg, T.ink); nvgFill(vg); }
			else { nvgStrokeColor(vg, T.rule); nvgStrokeWidth(vg, mm2px(0.25f)); nvgStroke(vg); }
			if (!ok) continue;
			nvgFillColor(vg, on ? T.panel : T.inkSoft);
			const char t[2] = {(char)('A' + i), 0};
			nvgText(vg, x, y + mm2px(0.83f), t, NULL);
		}
	}
	void onButton(const ButtonEvent& e) override {
		ParamQuantity* q = getParamQuantity();
		if (q && e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_LEFT && (e.mods & RACK_MOD_MASK) == 0) {
			int i = clamp((int)(e.pos.y / box.size.y * 3.f), 0, 2), old = at();
			if (i != old) {
				q->setValue(i);
				history::ParamChange* h = new history::ParamChange;
				h->name = "choose send"; h->moduleId = module->id; h->paramId = paramId;
				h->oldValue = old; h->newValue = i;
				APP->history->push(h);
			}
			e.consume(this);
			return;
		}
		ParamWidget::onButton(e);
	}
};

// The rows are a Stem's, so the two line up side by side.
static const float RT_X1 = 5.08f, RT_X2 = 15.24f;
static const float RT_MUTE_Y = 36.83f, RT_RET_Y = 62.23f, RT_SEND_Y = 120.65f;

struct ReturnWidget : ModuleWidget {
	PortWidget* inL;
	ReturnWidget(Return* module) {
		setModule(module);
		setPanel(sfs::themedPanel<mix::Panel>("return"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		mix::narrowHead(this, lbl, module, "RETURN", "Hall");
		lbl->trim(RT_X2, RT_MUTE_Y, "MUTE");
		lbl->jack(RT_X1, RT_RET_Y, "RTN L");
		lbl->jack(RT_X2, RT_RET_Y, "RTN R");
		mix::levelBlock(this, lbl, module, RT_X1, RT_X2);
		lbl->link(RT_X1, mix::CV_Y, RT_X2, mix::CV_Y);
		lbl->jackOnPlate(RT_X1, RT_SEND_Y, "SND L");
		lbl->jackOnPlate(RT_X2, RT_SEND_Y, "SND R");

		SendPick* pick = createParam<SendPick>(mm2px(Vec(1.27f, 19.685f)), module, Return::SEND_PARAM);
		pick->box.size = mm2px(Vec(7.62f, 34.29f));
		addParam(pick);
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<RedLight>>>(
			mm2px(Vec(RT_X2, RT_MUTE_Y)), module, Return::MUTE_PARAM, Return::MUTE_LIGHT));
		inL = createInputCentered<sfs::Jack>(mm2px(Vec(RT_X1, RT_RET_Y)), module, Return::L_INPUT);
		addInput(inL);
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(RT_X2, RT_RET_Y)), module, Return::R_INPUT));
		addParam(createParamCentered<mix::Fader>(mm2px(Vec(RT_X1, mix::FADER_Y)), module, Return::LEVEL_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(RT_X2, mix::CV_Y)), module, Return::LEVEL_INPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(RT_X1, RT_SEND_Y)), module, Return::L_OUTPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(RT_X2, RT_SEND_Y)), module, Return::R_OUTPUT));
	}
	void step() override {
		if (Return* m = getModule<Return>()) {
			mix::uiStep(m, this, inL);
			for (Input& i : m->inputs) if (i.isConnected()) m->follow = false;
			for (Output& o : m->outputs) if (o.isConnected()) m->follow = false;
		}
		ModuleWidget::step();
	}
	void appendContextMenu(Menu* menu) override {
		if (Return* m = getModule<Return>()) mix::appendDeskMenu(menu, m);
	}
};

Model* modelReturn = createModel<Return, ReturnWidget>("Return");
