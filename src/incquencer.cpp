#include "plugin.hpp"
#include "panel-style.hpp"
#include "preview.hpp"
#include "pulse-width.hpp"
#include "root-cv.hpp"
#include "scale-bus.hpp"
#include "incquencer-messages.hpp"
#include "midi-file.hpp"
#include <osdialog.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// Incquencer: one numbered set of short sequences, and up to eight players who
// each work through it at their own pace, after the way Terry Riley's "In C"
// is performed. Player 1 is the lead. docs/incquencer-design.md has the
// reasoning; the rules in short:
//
//   A player repeats the sequence it is on and decides whether to move to the
//   next one only at the end of a pass through it.
//   STAY is how long a player stays on a sequence, VARY how much that differs
//   from one stay to the next, SPREAD the greatest distance between the player
//   at the front and the player at the back.
//   Each player can also be tied to a lower-numbered one (BEHIND, AHEAD,
//   FOLLOW, TOGETHER, APART, CANON). Lower numbers only, so there is never a
//   circle of players waiting for each other, and going through the players in
//   order is enough to settle who moves.
//
// Every random choice is a hash of (seed, player, pass), so a run can be
// repeated exactly from its seed.
// ─────────────────────────────────────────────────────────────────────────────

static const int IQ_P = 8;             // players
static const int IQ_MAXSEQ = 64;       // sequences in the set
static const int IQ_MAXBARS = 8;
static const int IQ_MAXSTEP = IQ_MAXBARS * 20;   // 8 bars of 5/4 in sixteenths
static const int IQ_RING = 256;        // half steps of history, for CANON
static const int IQ_MAXBY = 16;

enum IqRel { IQ_FREE, IQ_BEHIND, IQ_AHEAD, IQ_FOLLOW, IQ_TOGETHER, IQ_APART, IQ_CANON, IQ_NREL };
static const char* const IQ_REL_NAME[IQ_NREL] = {"FREE", "BEHIND", "AHEAD", "FOLLOW", "TOGETHER", "APART", "CANON"};
static const char* const IQ_REL_LONG[IQ_NREL] = {
	"Free: moves on in its own time",
	"Behind: stays at least BY sequences behind",
	"Ahead: moves on until it is BY sequences ahead, then in its own time",
	"Follow: moves on BY passes after the other player does",
	"Together: always on the other player's sequence",
	"Apart: keeps at least BY sequences away",
	"Canon: plays what the other player played BY beats ago"};

static const int IQ_NPACE = 9;
static const float IQ_PACE[IQ_NPACE] = {0.25f, 1.f / 3.f, 0.5f, 2.f / 3.f, 1.f, 1.5f, 2.f, 3.f, 4.f};
static const char* const IQ_PACE_NAME[IQ_NPACE] = {"x1/4", "x1/3", "x1/2", "x2/3", "x1", "x1.5", "x2", "x3", "x4"};
static const int IQ_NSPEED = 4;
static const int IQ_SPEED_DIV[IQ_NSPEED] = {8, 4, 2, 1};   // half steps of the clock to a step of the sequence
static const char* const IQ_SPEED_NAME[IQ_NSPEED] = {"/4", "/2", "x1", "x2"};

struct IqMeter { const char* name; int steps; int beat; };
static const int IQ_NMETER = 6;
static const IqMeter IQ_METER[IQ_NMETER] = {
	{"2/4", 8, 4}, {"3/4", 12, 4}, {"4/4", 16, 4}, {"5/4", 20, 4}, {"6/8", 12, 6}, {"7/8", 14, 2}};

enum IqEnd { IQ_END_TOGETHER, IQ_END_ROUND, IQ_END_STAY, IQ_END_STOP, IQ_NEND };
static const char* const IQ_NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

static inline uint32_t iqMix(uint32_t h) {
	h ^= h >> 16; h *= 0x7feb352du;
	h ^= h >> 15; h *= 0x846ca68bu;
	h ^= h >> 16;
	return h;
}
static inline float iqDraw(uint32_t seed, int player, uint32_t count, int kind) {
	uint32_t h = iqMix(seed ^ 0x9E3779B9u);
	h = iqMix(h ^ ((uint32_t)player * 0x85EBCA6Bu + (uint32_t)kind * 0xC2B2AE35u));
	h = iqMix(h ^ count * 0x27D4EB2Fu);
	return (float)(h >> 8) / 16777216.f;
}
// a small generator for writing sequences, so the same seed writes the same set
struct IqRng {
	uint32_t s;
	explicit IqRng(uint32_t seed) : s(iqMix(seed) | 1u) {}
	uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
	float uni() { return (float)(next() >> 8) / 16777216.f; }
	int below(int n) { return n <= 1 ? 0 : std::min(n - 1, (int)(uni() * n)); }
};

// ── a sequence ──────────────────────────────────────────────────────────────
struct IqStep {
	float pitch = 0.f;      // semitones from the root, before the scale
	uint8_t len = 0;        // steps the note lasts, 0 = no note starts here
	uint8_t vel = 80;       // percent
};
struct IqSeq {
	int len = 16;           // steps
	IqStep st[IQ_MAXSTEP];

	bool empty() const {
		for (int i = 0; i < len; i++) if (st[i].len) return false;
		return true;
	}
	void clear() { for (int i = 0; i < IQ_MAXSTEP; i++) st[i] = IqStep(); }
	// the step the note sounding at `s` starts on, or -1
	int noteAt(int s) const {
		for (int i = s; i >= 0; i--)
			if (st[i].len) return i + st[i].len > s ? i : -1;
		return -1;
	}
	// One note at a time: a note put down cuts short the one it lands in and
	// replaces the ones it covers.
	void put(int s, float pitch, int n, int vel) {
		if (s < 0 || s >= len) return;
		n = clamp(n, 1, len - s);
		int under = noteAt(s);
		if (under >= 0 && under < s) st[under].len = (uint8_t)(s - under);
		for (int i = s; i < s + n; i++) st[i].len = 0;
		st[s].pitch = pitch; st[s].len = (uint8_t)n; st[s].vel = (uint8_t)clamp(vel, 1, 100);
	}
	void setLen(int n) { len = clamp(n, 1, IQ_MAXSTEP); }
};

struct IqPlayer {
	int rel = IQ_FREE;
	int to = 0;             // a lower-numbered player
	int by = 1;
	int pace = 4;
	int oct = 0;
	int speed = 2;
	bool mute = false;
};

// A compact way to write a sequence down: "pitch/steps", "-/steps" for a rest.
static void iqParse(IqSeq& q, int steps, const char* t) {
	q.clear(); q.len = steps;
	int at = 0;
	while (*t && at < steps) {
		while (*t == ' ') t++;
		if (!*t) break;
		bool rest = *t == '-' && t[1] == '/';
		float p = rest ? 0.f : (float)strtol(t, nullptr, 10);
		while (*t && *t != '/') t++;
		int n = *t ? (int)strtol(t + 1, nullptr, 10) : 1;
		while (*t && *t != ' ') t++;
		if (!rest) q.put(at, p, n, at % 4 ? 72 : 88);
		at += n;
	}
}
// What a new module holds, so it plays as soon as it is clocked: sixteen
// sequences of our own, moving from C through G to F, written so that any few
// neighbours sound together. (The 53 of "In C" are Riley's, and not shipped.)
struct IqStarter { int bars; const char* notes; };
static const IqStarter IQ_STARTER[] = {
	{1, "7/2 0/2 7/2 -/2 7/2 0/2 7/2 -/2"},
	{1, "7/2 0/2 9/2 -/2 7/2 0/2 9/2 -/2"},
	{1, "7/2 0/2 9/2 12/2 -/2 9/2 7/2 -/2"},
	{2, "12/12 9/4 7/16"},
	{1, "4/1 7/1 9/2 4/1 7/1 9/2 4/1 7/1 9/2 -/4"},
	{1, "4/1 7/1 11/2 4/1 7/1 11/2 12/2 11/2 7/4"},
	{2, "11/2 12/2 14/4 -/4 14/2 12/2 11/2 7/2 -/12"},
	{4, "14/24 11/8 7/32"},
	{1, "2/2 7/2 2/2 7/2 2/2 7/2 2/2 7/2"},
	{1, "2/1 6/1 7/2 -/2 7/2 2/1 6/1 7/2 -/2 7/2"},
	{3, "6/6 7/6 9/12 14/8 11/16"},
	{1, "14/1 12/1 11/1 7/1 14/1 12/1 11/1 7/1 14/1 12/1 11/1 7/1 -/4"},
	{2, "10/8 9/4 7/4 5/16"},
	{1, "5/2 10/2 12/2 10/2 5/2 10/2 12/2 10/2"},
	{1, "5/1 7/1 10/2 -/4 5/1 7/1 10/2 -/4"},
	{2, "7/4 0/4 7/4 0/4 7/16"},
};
static const int IQ_NSTARTER = (int)(sizeof(IQ_STARTER) / sizeof(IQ_STARTER[0]));

// The scale with every degree inside one period and in order (the harmonic
// series climbs past its own), so a row of the piano roll is always one step up.
static sfs::BusScale iqFold(sfs::BusScale s) {
	if (s.size <= 0 || s.period < 0.5f) { sfs::busScaleFromIndex(0, s); return s; }
	if (s.intervals[s.size - 1] < s.period) return s;
	for (int k = 0; k < s.size; k++) s.intervals[k] = std::fmod(s.intervals[k], s.period);
	std::sort(s.intervals, s.intervals + s.size);
	int w = 0;
	for (int k = 0; k < s.size; k++)
		if (w == 0 || s.intervals[k] - s.intervals[w - 1] > 0.01f) s.intervals[w++] = s.intervals[k];
	s.size = w;
	return s;
}
// which degree a pitch is nearest to, counting on past the period either way
static int iqDegree(float semis, const sfs::BusScale& s) {
	float v = sfs::busSnap(semis, s);
	int rep = (int)std::floor((v + 0.01f) / s.period);
	float in = v - rep * s.period;
	int best = 0;
	for (int k = 1; k < s.size; k++)
		if (std::fabs(s.intervals[k] - in) < std::fabs(s.intervals[best] - in)) best = k;
	return rep * s.size + best;
}

// ── the module ──────────────────────────────────────────────────────────────
struct Incquencer : Module {
	enum ParamId {
		RUN_PARAM, RESET_PARAM, NEXT_PARAM, GATHER_PARAM,
		PLAYERS_PARAM, STAY_PARAM, VARY_PARAM, SPREAD_PARAM, REST_PARAM,
		ROOT_PARAM, SCALE_PARAM, PARAMS_LEN
	};
	enum InputId {
		CLOCK_INPUT, RUN_INPUT, RESET_INPUT, NEXT_INPUT, GATHER_INPUT,
		PLAYERS_INPUT, STAY_INPUT, VARY_INPUT, SPREAD_INPUT, REST_INPUT,
		ROOT_INPUT, SCALE_INPUT, MUTE_INPUT, INPUTS_LEN
	};
	enum OutputId { VOCT_OUTPUT, GATE_OUTPUT, VEL_OUTPUT, POS_OUTPUT, MOVE_OUTPUT, EOC_OUTPUT, OUTPUTS_LEN };
	enum LightId { RUN_LIGHT, GATHER_LIGHT, LIGHTS_LEN };

	// what the user wrote
	IqSeq seq[IQ_MAXSEQ];
	int nSeq = IQ_NSTARTER;
	IqPlayer pl[IQ_P];
	int meter = 2;
	int endMode = IQ_END_TOGETHER;
	int entry = 0;                 // how players come in: IQ_ENTRY
	bool leadNoPass = true;        // the lead's privileges
	bool leadFreeSpread = false;
	bool leadNoRest = true;
	bool leadOnNext = false;
	int gateLen = 7;               // 75% of the note
	bool sameChoices = false;      // a reset repeats the run instead of drawing a new one
	bool resetOnRun = false;
	int rootCvMode = sfs::ROOT_CV_VOCT;
	uint32_t seed = 1;

	// the screen
	int tab = 0, sel = 0, lenUnit = 0, rowBase = 0;
	bool centre = true;           // nobody has scrolled yet: put the notes in the middle
	bool viewFollow = false;

	// ── where everyone is ───────────────────────────────────────────────
	struct Run {
		bool on = false;        // has come in
		bool out = false;       // has finished and left ("Each player stops")
		bool done = false;      // has finished its stay on the last sequence
		bool rest = false;      // sitting this pass out
		bool held = false;      // wanted to move on and was not allowed to
		bool next = false;      // told to move on
		int cue = -1;           // told to go to a sequence
		int64_t pos = 0;        // sequences moved through, counting laps
		int step = 0, cd = 0, div = 2;
		bool fresh = true;      // no pass played yet since coming in
		int passes = 0;         // finished on this sequence
		int lag = 0;            // FOLLOW: passes since the other player moved
		uint32_t count = 0;     // passes in all, for the draws
		float u = 0.f;          // this stay's draw, -1..1
		int entryBar = 0;
		int noteStep = -1;      // for the screen: the step that last sounded
		int64_t noteT = -1;
	};
	Run run[IQ_P];
	struct Ev { int64_t h = -1, pos = 0; int16_t step = 0; uint8_t div = 2; bool rest = false, ev = false; };
	Ev ring[IQ_P][IQ_RING];

	int64_t h = -1;                // half steps since the start, -1 = not started
	int lastN = IQ_NSTARTER;
	int64_t gatherPos = -1;
	int64_t lapDone = 0;           // laps everyone has finished, going round
	bool gathering = false, gathered = false, finished = false;
	int nPlay = 4;
	float stayBars = 8.f, vary = 0.5f, restP = 0.f;
	int spread = 3;
	int root = 0;
	sfs::BusScale sc;

	double period = 0.125, sinceEdge = 0.0;
	bool periodValid = false, oddDone = true, skipMeasure = true, wasRunning = false, silent = false;
	int64_t now = 0;
	std::atomic<int> cueReq{-1};   // sequence | player mask << 8, from the screen
	std::atomic<bool> seedReq{false};

	// what the last import did, for the screen (UI thread only)
	std::string say;
	double sayUntil = 0.0;

	dsp::SchmittTrigger clockTrig, resetTrig, resetBtn, nextBtn, nextTrig[16];
	sfs::GatePulse gate[IQ_P];
	dsp::PulseGenerator movePulse[IQ_P], eocPulse;
	float vOut[IQ_P] = {}, velOut[IQ_P] = {};

