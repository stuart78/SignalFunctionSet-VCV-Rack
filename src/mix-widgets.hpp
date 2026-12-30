#pragma once
// What Stem, Desk, Return and Booth have in common on the panel: the name typed at
// the top, the line under it that says where the module goes with a dot in that Desk's
// colour, the meter, and the menu that chooses a Desk. See mix-link.hpp.
#include "plugin.hpp"
#include "panel-style.hpp"
#include "mix-link.hpp"

namespace mix {

// ── colours ─────────────────────────────────────────────────────────────────
struct DeskColour { const char* name; NVGcolor fill; };
static inline const DeskColour& deskColour(int i) {
	static const DeskColour C[COLOURS] = {
		{"Blue", nvgRGB(0x00, 0x7F, 0xC4)}, {"Orange", nvgRGB(0xE0, 0x58, 0x22)}, {"Green", nvgRGB(0x2B, 0x93, 0x52)},
		{"Purple", nvgRGB(0x84, 0x55, 0xC6)}, {"Pink", nvgRGB(0xCC, 0x4A, 0x86)}, {"Teal", nvgRGB(0x17, 0x8D, 0x8D)},
		{"Brown", nvgRGB(0x8C, 0x65, 0x3C)}, {"Grey", nvgRGB(0x6C, 0x6C, 0x76)}};
	return C[((i % COLOURS) + COLOURS) % COLOURS];
}

// ── names ───────────────────────────────────────────────────────────────────
static inline std::string shownName(const Node* n) {
	if (!n->name.empty()) return n->name;
	if (!n->autoName.empty()) return n->autoName;
	if (n->kind == Node::RETURN)
		return string::f("Return %c", 'A' + static_cast<const RetNode*>(n)->letter.load());
	if (n->kind == Node::DESK && n->net) {
		const DeskNode* d = static_cast<const DeskNode*>(n);
		if (n->net->mainDesk(true) == d) return "Main";
		for (size_t i = 0; i < n->net->desks.size(); i++)
			if (n->net->desks[i] == d) return string::f("Desk %d", (int)i + 1);
	}
	static const char* K[] = {"Stem", "Desk", "Return", "Booth"};
	return K[n->kind];
}
// The Desk whose colour a module is shown in: a Desk's own, or the one it goes to.
static inline DeskNode* colourDesk(Node* n) {
	if (!n || !n->net) return nullptr;
	return n->kind == Node::DESK ? static_cast<DeskNode*>(n) : n->net->deskOf(n, true);
}
// The name of the module patched into a port, for a strip nobody has named.
static inline std::string patchedInto(PortWidget* port) {
	std::vector<CableWidget*> cs = APP->scene->rack->getCompleteCablesOnPort(port);
	if (cs.empty() || !cs[0]->cable || !cs[0]->cable->outputModule) return "";
	plugin::Model* m = cs[0]->cable->outputModule->model;
	return m ? m->name : "";
}

// ── undo ────────────────────────────────────────────────────────────────────
static inline json_t* before(Module* m) { return APP->engine->moduleToJson(m); }
static inline void after(Module* m, const std::string& name, json_t* oldJ) {
	json_t* newJ = APP->engine->moduleToJson(m);
	if (json_equal(oldJ, newJ)) { json_decref(oldJ); json_decref(newJ); return; }
	history::ModuleChange* c = new history::ModuleChange;
	c->name = name; c->moduleId = m->id; c->oldModuleJ = oldJ; c->newModuleJ = newJ;
	APP->history->push(c);
}

// ── each frame ──────────────────────────────────────────────────────────────
static inline Node* nodeOf(Module* m) { return dynamic_cast<Node*>(m); }

// Until something is patched into it, a new module goes to the same Desk as the one
// beside it. After that it only moves when it is told to, wherever it is dragged.
// `x` is where in the module it is, and `besideL` the lane before it in the same Stem.
static inline void uiStep(Node* n, ModuleWidget* mw, PortWidget* nameFrom, float x = 0.f, Node* besideL = nullptr) {
	if (!n->net) return;
	n->net->settle();
	n->rackX = mw->box.pos.x + x; n->rackY = mw->box.pos.y;
	if (nameFrom && n->tick++ % 15 == 0) n->autoName = patchedInto(nameFrom);
	if (!n->follow || n->kind == Node::DESK) return;
	DeskNode* d = nullptr;
	Node* l = nodeOf(n->module->leftExpander.module);
	for (Node* o : {besideL ? besideL : l ? l->lastLane() : nullptr, nodeOf(n->module->rightExpander.module)}) {
		if (d || !o || !o->net) continue;
		DeskNode* c = colourDesk(o);
		if (c && n->kind == Node::BOOTH && n->net->boothOf(c, true) && n->net->boothOf(c, true) != n) continue;
		d = c;
	}
	if (!d) d = n->net->deskOf(n, true);
	if (d && n->want != d->uid) n->want = d->uid;
}

// ── the panel's border ──────────────────────────────────────────────────────
// Rack draws a line round every panel, so two side by side have a double one between
// them. Where mixer modules touch, the one on the left leaves its right line out.
// A Stem with more than one lane is wider than its artwork: `lanes` draws the rest of
// the faceplate, and a rule between one lane and the next.
struct Border : widget::TransparentWidget {
	bool open = false;
	int lanes = 1;
	void draw(const DrawArgs& args) override {
		float w = box.size.x, h = box.size.y, r = open ? w : w - 1.f;
		if (lanes > 1) {
			nvgBeginPath(args.vg);
			nvgRect(args.vg, 0, 0, w, h);
			nvgFillColor(args.vg, sfs::theme().panel);
			nvgFill(args.vg);
			for (int i = 1; i < lanes; i++) {
				nvgBeginPath(args.vg);
				nvgRect(args.vg, w * i / lanes - 0.5f, mm2px(8.89f), 1.f, h - mm2px(8.89f) - 1.f);
				nvgFillColor(args.vg, nvgRGBAf(0.5f, 0.5f, 0.5f, 0.5f));
				nvgFill(args.vg);
			}
		}
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0, 0, w, 1);
		nvgRect(args.vg, 0, h - 1, w, 1);
		nvgRect(args.vg, 0, 1, 1, h - 2);
		if (!open) nvgRect(args.vg, r, 1, 1, h - 2);
		nvgFillColor(args.vg, nvgRGBAf(0.5f, 0.5f, 0.5f, 0.5f));     // Rack's own
		nvgFill(args.vg);
	}
};
struct Panel : sfs::Panel {
	Border* border;
	Panel() {
		border = createWidget<Border>(Vec());
		panelBorder->hide();
		fb->addChild(border);
	}
	void widen(int lanes) {
		float w = lanes * sw->box.size.x;
		if (border->lanes == lanes && box.size.x == w) return;
		border->lanes = lanes;
		box.size.x = fb->box.size.x = border->box.size.x = w;
		fb->setDirty();
	}
	void draw(const DrawArgs& args) override { border->box.size = box.size; sfs::Panel::draw(args); }
	void step() override {
		ModuleWidget* mw = getAncestorOfType<ModuleWidget>();
		Module* m = mw ? mw->module : nullptr;
		bool open = m && m->rightExpander.module && nodeOf(m->rightExpander.module);
		if (open != border->open) { border->open = open; fb->setDirty(); }
		sfs::Panel::step();
		if (border->lanes > 1) widen(border->lanes);      // a new theme sets the artwork's width
	}
};

