#include "plugin.hpp"
#include "panel-style.hpp"
#include "mix-link.hpp"
#include "mix-widgets.hpp"
#include "wav-recorder.hpp"
#include "peak-limiter.hpp"
#include <osdialog.h>
#include <patch.hpp>
#include <tuple>

// ─── Desk: the sum of its Stems, and a recorder ──────────────────────────────
// Everything linked to a Desk is added up here: Stems, Returns, and other Desks
// that go to it. A Booth works on the sum, then LEVEL and MUTE, then the outputs
// and the recorder. A Desk that goes to another one is a submix: LEVEL and MUTE also
// apply to what its Stems send to that Desk's Returns, except for sends taken before
// the Stem's level, which only MUTE stops.
//
// REC asks for nothing. Files go to <Rack user folder>/SignalFunctionSet/recordings,
// or the folder chosen in the menu, named after the patch, the Desk and the time.

struct DeskFiles {        // one setting for every Desk in every patch
	std::string dir;       // empty = the usual folder
	int bits = 24;
	static std::string usual() { return asset::user("SignalFunctionSet/recordings"); }
	static std::string file() { return asset::user("SignalFunctionSet/desk.json"); }
	std::string folder() const { return dir.empty() ? usual() : dir; }
	static DeskFiles& get() {
		static DeskFiles d;
		static bool loaded = false;
		if (!loaded) { loaded = true; d.load(); }
		return d;
	}
	void load() {
		std::FILE* f = std::fopen(file().c_str(), "rb");
		if (!f) return;
		json_error_t err;
		json_t* j = json_loadf(f, 0, &err);
		std::fclose(f);
		if (!j) return;
		if (json_t* d = json_object_get(j, "folder")) if (json_is_string(d)) dir = json_string_value(d);
		if (json_t* b = json_object_get(j, "bits")) bits = (int)json_integer_value(b);
		if (bits != 16 && bits != 32) bits = 24;
		json_decref(j);
	}
	void save() const {
		system::createDirectories(asset::user("SignalFunctionSet"));
		json_t* j = json_object();
		json_object_set_new(j, "folder", json_string(dir.c_str()));
		json_object_set_new(j, "bits", json_integer(bits));
		if (std::FILE* f = std::fopen(file().c_str(), "wb")) { json_dumpf(j, f, JSON_INDENT(2)); std::fclose(f); }
		json_decref(j);
	}
};

struct Desk : Module, mix::DeskNode {
	enum ParamId { LEVEL_PARAM, MUTE_PARAM, REC_PARAM, SOLO_PARAM, PARAMS_LEN };
	enum InputId { LEVEL_INPUT, REC_INPUT, INPUTS_LEN };
	enum OutputId { L_OUTPUT, R_OUTPUT, OUTPUTS_LEN };
	enum LightId { MUTE_LIGHT, REC_LIGHT, SOLO_LIGHT, LIGHTS_LEN };

	float sr = 0.f, kKnob = 0.f, kCv = 0.f, decay = 0.f, level = 1.f, cv = 1.f, open = 1.f;
	bool started = false, clipped = false;
	// what is linked here, worked out again when the Net changes
	uint32_t seen = 0;
	const mix::FinNode* fin = nullptr;
	bool own[mix::SENDS] = {}, goes = false, soloLit = false;

	sfs::PeakLimiter lim;
	float limMix = 0.f;
	int limWarm = 0;

	sfs::WavRecorder rec;
	std::atomic<bool> recording{false};
	dsp::BooleanTrigger recButton{};
	dsp::SchmittTrigger recGate{};