	Incquencer() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configSwitch(RUN_PARAM, 0.f, 1.f, 1.f, "Run", {"Stopped", "Running"});
		configButton(RESET_PARAM, "Reset");
		configButton(NEXT_PARAM, "Next (the lead moves on at the end of its pass)");
		configSwitch(GATHER_PARAM, 0.f, 1.f, 0.f, "Gather (everyone moves up to the player at the front)", {"Off", "On"});
		configParam(PLAYERS_PARAM, 1.f, (float)IQ_P, 4.f, "Players");
		paramQuantities[PLAYERS_PARAM]->snapEnabled = true;
		configParam(STAY_PARAM, 0.f, 6.f, 3.f, "Stay (how long a player stays on a sequence)", " bars", 2.f);
		configParam(VARY_PARAM, 0.f, 1.f, 0.5f, "Vary (how much one stay differs from the next)", "%", 0.f, 100.f);
		configParam(SPREAD_PARAM, 0.f, 8.f, 3.f, "Spread (most sequences between the front and the back)");
		paramQuantities[SPREAD_PARAM]->snapEnabled = true;
		configParam(REST_PARAM, 0.f, 1.f, 0.1f, "Rest (chance a player is silent for a pass)", "%", 0.f, 100.f);
		configSwitch(ROOT_PARAM, 0.f, 11.f, 0.f, "Root", {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"});
		std::vector<std::string> names;
		for (int i = 0; i < sfs::NUM_SCALES; i++) names.push_back(sfs::SCALES[i].longName);
		configSwitch(SCALE_PARAM, 0.f, (float)(sfs::NUM_SCALES - 1), 0.f, "Scale", names);
		configInput(CLOCK_INPUT, "Clock (one pulse per sixteenth)");
		configInput(RUN_INPUT, "Run gate (overrides the RUN button when patched)");
		configInput(RESET_INPUT, "Reset");
		configInput(NEXT_INPUT, "Next (polyphonic: channel N moves player N on at the end of its pass)");
		configInput(GATHER_INPUT, "Gather gate (on while high)");
		configInput(PLAYERS_INPUT, "Players CV (1V per player)");
		configInput(STAY_INPUT, "Stay CV (1V doubles it)");
		configInput(VARY_INPUT, "Vary CV (10% per volt)");
		configInput(SPREAD_INPUT, "Spread CV (1V per sequence)");
		configInput(REST_INPUT, "Rest CV (10% per volt)");
		configInput(ROOT_INPUT, sfs::rootCvName(rootCvMode));
		configInput(SCALE_INPUT, "Scale CV (1V per scale, or Key's scale bus)");
		configInput(MUTE_INPUT, "Mute (polyphonic: channel N mutes player N; a mono cable mutes everyone)");
		configOutput(VOCT_OUTPUT, "Pitch (channel N is player N)");
		configOutput(GATE_OUTPUT, "Gate (channel N is player N)");
		configOutput(VEL_OUTPUT, "Velocity (channel N is player N, 0-10V)");
		configOutput(POS_OUTPUT, "Position (channel N is player N; 0V on the first sequence, 10V on the last)");
		configOutput(MOVE_OUTPUT, "Move (a trigger on channel N when player N changes sequence)");
		configOutput(EOC_OUTPUT, "End of cycle (everyone has finished the last sequence)");
		sfs::busScaleFromIndex(0, sc);
		starter();
		defaultPlayers();
		seed = random::u32();
		rightExpander.producerMessage = new IncquencerMessage();
		rightExpander.consumerMessage = new IncquencerMessage();
	}
	~Incquencer() override {
		delete (IncquencerMessage*)rightExpander.producerMessage;
		delete (IncquencerMessage*)rightExpander.consumerMessage;
	}

	void defaultPlayers() { for (int p = 0; p < IQ_P; p++) pl[p] = IqPlayer(); }
	void starter() {
		for (int i = 0; i < IQ_MAXSEQ; i++) { seq[i].clear(); seq[i].len = 16; }
		for (int i = 0; i < IQ_NSTARTER; i++) iqParse(seq[i], IQ_STARTER[i].bars * 16, IQ_STARTER[i].notes);
		nSeq = IQ_NSTARTER;
	}

	void onReset() override {
		meter = 2; endMode = IQ_END_TOGETHER; entry = 0;
		leadNoPass = true; leadFreeSpread = false; leadNoRest = true; leadOnNext = false;
		gateLen = 7; sameChoices = false; resetOnRun = false;
		tab = 0; sel = 0; lenUnit = 0; rowBase = 0; centre = true; viewFollow = false;
		starter();
		defaultPlayers();
		doReset();
	}

	void doReset() {
		h = -1; oddDone = true; gatherPos = -1; gathering = gathered = finished = false; lapDone = 0;
		if (!sameChoices) seed = iqMix(seed + 0x6D2B79F5u);
		for (int p = 0; p < IQ_P; p++) {
			run[p] = Run();
			for (int i = 0; i < IQ_RING; i++) ring[p][i].h = -1;
			// a gate cut off here still goes low for 1 ms before the first note
			bool high = gate[p].isHigh();
			gate[p].reset();
			if (high) gate[p].lowFor = 0.0;
		}
	}

	int barSteps() const { return IQ_METER[meter].steps; }
	int count() const { return clamp(nSeq, 1, IQ_MAXSEQ); }
	bool round() const { return endMode == IQ_END_ROUND; }
	int seqOf(int p) const { return (int)(run[p].pos % count()); }
	static int entryGap(int entry) { static const int B[6] = {0, 1, 2, 4, 8, 0}; return B[clamp(entry, 0, 5)]; }

	// SPREAD at 0 puts everyone on the lead's sequence, whatever their own
	// relation says, except a player in canon, who has no position of its own.
	int rel(int p) const {
		if (p == 0) return IQ_FREE;
		int r = pl[p].rel;
		if (r == IQ_CANON) return r;
		if (spread == 0) return IQ_TOGETHER;
		return r;
	}
	int to(int p) const { return (spread == 0 && pl[p].rel != IQ_CANON) ? 0 : clamp(pl[p].to, 0, std::max(0, p - 1)); }

	// passes a player makes on sequence q before it is ready to move on
	int need(int p, int q) const {
		const Run& r = run[p];
		float bars = (float)(seq[q].len * r.div) / (float)(2 * barSteps());
		float want = stayBars * IQ_PACE[clamp(pl[p].pace, 0, IQ_NPACE - 1)] * std::pow(4.f, r.u * vary);
		return std::max(1, (int)std::round(want / std::max(bars, 0.01f)));
	}
	int need(int p) const { return need(p, seqOf(p)); }

	// Is player p kept from moving on by its own relation, or by the lead?
	// Someone held this way does not hold up the others through SPREAD, or a
	// player told to stay five behind would stop everybody at SPREAD 3.
	bool capped(int p) const {
		if (p == 0) return false;
		const Run& r = run[p];
		int k = rel(p), t = to(p);
		const Run& o = run[t];
		int64_t last = count() - 1;
		// once the other player is on the last sequence there is nowhere further
		// for it to go, so everyone can come up to it
		bool relax = !round() && o.pos >= last;
		if (o.on) {
			int by = clamp(pl[p].by, 0, IQ_MAXBY);
			if (k == IQ_BEHIND && !relax && r.pos + 1 > o.pos - by) return true;
			if (k == IQ_APART && !relax && o.pos > r.pos && r.pos + 1 > o.pos - by) return true;
			if ((k == IQ_FOLLOW || k == IQ_TOGETHER) && r.pos + 1 > o.pos) return true;
		}
		// AHEAD of the lead is an instruction to pass the lead, so it stands
		if (leadNoPass && run[0].on && !(k == IQ_AHEAD && t == 0) && r.pos + 1 > run[0].pos) return true;
		return false;
	}

	void range(int64_t& lo, int64_t& hi) const {
		lo = INT64_MAX; hi = INT64_MIN;
		for (int p = 0; p < nPlay; p++) {
			const Run& r = run[p];
			if (!r.on || r.out || rel(p) == IQ_CANON) continue;
			hi = std::max(hi, r.pos);
			if (rel(p) == IQ_TOGETHER || capped(p)) continue;
			lo = std::min(lo, r.pos);
		}
		if (lo == INT64_MAX) lo = hi;
	}

	void newStay(int p) {
		Run& r = run[p];
		r.passes = 0; r.lag = 0; r.held = false; r.next = false;
		r.u = 2.f * iqDraw(seed, p, r.count, 1) - 1.f;
	}
	void go(int p, int64_t pos) {
		Run& r = run[p];
		if (!round()) pos = std::min<int64_t>(pos, count() - 1);
		if (pos == r.pos) return;
		r.pos = pos;
		r.done = false;
		newStay(p);
		movePulse[p].trigger(1e-3f);
	}

	// The end of a pass: stay, or move on?
	void decide(int p) {
		Run& r = run[p];
		r.passes++;
		if (r.cue >= 0) {
			int64_t lo, hi; range(lo, hi);
			int64_t base = round() ? (hi / count()) * count() : 0;
			int q = r.cue; r.cue = -1;
			go(p, base + std::min(q, count() - 1));
			return;
		}
		if (gathering) {
			if (r.pos < gatherPos) go(p, r.pos + 1);
			return;
		}
		int k = rel(p), t = to(p);
		bool lead = p == 0;
		bool ready = r.passes >= need(p);
		if (lead && leadOnNext) ready = r.next;

		if (!round() && r.pos >= count() - 1) {
			if (ready || r.next) r.done = true;
			r.next = false;
			return;
		}
		const Run& o = run[t];
		if (k == IQ_TOGETHER && o.on) {
			if (o.pos != r.pos) go(p, o.pos);
			return;
		}
		bool want = ready || r.next;
		if (o.on && !lead) {
			int by = clamp(pl[p].by, 0, IQ_MAXBY);
			if (k == IQ_FOLLOW) {
				want = r.next;
				if (o.pos > r.pos) { if (r.lag >= by) want = true; else r.lag++; }
			}
			if (k == IQ_AHEAD && r.pos < o.pos + by) want = true;
			if (k == IQ_APART && r.pos >= o.pos && r.pos - o.pos < by) want = true;
		}
		int64_t lo, hi; range(lo, hi);
		int sp = std::max(1, spread);
		bool ownWay = lead && (leadFreeSpread || leadOnNext);
		if (!ownWay && hi - r.pos >= sp) want = true;
		r.held = false;
		if (!want) return;
		if (capped(p)) { r.held = true; r.next = false; return; }
		if (!r.next && !(lead && leadFreeSpread) && r.pos + 1 - lo > sp) { r.held = true; return; }
		go(p, r.pos + 1);
	}

	void startPass(int p) {
		Run& r = run[p];
		r.count++;
		r.rest = !(p == 0 && leadNoRest) && iqDraw(seed, p, r.count, 2) < restP;
	}

	bool muted(int p) {
		if (pl[p].mute) return true;
		return inputs[MUTE_INPUT].isConnected() && inputs[MUTE_INPUT].getPolyVoltage(p) >= 1.f;
	}

	float pitchOf(int p, float semis) const {
		return ((float)root + sfs::busSnap(semis, sc) + (float)pl[p].oct * sc.period) / 12.f;
	}

	void playStep(int p, int q, int s, int div, bool rest) {
		const IqSeq& S = seq[q];
		if (rest || s < 0 || s >= S.len) return;
		const IqStep& st = S.st[s];
		if (!st.len) return;
		run[p].noteStep = s; run[p].noteT = h;
		if (silent) return;
		vOut[p] = pitchOf(p, st.pitch);
		velOut[p] = 0.1f * st.vel;
		int n = std::min((int)st.len, S.len - s);
		sfs::firePulse(gate[p], gateLen, (float)(n * div * 0.5 * period));
	}

	int64_t front() const { int64_t lo, hi; range(lo, hi); return hi == INT64_MIN ? 0 : hi; }

	// Half a step of the clock: x2 players land on every one, the others on
	// every second, fourth or eighth.
	void halfTick() {
		h++;
		int N = count();
		if (N != lastN) {
			for (int p = 0; p < IQ_P; p++) {
				int64_t lap = run[p].pos / lastN;
				run[p].pos = lap * N + std::min<int64_t>(run[p].pos % lastN, N - 1);
				for (Ev& e : ring[p]) e.pos = (e.pos / lastN) * N + std::min<int64_t>(e.pos % lastN, N - 1);
			}
			lastN = N;
		}
		if (!round())
			for (int p = 0; p < IQ_P; p++) run[p].pos %= N;

		int cq = cueReq.exchange(-1);
		if (cq >= 0)
			for (int p = 0; p < IQ_P; p++) if ((cq >> 8) & (1 << p)) {
				run[p].cue = cq & 0xFF;
				if (run[p].out) { run[p].out = false; run[p].step = IQ_MAXSTEP; run[p].cd = 1; finished = false; }
			}

		if (gathering && gatherPos < 0) gatherPos = front();
		if (!gathering && gatherPos >= 0) {
			gatherPos = -1;
			for (int p = 0; p < IQ_P; p++) newStay(p);
		}

		// coming in, on a bar line, where the player furthest back is
		int bar2 = 2 * barSteps();
		if (h % bar2 == 0) {
			int bar = (int)(h / bar2);
			for (int p = 0; p < nPlay; p++) {
				Run& r = run[p];
				if (r.on || (finished && endMode == IQ_END_STOP)) continue;
				int gap = entryGap(entry);
				int at = p * gap;
				if (entry == 5) at = p == 0 ? 0 : (int)(iqDraw(seed, p, 0, 3) * 9.f);
				if (bar < at) continue;
				int64_t lo = INT64_MAX;
				for (int o = 0; o < nPlay; o++) if (run[o].on && !run[o].out) lo = std::min(lo, run[o].pos);
				r = Run();
				r.on = true;
				r.pos = lo == INT64_MAX ? 0 : lo;
				r.cd = 1;
				newStay(p);
			}
		}

		bool due[IQ_P] = {};
		for (int p = 0; p < nPlay; p++) {
			Run& r = run[p];
			if (!r.on || r.out || rel(p) == IQ_CANON) continue;
			if (--r.cd > 0) continue;
			bool end = r.fresh || r.step >= seq[seqOf(p)].len;
			if (end) {
				int d = IQ_SPEED_DIV[clamp(pl[p].speed, 0, IQ_NSPEED - 1)];
				// a player coming back from x2 waits for the clock's own step
				if (d > 1 && (h & 1)) { r.cd = 1; continue; }
				if (!r.fresh) decide(p);
				r.fresh = false;
				r.div = d;
				r.step = 0;
				startPass(p);
			}
			due[p] = true;
		}

		// the end of the set
		if (!round()) {
			bool all = true, any = false, arrived = true;
			for (int p = 0; p < nPlay; p++) {
				const Run& r = run[p];
				if (!r.on || r.out || rel(p) == IQ_CANON) continue;
				any = true;
				if (!r.done) all = false;
				if (r.pos < N - 1) arrived = false;
			}
			if (endMode == IQ_END_TOGETHER && any && all) {
				eocPulse.trigger(1e-3f);
				for (int p = 0; p < nPlay; p++) {
					Run& r = run[p];
					if (!r.on || rel(p) == IQ_CANON) continue;
					if (N > 1) movePulse[p].trigger(1e-3f);
					r.pos = 0; r.done = false; r.step = 0;
					r.div = IQ_SPEED_DIV[clamp(pl[p].speed, 0, IQ_NSPEED - 1)];
					newStay(p);
					startPass(p);
					due[p] = true;
				}
			}
			if (endMode == IQ_END_STAY && any && all && !finished) { finished = true; eocPulse.trigger(1e-3f); }
			if (endMode == IQ_END_STAY && any && !all) finished = false;
			if (endMode == IQ_END_STOP && any && arrived) {
				for (int p = 0; p < nPlay; p++) {
					Run& r = run[p];
					if (r.on && !r.out && r.done && due[p] && r.step == 0) { r.out = true; due[p] = false; }
				}
				bool left = false;
				for (int p = 0; p < nPlay; p++)
					if (run[p].on && !run[p].out && rel(p) != IQ_CANON) left = true;
				if (!left && !finished) { finished = true; eocPulse.trigger(1e-3f); }
			}
		}
		else {
			finished = false;
			int64_t lo = INT64_MAX;
			for (int p = 0; p < nPlay; p++)
				if (run[p].on && rel(p) != IQ_CANON) lo = std::min(lo, run[p].pos);
			if (lo != INT64_MAX && lo / N > lapDone) { lapDone = lo / N; eocPulse.trigger(1e-3f); }
			if (lo != INT64_MAX && lo / N < lapDone) lapDone = lo / N;
		}

		// the notes
		for (int p = 0; p < nPlay; p++) {
			Run& r = run[p];
			Ev& e = ring[p][h & (IQ_RING - 1)];
			e.h = h; e.ev = false;
			if (!r.on) continue;
			if (rel(p) == IQ_CANON) {
				int64_t at = h - 8 * clamp(pl[p].by, 0, IQ_MAXBY);
				const Ev& f = ring[to(p)][at & (IQ_RING - 1)];
				if (at >= 0 && f.h == at && f.ev) {
					Ev g = f; g.h = h; e = g;
					if (f.pos != r.pos) { r.pos = f.pos; movePulse[p].trigger(1e-3f); }
					r.step = f.step + 1; r.div = f.div; r.rest = f.rest;
					playStep(p, (int)(f.pos % N), f.step, f.div, f.rest);
				}
				continue;
			}
			if (!due[p]) continue;
			int q = seqOf(p);
			e.ev = true; e.pos = r.pos; e.step = (int16_t)r.step; e.div = (uint8_t)r.div; e.rest = r.rest;
			playStep(p, q, r.step, r.div, r.rest);
			r.step++;
			r.cd = r.div;
		}

		gathered = gathering;
		for (int p = 0; p < nPlay; p++)
			if (run[p].on && !run[p].out && rel(p) != IQ_CANON && run[p].pos < gatherPos) gathered = false;
	}

	void readKnobs() {
		nPlay = clamp((int)std::round(params[PLAYERS_PARAM].getValue() + inputs[PLAYERS_INPUT].getVoltage()), 1, IQ_P);
		stayBars = std::pow(2.f, clamp(params[STAY_PARAM].getValue() + inputs[STAY_INPUT].getVoltage(), 0.f, 6.f));
		vary = clamp(params[VARY_PARAM].getValue() + 0.1f * inputs[VARY_INPUT].getVoltage(), 0.f, 1.f);
		spread = clamp((int)std::round(params[SPREAD_PARAM].getValue() + inputs[SPREAD_INPUT].getVoltage()), 0, 8);
		restP = clamp(params[REST_PARAM].getValue() + 0.1f * inputs[REST_INPUT].getVoltage(), 0.f, 1.f);
		int r = (int)std::round(params[ROOT_PARAM].getValue());
		if (inputs[ROOT_INPUT].isConnected()) r += (int)std::round(sfs::rootCvSemis(inputs[ROOT_INPUT].getVoltage(), rootCvMode));
		root = ((r % 12) + 12) % 12;
		sc = iqFold(sfs::busResolve(inputs[SCALE_INPUT], (int)std::round(params[SCALE_PARAM].getValue())));
	}

	void process(const ProcessArgs& args) override {
		float dt = args.sampleTime;
		now++;
		if ((now & 31) == 1) readKnobs();

		bool rIn = resetTrig.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f);
		bool rBtn = resetBtn.process(params[RESET_PARAM].getValue() > 0.5f ? 10.f : 0.f, 0.1f, 1.f);
		if (seedReq.exchange(false)) { seed = random::u32(); rBtn = true; }
		if (rIn || rBtn) doReset();

		gathering = params[GATHER_PARAM].getValue() > 0.5f
		         || (inputs[GATHER_INPUT].isConnected() && inputs[GATHER_INPUT].getVoltage() >= 1.f);

		unsigned nx = 0;
		if (nextBtn.process(params[NEXT_PARAM].getValue() > 0.5f ? 10.f : 0.f, 0.1f, 1.f)) nx |= 1u;
		for (int c = 0; c < IQ_P; c++)
			if (nextTrig[c].process(inputs[NEXT_INPUT].getVoltage(c), 0.1f, 1.f)) nx |= 1u << c;
		if (nx) {
			// gathered, the group moves as one, so the lead's NEXT moves everyone
			if (gathering && gatherPos >= 0) {
				if (nx & 1u) gatherPos = round() ? gatherPos + 1 : std::min<int64_t>(gatherPos + 1, count() - 1);
			}
			else for (int p = 0; p < IQ_P; p++) if (nx & (1u << p)) run[p].next = true;
		}

		bool running = inputs[RUN_INPUT].isConnected() ? inputs[RUN_INPUT].getVoltage() >= 1.f
		                                               : params[RUN_PARAM].getValue() > 0.5f;
		if (running && !wasRunning) {
			if (resetOnRun) doReset();
			skipMeasure = true;
		}
		wasRunning = running;

		if (inputs[CLOCK_INPUT].isConnected()) {
			sinceEdge += dt;
			if (clockTrig.process(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f) && running) {
				if (!oddDone) {
					// the pulse came before the half step did (the tempo is speeding up)
					silent = true; halfTick(); silent = false;
				}
				if (!skipMeasure && sinceEdge > 0.002 && sinceEdge < 10.0) { period = sinceEdge; periodValid = true; }
				skipMeasure = false;
				sinceEdge = 0.0;
				readKnobs();
				halfTick();
				oddDone = false;
			}
			else if (running && !oddDone && h >= 0 && periodValid && sinceEdge >= 0.5 * period) {
				halfTick();
				oddDone = true;
			}
		}
		if (!running) for (int p = 0; p < IQ_P; p++) gate[p].reset();

		for (int o = VOCT_OUTPUT; o <= MOVE_OUTPUT; o++) outputs[o].setChannels(nPlay);
		int N = count();
		bool ex = rightExpander.module && rightExpander.module->model == modelIncquencerOut;
		IncquencerMessage* msg = ex ? (IncquencerMessage*)rightExpander.producerMessage : nullptr;
		for (int p = 0; p < IQ_P; p++) {
			bool g = gate[p].process(dt);
			bool mv = movePulse[p].process(dt);
			bool in = p < nPlay;
			float v[IQO_NCOL] = {};
			v[IQO_VOCT] = vOut[p];
			v[IQO_VEL] = velOut[p];
			if (in) {
				v[IQO_GATE] = g && !muted(p) ? 10.f : 0.f;
				v[IQO_POS] = N > 1 ? 10.f * (float)seqOf(p) / (float)(N - 1) : 0.f;
				v[IQO_MOVE] = mv ? 10.f : 0.f;
				for (int c = 0; c < IQO_NCOL; c++) outputs[VOCT_OUTPUT + c].setVoltage(v[c], p);
			}
			if (msg) for (int c = 0; c < IQO_NCOL; c++) msg->v[c][p] = v[c];
		}
		if (msg) rightExpander.requestMessageFlip();
		outputs[EOC_OUTPUT].setVoltage(eocPulse.process(dt) ? 10.f : 0.f);
		if ((now & 63) == 0) {
			// a player taken away comes back in as a new one would
			for (int p = nPlay; p < IQ_P; p++) if (run[p].on) { run[p] = Run(); gate[p].reset(); }
			lights[RUN_LIGHT].setBrightness(running ? 1.f : 0.f);
			lights[GATHER_LIGHT].setBrightness(gathering ? (gathered ? 1.f : 0.35f) : 0.f);
		}
	}

