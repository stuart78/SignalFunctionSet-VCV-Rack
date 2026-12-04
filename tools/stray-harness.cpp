// Drives the REAL Stray -- src/stray.cpp compiled as-is against libRack -- and
// checks what docs/stray-design.md says must be true: with CHANCE at 0 it is an
// ordinary delay, points lie on the chosen grid, fades end on the opportunity
// they were made for, the level holds through a fade for alike and unlike
// material, the clock and freeze behave, and nothing runs away.
//
//   clang++ -std=c++11 -O3 -funsafe-math-optimizations -DARCH_MAC -I ../Rack-SDK/include \
//     -I ../Rack-SDK/dep/include tools/stray-harness.cpp -o /tmp/stray-harness \
//     -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack
//   DYLD_LIBRARY_PATH="/Applications/VCV Rack 2 Pro.app/Contents/Resources" /tmp/stray-harness [render DIR]
#include "../src/stray.cpp"
#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
rack::plugin::Plugin* pluginInstance = nullptr;

static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const std::string& what) {
	printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
	if (!ok) fails++;
}
static std::string f(const char* fmt, double a = 0, double b = 0, double c = 0, double d = 0) {
	char s[256]; snprintf(s, sizeof s, fmt, a, b, c, d); return s;
}
static float knobFor(double sec) { return (float)(std::log(sec / 0.02) / std::log(250.0)); }

struct Rig {
	Stray m;
	Module::ProcessArgs a;
	int64_t fr = 0;
	float inL = 0.f, inR = 0.f, L = 0.f, R = 0.f;
	explicit Rig(float sr = SR, uint32_t seed = 12345u) {
		a.sampleRate = sr; a.sampleTime = 1.f / sr;
		m.rng = seed;
		sfs::previewConnect(m.inputs[Stray::INL_INPUT], 1);
		sfs::previewConnect(m.inputs[Stray::INR_INPUT], 1);
		for (int i = 0; i < Stray::OUTPUTS_LEN; i++) sfs::previewConnect(m.outputs[i], 1);
	}
	void p(int id, float v) { m.params[id].setValue(v); }
	void cable(int in, float v = 0.f) { sfs::previewConnect(m.inputs[in], 1); m.inputs[in].setVoltage(v); }
	// the ordinary delay: set time, no strays, wet only
	void plain(double sec, float fb = 0.f) {
		p(Stray::TIME_PARAM, knobFor(sec)); p(Stray::CHANCE_PARAM, 0.f);
		p(Stray::FEEDBACK_PARAM, fb); p(Stray::MIX_PARAM, 1.f);
	}
	void tick() {
		m.inputs[Stray::INL_INPUT].setVoltage(inL); m.inputs[Stray::INR_INPUT].setVoltage(inR);
		a.frame = fr++;
		m.process(a);
		L = m.outputs[Stray::OUTL_OUTPUT].getVoltage(); R = m.outputs[Stray::OUTR_OUTPUT].getVoltage();
	}
	void run(int64_t n) { for (int64_t i = 0; i < n; i++) tick(); }
};
static uint32_t nr = 99991u;
static float noise() { nr ^= nr << 13; nr ^= nr >> 17; nr ^= nr << 5; return (nr >> 8) * (2.f / 16777216.f) - 1.f; }

