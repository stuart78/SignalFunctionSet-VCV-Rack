// The liquid and the cube of Churn, without Rack: are they stable, do the liquids differ,
// is momentum conserved, does the liquid come back to its level, what does it cost?
//   clang++ -std=c++11 -O3 -funsafe-math-optimizations tools/churn-proto.cpp -o /tmp/churn && /tmp/churn
#include "../src/churn-engine.hpp"
#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>
using namespace churn;
static int fails = 0;
static void check(bool ok, const std::string& s) { printf("  %s  %s\n", ok ? "ok  " : "FAIL", s.c_str()); if (!ok) fails++; }
template <class... A> static std::string F(const char* f, A... a) { char b[300]; snprintf(b, 300, f, a...); return b; }
static float height(const Engine& e) { float y = 0; for (auto& p : e.ps) y += p.x.y; return y / e.ps.size(); }
static bool sane(const Engine& e) { for (auto& p : e.ps) { if (!(p.v.len() < 12.f)) return false; for (int a = 0; a < 3; a++) if (!(p.x[a] >= 0 && p.x[a] <= 1)) return false; } return std::isfinite(e.energy) && std::isfinite(e.q.w); }
static void run(Engine& e, int n) { for (int i = 0; i < n; i++) e.step(); }
static const char* NAME[3] = {"water", "glycerine", "jelly"};

