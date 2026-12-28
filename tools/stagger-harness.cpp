// Drives the REAL Stagger -- src/stagger.cpp compiled as-is against libRack --
// and checks what docs/stagger-design.md says must be true. The prototype is
// compiled in as well, because a new module has to sound like the clip that was
// chosen by ear: the prototype's 05-odd-even-feedback.
//
//   clang++ -std=c++11 -O3 -funsafe-math-optimizations -DARCH_MAC -I src -I ../Rack-SDK/include \
//     -I ../Rack-SDK/dep/include tools/stagger-harness.cpp -o /tmp/stagger-harness \
//     -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack
//   DYLD_LIBRARY_PATH="/Applications/VCV Rack 2 Pro.app/Contents/Resources" /tmp/stagger-harness [render DIR]
#include "../src/stagger.cpp"
#include <chrono>
#include <complex>
#include <cstdio>
#include <memory>
#include <vector>
namespace proto {
#define main proto_main
#include "stagger-proto.cpp"
#undef main
}
rack::plugin::Plugin* pluginInstance = nullptr;
typedef std::vector<float> Buf;
typedef Stagger S;

static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const std::string& what) { printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) fails++; }
static std::string f(const char* fmt, double a = 0, double b = 0, double c = 0, double d = 0) { char s[300]; snprintf(s, sizeof s, fmt, a, b, c, d); return s; }
static double dB(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }
static float voct(double hz) { return (float)std::log2(hz / 261.6256); }
static float knob(double sec) { return (float)(std::log(sec / 0.0125) / std::log(100.0)); }
static double rms(const Buf& x, int a, int b) { double s = 0; for (int i = a; i < b; i++) s += (double)x[i] * x[i]; return std::sqrt(s / std::max(1, b - a)); }
static double peak(const Buf& x, int a, int b) { double p = 0; for (int i = a; i < b; i++) p = std::max(p, (double)std::fabs(x[i])); return p; }
static uint32_t nr = 99991u;
static float rnd() { nr ^= nr << 13; nr ^= nr >> 17; nr ^= nr << 5; return (nr >> 8) * (1.f / 16777216.f); }

struct Rig {
	std::unique_ptr<S> mp; S& m;
	Module::ProcessArgs a;
	int64_t fr = 0;
	float in = 0.f, L = 0.f, R = 0.f;
	explicit Rig(float sr = SR, double hz = 110) : mp(new S), m(*mp) {
		a.sampleRate = sr; a.sampleTime = 1.f / sr;
		m.rng = 12345u;
		sfs::previewConnect(m.inputs[S::INL_INPUT], 1);
		for (int i = 0; i < S::OUTPUTS_LEN; i++) sfs::previewConnect(m.outputs[i], 1);
		cable(S::VOCT_INPUT, voct(hz)); p(S::TUNE_PARAM, 0.f);
	}
	void p(int id, float v) { m.params[id].setValue(v); }
	void cable(int i, float v = 0.f) { sfs::previewConnect(m.inputs[i], 1); m.inputs[i].setVoltage(v); }
	void only(uint32_t mask) { p(S::SELECT_PARAM, 0.f); m.bars.custom = mask; }
	void wet() { p(S::MIX_PARAM, 1.f); }
	void tick() {
		m.inputs[S::INL_INPUT].setVoltage(in);
		a.frame = fr++; m.process(a);
		L = m.outputs[S::OUTL_OUTPUT].getVoltage(); R = m.outputs[S::OUTR_OUTPUT].getVoltage();
	}
	float poly(int n) { return m.outputs[S::POLY_OUTPUT].getVoltage(n); }
	void run(double sec) { int n = (int)(sec * a.sampleRate); for (int i = 0; i < n; i++) tick(); }
	Buf play(const Buf& x) { Buf o(x.size()); for (size_t i = 0; i < x.size(); i++) { in = x[i]; tick(); o[i] = L; } in = 0.f; return o; }
};
static Buf saw(double hz, double sec, double on, double decay = 0) { Buf b((int)(sec * SR), 0.f); proto::addNote(b, 0.f, (float)on, (float)hz, (float)decay); for (float& v : b) v *= 5.f; return b; }

// the phrase every prototype clip plays, and its V/OCT
static const float NOTES[8] = {110, 110, 164.81f, 146.83f, 98, 98, 130.81f, 110};
static void phrase(Buf& in, Buf& hz) {
	in.assign(12 * (int)SR, 0.f); hz.assign(in.size(), 110.f);
	for (int i = 0; i < 8; i++) { proto::addNote(in, 0.1f + i, 0.35f, NOTES[i], 0.15f); for (size_t k = (size_t)((0.09f + i) * SR); k < hz.size(); k++) hz[k] = NOTES[i]; }
}

