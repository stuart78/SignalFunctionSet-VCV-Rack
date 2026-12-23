// =============================================================================
// Shruti engine: free reeds blown by a hand-pumped bellows. Free of Rack.
//
// Three parts. The AIR: a hand pushes a pump board, a one-way valve lets the air
// into a sprung reservoir, and the reeds let it out, so more open valves empty
// it sooner. The REEDS: a brass tongue swings through a slot in its frame and
// uncovers it twice a cycle; what is heard is the change in the air flow through
// that slot. The BOX: a wooden case, a few broad resonances and a lid.
//
// Reed figures from J. P. Cottingham's measurements of harmonium-type reeds
// (threshold about 0.2 kPa, normal playing pressure about 0.8 kPa, a nearly
// sinusoidal tongue whose swing hardly changes above threshold, pitch falling
// about linearly with pressure). Air volumes, box resonances and speech times
// are ESTIMATES. Design: docs/shruti-design.md.
//
// Measured and rendered by tools/shruti-proto.cpp.
// =============================================================================
#pragma once
#include "free-reed.hpp"

namespace shruti {
using namespace freereed;

static const int NV = 13;               // valves: an octave and its top note
static const int NBANK = 2;             // male, female
static const int NPER = 2;              // reeds per note
static const int NR = NV * NBANK * NPER;
static const float KNOCK = 1.9f;        // the knock's level against the reeds'
static const float P_JOLT = 0.9f;       // kPa: the hardest tap, in the middle of the board

struct Controls {
	float push = 0.f;           // the hand on the pump board, 0 .. 1.25
	bool letOut = false;        // nobody is pumping: the reservoir is emptied
	float intake = 0.f;         // how fast the board is drawing air in, 0 .. 1 (noise only)
	float stroke = 0.75f;       // how hard it pushes, 0 .. 1
	float reservoir = 0.5f;     // 0 .. 1
	float steady = 0.f;         // kPa added in parallel with the pump
	float tone = 0.6f;          // 0 lid closed .. 1 open
	float air = 0.3f;           // 0 .. 1
	float detune = 3.f;         // cents
	float root = 0.f;           // semitones above C
	int bank = 0;               // 0 male, 1 female, 2 both
	int perNote = 1;            // 1 or 2 reeds
	bool just = false;
	bool open[NV] = {};
	float release = 0.5f;       // seconds a note takes to fall 40 dB once its valve is let go
	float knock = 1.f, jolt = 1.f;        // the two halves of a tap, 0 .. 1
	float squeeze = 0.f;        // kPa a hand on the reservoir's board adds while there is air behind it
};

// ── a tap on the front board ──
// The board is a thin plank with cloth round its edge, so a finger rings its bending
// modes: sin(m pi x) sin(n pi y) at the spot it lands on. Wood bends less along
// the grain than across it, hence the two constants. The sizes are those of an
// ordinary box (32 x 22 cm, 6 mm teak); the losses are ESTIMATES.
static const int NKM = 12, NTAP = 4;
struct Board {
	struct Hit { float t = 1.f, len = 1.f, force = 0.f, g[NKM] = {}; };
	float f[NKM], out[NKM], re[NKM] = {}, im[NKM] = {}, c[NKM], s[NKM];
	int m[NKM], n[NKM];
	Hit hit[NTAP];
	int next = 0;
	float sr = 48000.f, tighten = 1.f, pan = 0.f;
	bool ringing = false;
	Board() {
		static const int M[NKM] = {1, 1, 2, 2, 1, 2, 3, 3, 3, 4, 4, 5}, N[NKM] = {1, 2, 1, 2, 3, 3, 1, 2, 3, 1, 3, 2};
		for (int i = 0; i < NKM; i++) {
			m[i] = M[i]; n[i] = N[i];
			float a = 113.f * M[i] * M[i], b = 73.f * N[i] * N[i];
			f[i] = std::sqrt(a * a + b * b + 0.7f * a * b);
			// halves moving against each other are heard less, and a small board is a
			// poor radiator of its lowest notes
			out[i] = ((M[i] & 1) && (N[i] & 1) ? 1.f : 0.5f) * f[i] / 500.f;
		}
		tune();
	}
	void tune() {
		for (int i = 0; i < NKM; i++) {
			float fi = f[i] * (i == 0 ? tighten : 1.f);
			float t60 = 0.03f + 2.2f / (0.09f * fi);
			float r = fi < 0.45f * sr ? std::exp(-6.908f / (t60 * sr)) : 0.f, w = 2.f * (float)M_PI * fi / sr;
			c[i] = r * std::cos(w); s[i] = r * std::sin(w);
		}
	}
	// x and y are 0 .. 1 across the board, `air` how full the box is behind it
	void strike(float vel, float x, float y, float air) {
		// less air behind the board is a stiffer spring for its lowest mode
		float t = 1.f + 0.18f * (1.f - clampf(air, 0.f, 1.f));
		if (t != tighten) { tighten = t; tune(); }
		float edge = clampf(std::max(std::fabs(2.f * x - 1.f), std::fabs(2.f * y - 1.f)), 0.f, 1.f);
		Hit& h = hit[next]; next = (next + 1) % NTAP;
		// a harder tap is a shorter one, and the board gives less near its edge
		h.len = 0.0021f * (1.f - 0.5f * edge) / std::pow(std::max(0.05f, vel), 0.2f);
		h.force = vel * (1.f - 0.1f * edge); h.t = 0.f;
		x = 0.08f + 0.84f * x; y = 0.08f + 0.84f * y;    // cloth does not hold the rim still
		for (int i = 0; i < NKM; i++) h.g[i] = std::sin((float)M_PI * m[i] * x) * std::sin((float)M_PI * n[i] * y);
		pan = 0.35f * (2.f * x - 1.f);
		ringing = true;
	}
	// adds one block of the knock to l and r
	void render(float* l, float* r, int count, float gain) {
		if (!ringing) return;
		float e = 0.f, dt = 1.f / sr, gl = gain * (1.f - pan), gr = gain * (1.f + pan);
		for (int k = 0; k < count; k++) {
			float drive[NKM] = {};
			for (int j = 0; j < NTAP; j++) {
				Hit& h = hit[j];
				if (h.t >= 1.f) continue;
				float F = h.force * (1.f - std::cos(2.f * (float)M_PI * h.t)) * dt / h.len;
				for (int i = 0; i < NKM; i++) drive[i] += F * h.g[i];
				h.t += dt / h.len; e = 1.f;
			}
			float y = 0.f;
			for (int i = 0; i < NKM; i++) {
				float a = re[i] * c[i] - im[i] * s[i] + drive[i], b = re[i] * s[i] + im[i] * c[i];
				re[i] = a; im[i] = b;
				y += out[i] * a;
			}
			l[k] += gl * y; r[k] += gr * y;
		}
		for (int i = 0; i < NKM; i++) e += re[i] * re[i] + im[i] * im[i];
		if (e < 1e-10f) { ringing = false; std::memset(re, 0, sizeof(re)); std::memset(im, 0, sizeof(im)); }
	}
};

struct Engine : Air {
	float sr = 48000.f;
	Reed reed[NR];
	Controls C;

