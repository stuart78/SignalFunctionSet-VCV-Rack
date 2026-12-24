// Measures src/squeezebox-engine.hpp, free of Rack, and renders listening WAVs.
//   clang++ -std=c++11 -O2 tools/squeezebox-proto.cpp -o /tmp/sqproto && /tmp/sqproto [renders/squeezebox]
// The reeds themselves are measured by tools/shruti-proto.cpp.
#include "../src/squeezebox-engine.hpp"
#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
using namespace squeezebox;
static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const char* fmt, double a = 0, double b = 0, double c = 0, double d = 0) {
	printf(ok ? "  ok    " : "  FAIL  "); printf(fmt, a, b, c, d); printf("\n"); if (!ok) fails++;
}
typedef std::vector<float> Buf;
struct Run { Buf l, r, p, o; };
typedef std::function<void(Engine&, float)> Fn;
static Run run(Engine& e, float secs, Fn f = nullptr) {
	Run o; int n = (int)(secs * SR);
	for (int i = 0; i < n; i++) { if (f && (i & 15) == 0) f(e, i / SR); float l, r; e.next(l, r); o.l.push_back(l); o.r.push_back(r); o.p.push_back(e.p); o.o.push_back(e.open); }
	return o;
}
static double rms(const Buf& b, float t0, float t1) { double s = 0; int a = (int)(t0 * SR), z = std::min((int)(t1 * SR), (int)b.size()); for (int i = a; i < z; i++) s += b[i] * b[i]; return std::sqrt(s / std::max(1, z - a)); }
static double both(const Run& o, float a, float b) { return std::hypot(rms(o.l, a, b), rms(o.r, a, b)); }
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
static double centroid(const Buf& b, float t0, float t1, double f0) { f0 *= std::pow(2, centsOff(b, t0, t1, f0) / 1200); double s = 0, w = 0; for (int n = 1; n < 60 && n * f0 < 18000; n++) { double a = 0; for (double c : {-3., 0., 3.}) a = std::max(a, tone(b, t0, t1, n * f0 * std::pow(2, c / 1200))); s += a * a * n * f0; w += a * a; } return s / w; }
static void wav(const std::string& path, const Run& o, float g) {
	FILE* f = fopen(path.c_str(), "wb"); if (!f) { printf("cannot write %s\n", path.c_str()); return; }
	uint32_t n = o.l.size() * 4, sr = (uint32_t)SR, br = sr * 4, x = 16, rs = 36 + n; uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
	fwrite("RIFF", 1, 4, f); fwrite(&rs, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&x, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f);
	fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f);
	for (size_t i = 0; i < o.l.size(); i++) for (int c = 0; c < 2; c++) { int16_t s = (int16_t)clampf((c ? o.r[i] : o.l[i]) * g * 32767.f, -32767.f, 32767.f); fwrite(&s, 2, 1, f); }
	fclose(f);
}
static void put(Engine& e, int side, int semis, bool on = true) { Place q = place(e.C.kind, side, semis); e.C.key[q.side][q.key] = on; }
static void none(Engine& e) { std::memset(e.C.key, 0, sizeof e.C.key); }
static int single(int kind) { return kind == ACCORDION ? 8 : kind == BANDONEON ? 0 : 1; }
static int usual(int kind) { return kind == ACCORDION ? 6 : kind == BANDONEON ? 2 : 1; }
static Engine* box(int kind, int reg) { Engine* e = new Engine; e->C.kind = kind; e->C.reg = reg; run(*e, .06f); return e; }
#define E(name, kind, reg) std::unique_ptr<Engine> name##_(box(kind, reg)); Engine& name = *name##_