	Desk() : mix::DeskNode(this) {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam<mix::GainQuantity>(LEVEL_PARAM, 0.f, std::sqrt(2.f), 1.f, "Level");
		configSwitch(MUTE_PARAM, 0.f, 1.f, 0.f, "Mute", {"off", "on"});
		configSwitch(SOLO_PARAM, 0.f, 1.f, 0.f, "Solo (a submix); on the main Desk it is lit while anything is soloed, and clears it", {"off", "on"});
		soloParam = SOLO_PARAM;
		configButton(REC_PARAM, "Record to a file");
		for (ParamQuantity* q : paramQuantities) q->randomizeEnabled = false;
		configInput(LEVEL_INPUT, "Level CV (0 to 10 V, multiplies the fader)");
		configInput(REC_INPUT, "Record gate (records while it is high)");
		configOutput(L_OUTPUT, "Left");
		configOutput(R_OUTPUT, "Right");
	}
	void onAdd(const AddEvent& e) override {
		mix::join(this, APP->engine);
		setNames();
		rec.run();
	}
	void onBypass(const BypassEvent& e) override { mix::setSolo(this, false); }
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		soloLocal = false;
		if (net) net->changed();
	}
	void onRemove(const RemoveEvent& e) override {
		rec.stop();          // the destructor writes what is left and closes the file
		recording = false;
		mix::leave(this);
	}

	// UI thread: what the next recording is called and where it goes.
	void setNames() {
		std::string patch = APP->patch ? system::getStem(APP->patch->path) : "";
		std::string b = sfs::WavRecorder::clean(patch);
		if (b.empty()) b = "Untitled";
		std::string d = net ? sfs::WavRecorder::clean(mix::shownName(this)) : "";
		if (!d.empty() && !(net->desks.size() == 1 && name.empty())) b += " - " + d;
		std::lock_guard<std::mutex> lock(rec.mu);
		rec.base = b;
		rec.dir = DeskFiles::get().folder();
		rec.bits = DeskFiles::get().bits;
	}

	void relink() {
		stems.clear(); kids.clear(); rets.clear();
		for (const mix::StemNode* s : net->stems) if (s->on && net->deskOf(s, false) == this) stems.push_back(s);
		for (const mix::DeskNode* d : net->desks) if (net->parentOf(d, false) == this) kids.push_back(d);
		for (const mix::RetNode* r : net->rets) if (net->deskOf(r, false) == this) rets.push_back(r);
		fin = net->boothOf(this, false);
		goes = net->parentOf(this, false) != nullptr;
		soloLit = goes ? solo.load() : net->anySolo(this, false);
		for (int s = 0; s < mix::SENDS; s++) own[s] = net->returnOf(this, s, false) != nullptr;
	}

	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sr) {
			sr = args.sampleRate;
			kKnob = 1.f - std::exp(-args.sampleTime / 0.005f);
			kCv = 1.f - std::exp(-args.sampleTime / 0.001f);
			decay = mix::meterDecay(args.sampleTime);
			lim.setSampleRate(sr);
			if (rec.on) { rec.stop(); rec.start(sr); }       // one rate to a file
		}
		runFade(args.sampleTime);
		mix::setSolo(this, params[SOLO_PARAM].getValue() > 0.5f);
		if (net) {
			uint32_t v = net->version.load(std::memory_order_acquire);
			if (v != seen) { seen = v; relink(); }
		}
		muted = params[MUTE_PARAM].getValue() > 0.5f;
		mix::slew(level, params[LEVEL_PARAM].getValue(), started ? kKnob : 1.f);
		mix::slew(cv, mix::levelCv(inputs[LEVEL_INPUT]), started ? kCv : 1.f);
		mix::slew(open, muted ? 0.f : 1.f, started ? kKnob : 1.f);
		started = true;

		float sum[2] = {}, post[mix::SENDS][2] = {}, pre[mix::SENDS][2] = {};
		auto add = [&](const float* main, const float (*po)[2], const float (*pr)[2]) {
			for (int c = 0; c < 2; c++) {
				sum[c] += main[c];
				for (int s = 0; s < mix::SENDS; s++) { post[s][c] += po[s][c]; pre[s][c] += pr[s][c]; }
			}
		};
		for (const mix::StemNode* s : stems) if (const mix::StemMsg* m = s->out.read(args.frame)) add(m->main, m->post, m->pre);
		for (const mix::DeskNode* d : kids) if (const mix::DeskMsg* m = d->out.read(args.frame)) add(m->main, m->post, m->pre);
		for (const mix::RetNode* r : rets) if (const mix::RetMsg* m = r->out.read(args.frame)) { sum[0] += m->main[0]; sum[1] += m->main[1]; }

		const mix::FinMsg* fm = fin ? fin->out.read(args.frame) : nullptr;
		float g = level * level * cv * open;
		float l = (fm ? fm->main[0] : sum[0]) * g, r = (fm ? fm->main[1] : sum[1]) * g;
		limit(l, r, fm && fm->limit, args.sampleTime);

		outputs[L_OUTPUT].setVoltage(l);
		outputs[R_OUTPUT].setVoltage(r);
		meter(l, r, decay);
		if (std::max(std::fabs(l), std::fabs(r)) >= 10.f) clipped = true;

		mix::DeskMsg& m = out.write(args.frame);
		float up = goes ? fade : 0.f;
		for (int c = 0; c < 2; c++) {
			m.mix[c] = sum[c];
			m.main[c] = (c ? r : l) * up;
			for (int s = 0; s < mix::SENDS; s++) {
				m.send[s][c] = post[s][c] + pre[s][c];
				m.post[s][c] = own[s] ? 0.f : post[s][c] * g * up;
				m.pre[s][c] = own[s] ? 0.f : pre[s][c] * open * up;
			}
		}

		if (recButton.process(params[REC_PARAM].getValue() > 0.5f)) { if (rec.on) rec.stop(); else rec.start(sr); }
		bool was = recGate.isHigh();
		recGate.process(inputs[REC_INPUT].getVoltage(), 0.1f, 1.f);
		if (recGate.isHigh() != was) { if (was) rec.stop(); else rec.start(sr); }
		rec.push(l, r);

		if (args.frame % 256 == 0) {
			recording = rec.on;
			lights[MUTE_LIGHT].setBrightness(muted ? 1.f : 0.f);
			lights[SOLO_LIGHT].setBrightness(soloLit ? 1.f : 0.f);
			lights[REC_LIGHT].setBrightness(rec.on ? 1.f : 0.f);
		}
	}

	// Booth's LIMIT, after LEVEL so that nothing past it goes over 9.9 V. The limiter
	// is 64 samples late: it is filled first, then faded in.
	void limit(float& l, float& r, bool want, float dt) {
		if (!want && limMix <= 0.f) { limWarm = 0; return; }
		const float S = sfs::PeakLimiter::CEIL / 9.9f;
		float a = l * S, b = r * S;
		lim.run(a, b);
		if (limWarm < 80) limWarm++;
		else limMix = clamp(limMix + (want ? dt : -dt) / 0.005f, 0.f, 1.f);
		l += (a / S - l) * limMix;
		r += (b / S - r) * limMix;
	}

	json_t* dataToJson() override {
		json_t* j = json_object();
		linkToJson(j);
		json_object_set_new(j, "uid", json_integer((json_int_t)uid));
		json_object_set_new(j, "colour", json_integer(colour));
		if (soloLocal) json_object_set_new(j, "soloLocal", json_true());
		return j;
	}
	void dataFromJson(json_t* j) override {
		linkFromJson(j);
		// its own number never changes once it is in the patch: a preset brings another Desk's
		if (!net) if (json_t* u = json_object_get(j, "uid")) uid = (uint64_t)json_integer_value(u);
		if (json_t* c = json_object_get(j, "colour")) colour = clamp((int)json_integer_value(c), 0, mix::COLOURS - 1);
		soloLocal = json_is_true(json_object_get(j, "soloLocal"));
		if (net) net->changed();
	}
};

