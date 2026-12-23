// Drives the REAL Shruti -- src/shruti.cpp compiled as-is against libRack -- and
// checks what the panel promises: every valve by click, by its own jack and by a
// note; notes moved onto the box's octave in each register; the internal pump,
// PUMP, PRESSURE and the board dragged by hand; ROOT; saving; levels; cost.
//
//   clang++ -std=c++11 -O2 -DARCH_MAC -isystem ../Rack-SDK/include -isystem ../Rack-SDK/dep/include \
//     tools/shruti-harness.cpp -o /tmp/shruti-harness -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack
//   DYLD_LIBRARY_PATH="/Applications/VCV Rack 2 Pro.app/Contents/Resources" /tmp/shruti-harness
// The drawing is run without a window: its calls to nanovg do nothing here, so
// the order it paints in and the places it uses can be checked from every side.
#include "../src/plugin.hpp"
#include "../src/panel-style.hpp"
#include "../src/preview.hpp"
#define nvgBeginPath(...) (void)0
#define nvgMoveTo(...) (void)0
#define nvgLineTo(...) (void)0
#define nvgClosePath(...) (void)0
#define nvgFillColor(...) (void)0
#define nvgFillPaint(...) (void)0
#define nvgFill(...) (void)0
#define nvgStrokeColor(...) (void)0
#define nvgStrokeWidth(...) (void)0
#define nvgStroke(...) (void)0
#define nvgLineJoin(...) (void)0
#define SFS_SOLID_LOG
#include "../src/shruti.cpp"
#include <chrono>
#include <cstdio>
rack::plugin::Plugin* pluginInstance = nullptr;
// What is seen at each point has to be the nearest face there: the last one painted
// is compared with all the others under it. Returns how many points were wrong.
static int wrongOrder(const sfs::Eye& e, int& points) {
	std::vector<std::vector<sfs::V3>>& L = sfs::SolidPainter::log(); int bad = 0;
	std::vector<std::vector<Vec>> q; std::vector<sfs::V3> n; Vec lo(1e9f, 1e9f), hi(-1e9f, -1e9f);
	for (auto& f : L) { std::vector<Vec> p; for (auto& v : f) { p.push_back(e.p(v)); lo = lo.min(p.back()); hi = hi.max(p.back()); } q.push_back(p); n.push_back((f[1] - f[0]).cross(f[2] - f[0]).unit()); }
	for (float x = lo.x + 1.7f; x < hi.x; x += 5.3f) for (float y = lo.y + 1.3f; y < hi.y; y += 5.3f) {
		float top = -1.f, best = 1e9f; sfs::V3 d = e.dir(Vec(x, y));
		for (size_t i = 0; i < L.size(); i++) if (sfs::insidePoly(q[i], Vec(x, y))) { float dn = d.dot(n[i]); if (std::fabs(dn) < 0.02f) continue; top = (L[i][0] - e.e).dot(n[i]) / dn; best = std::min(best, top); }
		if (top > 0.f) { points++; bad += top > best + 0.7f; }
	}
	L.clear(); return bad;
}
typedef Shruti B;
static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const std::string& what) { printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) fails++; }

