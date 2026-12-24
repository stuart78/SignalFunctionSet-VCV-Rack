// Drives the REAL Shiver -- src/shiver.cpp compiled as-is against libRack --
// and checks what the panel promises: gates to rods, the arrangement round the rim,
// AROUND, HEIGHT, the water and its CV outs, tilt, the drawing under the mouse,
// saving, levels, cost. The engine is measured by tools/shiver-proto.cpp.
//
//   clang++ -std=c++11 -O2 -DARCH_MAC -isystem ../Rack-SDK/include -isystem ../Rack-SDK/dep/include \
//     tools/shiver-harness.cpp -o /tmp/oh -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack
// Add -DSANITIZED with -fsanitize, whose own cost is not the module's.
//   DYLD_LIBRARY_PATH="/Applications/VCV Rack 2 Pro.app/Contents/Resources" /tmp/oh
#include "../src/plugin.hpp"
#include "../src/panel-style.hpp"
#include "../src/preview.hpp"
#include "../src/shiver.cpp"
#include <chrono>
#include <cstdio>
#include <memory>
#include <set>
rack::plugin::Plugin* pluginInstance = nullptr;
typedef Shiver H;
static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const std::string& what) { printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) fails++; }
struct Rig {
	std::unique_ptr<H> mp; H& m; Module::ProcessArgs a; int64_t frame = 0; float peak = 0.f; double sl = 0, sr2 = 0; int64_t n = 0; bool finite = true; std::vector<float> l, r;
	Rig(float sr = SR) : mp(new H), m(*mp) { a.sampleRate = sr; a.sampleTime = 1.f / sr; Module::SampleRateChangeEvent e; e.sampleRate = sr; e.sampleTime = 1.f / sr; m.onSampleRateChange(e); for (int i = 0; i < H::OUTPUTS_LEN; i++) sfs::previewConnect(m.outputs[i], 1); knob(H::SWAY_PARAM, 0); run(.01f); }
	void connect(int in, int ch, float v = 0.f) { sfs::previewConnect(m.inputs[in], ch); for (int c = 0; c < ch; c++) m.inputs[in].setVoltage(v, c); }
	void set(int in, float v, int c = 0) { m.inputs[in].setVoltage(v, c); }
	void knob(int p, float v) { m.params[p].setValue(v); }
	void run(float s, bool keep = false) {
		peak = 0; sl = sr2 = 0; n = 0; l.clear(); r.clear();
		for (int i = 0, k = (int)(s * a.sampleRate); i < k; i++) { a.frame = frame++; m.process(a); float x = m.outputs[H::LEFT_OUTPUT].getVoltage(), y = m.outputs[H::RIGHT_OUTPUT].getVoltage(); finite &= std::isfinite(x) && std::isfinite(y); peak = std::max(peak, std::max(std::fabs(x), std::fabs(y))); sl += x * x; sr2 += y * y; n++; if (keep) { l.push_back(x); r.push_back(y); } }
	}
	float left() { return (float)std::sqrt(sl / std::max<int64_t>(1, n)); }
	float right() { return (float)std::sqrt(sr2 / std::max<int64_t>(1, n)); }
	float rms() { return (float)std::sqrt((sl + sr2) / 2 / std::max<int64_t>(1, n)); }
	std::vector<uint32_t> count() { std::vector<uint32_t> v; for (auto& h : m.hits) v.push_back(h.load()); return v; }
	std::set<int> struck(const std::vector<uint32_t>& was) { std::set<int> s; for (int i = 0; i < OH_NR; i++) if (m.hits[i].load() != was[i]) s.insert(i); return s; }
	std::set<int> bowed() { std::set<int> s; for (int i = 0; i < OH_NR; i++) if (m.eng.C.bow[i] > 0.f) s.insert(i); return s; }
	std::set<int> trig(int c = 0) { auto w = count(); set(H::STRIKE_INPUT, 10, c); run(.001f); set(H::STRIKE_INPUT, 0, c); run(.001f); return struck(w); }
	float note(int i) { return 12.f * std::log2(m.eng.hz[i] / 261.6256f); }
};
static uint32_t rs = 7; static float rnd() { rs = rs * 1664525u + 1013904223u; return (rs >> 8) / 16777216.f; }

