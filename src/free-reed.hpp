// =============================================================================
// Free reeds and the air that blows them, shared by Shruti, Harmonium and
// Squeezebox (which uses the reeds but not the pump). Free of Rack.
//
// A brass tongue swings through a slot in its frame and uncovers it twice a
// cycle; what is heard is the change in the air flow through that slot. The air
// comes from a hand on a pump board, through a one-way valve into a sprung
// reservoir, and out through the reeds.
//
// Reed figures from J. P. Cottingham's measurements of harmonium-type reeds
// (threshold about 0.2 kPa, normal playing pressure about 0.8 kPa, a nearly
// sinusoidal tongue whose swing hardly changes above threshold, pitch falling
// about linearly with pressure). Air volumes and speech times are ESTIMATES.
// The model is described in docs/shruti-design.md.
// =============================================================================
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace freereed {

static const int BLOCK = 16;
static const int TN = 2048;             // samples a cycle
static const int NLEV = 17;             // tongue swings, 0 (still) to 1 (full)
static const int NMIP = 11;
static const int MIP_H[NMIP] = {128, 96, 64, 48, 32, 24, 16, 12, 8, 6, 4};
static const float P_ON = 0.2f;         // kPa: where a still reed starts to sound
static const float P_MAX = 1.6f;        // kPa
static const float P_HAND = 1.3f;       // kPa: the hardest push

inline float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
inline uint32_t hash32(uint32_t x) {
	x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
	return x;
}
inline float hash11(uint32_t x) { return (hash32(x) >> 8) * (2.f / 16777216.f) - 1.f; }

// ── one cycle of the flow through a reed, for each swing of the tongue ──
// The tongue bends as a clamped bar and rests a little above its frame. Along
// its length the gap is the distance to the nearer face of the frame, or the
// thin clearance at its sides while it is inside the slot. The sound is the
// rate of change of the flow.
struct Tables {
	std::vector<float> t;                  // [mip][level][TN + 1]
	float harm[NLEV][128];                 // harmonic levels, for the harness
	const float* at(int mip, int lev) const { return &t[((size_t)mip * NLEV + lev) * (TN + 1)]; }
	Tables() {
		const float REST = 0.30f, THICK = 0.40f, CLEAR = 0.02f;
		const float WIDE = 0.16f;              // the slot's own half width: past this it is simply open
		const int M = 512, K = 12;
		std::vector<float> sn(TN);
		for (int i = 0; i < TN; i++) sn[i] = std::sin(2.f * (float)M_PI * i / TN);
		t.assign((size_t)NMIP * NLEV * (TN + 1), 0.f);
		float prof[K];
		for (int k = 0; k < K; k++) { float s = (k + 0.5f) / K; prof[k] = s * s * (6.f - 4.f * s + s * s) / 3.f; }
		for (int l = 0; l < NLEV; l++) {
			float A = (float)l / (NLEV - 1), area[M + 1];
			for (int i = 0; i <= M; i++) {
				float a = 0.f;
				// A tongue is never quite square to its slot, so its two edges and its
				// tip clear the frame a little apart. Five places across it.
				for (int j = 0; j < 5; j++) for (int k = 0; k < K; k++) {
					float x = REST + 0.05f * (j - 2) + A * std::cos((float)M_PI * i / M);
					float y = x * prof[k];
					float h = y > 0.f ? y : y < -THICK ? -THICK - y : 0.f;
					h = h / std::sqrt(1.f + h * h / (WIDE * WIDE));
					a += std::sqrt(CLEAR * CLEAR + h * h);
				}
				area[i] = a / (5 * K);
			}
			// the flow is even about the top of the swing, so only cosines
			for (int n = 1; n <= 128; n++) {
				double c = 0.5 * (area[0] + ((n & 1) ? -area[M] : area[M]));
				for (int i = 1; i < M; i++) c += area[i] * sn[(n * i * (TN / (2 * M)) + TN / 4) & (TN - 1)];
				harm[l][n - 1] = (float)(c * 2.0 / M) * n;
			}
		}
		// one RMS of 1 for a full swing, before the box
		double e = 0.0;
		for (int n = 1; n <= 128; n++) e += 0.5 * harm[NLEV - 1][n - 1] * harm[NLEV - 1][n - 1] / (1.0 + n * n / 400.0);
		float g = (float)(1.0 / std::sqrt(e));
		std::vector<float> acc(TN);
		for (int l = 0; l < NLEV; l++) {
			std::fill(acc.begin(), acc.end(), 0.f);
			int n = 1;
			for (int m = NMIP - 1; m >= 0; m--) {
				for (; n <= MIP_H[m]; n++) {
					float a = g * harm[l][n - 1];
					// the top harmonics of each table taper, so a table change is small
					for (int i = 0; i < TN; i++) acc[i] -= a * sn[(n * i) & (TN - 1)];
				}
				float* d = t.data() + ((size_t)m * NLEV + l) * (TN + 1);
				std::memcpy(d, acc.data(), TN * sizeof(float));
				d[TN] = d[0];
			}
			for (int k = 0; k < 128; k++) harm[l][k] *= g;
		}
	}
};
inline const Tables& tables() { static const Tables T; return T; }

static const float JUST[13] = {1.f, 16.f / 15.f, 9.f / 8.f, 6.f / 5.f, 5.f / 4.f, 4.f / 3.f, 45.f / 32.f,
                               3.f / 2.f, 8.f / 5.f, 5.f / 3.f, 9.f / 5.f, 15.f / 8.f, 2.f};

struct Reed {
	float ph = 0.f, inc = 0.f, f = 0.f;
	float E = 0.f;              // swing squared, 0 .. 1
	float amp = 0.f, lev = 0.f; // as played at the end of the last block
	float ping = 0.f, pingPh = 0.f;   // the tongue's second mode, at the start of a note
	int mip = 0;
	float thr = P_ON, vary = 0.f, gain = 1.f, panL = 0.7f, panR = 0.7f;
	float sel = 0.f;            // whether the register uses it, 0 .. 1
	float quick = 1.f;          // how fast it speaks, against a brass harmonium reed
	bool live = false;

	bool silent(float vo) {                 // closed and rung out: it needs no running
		if (vo > 0.f || amp >= 1e-5f) return false;
		live = false; E = amp = ping = 0.f;
		return true;
	}
	// One block, added to L and R. f0 is the reed at rest, `pe` the pressure across
	// it, `vo` how far its valve is open, `cents` its tuning. Returns the swing.
	float run(const Tables& T, float sr, float f0, float pe, float vo, float scale, float cents, float* L, float* R) {
		const float dt = BLOCK / sr, invB = 1.f / BLOCK;
		if (std::fabs(f0 / std::max(1.f, f) - 1.f) > 1e-5f) {
			f = f0;
			mip = 0;
			while (mip < NMIP - 1 && MIP_H[mip] * f0 * 1.04f > 0.45f * sr) mip++;
		}
		// ── the swing ──
		// A reed that is already moving keeps going below the pressure that started it.
		float a0 = std::sqrt(E);
		float need = thr * (1.f - 0.4f * std::min(1.f, a0 / 0.5f));
		if (pe > need) {
			if (!live) {                               // the first push bends the tongue
				live = true;
				E = std::max(E, 0.0036f + 0.03f * pe * pe);
				ping = 0.35f * std::min(1.f, pe);
			}
			float S = 1.f - 0.75f * std::exp(-(pe - 0.6f * thr) / 0.24f);
			S = clampf(S - 0.12f * std::max(0.f, pe - 1.1f), 0.05f, 1.f); S *= S;
			float G = quick * f0 / 7.f * clampf((pe - 0.6f * thr) / 0.5f, 0.1f, 1.6f);
			E = S / (1.f + (S / std::max(1e-6f, E) - 1.f) * std::exp(-2.f * G * dt));
		} else {
			E *= std::exp(-2.f * dt * f0 / 10.f);
			if (E < 0.002f) live = false;
		}
		float lev1 = std::sqrt(E);
		// what the flow carries: more pressure, faster air
		float amp1 = gain * std::pow(std::max(0.f, pe), 0.75f) * std::min(1.f, 4.f * lev1)
		          * std::pow(f0 / 261.6f, -0.25f) * scale * vo;
		float inc1 = f0 * std::exp2(cents / 1200.f) / sr;
		if (inc <= 0.f) inc = inc1;
		float di = (inc1 - inc) * invB;
		float a = amp, da = (amp1 - amp) * invB, l0 = lev * (NLEV - 1), dl = (lev1 - lev) * (NLEV - 1) * invB;
		float q = ph, ii = inc;
		const float* base = T.at(mip, 0);
		for (int i = 0; i < BLOCK; i++) {
			ii += di; q += ii; if (q >= 1.f) q -= 1.f;
			float x = q * TN; int xi = (int)x; float xf = x - xi;
			l0 += dl;
			int li = std::min((int)l0, NLEV - 2); float lf = l0 - li;
			const float* t0 = base + (size_t)li * (TN + 1) + xi;
			const float* t1 = t0 + (TN + 1);
			float y0 = t0[0] + xf * (t0[1] - t0[0]), y1 = t1[0] + xf * (t1[1] - t1[0]);
			a += da;
			float y = a * (y0 + lf * (y1 - y0));
			L[i] += y * panL; R[i] += y * panR;
		}
		if (ping > 1e-3f) {                            // 6.27 times the note: the bar's second mode
			float w = 6.27f * inc, pp = pingPh, pg = ping;
			float dk = std::exp(-dt * f0 / 5.f), dp = (ping * dk - ping) * invB;
			for (int i = 0; i < BLOCK; i++) {
				pp += w; pp -= (int)pp; pg += dp;
				float z = pp * 2.f - 1.f; z = 4.f * z * (1.f - std::fabs(z));
				L[i] += z * pg * a * panL; R[i] += z * pg * a * panR;
			}
			pingPh = pp; ping *= dk;
		}
		ph = q; inc = inc1; amp = amp1; lev = lev1;
		return lev;
	}
	// litres a second through it
	static float use(float f0, float vo, float p, float lev) {
		return 0.13f * std::pow(f0 / 130.8f, -0.5f) * vo * std::sqrt(p / 0.8f) * (0.35f + 0.65f * lev);
	}
};
// Pitch falls as the pressure rises, cents.
static inline float pressureCents(float pe) { return -25.f * (pe - 0.6f); }

struct Peak {
	float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
	void set(float f, float q, float db, float sr) {
		float A = std::pow(10.f, db / 40.f), w = 2.f * (float)M_PI * f / sr;
		float al = std::sin(w) / (2.f * q), c = std::cos(w), a0 = 1.f + al / A;
		b0 = (1.f + al * A) / a0; b1 = -2.f * c / a0; b2 = (1.f - al * A) / a0;
		a1 = b1; a2 = (1.f - al / A) / a0;
	}
	float run(float x) {
		float y = b0 * x + z1;
		z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y;
		return y;
	}
};

// ── the air: a pump, a one-way valve and a sprung reservoir ──
struct Air {
	float V = 0.f, Vmax = 1.f;            // litres
	float pRes = 0.f;                     // kPa in the reservoir
	float p = 0.f;                        // kPa at the reeds
	float steady = 0.f;
	float outflow = 0.f, inflow = 0.f;    // litres a second
	void empty() { V = pRes = p = steady = outflow = inflow = 0.f; }
	// Nobody is pumping and the air is let go: silent in about 1.5 s at any size.
	void letOut(float dt) { V *= std::exp(-dt / 0.5f); }
	static float pressureOf(float x) { return 1.2f * (0.2f * (1.f - std::exp(-x / 0.1f)) + 0.8f * x); }
	// `size` is the reservoir, 0 .. 1; `hand` what the pump pushes at, kPa; `extra`
	// what presses on the reservoir besides its springs; `add` a steady pressure
	// beside it all; `valve` how freely the pump's valve passes air. The reeds'
	// own use of the air is `outflow`, set after they have been run.
	void blow(float dt, float size, float hand, float extra, float add, float valve = 4.f) {
		float vm = 0.15f * std::pow(40.f, clampf(size, 0.f, 1.f));
		if (vm != Vmax) {                                  // turning the knob keeps the pressure
			V *= vm / Vmax; Vmax = vm;
		}
		pRes = pressureOf(V / Vmax) + extra * std::min(1.f, V / Vmax * 8.f);
		// The one-way valve passes air while the pump's pressure is the higher. A small
		// reservoir fills in less than a block, so the step is taken implicitly.
		float slope = 1.2f * (0.8f + 2.f * std::exp(-V / Vmax / 0.1f)) / Vmax
		            + (V < 0.125f * Vmax ? 8.f * extra / Vmax : 0.f);
		inflow = valve * std::max(0.f, hand - pRes) / (1.f + valve * slope * dt);
		// falling, the springs share out what is left
		float ret = std::min(outflow, V / dt * 0.5f);
		V = clampf(V + (inflow - ret - 0.02f * pRes) * dt, 0.f, 1.3f * Vmax);
		steady += (add - steady) * (1.f - std::exp(-dt / 0.012f));
		pRes = pressureOf(V / Vmax) + extra * std::min(1.f, V / Vmax * 8.f);
		p = clampf(pRes + steady, 0.f, P_MAX);
	}
};

// ── the hand, when nobody else is pumping ──
// Push for the first part of a turn and draw the board back in the rest. Each
// stroke is a little longer or shorter and harder or softer than the last.
struct Hand {
	float ph = 0.f, len = 1.f, force = 1.f;
	uint32_t rng = 0x9E3779B9u;
	float board = 0.f;          // 0 drawn right back .. 1 closed
	float push = 0.f, intake = 0.f;
	static float duty() { return 0.55f; }
	float rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float)(rng >> 8) * (1.f / 8388608.f) - 1.f; }
	void step(float hz, float dt, float loose) {
		ph += hz * dt / len;
		if (ph >= 1.f) {
			ph -= std::floor(ph);
			len = 1.f + 0.10f * loose * rnd();
			force = 1.f - 0.10f * loose * (0.5f + 0.5f * rnd());
		}
		float d = duty();
		if (ph < d) {
			float x = ph / d;
			float s = std::sin((float)M_PI * x);
			push = force * std::sqrt(std::max(0.f, s)); intake = 0.f;
			board = 0.5f - 0.5f * std::cos((float)M_PI * x);
		} else {
			float x = (ph - d) / (1.f - d);
			push = 0.f; intake = std::sin((float)M_PI * x);
			board = 0.5f + 0.5f * std::cos((float)M_PI * x);
		}
	}
};