	// ── writing sequences ───────────────────────────────────────────────
	// The scale in force when it has few enough notes to be one, otherwise major.
	sfs::BusScale writingScale() const {
		sfs::BusScale s = sc;
		if (s.size > 9 || s.size < 3) {
			for (int i = 0; i < sfs::NUM_SCALES; i++)
				if (std::string(sfs::SCALES[i].longName) == "Major") sfs::busScaleFromIndex(i, s);
		}
		return iqFold(s);
	}

	void writeCell(IqSeq& q, IqRng& g, const sfs::BusScale& s, int centre) {
		int spb = barSteps(), beat = IQ_METER[meter].beat;
		int kind = g.below(5);            // 0 eighths, 1 sixteenths, 2 long notes, 3 and 4 mixed
		q.clear();
		q.len = spb * (kind == 2 ? 2 + 2 * g.below(2) : 1 + (g.uni() < 0.25f ? 1 : 0));
		int d = centre + g.below(5) - 2, at = 0;
		while (at < q.len) {
			int n;
			if (kind == 0) n = 2;
			else if (kind == 1) n = g.uni() < 0.75f ? 1 : 2;
			else if (kind == 2) n = beat * (1 + g.below(4));
			else n = g.uni() < 0.4f ? 1 : (g.uni() < 0.7f ? 2 : beat);
			n = std::min(n, q.len - at);
			bool rest = at > 0 && g.uni() < (kind == 2 ? 0.1f : 0.2f);
			if (!rest) {
				q.put(at, s.degree(d), n, at % beat ? 66 + g.below(14) : 84 + g.below(12));
				float r = g.uni();
				int mv = r < 0.2f ? 0 : r < 0.65f ? 1 : r < 0.9f ? 2 : 3;
				if (g.uni() < 0.5f) mv = -mv;
				d += mv;
				if (d > centre + 5) d -= 4;
				if (d < centre - 5) d += 4;
			}
			at += n;
		}
	}

	// The next sequence as a change to the last: the way one neighbour grows
	// out of another is what lets players on different ones sound together.
	void varyCell(IqSeq& q, IqRng& g, const sfs::BusScale& s) {
		int spb = barSteps();
		int edits = 1 + g.below(3);
		for (int e = 0; e < edits; e++) {
			std::vector<int> on;
			for (int i = 0; i < q.len; i++) if (q.st[i].len) on.push_back(i);
			if (on.empty()) { writeCell(q, g, s, 2); return; }
			int i = on[g.below((int)on.size())];
			IqStep n = q.st[i];
			switch (g.below(6)) {
				case 0: case 1: {                    // a note moves a step or two
					int dir = (g.uni() < 0.5f ? -1 : 1) * (1 + g.below(2));
					q.st[i].pitch = s.degree(iqDegree(n.pitch, s) + dir);
					break;
				}
				case 2:                              // a note becomes two
					if (n.len >= 2) {
						int half = n.len / 2;
						q.st[i].len = (uint8_t)half;
						q.put(i + half, s.degree(iqDegree(n.pitch, s) + (g.uni() < 0.5f ? 1 : -1)), n.len - half, n.vel - 8);
					}
					break;
				case 3:                              // a note drops out
					if (on.size() > 2) q.st[i].len = 0;
					break;
				case 4: {                            // a rest is filled
					for (int k = 0; k < q.len; k++) {
						int at = (i + k) % q.len;
						if (q.noteAt(at) < 0) { q.put(at, s.degree(iqDegree(n.pitch, s) + g.below(3)), 1 + g.below(2), 72); break; }
					}
					break;
				}
				default:                             // it doubles in length, or keeps one half
					if (q.len + q.len <= 4 * spb && g.uni() < 0.5f) {
						int L = q.len;
						q.len = 2 * L;
						for (int k = 0; k < L; k++) q.st[L + k] = q.st[k];
					}
					else if (q.len >= 2 * spb && (q.len / 2) % spb == 0) {
						q.len /= 2;
						for (int k = 0; k < q.len; k++)
							if (k + q.st[k].len > q.len) q.st[k].len = (uint8_t)(q.len - k);
						if (q.empty()) writeCell(q, g, s, 2);
					}
			}
		}
	}

	void generateSet(uint32_t from, int n) {
		IqRng g(from);
		sfs::BusScale s = writingScale();
		int centre = s.size / 2;
		n = clamp(n, 1, IQ_MAXSEQ);
		for (int i = 0; i < n; i++) {
			if (i == 0 || g.uni() < 0.22f) {
				centre = clamp(centre + g.below(5) - 2, 0, s.size + 2);
				writeCell(seq[i], g, s, centre);
			}
			else { seq[i] = seq[i - 1]; varyCell(seq[i], g, s); }
		}
		nSeq = n;
	}
	void generateOne(int q) {
		IqRng g(random::u32());
		sfs::BusScale s = writingScale();
		writeCell(seq[q], g, s, s.size / 2);
	}
	void varyFrom(int q, int from) {
		IqRng g(random::u32());
		sfs::BusScale s = writingScale();
		seq[q] = seq[from];
		varyCell(seq[q], g, s);
	}

