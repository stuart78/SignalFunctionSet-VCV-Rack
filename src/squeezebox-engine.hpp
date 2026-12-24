// =============================================================================
// Squeezebox engine: accordion, bandoneon and concertina. Free of Rack.
//
// The reeds are src/free-reed.hpp, as Shruti's and Harmonium's. The air is not.
// A squeezebox has no reservoir: the pressure at the reeds is what the arms put
// on the bellows, so it is the loudness, and it follows the arms at once. The
// bellows are only so long. The air the reeds use moves them, in or out, and at
// the end of their travel they have to be turned. Between notes, or as a note
// starts, a turn is not heard: the notes that are sounding go on as they were, and the
// new one starts at full pressure. Under notes that are held with no new one starting,
// a turn the air needs is a small dip, and one that was asked for (SHAKE, TURN, the
// sign of PRESSURE) fades the held notes out in 10 ms and starts them again, as new
// notes start. Notes that were let go fade on their own and hear none of this. Each
// note has one tongue for each direction, so after a turn a different tongue starts.
//
// The three instruments differ in their notes, ranks of reeds, body, bellows and
// how quickly the arms can move them. Tremolo tuning and the bend come from
// measurements (docs/squeezebox-design.md); bodies, volumes and speech times are
// ESTIMATES. Measured by tools/squeezebox-proto.cpp.
// =============================================================================
#pragma once
#include "free-reed.hpp"