static void plainDelay() {
	printf("\nan ordinary delay when CHANCE is 0\n");
	{
		Rig r; r.p(Stray::MIX_PARAM, 0.f);
		bool exact = true;
		for (int i = 0; i < 48000; i++) { r.inL = 5.f * noise(); r.inR = 5.f * noise(); r.tick(); exact = exact && r.L == r.inL && r.R == r.inR; }
		check(exact, "fully dry is the input, bit for bit");
	}
	for (double sec : {0.02, 0.25, 1.0, 5.0}) {
		Rig r; r.plain(sec, 0.5f);
		r.run(400);
		int T = (int)std::lround(sec * SR);
		std::vector<float> o;
		r.inL = 4.f; r.tick(); o.push_back(r.L); r.inL = 0.f;
		for (int i = 0; i < 4 * T + 100; i++) { r.tick(); o.push_back(r.L); }
		std::vector<std::pair<int, float>> hit;
		for (int i = 0; i < (int)o.size(); i++) if (std::fabs(o[i]) > 0.2f) hit.push_back({i, o[i]});
		bool ok = hit.size() == 4;
		for (int k = 0; ok && k < 4; k++) ok = std::abs(hit[k].first - (k + 1) * T) <= k + 1 && std::fabs(hit[k].second - 4.f * std::pow(0.5f, k)) < 0.02f * 4.f;
		check(ok, f("%.2f s: echoes at 1 2 3 4 delays, each half the last", sec));
	}
	{
		Rig r; r.plain(0.25, 0.5f); r.p(Stray::CHANCE_PARAM, 0.f);
		int moves = 0;
		for (int i = 0; i < 480000; i++) { r.tick(); if (r.m.side[0].tgt != 1.0 || r.m.side[1].tgt != 1.0) moves++; }
		check(moves == 0, "it never moves");
	}
}

static void pointsAndChance() {
	printf("\nwhere it reads, and how often\n");
	for (int g = 0; g < SY_NPOINTS; g++) {
		Rig r; r.plain(0.05); r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::SPAN_PARAM, 6.f); r.p(Stray::POINTS_PARAM, (float)g); r.p(Stray::STEREO_PARAM, 1.f);
		r.run((int64_t)(SR * 1.f));
		bool on = true, home = false; double lo = 99, hi = 0;
		std::map<int, int> seen;
		for (int i = 0; i < (int)(SR * 60); i++) {
			r.tick();
			if (i % 2400) continue;
			for (int s = 0; s < 2; s++) {
				double t = r.m.side[s].tgt;
				lo = std::min(lo, t); hi = std::max(hi, t);
				if (SY_GRID[g] > 0) { double k = t / SY_GRID[g]; on = on && std::fabs(k - std::round(k)) < 1e-6; seen[(int)std::lround(k)]++; home = home || std::fabs(t - 1) < 1e-6; }
			}
		}
		int want = SY_GRID[g] > 0 ? (int)std::lround(6 / SY_GRID[g]) - 1 : 0;
		check(on && hi <= 6.001 && !home && (want == 0 || (int)seen.size() == want),
			f("POINTS %g: on its grid, %g to %g delays", g, lo, hi) + (want ? f(", all %g points used, never the set delay", want) : ""));
	}
	for (float c : {0.1f, 0.5f, 0.9f}) {
		Rig r; r.plain(0.05); r.p(Stray::CHANCE_PARAM, c); r.p(Stray::STEREO_PARAM, 0.f); r.run(48000);
		int away = 0, n = 0, differ = 0;
		for (int k = 0; k < 4000; k++) { r.run(2400); n++; away += std::fabs(r.m.side[0].tgt - 1) > 1e-3; differ += r.m.side[0].tgt != r.m.side[1].tgt; }
		check(std::fabs(away / (double)n - c) < 0.03 && differ == 0, f("CHANCE %.0f%%: away from the set delay %.1f%% of the time; STEREO 0 keeps the sides together", c * 100, 100.0 * away / n));
	}
	for (float st : {0.25f, 1.f}) {
		Rig r; r.plain(0.05); r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::SPAN_PARAM, 16.f); r.p(Stray::STEREO_PARAM, st); r.run(96000);
		int differ = 0, n = 4000;
		for (int k = 0; k < n; k++) { r.run(2400); differ += r.m.side[0].tgt != r.m.side[1].tgt; }
		check(std::fabs(differ / (double)n - st) < 0.12, f("STEREO %.0f%%: the sides read different points %.0f%% of the time", st * 100, 100.0 * differ / n));
	}
	{
		Rig r; r.plain(0.05); r.p(Stray::CHANCE_PARAM, 0.5f); r.m.homeMode = 1; r.p(Stray::SPAN_PARAM, 8.f); r.run(48000);
		int moves = 0; double last = r.m.side[0].tgt;
		for (int k = 0; k < 4000; k++) { r.run(2400); if (r.m.side[0].tgt != last) moves++; last = r.m.side[0].tgt; }
		check(std::fabs(moves / 4000.0 - 0.5) < 0.03, f("menu 'stay': moves %.0f%% of the time at CHANCE 50%%", moves / 40.0));
	}
	{
		// nothing recorded yet is nothing to read: early on it may not go past it
		bool ok = true;
		for (uint32_t seed = 1; seed < 40; seed++) {
			Rig r(SR, seed * 7919u); r.plain(0.2); r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::SPAN_PARAM, 16.f);
			for (int i = 0; i < 96000; i++) { r.tick(); ok = ok && (r.m.side[0].tgt == 1.0 || r.m.side[0].tgt * r.m.T <= (double)r.m.written + 1); }
		}
		check(ok, "it never reads from before the recording began");
	}
}

