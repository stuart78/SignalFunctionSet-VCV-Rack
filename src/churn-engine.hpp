// Churn: a cube of liquid that can be shaken, kicked and spun. Free of Rack.
//
// The liquid is particles on a coarse grid (FLIP, after Zhu & Bridson 2005): the particles
// carry the motion, the grid makes it incompressible, and the pressure that does so is the
// real one. So it splashes, breaks up and climbs the walls, which a height field cannot.
//
// The cube is a rigid body. What it is given is torque; what it keeps is angular
// momentum, so making it lighter while it turns makes it turn faster.
//
// Everything is in the cube's own units: a side is 1, gravity is 1, and a unit of time is
// sqrt(side / g). The size of the cube then only decides how long a unit is: 0.1 s for
// 10 cm, 1 s for 10 m.
//
// A step costs a few hundred microseconds, too long for one audio sample, so it is cut
// into pieces: work() does one and returns true when the step is complete.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace churn {

static const int N = 10, S = N + 1, SS = S * S * S, PER_CELL = 4;
static const int MAXP = N * N * N * PER_CELL * 9 / 10;
static const float H = 1.f / N, DT = 0.04f;
static const float FASTEST = 3.f;                  // the most the cube turns, radians a unit
static const float KICK = 1.2f, KICK_LEN = 0.5f;   // a kick: this many g for this long

struct V {
	float x, y, z;
	V(float a = 0, float b = 0, float c = 0) : x(a), y(b), z(c) {}
	V operator+(V o) const { return V(x + o.x, y + o.y, z + o.z); }
	V operator-(V o) const { return V(x - o.x, y - o.y, z - o.z); }
	V operator*(float s) const { return V(x * s, y * s, z * s); }
	float dot(V o) const { return x * o.x + y * o.y + z * o.z; }
	V cross(V o) const { return V(y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x); }
	float len() const { return std::sqrt(dot(*this)); }
	float& operator[](int i) { return i == 0 ? x : i == 1 ? y : z; }
	float operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
};

struct Quat {
	float w = 1.f; V v;
	V to(V a) const { V t = v.cross(a) * 2.f; return a + t * w + v.cross(t); }        // the cube's axes to the room's
	V from(V a) const { V t = a.cross(v) * 2.f; return a + t * w + t.cross(v); }      // and back
	void turn(V r) {                                                                  // by this much, in the room's axes
		float a = r.len(), s = a > 1e-6f ? std::sin(0.5f * a) / a : 0.5f, c = std::cos(0.5f * a);
		V k = r * s; float nw = c * w - k.dot(v); V nv = v * c + k * w + k.cross(v);
		float n = 1.f / std::sqrt(nw * nw + nv.dot(nv)); w = nw * n; v = nv * n;
	}
};

struct Liquid { float visc, spring, flip; };
// one line of liquids: 0 water, 1 glycerine, 2 jelly
inline Liquid liquidAt(float k) {
	k = std::min(2.f, std::max(0.f, k));
	float a = std::min(1.f, k), b = std::max(0.f, k - 1.f);
	Liquid l = {0.0003f * std::pow(40.f, a), 0.5f * b * std::sqrt(b), 0.985f - 0.035f * a};
	return l;
}

// What is asked of it, set before a step.
struct Controls {
	float liquid = 0.f, fill = 0.5f, shake = 0.f;      // shake: the most it is pushed about by itself, in g
	V torque;                                          // about the room's axes: x right, y up, z to the front
	float inertia = 1.f, friction = 0.5f, righting = 0.f;
	bool hand = false; V handTurn;                     // a hand on it, and how far it still has to turn it
};

struct Reading { V v; float speed = 0, pressure = 0, wet = 0; };

struct Engine {
	Controls C;
	struct P { V x, v; float e[6]; };
	std::vector<P> ps;                                 // never more than MAXP
	double t = 0;
	float energy = 0;
	// the cube
	Quat q; V L, w; float inertia = 1.f, kick = 0.f, kickAngle = 0.f;