namespace squeezebox {
using namespace freereed;

static const int NK = 61;               // C2 to C7, semitones from C2
static const int NR = 5;                // ranks of reeds
enum Rank { LOW, MID, SHARP, FLAT, HIGH };      // an octave below, at pitch, two tuned either side, an octave above
enum Kind { ACCORDION, BANDONEON, CONCERTINA, KINDS };
enum Side { LEFT, RIGHT };

struct Register { const char* name; float g[NR]; };
struct Spec {
	const char* name;
	int lo[2], hi[2];                   // the notes under each hand, from C2
	bool shared;                        // the two hands divide one scale between them
	const Register* reg; int nreg;
	float left[NR];                     // the left hand's own reeds, where it has its own (accordion)
	float volume;                       // how much air one stroke has in it
	float arm;                          // seconds the arms need to change the pressure
	float turn;                         // seconds a turn of the bellows lasts
	float quick;                        // how fast the reeds speak
	float level;
	float hp;                           // Hz
	float pf[3], pq[3], pg[3];          // the body
	float cut[2];                       // Hz, how open each end is
	float edge;                         // steel in a small slot: what is added above 1.2 kHz at a normal push
};

static const Register ACC_REG[] = {
	{"Bassoon",    {1.f, 0.f, 0.f, 0.f, 0.f}},
	{"Bandoneon",  {1.f, 1.f, 0.f, 0.f, 0.f}},
	{"Organ",      {1.f, 0.f, 0.f, 0.f, 1.f}},
	{"Harmonium",  {1.f, 1.f, 0.f, 0.f, 1.f}},
	{"Accordion",  {1.f, 1.f, 1.f, 0.f, 0.f}},
	{"Master",     {1.f, 1.f, 1.f, 0.f, 1.f}},
	{"Musette",    {0.f, 1.f, 1.f, 1.f, 0.f}},
	{"Violin",     {0.f, 1.f, 1.f, 0.f, 0.f}},
	{"Clarinet",   {0.f, 1.f, 0.f, 0.f, 0.f}},
	{"Oboe",       {0.f, 1.f, 0.f, 0.f, 1.f}},
	{"Piccolo",    {0.f, 0.f, 0.f, 0.f, 1.f}}};
static const Register BAN_REG[] = {
	{"Single reeds",        {0.f, 1.f, 0.f, 0.f, 0.f}},
	{"Tremolo",             {0.f, 1.f, 1.f, 0.f, 0.f}},
	{"Octaves",             {0.f, 1.f, 0.f, 0.f, 1.f}},
	{"Octaves and tremolo", {0.f, 1.f, 1.f, 0.f, 1.f}}};
static const Register CON_REG[] = {
	{"Tremolo",      {0.f, 1.f, 1.f, 0.f, 0.f}},
	{"Single reeds", {0.f, 1.f, 0.f, 0.f, 0.f}},
	{"Octaves",      {0.f, 1.f, 0.f, 0.f, 1.f}}};

static const Spec SPEC[KINDS] = {
	// F3 to A6 on a piano keyboard, and free-bass buttons from C2 to B4
	{"Accordion", {0, 17}, {35, 57}, false, ACC_REG, 11, {0.f, 1.f, 0.f, 0.f, 0.8f},
	 1.3f, 0.030f, 0.070f, 1.5f, 0.56f, 55.f, {420.f, 1300.f, 3100.f}, {1.0f, 1.3f, 1.5f}, {3.f, 3.f, 3.f}, {4200.f, 11000.f}, 1.8f},
	// C2 to B4 and A3 to A6. The left box is the muffled one.
	{"Bandoneon", {0, 21}, {35, 57}, false, BAN_REG, 4, {0.f, 0.f, 0.f, 0.f, 0.f},
	 1.2f, 0.018f, 0.055f, 2.2f, 0.45f, 70.f, {560.f, 1500.f, 2700.f}, {1.6f, 2.0f, 1.8f}, {3.f, 6.f, 4.f}, {2600.f, 13000.f}, 2.4f},
	// the 48-button English treble, G3 to C7, its scale shared between the hands
	{"Concertina", {19, 19}, {60, 60}, true, CON_REG, 3, {0.f, 0.f, 0.f, 0.f, 0.f},
	 0.55f, 0.014f, 0.045f, 1.9f, 0.55f, 170.f, {850.f, 2100.f, 4200.f}, {1.3f, 1.6f, 1.6f}, {4.f, 5.f, 3.f}, {15000.f, 15000.f}, 2.2f}};

// Which hand has a note on the English concertina: the scale of C goes from hand
// to hand, and each sharp or flat lies beside its natural.
inline int englishSide(int k) {
	static const int WH[12] = {0, 0, 1, 2, 2, 3, 3, 4, 4, 5, 6, 6};       // E flat with E, B flat with B
	int w = 7 * (k / 12) + WH[k % 12];
	return (w - 11) & 1 ? RIGHT : LEFT;           // the lowest G is under the left hand
}
struct Place { int side, key; };
inline bool has(const Spec& s, int side, int k) { return k >= s.lo[side] && k <= s.hi[side] && (!s.shared || englishSide(k) == side); }
// Where a pitch, in semitones above C4, is played. A note the asked hand does not
// have goes to the other one, and one that neither has moves by octaves.
inline Place place(int kind, int side, float semis) {
	const Spec& s = SPEC[kind];
	int k = (int)std::lround(clampf(semis, -600.f, 600.f)) + 24;
	while (k < std::min(s.lo[0], s.lo[1])) k += 12;
	while (k > std::max(s.hi[0], s.hi[1])) k -= 12;
	if (!has(s, side, k)) side ^= 1;
	return {side, k};
}

// Turns the phase and leaves the level. The reeds of a key start together, so their
// pulses fall together and stand far above the level of the note; two of these, at
// 257 and 1209 Hz, take 2.3 dB off the peaks. The pair was found by a search over
// every instrument, several registers and one to four notes.
struct Spread {
	float a1 = 0.f, a2 = 0.f, z1 = 0.f, z2 = 0.f;
	void set(float f, float q, float sr) {
		float w = 2.f * (float)M_PI * f / sr, al = std::sin(w) / (2.f * q);
		a1 = -2.f * std::cos(w) / (1.f + al); a2 = (1.f - al) / (1.f + al);
	}
	float run(float x) {
		float y = a2 * x + z1;
		z1 = a1 * x - a1 * y + z2; z2 = x - a2 * y;
		return y;
	}
};

struct Controls {
	int kind = ACCORDION;
	int reg = 6;
	float pressure = 0.5f;              // how hard the arms work, 0 .. 1
	float accent = 0.3f;                // how much harder at the start of a note, 0 .. 1
	int sign = 0;                       // 1 draws, -1 presses, 0 leaves the direction to the player
	float shake = 0.f;                  // turns a second, 0 for only when they are needed
	float beats = 3.f;                  // Hz between the tremolo ranks at A4
	float bend = 0.f;                   // 0 .. 1
	float tone = 0.6f;                  // 0 .. 1
	float gain[2] = {1.f, 1.f};         // the two hands
	float air = 0.3f;                   // 0 .. 1
	float release = 0.3f;              // seconds to fall 40 dB
	bool key[2][NK] = {};
	bool held = false;                  // a hand on the drawing moves the bellows
	float to = 0.5f;                    // and this is where to, 0 closed .. 1 open
};

struct Engine {
	float sr = 48000.f;
	Reed reed[2][NK][NR];
	float vary[2][NK][NR][2], loud[2][NK][NR][2];        // each direction's own tongue
	Controls C;
	const Tables* T = nullptr;