static void chosen() {
	printf("\na new module sounds like the clip that was chosen\n");
	for (int same = 1; same >= 0; same--) {
	Buf in, hz; phrase(in, hz);
	if (same) { in = saw(110, 12, 0.35, 0.15); for (float& v : in) v *= 0.2f; std::fill(hz.begin(), hz.end(), 110.f); }
	proto::Settings s; s.time = 0.25f; s.oddEven = 0.5f; s.feedback = 0.6f;
	Buf ref = proto::render(in, hz, s);
	Rig r; r.wet();
	Buf o(in.size());
	for (size_t i = 0; i < in.size(); i++) { r.m.inputs[S::VOCT_INPUT].setVoltage(voct(hz[i])); r.in = 5.f * in[i]; r.tick(); o[i] = r.L / 5.f; }
	Buf d(o.size()); for (size_t i = 0; i < o.size(); i++) d[i] = o[i] - ref[i];
	double lev = dB(rms(o, 0, o.size()) / rms(ref, 0, ref.size()));
	check(std::fabs(lev) < 0.2, f(same ? "one note: as loud as the prototype's echoes (%+.2f dB)" : "the clip's phrase: as loud (%+.2f dB)", lev));
	double e = dB(rms(d, 0, d.size()) / rms(ref, 0, ref.size()));
	if (same) check(e < -25, f("and the same wave: the difference is %.1f dB below them", -e));
	else {
		// The prototype moves the echoes already in its lines when the note changes
		// (its compensation is applied on reading), so the waves differ there and
		// the levels of the harmonics are compared instead.
		double worst = 0, sum = 0; int n = 0;
		for (int k = 0; k < 8; k++) for (int h = 1; h <= 8; h++) {
			int x = (int)((0.4 + k) * SR), y = (int)((1.05 + k) * SR);
			double q = dB(proto::toneAmp(o, NOTES[k] * h, x, y) / proto::toneAmp(ref, NOTES[k] * h, x, y));
			worst = std::max(worst, std::fabs(q)); sum += std::fabs(q); n++;
		}
		check(sum / n < 1.5, f("its first eight harmonics are within %.2f dB on average, %.1f at most", sum / n, worst));
	}
	}
	Rig q; q.run(0.05); float c = q.m.dry / q.m.wet;
	check(std::fabs(c - 0.5f) < 0.02f, f("dry against wet is %.2f (0.50 in the clip)", c));
}

// centre in time of a harmonic's echo, against the note that made it
static double centre(const Buf& x, int a, int b) { double s = 0, w = 0; for (int i = a; i < b; i++) { double e = (double)x[i] * x[i]; s += e * i; w += e; } return w > 0 ? s / w : -1; }
static void timing() {
	printf("\neach harmonic repeats on its own steps\n");
	for (double hz : {110.0, 220.0}) {
		Rig r(SR, hz); r.wet(); r.p(S::ODDEVEN_PARAM, 0.f); r.p(S::FEEDBACK_PARAM, 0.f); r.p(S::TIME_PARAM, knob(0.1));
		for (int i = 0; i < SD_N; i++) r.m.bars.steps[i] = i + 1;
		Buf in = saw(hz, 2.5, 0.12); std::vector<Buf> o(SD_N, Buf(in.size()));
		for (size_t i = 0; i < in.size(); i++) { r.in = in[i]; r.tick(); for (int n = 0; n < SD_N; n++) o[n][i] = r.poly(n); }
		double c0 = centre(in, 0, in.size()), worst = 0;
		for (int n = 0; n < SD_N; n++) worst = std::max(worst, std::fabs((centre(o[n], 0, in.size()) - c0) / SR - 0.1 * (n + 1)));
		check(worst < 0.006, f("%.0f Hz, steps 1 to 16 of 100 ms: at most %.1f ms off", hz, worst * 1000));
	}
	Rig r; r.p(S::TILT_PARAM, 0.5f); r.p(S::ODDEVEN_PARAM, 0.f); r.run(0.01);
	check(r.m.stepsNow[0] == 2 && r.m.stepsNow[15] == 8, "TILT right by 6 steps: harmonic 1 stays at 2, harmonic 16 goes to 8");
	r.p(S::TILT_PARAM, -0.5f); r.run(0.01);
	check(r.m.stepsNow[0] == 8 && r.m.stepsNow[15] == 2, "TILT left: the other way round");
	r.p(S::TILT_PARAM, 0.f); r.p(S::ODDEVEN_PARAM, -3.f); r.run(0.01);
	check(r.m.stepsNow[0] == 5 && r.m.stepsNow[1] == 2, "ODD/EVEN left adds to the odd ones");
	r.p(S::TIME_PARAM, 1.f); for (int i = 0; i < SD_N; i++) r.m.bars.steps[i] = 16;
	r.run(0.05);
	float hi = 0; for (float t : r.m.timeNow) hi = std::max(hi, t);
	check(hi <= SD_TMAX, f("a time too long for its line is halved until it fits (%.2f s)", hi));
}