// Scroll the rack to a module, at the present zoom.
static inline void goTo(Module* m) {
	ModuleWidget* mw = m ? APP->scene->rack->getModule(m->id) : nullptr;
	if (!mw) return;
	RackScrollWidget* s = APP->scene->rackScroll;
	s->offset = mw->box.getCenter().mult(s->getZoom()).minus(s->box.size.div(2));
}

// ── menu ────────────────────────────────────────────────────────────────────
// `with`: other lanes that are to go to the same place.
static inline void deskItems(Menu* menu, Node* n, const std::vector<Node*>& with = std::vector<Node*>()) {
	Net* net = n->net;
	if (!net) return;
	DeskNode* self = n->kind == Node::DESK ? static_cast<DeskNode*>(n) : nullptr;
	DeskNode* now = self ? net->parentOf(self, true) : net->deskOf(n, true);
	auto item = [&](const std::string& text, uint64_t uid, bool on, bool off) {
		menu->addChild(createCheckMenuItem(text, "", [=]() { return on; }, [=]() {
			json_t* j = before(n->module);
			n->want = uid;
			n->follow = false;
			for (Node* o : with) { o->want = uid; o->follow = false; }
			after(n->module, "choose Desk", j);
		}, off));
	};
	if (self) item("Nothing: only its own outputs", 0, !now, false);
	for (DeskNode* d : net->desks)
		if (d != self) {
			bool all = d == now;
			for (Node* o : with) all &= net->deskOf(o, true) == d;
			item(shownName(d), d->uid, all, self && net->feeds(d, self, true));
		}
	if (net->desks.empty() || (self && net->desks.size() == 1))
		menu->addChild(createMenuLabel(self ? "There is no other Desk in the patch" : "There is no Desk in the patch"));
}
static inline void appendDeskMenu(Menu* menu, Node* n) {
	menu->addChild(new MenuSeparator);
	menu->addChild(createSubmenuItem("Goes to", "", [=](Menu* m) { deskItems(m, n); }));
	DeskNode* d = n->net ? (n->kind == Node::DESK ? n->net->parentOf(static_cast<DeskNode*>(n), true) : n->net->deskOf(n, true)) : nullptr;
	if (d) menu->addChild(createMenuItem("Show " + shownName(d) + " in the rack", "", [=]() { goTo(d->module); }));
}

