#pragma once
// =============================================================================
// Descant's line generator: given one looped sequence and a scale, write up to
// three more voices against it. Free of Rack.
//
// The whole loop is known in advance, so a line is not picked note by note. Each
// voice is the cheapest path through every pitch it could play at every one of
// its notes, over the closed loop (the last note leads back into the first). The
// costs are the rules of counterpoint that can be heard: how a dissonance is
// approached and left, no parallel fifths or octaves, steps before leaps, a leap
// answered by a step back, no crossing.
//
//   RHYTHM   five stops: the source's own rhythm; two notes against one; four
//            against one; notes tied over the beat; all of these mixed
//   INDEP    0 follows the source's shape, 0.5 moves against it, 1 has a shape
//            of its own
//   TENSION  0 consonant only, 0.5 dissonance in passing, 1 dissonance on the
//            beat, resolved by step
//
// Each has named stops (the tables below), so a setting can be read and returned to.
//
// A line depends on the source, the scale, the three settings and the seeds, and
// on nothing that was played before: setting a control back brings the old line
// back exactly. There is one seed per beat, so a line can change in one place.
//
// The voices are written outside in, as they are on paper: 1 above the source, 2
// the bass, 3 between them, each hearing the source and the voices before it.
// =============================================================================
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace descant {

static const int VOICES = 3;
static const int MAXSTEP = 160;       // 8 bars of 5/4 in sixteenths
static const int MAXCELL = MAXSTEP / 2 + 1;

enum { R_SAME, R_TWO, R_FOUR, R_TIED, R_MIXED, R_STOPS };
static const int I_STOPS = 4, T_STOPS = 4;
static const float INDEP_STOP[I_STOPS] = {0.f, 0.25f, 0.5f, 1.f};
static const float TENSION_STOP[T_STOPS] = {0.f, 0.5f, 0.75f, 1.f};

struct Note { int start, len; float semis, vel; };        // semis from the root
struct Scale { float iv[32]; int n; float period; };      // in order, inside one period

enum Mode { FREE, IMITATE, INVERT, MODES };
struct Settings {
	int rhythm = R_SAME;
	float indep = 0.f, tension = 0.f;
	int mode[VOICES] = {FREE, FREE, FREE};
	bool on[VOICES] = {true, true, true};       // off, a voice is not written, and the others do not hear it
	uint32_t seed[VOICES][MAXCELL] = {};        // one for every beat
	void reseed(uint32_t s);
};

static inline uint32_t mix(uint32_t h) {
	h ^= h >> 16; h *= 0x7feb352dU; h ^= h >> 15; h *= 0x846ca68bU; h ^= h >> 16;
	return h;
}
static inline float draw(uint32_t seed, uint32_t a, uint32_t b = 0, uint32_t c = 0) {
	return (mix(mix(mix(mix(seed + 0x9e3779b9U) ^ (a + 0x51ed270bU)) ^ (b + 0xa3b1956U)) ^ (c + 0x3c6ef372U)) >> 8) / 16777216.f;
}
inline void Settings::reseed(uint32_t s) {
	for (int v = 0; v < VOICES; v++)
		for (int b = 0; b < MAXCELL; b++) seed[v][b] = mix(s * 977u + v * 131u + 1u);
}
static inline float lerp(float a, float b, float x) { return a + (b - a) * std::min(1.f, std::max(0.f, x)); }

// ── intervals ────────────────────────────────────────────────────────────────
static inline float foldIv(float semis) { float x = std::fmod(semis, 12.f); return x < 0.f ? x + 12.f : x; }
// 0 consonant, 1 harsh. Read between semitones for scales that have such steps.
static inline float dissonance(float semis, bool againstBass) {
	static const float D[13] = {0.f, 1.f, 0.7f, 0.f, 0.f, 0.f, 0.8f, 0.f, 0.f, 0.f, 0.6f, 0.95f, 0.f};
	float x = foldIv(semis);
	int i = (int)x;
	float d = D[i] + (D[i + 1] - D[i]) * (x - i);
	if (againstBass && std::fabs(x - 5.f) < 0.5f) d = std::max(d, 0.5f);    // a fourth over the bass
	return d;
}
static inline bool isPerfect(float semis, int& which) {
	float x = foldIv(semis);
	if (x < 0.35f || x > 11.65f) { which = 0; return true; }
	if (std::fabs(x - 7.f) < 0.35f) { which = 7; return true; }
	return false;
}

class Writer {
public:
	std::vector<Note> source, voice[VOICES];
	std::vector<int> chordRoot;                 // a degree for every half bar

	void write(const std::vector<Note>& src, int steps, int barSteps, int beatSteps, const Scale& sc, const Settings& st) {
		source = src; L = std::min(steps, MAXSTEP); bar = barSteps; beat = beatSteps; S = sc; P = st;
		for (int v = 0; v < VOICES; v++) { voice[v].clear(); lineOf[v] = -1; }
		heard.clear();
		if (source.empty() || L < 1 || S.n < 1) return;
		hear(source);
		float w = 0.f; mean = 0.f;
		for (const Note& n : source) { mean += n.semis * n.len; w += n.len; }
		mean /= w;
		harmonise();
		for (int v = 0; v < VOICES; v++) if (P.on[v]) { line(v); if (!voice[v].empty()) { lineOf[v] = (int)heard.size(); hear(voice[v]); } }
	}

	float metric(int t) const {
		int b = t % bar;
		if (b == 0) return 1.f;
		if (b % seg() == 0) return 0.8f;
		if (beat == 2) return b == 4 || b == 8 ? 0.6f : b % 2 == 0 ? 0.3f : 0.1f;      // 7/8 as 2 + 2 + 3
		if (b % beat == 0) return 0.6f;
		return b % 2 == 0 ? 0.3f : 0.1f;
	}
	float pitch(int deg) const {
		int o = (int)std::floor((float)deg / S.n);
		return S.iv[deg - o * S.n] + o * S.period;
	}
	int degree(float semis) const {
		int o = (int)std::floor(semis / S.period), best = 0; float e = 1e9f;
		for (int d = (o - 1) * S.n; d < (o + 2) * S.n; d++)
			if (std::fabs(pitch(d) - semis) < e) { e = std::fabs(pitch(d) - semis); best = d; }
		return best;
	}
	bool chordTone(int deg, int t) const {
		int r = chordRoot[(t / seg()) % chordRoot.size()], k = modn(deg);
		return k == modn(r) || k == modn(r + third(r)) || k == modn(r + fifth(r));
	}

private:
	int L = 0, bar = 16, beat = 4; int lineOf[VOICES] = {-1, -1, -1}; Scale S = {}; Settings P; float mean = 0.f;
	// what is sounding at each step, per line heard so far, and where notes begin
	struct Line { float at[MAXSTEP]; bool on[MAXSTEP], sounds[MAXSTEP]; float before[MAXSTEP]; };
	std::vector<Line> heard;

	int seg() const { return bar % 8 == 0 ? 8 : beat == 6 ? 6 : bar; }
	int modn(int d) const { return ((d % S.n) + S.n) % S.n; }
	// the degree nearest a third or a fifth above, whatever the scale
	int above(int r, float want) const {
		int best = 1; float e = 1e9f;
		for (int k = 1; k < S.n; k++) { float x = std::fabs(pitch(r + k) - pitch(r) - want); if (x < e) { e = x; best = k; } }
		return best;
	}
	int third(int r) const { return above(r, 3.5f); }
	int fifth(int r) const { return above(r, 7.f); }

	void hear(const std::vector<Note>& ns) {
		Line l;
		for (int t = 0; t < L; t++) { l.on[t] = l.sounds[t] = false; l.at[t] = l.before[t] = 0.f; }
		for (const Note& n : ns) {
			if (n.start >= L) continue;
			l.on[n.start] = true;
			for (int t = n.start; t < n.start + n.len; t++) { l.at[t % L] = n.semis; l.sounds[t % L] = true; }
		}
		// the pitch a rest follows, so a line's direction can be read across it
		float last = 0.f; bool any = false;
		for (int t = 0; t < 2 * L; t++) {
			int u = t % L;
			if (l.on[u] && any) l.before[u] = last;
			if (l.sounds[u]) { last = l.at[u]; any = true; }
			else l.at[u] = last;
		}
		heard.push_back(l);
	}

	// One chord a half bar, from the scale, chosen over the closed loop for how well
	// it fits the source and for how the roots move. The voices lean on it, which is
	// what makes three of them agree about where the music is going.
	void harmonise() {
		int M = std::max(1, (L + seg() - 1) / seg()), n = S.n;
		std::vector<float> fit(M * n, 0.f);
		chordRoot.assign(M, 0);
		for (int m = 0; m < M; m++)
			for (int r = 0; r < n; r++) {
				float c = 0.f;
				chordRoot[m] = r;
				for (int t = m * seg(); t < std::min(L, (m + 1) * seg()); t++)
					if (heard[0].sounds[t] && !chordTone(degree(heard[0].at[t]), t)) c += heard[0].on[t] ? 0.3f + metric(t) : 0.25f;
				float q = pitch(r + fifth(r)) - pitch(r);
				if (std::fabs(q - 7.f) > 0.6f) c += 2.f;                   // no true fifth
				if (m == 0 && r != 0) c += 0.8f;
				c += 0.35f * draw(P.seed[0][0], 77, r);
				fit[m * n + r] = c;
			}
		auto move = [&](int a, int b) {
			if (a == b) return 0.7f;
			float x = foldIv(pitch(b) - pitch(a));
			if (std::fabs(x - 5.f) < 0.6f) return 0.f;                      // down a fifth
			if (std::fabs(x - 7.f) < 0.6f) return 0.25f;
			return x < 2.6f || x > 9.4f ? 0.3f : 0.45f;
		};
		float best = 1e18f; std::vector<int> keep(M, 0);
		for (int s = 0; s < n; s++) {
			std::vector<float> d(n, 1e18f), e(n); std::vector<int> back(M * n, 0);
			d[s] = fit[s];
			for (int m = 1; m < M; m++) {
				for (int b = 0; b < n; b++) {
					e[b] = 1e18f;
					for (int a = 0; a < n; a++) { float c = d[a] + move(a, b); if (c < e[b]) { e[b] = c; back[m * n + b] = a; } }
					e[b] += fit[m * n + b];
				}
				d = e;
			}
			for (int b = 0; b < n; b++) {
				float c = d[b] + (M > 1 ? move(b, s) : 0.f);
				if (c < best) { best = c; int x = b; for (int m = M - 1; m >= 0; m--) { keep[m] = x; x = back[m * n + x]; } }
			}
		}
		chordRoot = keep;
	}

	// ── rhythm ──
	// Per beat, a ladder of densities. Against a held note a voice adds, against a
	// run it thins, so the lines trade places instead of doubling. Draws are by
	// position in the bar, so a figure comes back in every bar and is heard as one;
	// the last bar draws its own.
	void rhythm(int v, std::vector<Note>& out) {
		const Line& src = heard[0];
		int beats = (L + beat - 1) / beat, perBar = std::max(1, bar / beat), R = P.rhythm;
		std::vector<char> on(L, 0), quiet(L, 0);
		for (int t = 0; t < L; t++) { on[t] = src.on[t]; quiet[t] = !src.sounds[t]; }
		for (int b = 0; b < beats && R != R_SAME; b++) {
			uint32_t sd = P.seed[v][b];
			int where = b % perBar + (L > bar && b >= beats - perBar ? 100 : 0);
			int t0 = b * beat, n = 0;
			for (int t = t0; t < std::min(L, t0 + beat); t++) n += src.on[t];
			// how far up the ladder: the first two stops are nearly even, so that they
			// sound like what they are called
			float d = draw(sd, 1, where);
			int lvl = 0;
			if (R == R_TWO) lvl = d < 0.88f ? 1 : 0;
			else if (R == R_FOUR) lvl = d < 0.65f ? 3 : 2;
			else if (R == R_TIED) lvl = d < 0.8f ? 1 : d < 0.9f ? 2 : 0;
			else lvl = std::min(3, (int)(d * 3.4f + 0.4f));
			// one line runs at a time, a different one from bar to bar
			bool rest = false;
			if (R == R_FOUR || R == R_MIXED) {
				int who[VOICES], k = 0;
				for (int o = 0; o < VOICES; o++) if (P.on[o] && P.mode[o] == FREE) who[k++] = o;
				int first = (int)(draw(P.seed[0][0], 8) * 2.99f);
				rest = k > 1 && who[(b / perBar + first) % k] != v;
			}
			if (rest) lvl = std::min(lvl, R == R_MIXED && draw(sd, 6, where) < 0.4f ? 2 : 1);
			if (!lvl) continue;
			// a beat's onsets, step 0 first, in fours; six steps read as two threes
			static const char* const PAT[5] = {"....", "x...", "x.x.", "x.xx", "xxxx"};
			static const char* const RICH[5] = {"x.xx", "xxx.", "xxxx", "x..x", ".xx."};
			static const char* const PAT6[5] = {"......", "x.....", "x..x..", "x.x.x.", "xxxxxx"};
			static const char* const RICH6[5] = {"x.xx.x", "xxxx..", "x..xxx", "x.x..x", "..xx.x"};
			static const char* const PAT2[5] = {"..", "x.", "xx", "xx", "xx"};
			const char* const* pat = beat == 6 ? PAT6 : beat == 2 ? PAT2 : PAT;
			const char* p;
			bool run = beat == 2 ? n >= 2 : n >= 3;
			if (run) p = pat[lvl == 1 && beat != 2 ? 2 : 1];
			else {
				int k = std::min(n + lvl, 4);
				if (rest && R == R_FOUR) k = std::max(n, 1);
				if (R == R_TWO || R == R_TIED) k = std::min(k, 2);
				p = R == R_MIXED && k >= 3 && beat != 2 ? (beat == 6 ? RICH6 : RICH)[(int)(draw(sd, 3, where) * 4.99f)] : pat[k];
			}
			for (int i = 0; i < beat && t0 + i < L; i++) { on[t0 + i] = p[i] == 'x'; quiet[t0 + i] = false; }
			// a breath: a weak beat left empty
			if ((R == R_FOUR || R == R_MIXED) && metric(t0) < 0.7f && draw(sd, 4, where) < (R == R_MIXED ? 0.2f : 0.08f))
				for (int i = 0; i < beat && t0 + i < L; i++) { on[t0 + i] = 0; quiet[t0 + i] = i >= beat / 2 || quiet[(t0 + L - 1) % L]; }
		}
		// ties over a beat: the note before is kept, and the voice moves late
		if (R >= R_TIED) for (int b = 1; b < beats; b++) {
			int t = b * beat, late = beat == 6 ? 3 : beat == 2 ? 1 : 2;
			if (t + late >= L || quiet[t - 1]) continue;
			float strong = metric(t) >= 0.7f ? 0.85f : 0.35f;
			if (draw(P.seed[v][b], 5, b % perBar) < strong * (R == R_TIED ? 1.f : 0.4f)) {
				for (int i = 0; i < late; i++) { on[t + i] = 0; quiet[t + i] = 0; }
				on[t + late] = 1;
			}
		}
		if (std::find(on.begin(), on.end(), 1) == on.end()) on[0] = 1;
		for (int t = 0; t < L; t++) {
			if (!on[t]) continue;
			int n = 1;
			while (n < L && !on[(t + n) % L] && !quiet[(t + n) % L]) n++;
			out.push_back({t, n, 0.f, 0.f});
		}
	}

	// ── pitch ──
	struct Cand { int deg; float semis; };
	std::vector<Cand> cand; std::vector<Note> ns;
	std::vector<float> node, atk, sus, want;   // per note and candidate
	std::vector<float> stepCost;               // per note and pair: note i-1 to note i
	int C = 0, N = 0, V = 0;

	bool isStep(int a, int b) const {
		return S.n >= 12 ? std::fabs(cand[a].semis - cand[b].semis) < 2.6f && a != b : std::abs(cand[a].deg - cand[b].deg) == 1;
	}
	float leap(int a, int b) const {
		static const float M[14] = {1.1f, 0, 0, 0.45f, 0.5f, 1.1f, 4.f, 1.3f, 2.4f, 2.4f, 5.f, 5.5f, 1.9f, 7.f};
		int x = (int)std::lround(std::fabs(cand[a].semis - cand[b].semis));
		float c = isStep(a, b) ? 0.f : M[std::min(x, 13)];
		return V == 1 && x >= 5 && x != 6 ? c * 0.5f : c;                // a bass may leap
	}
	// what it costs to have played b, coming from a and going on to c
	float treat(int i, int a, int b, int c) const {
		float T = P.tension, k = 0.f, d = atk[i * C + b], h = sus[i * C + b];
		bool in = isStep(a, b), out = isStep(b, c), down = c < b;
		if (d > 0.05f) {
			bool strong = metric(ns[i].start) >= 0.55f;
			if (!strong) k += d * (in && out ? lerp(26.f, 0.1f, std::sqrt(T * 2.f)) : lerp(34.f, 3.f, std::sqrt(T)));
			else k += d * (out ? lerp(36.f, 4.f, std::sqrt(T * 2.f)) + lerp(0.f, -6.5f, T * 2.f - 1.f) : lerp(40.f, 8.f, std::sqrt(T)));
		}
		if (h > 0.05f)                                                      // another line moved against it
			k += h * (out && down ? lerp(24.f, -2.f, std::sqrt(T * 1.6f)) : out ? lerp(28.f, 2.f, std::sqrt(T)) : lerp(34.f, 6.f, std::sqrt(T)));
		int x = std::abs(cand[a].deg - cand[b].deg);
		if (x > 2 && !(out && (c - b) * (b - a) < 0)) k += (c - b) * (b - a) > 0 && std::abs(cand[c].deg - cand[b].deg) > 1 ? 2.2f : 0.7f;
		if (a == c && a != b) k += 0.45f;                                   // back and forth
		if (a == b && b == c) k += 1.2f;
		return k;
	}

	void line(int v) {
		V = v; ns.clear(); cand.clear();
		static const float OFF[VOICES] = {8.f, -15.f, -6.f}, SPAN[VOICES] = {9.f, 9.f, 7.f};
		float centre = mean + OFF[v], span = SPAN[v] + (P.mode[v] == FREE ? 0.f : 5.f);
		for (int d = degree(centre - span); d <= degree(centre + span); d++) cand.push_back({d, pitch(d)});
		C = (int)cand.size();
		std::vector<int> goal;                                             // the degree an imitation asks for
		if (P.mode[v] == FREE) rhythm(v, ns); else imitate(v, centre, goal);
		N = (int)ns.size();
		if (!N) return;
		bool bass = v == 1;

		node.assign(N * C, 0.f); atk.assign(N * C, 0.f); sus.assign(N * C, 0.f); stepCost.assign(N * C * C, 0.f);
		float I = P.indep, follow = std::max(0.f, 1.f - 2.f * I), against = 1.f - std::fabs(2.f * I - 1.f), own = std::max(0.f, 2.f * I - 1.f);
		if (!goal.empty()) follow = against = own = 0.f;
		uint32_t s0 = P.seed[v][0];
		for (int i = 0; i < N; i++) {
			int t = ns[i].start; float m = metric(t);
			// its own shape: one arch over the loop and a smaller one over it
			float ph = (float)t / L, sh = 0.65f * std::sin(6.2831853f * (ph + draw(s0, 20))) + 0.35f * std::sin(6.2831853f * (2.f * ph + draw(s0, 21)));
			for (int c = 0; c < C; c++) {
				float p = cand[c].semis, k = 0.f, a = 0.f, s = 0.f;
				for (size_t o = 0; o < heard.size(); o++) {
					const Line& l = heard[o];
					// whether the pair has the bottom of the texture in it
					bool low = bass || (int)o == lineOf[1];
					if (l.sounds[t]) {
						float q = l.at[t], x = p - q;
						a = std::max(a, dissonance(x, low && (bass ? x < 0.f : x > 0.f)));
						if (std::fabs(x) < 0.35f) k += 3.f + 2.f * (1.f - m);
						if (o == 0 && v == 0 && x < 0.f) k += 3.f;
						if (o == 0 && v > 0 && x > 0.f) k += 3.f;
						if ((int)o == lineOf[1] && x < 0.f) k += 6.f;
						int w; if (isPerfect(x, w) && w == 0 && !(bass && m >= 0.8f)) k += 0.8f;
					}
					for (int u = t + 1; u < t + ns[i].len; u++)
						if (l.on[u % L]) {
							float y = p - l.at[u % L], mu = metric(u % L);
							s = std::max(s, dissonance(y, low && (bass ? y < 0.f : y > 0.f)) * (mu >= 0.55f ? 1.f : 0.45f));
						}
				}
				atk[i * C + c] = a; sus[i * C + c] = s;
				if (!chordTone(cand[c].deg, t)) k += (m >= 0.55f ? 2.6f * m : 0.35f) * lerp(1.f, 0.35f, P.tension) * (goal.empty() ? 1.f : 0.3f);
				else if (m >= 0.55f) {
					int r = chordRoot[(t / seg()) % chordRoot.size()], g = modn(cand[c].deg);
					if (bass) k += g == modn(r) ? 0.f : (g == modn(r + third(r)) ? 0.7f : 2.f) * m;
					else {                                                 // a note of the chord nobody has yet
						bool have = false;
						for (size_t o = 0; o < heard.size(); o++) have |= heard[o].sounds[t] && modn(degree(heard[o].at[t])) == g;
						if (have) k += 0.6f;
					}
				}
				float off = (p - centre) / SPAN[v];
				k += (goal.empty() ? 1.6f : 0.2f) * off * off * off * off;
				k += own * 0.45f * std::fabs(p - centre - sh * SPAN[v] * 0.8f);
				if (!goal.empty()) k += cand[c].deg == goal[i] ? 0.f : 7.f + 2.f * std::min(4, std::abs(cand[c].deg - goal[i]));
				k += 1.1f * draw(P.seed[v][t / beat], 30, t, cand[c].deg + 512);
				node[i * C + c] = k;
			}
		}
		for (int i = 0; i < N; i++) {
			int h = (i + N - 1) % N, t = ns[i].start, tp = ns[h].start;
			int gap = ((t - tp + L) % L) - ns[h].len;
			for (int a = 0; a < C; a++)
				for (int b = 0; b < C; b++) {
					float k = leap(a, b) * (gap > 0 ? 0.5f : 1.f), pa = cand[a].semis, pb = cand[b].semis;
					for (size_t o = 0; o < heard.size(); o++) {
						const Line& l = heard[o];
						if (!l.sounds[t]) continue;
						float qb = l.at[t], qa = l.at[tp];
						// a line that moved again on its way is compared with its last note
						float ql = l.on[t] ? l.before[t] : qa;
						bool both = a != b && std::fabs(qb - ql) > 0.1f && l.on[t];
						int w1, w2;
						bool same = (pb - pa) * (qb - ql) > 0.f;
						if (both && isPerfect(pb - qb, w2)) {
							if ((l.sounds[tp] && isPerfect(pa - qa, w1) && w1 == w2) || (isPerfect(pa - ql, w1) && w1 == w2)) k += 30.f;
							else if (same && !isStep(a, b)) k += 1.6f;
						}
						if (o == 0) {
							float ds = qb - qa;
							bool moved = std::fabs(ds) > 0.1f;
							if (follow > 0.f) {
								int want = degree(qb) - degree(qa), got = cand[b].deg - cand[a].deg;
								k += follow * (moved ? 0.7f * std::min(4, std::abs(want - got)) + ((pb - pa) * ds > 0.f ? 0.f : 1.4f) : 0.f);
							}
							if (against > 0.f && moved) k += against * ((pb - pa) * ds < 0.f ? 0.f : a == b ? 0.9f : 2.2f);
						}
					}
					stepCost[(i * C + a) * C + b] = k;
				}
		}

		// The cheapest closed loop, looking at three notes at a time. Three laps find
		// where a loop settles; a fourth is made to end on the pair it started from.
		std::vector<int> path;
		if (N == 1) {
			int b = 0;
			for (int c = 1; c < C; c++) if (node[c] + 9.f * (atk[c] + sus[c]) < node[b] + 9.f * (atk[b] + sus[b])) b = c;
			path.assign(1, b);
		}
		else {
			std::vector<int> p = run(-1, -1, 3 * N);
			int a = p[N], b = p[N + 1];                                      // p[k] is note k - 1
			p = run(a, b, N + 1);
			path.assign(p.begin() + 1, p.begin() + 1 + N);                  // notes 0 .. N-1
		}
		for (int i = 0; i < N; i++) {
			ns[i].semis = cand[path[i]].semis;
			ns[i].vel = 0.5f + 0.22f * metric(ns[i].start) + 0.08f * draw(P.seed[v][ns[i].start / beat], 40, ns[i].start);
		}
		voice[v] = ns;
	}

	// Notes N-1, 0, 1, 2 ... `count` + 1 of them in all, begun and ended on (a0, b0)
	// when those are given. Returned from note N-1 on.
	std::vector<int> run(int a0, int b0, int count) {
		const float INF = 1e18f;
		std::vector<float> d(C * C, INF), e(C * C);
		std::vector<uint8_t> back((size_t)(count + 1) * C * C, 0);
		for (int a = 0; a < C; a++)
			for (int b = 0; b < C; b++)
				if (a0 < 0 || (a == a0 && b == b0)) d[a * C + b] = node[b] + stepCost[a * C + b];
		for (int j = 1; j < count; j++) {                                   // j: the note being added
			int i = j % N, h = (j - 1) % N;
			std::fill(e.begin(), e.end(), INF);
			for (int a = 0; a < C; a++)
				for (int b = 0; b < C; b++) {
					float x = d[a * C + b];
					if (x >= INF) continue;
					for (int c = 0; c < C; c++) {
						float y = x + treat(h, a, b, c) + stepCost[(i * C + b) * C + c] + node[i * C + c];
						if (y < e[b * C + c]) { e[b * C + c] = y; back[(size_t)j * C * C + b * C + c] = (uint8_t)a; }
					}
				}
			d.swap(e);
		}
		int a = a0, b = b0;
		if (a0 < 0) { int k = (int)(std::min_element(d.begin(), d.end()) - d.begin()); a = k / C; b = k % C; }
		std::vector<int> p(count + 1);
		p[count] = b; p[count - 1] = a;
		for (int j = count - 1; j >= 1; j--) { int x = back[(size_t)j * C * C + p[j] * C + p[j + 1]]; p[j - 1] = x; }
		return p;
	}

	// The source again, later and at another pitch, or upside down. Every delay and
	// transposition is tried and the one that sounds best against what is there is
	// kept; the notes that still clash are moved by the search like any others.
	void imitate(int v, float centre, std::vector<int>& goal) {
		int unit = beat == 2 ? 2 : beat;
		std::vector<Note> s = source; float best = 1e18f; int bd = unit, bk = 0;
		bool inv = P.mode[v] == INVERT;
		int axis = degree(mean), base = degree(centre) - axis;
		for (int d = unit; d <= std::max(unit, L / 2); d += unit)
			for (int k = base - 3; k <= base + 3; k++) {
				float c = 0.4f * std::abs(k - base) + 0.6f * draw(P.seed[v][0], 50, d, k + 512);
				if (d % bar == 0) c -= 1.5f;
				if (d * 2 < bar) c += 2.5f;                                 // too soon to be heard as an answer
				for (int o = 0; o < v; o++) if (P.mode[o] != FREE && delay[o] == d) c += 6.f;
				for (const Note& n : s) {
					int g = degree(n.semis); g = (inv ? 2 * axis - g : g) + k;
					for (int u = n.start; u < n.start + n.len; u++)
						for (const Line& l : heard) {
							int t = (u + d) % L;
							if (l.sounds[t] && (u == n.start || l.on[t])) c += dissonance(pitch(g) - l.at[t], false) * (0.2f + metric(t)) + (std::fabs(pitch(g) - l.at[t]) < 0.3f ? 0.8f : 0.f);
						}
				}
				if (c < best) { best = c; bd = d; bk = k; }
			}
		for (Note& n : s) n.start = (n.start + bd) % L;
		std::vector<int> ix(s.size());
		for (size_t i = 0; i < ix.size(); i++) ix[i] = (int)i;
		std::sort(ix.begin(), ix.end(), [&](int a, int b) { return s[a].start < s[b].start; });
		for (int i : ix) {
			int g = degree(s[i].semis);
			ns.push_back(s[i]); goal.push_back((inv ? 2 * axis - g : g) + bk);
		}
		delay[v] = bd; shift[v] = bk;
	}
public:
	int delay[VOICES] = {}, shift[VOICES] = {};    // what an imitating voice settled on
};

} // namespace descant
