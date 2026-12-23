// Drives the REAL Harmonium -- src/harmonium.cpp compiled as-is against libRack --
// and checks what the panel promises: notes to keys, the three sets, drones and
// coupler by click, gate and trigger, the bellows four ways, the drawing's keys
// under the mouse, saving, levels, cost.
//
//   clang++ -std=c++11 -O2 -DARCH_MAC -isystem ../Rack-SDK/include -isystem ../Rack-SDK/dep/include \
//     tools/harmonium-harness.cpp -o /tmp/hh -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack
//   DYLD_LIBRARY_PATH="/Applications/VCV Rack 2 Pro.app/Contents/Resources" /tmp/hh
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
#include "../src/harmonium.cpp"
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
typedef Harmonium H;
static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const std::string& what) { printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) fails++; }
struct Rig {
	H m; Module::ProcessArgs a; int64_t frame = 0; float peak = 0.f; double sum = 0.0; int64_t n = 0; bool finite = true; std::vector<float> l;
	Rig(float sr = SR) { a.sampleRate = sr; a.sampleTime = 1.f / sr; Module::SampleRateChangeEvent e; e.sampleRate = sr; e.sampleTime = 1.f / sr; m.onSampleRateChange(e); for (int i = 0; i < 3; i++) sfs::previewConnect(m.outputs[i], 1); }
	void connect(int in, int ch, float v = 0.f) { sfs::previewConnect(m.inputs[in], ch); for (int c = 0; c < ch; c++) m.inputs[in].setVoltage(v, c); }
	void set(int in, float v, int c = 0) { m.inputs[in].setVoltage(v, c); }
	void knob(int p, float v) { m.params[p].setValue(v); }
	void steady(float k = 0.6f) { knob(H::STROKE_PARAM, 0); knob(H::PRESSURE_PARAM, k); }
	void notes(int ch) { connect(H::VOCT_INPUT, ch); connect(H::GATE_INPUT, ch); run(.001f); }
	void run(float s, bool keep = false) {
		peak = 0; sum = 0; n = 0; l.clear();
		for (int i = 0, k = (int)(s * a.sampleRate); i < k; i++) { a.frame = frame++; m.process(a); float x = m.outputs[H::LEFT_OUTPUT].getVoltage(), y = m.outputs[H::RIGHT_OUTPUT].getVoltage(); finite &= std::isfinite(x) && std::isfinite(y); peak = std::max(peak, std::max(std::fabs(x), std::fabs(y))); sum += x * x; n++; if (keep) l.push_back(x); }
	}
	float rms() { return (float)std::sqrt(sum / std::max<int64_t>(1, n)); }
	uint64_t down() { uint64_t r = 0; for (int k = 0; k < HM_NK; k++) r |= (uint64_t)m.eng.down[k] << k; return r; }
	int drones() { int r = 0; for (int d = 0; d < HM_ND; d++) r |= m.eng.C.drone[d] << d; return r; }
};
static double tone(const std::vector<float>& x, double f) { double re = 0, im = 0; size_t n = x.size(); for (size_t i = 0; i < n; i++) { double w = .5 - .5 * std::cos(2 * M_PI * i / n), q = 2 * M_PI * f * i / SR; re += x[i] * w * std::cos(q); im += x[i] * w * std::sin(q); } return 4 * std::sqrt(re * re + im * im) / n; }
static uint64_t K(std::initializer_list<int> l) { uint64_t r = 0; for (int k : l) r |= 1ull << k; return r; }

