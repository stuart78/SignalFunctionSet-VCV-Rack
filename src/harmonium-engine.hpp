// =============================================================================
// Harmonium engine: an Indian hand harmonium. Free of Rack.
//
// The reeds and the air are src/free-reed.hpp, the same as Shruti's. What is
// here is the rest of the instrument: 42 keys, three sets of reeds behind them
// (bass, male, female, an octave apart), a stop for each set, five drone reeds
// with stops of their own, a coupler, and a tremolo flap in the air supply.
//
// One key opens one valve for all three sets, and a stop lets air into its own
// set's chamber, so what sounds is every key that is down in every set that is
// drawn. The chamber tone, the flap and the box are ESTIMATES.
// Design: docs/harmonium-design.md. Measured by tools/harmonium-proto.cpp.
// =============================================================================
#pragma once
#include "free-reed.hpp"

namespace harmonium {
using namespace freereed;

static const int NK = 42;               // three and a half octaves, C to F
static const int NS = 3;                // bass, male, female
static const int ND = 5;                // drones
static const int KEY_C4 = 12;           // the key that sounds C4 in the male set
static const float THRIFT = 0.55f;       // the air a reed uses, against a shruti box's
static const int DRONE_MAX = 24;        // semitones above the root a drone can be tuned

struct Controls {
	float push = 0.f, intake = 0.f;     // the hand on the bellows
	bool letOut = false;                // nobody is pumping: the reservoir is emptied
	float stroke = 0.8f;                // how hard it pushes, 0 .. 1
	float reservoir = 0.7f;             // 0 .. 1
	float steady = 0.f;                 // kPa beside the pump
	float stop[NS] = {1.f, 1.f, 0.f};   // how far each is drawn, 0 .. 1
	float tremolo = 0.f;                // 0 .. 1
	float tremHz = 5.f;                 // at 0.8 kPa: the air drives the flap
	float detune = 3.f;                 // cents between the sets
	float tone = 0.6f;                  // 0 .. 1
	float air = 0.3f;                   // 0 .. 1
	float root = 0.f;                   // semitones above C: the drones, and just intonation
	bool just = false;
	bool key[NK] = {};
	bool coupler = false;
	int couple = -12;                   // the other key it pulls down
	bool drone[ND] = {};
	int note[ND] = {0, 5, 7, 11, 12};   // semitones above the root
	float droneLevel = 0.7f;
	float release = 0.15f;              // seconds to fall 40 dB
};

struct Engine : Air {
	float sr = 48000.f;
	Reed reed[NK][NS], dr[ND];
	Controls C;
	bool down[NK] = {}, wasDrone[ND] = {};
	float valve[NK] = {}, stop[NS] = {}, dvalve[ND] = {};
	float level[NK] = {}, dlevel[ND] = {};      // how strongly each sounds, for the drawing
	float norm = 0.5f, flap = 0.f, trem = 0.f, drones = 0.7f;
	float tickEnv = 0.f;

	Peak pk[2][3];
	float ch[NS][2] = {}, chG[NS] = {1.f, 1.f, 1.f};
	float hp[2] = {}, lp1[2] = {}, lp2[2] = {}, lpF = -1.f, lpG = 0.f;
	float nz1 = 0.f, nz2 = 0.f, nGain = 0.f;
	uint32_t rng = 0x6D2B79F5u;
	float outBuf[2][BLOCK] = {};
	int pos = BLOCK;
	const Tables* T = nullptr;

