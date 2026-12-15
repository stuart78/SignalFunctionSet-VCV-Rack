#include "plugin.hpp"
#include "panel-style.hpp"
#include "incquencer-messages.hpp"

// ─── Incquencer Out: a row of jacks per channel ──────────────────────────────
// Sits to the RIGHT of an Incquencer. Eight rows, one a channel, by the five
// things Incquencer sends for each. Everything is 0 V when there is no
// Incquencer beside it.

struct IncquencerOut : Module {
	enum ParamId { PARAMS_LEN };
	enum InputId { INPUTS_LEN };
	enum OutputId { ENUMS(OUT_OUTPUT, IQO_NCOL * IQO_NCH), OUTPUTS_LEN };   // col * IQO_NCH + channel
	enum LightId { LIGHTS_LEN };

	IncquencerOut() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		static const char* const N[IQO_NCOL] = {"pitch (1V/oct)", "gate", "velocity (0-10V)",
			"position (0V on the first sequence, 10V on the last)", "move (a trigger when it changes sequence)"};
		for (int c = 0; c < IQO_NCOL; c++)
			for (int p = 0; p < IQO_NCH; p++)
				configOutput(OUT_OUTPUT + c * IQO_NCH + p, string::f("Channel %d %s", p + 1, N[c]));
	}

	void process(const ProcessArgs& args) override {
		const IncquencerMessage* m = nullptr;
		if (leftExpander.module && leftExpander.module->model == modelIncquencer)
			m = (const IncquencerMessage*)leftExpander.module->rightExpander.consumerMessage;
		for (int c = 0; c < IQO_NCOL; c++)
			for (int p = 0; p < IQO_NCH; p++)
				outputs[OUT_OUTPUT + c * IQO_NCH + p].setVoltage(m ? m->v[c][p] : 0.f);
	}
};

static const float IQO_X[IQO_NCOL] = {15.24f, 25.4f, 35.56f, 45.72f, 55.88f};
static const float IQO_Y[IQO_NCH] = {22.86f, 36.83f, 50.8f, 64.77f, 78.74f, 92.71f, 106.68f, 120.65f};

struct IncquencerOutWidget : ModuleWidget {
	IncquencerOutWidget(IncquencerOut* module) {
		setModule(module);
		setPanel(sfs::themedPanel("incquencerout"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("INCQUENCER OUT");
		static const char* const N[IQO_NCOL] = {"V/OCT", "GATE", "VEL", "POS", "MOVE"};
		for (int c = 0; c < IQO_NCOL; c++) lbl->jackOnPlate(IQO_X[c], IQO_Y[0], N[c]);
		for (int p = 0; p < IQO_NCH; p++) lbl->add(6.35f, IQO_Y[p] + 0.83f, string::f("%d", p + 1));
		// a line a column, because tools/panel_reticules.py reads one loop at a time
		for (int p = 0; p < IQO_NCH; p++) {
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQO_X[0], IQO_Y[p])), module, IncquencerOut::OUT_OUTPUT + IQO_VOCT * IQO_NCH + p));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQO_X[1], IQO_Y[p])), module, IncquencerOut::OUT_OUTPUT + IQO_GATE * IQO_NCH + p));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQO_X[2], IQO_Y[p])), module, IncquencerOut::OUT_OUTPUT + IQO_VEL * IQO_NCH + p));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQO_X[3], IQO_Y[p])), module, IncquencerOut::OUT_OUTPUT + IQO_POS * IQO_NCH + p));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQO_X[4], IQO_Y[p])), module, IncquencerOut::OUT_OUTPUT + IQO_MOVE * IQO_NCH + p));
		}
	}
};

Model* modelIncquencerOut = createModel<IncquencerOut, IncquencerOutWidget>("IncquencerOut");
