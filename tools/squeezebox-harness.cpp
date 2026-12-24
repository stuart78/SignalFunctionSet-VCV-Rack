// Drives the REAL Squeezebox -- src/squeezebox.cpp compiled as-is against libRack --
// and checks what the panel promises: notes to keys on both hands of the three
// instruments, registers, the bellows, VEL, the TURN jacks, the drawing's order and
// its keys under the mouse, saving, levels, cost.
//
//   clang++ -std=c++11 -O2 -DARCH_MAC -isystem ../Rack-SDK/include -isystem ../Rack-SDK/dep/include \
//     tools/squeezebox-harness.cpp -o /tmp/qh -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack
//   DYLD_LIBRARY_PATH="/Applications/VCV Rack 2 Pro.app/Contents/Resources" /tmp/qh
// The drawing is run without a window: its calls to nanovg do nothing here.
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
#include "../src/squeezebox.cpp"
#include <chrono>
#include <cstdio>
#include <set>
rack::plugin::Plugin* pluginInstance = nullptr;
// What is seen at each point has to be the nearest face there: the last one painted
// is compared with all the others under it. Returns how many points were wrong.
static int wrongOrder(const sfs::Eye& e, int& points) {
	std::vector<std::vector<sfs::V3>>& L = sfs::SolidPainter::log(); int bad = 0;
	std::vector<std::vector<Vec>> q; std::vector<sfs::V3> n; Vec lo(1e9f, 1e9f), hi(-1e9f, -1e9f);
	std::vector<Rect> bb;
	for (auto& f : L) { std::vector<Vec> p; Vec a(1e9f, 1e9f), b(-1e9f, -1e9f); for (auto& v : f) { p.push_back(e.p(v)); a = a.min(p.back()); b = b.max(p.back()); } lo = lo.min(a); hi = hi.max(b); bb.push_back(Rect::fromMinMax(a, b)); q.push_back(p); n.push_back((f[1] - f[0]).cross(f[2] - f[0]).unit()); }
	for (float x = lo.x + 1.7f; x < hi.x; x += 5.3f) for (float y = lo.y + 1.3f; y < hi.y; y += 5.3f) {
		float top = -1.f, best = 1e9f; sfs::V3 d = e.dir(Vec(x, y));
		for (size_t i = 0; i < L.size(); i++) if (bb[i].contains(Vec(x, y)) && sfs::insidePoly(q[i], Vec(x, y))) { float dn = d.dot(n[i]); if (std::fabs(dn) < 0.04f) continue; top = (L[i][0] - e.e).dot(n[i]) / dn; best = std::min(best, top); }
		if (top > 0.f) { points++; bad += top > best + 1.f; }
	}
	L.clear(); return bad;
}
typedef Squeezebox H;
using squeezebox::LEFT; using squeezebox::RIGHT;
static const float SR = 48000.f;
static const char* const NAME[3] = {"accordion", "bandoneon", "concertina"};
static int fails = 0;
static void check(bool ok, const std::string& what) { printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) fails++; }
typedef std::set<int> Keys;               // side * NK + key
struct Rig {
	H m; Module::ProcessArgs a; int64_t frame = 0; float peak = 0.f; double sl = 0.0, sr2 = 0.0; int64_t n = 0; int trigs = 0; bool finite = true, was = false; std::vector<float> l, r;
	Rig(int kind = 0, float sr = SR) { a.sampleRate = sr; a.sampleTime = 1.f / sr; Module::SampleRateChangeEvent e; e.sampleRate = sr; e.sampleTime = 1.f / sr; m.onSampleRateChange(e); for (int i = 0; i < 3; i++) sfs::previewConnect(m.outputs[i], 1); knob(H::TYPE_PARAM, kind); run(.05f); }
	void connect(int in, int ch, float v = 0.f) { sfs::previewConnect(m.inputs[in], ch); for (int c = 0; c < ch; c++) m.inputs[in].setVoltage(v, c); }
	void set(int in, float v, int c = 0) { m.inputs[in].setVoltage(v, c); }
	void knob(int p, float v) { m.params[p].setValue(v); }
	void reg(int i) { knob(H::REGISTER_PARAM, (i + .5f) / squeezebox::SPEC[m.kind].nreg); }
	void run(float s, bool keep = false) {
		peak = 0; sl = sr2 = 0; n = 0; trigs = 0; l.clear(); r.clear();
		for (int i = 0, k = (int)(s * a.sampleRate); i < k; i++) { a.frame = frame++; m.process(a); float x = m.outputs[H::LEFT_OUTPUT].getVoltage(), y = m.outputs[H::RIGHT_OUTPUT].getVoltage(); finite &= std::isfinite(x) && std::isfinite(y); peak = std::max(peak, std::max(std::fabs(x), std::fabs(y))); sl += x * x; sr2 += y * y; n++; bool t = m.outputs[H::TURN_OUTPUT].getVoltage() > 5.f; trigs += t && !was; was = t; if (keep) { l.push_back(x); r.push_back(y); } }
	}
	float left() { return (float)std::sqrt(sl / std::max<int64_t>(1, n)); }
	float right() { return (float)std::sqrt(sr2 / std::max<int64_t>(1, n)); }
	float rms() { return (float)std::sqrt((sl + sr2) / 2 / std::max<int64_t>(1, n)); }
	Keys down() { Keys k; for (int s = 0; s < 2; s++) for (int i = 0; i < SQ_NK; i++) if (m.eng.down[s][i]) k.insert(s * SQ_NK + i); return k; }
	void chord(std::initializer_list<int> notes, int in = H::VOCT_INPUT) { connect(in, (int)notes.size()); int c = 0; for (int q : notes) set(in, q / 12.f, c++); }
};
static double tone(const std::vector<float>& x, double f) { double re = 0, im = 0; size_t n = x.size(); for (size_t i = 0; i < n; i++) { double w = .5 - .5 * std::cos(2 * M_PI * i / n), q = 2 * M_PI * f * i / SR; re += x[i] * w * std::cos(q); im += x[i] * w * std::sin(q); } return 4 * std::sqrt(re * re + im * im) / n; }

