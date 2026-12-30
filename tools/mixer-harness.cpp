// Drives the real Stem, Desk, Return and Booth (compiled as they are, against libRack).
//
//   R="/Applications/VCV Rack 2 Pro.app/Contents/Resources"
//   clang++ -std=c++11 -O2 -w -DARCH_MAC -I src -I ../Rack-SDK/include -I ../Rack-SDK/dep/include \
//     tools/mixer-harness.cpp -o /tmp/mixer-harness -L"$R" -lRack
//   DYLD_LIBRARY_PATH="$R" /tmp/mixer-harness            (add -fsanitize=thread to check the link itself)
//
// The rig steps the modules the way Rack's engine does: every module once a frame, in
// any order, then the cables. `threads` shares them out among threads with a barrier
// between frames, as Rack does with more than one engine thread.
#include "../src/stem.cpp"
#include "../src/return.cpp"
#include "../src/booth.cpp"
#include "../src/desk.cpp"
#include "../src/preview.hpp"
#include <chrono>
#include <cstdio>
#include <functional>
#include <random>
#include <set>
#include <thread>
rack::plugin::Plugin* pluginInstance = nullptr;

static int fails = 0;
static void check(bool ok, const std::string& what) {
	printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
	if (!ok) fails++;
}
static float db(float a) { return 20.f * std::log10(std::max(a, 1e-9f)); }

struct Rig {
	int key = 0;
	std::vector<Module*> ms;
	Module::ProcessArgs a;
	struct Wire { Output* o; Input* i; };
	std::vector<Wire> wires;
	std::function<void()> feed;
	Rig(float sr = 48000.f) { a.sampleRate = sr; a.sampleTime = 1.f / sr; a.frame = 0; }
	~Rig() { for (Module* m : ms) leave(m); for (Module* m : ms) delete m; }
	template <class M> M* add(M* m = nullptr) {
		if (!m) m = new M;
		for (Output& o : m->outputs) o.channels = 1;
		if (Return* r = dynamic_cast<Return*>(m)) r->letter = r->chosen();
		if (Stem* s = dynamic_cast<Stem*>(m)) s->joinAll(&key); else mix::join(mix::nodeOf(m), &key);
		ms.push_back(m);
		return m;
	}
	static void leave(Module* m) { if (Stem* s = dynamic_cast<Stem*>(m)) s->leaveAll(); else mix::leave(mix::nodeOf(m)); }
	void remove(Module* m) { leave(m); mix::drop(ms, m); delete m; }
	void wire(Module* f, int o, Module* t, int i) { t->inputs[i].channels = 1; wires.push_back({&f->outputs[o], &t->inputs[i]}); }
	void frame(bool backwards = false) {
		if (feed) feed();
		if (backwards) for (size_t i = ms.size(); i--;) ms[i]->process(a);
		else for (Module* m : ms) m->process(a);
		for (Wire& w : wires) w.i->setVoltage(w.o->getVoltage());
		a.frame++;
	}
	void run(int n) { for (int i = 0; i < n; i++) frame(); }
};
static Stem* stem(Rig& g, float l, float r = NAN) {
	Stem* s = g.add<Stem>();
	s->inputs[Stem::L_INPUT].channels = 1; s->inputs[Stem::L_INPUT].setVoltage(l);
	if (!std::isnan(r)) { s->inputs[Stem::R_INPUT].channels = 1; s->inputs[Stem::R_INPUT].setVoltage(r); }
	return s;
}
static float L(Desk* d) { return d->outputs[Desk::L_OUTPUT].getVoltage(); }
static float R(Desk* d) { return d->outputs[Desk::R_OUTPUT].getVoltage(); }
static bool near(float a, float b, float e = 2e-3f) { return std::fabs(a - b) < e; }

