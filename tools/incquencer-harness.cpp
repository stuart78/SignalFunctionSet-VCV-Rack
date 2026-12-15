// Drives the REAL Incquencer -- src/incquencer.cpp compiled as-is against
// libRack -- and checks what docs/incquencer-design.md says must be true: the
// sequences play as written, on the scale, at every speed; each is played as many
// times as it says unless FOLLOW is turned; nobody is ever further apart than SPREAD allows; every relation
// keeps its rule; the lead's privileges hold; no setting leaves everyone
// waiting for someone else; GATHER brings them together; each way of ending
// ends; a run can be repeated; and a patch comes back as it was saved.
//
//   R="/Applications/VCV Rack 2 Pro.app/Contents/Resources"
//   clang++ -std=c++11 -O2 -DARCH_MAC -I ../Rack-SDK/include -I ../Rack-SDK/dep/include \
//     tools/incquencer-harness.cpp -o /tmp/iq -L"$R" -lRack -Wl,-headerpad_max_install_names
//   install_name_tool -change libRack.dylib "$R/libRack.dylib" /tmp/iq && /tmp/iq
#include "../src/incquencer.cpp"
#include "../src/incquencerout.cpp"
#include <chrono>
#include <cstdio>
#include <set>
#include <string>
rack::plugin::Plugin* pluginInstance = nullptr;

static const float SR = 48000.f;
static const int PER = 6000;
static int fails = 0;
static void check(bool ok, const std::string& what) {
	printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
	if (!ok) fails++;
}
typedef Incquencer M;

struct Note { int player; int64_t at; float v, vel; int64_t len; };
struct Rig {
	M m;
	rack::engine::Module::ProcessArgs a;
	int64_t frame = 0, t0 = 0;
	bool was[8] = {};
	int lowFor[8] = {};
	int minLow = 1 << 30;
	std::vector<Note> notes;
	int eoc = 0, moves[8] = {}; bool eWas = false, mWas[8] = {};
	Rig() {
		a.sampleRate = SR; a.sampleTime = 1.f / SR;
		sfs::previewConnect(m.inputs[M::CLOCK_INPUT], 1);
		for (int o = 0; o < M::OUTPUTS_LEN; o++) sfs::previewConnect(m.outputs[o], 1);
		set(M::REST_PARAM, 0.f);
		set(M::STAY_PARAM, 0.f);   // FOLLOW at its centre: exactly the count
		run(64);
		t0 = frame;
	}
	void set(int p, float v) { m.params[p].setValue(v); }
	void run(int n) {
		for (int i = 0; i < n; i++) {
			a.frame = frame++;
			m.process(a);
			for (int c = 0; c < m.nPlay; c++) {
				bool g = m.outputs[M::GATE_OUTPUT].getVoltage(c) > 5.f;
				if (g && !was[c]) {
					if (!notes.empty() && lowFor[c] < 1 << 20) minLow = std::min(minLow, lowFor[c]);
					notes.push_back({c, frame - 1 - t0, m.outputs[M::VOCT_OUTPUT].getVoltage(c), m.outputs[M::VEL_OUTPUT].getVoltage(c), 0});
				}
				if (g) { lowFor[c] = 0; for (int k = (int)notes.size() - 1; k >= 0; k--) if (notes[k].player == c) { notes[k].len++; break; } }
				else lowFor[c]++;
				was[c] = g;
				bool mv = m.outputs[M::MOVE_OUTPUT].getVoltage(c) > 5.f;
				if (mv && !mWas[c]) moves[c]++;
				mWas[c] = mv;
			}
			bool e = m.outputs[M::EOC_OUTPUT].getVoltage() > 5.f;
			if (e && !eWas) eoc++;
			eWas = e;
		}
	}
	void clock(int n = 1, int per = PER) {
		for (int i = 0; i < n; i++) {
			m.inputs[M::CLOCK_INPUT].setVoltage(10.f); run(48);
			m.inputs[M::CLOCK_INPUT].setVoltage(0.f); run(per - 48);
		}
	}
	void tap(int in, int ch = 0) {
		m.inputs[in].setVoltage(10.f, ch); run(64);
		m.inputs[in].setVoltage(0.f, ch); run(64);
	}
	std::vector<Note> of(int p) { std::vector<Note> v; for (auto& n : notes) if (n.player == p) v.push_back(n); return v; }
};

static void blank(M& m, int n, int len = 16) {
	for (int i = 0; i < IQ_MAXSEQ; i++) { m.seq[i].clear(); m.seq[i].len = len; m.seq[i].put(0, (float)i, 2, 80); }
	m.nSeq = n;
}
// the engine alone, for long runs
static void tick(M& m, int n = 1) { for (int i = 0; i < n; i++) m.halfTick(); }
// the first n channels on
static void chans(M& m, int n) { for (int p = 0; p < IQ_P; p++) m.pl[p].on = p < n; m.countOn(); }
// every sequence played as many times as make `bars` bars, and FOLLOW at its centre
static void stayBars(M& m, float bars) {
	for (int i = 0; i < IQ_MAXSEQ; i++)
		m.seq[i].reps = clamp((int)std::round(bars * m.barSteps() / m.seq[i].len), 1, IQ_MAXREPS);
	m.params[M::STAY_PARAM].setValue(0.f);
}
static void start(M& m, int channels, int spread, float stay, float follow, float rest = 0.f) {
	chans(m, channels);
	m.params[M::SPREAD_PARAM].setValue((float)spread);
	stayBars(m, stay);
	m.params[M::STAY_PARAM].setValue(follow);
	m.params[M::REST_PARAM].setValue(rest);
	m.readKnobs();
	m.doReset();
}