	// ── MIDI ────────────────────────────────────────────────────────────
	// Cutting a file into sequences. `part` is one part or -1 for all of them
	// together; `every` is how: 0 the whole file as one, -1 at its markers, or a
	// number of bars. Everything is rounded to the sixteenth, a chord keeps its
	// highest note, and a stretch with no notes, or the same as the one before
	// it, is left out.
	struct Cut { std::vector<IqSeq> seqs; int dropped = 0, shortened = 0, repeats = 0; };
	Cut cutMidi(const sfs::MidiFile& f, int part, int every) const {
		Cut out;
		struct N { int s, e, p, v; };
		std::vector<N> ns;
		auto toStep = [&](uint32_t t) { return (int)std::floor((double)t * 4.0 / f.ppq + 0.5); };
		for (const sfs::MidiFile::Note& n : f.notes) {
			if (part >= 0 && n.part != part) continue;
			N k = {toStep(n.at), 0, n.pitch, clamp((int)std::round(n.vel / 1.27f), 1, 100)};
			k.e = std::max(k.s + 1, toStep(n.at + n.len));
			ns.push_back(k);
		}
		if (ns.empty()) return out;
		int first = ns[0].s, last = 0;
		for (const N& n : ns) last = std::max(last, n.e);
		std::vector<int> bar;
		for (uint32_t b : f.bars()) bar.push_back(toStep(b));
		if (bar.size() < 2) return out;

		std::vector<std::pair<int, int>> cuts;
		if (every == 0) {
			// the bars the notes are in, without the empty ones either side
			int a = 0, b = bar.back();
			for (size_t i = 0; i + 1 < bar.size(); i++) {
				if (bar[i] <= first) a = bar[i];
				if (bar[i + 1] >= last) { b = bar[i + 1]; break; }
			}
			cuts.push_back({a, b});
		}
		else if (every < 0) {
			for (size_t i = 0; i < f.marks.size(); i++)
				cuts.push_back({toStep(f.marks[i].at), i + 1 < f.marks.size() ? toStep(f.marks[i + 1].at) : bar.back()});
		}
		else for (size_t i = 0; i + 1 < bar.size(); i += (size_t)every)
			cuts.push_back({bar[i], bar[std::min(i + (size_t)every, bar.size() - 1)]});

		size_t at = 0;
		for (const std::pair<int, int>& c : cuts) {
			if (c.second <= c.first) continue;
			const sfs::MidiFile::Sig& g = f.sigAt((uint32_t)((double)c.first * f.ppq / 4.0 + 0.5));
			int most = clamp(IQ_MAXBARS * std::max(1, 16 * g.num / g.den), 1, IQ_MAXSTEP);
			IqSeq q;
			q.len = std::min(most, c.second - c.first);
			int lost = 0;
			while (at < ns.size() && ns[at].s < c.first) at++;
			while (at < ns.size() && ns[at].s < c.second) {
				// everything starting on this step: of the notes about as long as
				// the longest, the highest, so a grace note does not win
				size_t e = at;
				int longest = 0;
				while (e < ns.size() && ns[e].s == ns[at].s) { longest = std::max(longest, ns[e].e - ns[e].s); e++; }
				const N* best = nullptr;
				for (size_t i = at; i < e; i++)
					if (2 * (ns[i].e - ns[i].s) >= longest && (!best || ns[i].p > best->p)) best = &ns[i];
				if (best && ns[at].s - c.first < q.len) {
					lost += (int)(e - at) - 1;
					q.put(ns[at].s - c.first, (float)(best->p - 60 - root), best->e - best->s, best->v);
				}
				at = e;
			}
			if (q.empty()) continue;
			if (!out.seqs.empty() && same(out.seqs.back(), q)) { out.repeats++; continue; }
			if (q.len < c.second - c.first) out.shortened++;
			out.dropped += lost;
			out.seqs.push_back(q);
		}
		return out;
	}
	static bool same(const IqSeq& a, const IqSeq& b) {
		if (a.len != b.len) return false;
		for (int i = 0; i < a.len; i++)
			if (a.st[i].len != b.st[i].len || (a.st[i].len && a.st[i].pitch != b.st[i].pitch)) return false;
		return true;
	}

	enum ImportTo { TO_SET, TO_END, TO_ONE };
	// Puts them into the set and says what happened.
	void import(const Cut& c, int where, const sfs::MidiFile& f) {
		int n = (int)c.seqs.size(), used = 0, at = 0;
		if (!n) { tell("No notes to import"); return; }
		if (where == TO_ONE) { at = sel; seq[sel] = c.seqs[0]; used = 1; }
		else {
			if (where == TO_SET) {
				for (int i = 0; i < IQ_MAXSEQ; i++) { seq[i].clear(); seq[i].len = 16; }
				for (int i = 0; i < IQ_NMETER; i++)
					if (string::f("%d/%d", f.sigs[0].num, f.sigs[0].den) == IQ_METER[i].name) meter = i;
			}
			else at = nSeq;
			used = std::min(n, IQ_MAXSEQ - at);
			for (int i = 0; i < used; i++) seq[at + i] = c.seqs[i];
			nSeq = std::max(1, at + used);
			if (used) sel = at;
		}
		int off = 0;
		for (int i = at; i < at + used; i++)
			for (int s = 0; s < seq[i].len; s++)
				if (seq[i].st[s].len && std::fabs(sfs::busSnap(seq[i].st[s].pitch, sc) - seq[i].st[s].pitch) > 0.3f) off++;
		std::string t = where == TO_ONE ? string::f("Imported into %d", sel + 1)
		                                : string::f("%d sequence%s imported", used, used == 1 ? "" : "s");
		if (where != TO_ONE && used < n) t += string::f(", %d did not fit", n - used);
		if (c.shortened) t += string::f(", %d cut at 8 bars", c.shortened);
		if (c.dropped) t += string::f(", %d notes left out of chords", c.dropped);
		if (off) t += string::f(", %d notes are not in the scale", off);
		tell(t);
	}
	void tell(const std::string& t) { say = t; sayUntil = system::getTime() + 10.0; }

	void insertSeq(int at, const IqSeq& q) {
		if (nSeq >= IQ_MAXSEQ) return;
		for (int i = nSeq; i > at; i--) seq[i] = seq[i - 1];
		seq[at] = q;
		nSeq++;
	}
	void deleteSeq(int at) {
		if (nSeq <= 1) { seq[0].clear(); return; }
		for (int i = at; i < nSeq - 1; i++) seq[i] = seq[i + 1];
		seq[nSeq - 1].clear();
		nSeq--;
		sel = clamp(sel, 0, nSeq - 1);
	}
	void reverseSeq(int q) {
		IqSeq o = seq[q];
		seq[q].clear();
		for (int i = 0; i < o.len; i++)
			if (o.st[i].len) {
				int n = std::min((int)o.st[i].len, o.len - i);
				seq[q].put(o.len - i - n, o.st[i].pitch, n, o.st[i].vel);
			}
	}
	void rotateSeq(int q, int by) {
		IqSeq o = seq[q];
		seq[q].clear();
		for (int i = 0; i < o.len; i++)
			if (o.st[i].len) {
				int at = (((i + by) % o.len) + o.len) % o.len;
				seq[q].put(at, o.st[i].pitch, o.st[i].len, o.st[i].vel);
			}
	}
	void transposeSeq(int q, int degrees, int periods) {
		for (int i = 0; i < IQ_MAXSTEP; i++)
			if (seq[q].st[i].len) {
				float& p = seq[q].st[i].pitch;
				if (degrees) p = sc.degree(iqDegree(p, sc) + degrees);
				p += (float)periods * sc.period;
			}
	}
	void setMeter(int m) {
		int from = barSteps();
		meter = clamp(m, 0, IQ_NMETER - 1);
		int b = barSteps();
		if (b == from) return;
		// a sequence keeps its number of bars
		for (int i = 0; i < IQ_MAXSEQ; i++)
			seq[i].setLen(std::min(IQ_MAXBARS, std::max(1, (int)std::round((float)seq[i].len / from))) * b);
	}

	// ── ensembles: every player's relation at once ──────────────────────
	void ensemble(int e) {
		for (int p = 0; p < IQ_P; p++) {
			IqPlayer& k = pl[p];
			bool m = k.mute;
			k = IqPlayer();
			k.mute = m;
			if (p == 0) continue;
			switch (e) {
				case 1: k.rel = IQ_BEHIND; k.to = p - 1; k.by = 1; break;
				case 2: k.rel = IQ_FOLLOW; k.to = p - 1; k.by = 1; break;
				case 3: k.rel = IQ_CANON; k.to = p - 1; k.by = 2; break;
				case 4: if (p & 1) { k.rel = IQ_TOGETHER; k.to = p - 1; k.oct = 1; } break;
				case 5: k.rel = IQ_TOGETHER; k.to = 0; k.speed = p % 3 == 1 ? 1 : p % 3 == 2 ? 3 : 2;
				        k.oct = p % 3 == 1 ? -1 : p % 3 == 2 ? 1 : 0; break;
				default: break;
			}
		}
	}

	// ── saving ──────────────────────────────────────────────────────────
	json_t* dataToJson() override {
		json_t* r = json_object();
		json_t* qs = json_array();
		int top = nSeq;
		for (int i = nSeq; i < IQ_MAXSEQ; i++) if (!seq[i].empty()) top = i + 1;   // beyond SEQS, kept
		for (int i = 0; i < top; i++) {
			json_t* q = json_object();
			json_object_set_new(q, "len", json_integer(seq[i].len));
			json_t* ns = json_array();
			for (int s = 0; s < IQ_MAXSTEP; s++) {
				const IqStep& st = seq[i].st[s];
				if (!st.len) continue;
				json_t* n = json_array();
				json_array_append_new(n, json_integer(s));
				json_array_append_new(n, json_real(std::round(st.pitch * 1000.f) / 1000.f));
				json_array_append_new(n, json_integer(st.len));
				json_array_append_new(n, json_integer(st.vel));
				json_array_append_new(ns, n);
			}
			json_object_set_new(q, "notes", ns);
			json_array_append_new(qs, q);
		}
		json_object_set_new(r, "sequences", qs);
		json_object_set_new(r, "count", json_integer(nSeq));
		json_t* ps = json_array();
		for (int p = 0; p < IQ_P; p++) {
			json_t* k = json_object();
			json_object_set_new(k, "relation", json_integer(pl[p].rel));
			json_object_set_new(k, "to", json_integer(pl[p].to));
			json_object_set_new(k, "by", json_integer(pl[p].by));
			json_object_set_new(k, "pace", json_integer(pl[p].pace));
			json_object_set_new(k, "octave", json_integer(pl[p].oct));
			json_object_set_new(k, "speed", json_integer(pl[p].speed));
			json_object_set_new(k, "mute", json_boolean(pl[p].mute));
			json_array_append_new(ps, k);
		}
		json_object_set_new(r, "players", ps);
		json_object_set_new(r, "meter", json_integer(meter));
		json_object_set_new(r, "end", json_integer(endMode));
		json_object_set_new(r, "entry", json_integer(entry));
		json_object_set_new(r, "leadNoPass", json_boolean(leadNoPass));
		json_object_set_new(r, "leadFreeSpread", json_boolean(leadFreeSpread));
		json_object_set_new(r, "leadNoRest", json_boolean(leadNoRest));
		json_object_set_new(r, "leadOnNext", json_boolean(leadOnNext));
		json_object_set_new(r, "gateLen", json_integer(gateLen));
		json_object_set_new(r, "sameChoices", json_boolean(sameChoices));
		json_object_set_new(r, "resetOnRun", json_boolean(resetOnRun));
		json_object_set_new(r, "seed", json_integer((json_int_t)seed));
		json_object_set_new(r, "tab", json_integer(tab));
		json_object_set_new(r, "sel", json_integer(sel));
		json_object_set_new(r, "lenUnit", json_integer(lenUnit));
		json_object_set_new(r, "rowBase", json_integer(rowBase));
		json_object_set_new(r, "viewFollow", json_boolean(viewFollow));
		sfs::rootCvToJson(r, rootCvMode);
		return r;
	}

	static int gi(json_t* o, const char* k, int d, int lo, int hi) {
		json_t* v = json_object_get(o, k);
		return clamp(v ? (int)json_integer_value(v) : d, lo, hi);
	}
	static bool gb(json_t* o, const char* k, bool d) {
		json_t* v = json_object_get(o, k);
		return v ? json_boolean_value(v) : d;
	}
	void dataFromJson(json_t* r) override {
		if (json_t* qs = json_object_get(r, "sequences")) {
			for (int i = 0; i < IQ_MAXSEQ; i++) { seq[i].clear(); seq[i].len = 16; }
			for (int i = 0; i < std::min(IQ_MAXSEQ, (int)json_array_size(qs)); i++) {
				json_t* q = json_array_get(qs, i);
				seq[i].len = gi(q, "len", 16, 1, IQ_MAXSTEP);
				json_t* ns = json_object_get(q, "notes");
				for (size_t n = 0; n < json_array_size(ns); n++) {
					json_t* a = json_array_get(ns, n);
					int s = (int)json_integer_value(json_array_get(a, 0));
					if (s < 0 || s >= IQ_MAXSTEP) continue;
					IqStep& st = seq[i].st[s];
					st.pitch = clamp((float)json_number_value(json_array_get(a, 1)), -120.f, 120.f);
					st.len = (uint8_t)clamp((int)json_integer_value(json_array_get(a, 2)), 1, IQ_MAXSTEP - s);
					st.vel = (uint8_t)clamp((int)json_integer_value(json_array_get(a, 3)), 1, 100);
				}
			}
		}
		nSeq = gi(r, "count", nSeq, 1, IQ_MAXSEQ);
		if (json_t* ps = json_object_get(r, "players"))
			for (int p = 0; p < std::min(IQ_P, (int)json_array_size(ps)); p++) {
				json_t* k = json_array_get(ps, p);
				pl[p].rel = gi(k, "relation", 0, 0, IQ_NREL - 1);
				pl[p].to = gi(k, "to", 0, 0, std::max(0, p - 1));
				pl[p].by = gi(k, "by", 1, 0, IQ_MAXBY);
				pl[p].pace = gi(k, "pace", 4, 0, IQ_NPACE - 1);
				pl[p].oct = gi(k, "octave", 0, -3, 3);
				pl[p].speed = gi(k, "speed", 2, 0, IQ_NSPEED - 1);
				pl[p].mute = gb(k, "mute", false);
			}
		meter = gi(r, "meter", 2, 0, IQ_NMETER - 1);
		endMode = gi(r, "end", 0, 0, IQ_NEND - 1);
		entry = gi(r, "entry", 0, 0, 5);
		leadNoPass = gb(r, "leadNoPass", true);
		leadFreeSpread = gb(r, "leadFreeSpread", false);
		leadNoRest = gb(r, "leadNoRest", true);
		leadOnNext = gb(r, "leadOnNext", false);
		gateLen = gi(r, "gateLen", 7, 0, sfs::NUM_PULSE_WIDTHS - 1);
		sameChoices = gb(r, "sameChoices", false);
		resetOnRun = gb(r, "resetOnRun", false);
		if (json_t* v = json_object_get(r, "seed")) seed = (uint32_t)json_integer_value(v);
		tab = gi(r, "tab", 0, 0, 2);
		sel = gi(r, "sel", 0, 0, nSeq - 1);
		lenUnit = gi(r, "lenUnit", 0, 0, 2);
		rowBase = gi(r, "rowBase", 0, -200, 200);
		centre = !json_object_get(r, "rowBase");
		viewFollow = gb(r, "viewFollow", false);
		sfs::rootCvFromJson(r, this, ROOT_INPUT, rootCvMode);
		// A patch being opened starts from the top with the seed it was saved
		// with. An undo, or a preset loaded while playing, does not stop anyone:
		// the next half step fits the positions to the new set.
		if (h < 0) {
			lastN = count();
			bool keep = sameChoices;
			sameChoices = true; doReset(); sameChoices = keep;
		}
	}
};