struct Rig {
	B m; Module::ProcessArgs a; int64_t frame = 0; float peak = 0.f; double sum = 0.0; int64_t n = 0; bool finite = true;
	std::vector<float> l;
	Rig() { a.sampleRate = SR; a.sampleTime = 1.f / SR; Module::SampleRateChangeEvent e; e.sampleRate = SR; e.sampleTime = 1.f / SR; m.onSampleRateChange(e); for (int i = 1; i < 3; i++) sfs::previewConnect(m.outputs[i], 1); }
	void connect(int in, int ch, float v = 0.f) { sfs::previewConnect(m.inputs[in], ch); for (int c = 0; c < ch; c++) m.inputs[in].setVoltage(v, c); }
	void set(int in, float v, int c = 0) { m.inputs[in].setVoltage(v, c); }
	void latches(uint32_t mask) { for (int v = 0; v < 13; v++) m.params[B::VALVE_PARAM + v].setValue((mask >> v) & 1); }
	void steady(float k = 0.66f) { m.params[B::STROKE_PARAM].setValue(0.f); m.params[B::PRESSURE_PARAM].setValue(k); }
	void run(float s, bool keep = false) {
		peak = 0; sum = 0; n = 0; l.clear();
		for (int i = 0, k = (int)(s * SR); i < k; i++) { a.frame = frame++; m.process(a); float x = m.outputs[B::LEFT_OUTPUT].getVoltage(); finite &= std::isfinite(x) && std::isfinite(m.outputs[B::RIGHT_OUTPUT].getVoltage()); peak = std::max(peak, std::fabs(x)); sum += x * x; n++; if (keep) l.push_back(x); }
	}
	float rms() { return (float)std::sqrt(sum / std::max<int64_t>(1, n)); }
	uint32_t open() { uint32_t r = 0; for (int v = 0; v < 13; v++) r |= (m.eng.C.open[v] ? 1u : 0u) << v; return r; }
};
static float hz(const std::vector<float>& x, float near) {   // the strongest frequency within a semitone
	double best = 0, bf = 0; size_t n = x.size();
	for (double c = -100; c <= 100; c += 2) { double f = near * std::pow(2., c / 1200), re = 0, im = 0; for (size_t i = 0; i < n; i++) { double w = .5 - .5 * std::cos(2 * M_PI * i / n), q = 2 * M_PI * f * i / SR; re += x[i] * w * std::cos(q); im += x[i] * w * std::sin(q); } double v = re * re + im * im; if (v > best) { best = v; bf = f; } }
	return (float)bf;
}