	bool down[2][NK] = {};
	float valve[2][NK] = {}, level[2][NK] = {};
	// What blows each key. One that is down has the bellows' own pressure; one that has
	// been let go keeps a steady pressure of its own while it fades, so the notes after
	// it, and the turns, do not move it.
	float blown[2][NK] = {}, through[2][NK] = {}, struck[2][NK] = {};
	float rank[2][NR] = {};
	int kind = ACCORDION;
	float fade = 1.f;                   // a change of instrument goes through silence

	float open = 0.45f;                 // the bellows, 0 closed .. 1 open
	int dir = 1;                        // 1 being drawn, -1 being pressed
	float turning = 0.f;                // through a turn the air needed, 1 at its start .. 0
	bool flipped = true;
	bool swap = false;                  // the reeds are being quietened, to change tongues
	float quiet = 0.f, gap = 1.f;       // how far that has got, and the level it leaves
	float since = 0.f, idle = 9.f;      // seconds since a turn, and since a key was down
	float fresh = 9.f;                  // seconds since a note started
	bool wantTurn = false;
	int past = 0;                       // the direction asked for when the bellows ran out in it
	int turns = 0;                      // counted, for the module's output
	float p = 0.f;                      // kPa at the reeds
	float kick = 0.f, vel = 1.f, speed = 0.f;
	float bend = 0.f, beats = 3.f, norm = 0.5f, side[2] = {1.f, 1.f};
	float tickEnv = 0.f, tickLp = 0.f, clack = 0.f;

	Peak pk[2][3];
	Spread sp[2][2];
	float cs[2][2] = {}, csG[2] = {1.f, 1.f}, hpG = 0.01f;
	float sh[2] = {}, shG = 0.1f, shA = 0.f;
	float hp[2] = {}, lp1[2] = {}, lp2[2] = {}, lpF = -1.f, lpG = 0.f;
	float nz1 = 0.f, nz2 = 0.f, nz3 = 0.f, nGain = 0.f;
	uint32_t rng = 0x5BD1E995u;
	float outBuf[2][BLOCK] = {};
	int pos = BLOCK;