static void clocked() {
	printf("\nthe clock\n");
	bool all = true; double worst = 0;
	for (int k = 0; k < SD_NRATIO; k++) {
		Rig r; r.cable(S::CLOCK_INPUT); r.p(S::TIME_PARAM, k / (float)(SD_NRATIO - 1));
		for (int i = 0; i < 5 * 9600; i++) { r.m.inputs[S::CLOCK_INPUT].setVoltage(i % 9600 < 480 ? 10.f : 0.f); r.tick(); }
		double e = std::fabs(r.m.stepSec / (0.2 * SD_RATIO[k].mult) - 1); worst = std::max(worst, e); all = all && r.m.ratio == k;
	}
	check(all && worst < 1e-4, f("every ratio from x16 to /16 gives its step (worst %.4f%% out)", worst * 100));
	Rig r; r.cable(S::CLOCK_INPUT);
	auto clk = [&](int n, int per) { for (int i = 0; i < n * per; i++) { r.m.inputs[S::CLOCK_INPUT].setVoltage(i % per < 480 ? 10.f : 0.f); r.tick(); } };
	clk(4, 12000);
	check(std::fabs(r.m.stepSec - 0.25f) < 1e-4f, "with the knob in the middle a step is one pulse");
	r.cable(S::TIME_INPUT, 2.f); r.run(0.01);
	check(r.m.ratio == 6, "2 V on TIME is two ratios shorter (x2)");
	r.m.inputs[S::TIME_INPUT].setVoltage(0.f);
	r.run(3.0); clk(1, 12000);
	check(std::fabs(r.m.stepSec - 0.25f) < 1e-4f, "a stopped clock does not change the time");
	clk(3, 36000);
	check(std::fabs(r.m.stepSec - 0.75f) < 1e-3f, "a slower clock is followed from its second pulse");
	json_t* j = r.m.dataToJson(); Rig q; q.m.dataFromJson(j); json_decref(j); q.cable(S::CLOCK_INPUT); q.run(0.01);
	check(std::fabs(q.m.stepSec - 0.75f) < 1e-3f, "the tempo is saved with the patch");
}