	Engine() {
		T = &tables();
		for (int k = 0; k < NK; k++) for (int s = 0; s < NS; s++) character(reed[k][s], k * 131 + s * 17 + 9, 1.1f * k / (NK - 1) - 0.55f);
		for (int d = 0; d < ND; d++) character(dr[d], 9001 + d * 37, 0.2f * d - 0.4f);
		setSampleRate(48000.f);
	}
	static void character(Reed& r, uint32_t h, float x) {
		r.thr = P_ON * (1.f + 0.25f * hash11(h * 3 + 1));
		r.vary = hash11(h * 5 + 2);
		r.gain = std::pow(10.f, 0.05f * hash11(h * 7 + 3));
		r.ph = 0.5f + 0.5f * hash11(h * 11 + 4);
		float th = (x + 0.06f * hash11(h * 13) + 1.f) * 0.25f * (float)M_PI;
		r.panL = std::cos(th); r.panR = std::sin(th);
	}
	void setSampleRate(float s) {
		sr = s;
		// a wide shallow case, larger than a shruti box
		static const float F[3] = {330.f, 900.f, 2300.f}, Q[3] = {1.1f, 1.5f, 1.6f}, G[3] = {3.f, 4.f, 4.f};
		for (int c = 0; c < 2; c++) for (int i = 0; i < 3; i++)
			pk[c][i].set(F[i] * (c ? 1.05f : 0.96f), Q[i], G[i], sr);
		// the bass set sits furthest back in the case, the female nearest the opening
		static const float CF[NS] = {3200.f, 8000.f, 16000.f};
		for (int i = 0; i < NS; i++) chG[i] = 1.f - std::exp(-2.f * (float)M_PI * std::min(CF[i], 0.4f * sr) / sr);
		lpF = -1.f;
		for (int k = 0; k < NK; k++) for (int i = 0; i < NS; i++) reed[k][i].f = 0.f;
		for (int d = 0; d < ND; d++) dr[d].f = 0.f;
	}
	void reset() {
		empty();
		for (int k = 0; k < NK; k++) { valve[k] = 0.f; for (int s = 0; s < NS; s++) { reed[k][s].E = reed[k][s].amp = reed[k][s].ping = 0.f; reed[k][s].live = false; } }
		for (int d = 0; d < ND; d++) { dvalve[d] = 0.f; dr[d].E = dr[d].amp = dr[d].ping = 0.f; dr[d].live = false; }
	}

	// a note `k` semitones above C3, tuned from the root in just intonation
	float noteHz(int k) const {
		if (!C.just) return 130.8128f * std::exp2(k / 12.f);
		int d = ((k - (int)C.root) % 12 + 12) % 12;
		return 130.8128f * std::exp2((k - d) / 12.f) * JUST[d];
	}
	float keyHz(int k, int s) const { return noteHz(k) * (s == 0 ? 0.5f : s == 2 ? 2.f : 1.f); }
	float droneHz(int d) const { return noteHz((int)C.root + C.note[d]); }