// The pump board, whoever moves it: a hand on the drawing, a voltage, or Hand.
struct Pump {
	Hand hand;
	float board = 0.f;            // 0 drawn right back .. 1 closed
	float push = 0.f, intake = 0.f, drag = 0.f;
	bool stopped = false;         // the voltage at PUMP has come to rest
	float rest = 0.f, seen = 0.f;
	static float restTime() { return 1.f; }     // seconds, after about one more to see that it is steady
	void dragged(float to, float dt) {
		rest = 0.f; stopped = false;
		to = clampf(to, 0.f, 1.f);
		float was = board;
		board += clampf(to - board, -6.f * dt, 6.f * dt);
		float vel = (board - was) / dt;                  // boards a second
		drag += (clampf(vel, 0.f, 1.1f) - drag) * std::min(1.f, dt / 0.04f);
		push = drag; intake = clampf(-vel, 0.f, 1.f);
		hand.ph = 0.f;
	}
	// `volts` is the cable and `kPa` what it pushes at. A player has stopped when the
	// voltage is steady and too low to sound a reed: at 0 V, a little either side of
	// it, or held below it. A slow LFO is moving, so it is still pumping.
	void driven(float u, float dt, float volts, float kPa) {
		drag = 0.f;
		seen += (volts - seen) * std::min(1.f, dt / 0.3f);
		rest = kPa < P_ON && std::fabs(volts - seen) < 0.15f ? rest + dt : 0.f;
		stopped = rest > restTime();
		// a push too weak to start a reed can keep one going, so it ends as well
		push = stopped ? 0.f : u;
		// the drawn board closes with the push and comes back when it stops
		float was = board;
		board = clampf(board + (u > 0.02f ? u / 0.9f : -1.f / 0.6f) * dt, 0.f, 1.f);
		intake = board < was ? 1.f : 0.f;
	}
	void free(float hz, float dt, float loose) {
		rest = 0.f; stopped = false;
		drag = 0.f;
		hand.step(clampf(hz, 0.01f, 20.f), dt, loose);
		push = hand.push; intake = hand.intake;
		// after a drag the board is brought back to where the hand is, not dropped there
		board += clampf(hand.board - board, -40.f * dt, 40.f * dt);
	}
};

} // namespace freereed