static void feedback() {
	printf("\nfeedback\n");
	for (float fb : {0.3f, 0.6f, 0.9f}) {
		Rig r; r.wet(); r.only(1u); r.p(S::ODDEVEN_PARAM, 0.f); r.p(S::FEEDBACK_PARAM, fb);
		Buf o = r.play(saw(110, 3.0, 0.1)); int T = 12000;
		double a = rms(o, T, 2 * T), b = rms(o, 5 * T, 6 * T);
		check(std::fabs(dB(b / a) - 4 * dB(fb)) < 0.3, f("%.0f%%: four repeats lose %.1f dB (%.1f expected)", fb * 100, -dB(b / a), -4 * dB(fb)));
	}
	{
		Rig r; r.wet(); r.p(S::ODDEVEN_PARAM, 0.f); r.p(S::FEEDBACK_PARAM, 0.f);
		sfs::previewConnect(r.m.inputs[S::FEEDBACK_INPUT], 16);
		for (int n = 0; n < 16; n++) r.m.inputs[S::FEEDBACK_INPUT].setVoltage(n == 2 ? 8.f : 0.f, n);
		Buf in = saw(110, 2.0, 0.1); double third = 0, rest = 0;
		for (size_t i = 0; i < in.size(); i++) { r.in = in[i]; r.tick(); if (i > 36000) for (int n = 0; n < 16; n++) (n == 2 ? third : rest) += r.poly(n) * r.poly(n); }
		check(third > 1.0 && rest < 1e-3 * third, "a poly cable into FEEDBACK: only the harmonic whose channel is up repeats");
	}
	double worst = 0; bool fin = true;
	for (double hz : {55.0, 110.0, 233.1, 440.0}) for (double t : {0.0125, 0.1, 0.1237}) {
		Rig r(SR, hz); r.wet(); r.p(S::FEEDBACK_PARAM, 1.f); r.p(S::TIME_PARAM, knob(t)); r.p(S::BRIGHT_PARAM, 1.f);
		Buf o = r.play(saw(hz, 12.0, 12.0)); worst = std::max(worst, peak(o, 0, o.size()));
		for (float v : o) fin = fin && std::isfinite(v);
	}
	check(fin && worst <= 12.0, f("100%%, BRIGHT full and a note held for 12 s: never past %.1f V", worst));
	{
		Rig r; r.wet(); r.only(1u); r.p(S::ODDEVEN_PARAM, 0.f); r.p(S::FEEDBACK_PARAM, 1.f);
		r.play(saw(110, 0.5, 0.1)); r.run(1.0); double a = r.m.line[0].env; r.run(30.0); double b = r.m.line[0].env;
		check(std::fabs(dB(b / a)) < 0.1, f("a loop at 100%% neither grows nor fades in 30 s (%+.2f dB)", dB(b / a)));
	}
	double lo = 99, hi = -99, lo2 = 99, hi2 = -99;
	for (int st = 0; st < 2; st++) for (int k = 0; k < 9; k++) {
		Rig r; r.wet(); r.only(1u << 3); r.m.steady = st; r.p(S::ODDEVEN_PARAM, 0.f); r.p(S::FEEDBACK_PARAM, 0.6f); r.p(S::TIME_PARAM, knob(0.1 + 0.00025 * k));
		Buf o = r.play(saw(110, 6.0, 6.0)); double g = dB(rms(o, 5 * 48000, 6 * 48000) / (5 * 0.5 / 4 / std::sqrt(2.0)));
		if (st) { lo2 = std::min(lo2, g); hi2 = std::max(hi2, g); } else { lo = std::min(lo, g); hi = std::max(hi, g); }
	}
	check(hi - lo > 6 && hi2 - lo2 < 1.5, f("a held note: %+.1f to %+.1f dB by loop time as made, %+.1f to %+.1f with Steady level", lo, hi, lo2, hi2));
	{
		Rig r; r.m.sameDecay = true; r.p(S::ODDEVEN_PARAM, 0.f); for (int i = 0; i < SD_N; i++) r.m.bars.steps[i] = i + 1;
		r.run(0.1); double a = std::log(r.m.fbNow[0]) / r.m.timeNow[0], b = std::log(r.m.fbNow[15]) / r.m.timeNow[15];
		check(std::fabs(a / b - 1) < 0.01, "How long every harmonic lasts: the same dB a second for 1 step and 16");
	}
}

