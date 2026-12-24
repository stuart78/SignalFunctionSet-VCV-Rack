// Drives the REAL Churn -- src/churn.cpp compiled as-is against libRack -- and checks what
// the panel promises: the outputs' ranges, that time follows SIZE at any sample rate, KICK
// and RESET, torque and inertia, the grid, the mouse, saving, cost. The liquid itself is
// measured by tools/churn-proto.cpp.
//
//   clang++ -std=c++11 -O2 -DARCH_MAC -isystem ../Rack-SDK/include -isystem ../Rack-SDK/dep/include \
//     tools/churn-harness.cpp -o /tmp/ch -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack
// Add -DSANITIZED with -fsanitize, whose own cost is not the module's.
#include "../src/plugin.hpp"
#include "../src/panel-style.hpp"
#include "../src/preview.hpp"
#include "../src/churn.cpp"
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
rack::plugin::Plugin* pluginInstance = nullptr;
typedef Churn H;
static int fails = 0;
static void check(bool ok, const std::string& what) { printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) fails++; }
struct Rig {
	std::unique_ptr<H> mp; H& m; Module::ProcessArgs a; int64_t frame = 0;
	float lo[H::OUTPUTS_LEN], hi[H::OUTPUTS_LEN], mean[H::OUTPUTS_LEN], jump = 0; bool finite = true;
	Rig(float sr = 6000.f) : mp(new H), m(*mp) { a.sampleRate = sr; a.sampleTime = 1.f / sr; for (int i = 0; i < H::OUTPUTS_LEN; i++) sfs::previewConnect(m.outputs[i], 1); }
	void connect(int in, float v = 0.f) { sfs::previewConnect(m.inputs[in], 1); m.inputs[in].setVoltage(v); }
	void set(int in, float v) { m.inputs[in].setVoltage(v); }
	void knob(int p, float v) { m.params[p].setValue(v); }
	void run(float s) {
		int n = std::max(1, (int)std::lround(s * a.sampleRate)); float last[H::OUTPUTS_LEN]; jump = 0;
		for (int o = 0; o < H::OUTPUTS_LEN; o++) { lo[o] = 1e9f; hi[o] = -1e9f; mean[o] = 0; last[o] = m.outputs[o].getVoltage(); }
		for (int i = 0; i < n; i++) { a.frame = frame++; m.process(a); for (int o = 0; o < H::OUTPUTS_LEN; o++) { float v = m.outputs[o].getVoltage(); finite &= std::isfinite(v); lo[o] = std::min(lo[o], v); hi[o] = std::max(hi[o], v); mean[o] += v / n; if (o % CH_KINDS != 5) jump = std::max(jump, std::fabs(v - last[o])); last[o] = v; } }
	}
	float out(int probe, int kind) { return m.outputs[probe * CH_KINDS + kind].getVoltage(); }
	float lean() { return std::acos(clamp(-m.eng.down().y, -1.f, 1.f)) * 57.2958f; }
};

