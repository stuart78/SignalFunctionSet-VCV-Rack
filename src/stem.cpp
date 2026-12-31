#include "plugin.hpp"
#include "panel-style.hpp"
#include "mix-link.hpp"
#include "mix-widgets.hpp"

// ─── Stem: a channel of a mixer, anywhere in the rack ────────────────────────
// Stereo in, pan, level, three sends, mute and solo. Its output goes to a Desk with no
// cable (src/mix-link.hpp). The sends follow LEVEL, or ignore it with PRE on;
// PAN, MUTE and SOLO apply to them either way.
//
// Dragging the right-hand edge opens more lanes, up to eight, each a whole strip with a
// name, a Desk and a SOLO of its own. A lane that is closed keeps its settings for when
// it is opened again; one with a cable in it cannot be closed.

static const int ST_MAX = 8;

struct Stem;
// "Send A" with the name of the Return it reaches, if it has one.
struct StemSendQ : mix::GainQuantity { std::string getLabel() override; };

// The audio of one lane.
struct StemStrip : mix::StemNode {
	float level = 1.f, cv = 1.f, pan = 0.f, open = 1.f, pre = 0.f, send[mix::SENDS] = {};
	float panAt = 9.f, gl = 1.f, gr = 1.f;
	bool stereoAt = false, started = false;
	uint32_t seen = 0;
	Param* param[8] = {};      // this lane's own
	Input* input[4] = {};
	Light* light[3] = {};
	StemStrip(Module* m) : mix::StemNode(m) {}
	void run(Stem& m, const Module::ProcessArgs& args);
};

struct Stem : Module, StemStrip {      // the first lane, and the others below
	enum ParamId { LEVEL_PARAM, PAN_PARAM, ENUMS(SEND_PARAM, mix::SENDS), PRE_PARAM, MUTE_PARAM, SOLO_PARAM, PARAMS_LEN };
	enum InputId { L_INPUT, R_INPUT, PAN_INPUT, LEVEL_INPUT, INPUTS_LEN };
	enum OutputId { OUTPUTS_LEN };
	enum LightId { PRE_LIGHT, MUTE_LIGHT, SOLO_LIGHT, LIGHTS_LEN };
	// The first lane has the numbers above; after them, each control has a run of seven for
	// the other lanes. A control added later goes after all of these (they are saved by number).
	static int at(int id, int lane, int len) { return lane ? len + id * (ST_MAX - 1) + lane - 1 : id; }
	static int par(int id, int lane) { return at(id, lane, PARAMS_LEN); }
	static int inp(int id, int lane) { return at(id, lane, INPUTS_LEN); }
	static int lit(int id, int lane) { return at(id, lane, LIGHTS_LEN); }

	std::unique_ptr<StemStrip> more[ST_MAX - 1];
	std::atomic<int> lanes{1};
	int running = 1;                // audio thread: the lanes that are on
	int opened = 1;                 // the most there have been, whose names are saved
	float sr = 0.f, kKnob = 0.f, kCv = 0.f, decay = 0.f;

	StemStrip* strip(int i) { return i ? more[i - 1].get() : this; }
	mix::Node* lastLane() override { return strip(lanes - 1); }