	float squeeze = 0.f;
	Board wood;
	float jolt = 0.f, joltTo = 0.f;       // kPa a tap adds: as it is now, and what it rises toward
	float valve[NV] = {};       // how far each is open
	float level[NV] = {};       // how strongly each note sounds, for the drawing
	float norm = 1.f, two = 1.f;          // two reeds on a note are each a little quieter
	bool wasOpen[NV] = {};
	float tick = 0.f, tickEnv = 0.f;

	// the box
	Peak pk[2][3];
	float hp[2] = {}, lp1[2] = {}, lp2[2] = {}, lpF = -1.f, lpG = 0.f;
	float nz1 = 0.f, nz2 = 0.f, nGain = 0.f;
	uint32_t rng = 0x1F123BB5u;
	float outBuf[2][BLOCK] = {};
	int pos = BLOCK;
	const Tables* T = nullptr;

	Engine() {
		T = &tables();
		for (int v = 0; v < NV; v++) for (int b = 0; b < NBANK; b++) for (int k = 0; k < NPER; k++) {
			Reed& r = reed[idx(v, b, k)];
			uint32_t h = (uint32_t)(v * 131 + b * 17 + k * 7 + 5);
			r.thr = P_ON * (1.f + 0.35f * hash11(h * 3 + 1));
			r.vary = hash11(h * 5 + 2);
			r.gain = std::pow(10.f, 0.06f * hash11(h * 7 + 3));
			r.ph = 0.5f + 0.5f * hash11(h * 11 + 4);
			// the reeds stand side by side across the box
			float x = 0.55f * ((float)v / (NV - 1) * 2.f - 1.f) + 0.08f * hash11(h * 13);
			float th = (x + 1.f) * 0.25f * (float)M_PI;
			r.panL = std::cos(th); r.panR = std::sin(th);
		}
		setSampleRate(48000.f);
	}
	static int idx(int v, int b, int k) { return (v * NBANK + b) * NPER + k; }