static void levels() {
	printf("levels, pan and mute\n");
	Rig g; Desk* d = g.add<Desk>();
	Stem* a = stem(g, 1.f); Stem* b = stem(g, 0.5f, -2.f);
	g.run(3000);
	check(near(L(d), 1.5f) && near(R(d), -1.f), string::f("a new Stem and Desk pass the sound at unity: %.4f %.4f", L(d), R(d)));
	b->params[Stem::MUTE_PARAM].setValue(1.f); g.run(5000);
	check(near(L(d), 1.f) && near(R(d), 1.f), "MUTE takes one out");
	float p = 0.f, lo = 9.f, hi = 0.f;
	for (int i = -10; i <= 10; i++) {
		a->params[Stem::PAN_PARAM].setValue(i * 0.1f); g.run(5000);
		p = L(d) * L(d) + R(d) * R(d); lo = std::min(lo, p); hi = std::max(hi, p);
	}
	check(near(lo, 2.f, 5e-3f) && near(hi, 2.f, 5e-3f), "a mono Stem has the same power at every PAN");
	check(L(d) == 0.f && near(R(d), std::sqrt(2.f)), "and fully right there is nothing on the left");
	b->params[Stem::MUTE_PARAM].setValue(0.f); a->params[Stem::MUTE_PARAM].setValue(1.f);
	b->params[Stem::PAN_PARAM].setValue(-1.f); g.run(5000);
	check(near(L(d), 0.5f) && near(R(d), 0.f), "a stereo Stem's PAN turns the other side down");
	b->params[Stem::PAN_PARAM].setValue(0.f);
	b->inputs[Stem::LEVEL_INPUT].channels = 1; b->inputs[Stem::LEVEL_INPUT].setVoltage(5.f); g.run(5000);
	check(near(L(d), 0.25f), "LEVEL CV at 5 V is half");
	b->inputs[Stem::LEVEL_INPUT].setVoltage(-3.f); g.run(5000);
	check(L(d) == 0.f, "and below 0 V is silence");
	b->inputs[Stem::LEVEL_INPUT].setVoltage(10.f); d->params[Desk::LEVEL_PARAM].setValue(std::sqrt(2.f)); g.run(5000);
	check(near(L(d), 1.f), "the Desk's LEVEL at the top is +6 dB");
	b->inputs[Stem::L_INPUT].channels = 3;
	for (int c = 0; c < 3; c++) b->inputs[Stem::L_INPUT].setVoltage(1.f, c);
	g.run(10);
	check(near(L(d), 6.f), "a poly cable is summed");
}

static void latency() {
	printf("delay\n");
	for (int back = 0; back < 2; back++) {
		Rig g; Desk* d = g.add<Desk>(); Stem* a = stem(g, 0.f); g.run(100);
		a->inputs[0].setVoltage(5.f); int n = 0;
		while (L(d) < 1.f && n < 100) { g.frame(back); n++; }
		check(n == 2, string::f("Stem to Desk is one sample, whichever is processed first (heard in frame %d)", n));
	}
}

static void sends() {
	printf("sends\n");
	Rig g; Desk* main = g.add<Desk>(); Desk* sub = g.add<Desk>();
	check(sub->want == main->uid && !main->want, "the first Desk goes nowhere, the second goes to it");
	Stem* s = stem(g, 2.f); s->want = sub->uid;
	Return* hall = g.add<Return>(); hall->want = main->uid;
	s->params[Stem::SEND_PARAM].setValue(1.f); g.run(6000);
	auto out = [&]() { return hall->outputs[Return::L_OUTPUT].getVoltage(); };
	check(near(out(), 2.f) && near(L(sub), 2.f) && near(L(main), 2.f), "a submix's send reaches the main Desk's Return, and its sound the main Desk");
	sub->params[Desk::LEVEL_PARAM].setValue(std::sqrt(0.5f)); g.run(6000);
	check(near(out(), 1.f), "turning the submix down turns the send down");
	s->params[Stem::PRE_PARAM].setValue(1.f); g.run(6000);
	check(near(out(), 2.f), "but not with PRE on");
	s->params[Stem::LEVEL_PARAM].setValue(0.f); g.run(6000);
	check(near(out(), 2.f) && L(main) == 0.f, "PRE sends with the Stem's LEVEL at zero");
	sub->params[Desk::MUTE_PARAM].setValue(1.f); g.run(6000);
	check(out() == 0.f, "muting the submix stops it too");
	sub->params[Desk::MUTE_PARAM].setValue(0.f);
	Return* own = g.add<Return>(); own->want = sub->uid; g.run(6000);
	check(near(own->outputs[0].getVoltage(), 2.f) && out() == 0.f, "a submix with a Return of its own keeps the send");
	own->inputs[Return::L_INPUT].channels = 1; own->inputs[Return::L_INPUT].setVoltage(3.f); g.run(6000);
	check(near(L(sub), 1.5f) && near(R(sub), 1.5f) && near(L(main), 1.5f), "and what comes back goes through the submix's LEVEL");
	own->params[Return::SEND_PARAM].setValue(1.f); g.run(6000);
	check(own->outputs[0].getVoltage() == 0.f && near(out(), 2.f), "changing it to B gives A back to the main Desk's Return");
	g.remove(own); g.run(100);
	check(near(out(), 2.f) && L(sub) == 0.f, "deleting a Return leaves the rest as it was");
}