	Stem() : StemStrip(this) {
		config(PARAMS_LEN * ST_MAX, INPUTS_LEN * ST_MAX, OUTPUTS_LEN, LIGHTS_LEN * ST_MAX);
		for (int i = 0; i < ST_MAX; i++) {
			if (i) { more[i - 1].reset(new StemStrip(this)); more[i - 1]->on = false; }
			strip(i)->lane = i;
			strip(i)->soloParam = par(SOLO_PARAM, i);
			static_assert(PARAMS_LEN == 8 && INPUTS_LEN == 4 && LIGHTS_LEN == 3, "StemStrip's lists");
			for (int k = 0; k < PARAMS_LEN; k++) strip(i)->param[k] = &params[par(k, i)];
			for (int k = 0; k < INPUTS_LEN; k++) strip(i)->input[k] = &inputs[inp(k, i)];
			for (int k = 0; k < LIGHTS_LEN; k++) strip(i)->light[k] = &lights[lit(k, i)];
			std::string in = i ? string::f(", lane %d", i + 1) : "";
			configParam<mix::GainQuantity>(par(LEVEL_PARAM, i), 0.f, std::sqrt(2.f), 1.f, "Level" + in);
			configParam(par(PAN_PARAM, i), -1.f, 1.f, 0.f, "Pan" + in, "%", 0.f, 100.f);
			for (int s = 0; s < mix::SENDS; s++)
				configParam<StemSendQ>(par(SEND_PARAM + s, i), 0.f, 1.f, 0.f, string::f("Send %c", 'A' + s) + in);
			configSwitch(par(PRE_PARAM, i), 0.f, 1.f, 0.f, "Sends" + in, {"follow LEVEL (post-fader)", "ignore LEVEL (pre-fader)"});
			configSwitch(par(MUTE_PARAM, i), 0.f, 1.f, 0.f, "Mute" + in, {"off", "on"});
			configSwitch(par(SOLO_PARAM, i), 0.f, 1.f, 0.f, "Solo" + in, {"off", "on"});
			configInput(inp(L_INPUT, i), "Left" + in + " (a poly cable is summed)");
			configInput(inp(R_INPUT, i), "Right" + in + " (the left input if nothing is patched)");
			configInput(inp(PAN_INPUT, i), "Pan CV" + in + " (±5 V is the whole range)");
			configInput(inp(LEVEL_INPUT, i), "Level CV" + in + " (0 to 10 V, multiplies the fader)");
		}
		for (ParamQuantity* q : paramQuantities) q->randomizeEnabled = false;
	}
	void joinAll(const void* key) { for (int i = 0; i < ST_MAX; i++) mix::join(strip(i), key); }
	void leaveAll() { for (int i = 0; i < ST_MAX; i++) mix::leave(strip(i)); }
	void onAdd(const AddEvent& e) override { joinAll(APP->engine); }
	void onRemove(const RemoveEvent& e) override { leaveAll(); }
	void onBypass(const BypassEvent& e) override { for (int i = 0; i < ST_MAX; i++) mix::setSolo(strip(i), false); }

	// The fewest lanes it can have: up to the last one with a cable in it.
	int least() {
		for (int i = ST_MAX - 1; i > 0; i--)
			for (int k = 0; k < INPUTS_LEN; k++) if (inputs[inp(k, i)].isConnected()) return i + 1;
		return 1;
	}
	void setLanes(int n) { lanes = clamp(n, 1, ST_MAX); opened = std::max(opened, lanes.load()); }

	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sr) {
			sr = args.sampleRate;
			kKnob = 1.f - std::exp(-args.sampleTime / 0.005f);
			kCv = 1.f - std::exp(-args.sampleTime / 0.001f);
			decay = mix::meterDecay(args.sampleTime);
		}
		int n = lanes;
		if (n != running) {
			for (int i = 1; i < ST_MAX; i++) {
				StemStrip* s = strip(i);
				if (s->on == (i < n)) continue;
				s->on = i < n;
				s->started = false;
				s->peak[0] = s->peak[1] = 0.f;
				if (i >= n) mix::setSolo(s, false);
			}
			running = n;
			if (net) net->changed();
		}
		for (int i = 0; i < n; i++) strip(i)->run(*this, args);
	}

	json_t* dataToJson() override {
		json_t* j = json_object();
		linkToJson(j);
		if (opened > 1) {
			json_object_set_new(j, "lanes", json_integer(lanes));
			json_t* a = json_array();
			for (int i = 1; i < opened; i++) { json_t* o = json_object(); strip(i)->linkToJson(o); json_array_append_new(a, o); }
			json_object_set_new(j, "more", a);
		}
		return j;
	}
	void dataFromJson(json_t* j) override {
		linkFromJson(j);
		json_t* a = json_object_get(j, "more");
		opened = 1;
		for (int i = 1; i < ST_MAX && i <= (int)json_array_size(a); i++) { strip(i)->linkFromJson(json_array_get(a, i - 1)); opened = i + 1; }
		json_t* n = json_object_get(j, "lanes");
		setLanes(n ? (int)json_integer_value(n) : 1);
	}
};

