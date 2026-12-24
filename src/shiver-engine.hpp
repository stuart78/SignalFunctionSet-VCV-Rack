#pragma once
// Shiver: rods standing round the rim of a steel pan with water in it. Free of
// Rack, so it can be measured and rendered on its own (tools/shiver-proto.cpp).
//
//   RODS   Bars fixed at one end, eight modes each. Their partials are at 1, 6.27,
//          17.5, 34.4... so a rod's note is its second one: the first is two and a
//          half octaves lower, and the pan hardly radiates it. Where a bow crosses
//          a rod decides which partial it sounds.
//   PAN    The floor is a thin round plate, held at the rim, 48 modes. The rods and
//          the plate push on each other through the rim, both ways, so a rod whose
//          partial lies near one of the pan's is moved off its own frequency.
//   WATER  A load on the floor. Each mode is lowered by the water lying where that
//          mode moves, so the frequencies depend on how much there is AND where it
//          is. The water swings from side to side as a pendulum would when the pan
//          is tilted, and the pan's modes follow it. That is the bend.
//   AIR    The space above the water and the neck are a Helmholtz resonator.
//
// The plate's modes are the clamped plate's own (Bessel functions), the water's mass
// is potential flow over a rigid neighbourhood, d / (1 + kd), and its swing is the
// first sloshing mode of a round tank. The sizes, rod diameters, losses, how firmly
// the rim joins the two, and what each radiates are ESTIMATES: makers' pages and the
// 1975 patent give no figures for them.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "fastmath.hpp"

namespace shiver {

static const int NR = 32, NM = 8;              // rods at most, modes in each
static const int NB = 48;                      // modes of the pan: all of the lowest 32, and some of those above
static const int BLOCK = 32;                   // samples between control steps
static const float GRIP = 220.f, HELD = 0.5f; // how hard a bow grips a rod to start it, and until it moves how fast (of the bow's speed)
static const float DRIVE = 0.03f;             // what the rim passes from rods to pan
static const float KNOCK = 0.05f, SCRAPE = 0.35f; // how much of a mallet's and a bow's push goes straight down the rod to the pan
static const int NPUL = 24;                    // mallets in contact at once
static const float TAU = 6.28318530718f;
static inline float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }

// ── sizes ──
struct Size { const char* name; float a, h; int octave; };   // pan radius and floor thickness, m; octave of the longest rod
static const int NSIZE = 3;
static const Size SIZES[NSIZE] = {{"7 inch", 0.089f, 0.0006f, 0}, {"12 inch", 0.152f, 0.0008f, -1}, {"16 inch", 0.203f, 0.0009f, -2}};
static const float DEEP = 0.022f;              // the most water, m deep in the 12 inch pan

// ── the rods' order round the rim ──
enum Order { GRADED, TWO_RUNS, THREE_RUNS, HIGH_LOW, SCATTERED, NORDER };
static const char* const ORDER_NAME[NORDER] = {"Graded", "Two runs", "Three runs", "Low by high", "Scattered"};
// Where each rod stands, counted round the rim from the front. Rods are numbered from
// the lowest up, and keep their sound when they are put in another order.
static inline void arrange(int order, int n, uint32_t seed, int* place) {
	for (int r = 0; r < n; r++) place[r] = r;
	if (order == TWO_RUNS) for (int r = 0; r < n; r++) place[r] = r & 1 ? n - (r + 1) / 2 : r / 2;
	if (order == THREE_RUNS) { int p = 0; for (int g = 0; g < 3; g++) for (int r = g; r < n; r += 3) place[r] = p++; }
	if (order == HIGH_LOW) { int h = (n + 1) / 2; for (int r = 0; r < n; r++) place[r] = r < h ? 2 * r : 2 * (r - h) + 1; }
	if (order == SCATTERED) {
		uint32_t s = seed * 2654435761u + 77u;
		for (int i = n - 1; i > 0; i--) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; std::swap(place[i], place[(s >> 8) % (uint32_t)(i + 1)]); }
	}
}