static void selecting() {
	printf("\nchoosing harmonics\n");
	{
		Rig r; r.wet(); r.p(S::FEEDBACK_PARAM, 0.8f); r.play(saw(110, 0.6, 0.3));
		r.only(1u << 2); r.run(0.05); double before = r.m.line[0].env; Buf quiet(48000, 0.f); double e = 0;
		for (int i = 0; i < 48000; i++) { r.tick(); e += r.poly(0) * r.poly(0); }
		check(before > 0.1 && std::sqrt(e / 48000) > 0.1, "a harmonic switched off finishes its echoes");
		r.run(20.0); Buf in = saw(110, 0.5, 0.3); double one = 0, three = 0;
		for (float v : in) { r.in = v; r.tick(); one += std::fabs(r.poly(0)); three += std::fabs(r.poly(2)); }
		for (int i = 0; i < 24000; i++) { r.in = 0; r.tick(); one += std::fabs(r.poly(0)); three += std::fabs(r.poly(2)); }
		check(three > 100 && one < 1e-2 * three, "and takes in nothing new");
	}
	{
		Rig r; r.p(S::SELECT_PARAM, 4.f); r.p(S::SHIFT_PARAM, 1.f); r.run(0.01);
		check(r.m.maskNow == 0xAAAAu, "Odd shifted by one is Even");
		r.cable(S::SELECT_INPUT, 1.f); r.p(S::SHIFT_PARAM, 0.f); r.run(0.01);
		check(r.m.setNow == 5 && r.m.maskNow == 0xAAAAu, "1 V on SELECT is the next set");
		bool ok = true; for (const SdSet& s : SD_SET) ok = ok && s.mask && !(s.mask >> 16);
		check(ok, "every set has harmonics in it");
	}
	{
		Rig r; r.run(0.01); S::Bars a = r.m.bars; int sel = (int)r.m.params[S::SELECT_PARAM].getValue(); int few = 99, many = 0;
		uint32_t first = 0;
		for (int k = 0; k < 200; k++) { r.m.makeNew(); if (!k) first = r.m.bars.custom; int c = __builtin_popcount(r.m.bars.custom); few = std::min(few, c); many = std::max(many, c); }
		check(few >= 3 && many <= 7, f("NEW chooses %.0f to %.0f harmonics", few, many));
		Rig q; q.run(0.01); q.m.makeNew(); check(q.m.bars.custom == first && q.m.params[S::SELECT_PARAM].getValue() == 0.f, "and shows them as Custom");
		S::Bars nw = q.m.bars; q.m.goBack();
		check(q.m.bars.steps[5] == a.steps[5] && q.m.bars.fb[5] == a.fb[5] && (int)q.m.params[S::SELECT_PARAM].getValue() == sel, "Go back returns what was there");
		q.m.goBack(); check(q.m.bars.custom == nw.custom && q.m.bars.steps[5] == nw.steps[5], "and again returns the new one");
		q.cable(S::NEW_INPUT, 0.f); q.run(0.001); q.m.inputs[S::NEW_INPUT].setVoltage(10.f); q.run(0.001);
		check(q.m.bars.custom != nw.custom || q.m.bars.steps[5] != nw.steps[5], "a trigger does the same as the button");
		json_t* j = q.m.dataToJson(); Rig z; z.m.dataFromJson(j); json_decref(j); bool same = z.m.bars.custom == q.m.bars.custom;
		for (int i = 0; i < SD_N; i++) same = same && z.m.bars.steps[i] == q.m.bars.steps[i] && std::fabs(z.m.bars.fb[i] - q.m.bars.fb[i]) < 1e-6f;
		check(same, "a saved patch comes back the same");
	}
	{
		Rig r; r.run(0.01); r.m.listen = 4; Buf in = saw(110, 1.0, 1.0), o = r.play(in);
		double h5 = proto::toneAmp(o, 550, 24000, 47000), h1 = proto::toneAmp(o, 110, 24000, 47000), h4 = proto::toneAmp(o, 440, 24000, 47000);
		check(h5 > 0.8 && h1 < 0.02 * h5 && h4 < 0.02 * h5, f("LISTEN on 5: %.2f V at 550 Hz, %.3f at 110, %.3f at 440", h5, h1, h4));
		r.m.listen = -1; r.run(0.1); check(r.m.soloAll < 1e-3f, "and the delay is back when the mouse is let go");
	}
	// a lone short note from silence must sound in every set (a line that sleeps has to wake)
	double least = 1e9;
	for (int k = 0; k < SD_NSET; k++) { Rig r; r.wet(); r.p(S::SELECT_PARAM, k + 1.f); r.run(8.0); Buf o = r.play(saw(110, 1.0, 0.02)); least = std::min(least, peak(o, 0, o.size())); }
	check(least > 0.05, f("a 20 ms note after 8 s of silence echoes in every set (quietest %.2f V)", least));
}