// ── the screen ──────────────────────────────────────────────────────────────
static const float IQ_SX = 5.08f, IQ_SY = 10.16f, IQ_SW = 162.56f, IQ_SH = 68.58f;
static const float IQ_HY = 1.5f, IQ_HH = 4.2f;                        // the header row
static const float IQ_X0 = 8.2f, IQ_XW = 152.8f;                      // what the strip, the map and the roll share
static const float IQ_TY = 6.7f, IQ_TH = 3.6f;                        // the strip: the map in small, over the other tabs
static const float IQ_MNUM = 8.5f, IQ_MY = 10.8f, IQ_MP = 7.06f, IQ_MH = 6.6f;     // the map, on its own tab
static const float IQ_RY = 11.8f, IQ_RH = 44.4f;                      // the piano roll
static const float IQ_VY = 57.4f, IQ_VH = 9.5f;                       // velocity
static const float IQ_PHEAD = 13.2f, IQ_PY = 15.3f, IQ_PP = 6.49f, IQ_PH = 5.9f;   // the players
enum IqTab { IQT_SEQ, IQT_PLAYERS, IQT_MAP, IQT_N };                  // saved by number
struct IqCol { float x, w; const char* name; };
enum { IQC_NUM, IQC_REL, IQC_TO, IQC_BY, IQC_PACE, IQC_SPEED, IQC_OCT, IQC_N };
static const IqCol IQ_COLS[IQC_N] = {
	{1.5f, 5.6f, ""}, {8.2f, 14.6f, "RELATION"}, {23.6f, 8.f, "TO"}, {32.4f, 8.f, "BY"},
	{41.2f, 9.4f, "PACE"}, {51.4f, 9.4f, "SPEED"}, {61.6f, 9.4f, "OCT"}};
static const float IQ_SAY_X = 73.2f;
static const float IQ_PRIV_X = 73.2f, IQ_PRIV_P = 22.2f, IQ_PRIV_W = 21.4f;
static const char* const IQ_PRIV_NAME[4] = {"NO ONE PASSES", "IGNORES SPREAD", "NEVER RESTS", "MOVES ON NEXT"};

static IqSeq& iqClip() { static IqSeq c; return c; }
static bool& iqClipSet() { static bool b = false; return b; }

static Incquencer* incquencerPreview() {
	Incquencer* m = new Incquencer();
	m->params[Incquencer::PLAYERS_PARAM].setValue(6.f);
	m->params[Incquencer::STAY_PARAM].setValue(2.f);
	m->params[Incquencer::SPREAD_PARAM].setValue(4.f);
	m->readKnobs();
	m->seed = 12;
	// the engine's own half steps, with no audio between them
	for (int i = 0; i < 2 * 16 * 20 + 11; i++) m->halfTick();
	m->sel = 5;
	return m;
}
SFS_PREVIEW(Incquencer, incquencerPreview);

// Ctrl/Cmd-Z for what is done on the screen and from the menus. The module is
// saved before and after, as Rack does for a preset. `before` is taken over.
static json_t* iqBefore(Module* m) { return APP && APP->engine && m ? APP->engine->moduleToJson(m) : nullptr; }
static void iqAfter(Module* m, const char* name, json_t* before) {
	if (!before) return;
	history::ModuleChange* c = new history::ModuleChange;
	c->name = name;
	c->moduleId = m->id;
	c->oldModuleJ = before;
	c->newModuleJ = APP->engine->moduleToJson(m);
	APP->history->push(c);
}
template <class F> static void iqEdit(Incquencer* m, const char* name, F f) {
	json_t* b = iqBefore(m);
	f();
	iqAfter(m, name, b);
}

// ── choosing what to import ─────────────────────────────────────────────────
static bool iqIsMidi(const std::string& path) {
	std::string e = string::lowercase(system::getExtension(path));
	return e == ".mid" || e == ".midi" || e == ".rmi" || e == ".kar";
}
// file names in the order a person would put them: 2 before 10
static bool iqNatural(const std::string& a, const std::string& b) {
	size_t i = 0, j = 0;
	while (i < a.size() && j < b.size()) {
		if (isdigit((unsigned char)a[i]) && isdigit((unsigned char)b[j])) {
			size_t x = i, y = j;
			while (x < a.size() && a[x] == '0') x++;
			while (y < b.size() && b[y] == '0') y++;
			size_t p = x, q = y;
			while (p < a.size() && isdigit((unsigned char)a[p])) p++;
			while (q < b.size() && isdigit((unsigned char)b[q])) q++;
			if (p - x != q - y) return p - x < q - y;
			int c = a.compare(x, p - x, b, y, q - y);
			if (c) return c < 0;
			i = p; j = q;
		}
		else {
			int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[j]);
			if (x != y) return x < y;
			i++; j++;
		}
	}
	return a.size() - i < b.size() - j;
}
// One sequence from each file, all its parts together.
static void iqImportFiles(Incquencer* m, std::vector<std::string> paths, bool add) {
	std::sort(paths.begin(), paths.end(), iqNatural);
	Incquencer::Cut all;
	sfs::MidiFile first;
	int bad = 0;
	for (const std::string& p : paths) {
		sfs::MidiFile f;
		if (!f.load(p)) { bad++; continue; }
		Incquencer::Cut c = m->cutMidi(f, -1, 0);
		if (all.seqs.empty()) first = f;
		all.seqs.insert(all.seqs.end(), c.seqs.begin(), c.seqs.end());
		all.dropped += c.dropped; all.shortened += c.shortened;
	}
	if (all.seqs.empty()) { m->tell("No MIDI files with notes there"); return; }
	iqEdit(m, "import MIDI files", [&]() { m->import(all, add ? Incquencer::TO_END : Incquencer::TO_SET, first); });
	if (bad) m->say += string::f(", %d file%s could not be read", bad, bad == 1 ? "" : "s");
}
static void iqFilesMenu(Incquencer* m, const std::vector<std::string>& paths) {
	if (paths.empty()) { m->tell("No MIDI files there"); return; }
	int n = (int)paths.size();
	ui::Menu* menu = createMenu();
	menu->addChild(createMenuLabel(string::f("%d MIDI files, a sequence each, in the order of their names", n)));
	menu->addChild(createMenuItem("Replace the set with them", "", [=]() { iqImportFiles(m, paths, false); }));
	menu->addChild(createMenuItem("Add them to the end of the set", "", [=]() { iqImportFiles(m, paths, true); }));
}
static bool& iqAdd() { static bool b = false; return b; }

// What a file holds, as a menu: how many sequences each way of cutting it gives.
static void iqMidiMenu(Incquencer* m, const std::string& path) {
	std::shared_ptr<sfs::MidiFile> f = std::make_shared<sfs::MidiFile>();
	if (!f->load(path)) { m->tell(f->error); return; }
	ui::Menu* menu = createMenu();
	int bars = (int)f->bars().size() - 1;
	menu->addChild(createMenuLabel(system::getFilename(path)));
	menu->addChild(createMenuLabel(string::f("%d bar%s, %d/%d, %d note%s", bars, bars == 1 ? "" : "s",
		f->sigs[0].num, f->sigs[0].den, (int)f->notes.size(), f->notes.size() == 1 ? "" : "s")));
	menu->addChild(new MenuSeparator);
	menu->addChild(createBoolPtrMenuItem("Add to the set instead of replacing it", "", &iqAdd()));
	menu->addChild(new MenuSeparator);
	auto put = [=](const Incquencer::Cut& c, bool one) {
		iqEdit(m, "import MIDI", [&]() { m->import(c, one ? Incquencer::TO_ONE : iqAdd() ? Incquencer::TO_END : Incquencer::TO_SET, *f); });
	};
	if (f->parts.size() > 1) {
		Incquencer::Cut c;
		for (int p = 0; p < (int)f->parts.size(); p++) {
			Incquencer::Cut k = m->cutMidi(*f, p, 0);
			c.seqs.insert(c.seqs.end(), k.seqs.begin(), k.seqs.end());
			c.dropped += k.dropped; c.shortened += k.shortened;
		}
		menu->addChild(createMenuItem("A sequence for each track", string::f("%d", (int)c.seqs.size()), [=]() { put(c, false); }));
	}
	auto ways = [=](ui::Menu* sm, int part) {
		int sel = m->sel;
		std::shared_ptr<Incquencer::Cut> whole = std::make_shared<Incquencer::Cut>(m->cutMidi(*f, part, 0));
		sm->addChild(createMenuItem(string::f("Into sequence %d", sel + 1), whole->shortened ? "first 8 bars" : "", [=]() { put(*whole, true); }));
		static const int EVERY[5] = {-1, 1, 2, 4, 8};
		static const char* const NAME[5] = {"A sequence for each marker", "A sequence for each bar", "A sequence for every 2 bars",
			"A sequence for every 4 bars", "A sequence for every 8 bars"};
		for (int i = 0; i < 5; i++) {
			if (i == 0 ? f->marks.empty() : i > 1 && bars <= EVERY[i - 1]) continue;
			std::shared_ptr<Incquencer::Cut> c = std::make_shared<Incquencer::Cut>(m->cutMidi(*f, part, EVERY[i]));
			if (c->seqs.empty()) continue;
			sm->addChild(createMenuItem(NAME[i], string::f("%d", (int)c->seqs.size()), [=]() { put(*c, false); }));
		}
	};
	if (f->parts.size() == 1) { ways(menu, -1); return; }
	menu->addChild(createSubmenuItem("All tracks together", "", [=](ui::Menu* sm) { ways(sm, -1); }));
	for (int p = 0; p < std::min(32, (int)f->parts.size()); p++) {
		const sfs::MidiFile::Part& k = f->parts[(size_t)p];
		std::string name = k.name.empty() ? string::f("Track %d", k.track + 1) : k.name;
		for (int o = 0; o < (int)f->parts.size(); o++)
			if (o != p && f->parts[(size_t)o].track == k.track) { name += string::f(", channel %d", k.channel + 1); break; }
		menu->addChild(createSubmenuItem(name, string::f("%d notes", k.count), [=](ui::Menu* sm) { ways(sm, p); }));
	}
}
static bool iqDropped(Incquencer* m, const std::vector<std::string>& paths) {
	std::vector<std::string> mid;
	for (const std::string& p : paths) {
		if (system::isDirectory(p)) { for (const std::string& e : system::getEntries(p)) if (iqIsMidi(e)) mid.push_back(e); }
		else if (iqIsMidi(p)) mid.push_back(p);
	}
	if (mid.empty()) return false;
	if (mid.size() == 1) iqMidiMenu(m, mid[0]);
	else iqFilesMenu(m, mid);
	return true;
}

struct IncquencerDisplay : OpaqueWidget {
	Incquencer* module = nullptr;
	sfs::PreviewInstance<Incquencer> preview;
	std::shared_ptr<Font> font;
	enum Drag { D_NONE, D_COUNT, D_LEN, D_SCROLL, D_NOTE, D_MOVE, D_SIZE, D_VEL, D_CELL, D_MAP };
	Drag drag = D_NONE;
	Vec dragPos;
	float dragVal = 0.f;
	int dragP = -1, dragCol = -1;
	IqSeq before;                 // the sequence as it was when a note was picked up
	int noteS = 0, noteRow = 0, grabS = 0, grabRow = 0;
	bool moved = false;
	int seen = -1;                // the sequence the rows were last fitted to
	json_t* undoJ = nullptr;      // the module as it was when the button went down
	int ask = 0;                  // a file dialog to open: 1 a file, 2 a folder

	float s() const { return box.size.x / IQ_SW; }
	IqSeq& S() { return module->seq[clamp(module->sel, 0, IQ_MAXSEQ - 1)]; }
	static bool in(Vec p, float x, float y, float w, float h) { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }

	// header fields
		static float tabX(int t) { return 1.5f + t * 17.2f; }
	static constexpr float TAB_W = 16.4f;
	static constexpr float LEN_X = 64.2f, LEN_W = 20.f, CNT_X = 139.f, CNT_W = 22.f;

	// the roll
	int rows() const { return clamp(3 * module->sc.size + 1, 16, 25); }
	float rowH() const { return IQ_RH / rows(); }
	float stepW() { return IQ_XW / std::max(1, S().len); }
	int stepAt(float x) { return (int)std::floor((x - IQ_X0) / stepW()); }
	int rowAt(float y) const { return module->rowBase + rows() - 1 - (int)std::floor((y - IQ_RY) / rowH()); }
	float rowY(int deg) const { return IQ_RY + (rows() - 1 - (deg - module->rowBase)) * rowH(); }