static void links() {
	printf("links\n");
	Rig g; Desk* a = g.add<Desk>(); Desk* b = g.add<Desk>(); Desk* c = g.add<Desk>();
	Stem* s = stem(g, 1.f); s->want = c->uid; c->want = b->uid; g.run(3000);
	check(near(L(a), 1.f) && near(L(b), 1.f) && near(L(c), 1.f), "a submix in a submix");
	// a jump would be 1 V: the largest step while the link moves
	b->want = 0; g.run(3000);
	float was = L(a), step = 0.f;
	s->want = a->uid;
	for (int i = 0; i < 3000; i++) { g.frame(); step = std::max(step, std::fabs(L(a) - was)); was = L(a); }
	check(near(L(a), 1.f) && L(c) == 0.f && step < 0.01f, string::f("moving a Stem to another Desk fades out and in (largest step %.4f V)", step));
	a->want = c->uid; c->want = b->uid; b->want = a->uid; g.run(3000);
	check(!a->net->parentOf(a, false) && !a->net->parentOf(b, false) && std::isfinite(L(a)) && near(L(a), 1.f), "a ring of Desks goes nowhere instead of round and round");
	a->want = 0; b->want = a->uid; c->want = b->uid; s->want = c->uid; g.run(3000);
	uint64_t cu = c->uid; json_t* j = c->dataToJson();
	g.remove(c); g.run(3000);
	check(near(L(a), 1.f) && L(b) == 0.f, "a Stem whose Desk is deleted goes to the main one");
	Desk* c2 = new Desk; c2->dataFromJson(j); g.add<Desk>(c2); json_decref(j); g.run(3000);
	check(c2->uid == cu && near(L(c2), 1.f) && near(L(b), 1.f), "and back when the delete is undone");
	// pasting a submix with its Stem into the same patch
	json_t* dj = c2->dataToJson(); json_t* sj = s->dataToJson();
	Stem* s3 = new Stem; s3->dataFromJson(sj); s3->inputs[0].channels = 1; s3->inputs[0].setVoltage(4.f); g.add<Stem>(s3);
	Desk* c3 = new Desk; c3->dataFromJson(dj); g.add<Desk>(c3);
	json_decref(s3->dataToJson());             // Rack saves each pasted module for undo, at once
	g.run(3000);
	check(c3->uid != c2->uid && near(L(c3), 4.f) && near(L(c2), 1.f) && near(L(b), 5.f), "a pasted Stem goes to the Desk pasted with it, and both to the same place as before");
	Stem* s4 = new Stem; s4->dataFromJson(sj); s4->inputs[0].channels = 1; s4->inputs[0].setVoltage(2.f); g.add<Stem>(s4);
	json_decref(s4->dataToJson()); g.run(3000);
	check(near(L(c2), 3.f), "a Stem duplicated on its own stays with the original's Desk");
	c3->dataFromJson(dj);
	check(c3->uid != c2->uid, "a preset does not give a Desk another Desk's number");
	json_decref(dj); json_decref(sj);
	Rig other; Desk* o = other.add<Desk>(); other.run(100);
	check(L(o) == 0.f, "another engine's patch hears none of it");
	Rig none; Stem* lone = stem(none, 1.f); none.run(100);
	check(true, "a Stem with no Desk runs");
}