static void smooth() {
	printf("\nchanges are smooth\n");
	// a pure 110 Hz tone has nothing above 2 kHz, so what is there is a click
	auto clicks = [](std::function<void(Rig&)> set, std::function<void(Rig&, int)> act) {
		Rig r; r.wet(); r.only(1u); set(r); sfs::SVF hp1, hp2; hp1.set(3000.f, 0.7f, SR); hp2.set(3000.f, 0.7f, SR);
		double worst = 0, ph = 0;
		for (int i = 0; i < 6 * 48000; i++) {
			ph += 110 / SR; r.in = 3.f * (float)std::sin(2 * M_PI * ph);
			if (i > 96000) act(r, i);
			r.tick(); float v = hp2.bandpass(hp1.bandpass(r.L)); if (i > 96000) worst = std::max(worst, (double)std::fabs(v));
		}
		return dB(worst / 3.0);
	};
	auto none = [](Rig&) {};
	if (getenv("DIAG")) for (float fb : {0.f, 0.3f, 0.6f}) {
		auto z = [fb](Rig& r) { r.p(S::FEEDBACK_PARAM, fb); };
		printf("  fb %.1f  TIME jumps %.0f  sweep %.0f  WIDTH %.0f\n", fb, clicks(z, [](Rig& r, int i) { if (i % 9600 == 0) r.p(S::TIME_PARAM, 0.3f + 0.4f * rnd()); }),
			clicks(z, [](Rig& r, int i) { r.p(S::TIME_PARAM, 0.5f + 0.2f * std::sin(i * 2e-5f)); }), clicks(z, [](Rig& r, int i) { r.p(S::WIDTH_PARAM, 0.3f + 0.2f * std::sin(i * 5e-5f)); }));
	}
	double base = clicks(none, [](Rig&, int) {});
	double t = clicks(none, [](Rig& r, int i) { if (i % 9600 == 0) r.p(S::TIME_PARAM, 0.3f + 0.4f * rnd()); });
	check(t < -48, f("TIME moved five times a second: clicks at %.0f dB (%.0f with nothing moved)", t, base));
	double gl = clicks(none, [](Rig& r, int i) { r.m.inputs[S::VOCT_INPUT].setVoltage(voct(110) + 0.3f * std::sin(i * 1e-4f)); });
	check(gl < -48, f("V/OCT gliding: %.0f dB", gl));
	double sw = clicks(none, [](Rig& r, int i) { r.p(S::TIME_PARAM, 0.5f + 0.2f * std::sin(i * 2e-5f)); });
	check(sw < -48, f("TIME swept: %.0f dB", sw));
	double w = clicks(none, [](Rig& r, int i) { r.p(S::WIDTH_PARAM, 0.3f + 0.2f * std::sin(i * 5e-5f)); });
	check(w < -48, f("WIDTH swept: %.0f dB", w));
	double o = clicks(none, [](Rig& r, int i) { if (i % 9600 == 0) r.m.bars.custom ^= 1u; });
	check(o < -50, f("the harmonic switched on and off: %.0f dB", o));
	double m = clicks(none, [](Rig& r, int i) { if (i % 9600 == 0) r.p(S::MIX_PARAM, 0.5f + 0.5f * rnd()); });
	check(m < -45, f("MIX jumped: %.0f dB", m));
	// a new note must leave the old one's echoes alone
	Rig a, b; for (Rig* r : {&a, &b}) { r->wet(); r->p(S::FEEDBACK_PARAM, 0.7f); r->p(S::ODDEVEN_PARAM, 0.f); }
	Buf in = saw(110, 0.4, 0.2); a.play(in); b.play(in); b.m.inputs[S::VOCT_INPUT].setVoltage(voct(146.83));
	double ea = 0, eb = 0; for (int i = 0; i < 48000; i++) { a.tick(); b.tick(); ea += a.L * a.L; eb += b.L * b.L; }
	check(std::fabs(10 * std::log10(eb / ea)) < 0.5, f("a change of note leaves the old note's echoes as they were (%+.2f dB)", 10 * std::log10(eb / ea)));
}

static void outputs() {
	printf("\noutputs\n");
	Rig r; r.wet(); Buf in = saw(110, 2.0, 0.4); double e = 0, p = 0;
	for (float v : in) { r.in = v; r.tick(); float s = 0; for (int n = 0; n < 16; n++) s += r.poly(n); if (std::fabs(s) < 8.f) { e += (s - r.L) * (s - r.L); p += r.L * r.L; } }
	check(e < 1e-6 * p, "POLY's 16 channels add up to the echoes in OUT L");
	Rig d; d.p(S::MIX_PARAM, 0.f); bool ex = true; for (int i = 0; i < 48000; i++) { d.in = 10.f * rnd() - 5.f; d.tick(); ex = ex && d.L == d.in && d.R == d.in; }
	check(ex, "fully dry is the input, bit for bit");
	Rig s; s.wet(); s.only(3u); s.p(S::SPREAD_PARAM, 1.f); s.p(S::ODDEVEN_PARAM, 0.f); Buf o = saw(110, 1.5, 0.4), l(o.size()), q(o.size());
	for (size_t i = 0; i < o.size(); i++) { s.in = o[i]; s.tick(); l[i] = s.L; q[i] = s.R; }
	double l1 = proto::toneAmp(l, 110, 13000, 30000), r1 = proto::toneAmp(q, 110, 13000, 30000), l2 = proto::toneAmp(l, 220, 13000, 30000), r2 = proto::toneAmp(q, 220, 13000, 30000);
	check(l1 > 50 * r1 && r2 > 50 * l2, "SPREAD full: the first of the harmonics on is left, the next right");
	Rig t; t.wet(); sfs::previewConnect(t.m.inputs[S::INR_INPUT], 1); double el = 0, er = 0;
	for (float v : o) { t.in = v; t.tick(); el += t.L * t.L; er += t.R * t.R; }
	check(el > 100 && er < 1e-9, "with R patched and silent, L's echoes stay on the left");
}