int main() {
	system::init();
	contextSet(new Context); APP->engine = new engine::Engine;
	printf("Squeezebox harness\n\nnotes\n");
	for (int k = 0; k < 3; k++) { Rig g(k); g.run(5.f); check(g.down().empty() && g.rms() < .01f, string::f("the %s opens silent, %.1f mV", NAME[k], 1000 * g.rms())); }
	for (int k = 0; k < 3; k++) { Rig g(k); g.connect(H::VOCT_INPUT, 1); g.connect(H::GATE_INPUT, 1); g.connect(H::LVOCT_INPUT, 1); g.connect(H::LGATE_INPUT, 1); g.run(.001f); bool ok = true; int hands[2] = {}; for (int s = 0; s < 2; s++) { g.set(s ? H::GATE_INPUT : H::LGATE_INPUT, 10); g.set(s ? H::LGATE_INPUT : H::GATE_INPUT, 0); for (int n = -50; n < 70; n++) { g.set(s ? H::VOCT_INPUT : H::LVOCT_INPUT, n / 12.f); g.run(.001f); Keys d = g.down(); ok &= d.size() == 1; if (d.empty()) continue; int at = *d.begin() % SQ_NK, side = *d.begin() / SQ_NK; ok &= (at - 24 - n) % 12 == 0 && squeezebox::has(squeezebox::SPEC[k], side, at) && (n < -24 || n > 33 || (k == 2 && n < -5) || at == n + 24); hands[side]++; } } check(ok && hands[0] > 10 && hands[1] > 10, string::f("every note plays one key at its pitch on the %s, from either pair of jacks", NAME[k])); }
	{ Rig g; g.chord({0, 4, 7, 11}); g.connect(H::GATE_INPUT, 4); g.run(.001f); g.set(H::GATE_INPUT, 10, 0); g.set(H::GATE_INPUT, 10, 2); g.run(.01f); const int R = SQ_NK; bool a = g.down() == Keys({R + 24, R + 31}); g.set(H::GATE_INPUT, 0, 0); g.run(.01f); a &= g.down() == Keys({R + 31}); sfs::previewConnect(g.m.inputs[H::GATE_INPUT], 1); g.set(H::GATE_INPUT, 0); g.run(.01f); a &= g.down().empty(); g.set(H::GATE_INPUT, 10); g.run(.01f); check(a && g.down().size() == 4, "a gate per channel plays its own note, and one gate plays the whole chord"); }
	{ Rig g; g.chord({0, 7}); g.run(.01f); check(g.down().size() == 2, "V/OCT with no GATE keeps its keys down"); }
	{ Rig g; g.connect(H::VOCT_INPUT, 1); g.connect(H::GATE_INPUT, 1); g.run(.5f); int hit = 0; for (int i = 0; i < 20; i++) { g.set(H::GATE_INPUT, 10); g.run(.001f); hit += !g.down().empty(); g.set(H::GATE_INPUT, 0); g.run(.05f); } check(hit == 20, "no 1 ms gate is missed"); }

	printf("\nregisters and type\n");
	{ Rig g; g.knob(H::TREMOLO_PARAM, 0); g.knob(H::NOISE_PARAM, 0); g.chord({9}); bool ok = true; for (int i = 0; i < 11; i++) { g.reg(i); g.run(.4f); g.run(.4f, true); const float* w = squeezebox::ACC_REG[i].g; double a = tone(g.r, 220), b = tone(g.r, 440); ok &= (a > .02 * (a + b + tone(g.r, 880))) == (w[0] > 0) && g.rms() > .15f && g.m.paramQuantities[H::REGISTER_PARAM]->getDisplayValueString() == squeezebox::ACC_REG[i].name; } check(ok, "the eleven accordion registers sound their own reeds, and REGISTER names them"); }
	{ Rig g; g.connect(H::TYPE_INPUT, 1); g.connect(H::REGISTER_INPUT, 1); g.chord({9}); g.run(.1f); bool ok = true; for (int k = 0; k < 3; k++) { g.set(H::TYPE_INPUT, k); g.run(.3f); ok &= g.m.eng.kind == k; g.run(.3f); ok &= g.rms() > .2f; } check(ok, "TYPE CV picks the instrument at 1 V each, and a note that is down plays on"); g.set(H::REGISTER_INPUT, 5); g.run(.1f); bool a = g.m.reg == 2; g.set(H::REGISTER_INPUT, -10); g.run(.1f); check(a && g.m.reg == 0, "REGISTER CV reaches the last and the first"); }
	{ Rig g; g.reg(8); g.chord({9}); g.run(.5f); g.run(.4f, true); double o = tone(g.r, 440), b = tone(g.r, 440 * std::pow(2, -25 / 1200.)); g.knob(H::BEND_PARAM, 1); g.run(.4f); g.run(.4f, true); check(tone(g.r, 440 * std::pow(2, -25 / 1200.)) > 3 * tone(g.r, 440) && o > 3 * b, "BEND lowers A4 by 25 cents"); }
	{ Rig g; g.chord({9}); g.chord({-15}, H::LVOCT_INPUT); g.run(1.f); float v[3]; int j = 0; for (float b : {-1.f, 0.f, 1.f}) { g.knob(H::BALANCE_PARAM, b); g.run(.3f); g.run(.8f); v[j++] = g.right() / g.left(); } check(v[0] < .7f * v[1] && v[2] > 1.4f * v[1], string::f("BALANCE goes from the left hand to the right: %.2f, %.2f, %.2f", v[0], v[1], v[2])); }

	printf("\nthe bellows\n");
	{ Rig g; g.chord({0}); float v[3]; int j = 0; for (float q : {.1f, .5f, 1.f}) { g.knob(H::PRESSURE_PARAM, q); g.run(1.f); g.run(1.f); v[j++] = g.rms(); } g.connect(H::PRESSURE_INPUT, 1, 0); g.knob(H::PRESSURE_PARAM, 0); g.run(1.f); g.run(.3f); check(v[1] > 2 * v[0] && v[2] > 1.3f * v[1] && g.rms() < .01f, string::f("PRESSURE is the loudness: %.2f, %.2f and %.2f V rms, and none at 0", v[0], v[1], v[2])); g.set(H::PRESSURE_INPUT, 5); g.run(1.f); g.run(1.f); check(std::fabs(g.rms() - v[1]) < .15f * v[1], "5 V does what the knob does at half"); }
	{ float v[2]; for (int q = 0; q < 2; q++) { Rig g; g.connect(H::VOCT_INPUT, 1); g.connect(H::GATE_INPUT, 1); g.connect(H::VEL_INPUT, 1, q ? 10 : 2); g.run(.3f); g.set(H::GATE_INPUT, 10); g.run(.5f); g.run(.4f); v[q] = g.rms(); } check(v[1] > 1.5f * v[0], string::f("VEL pushes harder: %.2f V rms at 2 V, %.2f at 10", v[0], v[1])); }
	{ Rig g; g.chord({0}); g.connect(H::TURN_INPUT, 1); g.run(.3f); int t = 0; bool ok = true; for (int i = 0; i < 5; i++) { int d = g.m.eng.dir; g.set(H::TURN_INPUT, 10); g.run(.001f); t += g.trigs; g.set(H::TURN_INPUT, 0); g.run(.3f); t += g.trigs; ok &= g.m.eng.dir == -d; } check(ok && t == 5, "five triggers at TURN turn them five times, and TURN out fires each time"); g.knob(H::SHAKE_PARAM, 1); g.run(1.f); g.run(4.f); check(std::abs(g.trigs - 56) < 4, string::f("SHAKE at the top turns them %.1f times a second", g.trigs / 4.)); }
	{ Rig g; g.connect(H::VOCT_INPUT, 1); g.connect(H::GATE_INPUT, 1); g.connect(H::TURN_INPUT, 1); g.knob(H::NOISE_PARAM, 0); g.run(.3f); int bad = 0; for (int i = 0; i < 40; i++) { g.set(H::VOCT_INPUT, (i * 5 % 12) / 12.f); g.set(H::GATE_INPUT, 10); if (i & 1) g.run(1 / SR); g.set(H::TURN_INPUT, 10); float hi = 0; for (int q = 0; q < 25; q++) { g.run(.004f); hi = std::max(hi, g.rms()); bad += hi > .1f && g.rms() < .33f * hi; } g.set(H::GATE_INPUT, 0); g.set(H::TURN_INPUT, 0); g.run(.1f); } check(bad == 0, "TURN patched to the same clock as the notes breaks none of them"); }
	{ Rig g; g.chord({0}); g.m.setSigns(true); g.connect(H::PRESSURE_INPUT, 1); g.run(.5f); g.run(.2f); bool a = g.rms() < .01f; g.knob(H::PRESSURE_PARAM, 1); g.set(H::PRESSURE_INPUT, 3); g.run(.5f); a &= g.m.eng.dir == 1; g.set(H::PRESSURE_INPUT, -3); g.run(.5f); a &= g.m.eng.dir == -1; g.run(.2f); check(a && g.rms() > .3f, "with the menu's other choice the sign at PRESSURE is the direction, and 0 V is silent"); float low = 9; for (int i = 0; i < 100; i++) { g.run(.3f); low = std::min(low, g.rms()); } check(low > .2f, "and a voltage that stays goes on sounding"); }
	{ Rig g; g.chord({0}); g.run(.5f); g.m.dragTo = g.m.eng.open; g.m.dragging = true; g.run(1.f); g.run(.2f); bool a = g.rms() < .005f; g.m.dragTo = 1; g.run(.05f); g.run(.1f); float v = g.rms(); g.m.dragging = false; g.run(.5f); check(a && v > .2f, string::f("moved by hand they sound (%.2f V rms), and are silent when it stops", v)); }
	{ Rig g; g.chord({0}); g.run(1.f); g.run(.2f); float full = g.rms(), t = 0; g.connect(H::GATE_INPUT, 1); while (t < 3 && g.rms() > .01f * full) { g.run(.01f); t += .01f; } check(t > .2f && t < .5f, string::f("a key let go falls 40 dB in %.2f s", t)); }

	printf("\nthe drawing\n");
	{	typedef SqueezeboxDisplay D; typedef sfs::V3 V3; const float PI = (float)M_PI;
		for (int kind = 0; kind < 3; kind++) {
			Rig g(kind); g.chord({0, 4, 7}); g.run(.3f); D d; d.module = &g.m; d.box.size = mm2px(Vec(SQ_WIDE, SQ_RULE)); for (int i = 0; i < 30; i++) d.move(&g.m, .4f);
			int views = 0, wrong = 0, points = 0, out = 0, covered = 0; float lo = 1e9f, hi = -1e9f;
			for (int yi = 0; yi < 36; yi++) for (float el = .14f; el < 1.36f; el += .15f) for (float b : {0.f, .5f, 1.f}) {
				g.m.view.yaw = -PI + 2.f * PI * yi / 36.f + .01f; g.m.view.el = el; g.m.eng.open = b; sfs::SolidPainter::log().clear(); d.body(nullptr, nullptr); views++; sfs::Eye e = D::eyeFor(&g.m); wrong += wrongOrder(e, points);
				std::vector<Vec> q;
				for (float x : {-1.f, 1.f}) for (const Vec& c : D::section(kind)) for (float u : {0.f, SQ_SHAPE[kind].box}) q.push_back(e.p(D::frame(kind, x, b).to(V3(u, c.x, c.y))));
				if (kind == 0) for (int k : {17, 57}) { V3 c[8]; D::keyOf(k, 0, c); for (V3& v : c) q.push_back(e.p(D::frame(0, -1, b).to(v))); }
				for (Vec p : q) { p = p.div(mm2px(1.f)); lo = std::min(lo, p.y); hi = std::max(hi, p.y); out += p.x < 2.f || p.x > SQ_WIDE - 2.f || p.y < 11.f || p.y > SQ_RULE - 1.f; covered += p.y < 18.f && (p.x > SQ_WIDE - 19.f || p.x < 20.f); }
			}
			check(wrong * 1000 < points, string::f("%s, %d views: the nearest face is the one seen, at all but %d of %d points", NAME[kind], views, wrong, points));
			check(out == 0 && covered == 0, string::f("and it stays between the title and the knobs, %.1f to %.1f mm, clear of the words", lo, hi));
			for (int s = 0; s < 2; s++) for (float& x : d.dip[s]) x = 0.f;
			int missed = 0, tried = 0;
			for (int s = 0; s < 2; s++) { float x = D::endOf(kind, s); bool piano = D::piano(kind, s); for (float yaw : {.35f, .8f, 1.3f}) for (float el : {.2f, .45f}) for (float b : {.1f, .6f}) {
				g.m.view.yaw = piano ? yaw - .8f : x * (yaw + .25f); g.m.view.el = el; g.m.eng.open = b; sfs::Eye e = D::eyeFor(&g.m); sfs::V3 p; squeezebox::Spec S = squeezebox::SPEC[kind]; SqFrame F = D::frame(kind, x, b);
				for (int k = 0; k < SQ_NK; k++) if (squeezebox::has(S, s, k)) { if (piano) { V3 c[8]; D::keyOf(k, 0, c); p = c[5] * .45f + c[7] * .45f + (c[4] + c[6]) * .05f; } else { Vec q = D::buttonAt(kind, s, k); p = V3(SQ_SHAPE[kind].box + D::buttonH(kind), q.x, q.y); } tried++; missed += d.keyAt(e, e.p(F.to(p))) != s * SQ_NK + k; } } }
			check(missed == 0, string::f("the mouse finds each key and button where it is drawn (%d missed of %d)", missed, tried));
			bool ok = true; for (float yaw : {-2.6f, -.4f, 0.f, .6f, 2.5f}) for (float b : {.1f, .6f, 1.f}) { g.m.view.yaw = yaw; g.m.view.el = .42f; g.m.eng.open = b; sfs::Eye e = D::eyeFor(&g.m); float z = std::cos(yaw) > 0 ? SQ_SHAPE[kind].hz : -SQ_SHAPE[kind].hz; ok &= d.onBellows(e, e.p(V3(0, 0, .9f * z))) && !d.onBellows(e, Vec(5, 5)); for (float x : {-1.f, 1.f}) ok &= !d.onBellows(e, e.p(D::frame(kind, x, b).to(V3(.6f * SQ_SHAPE[kind].box, 0, z)))); } check(ok, "the bellows can be reached, and not through an end");
			bool apart = true; for (int s = 0; s < 2; s++) if (!D::piano(kind, s)) for (int i = 0; i < SQ_NK; i++) for (int k = 0; k < i; k++) if (squeezebox::has(squeezebox::SPEC[kind], s, i) && squeezebox::has(squeezebox::SPEC[kind], s, k)) apart &= D::buttonAt(kind, s, i).minus(D::buttonAt(kind, s, k)).norm() > 2 * D::buttonR(kind); check(apart, "and no two buttons touch"); } }

	printf("\nsaving\n");
	{ Rig g; g.m.setSigns(true); g.m.view.yaw = 1.f; g.m.view.el = .5f; json_t* j = g.m.dataToJson(); Rig h; h.m.dataFromJson(j); json_decref(j); check(h.m.signs && std::fabs(h.m.view.yaw - 1.f) < 1e-4f && std::fabs(h.m.view.el - .5f) < 1e-4f, "the PRESSURE setting and the view come back from a saved patch"); { Module::ResetEvent e; h.m.H::onReset(e); } check(!h.m.signs && h.m.view.yaw == h.m.view.yaw0, "Initialize puts them back"); json_t* bad = json_pack("{s:s,s:s}", "signs", "x", "camYaw", "x"); h.m.dataFromJson(bad); json_decref(bad); check(!h.m.signs && std::isfinite(h.m.view.yaw), "a damaged patch changes nothing"); }

	printf("\nlevels and cost\n");
	for (int k = 0; k < 3; k++) { float v[2]; for (int q = 0; q < 2; q++) { Rig g(k); if (q) g.chord({0, 4, 7}); else g.chord({9}); g.run(1.f); g.run(6.f); v[q] = g.rms(); } check(v[0] > .5f && v[1] < 2.4f, string::f("%s: one note %.2f V rms, a triad %.2f (Loom in Auto is 1.55)", NAME[k], v[0], v[1])); }
	for (int k = 0; k < 3; k++) { Rig g(k); g.reg(k == 0 ? 5 : k == 1 ? 3 : 0); g.knob(H::PRESSURE_PARAM, 1); g.knob(H::ACCENT_PARAM, 1); g.knob(H::TONE_PARAM, 1); g.connect(H::VOCT_INPUT, 16); for (int c = 0; c < 16; c++) g.set(H::VOCT_INPUT, c / 12.f, c); g.run(4); check(g.finite && g.peak < 10.f, string::f("sixteen keys pushed as hard as it goes: %.2f V rms, peak %.2f", g.rms(), g.peak)); }
	{ Rig g; for (int i = 0; i < H::INPUTS_LEN; i++) g.connect(i, i >= H::LVOCT_INPUT && i <= H::VEL_INPUT ? 16 : 1); uint32_t s = 1; for (int i = 0; i < 2000; i++) { s = freereed::hash32(s + i); int in = s % H::INPUTS_LEN; g.set(in, ((s >> 8) & 1023) / 1023.f * 24.f - 12.f, (s >> 20) % std::max(1, g.m.inputs[in].getChannels())); if (i % 400 == 200) g.m.setSigns(!g.m.signs); g.run(.005f); } check(g.finite && g.peak < 10.f, "random voltages from -12 to 12 V on every input for 10 s: finite"); }
	for (float sr : {44100.f, 96000.f, 192000.f}) { Rig g(0, sr); g.chord({0, 4, 7}); g.run(1.f); g.run(4.f); check(g.finite && g.rms() > .5f && g.rms() < 2.4f, string::f("at %.0f Hz: %.2f V rms", sr, g.rms())); }
	{ double c[3]; for (int q = 0; q < 3; q++) { Rig g; if (q == 1) g.chord({0, 4, 7}); if (q == 2) { g.reg(5); g.connect(H::VOCT_INPUT, 16); for (int i = 0; i < 16; i++) g.set(H::VOCT_INPUT, i / 12.f, i); } g.run(1); auto t = std::chrono::steady_clock::now(); g.run(10); c[q] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() * 10; } check(c[2] < 6, string::f("cost: %.2f%% of a core idle, %.2f%% for a triad in Musette, %.2f%% for 16 keys in Master", c[0], c[1], c[2])); }
	{ bool bent = false; float quiet = 1, top = 0; double lv[3]; for (int k = 0; k < 3; k++) for (int n : {1, 4, 8}) { int j = 0; for (float p : {.45f, .75f, 1.f}) { Rig g(k); g.reg(k == 0 ? 4 : k == 1 ? 2 : 1); g.knob(H::PRESSURE_PARAM, p); g.connect(H::VOCT_INPUT, n); g.connect(H::GATE_INPUT, 1); double e = 0; for (int st = 0; st < 6; st++) { for (int c = 0; c < n; c++) g.set(H::VOCT_INPUT, (c * 4 - (c & 1 ? 20 : 0) + st * 5 % 12) / 12.f, c); g.set(H::GATE_INPUT, 10); g.run(.15f); e += g.rms() * g.rms(); top = std::max(top, g.peak); bent |= g.peak > 7.5f; if (p < .5f && n < 8) quiet = std::min(quiet, g.m.limiter.g); g.set(H::GATE_INPUT, 0); g.run(.08f); } lv[j++] = std::sqrt(e / 6); } bent |= !(lv[2] > lv[1] && lv[1] > lv[0]); }
	  check(!bent && quiet > .999f, string::f("one to eight notes at any PRESSURE stay under the bend (%.2f V), get louder all the way, and the limiter does nothing at 45%%", top)); }
	printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails);
	return fails != 0;
}