static void timing() {
	printf("\nwhen it moves\n");
	for (int ev = 0; ev < SY_NEVERY; ev++) {
		for (float fk : {0.f, 0.5f, 1.f}) {
			Rig r; r.plain(0.5); r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::EVERY_PARAM, (float)ev); r.p(Stray::FADE_PARAM, fk); r.p(Stray::SPAN_PARAM, 8.f);
			sfs::previewConnect(r.m.outputs[Stray::MOVE_OUTPUT], 1);
			double S = SY_EVERY[ev] * 24000.0, worst = 0; float wmin = 1.f; int n = 0; bool was = false;
			for (int i = 0; i < (int)(SR * 20); i++) {
				float before = r.m.side[0].fade;
				r.tick();
				bool hi = r.m.outputs[Stray::MOVE_OUTPUT].getVoltage(0) > 5.f;
				if (hi && !was && i > 48000) {
					double ph = (double)(i + 1) / S, off = std::fabs(ph - std::round(ph)) * S;
					worst = std::max(worst, off); n++;
					wmin = std::min(wmin, std::max(before, r.m.side[0].fade));
				}
				was = hi;
			}
			if (fk == 0.5f || ev == 2 || worst > 3 || wmin < 0.99f)
				check(n > 0 && worst <= 3 && wmin > 0.99f, f("EVERY %g FADE %.0f%%: MOVE within %.1f samples of the boundary, fade %.3f done", SY_EVERY[ev], fk * 100, worst, wmin));
		}
	}
}

static double rms(const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; i++) s += x[i] * x[i]; return std::sqrt(s / std::max<size_t>(b - a, 1)); }

static void level() {
	printf("\nlevel through a crossfade\n");
	// alike: a tone whose period divides the delay, so every point holds the same thing
	{
		Rig r; r.plain(0.25); r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::FADE_PARAM, 0.9f);
		std::vector<float> o;
		for (int i = 0; i < (int)(SR * 20); i++) { r.inL = 5.f * std::sin(2 * M_PI * 200.0 * i / SR); r.tick(); o.push_back(r.L); }
		double lo = 99, hi = 0; for (size_t i = 96000; i + 480 < o.size(); i += 480) { double v = rms(o, i, i + 480); lo = std::min(lo, v); hi = std::max(hi, v); }
		check(20 * std::log10(hi / lo) < 0.5, f("alike (a repeating tone): %.2f dB between the quietest and loudest 10 ms", 20 * std::log10(hi / lo)));
	}
	// unlike: noise. Average over many fades, at the middle of the fade and between fades.
	{
		Rig r; r.plain(0.1); r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::FADE_PARAM, 0.85f); r.p(Stray::SPAN_PARAM, 8.f);
		double mid = 0, still = 0; int64_t nm = 0, ns = 0;
		for (int i = 0; i < (int)(SR * 120); i++) {
			r.inL = 5.f * noise(); r.tick(); if (i < 96000) continue;
			float fd = r.m.side[0].fade;
			if (fd > 0.4f && fd < 0.6f) { mid += r.L * r.L; nm++; } else if (fd >= 1.f) { still += r.L * r.L; ns++; }
		}
		double db = 10 * std::log10((mid / nm) / (still / ns));
		check(std::fabs(db) < 0.8, f("unlike (noise): the middle of a fade is %+.2f dB", db));
	}
	// what it is for: feedback has filled the buffer with copies
	{
		Rig r; r.plain(0.2, 0.9f); r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::FADE_PARAM, 0.85f);
		std::vector<float> loop(9600); for (float& v : loop) v = noise();
		double mid = 0, still = 0; int64_t nm = 0, ns = 0;
		for (int i = 0; i < (int)(SR * 60); i++) {
			r.inL = 0.5f * loop[i % 9600]; r.tick(); if (i < 480000) continue;
			float fd = r.m.side[0].fade;
			if (fd > 0.4f && fd < 0.6f) { mid += r.L * r.L; nm++; } else if (fd >= 1.f) { still += r.L * r.L; ns++; }
		}
		double db = 10 * std::log10((mid / nm) / (still / ns));
		check(std::fabs(db) < 0.8, f("copies of one noise loop: the middle of a fade is %+.2f dB", db));
	}
}