// ── what the rods are tuned to ──
enum Tuning { BY_LENGTH, SCALE, OVERTONES, CLUSTERS, NTUNING };
static const char* const TUNING_NAME[NTUNING] = {"By length", "Scale", "Overtones", "Clusters"};
// Semitones above the longest rod, rising. `iv` is a scale of `size` notes in one `period`.
static inline void tune(int tuning, int n, const float* iv, int size, float period, float* semis) {
	if (size < 1 || period < 0.5f) { static const float one[1] = {0.f}; iv = one; size = 1; period = 12.f; }
	auto degree = [=](int d) { return iv[d % size] + period * (d / size); };
	for (int r = 0; r < n; r++) {
		if (tuning == BY_LENGTH) semis[r] = -24.f * std::log2(1.f - 0.68f * r / std::max(1, n - 1));   // each is cut the same amount shorter
		else if (tuning == OVERTONES) semis[r] = 12.f * std::log2(0.5f * (r + 2));
		else if (tuning == CLUSTERS) {
			// four rods to a cluster, a few hertz from each other
			static const float OFF[4] = {0.f, 0.14f, 0.33f, 0.61f};
			float want = 5.f * (r / 4), best = 0.f;
			for (int d = 0; d < size * 12 && degree(d) < want + period; d++) if (std::fabs(degree(d) - want) < std::fabs(best - want)) best = degree(d);
			semis[r] = best + OFF[r % 4];
		} else {
			// four octaves of it, and after that the same notes again, a little sharp
			int most = 0;
			while (most < n && degree(most) <= 48.f) most++;
			semis[r] = degree(r % most) + 0.07f * (r / most);
		}
	}
	std::sort(semis, semis + n);
}

// ── mallets ──
struct Mallet { const char* name; float ms, wide; };    // contact time, how much of it lands on the rods either side
static const int NMALLET = 4;
static const Mallet MALLETS[NMALLET] = {{"Felt", 1.8f, 0.35f}, {"Superball", 0.75f, 0.15f}, {"Wood", 0.30f, 0.f}, {"Steel", 0.13f, 0.f}};

// ── mode shapes ──
struct Tables {
	static const int H = 65;
	float beta[NM], rod[NM][H];                       // clamped-free bar: 0 at the rim, 2 at the tip
	static const int GR = 9, GT = 26;                 // the floor in rings and sectors (an even number of sectors that no mode's diameters divide)
	float lam[NB]; int m[NB]; bool sine[NB];
	float w[NB][GR * GT];                             // where each mode moves, squared; sums to 1
	float gx[GR * GT], gy[GR * GT], area[GR * GT];
	float volume[NB];                                 // air each moves
	float prof[NB][GR];
	static double J(int m, double x) { double s = 0; for (int i = 0; i < 96; i++) { double t = (i + 0.5) * M_PI / 96; s += std::cos(m * t - x * std::sin(t)); } return s / 96; }
	static double I(int m, double x, double less) { double s = 0; for (int i = 0; i < 96; i++) { double t = (i + 0.5) * M_PI / 96; s += std::exp(x * std::cos(t) - less) * std::cos(m * t); } return s / 96; }
	Tables() {
		static const double B[3] = {1.87510407, 4.69409113, 7.85475744};
		for (int k = 0; k < NM; k++) {
			double b = k < 3 ? B[k] : (k + 0.5) * M_PI;
			double sg = (std::cosh(b) + std::cos(b)) / (std::sinh(b) + std::sin(b));
			beta[k] = (float)b;
			for (int i = 0; i < H; i++) {
				double x = b * i / (H - 1);
				double y = 0.5 * (1 - sg) * std::exp(x) + 0.5 * (1 + sg) * std::exp(-x) - std::cos(x) + sg * std::sin(x);
				rod[k][i] = (float)(k & 1 ? -y : y);
			}
		}
		// the clamped plate's modes in rising order: diameters, and the root
		static const struct { int m; float l; } P[26] = {{0, 3.1962f}, {1, 4.6109f}, {2, 5.9057f}, {0, 6.3064f}, {3, 7.1435f}, {1, 7.7993f}, {4, 8.3466f}, {2, 9.1969f}, {0, 9.4395f},
			{5, 9.5257f}, {3, 10.5367f}, {6, 10.6870f}, {1, 10.9581f}, {7, 11.8345f}, {4, 11.8367f}, {2, 12.4022f}, {0, 12.5771f}, {8, 12.9709f},
			{3, 13.7951f}, {4, 15.1499f}, {7, 15.5846f}, {8, 16.7987f}, {9, 18.0001f}, {10, 19.1904f}, {6, 21.0971f}, {2, 21.9015f}};
		int n = 0;
		for (int p = 0; p < 26; p++) for (int s = 0; s < (P[p].m ? 2 : 1) && n < NB; s++, n++) { m[n] = P[p].m; lam[n] = P[p].l; sine[n] = s == 1; }
		for (int g = 0; g < GR * GT; g++) {
			float r = (g / GT + 0.5f) / GR, t = TAU * (g % GT + 0.5f) / GT;
			gx[g] = r * std::sin(t); gy[g] = r * std::cos(t); area[g] = 2.f * r / (GR * GT);     // sums to 1
		}
		for (int k = 0; k < NB; k++) {
			double l = lam[k], q = J(m[k], l) / I(m[k], l, l), sum = 0, vol = 0;
			for (int i = 0; i < GR; i++) { double r = (i + 0.5) / GR; prof[k][i] = (float)(J(m[k], l * r) - q * I(m[k], l * r, l)); }
			for (int g = 0; g < GR * GT; g++) {
				float t = TAU * (g % GT + 0.5f) / GT, a = m[k] ? (sine[k] ? std::sin(m[k] * t) : std::cos(m[k] * t)) : 1.f, y = prof[k][g / GT] * a;
				w[k][g] = y * y * area[g]; sum += w[k][g]; vol += y * area[g];
			}
			for (int g = 0; g < GR * GT; g++) w[k][g] /= (float)sum;
			for (int i = 0; i < GR; i++) prof[k][i] /= (float)std::sqrt(sum);
			volume[k] = m[k] ? 0.f : (float)(vol / std::sqrt(sum));
		}
	}
	float at(int k, float x) const { x = clampf(x, 0.f, 1.f) * (H - 1); int i = std::min((int)x, H - 2); return rod[k][i] + (rod[k][i + 1] - rod[k][i]) * (x - i); }
	// a mode of the floor at a point: radius, and angle from the front
	float floorAt(int k, float r, float t) const { float x = clampf(r * GR - 0.5f, 0.f, GR - 1.001f); int i = (int)x; float y = prof[k][i] + (prof[k][i + 1] - prof[k][i]) * (x - i); return y * around(k, t); }
	float around(int k, float t) const { return m[k] ? (sine[k] ? std::sin(m[k] * t) : std::cos(m[k] * t)) : 1.f; }
};
static inline const Tables& tables() { static const Tables T; return T; }