int main() {
	system::init();
	contextSet(new Context); APP->engine = new engine::Engine;
	printf("Churn harness\n\nthe outputs\n");
	{ Rig g; g.run(3); g.run(25); float least = 99; for (int p = 0; p < 4; p++) least = std::min(least, g.mean[p * CH_KINDS]); check(least > .5f && least < 7, string::f("a new one moves by itself: mean SPEED %.2f V at the stillest probe", least)); check(g.jump < .15f, string::f("nothing but WET steps: the largest change between samples at 6 kHz is %.3f V", g.jump)); }
	{ Rig g; g.knob(H::SHAKE_PARAM, 0); g.run(8); g.run(2); bool ok = true; for (int p = 0; p < 4; p++) ok &= g.hi[p * CH_KINDS] < .02f && std::fabs(g.out(p, 1) - 10 * (.5f - g.m.probe[p][1])) < .8f && g.out(p, 5) > 9; check(ok, string::f("with SHAKE off it is still, wet, and the pressure is the depth: A %.1f V, C %.1f V, D %.1f V", g.out(0, 1), g.out(2, 1), g.out(3, 1))); g.m.probe[1][1] = .8f; g.run(.5f); check(g.out(1, 5) == 0 && g.out(1, 1) < .1f, "a probe above the liquid is dry and reads no pressure"); }
	{ bool ok = true; std::vector<std::thread> t; bool k[4]; for (int s = 0; s < 4; s++) t.emplace_back([&, s]() { contextSet(new Context); Rig g(3000); uint32_t r = 5 + s; auto rnd = [&]() { r = r * 1664525u + 1013904223u; return (r >> 8) / 16777216.f; }; for (int i = 0; i < H::INPUTS_LEN; i++) g.connect(i); k[s] = true; for (int i = 0; i < 400; i++) { g.set((int)(rnd() * 13), rnd() < .05f ? (rnd() < .5f ? NAN : 1e9f) : 24 * rnd() - 12); g.run(.05f); for (int o = 0; o < H::OUTPUTS_LEN; o++) { int q = o % CH_KINDS; k[s] &= g.finite && g.lo[o] >= (q >= 2 && q < 5 ? -5 : 0) && g.hi[o] <= (q >= 2 && q < 5 ? 5 : 10); } k[s] &= (int)g.m.eng.ps.size() <= churn::MAXP; } }); for (auto& x : t) x.join(); for (bool x : k) ok &= x; check(ok, "with anything at every input, NaN and a billion volts too, every output stays in its range"); }
	{ Rig g; g.run(1); bool ok = true; for (int k = 0; k < CH_KINDS; k++) ok &= g.m.outputs[H::GRID_OUTPUT + k].getChannels() == 16; int wet = 0; for (int i = 0; i < 16; i++) wet += g.m.outputs[H::GRID_OUTPUT + 5].getVoltage(i) > 5; g.run(6); float a = 0; for (int i = 1; i < 16; i++) a = std::max(a, std::fabs(g.m.outputs[H::GRID_OUTPUT].getVoltage(i) - g.m.outputs[H::GRID_OUTPUT].getVoltage(0))); check(ok && wet == 16 && a > .1f, "GRID carries sixteen places, all in the liquid, and they differ"); }

	printf("\nits time\n");
	{ std::string s; bool ok = true; float first = 0; for (float sr : {11025.f, 44100.f, 96000.f, 768000.f}) { Rig g(sr); g.knob(H::SIZE_PARAM, .25f); uint32_t n = g.m.published; float sec = sr > 1e5f ? .5f : 2.f; g.run(sec); float rate = (g.m.published - n) / sec; if (!first) first = rate; ok &= std::fabs(rate / first - 1) < .03f; s += string::f(" %.0f", rate); } check(ok, "a second is as long at every sample rate, steps a second:" + s); }
	{ float p[2]; for (int z = 0; z < 2; z++) { Rig g(3000); g.knob(H::SHAKE_PARAM, 0); g.knob(H::SIZE_PARAM, z ? .5f : 0); g.connect(H::KICK_INPUT); g.run(.1f); g.set(H::KICK_INPUT, 10); float u = z ? 10.f : 1.f; g.run(.06f * u); int c = 0, side = 0; float t0 = 0, t1 = 0; for (int i = 0; i < 1400; i++) { g.run(.001f * u); float v = g.out(2, 2); int s = v > .15f ? 1 : v < -.15f ? -1 : side; if (side && s != side) { if (!c) t0 = i; t1 = i; c++; } side = s; } p[z] = 2 * (t1 - t0) / std::max(1, c - 1) * .001f * u; } check(std::fabs(p[1] / p[0] - 10) < 1.5f, string::f("a cube 100 times larger swings ten times slower: %.2f s and %.2f s", p[0], p[1])); }

	printf("\nkick and reset\n");
	{ int hit = 0; float least = 99; for (int i = 0; i < 12; i++) { Rig g(48000); g.knob(H::SHAKE_PARAM, 0); g.connect(H::KICK_INPUT); g.run(.02f + .0037f * i); g.set(H::KICK_INPUT, 10); g.run(.001f); g.set(H::KICK_INPUT, 0); g.run(.4f); hit += g.hi[0] > 1; least = std::min(least, g.hi[0]); } check(hit == 12, string::f("a 1 ms trigger always kicks it, SPEED at least %.1f V", least)); }
	{ Rig g; g.knob(H::SHAKE_PARAM, 0); g.run(.1f); g.knob(H::KICK_PARAM, 1); g.run(.05f); g.knob(H::KICK_PARAM, 0); g.run(.5f); bool kicked = g.hi[0] > 1; g.knob(H::TORQUEZ_PARAM, 1); g.knob(H::RIGHTING_PARAM, 0); g.run(1); float l = g.lean(); g.knob(H::TORQUEZ_PARAM, 0); g.knob(H::RESET_PARAM, 1); g.run(.05f); g.knob(H::RESET_PARAM, 0); g.run(.3f); check(kicked && l > 10 && g.lean() < .1f && g.hi[0] < .2f, string::f("the buttons do the same, and RESET puts it level and still from %.0f degrees", l)); }

	printf("\nturning\n");
	{ bool ok = true; std::string s; for (int a = 0; a < 3; a++) { Rig g; g.knob(H::SHAKE_PARAM, 0); g.connect(H::TORQUEX_INPUT + a, 5); g.run(1); churn::V w = g.m.eng.w; ok &= w[a] > .5f && std::fabs(w[(a + 1) % 3]) < .05f && std::fabs(w[(a + 2) % 3]) < .05f; g.set(H::TORQUEX_INPUT + a, 0); g.run(12); s += string::f(" %.0f", g.lean()); ok &= a == 1 || g.lean() < 3; } check(ok, "5 V at each TURN input turns it about that axis, and it rights itself after:" + s + " degrees off"); }
	{ Rig g; g.knob(H::SHAKE_PARAM, 0); g.knob(H::FRICTION_PARAM, 0); g.knob(H::RIGHTING_PARAM, 0); g.knob(H::INERTIA_PARAM, .5f); g.connect(H::INERTIA_INPUT); g.connect(H::TORQUEY_INPUT, 2); g.run(.2f); g.set(H::TORQUEY_INPUT, 0); g.run(1); float w = g.m.eng.w.y; g.run(6); float speed = g.out(0, 0); g.set(H::INERTIA_INPUT, -1.5f); g.run(.15f); g.run(1); float w2 = g.m.eng.w.y; check(w > .2f && w2 / w > 1.8f && w2 / w < 2.2f && g.hi[0] > speed + .5f, string::f("INERTIA to half by CV: it turns %.1f times faster, and SPEED goes from %.2f V to %.2f V", w2 / w, speed, g.hi[0])); }
	{ Rig g; g.knob(H::SHAKE_PARAM, 0); g.connect(H::TORQUEZ_INPUT); float most = 0, sum = 0; for (int i = 0; i < 2000; i++) { g.set(H::TORQUEZ_INPUT, 1.5f * std::sin(6.2832f * .5f * i * .01f)); g.run(.01f); most = std::max(most, g.lean()); sum += g.out(0, 0) / 2000; } check(most > 15 && most < 120 && sum > 1, string::f("a 0.5 Hz LFO of 1.5 V at TURN Z rocks it by %.0f degrees, mean SPEED %.1f V", most, sum)); }

	printf("\nthe drawing\n");
	{ Rig g; ChurnDisplay d; d.module = &g.m; d.box.size = mm2px(Vec(CH_DW, CH_DH)); g.knob(H::RIGHTING_PARAM, 0); g.knob(H::TORQUEX_PARAM, .5f); g.knob(H::TORQUEZ_PARAM, .3f); bool in = true, find = true, stay = true; for (int i = 0; i < 60; i++) { g.run(.1f); d.look(); for (int c = 0; c < 8; c++) { Vec p = d.at(churn::V(c & 1, c >> 1 & 1, c >> 2)); in &= p.x > 0 && p.y > 0 && p.x < d.box.size.x && p.y < d.box.size.y; }
			d.which = i % 4; d.pos = d.at(d.probe(d.which)); int f = d.find(d.pos); find &= f >= 0 && d.at(d.probe(f)).minus(d.pos).norm() < 2; d.held = d.PROBE; d.depth = (d.room(d.probe(d.which)) - d.eye.e).dot(d.eye.f); Vec to = d.pos.plus(Vec(6, -4)); d.drag(Vec(6, -4)); churn::V x = d.probe(d.which); bool edge = false; for (int a = 0; a < 3; a++) edge |= x[a] < .021f || x[a] > .979f; find &= edge || d.at(x).minus(to).norm() < .5f; for (int k = 0; k < 9; k++) d.drag(Vec(40, 30)); x = d.probe(d.which); for (int a = 0; a < 3; a++) stay &= x[a] >= .02f && x[a] <= .98f; g.m.placeProbes(); }
	  check(in, "however it is turned the cube is inside the drawing"); check(find && stay, "a probe is found under the mouse, goes where it is dragged, and cannot leave the cube"); }
	{ Rig g(12000); ChurnDisplay d; d.module = &g.m; d.box.size = mm2px(Vec(CH_DW, CH_DH)); g.knob(H::SHAKE_PARAM, 0); g.knob(H::RIGHTING_PARAM, 0); g.run(.1f); d.held = d.CUBE; g.m.hand = true; for (int i = 0; i < 30; i++) { d.drag(Vec(0, 3)); g.run(.016f); } float w = g.m.eng.w.len(), l = g.lean(); d.letGo(); g.run(.05f); float on = g.m.eng.w.len(); g.run(8); check(l > 10 && w > .3f && on > .7f * w && g.m.eng.w.len() < .1f * w && !g.m.hand, string::f("dragged by hand it leans %.0f degrees, let go it carries on at %.0f%% of its speed, and friction stops it", l, 100 * on / w)); }
	{ Rig g; ChurnDisplay d; d.module = &g.m; d.box.size = mm2px(Vec(CH_DW, CH_DH)); g.run(2); d.look(); auto a = std::chrono::steady_clock::now(); for (int i = 0; i < 50; i++) d.paths(); double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count() / 50; size_t n = 0; for (auto& x : d.lots) for (auto& y : x) n += y.size() / d.POINTS; check((int)n == g.m.eng.want() && ms < 40, string::f("a path for each of the %d particles, worked out in %.2f ms a frame", (int)n, ms)); }

	printf("\nsaving and cost\n");
	{ Rig a, b; a.m.probe[2][1] = .77f; a.m.view.yaw = 1.2f; json_t* j = a.m.dataToJson(); b.m.dataFromJson(j); json_decref(j); check(std::fabs(b.m.probe[2][1] - .77f) < 1e-5f && std::fabs(b.m.view.yaw - 1.2f) < 1e-5f, "the probes and the view are saved"); }
	{ for (int q = 0; q < 3; q++) for (float size : {0.f, .25f}) { Rig g(48000); for (int k = 0; k < CH_KINDS; k++) g.m.outputs[H::GRID_OUTPUT + k].channels = 1; g.knob(H::LIQUID_PARAM, q); g.knob(H::SIZE_PARAM, size); g.run(.3f); std::vector<double> bl; auto a = std::chrono::steady_clock::now(); for (int i = 0; i < 1500; i++) { auto b = std::chrono::steady_clock::now(); for (int s = 0; s < 64; s++) { g.a.frame = g.frame++; g.m.process(g.a); } bl.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - b).count()); } double all = std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count() / (1500 * 64 / 48000.); std::sort(bl.begin(), bl.end()); double busy = bl[1484] / (64 / 48000.);
		bool ok = all < .14 && busy < .3;
#ifdef SANITIZED
		ok = true;
#endif
		check(ok, string::f("%s, %s cube: %.1f%% of a core, and %.1f%% in its busiest blocks of 64", chLiquidName(q).c_str(), chSideName(size).c_str(), 100 * all, 100 * busy)); } }
	printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
	return fails;
}