// The largest second difference, against what the same tone does undisturbed. A hard cut of this tone scores in the thousands.
static void clicks() {
	printf("\nclicks\n");
	auto worst = [](std::function<void(Rig&)> set, std::function<void(Rig&, int)> each) {
		Rig r; r.plain(0.3, 0.f); set(r);
		double y1 = 0, y2 = 0, w = 0;
		for (int i = 0; i < (int)(SR * 12); i++) {
			r.inL = 5.f * std::sin(2 * M_PI * 137.0 * i / SR); each(r, i); r.tick();
			double d = r.L - 2 * y1 + y2; y2 = y1; y1 = r.L;
			if (i > 48000) w = std::max(w, std::fabs(d));
		}
		double own = 5.0 * std::pow(2 * M_PI * 137.0 / SR, 2);
		return w / own;
	};
	auto none = [](Rig&, int) {};
	double still = worst([](Rig&) {}, none);
	check(still < 1.05, f("undisturbed: %.2f", still));
	double d = worst([](Rig& r) { r.p(Stray::CHANCE_PARAM, 1.f); }, none);
	check(d < 3.0, f("moving every repeat at the default fade: %.2f times the tone's own curvature", d));
	double j = worst([](Rig&) {}, [](Rig& r, int i) { r.p(Stray::JUMP_PARAM, i % 1000 < 500 ? 1.f : 0.f); });
	check(j < 12.0, f("JUMP 48 times a second: %.2f", j));
	double t = worst([](Rig&) {}, [](Rig& r, int i) { r.p(Stray::TIME_PARAM, 0.5f + 0.2f * std::sin(i * 1e-4f)); });
	check(t < 3.0, f("sweeping TIME, crossfade: %.2f", t));
	double tp = worst([](Rig& r) { r.m.timeMode = 1; }, [](Rig& r, int i) { r.p(Stray::TIME_PARAM, 0.5f + 0.2f * std::sin(i * 1e-4f)); });
	check(tp < 6.0, f("sweeping TIME, tape: %.2f (its pitch doubles, so up to 4 is the tone itself)", tp));
	double fz = worst([](Rig&) {}, [](Rig& r, int i) { r.p(Stray::FREEZE_PARAM, (i / 60000) & 1 ? 1.f : 0.f); });
	check(fz < 3.0, f("FREEZE on and off: %.2f", fz));
	double cl = worst([](Rig&) {}, [](Rig& r, int i) { if (i % 96000 == 95999) r.m.clearReq = true; });
	check(cl < 30.0, f("Clear the buffer: %.2f", cl));
}