static void safety() {
	printf("\nsafety\n");
	for (float sr : {44100.f, 48000.f, 96000.f, 192000.f}) {
		Rig r(sr, 220); bool ok = true; double pk = 0;
		for (int i = S::TIME_INPUT; i <= S::NEW_INPUT; i++) sfs::previewConnect(r.m.inputs[i], 1);
		for (int i = 0; i < (int)(6 * sr); i++) {
			if (i % 997 == 0) for (int k = S::TIME_INPUT; k <= S::NEW_INPUT; k++) r.m.inputs[k].setVoltage(24.f * rnd() - 12.f);
			if (i % 1777 == 0) for (int k = 0; k < S::NEW_PARAM; k++) { ParamQuantity* q = r.m.getParamQuantity(k); r.p(k, q->minValue + rnd() * (q->maxValue - q->minValue)); }
			r.in = 24.f * rnd() - 12.f; r.tick(); ok = ok && std::isfinite(r.L) && std::isfinite(r.R); pk = std::max(pk, (double)std::fabs(r.L));
		}
		check(ok && pk < 40, f("%.0f Hz, every knob and CV at random: finite, at most %.1f V", sr, pk));
	}
	Rig r; r.in = NAN; r.tick(); r.in = INFINITY; r.tick(); r.in = 0; r.run(1.0); check(std::isfinite(r.L), "a broken input does not stay in the loops");
	Rig s; s.play(saw(110, 0.2, 0.1)); s.a.sampleRate = 96000.f; s.a.sampleTime = 1 / 96000.f; s.run(0.5); check(std::isfinite(s.L), "a sample rate change in the middle");
}

static void screen() {
	printf("\nthe screen\n");
	Rig r; r.run(0.01);
	StaggerDisplay d; d.module = &r.m; d.box.size = mm2px(Vec(SD_SW, SD_SH));
	widget::EventContext c;
	auto press = [&](Vec p) { widget::Widget::ButtonEvent e; e.context = &c; e.pos = p; e.button = GLFW_MOUSE_BUTTON_LEFT; e.action = GLFW_PRESS; d.onButton(e); };
	auto drag = [&](Vec by) { widget::Widget::DragMoveEvent e; e.context = &c; e.mouseDelta = by; d.onDragMove(e); };
	auto end = [&]() { widget::Widget::DragEndEvent e; e.context = &c; d.onDragEnd(e); };
	auto X = [&](int i) { return d.x0() + (i + 0.5f) * d.cw(); };
	auto Y = [&](float v) { return d.y1() - v * (d.y1() - d.y0()); };
	press(Vec(X(0), Y(0.49f))); r.run(0.01);
	check(r.m.stepsNow[0] == 8, "a press halfway up column 1 is 8 steps");
	drag(Vec(5 * d.cw(), 0)); end(); r.run(0.01); bool ok = true;
	for (int i = 0; i <= 5; i++) ok = ok && r.m.stepsNow[i] == 8;
	check(ok, "one fast drag across sets every column it crosses, as heard with ODD/EVEN on");
	press(Vec(X(2), d.y1() + d.nh() * 0.6f)); drag(Vec(2 * d.cw(), 0)); end(); r.run(0.01);
	check(r.m.maskNow == (0xFFFFu & ~(7u << 2)) && r.m.setNow == 0, "dragging over the numbers switches 3, 4 and 5 off");
	press(Vec(d.tabX(StaggerDisplay::FEEDBACK) + 2, 8)); press(Vec(X(7), Y(0.5f))); end();
	check(std::fabs(r.m.bars.fb[7] - 0.5f) < 0.02f, "FEEDBACK: halfway up is half the knob");
	press(Vec(d.tabX(StaggerDisplay::LISTEN) + 2, 8)); press(Vec(X(6), Y(0.5f)));
	bool on = r.m.listen == 6; end(); check(on && r.m.listen == -1, "LISTEN plays a harmonic while the mouse is down");
}