// ─── what comes in here, and the recording ───────────────────────
struct DeskDisplay : OpaqueWidget {
	Desk* module = nullptr;
	float scroll = 0.f;
	int hover = -1;
	struct Row { mix::Node* n; std::string text; };

	float u() { return mm2px(1.f); }
	float rowH() { return 5.08f * u(); }
	float footH() { return 5.08f * u(); }
	float listW() { return box.size.x; }
	float listH() { return box.size.y - footH(); }
	std::vector<Row> rows(mix::Net* net, mix::DeskNode* d) {
		std::vector<Row> v;
		if (!net || !d) return v;
		for (mix::StemNode* s : net->stems) if (s->on && net->deskOf(s, true) == d) v.push_back({s, mix::shownName(s)});
		for (mix::DeskNode* k : net->desks) if (net->parentOf(k, true) == d) v.push_back({k, mix::shownName(k)});
		for (mix::RetNode* r : net->rets) if (net->deskOf(r, true) == d) v.push_back({r, mix::shownName(r)});
		// Stems, then submixes, then Returns, each as they stand in the rack
		std::stable_sort(v.begin(), v.end(), [](const Row& a, const Row& b) {
			auto o = [](mix::Node* n) { return std::make_tuple(n->kind == mix::Node::STEM ? 0 : n->kind == mix::Node::DESK ? 1 : 2, n->rackY, n->rackX); };
			return o(a.n) < o(b.n);
		});
		return v;
	}
	void drawRows(NVGcontext* vg, const std::vector<Row>& v) {
		const sfs::Theme& T = sfs::theme();
		float over = std::max(0.f, v.size() * rowH() - listH());
		scroll = clamp(scroll, 0.f, over);
		nvgSave(vg);
		nvgIntersectScissor(vg, -1.f, 0, listW() + 1.f, listH());
		float nameW = 0.5f * listW(), mx = nameW + 3.4f * u(), mw = listW() - mx - (over > 0.f ? 1.6f * u() : 0.f);
		for (size_t i = 0; i < v.size(); i++) {
			float y = i * rowH() - scroll, mid = y + 0.5f * rowH();
			if (y > listH() || y < -rowH()) continue;
			mix::Node* n = v[i].n;
			// a submix has its colour's dot, a Return the letter of its send
			float x = 0.f;
			mix::setFont(vg, sfs::TYPE_LABEL, true);
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
			if (n->kind == mix::Node::DESK) { mix::dot(vg, mix::DOT_R * u(), mid, static_cast<mix::DeskNode*>(n)->colour); x = 2.6f * u(); }
			else if (n->kind == mix::Node::RETURN) {
				const char t[2] = {(char)('A' + static_cast<mix::RetNode*>(n)->letter.load()), 0};
				nvgFillColor(vg, T.inkSoft);
				nvgText(vg, 0.f, mid + 0.83f * u(), t, NULL);
				x = 2.6f * u();
			}
			mix::setFont(vg, sfs::TYPE_LABEL);
			nvgFillColor(vg, (int)i == hover ? sfs::SCREEN_HOT : n->muted || n->silenced ? T.inkSoft : T.ink);
			std::string t = mix::fit(vg, v[i].text, nameW - x);
			nvgText(vg, x, mid + 0.83f * u(), t.c_str(), NULL);
			if (n->muted) mix::rule(vg, x, mid, x + mix::textW(vg, t), mid, T.inkSoft);
			if (n->solo) {
				mix::setFont(vg, sfs::TYPE_LABEL, true);
				nvgFillColor(vg, sfs::SCREEN_HOT);
				nvgText(vg, nameW + 0.8f * u(), mid + 0.83f * u(), "S", NULL);
			}
			for (int c = 0; c < 2; c++) mix::bar(vg, mx, mid + (c ? 0.2f : -1.0f) * u(), mw, 0.8f * u(), n->peak[c], false, n->muted || n->silenced);
			mix::rule(vg, 0.f, y + rowH(), listW(), y + rowH(), mix::pal().faint);
		}
		nvgRestore(vg);
		if (over > 0.f) {       // how much of the list is showing
			float h = listH() * listH() / (listH() + over), y = (listH() - h) * scroll / over;
			mix::rule(vg, listW() - 0.2f * u(), y, listW() - 0.2f * u(), y + h, T.inkSoft, 0.4f);
		}
	}
	void drawFoot(NVGcontext* vg, bool on, double sec, const std::string& t, bool bad) {
		const sfs::Theme& T = sfs::theme();
		float base = box.size.y - 1.0f * u(), x = 0.f;
		mix::setFont(vg, sfs::TYPE_LABEL);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		if (on) {
			nvgBeginPath(vg);
			nvgCircle(vg, 0.9f * u(), base - 0.83f * u(), 0.9f * u());
			nvgFillColor(vg, sfs::SCREEN_HOT);
			nvgFill(vg);
			int s = (int)sec;
			std::string c = s >= 3600 ? string::f("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) : string::f("%d:%02d", s / 60, s % 60);
			nvgFillColor(vg, T.ink);
			nvgText(vg, 2.6f * u(), base, c.c_str(), NULL);
			x = 2.6f * u() + mix::textW(vg, c) + 1.8f * u();
		}
		mix::setFont(vg, sfs::TYPE_NOTE);
		nvgFillColor(vg, bad ? sfs::SCREEN_HOT : T.inkSoft);
		std::string s = mix::fit(vg, t, box.size.x - x);
		nvgText(vg, x, base, s.c_str(), NULL);
	}
	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		if (!mix::setFont(vg, sfs::TYPE_LABEL)) return;
		if (!module) {
			// the browser: real rows and meters, with names and levels put into them
			mix::Net net;
			mix::DeskNode me(nullptr), sub(nullptr);
			me.uid = 1; me.colour = 0; sub.uid = 2; sub.want = 1; sub.colour = 1; sub.name = "Drums"; sub.net = &net;
			sub.peak[0] = 5.2f; sub.peak[1] = 4.6f;
			net.desks = {&me, &sub};
			mix::StemNode a(nullptr), b(nullptr), c(nullptr), d(nullptr);
			mix::RetNode r(nullptr), q(nullptr);
			const char* names[] = {"Bass", "Bells", "Pad", "Voice"};
			mix::StemNode* st[] = {&a, &b, &c, &d};
			const float lv[4][2] = {{4.4f, 4.4f}, {1.1f, 2.6f}, {1.9f, 1.6f}, {3.3f, 3.0f}};
			for (int i = 0; i < 4; i++) { st[i]->name = names[i]; st[i]->net = &net; st[i]->peak[0] = lv[i][0]; st[i]->peak[1] = lv[i][1]; net.stems.push_back(st[i]); }
			r.name = "Hall"; r.net = &net; r.peak[0] = 0.9f; r.peak[1] = 1.2f;
			q.name = "Echo"; q.net = &net; q.letter = 1; d.muted = false; q.peak[0] = 0.5f; q.peak[1] = 0.3f;
			net.rets = {&r, &q};
			drawRows(vg, rows(&net, &me));
			drawFoot(vg, true, 83.0, "Night drive", false);
			for (mix::StemNode* s : st) s->net = nullptr;
			return;
		}
		std::vector<Row> v = rows(module->net, module);
		if (v.empty()) {
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
			nvgFillColor(vg, sfs::theme().inkSoft);
			nvgText(vg, 0.f, 3.4f * u(), "Add a Stem", NULL);
			nvgText(vg, 0.f, 7.0f * u(), "to the patch", NULL);
		}
		drawRows(vg, v);
		std::string t;
		bool bad = false, on = module->recording;
		{
			std::lock_guard<std::mutex> lock(module->rec.mu);
			if (!module->rec.error.empty()) { t = "Not saved: " + module->rec.error; bad = true; }
			else if (!on) t = module->rec.last.empty() ? "" : system::getFilename(module->rec.last);
		}
		if (on && !bad && module->rec.lost) { t = "disk too slow, sound lost"; bad = true; }
		drawFoot(vg, on, module->rec.frames / (double)module->rec.rate.load(), t, bad);
	}
	int rowAt(Vec p) {
		if (p.x > listW() || p.y < 0.f || p.y > listH()) return -1;
		int i = (int)((p.y + scroll) / rowH());
		return module && i < (int)rows(module->net, module).size() ? i : -1;
	}
	void onHover(const HoverEvent& e) override { hover = rowAt(e.pos); OpaqueWidget::onHover(e); }
	void onLeave(const LeaveEvent& e) override { hover = -1; }
	void onHoverScroll(const HoverScrollEvent& e) override {
		if (!module || rows(module->net, module).size() * rowH() <= listH()) return;      // the rack scrolls
		scroll -= e.scrollDelta.y * 0.5f;
		e.consume(this);
	}
	void onButton(const ButtonEvent& e) override {
		if (!module || e.button != GLFW_MOUSE_BUTTON_LEFT) return;
		if (e.action == GLFW_PRESS) {
			int i = rowAt(e.pos);
			if (i >= 0) mix::goTo(rows(module->net, module)[i].n->module);
			else if (e.pos.y > box.size.y - footH()) openFolder();
		}
		e.consume(this);
	}
	static void openFolder() {
		std::string d = DeskFiles::get().folder();
		system::createDirectories(d);
		system::openDirectory(d);
	}
};