	// bring the notes of the sequence chosen into view, if any is out of it
	void fit() {
		int lo = 10000, hi = -10000;
		const IqSeq& q = S();
		for (int i = 0; i < q.len; i++)
			if (q.st[i].len) { int d = iqDegree(q.st[i].pitch, module->sc); lo = std::min(lo, d); hi = std::max(hi, d); }
		if (lo > hi) return;
		int n = rows();
		if (module->centre || lo < module->rowBase || hi >= module->rowBase + n)
			module->rowBase = lo - std::max(0, (n - (hi - lo + 1)) / 2);
		module->centre = false;
	}
	void select(int q) { module->sel = clamp(q, 0, module->count() - 1); fit(); }

	int mapCol(Vec p) {
		float bottom = module->tab == IQT_MAP ? IQ_MY + IQ_P * IQ_MP : IQ_TY + IQ_TH + 0.3f;
		return in(p, IQ_X0, 6.f, IQ_XW, bottom - 6.f) ? colX(p) : -1;
	}
	int colX(Vec p) {
		return clamp((int)((p.x - IQ_X0) / IQ_XW * module->count()), 0, module->count() - 1);
	}
	int unit() const {
		return module->lenUnit == 0 ? module->barSteps() : module->lenUnit == 1 ? IQ_METER[module->meter].beat : 1;
	}