static void cost() {
	printf("\ncost, of one core\n");
	for (int k = 0; k < 4; k++) {
		Rig r; if (k == 2) sfs::previewConnect(r.m.inputs[S::INR_INPUT], 1); if (k == 3) { sfs::previewConnect(r.m.inputs[S::INR_INPUT], 1); r.p(S::TIME_PARAM, 0.9f); r.p(S::FEEDBACK_PARAM, 0.95f); }
		Buf in = saw(110, 1.0, 0.7); if (k) for (int i = 0; i < 6; i++) r.play(in); else r.run(8.0);
		double best = 1e9;
		for (int t = 0; t < 5; t++) { auto t0 = std::chrono::steady_clock::now(); if (k) r.play(in); else r.run(1.0); best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() * 100); }
		static const char* W[] = {"silent", "mono", "stereo", "stereo, long times"};
		printf("        %-20s %.2f%%\n", W[k], best);
		if (k == 3) check(best < 2.0, "under 2%");
	}
}

static void wav(const std::string& path, const Buf& l, const Buf& r) {
	float pk = 1e-6f; for (size_t i = 0; i < l.size(); i++) pk = std::max(pk, std::max(std::fabs(l[i]), std::fabs(r[i])));
	float g = 0.89f / pk; FILE* h = fopen(path.c_str(), "wb"); if (!h) return;
	uint32_t n = l.size() * 4, u; uint16_t w; auto U = [&](uint32_t v) { u = v; fwrite(&u, 4, 1, h); }; auto H = [&](uint16_t v) { w = v; fwrite(&w, 2, 1, h); };
	fwrite("RIFF", 1, 4, h); U(36 + n); fwrite("WAVEfmt ", 1, 8, h); U(16); H(1); H(2); U(48000); U(192000); H(4); H(16); fwrite("data", 1, 4, h); U(n);
	for (size_t i = 0; i < l.size(); i++) { int16_t q[2] = {(int16_t)std::lrint(l[i] * g * 32767), (int16_t)std::lrint(r[i] * g * 32767)}; fwrite(q, 2, 2, h); }
	fclose(h); printf("  %s\n", path.c_str());
}
static void render(const std::string& dir) {
	Buf in, hz; phrase(in, hz); in.resize(16 * 48000, 0.f); hz.resize(in.size(), 110.f);
	auto go = [&](const char* name, std::function<void(Rig&)> set, std::function<void(Rig&, int)> act) {
		Rig r; set(r); Buf l(in.size()), q(in.size());
		for (size_t i = 0; i < in.size(); i++) {
			r.m.inputs[S::VOCT_INPUT].setVoltage(voct(hz[i])); r.in = 5.f * in[i];
			if (r.m.inputs[S::CLOCK_INPUT].isConnected()) r.m.inputs[S::CLOCK_INPUT].setVoltage(((int)i + 48000 - 4800) % 12000 < 480 ? 10.f : 0.f);
			act(r, (int)i); r.tick(); l[i] = r.L; q[i] = r.R;
		}
		wav(dir + "/" + name + ".wav", l, q);
	};
	auto none = [](Rig&, int) {};
	go("1-default", [](Rig&) {}, none);
	go("2-default-spread", [](Rig& r) { r.p(S::SPREAD_PARAM, 0.6f); }, none);
	go("3-clock-ratios", [](Rig& r) { r.cable(S::CLOCK_INPUT); r.p(S::SPREAD_PARAM, 0.5f); }, [](Rig& r, int i) {
		static const int K[4] = {6, 7, 5, 8}; r.p(S::TIME_PARAM, K[(i / 96000) % 4] / (float)(SD_NRATIO - 1)); });   // x2, x1.5, x3, x1
	go("4-new-every-two-notes", [](Rig& r) { r.p(S::SPREAD_PARAM, 0.6f); r.p(S::ODDEVEN_PARAM, 0.f); r.p(S::FEEDBACK_PARAM, 0.8f); r.p(S::BRIGHT_PARAM, 0.4f); r.m.rng = 4242u; },
		[](Rig& r, int i) { if (i % 96000 == 3000) r.m.makeNew(); });
	go("5-low-four-long-feedback", [](Rig& r) { r.p(S::SELECT_PARAM, 2.f); r.p(S::FEEDBACK_PARAM, 0.85f); r.p(S::SPREAD_PARAM, 0.5f); int s[4] = {3, 4, 5, 7}; for (int i = 0; i < 4; i++) r.m.bars.steps[i] = s[i]; r.p(S::ODDEVEN_PARAM, 0.f); }, none);
}

int main(int argc, char** argv) {
	system::init();
	if (argc > 2 && std::string(argv[1]) == "render") { render(argv[2]); return 0; }
	chosen(); timing(); clocked(); feedback(); selecting(); smooth(); outputs(); safety(); screen(); cost();
	printf("\n%d failure%s\n", fails, fails == 1 ? "" : "s");
	return fails ? 1 : 0;
}