int main() {
	printf("a sequence plays as written\n");
	{
		Rig r;
		blank(r.m, 2);
		r.m.seq[0].clear();
		r.m.seq[0].put(0, 0, 4, 100); r.m.seq[0].put(4, 4, 1, 50); r.m.seq[0].put(5, 7, 1, 60); r.m.seq[0].put(10, 12, 6, 70);
		chans(r.m, 1); stayBars(r.m, 64);
		r.clock(32);
		auto n = r.of(0);
		int at[4] = {0, 4, 5, 10}, ln[4] = {4, 1, 1, 6}; float st[4] = {0, 4, 7, 12}, vl[4] = {10, 5, 6, 7};
		bool ok = n.size() == 8, lens = ok;
		for (size_t i = 0; ok && i < n.size(); i++) {
			int k = (int)i % 4;
			int64_t want = (at[k] + 16 * ((int)i / 4)) * PER;
			if (std::llabs(n[i].at - want) > 49 || std::fabs(n[i].v - st[k] / 12.f) > 1e-5f || std::fabs(n[i].vel - vl[k]) > 1e-4f) ok = false;
			if (std::fabs((double)n[i].len - 1.0 * ln[k] * PER) > 60) lens = false;
		}
		check(ok, "eight notes over two passes, at their steps, pitches and velocities");
		check(lens, "each gate is the whole of its own note by default");
	}
	{
		Rig r;
		blank(r.m, 1); r.m.seq[0].clear();
		for (int i = 0; i < 16; i++) r.m.seq[0].put(i, 0, 1, 80);
		chans(r.m, 1);
		r.clock(64);
		check(r.of(0).size() == 64, string::f("repeated notes at 100%% are still 64 gates (%d)", (int)r.of(0).size()));
		check(r.minLow >= 47, string::f("with at least 1 ms low between them (%d samples)", r.minLow));
	}
	{
		Rig r; blank(r.m, 1); r.m.seq[0].clear(); r.m.seq[0].put(0, 0, 8, 80); chans(r.m, 3);
		r.m.pl[0].gate = 6; r.m.pl[1].gate = 2;
		r.clock(16);
		auto a = r.of(0), b = r.of(1), c = r.of(2);
		check(std::llabs(a[0].len - 4 * PER) < 60 && std::llabs(b[0].len - 240) < 4 && std::llabs(c[0].len - 8 * PER) < 60,
		      "gate length by channel: one note at 50%, as a 5 ms trigger, and at 100%");
	}
	printf("the scale and the octave\n");
	{
		Rig r;
		blank(r.m, 1); r.m.seq[0].clear();
		for (int i = 0; i < 12; i++) r.m.seq[0].put(i, (float)i, 1, 80);
		chans(r.m, 2); r.set(M::SCALE_PARAM, 1.f); r.set(M::ROOT_PARAM, 2.f);
		r.m.pl[1].oct = -2;
		r.clock(16);
		const sfs::Scale& S = sfs::SCALES[1];
		bool on = true, oct = true;
		auto a = r.of(0), b = r.of(1);
		for (auto& n : a) {
			float s = n.v * 12.f - 2.f; s -= 12.f * std::floor(s / 12.f + 1e-4f);
			bool hit = false;
			for (int k = 0; k < S.size; k++) if (std::fabs(S.intervals[k] - s) < 0.01f) hit = true;
			on &= hit;
		}
		for (size_t i = 0; i < a.size() && i < b.size(); i++) oct &= std::fabs(a[i].v - 2.f - b[i].v) < 1e-5f;
		check(a.size() == 12 && on, string::f("twelve chromatic notes all land on D %s", S.longName));
		check(b.size() == 12 && oct, "a channel two octaves down is exactly two volts down");
		check(r.m.seq[0].st[1].pitch == 1.f, "and the notes themselves are not changed");
		bool fold = true;
		for (int i = 0; i < sfs::NUM_SCALES; i++) {
			sfs::BusScale s; sfs::busScaleFromIndex(i, s); s = iqFold(s);
			for (int d = -30; d <= 30; d++) if (iqDegree(s.degree(d), s) != d || (d > -30 && s.degree(d) <= s.degree(d - 1))) fold = false;
		}
		check(fold, "every scale: row d of the roll is degree d, and each row is above the last");
	}
	printf("speed\n");
	{
		Rig r;
		blank(r.m, 1); r.m.seq[0].clear();
		for (int i = 0; i < 16; i += 2) r.m.seq[0].put(i, (float)i, 2, 80);
		chans(r.m, 4);
		for (int p = 0; p < 4; p++) r.m.pl[p].speed = p;
		r.clock(1); r.notes.clear(); r.m.doReset(); r.t0 = r.frame;
		r.clock(64);
		int want[4] = {8, 16, 32, 64};
		bool n = true, t = true;
		for (int p = 0; p < 4; p++) {
			auto v = r.of(p);
			if ((int)v.size() != want[p]) n = false;
			int64_t gap = 64 * (int64_t)PER / want[p];
			for (size_t i = 0; i < v.size(); i++) if (std::llabs(v[i].at - (int64_t)i * gap) > 60) t = false;
		}
		check(n, "64 clocks: 8, 16, 32 and 64 notes at /4, /2, x1 and x2");
		check(t, "every one on its place, x2's between the pulses included");
		// x2 with an odd length, then back to x1, must land on the clock again
		r.m.seq[0].setLen(15);
		r.clock(15); r.m.pl[3].speed = 2; r.clock(60); r.notes.clear(); r.clock(60);
		bool onClock = true;
		for (auto& k : r.of(3)) if ((k.at % PER) > 60) onClock = false;
		check(onClock, "a channel back from x2 plays on the clock");
	}
	printf("STAY\n");
	{
		for (float bars : {1.f, 2.f, 8.f, 32.f}) {
			M m; blank(m, 8); m.endMode = IQ_END_STAY;
			start(m, 1, 3, bars, 0.f);
			int b = 0;
			while (m.run[0].pos < 2 && b < 4000) { tick(m); b++; }
			check(b == (int)(2 * bars * 32) + 1, string::f("STAY %g: moves on every %g bars", bars, (b - 1) / 64.f));
		}
		M m; blank(m, 8); for (int i = 0; i < 8; i++) m.seq[i].setLen(i & 1 ? 64 : 16);
		m.endMode = IQ_END_STAY; start(m, 1, 3, 8.f, 0.f);
		int b = 0; while (m.run[0].pos < 2 && b < 4000) { tick(m); b++; }
		check(b == 16 * 32 + 1, "8 bars is 8 passes of a 1-bar sequence and 2 of a 4-bar one");
	}
	printf("each sequence's count, and FOLLOW\n");
	{
		M m; blank(m, 8); m.endMode = IQ_END_STAY;
		check(m.seq[0].times(16) == 8 && m.seq[3].reps == 0, "a sequence with no count of its own plays as many times as make 8 bars");
		m.seq[2].setLen(64);
		check(m.seq[2].times(16) == 2, "a 4-bar one twice");
		int want[4] = {3, 1, 5, 2};
		for (int i = 0; i < 4; i++) m.seq[i].reps = want[i];
		start(m, 1, 3, 8.f, 0.f);
		for (int i = 0; i < 4; i++) m.seq[i].reps = want[i];
		m.seq[2].setLen(16);
		int64_t last = 0, pos = 0; std::vector<int> got;
		for (int64_t i = 0; i < 32 * 40 && got.size() < 4; i++) { tick(m); if (m.run[0].pos != pos) { got.push_back((int)((i - last) / 32)); last = i; pos = m.run[0].pos; } }
		check(got.size() == 4 && got[0] == 3 && got[1] == 1 && got[2] == 5 && got[3] == 2,
		      string::f("each sequence is played the number of times it says (%d %d %d %d)", got.size() > 0 ? got[0] : -1, got.size() > 1 ? got[1] : -1, got.size() > 2 ? got[2] : -1, got.size() > 3 ? got[3] : -1));
		for (float fo : {-1.f, -0.5f, 0.f, 0.02f, 0.5f, 1.f}) {
			M v; blank(v, 64); v.endMode = IQ_END_ROUND; start(v, 1, 3, 16.f, fo);
			int lo = 1 << 20, hi = 0; int64_t l = 0, ps = 0; double sum = 0; int n = 0;
			for (int64_t i = 0; i < 32 * 16 * 500; i++) { tick(v); if (v.run[0].pos != ps) { int k = (int)((i - l) / 32); if (n) { lo = std::min(lo, k); hi = std::max(hi, k); sum += k; } n++; l = i; ps = v.run[0].pos; } }
			int wl = fo < 0 ? (int)std::round(16 * std::pow(4.f, fo)) : 16, wh = fo > 0.03f ? (int)std::round(16 * std::pow(4.f, fo)) : 16;
			check(lo >= wl && hi <= wh && lo <= wl + 1 && hi >= wh - 3, string::f("FOLLOW %+.2f: 16 times is played %d to %d times, %.1f on average", fo, lo, hi, sum / std::max(1, n - 1)));
		}
		for (float v : {-1.f, -0.2f, 0.f, 0.5f}) printf("        Follow: %s\n", iqFollowText(v).c_str());
	}
	printf("SPREAD\n");
	for (int sp = 0; sp <= 8; sp++) {
		int worst = 0, seen = 0; bool passed = false;
		for (int trial = 0; trial < 12; trial++) {
			M m; blank(m, 64); m.endMode = IQ_END_ROUND;
			for (int i = 0; i < 64; i++) m.seq[i].setLen(16 * (1 + (i * 7 + trial) % 4));
			m.leadNoPass = trial & 1;
			start(m, 8, sp, 2.f, 1.f, 0.2f);
			m.pl[3].pace = 0; m.pl[5].pace = 8; m.pl[6].speed = 1; m.pl[7].speed = 3;
			for (int i = 0; i < 32 * 400; i++) {
				tick(m);
				int64_t lo = INT64_MAX, hi = 0;
				for (int p = 0; p < 8; p++) { lo = std::min(lo, m.run[p].pos); hi = std::max(hi, m.run[p].pos); }
				worst = std::max(worst, (int)(hi - lo));
				if (m.leadNoPass) for (int p = 1; p < 8; p++) if (m.run[p].pos > m.run[0].pos) passed = true;
			}
			seen = std::max(seen, (int)m.run[0].pos);
		}
		int allow = std::max(1, sp);
		if (sp == 0) allow = 64;   // everyone jumps to the lead's sequence at the end of its own pass
		check(worst <= allow && !passed && seen > 20, string::f("SPREAD %d: never more than %d apart, no one passes the lead, and they get on (%d)", sp, worst, seen));
	}
	{
		M m; blank(m, 64); m.endMode = IQ_END_ROUND; start(m, 8, 0, 2.f, 1.f);
		int apart = 0;
		for (int i = 0; i < 32 * 200; i++) { tick(m); for (int p = 1; p < 8; p++) if (m.run[p].pos != m.run[0].pos) apart++; }
		check(apart == 0, "SPREAD 0 with 1-bar sequences: everyone changes on the same step");
	}
	printf("relations\n");
	{
		auto build = [](M& m, int rel, int by, int spread) {
			blank(m, 64); m.endMode = IQ_END_ROUND;
			start(m, 3, spread, 2.f, 0.8f);
			m.pl[1].rel = rel; m.pl[1].by = by;
			m.pl[2].pace = 8;
		};
		for (int by : {0, 1, 4}) {
			M m; build(m, IQ_BEHIND, by, 3); int64_t mn = 99, mx = -99;
			for (int i = 0; i < 32 * 600; i++) { tick(m); if (m.run[0].pos >= by) { int64_t d = m.run[0].pos - m.run[1].pos; mn = std::min(mn, d); mx = std::max(mx, d); } }
			check(mn == by && mx <= std::max(by, 3) + 1 && m.run[0].pos > 50, string::f("BEHIND %d: %d to %d behind, and the lead is not held up", by, (int)mn, (int)mx));
		}
		{
			M m; build(m, IQ_AHEAD, 2, 5); int64_t mn = 99;
			for (int i = 0; i < 32 * 600; i++) { tick(m); if (i > 32 * 4) mn = std::min(mn, m.run[1].pos - m.run[0].pos); }
			check(mn >= 1 && m.run[1].pos - m.run[0].pos >= 1, string::f("AHEAD 2: never less than %d ahead of the lead", (int)mn));
		}
		for (int by : {0, 1, 3}) {
			M m; build(m, IQ_FOLLOW, by, 8); bool ok = true; int64_t moved = -1; int64_t last = 0; int n = 0;
			m.pl[0].pace = 8; m.params[M::STAY_PARAM].setValue(0.f); m.readKnobs();
			for (int i = 0; i < 32 * 600; i++) {
				int64_t b0 = m.run[0].pos, b1 = m.run[1].pos;
				tick(m);
				if (m.run[0].pos != b0) moved = i;
				if (m.run[1].pos != b1) { last = i; n++; if (last - moved != by * 32) ok = false; }
			}
			check(ok && n > 20, string::f("FOLLOW %d: moves %d passes after the lead, %d times", by, by, n));
		}
		{
			M m; build(m, IQ_TOGETHER, 1, 4); bool ok = true;
			for (int i = 0; i < 32 * 600; i++) { tick(m); if (m.run[0].pos != m.run[1].pos) ok = false; }
			check(ok, "TOGETHER: always the same sequence");
		}
		{
			M m; build(m, IQ_APART, 2, 6); int64_t mn = 99;
			for (int i = 0; i < 32 * 600; i++) { tick(m); if (m.run[0].pos >= 3) mn = std::min(mn, (int64_t)std::llabs(m.run[0].pos - m.run[1].pos)); }
			check(mn >= 2 && m.run[1].pos > 40, string::f("APART 2 from a lead no one passes: never closer than %d", (int)mn));
			M w; blank(w, 64); w.endMode = IQ_END_ROUND; w.leadNoPass = false; start(w, 2, 6, 2.f, 0.8f);
			w.pl[1].rel = IQ_APART; w.pl[1].by = 2; mn = 99;
			for (int i = 0; i < 32 * 600; i++) { tick(w); if (i > 32 * 6) mn = std::min(mn, (int64_t)std::llabs(w.run[0].pos - w.run[1].pos)); }
			check(mn >= 1, string::f("APART 2 when it may pass: never closer than %d", (int)mn));
		}
	}
	{
		Rig r;
		r.m.pl[1].rel = IQ_CANON; r.m.pl[1].by = 3; r.m.pl[1].oct = 1;
		r.m.pl[2].rel = IQ_CANON; r.m.pl[2].to = 1; r.m.pl[2].by = 2;
		chans(r.m, 3); stayBars(r.m, 2); r.set(M::REST_PARAM, 0.3f);
		r.m.leadNoRest = false;
		r.clock(16 * 24);
		auto a = r.of(0), b = r.of(1), c = r.of(2);
		bool ok = b.size() > 60 && c.size() > 60, ok2 = ok;
		for (size_t i = 0; i < b.size(); i++) if (b[i].at - a[i].at != 12 * PER || std::fabs(b[i].v - a[i].v - 1.f) > 1e-5f) ok = false;
		for (size_t i = 0; i < c.size(); i++) if (c[i].at - a[i].at != 20 * PER || std::fabs(c[i].v - a[i].v) > 1e-5f) ok2 = false;
		check(ok, string::f("CANON 3: %d notes exactly 3 beats after the lead's, an octave up", (int)b.size()));
		check(ok2, "a canon of a canon: 2 beats after that, at its own octave");
	}
	printf("the lead\n");
	{
		M m; blank(m, 64); m.endMode = IQ_END_ROUND; start(m, 4, 3, 1.f, 0.5f);
		m.leadOnNext = true; tick(m, 32 * 100);
		check(m.run[0].pos == 0 && m.run[3].pos == 0, "MOVES ON NEXT: nobody leaves the first sequence in 100 bars");
		m.run[0].next = true; tick(m, 32 * 1);
		check(m.run[0].pos == 1, "and one NEXT moves the lead on one, at the end of its pass");
		tick(m, 32 * 60);
		check(m.run[0].pos == 1, "only one");
		M f; blank(f, 64); f.endMode = IQ_END_ROUND; start(f, 4, 1, 1.f, 0.f); f.leadFreeSpread = true;
		f.pl[2].speed = 0;
		int64_t mx = 0; for (int i = 0; i < 32 * 40; i++) { tick(f); mx = std::max(mx, f.run[0].pos - f.run[2].pos); }
		check(f.run[0].pos >= 38 && mx > 1, string::f("IGNORES SPREAD: the lead moves every bar, up to %d ahead of a slow player", (int)mx));
		M s; blank(s, 4); start(s, 4, 3, 2.f, 0.5f, 1.f);
		bool lead = false, oth = false; for (int i = 0; i < 32 * 60; i++) { tick(s); lead |= s.run[0].rest; for (int p = 1; p < 4; p++) if (s.run[p].on && !s.run[p].rest) oth = true; }
		check(!lead && !oth, "NEVER RESTS: at REST 100% the lead plays and no one else does");
	}
	{
		Rig r; blank(r.m, 64); r.m.endMode = IQ_END_ROUND;
		sfs::previewConnect(r.m.inputs[M::NEXT_INPUT], 4);
		stayBars(r.m, 64); r.set(M::STAY_PARAM, 0.f); r.set(M::SPREAD_PARAM, 8.f);
		r.clock(4); r.tap(M::NEXT_INPUT, 0); r.clock(16); r.tap(M::NEXT_INPUT, 2); r.clock(16);
		check(r.m.run[0].pos == 1 && r.m.run[1].pos == 0 && r.m.run[2].pos == 1 && r.m.run[3].pos == 0, "NEXT, polyphonic: channel 1 moves the lead, channel 3 moves channel 3");
		check(r.moves[0] == 1 && r.moves[1] == 0 && r.moves[2] == 1, "and MOVE sends one trigger for each");
	}
	printf("no one is left waiting\n");
	{
		int stuck = 0, still = 0; std::string which;
		uint32_t seed = 1;
		for (int t = 0; t < 3000; t++) {
			IqRng g(seed++);
			M m; int N = 3 + g.below(20);
			blank(m, N);
			for (int i = 0; i < N; i++) m.seq[i].setLen(16 * (1 + g.below(3)) + (g.below(4) == 0 ? 2 * g.below(4) : 0));
			m.endMode = g.below(2) ? IQ_END_ROUND : IQ_END_TOGETHER;
			m.entry = g.below(6);
			m.leadNoPass = g.below(2); m.leadFreeSpread = g.below(2);
			for (int p = 0; p < 8; p++) {
				m.pl[p].rel = g.below(IQ_NREL); m.pl[p].to = g.below(std::max(1, p)); m.pl[p].by = g.below(9);
				m.pl[p].pace = g.below(IQ_NPACE); m.pl[p].speed = g.below(IQ_NSPEED);
			}
			m.seed = g.next();
			start(m, 1 + g.below(8), g.below(9), 1.f + g.below(3), g.uni());
			// a long time, with every stay at most a few bars, must end laps
			int laps = 0;
			tick(m, 32 * 2000);
			int64_t mid[8]; for (int p = 0; p < 8; p++) mid[p] = m.run[p].pos;
			tick(m, 32 * 1000);
			if (m.endMode == IQ_END_ROUND)
				for (int p = 0; p < m.nPlay; p++) if (m.run[p].pos == mid[p] && m.rel(p) != IQ_CANON) { still++; }
			laps = m.endMode == IQ_END_ROUND ? (int)(m.run[0].pos / N) : 0;
			if (m.endMode == IQ_END_TOGETHER) {
				bool back = false; int64_t prev = m.run[0].pos;
				for (int i = 0; i < 32 * 8000 && !back; i++) { tick(m); if (m.run[0].pos < prev) back = true; prev = m.run[0].pos; }
				laps = back;
			}
			if (!laps) { stuck++; if (which.empty()) which = string::f(" (first: seed %d)", (int)seed - 1); }
		}
		check(stuck == 0, string::f("3000 random ensembles: %d stop moving%s", stuck, which.c_str()));
		check(still == 0, string::f("and every channel in them is still moving after 2000 bars (%d not)", still));
	}
	printf("GATHER\n");
	{
		Rig r; blank(r.m, 32); r.m.endMode = IQ_END_ROUND;
		chans(r.m, 8); r.set(M::SPREAD_PARAM, 8.f); stayBars(r.m, 2); r.set(M::STAY_PARAM, 1.f);
		r.m.pl[4].rel = IQ_BEHIND; r.m.pl[4].by = 3; r.m.pl[6].rel = IQ_CANON;
		sfs::previewConnect(r.m.inputs[M::NEXT_INPUT], 1);
		r.clock(16 * 40);
		r.set(M::GATHER_PARAM, 1.f);
		r.run(200); r.clock(1); int64_t f = r.m.gatherPos;
		r.clock(16 * 16);
		bool all = true; for (int p = 0; p < 8; p++) if (p != 6 && r.m.run[p].pos != f) all = false;
		check(all && r.m.gathered, string::f("everyone is on the front channel's sequence (%d)", (int)f + 1));
		r.clock(16 * 20); all = true; for (int p = 0; p < 8; p++) if (p != 6 && r.m.run[p].pos != f) all = false;
		check(all, "and stays there");
		r.tap(M::NEXT_INPUT); r.clock(32); all = true; for (int p = 0; p < 8; p++) if (p != 6 && r.m.run[p].pos != f + 1) all = false;
		check(all, "NEXT moves the whole group on one");
		r.set(M::GATHER_PARAM, 0.f); r.clock(16 * 40);
		int64_t lo = 1 << 20, hi = 0; for (int p = 0; p < 8; p++) if (p != 6) { lo = std::min(lo, r.m.run[p].pos); hi = std::max(hi, r.m.run[p].pos); }
		check(hi > f + 3 && hi > lo, "let go, they spread out again");
	}
	printf("the end\n");
	for (int e = 0; e < IQ_NEND; e++) {
		Rig r; blank(r.m, 5); r.m.endMode = e; stayBars(r.m, 1); r.set(M::STAY_PARAM, 0.5f);
		r.clock(1); r.eoc = 0;
		int c = 0; bool behind = false;
		while (!r.eoc && c < 16 * 200) { r.clock(1); c++; }
		if (e == IQ_END_TOGETHER) {
			for (int p = 0; p < 4; p++) if (r.m.run[p].pos != 0 || r.m.run[p].step != 1) behind = true;
			check(r.eoc == 1 && !behind, string::f("together: after %d bars everyone starts the first sequence on the same step", c / 16));
		}
		if (e == IQ_END_ROUND) { r.clock(16 * 60); check(r.eoc > 3, string::f("going round: EOC once a lap (%d)", r.eoc)); }
		if (e == IQ_END_STAY) { r.clock(16 * 30); bool all = true; for (int p = 0; p < 4; p++) all &= r.m.run[p].pos == 4; size_t n = r.notes.size(); r.clock(16); check(all && r.eoc == 1 && r.notes.size() > n, "staying: one EOC, everyone still playing the last sequence"); }
		if (e == IQ_END_STOP) { r.clock(16); size_t n = r.notes.size(); r.clock(16 * 30); check(r.eoc == 1 && r.notes.size() == n, "stopping: one EOC, then silence"); r.m.doReset(); r.clock(32); check(r.notes.size() > n, "and RESET starts it again"); }
		if (e == IQ_END_EACH) {
			int64_t lastAt[4] = {}; for (auto& n : r.notes) lastAt[n.player] = n.at;
			std::set<int64_t> when(lastAt, lastAt + 4);
			size_t n = r.notes.size(); r.clock(16 * 30);
			check(r.eoc == 1 && r.notes.size() == n && when.size() >= 3, string::f("each in its own time: the four stop in %d different bars, one EOC after the last, then silence", (int)when.size()));
			r.m.endMode = IQ_END_STAY; r.clock(16); check(r.notes.size() > n, "and changing how it ends brings them back");
		}
	}
	printf("coming in, going away, and being sent somewhere\n");
	{
		Rig r; blank(r.m, 16); r.m.entry = 2; stayBars(r.m, 4); r.set(M::STAY_PARAM, 0.f);
		r.clock(16 * 10);
		bool ok = true; for (int p = 0; p < 4; p++) if (std::llabs(r.of(p)[0].at - (int64_t)p * 32 * PER) > 49) ok = false;
		check(ok, "two bars apart: channels 1 to 4 enter at bars 1, 3, 5 and 7");
		r.clock(5); chans(r.m, 6); r.clock(16 * 14);
		int64_t lo = 99; for (int p = 0; p < 4; p++) lo = std::min(lo, r.m.run[p].pos);
		check(r.m.run[5].on && r.m.run[5].pos >= 1 && r.m.run[5].pos >= lo - 1, "channels added later come in where the one furthest back is");
		chans(r.m, 2); r.run(100); r.notes.clear(); r.clock(32);
		check(r.of(2).empty() && r.m.outputs[M::GATE_OUTPUT].getChannels() == 2, "two channels on: two channels out");
		{
			Rig s; blank(s.m, 16); stayBars(s.m, 2); s.m.pl[1].on = false; s.m.pl[6].on = true;
			s.clock(16 * 6); s.notes.clear(); s.clock(32);
			check(s.of(1).empty() && !s.of(6).empty() && !s.of(0).empty() && s.m.outputs[M::GATE_OUTPUT].getChannels() == 7 && !s.m.run[1].on, "channels 1, 3, 4 and 7 on: 2 is silent and has no place, 7 plays on cable channel 7");
			s.m.pl[0].on = false; s.m.spread = 0; s.clock(16 * 40); s.notes.clear(); s.clock(32);
			check(s.of(0).empty() && !s.of(2).empty() && s.m.run[2].pos > 3, "with the lead off the rest carry on");
		}
		r.m.cueReq = 11 | 0xFF00; r.clock(17);
		check(r.m.run[0].pos == 11 && r.m.run[1].pos == 11, "everyone goes to sequence 12 at the end of the pass");
	}
	printf("MUTE, RUN, RESET and the seed\n");
	{
		Rig r; r.m.sameChoices = true; stayBars(r.m, 2); r.set(M::STAY_PARAM, 1.f); r.set(M::REST_PARAM, 0.4f);
		sfs::previewConnect(r.m.inputs[M::RESET_INPUT], 1);
		auto take = [&]() { r.tap(M::RESET_INPUT); r.notes.clear(); r.t0 = r.frame; r.clock(16 * 30); std::vector<float> v; for (auto& n : r.notes) { v.push_back((float)(n.at / 100)); v.push_back(n.v); } return v; };
		auto a = take(), b = take(); r.m.sameChoices = false; auto c = take();
		check(a == b && a.size() > 200, string::f("'the same choices again': two runs of %d notes are identical", (int)a.size() / 2));
		check(a != c, "'new random choices': the next is not");
		sfs::previewConnect(r.m.inputs[M::MUTE_INPUT], 4);
		r.m.inputs[M::MUTE_INPUT].setVoltage(10.f, 1); r.notes.clear(); r.clock(16 * 10);
		check(r.of(1).empty() && !r.of(0).empty() && !r.of(2).empty(), "MUTE channel 2 silences channel 2 only");
		r.set(M::RUN_PARAM, 0.f); r.run(10); int64_t h = r.m.h; r.notes.clear(); r.clock(20);
		check(r.notes.empty() && r.m.h == h, "stopped: silent, and nobody moves");
		r.set(M::RUN_PARAM, 1.f); r.clock(20);
		check(r.m.h >= h + 39 && r.m.h <= h + 41, "running again carries on from there");
	}
	printf("writing\n");
	{
		M m; bool ok = true, rep = true; int empty = 0;
		for (int t = 0; t < 300; t++) {
			m.setMeter(t % IQ_NMETER);
			m.params[M::SCALE_PARAM].setValue((float)(t % sfs::NUM_SCALES)); m.readKnobs();
			m.generateSet(t + 1, 53);
			for (int i = 0; i < 53; i++) {
				const IqSeq& q = m.seq[i];
				if (q.empty()) empty++;
				if (q.len < 1 || q.len > IQ_MAXBARS * m.barSteps() || q.len % m.barSteps()) ok = false;
				int end = 0;
				for (int s = 0; s < q.len; s++) if (q.st[s].len) { if (s < end || s + q.st[s].len > q.len || std::fabs(q.st[s].pitch) > 60.f) ok = false; end = s + q.st[s].len; }
			}
			std::vector<float> a; for (int i = 0; i < 53; i++) for (int s = 0; s < 32; s++) a.push_back(m.seq[i].st[s].pitch * m.seq[i].st[s].len);
			m.generateSet(t + 1, 53);
			size_t k = 0; for (int i = 0; i < 53; i++) for (int s = 0; s < 32; s++) if (a[k++] != m.seq[i].st[s].pitch * m.seq[i].st[s].len) rep = false;
		}
		check(ok && !empty, string::f("300 generated sets: whole bars, no note overlaps another (%d empty)", empty));
		check(rep, "the same seed writes the same set");
		IqSeq q; q.put(0, 0, 8, 80); q.put(4, 5, 2, 80); q.put(6, 7, 4, 80); q.put(3, 9, 5, 80);
		check(q.st[0].len == 3 && q.st[3].len == 5 && !q.st[4].len && !q.st[6].len, "a note put down cuts the one before and covers the ones under it");
		M n; IqSeq o = n.seq[6]; n.reverseSeq(6); n.reverseSeq(6); n.rotateSeq(6, 5); n.rotateSeq(6, -5);
		bool same = true; for (int i = 0; i < o.len; i++) if (o.st[i].len != n.seq[6].st[i].len || (o.st[i].len && o.st[i].pitch != n.seq[6].st[i].pitch)) same = false;
		check(same, "reversed twice and rotated there and back, a sequence is unchanged");
	}
	printf("the screen\n");
	{
		M m; IncquencerDisplay d; d.module = &m; d.box.size = mm2px(Vec(IQ_SW, IQ_SH));
		m.params[M::SCALE_PARAM].setValue(1.f); m.readKnobs();
		check(m.tab == IQT_MAP, "a new module opens on ARRANGEMENT"); m.tab = IQT_SEQ;
		m.seq[0].clear(); m.rowBase = 0;
		auto at = [&](int st, int row, float fx = 0.5f) { return Vec(IQ_X0 + (st + fx) * d.stepW(), d.rowY(row) + 0.5f * d.rowH()); };
		Vec z(0, 0);
		d.press(at(4, 3), GLFW_MOUSE_BUTTON_LEFT); d.dragTo(at(7, 9), z); d.release();
		check(m.seq[0].st[4].len == 4 && std::fabs(m.seq[0].st[4].pitch - m.sc.degree(3)) < 1e-4f, "press and drag right: a note four steps long where it was pressed");
		d.press(at(5, 3), GLFW_MOUSE_BUTTON_LEFT); d.dragTo(at(9, 5), z); d.release();
		check(!m.seq[0].st[4].len && m.seq[0].st[8].len == 4 && std::fabs(m.seq[0].st[8].pitch - m.sc.degree(5)) < 1e-4f, "dragged: it moves in time and pitch");
		d.press(at(11, 5, 0.9f), GLFW_MOUSE_BUTTON_LEFT); d.dragTo(at(9, 5), z); d.release();
		check(m.seq[0].st[8].len == 2, "dragged by its right end: shorter");
		{
			int n = -1;
			Vec end(IQ_X0 + 10.f * d.stepW() - 0.2f, d.rowY(5) + 0.5f * d.rowH()), body = at(8, 5, 0.5f);
			bool ok = d.noteHit(end, n) == 2 && n == 8 && d.noteHit(body, n) == 1 && n == 8 && d.noteHit(at(12, 5), n) == 0;
			check(ok && d.lenText(2) == "2 steps" && d.lenText(16) == "1 bar" && d.lenText(8) == "2 beats", "the grip drawn at a note's end is where a press lengthens it");
			d.press(Vec(IQ_X0 + 9.5f * d.stepW(), IQ_VY + 0.2f * IQ_VH), GLFW_MOUSE_BUTTON_LEFT); d.release();
			check(m.seq[0].st[8].vel == 80, "velocity is set from any step of a note");
		}
		d.press(Vec(IQ_X0 + 8.5f * d.stepW(), IQ_VY + 0.5f * IQ_VH), GLFW_MOUSE_BUTTON_LEFT); d.release();
		check(m.seq[0].st[8].vel == 50, "velocity set by height");
		d.press(at(8, 5, 0.3f), GLFW_MOUSE_BUTTON_LEFT); d.release();
		check(m.seq[0].empty(), "clicked: gone");
		check(m.tab == IQT_SEQ, "(on the SEQUENCE tab)"); d.press(Vec(IQ_X0 + IQ_XW * 9.5f / 16.f, IQ_TY + 1.f), GLFW_MOUSE_BUTTON_LEFT);
		bool on = m.sel == 9;
		d.dragTo(Vec(IQ_X0 + IQ_XW * 12.5f / 16.f, 40.f), z); d.release();
		check(on && m.sel == 12 && m.tab == IQT_SEQ, "a cell of the strip opens that sequence, and a drag along it goes through them");
		d.press(Vec(d.tabX(IQT_MAP) + 2.f, IQ_HY + 1.f), GLFW_MOUSE_BUTTON_LEFT);
		on = m.tab == IQT_MAP;
		d.press(Vec(IQ_X0 + IQ_XW * 3.5f / 16.f, IQ_MY + 6.5f * IQ_MP), GLFW_MOUSE_BUTTON_LEFT); d.release();
		check(on && m.sel == 3 && m.tab == IQT_SEQ, "on ARRANGEMENT, a click anywhere in a column opens that sequence");
		{
			typedef IncquencerDisplay D;
			float y = IQ_HY + 0.5f * IQ_HH;
			D::Slider l = d.cntSlider();
			int n0 = m.nSeq;
			d.press(Vec(D::slideX(l) + 0.5f, y), GLFW_MOUSE_BUTTON_LEFT); d.dragTo(Vec(D::slideX(l) + 0.5f, y), z);
			bool still = m.nSeq == n0;
			d.dragTo(Vec(l.x + l.w + 9.f, y), z); int top = m.nSeq;
			d.dragTo(Vec(l.x - 9.f, y), z); int bot = m.nSeq; d.release();
			check(still && top == IQ_MAXSEQ && bot == 1 && m.sel == 0, "the SEQUENCES slider: a press on its handle changes nothing, and it goes from 1 to 64");
			bool all = true;
			for (int v = 1; v <= IQ_MAXSEQ; v++) { l.v = (float)v; all &= D::slideV(l, D::slideX(l)) == v; }
			m.nSeq = n0;
			d.press(Vec(l.x + l.w + D::ARROW, y), GLFW_MOUSE_BUTTON_LEFT); d.release(); int up = m.nSeq;
			d.press(Vec(l.x - D::ARROW, y), GLFW_MOUSE_BUTTON_LEFT); d.release();
			d.press(Vec(l.x - D::ARROW, y), GLFW_MOUSE_BUTTON_LEFT); d.release();
			check(all && up == n0 + 1 && m.nSeq == n0 - 1, "its arrows add one and remove one");
			m.nSeq = n0;
			IqSeq was = m.seq[0]; l = d.lenSlider();
			d.press(Vec(l.x + l.w, y), GLFW_MOUSE_BUTTON_LEFT); d.release(); int longest = m.seq[0].len;
			d.press(Vec(l.x - D::ARROW, y), GLFW_MOUSE_BUTTON_LEFT); d.release(); int less = m.seq[0].len;
			m.seq[0].len = 20;                    // a bar and a quarter
			d.press(Vec(l.x + l.w + D::ARROW, y), GLFW_MOUSE_BUTTON_LEFT); d.release(); int next = m.seq[0].len;
			check(longest == 128 && less == 112 && next == 32, "the length slider goes in bars, and from between two bars to the next");
			m.seq[0] = was;
		}
		d.press(Vec(d.tabX(1) + 2.f, IQ_HY + 1.f), GLFW_MOUSE_BUTTON_LEFT);
		m.pl[4].rel = IQ_BEHIND;
		auto cell = [&](int p, int c, float fx) { return Vec(IQ_COLS[c].x + fx * IQ_COLS[c].w, IQ_PY + (p + 0.5f) * IQ_PP); };
		auto click = [&](Vec v) { d.press(v, GLFW_MOUSE_BUTTON_LEFT); d.release(); };
		d.press(cell(4, IQC_BY, 0.5f), GLFW_MOUSE_BUTTON_LEFT); d.dragTo(z, Vec(0, -8.f)); d.release();
		check(m.tab == IQT_CH && m.pl[4].by > 2, string::f("CHANNELS: BY dragged up (%d)", m.pl[4].by));
		int b0 = m.pl[4].by; click(cell(4, IQC_BY, 0.97f)); int b1 = m.pl[4].by; click(cell(4, IQC_BY, 0.03f)); click(cell(4, IQC_BY, 0.03f));
		check(b1 == b0 + 1 && m.pl[4].by == b0 - 1, "its arrows add one and remove one");
		click(cell(4, IQC_GATE, 0.03f)); int g1 = m.pl[4].gate; for (int i = 0; i < 20; i++) click(cell(4, IQC_GATE, 0.03f));
		check(iqGateText(g1) == "87.5%" && iqGateText(m.pl[4].gate) == "1 ms", "GATE goes down from 100% by way of 87.5% to a 1 ms trigger");
		bool was5 = m.pl[5].on; click(cell(5, IQC_NUM, 0.5f));
		check(!was5 && m.pl[5].on, "a click on a channel's number switches it on");
		click(Vec(IQ_PRIV_X + 3 * IQ_PRIV_P + 2.f, IQ_LY + 1.f));
		check(m.leadOnNext, "the lead's privileges are switches");
		size_t longest = 0; std::string which;
		for (int p = 0; p < 8; p++) for (int rel = 0; rel < IQ_NREL; rel++) for (int by : {0, 1, 16}) for (int c = 0; c < IQC_N; c++) {
			m.pl[p].rel = rel; m.pl[p].by = by; std::string h = d.help(cell(p, c, 0.5f));
			if (h.size() > longest) { longest = h.size(); which = h; }
		}
		check(longest < 135, string::f("the longest line of help is %d letters: \"%s\"", (int)longest, which.c_str()));
		m.tab = IQT_MAP; bool w2 = m.pl[2].on; click(Vec(4.f, IQ_MY + 2.5f * IQ_MP));
		check(w2 && !m.pl[2].on, "and so does its number on ARRANGEMENT");
	}
	printf("Incquencer Out\n");
	{
		Rig r; IncquencerOut o;
		for (int i = 0; i < IncquencerOut::OUTPUTS_LEN; i++) sfs::previewConnect(o.outputs[i], 1);
		chans(r.m, 5); stayBars(r.m, 1);
		modelIncquencer->slug = "Incquencer";
		r.m.model = modelIncquencer; o.model = modelIncquencerOut;
		r.m.rightExpander.module = &o; o.leftExpander.module = &r.m;
		bool ok = true; int gates = 0, moves = 0;
		float prev[IQO_NCOL][8] = {};
		for (int i = 0; i < 16 * 12 * PER; i++) {
			r.m.inputs[M::CLOCK_INPUT].setVoltage(i % PER < 48 ? 10.f : 0.f);
			r.a.frame = i;
			r.m.process(r.a); o.process(r.a);
			// the engine flips the messages at the end of the sample
			if (r.m.rightExpander.messageFlipRequested) { std::swap(r.m.rightExpander.producerMessage, r.m.rightExpander.consumerMessage); r.m.rightExpander.messageFlipRequested = false; }
			for (int c = 0; c < IQO_NCOL; c++) for (int p = 0; p < 8; p++) {
				float v = o.outputs[c * 8 + p].getVoltage();
				if (i > 0 && v != prev[c][p]) ok = false;
				prev[c][p] = p < 5 ? r.m.outputs[M::VOCT_OUTPUT + c].getVoltage(p) : c == IQO_VOCT ? r.m.vOut[p] : c == IQO_VEL ? r.m.velOut[p] : 0.f;
				if (c == IQO_GATE && v > 5.f) gates++;
				if (c == IQO_MOVE && v > 5.f) moves++;
			}
		}
		check(ok && gates > 1000 && moves > 100, "every jack carries its own channel, one sample later");
		o.leftExpander.module = nullptr; o.process(r.a);
		bool z = true; for (int i = 0; i < IncquencerOut::OUTPUTS_LEN; i++) z &= o.outputs[i].getVoltage() == 0.f;
		check(z, "and 0 V when it is moved away");
	}
	printf("MIDI files\n");
	{
		typedef std::vector<uint8_t> B;
		auto var = [](B& b, uint32_t v) { uint8_t t[5]; int n = 0; t[n++] = v & 127; while (v >>= 7) t[n++] = (v & 127) | 128; while (n) b.push_back(t[--n]); };
		auto be = [](B& b, uint32_t v, int n) { while (n--) b.push_back((uint8_t)(v >> (8 * n))); };
		struct Ev { uint32_t t; int order; B d; };
		auto track = [&](std::vector<Ev> e, uint32_t end) {
			std::stable_sort(e.begin(), e.end(), [](const Ev& a, const Ev& b) { return a.t != b.t ? a.t < b.t : a.order < b.order; });
			B b; uint32_t at = 0;
			for (auto& k : e) { var(b, k.t - at); at = k.t; b.insert(b.end(), k.d.begin(), k.d.end()); }
			var(b, end > at ? end - at : 0); b.push_back(0xFF); b.push_back(0x2F); b.push_back(0);
			B o = {'M', 'T', 'r', 'k'}; be(o, (uint32_t)b.size(), 4); o.insert(o.end(), b.begin(), b.end()); return o;
		};
		auto file = [&](int fmt, int ppq, std::vector<B> t) { B o = {'M', 'T', 'h', 'd'}; be(o, 6, 4); be(o, fmt, 2); be(o, (uint32_t)t.size(), 2); be(o, ppq, 2); for (auto& k : t) o.insert(o.end(), k.begin(), k.end()); return o; };
		auto note = [](std::vector<Ev>& e, uint32_t t, uint32_t len, int p, int v = 100, int ch = 0) {
			e.push_back({t, 2, {(uint8_t)(0x90 | ch), (uint8_t)p, (uint8_t)v}}); e.push_back({t + len, 1, {(uint8_t)(0x80 | ch), (uint8_t)p, 0}}); };
		auto text = [](std::vector<Ev>& e, uint32_t t, int type, const char* s) { B d = {0xFF, (uint8_t)type, (uint8_t)strlen(s)}; d.insert(d.end(), s, s + strlen(s)); e.push_back({t, 0, d}); };
		auto sig = [](std::vector<Ev>& e, uint32_t t, int n, int p2) { e.push_back({t, 0, {0xFF, 0x58, 4, (uint8_t)n, (uint8_t)p2, 24, 8}}); };
		const int Q = 480;

		// a score with a sequence to the bar, each bar in its own time signature
		{
			std::vector<Ev> e; text(e, 0, 3, "Score");
			int num[4] = {3, 4, 7, 2}, den[4] = {3, 2, 3, 2}; uint32_t at = 0;   // 3/8 4/4 7/8 2/4
			int len[4] = {6, 16, 14, 8};
			for (int i = 0; i < 4; i++) { sig(e, at, num[i], den[i]); note(e, at + 5, Q / 2 - 20, 60 + i); note(e, at + Q / 2 - 4, Q / 4, 67); text(e, at, 6, string::f("%d", i + 1).c_str()); at += (uint32_t)(Q * 4 * num[i] / (1 << den[i])); }
			B b = file(0, Q, {track(e, at)});
			sfs::MidiFile f; bool r = f.parse(b.data(), b.size());
			M m; auto c = m.cutMidi(f, -1, 1), k = m.cutMidi(f, -1, -1);
			bool ok = r && c.seqs.size() == 4 && k.seqs.size() == 4, mk = ok;
			for (int i = 0; ok && i < 4; i++) {
				const IqSeq& q = c.seqs[i];
				if (q.len != len[i] || q.st[0].pitch != i || q.st[0].len != 2 || q.st[2].pitch != 7 || q.st[2].len != 1) ok = false;
				if (!M::same(q, k.seqs[i])) mk = false;
			}
			check(ok, "a bar each of 3/8, 4/4, 7/8 and 2/4: sequences of 6, 16, 14 and 8 steps, loose timing rounded");
			check(mk && f.marks[2].name == "3", "cut at its markers: the same four");
			m.params[M::ROOT_PARAM].setValue(2.f); m.readKnobs();
			check(m.cutMidi(f, -1, 1).seqs[0].st[0].pitch == -2.f, "with ROOT at D, middle C is two below the root, so it still sounds as C");
		}
		// two tracks, one starting late, one with chords
		{
			std::vector<Ev> a, b, c; sig(a, 0, 3, 2); text(b, 0, 3, "Bass"); text(c, 0, 3, "Keys");
			for (int i = 0; i < 4; i++) note(b, Q * 3 * i, Q, 36 + i, 127);
			for (int i = 0; i < 3; i++) { note(c, Q * 3 * 2 + Q * i, Q, 60); note(c, Q * 3 * 2 + Q * i, Q, 64); note(c, Q * 3 * 2 + Q * i, Q, 67, 64); }
			note(c, Q * 3 * 3, 20, 84); note(c, Q * 3 * 3 + 10, Q, 72);       // a grace note, rounding to the same step
			B d = file(1, Q, {track(a, 0), track(b, 0), track(c, 0)});
			sfs::MidiFile f; f.parse(d.data(), d.size());
			M m; auto bass = m.cutMidi(f, 0, 0), keys = m.cutMidi(f, 1, 0);
			check(f.parts.size() == 2 && f.parts[0].name == "Bass" && f.parts[1].count == 11, "two parts with notes; the track with only a time signature is not one");
			check(bass.seqs[0].len == 48 && bass.seqs[0].st[36].pitch == -21.f && bass.seqs[0].st[0].vel == 100, "four bars of 3/4 bass");
			check(keys.seqs[0].len == 24 && keys.seqs[0].st[0].pitch == 7.f && keys.seqs[0].st[0].vel == 50 && keys.dropped == 7, "the late one starts at its own first bar; a chord keeps its top note, 7 left out");
			check(keys.seqs[0].st[12].pitch == 12.f, "a grace note does not replace the note it leads to");
			m.import(keys, M::TO_SET, f);
			check(m.nSeq == 1 && m.meter == 1, "replacing the set brings the time signature with it");
			m.import(bass, M::TO_END, f); m.sel = 0; m.import(bass, M::TO_ONE, f);
			check(m.nSeq == 2 && M::same(m.seq[0], m.seq[1]), "added to the end, and put into the sequence on screen");
			auto every = m.cutMidi(f, -1, 2);
			check(every.seqs.size() == 2 && every.seqs[0].len == 24, "cut every 2 bars");
		}
		// long, repeating, empty
		{
			std::vector<Ev> e;
			for (int i = 0; i < 100; i++) if (i != 5) note(e, Q * 4 * i, Q, 60 + (i < 4 ? 0 : i % 24));
			B d = file(1, Q, {track(e, 0)}); sfs::MidiFile f; f.parse(d.data(), d.size()); M m;
			auto w = m.cutMidi(f, -1, 0), b = m.cutMidi(f, -1, 1);
			check(w.seqs.size() == 1 && w.seqs[0].len == 128 && w.shortened == 1, "a 100-bar file into one sequence: the first 8 bars, and it says so");
			check(b.seqs.size() == 96 && b.repeats == 3, "a bar each: the empty one and 3 repeats are left out");
			m.import(b, M::TO_SET, f);
			check(m.nSeq == 64 && m.say.find("32 did not fit") != std::string::npos, "64 fit: \"" + m.say + "\"");
		}
		// running status, and files that are wrong
		{
			B t = {0, 0x90, 60, 100, 0x83, 0x60, 60, 0, 0, 62, 100, 0x83, 0x60, 62, 0, 0, 0xFF, 0x2F, 0};
			B tr = {'M', 'T', 'r', 'k'}; be(tr, (uint32_t)t.size(), 4); tr.insert(tr.end(), t.begin(), t.end());
			B d = file(0, Q, {tr}); sfs::MidiFile f;
			check(f.parse(d.data(), d.size()) && f.notes.size() == 2 && f.notes[1].at == 480 && f.notes[1].len == 480, "running status, and note-ons at velocity 0 as note-offs");
			B sm = d; sm[12] = 0xE7; sfs::MidiFile g; bool no = !g.parse(sm.data(), sm.size()) && !g.error.empty();
			check(no, "timed in film frames: refused, with a reason");
			IqRng r(5); int parsed = 0; M m;
			for (int i = 0; i < 200000; i++) {
				B x = d; int n = 1 + r.below(6);
				for (int k = 0; k < n; k++) x[(size_t)r.below((int)x.size())] = (uint8_t)r.next();
				if (r.below(3) == 0) x.resize((size_t)r.below((int)x.size()));
				sfs::MidiFile z; if (z.parse(x.data(), x.size())) { parsed++; m.cutMidi(z, -1, 1); m.cutMidi(z, 0, 0); m.cutMidi(z, -1, -1); }
			}
			check(parsed > 1000, string::f("200000 damaged files: no crash (%d could still be read)", parsed));
		}
		std::vector<std::string> v = {"In C 10.mid", "in c 2.mid", "In C 1.mid", "In C 02b.mid"};
		std::sort(v.begin(), v.end(), iqNatural);
		check(v[0] == "In C 1.mid" && v[1] == "in c 2.mid" && v[3] == "In C 10.mid", "a folder's files go in the order of their numbers");
	}
	printf("undo\n");
	{
		// enough of Rack for its own history to run: an engine, a history, the model
		rack::contextSet(new rack::Context);
		APP->engine = new rack::engine::Engine;
		APP->history = new rack::history::State;
		rack::plugin::Plugin* pg = new rack::plugin::Plugin; pg->slug = "SignalFunctionSet"; pg->version = "2";
		pg->addModel(modelIncquencer); rack::plugin::plugins.push_back(pg);
		M* m = new M; m->model = modelIncquencer;
		APP->engine->addModule(m);
		tick(*m, 32 * 40);
		int64_t at = m->run[0].pos, hh = m->h;
		std::vector<IqSeq> was(m->seq, m->seq + 16);
		iqEdit(m, "generate sequences", [=]() { m->generateSet(7, 53); });
		APP->history->undo();
		bool back = m->nSeq == 16; for (int i = 0; i < 16; i++) back &= M::same(was[(size_t)i], m->seq[i]);
		check(back && m->h == hh && m->run[0].pos == at, "undo puts the set back and no one loses their place");
		APP->history->redo();
		check(m->nSeq == 53, "redo brings the new one back");
		IncquencerDisplay d; d.module = m; d.box.size = mm2px(Vec(IQ_SW, IQ_SH));
		m->seq[0].clear(); m->sel = 0; m->rowBase = 0; m->tab = IQT_SEQ;
		d.undoJ = iqBefore(m);
		d.press(Vec(IQ_X0 + 1.f, d.rowY(3) + 0.3f), GLFW_MOUSE_BUTTON_LEFT);
		bool e = d.edits();
		rack::widget::Widget::DragEndEvent de; d.onDragEnd(de);
		bool there = !m->seq[0].empty();
		APP->history->undo();
		check(e && there && m->seq[0].empty(), "a note drawn with the mouse can be undone");
		rack::contextSet(NULL);
	}
	printf("saving\n");
	{
		M a; a.generateSet(99, 40); a.nSeq = 33; a.seq[3].put(2, -3.7f, 3, 41); a.seq[4].reps = 13; a.setMeter(3); a.endMode = 2; a.entry = 4; a.leadOnNext = true; a.leadNoPass = false;
		a.ensemble(3); a.pl[5].mute = true; a.pl[6].oct = -2; a.pl[3].gate = 2; a.pl[1].on = false; a.pl[7].on = true; a.seed = 0xF0000001u; a.sameChoices = true;
		json_t* j = a.dataToJson();
		M b; b.dataFromJson(j);
		json_t* k = b.dataToJson();
		check(json_equal(j, k), "everything comes back as it was saved");
		check(b.seed == a.seed && b.seq[36].len == a.seq[36].len && b.seq[4].reps == 13 && b.seq[5].reps == 0, "the seed, the counts, and the sequences past SEQUENCES, included");
		char* t = json_dumps(j, JSON_COMPACT); printf("        (%d sequences, %d bytes)\n", b.nSeq, (int)strlen(t)); free(t);
		json_decref(j); json_decref(k);
	}
	{
		// a patch from when a knob said how many channels, and one gate length did for all
		M a; json_t* j = a.dataToJson(); json_t* ps = json_object_get(j, "players");
		for (int p = 0; p < 8; p++) { json_object_del(json_array_get(ps, p), "on"); json_object_del(json_array_get(ps, p), "gate"); }
		json_object_set_new(j, "gateLen", json_integer(7));
		M b; b.params[M::PLAYERS_PARAM].setValue(6.f); b.dataFromJson(j); json_decref(j);
		check(b.pl[5].on && !b.pl[6].on && b.pl[0].gate == 7 && b.pl[7].gate == 7, "an earlier patch opens with the channels and the gate length it had");
	}
	printf("cost\n");
	{
		Rig r; chans(r.m, 8); stayBars(r.m, 2);
		auto t = std::chrono::steady_clock::now();
		for (int i = 0; i < 48000 * 20; i++) { r.m.inputs[M::CLOCK_INPUT].setVoltage(i % 3000 < 48 ? 10.f : 0.f); r.a.frame = i; r.m.process(r.a); }
		double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
		check(s / 20 < 0.01, string::f("%.2f%% of a core with eight channels", 100 * s / 20));
	}
	printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
	return fails != 0;
}
