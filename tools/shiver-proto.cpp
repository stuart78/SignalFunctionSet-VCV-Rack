// Measures src/shiver-engine.hpp, free of Rack, and renders listening WAVs.
//   clang++ -std=c++11 -O3 -funsafe-math-optimizations tools/shiver-proto.cpp -o /tmp/ohproto
//   /tmp/ohproto                      the checks
//   /tmp/ohproto renders/shiver    the listening files
#include "../src/shiver-engine.hpp"
#include <algorithm>
#include <chrono>
#include <thread>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>
using namespace shiver;
static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const char* fmt, double a = 0, double b = 0, double c = 0, double d = 0) {
	printf(ok ? "  ok    " : "  FAIL  "); printf(fmt, a, b, c, d); printf("\n"); if (!ok) fails++;
}
typedef std::vector<float> Buf;
struct Run { Buf l, r; };
static void high(Engine& e, float x) { for (float& a : e.C.at) a = x; }
typedef std::function<void(Engine&, float)> Fn;
static Run run(Engine& e, float secs, Fn f = nullptr) {
	Run o; int n = (int)(secs * SR);
	for (int i = 0; i < n; i++) { if (f && (i & 31) == 0) f(e, i / SR); float l, r; e.next(l, r); o.l.push_back(l); o.r.push_back(r); }
	return o;
}
static double rms(const Buf& b, float t0, float t1) { double s = 0; int a = (int)(t0 * SR), z = std::min((int)(t1 * SR), (int)b.size()); for (int i = a; i < z; i++) s += b[i] * b[i]; return std::sqrt(s / std::max(1, z - a)); }
static double both(const Run& o, float a, float b) { return std::hypot(rms(o.l, a, b), rms(o.r, a, b)); }
static double peak(const Run& o) { double p = 0; for (size_t i = 0; i < o.l.size(); i++) p = std::max(p, (double)std::max(std::fabs(o.l[i]), std::fabs(o.r[i]))); return p; }
static double db(double x) { return 20 * std::log10(std::max(1e-9, x)); }
static double tone(const Buf& b, float t0, float t1, double f) {
	int a = (int)(t0 * SR), n = (int)((t1 - t0) * SR); double re = 0, im = 0;
	for (int i = 0; i < n; i++) { double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / n), x = b[a + i] * w, q = 2 * M_PI * f * i / SR; re += x * std::cos(q); im += x * std::sin(q); }
	return 4 * std::sqrt(re * re + im * im) / n;
}
// the strongest frequency between two, by a scan
static double strongest(const Buf& b, float t0, float t1, double lo, double hi) {
	double best = 0, bf = lo; for (double f = lo; f < hi; f *= std::pow(2, 1 / 240.)) { double v = tone(b, t0, t1, f); if (v > best) { best = v; bf = f; } } return bf;
}
static void wav(const std::string& path, const Run& o, float g) {
	FILE* f = fopen(path.c_str(), "wb"); if (!f) { printf("cannot write %s\n", path.c_str()); return; }
	uint32_t n = o.l.size() * 4, sr = (uint32_t)SR, br = sr * 4, x = 16, rs = 36 + n; uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
	fwrite("RIFF", 1, 4, f); fwrite(&rs, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&x, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f);
	fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f);
	for (size_t i = 0; i < o.l.size(); i++) for (int c = 0; c < 2; c++) { int16_t s = (int16_t)clampf((c ? o.r[i] : o.l[i]) * g * 32767.f, -32767.f, 32767.f); fwrite(&s, 2, 1, f); }
	fclose(f);
}
static void bowOnly(Engine& e, int rod, float v) { std::memset(e.C.bow, 0, sizeof e.C.bow); if (rod >= 0) e.C.bow[rod] = v; }
// the same measurement for each of n things, several at a time
static void each(int n, std::function<void(int)> f) { std::vector<std::thread> t; for (int w = 0; w < 6; w++) t.emplace_back([=]() { for (int i = w; i < n; i += 6) f(i); }); for (std::thread& x : t) x.join(); }
struct Made { std::unique_ptr<Engine> e; Made() : e(new Engine) { run(*e, .02f); } Engine& operator*() { return *e; } Engine* operator->() { return e.get(); } };