// ── text in Figtree, millimetres ────────────────────────────────────────────
static const float NAME_SIZE = 2.71f;       // the title's size, a weight lighter
static inline bool setFont(NVGcontext* vg, float mm, bool bold = false) {
	std::shared_ptr<Font> f = bold ? sfs::panelFontBold() : sfs::panelFont();
	if (!f || f->handle < 0) return false;
	nvgFontFaceId(vg, f->handle);
	nvgFontSize(vg, mm2px(sfs::NVG_EM * mm));
	nvgTextLetterSpacing(vg, 0.f);
	return true;
}
static inline float textW(NVGcontext* vg, const std::string& s) { return nvgTextBounds(vg, 0, 0, s.c_str(), NULL, NULL); }
static inline std::string fit(NVGcontext* vg, std::string s, float w) {
	if (textW(vg, s) <= w) return s;
	while (!s.empty() && textW(vg, s + "…") > w) {
		do s.pop_back(); while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80);
		if (!s.empty() && (unsigned char)s.back() >= 0xC0) s.pop_back();
	}
	while (!s.empty() && s.back() == ' ') s.pop_back();
	return s + "…";
}
// Everything here is printed on the faceplate, with no dark screen: greys, orange for
// the top of a meter and for what is active, and a dot in the Desk's colour.
struct Pal { NVGcolor track, fill, faint; };
static inline Pal pal() {
	if (sfs::dark()) return {nvgRGB(0x4E, 0x4E, 0x55), nvgRGB(0xC8, 0xC8, 0xCE), nvgRGB(0x48, 0x48, 0x4E)};
	return {nvgRGB(0xDA, 0xDA, 0xE0), nvgRGB(0x4A, 0x4A, 0x52), nvgRGB(0xE0, 0xE0, 0xE5)};
}
static inline void rule(NVGcontext* vg, float x1, float y1, float x2, float y2, NVGcolor c, float mm = sfs::RULE_W) {
	nvgBeginPath(vg);
	nvgMoveTo(vg, x1, y1); nvgLineTo(vg, x2, y2);
	nvgStrokeColor(vg, c); nvgStrokeWidth(vg, mm2px(mm));
	nvgStroke(vg);
}
static const float DOT_R = 0.8f;       // mm
static inline void dot(NVGcontext* vg, float x, float y, int colour) {
	nvgBeginPath(vg);
	nvgCircle(vg, x, y, mm2px(DOT_R));
	nvgFillColor(vg, deskColour(colour).fill);
	nvgFill(vg);
}

