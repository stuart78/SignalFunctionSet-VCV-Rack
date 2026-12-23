// Measures src/harmonium-engine.hpp, free of Rack, and renders listening WAVs.
//   clang++ -std=c++11 -O2 tools/harmonium-proto.cpp -o /tmp/hproto && /tmp/hproto [renders/harmonium]
// The reeds themselves are measured by tools/shruti-proto.cpp.
#include "../src/harmonium-engine.hpp"
#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
using namespace harmonium;
static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const char* fmt, double a = 0, double b = 0, double c = 0, double d = 0) {
	printf(ok ? "  ok    " : "  FAIL  "); printf(fmt, a, b, c, d); printf("\n"); if (!ok) fails++;
}
typedef std::vector<float> Buf;
struct Run { Buf l, r, p; };
typedef std::function<void(Engine&, float)> Fn;
static Run run(Engine& e, float secs, Fn f = nullptr) {
	Run o; int n = (int)(secs * SR);
	for (int i = 0; i < n; i++) { if (f && (i & 15) == 0) f(e, i / SR); float l, r; e.next(l, r); o.l.push_back(l); o.r.push_back(r); o.p.push_back(e.p); }
	return o;
}
static double rms(const Buf& b, float t0, float t1) { double s = 0; int a = (int)(t0 * SR), z = std::min((int)(t1 * SR), (int)b.size()); for (int i = a; i < z; i++) s += b[i] * b[i]; return std::sqrt(s / std::max(1, z - a)); }
static double db(double x) { return 20 * std::log10(std::max(1e-9, x)); }
static double tone(const Buf& b, float t0, float t1, double f) {
	int a = (int)(t0 * SR), n = (int)((t1 - t0) * SR); double re = 0, im = 0;
	for (int i = 0; i < n; i++) { double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / n), x = b[a + i] * w, q = 2 * M_PI * f * i / SR; re += x * std::cos(q); im += x * std::sin(q); }
	return 4 * std::sqrt(re * re + im * im) / n;
}
static double centsOff(const Buf& b, float t0, float t1, double f) {
	double best = 0, bc = 0;
	for (double c = -60; c <= 60; c += 1) { double v = tone(b, t0, t1, f * std::pow(2, c / 1200)); if (v > best) { best = v; bc = c; } }
	return bc;
}
static void wav(const std::string& path, const Run& o, float g) {
	FILE* f = fopen(path.c_str(), "wb"); if (!f) { printf("cannot write %s\n", path.c_str()); return; }
	uint32_t n = o.l.size() * 4, sr = (uint32_t)SR, br = sr * 4, x = 16, rs = 36 + n; uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
	fwrite("RIFF", 1, 4, f); fwrite(&rs, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&x, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f);
	fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f);
	for (size_t i = 0; i < o.l.size(); i++) for (int c = 0; c < 2; c++) { int16_t s = (int16_t)clampf((c ? o.r[i] : o.l[i]) * g * 32767.f, -32767.f, 32767.f); fwrite(&s, 2, 1, f); }
	fclose(f);
}
static Fn pump(Hand* h, float hz) { return [h, hz](Engine& en, float) { h->step(hz, 16 / SR, 1); en.C.push = h->push; en.C.intake = h->intake; }; }