	void setSampleRate(float s) {
		sr = s;
		wood.sr = s; wood.tune();
		// a small wooden box, heard a little differently from either side
		static const float F[3] = {430.f, 1150.f, 2700.f}, Q[3] = {1.3f, 1.8f, 1.8f}, G[3] = {4.f, 5.f, 4.f};
		for (int c = 0; c < 2; c++) for (int i = 0; i < 3; i++)
			pk[c][i].set(F[i] * (c ? 1.05f : 0.96f), Q[i], G[i], sr);
		lpF = -1.f;
		for (int i = 0; i < NR; i++) reed[i].f = 0.f;     // tables chosen again
	}
	void reset() {
		empty();
		squeeze = jolt = joltTo = 0.f;
		for (int i = 0; i < NR; i++) { reed[i].E = reed[i].amp = reed[i].ping = 0.f; reed[i].live = false; }
		std::memset(valve, 0, sizeof(valve));
	}

	// the frequency of a valve's reed at no pressure, before its own detuning
	float valveHz(int v, int bank) const {
		float base = 130.8128f * std::exp2(C.root / 12.f + bank);
		return base * (C.just ? JUST[v] : std::exp2(v / 12.f));
	}
	// A finger on the front board: it knocks on the wood, and squeezes the air
	// behind it. vel, x and y are 0 .. 1, x and y across the board.
	void tap(float vel, float x, float y) {
		vel = clampf(vel, 0.f, 1.f); x = clampf(x, 0.02f, 0.98f); y = clampf(y, 0.02f, 0.98f);
		if (vel <= 0.f) return;
		wood.strike(vel, x, y, V / Vmax);
		float edge = std::max(std::fabs(2.f * x - 1.f), std::fabs(2.f * y - 1.f));
		joltTo = std::max(joltTo, P_JOLT * C.jolt * vel * (1.f - 0.6f * edge));
	}