// ── the name, typed on the panel ────────────────────────────────────────────
struct NameField : ui::TextField {
	Node* node;
	std::string sample;
	bool left;               // set from the left edge, or in the middle
	json_t* oldJ = nullptr;
	NameField(Node* n, const std::string& s, bool l = false) : node(n), sample(s), left(l) {}
	~NameField() { if (oldJ) json_decref(oldJ); }
	bool active() { return APP->event->getSelectedWidget() == this; }
	// a Desk's name has its colour's dot in front of it
	bool dotted() { return node ? node->kind == Node::DESK : left; }
	float lead() { return dotted() ? mm2px(2 * DOT_R + 1.f) : 0.f; }
	float startX(float w) { return left ? lead() : 0.5f * (box.size.x - w); }
	// Where the text starts: in the middle if it fits, else so that the cursor shows.
	float textX(NVGcontext* vg) {
		float w = textW(vg, text), room = box.size.x - lead();
		if (w <= room) return startX(w);
		if (!active()) return lead();
		float c = textW(vg, text.substr(0, cursor));
		return lead() - clamp(c - room, 0.f, w - room);
	}
	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		const sfs::Theme& T = sfs::theme();
		bool on = node && active();
		// the line it is written on, orange while it is being typed
		rule(vg, 0, box.size.y - mm2px(0.15f), box.size.x, box.size.y - mm2px(0.15f), on ? sfs::SCREEN_HOT : T.rule, on ? 0.3f : sfs::RULE_W);
		if (!setFont(vg, NAME_SIZE, true)) return;
		float base = box.size.y - mm2px(1.45f);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		nvgSave(vg);
		if (dotted()) dot(vg, mm2px(DOT_R), base - mm2px(0.95f), node ? static_cast<DeskNode*>(node)->colour : 0);
		nvgIntersectScissor(vg, lead() - 1, 0, box.size.x - lead() + 2, box.size.y);
		std::string s = node ? text : sample;
		bool ownName = !s.empty();
		if (!ownName && !on) s = shownName(node);
		if (!on) s = fit(vg, s, box.size.x - lead());
		float x = on ? textX(vg) : startX(textW(vg, s));
		if (on) {
			float a = x + textW(vg, s.substr(0, std::min(cursor, selection))), b = x + textW(vg, s.substr(0, std::max(cursor, selection)));
			nvgBeginPath(vg);
			nvgRect(vg, a - 0.4f, base - mm2px(2.4f), std::max(b - a, 0.f) + 0.8f, mm2px(3.1f));
			NVGcolor c = sfs::SCREEN_HOT;
			if (a != b) c.a = 0.35f;
			nvgFillColor(vg, c);
			nvgFill(vg);
		}
		nvgFillColor(vg, ownName || on ? T.ink : T.inkSoft);
		nvgText(vg, x, base, s.c_str(), NULL);
		nvgRestore(vg);
	}
	int getTextPosition(Vec p) override {
		NVGcontext* vg = APP->window->vg;
		nvgSave(vg);
		int best = 0;
		if (setFont(vg, NAME_SIZE, true)) {
			float x = textX(vg), near = INFINITY;
			for (size_t i = 0; i <= text.size(); i++) {
				if (i < text.size() && ((unsigned char)text[i] & 0xC0) == 0x80) continue;    // inside a character
				float d = std::fabs(x + textW(vg, text.substr(0, i)) - p.x);
				if (d < near) { near = d; best = (int)i; }
			}
		}
		nvgRestore(vg);
		return best;
	}
	void step() override {
		if (node && !active() && text != node->name) setText(node->name);     // an undo, or a preset
		TextField::step();
	}
	void onChange(const ChangeEvent& e) override { if (node && active()) node->name = text; }
	void onSelect(const SelectEvent& e) override {
		if (!node) return;
		if (oldJ) json_decref(oldJ);
		oldJ = before(node->module);
		TextField::onSelect(e);
	}
	void onDeselect(const DeselectEvent& e) override {
		TextField::onDeselect(e);
		selection = cursor;
		if (!oldJ) return;
		if (node && node->net) after(node->module, "name", oldJ);
		else json_decref(oldJ);
		oldJ = nullptr;
	}
	void onDoubleClick(const DoubleClickEvent& e) override { selectAll(); }
	void onAction(const ActionEvent& e) override { APP->event->setSelectedWidget(NULL); }
	void onSelectKey(const SelectKeyEvent& e) override {
		if (e.action == GLFW_PRESS && e.key == GLFW_KEY_ESCAPE) {
			APP->event->setSelectedWidget(NULL);
			e.consume(this);
			return;
		}
		TextField::onSelectKey(e);
	}
};