struct Controls {
	int size = 1, rods = 24, order = GRADED, tuning = BY_LENGTH;
	uint32_t seed = 1;
	float root = 0.f;                          // semitones above C
	float iv[128] = {0.f}, period = 12.f; int nScale = 1;
	float water = 0.45f;                       // 0 dry, 1 the most
	float tiltX = 0.f, tiltY = 0.f;            // radians: to the right, and toward the front
	float sway = 0.f;                          // how much the hand moves by itself
	int mallet = 1;
	float press = 0.4f;                        // the bow's pressure
	float at[NR];                              // how far up each rod its bow is
	float bend = 0.5f;                         // how firmly the rim joins rods and pan
	float ring = 0.5f;
	float bow[NR] = {};                        // speed of a bow on each rod, 0 = none
	float rub = 0.f;                           // speed of a ball drawn across the pan's floor
	Controls() { for (float& x : at) x = 0.5f; }
};

struct Engine {
	Controls C;
	float sr = 48000.f, T = 1.f / 48000.f;
	// rods by mode, then rod, so that a loop over the rods is a loop over neighbours in memory
	float q[NM][NR] = {}, p[NM][NR] = {}, K[NM][NR] = {}, G[NM][NR] = {}, R[NM][NR] = {}, D[NM][NR] = {};
	float hz[NR] = {}, len[NR] = {}, angle[NR] = {}, panL[NR] = {}, panR[NR] = {};
	int place[NR] = {}, rodAt[NR] = {}, n = 0, nv = NR;    // nv: n rounded up to eight, for the loops
	// the pan
	float bq[NB] = {}, bp[NB] = {}, bK[NB] = {}, bG[NB] = {}, bR[NB] = {}, bHz[NB] = {}, bL[NB] = {}, bM[NB] = {}, bV[NB] = {};
	float psi[NB][NR] = {}, psiTo[NB][NR] = {};
	float back = 0.f;                          // what the rim passes from pan to rods. The pan is driven whatever BEND is, so BEND sets only this
	float modes[NR] = {};                      // how many of a rod's are in use
	// the water: the slope of its surface, and how fast that changes
	float sx = 0.f, sy = 0.f, vx = 0.f, vy = 0.f, level = 0.f, depth = 0.f;
	float tx = 0.f, ty = 0.f;                  // the pan's own tilt now, the hand's movement included
	double hand = 0.0;
	// playing
	struct Pulse { int rod = -1; float t = 0.f, dt = 0.f, amp = 0.f, r = 0.f, a = 0.f, w[NM] = {}; bool on = false; } pul[NPUL];
	float bowN[NR] = {}, bowV[NR] = {}, bowE[NR] = {}, bowW[NM][NR] = {}, bowAt[NR] = {}, bowLp[NR] = {}, bowC[NR] = {}, bowS[NR] = {}, push[NR] = {}, rubN = 0.f, rubV = 0.f, rubW[NB] = {};
	double rubT = 0.0;
	float airQ = 0.f, airP = 0.f, airK = 0.f, airR = 1.f;
	float hpL = 0.f, hpR = 0.f, hpC = 0.f;
	float energy[NR] = {}, floorE = 0.f, all = 0.f;
	bool asleep = true;
	int cnt = 0, wait = 0, resets = 0;
	float even = 1.f, evenTo = 1.f;
	uint32_t rng = 0x1234567u;
	int wasSize = -1, wasN = -1, wasOrder = -1, wasTune = -1, wasScale = -1; uint32_t wasSeed = 0; float wasRoot = -99.f, wasPeriod = 0.f, wasIv = 0.f, wasRing = -1.f, wasPress = -1.f, wasBend = -1.f;