int main(int argc, char** argv) {
	if (argc < 2) {
	printf("rods\n");
	{ bool ok = true; for (int o = 0; o < NORDER; o++) for (int n = 8; n <= NR; n++) { int p[NR]; bool seen[NR] = {}; arrange(o, n, 5, p); for (int i = 0; i < n; i++) { ok &= p[i] >= 0 && p[i] < n && !seen[p[i]]; if (p[i] >= 0 && p[i] < NR) seen[p[i]] = true; } } check(ok, "every arrangement puts each rod in a place of its own, 8 to 32 rods"); }
	{ float maj[7] = {0, 2, 4, 5, 7, 9, 11}; for (int t = 0; t < NTUNING; t++) { float s[NR]; tune(t, 24, maj, 7, 12, s); printf("        %-10s", TUNING_NAME[t]); for (int i = 0; i < 24; i += 3) printf(" %.2f", s[i]); printf(" ... %.2f semitones\n", s[23]); } }
	printf("\nthe pan and the water\n");
	{ double f[3]; int j = 0; for (float w : {0.f, .45f, 1.f}) { Made e; e->C.water = w; run(*e, .1f); f[j++] = e->bHz[0]; printf("        water %.2f (%.1f mm): modes %.0f %.0f %.0f %.0f %.0f ... %.0f Hz, swings at %.2f Hz, air %.0f Hz\n", w, 1000 * e->level, e->bHz[0], e->bHz[1], e->bHz[3], e->bHz[5], e->bHz[14], e->bHz[31], e->slosh() / TAU, std::asin(std::sqrt(e->airK) / 2) / M_PI * SR); } check(f[0] > 1.2 * f[1] && f[1] > 1.2 * f[2], "more water, lower pan: %.0f, %.0f, %.0f Hz", f[0], f[1], f[2]); }
	{ Made e; run(*e, .5f); std::vector<double> a(e->bHz, e->bHz + NB); e->C.tiltX = .4f; double most = 0, over = 0; int cross = 0; bool up = false; run(*e, 6.f, [&](Engine& en, float) { for (int b = 0; b < NB; b++) most = std::max(most, std::fabs(1200 * std::log2(en.bHz[b] / a[b]))); over = std::max(over, (double)en.sx); bool u = en.sx > std::tan(.4f); if (u != up) { cross++; up = u; } }); double v = 0; for (int g = 0; g < Tables::GR * Tables::GT; g++) v += tables().area[g] * std::max(0.f, e->depth + SIZES[1].a * (e->sx * tables().gx[g] + e->sy * tables().gy[g]));
	  check(cross >= 3 && over > 1.2 * std::tan(.4), "tilted, the water goes past where it settles (%.2f against %.2f) and swings back", over, std::tan(.4)); check(most > 100, "and moves the pan's modes by up to %.0f cents", most); check(std::fabs(v / e->level - 1) < .02, "without any being lost (%.3f of it)", v / e->level); }
	printf("\nplaying\n");
	{ double x[24], c[24], lo = 1e9, hi = 0, off = 0; each(24, [&](int r) { Made e; e->strike(r, .8f); Run o = run(*e, 2.f); x[r] = both(o, 0, .5f); double f = e->hz[r]; Buf m = o.l; for (size_t i = 0; i < m.size(); i++) m[i] += .7f * o.r[i]; c[r] = 1200 * std::log2(strongest(m, .1f, .9f, f * .94, f * 1.06) / f); }); printf("        struck, dB (cents off):"); for (int r = 0; r < 24; r++) { printf(" %.0f(%+.0f)", db(x[r]), c[r]); lo = std::min(lo, x[r]); hi = std::max(hi, x[r]); off = std::max(off, std::fabs(c[r])); } printf("\n"); check(db(hi / lo) < 14, "struck, the rods are within %.1f dB", db(hi / lo)); check(off < 90, "and their notes within %.0f cents of their own", off); }
	{ static const float H[4] = {.95f, .5f, .3f, .15f}; int part[4][24]; double lev[4][24], slow[4][24];
	  each(96, [&](int j) { int h = j / 24, r = j % 24; Made e; high(*e, H[h]); bowOnly(*e, r, .7f); Run o = run(*e, 3.f); double full = both(o, 2, 3), m = 0; for (int k = 0; k < NM; k++) { double a = e->p[k][r] * e->p[k][r] + e->K[k][r] * e->q[k][r] * e->q[k][r]; if (a > m) { m = a; part[h][r] = k + 1; } } lev[h][r] = full; slow[h][r] = 3; for (float x = 0; x < 2.5; x += .02f) if (both(o, x, x + .05f) > .5 * full) { slow[h][r] = x; break; } });
	  for (int h = 0; h < 4; h++) { printf("        bow at %.2f, partial (dB):", H[h]); for (int r = 0; r < 24; r++) printf(" %d(%.0f)", part[h][r], db(lev[h][r])); printf("\n"); }
	  int ok = 0, tip = 0; double late = 0, lo = 1e9, hi = 0; for (int r = 0; r < 24; r++) { ok += part[1][r] == 2; tip += part[0][r] == 1; late = std::max(late, slow[1][r]); lo = std::min(lo, lev[1][r]); hi = std::max(hi, lev[1][r]); }
	  check(ok >= 22, "bowed at the middle, %.0f of 24 sound the second partial", ok); check(tip >= 22, "at the tip, %.0f the first", tip); check(late < .7, "they are half way up within %.2f s", late); check(db(hi / lo) < 26, "and within %.0f dB of each other", db(hi / lo)); }
	{ double a[3]; int j = 0; for (float v : {.2f, .5f, 1.f}) { Made e; bowOnly(*e, 9, v); a[j++] = both(run(*e, 3.f), 2, 3); } check(a[1] > 1.5 * a[0] && a[2] > 1.4 * a[1], "a faster bow is louder: %.1f, %.1f, %.1f dB", db(a[0]), db(a[1]), db(a[2])); }
	{ Made e; e->C.rub = .8f; Run o = run(*e, 4.f); printf("        rubbed floor: rms %.3f peak %.3f, strongest %.0f Hz\n", both(o, 1, 4), peak(o), strongest(o.l, 1, 4, 30, 2000)); Made g; g->tap(.8f); Run t = run(*g, 2.f); printf("        tap: rms %.3f peak %.3f, strongest %.0f Hz\n", both(t, 0, .5f), peak(t), strongest(t.l, 0, .5f, 30, 2000)); check(both(o, 1, 4) > .01 && peak(t) > .05, "the floor sounds rubbed and tapped"); }
	printf("\nthe bend\n");
	// a struck note's own pitch, followed while it is within 20 dB of its loudest, and how much its level is moved
	{ double wide[30], off[30]; each(30, [&](int j) { int r = 2 + 2 * (j % 10); Made e; e->C.bend = .5f * (j / 10); e->C.sway = 1; e->C.ring = .8f; run(*e, 3.f); e->strike(r, .8f); Buf m; for (int i = 0; i < 3 * SR; i++) { float l, x; e->next(l, x); m.push_back(e->p[1][r]); } double lo = 1e9, hi = 0, top = 0; std::vector<double> f, a; for (float t = .1f; t < 2.6f; t += .1f) { double q = strongest(m, t, t + .2f, e->hz[r] * .92, e->hz[r] * 1.08); f.push_back(q); a.push_back(tone(m, t, t + .2f, q)); top = std::max(top, a.back()); } off[j] = 0; for (size_t i = 0; i < f.size(); i++) if (a[i] > .1 * top) { lo = std::min(lo, f[i]); hi = std::max(hi, f[i]); off[j] = std::max(off[j], std::fabs(1200 * std::log2(f[i] / e->hz[r]))); } wide[j] = 1200 * std::log2(hi / lo); });
	  double av[3] = {}; for (int b = 0; b < 3; b++) { double most = 0, o = 0; for (int i = 0; i < 10; i++) { av[b] += wide[b * 10 + i] / 10; most = std::max(most, wide[b * 10 + i]); o = std::max(o, off[b * 10 + i]); } printf("        BEND %.1f: a struck rod's note moves over %3.0f cents on average, %3.0f at most, never more than %.0f off its own\n", .5 * b, av[b], most, o); } check(av[0] < 10 && av[1] > 2 * av[0] && av[2] > av[1], "BEND goes from a little to a lot"); }
	{ double m[3], top = 0; for (int b = 0; b < 3; b++) { double r[12]; each(12, [&](int j) { Made e; e->C.bend = .5f * b; e->strike(2 * j, .75f); Run o = run(*e, 1.f); r[j] = db(rms(o.l, 0, 1) + rms(o.r, 0, 1)) - 6; }); double s = 0, hi = -99; for (double x : r) { s += x / 12; hi = std::max(hi, x); } m[b] = s; top = std::max(top, hi - s); } check(std::fabs(m[0] - m[1]) < 4 && std::fabs(m[2] - m[1]) < 4 && top < 10, "and is not a volume control: %.1f, %.1f, %.1f dB, and no rod more than %.0f dB over the rest", m[0], m[1], m[2], top); }
	printf("\nsafety and cost\n");
	{ double worst = 0; bool ok = true; uint32_t s = 9; auto rnd = [&]() { s = s * 1664525u + 1013904223u; return (s >> 8) / 16777216.f; }; for (int size = 0; size < NSIZE; size++) { Made e; e->C.size = size; e->C.bend = 1; e->C.ring = 1; Run o = run(*e, 20.f, [&](Engine& en, float) { if (rnd() < .02f) { en.strike((int)(rnd() * en.n), 1); } if (rnd() < .01f) { bowOnly(en, (int)(rnd() * en.n), rnd()); en.C.press = rnd(); high(en, rnd()); } if (rnd() < .01f) { en.C.water = rnd(); en.C.tiltX = rnd() - .5f; en.C.tiltY = rnd() - .5f; en.C.mallet = (int)(rnd() * 4); en.C.rub = rnd() < .3f ? 1 : 0; } if (rnd() < .004f) { en.C.rods = 8 + (int)(rnd() * 25); en.C.order = (int)(rnd() * NORDER); en.C.tuning = (int)(rnd() * NTUNING); en.C.root = (int)(rnd() * 12); } }); for (float x : o.l) ok &= std::isfinite(x); worst = std::max(worst, peak(o)); } check(ok && worst < 12, "every control thrown about for a minute: finite, peak %.2f", worst); }
	{ Made e; e->C.bend = 1; e->C.ring = 1; e->C.sway = 1; for (int i = 0; i < 24; i++) e->strike(i, 1); run(*e, 2.f); double a = e->all; run(*e, 10.f); double b = e->all; check(b < a, "with nothing playing it, what is ringing only falls (%.3g to %.3g)", a, b); }
	for (int mode = 0; mode < 3; mode++) { Made e; e->C.rods = 32; e->C.sway = 1; auto t0 = std::chrono::steady_clock::now(); if (mode == 1) e->strike(4, 1); if (mode == 2) for (int i = 0; i < 16; i++) e->C.bow[i * 2] = .8f; run(*e, 10.f); double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); printf("        %-22s %.2f%% of a core\n", mode == 0 ? "asleep" : mode == 1 ? "ringing" : "sixteen bows", t * 10); if (mode == 2) check(t < .5, "cost is in bounds"); }
	}
	if (argc > 1) {
		std::string d = std::string(argv[1]) + "/"; const float g = .4f;
		auto melody = [&](Engine& e, float t, float step, const int* seq, int len, int& last, float vel) { int i = (int)(t / step); if (i != last && i < len) { last = i; if (seq[i] >= 0) e.strike(seq[i], vel); } };
		static const int SEQ[24] = {3, 9, 14, 6, -1, 17, 11, 20, 2, -1, 8, 15, 5, 12, 18, -1, 10, 1, 21, 7, 13, -1, 4, 16};
		for (int m = 0; m < NMALLET; m++) { Made e; e->C.mallet = m; e->C.sway = .6f; int last = -1; wav(d + "strike-" + MALLETS[m].name + ".wav", run(*e, 12.f, [&](Engine& en, float t) { melody(en, t, .42f, SEQ, 24, last, .55f + .4f * ((last * 7) % 5) / 5); }), g); }
		{ Made e; e->C.sway = .7f; wav(d + "bow-one-rod-after-another.wav", run(*e, 16.f, [&](Engine& en, float t) { int i = (int)(t / 2); static const int R[8] = {4, 9, 13, 7, 16, 2, 11, 19}; bowOnly(en, i < 7 && std::fmod(t, 2.f) < 1.5f ? R[i] : -1, .7f); }), g); }
		{ Made e; e->C.sway = .4f; wav(d + "bow-up-and-down-a-rod.wav", run(*e, 14.f, [&](Engine& en, float t) { high(en, .55f + .42f * std::cos(t * .5f)); bowOnly(en, t < 12 ? 6 : -1, .8f); }), g); }
		{ Made e; wav(d + "tilt-while-ringing.wav", run(*e, 16.f, [&](Engine& en, float t) { static int last; int i = (int)(t / 2); if (t == 0) last = -1; if (i != last) { last = i; if (i < 7) { en.strike(4 + 2 * i, .9f); en.tap(.5f); } } en.C.tiltX = .5f * std::sin(t * 2.4f); en.C.tiltY = .3f * std::sin(t * 1.7f); en.C.ring = .7f; }), g); }
		for (int o = 0; o < NORDER; o++) { Made e; e->C.order = o; e->C.sway = .4f; int last = -1; wav(d + "round-the-rim-" + std::to_string(o + 1) + "-" + ORDER_NAME[o] + ".wav", run(*e, 7.f, [&](Engine& en, float t) { int i = (int)(t / .16f); if (i != last && i < 24) { last = i; en.strike(en.rodAt[i], .6f); } }), g); }
		{ Made e; e->C.sway = .5f; int last = -1; wav(d + "floor-tapped-with-the-water-moving.wav", run(*e, 10.f, [&](Engine& en, float t) { int i = (int)(t / .8f); if (i != last && i < 10) { last = i; en.tap(.8f); } en.C.tiltX = .45f * std::sin(t * 4.f); }), g); }
		{ Made e; e->C.sway = .5f; wav(d + "floor-rubbed-with-a-superball.wav", run(*e, 9.f, [&](Engine& en, float t) { en.C.rub = std::fmod(t, 3.f) < 2.2f && t < 8 ? .8f : 0; }), g); }
		{ Made e; e->C.size = 2; e->C.sway = .8f; e->C.ring = .8f; int last = -1; wav(d + "film-cue.wav", run(*e, 24.f, [&](Engine& en, float t) { int i = (int)t; bowOnly(en, t > 1 && t < 6 ? 6 : t > 8 && t < 13 ? 15 : t > 15 && t < 20 ? 3 : -1, .8f); if (t > 9 && t < 12) en.C.bow[17] = .5f; high(en, t < 7 ? .5f : t < 14 ? .3f : .5f); if (i != last) { last = i; if (i == 7 || i == 14) en.tap(.9f); if (i == 13 || i == 20) for (int k = 0; k < 24; k += 5) en.strike(k, .6f); } en.C.rub = t > 13.5f && t < 16.f ? .7f : 0; }), g); }
		printf("\nwrote %s\n", d.c_str());
	}
	printf("\n%s\n", fails ? "FAILED" : "all passed");
	return fails;
}