// ── where it goes, under the name ───────────────────────────────────────────
// Click it for the list of Desks. `whole` is Booth's, which has no name of its own
// and shows its Desk's in that place.
struct LinkLine : OpaqueWidget {
	Node* node;
	bool left, whole;
	std::string sample;      // for the browser
	LinkLine(Node* n, const std::string& s, bool l = false, bool w = false) : node(n), left(l), whole(w), sample(s) {}
	// the Desk its sound goes to
	DeskNode* target() {
		if (!node || !node->net) return nullptr;
		return node->kind == Node::DESK ? node->net->parentOf(static_cast<DeskNode*>(node), true) : node->net->deskOf(node, true);
	}
	std::string says() {
		if (!node) return sample;
		Net* net = node->net;
		if (!net) return "";
		if (node->kind == Node::DESK) {
			DeskNode* p = net->parentOf(static_cast<DeskNode*>(node), true);
			return p ? "to " + shownName(p) : "outputs only";
		}
		DeskNode* d = net->deskOf(node, true);
		if (!d) return "no Desk";
		if (node->kind == Node::BOOTH && net->boothOf(d, true) != node) return shownName(d) + " has a Booth";
		return (whole ? "" : "to ") + shownName(d);
	}
	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		const sfs::Theme& T = sfs::theme();
		if (whole) rule(vg, 0, box.size.y - mm2px(0.15f), box.size.x, box.size.y - mm2px(0.15f), T.rule);
		if (!setFont(vg, whole ? NAME_SIZE : sfs::TYPE_NOTE, whole)) return;
		DeskNode* d = target();
		bool dots = d || (!node && (whole || !left));
		float tri = mm2px(whole ? 1.5f : 1.2f), gap = mm2px(0.8f), lead = dots ? mm2px(2 * DOT_R) + gap : 0.f;
		std::string s = fit(vg, says(), box.size.x - lead - tri - gap);
		float tw = textW(vg, s), w = lead + tw + gap + tri, x = left ? 0.f : 0.5f * (box.size.x - w);
		float base = whole ? box.size.y - mm2px(1.45f) : 0.5f * box.size.y + mm2px(0.7f), mid = base - mm2px(whole ? 0.95f : 0.7f);
		if (dots) dot(vg, x + mm2px(DOT_R), mid, d ? d->colour : 0);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, whole ? T.ink : T.inkSoft);
		nvgText(vg, x + lead, base, s.c_str(), NULL);
		float tx = whole && left ? box.size.x - tri : x + lead + tw + gap;
		nvgBeginPath(vg);
		nvgMoveTo(vg, tx, mid - 0.25f * tri);
		nvgLineTo(vg, tx + 0.5f * tri, mid + 0.3f * tri);
		nvgLineTo(vg, tx + tri, mid - 0.25f * tri);
		nvgStrokeColor(vg, T.inkSoft);
		nvgStrokeWidth(vg, mm2px(0.25f));
		nvgLineCap(vg, NVG_ROUND); nvgLineJoin(vg, NVG_ROUND);
		nvgStroke(vg);
	}
	void onButton(const ButtonEvent& e) override {
		if (!node || e.button != GLFW_MOUSE_BUTTON_LEFT) return;     // the right button opens the module's menu
		if (e.action == GLFW_PRESS) {
			Menu* menu = createMenu();
			menu->addChild(createMenuLabel(node->kind == Node::BOOTH ? "Works on" : "Goes to"));
			deskItems(menu, node);
		}
		e.consume(this);
	}
};

// ── meters ──────────────────────────────────────────────────────────────────
static inline float meterPos(float volts) {      // 0 at -48 dB, 1 at 10 V
	return volts < 0.0398f ? 0.f : std::min(1.f + 20.f * std::log10(volts * 0.1f) / 48.f, 1.f);
}
static const float HOT_AT = 1.f - 6.f / 48.f;     // the last 6 dB in orange
static inline void bar(NVGcontext* vg, float x, float y, float w, float h, float v, bool up, bool dim = false) {
	float p = meterPos(v);
	auto part = [&](float a, float b, NVGcolor c) {
		if (b <= a) return;
		nvgBeginPath(vg);
		if (up) nvgRect(vg, x, y + h * (1.f - b), w, h * (b - a));
		else nvgRect(vg, x + w * a, y, w * (b - a), h);
		if (dim) c.a = 0.4f;
		nvgFillColor(vg, c);
		nvgFill(vg);
	};
	Pal P = pal();
	part(0.f, 1.f, P.track);
	part(0.f, std::min(p, HOT_AT), P.fill);
	part(HOT_AT, p, sfs::SCREEN_HOT);
}
// Two upright bars, with a tick every 12 dB down from 10 V on the right.
static inline void upright(NVGcontext* vg, float x, float y, float h, const float* peak, float barMm = 1.1f) {
	float w = mm2px(barMm), g = mm2px(0.45f), tx = x + 2 * w + 2 * g;
	for (int c = 0; c < 2; c++) bar(vg, x + c * (w + g), y, w, h, peak[c], true);
	for (int i = 0; i <= 4; i++) rule(vg, tx, y + h * i / 4.f, tx + mm2px(0.8f), y + h * i / 4.f, sfs::theme().rule);
}
struct Meter : Widget {
	Node* node;
	Meter(Node* n) : node(n) {}
	void draw(const DrawArgs& args) override {
		const float sample[2] = {6.2f, 4.4f};
		upright(args.vg, 0.5f * (box.size.x - mm2px(3.9f)), 0.f, box.size.y, node ? node->peak : sample);
	}
};