static void solos() {
	printf("solo\n");
	Rig g; Desk* main = g.add<Desk>(); Desk* sub = g.add<Desk>(); Desk* apart = g.add<Desk>(); apart->want = 0;
	Stem* a = stem(g, 1.f); Stem* b = stem(g, 2.f); Stem* c = stem(g, 4.f); Stem* d = stem(g, 0.5f); Stem* e = stem(g, 3.f);
	c->want = sub->uid; d->want = sub->uid; e->want = apart->uid;
	Return* r = g.add<Return>(); r->want = main->uid; for (Stem* s : {a, b, c}) s->params[Stem::SEND_PARAM].setValue(1.f);
	b->params[Stem::PRE_PARAM].setValue(1.f);
	auto on = [&](Module* m, int p, float v) { m->params[p].setValue(v); g.run(4000); };
	auto send = [&]() { return r->outputs[Return::L_OUTPUT].getVoltage(); };
	g.run(4000); check(near(L(main), 7.5f) && near(send(), 7.f), "nothing soloed: everything is heard");
	on(a, Stem::SOLO_PARAM, 1.f); check(near(L(main), 1.f) && near(send(), 1.f) && b->silenced, "one Stem soloed: only it is heard, and only it reaches the Return, PRE or not");
	check(near(L(apart), 3.f), "a mixer of its own is not touched");
	r->inputs[Return::L_INPUT].channels = 1; r->inputs[Return::L_INPUT].setVoltage(0.25f); g.run(4000); check(near(L(main), 1.25f), "what comes back at the Return is still heard"); r->inputs[Return::L_INPUT].setVoltage(0.f);
	on(c, Stem::SOLO_PARAM, 1.f); check(near(L(main), 5.f), "a second one, in a submix, joins it");
	on(c, Stem::MUTE_PARAM, 1.f); check(near(L(main), 1.f), "MUTE wins over SOLO"); on(c, Stem::MUTE_PARAM, 0.f);
	on(a, Stem::SOLO_PARAM, 0.f); on(c, Stem::SOLO_PARAM, 0.f); on(sub, Desk::SOLO_PARAM, 1.f);
	check(near(L(main), 4.5f), "a submix soloed: all of its Stems, and no others");
	on(sub, Desk::SOLO_PARAM, 0.f); on(main, Desk::SOLO_PARAM, 1.f); check(near(L(main), 7.5f), "the main Desk's own SOLO silences nothing"); on(main, Desk::SOLO_PARAM, 0.f);
	on(b, Stem::SOLO_PARAM, 1.f); check(near(L(main), 2.f) && main->soloLit, "the main Desk's light is on while something is soloed");
	{ Module::BypassEvent ev; b->onBypass(ev); std::vector<Module*> all = g.ms; mix::drop(g.ms, (Module*)b); g.run(4000); check(near(L(main), 5.5f) && !main->soloLit, "bypassing a soloed Stem lets the rest through"); g.ms = all; }
	g.run(4000); check(near(L(main), 2.f), "and back");
	{ // a submix that keeps its SOLOs to itself: a 1, b 2 in the main mix, c 4 and d 0.5 in the submix, f 8 in a submix of that
		Rig h; Desk* m = h.add<Desk>(); Desk* s1 = h.add<Desk>(); Desk* s2 = h.add<Desk>(); s2->want = s1->uid;
		Stem* a = stem(h, 0.1f); Stem* b = stem(h, 0.2f); Stem* c = stem(h, 0.4f); Stem* d = stem(h, 0.8f); Stem* f = stem(h, 1.6f); Stem* k = stem(h, 3.2f);
		c->want = d->want = s1->uid; f->want = k->want = s2->uid;
		auto set = [&](std::vector<Module*> v) { for (Module* x : h.ms) if (dynamic_cast<Stem*>(x)) x->params[Stem::SOLO_PARAM].setValue(0.f); else if (dynamic_cast<Desk*>(x)) x->params[Desk::SOLO_PARAM].setValue(0.f);
			for (Module* x : v) x->params[dynamic_cast<Stem*>(x) ? (int)Stem::SOLO_PARAM : (int)Desk::SOLO_PARAM].setValue(1.f); h.run(4000); return L(m); };
		auto local = [&](Desk* x, bool on) { x->soloLocal = on; x->net->changed(); };
		check(near(set({}), 6.3f) && near(set({c}), 0.4f), "a Stem in a submix silences the whole mixer, as it is by default");
		local(s1, true);
		check(near(set({c}), 0.7f) && near(L(s1), 0.4f), "set to the submix only: the main mix plays on, and the submix is just that Stem");
		check(m->soloLit, "  and the main Desk's light still says something is soloed");
		check(near(set({f}), 1.9f), "from a submix inside that one, it reaches up to the one that is set");
		check(near(set({a}), 0.1f) && near(set({a, c}), 0.1f), "a SOLO in the main mix still silences the submix, whatever is soloed inside it");
		check(near(set({s1}), 6.0f) && near(set({s1, c}), 0.4f), "the submix's own SOLO silences the rest of the main mix, and works with one inside");
		check(near(set({s2}), 5.1f), "a submix soloed inside it stays inside it");
		local(s2, true); check(near(set({f, c}), 0.7f) && near(set({f}), 3.1f) && near(set({f, s2}), 1.9f), "both set: each keeps to its own");
		json_t* j = s1->dataToJson(); Desk t; t.dataFromJson(j); json_decref(j); j = m->dataToJson(); bool plain = !json_object_get(j, "soloLocal"); json_decref(j);
		check(t.soloLocal && plain, "it is saved, and only when it is set");
		s1->want = 0; check(near(set({c}), 0.3f), "made a main Desk of its own, a SOLO in it leaves the other mixer alone"); check(near(L(s1), 0.4f), "  and its SOLO works in its own mixer");
	}
	b->want = apart->uid; g.run(4000); check(near(L(main), 5.5f) && near(L(apart), 2.f), "moved to another mixer, it solos there instead");
	g.remove(b); g.run(4000); check(near(L(apart), 3.f), "deleting it ends the solo");
	float was = L(main), step = 0.f; a->params[Stem::SOLO_PARAM].setValue(1.f);
	for (int i = 0; i < 4000; i++) { g.frame(); step = std::max(step, std::fabs(L(main) - was)); was = L(main); }
	check(step < 0.03f, string::f("pressing SOLO makes no jump (largest step %.4f V for a 4.5 V change)", step));
}