int main() {
	printf("the liquids\n");
	float quiet[3], swing[3], gentle[3], hard[3];
	std::vector<std::thread> th; std::string rest[3]; bool ok[3], level[3];
	for (int q = 0; q < 3; q++) th.emplace_back([&, q]() {
		Engine e; e.C.liquid = q; e.reset(); float y0 = height(e); run(e, 400); float still = e.energy, y1 = height(e);
		e.strike(); float top = 0; std::vector<float> en, v; for (int i = 0; i < 1500; i++) { e.step(); en.push_back(e.energy); top = std::max(top, e.energy); v.push_back(e.read(V(.35f, .3f, .7f)).v.x); }
		int last = 0; for (int i = 0; i < 1500; i++) if (en[i] > .01f * top) last = i; quiet[q] = last * DT;
		int cross = 0, c0 = 0, c1 = 0; float peak = 0; for (float x : v) peak = std::max(peak, std::fabs(x)); int s = 0; for (int i = 20; i < 1500; i++) { int n = v[i] > .04f * peak ? 1 : v[i] < -.04f * peak ? -1 : s; if (s && n != s) { if (!cross) c0 = i; c1 = i; cross++; } s = n; }
		swing[q] = cross > 1 ? 2 * (c1 - c0) * DT / (cross - 1) : 0;
		for (int h = 0; h < 2; h++) { e.reset(); e.C.shake = h ? .3f : .05f; run(e, 300); float m = 0; for (int i = 0; i < 1500; i++) { e.step(); m += e.read(V(.35f, .3f, .7f)).speed / 1500; } (h ? hard : gentle)[q] = m; }
		e.C.shake = 0; run(e, 2500); float y2 = height(e);
		ok[q] = still < 1e-5f && std::fabs(y1 / y0 - 1) < .03f; level[q] = std::fabs(y2 / y0 - 1) < .08f && e.energy < 1e-3f;
		rest[q] = F("at rest it stays still (energy %.7f), and after shaking it is level again (height %+.1f%%, energy %.6f)", still, 100 * (y2 / y0 - 1), e.energy);
	});
	for (auto& t : th) t.join();
	for (int q = 0; q < 3; q++) { check(ok[q] && level[q], std::string(NAME[q]) + ": " + rest[q]); printf("        a kick: quiet after %.1f, one swing %.1f long; mean speed shaken gently %.3f, hard %.3f\n", quiet[q], swing[q], gentle[q], hard[q]); }
	check(quiet[0] > 2.f * quiet[1] && hard[0] > 1.5f * hard[1] && swing[2] > 0 && swing[2] < .7f * swing[0], "water swings on, glycerine stops soon, jelly wobbles faster than either");

	printf("the cube\n");
	{ Engine e; e.C.friction = 0; e.C.inertia = 2; e.reset(); e.C.torque = V(0, 1, 0); run(e, 50); float w1 = e.w.y; e.C.torque = V(); run(e, 100); float w2 = e.w.y; e.C.inertia = 1; run(e, 100); float w3 = e.w.y; check(std::fabs(w1 - 1) < .05f && std::fabs(w2 - w1) < .01f && std::fabs(w3 / w2 - 2) < .02f, F("torque 1 on inertia 2 for 2 units turns it at %.2f, it coasts at %.2f, and at half the inertia it turns at %.2f", w1, w2, w3)); }
	{ Engine e; e.C.friction = 1; e.C.inertia = 1; e.reset(); e.C.torque = V(0, .5f, 0); run(e, 400); float w = e.w.y; e.C.torque = V(); int n = 0; while (e.w.y > w * .3679f && n < 1000) { e.step(); n++; } check(std::fabs(w - .5f) < .02f && std::fabs(n * DT - 1) < .1f, F("friction 1: torque 0.5 settles at %.2f, and let go it slows in %.2f", w, n * DT)); }
	{ Engine e; e.C.righting = 2; e.C.friction = 1.5f; e.reset(); e.C.torque = V(0, 0, 1); run(e, 800); float a = std::acos(-e.down().y) * 57.3f; e.C.torque = V(); run(e, 800); float b = std::acos(std::min(1.f, -e.down().y)) * 57.3f; check(std::fabs(a - 30) < 1 && b < 1, F("righting itself: half as much torque leans it %.1f degrees, and it comes back to %.1f", a, b)); }
	{ Engine e; e.reset(); e.C.torque = V(0, 0, 1.5f); e.C.friction = 1; run(e, 1500); check(e.energy > .01f && sane(e), F("turned over and over it tumbles the liquid, energy %.3f", e.energy)); }
	{ Engine e; e.reset(); e.C.hand = true; e.C.handTurn = V(0, 0, 1); for (int i = 0; i < 100; i++) e.step(); V d = e.down(); float a = std::atan2(-d.x, -d.y); check(std::fabs(std::fabs(a) - 1) < .05f && e.w.len() < .05f, F("a hand turns it as far as it is asked to, %.2f of 1", std::fabs(a))); }

	printf("anything at all\n");
	{ bool good = true; std::vector<std::thread> t; bool g[6]; float top[6] = {}; for (int s = 0; s < 6; s++) t.emplace_back([&, s]() { uint32_t r = 77 + s; auto rnd = [&]() { r = r * 1664525u + 1013904223u; return (r >> 8) / 16777216.f; }; Engine e; g[s] = true; for (int i = 0; i < 12000; i++) { if (rnd() < .03f) { e.C.liquid = 2 * rnd(); e.C.torque = V(6 * rnd() - 3, 6 * rnd() - 3, 6 * rnd() - 3); } if (rnd() < .01f) { e.C.fill = .05f + .85f * rnd(); e.C.inertia = .05f + 20 * rnd() * rnd(); e.C.friction = rnd() * 3; e.C.righting = 4 * rnd(); e.C.shake = .5f * rnd(); } if (rnd() < .02f) e.strike(); if (rnd() < .001f) e.reset(); e.step(); g[s] &= sane(e); top[s] = std::max(top[s], e.energy); } }); for (auto& x : t) x.join(); float m = 0; for (int s = 0; s < 6; s++) { good &= g[s]; m = std::max(m, top[s]); } check(good && m < 4, F("72000 steps of random liquid, level, torque, inertia and kicks: nothing leaves the cube, energy at most %.2f", m)); }
	{ bool good = true; for (float fill : {.05f, .9f}) for (int q = 0; q < 3; q++) { Engine e; e.C.fill = fill; e.C.liquid = q; e.reset(); e.C.fill = fill < .5f ? .9f : .05f; run(e, 400); good &= (int)e.ps.size() == e.want() && sane(e); } check(good, "it is poured in and drained to any level, in every liquid"); }

	printf("cost (steps a second: 250 for a 10 cm cube, 78 for 1 m, 25 for 10 m)\n");
	for (int q = 0; q < 3; q++) for (float fill : {.5f, .9f}) { Engine e; e.C.liquid = q; e.C.fill = fill; e.reset(); e.C.torque = V(.5f, .3f, 1); run(e, 100); std::vector<double> u; auto a = std::chrono::steady_clock::now(); int n = 0; double worst = 0; for (int i = 0; i < 300; i++) for (;;) { auto b = std::chrono::steady_clock::now(); bool end = e.work(); u.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - b).count()); n++; if (end) break; } double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - a).count() / 300; std::sort(u.begin(), u.end()); worst = u[u.size() * 99 / 100]; printf("        %-9s %.0f%% full: %3.0f us a step in %d pieces, the longest %.0f us = %.1f%% of a core at 10 cm, %.1f%% at 1 m\n", NAME[q], 100 * fill, us, n / 300, worst, us * 250 / 1e4, us * 78 / 1e4); }
	printf(fails ? "FAILED\n" : "all passed\n"); return fails;
}