static void clocked() {
	printf("\nCLOCK\n");
	{
		Rig r; r.plain(0.3); r.cable(Stray::CLOCK_INPUT);
		auto go = [&](int n, double per, double jit, bool pulse) {
			static double next = 0; static double t = 0; static int hi = 0;
			if (n < 0) { next = 0; t = 0; hi = 0; return; }
			for (int i = 0; i < n; i++) {
				if (pulse && t >= next) { next += per + jit * noise(); hi = 48; }
				r.m.inputs[Stray::CLOCK_INPUT].setVoltage(hi > 0 ? 10.f : 0.f); if (hi > 0) hi--;
				r.tick(); t += 1;
			}
			if (!pulse) next = t;
		};
		go(-1, 0, 0, false);
		r.run(16);
		r.p(Stray::TIME_PARAM, 0.5f);
		go(240000, 24000.3, 0, true);
		check(std::fabs(r.m.T - 24000.3) < 1.0, f("a pulse every 24000.3 samples: the delay is %.1f", r.m.T));
		for (int k : {4, 6, 8}) {
			r.p(Stray::TIME_PARAM, k / (float)(SY_NRATIO - 1)); go(24000, 24000.3, 0, true);
			check(std::fabs(r.m.T - 24000.3 * SY_RATIO[k]) < 1.0, std::string("TIME at ") + SY_RATIO_NAME[k] + f(": %.1f", r.m.T));
		}
		r.p(Stray::TIME_PARAM, 0.5f); r.cable(Stray::TIME_INPUT, 1.f); go(2400, 24000.3, 0, true);
		check(r.m.ratio == 5, "TIME CV 1 V: half the pulse");
		r.m.inputs[Stray::TIME_INPUT].setVoltage(0.f);
		r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::SPAN_PARAM, 16.f);
		go(480000, 24000.3, 0, true);
		int glides = 0;
		for (int k = 0; k < 400; k++) { go(1200, 24000.3, 0, true); for (int s = 0; s < 2; s++) for (int h = 0; h < SY_HEADS; h++) glides += r.m.side[s].h[h].on && r.m.side[s].h[h].gliding; }
		check(glides == 0, "a steady clock never bends the pitch, 16 repeats back included");
		// moves land on pulses
		double worst = 0; int nmv = 0; bool was = false; int since = 0, lastHi = 0;
		for (int i = 0; i < 480000; i++) {
			go(1, 24000.3, 0, true);
			bool c = r.m.inputs[Stray::CLOCK_INPUT].getVoltage() > 5.f; if (c && !lastHi) since = 0; else since++; lastHi = c;
			bool mv = r.m.outputs[Stray::MOVE_OUTPUT].getVoltage(0) > 5.f;
			if (mv && !was) { worst = std::max(worst, (double)since); nmv++; } was = mv;
		}
		check(nmv >= 18 && worst <= 2, f("%g moves, each within %g samples of a pulse", nmv, worst));
		go(120000, 24000, 0, false);
		double tgt = r.m.side[0].tgt; go(240000, 24000, 0, false);
		check(r.m.side[0].tgt == tgt && std::fabs(r.m.T - 24000.3) < 1.0, "when the clock stops, moves stop and the delay time holds");
		go(100000, 19200, 0, true);
		check(std::fabs(r.m.T - 19200) < 2.0, f("and it follows the new tempo after: %.0f", r.m.T));
	}
}

static void freeze() {
	printf("\nFREEZE\n");
	Rig r; r.plain(0.2); r.p(Stray::SPAN_PARAM, 4.f);
	for (int i = 0; i < 96000; i++) { r.inL = 5.f * noise(); r.inR = 5.f * noise(); r.tick(); }
	r.p(Stray::FREEZE_PARAM, 1.f);
	for (int i = 0; i < 60000; i++) { r.inL = 5.f * noise(); r.tick(); }
	int W = (int)r.m.frzLen;
	check(std::abs(W - 38400) <= 4, f("loops %g samples, four delays of 9600", W));
	std::vector<float> o; for (int i = 0; i < (int)(SR * 60); i++) { r.inL = 5.f * noise(); r.tick(); o.push_back(r.L); }
	bool same = true; for (size_t i = W; i < o.size(); i++) same = same && o[i] == o[i - W];
	{
		// the marked join: the sample there is the one a loop earlier, and what comes before it is the recording's end
		int64_t at = r.m.frzAt; bool ok = at == 96000;
		check(ok, f("the loop is marked as starting where FREEZE came on (sample %g)", (double)at));
	}
	check(same && rms(o, 0, o.size()) > 2.0, "a minute later the loop is bit-identical and the input is not in it");
	{
		// letting go: the new sound is written straight after the loop, which is then read out once more and gone
		Rig q; q.plain(0.2); q.p(Stray::SPAN_PARAM, 4.f);
		for (int i = 0; i < 96000; i++) { q.inL = 5.f * noise(); q.tick(); }
		q.p(Stray::FREEZE_PARAM, 1.f); q.inL = 0.f; q.run(50000);
		q.p(Stray::FREEZE_PARAM, 0.f);
		std::vector<float> a; for (int i = 0; i < 48000; i++) { q.tick(); a.push_back(q.L); }
		check(rms(a, 0, 9600) > 2.0 && rms(a, 10200, 48000) < 1e-4, "unfrozen into silence with no feedback: one delay of the loop, then the new silence");
	}
	{
		Rig q; q.plain(0.2); q.p(Stray::FREEZE_PARAM, 1.f);
		for (int i = 0; i < 48000; i++) { q.inL = 5.f * noise(); q.tick(); }
		check(q.m.frozen && q.m.frzLen >= 9599, "a patch loaded with FREEZE on records one delay first, then loops it");
	}
}