int main(int argc, char** argv) {
	printf("the keys and the sets\n");
	{ // each set at its own octave, over the whole keyboard
		double worst = 0, quiet = 9, loud = 0;
		for (int s = 0; s < NS; s++) for (int k = 0; k < NK; k += (k == 36 ? 5 : 12)) {
			Engine e; e.C.steady = .6f; e.C.detune = 0; e.C.air = 0; for (int i = 0; i < NS; i++) e.C.stop[i] = i == s; e.C.key[k] = true;
			Run o = run(e, 2.f); double want = 130.8128 * std::pow(2, k / 12. + s - 1); worst = std::max(worst, std::fabs(centsOff(o.l, 1, 2, want))); double r = std::hypot(rms(o.l, 1, 2), rms(o.r, 1, 2)); quiet = std::min(quiet, r); loud = std::max(loud, r); }
		check(worst < 3, "bass, male and female sound the right pitch from the lowest key to the highest (%.0f cents at most)", worst);
		check(db(loud / quiet) < 14, "and lie within %.1f dB of each other", db(loud / quiet)); }
	{ bool ok = keyFor(0) == 12 && keyFor(-12) == 0 && keyFor(29) == 41 && keyFor(30) == 30 && keyFor(-13) == 11 && keyFor(60) == 36;
	  for (int s = -90; s < 90; s++) { int k = keyFor(s); ok &= k >= 0 && k < NK && (s + 12 - k) % 12 == 0; }
	  check(ok, "notes past either end of the keyboard move onto it by octaves"); }
	printf("\nhow fast a key speaks (to 90%%, ms)\n");
	{ double t[3]; int j = 0; for (int s = 0; s < 3; s++) { Engine e; e.C.steady = .8f; e.C.air = 0; for (int i = 0; i < NS; i++) e.C.stop[i] = i == s; run(e, .5f); e.C.key[12] = true; Run o = run(e, 1.f); double fin = rms(o.l, .7f, 1.f); t[j] = 0; for (int i = 0; i < 480; i++) if (rms(o.l, i * .002f, i * .002f + .015f) > .9 * fin) { t[j] = i * 2; break; } j++; }
	  check(t[0] > t[2] && t[0] < 260 && t[2] < 80, "middle C: bass %.0f, male %.0f, female %.0f", t[0], t[1], t[2]); }
	printf("\nthe air, at the settings it opens with (0.6 strokes a second)\n");
	{ const char* nm[5] = {"one key", "triad", "triad, 2 drones", "triad, coupler", "4 notes, all 3 sets, coupler, 5 drones"}; double lows[5];
	  for (int q = 0; q < 5; q++) { Engine e; Hand h; e.C.key[12] = true; if (q) e.C.key[16] = e.C.key[19] = true; if (q == 2) e.C.drone[0] = e.C.drone[2] = true; if (q >= 3) e.C.coupler = true; if (q == 4) { e.C.key[24] = true; e.C.stop[2] = 1; for (int d = 0; d < ND; d++) e.C.drone[d] = true; }
		Run o = run(e, 14.f, pump(&h, .6f)); float lo = 9, hi = 0; for (int i = (int)(6 * SR); i < (int)(14 * SR); i++) { lo = std::min(lo, o.p[i]); hi = std::max(hi, o.p[i]); } double a = 9, b = 0; for (float t = 6; t < 13.9; t += .05f) { double r = rms(o.l, t, t + .05f); a = std::min(a, r); b = std::max(b, r); }
		lows[q] = lo; printf("  %-40s %.2f to %.2f kPa, level swings %4.1f dB, %.1f dB\n", nm[q], lo, hi, db(b / std::max(a, 1e-5)), db(rms(o.l, 6, 14))); }
	  check(lows[1] > .35, "a chord never runs out of air between strokes (%.2f kPa at the least)", lows[1]); check(lows[3] > .3, "nor does one with the coupler drawn (%.2f)", lows[3]); check(lows[4] < lows[0] - .3, "and everything drawn at once nearly does (%.2f)", lows[4]); }
	printf("\ncoupler, drones, tremolo\n");
	{ Engine e; e.C.steady = .6f; e.C.key[24] = true; e.C.coupler = true; run(e, .3f); bool a = e.down[12] && e.down[24]; e.C.couple = 12; run(e, .1f); bool b = e.down[36] && !e.down[12]; e.C.key[24] = false; e.C.key[41] = true; run(e, .1f); check(a && b && e.down[41], "the coupler pulls down the key an octave below, or above, and nothing past the end"); }
	{ Engine e; e.C.steady = .6f; e.C.detune = 0; e.C.root = 2; e.C.drone[2] = true; Run o = run(e, 2.f); double c = centsOff(o.l, 1, 2, 220.); check(std::fabs(c) < 3, "with ROOT on D the third drone is A3 (%.0f cents)", c); }
	{ double d[2], q[2]; int j = 0; for (float p : {.4f, 1.f}) { Engine e; e.C.steady = p; e.C.air = 0; e.C.tremolo = 1; e.C.key[12] = true; Run o = run(e, 5.f); double a = 9, b = 0; for (float t = 2; t < 4.9; t += .02f) { double r = rms(o.l, t, t + .02f); a = std::min(a, r); b = std::max(b, r); } d[j] = db(b / a); float was = e.flap; int n = 0; run(e, 10.f, [&](Engine& en, float) { if (en.flap < was) n++; was = en.flap; }); q[j++] = n / 10.; } check(d[1] > 4 && q[1] > 1.3 * q[0], "tremolo fully up swings the level %.0f dB, and beats faster with more air: %.1f Hz, then %.1f", d[1], q[0], q[1]); }
	{ Engine a; a.C.steady = .8f; a.C.detune = 0; a.C.just = true; a.C.key[16] = true; a.C.stop[0] = 0; Run o = run(a, 2.f); double c = centsOff(o.l, 1, 2, 329.63), c2; a.C.root = 4; o = run(a, 2.f); c2 = centsOff(o.l, 1, 2, 329.63); check(std::fabs(c + 18.7) < 3 && std::fabs(c2 + 5) < 3, "just intonation lowers E by a third's 14 cents over C (%.0f) and not at all when E is the root (%.0f)", c, c2); }
	printf("\nsteps, level, cost\n");
	{ double pk0 = 0, d0 = 0; { Engine e; e.C.air = 0; e.C.steady = 1.5f; for (int s = 0; s < 3; s++) e.C.stop[s] = 1; for (int k = 20; k < 36; k++) e.C.key[k] = true; e.C.tone = 1; Run o = run(e, 3.f); for (size_t i = SR; i < o.l.size(); i++) { pk0 = std::max(pk0, (double)std::fabs(o.l[i])); d0 = std::max(d0, (double)std::fabs(o.l[i] - o.l[i - 1])); } }
	  Engine e; e.C.air = 0; uint32_t s = 3; bool fin = true; double pk = 0, d = 0;
	  Run o = run(e, 20.f, [&](Engine& en, float) { s = hash32(s + 1); auto v = [&]() { return ((s >> 14) & 255) / 255.f; }; if (s % 200 == 0) { int k = (s >> 10) % NK; en.C.key[k] = !en.C.key[k] && v() < .4f; } if (s % 1500 == 1) en.C.steady = 1.5f * v(); if (s % 1500 == 2) en.C.reservoir = v(); if (s % 900 == 3) en.C.stop[(s >> 24) % 3] = v(); if (s % 1500 == 4) en.C.push = v(); if (s % 3000 == 5) en.C.root = (s >> 12) % 12; if (s % 1500 == 6) en.C.drone[(s >> 12) % ND] = v() > .5f; if (s % 1500 == 7) en.C.coupler = v() > .5f; if (s % 1500 == 8) en.C.tremolo = v(); if (s % 1500 == 9) en.C.tone = v(); });
	  for (size_t i = 1; i < o.l.size(); i++) { fin &= std::isfinite(o.l[i]); pk = std::max(pk, (double)std::fabs(o.l[i])); d = std::max(d, (double)std::fabs(o.l[i] - o.l[i - 1])); }
	  check(fin && pk < 2 * pk0 && d < 1.25 * d0, "every control thrown about for 20 s: peak %.2f (16 keys blown hard %.2f), largest step %.3f (%.3f)", pk, pk0, d, d0); }
	{ double c[2]; for (int q = 0; q < 2; q++) { Engine e; e.C.steady = .8f; if (q) { for (int s = 0; s < 3; s++) e.C.stop[s] = 1; e.C.coupler = true; for (int d = 0; d < ND; d++) e.C.drone[d] = true; } for (int k = 0; k < (q ? 16 : 3); k++) e.C.key[14 + k] = true; auto t = std::chrono::steady_clock::now(); run(e, 10.f); c[q] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() * 10; } check(c[1] < 4, "cost: %.2f%% of a core for three keys and two sets, %.2f%% for 16 keys with everything drawn", c[0], c[1]); }

	if (argc > 1) {
		std::string dir = std::string(argv[1]) + "/"; double pk = 0; std::vector<std::pair<std::string, Run>> out;
		// a tune in D major, in half beats: key (from C3), length
		static const int TN2[][2] = {{14, 2}, {16, 1}, {18, 1}, {21, 3}, {18, 1}, {19, 2}, {18, 1}, {16, 1}, {14, 4}, {11, 1}, {14, 1}, {16, 2}, {18, 1}, {16, 1}, {14, 1}, {13, 1}, {14, 4}, {21, 2}, {23, 1}, {21, 1}, {26, 4}};
		auto tune = [](Engine& e, float t, float beat, int up) { for (int k = 0; k < NK; k++) e.C.key[k] = false; float x = .5f; for (auto& q : TN2) { float len = q[1] * beat; if (t >= x && t < x + len - .03f) e.C.key[std::min(NK - 1, q[0] + up)] = true; x += len; } };
		{ Engine e; Hand h; e.C.root = 2; e.C.drone[0] = e.C.drone[2] = true; auto f = pump(&h, .6f); out.push_back({"1-tune-over-two-drones", run(e, 13.f, [&](Engine& en, float t) { f(en, t); tune(en, t, .33f, 0); })}); }
		{ Engine e; Hand h; auto f = pump(&h, .6f); static const int CH[4][3] = {{12, 16, 19}, {9, 12, 16}, {5, 9, 12}, {7, 11, 14}}; out.push_back({"2-chords-bass-male", run(e, 14.f, [&](Engine& en, float t) { f(en, t); for (int k = 0; k < NK; k++) en.C.key[k] = false; int c = (int)(t / 1.6f) % 4; for (int i = 0; i < 3; i++) en.C.key[CH[c][i]] = std::fmod(t, 1.6f) < 1.52f; })}); }
		{ Engine e; Hand h; auto f = pump(&h, .5f); e.C.key[12] = e.C.key[19] = true; out.push_back({"3-stops-one-after-another", run(e, 18.f, [&](Engine& en, float t) { f(en, t); en.C.stop[0] = clampf((t - 5) / 2, 0, 1); en.C.stop[1] = 1; en.C.stop[2] = clampf((t - 10) / 2, 0, 1); })}); }
		{ Engine e; Hand h; e.C.coupler = true; e.C.root = 2; auto f = pump(&h, .8f); out.push_back({"4-tune-with-the-coupler", run(e, 11.f, [&](Engine& en, float t) { f(en, t); tune(en, t, .27f, 12); })}); }
		{ Engine e; Hand h; auto f = pump(&h, .6f); e.C.key[12] = e.C.key[16] = e.C.key[19] = true; out.push_back({"5-tremolo-coming-in", run(e, 12.f, [&](Engine& en, float t) { f(en, t); en.C.tremolo = clampf((t - 3) / 6, 0, 1); })}); }
		{ Engine e; e.C.stroke = 0; e.C.root = 2; e.C.drone[0] = true; out.push_back({"6-each-note-swelled-by-pressure", run(e, 24.f, [&](Engine& en, float t) { tune(en, t, .7f, 0); en.C.steady = .35f + .7f * std::pow(std::sin((float)M_PI * std::fmod(t - .5f + 2.8f, 1.4f) / 1.4f), 2.f); })}); }
		for (auto& q : out) for (float x : q.second.l) pk = std::max(pk, (double)std::fabs(x));
		printf("\nrenders peak %.2f\n", pk);
		for (auto& q : out) { wav(dir + q.first + ".wav", q.second, .8f / pk); printf("  %s  rms %.1f dB\n", q.first.c_str(), db(rms(q.second.l, 1, 10))); }
	}
	printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails); return fails != 0;
}