	Engine() {
		T = &tables();
		for (int s = 0; s < 2; s++) for (int k = 0; k < NK; k++) for (int r = 0; r < NR; r++) {
			Reed& q = reed[s][k][r];
			uint32_t h = s * 7919 + k * 131 + r * 17 + 5;
			q.thr = P_ON * (1.f + 0.2f * hash11(h * 3 + 1));
			q.ph = 0.5f + 0.5f * hash11(h * 11 + 4);
			for (int d = 0; d < 2; d++) {
				vary[s][k][r][d] = hash11(h * 5 + 2 + d * 977);
				loud[s][k][r][d] = std::pow(10.f, 0.05f * 0.8f * hash11(h * 7 + 3 + d * 991));
			}
			// each hand's end is on its own side, its low notes a little nearer the middle
			float x = (s ? 1.f : -1.f) * (0.42f + 0.16f * k / NK) + 0.05f * hash11(h * 13);
			float th = (x + 1.f) * 0.25f * (float)M_PI;
			q.panL = std::cos(th); q.panR = std::sin(th);
		}
		tongues();
		setSampleRate(48000.f);
	}
	void tongue(int s, int k, int r) { int d = dir > 0; reed[s][k][r].vary = vary[s][k][r][d]; reed[s][k][r].gain = loud[s][k][r][d]; }
	// Every reed changes to the tongue for this direction. One that is still ringing
	// keeps its own until it is played again, unless its key is down and the air has
	// stopped it.
	void tongues(bool stopped = true) {
		for (int s = 0; s < 2; s++) for (int k = 0; k < NK; k++) for (int r = 0; r < NR; r++) {
			Reed& q = reed[s][k][r];
			if (!(stopped && down[s][k]) && q.amp > 1e-4f) continue;
			tongue(s, k, r);
			q.E = 0.f; q.live = false;
		}
	}
	void turnUnheard() { dir = -dir; tongues(false); turns++; turning = 0.f; flipped = true; swap = false; since = 0.f; }
	void setSampleRate(float s) {
		sr = s;
		body();
		for (int a = 0; a < 2; a++) for (int k = 0; k < NK; k++) for (int r = 0; r < NR; r++) reed[a][k][r].f = 0.f;
	}
	void body() {
		const Spec& S = SPEC[kind];
		for (int c = 0; c < 2; c++) {
			for (int i = 0; i < 3; i++) pk[c][i].set(S.pf[i] * (c ? 1.04f : 0.97f), S.pq[i], S.pg[i], sr);
			sp[c][0].set(257.f, 1.40f, sr); sp[c][1].set(1209.f, 1.31f, sr);
			csG[c] = onePole(S.cut[c]);
		}
		hpG = onePole(S.hp); shG = onePole(1200.f);
		lpF = -1.f;
		for (int a = 0; a < 2; a++) for (int k = 0; k < NK; k++) for (int r = 0; r < NR; r++) reed[a][k][r].quick = S.quick;
	}
	float onePole(float f) const { return 1.f - std::exp(-2.f * (float)M_PI * std::min(f, 0.4f * sr) / sr); }
	void reset() {
		for (int s = 0; s < 2; s++) for (int k = 0; k < NK; k++) { valve[s][k] = 0.f; through[s][k] = 1.f; for (int r = 0; r < NR; r++) { Reed& q = reed[s][k][r]; q.E = q.amp = q.ping = 0.f; q.live = false; } }
		open = 0.45f; dir = 1; turning = kick = p = speed = 0.f; idle = 9.f; flipped = true; wantTurn = false;
		swap = false; quiet = 0.f; gap = 1.f;
		tongues();
	}
	// a note that starts, with how hard: the bellows are shared, so every note
	// that is sounding hears it
	void strike(float v) { vel = clampf(v, 0.f, 1.f); kick = 1.f; }
	void turnNow() { wantTurn = true; }

	static constexpr float FALL = 0.010f;         // seconds the reeds need to stop before their tongues change

	// kPa for a setting of PRESSURE: the first twentieth gets to where reeds start
	static float kPa(float x) { x = clampf(x, 0.f, 1.f); return x < 0.05f ? 4.f * x : 0.2f + 1.2632f * (x - 0.05f); }
	// One push of air starts all of a key's reeds, so they start together and the
	// tremolo opens at its loudest, not wherever it had got to.
	void starts(int s, int k, int r) { reed[s][k][r].ph = 0.5f + 0.03f * hash11((s * NK + k) * 11 + r); }
	bool level0(int s, int k) const { for (int r = 0; r < NR; r++) if (reed[s][k][r].amp > 1e-4f) return false; return true; }
	float noteHz(int k) const { return 65.40639f * std::exp2(k / 12.f); }
	// Hz between two tremolo reeds: twice as fast every octave and a half
	float beatHz(float f) const { return beats * std::pow(f / 440.f, 2.f / 3.f); }