	Engine() {
		ps.reserve(MAXP); cells.reserve(N * N * N); scratch.resize(SS);
		for (int c = 0; c < 3; c++) { before[c].resize(SS); f[c].resize(SS); old[c].resize(SS); wt[c].resize(SS); }
		for (auto& e : el) e.resize(SS);
		p.resize(SS); cnt.resize(SS); wet.resize(SS);
		reset();
	}
	// level, still, and freshly poured
	void reset() {
		ps.clear(); stage = 0; unit = 0; kick = 0; q = Quat(); L = w = V(); inertia = C.inertia; energy = 0;
		for (int c = 0; c < 3; c++) { std::fill(f[c].begin(), f[c].end(), 0.f); std::fill(old[c].begin(), old[c].end(), 0.f); }
		std::fill(p.begin(), p.end(), 0.f); std::fill(cnt.begin(), cnt.end(), 0.f); std::fill(wet.begin(), wet.end(), 0);
		float fill = std::min(0.9f, std::max(0.05f, C.fill));
		for (int i = 0, n = want(); i < n; i++) {           // evenly spread, so none starts squeezed
			P a; std::memset(a.e, 0, sizeof a.e);
			a.x = V(in(std::fmod(0.5f + i * 0.8191725134f, 1.f)), in(fill * std::fmod(0.5f + i * 0.6710436067f, 1.f)), in(std::fmod(0.5f + i * 0.5497004779f, 1.f)));
			ps.push_back(a);
		}
		for (const P& a : ps) deposit(a);
		for (int k = 0; k < N; k++) for (int j = 0; j < N; j++) for (int i = 0; i < N; i++) if (wet[id(i, j, k)]) p[id(i, j, k)] = std::max(0.f, fill - (j + 0.5f) * H);
	}
	int want() const { return std::min(MAXP, std::max(1, (int)(C.fill * N * N * N * PER_CELL))); }
	void strike() { kick = KICK_LEN; kickAngle += 2.399963f; }
	void step() { while (!work()) {} }

	// one piece of a step; true when that was the last
	bool work() {
		const int CHUNK = 160;
		switch (stage) {
			case 0: begin(); return next();
			case 1: { int e = std::min((int)ps.size(), (unit + 1) * CHUNK); for (int i = unit * CHUNK; i < e; i++) deposit(ps[i]); unit++; return e == (int)ps.size() ? next() : false; }
			case 2: normalise(); return next();
			case 3: push(unit); if (++unit < 3) return false; if (Q.spring > 0) bend(); walls(); return next();
			case 4: if (Q.visc < 0.0005f) return next();
				// Friction must not see the weight that pressure is already carrying, or it turns it
				// into a slow current that never stops: the last step's pressure is let act first.
				if (unit == 0) { for (int i = 0; i < SS; i++) if (!wet[i]) p[i] = 0; press(-1.f); }
				{ float d = thicken(unit % 3, unit < 3); moved = unit % 3 ? std::max(moved, d) : d; } unit++;
				if (unit < 36 && (unit % 3 || moved > 3e-4f)) return false;
				press(1.f); return next();
			case 5: gather(); return next();
			case 6: { float worst = 0; for (int i = 0; i < 2; i++) worst = sweep(); unit++; return worst < 2e-4f || unit >= 12 ? next() : false; }
			case 7: press(-1.f); return next();
			case 8: reach(unit); if (++unit < 3) return false; walls(); if (Q.spring > 0) rates(); sum = 0; return next();
			default: {
				int e = std::min((int)ps.size(), (unit + 1) * CHUNK / 2); for (int i = unit * CHUNK / 2; i < e; i++) carry(ps[i]);
				unit++; if (e < (int)ps.size()) return false;
				energy = sum / std::max<size_t>(1, ps.size()); t += DT; stage = unit = 0; return true;
			}
		}
	}