static void safety() {
	printf("\nnothing runs away\n");
	for (int cr = 0; cr < 2; cr++) {
		Rig r; r.plain(0.11, 1.f); r.m.cross = cr; r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::POINTS_PARAM, 4.f); r.p(Stray::FADE_PARAM, 1.f); r.p(Stray::EVERY_PARAM, 7.f);
		float pk = 0; for (int i = 0; i < (int)(SR * 120); i++) { r.inL = i < 480000 ? 5.f * noise() : 0.f; r.inR = r.inL; r.tick(); pk = std::max(pk, std::fabs(r.L)); }
		check(pk < 20.f && std::isfinite(r.L), f("FEEDBACK 100%% for two minutes: peak %.1f V", pk) + (cr ? " (crossed)" : ""));
	}
	for (uint32_t seed = 1; seed <= 6; seed++) {
		float sr = seed % 3 == 0 ? 96000.f : seed % 3 == 1 ? 44100.f : SR;
		Rig r(sr, seed * 77777u); nr = seed * 1234567u;
		for (int i = 0; i < Stray::INPUTS_LEN; i++) r.cable(i);
		r.m.timeMode = seed & 1; r.m.homeMode = (seed >> 1) & 1;
		float v[Stray::INPUTS_LEN] = {}, pk = 0; bool fin = true; double wsum = 0;
		for (int i = 0; i < (int)(sr * 60); i++) {
			if (i % 331 == 0) v[(int)((noise() * 0.5f + 0.5f) * 14.99f)] = 10.f * noise();
			if (i % 7001 == 0) for (int k = 0; k < Stray::PARAMS_LEN; k++) { ParamQuantity* q = r.m.getParamQuantity(k); r.p(k, q->minValue + (q->maxValue - q->minValue) * (noise() * 0.5f + 0.5f)); }
			if (i % 5003 == 0) { r.m.held[0] = noise() > 0.5f ? 1.f + noise() : 0.f; }
			for (int k = 0; k < Stray::INPUTS_LEN; k++) if (k != Stray::INL_INPUT && k != Stray::INR_INPUT) r.m.inputs[k].setVoltage(v[k]);
			r.inL = 5.f * noise(); r.inR = 5.f * noise(); r.tick();
			fin = fin && std::isfinite(r.L) && std::isfinite(r.R); pk = std::max(pk, std::fabs(r.L));
			for (int s = 0; s < 2; s++) { double w = 0; for (int h = 0; h < SY_HEADS; h++) if (r.m.side[s].h[h].on) w += r.m.side[s].h[h].w; wsum = std::max(wsum, std::fabs(w - 1)); }
		}
		check(fin && pk < 30.f && wsum < 1e-3, f("everything at random for a minute (%.0f Hz): peak %.1f V, head weights sum to 1 within %.1e", sr, pk, wsum));
	}
}