// The output, with its scale. 0 turns into "clip" past 10 V; click to clear it.
struct DeskMeter : OpaqueWidget {
	Desk* module = nullptr;
	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		const float sample[2] = {6.4f, 5.7f};
		bool clip = module && module->clipped;
		mix::upright(vg, 0.f, 0.f, box.size.y, module ? module->peak : sample, 1.7f);
		if (!mix::setFont(vg, 1.8f)) return;
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
		for (int i = 0; i <= 4; i++) {
			bool c = !i && clip;
			nvgFillColor(vg, c ? sfs::SCREEN_HOT : sfs::theme().inkSoft);
			nvgText(vg, box.size.x, box.size.y * i / 4.f + mm2px(0.62f), c ? "clip" : string::f("%d", 12 * i).c_str(), NULL);
		}
	}
	void onButton(const ButtonEvent& e) override {
		if (!module || e.button != GLFW_MOUSE_BUTTON_LEFT) return;
		if (e.action == GLFW_PRESS) module->clipped = false;
		e.consume(this);
	}
};

static const float DK_X1 = 10.16f, DK_X3 = 30.48f, DK_X4 = 40.64f;
static const float DK_BTN_Y = 78.74f, DK_REC_Y = 95.25f, DK_OUT_Y = 120.65f;