	void render() {
		const float dt = BLOCK / sr, invB = 1.f / BLOCK;
		// ── the air ──
		squeeze += (clampf(C.squeeze, 0.f, 1.f) - squeeze) * (1.f - std::exp(-dt / 0.012f));
		// a tap is there in 4 ms and gone in about 100
		joltTo *= std::exp(-dt / 0.045f);
		jolt += (joltTo - jolt) * (1.f - std::exp(-dt / (joltTo > jolt ? 0.002f : 0.006f)));
		if (C.letOut) letOut(dt);
		blow(dt, C.reservoir, P_HAND * clampf(C.stroke, 0.f, 1.f) * clampf(C.push, 0.f, 1.25f), squeeze + jolt, C.steady);

		// ── the valves ──
		float kv = 1.f - std::exp(-dt / 0.010f), nOpen = 0.f;
		float kr = 1.f - std::exp(-dt * 4.6f / std::max(0.01f, C.release));   // -40 dB over the release
		for (int v = 0; v < NV; v++) {
			if (C.open[v] != wasOpen[v]) { wasOpen[v] = C.open[v]; tickEnv = 1.f; }
			float g = C.open[v] ? 1.f : 0.f;
			valve[v] += (g - valve[v]) * (g > valve[v] ? kv : kr);
			if (std::fabs(g - valve[v]) < 1e-4f) valve[v] = g;
			nOpen += valve[v];
			level[v] = 0.f;
		}
		float nReeds = nOpen * (C.bank == 2 ? 2.f : 1.f) * C.perNote;
		float n1 = 0.55f / std::sqrt(1.f + nReeds / 3.f);
		float normPrev = norm;
		norm += (n1 - norm) * (1.f - std::exp(-dt / 0.05f));

		two += ((C.perNote == 1 ? 1.f : 0.7f) - two) * kv;
		float L[BLOCK] = {}, R[BLOCK] = {};
		float flow = 0.f;
		for (int v = 0; v < NV; v++) for (int b = 0; b < NBANK; b++) for (int k = 0; k < NPER; k++) {
			Reed& r = reed[idx(v, b, k)];
			bool sel = (C.bank == 2 || C.bank == b) && k < C.perNote;
			r.sel += ((sel ? 1.f : 0.f) - r.sel) * kv;
			if (!sel && r.sel < 1e-3f) r.sel = 0.f;
			float vo = valve[v] * r.sel;
			if (r.silent(vo)) continue;
			// A closing valve starves its reed only half way: starved to nothing, a reed falls
			// below the pressure it needs part way through a long release and stops short.
			float pe = vo > 0.f ? p * (0.5f + 0.5f * vo) : 0.f;
			float f0 = valveHz(v, b);
			float cents = pressureCents(pe) + r.vary * C.detune * (C.perNote == 2 ? 0.25f : 1.f)
			            + (C.perNote == 2 ? (k ? C.detune : 0.f) : 0.f);
			float lev = r.run(*T, sr, f0, pe, vo, two, cents, L, R);
			flow += Reed::use(f0, vo, p, lev);
			level[v] = std::max(level[v], lev * std::min(1.f, pe / 0.6f) * vo);
		}
		outflow = flow;

		// ── the box: air noise, resonances, the lid ──
		// harder blown reeds carry stronger high harmonics
		float lidP = std::sqrt(0.4f + 0.75f * p);
		float fc = 700.f * std::pow(20.f, clampf(C.tone, 0.f, 1.f)) * lidP;
		if (fc != lpF) { lpF = fc; lpG = 1.f - std::exp(-2.f * (float)M_PI * std::min(fc, 0.4f * sr) / sr); }
		float hpG = 1.f - std::exp(-2.f * (float)M_PI * 70.f / sr);
		float nT = C.air * (0.10f * C.intake * clampf(C.stroke, 0.f, 1.f) + 0.035f * std::min(3.f, inflow) + 0.02f * std::min(3.f, flow) * p);
		float dn = (nT - nGain) * invB;
		float tk = std::exp(-1.f / (0.003f * sr));
		for (int i = 0; i < BLOCK; i++) {
			rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
			float w = (float)(rng >> 8) * (1.f / 8388608.f) - 1.f;
			nGain += dn;
			nz1 += 0.25f * (w - nz1); nz2 += 0.03f * (nz1 - nz2);    // about 250 Hz to 2 kHz
			tickEnv *= tk;
			float nn = (nz1 - nz2) * (nGain * 3.f + 0.5f * C.air * tickEnv);
			float g = normPrev + (norm - normPrev) * (i + 1) * invB;
			float in[2] = {L[i] * g + nn, R[i] * g + nn};
			for (int c = 0; c < 2; c++) {
				float x = in[c];
				hp[c] += hpG * (x - hp[c]); x -= hp[c];
				x = pk[c][2].run(pk[c][1].run(pk[c][0].run(x)));
				lp1[c] += lpG * (x - lp1[c]); lp2[c] += lpG * (lp1[c] - lp2[c]);
				outBuf[c][i] = lp2[c];
			}
		}
		// the knock is kept apart from the rest: the board faces the room, not the lid
		for (int c = 0; c < 2; c++) std::fill(tapBuf[c], tapBuf[c] + BLOCK, 0.f);
		wood.render(tapBuf[0], tapBuf[1], BLOCK, KNOCK * C.knock);
		for (int c = 0; c < 2; c++) { hp[c] += 1e-20f; lp1[c] += 1e-20f; }
	}

	// the reeds and air, and the knock of the taps, for the caller to mix
	float tapBuf[2][BLOCK] = {};
	void next(float& l, float& r, float& tl, float& tr) {
		if (pos >= BLOCK) { render(); pos = 0; }
		l = outBuf[0][pos]; r = outBuf[1][pos]; tl = tapBuf[0][pos]; tr = tapBuf[1][pos]; pos++;
	}
	void next(float& l, float& r) { float tl, tr; next(l, r, tl, tr); l += tl; r += tr; }
	float pressure() const { return p; }
};

// A pitch in semitones above C4, moved by octaves onto the box's octave: the
// valve it opens. `lo` is the bottom valve's own pitch on the same scale. A note
// already on the box stays; one from above lands on the top note rather than the
// bottom when either would do, and one from below on the bottom.
inline int foldToValve(float semis, float lo) {
	int d = (int)std::lround(semis - lo);
	if (d > 12) d = (d - 1) % 12 + 1;
	if (d < 0) d = ((d % 12) + 12) % 12;
	return d;
}

} // namespace shruti