static void heard() {
	printf("\none pluck into silence: how long until the delay plays it (0.3 s delay, SPAN 4, feedback 45%%)\n");
	for (int mode = 0; mode < 3; mode++) for (float c : {0.25f, 0.5f, 0.75f, 1.f}) {
		std::vector<double> t; int never = 0; const int N = 300;
		for (int k = 0; k < N; k++) {
			Rig r(6000.f, 1000003u * (k + 1)); r.plain(0.3, 0.45f); r.p(Stray::CHANCE_PARAM, c); r.m.homeMode = mode == 1; r.m.fbFrom = mode == 2;
			r.run(9000);
			double first = -1; float env = 0;
			for (int i = 0; i < 6000 * 3; i++) {
				if (i == 300) env = 5.f;
				r.inL = r.inR = env * std::sin(0.4f * i); env *= 0.997f; r.tick();
				if (first < 0 && std::fabs(r.L) + std::fabs(r.R) > 0.5f) first = (i - 300) / 6000.0 / 0.3;
			}
			if (first < 0) never++; else t.push_back(first);
		}
		std::sort(t.begin(), t.end());
		printf("        %s CHANCE %3.0f%%: first echo after %.1f delays (median), %.1f (90%%), never %.0f%%\n", mode == 2 ? "feedback from the set delay," : mode ? "stay," : "default,", c * 100,
			t.empty() ? 0 : t[t.size() / 2], t.empty() ? 0 : t[t.size() * 9 / 10], 100.0 * never / N);
	}
}

static void cost() {
	printf("\nCPU, %% of one core at 48 kHz\n");
	struct C { const char* n; std::function<void(Rig&)> s; };
	C cs[] = {{"default", [](Rig&) {}}, {"plain delay", [](Rig& r) { r.plain(0.3, 0.5f); }},
		{"always fading, 1/8 repeats", [](Rig& r) { r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::FADE_PARAM, 1.f); r.p(Stray::EVERY_PARAM, 8.f); r.p(Stray::SPAN_PARAM, 16.f); }},
		{"tape, TIME always moving", [](Rig& r) { r.m.timeMode = 1; r.cable(Stray::TIME_INPUT); }}};
	for (C& c : cs) {
		Rig r; c.s(r); double best = 1e9;
		for (int k = 0; k < 6; k++) {
			std::vector<float> x(96000); for (float& v : x) v = 5.f * noise();
			auto t0 = std::chrono::steady_clock::now();
			for (int i = 0; i < 96000; i++) { r.inL = x[i]; if ((i & 63) == 0 && r.m.inputs[Stray::TIME_INPUT].isConnected()) r.m.inputs[Stray::TIME_INPUT].setVoltage(std::sin(i * 1e-4f)); r.tick(); }
			best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / 2.0 * 100);
		}
		check(best < 1.5, std::string(c.n) + f(": %.2f%%", best));
	}
}