	// Between steps, what the liquid is doing at a place in the cube.
	Reading read(V x) const {
		Reading r; W c = weigh(x, .5f, .5f, .5f);
		r.wet = std::min(1.f, at(cnt, c) / (0.75f * PER_CELL));
		r.v = velocity(f, x) * r.wet; r.speed = r.v.len();
		r.pressure = std::max(0.f, at(p, c));
		return r;
	}
	V down() const { return q.from(V(0, -1, 0)); }

private:
	Liquid Q = {0, 0, 0};
	std::vector<float> f[3], old[3], wt[3], p, cnt, el[6], scratch;
	std::vector<uint8_t> wet;
	struct Cell { int c; float a, b; uint8_t open; };
	std::vector<Cell> cells;
	int stage = 0, unit = 0; float sum = 0; uint32_t dice = 9;
	V gravity, spin, spinUp;
	bool turning = false;

	bool next() { stage++; unit = 0; return false; }
	float rnd() { dice = dice * 1664525u + 1013904223u; return (dice >> 8) / 16777216.f; }
	static float in(float x) { return std::min(0.999f, std::max(0.001f, x)); }
	static int id(int i, int j, int k) { return i + S * (j + S * k); }
	static int stride(int a) { return a == 0 ? 1 : a == 1 ? S : S * S; }
	// every place where a component stands
	template <class F> static void each(int c, F go) { for (int k = 0; k < N + (c == 2); k++) for (int j = 0; j < N + (c == 1); j++) for (int i = 0; i < N + (c == 0); i++) go(i, j, k, id(i, j, k)); }

	// the eight grid places round a point, for a field standing at `o` within each cell
	struct W { int c[8]; float w[8]; };
	static W weigh(V x, float ox, float oy, float oz) {
		const float o[3] = {ox, oy, oz}; int b[3]; float r[3];
		for (int a = 0; a < 3; a++) { int hi = o[a] > 0 ? N - 2 : N - 1; float g = std::min(hi + 1.f, std::max(0.f, x[a] * N - o[a])); b[a] = std::min(hi, (int)g); r[a] = g - b[a]; }
		W w; int m = id(b[0], b[1], b[2]);
		float x0 = 1 - r[0], y0 = 1 - r[1], z0 = 1 - r[2], a = y0 * z0, d = r[1] * z0, e = y0 * r[2], g = r[1] * r[2];
		const float k[8] = {x0 * a, r[0] * a, x0 * d, r[0] * d, x0 * e, r[0] * e, x0 * g, r[0] * g};
		const int q[8] = {m, m + 1, m + S, m + S + 1, m + S * S, m + S * S + 1, m + S * S + S, m + S * S + S + 1};
		for (int i = 0; i < 8; i++) { w.w[i] = k[i]; w.c[i] = q[i]; }
		return w;
	}
	static W weigh(int c, V x) { return weigh(x, c == 0 ? 0.f : 0.5f, c == 1 ? 0.f : 0.5f, c == 2 ? 0.f : 0.5f); }
	static float at(const std::vector<float>& q, const W& w) { float s = 0; for (int k = 0; k < 8; k++) s += w.w[k] * q[w.c[k]]; return s; }
	static V velocity(const std::vector<float>* g, V x) { return V(at(g[0], weigh(0, x)), at(g[1], weigh(1, x)), at(g[2], weigh(2, x))); }