	// ── menus ───────────────────────────────────────────────────────────
	void seqMenu(int q) {
		Incquencer* m = module;
		ui::Menu* menu = createMenu();
		menu->addChild(createMenuLabel(string::f("Sequence %d", q + 1)));
		menu->addChild(createMenuItem("Copy", "", [=]() { iqClip() = m->seq[q]; iqClipSet() = true; }));
		menu->addChild(createMenuItem("Paste", "", [=]() { iqEdit(m, "paste", [=]() { m->seq[q] = iqClip(); }); }, !iqClipSet()));
		menu->addChild(createMenuItem("Clear", "", [=]() { iqEdit(m, "clear", [=]() { m->seq[q].clear(); }); }));
		menu->addChild(new MenuSeparator);
		bool full = m->nSeq >= IQ_MAXSEQ;
		menu->addChild(createMenuItem("Duplicate after this one", "", [=]() { iqEdit(m, "duplicate after this one", [=]() { IqSeq c = m->seq[q]; m->insertSeq(q + 1, c); }); }, full));
		menu->addChild(createMenuItem("Insert an empty one before", "", [=]() { iqEdit(m, "insert an empty one before", [=]() { IqSeq c; c.len = m->barSteps(); m->insertSeq(q, c); }); }, full));
		menu->addChild(createMenuItem("Delete", "", [=]() { iqEdit(m, "delete", [=]() { m->deleteSeq(q); }); }));
		menu->addChild(createMenuItem("Move earlier", "", [=]() { iqEdit(m, "move earlier", [=]() { std::swap(m->seq[q], m->seq[q - 1]); m->sel = q - 1; }); }, q == 0));
		menu->addChild(createMenuItem("Move later", "", [=]() { iqEdit(m, "move later", [=]() { std::swap(m->seq[q], m->seq[q + 1]); m->sel = q + 1; }); }, q >= m->nSeq - 1));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Generate", "", [=]() { iqEdit(m, "generate", [=]() { m->generateOne(q); }); }));
		menu->addChild(createMenuItem("Generate as a variation of the one before", "", [=]() { iqEdit(m, "generate as a variation of the one before", [=]() { m->varyFrom(q, q - 1); }); }, q == 0));
		menu->addChild(createMenuItem("Vary", "", [=]() { iqEdit(m, "vary", [=]() { m->varyFrom(q, q); }); }));
		menu->addChild(createMenuItem("Reverse", "", [=]() { iqEdit(m, "reverse", [=]() { m->reverseSeq(q); }); }));
		menu->addChild(createMenuItem("Rotate one step later", "", [=]() { iqEdit(m, "rotate one step later", [=]() { m->rotateSeq(q, 1); }); }));
		menu->addChild(createMenuItem("Rotate one step earlier", "", [=]() { iqEdit(m, "rotate one step earlier", [=]() { m->rotateSeq(q, -1); }); }));
		menu->addChild(createMenuItem("Up one step of the scale", "", [=]() { iqEdit(m, "up one step of the scale", [=]() { m->transposeSeq(q, 1, 0); }); }));
		menu->addChild(createMenuItem("Down one step of the scale", "", [=]() { iqEdit(m, "down one step of the scale", [=]() { m->transposeSeq(q, -1, 0); }); }));
		menu->addChild(createMenuItem("Up an octave", "", [=]() { iqEdit(m, "up an octave", [=]() { m->transposeSeq(q, 0, 1); }); }));
		menu->addChild(createMenuItem("Down an octave", "", [=]() { iqEdit(m, "down an octave", [=]() { m->transposeSeq(q, 0, -1); }); }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Everyone goes to this sequence", "at the end of a pass", [=]() { m->cueReq = q | 0xFF00; }));
		menu->addChild(createSubmenuItem("One player goes to this sequence", "", [=](ui::Menu* sm) {
			for (int p = 0; p < m->nPlay; p++)
				sm->addChild(createMenuItem(string::f("Player %d", p + 1), "", [=]() { m->cueReq = q | (1 << (8 + p)); }));
		}));
	}

	void relMenu(int p) {
		Incquencer* m = module;
		ui::Menu* menu = createMenu();
		menu->addChild(createMenuLabel(string::f("Player %d", p + 1)));
		for (int r = 0; r < IQ_NREL; r++)
			menu->addChild(createCheckMenuItem(IQ_REL_LONG[r], "",
				[=]() { return m->pl[p].rel == r; }, [=]() { m->pl[p].rel = r; }));
	}

	// ── players: one value a cell, dragged up and down ──────────────────
	float* none() { return nullptr; }
	int cellGet(int p, int c) {
		const IqPlayer& k = module->pl[p];
		switch (c) {
			case IQC_TO: return k.to; case IQC_BY: return k.by; case IQC_PACE: return k.pace;
			case IQC_SPEED: return k.speed; case IQC_OCT: return k.oct;
		}
		return 0;
	}
	void cellSet(int p, int c, int v) {
		IqPlayer& k = module->pl[p];
		switch (c) {
			case IQC_TO: k.to = clamp(v, 0, std::max(0, p - 1)); break;
			case IQC_BY: k.by = clamp(v, 0, IQ_MAXBY); break;
			case IQC_PACE: k.pace = clamp(v, 0, IQ_NPACE - 1); break;
			case IQC_SPEED: k.speed = clamp(v, 0, IQ_NSPEED - 1); break;
			case IQC_OCT: k.oct = clamp(v, -3, 3); break;
		}
	}
	bool cellUsed(int p, int c) {
		int r = p == 0 ? IQ_FREE : module->pl[p].rel;
		if (c == IQC_REL) return p > 0;
		if (c == IQC_TO) return p > 0 && r != IQ_FREE;
		if (c == IQC_BY) return p > 0 && r != IQ_FREE && r != IQ_TOGETHER;
		if (c == IQC_PACE) return r != IQ_CANON && r != IQ_FOLLOW && r != IQ_TOGETHER;
		if (c == IQC_SPEED) return r != IQ_CANON;
		return true;
	}
	std::string cellText(int p, int c) {
		const IqPlayer& k = module->pl[p];
		switch (c) {
			case IQC_REL: return p == 0 ? "LEAD" : IQ_REL_NAME[k.rel];
			case IQC_TO: return string::f("%d", k.to + 1);
			case IQC_BY: return string::f("%d", k.by);
			case IQC_PACE: return IQ_PACE_NAME[k.pace];
			case IQC_SPEED: return IQ_SPEED_NAME[k.speed];
			case IQC_OCT: return k.oct ? string::f("%+d", k.oct) : "0";
		}
		return "";
	}
	std::string say(int p) {
		const IqPlayer& k = module->pl[p];
		int t = k.to + 1;
		const char* pl = k.by == 1 ? "" : "s";
		if (module->spread == 0 && k.rel != IQ_CANON) return "SPREAD is 0: always on player 1's sequence";
		switch (k.rel) {
			case IQ_BEHIND: return k.by ? string::f("stays at least %d sequence%s behind player %d", k.by, pl, t)
			                            : string::f("never goes past player %d", t);
			case IQ_AHEAD: return k.by ? string::f("keeps %d sequence%s ahead of player %d", k.by, pl, t)
			                           : string::f("never lags behind player %d", t);
			case IQ_FOLLOW: return k.by ? string::f("moves on %d pass%s after player %d does", k.by, k.by == 1 ? "" : "es", t)
			                            : string::f("moves on as soon as player %d has", t);
			case IQ_TOGETHER: return string::f("is always on player %d's sequence", t);
			case IQ_APART: return k.by ? string::f("keeps at least %d sequence%s away from player %d", k.by, pl, t) : "moves on in its own time";
			case IQ_CANON: return k.by ? string::f("plays what player %d played %d beat%s ago", t, k.by, pl)
			                           : string::f("plays exactly what player %d plays", t);
		}
		return "moves on in its own time";
	}
	bool* priv(int i) {
		return i == 0 ? &module->leadNoPass : i == 1 ? &module->leadFreeSpread : i == 2 ? &module->leadNoRest : &module->leadOnNext;
	}
	int playerAt(Vec p) {
		if (p.y < IQ_PY || p.y >= IQ_PY + IQ_P * IQ_PP) return -1;
		return clamp((int)((p.y - IQ_PY) / IQ_PP), 0, IQ_P - 1);
	}
	int colAt(Vec p) {
		for (int c = 0; c < IQC_N; c++) if (p.x >= IQ_COLS[c].x && p.x < IQ_COLS[c].x + IQ_COLS[c].w) return c;
		return -1;
	}

	// ── mouse ───────────────────────────────────────────────────────────
	void onButton(const ButtonEvent& e) override {
		if (!module || e.action != GLFW_PRESS) { OpaqueWidget::onButton(e); return; }
		if (undoJ) json_decref(undoJ);
		undoJ = e.button == GLFW_MOUSE_BUTTON_LEFT ? iqBefore(module) : nullptr;
		press(e.pos.div(s()), e.button);
		dragPos = e.pos;
		// a drag that edits is recorded when it ends
		if (undoJ && !edits()) { json_decref(undoJ); undoJ = nullptr; }
		e.consume(this);
	}

	bool edits() const { return drag == D_COUNT || drag == D_LEN || drag == D_NOTE || drag == D_MOVE || drag == D_SIZE || drag == D_VEL || drag == D_CELL; }
	~IncquencerDisplay() override { if (undoJ) json_decref(undoJ); }

	void press(Vec p, int button) {
		Incquencer* m = module;
		drag = D_NONE;
		bool right = button == GLFW_MOUSE_BUTTON_RIGHT;
		if (!right && button != GLFW_MOUSE_BUTTON_LEFT) return;
		// the header
		for (int t = 0; t < IQT_N; t++) if (!right && in(p, tabX(t), IQ_HY, TAB_W, IQ_HH)) { m->tab = t; return; }
		if (!right && in(p, CNT_X, IQ_HY, CNT_W, IQ_HH)) { drag = D_COUNT; dragVal = (float)m->nSeq; return; }
		if (!right && m->tab == IQT_SEQ && in(p, LEN_X, IQ_HY, LEN_W, IQ_HH)) { drag = D_LEN; dragVal = (float)S().len / unit(); return; }
		// the map, or the strip
		int c = mapCol(p);
		if (c >= 0) {
			select(c);
			if (right) seqMenu(c); else { m->tab = IQT_SEQ; drag = D_MAP; }
			return;
		}
		if (m->tab == IQT_MAP) return;
		if (m->tab == IQT_PLAYERS) { pressPlayers(p, right); return; }
		// the roll
		if (right) { seqMenu(m->sel); return; }
		if (in(p, 0.f, IQ_RY, IQ_X0, IQ_RH)) { drag = D_SCROLL; dragVal = (float)m->rowBase; return; }
		if (in(p, IQ_X0, IQ_VY, IQ_XW, IQ_VH)) { drag = D_VEL; setVel(p); return; }
		if (!in(p, IQ_X0, IQ_RY, IQ_XW, IQ_RH)) return;
		int st = clamp(stepAt(p.x), 0, S().len - 1), row = rowAt(p.y);
		before = S(); moved = false;
		int n = S().noteAt(st);
		if (n >= 0 && iqDegree(S().st[n].pitch, m->sc) == row) {
			noteS = n; noteRow = row; grabS = st; grabRow = row;
			float endX = IQ_X0 + (n + S().st[n].len) * stepW();
			drag = endX - p.x < std::min(1.6f, 0.4f * stepW()) ? D_SIZE : D_MOVE;
			return;
		}
		noteS = st; noteRow = row;
		S().put(st, m->sc.degree(row), 1, 80);
		drag = D_NOTE;
	}

	void pressPlayers(Vec p, bool right) {
		int k = playerAt(p);
		if (k < 0) return;
		int c = colAt(p);
		if (c == IQC_NUM && !right) { module->pl[k].mute = !module->pl[k].mute; return; }
		if (c == IQC_REL && k > 0) { relMenu(k); return; }
		if (c > IQC_REL && !right && cellUsed(k, c)) { drag = D_CELL; dragP = k; dragCol = c; dragVal = (float)cellGet(k, c); return; }
		if (k == 0 && !right)
			for (int i = 0; i < 4; i++)
				if (p.x >= IQ_PRIV_X + i * IQ_PRIV_P && p.x < IQ_PRIV_X + i * IQ_PRIV_P + IQ_PRIV_W) { *priv(i) = !*priv(i); return; }
	}

	void setVel(Vec p) {
		int st = stepAt(p.x);
		if (st < 0 || st >= S().len) return;
		int n = S().noteAt(st);
		if (n < 0) return;
		S().st[n].vel = (uint8_t)clamp((int)std::round(100.f * (1.f - (p.y - IQ_VY) / IQ_VH)), 1, 100);
	}

	void onDragMove(const DragMoveEvent& e) override {
		if (!module || drag == D_NONE) return;
		float z = getAbsoluteZoom();
		Vec d = e.mouseDelta.div(z > 0.f ? z : 1.f);
		dragPos = dragPos.plus(d);
		dragTo(dragPos.div(s()), d.div(s()));
	}
	void dragTo(Vec p, Vec d) {
		Incquencer* m = module;
		switch (drag) {
			case D_COUNT:
				dragVal = clamp(dragVal - d.y * 0.6f, 1.f, (float)IQ_MAXSEQ);
				m->nSeq = (int)std::round(dragVal);
				m->sel = clamp(m->sel, 0, m->nSeq - 1);
				break;
			case D_LEN: {
				int u = unit(), top = IQ_MAXBARS * m->barSteps() / u;
				dragVal = clamp(dragVal - d.y * 0.35f, 1.f, (float)top);
				S().setLen((int)std::round(dragVal) * u);
				break;
			}
			case D_SCROLL:
				dragVal = clamp(dragVal + d.y / rowH(), -200.f, 200.f);
				m->rowBase = (int)std::round(dragVal);
				break;
			case D_VEL: setVel(p); break;
			case D_MAP: select(colX(p)); break;
			case D_NOTE: {
				int st = clamp(stepAt(p.x), noteS, S().len - 1);
				S() = before;
				S().put(noteS, m->sc.degree(noteRow), st - noteS + 1, 80);
				break;
			}
			case D_SIZE: {
				int st = clamp(stepAt(p.x), noteS, S().len - 1);
				moved = true;
				IqStep n = before.st[noteS];
				S() = before;
				S().st[noteS].len = 0;
				S().put(noteS, n.pitch, st - noteS + 1, n.vel);
				break;
			}
			case D_MOVE: {
				int ds = stepAt(p.x) - grabS, dr = rowAt(p.y) - grabRow;
				if (!moved && ds == 0 && dr == 0) break;
				moved = true;
				IqStep n = before.st[noteS];
				S() = before;
				S().st[noteS].len = 0;
				int at = clamp(noteS + ds, 0, S().len - 1);
				S().put(at, dr ? m->sc.degree(noteRow + dr) : n.pitch, n.len, n.vel);
				break;
			}
			case D_CELL:
				dragVal -= d.y * 0.45f;
				cellSet(dragP, dragCol, (int)std::round(dragVal));
				dragVal = clamp(dragVal, (float)cellGet(dragP, dragCol) - 0.6f, (float)cellGet(dragP, dragCol) + 0.6f);
				break;
			default: break;
		}
	}
	void onDragEnd(const DragEndEvent& e) override {
		if (module) {
			release();
			if (undoJ) { iqAfter(module, "edit sequences", undoJ); undoJ = nullptr; }
		}
		OpaqueWidget::onDragEnd(e);
	}
	void release() {
		// a click on a note, with no drag, takes it out
		if ((drag == D_MOVE || drag == D_SIZE) && !moved) S().st[noteS].len = 0;
		drag = D_NONE;
	}

	// Dialogs are opened here rather than from the menu item, which is still
	// handling the click that chose it.
	void openDialog(int what) {
		if (what == 1) {
			osdialog_filters* flt = osdialog_filters_parse("MIDI file:mid,midi,rmi,kar");
			char* path = osdialog_file(OSDIALOG_OPEN, NULL, NULL, flt);
			osdialog_filters_free(flt);
			if (path) { iqMidiMenu(module, path); std::free(path); }
		}
		else {
			char* path = osdialog_file(OSDIALOG_OPEN_DIR, NULL, NULL, NULL);
			if (path) {
				std::vector<std::string> v;
				for (const std::string& e : system::getEntries(path)) if (iqIsMidi(e)) v.push_back(e);
				iqFilesMenu(module, v);
				std::free(path);
			}
		}
	}
	void step() override {
		preview.step();
		if (module && ask) { int a = ask; ask = 0; openDialog(a); }
		if (module && module->sel != seen) { seen = module->sel; fit(); }
		if (module && module->viewFollow && drag == D_NONE && module->run[0].on) {
			int q = module->seqOf(0);
			if (q != module->sel) select(q);
		}
		OpaqueWidget::step();
	}

	// ── drawing ─────────────────────────────────────────────────────────
	void rect(NVGcontext* vg, float x, float y, float w, float hh, NVGcolor c, float r = 0.3f) {
		float k = s();
		nvgBeginPath(vg);
		if (r > 0.f) nvgRoundedRect(vg, x * k, y * k, w * k, hh * k, r * k);
		else nvgRect(vg, x * k, y * k, w * k, hh * k);
		nvgFillColor(vg, c);
		nvgFill(vg);
	}
	void frame(NVGcontext* vg, float x, float y, float w, float hh, NVGcolor c, float lw = 0.25f, float r = 0.3f) {
		float k = s();
		nvgBeginPath(vg);
		nvgRoundedRect(vg, x * k, y * k, w * k, hh * k, r * k);
		nvgStrokeColor(vg, c);
		nvgStrokeWidth(vg, lw * k);
		nvgStroke(vg);
	}
	void text(NVGcontext* vg, float x, float y, const std::string& t, NVGcolor c, int align = NVG_ALIGN_CENTER,
	          float size = sfs::TYPE_SCREEN_SMALL) {
		float k = s();
		sfs::screenFont(vg, font, size);
		nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, c);
		nvgText(vg, x * k, y * k, t.c_str(), NULL);
	}
	NVGcolor colour(int p) const { return p == 0 ? sfs::SCREEN_HOT : sfs::SCREEN_BLUE; }

	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, mm2px(1.27f));
		nvgFillColor(args.vg, sfs::SCREEN_BG);
		nvgFill(args.vg);
	}
	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) { OpaqueWidget::drawLayer(args, layer); return; }
		if (!module) { module = preview.draw(incquencerPreview); fit(); drawLayer(args, layer); module = nullptr; return; }
		if (!font || font->handle < 0) font = sfs::screenFontFace();
		if (!font || font->handle < 0) return;
		drawHeader(args.vg);
		if (module->tab == IQT_MAP) drawMap(args.vg);
		else {
			drawStrip(args.vg);
			if (module->tab == IQT_PLAYERS) drawPlayers(args.vg); else drawRoll(args.vg);
		}
		if (!module->say.empty() && system::getTime() < module->sayUntil) {
			rect(args.vg, IQ_X0, 6.3f, IQ_XW, 4.2f, sfs::SCREEN_HOT);
			text(args.vg, IQ_X0 + 0.5f * IQ_XW, 8.4f, module->say, nvgRGB(0xFF, 0xFF, 0xFF));
		}
	}

	void drawHeader(NVGcontext* vg) {
		Incquencer* m = module;
		float cy = IQ_HY + 0.5f * IQ_HH;
		static const char* const TN[IQT_N] = {"SEQUENCE", "PLAYERS", "MAP"};
		for (int t = 0; t < IQT_N; t++) {
			bool on = m->tab == t;
			rect(vg, tabX(t), IQ_HY, TAB_W, IQ_HH, on ? sfs::SCREEN_DEEP : sfs::SCREEN_PURP);
			text(vg, tabX(t) + 0.5f * TAB_W, cy, TN[t], on ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_DIM);
		}
		if (m->tab == IQT_SEQ) {
			text(vg, 54.6f, cy, string::f("SEQ %d", m->sel + 1), sfs::SCREEN_TEXT, NVG_ALIGN_LEFT);
			rect(vg, LEN_X, IQ_HY, LEN_W, IQ_HH, sfs::SCREEN_PURP);
			int b = m->barSteps(), L = S().len;
			std::string t = L % b == 0 ? string::f("%d BAR%s", L / b, L == b ? "" : "S")
			                           : string::f("%d STEP%s", L, L == 1 ? "" : "S");
			text(vg, LEN_X + 0.5f * LEN_W, cy, t, sfs::SCREEN_TEXT);
		}
		std::string key = std::string(IQ_NOTE_NAME[m->root]) + " " + m->sc.longName() + "   " + IQ_METER[m->meter].name;
		std::string st = m->finished ? "FINISHED" : m->gathering ? (m->gathered ? "GATHERED" : "GATHERING") : "";
		text(vg, CNT_X - 3.f, cy, key, sfs::SCREEN_DIM, NVG_ALIGN_RIGHT);
		if (!st.empty()) text(vg, 87.5f, cy, st, sfs::SCREEN_HOT, NVG_ALIGN_LEFT);
		rect(vg, CNT_X, IQ_HY, CNT_W, IQ_HH, sfs::SCREEN_PURP);
		text(vg, CNT_X + 0.5f * CNT_W, cy, string::f("%d SEQUENCE%s", m->nSeq, m->nSeq == 1 ? "" : "S"), sfs::SCREEN_TEXT);
	}

	// how far player p is through its stay on the sequence it is on
	float through(int p, int at) const {
		const Incquencer::Run& r = module->run[p];
		float pass = (float)r.step / (float)std::max(1, module->seq[at].len);
		return module->rel(p) == IQ_CANON ? pass : clamp(((float)r.passes + pass) / module->need(p), 0.f, 1.f);
	}

	// The map in small: a cell for each sequence, and in it a line for each
	// player on that sequence, the lead's at the top.
	void drawStrip(NVGcontext* vg) {
		Incquencer* m = module;
		int N = m->count(), P = std::max(1, m->nPlay);
		float cw = IQ_XW / N, gap = std::min(0.4f, 0.12f * cw), w = cw - gap;
		for (int q = 0; q < N; q++)
			rect(vg, IQ_X0 + q * cw, IQ_TY, w, IQ_TH, sfs::SCREEN_PURP, 0.2f);
		float pitch = IQ_TH / std::max(P, 4), top = IQ_TY + 0.5f * (IQ_TH - P * pitch);
		for (int p = 0; p < m->nPlay; p++) {
			const Incquencer::Run& r = m->run[p];
			if (!r.on || r.out) continue;
			int at = m->seqOf(p);
			float x = IQ_X0 + at * cw, y = top + p * pitch + 0.06f, lh = pitch - 0.12f;
			rect(vg, x, y, w, lh, nvgTransRGBAf(colour(p), 0.4f), 0.f);
			if (!r.rest && !m->pl[p].mute) rect(vg, x, y, std::max(0.4f, w * through(p, at)), lh, colour(p), 0.f);
		}
		if (m->tab == IQT_SEQ) frame(vg, IQ_X0 + m->sel * cw - 0.1f, IQ_TY - 0.2f, w + 0.2f, IQ_TH + 0.4f, sfs::SCREEN_TEXT, 0.22f, 0.3f);
	}

	// Players down the side, the set across the top: where each player is, how
	// far through its stay, and who is waiting for whom.
	void drawMap(NVGcontext* vg) {
		Incquencer* m = module;
		int N = m->count();
		float cw = IQ_XW / N, gap = std::min(0.4f, 0.12f * cw), w = cw - gap;
		int every = cw >= 3.4f ? 1 : cw >= 2.f ? 2 : 4;
		for (int q = 0; q < N; q++)
			if (q % every == 0)
				text(vg, IQ_X0 + q * cw + 0.5f * w, IQ_MNUM, string::f("%d", q + 1), sfs::SCREEN_DIM);
		for (int p = 0; p < IQ_P; p++) {
			const Incquencer::Run& r = m->run[p];
			float y = IQ_MY + p * IQ_MP, cy = y + 0.5f * IQ_MH;
			bool in = p < m->nPlay;
			NVGcolor c = colour(p);
			text(vg, 4.6f, cy, string::f("%d", p + 1), !in ? sfs::SCREEN_PMID : m->pl[p].mute ? sfs::SCREEN_DIM : c,
			     NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
			if (!in) continue;
			int at = r.on && !r.out ? m->seqOf(p) : -1;
			for (int q = 0; q < N; q++)
				if (q != at) rect(vg, IQ_X0 + q * cw, y, w, IQ_MH, q < at ? nvgTransRGBAf(sfs::SCREEN_DEEP, 0.45f) : sfs::SCREEN_PURP, 0.2f);
			if (at < 0) continue;
			float x = IQ_X0 + at * cw;
			rect(vg, x, y, w, IQ_MH, nvgTransRGBAf(c, 0.35f), 0.2f);
			frame(vg, x + 0.12f, y + 0.12f, w - 0.24f, IQ_MH - 0.24f, c, 0.24f, 0.2f);
			if (!r.rest && !m->pl[p].mute) rect(vg, x, y, std::max(0.5f, w * through(p, at)), IQ_MH, c, 0.2f);
			// held: a bar across the way forward
			if (r.held) rect(vg, x + w - 0.45f, y - 0.1f, 0.6f, IQ_MH + 0.2f, sfs::SCREEN_TEXT, 0.f);
		}
	}

	void drawRoll(NVGcontext* vg) {
		Incquencer* m = module;
		const IqSeq& q = S();
		int n = rows(), base = m->rowBase, z = std::max(1, m->sc.size);
		float rh = rowH(), sw = stepW();
		int beat = IQ_METER[m->meter].beat, bar = m->barSteps();
		for (int k = 0; k < n; k++) {
			int d = base + k;
			int deg = ((d % z) + z) % z;
			float y = rowY(d);
			rect(vg, IQ_X0, y, IQ_XW, rh - 0.14f, deg == 0 ? sfs::SCREEN_PMID : sfs::SCREEN_PURP, 0.f);
			bool label = deg == 0 || (rh >= 1.8f && z <= 9);
			if (label) {
				float semi = m->sc.degree(d) + (float)m->root;
				int si = (int)std::floor(semi + 0.5f);
				std::string t = string::f("%s%d", IQ_NOTE_NAME[((si % 12) + 12) % 12], 4 + (int)std::floor(si / 12.f));
				text(vg, IQ_X0 - 0.9f, y + 0.5f * rh, t, deg == 0 ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM, NVG_ALIGN_RIGHT, std::min(1.9f, std::max(1.5f, rh * 1.15f)));
			}
		}
		rect(vg, IQ_X0, IQ_VY, IQ_XW, IQ_VH, sfs::SCREEN_PURP, 0.f);
		for (int i = 0; i <= q.len; i++) {
			bool B = i % bar == 0, T = i % beat == 0;
			if (!B && !T && sw < 1.5f) continue;
			float lw = B ? 0.32f : T ? 0.2f : 0.1f;
			rect(vg, IQ_X0 + i * sw - 0.5f * lw, IQ_RY, lw, IQ_VY + IQ_VH - IQ_RY, B ? sfs::SCREEN_DIM : nvgTransRGBAf(sfs::SCREEN_DIM, T ? 0.6f : 0.35f), 0.f);
		}
		// who is on this sequence, and where
		bool lit[IQ_MAXSTEP] = {};
		for (int p = m->nPlay - 1; p >= 0; p--) {
			const Incquencer::Run& r = m->run[p];
			if (!r.on || r.out || m->seqOf(p) != m->sel) continue;
			int st = clamp(r.step - 1, 0, q.len - 1);
			float x = IQ_X0 + st * sw;
			rect(vg, x, IQ_RY, std::max(0.5f, sw), IQ_RH, nvgTransRGBAf(colour(p), r.rest ? 0.08f : 0.2f), 0.f);
			rect(vg, x, IQ_RY, 0.35f, IQ_RH, colour(p), 0.f);
			if (!r.rest && !m->pl[p].mute) { int k = q.noteAt(st); if (k >= 0) lit[k] = true; }
		}
		int above = 0, below = 0;
		for (int i = 0; i < q.len; i++) {
			const IqStep& t = q.st[i];
			if (!t.len) continue;
			int d = iqDegree(t.pitch, m->sc);
			float x = IQ_X0 + i * sw, w = std::min((int)t.len, q.len - i) * sw;
			float g = std::min(0.3f, 0.15f * sw);
			NVGcolor c = lit[i] ? nvgRGB(0xFF, 0xFF, 0xFF) : nvgTransRGBAf(sfs::SCREEN_BLUE, 0.45f + 0.0055f * t.vel);
			if (d >= base + n) above++;
			else if (d < base) below++;
			else {
				rect(vg, x + 0.5f * g, rowY(d), w - g, rh - 0.14f, sfs::SCREEN_BG, 0.2f);
				rect(vg, x + 0.5f * g, rowY(d), w - g, rh - 0.14f, c, 0.2f);
			}
			float vh = IQ_VH * t.vel / 100.f;
			rect(vg, x + 0.5f * g, IQ_VY + IQ_VH - vh, std::min(w - g, std::max(0.7f, sw - g)), vh, lit[i] ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_BLUE, 0.f);
		}
		text(vg, IQ_X0 - 0.9f, IQ_VY + 0.5f * IQ_VH, "VEL", sfs::SCREEN_DIM, NVG_ALIGN_RIGHT);
		if (above) arrow(vg, 1.8f, IQ_RY + 1.2f, -1.f);
		if (below) arrow(vg, 1.8f, IQ_RY + IQ_RH - 1.2f, 1.f);
		if (q.empty()) text(vg, IQ_X0 + 0.5f * IQ_XW, IQ_RY + 0.5f * IQ_RH, "Click to add notes, drag right to lengthen them", sfs::SCREEN_TEXT, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
	}
	// notes lie beyond the rows on screen
	void arrow(NVGcontext* vg, float x, float y, float dir) {
		float k = s();
		nvgBeginPath(vg);
		nvgMoveTo(vg, (x - 0.9f) * k, (y - 0.5f * dir) * k);
		nvgLineTo(vg, (x + 0.9f) * k, (y - 0.5f * dir) * k);
		nvgLineTo(vg, x * k, (y + 0.8f * dir) * k);
		nvgClosePath(vg);
		nvgFillColor(vg, sfs::SCREEN_HOT);
		nvgFill(vg);
	}

	void drawPlayers(NVGcontext* vg) {
		Incquencer* m = module;
		for (int c = IQC_REL; c < IQC_N; c++)
			text(vg, IQ_COLS[c].x + 0.5f * IQ_COLS[c].w, IQ_PHEAD, IQ_COLS[c].name, sfs::SCREEN_DIM);
		text(vg, IQ_SAY_X, IQ_PHEAD, "THE LEAD", sfs::SCREEN_DIM, NVG_ALIGN_LEFT);
		for (int p = 0; p < IQ_P; p++) {
			float y = IQ_PY + p * IQ_PP, cy = y + 0.5f * IQ_PH;
			bool in = p < m->nPlay;
			bool mute = m->pl[p].mute;
			NVGcolor c = colour(p);
			rect(vg, IQ_COLS[0].x, y, IQ_COLS[0].w, IQ_PH, !in ? sfs::SCREEN_PURP : mute ? sfs::SCREEN_PMID : c);
			text(vg, IQ_COLS[0].x + 0.5f * IQ_COLS[0].w, cy, string::f("%d", p + 1), in && !mute ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_DIM, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
			NVGcolor ink = in ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM;
			for (int k = IQC_REL; k < IQC_N; k++) {
				bool used = cellUsed(p, k);
				rect(vg, IQ_COLS[k].x, y, IQ_COLS[k].w, IQ_PH, sfs::SCREEN_PURP);
				if (k == IQC_REL) text(vg, IQ_COLS[k].x + 0.5f * IQ_COLS[k].w, cy, cellText(p, k), p == 0 && in ? c : ink, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
				else if (used) text(vg, IQ_COLS[k].x + 0.5f * IQ_COLS[k].w, cy, cellText(p, k), ink, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
				else text(vg, IQ_COLS[k].x + 0.5f * IQ_COLS[k].w, cy, "-", sfs::SCREEN_PMID, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
			}
			if (p == 0) {
				for (int i = 0; i < 4; i++) {
					bool on = *priv(i);
					float x = IQ_PRIV_X + i * IQ_PRIV_P;
					rect(vg, x, y, IQ_PRIV_W, IQ_PH, on ? sfs::SCREEN_HOT : sfs::SCREEN_PURP);
					text(vg, x + 0.5f * IQ_PRIV_W, cy, IQ_PRIV_NAME[i], on ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_DIM);
				}
			}
			else text(vg, IQ_SAY_X, cy, say(p), in ? sfs::SCREEN_TEXT : sfs::SCREEN_PMID, NVG_ALIGN_LEFT, sfs::TYPE_SCREEN);
		}
	}
};

// ── the panel ───────────────────────────────────────────────────────────────
static const float IQ_PX[11] = {10.16f, 25.4f, 40.64f, 55.88f, 71.12f, 86.36f, 101.6f, 116.84f, 132.08f, 147.32f, 162.56f};
static const float IQ_YK = 91.44f, IQ_YC = 102.87f, IQ_YF = 119.38f;

struct IncquencerWidget : ModuleWidget {
	IncquencerDisplay* disp = nullptr;
	IncquencerWidget(Incquencer* module) {
		setModule(module);
		setPanel(sfs::themedPanel("incquencer"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("INCQUENCER");

		disp = new IncquencerDisplay();
		disp->module = module;
		disp->box.pos = mm2px(Vec(IQ_SX, IQ_SY));
		disp->box.size = mm2px(Vec(IQ_SW, IQ_SH));
		addChild(disp);

		static const char* const NAMES[11] = {"RUN", "RESET", "NEXT", "GATHER", "PLAYERS", "STAY", "VARY", "SPREAD", "REST", "ROOT", "SCALE"};
		for (int i = 0; i < 11; i++) {
			lbl->link(IQ_PX[i], IQ_YK, IQ_PX[i], IQ_YC);
			lbl->rogan(IQ_PX[i], IQ_YK, NAMES[i]);
		}
		lbl->divider(63.5f, 82.55f, 63.5f, 107.95f);
		lbl->divider(139.7f, 82.55f, 139.7f, 107.95f);

		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<GreenLight>>>(
			mm2px(Vec(IQ_PX[0], IQ_YK)), module, Incquencer::RUN_PARAM, Incquencer::RUN_LIGHT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(IQ_PX[1], IQ_YK)), module, Incquencer::RESET_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(IQ_PX[2], IQ_YK)), module, Incquencer::NEXT_PARAM));
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<WhiteLight>>>(
			mm2px(Vec(IQ_PX[3], IQ_YK)), module, Incquencer::GATHER_PARAM, Incquencer::GATHER_LIGHT));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[4], IQ_YK)), module, Incquencer::PLAYERS_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[5], IQ_YK)), module, Incquencer::STAY_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[6], IQ_YK)), module, Incquencer::VARY_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[7], IQ_YK)), module, Incquencer::SPREAD_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[8], IQ_YK)), module, Incquencer::REST_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[9], IQ_YK)), module, Incquencer::ROOT_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[10], IQ_YK)), module, Incquencer::SCALE_PARAM));

		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[0], IQ_YC)), module, Incquencer::RUN_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[1], IQ_YC)), module, Incquencer::RESET_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[2], IQ_YC)), module, Incquencer::NEXT_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[3], IQ_YC)), module, Incquencer::GATHER_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[4], IQ_YC)), module, Incquencer::PLAYERS_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[5], IQ_YC)), module, Incquencer::STAY_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[6], IQ_YC)), module, Incquencer::VARY_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[7], IQ_YC)), module, Incquencer::SPREAD_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[8], IQ_YC)), module, Incquencer::REST_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[9], IQ_YC)), module, Incquencer::ROOT_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[10], IQ_YC)), module, Incquencer::SCALE_INPUT));

		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[0], IQ_YF)), module, Incquencer::CLOCK_INPUT));
		lbl->jack(IQ_PX[0], IQ_YF, "CLOCK");
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[1], IQ_YF)), module, Incquencer::MUTE_INPUT));
		lbl->jack(IQ_PX[1], IQ_YF, "MUTE");

		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[5], IQ_YF)), module, Incquencer::VOCT_OUTPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[6], IQ_YF)), module, Incquencer::GATE_OUTPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[7], IQ_YF)), module, Incquencer::VEL_OUTPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[8], IQ_YF)), module, Incquencer::POS_OUTPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[9], IQ_YF)), module, Incquencer::MOVE_OUTPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[10], IQ_YF)), module, Incquencer::EOC_OUTPUT));
		static const char* const OUTS[6] = {"V/OCT", "GATE", "VEL", "POS", "MOVE", "EOC"};
		for (int i = 0; i < 6; i++) lbl->jackOnPlate(IQ_PX[5 + i], IQ_YF, OUTS[i]);
	}

	void onPathDrop(const PathDropEvent& e) override {
		Incquencer* m = dynamic_cast<Incquencer*>(module);
		if (m && iqDropped(m, e.paths)) { e.consume(this); return; }
		ModuleWidget::onPathDrop(e);
	}

	void appendContextMenu(Menu* menu) override {
		Incquencer* m = dynamic_cast<Incquencer*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		IncquencerDisplay* d = disp;
		menu->addChild(createMenuItem("Import a MIDI file...", "", [=]() { d->ask = 1; }));
		menu->addChild(createMenuItem("Import a folder of MIDI files, a sequence each...", "", [=]() { d->ask = 2; }));
		menu->addChild(createSubmenuItem("Sequences", "", [=](ui::Menu* sm) {
			for (int n : {8, 16, 24, 32, 53})
				sm->addChild(createMenuItem(string::f("Generate %d new sequences", n), "", [=]() { iqEdit(m, "generate sequences", [=]() { m->generateSet(random::u32(), n); m->sel = 0; }); }));
			sm->addChild(createMenuLabel("In the scale in force, or major when that has more than 9 notes"));
			sm->addChild(new MenuSeparator);
			sm->addChild(createMenuItem("The sixteen a new module holds", "", [=]() { iqEdit(m, "starting set", [=]() { m->starter(); m->meter = 2; m->sel = 0; }); }));
			sm->addChild(createMenuItem("Clear every sequence", "", [=]() { iqEdit(m, "clear sequences", [=]() { for (int i = 0; i < IQ_MAXSEQ; i++) m->seq[i].clear(); }); }));
		}));
		menu->addChild(createSubmenuItem("Set every player's relation", "", [=](ui::Menu* sm) {
			static const char* const E[6] = {
				"Everyone free",
				"A line: each stays 1 sequence behind the one before",
				"A chain: each moves on 1 pass after the one before",
				"A canon: each plays what the one before played 2 beats ago",
				"Pairs: two on each sequence, an octave apart",
				"One sequence at three speeds: x1, half and double"};
			for (int i = 0; i < 6; i++) sm->addChild(createMenuItem(E[i], "", [=]() { iqEdit(m, "set relations", [=]() { m->ensemble(i); }); }));
		}));
		std::vector<std::string> meters;
		for (int i = 0; i < IQ_NMETER; i++) meters.push_back(IQ_METER[i].name);
		menu->addChild(createIndexSubmenuItem("Time signature", meters,
			[=]() { return m->meter; }, [=](size_t i) { m->setMeter((int)i); }));
		menu->addChild(createIndexSubmenuItem("A sequence's length is set in", {"Bars", "Beats", "Steps"},
			[=]() { return m->lenUnit; }, [=](size_t i) { m->lenUnit = (int)i; }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Players come in",
			{"All together", "One at a time, a bar apart", "One at a time, 2 bars apart", "One at a time, 4 bars apart",
			 "One at a time, 8 bars apart", "At random within 8 bars"},
			[=]() { return m->entry; }, [=](size_t i) { m->entry = (int)i; }));
		menu->addChild(createIndexSubmenuItem("At the last sequence",
			{"Wait for everyone, then start again together", "Go round without waiting", "Stay on it",
			 "Wait for everyone, then each player stops"},
			[=]() { return m->endMode; }, [=](size_t i) { m->endMode = (int)i; }));
		menu->addChild(createIndexSubmenuItem("After a reset", {"New random choices", "The same choices again"},
			[=]() { return m->sameChoices ? 1 : 0; }, [=](size_t i) { m->sameChoices = i == 1; }));
		menu->addChild(createMenuItem("Start again with new random choices", "", [=]() { m->seedReq = true; }));
		menu->addChild(createBoolPtrMenuItem("Reset when RUN starts", "", &m->resetOnRun));
		menu->addChild(new MenuSeparator);
		sfs::addPulseWidthMenu(menu, &m->gateLen, "Gate length (a share is of the note's own length)", true);
		sfs::rootCvMenu(menu, m, Incquencer::ROOT_INPUT, m->rootCvMode);
		menu->addChild(createBoolPtrMenuItem("Screen follows the lead", "", &m->viewFollow));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Click a column of the map to edit that sequence, right-click it for its menu"));
		menu->addChild(createMenuLabel("Click to add a note, drag it to move it, drag its right end to lengthen it, click it to delete it"));
		menu->addChild(createMenuLabel("Drag the note names to scroll; drag SEQUENCES and BARS up and down"));
		menu->addChild(createMenuLabel("MIDI files can also be dropped on the module"));
	}
};

Model* modelIncquencer = createModel<Incquencer, IncquencerWidget>("Incquencer");