static void lanesTest() {
	printf("lanes\n");
	Rig g; Desk* main = g.add<Desk>(); Desk* sub = g.add<Desk>(); Stem* s = stem(g, 1.f); Stem* other = stem(g, 0.5f);
	auto in = [&](int i, float v) { s->inputs[Stem::inp(Stem::L_INPUT, i)].channels = 1; s->inputs[Stem::inp(Stem::L_INPUT, i)].setVoltage(v); };
	auto set = [&](int id, int i, float v) { s->params[Stem::par(id, i)].setValue(v); g.run(4000); };
	std::set<int> ids; for (int i = 0; i < ST_MAX; i++) for (int k = 0; k < Stem::PARAMS_LEN; k++) ids.insert(Stem::par(k, i));
	check((int)ids.size() == Stem::PARAMS_LEN * ST_MAX && *ids.rbegin() == Stem::PARAMS_LEN * ST_MAX - 1 && Stem::par(Stem::SOLO_PARAM, 0) == Stem::SOLO_PARAM, "every control of every lane has a number of its own");
	in(1, 2.f); in(2, 4.f); g.run(4000); check(near(L(main), 1.5f), "a new Stem has one lane, and the others are silent");
	s->setLanes(3); g.run(4000); check(near(L(main), 7.5f), "three lanes are heard");
	set(Stem::MUTE_PARAM, 1, 1.f); check(near(L(main), 5.5f), "each has its own MUTE"); set(Stem::MUTE_PARAM, 1, 0.f);
	set(Stem::LEVEL_PARAM, 2, std::sqrt(0.5f)); check(near(L(main), 5.5f), "and its own LEVEL"); set(Stem::LEVEL_PARAM, 2, 1.f);
	set(Stem::SOLO_PARAM, 1, 1.f); check(near(L(main), 2.f) && s->silenced && !s->strip(1)->silenced, "SOLO on a lane silences the lanes beside it"); set(Stem::SOLO_PARAM, 1, 0.f);
	s->strip(2)->want = sub->uid; g.run(4000); check(near(L(sub), 4.f) && near(L(main), 7.5f), "a lane can go to another Desk");
	Return* r = g.add<Return>(); r->want = main->uid; set(Stem::SEND_PARAM, 1, 1.f); check(near(r->outputs[Return::L_OUTPUT].getVoltage(), 2.f), "its sends reach the Return");
	r->name = "Hall"; check(s->paramQuantities[Stem::par(Stem::SEND_PARAM, 1)]->getLabel() == "Send A, lane 2, to Hall" && s->paramQuantities[Stem::SEND_PARAM + 1]->getLabel() == "Send B (no Return for it yet)", s->paramQuantities[Stem::par(Stem::SEND_PARAM, 1)]->getLabel());
	check(s->least() == 3, "it cannot be made narrower than its last cable");
	s->strip(1)->name = "Snare"; set(Stem::SOLO_PARAM, 2, 1.f); s->inputs[Stem::inp(Stem::L_INPUT, 2)].channels = 0; check(s->least() == 2, "until the cable is out");
	s->setLanes(2); g.run(4000); check(near(L(main), 3.5f) && !main->soloLit, "closing a lane ends its solo");
	json_t* j = s->dataToJson(); json_t* d = j;
	Stem* t = new Stem; t->dataFromJson(d); check(t->lanes == 2 && t->opened == 3 && t->strip(1)->name == "Snare" && t->strip(2)->want == sub->uid, "lanes, names and Desks are saved, a closed one's too"); delete t;
	Stem* o = new Stem; json_t* old = json_pack("{s:s}", "name", "Kick"); o->dataFromJson(old); check(o->lanes == 1 && o->name == "Kick", "data saved before there were lanes loads as one"); delete o; json_decref(old);
	// a submix pasted with a Stem whose second lane goes to it
	s->strip(1)->want = sub->uid; json_t* sj = s->dataToJson(); json_t* dj = sub->dataToJson();
	Stem* s2 = new Stem; s2->dataFromJson(sj); Desk* sub2 = new Desk; sub2->dataFromJson(dj); g.add<Stem>(s2); g.add<Desk>(sub2); main->net->settle(); g.run(10);
	check(sub2->uid != sub->uid && s2->strip(1)->want == sub2->uid && s2->want == s->want && s->strip(1)->want == sub->uid, "pasted with its Desk, a lane goes to the copy");
	json_decref(sj); json_decref(dj); json_decref(j);
	{ Module::BypassEvent ev; s->params[Stem::par(Stem::SOLO_PARAM, 1)].setValue(1.f); g.run(4000); s->onBypass(ev); check(!s->strip(1)->solo, "a bypass ends every lane's solo"); }
	g.remove(s); g.run(4000); check(near(L(main), 0.5f) && main->net->stems.size() == 2u * ST_MAX, "deleted, all of its lanes leave"); (void)other;
}