struct DeskWidget : ModuleWidget {
	DeskWidget(Desk* module) {
		setModule(module);
		setPanel(sfs::themedPanel<mix::Panel>("desk"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title(5.08f, mix::TITLE_Y, "DESK");
		lbl->divider(5.08f, 68.58f, 45.72f, 68.58f);
		lbl->add(DK_X1, 73.44f, "LEVEL");
		lbl->link(DK_X1, mix::FADER_Y, DK_X1, DK_OUT_Y);
		lbl->trim(DK_X3, DK_BTN_Y, "MUTE");
		lbl->trim(DK_X4, DK_BTN_Y, "SOLO");
		lbl->trim(DK_X3, DK_REC_Y, "REC");
		lbl->link(DK_X3, DK_REC_Y, DK_X4, DK_REC_Y);
		lbl->jackOnPlate(DK_X3, DK_OUT_Y, "LEFT");
		lbl->jackOnPlate(DK_X4, DK_OUT_Y, "RIGHT");

		mix::add(this, new mix::NameField(module, "Main", true), 5.08f, mix::NAME_Y, 40.64f, 4.445f);
		mix::add(this, new mix::LinkLine(module, "outputs only", true), 5.08f, mix::LINK_Y, 40.64f, 3.6f);
		DeskDisplay* disp = new DeskDisplay();
		disp->module = module;
		mix::add(this, disp, 5.08f, 20.32f, 40.64f, 45.72f);
		mix::add(this, new mix::FaderScale, DK_X1 + 2.1f, mix::FADER_Y - 0.5f * mix::FADER_H, 3.f, mix::FADER_H);
		DeskMeter* mt = new DeskMeter();
		mt->module = module;
		mix::add(this, mt, 16.51f, mix::FADER_Y - 0.5f * mix::FADER_H, 8.2f, mix::FADER_H);

		addParam(createParamCentered<mix::Fader>(mm2px(Vec(DK_X1, mix::FADER_Y)), module, Desk::LEVEL_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DK_X1, DK_OUT_Y)), module, Desk::LEVEL_INPUT));
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<RedLight>>>(
			mm2px(Vec(DK_X3, DK_BTN_Y)), module, Desk::MUTE_PARAM, Desk::MUTE_LIGHT));
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<YellowLight>>>(
			mm2px(Vec(DK_X4, DK_BTN_Y)), module, Desk::SOLO_PARAM, Desk::SOLO_LIGHT));
		addParam(createLightParamCentered<VCVLightButton<MediumSimpleLight<RedLight>>>(
			mm2px(Vec(DK_X3, DK_REC_Y)), module, Desk::REC_PARAM, Desk::REC_LIGHT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DK_X4, DK_REC_Y)), module, Desk::REC_INPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(DK_X3, DK_OUT_Y)), module, Desk::L_OUTPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(DK_X4, DK_OUT_Y)), module, Desk::R_OUTPUT));
	}
	// On the main Desk SOLO lets go of every SOLO in its mixer, wherever it is in the rack.
	static void clearSolos(Desk* m) {
		mix::Net* net = m->net;
		if (!net || net->parentOf(m, true) || m->params[Desk::SOLO_PARAM].getValue() < 0.5f) return;
		history::ComplexAction* h = new history::ComplexAction;
		h->name = "clear solos";
		auto off = [&](mix::Node* n, const mix::DeskNode* d) {
			engine::Param& p = n->module->params[n->soloParam];
			if (p.getValue() < 0.5f || net->rootOf(d, true) != m) return;
			if (n != m) {
				history::ParamChange* c = new history::ParamChange;
				c->moduleId = n->module->id; c->paramId = n->soloParam; c->oldValue = 1.f; c->newValue = 0.f;
				h->push(c);
			}
			p.setValue(0.f);
		};
		for (mix::StemNode* s : net->stems) off(s, net->deskOf(s, true));
		for (mix::DeskNode* d : net->desks) off(d, d);
		if (h->isEmpty()) delete h; else APP->history->push(h);
	}
	void step() override {
		if (Desk* m = getModule<Desk>()) {
			mix::uiStep(m, this, nullptr);
			clearSolos(m);
			if (m->tick++ % 15 == 0) m->setNames();
		}
		ModuleWidget::step();
	}
	void appendContextMenu(Menu* menu) override {
		Desk* m = getModule<Desk>();
		if (!m) return;
		mix::appendDeskMenu(menu, m);
		menu->addChild(createSubmenuItem("Colour", mix::deskColour(m->colour).name, [=](Menu* c) {
			for (int i = 0; i < mix::COLOURS; i++)
				c->addChild(createCheckMenuItem(mix::deskColour(i).name, "", [=]() { return m->colour == i; }, [=]() {
					json_t* j = mix::before(m);
					m->colour = i;
					mix::after(m, "Desk colour", j);
				}));
		}));
		// The main Desk is not in another mix, so there is nothing to choose there
		if (m->net && m->net->parentOf(m, true))
			menu->addChild(createIndexSubmenuItem("SOLO in this submix silences", {"The rest of the mixer", "Only the rest of this submix"},
				[=]() { return (size_t)m->soloLocal.load(); }, [=](size_t i) {
					json_t* j = mix::before(m);
					m->soloLocal = i == 1;
					if (m->net) m->net->changed();
					mix::after(m, "SOLO in a submix", j);
				}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Recording"));
		menu->addChild(createMenuItem("Open the recordings folder", "", []() { DeskDisplay::openFolder(); }));
		menu->addChild(createMenuItem("Record to another folder…", "", []() {
			char* p = osdialog_file(OSDIALOG_OPEN_DIR, DeskFiles::get().folder().c_str(), NULL, NULL);
			if (!p) return;
			DeskFiles::get().dir = p;
			std::free(p);
			DeskFiles::get().save();
		}));
		if (!DeskFiles::get().dir.empty())
			menu->addChild(createMenuItem("Go back to the usual folder", "", []() { DeskFiles::get().dir.clear(); DeskFiles::get().save(); }));
		menu->addChild(createSubmenuItem("File format", DeskFiles::get().bits == 32 ? "32-bit float" : string::f("%d-bit", DeskFiles::get().bits), [](Menu* c) {
			for (int b : {16, 24, 32})
				c->addChild(createCheckMenuItem(b == 32 ? "32-bit float" : string::f("%d-bit", b), "",
					[=]() { return DeskFiles::get().bits == b; }, [=]() { DeskFiles::get().bits = b; DeskFiles::get().save(); }));
		}));
	}
};

Model* modelDesk = createModel<Desk, DeskWidget>("Desk");