int main() {
	system::init();
	contextSet(new Context); APP->engine = new engine::Engine;
	printf("Shiver harness\n\nplaying\n");
	{ Rig g; g.run(3.f); check(g.rms() < 1e-3f, string::f("a new one is silent, %.2f mV", 1000 * g.rms())); }
	{ Rig g; g.connect(H::STRIKE_INPUT, 1); g.run(.01f); auto s = g.trig(); bool front = s.size() == 1 && g.m.eng.place[*s.begin()] == 0; g.run(.5f); check(front && g.rms() > .1f, string::f("a trigger and nothing else strikes the rod at the front, %.2f V rms", g.rms())); }
	{ Rig g; g.connect(H::STRIKE_INPUT, 1); g.connect(H::VOCT_INPUT, 1); g.run(.01f); bool ok = true; for (int i = 0; i < g.m.eng.n; i++) { g.set(H::VOCT_INPUT, g.note(i) / 12.f); auto s = g.trig(); ok &= s == std::set<int>({i}); } check(ok, "V/OCT at a rod's note strikes that rod, for all 24");
	  ok = true; for (int q = -60; q <= 90; q++) { g.set(H::VOCT_INPUT, q / 12.f); auto s = g.trig(); ok &= s.size() == 1; } check(ok, "and any other pitch finds one, five octaves down to seven up"); }
	{ Rig g; g.knob(H::TUNING_PARAM, 1); g.knob(H::SCALE_PARAM, 1); g.knob(H::ROOT_PARAM, 2); g.run(.01f); std::set<int> pc; for (int i = 0; i < 24; i++) pc.insert(((int)std::lround(g.note(i)) % 12 + 12) % 12); check(pc == std::set<int>({2, 4, 6, 7, 9, 11, 1}), "tuned to D major the rods have those seven notes and no others"); }
	{ Rig g; g.connect(H::STRIKE_INPUT, 1); g.connect(H::AROUND_INPUT, 1); bool ok = true; for (int o = 0; o < 5; o++) { g.knob(H::ORDER_PARAM, o); g.run(.01f); std::set<int> seen; for (int i = 0; i < 24; i++) { g.set(H::AROUND_INPUT, 10.f * i / 24); auto s = g.trig(); ok &= s.size() == 1 && g.m.eng.place[*s.begin()] == i; if (s.size()) seen.insert(*s.begin()); } ok &= seen.size() == 24; } check(ok, "AROUND from 0 to 10 V strikes every rod in turn, in the order of each arrangement"); }
	{ Rig g; for (int in : {H::STRIKE_INPUT, H::VOCT_INPUT, H::BOWGATE_INPUT}) g.connect(in, 4); g.run(.01f); for (int c = 0; c < 4; c++) g.set(H::VOCT_INPUT, g.note(3 + 5 * c) / 12.f, c); auto s = g.trig(2); bool ok = s == std::set<int>({13}); g.set(H::BOWGATE_INPUT, 10, 0); g.set(H::BOWGATE_INPUT, 10, 3); g.run(.01f); ok &= g.bowed() == std::set<int>({3, 18}); check(ok, "each channel's gate plays its own rod"); sfs::previewConnect(g.m.inputs[H::STRIKE_INPUT], 1); sfs::previewConnect(g.m.inputs[H::BOWGATE_INPUT], 1); g.set(H::STRIKE_INPUT, 0); g.set(H::BOWGATE_INPUT, 10); g.run(.01f); s = g.trig(); check(s.size() == 4 && g.bowed().size() == 4, "and one gate plays every note on the cable"); }
	{ Rig g; g.connect(H::STRIKE_INPUT, 1); g.connect(H::VEL_INPUT, 1); float v[3]; int j = 0; for (float x : {2.f, 5.f, 10.f}) { g.set(H::VEL_INPUT, x); g.trig(); g.run(.5f); v[j++] = g.peak; g.m.eng.reset(); } g.set(H::VEL_INPUT, 0); auto s = g.trig(); check(v[1] > 1.5f * v[0] && v[2] > 1.4f * v[1] && s.empty(), string::f("VEL is how hard: %.2f, %.2f and %.2f V, and 0 V is nothing", v[0], v[1], v[2])); }
	{ Rig g; g.connect(H::STRIKE_INPUT, 1); g.run(.01f); int hit = 0; for (int i = 0; i < 40; i++) hit += g.trig().size() == 1; check(hit == 40, "no 1 ms trigger is missed"); }
	{ Rig g; g.connect(H::BOWGATE_INPUT, 1, 10); g.connect(H::VOCT_INPUT, 1); g.connect(H::HEIGHT_INPUT, 1); g.run(.01f); g.set(H::VOCT_INPUT, g.note(9) / 12); std::string got; bool ok = true; int want[3] = {0, 1, 4}; int j = 0; for (float h : {4.5f, 0.f, -3.5f}) { g.m.eng.reset(); g.set(H::HEIGHT_INPUT, h); g.run(3.f); int best = 0; float m = 0; for (int k = 0; k < shiver::NM; k++) { float e = g.m.eng.p[k][9] * g.m.eng.p[k][9] + g.m.eng.K[k][9] * g.m.eng.q[k][9] * g.m.eng.q[k][9]; if (e > m) { m = e; best = k; } } got += string::f(" %d", best + 1); ok &= std::abs(best - want[j++]) <= (h < 0 ? 1 : 0); } check(ok, "HEIGHT chooses the partial a bow sounds, top to bottom:" + got); }
	{ Rig g; g.connect(H::TAP_INPUT, 1); g.connect(H::RUB_INPUT, 1); g.run(.01f); g.set(H::TAP_INPUT, 10); g.run(.5f); float t = g.rms(); g.set(H::TAP_INPUT, 0); g.run(8.f); g.set(H::RUB_INPUT, 10); g.run(1.f); g.run(2.f); float r = g.rms(); g.set(H::RUB_INPUT, 0); g.run(6.f); g.run(.2f); check(t > .1f && r > .1f && g.rms() < .1f * r, string::f("TAP and RUB sound the floor (%.2f and %.2f V), and it stops", t, r)); }

	printf("\nthe water\n");
	{ Rig g; g.connect(H::TILTX_INPUT, 1, 2.5f); g.run(.6f); float top = 0; for (int i = 0; i < 100; i++) { g.run(.05f); top = std::max(top, g.m.outputs[H::WATERX_OUTPUT].getVoltage()); } g.run(30.f); float x = g.m.outputs[H::WATERX_OUTPUT].getVoltage(), y = g.m.outputs[H::WATERY_OUTPUT].getVoltage(); check(top > 1.2f * x && x > 2.f && x < 2.7f && std::fabs(y) < .05f, string::f("tilted half way right, WATER X swings to %.2f V and settles at %.2f, and Y stays at %.2f", top, x, y)); g.connect(H::TILTY_INPUT, 1, -5.f); g.set(H::TILTX_INPUT, 0); g.run(30.f); check(std::fabs(g.m.outputs[H::WATERX_OUTPUT].getVoltage()) < .1f && std::fabs(g.m.outputs[H::WATERY_OUTPUT].getVoltage() + 5) < .3f, "and all the way back, WATER Y is -5 V"); }
	{ float f[2]; for (int w = 0; w < 2; w++) { Rig g; g.knob(H::WATER_PARAM, w ? 1 : .3f); g.connect(H::TILTX_INPUT, 1, 3); int c = 0; float t0 = 0, t1 = 0; bool up = false; for (int i = 0; i < 3000; i++) { g.run(.005f); bool u = g.m.eng.sx > std::tan(OH_TILT * .6f); if (u && !up) { if (!c) t0 = i * .005f; t1 = i * .005f; c++; } up = u; if (c == 3) break; } f[w] = c > 1 ? (c - 1) / (t1 - t0) : 0; } check(f[1] > 1.4f * f[0] && f[0] > .2f && f[1] < 1.5f, string::f("deep water swings faster than shallow, %.2f against %.2f Hz", f[1], f[0])); }
	{ Rig g; g.knob(H::SWAY_PARAM, 1); float lo = 9, hi = -9; for (int i = 0; i < 400; i++) { g.run(.05f); float v = g.m.outputs[H::WATERX_OUTPUT].getVoltage(); lo = std::min(lo, v); hi = std::max(hi, v); } check(hi - lo > 1.5f, string::f("SWAY moves it by itself, %.1f to %.1f V", lo, hi)); }

	printf("\nthe drawing\n");
	{ Rig g; ShiverDisplay d; d.module = &g.m; d.box.size = Vec(mm2px(OH_WIDE), mm2px(OH_RULE)); int ok = 0, tot = 0; for (float yaw = -3; yaw < 3; yaw += .4f) for (float t : {0.f, .5f}) { g.m.view.yaw = yaw; g.knob(H::TILTX_PARAM, t); g.run(.01f); g.run(3.f); for (int i = 0; i < 24; i++) { const shiver::Engine& E = g.m.eng; Vec p = ShiverDisplay::eyeFor(&g.m).p(ShiverDisplay::frameOf(&g.m).to(ShiverDisplay::along(E, i, .97f))); float at; tot++; int r = d.rodAt(p, at); ok += r == i && std::fabs(at - .97f) < .04f; } } check(ok > .85f * tot, string::f("the mouse finds a rod by its tip from all round, %d of %d (the rest are behind another)", ok, tot));
	  bool in = true; Rect box(mm2px(Vec(OH_DX - 2, 10)), mm2px(Vec(OH_WIDE - OH_DX + 2, OH_WY - 11))); for (int size = 0; size < 3; size++) for (float yaw = -3; yaw < 3; yaw += .5f) for (float x : {-.35f, .35f}) { g.knob(H::SIZE_PARAM, size); g.m.view.yaw = yaw; g.knob(H::TILTX_PARAM, x); g.run(4.f); for (int i = 0; i < 24; i++) in &= box.contains(ShiverDisplay::eyeFor(&g.m).p(ShiverDisplay::frameOf(&g.m).to(ShiverDisplay::along(g.m.eng, i, 1.f)))); } check(in, "all of it stays in its place on the panel, from every side and in every size"); }
	{ Rig g; auto w = g.count(); g.m.mouseAt = .6f; g.m.clicked = 1u << 7; g.run(.01f); bool ok = g.struck(w) == std::set<int>({7}); g.m.mouseBow = 7; g.run(.01f); ok &= g.bowed() == std::set<int>({7}); g.m.mouseBow = -1; g.run(.01f); ok &= g.bowed().empty(); g.m.taps++; g.run(.2f); check(ok && g.rms() > .05f, "the mouse strikes, bows and taps"); }

	{ Rig g; ShiverDisplay d; d.module = &g.m; d.box.size = Vec(mm2px(OH_WIDE), mm2px(OH_RULE)); g.knob(H::ORDER_PARAM, 3); g.run(.01f); const shiver::Engine& E = g.m.eng; auto at = [&](int k, float h) { return Vec(ShiverDisplay::stripX(E, k), mm2px(OH_SY + OH_SH) - h * ShiverDisplay::tall(E, E.rodAt[k])); };
	  bool ok = true; auto w = g.count(); d.held = d.STRIP; for (int k = 0; k < 24; k++) { d.pos = at(k, .6f); d.playStrip(); g.run(.01f); ok &= g.bowed() == std::set<int>({E.rodAt[k]}) && std::fabs(E.C.at[E.rodAt[k]] - .6f) < .01f; } ok &= g.struck(w).empty(); for (float x : {-50.f, mm2px(OH_DX), mm2px(OH_RX - 1), mm2px(OH_RX + OH_RW + 1), 9999.f}) { d.pos = Vec(x, at(0, .5f).y); d.playStrip(); g.run(.01f); ok &= g.bowed().empty(); } d.pos = at(0, .5f); d.playStrip(); g.run(.01f); ok &= g.bowed() == std::set<int>({E.rodAt[0]}); widget::Widget::DragEndEvent e; d.onDragEnd(e); g.run(.01f); check(ok && g.bowed().empty(), "along the strip the bow sounds each rod in the order round the rim, at the height of the mouse, strikes none, and is off them all past either end");
	  g.m.stripStrikes = true; w = g.count(); d.lastPlace = d.FRESH; d.pos = at(2, .5f); d.playStrip(); d.pos = at(9, .5f); d.playStrip(); d.pos = at(7, .5f); d.playStrip(); g.run(.01f); std::set<int> want; for (int k = 2; k < 10; k++) want.insert(E.rodAt[k]); check(g.struck(w) == want && g.bowed().empty(), "set to STRIKE, it strikes every rod the mouse passes, however fast"); w = g.count(); d.lastPlace = d.FRESH; d.pos = Vec(mm2px(OH_DX), at(0, .5f).y); d.playStrip(); g.run(.01f); bool none = g.struck(w).empty(); d.pos = at(3, .5f); d.playStrip(); g.run(.01f); int four = g.struck(w).size(); g.run(.01f); w = g.count(); d.pos = Vec(9999, 0); d.playStrip(); g.run(.01f); check(none && four == 4 && g.struck(w).size() == 20, "coming on from outside it strikes from the first rod, and going off, to the last"); }
	{ int slow = 0; float worst = 99; for (float press : {.1f, .35f, .8f}) for (int k = 1; k < 24; k += 5) { Rig g; g.knob(H::BOW_PARAM, press); g.connect(H::VOCT_INPUT, 1); g.connect(H::BOWGATE_INPUT, 1); g.run(.01f); g.set(H::VOCT_INPUT, g.note(k) / 12); auto w = g.count(); g.set(H::BOWGATE_INPUT, 10); g.run(.06f); g.run(.06f); float d = 20 * std::log10(g.rms() / .4f); worst = std::min(worst, d); slow += d < -20 || !g.struck(w).empty(); } check(!slow, string::f("V/OCT and a BOW gate alone are heard within 0.12 s at any pressure, at least %.0f dB of a strike", worst)); }

	{ bool ok = true; float top = 0, off = 0, rest = 0; for (float fps : {15.f, 60.f, 120.f}) for (int size = 0; size < 3; size++) { Rig g; ShiverDisplay d; g.knob(H::SIZE_PARAM, size); g.knob(H::WATER_PARAM, 1); g.connect(H::TILTX_INPUT, 1); g.connect(H::TAP_INPUT, 1); auto go = [&](float s) { for (int i = 0; i < (int)(s * fps); i++) { g.run(1 / fps); d.waves(g.m.eng, std::min(.05f, 1 / fps)); float m = 0; for (float x : d.wave) { ok &= std::isfinite(x); top = std::max(top, std::fabs(x)); m += x / d.NW; } off = std::max(off, std::fabs(m)); } }; for (int k = 0; k < 6; k++) { g.set(H::TILTX_INPUT, k % 2 ? 7.f : -7.f); g.set(H::TAP_INPUT, k % 2 ? 10.f : 0.f); go(.6f); } g.set(H::TILTX_INPUT, 0); go(22); for (float x : d.wave) rest = std::max(rest, std::fabs(x)); } check(ok && top > .03f && off < .02f && rest < .01f, string::f("waves on the water rise to %.2f, leave the average within %.3f, and die away to %.4f, at 15 to 120 frames a second", top, off, rest)); }

	printf("\nsaving, levels, cost\n");
	{ Rig g, h; g.m.seed = 99; g.m.view.yaw = 1.2f; sfs::rootCvSet(&g.m, H::ROOT_INPUT, g.m.rootCv, 1); json_t* j = g.m.dataToJson(); h.m.dataFromJson(j); json_decref(j); check(h.m.seed == 99 && std::fabs(h.m.view.yaw - 1.2f) < 1e-4f && h.m.rootCv == 1, "the scatter, the view and ROOT's range are saved"); }
	{ Rig g; for (int in : {H::STRIKE_INPUT, H::VOCT_INPUT, H::BOWGATE_INPUT}) g.connect(in, 8); g.run(.01f); for (int c = 0; c < 8; c++) { g.set(H::VOCT_INPUT, g.note(3 * c) / 12.f, c); g.set(H::BOWGATE_INPUT, 10, c); } g.run(3.f); for (int c = 0; c < 8; c++) g.set(H::STRIKE_INPUT, 10, c); g.run(1.f); check(g.peak < 8.6f && g.finite, string::f("eight bowed and struck at once peak at %.1f V", g.peak)); Rig q; q.connect(H::STRIKE_INPUT, 1); q.trig(); q.run(1.f); check(q.peak > 1.f && q.peak < 7.f, string::f("one strike peaks at %.1f V", q.peak)); Rig b; b.connect(H::BOWGATE_INPUT, 1, 10); b.run(2.f); b.run(1.f); printf("        one bow: %.2f V rms, peak %.1f, left %.2f right %.2f\n", b.rms(), b.peak, b.left(), b.right()); }
	for (float sr : {44100.f, 96000.f, 192000.f}) { Rig g(sr); float top = 0, some = 0; for (int in = 0; in < H::INPUTS_LEN; in++) g.connect(in, 4); for (int k = 0; k < 120; k++) { for (int in = 0; in < H::INPUTS_LEN; in++) if (rnd() < .3f) g.set(in, 24 * rnd() - 12, (int)(4 * rnd())); g.run(.04f); top = std::max(top, g.peak); some += g.rms() > .01f; } check(g.finite && top < 10.01f && some > 60, string::f("random volts on every jack at %.0f Hz: finite, at most %.1f V, sounding %.0f%% of the time", sr, top, some / 1.2f)); }
	{ float top = 0; int bad = 0; for (float sr : {11025.f, 12000.f, 22050.f, 24000.f, 44100.f, 768000.f}) for (int size = 0; size < 3; size++) for (float w : {0.f, 1.f}) { std::unique_ptr<shiver::Engine> e(new shiver::Engine); e->setSampleRate(sr); e->C.size = size; e->C.water = w; e->C.bend = 1; e->C.rods = 32; e->C.root = 11; e->C.ring = 1; float l, r; for (int i = 0; i < 64; i++) e->next(l, r); for (int k = 0; k < 8; k++) { e->strike(4 * k + 3, 1); e->tap(1); e->C.bow[4 * k] = 1; for (int i = 0; i < (int)(.03f * sr); i++) { e->next(l, r); float x = std::max(std::fabs(l), std::fabs(r)); if (!(x < 50)) bad++; else top = std::max(top, x); } } bad += e->resets; } check(!bad && top < 8, string::f("the engine itself, before the limiter, is stable at every rate from 11025 to 768000 Hz in every size (at most %.1f)", top)); }
	{ float v[3], b[3]; int j = 0; for (float sr : {44100.f, 96000.f, 192000.f}) { Rig g(sr); g.connect(H::STRIKE_INPUT, 1); g.connect(H::VOCT_INPUT, 1, .5f); g.trig(); g.run(1.f); v[j] = g.rms(); Rig q(sr); q.connect(H::BOWGATE_INPUT, 1, 10); q.connect(H::VOCT_INPUT, 1, .5f); q.run(2.f); q.run(1.f); b[j++] = q.rms(); } auto near = [](float* x) { return std::max(x[0], std::max(x[1], x[2])) < 1.35f * std::min(x[0], std::min(x[1], x[2])); }; check(near(v) && near(b), string::f("the same at 44.1, 96 and 192 kHz: struck %.2f %.2f %.2f V, bowed %.2f %.2f %.2f V", v[0], v[1], v[2], b[0], b[1], b[2])); }
	{ auto cost = [](Rig& g) { auto t = std::chrono::steady_clock::now(); g.run(4.f); return 25. * std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); }; Rig a, b; double idle = cost(a); b.connect(H::BOWGATE_INPUT, 8, 10); b.connect(H::VOCT_INPUT, 8); b.run(.01f); for (int c = 0; c < 8; c++) b.set(H::VOCT_INPUT, b.note(3 * c) / 12.f, c); double busy = cost(b);
#ifdef SANITIZED
		(void)idle; (void)busy;                   // a sanitizer's own cost is not the module's
#else
		check(idle < .5 && busy < 6, string::f("%.2f%% of a core at rest, %.1f%% with eight bows", idle, busy));
#endif
	}
	printf("\n%s\n", fails ? "FAILED" : "all passed");
	return fails;
}
