// Descant prototype: checks the line generator and renders listening files.
// Free of Rack.
//
//   clang++ -std=c++11 -O2 -I src tools/descant-proto.cpp -o /tmp/descant-proto
//   /tmp/descant-proto                  checks and measurements
//   /tmp/descant-proto renders/descant  also writes WAVs, and rolls.json for pictures
#include "descant-engine.hpp"
#include "scales.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
using namespace descant;

static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const char* what) { std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

static Scale scaleOf(int i) {
	Scale s; s.n = sfs::SCALES[i].size; s.period = 12.f;
	for (int k = 0; k < s.n; k++) s.iv[k] = sfs::SCALES[i].intervals[k];
	return s;
}
struct Tune { const char* name; int scale, steps; float bpm; std::vector<Note> notes; };
static Tune tune(const char* name, int scale, float bpm, const char* t) {   // "pitch/steps", "-/steps"
	Tune u{name, scale, 0, bpm, {}};
	while (*t) {
		while (*t == ' ') t++;
		if (!*t) break;
		bool rest = *t == '-' && t[1] == '/';
		int p = std::atoi(t), n = std::atoi(std::strchr(t, '/') + 1);
		if (!rest) u.notes.push_back({u.steps, n, (float)p, 0.8f});
		u.steps += n;
		while (*t && *t != ' ') t++;
	}
	return u;
}
static std::vector<Tune> tunes() {
	std::vector<Tune> t;
	t.push_back(tune("slow", 8, 96.f, "0/8 3/4 5/4 7/12 5/4 10/8 9/4 7/4 5/12 -/4 3/8 5/4 7/4 9/8 7/4 5/4 3/4 5/4 2/8 0/12 -/4"));
	t.push_back(tune("running", 2, 112.f, "0/2 7/2 3/2 7/2 0/2 8/2 3/2 8/2 -2/2 5/2 2/2 5/2 -2/2 7/2 3/2 7/2 0/2 7/2 3/2 7/2 0/2 8/2 5/2 3/2 2/4 -/4 7/2 5/2 3/2 2/2"));
	t.push_back(tune("riff", 4, 104.f, "0/3 0/1 3/2 5/2 -/2 7/2 5/4 0/3 0/1 3/2 10/2 -/2 7/2 5/2 3/2"));
	return t;
}

struct Stats { int notes = 0, par = 0, strong = 0, strongDiss = 0, diss = 0, loose = 0, steps = 0, moves = 0, contra = 0, simil = 0, unison = 0, cross = 0; };
static float sounding(const std::vector<Note>& n, int t, int L, bool& any, bool* on = nullptr) {
	any = false; float p = 0.f; if (on) *on = false;
	for (const Note& x : n) for (int u = 0; u < x.len; u++) if ((x.start + u) % L == t) { any = true; p = x.semis; if (on && u == 0) *on = true; }
	return p;
}
// Counted from the notes alone, not from the generator's own costs.
static Stats measure(const Writer& w, int L, int voices = VOICES) {
	Stats s;
	std::vector<const std::vector<Note>*> all; all.push_back(&w.source);
	for (int v = 0; v < voices; v++) all.push_back(&w.voice[v]);
	for (size_t v = 1; v < all.size(); v++) {
		const std::vector<Note>& a = *all[v];
		int N = (int)a.size(); s.notes += N;
		for (int i = 0; i < N; i++) {
			const Note& p = a[(i + N - 1) % N]; const Note& c = a[i]; const Note& nx = a[(i + 1) % N];
			int t = c.start; bool strong = w.metric(t) >= 0.55f;
			int dd = std::abs(w.degree(c.semis) - w.degree(p.semis));
			if (dd) { s.moves++; if (dd == 1) s.steps++; }
			bool dis = false;
			for (size_t o = 0; o < v; o++) {
				bool any, on, was; float q = sounding(*all[o], t, L, any, &on), q0 = sounding(*all[o], p.start, L, was);
				if (!any) continue;
				dis |= dissonance(c.semis - q, false) > 0.3f;
				if (std::fabs(c.semis - q) < 0.3f) s.unison++;
				if (o == 0 && ((v == 1) != (c.semis > q)) && std::fabs(c.semis - q) > 0.3f) s.cross++;
				int x, y;
				if (was && on && dd && std::fabs(q - q0) > 0.1f && isPerfect(c.semis - q, x) && isPerfect(p.semis - q0, y) && x == y) s.par++;
				if (o == 0 && was && dd && std::fabs(q - q0) > 0.1f) ((c.semis - p.semis) * (q - q0) < 0 ? s.contra : s.simil)++;
			}
			if (strong) { s.strong++; s.strongDiss += dis; }
			if (dis) { s.diss++; if (std::abs(w.degree(nx.semis) - w.degree(c.semis)) != 1) s.loose++; }
		}
	}
	return s;
}
static int pct(int a, int b) { return b ? (int)std::lround(100.f * a / b) : 0; }

// ── sound ──
static void addNote(std::vector<float>& L, std::vector<float>& R, float t, float dur, float hz, float vel, int tone) {
	size_t a = (size_t)(t * SR), n = (size_t)((dur + 0.9f) * SR);
	static const float PAN[4] = {0.5f, 0.76f, 0.44f, 0.24f};
	static const float H[4][6] = {{1, .30f, .05f, .16f, 0, 0}, {1, 0, .22f, 0, .08f, 0}, {1, .5f, .28f, .12f, .05f, 0}, {1, .18f, .3f, .06f, .1f, .03f}};
	static const float DEC[4] = {1.3f, 1.6f, 2.0f, 1.3f}, AMP[4] = {.25f, .19f, .25f, .18f};
	float gl = std::cos(PAN[tone] * 1.5708f), gr = std::sin(PAN[tone] * 1.5708f);
	for (size_t i = 0; i < n && a + i < L.size(); i++) {
		float x = i / SR, e = std::min(1.f, x / 0.006f) * std::exp(-x / DEC[tone]), s = 0.f;
		if (x > dur) e *= std::exp(-(x - dur) / 0.09f);
		for (int h = 0; h < 6; h++) if (H[tone][h] > 0.f) s += H[tone][h] * std::exp(-x * h * 1.8f) * std::sin(6.2831853f * hz * (h + 1) * x);
		s *= e * vel * AMP[tone];
		L[a + i] += s * gl; R[a + i] += s * gr;
	}
}
static void room(std::vector<float>& L, std::vector<float>& R) {
	static const int D[8] = {1557, 1617, 1491, 1422, 1277, 1356, 1188, 1116};
	for (int side = 0; side < 2; side++) {
		std::vector<float>& x = side ? R : L; std::vector<float> wet(x.size(), 0.f);
		for (int k = 0; k < 8; k++) {
			std::vector<float> b(D[k] + side * 23, 0.f); size_t j = 0; float lp = 0.f;
			for (size_t i = 0; i < x.size(); i++) { float y = b[j]; lp += 0.6f * (y - lp); b[j] = 0.5f * (L[i] + R[i]) * 0.5f + lp * 0.8f; if (++j == b.size()) j = 0; wet[i] += y; }
		}
		for (size_t i = 0; i < x.size(); i++) x[i] = x[i] + 0.09f * wet[i];
	}
}
static void wav(const std::string& path, std::vector<float>& L, std::vector<float>& R) {
	room(L, R);
	float pk = 0.f; for (size_t i = 0; i < L.size(); i++) pk = std::max(pk, std::max(std::fabs(L[i]), std::fabs(R[i])));
	FILE* f = std::fopen(path.c_str(), "wb"); if (!f) { std::printf("cannot write %s\n", path.c_str()); return; }
	uint32_t n = (uint32_t)L.size() * 4, r = (uint32_t)SR, x; uint16_t h;
	auto u32 = [&](uint32_t v) { x = v; std::fwrite(&x, 4, 1, f); }; auto u16 = [&](uint16_t v) { h = v; std::fwrite(&h, 2, 1, f); };
	std::fwrite("RIFF", 1, 4, f); u32(36 + n); std::fwrite("WAVEfmt ", 1, 8, f); u32(16); u16(1); u16(2); u32(r); u32(r * 4); u16(4); u16(16); std::fwrite("data", 1, 4, f); u32(n);
	for (size_t i = 0; i < L.size(); i++) { u16((uint16_t)(int16_t)(L[i] / pk * 29000.f)); u16((uint16_t)(int16_t)(R[i] / pk * 29000.f)); }
	std::fclose(f);
}
struct Pass { int r, i, t; int voices; int mode; };   // stops
static void render(const std::string& dir, const std::string& name, const Tune& u, const std::vector<Pass>& ps, FILE* js, uint32_t seed = 1) {
	float step = 60.f / u.bpm / 4.f, len = u.steps * step;
	std::vector<float> L((size_t)((len * ps.size() + 2.5f) * SR), 0.f), R(L.size(), 0.f);
	for (size_t k = 0; k < ps.size(); k++) {
		Settings st; st.rhythm = ps[k].r; st.indep = INDEP_STOP[ps[k].i]; st.tension = TENSION_STOP[ps[k].t]; st.reseed(seed);
		if (ps[k].mode) { st.mode[0] = ps[k].mode; st.mode[2] = ps[k].mode; }
		Writer w; w.write(u.notes, u.steps, 16, 4, scaleOf(u.scale), st);
		std::fprintf(js, "{\"file\":\"%s\",\"pass\":%d,\"steps\":%d,\"r\":%d,\"i\":%d,\"t\":%d,\"lines\":[", name.c_str(), (int)k, u.steps, ps[k].r, ps[k].i, ps[k].t);
		for (int v = 0; v <= ps[k].voices; v++) {
			const std::vector<Note>& n = v ? w.voice[v - 1] : w.source;
			std::fprintf(js, "%s[", v ? "," : "");
			for (size_t j = 0; j < n.size(); j++) {
				addNote(L, R, (k * u.steps + n[j].start) * step, n[j].len * step * 0.94f, 261.6256f * std::exp2(n[j].semis / 12.f), n[j].vel, v);
				std::fprintf(js, "%s[%d,%d,%.2f]", j ? "," : "", n[j].start, n[j].len, n[j].semis);
			}
			std::fprintf(js, "]");
		}
		std::fprintf(js, "]}\n");
	}
	wav(dir + "/" + name + ".wav", L, R);
	std::printf("  wrote %s.wav, %.0f s\n", name.c_str(), L.size() / SR);
}

static bool same(const Writer& a, const Writer& b) {
	for (int v = 0; v < VOICES; v++) {
		if (a.voice[v].size() != b.voice[v].size()) return false;
		for (size_t i = 0; i < a.voice[v].size(); i++) if (a.voice[v][i].start != b.voice[v][i].start || a.voice[v][i].semis != b.voice[v][i].semis || a.voice[v][i].len != b.voice[v][i].len) return false;
	}
	return true;
}
// share of steps that sound different, all voices
static float differ(const Writer& a, const Writer& b, int L) {
	int d = 0;
	for (int v = 0; v < VOICES; v++) for (int t = 0; t < L; t++) {
		bool x, y, ox, oy; float p = sounding(a.voice[v], t, L, x, &ox), q = sounding(b.voice[v], t, L, y, &oy);
		d += x != y || ox != oy || (x && std::fabs(p - q) > 0.01f);
	}
	return (float)d / (VOICES * L);
}

int main(int argc, char** argv) {
	std::vector<Tune> T = tunes();
	auto make = [&](const Tune& u, int r, int i, int t, uint32_t seed, int mode = FREE) {
		Settings s; s.rhythm = r; s.indep = INDEP_STOP[i]; s.tension = TENSION_STOP[t]; s.reseed(seed);
		for (int v = 0; v < VOICES; v++) s.mode[v] = mode;
		Writer w; w.write(u.notes, u.steps, 16, 4, scaleOf(u.scale), s); return w;
	};
	const int SEEDS = 12;
	std::printf("one control at a time, others at stop 1; mean of 3 tunes x %d seeds\n", SEEDS);
	std::printf("  %-14s notes/beat  parallels/100  beat diss%%  all diss%%  unresolved%%  steps%%  contrary%%  unisons/100 cross/100\n", "");
	const char* NM[3] = {"RHYTHM", "INDEP", "TENSION"};
	Stats row[3][5];
	for (int k = 0; k < 3; k++)
		for (int j = 0; j < (k ? 4 : 5); j++) {
			Stats a; int beats = 0;
			for (const Tune& u : T) for (int s = 0; s < SEEDS; s++) {
				int x[3] = {1, 1, 1}; x[k] = j;
				Stats b = measure(make(u, x[0], x[1], x[2], s + 1), u.steps); beats += u.steps / 4 * 3;
				int* pa = &a.notes; int* pb = &b.notes; for (int q = 0; q < 12; q++) pa[q] += pb[q];
			}
			row[k][j] = a;
			std::printf("  %-8s %d     %8.2f  %11.2f  %9d  %9d  %10d  %7d  %8d  %10.1f %8.1f\n", NM[k], j, (float)a.notes / beats, 100.f * a.par / a.notes, pct(a.strongDiss, a.strong), pct(a.diss, a.notes), pct(a.loose, a.diss), pct(a.steps, a.moves), pct(a.contra, a.contra + a.simil), 100.f * a.unison / a.notes, 100.f * a.cross / a.notes);
		}
	{
		// what each stop of RHYTHM is called, counted on the slow tune
		int runs[R_STOPS] = {}, twos[R_STOPS] = {}, over[R_STOPS] = {}, beats = 0, strong = 0; const Tune& u = T[0];
		for (int s = 0; s < SEEDS; s++) for (int r = 0; r < R_STOPS; r++) {
			Writer w = make(u, r, 1, 1, s + 1);
			for (int b = 0; b < u.steps / 4; b++) {
				int most = 0; bool tie = false;
				for (int v = 0; v < VOICES; v++) { int k = 0; for (const Note& n : w.voice[v]) { k += n.start / 4 == b; tie |= n.start < b * 4 && n.start + n.len > b * 4 && n.start + n.len < b * 4 + 4; } most = std::max(most, k); }
				runs[r] += most >= 3; twos[r] += most == 2;
				if (b % 2 == 0) over[r] += tie;
			}
			if (!r) { beats += u.steps / 4; strong += u.steps / 8; }
		}
		std::printf("  slow tune:      as written  2:1  4:1  tied  mixed\n  a line runs     %6d%% %5d%% %3d%% %4d%% %5d%%\n  tied over       %6d%% %5d%% %3d%% %4d%% %5d%%   of half bars\n",
			pct(runs[0], beats), pct(runs[1], beats), pct(runs[2], beats), pct(runs[3], beats), pct(runs[4], beats), pct(over[0], strong), pct(over[1], strong), pct(over[2], strong), pct(over[3], strong), pct(over[4], strong));
		check(runs[R_SAME] == 0 && runs[R_TWO] == 0 && runs[R_FOUR] * 10 > beats * 7, "RHYTHM: 4 against 1 has a line running most of the time, 2 against 1 never");
		check(over[R_TIED] * 10 > strong * 7 && over[R_TWO] == 0, "RHYTHM: tied has a voice tied over most half bars, 2 against 1 none");
	}
	check(pct(row[1][2].contra, row[1][2].contra + row[1][2].simil) > pct(row[1][0].contra, row[1][0].contra + row[1][0].simil) + 30, "INDEP at the middle moves against the source far more than at 0");
	check(pct(row[2][3].strongDiss, row[2][3].strong) > pct(row[2][0].strongDiss, row[2][0].strong) + 15, "TENSION puts dissonance on the beat");
	{
		Stats a; for (const Tune& u : T) for (int s = 0; s < SEEDS; s++) { Stats b = measure(make(u, 0, 0, 0, s + 1), u.steps); a.notes += b.notes; a.diss += b.diss; a.par += b.par; }
		std::printf("  all at 0: %d notes, %d dissonant, %d parallel fifths or octaves\n", a.notes, a.diss, a.par);
		check(a.par == 0 && a.diss * 100 <= a.notes, "all at 0: no parallel fifths or octaves, and at most 1 note in 100 clashes");
		bool r = true; for (const Tune& u : T) { Writer w = make(u, 0, 0, 0, 1); for (int v = 0; v < VOICES; v++) { r &= w.voice[v].size() == u.notes.size(); for (size_t i = 0; r && i < u.notes.size(); i++) r &= w.voice[v][i].start == u.notes[i].start && w.voice[v][i].len == u.notes[i].len; } }
		check(r, "RHYTHM at 0: every voice has the source's own rhythm");
	}
	{
		Writer a = make(T[0], 2, 2, 1, 3), b = make(T[0], 4, 0, 3, 3), c = make(T[0], 2, 2, 1, 3);
		check(same(a, c) && !same(a, b), "controls set back bring the old lines back exactly");
		bool in = true;
		for (const Tune& u : T) for (int s = 0; s < 6; s++) { Writer w = make(u, 4, 3, 3, s); for (int v = 0; v < VOICES; v++) for (const Note& n : w.voice[v]) in &= std::fabs(w.pitch(w.degree(n.semis)) - n.semis) < 0.001f; }
		check(in, "every note is in the scale");
	}
	{
		float one = 0.f, full = 0.f; int n = 0;
		for (const Tune& u : T) for (int s = 0; s < 6; s++) for (int b = 1; b < u.steps / 4; b += 3) {
			Settings p; p.rhythm = R_TWO; p.indep = p.tension = .5f; p.reseed(s + 1);
			Writer a; a.write(u.notes, u.steps, 16, 4, scaleOf(u.scale), p);
			for (int v = 0; v < VOICES; v++) p.seed[v][b] ^= 0x5555;
			Writer c; c.write(u.notes, u.steps, 16, 4, scaleOf(u.scale), p);
			one += differ(a, c, u.steps); full += differ(a, make(u, 1, 2, 1, s + 50), u.steps); n++;
		}
		std::printf("  a new seed on one beat changes %.0f%% of the music, on every beat %.0f%%\n", 100 * one / n, 100 * full / n);
		check(one < 0.45f * full, "one beat's seed changes much less than all of them");
	}
	{
		int kept = 0, all = 0;
		for (const Tune& u : T) for (int m = IMITATE; m <= INVERT; m++) {
			Writer w = make(u, 0, 2, 1, 1, m);
			for (int v = 0; v < VOICES; v++) for (const Note& n : u.notes) {
				int g = w.degree(n.semis), ax; { float mean = 0, l = 0; for (const Note& q : u.notes) { mean += q.semis * q.len; l += q.len; } ax = w.degree(mean / l); }
				int want = (m == INVERT ? 2 * ax - g : g) + w.shift[v]; bool any; float p = sounding(w.voice[v], (n.start + w.delay[v]) % u.steps, u.steps, any);
				all++; kept += any && w.degree(p) == want;
			}
		}
		std::printf("  imitation: %d%% of notes are the source's own, delayed and transposed\n", pct(kept, all));
	}
	{
		// the most it can be asked for: 128 steps, chromatic, everything up
		Tune u = tune("big", 0, 120, "0/4 3/4 7/4 5/4 8/4 7/4 3/4 2/4 0/4 3/4 7/4 5/4 8/4 7/4 3/4 2/4 0/4 3/4 7/4 5/4 8/4 7/4 3/4 2/4 0/4 3/4 7/4 5/4 8/4 7/4 3/4 2/4");
		auto t0 = std::chrono::steady_clock::now(); make(u, 4, 3, 3, 1);
		double a = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
		t0 = std::chrono::steady_clock::now(); make(T[0], 2, 2, 1, 1);
		double b = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
		std::printf("  time to write three voices: %.1f ms for 4 bars in Dorian, %.0f ms for 8 bars chromatic\n", b * 1e3, a * 1e3);
		bool ok = true;
		for (int i = 0; i < sfs::NUM_SCALES; i++) { if (i == 7) continue; Settings s; s.rhythm = R_MIXED; s.indep = .6f; s.tension = .6f; s.reseed(4); Writer w; w.write(T[2].notes, T[2].steps, 16, 4, scaleOf(i), s); for (int v = 0; v < VOICES; v++) ok &= !w.voice[v].empty(); }
		std::vector<Note> lone(1, Note{0, 16, 0.f, .8f}); Settings s; s.reseed(1); Writer w; w.write(lone, 16, 16, 4, scaleOf(1), s); ok &= w.voice[0].size() == 1;
		s.rhythm = R_FOUR; w.write(lone, 12, 12, 4, scaleOf(1), s); w.write({}, 16, 16, 4, scaleOf(1), s); ok &= w.voice[0].empty();
		check(ok, "every scale, one note, 3/4 and an empty sequence");
		ok = true;
		static const int M[6][2] = {{8, 4}, {12, 4}, {16, 4}, {20, 4}, {12, 6}, {14, 2}};
		for (int m = 0; m < 6; m++) for (int r = 0; r < R_STOPS; r++) for (int md = 0; md < MODES; md++) for (int len : {M[m][0], M[m][0] * 8, 3, 1, 23}) for (int off = 0; off < 4; off++) {
			std::vector<Note> n; for (int t = 0; t < len; t += 3) n.push_back({t, std::min(2, len - t), (float)((t * 5) % 12), .8f});
			Settings z; z.rhythm = r; z.indep = 1.f; z.tension = 1.f; z.reseed(m + r); z.mode[2] = md; if (off) z.on[off - 1] = false;
			Writer x; x.write(n, len, M[m][0], M[m][1], scaleOf(1), z);
			for (int v = 0; v < VOICES; v++) {
				ok &= x.voice[v].empty() == !z.on[v];
				std::vector<char> hit(len, 0);
				for (const Note& q : x.voice[v]) { ok &= q.start >= 0 && q.start < len && q.len >= 1 && q.len <= len; for (int u = 0; u < q.len; u++) { char& c = hit[(q.start + u) % len]; ok &= !c; c = 1; } }
			}
		}
		check(ok, "every meter, rhythm, mode and length, voices off: one note at a time, inside the loop");
	}
	if (argc > 1) {
		std::string d = argv[1]; mkdir(d.c_str(), 0755);
		FILE* js = std::fopen((d + "/rolls.json").c_str(), "w");
		std::vector<Pass> all = {{0,0,0,0,0}, {0,0,0,1,0}, {0,0,0,3,0}, {1,1,0,3,0}, {2,2,1,3,0}, {3,2,2,3,0}, {4,3,3,3,0}, {0,0,0,3,0}};
		for (const Tune& u : T) render(d, std::string(u.name) + "-simple-to-complex", u, all, js);
		render(d, "slow-rhythm-stops", T[0], {{0,1,1,3,0}, {1,1,1,3,0}, {2,1,1,3,0}, {3,1,1,3,0}, {4,1,1,3,0}}, js);
		render(d, "slow-independence-stops", T[0], {{1,0,1,3,0}, {1,1,1,3,0}, {1,2,1,3,0}, {1,3,1,3,0}}, js);
		render(d, "slow-tension-stops", T[0], {{1,2,0,3,0}, {1,2,1,3,0}, {1,2,2,3,0}, {1,2,3,3,0}}, js);
		render(d, "slow-imitation", T[0], {{0,0,0,0,0}, {1,2,1,3,IMITATE}, {1,2,1,3,INVERT}}, js);
		std::fclose(js);
	}
	std::printf(fails ? "%d FAILED\n" : "all ok\n", fails);
	return fails != 0;
}