void StemStrip::run(Stem& m, const Module::ProcessArgs& args) {
	runFade(args.sampleTime);
	muted = param[Stem::MUTE_PARAM]->getValue() > 0.5f;
	mix::setSolo(this, param[Stem::SOLO_PARAM]->getValue() > 0.5f);
	if (net) {
		uint32_t v = net->version.load(std::memory_order_acquire);
		if (v != seen) { seen = v; silenced = !net->heard(this, false); }
	}
	if (args.frame % 256 == 0) {
		light[Stem::MUTE_LIGHT]->setBrightness(muted ? 1.f : 0.f);
		light[Stem::SOLO_LIGHT]->setBrightness(solo ? 1.f : 0.f);
		light[Stem::PRE_LIGHT]->setBrightness(param[Stem::PRE_PARAM]->getValue());
	}
	float k = started ? m.kKnob : 1.f;      // a new or loaded Stem starts where its knobs are
	mix::slew(level, param[Stem::LEVEL_PARAM]->getValue(), k);
	mix::slew(cv, mix::levelCv(*input[Stem::LEVEL_INPUT]), started ? m.kCv : 1.f);
	mix::slew(open, muted || silenced ? 0.f : 1.f, k);
	mix::slew(pre, param[Stem::PRE_PARAM]->getValue(), k);
	mix::slew(pan, clamp(param[Stem::PAN_PARAM]->getValue() + input[Stem::PAN_INPUT]->getVoltage() * 0.2f, -1.f, 1.f), k);
	for (int s = 0; s < mix::SENDS; s++) mix::slew(send[s], param[Stem::SEND_PARAM + s]->getValue(), k);
	started = true;

	bool stereo = input[Stem::R_INPUT]->isConnected();
	if (pan != panAt || stereo != stereoAt) {
		panAt = pan; stereoAt = stereo;
		if (stereo) {      // balance: the side it moves away from goes down
			gl = pan > 0.f ? std::cos(pan * (float)M_PI_2) : 1.f;
			gr = pan < 0.f ? std::cos(pan * (float)M_PI_2) : 1.f;
			if (gl < 1e-6f) gl = 0.f;
			if (gr < 1e-6f) gr = 0.f;
		}
		else {             // equal power, unity in the middle
			float a = (pan + 1.f) * (float)M_PI_4;
			gl = pan >= 1.f ? 0.f : (float)M_SQRT2 * std::cos(a);
			gr = pan <= -1.f ? 0.f : (float)M_SQRT2 * std::sin(a);
		}
	}
	float l = input[Stem::L_INPUT]->getVoltageSum(), r = stereo ? input[Stem::R_INPUT]->getVoltageSum() : l;
	float g = open * fade;
	l *= gl * g; r *= gr * g;
	float f = level * level * cv;
	mix::StemMsg& o = out.write(args.frame);
	o.main[0] = l * f; o.main[1] = r * f;
	for (int s = 0; s < mix::SENDS; s++) {
		float q = send[s] * send[s], post = q * (1.f - pre) * f, before = q * pre;
		o.post[s][0] = l * post; o.post[s][1] = r * post;
		o.pre[s][0] = l * before; o.pre[s][1] = r * before;
	}
	meter(o.main[0], o.main[1], m.decay);
}

std::string StemSendQ::getLabel() {
	Stem* m = dynamic_cast<Stem*>(module);
	int k = paramId - Stem::PARAMS_LEN, lane = k < 0 ? 0 : k % (ST_MAX - 1) + 1;
	int s = (k < 0 ? paramId : k / (ST_MAX - 1)) - Stem::SEND_PARAM;
	std::string t = name;
	if (!m || !m->net) return t;
	mix::RetNode* r = m->net->returnFrom(m->net->deskOf(m->strip(lane), true), s, true);
	return r ? t + ", to " + mix::shownName(r) : t + " (no Return for it yet)";
}