int main() {
	system::init();
	contextSet(new Context); APP->engine = new engine::Engine;   // Initialize sets the parameters through it
	printf("Shruti harness\n\nas it opens\n");
	{ Rig g; g.run(3.f); g.run(12.f); check(g.open() == 0x1081, "root, fifth and octave are open");
	  check(g.rms() > 0.9f && g.rms() < 2.2f, string::f("it sounds at once, at %.2f V rms, peak %.2f V (Loom in Auto is 1.55 V rms)", g.rms(), g.peak));
	  float lo = 99, hi = 0; for (int i = 0; i < 60; i++) { g.run(.1f); lo = std::min(lo, g.rms()); hi = std::max(hi, g.rms()); }
	  check(20 * std::log10(hi / lo) > 4, string::f("and the strokes are heard: %.1f dB between loud and soft", 20 * std::log10(hi / lo))); }

	printf("\nthe valves\n");
	{ Rig g; g.steady(); g.latches(0); g.run(.5f); g.run(.5f); check(g.open() == 0 && g.rms() < .02f, string::f("all closed: %.1f mV, air noise only", 1000 * g.rms()));
	  bool each = true, pitch = true; std::string bad;
	  for (int v = 0; v < 13; v++) { g.latches(1u << v); g.run(.8f); g.run(.3f, true); each &= g.open() == (1u << v) && g.rms() > .1f; float f = hz(g.l, 130.81f * std::exp2(v / 12.f)), c = 1200 * std::log2(f / (130.81f * std::exp2(v / 12.f))); if (std::fabs(c) > 12) { pitch = false; bad += string::f(" %d:%.0fc", v, c); } }
	  check(each, "each latch opens its own valve and it sounds"); check(pitch, "each at its own semitone from C3" + bad); }
	{ Rig g; g.steady(); g.latches(0x3); for (int v : {1, 4}) g.connect(B::VALVE_INPUT + v, 1); g.run(.05f); check(g.open() == 0x1, "a patched jack at 0 V closes its valve, latch or not; an unpatched one leaves the latch in charge");
	  g.set(B::VALVE_INPUT + 4, 10); g.run(.05f); check(g.open() == 0x11, "a high gate opens it"); g.set(B::VALVE_INPUT + 4, 0); g.run(.05f); check(g.open() == 0x1, "and it closes when the gate falls"); }
	{ Rig g; g.latches(0); g.m.valveToggles = true; for (int v = 0; v < 13; v++) g.connect(B::VALVE_INPUT + v, 1); g.run(.01f); auto trig = [&](int v) { g.set(B::VALVE_INPUT + v, 10); g.run(.001f); g.set(B::VALVE_INPUT + v, 0); g.run(.01f); };
	  trig(3); trig(9); check(g.open() == ((1u << 3) | (1u << 9)), "in toggle mode a 1 ms trigger opens a valve"); trig(3); check(g.open() == (1u << 9), "the next closes it");
	  g.m.params[B::VALVE_PARAM + 5].setValue(1); g.run(.01f); check(g.open() == ((1u << 9) | (1u << 5)), "and a click still works with the jack patched"); }

	printf("\nnotes\n");
	{ Rig g; g.steady(); g.latches(0); g.connect(B::VOCT_INPUT, 1); g.connect(B::GATE_INPUT, 1); g.run(.01f); check(g.open() == 0, "no gate, no note");
	  g.set(B::GATE_INPUT, 10); bool ok = true; for (int reg = 0; reg < 3; reg++) for (int root = 0; root < 12; root += 5) { g.m.params[B::REGISTER_PARAM].setValue(reg); g.m.params[B::ROOT_PARAM].setValue(root); for (int s = -48; s <= 48; s++) { g.set(B::VOCT_INPUT, s / 12.f); g.run(.001f); uint32_t o = g.open(); int v = o ? __builtin_ctz(o) : -1; ok &= o && !(o & (o - 1)) && ((s - root - v) % 12 == 0); } }
	  check(ok, "eight octaves of notes each open the one valve of that name, in every register, at three roots"); }
	{ Rig g; g.latches(1); g.connect(B::VOCT_INPUT, 4); g.connect(B::GATE_INPUT, 4); g.set(B::VOCT_INPUT, 4 / 12.f, 1); g.set(B::VOCT_INPUT, 7 / 12.f, 2); g.set(B::VOCT_INPUT, 2, 3); g.run(.01f);
	  for (int c = 1; c < 4; c++) g.set(B::GATE_INPUT, 10, c); g.run(.01f); check(g.open() == (1u | 0x10 | 0x80 | 0x1000), "a polyphonic chord opens its valves beside the latched drone");
	  g.set(B::GATE_INPUT, 0, 1); g.run(.01f); check(g.open() == (1u | 0x80 | 0x1000), "and each closes with its own gate"); }
	{ Rig g; g.latches(0); g.connect(B::VOCT_INPUT, 2); g.set(B::VOCT_INPUT, 5 / 12.f, 1); g.run(.01f); check(g.open() == (0x1000 | 0x20), "V/OCT with no GATE keeps its notes open"); }

	printf("\nthe pump\n");
	{ Rig g; g.connect(B::PUMP_INPUT, 1); g.run(6.f); g.run(.5f); check(g.m.eng.p < .02f && g.rms() < .02f, "PUMP at 0 V replaces the internal pump, and the box is silent");
	  g.set(B::PUMP_INPUT, 5); g.run(1.5f); float p5 = g.m.eng.p; g.set(B::PUMP_INPUT, 0); g.run(.6f); float pf = g.m.eng.p; check(p5 > .6f && pf < p5 - .1f && pf > .05f, string::f("5 V fills it to %.2f kPa, and 0.6 s after it is still at %.2f", p5, pf));
	  g.m.setPumpRange(true); g.run(5.f); g.set(B::PUMP_INPUT, 5); g.run(2.f); check(g.m.eng.p < p5 - .15f, string::f("with a full push at 10 V, 5 V reaches %.2f", g.m.eng.p)); }
	{ Rig g; g.connect(B::PUMP_INPUT, 1); g.connect(B::PRESSURE_INPUT, 1); g.set(B::PRESSURE_INPUT, 5); g.run(1.f); check(std::fabs(g.m.eng.p - .6f) < .03f, string::f("PRESSURE works beside it: 5 V gives a steady %.2f kPa", g.m.eng.p)); g.run(.5f); check(g.rms() > .3f, "and the reeds sound on that alone"); g.set(B::PRESSURE_INPUT, 0); g.run(.3f); g.run(.2f); check(g.rms() < .02f, "and stop with it"); }
	{ bool ok = true; for (float res : {.5f, 1.f}) for (float v : {0.f, .5f, -5.f}) { Rig g; g.latches(1); g.m.params[B::RESERVOIR_PARAM].setValue(res); g.connect(B::PUMP_INPUT, 1); g.set(B::PUMP_INPUT, 5); g.run(5.f); ok &= g.m.eng.p > .4f; g.set(B::PUMP_INPUT, v); g.run(4.8f); ok &= g.m.eng.p < .2f; } check(ok, "it ends within 5 s of PUMP coming to rest, at any RESERVOIR"); }
	{ Rig g; g.m.params[B::STROKE_PARAM].setValue(.75f); g.connect(B::PUMP_INPUT, 1); g.run(1.f); g.m.dragTo = 0; g.m.dragging = true; g.run(.5f); g.m.dragTo = 1; g.run(.35f); check(g.m.eng.p > .4f, string::f("the board pushed by hand: %.2f kPa", g.m.eng.p)); g.run(6.f); check(g.m.eng.p < .05f, "a board that is not moving pushes no air"); g.m.dragging = false; }
	{ Rig g; float want[3] = {.35f, .7f, 1.4f}; g.connect(B::RATE_INPUT, 1); g.m.uneven = false; bool ok = true; for (int k = 0; k < 3; k++) { g.set(B::RATE_INPUT, (float)k); int c = 0; float was = g.m.bellows.hand.ph; for (int i = 0; i < 2000; i++) { g.run(.01f); if (g.m.bellows.hand.ph < was) c++; was = g.m.bellows.hand.ph; } ok &= std::fabs(c / 20.f - want[k]) < .06f; } check(ok, "RATE is 0.35 strokes a second as it opens and doubles per volt"); }

	{ Rig g; g.connect(B::PUMP_INPUT, 1); g.latches(1); g.set(B::PUMP_INPUT, 5); g.run(3.f); g.set(B::PUMP_INPUT, 0); g.run(.3f); float p0 = g.m.eng.p; g.m.press = 1; g.run(.1f); float p1 = g.m.eng.p; g.m.press = 0; g.run(.1f); float p2 = g.m.eng.p;
	  check(p1 > p0 + .3f && p2 < p1 - .3f, string::f("the front board pushed in raises the pressure, %.2f to %.2f kPa, and %.2f when let go", p0, p1, p2)); g.run(12.f); g.m.press = 1; g.run(.5f); check(g.m.eng.p < .02f, "with no air behind it, pushing it does nothing"); }

	printf("\nrelease\n");
	{ float want[3] = {.01f, .5f, 3.f}; for (int k = 0; k < 3; k++) { Rig g; g.steady(); g.latches(0); g.m.params[B::RELEASE_PARAM].setValue(std::log(want[k] / .01f) / std::log(500.f)); g.connect(B::VOCT_INPUT, 1); g.connect(B::GATE_INPUT, 1); g.run(.01f); g.set(B::GATE_INPUT, 10); g.run(1.5f); g.run(.2f); float full = g.rms(), t = 0, was = full, up = 0; g.set(B::GATE_INPUT, 0); while (t < 6) { g.run(.02f); t += .02f; float r = g.rms(); up = std::max(up, r / std::max(1e-6f, was)); was = r; if (r < .01f * full) break; }
	  check(t > want[k] * .6f && t < want[k] * 1.1f + .12f && up < 1.15f, string::f("RELEASE at %.2f s: 40 dB down after %.2f s, falling all the way", want[k], t)); } }
	{ Rig g; g.steady(); g.latches(0); g.connect(B::VOCT_INPUT, 1); g.connect(B::GATE_INPUT, 1); g.run(.01f); g.set(B::GATE_INPUT, 10); g.run(1.f, true); float big = 0; for (size_t i = 24001; i < g.l.size(); i++) big = std::max(big, std::fabs(g.l[i] - g.l[i - 1])); g.set(B::GATE_INPUT, 0); g.run(.15f); g.set(B::GATE_INPUT, 10); g.run(.3f, true); float s = 0; for (size_t i = 1; i < g.l.size(); i++) s = std::max(s, std::fabs(g.l[i] - g.l[i - 1])); check(s < 1.3f * big, "a note played again during its release picks up with no click"); }

	printf("\ntaps\n");
	{ auto one = [](float vel, float where, float bal, uint32_t mask, float* p, std::vector<float>* keep) { Rig g; g.steady(0.f); g.connect(B::PUMP_INPUT, 1, 5); g.latches(mask); g.m.params[B::STROKE_PARAM].setValue(.6f); g.m.params[B::NOISE_PARAM].setValue(0); g.m.params[B::TAP_BALANCE_PARAM].setValue(bal); g.connect(B::TAP_INPUT, 1); g.connect(B::VEL_INPUT, 1, vel); g.connect(B::WHERE_INPUT, 1, where); g.run(3.f); g.run(.05f); float a = g.rms(), p0 = g.m.eng.p; g.set(B::TAP_INPUT, 10); float top = 0; g.run(.001f, true); std::vector<float> l = g.l; g.set(B::TAP_INPUT, 0); for (int i = 0; i < 50; i++) { g.run(.001f, true); l.insert(l.end(), g.l.begin(), g.l.end()); top = std::max(top, g.m.eng.p); } if (p) { p[0] = p0; p[1] = top; } if (keep) *keep = l; double s = 0; for (float x : l) s += x * x; return std::make_pair(a, (float)std::sqrt(s / l.size())); };
	  auto bright = [](const std::vector<float>& x) { double d = 0, s = 0; for (size_t i = 1; i < x.size(); i++) { d += (x[i] - x[i - 1]) * (x[i] - x[i - 1]); s += x[i] * x[i]; } return std::sqrt(d / s) * SR / (2 * M_PI); };
	  auto peak = [](const std::vector<float>& x) { float p = 0; for (float v : x) p = std::max(p, std::fabs(v)); return p; };
	  std::vector<float> mid, edge, soft, a; float p[2]; one(10, 0, -1, 0, p, &mid); one(10, 10, -1, 0, 0, &edge); one(3, 0, -1, 0, 0, &soft);
	  check(peak(mid) > 1.5f && peak(edge) > 1.5f && peak(mid) < 6 && peak(edge) < 6, string::f("the knock alone, all valves closed: %.1f V in the middle, %.1f V at the edge", peak(mid), peak(edge)));
	  check(p[1] < p[0] + .02f, "turned all the way to the wood, it leaves the air alone");
	  check(bright(edge) > 1.8 * bright(mid), string::f("and is brighter at the edge: %.0f Hz against %.0f", bright(edge), bright(mid)));
	  check(peak(soft) < .4f * peak(mid), string::f("VEL at 3 V: %.1f V", peak(soft)));
	  auto r = one(10, 0, 1, 0x1081, p, 0); check(p[1] > p[0] + .5f && r.second > 1.25f * r.first, string::f("the air alone: %.2f to %.2f kPa, and the open reeds go from %.2f to %.2f V rms", p[0], p[1], r.first, r.second));
	  one(10, 0, 1, 0, 0, &a); check(peak(a) < .001f, "and with every valve closed that half is silent"); }
	{ Rig g; g.steady(0.f); g.connect(B::PUMP_INPUT, 1); g.latches(0); g.connect(B::TAP_INPUT, 4); g.run(.5f); g.set(B::TAP_INPUT, 10, 2); g.run(.05f); check(g.peak > .5f, string::f("with the box empty a tap is only wood, %.2f V", g.peak)); g.run(1.f); g.run(.2f); check(g.peak < 1e-4f && !g.m.eng.wood.ringing, "and it stops"); g.m.clickX = .9f; g.m.clickY = .2f; g.m.clicks++; g.run(.05f); check(g.peak > .5f, "a click on the board taps it too"); }

	{	// the same tap on the same playing box, with and without a cable in the TAP out
		std::vector<float> L[2], T; float before = 0;
		for (int w = 0; w < 2; w++) { Rig g; g.steady(); g.latches(0x1081); g.m.params[B::NOISE_PARAM].setValue(0); if (w) sfs::previewConnect(g.m.outputs[B::TAP_OUTPUT], 1); g.run(1.f); g.m.clickX = .5f; g.m.clickY = .5f; g.m.clicks++; for (int i = 0; i < 9600; i++) { g.run(1.f / SR, true); L[w].push_back(g.l[0]); if (w) T.push_back(g.m.outputs[B::TAP_OUTPUT].getVoltage()); } }
		float t = 0, d = 0; for (size_t i = 0; i < T.size(); i++) { t = std::max(t, std::fabs(T[i])); d = std::max(d, std::fabs(L[0][i] - L[1][i])); }
		check(t > 1.f && d > 1.f && d < 2.f * t, string::f("TAP out: %.1f V of knock on its own, and %.1f V less of it in LEFT", t, d));
		Rig g; g.steady(0.f); g.connect(B::PUMP_INPUT, 1); g.latches(0); sfs::previewConnect(g.m.outputs[B::TAP_OUTPUT], 1); g.run(.5f); g.m.clicks++; g.run(.1f); before = g.peak; g.m.outputs[B::TAP_OUTPUT].channels = 0; g.run(1.f); g.m.clicks++; g.run(.1f); check(before < 1e-3f && g.peak > .5f, string::f("none of it is left in the mix (%.5f V), and it is back when the cable is pulled (%.1f V)", before, g.peak));
		Rig h; sfs::previewConnect(h.m.outputs[B::TAP_OUTPUT], 1); float q = 0; for (int i = 0; i < 20; i++) { h.run(.05f); q = std::max(q, std::fabs(h.m.outputs[B::TAP_OUTPUT].getVoltage())); } check(h.rms() > .1f && q == 0, "with no taps the drone does not leak into it"); }

	printf("\nthe drawing\n");
	{	typedef ShrutiDisplay D; typedef sfs::V3 V3; const float PI = (float)M_PI;
		Rig g; g.latches(0x1081); g.run(1.f); D d; d.module = &g.m; d.box.size = mm2px(Vec(SH_W, SH_YN - 5.f)); for (int i = 0; i < 30; i++) d.move(&g.m, .4f);
		int views = 0, stuck = 0, wrong = 0, points = 0, out = 0; float lo = 1e9f, hi = -1e9f;
		for (int yi = 0; yi < 36; yi++) for (float el = .14f; el < 1.36f; el += .11f) for (float b : {0.f, .6f, 1.f}) {
			g.m.view.yaw = -PI + 2.f * PI * yi / 36.f + .01f; g.m.view.el = el; g.m.bellows.board = b; g.m.eng.V = b * g.m.eng.Vmax; sfs::SolidPainter::log().clear(); d.body(nullptr, nullptr); views++; stuck += d.stuck; wrong += wrongOrder(D::eyeFor(&g.m), points);
			sfs::Eye e = D::eyeFor(&g.m); std::vector<Vec> q; V3 c[8];
			for (int f = 0; f < 3; f++) { if (f < 2) D::boardOf(f == 1, f ? D::frontAngle(&g.m) : D::backAngle(&g.m), c); else for (int i = 0; i < 8; i++) c[i] = D::caseBox().c(i); for (int i = 0; i < 8; i++) q.push_back(e.p(c[i])); }
			for (Vec p : q) { p = p.div(mm2px(1.f)); lo = std::min(lo, p.y); hi = std::max(hi, p.y); out += p.x < 2.f || p.x > SH_W - 2.f || p.y < 11.f || p.y > 63.f || (p.y < 18.f && (p.x < 18.f || p.x > SH_W - 21.f)); }
		}
		check(stuck == 0 && wrong == 0, string::f("from %d views the nearest face is the one seen, at all but %d of %d points", views, wrong, points));
		check(out == 0, string::f("and stays between the title and the note names, %.1f to %.1f mm, clear of the readings", lo, hi));
		int bad = 0, tried = 0; float worst = 0.f;
		for (float yaw = -.8f; yaw < .81f; yaw += .2f) for (float el = .14f; el < .9f; el += .15f) { g.m.view.yaw = yaw; g.m.view.el = el; sfs::Eye e = D::eyeFor(&g.m); float a = D::frontAngle(&g.m);
			for (int v = 0; v < SH_NV; v++) { std::vector<V3> t = D::tabOf(v, a, d.swing[v]); V3 m; for (const V3& x : t) m = m + x * (1.f / t.size()); Vec p = e.p(m + D::frontOut(a) * SH_VT); for (int w = 0; w < SH_NV; w++) { tried++; bad += sfs::insidePoly(D::valveShape(&g.m, w, d.swing[w]), p) != (w == v); } }
			for (float x : {.05f, .5f, .95f}) for (float y : {.05f, .95f}) { Vec p = e.p(D::frontRim(2.f * SH_BX * (x - .5f), SH_BH * (1.f - y), a) + D::frontOut(a) * SH_BT); float gx = 9, gy = 9; bool on = D::onFace(&g.m, p, gx, gy); worst = std::max(worst, on ? std::max(std::fabs(gx - x), std::fabs(gy - y)) : 9.f); bad += d.over(p) != D::FRONT; } }
		check(bad == 0, string::f("the middle of each tab finds its own valve and no other, %d tries", tried)); check(worst < .002f, string::f("and a tap lands where the mouse is, within %.4f of the board", worst));
		g.m.view.yaw = PI; g.m.view.el = .36f; sfs::Eye e = D::eyeFor(&g.m); float x, y; bool ok = D::valveShape(&g.m, 0, 0).empty() && d.over(e.p(D::backRim(0, 20, D::backAngle(&g.m)))) == D::BACK && !D::onFace(&g.m, e.p(V3(0, 15, 0)), x, y); check(ok, "from behind the pump is in reach, and the valves are not");
		std::vector<Vec> bq; { V3 c[8]; D::boardOf(false, D::backAngle(&g.m), c); sfs::SolidPainter P(nullptr, e); bq = P.outline(c, 8); } ok = true; for (int i = 0; i < SH_HOLES; i++) for (const V3& r : sfs::SolidPainter::ring(D::intakeAt(i, D::backAngle(&g.m)), D::backOut(D::backAngle(&g.m)), 2.5f)) ok &= sfs::insidePoly(bq, e.p(r)); g.m.eng.C.intake = 1; d.move(&g.m, 1.f); ok &= d.flap == 1; g.m.eng.C.intake = 0; d.move(&g.m, 1.f); check(ok && d.flap == 0, "the intake holes are on its board, and their flap lifts as it is drawn back");
		ok = d.over(mm2px(Vec(8, 50))) == D::NONE; check(ok, "beside the box there is nothing to press, so a drag turns it");
		g.m.view.yaw = 1.f; g.m.view.el = .5f; json_t* j = g.m.dataToJson(); Rig h; h.m.dataFromJson(j); json_decref(j); check(std::fabs(h.m.view.yaw - 1.f) < 1e-4f && std::fabs(h.m.view.el - .5f) < 1e-4f, "the view is saved with the patch"); }

	printf("\nroot, register, tuning, saving\n");
	{ Rig g; g.steady(); g.latches(1); g.connect(B::ROOT_INPUT, 1, 7 / 12.f); g.connect(B::REGISTER_INPUT, 1, 1); g.run(1.f); g.run(.4f, true); float f = hz(g.l, 392.f); check(std::fabs(1200 * std::log2(f / 392.f)) < 12 && g.m.noteName(0) == "G4", string::f("ROOT at 7 semitones and REGISTER at 1 V: the lowest valve is %s, %.1f Hz", g.m.noteName(0).c_str(), f)); }
	{ Rig g; g.steady(); g.m.params[B::DETUNE_PARAM].setValue(0); g.latches(1u << 4); g.run(1.f); g.run(1.f, true); float e = hz(g.l, 164.81f); g.m.just = true; g.run(1.f); g.run(1.f, true); float j = hz(g.l, 163.5f), c = 1200 * std::log2(j / e); check(std::fabs(c + 13.7f) < 2.5f, string::f("just intonation lowers the major third by %.1f cents (13.7)", -c)); }
	{ Rig g; g.m.just = true; g.m.perNote = 2; g.m.valveToggles = true; g.m.setPumpRange(true); g.m.uneven = false; sfs::rootCvSet(&g.m, B::ROOT_INPUT, g.m.rootCv, 1); g.latches(0x555); json_t* j = g.m.dataToJson(); Rig h; for (int i = 0; i < B::PARAMS_LEN; i++) h.m.params[i].setValue(g.m.params[i].getValue()); h.m.dataFromJson(j); h.run(.01f); check(h.m.just && h.m.perNote == 2 && h.m.valveToggles && h.m.pump10 && !h.m.uneven && h.m.rootCv == 1 && h.open() == 0x555, "settings and open valves come back from a saved patch"); json_decref(j); h.m.just = true; { Module::ResetEvent e; h.m.B::onReset(e); } check(!h.m.just && h.m.perNote == 1 && !h.m.pump10 && h.m.params[B::VALVE_PARAM + 7].getValue() == 1, "Initialize puts the settings and the valves back"); }

	printf("\nlevels and cost\n");
	{ float worst = 0; for (int q = 0; q < 6; q++) { Rig g; g.m.params[B::REGISTER_PARAM].setValue(q % 3); g.m.perNote = 1 + q / 3; g.latches(0x1fff); g.m.params[B::STROKE_PARAM].setValue(1); g.m.params[B::PRESSURE_PARAM].setValue(1); g.run(1); g.run(4); worst = std::max(worst, g.peak); check(g.finite, string::f("all 13 valves blown as hard as it goes, register %d, %d reed(s): %.2f V rms, peak %.2f V", q % 3, 1 + q / 3, g.rms(), g.peak)); } check(worst < 10.f, "and never past 10 V"); }
	{ Rig g; for (int i = 0; i < B::INPUTS_LEN; i++) g.connect(i, i == B::VOCT_INPUT || i == B::GATE_INPUT ? 16 : 1); uint32_t s = 1; for (int i = 0; i < 3000; i++) { s = shruti::hash32(s + i); int in = s % B::INPUTS_LEN; g.set(in, ((s >> 8) & 1023) / 1023.f * 24.f - 12.f, (s >> 20) % std::max(1, g.m.inputs[in].getChannels())); g.run(.005f); } check(g.finite, "random voltages from -12 to 12 V on every input for 15 s: finite"); }
	for (float sr : {44100.f, 96000.f, 192000.f}) { Rig g; Module::SampleRateChangeEvent e; e.sampleRate = sr; e.sampleTime = 1 / sr; g.a.sampleRate = sr; g.a.sampleTime = 1 / sr; g.m.onSampleRateChange(e); g.run(6.f * sr / SR); g.run(8.f * sr / SR); check(g.finite && g.rms() > .9f && g.rms() < 2.2f, string::f("at %.0f Hz: %.2f V rms", sr, g.rms())); }
	{ Rig g; g.run(1); auto t = std::chrono::steady_clock::now(); g.run(10); double c = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() * 10; Rig h; h.latches(0x1fff); h.m.params[B::REGISTER_PARAM].setValue(2); h.m.perNote = 2; h.steady(); h.run(1); t = std::chrono::steady_clock::now(); h.run(10); double d = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() * 10; check(d < 3, string::f("cost: %.2f%% of a core as it opens, %.2f%% with all 52 reeds", c, d)); }
	printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails);
	return fails != 0;
}
