// Measures src/shruti-engine.hpp, free of Rack, and renders listening WAVs.
//   clang++ -std=c++11 -O2 tools/shruti-proto.cpp -o /tmp/shruti-proto && /tmp/shruti-proto [renders/shruti]
#include "../src/shruti-engine.hpp"
#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
using namespace shruti;
static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const char* fmt, double a = 0, double b = 0, double c = 0) {
	printf(ok ? "  ok    " : "  FAIL  "); printf(fmt, a, b, c); printf("\n"); if (!ok) fails++;
}
typedef std::vector<float> Buf;
struct Run { Buf l, r, p; };
static Run run(Engine& e, float secs, std::function<void(Engine&, float)> f = nullptr) {
	Run o; int n = (int)(secs * SR);
	for (int i = 0; i < n; i++) {
		if (f && (i & 15) == 0) f(e, i / SR);
		float l, r; e.next(l, r); o.l.push_back(l); o.r.push_back(r); o.p.push_back(e.p);
	}
	return o;
}
static double rms(const Buf& b, float t0, float t1) { double s = 0; int a = (int)(t0 * SR), z = std::min((int)(t1 * SR), (int)b.size()); for (int i = a; i < z; i++) s += b[i] * b[i]; return std::sqrt(s / std::max(1, z - a)); }
static double db(double x) { return 20 * std::log10(std::max(1e-9, x)); }
// level of one sine with a Hann window
static double tone(const Buf& b, float t0, float t1, double f) {
	int a = (int)(t0 * SR), n = (int)((t1 - t0) * SR); double re = 0, im = 0;
	for (int i = 0; i < n; i++) { double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / n), x = b[a + i] * w, q = 2 * M_PI * f * i / SR; re += x * std::cos(q); im += x * std::sin(q); }
	return 4 * std::sqrt(re * re + im * im) / n;
}
static double findPitch(const Buf& b, float t0, float t1, double near) {
	double best = 0, bf = near;
	for (double c = -60; c <= 60; c += 1) { double f = near * std::pow(2, c / 1200), v = tone(b, t0, t1, f); if (v > best) { best = v; bf = f; } }
	double c0 = 1200 * std::log2(bf / near);
	for (double c = c0 - 1; c <= c0 + 1; c += 0.1) { double f = near * std::pow(2, c / 1200), v = tone(b, t0, t1, f); if (v > best) { best = v; bf = f; } }
	return bf;
}
static void wav(const std::string& path, const Run& o, float g) {
	FILE* f = fopen(path.c_str(), "wb"); if (!f) { printf("cannot write %s\n", path.c_str()); return; }
	uint32_t n = o.l.size() * 4, sr = (uint32_t)SR, br = sr * 4, x = 16, rs = 36 + n; uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
	fwrite("RIFF", 1, 4, f); fwrite(&rs, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&x, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f);
	fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f);
	for (size_t i = 0; i < o.l.size(); i++) for (int c = 0; c < 2; c++) { int16_t s = (int16_t)clampf((c ? o.r[i] : o.l[i]) * g * 32767.f, -32767.f, 32767.f); fwrite(&s, 2, 1, f); }
	fclose(f);
}
int main(int argc, char** argv) {
	auto c0 = std::chrono::steady_clock::now(); tables();
	double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
	printf("tables %.1f ms\n", ms); check(ms < 14, "tables built in %.1f ms (thumbnail budget 20)", ms);

	printf("\nthe reed's own spectrum (dB, harmonics 1-20, before the box)\n");
	for (int l : {2, 4, 8, 12, 16}) { printf("  swing %.2f ", l / 16.f); double m = 0; for (int n = 0; n < 128; n++) m = std::max(m, (double)std::fabs(tables().harm[l][n])); for (int n = 0; n < 20; n++) printf("%6.1f", db(std::fabs(tables().harm[l][n]) / m)); printf("\n"); }

	printf("\none reed against steady pressure\n   kPa   level dB   cents   centroid Hz   10-90%% speech ms\n");
	double lv[12]; int k = 0; double cent2 = 0, cent10 = 0, cenLo = 0, cenHi = 0;
	for (float p : {0.10f, 0.15f, 0.25f, 0.4f, 0.6f, 0.8f, 1.0f, 1.2f, 1.5f}) {
		Engine e; e.C.steady = p; e.C.air = 0; e.C.detune = 0; e.C.open[0] = true; e.C.root = 9;   // A3 = 220
		Run o = run(e, 3.f); double r = rms(o.l, 2, 3); lv[k++] = db(r);
		double f = r > 1e-4 ? findPitch(o.l, 2, 3, 220) : 220, ct = 1200 * std::log2(f / 220), num = 0, den = 0;
		for (int n = 1; n < 60; n++) { double a = tone(o.l, 2.f, 2.5f, f * n); num += a * a * f * n; den += a * a; }
		double fin = r, t10 = 0, t90 = 0; for (int i = 0; i < 1000; i++) { double q = rms(o.l, i * .002f, i * .002f + .010f); if (!t10 && q > .1 * fin) t10 = i * 2; if (!t90 && q > .9 * fin) { t90 = i * 2; break; } }
		printf("  %.2f  %8.1f  %6.1f  %8.0f  %8.0f\n", p, db(r), ct, den > 0 ? num / den : 0, t90 - t10);
		if (p == 0.4f) { cent2 = ct; cenLo = num / den; } if (p == 1.0f) { cent10 = ct; cenHi = num / den; }
	}
	check(lv[0] < -70 && lv[2] > -40, "silent below the threshold, sounding above it (%.0f, %.0f dB)", lv[0], lv[2]);
	check(cent10 < cent2 - 8 && cent10 > cent2 - 25, "pitch falls as pressure rises (%.1f to %.1f cents)", cent2, cent10);
	check(cenHi >= cenLo, "brighter with pressure (centroid %.0f to %.0f Hz)", cenLo, cenHi);

	{ Engine e; e.C.steady = .8f; e.C.air = 0; e.C.detune = 0; e.C.open[0] = true; e.C.root = 9; Run o = run(e, 3.f); double f = findPitch(o.l, 2, 3, 220), m = 0; double q[24]; for (int n = 0; n < 24; n++) { q[n] = tone(o.l, 2, 3, f * (n + 1)); m = std::max(m, q[n]); } printf("\n  out of the box at 0.8 kPa, A3, harmonics 1-24:\n  "); for (int n = 0; n < 24; n++) printf("%6.1f", db(q[n] / m)); printf("\n"); }
	printf("\nthe air: pressure over the last three strokes at 0.35 Hz (kPa low / high, level swing dB)\n");
	double depth[3][3]; int ri = 0;
	for (float res : {0.f, 0.5f, 1.f}) { int vi = 0; for (int nv : {1, 3, 13}) {
		Engine e; Hand h; e.C.reservoir = res; for (int v = 0; v < nv; v++) e.C.open[nv == 3 ? (v == 0 ? 0 : v == 1 ? 7 : 12) : v] = true;
		Run o = run(e, 16.f, [&](Engine& en, float) { h.step(0.35f, 16 / SR, 0); en.C.push = h.push; en.C.intake = h.intake; });
		float lo = 9, hi = 0; for (int i = (int)(7 * SR); i < (int)(16 * SR); i++) { lo = std::min(lo, o.p[i]); hi = std::max(hi, o.p[i]); }
		double rl = 9, rh = 0; for (float t = 7; t < 15.9; t += .05f) { double q = rms(o.l, t, t + .05f); rl = std::min(rl, q); rh = std::max(rh, q); }
		depth[ri][vi++] = hi - lo; printf("  reservoir %.1f, %2d valves: %.2f / %.2f   %5.1f dB, peak level %.1f dB\n", res, nv, lo, hi, db(rh / std::max(1e-4, rl)), db(rh)); } ri++; }
	check(depth[1][2] > depth[1][0], "more open valves make the pressure swing wider (%.2f against %.2f kPa)", depth[1][2], depth[1][0]);
	check(depth[2][1] < 0.5 * depth[0][1], "a larger reservoir is steadier (%.2f against %.2f kPa)", depth[2][1], depth[0][1]);

	{ // reeds drop out one at a time as the air runs out
		Engine e; for (int v : {0, 7, 12}) e.C.open[v] = true;
		std::vector<float> stop(NV, 0.f);
		run(e, 12.f, [&](Engine& en, float t) { en.C.push = t < 2 ? 1 : 0; if (t > 2) for (int v : {0, 7, 12}) if (!stop[v] && en.level[v] < .02f) stop[v] = t; });
		float a = 99, b = 0; for (float s : stop) if (s > 0) { a = std::min(a, s); b = std::max(b, s); }
		check(a > 2 && b < 12 && b - a > .05f, "with nobody pumping three reeds stop between %.2f and %.2f s, one after another", a, b);
	}
	{ // folding
		bool ok = foldToValve(0, -12) == 12 && foldToValve(-12, -12) == 0 && foldToValve(7, -12) == 7 && foldToValve(12, -12) == 12
		       && foldToValve(-24, -12) == 0 && foldToValve(-17, -12) == 7 && foldToValve(24, 0) == 12 && foldToValve(3, 0) == 3;
		for (int s = -60; s <= 60; s++) { int v = foldToValve(s, -12); ok &= v >= 0 && v <= 12 && ((s + 12 - v) % 12 == 0); }
		check(ok, "every note from five octaves below to five above opens the valve of its own name");
	}
	{ // clicks: valves flapping and pressure stepping
		// the loudest and brightest the reeds get when nothing is changing: every register, blown hard
		double pk0 = 0, d0 = 0;
		for (int q = 0; q < 6; q++) { Engine e; e.C.air = 0; e.C.steady = 1.5f; e.C.bank = q % 3; e.C.perNote = 1 + q / 3; e.C.root = 11; for (int v = 0; v < NV; v++) e.C.open[v] = true;
			Run base = run(e, 3.f); for (size_t i = SR; i < base.l.size(); i++) { pk0 = std::max(pk0, (double)std::fabs(base.l[i])); d0 = std::max(d0, (double)std::fabs(base.l[i] - base.l[i - 1])); } }
		Engine e; e.C.air = 0; e.C.steady = .7f; for (int v = 0; v < NV; v++) e.C.open[v] = true; run(e, 3.f);
		uint32_t s = 7; double pk1 = 0, d1 = 0; bool fin = true;
		Run o = run(e, 20.f, [&](Engine& en, float t) { s = hash32(s + 1); if (s % 300 == 0) { int v = (s >> 10) % NV; en.C.open[v] = !en.C.open[v]; } if (s % 1500 == 1) en.C.steady = ((s >> 12) & 255) / 170.f; if (s % 1500 == 2) en.C.reservoir = ((s >> 12) & 255) / 255.f; if (s % 1500 == 3) en.C.bank = (s >> 12) % 3; if (s % 1500 == 4) en.C.push = ((s >> 12) & 255) / 200.f; if (s % 3000 == 5) en.C.root = (s >> 12) % 12; if (s % 3000 == 6) en.C.perNote = 1 + (s >> 12) % 2; });
		for (size_t i = 1; i < o.l.size(); i++) { fin &= std::isfinite(o.l[i]); pk1 = std::max(pk1, (double)std::fabs(o.l[i])); d1 = std::max(d1, (double)std::fabs(o.l[i] - o.l[i - 1])); }
		check(fin && pk1 < 3 * pk0, "every control thrown about for 20 s stays finite and bounded (peak %.2f, blown hard %.2f)", pk1, pk0);
		check(d1 < 1.25 * d0, "and makes no larger step from sample to sample than the reeds do blown hard (%.3f against %.3f)", d1, d0);
	}
	{ // aliasing: anything that is not a harmonic
		Engine e; e.C.air = 0; e.C.detune = 0; e.C.steady = .8f; e.C.tone = 1; e.C.bank = 1; e.C.open[12] = true; e.C.root = 11;
		Run o = run(e, 3.f); double f = findPitch(o.l, 2, 3, 987.77), h = 0, a = 0;
		for (int n = 1; n * f < 20000; n++) h = std::max(h, tone(o.l, 2, 3, f * n));
		for (int n = 1; n * f < 20000; n++) for (double q : {.3, .5, .7}) a = std::max(a, tone(o.l, 2, 3, f * (n + q)));
		check(db(a / h) < -70, "at the highest note (%.0f Hz) nothing between the harmonics is above %.0f dB", f, db(a / h));
	}
	{ Engine e; for (int v = 0; v < NV; v++) e.C.open[v] = true; e.C.bank = 2; e.C.perNote = 2; e.C.steady = .8f; auto t = std::chrono::steady_clock::now(); run(e, 10.f);
	  double c = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() * 10; Engine q; for (int v : {0, 7, 12}) q.C.open[v] = true; q.C.steady = .8f; t = std::chrono::steady_clock::now(); run(q, 10.f);
	  double c3 = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() * 10; check(c < 4, "cost: %.2f%% of a core with all 52 reeds, %.2f%% with three", c, c3); }

	if (argc > 1) {
		std::string d = std::string(argv[1]) + "/"; double pk = 0;
		auto pump = [](Hand* h, float hz) { return [h, hz](Engine& en, float) { h->step(hz, 16 / SR, 1); en.C.push = h->push; en.C.intake = h->intake; }; };
		std::vector<std::pair<std::string, Run>> out;
		for (int bank = 0; bank < 3; bank++) { Engine e; Hand h; e.C.bank = bank; for (int v : {0, 7, 12}) e.C.open[v] = true; const char* nm[3] = {"1-male-sa-pa-sa", "2-female-sa-pa-sa", "3-both-sa-pa-sa"}; out.push_back({nm[bank], run(e, 14.f, pump(&h, .35f))}); }
		{ Engine e; Hand h; auto pf = pump(&h, .4f); out.push_back({"4-valves-opening-one-at-a-time", run(e, 26.f, [&](Engine& en, float t) { pf(en, t); static const int od[7] = {0, 7, 12, 4, 9, 2, 11}; for (int i = 0; i < 7; i++) en.C.open[od[i]] = t > i * 3.f; })}); }
		{ Engine e; Hand h; for (int v : {0, 7, 12}) e.C.open[v] = true; auto pf = pump(&h, .4f); out.push_back({"5-reservoir-none-to-large", run(e, 24.f, [&](Engine& en, float t) { pf(en, t); en.C.reservoir = clampf(t / 22.f, 0, 1); })}); }
		{ Engine e; for (int v : {0, 7, 12}) e.C.open[v] = true; out.push_back({"6-steady-pressure-rising-then-falling", run(e, 16.f, [](Engine& en, float t) { en.C.steady = 1.2f * (t < 8 ? t / 8 : 2 - t / 8); })}); }
		{ Engine e; Hand h; e.C.perNote = 2; e.C.detune = 8; e.C.bank = 2; for (int v : {0, 7}) e.C.open[v] = true; e.C.just = true; out.push_back({"7-two-reeds-a-note-8-cents", run(e, 14.f, pump(&h, .35f))}); }
		{ Engine e; Hand h; e.C.bank = 1; e.C.reservoir = .8f; e.C.open[0] = true; auto pf = pump(&h, .5f); out.push_back({"8-tune-over-a-drone", run(e, 16.f, [&](Engine& en, float t) { pf(en, t); static const int tn[16] = {7, 9, 12, 9, 7, 5, 4, 2, 4, 5, 7, 4, 2, 11, 12, 12}; int s = (int)(t / .5f) % 16; for (int v = 1; v < NV; v++) en.C.open[v] = v == tn[s] && std::fmod(t, .5f) < .46f; })}); }
		// a pattern of taps: middle for the strong ones, edge for the rest
		static const float TV[16] = {1, 0, 0, .5f, 0, 0, .8f, 0, .6f, 0, .9f, 0, .4f, .5f, .7f, 0}, TW[16] = {0, 0, 0, .9f, 0, 0, .3f, 0, .9f, 0, .1f, 0, .9f, 1, .6f, 0};
		for (int k = 0; k < 3; k++) { Engine e; Hand h; for (int v : {0, 7, 12}) e.C.open[v] = k > 0; e.C.jolt = k == 0 ? 0 : 1; e.C.knock = k == 2 ? 0 : 1; e.C.reservoir = .7f; auto pf = pump(&h, .3f); int was = -1; static const char* nm[3] = {"9-taps-wood-only", "10-taps-with-the-drone", "11-taps-air-only"};
			out.push_back({nm[k], run(e, k ? 14.f : 6.f, [&](Engine& en, float t) { pf(en, t); int s = (int)((t - 2.f) / .15f); if (t > 2.f && s != was) { was = s; float v = TV[s % 16], w = TW[s % 16]; en.tap(v, .5f + .45f * w, .5f - .42f * w); } })}); }
		for (auto& q : out) for (float x : q.second.l) pk = std::max(pk, (double)std::fabs(x));
		printf("\nrenders peak %.2f\n", pk);
		for (auto& q : out) { wav(d + q.first + ".wav", q.second, .8f / pk); printf("  %s  rms %.1f dB\n", q.first.c_str(), db(rms(q.second.l, 2, 14))); }
	}
	printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails); return fails != 0;
}