static double toneOut(Rig& g, Desk* d, Stem* s, float hz, float amp, int settle = 48000) {
	double sum = 0.0;
	for (int i = 0; i < settle + 48000; i++) {
		s->inputs[0].setVoltage(amp * (float)std::sin(2.0 * M_PI * hz * (double)g.a.frame / 48000.0));
		g.frame();
		if (i >= settle) sum += (double)L(d) * L(d);
	}
	return std::sqrt(sum / 24000.0);
}
static void booth() {
	printf("Booth\n");
	Rig g; Desk* d = g.add<Desk>(); Stem* s = stem(g, 0.f); Booth* f = g.add<Booth>(); Booth* f2 = g.add<Booth>();
	auto set = [&](int p, float v) { f->params[p].setValue(v); };
	set(Booth::THRESH_PARAM, 0.f); set(Booth::RATIO_PARAM, 0.f);
	check(std::fabs(db(toneOut(g, d, s, 440.f, 5.f) / 5.f)) < 0.01f, "at 1:1 and FILTER in the middle the mix is unchanged");
	set(Booth::FILTER_PARAM, -0.6f);
	float lo = db(toneOut(g, d, s, 100.f, 5.f) / 5.f), hi = db(toneOut(g, d, s, 6000.f, 5.f) / 5.f);
	check(std::fabs(lo) < 1.f && hi < -30.f, string::f("FILTER left is a lowpass: 100 Hz %.1f dB, 6 kHz %.1f dB", lo, hi));
	set(Booth::FILTER_PARAM, 0.7f);
	lo = db(toneOut(g, d, s, 100.f, 5.f) / 5.f); hi = db(toneOut(g, d, s, 12000.f, 5.f) / 5.f);
	check(lo < -30.f && std::fabs(hi) < 1.f, string::f("FILTER right is a highpass: 100 Hz %.1f dB, 12 kHz %.1f dB", lo, hi));
	set(Booth::FILTER_PARAM, 0.f);
	set(Booth::THRESH_PARAM, -20.f); set(Booth::RATIO_PARAM, std::log(4.f) / std::log(20.f)); set(Booth::ATTACK_PARAM, 0.3f); set(Booth::RELEASE_PARAM, 1.f);
	for (float in : {-30.f, -10.f, 0.f}) {
		float a = 10.f * std::pow(10.f, in / 20.f), got = db(toneOut(g, d, s, 1000.f, a, 144000) / 10.f), want = in <= -20.f ? in : -20.f + (in + 20.f) / 4.f;
		check(std::fabs(got - want) < 0.5f, string::f("-20 dB at 4:1: %.0f dB in, %.1f dB out (%.1f expected)", in, got, want));
	}
	// attack and release, on the reduction itself
	s->inputs[0].setVoltage(0.f); g.run(240000);
	set(Booth::ATTACK_PARAM, 2.f / 3.f); set(Booth::RELEASE_PARAM, std::log(15.f) / std::log(100.f)); g.run(100);
	s->inputs[0].setVoltage(10.f); int n = 0;
	while (f->red < 15.f * 0.632f && n < 48000) { g.frame(); n++; }
	check(std::fabs(n / 48.f - 10.f) < 1.f, string::f("ATTACK 10 ms: 63%% there in %.1f ms", n / 48.f));
	g.run(9600); s->inputs[0].setVoltage(0.f); n = 0;
	while (f->red > 15.f * 0.368f && n < 96000) { g.frame(); n++; }
	check(n / 48.f > 140.f && n / 48.f < 185.f, string::f("RELEASE 150 ms: 63%% back in %.0f ms", n / 48.f));
	// sidechain
	s->inputs[0].setVoltage(0.05f); f->inputs[Booth::SIDE_INPUT].channels = 1; f->inputs[Booth::SIDE_INPUT].setVoltage(10.f); g.run(48000);
	check(std::fabs(db(L(d) / 0.05f) + 15.f) < 0.3f, "SIDECHAIN turns a quiet mix down");
	f->inputs[Booth::SIDE_INPUT].channels = 0; f->inputs[Booth::SIDE_INPUT].setVoltage(0.f);
	check(!f2->first && f->first, "a second Booth on the same Desk does nothing");
	// the limiter
	set(Booth::THRESH_PARAM, 0.f); set(Booth::RATIO_PARAM, 0.f); set(Booth::LIMIT_PARAM, 1.f); g.run(48000);
	d->params[Desk::LEVEL_PARAM].setValue(std::sqrt(2.f));
	std::mt19937 rng(1); std::uniform_real_distribution<float> u(-10.f, 10.f); float top = 0.f;
	for (int i = 0; i < 480000; i++) { s->inputs[0].setVoltage(i % 9000 < 4000 ? u(rng) : 0.3f * u(rng)); g.frame(); if (i > 4800) top = std::max(top, std::fabs(L(d))); }
	check(top < 10.f, string::f("LIMIT with noise 6 dB over: %.2f V at most", top));
	d->params[Desk::LEVEL_PARAM].setValue(1.f);
	float was = 0.f, step = 0.f; int64_t n0 = g.a.frame;
	for (int i = 0; i < 40000; i++) {
		if (i % 4000 == 2000) set(Booth::LIMIT_PARAM, (i / 4000) & 1);
		s->inputs[0].setVoltage(3.f * std::sin(0.0131f * (g.a.frame - n0))); g.frame();
		if (i > 100) step = std::max(step, std::fabs(L(d) - was));
		was = L(d);
	}
	check(step < 0.0131f * 3.f + 6.f * std::sin(0.0131f * 32.f) / 240.f * 1.02f, string::f("switching LIMIT is a 5 ms crossfade, no jump (largest step %.4f V)", step));
	s->inputs[0].setVoltage(3.f);
	set(Booth::LIMIT_PARAM, 0.f); g.run(3000);
	g.remove(f); g.remove(f2); g.run(100);
	check(near(L(d), 3.f), "with no Booth the Desk uses its own mix");
}

