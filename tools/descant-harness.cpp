// Drives the real Descant (src/descant.cpp compiled as it is, against libRack).
//
//   R="/Applications/VCV Rack 2 Pro.app/Contents/Resources"
//   clang++ -std=c++11 -O2 -w -DARCH_MAC -I ../Rack-SDK/include -I ../Rack-SDK/dep/include \
//     tools/descant-harness.cpp -o /tmp/dc -L"$R" -lRack -Wl,-headerpad_max_install_names
//   install_name_tool -change libRack.dylib "$R/libRack.dylib" /tmp/dc && /tmp/dc
//
// The rules of the counterpoint itself are checked by tools/descant-proto.cpp.
#include "../src/descant.cpp"
#include <cstdio>
#include <set>
rack::plugin::Plugin* pluginInstance = nullptr;

typedef Descant M;
static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const std::string& what) {
	printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
	if (!ok) fails++;
}

struct On { int step; float v, vel; };          // a note that began, and on which clock
struct Rig {
	M m; Module::ProcessArgs a; int64_t n = 0;
	int per = 1200, clocks = 0, bar = 0, barShift = 0;       // bar: clocks a bar, 0 for no BAR cable
	bool worker = true;                                       // call the worker's service from here
	std::vector<On> on[DC_LINES]; bool was[DC_LINES] = {};
	int high[DC_LINES] = {}, lowMin = 1 << 30, lowNow[DC_LINES] = {};
	std::function<void(int64_t)> each;
	Rig() {
		a.sampleRate = SR; a.sampleTime = 1.f / SR; a.frame = 0;
		for (Output& o : m.outputs) sfs::previewConnect(o, 1);
		sfs::previewConnect(m.inputs[M::CLOCK_INPUT], 1);
		service(); run(64, false);
	}
	void service() { m.readKnobs(); m.serviceOnce(0.0); }
	void run(int k, bool clock = true) {
		for (int i = 0; i < k; i++) {
			if (clock) {
				int ph = (int)(phase % per);
				if (ph == 0) clocks++;
				m.inputs[M::CLOCK_INPUT].setVoltage(ph < 48 ? 10.f : 0.f);
				if (bar) {
					int64_t bp = (phase - barShift + (int64_t)per * bar) % ((int64_t)per * bar);
					m.inputs[M::BAR_INPUT].setVoltage(bp < 48 && phase - barShift >= 0 ? 10.f : 0.f);
				}
				phase++;
			}
			if (each) each(n);
			m.process(a); a.frame++; n++;
			for (int l = 0; l < DC_LINES; l++) {
				bool g = m.outputs[M::GATE_OUTPUT + l].getVoltage() > 5.f;
				if (g && !was[l]) { on[l].push_back({clocks - 1, m.outputs[M::VOCT_OUTPUT + l].getVoltage(), m.outputs[M::VEL_OUTPUT + l].getVoltage()}); if (lowNow[l] && on[l].size() > 1) lowMin = std::min(lowMin, lowNow[l]); lowNow[l] = 0; }
				if (!g) lowNow[l]++; else high[l]++;
				was[l] = g;
			}
			if (worker && n % 200 == 0) m.serviceOnce(n / (double)SR);
		}
	}
	int64_t phase = 0;
	void steps(int k) { run(k * per); }
	void clear() { for (auto& o : on) o.clear(); }
	// what line l should have played over clocks [c0, c0 + k), the sequence starting on clock 0
	bool plays(int l, const DcLines& L, int c0, int k) {
		std::vector<On> want;
		for (int c = c0; c < c0 + k; c++) {
			int t = c % m.seq.len;
			if (!l) { if (m.seq.st[t].len) want.push_back({c, sfs::busSnap(m.seq.st[t].pitch, m.sc) / 12.f, m.seq.st[t].vel * 0.1f}); }
			else if (L.at[l - 1][t].len) want.push_back({c, L.at[l - 1][t].semis / 12.f, L.at[l - 1][t].vel * 10.f});
		}
		std::vector<On> got;
		for (const On& o : on[l]) if (o.step >= c0 && o.step < c0 + k) got.push_back(o);
		if (got.size() != want.size()) { printf("      line %d: %d notes, wanted %d\n", l, (int)got.size(), (int)want.size()); return false; }
		for (size_t i = 0; i < got.size(); i++)
			if (got[i].step != want[i].step || std::fabs(got[i].v - want[i].v) > 1e-4f || std::fabs(got[i].vel - want[i].vel) > 1e-3f) {
				printf("      line %d note %d: step %d %.3f V, wanted %d %.3f V\n", l, (int)i, got[i].step, got[i].v, want[i].step, want[i].v);
				return false;
			}
		return true;
	}
};
static bool same(const IqSeq& a, const IqSeq& b, bool vel = true) {
	if (a.len != b.len) return false;
	for (int i = 0; i < a.len; i++) {
		if (a.st[i].len != b.st[i].len) return false;
		if (a.st[i].len && (std::fabs(a.st[i].pitch - b.st[i].pitch) > 0.01f || (vel && std::abs(a.st[i].vel - b.st[i].vel) > 1))) return false;
	}
	return true;
}