	void begin() {
		Q = liquidAt(C.liquid);
		body();
		// poured in from above, or drained away
		int n = want();
		for (int i = 0; i < 24 && (int)ps.size() > n; i++) ps.pop_back();
		V top = V(.5f, .5f, .5f) - gravity * 0.42f;
		for (int i = 0; i < 24 && (int)ps.size() < n; i++) {
			P a; std::memset(a.e, 0, sizeof a.e);
			for (int k = 0; k < 3; k++) a.x[k] = in(top[k] + 0.16f * (rnd() - 0.5f));
			a.v = gravity * 0.5f; ps.push_back(a);
		}
		for (int c = 0; c < 3; c++) { std::fill(f[c].begin(), f[c].end(), 0.f); std::fill(wt[c].begin(), wt[c].end(), 0.f); }
		std::fill(cnt.begin(), cnt.end(), 0.f); std::fill(wet.begin(), wet.end(), 0);
		if (Q.spring > 0) for (auto& e : el) std::fill(e.begin(), e.end(), 0.f);
	}
	void body() {
		inertia += (std::max(0.05f, C.inertia) - inertia) * std::min(1.f, DT / 0.3f);
		V was = w, up = q.to(V(0, 1, 0));
		L = (L + (C.torque + up.cross(V(0, 1, 0)) * C.righting) * DT) * std::exp(-C.friction / inertia * DT);
		V to = L * (1.f / inertia);
		if (C.hand) to = C.handTurn * (1.f / 0.25f);                      // a hand is stronger than any of it
		float s = to.len(); if (s > FASTEST) to = to * (FASTEST / s);
		V d = to - w; s = d.len(); if (s > 5.f * DT) d = d * (5.f * DT / s);
		w = w + d; L = w * inertia;
		if (C.hand) C.handTurn = C.handTurn - w * DT;
		q.turn(w * DT);
		// shaken to and fro at the pace the liquid itself swings, in a direction that wanders
		float tm = (float)std::fmod(t, 1e5), pace = std::sqrt(3.14159265f * std::tanh(3.14159265f * std::max(0.1f, C.fill)));
		phase = std::fmod(phase + pace * DT * (1.f + 0.12f * std::sin(0.071f * tm)), 6.2831853f);
		float a = 0.113f * tm + std::sin(0.047f * tm), g = C.shake * std::sin(phase) * (0.65f + 0.35f * std::sin(0.083f * tm));
		V go(g * std::cos(a), 0.25f * C.shake * std::sin(0.61f * tm), g * std::sin(a));
		if (kick > 0) { go = go + V(KICK * std::cos(kickAngle), 0.3f * KICK, KICK * std::sin(kickAngle)); kick -= DT; }
		gravity = q.from(V(0, -1, 0)); felt = q.from(V(0, -1, 0) - go);
		spin = q.from(w); spinUp = q.from((w - was) * (1.f / DT));
		turning = spin.dot(spin) + spinUp.dot(spinUp) > 1e-8f;
	}
	V felt; float phase = 0;