struct Wav { int fmt = 0, ch = 0, sr = 0, bits = 0; uint32_t data = 0; std::vector<uint8_t> b;
	float at(size_t i) const { size_t s = bits / 8; const uint8_t* p = &b[44 + i * s];
		if (bits == 32) { float f; memcpy(&f, p, 4); return f; }
		int32_t v = 0; for (size_t k = 0; k < s; k++) v |= (int32_t)p[k] << (8 * (4 - s + k)); return v / 2147483648.f; } };
static Wav load(const std::string& p) {
	Wav w; std::vector<uint8_t> b = system::readFile(p); w.b = b;
	auto u = [&](int i, int n) { uint32_t v = 0; for (int k = 0; k < n; k++) v |= (uint32_t)b[i + k] << (8 * k); return v; };
	if (b.size() < 44) return w;
	w.fmt = u(20, 2); w.ch = u(22, 2); w.sr = u(24, 4); w.bits = u(34, 2); w.data = u(40, 4);
	return w;
}
static void recording(const std::string& dir) {
	printf("recording\n");
	system::removeRecursively(dir);
	auto files = [&]() { std::vector<std::string> v = system::getEntries(dir); std::sort(v.begin(), v.end()); return v; };
	for (int bits : {16, 24, 32}) {
		Rig g(44100.f); Desk* d = g.add<Desk>(); Stem* s = stem(g, 0.f, 0.f);
		d->rec.dir = dir; d->rec.base = sfs::WavRecorder::clean("A/B: mix? "); d->rec.bits = bits; d->rec.run();
		std::vector<float> want;
		auto tick = [&](int n, bool keep) { for (int i = 0; i < n; i++) {
			s->inputs[0].setVoltage(6.f * std::sin(0.03f * g.a.frame)); s->inputs[1].setVoltage(-3.f * std::sin(0.011f * g.a.frame));
			g.frame(); if (keep) { want.push_back(L(d)); want.push_back(R(d)); }
			if (i % 20000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(15)); } };
		tick(5000, false);
		d->params[Desk::REC_PARAM].setValue(1.f); tick(1000, true); d->params[Desk::REC_PARAM].setValue(0.f); tick(150000, true);
		bool lit = d->rec.on;
		d->params[Desk::REC_PARAM].setValue(1.f); tick(1, false); bool off = !d->rec.on; tick(100, false);
		d->rec.finish();
		std::vector<std::string> fs = files();
		check(lit && off && fs.size() == 1, string::f("%d-bit: REC starts, REC stops, one file", bits));
		if (fs.empty()) continue;
		if (bits == 16) printf("        %s\n", system::getFilename(fs[0]).c_str());
		Wav w = load(fs[0]);
		float err = 0.f;
		if (w.data / (2 * bits / 8) == want.size() / 2) for (size_t i = 0; i < want.size(); i++) err = std::max(err, std::fabs(w.at(i) * 10.f - want[i])); else err = 99.f;
		check(w.sr == 44100 && w.ch == 2 && w.bits == bits && w.fmt == (bits == 32 ? 3 : 1) && w.b.size() == 44 + w.data && err < (bits == 16 ? 2e-3f : 1e-5f),
			string::f("        every sample is there, %.6f V off at most", err));
		system::removeRecursively(dir);
	}
	{
		Rig g; Desk* d = g.add<Desk>(); Stem* s = stem(g, 1.f);
		d->rec.dir = dir; d->rec.base = "gate"; d->rec.maxBytes = 6 * 30000; d->rec.run();
		d->inputs[Desk::REC_INPUT].channels = 1;
		for (int k = 0; k < 3; k++) { d->inputs[Desk::REC_INPUT].setVoltage(10.f); g.run(k ? 4800 : 70000); d->inputs[Desk::REC_INPUT].setVoltage(0.f); g.run(480); }
		d->rec.finish();
		std::vector<std::string> fs = files(); size_t tot = 0;
		for (const std::string& f : fs) tot += load(f).data / 6;
		check(fs.size() == 5 && tot == 79600, string::f("REC GATE: three takes at once, the long one split at the size limit (%d files, %d frames)", (int)fs.size(), (int)tot));
		system::removeRecursively(dir);
	}
	{
		Rig g; Desk* d = g.add<Desk>(); Stem* s = stem(g, 1.f);
		d->rec.dir = "/dev/null/no"; d->rec.base = "x"; d->rec.run(); g.run(10);
		d->params[Desk::REC_PARAM].setValue(1.f); g.run(4800); std::this_thread::sleep_for(std::chrono::milliseconds(300));
		check(!d->rec.error.empty(), "a folder that cannot be written to is reported: " + d->rec.error);
		d->rec.finish();
	}
	{
		// what is on the disk while it is still recording
		Rig g; Desk* d = g.add<Desk>(); Stem* s = stem(g, 1.f);
		d->rec.dir = dir; d->rec.base = "live"; d->rec.run(); g.run(10);
		d->params[Desk::REC_PARAM].setValue(1.f); g.run(200000); std::this_thread::sleep_for(std::chrono::milliseconds(300));
		std::vector<std::string> fs = files(); Wav w = fs.empty() ? Wav() : load(fs[0]);
		check(w.data >= 6 * 140000, string::f("after 4.2 s the file on the disk already plays %.1f s", w.data / 6 / 48000.f));
		d->rec.stop(); mix::leave(d); mix::drop(g.ms, (Module*)d); delete d;
		w = load(files()[0]);
		check(w.data == 6 * 200000, "deleting the Desk while it records finishes the file");
	}
	system::removeRecursively(dir);
}