int main(int argc, char** argv) {
	printf("notes\n");
	{ bool ok = true, sides = true; for (int k = 0; k < KINDS; k++) for (int s = 0; s < 2; s++) for (int n = -90; n < 90; n++) { Place q = place(k, s, n); ok &= has(SPEC[k], q.side, q.key) && (q.key - 24 - n) % 12 == 0; }
	  for (int n = 19; n <= 60; n++) sides &= has(SPEC[CONCERTINA], LEFT, n) != has(SPEC[CONCERTINA], RIGHT, n);
	  check(ok, "every pitch finds a key on all three, off the ends by octaves"); check(sides && englishSide(19) == LEFT && englishSide(24) == RIGHT, "the concertina has each note under one hand: the lowest G left, middle C right");
	  check(place(ACCORDION, RIGHT, -12).side == LEFT && place(BANDONEON, RIGHT, 0).side == RIGHT && place(BANDONEON, LEFT, 24).side == RIGHT, "a note one hand does not have goes to the other"); }
	{ double worst = 0, q = 9, l = 0; for (int kind = 0; kind < KINDS; kind++) for (int k = SPEC[kind].lo[0]; k <= SPEC[kind].hi[1]; k += 7) { E(e, kind, single(kind)); e.C.air = 0; e.C.tone = 1; Place at = place(kind, k < 21 ? LEFT : RIGHT, k - 24); e.C.key[at.side][at.key] = true; e.C.pressure = .45f; Run o = run(e, 1.5f); const Buf& b = at.side ? o.r : o.l; double c = centsOff(b, .5f, 1.5f, 65.40639 * std::pow(2, k / 12.)); worst = std::max(worst, std::fabs(c)); double r = both(o, .5f, 1.5f); q = std::min(q, r); l = std::max(l, r); }
	  check(worst < 5, "every seventh note of each is in tune (%.0f cents at most)", worst); check(db(l / q) < 16, "and they lie within %.1f dB", db(l / q)); }
	printf("\nregisters\n");
	{ E(e, ACCORDION, 0); e.C.air = 0; e.C.beats = 0; put(e, RIGHT, 9); bool ok = true; for (int r = 0; r < 11; r++) { e.C.reg = r; run(e, .3f); Run o = run(e, .5f); double a = tone(o.r, 0, .5f, 220), b = tone(o.r, 0, .5f, 440), c = tone(o.r, 0, .5f, 880); bool low = a > .03 * (b + c); ok &= low == (ACC_REG[r].g[LOW] > 0); printf("        %-10s 220 %.3f  440 %.3f  880 %.3f  rms %.3f  centroid %.0f\n", ACC_REG[r].name, a, b, c, both(o, 0, .5f), centroid(o.r, 0, .5f, ACC_REG[r].g[LOW] > 0 ? 220 : r == 10 ? 880 : 440)); } check(ok, "the low reeds sound in the registers that have them"); }
	{ double b[2], want[2]; int j = 0; for (int n : {-3, 21}) { E(e, ACCORDION, 7); e.C.air = 0; e.C.beats = 4; put(e, RIGHT, n); run(e, .5f); Run o = run(e, 4.f); double f = 440 * std::pow(2, (n - 9) / 12.); want[j] = 4 * std::pow(f / 440, 2 / 3.); int c = 0; double m = rms(o.r, 0, 4); bool up = false; double sm = 0; (void)m; Buf env; double re = 0, im = 0; for (size_t i = 0; i < o.r.size(); i++) { re += .002 * (o.r[i] * std::cos(2 * M_PI * f * i / SR) - re); im += .002 * (o.r[i] * std::sin(2 * M_PI * f * i / SR) - im); env.push_back(std::hypot(re, im)); } double mean = 0; for (float x : env) mean += x / env.size(); for (float x : env) { if (!up && x > 1.15 * mean) { up = true; c++; } if (up && x < .85 * mean) up = false; } (void)sm; b[j++] = c / 4.; }
	  check(std::fabs(b[0] - want[0]) < .8 && std::fabs(b[1] - want[1]) < 1.2, "tremolo of 4 Hz at A4 is %.2f at A3 (%.2f asked) and %.2f at A5 (%.2f)", b[0], want[0], b[1], want[1]); }
	printf("\nthe bellows\n");
	{ const char* nm[3] = {"accordion, triad in Musette", "bandoneon, triad in octaves", "concertina, triad"}; for (int k = 0; k < KINDS; k++) { E(e, k, usual(k)); for (int n : {0, 4, 7}) put(e, RIGHT, n); int t0 = e.turns; Run o = run(e, 30.f); E(g, k, usual(k)); put(g, RIGHT, 0); int t1 = g.turns; run(g, 30.f); printf("        %-30s %.1f s a stroke, one note %.1f s; %.2f kPa, rms %.1f dB\n", nm[k], 30. / std::max(1, e.turns - t0), 30. / std::max(1, g.turns - t1), o.p[SR], db(both(o, 1, 30))); check(e.turns - t0 >= 3 && e.turns - t0 <= 12, "a held triad turns the bellows now and then"); float lo = 9, hi = -9; for (float x : o.o) { lo = std::min(lo, x); hi = std::max(hi, x); } check(lo >= 0 && hi <= 1 && hi - lo > .8f, "using %.2f to %.2f of their travel", lo, hi); } }
	{ E(e, ACCORDION, 6); int mid = 0, tot = 0; int was = e.turns; Run o = run(e, 40.f, [&](Engine& en, float t) { none(en); bool on = std::fmod(t, .5f) < .4f; if (on) for (int n : {0, 4, 7}) put(en, RIGHT, n); if (en.turns != was) { tot++; mid += on; was = en.turns; } }); check(tot > 3 && mid == 0, "with gaps between the notes every one of %.0f turns falls in a gap", tot); }
	{ double g[3]; for (int k = 0; k < 3; k++) { E(e, k, usual(k)); put(e, RIGHT, 0); run(e, 1.f); e.turnNow(); Run o = run(e, .6f); const Buf& b = o.r; double full = both(o, .45f, .6f); int low = 0; for (int i = 0; i < 300; i++) if (both(o, i * .002f, i * .002f + .008f) < .5 * full) low++; (void)b; g[k] = low * 2; } check(std::min(g[0], std::min(g[1], g[2])) > 8 && std::max(g[0], std::max(g[1], g[2])) < 40, "a turn is a gap in the sound: %.0f ms, %.0f and %.0f for the three", g[0], g[1], g[2]); }
	{ E(e, ACCORDION, 6); e.C.shake = 8; for (int n : {0, 4, 7}) put(e, RIGHT, n); int t = e.turns; Run o = run(e, 4.f); double a = 9, b = 0; for (float x = 1; x < 3.9; x += .01f) { double r = both(o, x, x + .01f); a = std::min(a, r); b = std::max(b, r); } check(std::fabs((e.turns - t) / 4. - 8) < 1 && db(b / a) > 10, "SHAKE at 8 a second turns them %.1f times and swings the level %.0f dB", (e.turns - t) / 4., db(b / a)); }
	// a turn that is heard: the reeds are silent when their tongues change, and are soon back
	{ double loud = 0, slow = 0; int n = 0; for (int k = 0; k < KINDS; k++) for (int note : {0, 7}) { E(e, k, usual(k)); e.C.air = 0; e.C.shake = 8; put(e, RIGHT, note); run(e, .6f); double full = 0; for (int i = 0; i < 40; i++) full = std::max(full, both(run(e, .01f), 0, .01f)); float l, r; int since = -1; double sum = 0; for (int i = 0; i < 48000 * 3; i++) { bool was = e.swap; float a = 0; for (int s = 0; s < 2; s++) for (int q = 0; q < NK; q++) for (int t = 0; t < NR; t++) a = std::max(a, e.reed[s][q][t].amp); e.next(l, r); if (was && !e.swap) { loud = std::max(loud, (double)a); since = 0; sum = 0; n++; } if (since >= 0) { sum += l * l + r * r; if (++since % 480 == 0) { if (std::sqrt(sum / 480) > .7 * full) { slow = std::max(slow, since / 48.); since = -1; } sum = 0; } } } }
	  check(n > 100 && loud < .02 && slow <= 60, "through %.0f heard turns the reeds are at %.4f when their tongues change, and back within %.0f ms", n, loud, slow); }
	// a note that was let go fades by itself, whatever is played after it
	{ double up = -99; for (int k = 0; k < KINDS; k++) for (float shake : {0.f, 8.f}) { E(e, k, single(k)); e.C.air = 0; e.C.accent = 1; e.C.release = 2; e.C.shake = shake; put(e, RIGHT, 0); run(e, .6f); none(e); Place q = place(k, RIGHT, 0); run(e, .1f); double was = 9; for (int i = 0; i < 60; i++) { none(e); if (i % 10 < 7) { put(e, RIGHT, 7 + i / 10); if (i % 10 == 0) e.strike(1); } run(e, .02f); double a = 0; for (int t = 0; t < NR; t++) a = std::max(a, (double)e.reed[q.side][q.key][t].amp); if (was < 9) up = std::max(up, db(a / was)); was = a; } }
	  check(up < 0, "a released note only ever falls while others are struck and shaken (%.2f dB at its slowest in 20 ms)", up); }
	{ E(e, BANDONEON, 2); put(e, RIGHT, 0); e.C.sign = 1; run(e, .3f); bool a = e.dir == 1; e.C.sign = -1; run(e, .3f); a &= e.dir == -1; int t = e.turns; Run o = run(e, 40.f); double low = 9; for (float x = 1; x < 39; x += .2f) low = std::min(low, both(o, x, x + .2f)); check(a && e.turns - t < 10 && low > .02, "asked for a direction they take it, and past its end they turn and the note goes on (%.0f turns in 40 s)", e.turns - t); }
	{ E(e, ACCORDION, 6); put(e, RIGHT, 0); run(e, .5f); e.C.held = true; Run o = run(e, 4.f, [](Engine& en, float t) { en.C.to = .5f + .35f * std::sin(4 * t); }); double moving = both(o, 1, 4); e.C.to = e.open; o = run(e, 1.f); check(moving > .05 && both(o, .7f, 1) < .001, "moved by hand they sound while they move (%.2f) and stop with it", moving); }
	{ E(e, ACCORDION, 6); run(e, .1f); e.open = 1; Run o = run(e, 8.f); check(std::fabs(e.open - .42f) < .05 && both(o, 1, 8) < 1e-3, "with nothing sounding they drift back to the middle, silent"); }
	{ // a note that starts has to stay: no blip, gap and second start, however the bellows are being turned
	  int bad = 0, n = 0; double low = 9; static const int N[8] = {0, 4, 7, 12, 9, 5, 2, 7};
	  for (int kind = 0; kind < KINDS; kind++) for (int how = 0; how < 3; how++) for (float duty : {.3f, .5f, .8f}) { E(e, kind, usual(kind)); e.C.air = 0; if (how == 1) e.C.shake = 2.3f; const float step = how == 2 ? .15f : .25f; int last = -1;
	    Run o = run(e, 8.f, [&](Engine& en, float t) { none(en); int i = (int)(t / step); if (t - i * step < duty * step) { put(en, RIGHT, N[i % 8]); if (i != last) { en.strike(1); last = i; if (how == 2) en.turnNow(); } } });
	    for (int i = 2; i * step < 7.8f; i++) { double hi = 0; bool dip = false; for (float x = .004f; x < std::min(.11f, duty * step); x += .004f) { double r = both(o, i * step + x, i * step + x + .008f); hi = std::max(hi, r); dip |= hi > .05 && r < .33 * hi; } bad += dip; n++; } }
	  check(bad == 0, "of %.0f short notes, turned between, shaken or on TURN with each note, %.0f are broken", n, bad);
	  for (int kind = 0; kind < KINDS; kind++) { E(e, kind, usual(kind)); e.C.air = 0; run(e, .3f); Run o = run(e, 20.f, [&](Engine& en, float t) { none(en); put(en, RIGHT, N[(int)(t / .3f) % 8]); }); double all = both(o, 1, 19); for (float x = .3f; x < 19.5f; x += .01f) low = std::min(low, both(o, x, x + .02f) / all); }
	  check(db(low) > -9, "a legato line never drops more than %.1f dB below itself in 20 s", -db(low)); }
	{ // lines that overlap, each gate the whole step less 1 ms, so there is seldom a moment with no key down.
	  // No two lines share a key: a note on a key already down starts nothing, and a SHAKE turn there is meant to be heard.
	  static const int N[8] = {0, 4, 7, 12, 9, 5, 2, 7}; double low = 9; int turns = 0; for (int kind = 0; kind < KINDS; kind++) for (float shake : {0.f, 3.6f}) for (int lines : {2, 3}) for (float step : {.125f, .25f, 1.5f}) { if (shake > 0 && step * shake > 1) continue; E(e, kind, single(kind)); e.C.air = 0; e.C.shake = shake; e.C.release = .9f; int was[3] = {-1, -1, -1}; int t0 = e.turns;
	    Run o = run(e, 10.f, [&](Engine& en, float t) { none(en); for (int v = 0; v < lines; v++) { float len = step * (v ? 2 * v : 1), x = t - .04f * v; if (x < 0) continue; int i = (int)(x / len); if (x - i * len < len - .001f) { put(en, v ? RIGHT : LEFT, N[(i + 3 * v) % 8] + 13 * v - 5); if (was[v] != i) { en.strike(1); was[v] = i; } } } });
	    double all = both(o, 1, 9.9); for (float x = 1; x < 9.9f; x += .01f) low = std::min(low, both(o, x, x + .01f) / all); turns += e.turns - t0; }
	  check(db(low) > -9 && turns > 100, "overlapping lines with gates of 100%% never drop more than %.1f dB, through %.0f turns, SHAKE among them", -db(low), turns); }
	{ double w = 99; for (int kind = 0; kind < KINDS; kind++) { E(a, kind, usual(kind)); put(a, RIGHT, 0); run(a, .5f); double note = both(run(a, .3f), 0, .3f); E(e, kind, usual(kind)); e.C.pressure = 0; run(e, .5f); for (int j = 0; j < 10; j++) { put(e, RIGHT, 0); w = std::min(w, db(note / both(run(e, .1f), 0, .008f))); none(e); w = std::min(w, db(note / both(run(e, .1f), 0, .008f))); } } check(w > 34, "a key going down or up is %.0f dB quieter than its note", w); }
	printf("\nplaying\n");
	{ double l[3], c[3]; int j = 0; for (float q : {.12f, .5f, 1.f}) { E(e, ACCORDION, 8); e.C.air = 0; e.C.tone = 1; e.C.pressure = q; put(e, RIGHT, -3); Run o = run(e, 1.5f); l[j] = both(o, .5f, 1.5f); c[j++] = centroid(o.r, .5f, 1.5f, 220); } check(db(l[2] / l[0]) > 12 && c[2] > 1.3 * c[0], "PRESSURE from 12%% to full is %.0f dB, and the centre of the sound goes from %.0f to %.0f Hz", db(l[2] / l[0]), c[0], c[2]); }
	{ double r[2]; for (int q = 0; q < 2; q++) { E(e, BANDONEON, 2); e.C.accent = q; run(e, .3f); put(e, RIGHT, 0); e.strike(1); Run o = run(e, 1.f); r[q] = db(both(o, .03f, .08f) / both(o, .6f, .9f)); } check(r[1] > r[0] + 2, "ACCENT makes the start %.1f dB louder than the rest, against %.1f with none", r[1], r[0]); }
	{ double t[3]; for (int k = 0; k < 3; k++) { E(e, k, single(k)); e.C.air = 0; run(e, .3f); put(e, RIGHT, 0); Run o = run(e, .8f); double f = both(o, .5f, .8f); t[k] = 0; for (int i = 0; i < 300; i++) if (both(o, i * .001f, i * .001f + .008f) > .9 * f) { t[k] = i; break; } } check(t[1] < t[0] && t[0] < 90, "middle C speaks in %.0f ms, %.0f and %.0f", t[0], t[1], t[2]); }
	{ double c[2]; int j = 0; for (int n : {-3, 26}) { E(e, ACCORDION, 8); e.C.air = 0; put(e, RIGHT, n); Run o = run(e, 1.5f); double f = 440 * std::pow(2, (n - 9) / 12.), a = centsOff(o.r, .5f, 1.5f, f), l = both(o, .5f, 1.5f); e.C.bend = 1; o = run(e, 1.5f); c[j++] = centsOff(o.r, .5f, 1.5f, f) - a; if (j == 1) check(both(o, .5f, 1.5f) < .7 * l, "a bend is quieter by %.1f dB", -db(both(o, .5f, 1.5f) / l)); } check(std::fabs(c[0] + 25) < 3 && std::fabs(c[1]) < 2, "BEND lowers A3 by %.0f cents and D6 by %.0f", -c[0], -c[1]); }
	{ double q[3]; for (int k = 0; k < 3; k++) { E(e, k, usual(k)); put(e, RIGHT, k == 2 ? 0 : 7); Run o = run(e, 1.f); q[k] = db(rms(o.r, .5f, 1) / rms(o.l, .5f, 1)); } check(q[0] > 4 && q[1] > 4 && q[2] > 4, "the right hand is %.1f, %.1f and %.1f dB to the right", q[0], q[1], q[2]); }
	printf("\nsteps, level, cost\n");
	for (int kind = 0; kind < KINDS; kind++) { double pk0 = 0, d0 = 0; { E(e, kind, kind == 0 ? 5 : usual(kind)); e.C.air = 0; e.C.pressure = 1; for (int k = 0; k < 16; k++) put(e, RIGHT, k); e.C.tone = 1; Run o = run(e, 3.f); for (size_t i = SR; i < o.l.size(); i++) { pk0 = std::max(pk0, (double)std::fabs(o.r[i])); d0 = std::max(d0, (double)std::fabs(o.r[i] - o.r[i - 1])); } }
	  E(e, kind, 0); e.C.air = 0; uint32_t s = 3 + kind; bool fin = true; double pk = 0, d = 0;
	  Run o = run(e, 15.f, [&](Engine& en, float) { s = hash32(s + 1); auto v = [&]() { return ((s >> 14) & 255) / 255.f; }; if (s % 200 == 0) { bool& k = en.C.key[(s >> 9) & 1][(s >> 10) % NK]; k = !k && v() < .4f; if (k) en.strike(v()); } if (s % 1500 == 1) en.C.pressure = v(); if (s % 1500 == 2) en.C.reg = (int)(v() * 11); if (s % 900 == 3) en.C.beats = 7 * v(); if (s % 1500 == 4) en.C.shake = v() > .6f ? 12 * v() : 0; if (s % 3000 == 5) en.C.sign = (int)(v() * 3) - 1; if (s % 1500 == 6) en.turnNow(); if (s % 1500 == 7) en.C.bend = v(); if (s % 1500 == 8) en.C.accent = v(); if (s % 1500 == 9) en.C.tone = v(); if (s % 3000 == 10) { en.C.held = v() > .7f; en.C.to = v(); } if (s % 6000 == 11) en.C.kind = (int)(v() * 2.99f); });
	  for (size_t i = 1; i < o.r.size(); i++) { fin &= std::isfinite(o.l[i]) && std::isfinite(o.r[i]); pk = std::max(pk, (double)std::fabs(o.r[i])); d = std::max(d, (double)std::fabs(o.r[i] - o.r[i - 1])); }
	  check(fin && pk < 2 * pk0 && d < 1.4 * d0, "every control thrown about for 15 s: peak %.2f (16 keys pushed hard %.2f), largest step %.3f (%.3f)", pk, pk0, d, d0); }
	{ double c[2]; for (int q = 0; q < 2; q++) { E(e, ACCORDION, q ? 5 : 6); for (int k = 0; k < (q ? 16 : 3); k++) put(e, RIGHT, q ? k : k * 4); auto t = std::chrono::steady_clock::now(); run(e, 10.f); c[q] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() * 10; } check(c[1] < 4, "cost: %.2f%% of a core for a triad in Musette, %.2f%% for 16 keys in Master", c[0], c[1]); }

	if (argc > 1) {
		std::string dir = std::string(argv[1]) + "/"; double pk = 0; std::vector<std::pair<std::string, Run>> out;
		// a waltz of our own in A minor: note (semitones above C4), length in quavers
		static const int W[][2] = {{9, 2}, {12, 1}, {11, 1}, {9, 1}, {8, 1}, {9, 4}, {4, 2}, {5, 2}, {9, 1}, {12, 1}, {14, 1}, {12, 1}, {11, 6}, {12, 2}, {16, 1}, {14, 1}, {12, 1}, {11, 1}, {9, 3}, {8, 1}, {9, 2}, {11, 2}, {8, 2}, {4, 2}, {9, 6}};
		static const int BASS[8][4] = {{-15, -3, 0, 4}, {-15, -3, 0, 4}, {-19, -3, 0, 5}, {-20, -4, -1, 2}, {-15, -3, 0, 4}, {-19, -3, 0, 5}, {-20, -4, -1, 2}, {-15, -3, 0, 4}};
		auto waltz = [](Engine& e, float t, float q, int up, bool left, int& last) { none(e); float x = .3f; int i = 0, hit = -1; for (auto& w : W) { float len = w[1] * q; if (t >= x && t < x + len - .035f) { put(e, RIGHT, w[0] + up); hit = i; } x += len; i++; }
			if (left && t > .3f) { int b = (int)((t - .3f) / (2 * q)), bar = b / 3; float in = std::fmod(t - .3f, 2 * q); if (bar < 8 && in < q * 1.1f) { if (b % 3 == 0) put(e, LEFT, BASS[bar][0]); else for (int k = 1; k < 4; k++) put(e, LEFT, BASS[bar][k]); } }
			if (hit != last && hit >= 0) e.strike(1); last = hit; };
		int last;
		for (int reg : {6, 5, 0}) { last = -1; E(e, ACCORDION, reg); out.push_back({std::string("1-accordion-waltz-") + ACC_REG[reg].name, run(e, 11.5f, [&](Engine& en, float t) { waltz(en, t, .2f, reg == 0 ? 0 : 0, true, last); })}); }
		{ // short chords and a line over them, pushed hard
			E(e, BANDONEON, 2); e.C.accent = .8f; e.C.pressure = .55f; last = -1; int beat = -1;
			out.push_back({"2-bandoneon-marcato", run(e, 11.f, [&](Engine& en, float t) { waltz(en, t, .2f, 0, false, last); int b = (int)(t / .4f); if (std::fmod(t, .4f) < .13f && t < 10.4f) { const int* c = BASS[(b / 4) % 8]; for (int k = 0; k < 4; k++) put(en, LEFT, c[k]); if (b != beat) { en.strike(1); beat = b; } } })}); }
		{ E(e, BANDONEON, 2); out.push_back({"3-bandoneon-swells", run(e, 12.f, [&](Engine& en, float t) { none(en); static const int CH[4][4] = {{-3, 4, 12, 16}, {-7, 5, 9, 12}, {-8, 4, 8, 14}, {-3, 4, 9, 12}}; int c = std::min(3, (int)(t / 3)); float x = std::fmod(t, 3.f) / 3; en.C.pressure = .1f + .7f * std::pow(std::sin((float)M_PI * x), 1.5f); if (x < .95f) for (int k = 0; k < 4; k++) put(en, k ? RIGHT : LEFT, CH[c][k]); })}); }
		{ last = -1; E(e, CONCERTINA, 1); out.push_back({"4-concertina-tune", run(e, 9.f, [&](Engine& en, float t) { waltz(en, t, .16f, 3, false, last); })}); }
		{ E(e, CONCERTINA, 1); out.push_back({"5-concertina-chords", run(e, 9.f, [&](Engine& en, float t) { none(en); static const int CH[3][3] = {{0, 7, 16}, {-3, 9, 12}, {2, 7, 11}}; if (std::fmod(t, 1.5f) < 1.42f) for (int n : CH[(int)(t / 1.5f) % 3]) put(en, RIGHT, n); })}); }
		{ E(e, ACCORDION, 5); e.C.pressure = .6f; out.push_back({"6-bellows-shake", run(e, 8.f, [&](Engine& en, float t) { none(en); for (int n : {4, 9, 12}) put(en, RIGHT, n + ((int)t % 4 == 3 ? -1 : 0)); en.C.shake = t < 1 ? 0 : t < 5 ? 8 : 12; })}); }
		{ E(e, ACCORDION, 8); out.push_back({"7-bends", run(e, 8.f, [&](Engine& en, float t) { none(en); put(en, RIGHT, t < 4 ? -3 : 4); float x = std::fmod(t, 2.f); en.C.bend = x < .5f ? 1 - 2 * x : x > 1.4f ? (x - 1.4f) / .6f : 0; })}); }
		for (auto& q : out) for (size_t i = 0; i < q.second.l.size(); i++) pk = std::max(pk, (double)std::max(std::fabs(q.second.l[i]), std::fabs(q.second.r[i])));
		printf("\nrenders peak %.2f\n", pk);
		for (auto& q : out) { wav(dir + q.first + ".wav", q.second, .8f / pk); printf("  %s  rms %.1f dB\n", q.first.c_str(), db(both(q.second, .5f, 8))); }
	}
	printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails); return fails != 0;
}