// ── listening ──
static void writeWav(const std::string& path, const std::vector<float>& x) {
	FILE* o = fopen(path.c_str(), "wb"); if (!o) return;
	uint32_t n = (uint32_t)x.size() * 2, r = (uint32_t)SR, br = r * 4, sz = 36 + n, sixteen = 16; uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
	fwrite("RIFF", 1, 4, o); fwrite(&sz, 4, 1, o); fwrite("WAVEfmt ", 1, 8, o); fwrite(&sixteen, 4, 1, o); fwrite(&pcm, 2, 1, o); fwrite(&ch, 2, 1, o);
	fwrite(&r, 4, 1, o); fwrite(&br, 4, 1, o); fwrite(&ba, 2, 1, o); fwrite(&bits, 2, 1, o); fwrite("data", 1, 4, o); fwrite(&n, 4, 1, o);
	for (float v : x) { int16_t s = (int16_t)(clamp(v / 10.f, -1.f, 1.f) * 32000.f); fwrite(&s, 2, 1, o); }
	fclose(o);
}
// a plucked line at 120 BPM, eighths with gaps, that stops after 12 s
struct Pluck { float ph = 0, env = 0, fr = 220; };
static std::vector<float> source(double sec, double stop) {
	static const int N[16] = {0, -99, 7, 10, -99, 12, -99, 7, 3, -99, -99, 10, 15, -99, 14, -99};
	std::vector<float> x((size_t)(sec * SR)); Pluck v[4]; int next = 0;
	for (size_t i = 0; i < x.size(); i++) {
		if (i % 12000 == 0 && i < (size_t)(stop * SR)) { int n = N[(i / 12000) % 16]; if (n > -50) { Pluck& p = v[next++ & 3]; p.fr = 220.f * std::exp2(n / 12.f); p.env = 1.f; p.ph = 0; } }
		float y = 0;
		for (Pluck& p : v) { p.ph += p.fr / SR; p.ph -= std::floor(p.ph); p.env *= 0.99988f; float w = 2 * M_PI * p.ph; y += p.env * (std::sin(w) + 0.5f * p.env * std::sin(2 * w) + 0.35f * p.env * p.env * std::sin(3 * w) + 0.2f * p.env * p.env * p.env * std::sin(5 * w)); }
		x[i] = 2.2f * y;
	}
	return x;
}
static void render(const std::string& dir) {
	struct R { const char* name; std::function<void(Rig&)> s; };
	auto base = [](Rig& r) { r.p(Stray::TIME_PARAM, knobFor(0.375)); r.p(Stray::FEEDBACK_PARAM, 0.5f); r.p(Stray::MIX_PARAM, 0.45f); };
	std::vector<R> rs = {
		{"1-ordinary-delay-chance-0", [=](Rig& r) { base(r); r.p(Stray::CHANCE_PARAM, 0.f); }},
		{"2-default-chance-50", [=](Rig& r) { base(r); }},
		{"3-chance-100-span-8-stereo-100", [=](Rig& r) { base(r); r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::SPAN_PARAM, 8.f); r.p(Stray::STEREO_PARAM, 1.f); }},
		{"4-long-fades-always-moving", [=](Rig& r) { base(r); r.p(Stray::CHANCE_PARAM, 1.f); r.p(Stray::SPAN_PARAM, 8.f); r.p(Stray::STEREO_PARAM, 1.f); r.p(Stray::FADE_PARAM, 1.f); r.p(Stray::FEEDBACK_PARAM, 0.7f); r.p(Stray::TONE_PARAM, -0.3f); }},
		{"5-quarter-points-every-quarter", [=](Rig& r) { base(r); r.p(Stray::CHANCE_PARAM, 0.7f); r.p(Stray::POINTS_PARAM, 3.f); r.p(Stray::EVERY_PARAM, 7.f); r.p(Stray::STEREO_PARAM, 1.f); }},
		{"6-feedback-from-the-set-delay", [=](Rig& r) { base(r); r.m.fbFrom = 1; r.p(Stray::CHANCE_PARAM, 0.7f); r.p(Stray::STEREO_PARAM, 1.f); }},
		{"7-anywhere", [=](Rig& r) { base(r); r.p(Stray::CHANCE_PARAM, 0.8f); r.p(Stray::POINTS_PARAM, 5.f); r.p(Stray::STEREO_PARAM, 1.f); r.p(Stray::FADE_PARAM, 0.8f); }},
		{"8-frozen-from-8s-span-16", [=](Rig& r) { base(r); r.p(Stray::CHANCE_PARAM, 0.8f); r.p(Stray::SPAN_PARAM, 16.f); r.p(Stray::STEREO_PARAM, 1.f); r.p(Stray::MIX_PARAM, 0.7f); }},
	};
	std::vector<float> src = source(24.0, 12.0);
	for (R& k : rs) {
		Rig r; k.s(r); std::vector<float> o;
		for (size_t i = 0; i < src.size(); i++) {
			if (k.name[0] == '8' && i == (size_t)(8 * SR)) r.p(Stray::FREEZE_PARAM, 1.f);
			r.inL = r.inR = src[i]; r.tick(); o.push_back(r.L); o.push_back(r.R);
		}
		writeWav(dir + "/" + k.name + ".wav", o);
		float pk = 0; for (float v : o) pk = std::max(pk, std::fabs(v));
		printf("  %s  peak %.1f V\n", k.name, pk);
	}
}

int main(int argc, char** argv) {
	if (argc > 2 && std::string(argv[1]) == "render") { render(argv[2]); return 0; }
	plainDelay(); pointsAndChance(); timing(); level(); clicks(); clocked(); freeze(); safety(); heard(); cost();
	printf("\n%s\n", fails ? f("%g FAILED", fails).c_str() : "all ok");
	return fails ? 1 : 0;
}