int main() {
	system::init();
	contextSet(new Context); APP->engine = new engine::Engine;
	printf("Harmonium harness\n\nnotes\n");
	{ Rig g; g.run(6.f); check(g.down() == 0 && g.drones() == 0 && g.rms() < .03f, string::f("as it opens it pumps and waits, silent but for %.0f mV of air", 1000 * g.rms())); }
	{ Rig g; g.steady(); g.notes(1); g.set(H::GATE_INPUT, 10); bool ok = true; for (int s = -60; s <= 90; s++) { g.set(H::VOCT_INPUT, s / 12.f); g.run(.001f); uint64_t d = g.down(); int want = s + 12; while (want < 0) want += 12; while (want > 41) want -= 12; ok &= d == (1ull << want); } check(ok, "every note plays the key of its own pitch, and those off the keyboard one an octave or more along"); }
	{ Rig g; g.steady(); g.notes(4); for (int c = 0; c < 4; c++) g.set(H::VOCT_INPUT, (c * 4 - 12) / 12.f, c); g.set(H::GATE_INPUT, 10, 0); g.set(H::GATE_INPUT, 10, 2); g.run(.01f); bool a = g.down() == K({0, 8}); g.set(H::GATE_INPUT, 10, 3); g.set(H::GATE_INPUT, 0, 0); g.run(.01f); check(a && g.down() == K({8, 12}), "a polyphonic cable plays each channel's key with its own gate");
	  sfs::previewConnect(g.m.inputs[H::GATE_INPUT], 1); g.set(H::GATE_INPUT, 10); g.run(.01f); check(g.down() == K({0, 4, 8, 12}), "one gate over a chord plays the whole chord"); g.set(H::GATE_INPUT, 0); g.run(.01f); check(g.down() == 0, "and lets it all go"); }
	{ Rig g; g.steady(); g.connect(H::VOCT_INPUT, 2); g.set(H::VOCT_INPUT, 7 / 12.f, 1); g.run(.01f); check(g.down() == K({12, 19}), "V/OCT with no GATE keeps its keys down"); }

	printf("\nthe stops\n");
	{ Rig g; g.steady(); g.knob(H::NOISE_PARAM, 0); g.knob(H::DETUNE_PARAM, 0); g.m.hand = 1ull << 12; double f[3] = {130.81, 261.63, 523.25}, t[4][3]; for (int q = 0; q < 4; q++) { for (int s = 0; s < 3; s++) g.knob(H::BASS_PARAM + s, q == 3 || q == s); g.run(1.f); g.run(.5f, true); for (int s = 0; s < 3; s++) t[q][s] = tone(g.l, f[s]); }
	  check(t[0][0] > .05 && t[1][0] < .01 * t[0][0] && t[1][1] > .05 && t[2][1] < .01 * t[1][1] && t[2][2] > .05, "BASS, MALE and FEMALE bring in C3, C4 and C5 under the middle C key");
	  for (int s = 0; s < 3; s++) g.knob(H::BASS_PARAM + s, 0); g.run(1.f); g.run(.2f); check(g.rms() < .001f, "with no stop drawn a key makes no sound"); g.connect(H::MALE_INPUT, 1, 5); g.run(.6f); g.run(.2f); float half = g.rms(); g.set(H::MALE_INPUT, 10); g.run(.6f); g.run(.2f); check(half > .1f && half < .75f * g.rms(), string::f("a stop's CV draws it: 5 V gives %.2f V rms, 10 V %.2f", half, g.rms())); }
	{ Rig g; g.steady(); for (int d = 0; d < HM_ND; d++) { g.knob(H::DRONE_PARAM + d, 1); } g.run(.05f); check(g.drones() == 31 && g.m.droneName(0) == "C3" && g.m.droneName(2) == "G3" && g.m.droneName(4) == "C4", "the five drones are Sa, Ma, Pa, Ni and high Sa: C3 F3 G3 B3 C4");
	  g.connect(H::ROOT_INPUT, 1, 2 / 12.f); g.m.note[1] = 9; g.run(.05f); check(g.m.droneName(0) == "D3" && g.m.droneName(1) == "B3", "ROOT moves them, and each can be given another note");
	  g.connect(H::DRONE_INPUT + 1, 1); g.run(.05f); check(g.drones() == 29, "a patched jack at 0 V pushes its stop in"); g.set(H::DRONE_INPUT + 1, 10); g.run(.05f); check(g.drones() == 31, "and a gate draws it"); }
	{ Rig g; g.m.stopToggles = true; for (int i = 0; i < 6; i++) g.connect(H::DRONE_INPUT + i, 1); g.run(.01f); auto trig = [&](int i) { g.set(H::DRONE_INPUT + i, 10); g.run(.001f); g.set(H::DRONE_INPUT + i, 0); g.run(.01f); }; trig(2); trig(5); bool a = g.drones() == 4 && g.m.eng.C.coupler; trig(2); check(a && g.drones() == 0, "in trigger mode 1 ms draws a stop and the next pushes it in"); }
	{ Rig g; g.steady(); g.m.hand = 1ull << 24; g.connect(H::COUPLER_INPUT, 1, 10); g.run(.01f); bool a = g.down() == K({12, 24}); g.m.coupleUp = true; g.run(.01f); check(a && g.down() == K({24, 36}), "COUPLER plays the key an octave below, or above from the menu"); }
	{ Rig g; g.steady(); g.m.hand = 1ull << 12; g.knob(H::TREMOLO_PARAM, 1); g.run(1.f); float lo = 9, hi = 0; int n = 0; float was = g.m.eng.flap; for (int i = 0; i < 200; i++) { g.run(.02f); lo = std::min(lo, g.rms()); hi = std::max(hi, g.rms()); if (g.m.eng.flap < was) n++; was = g.m.eng.flap; } check(hi > 1.8f * lo && n > 14 && n < 24, string::f("TREMOLO: %.2f to %.2f V rms, %.1f times a second", lo, hi, n / 4.)); }

	printf("\nthe bellows\n");
	{ Rig g; g.connect(H::PUMP_INPUT, 1); g.m.hand = 1ull << 12; g.run(4.f); g.run(.3f); bool a = g.rms() < .01f; g.set(H::PUMP_INPUT, 5); g.run(1.5f); g.run(.3f); check(a && g.rms() > .5f, string::f("PUMP replaces the internal pump: silent at 0 V, %.2f V rms at 5", g.rms())); g.m.setPumpRange(true); g.run(14.f); check(g.m.eng.p < .6f, "and at half strength with a full push at 10 V"); }
	for (float res : {.5f, 1.f}) { Rig g; g.knob(H::DRONE_PARAM, 1); g.knob(H::RESERVOIR_PARAM, res); g.connect(H::PUMP_INPUT, 1, 5); g.run(6.f); g.run(.2f); float on = g.rms(); g.set(H::PUMP_INPUT, 0); g.run(1.2f); g.run(.2f); float still = g.rms(); g.run(2.4f); g.run(.2f); check(on > .3f && still > .2f && g.rms() < 1e-3f, string::f("a drone, PUMP back at 0 V: %.2f V rms pumped, %.2f after 1.4 s, %.4f after 4 s (reservoir %.1f l)", on, still, g.rms(), g.m.eng.Vmax)); }
	{ bool ok = true; std::string left; for (float v : {.06f, .5f, .9f, -.3f, -5.f, 99.f}) { Rig g; g.knob(H::DRONE_PARAM, 1); g.connect(H::PUMP_INPUT, 1, 5); g.run(4.f); for (int i = 0; i < 250; i++) { g.set(H::PUMP_INPUT, v == 99.f ? 5.f * std::exp(-.02f * i / .5f) : v + .03f * std::sin(9.f * i)); g.run(.02f); } g.run(.2f); ok &= g.rms() < 1e-3f; left += string::f(" %.1f", 1000.f * g.rms()); } check(ok, "it ends within 5 s wherever the voltage comes to rest: a little either side of 0 V, held at -5 V, noisy, or fading out (mV left:" + left + ")"); }
	{ Rig g; g.knob(H::DRONE_PARAM, 1); g.knob(H::RESERVOIR_PARAM, .8f); g.connect(H::PUMP_INPUT, 1); float low = 9; for (int i = 0; i < 1200; i++) { g.set(H::PUMP_INPUT, 2.5f + 2.5f * std::sin(2.f * (float)M_PI * .1f * i * .02f)); g.run(.02f); if (i > 300) low = std::min(low, g.m.eng.p); } check(low > .3f, string::f("nor does a 0-5 V LFO as slow as that lose its air, %.2f kPa", low)); }
	{ Rig g; g.knob(H::DRONE_PARAM, 1); g.knob(H::RESERVOIR_PARAM, .8f); g.connect(H::PUMP_INPUT, 1); float low = 9; for (int i = 0; i < 1200; i++) { g.set(H::PUMP_INPUT, 5.f * std::sin(2.f * (float)M_PI * .1f * i * .02f)); g.run(.02f); if (i > 300) low = std::min(low, g.m.eng.p); } check(low > .3f, string::f("a slow LFO there keeps its air between strokes, %.2f kPa at the least", low)); }
	{ Rig g; g.connect(H::PUMP_INPUT, 1); g.connect(H::PRESSURE_INPUT, 1, 5); g.run(.5f); check(std::fabs(g.m.eng.p - .6f) < .02f, "PRESSURE works beside it: 5 V is a steady 0.60 kPa"); g.set(H::PRESSURE_INPUT, 0); g.run(.5f); g.m.dragTo = 0; g.m.dragging = true; g.run(.5f); for (int i = 0; i < 3; i++) { g.m.dragTo = 1; g.run(.3f); g.m.dragTo = 0; g.run(.3f); } check(g.m.eng.p > .2f, string::f("three strokes by hand: %.2f kPa", g.m.eng.p)); g.m.dragging = false; }
	{ Rig g; g.steady(); g.m.hand = 1ull << 12; g.run(1.f); g.run(.2f); float full = g.rms(), t = 0; g.m.hand = 0; while (t < 3 && g.rms() > .01f * full) { g.run(.02f); t += .02f; } check(t > .08f && t < .3f, string::f("a key let go falls 40 dB in %.2f s", t)); }

	printf("\nthe drawing\n");
	{	typedef HarmoniumDisplay D; typedef sfs::V3 V3; const float PI = (float)M_PI;
		Rig g; g.steady(); g.m.hand = K({12, 16, 19}); g.run(.3f); D d; d.module = &g.m; d.box.size = mm2px(Vec(HM_WIDE, HM_RULE)); for (int i = 0; i < 30; i++) d.move(&g.m, .4f);
		int views = 0, stuck = 0, wrong = 0, points = 0, out = 0, covered = 0; float lo = 1e9f, hi = -1e9f;
		for (int yi = 0; yi < 36; yi++) for (float el = .14f; el < 1.36f; el += .11f) for (float b : {0.f, .6f, 1.f}) {
			g.m.view.yaw = -PI + 2.f * PI * yi / 36.f + .01f; g.m.view.el = el; g.m.bellows.board = b; sfs::SolidPainter::log().clear(); d.body(nullptr, nullptr); views++; stuck += d.stuck; wrong += wrongOrder(D::eyeFor(&g.m), points);
			sfs::Eye e = D::eyeFor(&g.m); std::vector<Vec> q; V3 c[8]; D::boardOf(D::swing(&g.m), c);
			for (int i = 0; i < 8; i++) { q.push_back(e.p(c[i])); q.push_back(e.p(V3(i & 1 ? HM_BX : -HM_BX, i & 2 ? HM_LID : 0.f, i & 4 ? HM_BZ : -HM_BZ))); }
			for (int i = 0; i < 6; i++) q.push_back(e.p(D::stopAt(i, 1.f) + V3(0, 0, 2.7f)));
			for (Vec p : q) { p = p.div(mm2px(1.f)); lo = std::min(lo, p.y); hi = std::max(hi, p.y); out += p.x < 2.f || p.x > HM_WIDE - 2.f || p.y < 11.f || p.y > HM_RULE - 1.f; covered += p.x > HM_WIDE - 21.f && p.y < 18.f; }
		}
		check(stuck == 0 && wrong == 0, string::f("from %d views the nearest face is the one seen, at all but %d of %d points", views, wrong, points));
		check(out == 0 && covered == 0, string::f("and stays between the title and the knobs, %.1f to %.1f mm, clear of the AIR reading", lo, hi));
		for (float& x : d.dip) x = 0.f;          // a key that is down can be out of sight behind its neighbour
		int missed = 0, tried = 0; for (float yaw = -.8f; yaw < .81f; yaw += .2f) for (float el = .5f; el < 1.31f; el += .2f) { g.m.view.yaw = yaw; g.m.view.el = el; sfs::Eye e = D::eyeFor(&g.m); for (int k = 0; k < HM_NK; k++) { V3 c[8]; D::keyOf(k, d.dip[k], c); tried++; missed += d.keyAt(e, e.p((c[2] + c[3]) * .06f + (c[6] + c[7]) * .44f)) != k; } }
		check(missed == 0, string::f("the mouse finds each of the 42 keys where it is drawn, %d tries", tried));
		g.m.view.reset(); sfs::Eye e = D::eyeFor(&g.m); check(d.keyAt(e, e.p(V3(0, HM_LID, -10))) < 0 && d.keyAt(e, e.p(V3(62.5f, HM_KY + 1.4f, 8))) < 0, "and none on the wood beside them");
		g.m.view.yaw = PI; e = D::eyeFor(&g.m); check(d.keyAt(e, e.p(V3(0, 8, -HM_BZ))) < 0, "nor through the case from behind");
		bool ok = true; for (float yaw : {-.4f, 0.f, .9f, 2.f, 3.1f, -2.f}) for (float b : {0.f, .5f}) { g.m.view.yaw = yaw; g.m.view.el = .68f; g.m.bellows.board = b; e = D::eyeFor(&g.m); ok &= d.onBellows(e, e.p(D::rim(0, HM_BH + .3f, D::swing(&g.m)))) && !d.onBellows(e, e.p(V3(0, HM_LID, -9.f))); } check(ok, "the bellows can be reached at any opening, and not through the case");
		g.m.view.yaw = 1.f; g.m.view.el = .5f; json_t* j = g.m.dataToJson(); Rig h; h.m.dataFromJson(j); json_decref(j); check(std::fabs(h.m.view.yaw - 1.f) < 1e-4f && std::fabs(h.m.view.el - .5f) < 1e-4f, "the view is saved with the patch"); h.m.view.reset(); check(h.m.view.yaw == h.m.view.yaw0, "and a double-click puts it back"); }

	printf("\nsaving\n");
	{ Rig g; g.m.note[3] = 16; g.m.just = g.m.coupleUp = g.m.stopToggles = true; g.m.uneven = false; g.m.setPumpRange(true); sfs::rootCvSet(&g.m, H::ROOT_INPUT, g.m.rootCv, 1); json_t* j = g.m.dataToJson(); Rig h; h.m.dataFromJson(j); json_decref(j); check(h.m.note[3] == 16 && h.m.just && h.m.coupleUp && h.m.stopToggles && !h.m.uneven && h.m.pump10 && h.m.rootCv == 1, "settings and drone notes come back from a saved patch"); { Module::ResetEvent e; h.m.H::onReset(e); } check(h.m.note[3] == 11 && !h.m.just && !h.m.coupleUp && !h.m.pump10 && h.m.uneven && h.m.rootCv == 0, "Initialize puts them back");
	  json_t* bad = json_pack("{s:[i,s,i]}", "drones", -5, "x", 900); h.m.dataFromJson(bad); json_decref(bad); check(h.m.note[0] == 0 && h.m.note[2] == 24, "a damaged patch cannot tune a drone off the instrument"); }

	printf("\nlevels and cost\n");
	{ float v[3]; for (int q = 0; q < 3; q++) { Rig g; g.m.hand = q == 0 ? K({12}) : q == 1 ? K({12, 16, 19}) : K({12, 16, 19, 24}); if (q == 2) { g.knob(H::DRONE_PARAM, 1); g.knob(H::DRONE_PARAM + 2, 1); } g.run(4.f); g.run(8.f); v[q] = g.rms(); printf("        %s: %.2f V rms, peak %.2f V\n", q == 0 ? "one key" : q == 1 ? "a triad" : "four keys and two drones", v[q], g.peak); } check(v[0] > .8f && v[2] < 2.6f, "played as it opens, it sits with the other voices (Loom in Auto is 1.55 V rms)"); }
	{ Rig g; for (int s = 0; s < 3; s++) g.knob(H::BASS_PARAM + s, 1); g.knob(H::STROKE_PARAM, 1); g.knob(H::PRESSURE_PARAM, 1); g.knob(H::TONE_PARAM, 1); g.knob(H::COUPLER_PARAM, 1); g.m.hand = 0xffffull << 14; g.run(1); g.run(4); check(g.finite && g.peak < 10.f, string::f("sixteen keys, everything drawn, blown as hard as it goes: %.2f V rms, peak %.2f V", g.rms(), g.peak)); }
	{ Rig g; for (int i = 0; i < H::INPUTS_LEN; i++) g.connect(i, i == H::VOCT_INPUT || i == H::GATE_INPUT ? 16 : 1); uint32_t s = 1; for (int i = 0; i < 2000; i++) { s = freereed::hash32(s + i); int in = s % H::INPUTS_LEN; g.set(in, ((s >> 8) & 1023) / 1023.f * 24.f - 12.f, (s >> 20) % std::max(1, g.m.inputs[in].getChannels())); g.run(.005f); } check(g.finite && g.peak < 10.f, "random voltages from -12 to 12 V on every input for 10 s: finite"); }
	for (float sr : {44100.f, 96000.f, 192000.f}) { Rig g(sr); g.m.hand = K({12, 16, 19}); g.run(4.f); g.run(4.f); check(g.finite && g.rms() > .8f && g.rms() < 2.6f, string::f("at %.0f Hz: %.2f V rms", sr, g.rms())); }
	{ double c[3]; for (int q = 0; q < 3; q++) { Rig g; if (q) g.m.hand = q == 1 ? K({12, 16, 19}) : 0xffffull << 14; if (q == 2) { for (int s = 0; s < 3; s++) g.knob(H::BASS_PARAM + s, 1); for (int i = 0; i < 6; i++) g.knob(H::DRONE_PARAM + i, 1); g.steady(); } g.run(1); auto t = std::chrono::steady_clock::now(); g.run(10); c[q] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() * 10; } check(c[2] < 6, string::f("cost: %.2f%% of a core idle, %.2f%% for a triad, %.2f%% for 16 keys with everything drawn", c[0], c[1], c[2])); }
	printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails);
	return fails != 0;
}