static void threads(int frames) {
	printf("many modules on four threads\n");
	auto build = [](Rig& g, std::vector<Desk*>& ds) {
		for (int i = 0; i < 4; i++) ds.push_back(g.add<Desk>());
		for (int i = 0; i < 24; i++) { Stem* s = stem(g, 0.1f * i, -0.07f * i); s->want = ds[i % 4]->uid; s->params[Stem::SEND_PARAM + i % 3].setValue(0.5f); }
		for (int i = 0; i < 3; i++) { Return* r = new Return; r->params[Return::SEND_PARAM].setValue(i); g.add<Return>(r); r->want = ds[i == 2]->uid; g.wire(r, 0, r, 0); }
		Booth* f = g.add<Booth>(); f->want = ds[0]->uid;
	};
	Rig a, b; std::vector<Desk*> da, dbv; build(a, da); build(b, dbv);
	for (size_t i = 0; i < a.ms.size(); i++) if (mix::DeskNode* d = dynamic_cast<mix::DeskNode*>(a.ms[i])) d->colour = 0;
	const int T = 4; std::atomic<int> next{0}, done{0}; std::atomic<int> go{0}; bool quit = false;
	std::vector<std::thread> th;
	auto work = [&]() { int i; while ((i = next++) < (int)b.ms.size()) b.ms[i]->process(b.a); };
	for (int t = 1; t < T; t++) th.emplace_back([&]() { int seen = 0; while (true) { while (go.load() == seen) std::this_thread::yield(); seen++; if (quit) return; work(); done++; } });
	bool same = true;
	for (int f = 0; f < frames; f++) {
		if (f % 2000 == 1000) for (int i = 0; i < 24; i += 5) {      // the user moving Stems about
			uint64_t to = (f / 2000 + i) % 4;
			dynamic_cast<Stem*>(a.ms[4 + i])->want = da[to]->uid; dynamic_cast<Stem*>(b.ms[4 + i])->want = dbv[to]->uid;
		}
		if (f % 2000 == 1500) for (Rig* q : {&a, &b}) { Stem* s = dynamic_cast<Stem*>(q->ms[5]); s->inputs[Stem::inp(0, 1)].channels = 1; s->inputs[Stem::inp(0, 1)].setVoltage(0.7f); s->setLanes(1 + (f / 2000) % 3); }
		a.frame();
		next = 0; done = 0; go++; work(); while (done.load() < T - 1) std::this_thread::yield();
		for (Rig::Wire& w : b.wires) w.i->setVoltage(w.o->getVoltage());
		b.a.frame++;
		// a changed list is picked up in this frame or the next, depending on the order
		if (f % 2000 < 1000 || f % 2000 > 1600) same &= near(L(da[0]), L(dbv[0]), 1e-4f);
	}
	quit = true; go++;
	for (std::thread& t : th) t.join();
	check(same, "the same output as on one thread");
}

static void cost() {
	printf("cost at 48 kHz, everything together\n");
	{ Rig g; g.add<Desk>(); Stem* s = stem(g, 1.f); for (int i = 0; i < ST_MAX; i++) s->inputs[Stem::inp(Stem::L_INPUT, i)].channels = 1; s->setLanes(ST_MAX); g.add<Return>(); g.run(48000);
	  auto t0 = std::chrono::steady_clock::now(); g.run(480000);
	  printf("         1 Stem of 8 lanes, a Desk, a Return: %.2f%% of a core\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / 10.0 * 100.0); }
	for (int n : {1, 8, 32}) for (int fin = 0; fin < 2; fin++) {
		Rig g; g.add<Desk>();
		for (int i = 0; i < n; i++) stem(g, 1.f)->params[Stem::SEND_PARAM].setValue(0.5f);
		g.add<Return>(); if (fin) g.add<Booth>();
		g.run(48000);
		auto t0 = std::chrono::steady_clock::now();
		g.run(480000);
		printf("        %2d Stems, a Desk, a Return%s: %.2f%% of a core\n", n, fin ? ", a Booth" : "",
			std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / 10.0 * 100.0);
	}
}

int main(int argc, char** argv) {
	random::init(); system::init();
	if (argc > 1 && !strcmp(argv[1], "threads")) { threads(6000); return fails; }
	levels(); latency(); sends(); links(); solos(); lanesTest(); booth();
	recording(std::string(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") + "/sfs-desk-test");
	threads(40000); cost();
	printf("%d failures\n", fails);
	return fails;
}