// Sends on the left, buttons on the right, then PAN, then the fader with its meter.
static const float ST_X1 = 5.08f, ST_X2 = 15.24f;
static const float ST_ROW1 = 25.4f, ST_ROW2 = 36.83f, ST_ROW3 = 48.26f, ST_PAN_Y = 62.23f, ST_IN_Y = 120.65f;

struct StemWidget;
// The right-hand edge: dragged to open and close lanes.
struct StemEdge : OpaqueWidget {
	StemWidget* mw = nullptr;
	bool over = false, held = false;
	float from = 0.f;
	int start = 1, opened = 1;
	json_t* oldJ = nullptr;
	std::vector<std::pair<ModuleWidget*, Vec>> stood;       // where everything was when the drag began
	~StemEdge() { if (oldJ) json_decref(oldJ); }
	void onEnter(const EnterEvent& e) override { over = true; }
	void onLeave(const LeaveEvent& e) override { over = false; }
	void onButton(const ButtonEvent& e) override { if (e.button == GLFW_MOUSE_BUTTON_LEFT) OpaqueWidget::onButton(e); }
	void onDragStart(const DragStartEvent& e) override;
	void onDragMove(const DragMoveEvent& e) override;
	void onDragEnd(const DragEndEvent& e) override;
	void draw(const DrawArgs& args) override {
		bool hot = held || (over && !settings::lockModules);
		for (float x : {0.45f, 0.75f})
			mix::rule(args.vg, box.size.x * x, mm2px(82.55f), box.size.x * x, mm2px(88.9f), hot ? sfs::SCREEN_HOT : sfs::theme().inkSoft, hot ? 0.3f : sfs::RULE_W);
	}
};

struct StemWidget : ModuleWidget {
	StemEdge* edge;
	sfs::PanelLabels* title;
	struct LaneW { std::vector<Widget*> all; PortWidget* inL; };
	std::vector<LaneW> lane;
	int shown = 1;

	StemWidget(Stem* module) {
		setModule(module);
		setPanel(sfs::themedPanel<mix::Panel>("stem"));
		edge = new StemEdge;         // under the jacks, which reach into it
		edge->mw = this;
		edge->box.size = Vec(mm2px(1.9f), box.size.y);
		addChild(edge);
		title = new sfs::PanelLabels();
		title->box.size = box.size;
		title->add(10.16f, mix::TITLE_Y, "STEM", sfs::PanelLabels::TITLE);
		addChild(title);
		addLane(0);
		show(module ? module->lanes.load() : 1);
	}
	static float laneW() { return 4 * RACK_GRID_WIDTH; }