	// ── particles to grid ──
	void deposit(const P& a) {
		for (int c = 0; c < 3; c++) { W w = weigh(c, a.x); for (int k = 0; k < 8; k++) { f[c][w.c[k]] += w.w[k] * a.v[c]; wt[c][w.c[k]] += w.w[k]; } }
		wet[id((int)(a.x.x * N), (int)(a.x.y * N), (int)(a.x.z * N))] = 1;
		W w = weigh(a.x, .5f, .5f, .5f);
		for (int k = 0; k < 8; k++) { cnt[w.c[k]] += w.w[k]; if (Q.spring > 0) for (int i = 0; i < 6; i++) el[i][w.c[k]] += w.w[k] * a.e[i]; }
	}
	void normalise() {
		if (Q.spring > 0) for (int i = 0; i < SS; i++) if (cnt[i] > 0) for (auto& e : el) e[i] /= cnt[i];
		for (int c = 0; c < 3; c++) { for (int i = 0; i < SS; i++) if (wt[c][i] > 1e-6f) f[c][i] /= wt[c][i]; old[c] = f[c]; }
	}
	// what the cube is doing, felt inside it
	void push(int c) {
		each(c, [&](int i, int j, int k, int m) {
			if (wt[c][m] <= 1e-6f) return;
			V a = felt;
			if (turning) {
				V r((i + (c == 0 ? 0 : .5f)) * H - .5f, (j + (c == 1 ? 0 : .5f)) * H - .5f, (k + (c == 2 ? 0 : .5f)) * H - .5f), v = velocity(old, r + V(.5f, .5f, .5f));
				a = a - spinUp.cross(r) - spin.cross(spin.cross(r)) - spin.cross(v) * 2.f;
			}
			f[c][m] += DT * a[c];
		});
	}
	void walls() {
		for (int a = 0; a < N; a++) for (int b = 0; b < N; b++) { f[0][id(0, a, b)] = f[0][id(N, a, b)] = 0; f[1][id(a, 0, b)] = f[1][id(a, N, b)] = 0; f[2][id(a, b, 0)] = f[2][id(a, b, N)] = 0; }
	}
	// jelly: the push of a bent shape, from the strain each particle remembers
	void bend() {
		static const int IX[3][3] = {{0, 3, 4}, {3, 1, 5}, {4, 5, 2}};
		float g = 2.f * Q.spring * DT / H;
		for (int c = 0; c < 3; c++) each(c, [&](int i, int j, int k, int m) {
			const int q[3] = {i, j, k}; if (q[c] == 0 || q[c] == N || wt[c][m] <= 1e-6f) return;
			int b = m - stride(c); float s = el[IX[c][c]][m] - el[IX[c][c]][b];
			for (int d = 0; d < 3; d++) if (d != c) { int u = q[d] < N - 1 ? stride(d) : 0, l = q[d] > 0 ? stride(d) : 0; const auto& E = el[IX[c][d]]; s += 0.25f * (E[m + u] + E[b + u] - E[m - l] - E[b - l]); }
			f[c][m] += g * s;
		});
	}
	// how fast it is being bent, at the middle of every cell
	void rates() {
		static const int IX[3][3] = {{0, 3, 4}, {3, 1, 5}, {4, 5, 2}};
		for (auto& e : el) std::fill(e.begin(), e.end(), 0.f);
		for (int k = 0; k < N; k++) for (int j = 0; j < N; j++) for (int i = 0; i < N; i++) {
			const int q[3] = {i, j, k}, m = id(i, j, k); float tr = 0;
			for (int c = 0; c < 3; c++) for (int d = 0; d < 3; d++) {
				if (c == d) { float g = (f[c][m + stride(c)] - f[c][m]) * N; el[c][m] = g; tr += g / 3.f; continue; }
				int u = q[d] < N - 1 ? stride(d) : 0, l = q[d] > 0 ? stride(d) : 0; float span = u && l ? 2.f : 1.f;
				el[IX[c][d]][m] += 0.25f * N / span * (f[c][m + u] + f[c][m + u + stride(c)] - f[c][m - l] - f[c][m - l + stride(c)]);
			}
			for (int c = 0; c < 3; c++) el[c][m] -= tr;
		}
	}
	void strain(P& a) const {
		W w = weigh(a.x, .5f, .5f, .5f);
		for (int i = 0; i < 6; i++) a.e[i] = std::min(0.6f, std::max(-0.6f, (a.e[i] + DT * at(el[i], w)) * (1.f - 0.02f * DT)));
	}
	// friction inside the liquid and against the walls, solved so that any thickness is stable
	float thicken(int c, bool first) {
		float most = 0;
		if (first) before[c] = f[c];
		const float u = DT / (H * H) * Q.visc;
		each(c, [&](int i, int j, int k, int m) {
			const int q[3] = {i, j, k}; if (q[c] == 0 || q[c] == N || wt[c][m] <= 1e-6f) return;
			float s = 0, n = 0;
			for (int d = 0; d < 3; d++) for (int e = -1; e <= 1; e += 2) {
				int o = q[d] + e; if (o < 0 || o > (d == c ? N : N - 1)) { n += 2.f; continue; }      // the wall, half a cell away, does not move
				int z = m + e * stride(d); if (wt[c][z] <= 1e-6f) continue;                          // air does not drag
				s += f[c][z]; n += 1.f;
			}
			float to = (before[c][m] + u * s) / (1.f + u * n); most = std::max(most, std::fabs(to - f[c][m])); f[c][m] = to;
		});
		return most;
	}
	std::vector<float> before[3]; float moved = 0;
	// ── the pressure that keeps its volume ──
	void gather() {
		cells.clear();
		for (int k = 0; k < N; k++) for (int j = 0; j < N; j++) for (int i = 0; i < N; i++) {
			int m = id(i, j, k); if (!wet[m]) { p[m] = 0; continue; }
			Cell c; c.c = m; c.a = 0; c.open = 0; const int q[3] = {i, j, k}; float div = 0;
			for (int d = 0; d < 3; d++) { div += f[d][m + stride(d)] - f[d][m]; if (q[d] > 0) { c.open |= 1 << (2 * d); c.a++; } if (q[d] < N - 1) { c.open |= 2 << (2 * d); c.a++; } }
			float over = cnt[m] / PER_CELL - 1.35f;                            // too many in one place: let them spread. Chance alone makes a third
			c.b = (-div + std::min(0.3f, 0.2f * std::max(0.f, over)) * H / DT) * H / DT; c.a = 1.f / c.a;
			cells.push_back(c);
		}
	}
	float sweep() {
		float worst = 0; float* P_ = p.data();
		for (const Cell& c : cells) {
			const float* a = P_ + c.c; float s = c.b;
			if (c.open == 63) s += a[-1] + a[1] + a[-S] + a[S] + a[-S * S] + a[S * S];
			else { if (c.open & 1) s += a[-1]; if (c.open & 2) s += a[1]; if (c.open & 4) s += a[-S]; if (c.open & 8) s += a[S]; if (c.open & 16) s += a[-S * S]; if (c.open & 32) s += a[S * S]; }
			float e = 1.6f * (s * c.a - *a); P_[c.c] += e; worst = std::max(worst, std::fabs(e));
		}
		return worst;
	}
	void press(float sign) {
		for (int c = 0; c < 3; c++) each(c, [&](int i, int j, int k, int m) {
			const int q[3] = {i, j, k}; if (q[c] == 0 || q[c] == N) { f[c][m] = 0; return; }
			int b = m - stride(c); if (wet[m] || wet[b]) f[c][m] += sign * DT / H * (p[m] - p[b]);
		});
	}
	// carry the surface's motion a place out into the air, for particles near it
	void reach(int c) {
		scratch = f[c];
		each(c, [&](int i, int j, int k, int m) {
			if (wt[c][m] > 1e-6f) return;
			const int q[3] = {i, j, k}; float s = 0; int n = 0;
			for (int d = 0; d < 3; d++) for (int e = -1; e <= 1; e += 2) { int o = q[d] + e; if (o < 0 || o > (d == c ? N : N - 1)) continue; int z = m + e * stride(d); if (wt[c][z] > 1e-6f) { s += scratch[z]; n++; } }
			f[c][m] = n ? s / n : 0;
		});
	}
	// ── grid to particles ──
	void carry(P& a) {
		V now = velocity(f, a.x), was = velocity(old, a.x);
		if (Q.spring > 0) strain(a); else std::memset(a.e, 0, sizeof a.e);
		a.v = now * (1 - Q.flip) + (a.v + now - was) * Q.flip;
		V mid = a.x + now * (0.5f * DT); for (int i = 0; i < 3; i++) mid[i] = in(mid[i]);
		a.x = a.x + velocity(f, mid) * DT;
		for (int i = 0; i < 3; i++) { if (a.x[i] < 0.001f) { a.x[i] = 0.001f; a.v[i] = std::max(0.f, a.v[i]); } if (a.x[i] > 0.999f) { a.x[i] = 0.999f; a.v[i] = std::min(0.f, a.v[i]); } }
		sum += 0.5f * a.v.dot(a.v);
	}
};

} // namespace churn