int main() {
	random::init();
	system::init();        // or getTime() stays at 0, and nothing is ever old enough to free
	printf("playing\n");
	{
		Rig g; DcLines L = *g.m.cur.load();
		g.steps(192);
		bool ok = true;
		for (int l = 0; l < DC_LINES; l++) ok &= g.plays(l, L, 0, 192) && !g.on[l].empty();
		check(ok, "the sequence and all three voices play as written, three times through");
		printf("        shortest time a gate is low between notes: %.2f ms\n", 1000.f * g.lowMin / SR);
		check(g.lowMin >= 47, "full-length gates go low for 1 ms before the next note");
		Rig h; h.m.gateLen = 0; h.steps(64);
		check(std::abs(h.high[0] - 48 * (int)h.on[0].size()) <= 2 * (int)h.on[0].size(), "gate length: a 1 ms trigger");
		g.m.on[1] = false; g.steps(64); g.clear(); g.steps(64);
		check(g.on[2].empty() && !g.on[1].empty() && !g.on[3].empty(), "a voice switched off is silent, and the others play on");
		Rig r; r.steps(21); r.clear();
		sfs::previewConnect(r.m.inputs[M::RESET_INPUT], 1);
		r.run(100); r.m.inputs[M::RESET_INPUT].setVoltage(10.f); r.run(100); r.m.inputs[M::RESET_INPUT].setVoltage(0.f);
		r.run(1100);
		check(r.m.pos == 0, "RESET: the next clock plays the first step");
	}
	printf("new lines\n");
	{
		Rig g; g.steps(70); DcLines a = *g.m.cur.load();
		check(!g.m.coming(), "nothing is coming until something changes");
		g.m.newReq = 1; g.steps(2);
		check(g.m.coming() && g.m.pend.load() && !g.m.pend.load()->same(a), "NEW: different lines are ready within two steps, and wait");
		DcLines b = *g.m.pend.load();
		int go = g.m.stepsToGo(), at = g.clocks - 1 + go;
		check(at == 128, string::f("the screen counts down to the phrase (%d steps, to step %d)", go, at));
		g.steps(128);
		bool ok = true;
		for (int l = 0; l < DC_LINES; l++) ok &= g.plays(l, a, 64, 64) && g.plays(l, b, 128, 64);
		check(ok, "the old lines play to the end of the phrase and the new ones from its first step");
		check(!g.m.coming(), "then nothing is coming");

		g.m.newReq = 5; g.steps(64 + 2);
		check(g.m.cur.load()->same(a), "going back brings the lines before NEW back exactly");

		Rig h; h.m.atPhrase = false; h.steps(70); a = *h.m.cur.load(); h.m.newReq = 1; h.steps(2); b = *h.m.pend.load();
		h.steps(80); ok = true;
		for (int l = 1; l < DC_LINES; l++) {
			ok &= h.plays(l, a, 64, 16);
			// a note the new lines have under way on step 80 begins there
			std::vector<On>& o = h.on[l]; DcLines::Cell c;
			for (size_t i = 0; i < o.size(); i++) if (o[i].step == 80 && !b.at[l - 1][16].len) { ok &= b.sounding(l - 1, 16, c) && std::fabs(o[i].v - c.semis / 12.f) < 1e-4f; o.erase(o.begin() + i); break; }
			ok &= h.plays(l, b, 80, 64);
		}
		check(ok, "set to BAR: the new lines come in at the next bar");

		Rig k; k.steps(70); a = *k.m.cur.load();
		k.m.params[M::RHYTHM_PARAM].setValue(4.f); k.steps(2); bool was = k.m.coming();
		k.m.params[M::RHYTHM_PARAM].setValue(1.f); k.steps(2);
		check(was && !k.m.coming() && k.m.cur.load()->same(a), "a control turned and turned back: nothing is coming");
		k.steps(1); k.run(SR * 1.2f, false);
		k.m.newReq = 1; k.run(600, false);
		check(!k.m.running && !k.m.coming() && !k.m.cur.load()->same(a), "with no clock running, new lines are taken at once");

		std::set<std::string> all; Rig u;
		for (int i = 0; i < 20; i++) {
			u.m.newReq = 1; u.run(600, false);
			std::string s; for (int v = 0; v < DC_V; v++) for (int t = 0; t < 64; t++) s += string::f("%d:%.1f ", u.m.cur.load()->at[v][t].len, u.m.cur.load()->at[v][t].semis);
			all.insert(s);
		}
		check(all.size() == 20, "NEW twenty times: twenty different sets of lines");
		DcLines one = *u.m.cur.load(); u.m.newReq = 2; u.run(600, false);
		bool v1 = false; for (int t = 0; t < 64; t++) v1 |= u.m.cur.load()->at[0][t].semis != one.at[0][t].semis || u.m.cur.load()->at[0][t].len != one.at[0][t].len;
		check(v1, "a new line for voice 1 changes voice 1");

		Rig e; sfs::previewConnect(e.m.inputs[M::NEW_INPUT], 1); uint32_t n0 = e.m.newCount;
		e.steps(4); e.m.inputs[M::NEW_INPUT].setVoltage(10.f); e.steps(4); e.m.inputs[M::NEW_INPUT].setVoltage(0.f); e.steps(1);
		e.m.params[M::NEW_PARAM].setValue(1.f); e.steps(1); e.m.params[M::NEW_PARAM].setValue(0.f); e.steps(1);
		check(e.m.newCount == n0 + 2, "the gate and the button each ask once");
	}
	printf("controls\n");
	{
		Rig g; bool ok = true;
		static const int N[3] = {5, 4, 4};
		for (int k = 0; k < 3; k++) { sfs::previewConnect(g.m.inputs[M::RHYTHM_INPUT + k], 1); g.m.params[M::RHYTHM_PARAM + k].setValue(0.f); }
		for (int k = 0; k < 3; k++) for (int s = 0; s < 7; s++) { g.m.inputs[M::RHYTHM_INPUT + k].setVoltage(s); g.run(64, false); ok &= g.m.stop[k] == std::min(s, N[k] - 1); }
		check(ok, "CV: 1 V per setting, stopping at the last");
		Rig r; r.steps(66); r.clear(); sfs::previewConnect(r.m.inputs[M::ROOT_INPUT], 1);
		DcLines L = *r.m.cur.load(); r.m.inputs[M::ROOT_INPUT].setVoltage(5.f / 12.f); r.steps(62);
		ok = !r.on[1].empty(); int kk = 0;
		for (int l = 1; l < DC_LINES; l++) for (const On& o : r.on[l]) { const DcLines::Cell& c = L.at[l - 1][o.step % 64]; ok &= std::fabs(o.v - (c.semis + 5.f) / 12.f) < 1e-4f; kk++; }
		check(ok && !r.m.coming(), "ROOT transposes every line at once and writes nothing again");
		bool in = true;
		for (int sc = 0; sc < sfs::NUM_SCALES; sc++) {
			r.m.params[M::SCALE_PARAM].setValue(sc); r.steps(1); r.clear(); r.steps(100);
			for (int l = 0; l < DC_LINES; l++) for (const On& o : r.on[l]) { float s = o.v * 12.f - 5.f; in &= std::fabs(sfs::busSnap(s, r.m.sc) - s) < 0.01f; }
		}
		check(in, "every note is in the scale from the step after SCALE changes, in all of them");
	}
	printf("BAR\n");
	{
		for (int shift : {-60, 0, 60}) {
			// the module starts five steps into the bar
			Rig g; g.bar = 16; g.barShift = shift; sfs::previewConnect(g.m.inputs[M::BAR_INPUT], 1);
			g.phase = 5 * (int64_t)g.per; g.steps(16 * 5 + 6);
			int inBar = (int)((g.phase / g.per - 1) % 16);
			check(g.m.pos % 16 == inBar && g.m.barPos == inBar && g.m.meter == 2, string::f("BAR %s its clock lines the sequence up with the bar", shift < 0 ? "just before" : shift ? "just after" : "with"));
			Rig h; h.bar = 12; h.barShift = shift; h.m.seq.setLen(48); sfs::previewConnect(h.m.inputs[M::BAR_INPUT], 1); h.steps(12 * 4 + 3);
			check(h.m.meter == 1, "  and twelve clocks a bar set it to 3/4");
		}
		Rig p; p.bar = 16; p.m.seq.setLen(24); sfs::previewConnect(p.m.inputs[M::BAR_INPUT], 1); p.steps(16 * 3 + 1);
		check(p.m.pos == 0, "a sequence that is not whole bars long is left to run against the bar");
	}
	printf("recording\n");
	{
		IqSeq want; iqParse(want, 64, "0/4 2/2 4/2 -/4 7/6 5/2 4/4 -/8 12/8 11/1 9/1 7/2 5/4 4/4 2/4 -/4 0/4");
		for (int i = 0; i < 64; i++) if (want.st[i].len) want.st[i].vel = (uint8_t)(40 + i % 5 * 10);
		for (int late = -2; late <= 2; late++) {
			Rig g; for (int i : {M::REC_VOCT_INPUT, M::REC_GATE_INPUT, M::REC_VEL_INPUT}) sfs::previewConnect(g.m.inputs[i], 1);
			sfs::previewConnect(g.m.inputs[M::ROOT_INPUT], 1); g.m.inputs[M::ROOT_INPUT].setVoltage(2.f / 12.f);
			int off = late * 220;                        // up to 37% of a step early or late
			g.each = [&](int64_t) {
				int64_t p = g.phase - 1 - off; if (p < 0) p += 64 * (int64_t)g.per;
				int t = (int)(p / g.per) % 64, n = want.noteAt(t), f = (int)(p % g.per);
				bool hi = n >= 0 && !(t == n + want.st[n].len - 1 && f > g.per - 60);
				g.m.inputs[M::REC_GATE_INPUT].setVoltage(hi ? 10.f : 0.f);
				if (n >= 0) { g.m.inputs[M::REC_VOCT_INPUT].setVoltage((want.st[n].pitch + 2.f) / 12.f); g.m.inputs[M::REC_VEL_INPUT].setVoltage(want.st[n].vel * 0.1f); }
			};
			g.steps(20); g.m.params[M::REC_PARAM].setValue(1.f); g.steps(1); g.m.params[M::REC_PARAM].setValue(0.f);
			bool wait = g.m.rec == M::REC_WAIT; g.steps(45); bool rec = g.m.rec == M::REC_ON; g.steps(64 + 12);
			check(wait && rec && g.m.rec == M::REC_OFF && same(g.m.seq, want), string::f("one pass, played %+.0f%% of a step off the clock: recorded as it was meant", 100.f * off / g.per));
		}
		Rig g; IqSeq before = g.m.seq; for (int i : {M::REC_VOCT_INPUT, M::REC_GATE_INPUT}) sfs::previewConnect(g.m.inputs[i], 1);
		g.m.params[M::REC_PARAM].setValue(1.f); g.steps(140);
		check(same(g.m.seq, before) && g.m.recSaid == 1, "a pass with nothing played leaves the sequence as it was, and says so");
	}
	printf("saving\n");
	{
		Rig g; g.m.newReq = 1; g.m.mode[1] = 1; g.m.mode[2] = 2; g.m.oct[3] = -1; g.m.atPhrase = false; g.m.share = 2; g.m.seq.setLen(48); g.m.meter = 1; g.run(800, false);
		json_t* j = g.m.dataToJson(); Rig h; h.m.dataFromJson(j); h.run(800, false);
		check(h.m.cur.load()->same(*g.m.cur.load()) && same(h.m.seq, g.m.seq) && h.m.mode[2] == 2 && h.m.oct[3] == -1 && !h.m.atPhrase && h.m.share == 2 && h.m.meter == 1, "a patch opens with the same lines and settings");
		json_t* k = h.m.dataToJson(); char *x = json_dumps(j, 0), *y = json_dumps(k, 0);
		check(!strcmp(x, y), string::f("and saves the same again (%d bytes)", (int)strlen(x)));
		json_decref(j); json_decref(k); free(x); free(y);
	}
	printf("the screen\n");
	{
		Rig g; DescantDisplay d; d.module = &g.m; d.box.size = mm2px(Vec(DC_SW, DC_SH)); g.m.tab = 1; d.fit();
		g.m.seq.clear(); int row = g.m.rowBase + 6;
		auto at = [&](int s, int r) { return Vec(DC_X0 + (s + 0.3f) * d.stepW(), d.rowY(r) + 0.5f * d.rowH()); };
		auto up = [&]() { event::DragEnd e; d.onDragEnd(e); };
		d.press(at(4, row), GLFW_MOUSE_BUTTON_LEFT); d.dragTo(at(7, row), Vec()); up();
		check(g.m.seq.st[4].len == 4 && iqDegree(g.m.seq.st[4].pitch, g.m.sc) == row, "click and drag: a note four steps long");
		d.press(at(5, row), GLFW_MOUSE_BUTTON_LEFT); d.dragTo(at(9, row + 2), Vec()); up();
		check(!g.m.seq.st[4].len && g.m.seq.st[8].len == 4 && iqDegree(g.m.seq.st[8].pitch, g.m.sc) == row + 2, "dragged: it moves");
		d.press(Vec(at(8, 0).x, DC_VY + 0.25f * DC_VH), GLFW_MOUSE_BUTTON_LEFT); up();
		check(g.m.seq.st[8].vel == 75, "its velocity, set in the lane under it");
		d.press(at(9, row + 2), GLFW_MOUSE_BUTTON_LEFT); up();
		check(g.m.seq.empty(), "clicked without dragging: it goes");
		g.run(800, false); g.steps(20); g.clear(); g.steps(64); bool quiet = true; for (auto& o : g.on) quiet &= o.empty();
		check(quiet, "an empty sequence is silent on every line");
	}
	printf("the worker thread\n");
	{
		Rig g; g.worker = false; g.m.startWorker(); int swaps = 0; DcLines* was = g.m.cur.load();
		double t0 = system::getTime();
		for (int i = 0; i < 1500; i++) {
			g.m.newReq = 1 + i % 5; g.m.params[M::RHYTHM_PARAM].setValue(i % 5); g.m.seq.setLen(16 + i % 8 * 16); g.m.atPhrase = i & 1;
			g.per = 200; g.steps(7); DcLines* c = g.m.cur.load(); swaps += c != was; was = c;
			std::this_thread::sleep_for(std::chrono::microseconds(1500));
		}
		g.m.stopWorker();
		check(swaps > 40, string::f("changes thrown at it for %.1f s: %d sets of lines taken, %d waiting to be freed", system::getTime() - t0, swaps, (int)g.m.dying.size()));
		check(system::getTime() - t0 > 2.0 && (int)g.m.dying.size() < swaps, "  and old ones are freed as it goes");
		for (int i = 0; i < 20; i++) { M* m = new M; m->startWorker(); std::this_thread::sleep_for(std::chrono::milliseconds(i % 4)); delete m; }
		check(true, "deleted while writing, twenty times");
	}
	printf("cost\n");
	{
		Rig g; g.worker = false; g.per = 6000; int N = 48000 * 20; double t0 = system::getTime(); g.run(N); double t = system::getTime() - t0;
		printf("        %.2f%% of a core, the harness included\n", 100.0 * t / 20.0);
		check(t > 0.0 && t / 20.0 < 0.01, "under 1% of a core");
	}
	printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
	return fails;
}