	void addLane(int i) {
		size_t had = children.size();
		Stem* module = getModule<Stem>();
		mix::Node* n = module ? module->strip(i) : nullptr;
		const float x0 = 20.32f * i;
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.pos.x = mm2px(x0);
		lbl->box.size = Vec(laneW(), box.size.y);
		addChild(lbl);
		mix::narrowHead(this, lbl, n, nullptr, "Kick", x0);
		lbl->trim(ST_X1, ST_ROW1, "A");
		lbl->trim(ST_X1, ST_ROW2, "B");
		lbl->trim(ST_X1, ST_ROW3, "C");
		lbl->trim(ST_X2, ST_ROW1, "PRE");
		lbl->trim(ST_X2, ST_ROW2, "MUTE");
		lbl->trim(ST_X2, ST_ROW3, "SOLO");
		lbl->trim(ST_X1, ST_PAN_Y, "PAN");
		lbl->zeroMark(ST_X1, ST_PAN_Y, 3.02f);
		lbl->link(ST_X1, ST_PAN_Y, ST_X2, ST_PAN_Y);
		mix::levelBlock(this, lbl, n, ST_X1, ST_X2, x0);
		lbl->link(ST_X1, mix::CV_Y, ST_X2, mix::CV_Y);
		lbl->jack(ST_X1, ST_IN_Y, "IN L");
		lbl->jack(ST_X2, ST_IN_Y, "IN R");

		addParam(createParamCentered<Trimpot>(mm2px(Vec(x0 + ST_X1, ST_ROW1)), module, Stem::par(Stem::SEND_PARAM + 0, i)));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(x0 + ST_X1, ST_ROW2)), module, Stem::par(Stem::SEND_PARAM + 1, i)));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(x0 + ST_X1, ST_ROW3)), module, Stem::par(Stem::SEND_PARAM + 2, i)));
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<GreenLight>>>(
			mm2px(Vec(x0 + ST_X2, ST_ROW1)), module, Stem::par(Stem::PRE_PARAM, i), Stem::lit(Stem::PRE_LIGHT, i)));
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<RedLight>>>(
			mm2px(Vec(x0 + ST_X2, ST_ROW2)), module, Stem::par(Stem::MUTE_PARAM, i), Stem::lit(Stem::MUTE_LIGHT, i)));
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<YellowLight>>>(
			mm2px(Vec(x0 + ST_X2, ST_ROW3)), module, Stem::par(Stem::SOLO_PARAM, i), Stem::lit(Stem::SOLO_LIGHT, i)));
		addParam(createParamCentered<Trimpot>(mm2px(Vec(x0 + ST_X1, ST_PAN_Y)), module, Stem::par(Stem::PAN_PARAM, i)));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(x0 + ST_X2, ST_PAN_Y)), module, Stem::inp(Stem::PAN_INPUT, i)));
		addParam(createParamCentered<mix::Fader>(mm2px(Vec(x0 + ST_X1, mix::FADER_Y)), module, Stem::par(Stem::LEVEL_PARAM, i)));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(x0 + ST_X2, mix::CV_Y)), module, Stem::inp(Stem::LEVEL_INPUT, i)));
		PortWidget* inL = createInputCentered<sfs::Jack>(mm2px(Vec(x0 + ST_X1, ST_IN_Y)), module, Stem::inp(Stem::L_INPUT, i));
		addInput(inL);
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(x0 + ST_X2, ST_IN_Y)), module, Stem::inp(Stem::R_INPUT, i)));
		lane.push_back({std::vector<Widget*>(std::next(children.begin(), had), children.end()), inL});
	}
	// Only what is on this panel. What stands beside it is moved by relane().
	void show(int n) {
		while ((int)lane.size() < n) addLane(lane.size());
		for (int i = 0; i < (int)lane.size(); i++) for (Widget* c : lane[i].all) c->visible = i < n;
		shown = n;
		box.size.x = n * laneW();
		edge->box.pos.x = box.size.x - edge->box.size.x;
		title->box.pos.x = 0.5f * (box.size.x - title->box.size.x);
		static_cast<mix::Panel*>(getPanel())->widen(n);
	}
	static std::vector<std::pair<ModuleWidget*, Vec>> positions() {
		std::vector<std::pair<ModuleWidget*, Vec>> v;
		for (ModuleWidget* w : APP->scene->rack->getModules()) v.push_back({w, w->box.pos});
		return v;
	}
	// From `was` lanes and where the modules stood then, to n. Wider, it pushes what is to
	// its right along; narrower, the modules that touch it there come back with its edge.
	void relane(int n, int was, const std::vector<std::pair<ModuleWidget*, Vec>>& stood) {
		Stem* m = getModule<Stem>();
		n = clamp(n, m->least(), ST_MAX);
		if (n == m->lanes) return;
		m->setLanes(n);
		for (const std::pair<ModuleWidget*, Vec>& s : stood) s.first->box.pos = s.second;
		if (n < was) {
			std::vector<ModuleWidget*> run;
			for (float x = box.pos.x + was * laneW();;) {
				ModuleWidget* next = nullptr;
				for (const std::pair<ModuleWidget*, Vec>& s : stood)
					if (s.second.y == box.pos.y && std::fabs(s.second.x - x) < 1.f) next = s.first;
				if (!next) break;
				run.push_back(next);
				x += next->box.size.x;
			}
			for (ModuleWidget* w : run) w->box.pos.x -= (was - n) * laneW();
		}
		show(n);
		APP->scene->rack->setModulePosForce(this, box.pos);
	}
	// One undo step for the lanes and everything that moved.
	static void done(Module* m, json_t* oldJ) {
		json_t* newJ = APP->engine->moduleToJson(m);
		history::ComplexAction* moves = APP->scene->rack->getModuleDragAction();
		if (json_equal(oldJ, newJ)) { json_decref(oldJ); json_decref(newJ); delete moves; return; }
		history::ModuleChange* c = new history::ModuleChange;
		c->moduleId = m->id; c->oldModuleJ = oldJ; c->newModuleJ = newJ;
		history::ComplexAction* h = new history::ComplexAction;
		h->name = "Stem lanes";
		h->push(c);
		h->push(moves);
		APP->history->push(h);
	}
	void setLanes(int n) {
		Stem* m = getModule<Stem>();
		json_t* j = mix::before(m);
		APP->scene->rack->updateModuleOldPositions();
		relane(n, m->lanes, positions());
		done(m, j);
	}

	void step() override {
		if (Stem* m = getModule<Stem>()) {
			if (m->lanes < m->least()) m->setLanes(m->least());      // a preset with fewer
			if (m->lanes != shown) {                                 // that, or an undo
				show(m->lanes);
				if (parent) APP->scene->rack->setModulePosForce(this, box.pos);
			}
			for (int i = 0; i < shown; i++) {
				StemStrip* s = m->strip(i);
				mix::uiStep(s, this, lane[i].inL, i * laneW(), i ? m->strip(i - 1) : nullptr);
				// where it goes is its own once something is patched into it
				if (m->inputs[Stem::inp(Stem::L_INPUT, i)].isConnected() || m->inputs[Stem::inp(Stem::R_INPUT, i)].isConnected()) s->follow = false;
			}
		}
		ModuleWidget::step();
	}
	void appendContextMenu(Menu* menu) override {
		Stem* m = getModule<Stem>();
		if (!m) return;
		if (m->lanes == 1) mix::appendDeskMenu(menu, m);
		else {
			menu->addChild(new MenuSeparator);
			menu->addChild(createSubmenuItem("Every lane goes to", "", [=](Menu* c) {
				std::vector<mix::Node*> with;
				for (int i = 1; i < m->lanes; i++) with.push_back(m->strip(i));
				mix::deskItems(c, m, with);
			}));
		}
		menu->addChild(createSubmenuItem("Lanes", string::f("%d", m->lanes.load()), [=](Menu* c) {
			for (int n = 1; n <= ST_MAX; n++)
				c->addChild(createCheckMenuItem(string::f("%d", n), n < m->least() ? "cables in the way" : "",
					[=]() { return m->lanes == n; }, [=]() { setLanes(n); }, n < m->least() || settings::lockModules));
		}));
		menu->addChild(createMenuLabel("Drag the right-hand edge to open and close lanes"));
	}
};

void StemEdge::onDragStart(const DragStartEvent& e) {
	Stem* m = mw->getModule<Stem>();
	if (!m || e.button != GLFW_MOUSE_BUTTON_LEFT || settings::lockModules) return;
	held = true;
	from = APP->scene->rack->getMousePos().x;
	start = m->lanes;
	opened = m->opened;
	if (oldJ) json_decref(oldJ);
	oldJ = mix::before(m);
	APP->scene->rack->updateModuleOldPositions();
	stood = StemWidget::positions();
}
void StemEdge::onDragMove(const DragMoveEvent& e) {
	if (!held) return;
	float dx = APP->scene->rack->getMousePos().x - from;
	mw->relane((int)std::round(start + dx / StemWidget::laneW()), start, stood);
	Stem* m = mw->getModule<Stem>();
	m->opened = std::max(opened, m->lanes.load());      // not the lanes only passed over on the way
}
void StemEdge::onDragEnd(const DragEndEvent& e) {
	if (!held) return;
	held = false;
	stood.clear();
	json_t* j = oldJ;
	oldJ = nullptr;
	StemWidget::done(mw->module, j);
}

Model* modelStem = createModel<Stem, StemWidget>("Stem");