	void render() {
		const float dt = BLOCK / sr, invB = 1.f / BLOCK;
		if (C.letOut) letOut(dt);
		blow(dt, C.reservoir, P_HAND * clampf(C.stroke, 0.f, 1.f) * clampf(C.push, 0.f, 1.25f), 0.f, C.steady, 7.f);

		// A flap in the way of the air, blown round by it: it turns faster the harder
		// the pumping, and stops with it.
		trem += (clampf(C.tremolo, 0.f, 1.f) - trem) * (1.f - std::exp(-dt / 0.03f));
		flap += C.tremHz * std::sqrt(std::max(0.f, p) / 0.8f) * dt; flap -= std::floor(flap);
		float pr = p * (1.f - 0.6f * trem * (0.5f - 0.5f * std::cos(2.f * (float)M_PI * flap)));

		// ── keys, stops ──
		float kv = 1.f - std::exp(-dt / 0.006f), ks = 1.f - std::exp(-dt / 0.02f);
		float kr = 1.f - std::exp(-dt * 4.6f / std::max(0.01f, C.release));
		float n = 0.f, nStop = 0.f;
		for (int s = 0; s < NS; s++) {
			float to = clampf(C.stop[s], 0.f, 1.f);
			stop[s] += (to - stop[s]) * ks;
			if (std::fabs(to - stop[s]) < 1e-4f) stop[s] = to;
			nStop += stop[s];
		}
		for (int k = 0; k < NK; k++) {
			int o = k - C.couple;
			bool dn = C.key[k] || (C.coupler && o >= 0 && o < NK && C.key[o]);
			if (dn != down[k]) { down[k] = dn; tickEnv = std::max(tickEnv, dn ? 1.f : 0.6f); }
			slew(valve[k], dn, kv, kr);
			n += valve[k] * nStop;
			level[k] = 0.f;
		}
		for (int d = 0; d < ND; d++) {
			if (C.drone[d] != wasDrone[d]) { wasDrone[d] = C.drone[d]; tickEnv = 1.f; }
			slew(dvalve[d], C.drone[d], kv, kr);
			n += dvalve[d];
		}
		float normWas = norm;
		norm += (0.62f / std::sqrt(1.f + n / 4.f) - norm) * (1.f - std::exp(-dt / 0.08f));
		drones += (clampf(C.droneLevel, 0.f, 1.f) - drones) * ks;

		// ── the reeds ──
		float bus[NS][2][BLOCK] = {};
		float flow = 0.f;
		for (int k = 0; k < NK; k++) for (int s = 0; s < NS; s++) {
			Reed& r = reed[k][s];
			float vo = valve[k] * stop[s];
			if (r.silent(vo)) continue;
			float pe = vo > 0.f ? pr * (0.5f + 0.5f * vo) : 0.f, f0 = keyHz(k, s);
			float cents = pressureCents(pe) + C.detune * (0.5f * (s - 1) + 0.25f * r.vary);
			float lev = r.run(*T, sr, f0, pe, vo, 1.f, cents, bus[s][0], bus[s][1]);
			flow += Reed::use(f0, vo, p, lev);
			level[k] = std::max(level[k], lev * std::min(1.f, pe / 0.6f) * vo);
		}
		for (int d = 0; d < ND; d++) {
			dlevel[d] = 0.f;
			float vo = dvalve[d];
			if (dr[d].silent(vo)) continue;
			float pe = vo > 0.f ? pr * (0.5f + 0.5f * vo) : 0.f, f0 = droneHz(d);
			float lev = dr[d].run(*T, sr, f0, pe, vo, drones, pressureCents(pe) + 0.25f * C.detune * dr[d].vary, bus[1][0], bus[1][1]);
			flow += Reed::use(f0, vo, p, lev);
			dlevel[d] = lev * std::min(1.f, pe / 0.6f) * vo;
		}
		outflow = THRIFT * flow;

		// ── the case ──
		float fc = 900.f * std::pow(18.f, clampf(C.tone, 0.f, 1.f)) * std::sqrt(0.4f + 0.75f * p);
		if (fc != lpF) { lpF = fc; lpG = 1.f - std::exp(-2.f * (float)M_PI * std::min(fc, 0.4f * sr) / sr); }
		float hpG = 1.f - std::exp(-2.f * (float)M_PI * 45.f / sr);
		float nT = C.air * (0.08f * C.intake * clampf(C.stroke, 0.f, 1.f) + 0.03f * std::min(3.f, inflow) + 0.015f * std::min(4.f, flow) * p);
		float dn = (nT - nGain) * invB, tk = std::exp(-1.f / (0.004f * sr));
		for (int i = 0; i < BLOCK; i++) {
			rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
			float w = (float)(rng >> 8) * (1.f / 8388608.f) - 1.f;
			nGain += dn;
			nz1 += 0.25f * (w - nz1); nz2 += 0.03f * (nz1 - nz2);
			tickEnv *= tk;
			float nn = (nz1 - nz2) * (nGain * 3.f + 0.5f * C.air * tickEnv);
			float g = normWas + (norm - normWas) * (i + 1) * invB;
			for (int c = 0; c < 2; c++) {
				float x = 0.f;
				for (int s = 0; s < NS; s++) { ch[s][c] += chG[s] * (bus[s][c][i] - ch[s][c]); x += ch[s][c]; }
				x = x * g + nn;
				hp[c] += hpG * (x - hp[c]); x -= hp[c];
				x = pk[c][2].run(pk[c][1].run(pk[c][0].run(x)));
				lp1[c] += lpG * (x - lp1[c]); lp2[c] += lpG * (lp1[c] - lp2[c]);
				outBuf[c][i] = lp2[c];
			}
		}
		for (int c = 0; c < 2; c++) { hp[c] += 1e-20f; lp1[c] += 1e-20f; for (int s = 0; s < NS; s++) ch[s][c] += 1e-20f; }
	}
	static void slew(float& v, bool open, float kv, float kr) {
		float to = open ? 1.f : 0.f;
		v += (to - v) * (to > v ? kv : kr);
		if (std::fabs(to - v) < 1e-4f) v = to;
	}

	void next(float& l, float& r) {
		if (pos >= BLOCK) { render(); pos = 0; }
		l = outBuf[0][pos]; r = outBuf[1][pos]; pos++;
	}
};

// The key for a pitch in semitones above C4. Past either end of the keyboard a
// note moves by octaves onto it.
inline int keyFor(float semis) {
	int k = (int)std::lround(clampf(semis, -600.f, 600.f)) + KEY_C4;
	while (k < 0) k += 12;
	while (k >= NK) k -= 12;
	return k;
}

} // namespace harmonium