	float noise() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float)(rng >> 8) * (2.f / 16777216.f) - 1.f; }
	void setSampleRate(float s) { sr = s; T = 1.f / s; wasSize = -1; hpC = 1.f - std::exp(-TAU * 28.f * T); reset(); }
	void reset() {
		std::memset(q, 0, sizeof q); std::memset(p, 0, sizeof p); std::memset(bq, 0, sizeof bq); std::memset(bp, 0, sizeof bp);
		for (Pulse& u : pul) u.on = false;
		std::memset(bowN, 0, sizeof bowN); std::memset(bowLp, 0, sizeof bowLp); std::memset(push, 0, sizeof push); rubN = 0.f; airQ = airP = hpL = hpR = 0.f;
		sx = sy = vx = vy = 0.f; hand = 0.0; asleep = true; cnt = 0; wait = 0;
	}
	Engine() { setSampleRate(48000.f); }

	static float ringMul(float x) { return 0.08f * std::pow(40.f, x); }     // 0.08 to 3.2 times
	float stiffness() const { const Size& S = SIZES[C.size]; return S.h * 1527.f / (TAU * S.a * S.a); }
	float maxDepth() const { return DEEP * SIZES[C.size].a / SIZES[1].a; }
	float slosh() const { float a = SIZES[C.size].a, k = 1.8412f / a; return std::sqrt(9.81f * k * std::tanh(k * std::max(level, 0.0015f))); }   // rad/s

	// ── slow things, when something they depend on has changed ──
	void layout() {
		const Tables& Tb = tables();
		float sum = 0.f; for (int i = 0; i < C.nScale; i++) sum = sum * 1.37f + C.iv[i];
		bool pitch = C.size != wasSize || C.rods != wasN || C.tuning != wasTune || C.root != wasRoot || C.bend != wasBend || ((C.tuning == SCALE || C.tuning == CLUSTERS) && (C.nScale != wasScale || C.period != wasPeriod || sum != wasIv));
		bool stand = C.rods != wasN || C.order != wasOrder || C.seed != wasSeed;
		bool loss = pitch || C.ring != wasRing;
		if (pitch) {
			float s[NR];
			// Never quite nothing: with no way back the pan keeps all a rod gives it, and a
			// rod on one of its notes is 30 dB louder than its neighbour.
			float firm = 0.15f + 0.85f * C.bend;
			back = 0.09f * firm * firm;
			evenTo = std::pow(firm / 0.575f, 0.55f);                  // and a loose joint is louder than a firm one
			n = C.rods; nv = std::min(NR, (n + 7) & ~7);
			tune(C.tuning, n, C.iv, C.nScale, C.period, s);
			float base = 261.6256f * std::exp2(SIZES[C.size].octave + C.root / 12.f);
			for (int i = 0; i < NR; i++) {
				hz[i] = i < n ? base * std::exp2(s[i] / 12.f) : 0.f;
				len[i] = i < n ? std::sqrt(9.917f / hz[i]) : 0.f;            // bronze, 3.2 mm across
				modes[i] = 0.f;
				for (int k = 0; k < NM; k++) {
					float r = Tb.beta[k] / Tb.beta[1], f = hz[i] * r * r;
					bool on = i < n && f < (sr < 40000.f ? 0.28f : 0.42f) * sr && f < 19000.f;
					// Every mode of the pan above a partial pulls it down a little. A maker tunes the
					// rods where they stand, so that is allowed for; the water's part is not.
					float up = 0.f;
					for (int b = 0; b < NB; b++) { float x = 0.8f * Tb.lam[b] * Tb.lam[b] * stiffness() / std::max(f, 1.f); up += x > 1.f ? x * x / (x * x - 1.f + 0.3f) : 0.f; }
					float g = on ? 2.f * std::sin((float)M_PI * f * T) * (1.f + 0.5f * DRIVE * back * up) : 0.f;
					// a rod that is cut keeps the speed it is moving at
					q[k][i] = g > 0.f && G[k][i] > 0.f ? q[k][i] * G[k][i] / g : 0.f;
					if (!on) p[k][i] = 0.f; else modes[i] += 1.f;
					G[k][i] = g; K[k][i] = g * g;
					float d = f / 1500.f; D[k][i] = on ? 0.42f * d * d / (1.f + d * d) : 0.f;    // what the rod itself radiates
				}
			}
			for (float& x : bowAt) x = -1.f;
		}
		if (loss) for (int i = 0; i < NR; i++) for (int k = 0; k < NM; k++) {
			float r = Tb.beta[k] / Tb.beta[1], f = std::max(20.f, hz[i] * r * r);
			float t60 = 9.f / (1.f + std::pow(f / 900.f, 0.8f)) * ringMul(C.ring) + 0.02f;
			R[k][i] = std::exp(-6.91f * T / t60);
		}
		if (stand || pitch) {
			arrange(C.order, n, C.seed, place);
			for (int i = 0; i < n; i++) rodAt[place[i]] = i;
			for (int i = 0; i < NR; i++) {
				angle[i] = i < n ? TAU * place[i] / n : 0.f;
				float x = std::sin(angle[i]);
				panL[i] = i < n ? std::sqrt(0.5f - 0.42f * x) : 0.f; panR[i] = i < n ? std::sqrt(0.5f + 0.42f * x) : 0.f;
				for (int b = 0; b < NB; b++) psiTo[b][i] = i < n ? Tb.around(b, angle[i]) * (Tb.m[b] ? 1.4142f : 1.f) : 0.f;
			}
			if (wasN < 0) std::memcpy(psi, psiTo, sizeof psi);
		}
		wasSize = C.size; wasN = C.rods; wasOrder = C.order; wasSeed = C.seed; wasTune = C.tuning; wasScale = C.nScale; wasPeriod = C.period; wasRoot = C.root; wasIv = sum; wasRing = C.ring; wasBend = C.bend;
	}

	// ── the water, every control step ──
	void water(float dt) {
		// the hand: two slow swings a side that never quite line up
		hand += dt;
		float w = 0.16f * C.sway, t = (float)hand;
		tx = C.tiltX + w * (0.7f * std::sin(1.9f * t) + 0.5f * std::sin(3.07f * t + 1.f));
		ty = C.tiltY + w * (0.7f * std::sin(1.63f * t + 2.f) + 0.5f * std::sin(2.71f * t));
		level = maxDepth() * C.water * C.water;
		float om = slosh(), gx = std::tan(clampf(tx, -1.1f, 1.1f)), gy = std::tan(clampf(ty, -1.1f, 1.1f));
		float z = 0.07f + 0.0005f / (level + 0.002f);                  // thin water drags on the floor
		int sub = 1 + (int)(dt * om * 8.f);
		float h = dt / sub;
		for (int i = 0; i < sub; i++) {
			vx += h * (om * om * (gx - sx) - 2.f * z * om * vx); vy += h * (om * om * (gy - sy) - 2.f * z * om * vy);
			sx = clampf(sx + h * vx, -2.2f, 2.2f); sy = clampf(sy + h * vy, -2.2f, 2.2f);
		}
	}
	void pan() {
		const Tables& Tb = tables();
		const Size& S = SIZES[C.size];
		static const int NG = Tables::GR * Tables::GT;
		float d[NG];
		// a flat surface at that slope, as high as it needs to be to contain all the water
		if (level > 1e-6f) {
			float lo = -2.5f * S.a, hi = level + 2.5f * S.a;
			for (int it = 0; it < 18; it++) {
				float c = 0.5f * (lo + hi), v = 0.f;
				for (int g = 0; g < NG; g++) v += Tb.area[g] * std::max(0.f, c + S.a * (sx * Tb.gx[g] + sy * Tb.gy[g]));
				if (v > level) hi = c; else lo = c;
			}
			depth = 0.5f * (lo + hi);
			for (int g = 0; g < NG; g++) d[g] = std::max(0.f, depth + S.a * (sx * Tb.gx[g] + sy * Tb.gy[g]));
		} else { depth = 0.f; for (int g = 0; g < NG; g++) d[g] = 0.f; }
		float plate = 7850.f * S.h, stiff = stiffness(), wet = level / maxDepth();
		for (int b = 0; b < NB; b++) {
			float k = Tb.lam[b] / S.a, m = 0.f;
			const float* w = Tb.w[b];
			for (int g = 0; g < NG; g++) m += w[g] * d[g] / (1.f + k * d[g]);
			float f = Tb.lam[b] * Tb.lam[b] * stiff / std::sqrt(1.f + 1000.f * m / plate);
			f *= 1.f + 0.004f * ((b * 7) % 5 - 2);                       // no pan is perfectly round
			bHz[b] = f;
			// left out where the sample rate cannot carry it, with room for what the joint adds:
			// the smallest pan reaches 6 kHz, and Rack runs as low as 11025 Hz
			if (f > 0.22f * sr) { bG[b] = bK[b] = bR[b] = bL[b] = bR_[b] = bq[b] = bp[b] = 0.f; continue; }
			float g = 2.f * SFS_SIN2PI(0.5f * f * T);
			bq[b] *= bG[b] > 0.f ? bG[b] / g : 1.f;                      // the load changes, the speed does not
			bG[b] = g; bK[b] = g * g;
			float t60 = (2.6f / (1.f + f / 700.f)) / (1.f + 1.2f * wet) * std::min(1.4f, 0.35f + ringMul(C.ring)) + 0.02f;
			bR[b] = SFS_EXP(-6.91f * T / t60);
			float lo = f / 330.f, rad = lo * lo / (1.f + lo * lo) * (Tb.m[b] ? 1.f : 1.2f);
			// two ears, sixty degrees either side of the front
			bL[b] = rad * Tb.around(b, -1.05f); bR_[b] = rad * Tb.around(b, 1.05f);
		}
		// the air over it, through the neck
		float neckA = 0.0135f * S.a, neckL = 1.7f * S.a, vol = 3.1416f * S.a * S.a * std::max(0.006f, 0.42f * S.a - level);
		float fa = 54.6f * std::sqrt(neckA / (vol * neckL));
		float ga = 2.f * SFS_SIN2PI(0.5f * std::min(fa, 2000.f) * T); airK = ga * ga; airR = SFS_EXP(-T * TAU * fa / 24.f);
	}
	float bR_[NB] = {};

	void control() {
		layout();
		water(BLOCK * T);
		if ((cnt & 1) == 0 && (!asleep || (cnt & 63) == 0)) pan();
		cnt++;
		// a bow touches a centimetre of rod, so it cannot move modes finer than that
		bool pressed = std::fabs(C.press - wasPress) > 0.002f;
		if (pressed) wasPress = C.press;
		for (int i = 0; i < n; i++) {
			if (std::fabs(C.at[i] - bowAt[i]) > 0.002f) { bowAt[i] = C.at[i]; weights(i, bowAt[i], 0.009f, i, bowW); partial(i); }
			else if (pressed) partial(i);
		}
		bool busy = C.rub > 0.f;
		for (int i = 0; i < n; i++) busy = busy || C.bow[i] > 0.f || bowN[i] > 1e-3f;
		for (const Pulse& u : pul) busy = busy || u.on;
		float e = 0.f;
		for (int i = 0; i < NR; i++) { float s = 0.f; for (int k = 0; k < NM; k++) s += p[k][i] * p[k][i] + K[k][i] * q[k][i] * q[k][i]; energy[i] = s; e += s; }
		floorE = 0.f;
		for (int b = 0; b < NB; b++) floorE += bp[b] * bp[b] + bK[b] * bq[b] * bq[b];
		all = e += floorE;
		if (!(e < 1e6f)) { reset(); resets++; return; }           // should never happen: the harness counts them
		if (busy) asleep = false;
		else if (e < 1e-9f && airP * airP < 1e-9f) { if (!asleep) { std::memset(q, 0, sizeof q); std::memset(p, 0, sizeof p); std::memset(bq, 0, sizeof bq); std::memset(bp, 0, sizeof bp); airQ = airP = 0.f; } asleep = true; }
		for (int b = 0; b < NB; b++) for (int i = 0; i < NR; i++) psi[b][i] += 0.05f * (psiTo[b][i] - psi[b][i]);
		// the ball moves over the floor as it is drawn, never at one speed
		if (C.rub > 0.f || rubN > 1e-3f) {
			rubT += BLOCK * T;
			float t = (float)rubT, r = 0.45f + 0.2f * std::sin(1.3f * t), a = 0.9f * t + 0.6f * std::sin(2.1f * t);
			for (int b = 0; b < NB; b++) rubW[b] = tables().floorAt(b, r, a) * std::exp(-0.004f * tables().lam[b] * tables().lam[b]);
			rubV += 0.05f * (std::max(C.rub, 0.15f) * (0.75f + 0.25f * std::sin(3.7f * t)) - rubV);
		}
	}
	// The hair gives, so it cannot follow a rod that moves much faster than the partial
	// it is sounding: the lowest that moves well where the bow is. Pressing stiffens it.
	int sounding(int i) const { int best = 0; float m = 0.f, w = 1.f; for (int k = 0; k < NM; k++, w *= 0.78f) { float a = std::fabs(bowW[k][i]) * w; if (a > m) { m = a; best = k; } } return best; }
	void partial(int i) {
		float f = std::asin(std::min(1.f, 0.5f * G[sounding(i)][i])) / (float)M_PI * sr;
		bowS[i] = 1.7f * clampf(std::pow(500.f / std::max(f, 1.f), 0.6f), 0.35f, 1.6f);      // and a player bows a high one more slowly
		bowC[i] = 1.f - std::exp(-TAU * f * (1.f + 5.f * C.press * C.press) * T);
	}
	void weights(int rod, float x, float wide, int i, float (*w)[NR]) {
		const Tables& Tb = tables();
		for (int k = 0; k < NM; k++) { float a = Tb.beta[k] * wide / std::max(0.02f, len[rod]); w[k][i] = K[k][rod] > 0.f ? Tb.at(k, x) * std::exp(-0.12f * a * a) : 0.f; }
	}

	// ── playing ──
	int nearest(float semisFromC4) const {
		if (n < 1) return 0;
		float f = 261.6256f * std::exp2(semisFromC4 / 12.f), lo = hz[0] * 0.9716f, hi = hz[n - 1] * 1.0293f;
		while (f < lo) f *= 2.f;
		while (f > hi && f * 0.5f >= lo) f *= 0.5f;
		int best = 0;
		for (int i = 1; i < n; i++) if (std::fabs(std::log(hz[i] / f)) < std::fabs(std::log(hz[best] / f)) - 1e-4f) best = i;
		return best;
	}
	// so many places further round the rim
	int along(int rod, int steps) const { return n < 1 ? 0 : rodAt[((place[rod] + steps) % n + n) % n]; }
	Pulse& freePulse() { int b = 0; for (int i = 0; i < NPUL; i++) { if (!pul[i].on) return pul[i]; if (pul[i].t > pul[b].t) b = i; } return pul[b]; }
	void hit(int rod, float amp, float ms, float x) {
		Pulse& u = freePulse();
		float w[NM][NR];
		weights(rod, x, 0.004f, 0, w);
		for (int k = 0; k < NM; k++) u.w[k] = w[k][0];
		u.rod = rod; u.on = true; u.t = 0.f; u.dt = 1000.f * T / ms; u.amp = amp * u.dt;
	}
	void strike(int rod, float vel, float x = 0.5f) {
		if (n < 1) return;
		const Mallet& M = MALLETS[C.mallet];
		vel = clampf(vel, 0.f, 1.f);
		if (vel <= 0.f) return;
		float ms = M.ms * std::pow(0.15f + vel, -0.25f), amp = 0.85f * std::pow(vel, 1.3f);
		hit(rod, amp, ms, x);
		if (M.wide > 0.f) { hit(along(rod, 1), amp * M.wide, ms, x); hit(along(rod, -1), amp * M.wide * 0.8f, ms, x); }
		asleep = false;
	}
	// a hand or a mallet on the pan's floor
	void tap(float vel) {
		vel = clampf(vel, 0.f, 1.f);
		if (vel <= 0.f) return;
		Pulse& u = freePulse();
		u.rod = -1; u.on = true; u.t = 0.f; u.dt = 1000.f * T / (2.2f * std::pow(0.15f + vel, -0.3f)); u.amp = 0.36f * std::pow(vel, 1.3f) * u.dt;
		u.r = 0.4f + 0.18f * noise(); u.a = 3.f * noise();
		asleep = false;
	}

	// friction, 1 at its most: rises to a grip at about half the bow's speed and falls beyond it
	static float grip(float x) { float y = x * 1.8f; return y * SFS_EXP(0.5f - 0.5f * y * y); }

	void next(float& outL, float& outR) {
		if (wait-- <= 0) { wait = BLOCK - 1; control(); }
		if (asleep) { outL = outR = 0.f; hpL = hpR = 0.f; return; }
		// what the rim passes each way
		float W[NR] = {}, S[NR] = {};
		for (int k = 0; k < NM; k++) for (int i = 0; i < nv; i++) S[i] += G[k][i] * q[k][i];
		float F[NB];
		for (int b = 0; b < NB; b++) { const float* s = psi[b]; float y = back * bG[b] * bq[b]; for (int i = 0; i < nv; i++) W[i] += s[i] * y; }
		// The rim's stretch is a square, (rod + pan)^2, so it can only store energy: without
		// the pan's own share in it, joining them firmly would let them fall into each other.
		for (int i = 0; i < nv; i++) S[i] += modes[i] * W[i];
		for (int b = 0; b < NB; b++) { const float* s = psi[b]; const float c = DRIVE * bG[b]; float f = 0.f; for (int i = 0; i < nv; i++) f += s[i] * (push[i] - c * S[i]); F[b] = f; }
		for (int k = 0; k < NM; k++) for (int i = 0; i < nv; i++) p[k][i] = (p[k][i] - K[k][i] * q[k][i] - G[k][i] * W[i]) * R[k][i];
		for (int b = 0; b < NB; b++) bp[b] = (bp[b] - bK[b] * bq[b] + F[b]) * bR[b];

		float down[NR] = {};                      // pushed straight down the rods, felt by the pan a sample later
		for (Pulse& u : pul) if (u.on) {
			float a = u.amp * (1.f - SFS_COS2PI(u.t));
			if (u.rod >= 0) {
				for (int k = 0; k < NM; k++) p[k][u.rod] += a * u.w[k];
				down[u.rod] += KNOCK * a;
			}
			else for (int b = 0; b < NB; b++) bp[b] += a * tables().floorAt(b, u.r, u.a);
			u.t += u.dt;
			if (u.t >= 1.f) u.on = false;
		}
		// bows
		// A player grips the rod to start it and eases off once it moves. Without that a light
		// bow needs half a second to be heard, and a sequencer's gates are shorter.
		float N0 = (14.f + 170.f * C.press * C.press) * T, rough = 0.05f + 0.35f * C.press, start = std::max(0.f, GRIP * T - N0), fall = 1.f - 30.f * T;
		for (int i = 0; i < n; i++) {
			bool on = C.bow[i] > 0.f;
			if (!on && bowN[i] < 1e-3f) { bowN[i] = bowLp[i] = bowV[i] = bowE[i] = 0.f; continue; }
			bowN[i] += ((on ? 1.f : 0.f) - bowN[i]) * (on ? 200.f : 180.f) * T;
			if (on) { if (bowV[i] <= 0.f) bowV[i] = C.bow[i]; bowV[i] += (C.bow[i] - bowV[i]) * 40.f * T; }
			float v = 0.f, vb = bowS[i] * std::max(0.05f, bowV[i]);
			for (int k = 0; k < NM; k++) v += bowW[k][i] * p[k][i];
			bowE[i] = std::max(std::fabs(v), bowE[i] * fall);
			float f = (N0 + start * std::max(0.f, 1.f - bowE[i] / (HELD * vb))) * bowN[i] * vb * (grip((vb - v) / vb) + rough * noise());
			bowLp[i] += bowC[i] * (f - bowLp[i]);
			for (int k = 0; k < NM; k++) p[k][i] += bowW[k][i] * bowLp[i];
			down[i] += SCRAPE * f;
		}
		if (C.rub > 0.f || rubN > 1e-3f) {
			rubN += ((C.rub > 0.f ? 1.f : 0.f) - rubN) * 50.f * T;
			float v = 0.f, vb = 0.4f * std::max(0.05f, rubV);
			for (int b = 0; b < NB; b++) v += rubW[b] * bp[b];
			float f = 150.f * T * rubN * vb * (grip((vb - v) / vb) + 0.15f * noise());
			for (int b = 0; b < NB; b++) bp[b] += rubW[b] * f;
		}

		std::memcpy(push, down, sizeof push);

		float l = 0.f, r = 0.f, air = 0.f;
		for (int b = 0; b < NB; b++) { bq[b] += bp[b]; l += bL[b] * bp[b]; r += bR_[b] * bp[b]; air += tables().volume[b] * bp[b]; }
		float o[NR] = {};
		for (int k = 0; k < NM; k++) for (int i = 0; i < nv; i++) { q[k][i] += p[k][i]; o[i] += D[k][i] * p[k][i]; }
		for (int i = 0; i < nv; i++) { l += panL[i] * o[i]; r += panR[i] * o[i]; }
		airP = (airP - airK * airQ + 180.f * T * air) * airR; airQ += airP;
		l += 0.8f * airP; r += 0.8f * airP;
		hpL += hpC * (l - hpL); hpR += hpC * (r - hpR);
		even += 40.f * T * (evenTo - even);
		outL = even * (l - hpL); outR = even * (r - hpR);
	}
};

} // namespace shiver