	void arms(float dt, float flow, bool any) {
		const Spec& S = SPEC[kind];
		since += dt; fresh += dt;
		bool began = fresh < 1.5f * dt;               // a note starts in this block
		// The sound of a turn that is heard falls to nothing before the tongues change.
		// The pressure alone does not get there: it follows the arms a little late.
		if (swap && (began || !any)) { swap = false; tongues(false); }
		quiet = clampf(quiet + (swap ? dt : -dt) / FALL, 0.f, 1.f);
		gap = 1.f - quiet * quiet * (3.f - 2.f * quiet);
		bool again = swap && quiet >= 1.f;            // silent: the other tongues start, as a new note does
		if (again) {
			swap = false; tongues();
			for (int s = 0; s < 2; s++) for (int k = 0; k < NK; k++) if (down[s][k]) for (int r = 0; r < NR; r++) starts(s, k, r);
		}
		if (began && idle > 0.5f) since = 0.f;        // SHAKE counts from the first note
		idle = any ? 0.f : idle + dt;
		if (C.held) {                                  // moved by hand: the pressure comes from the speed
			float was = open;
			open += clampf(C.to - open, -2.5f * dt, 2.5f * dt);
			float v = (open - was) / dt;
			speed += (v - speed) * std::min(1.f, dt / 0.04f);
			int d = speed > 0.02f ? 1 : speed < -0.02f ? -1 : dir;
			if (d != dir) { dir = d; swap = true; turns++; since = 0.f; }
			turning = 0.f; flipped = true; wantTurn = false;
			float t = clampf(1.3f * std::sqrt(std::fabs(speed)), 0.f, 1.5f);
			p += (t - p) * (1.f - std::exp(-dt / S.arm));
			return;
		}
		speed = 0.f;
		// ── when to turn ──
		bool end = dir > 0 ? open > 0.985f : open < 0.015f;
		bool soon = dir > 0 ? open > 0.72f : open < 0.28f;
		// Asked to go on in a direction that has run out, they turn and carry on until
		// the other is asked for, so a held voltage gives a held note.
		if (C.sign != past) past = 0;
		if (end && C.sign == dir) past = dir;
		bool wrong = C.sign != 0 && C.sign != dir && !past;
		bool shake = C.shake > 0.f && any && since * C.shake > 1.f;
		// a turn that is nearly due happens as the note starts, and not just after it
		bool near = began && ((soon && C.sign == 0) || (C.shake > 0.f && since * C.shake > 0.6f));
		if (turning > 0.f && (began || !any)) {        // caught by the end or the start of a note
			if (!flipped) turnUnheard();
			turning = 0.f; wantTurn = false;
		} else if (turning <= 0.f && !swap) {
			bool want = end || wrong || wantTurn || shake || near || (soon && !any && C.sign == 0);
			if (want && (!any || fresh < 0.02f || p < 0.5f * P_ON)) turnUnheard();
			else if (wrong || wantTurn || shake) { dir = -dir; turns++; swap = true; since = 0.f; }
			else if (want) { turning = 1.f; flipped = false; since = 0.f; }
			wantTurn = false;
		}
		float hold = 1.f;
		if (turning > 0.f) {
			turning -= dt / S.turn;
			if (!flipped && turning < 0.5f) { flipped = true; dir = -dir; turns++; tongues(false); }
			if (turning < 0.f) turning = 0.f;
			hold = 0.8f + 0.2f * std::cos(2.f * (float)M_PI * turning);
		}
		// ── how hard ──
		kick *= std::exp(-dt / 0.085f);
		float t = kPa(C.pressure * (0.35f + 0.65f * vel));
		t *= hold * (1.f + 1.1f * C.accent * vel * kick);
		p += (std::min(t, P_MAX) - p) * (1.f - std::exp(-dt / (turning > 0.f ? 0.4f * S.arm : S.arm)));
		if (again) p = std::max(p, 0.8f * std::min(t, P_MAX));       // the arms were already pushing the other way
		// ── how far ──
		open += dir * flow / S.volume * dt * 0.5f;
		// with nothing sounding the air button lets them back toward the middle
		if (idle > 0.8f && C.sign == 0) open += clampf(0.42f - open, -0.12f * dt, 0.12f * dt);
		open = clampf(open, 0.f, 1.f);
	}