// The title on all four is higher than the plugin's usual 8.55 mm: a Stem needs the room,
// and the others match it so that names and link lines are level side by side.
static const float TITLE_Y = 6.01f, NAME_Y = 8.89f, LINK_Y = 13.97f;     // mm

// ── the fader ───────────────────────────────────────────────────────────────
// Rack's own slider, longer: 33 mm, the same place on Stem, Return and Desk.
static const float FADER_Y = 91.7f, FADER_H = 33.f, CV_Y = 104.14f;     // mm
struct FaderSlot : Widget {
	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0.5f * box.size.x - 4.25f, 0, 8.5f, box.size.y, 1.83f);
		nvgFillColor(args.vg, nvgRGB(0, 0, 0));
		nvgFill(args.vg);
	}
};
struct Fader : app::SvgSlider {
	Fader() {
		box.size = Vec(19.8426f, mm2px(FADER_H));
		fb->box.size = box.size;
		FaderSlot* slot = new FaderSlot;
		slot->box.size = box.size;
		fb->addChildBelow(slot, handle);
		setHandleSvg(Svg::load(asset::system("res/ComponentLibrary/VCVSliderHandle.svg")));
		setHandlePosCentered(Vec(0.5f * box.size.x, box.size.y - 5.87f), Vec(0.5f * box.size.x, 5.87f));
		handle->box.pos = minHandlePos.plus(maxHandlePos.minus(minHandlePos).mult((float)M_SQRT1_2));      // the browser shows it at 0 dB
	}
};
// Marks beside a fader at +6, 0, -6, -12, -24 and silence; the one at 0 dB is longer and numbered.
struct FaderScale : Widget {
	void draw(const DrawArgs& args) override {
		const sfs::Theme& T = sfs::theme();
		float travel = box.size.y - 11.74f;
		const float db[] = {6.02f, 0.f, -6.f, -12.f, -24.f, -200.f};
		for (float d : db) {
			float v = std::pow(10.f, d / 40.f) / (float)M_SQRT2, y = box.size.y - 5.87f - travel * v;
			rule(args.vg, 0, y, mm2px(d == 0.f ? 1.4f : 0.8f), y, d == 0.f ? T.ink : T.rule, d == 0.f ? 0.25f : sfs::RULE_W);
			if (d != 0.f || !setFont(args.vg, 1.8f)) continue;
			nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
			nvgFillColor(args.vg, T.inkSoft);
			nvgText(args.vg, mm2px(1.9f), y + mm2px(0.62f), "0", NULL);
		}
	}
};
static inline void add(ModuleWidget* w, Widget* c, float x, float y, float wd, float h) {
	c->box.pos = mm2px(Vec(x, y));
	c->box.size = mm2px(Vec(wd, h));
	w->addChild(c);
}
// What a Stem and a Return have in common: the head of a 4HP panel, ...
static inline void narrowHead(ModuleWidget* w, sfs::PanelLabels* lbl, Node* n, const char* title, const char* sample, float x0 = 0.f) {
	if (title) lbl->add(10.16f, TITLE_Y, title, sfs::PanelLabels::TITLE);
	lbl->divider(10.16f, 20.32f, 10.16f, 51.31f);
	lbl->divider(2.54f, 52.71f, 17.78f, 52.71f);
	add(w, new NameField(n, sample), x0 + 2.54f, NAME_Y, 15.24f, 4.445f);
	add(w, new LinkLine(n, "to Main"), x0 + 1.27f, LINK_Y, 17.78f, 3.6f);
}
// ... and the fader's scale, with the meter above the CV jack.
static inline void levelBlock(ModuleWidget* w, sfs::PanelLabels* lbl, Node* n, float x, float xMeter, float x0 = 0.f) {
	lbl->divider(2.54f, 68.58f, 17.78f, 68.58f);
	lbl->add(x, 73.44f, "LEVEL");
	add(w, new FaderScale, x0 + x + 2.1f, FADER_Y - 0.5f * FADER_H, 3.f, FADER_H);
	add(w, new Meter(n), x0 + xMeter - 2.54f, FADER_Y - 0.5f * FADER_H, 5.08f, 22.86f);
}

} // namespace mix