	void render() {
		const float dt = BLOCK / sr, invB = 1.f / BLOCK;
		// another instrument: out, change, and in again
		float fadeWas = fade;
		if (C.kind != kind) {
			fade -= dt / 0.012f;
			if (fade <= 0.f) { fade = 0.f; kind = C.kind; body(); reset(); }
		} else fade = std::min(1.f, fade + dt / 0.02f);
		const Spec& S = SPEC[kind];

		// ── keys ──
		int pressed[2 * NK], npressed = 0;
		float kv = 1.f - std::exp(-dt / 0.004f), ks = 1.f - std::exp(-dt / 0.012f);
		float kr = 1.f - std::exp(-dt * 4.6f / std::max(0.01f, C.release));
		bool any = false, begun = false;
		float n = 0.f, sum[2] = {};
		const Register& R = S.reg[std::max(0, std::min(C.reg, S.nreg - 1))];
		for (int s = 0; s < 2; s++) for (int r = 0; r < NR; r++) {
			bool own = s == LEFT && S.left[MID] > 0.f;
			float to = own ? S.left[r] : R.g[r];
			rank[s][r] += (to - rank[s][r]) * ks;
			if (std::fabs(to - rank[s][r]) < 1e-3f) rank[s][r] = to;
			sum[s] += rank[s][r];
		}
		for (int s = 0; s < 2; s++) for (int k = 0; k < NK; k++) {
			bool dn = C.key[s][k] && has(S, s, k);
			if (dn != down[s][k]) {
				down[s][k] = dn; clack = std::max(clack, dn ? 1.f : 0.4f);
				if (dn) { begun = true; pressed[npressed++] = s * NK + k; }
				else struck[s][k] = vel;
			}
			float to = dn ? 1.f : 0.f;
			any = any || dn;
			valve[s][k] += (to - valve[s][k]) * (dn ? kv : kr);
			if (std::fabs(to - valve[s][k]) < 1e-4f) valve[s][k] = to;
			n += valve[s][k] * sum[s];
			level[s][k] = 0.f;
		}
		if (clack > 0.f) { tickEnv = clack; clack = 0.f; }
		if (begun) fresh = 0.f;
		arms(dt, flowNow, any);
		for (int i = 0; i < npressed; i++) for (int r = 0; r < NR; r++)
			if (reed[pressed[i] / NK][pressed[i] % NK][r].amp <= 1e-4f) {
				tongue(pressed[i] / NK, pressed[i] % NK, r);
				starts(pressed[i] / NK, pressed[i] % NK, r);
			}
		// ── what blows each key ──
		float soften = 1.f - std::exp(-dt / 0.03f);
		for (int s = 0; s < 2; s++) for (int k = 0; k < NK; k++) {
			float &b = blown[s][k], &t = through[s][k];
			if (down[s][k]) {
				// from silence it has the pressure at once; ringing, it gets there in a few ms
				if (valve[s][k] <= kv * 1.01f && level0(s, k)) { b = p; t = gap; }
				b += clampf(p - b, -400.f * dt, 400.f * dt);
				t += clampf(gap - t, -dt / 0.003f, dt / 0.003f);
			} else if (valve[s][k] > 0.f) {
				float own = C.held ? p : kPa(C.pressure * (0.35f + 0.65f * struck[s][k]));
				b += (own - b) * soften; t += (1.f - t) * soften;
			}
		}
		float normWas = norm;
		norm += (0.70f / std::sqrt(1.f + n / 3.f) - norm) * (1.f - std::exp(-dt / 0.05f));
		bend += (clampf(C.bend, 0.f, 1.f) - bend) * (1.f - std::exp(-dt / 0.02f));
		beats += (C.beats - beats) * ks;
		for (int s = 0; s < 2; s++) side[s] += (C.gain[s] - side[s]) * ks;

		// ── the reeds ──
		float bus[2][2][BLOCK] = {};
		float flow = 0.f;
		for (int s = 0; s < 2; s++) for (int k = 0; k < NK; k++) for (int r = 0; r < NR; r++) {
			Reed& q = reed[s][k][r];
			float vo = valve[s][k] * rank[s][r];
			if (q.silent(vo)) continue;
			float at = blown[s][k];
			float f0 = noteHz(k) * (r == LOW ? 0.5f : r == HIGH ? 2.f : 1.f);
			// Bending: the key is let half up and the bellows pushed. Pitch and level fall,
			// less in the fifth octave and not at all from C6 up.
			float b = bend * clampf((1046.5f - f0) / 523.25f, 0.f, 1.f);
			float pe = vo > 0.f ? at * (0.5f + 0.5f * std::min(1.f, vo)) : 0.f;
			float cents = pressureCents(pe) + 1.6f * q.vary - 25.f * b;
			float df = r == SHARP ? beatHz(f0) : r == FLAT ? -beatHz(f0) : r == HIGH || r == LOW ? 0.12f * beatHz(f0) : 0.f;
			if (df != 0.f) cents += 1731.f * std::log1p(df / f0);
			float lev = q.run(*T, sr, f0, pe, vo, S.level * side[s] * through[s][k] * (1.f - 0.45f * b), cents, bus[s][0], bus[s][1]);
			flow += Reed::use(f0, vo, at, lev);
			level[s][k] = std::max(level[s][k], lev * std::min(1.f, pe / 0.6f) * std::min(1.f, vo));
		}
		flowNow = flow;

		// ── the box ──
		float fc = 1100.f * std::pow(16.f, clampf(C.tone, 0.f, 1.f)) * std::sqrt(0.35f + 0.8f * p) * (1.f - 0.4f * bend);
		if (fc != lpF) { lpF = fc; lpG = onePole(fc); }
		float shT = S.edge * (0.35f + 0.85f * p), shD = (shT - shA) * invB;
		float nT = C.air * (0.05f * std::min(4.f, flow) * p + 0.10f * std::fabs(speed));
		float dn = (nT - nGain) * invB, tk = std::exp(-1.f / (0.004f * sr)), tu = 1.f - std::exp(-1.f / (0.0012f * sr));
		for (int i = 0; i < BLOCK; i++) {
			rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
			float w = (float)(rng >> 8) * (1.f / 8388608.f) - 1.f;
			nGain += dn; shA += shD;
			nz1 += 0.3f * (w - nz1); nz2 += 0.04f * (nz1 - nz2);
			tickEnv *= tk; tickLp += tu * (tickEnv - tickLp);
			nz3 += 0.12f * (nz1 - nz3);               // a felted key: dull, and not all at once
			float nn = (nz1 - nz2) * nGain * 2.5f + (nz3 - nz2) * 0.35f * C.air * tickLp;
			float g = normWas + (norm - normWas) * (i + 1) * invB;
			for (int c = 0; c < 2; c++) {
				float x = 0.f;
				for (int s = 0; s < 2; s++) { cs[s][c] += csG[s] * (bus[s][c][i] - cs[s][c]); x += cs[s][c]; }
				x = x * g + nn;
				hp[c] += hpG * (x - hp[c]); x -= hp[c];
				sh[c] += shG * (x - sh[c]); x += shA * (x - sh[c]);
				x = pk[c][2].run(pk[c][1].run(pk[c][0].run(x)));
				x = sp[c][1].run(sp[c][0].run(x));
				lp1[c] += lpG * (x - lp1[c]); lp2[c] += lpG * (lp1[c] - lp2[c]);
				outBuf[c][i] = lp2[c] * (fadeWas + (fade - fadeWas) * (i + 1) * invB);
			}
		}
		for (int c = 0; c < 2; c++) { hp[c] += 1e-20f; sh[c] += 1e-20f; lp1[c] += 1e-20f; for (int s = 0; s < 2; s++) cs[s][c] += 1e-20f; }
	}
	float flowNow = 0.f;                // litres a second, last block

	void next(float& l, float& r) {
		if (pos >= BLOCK) { render(); pos = 0; }
		l = outBuf[0][pos]; r = outBuf[1][pos]; pos++;
	}
};

} // namespace squeezebox
