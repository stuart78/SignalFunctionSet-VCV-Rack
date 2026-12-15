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
// Incquencer: one numbered set of short sequences, and up to eight channels that
// each work through it at their own pace, after the way Terry Riley's "In C"
// is performed. Channel 1 is the lead. docs/incquencer-design.md has the
// reasoning; the rules in short:
//
//   A channel repeats the sequence it is on and decides whether to move to the
//   next one only at the end of a pass through it.
//   Each sequence says how many times it is played. FOLLOW at its centre keeps
//   to that; to the left channels move on early, to the right they stay longer,
//   each by an amount drawn for that stay, up to 4 times either way. SPREAD is
//   the greatest distance between the channel at the front and the one at the
//   back.
//   Each channel can also be tied to a lower-numbered one (BEHIND, AHEAD,
//   FOLLOW, TOGETHER, APART, CANON). Lower numbers only, so there is never a
//   circle of channels waiting for each other, and going through the channels in
//   order is enough to settle who moves.
//
// Every random choice is a hash of (seed, channel, pass), so a run can be
// repeated exactly from its seed.
// ─────────────────────────────────────────────────────────────────────────────

static const int IQ_P = 8;             // channels
static const int IQ_MAXSEQ = 64;       // sequences in the set
static const int IQ_MAXBARS = 8;
static const int IQ_MAXSTEP = IQ_MAXBARS * 20;   // 8 bars of 5/4 in sixteenths
static const int IQ_MAXREPS = 64;     // times a sequence is played
static const int IQ_RING = 256;        // half steps of history, for CANON
static const int IQ_MAXBY = 16;

enum IqRel { IQ_FREE, IQ_BEHIND, IQ_AHEAD, IQ_FOLLOW, IQ_TOGETHER, IQ_APART, IQ_CANON, IQ_NREL };
static const char* const IQ_REL_NAME[IQ_NREL] = {"IN ITS OWN TIME", "STAYS BEHIND", "STAYS AHEAD OF", "MOVES AFTER", "MOVES WITH", "KEEPS APART FROM", "COPIES"};
static const char* const IQ_REL_LONG[IQ_NREL] = {
	"In its own time",
	"Stays behind another channel, by a number of sequences",
	"Stays ahead of another channel, by a number of sequences",
	"Moves on after another channel does, by a number of passes",
	"Moves with another channel: always on the same sequence",
	"Keeps apart from another channel, by a number of sequences",
	"Copies another channel, a number of beats later"};

static const int IQ_NPACE = 9;
static const float IQ_PACE[IQ_NPACE] = {0.25f, 1.f / 3.f, 0.5f, 2.f / 3.f, 1.f, 1.5f, 2.f, 3.f, 4.f};
static const char* const IQ_PACE_NAME[IQ_NPACE] = {"x1/4", "x1/3", "x1/2", "x2/3", "x1", "x1.5", "x2", "x3", "x4"};
static const int IQ_NSPEED = 4;
static const int IQ_SPEED_DIV[IQ_NSPEED] = {8, 4, 2, 1};   // half steps of the clock to a step of the sequence
static const char* const IQ_SPEED_NAME[IQ_NSPEED] = {"x1/4", "x1/2", "x1", "x2"};

struct IqMeter { const char* name; int steps; int beat; };
static const int IQ_NMETER = 6;
static const IqMeter IQ_METER[IQ_NMETER] = {
	{"2/4", 8, 4}, {"3/4", 12, 4}, {"4/4", 16, 4}, {"5/4", 20, 4}, {"6/8", 12, 6}, {"7/8", 14, 2}};

enum IqEnd { IQ_END_TOGETHER, IQ_END_ROUND, IQ_END_STAY, IQ_END_STOP, IQ_END_EACH, IQ_NEND };
static const char* const IQ_NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

static inline uint32_t iqMix(uint32_t h) {
	h ^= h >> 16; h *= 0x7feb352du;
	h ^= h >> 15; h *= 0x846ca68bu;
	h ^= h >> 16;
	return h;
}
static inline float iqDraw(uint32_t seed, int channel, uint32_t count, int kind) {
	uint32_t h = iqMix(seed ^ 0x9E3779B9u);
	h = iqMix(h ^ ((uint32_t)channel * 0x85EBCA6Bu + (uint32_t)kind * 0xC2B2AE35u));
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
	int reps = 0;           // times through before moving on; 0: as many as make 8 bars
	IqStep st[IQ_MAXSTEP];

	int times(int barSteps) const {
		return reps > 0 ? reps : clamp((int)std::round(8.f * barSteps / std::max(1, len)), 1, IQ_MAXREPS);
	}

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

struct IqChannel {
	int rel = IQ_FREE;
	int to = 0;             // a lower-numbered channel
	int by = 1;
	int pace = 4;
	int oct = 0;
	int speed = 2;
	int gate = sfs::PW_100; // how long its gates are: a share of each note, or a trigger
	bool on = false;        // takes part; off, it has no place in the set
	bool mute = false;      // silent, but still moving through the set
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

static const float IQ_DETENT = 0.03f;    // FOLLOW this near its centre is at its centre
// FOLLOW says what it does to a count rather than a percentage.
static std::string iqFollowText(float v) {
	float k = std::pow(4.f, std::fabs(v));
	if (std::fabs(v) < IQ_DETENT) return "each sequence is played exactly its count";
	return v > 0.f ? string::f("channels stay longer, up to %.1fx a sequence's count", k)
	               : string::f("channels move on early, after as few as %.2gx a sequence's count", 1.f / k);
}
struct IqFollowQ : ParamQuantity {
	std::string getDisplayValueString() override { return iqFollowText(getValue()); }
	std::string getString() override { return "Follow: " + getDisplayValueString(); }
};

enum IqTab { IQT_SEQ, IQT_CH, IQT_MAP, IQT_N };                       // saved by number

// ── the module ──────────────────────────────────────────────────────────────
struct Incquencer : Module {
	enum ParamId {
		RUN_PARAM, RESET_PARAM, NEXT_PARAM, GATHER_PARAM,
		PLAYERS_PARAM /*retired*/, STAY_PARAM, VARY_PARAM /*retired*/, SPREAD_PARAM, REST_PARAM,
		ROOT_PARAM, SCALE_PARAM, PARAMS_LEN
	};
	enum InputId {
		CLOCK_INPUT, RUN_INPUT, RESET_INPUT, NEXT_INPUT, GATHER_INPUT,
		PLAYERS_INPUT /*retired*/, STAY_INPUT, VARY_INPUT /*retired*/, SPREAD_INPUT, REST_INPUT,
		ROOT_INPUT, SCALE_INPUT, MUTE_INPUT, INPUTS_LEN
	};
	enum OutputId { VOCT_OUTPUT, GATE_OUTPUT, VEL_OUTPUT, POS_OUTPUT, MOVE_OUTPUT, EOC_OUTPUT, OUTPUTS_LEN };
	enum LightId { RUN_LIGHT, GATHER_LIGHT, LIGHTS_LEN };

	// what the user wrote
	IqSeq seq[IQ_MAXSEQ];
	int nSeq = IQ_NSTARTER;
	IqChannel pl[IQ_P];
	int meter = 2;
	int endMode = IQ_END_TOGETHER;
	int entry = 0;                 // how channels come in: IQ_ENTRY
	bool leadNoPass = true;        // the lead's privileges
	bool leadFreeSpread = false;
	bool leadNoRest = true;
	bool leadOnNext = false;
	bool sameChoices = false;      // a reset repeats the run instead of drawing a new one
	bool resetOnRun = false;
	int rootCvMode = sfs::ROOT_CV_VOCT;
	uint32_t seed = 1;

	// the screen
	int tab = IQT_MAP, sel = 0, lenUnit = 0, rowBase = 0;
	bool centre = true;           // nobody has scrolled yet: put the notes in the middle
	bool viewFollow = false;

	// ── where everyone is ───────────────────────────────────────────────
	struct Run {
		bool on = false;        // has come in
		bool out = false;       // has finished and left ("Each channel stops")
		bool done = false;      // has finished its stay on the last sequence
		bool rest = false;      // sitting this pass out
		bool held = false;      // wanted to move on and was not allowed to
		bool next = false;      // told to move on
		int cue = -1;           // told to go to a sequence
		int64_t pos = 0;        // sequences moved through, counting laps
		int step = 0, cd = 0, div = 2;
		bool fresh = true;      // no pass played yet since coming in
		int passes = 0;         // finished on this sequence
		int lag = 0;            // FOLLOW: passes since the other channel moved
		uint32_t count = 0;     // passes in all, for the draws
		float u = 0.f;          // this stay's draw, 0..1: how much of FOLLOW it gets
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
	int nPlay = 4;                 // the highest channel that is on
	float follow = 0.5f, restP = 0.f;
	int spread = 3;
	int root = 0;
	sfs::BusScale sc;

	double period = 0.125, sinceEdge = 0.0;
	bool periodValid = false, oddDone = true, skipMeasure = true, wasRunning = false, silent = false;
	int64_t now = 0;
	std::atomic<int> cueReq{-1};   // sequence | channel mask << 8, from the screen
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
		configSwitch(GATHER_PARAM, 0.f, 1.f, 0.f, "Gather (every channel moves up to the one at the front)", {"Off", "On"});
		configParam(PLAYERS_PARAM, 1.f, (float)IQ_P, 4.f, "Channels (retired)");
		configParam<IqFollowQ>(STAY_PARAM, -1.f, 1.f, 0.5f, "Follow");
		configParam(VARY_PARAM, 0.f, 1.f, 0.5f, "Vary (retired)");
		configParam(SPREAD_PARAM, 0.f, 8.f, 3.f, "Spread (most sequences between the front and the back)");
		paramQuantities[SPREAD_PARAM]->snapEnabled = true;
		configParam(REST_PARAM, 0.f, 1.f, 0.1f, "Rest (chance a channel is silent for a pass)", "%", 0.f, 100.f);
		configSwitch(ROOT_PARAM, 0.f, 11.f, 0.f, "Root", {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"});
		std::vector<std::string> names;
		for (int i = 0; i < sfs::NUM_SCALES; i++) names.push_back(sfs::SCALES[i].longName);
		configSwitch(SCALE_PARAM, 0.f, (float)(sfs::NUM_SCALES - 1), 0.f, "Scale", names);
		configInput(CLOCK_INPUT, "Clock (one pulse per sixteenth)");
		configInput(RUN_INPUT, "Run gate (overrides the RUN button when patched)");
		configInput(RESET_INPUT, "Reset");
		configInput(NEXT_INPUT, "Next (polyphonic: cable channel N moves channel N on at the end of its pass)");
		configInput(GATHER_INPUT, "Gather gate (on while high)");
		configInput(PLAYERS_INPUT, "(retired)");
		configInput(STAY_INPUT, "Follow CV (5V = from the centre to either end)");
		configInput(VARY_INPUT, "(retired)");
		configInput(SPREAD_INPUT, "Spread CV (1V per sequence)");
		configInput(REST_INPUT, "Rest CV (10% per volt)");
		configInput(ROOT_INPUT, sfs::rootCvName(rootCvMode));
		configInput(SCALE_INPUT, "Scale CV (1V per scale, or Key's scale bus)");
		configInput(MUTE_INPUT, "Mute (polyphonic: cable channel N mutes channel N; a mono cable mutes all of them)");
		configOutput(VOCT_OUTPUT, "Pitch (polyphonic, 1V/oct)");
		configOutput(GATE_OUTPUT, "Gate (polyphonic)");
		configOutput(VEL_OUTPUT, "Velocity (polyphonic, 0-10V)");
		configOutput(POS_OUTPUT, "Position (polyphonic; 0V on the first sequence, 10V on the last)");
		configOutput(MOVE_OUTPUT, "Move (polyphonic; a trigger when a channel changes sequence)");
		configOutput(EOC_OUTPUT, "End of cycle (every channel has finished the last sequence)");
		sfs::busScaleFromIndex(0, sc);
		starter();
		defaultChannels();
		seed = random::u32();
		rightExpander.producerMessage = new IncquencerMessage();
		rightExpander.consumerMessage = new IncquencerMessage();
	}
	~Incquencer() override {
		delete (IncquencerMessage*)rightExpander.producerMessage;
		delete (IncquencerMessage*)rightExpander.consumerMessage;
	}

	void defaultChannels() { for (int p = 0; p < IQ_P; p++) { pl[p] = IqChannel(); pl[p].on = p < 4; } }
	void starter() {
		for (int i = 0; i < IQ_MAXSEQ; i++) { seq[i] = IqSeq(); }
		for (int i = 0; i < IQ_NSTARTER; i++) iqParse(seq[i], IQ_STARTER[i].bars * 16, IQ_STARTER[i].notes);
		nSeq = IQ_NSTARTER;
	}

	void onReset() override {
		meter = 2; endMode = IQ_END_TOGETHER; entry = 0;
		leadNoPass = true; leadFreeSpread = false; leadNoRest = true; leadOnNext = false;
		sameChoices = false; resetOnRun = false;
		tab = IQT_MAP; sel = 0; lenUnit = 0; rowBase = 0; centre = true; viewFollow = false;
		starter();
		defaultChannels();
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
	bool stops() const { return endMode == IQ_END_STOP || endMode == IQ_END_EACH; }
	int seqOf(int p) const { return (int)(run[p].pos % count()); }
	static int entryGap(int entry) { static const int B[6] = {0, 1, 2, 4, 8, 0}; return B[clamp(entry, 0, 5)]; }

	// SPREAD at 0 puts everyone on the lead's sequence, whatever their own
	// relation says, except a channel in canon, who has no position of its own.
	int rel(int p) const {
		if (p == 0) return IQ_FREE;
		int r = pl[p].rel;
		if (r == IQ_CANON) return r;
		if (spread == 0) return IQ_TOGETHER;
		return r;
	}
	int first() const { for (int p = 0; p < IQ_P; p++) if (pl[p].on) return p; return 0; }
	int to(int p) const { return (spread == 0 && pl[p].rel != IQ_CANON) ? std::min(first(), p) : clamp(pl[p].to, 0, std::max(0, p - 1)); }

	// Passes a channel makes on sequence q before it is ready to move on: the
	// number the sequence says, times the channel's own REPEATS, and then FOLLOW:
	// exactly that at its centre, fewer to the left and more to the right, by a
	// share of the knob drawn for each stay. A channel at x2 makes twice as many
	// passes, so that it stays as long as the others.
	int need(int p, int q) const {
		const Run& r = run[p];
		float want = seq[q].times(barSteps()) * IQ_PACE[clamp(pl[p].pace, 0, IQ_NPACE - 1)] * 2.f / std::max(1, r.div);
		return std::max(1, (int)std::round(want * std::pow(4.f, follow * r.u)));
	}
	int need(int p) const { return need(p, seqOf(p)); }

	// Is channel p kept from moving on by its own relation, or by the lead?
	// Someone held this way does not hold up the others through SPREAD, or a
	// channel told to stay five behind would stop everybody at SPREAD 3.
	bool capped(int p) const {
		if (p == 0) return false;
		const Run& r = run[p];
		int k = rel(p), t = to(p);
		const Run& o = run[t];
		int64_t last = count() - 1;
		// once the other channel is on the last sequence there is nowhere further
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
		r.u = iqDraw(seed, p, r.count, 1);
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
		sfs::firePulse(gate[p], pl[p].gate, (float)(n * div * 0.5 * period));
	}

	int64_t front() const { int64_t lo, hi; range(lo, hi); return hi == INT64_MIN ? 0 : hi; }

	// Half a step of the clock: x2 channels land on every one, the others on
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

		// the menu's way of ending was changed after some had stopped
		if (!stops())
			for (int p = 0; p < IQ_P; p++)
				if (run[p].out) { run[p].out = false; run[p].step = IQ_MAXSTEP; run[p].cd = 1; finished = false; }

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

		// coming in, on a bar line, where the channel furthest back is
		int bar2 = 2 * barSteps();
		if (h % bar2 == 0) {
			int bar = (int)(h / bar2), turn = 0;
			for (int p = 0; p < nPlay; p++) {
				if (!pl[p].on) continue;
				Run& r = run[p];
				int at = turn * entryGap(entry);
				if (entry == 5) at = turn == 0 ? 0 : (int)(iqDraw(seed, p, 0, 3) * 9.f);
				turn++;
				if (r.on || (finished && stops())) continue;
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
				// a channel coming back from x2 waits for the clock's own step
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
			// out at the end of a pass: each as it finishes, or once the last one
			// has got there
			if (stops() && any && (arrived || endMode == IQ_END_EACH)) {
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

	// the cables carry channels up to the highest one that is on; one switched
	// off comes back in as a new one would
	void countOn() {
		nPlay = 1;
		for (int p = 0; p < IQ_P; p++) {
			if (pl[p].on) nPlay = p + 1;
			else if (run[p].on) { run[p] = Run(); gate[p].reset(); }
		}
	}
	void readKnobs() {
		countOn();
		follow = clamp(params[STAY_PARAM].getValue() + 0.2f * inputs[STAY_INPUT].getVoltage(), -1.f, 1.f);
		if (std::fabs(follow) < IQ_DETENT) follow = 0.f;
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
			bool in = pl[p].on;
			float v[IQO_NCOL] = {};
			v[IQO_VOCT] = vOut[p];
			v[IQO_VEL] = velOut[p];
			if (in) {
				v[IQO_GATE] = g && !muted(p) ? 10.f : 0.f;
				v[IQO_POS] = N > 1 ? 10.f * (float)seqOf(p) / (float)(N - 1) : 0.f;
				v[IQO_MOVE] = mv ? 10.f : 0.f;
			}
			for (int c = 0; p < nPlay && c < IQO_NCOL; c++) outputs[VOCT_OUTPUT + c].setVoltage(v[c], p);
			if (msg) for (int c = 0; c < IQO_NCOL; c++) msg->v[c][p] = v[c];
		}
		if (msg) rightExpander.requestMessageFlip();
		outputs[EOC_OUTPUT].setVoltage(eocPulse.process(dt) ? 10.f : 0.f);
		if ((now & 63) == 0) {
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
	// out of another is what lets channels on different ones sound together.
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
				for (int i = 0; i < IQ_MAXSEQ; i++) { seq[i] = IqSeq(); }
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

	// ── ensembles: every channel's relation at once ──────────────────────
	void ensemble(int e) {
		for (int p = 0; p < IQ_P; p++) {
			IqChannel& k = pl[p];
			bool m = k.mute, on = k.on;
			int g = k.gate;
			k = IqChannel();
			k.mute = m; k.on = on; k.gate = g;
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
			if (seq[i].reps) json_object_set_new(q, "times", json_integer(seq[i].reps));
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
			json_object_set_new(k, "gate", json_integer(pl[p].gate));
			json_object_set_new(k, "on", json_boolean(pl[p].on));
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
			for (int i = 0; i < IQ_MAXSEQ; i++) { seq[i] = IqSeq(); }
			for (int i = 0; i < std::min(IQ_MAXSEQ, (int)json_array_size(qs)); i++) {
				json_t* q = json_array_get(qs, i);
				seq[i].len = gi(q, "len", 16, 1, IQ_MAXSTEP);
				seq[i].reps = gi(q, "times", 0, 0, IQ_MAXREPS);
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
				// one length for every channel, in a patch from before they had their own
				pl[p].gate = gi(k, "gate", gi(r, "gateLen", sfs::PW_100, 0, sfs::NUM_PULSE_WIDTHS - 1), 0, sfs::NUM_PULSE_WIDTHS - 1);
				// saved when a knob said how many: that many, from the first
				pl[p].on = gb(k, "on", p < (int)std::round(params[PLAYERS_PARAM].getValue()));
				pl[p].mute = gb(k, "mute", false);
			}
		meter = gi(r, "meter", 2, 0, IQ_NMETER - 1);
		endMode = gi(r, "end", 0, 0, IQ_NEND - 1);
		entry = gi(r, "entry", 0, 0, 5);
		leadNoPass = gb(r, "leadNoPass", true);
		leadFreeSpread = gb(r, "leadFreeSpread", false);
		leadNoRest = gb(r, "leadNoRest", true);
		leadOnNext = gb(r, "leadOnNext", false);
		sameChoices = gb(r, "sameChoices", false);
		resetOnRun = gb(r, "resetOnRun", false);
		if (json_t* v = json_object_get(r, "seed")) seed = (uint32_t)json_integer_value(v);
		tab = gi(r, "tab", IQT_MAP, 0, IQT_N - 1);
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
static const float IQ_TY = 6.6f, IQ_TH = 8.f, IQ_TN = 5.2f;           // the strip over the roll: notes above, channels below
static const float IQ_MNUM = 8.3f, IQ_MT = 9.9f, IQ_MTH = 5.f;        // the arrangement: numbers, notes, and
static const float IQ_MY = 15.9f, IQ_MP = 6.42f, IQ_MH = 5.9f;        // a row for each channel
static const float IQ_RY = 15.6f, IQ_RH = 40.6f;                      // the piano roll
static const float IQ_VY = 57.4f, IQ_VH = 9.5f;                       // velocity
static const float IQ_PHEAD = 8.4f, IQ_PY = 10.3f, IQ_PP = 5.85f, IQ_PH = 5.3f;    // the channels
static const float IQ_LY = 58.2f, IQ_LH = 4.4f, IQ_HELP = 65.6f;      // the lead's switches, and a line of help
struct IqCol { float x, w; const char* name; };
enum { IQC_NUM, IQC_REL, IQC_TO, IQC_BY, IQC_PACE, IQC_SPEED, IQC_OCT, IQC_GATE, IQC_NOW, IQC_N };
static const IqCol IQ_COLS[IQC_N] = {
	{1.5f, 9.6f, "CHANNEL"}, {11.8f, 26.4f, "HOW IT MOVES ON"}, {38.9f, 20.6f, "WHICH CHANNEL"}, {60.2f, 24.4f, "BY"},
	{85.3f, 13.f, "REPEATS"}, {99.f, 13.f, "SPEED"}, {112.7f, 11.4f, "OCTAVE"}, {124.8f, 13.6f, "GATE"}, {139.1f, 22.f, "NOW"}};
// gate lengths from the shortest up, and what a cell calls them
static int iqGateAt(int idx) {
	for (int i = 0; i < sfs::NUM_PULSE_WIDTHS; i++) if (sfs::PULSE_MENU_ORDER[i] == idx) return i;
	return sfs::NUM_PULSE_WIDTHS - 1;
}
static std::string iqGateText(int idx) {
	idx = clamp(idx, 0, sfs::NUM_PULSE_WIDTHS - 1);
	return sfs::pulseIsDuty(idx) ? string::f("%.3g%%", 100.f * sfs::PULSE_DUTIES[idx]) : string::f("%.3g ms", 1000.f * sfs::PULSE_WIDTHS[idx]);
}
static const float IQ_CARROW = 3.4f;       // the part of a cell at either end that is its arrow
static const float IQ_REPS_X = 104.5f;     // the PLAY N TIMES slider in the header
static const float IQ_PRIV_X = 17.5f, IQ_PRIV_P = 36.f, IQ_PRIV_W = 35.2f;
static const char* const IQ_PRIV_NAME[4] = {"NO CHANNEL PASSES IT", "IGNORES SPREAD", "NEVER RESTS", "MOVES ONLY ON NEXT"};
static const char* const IQ_PRIV_HELP[4] = {
	"On: no channel goes past the lead's sequence, except one set to stay ahead of it",
	"On: the lead moves on even when that puts it more than SPREAD ahead of the last channel",
	"On: REST never silences the lead",
	"On: the lead stays where it is until NEXT is pressed or triggered"};

static IqSeq& iqClip() { static IqSeq c; return c; }
static bool& iqClipSet() { static bool b = false; return b; }

static Incquencer* incquencerPreview() {
	Incquencer* m = new Incquencer();
	for (int p = 0; p < 6; p++) m->pl[p].on = true;
	for (int i = 0; i < IQ_MAXSEQ; i++) m->seq[i].reps = std::max(1, (int)std::round(4.f * m->barSteps() / m->seq[i].len));
	m->params[Incquencer::SPREAD_PARAM].setValue(5.f);
	m->params[Incquencer::STAY_PARAM].setValue(1.f);
	m->readKnobs();
	m->seed = 13;
	// the engine's own half steps, with no audio between them
	for (int i = 0; i < 2 * 16 * 36 + 11; i++) m->halfTick();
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
	enum Drag { D_NONE, D_COUNT, D_LEN, D_REPS, D_SCROLL, D_NOTE, D_MOVE, D_SIZE, D_VEL, D_CELL, D_MAP };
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
	static float tabX(int t) { return t == IQT_MAP ? 1.5f : t == IQT_SEQ ? 19.5f : 33.f; }
	static float tabW(int t) { return t == IQT_MAP ? 17.4f : 12.9f; }
	// The two sliders: a line with a handle, and an arrow at either end for one
	// more or one fewer.
	struct Slider { float x, w; int lo, hi; float v; };
	static constexpr float ARROW = 2.5f;          // from the end of the line to the middle of its arrow
	Slider lenSlider() {
		return {67.f, 14.f, 1, IQ_MAXBARS * module->barSteps() / unit(), (float)S().len / unit()};
	}
	Slider repsSlider() { return {IQ_REPS_X, 14.f, 1, IQ_MAXREPS, (float)S().times(module->barSteps())}; }
	Slider cntSlider() { return {141.f, 17.f, 1, IQ_MAXSEQ, (float)module->nSeq}; }
	Slider sliderOf(int d) { return d == D_LEN ? lenSlider() : d == D_REPS ? repsSlider() : cntSlider(); }
	static float slideX(const Slider& l) { return l.x + l.w * clamp((l.v - l.lo) / std::max(1, l.hi - l.lo), 0.f, 1.f); }
	static int slideV(const Slider& l, float x) {
		return clamp((int)std::round(l.lo + (x - l.x) / l.w * (l.hi - l.lo)), l.lo, l.hi);
	}
	void slideSet(int d, int v) {
		Incquencer* m = module;
		if (d == D_LEN) S().setLen(v * unit());
		else if (d == D_REPS) S().reps = v;
		else { m->nSeq = v; m->sel = clamp(m->sel, 0, m->nSeq - 1); }
	}
	// -1 and 1 the arrows, 2 the line, 0 neither
	static int slideHit(const Slider& l, Vec p) {
		if (!in(p, l.x - ARROW - 1.3f, IQ_HY, l.w + 2.f * ARROW + 2.6f, IQ_HH)) return 0;
		return p.x < l.x - 1.2f ? -1 : p.x >= l.x + l.w + 1.2f ? 1 : 2;
	}
	bool slidePress(const Slider& l, Vec p, int d) {
		int hit = slideHit(l, p);
		if (!hit) return false;
		drag = (Drag)d;
		grab = NAN;
		if (hit != 2) {                           // one more or fewer; a length between two goes to the next
			int v = hit > 0 ? (int)std::floor(l.v + 1e-3f) + 1 : (int)std::ceil(l.v - 1e-3f) - 1;
			slideSet(d, clamp(v, l.lo, l.hi));
			return true;
		}
		grab = slideX(l) - p.x;
		// a press away from the handle brings it there
		if (std::fabs(grab) > 1.3f) { grab = 0.f; slideSet(d, slideV(l, p.x)); }
		return true;
	}
	float grab = 0.f;             // the handle from the pointer; NAN while an arrow is held
	Vec mouse = Vec(-1.f, -1.f);
	void onHover(const HoverEvent& e) override { mouse = e.pos.div(s()); OpaqueWidget::onHover(e); }
	void onLeave(const LeaveEvent& e) override { mouse = Vec(-1.f, -1.f); OpaqueWidget::onLeave(e); }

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
		if (module->tab == IQT_CH) return -1;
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
		menu->addChild(createMenuItem("Every channel goes to this sequence", "at the end of a pass", [=]() { m->cueReq = q | 0xFF00; }));
		menu->addChild(createSubmenuItem("One channel goes to this sequence", "", [=](ui::Menu* sm) {
			for (int p = 0; p < IQ_P; p++) if (m->pl[p].on)
				sm->addChild(createMenuItem(string::f("Channel %d", p + 1), "", [=]() { m->cueReq = q | (1 << (8 + p)); }));
		}));
	}

	// every value a cell can have
	void cellMenu(int p, int c) {
		Incquencer* m = module;
		ui::Menu* menu = createMenu();
		menu->addChild(createMenuLabel(c == IQC_REL ? string::f("How channel %d moves on", p + 1)
			: string::f("Channel %d: %s", p + 1, string::lowercase(IQ_COLS[c].name).c_str())));
		if (c == IQC_REL) {
			for (int r = 0; r < IQ_NREL; r++)
				menu->addChild(createCheckMenuItem(IQ_REL_LONG[r], "",
					[=]() { return m->pl[p].rel == r; }, [=]() { iqEdit(m, "set relation", [=]() { m->pl[p].rel = r; }); }));
			return;
		}
		int lo, hi;
		cellRange(p, c, lo, hi);
		int d = c == IQC_OCT ? -1 : 1;            // the highest octave at the top
		for (int v = d < 0 ? hi : lo; v >= lo && v <= hi; v += d)
			menu->addChild(createCheckMenuItem(cellText(p, c, v), "",
				[=]() { return cellGet(p, c) == v; }, [=]() { iqEdit(m, "set channel", [=]() { cellSet(p, c, v); }); }));
	}
	void channelMenu(int p) {
		Incquencer* m = module;
		ui::Menu* menu = createMenu();
		menu->addChild(createMenuLabel(string::f("Channel %d", p + 1)));
		menu->addChild(createBoolPtrMenuItem("On", "", &m->pl[p].on));
		menu->addChild(createBoolPtrMenuItem("Muted (silent, but still moves through the set)", "", &m->pl[p].mute));
	}

	// ── channels: one value a cell, dragged up and down ──────────────────
	int cellGet(int p, int c) {
		const IqChannel& k = module->pl[p];
		switch (c) {
			case IQC_TO: return k.to; case IQC_BY: return k.by; case IQC_PACE: return k.pace;
			case IQC_SPEED: return k.speed; case IQC_OCT: return k.oct;
			case IQC_GATE: return iqGateAt(k.gate);
		}
		return 0;
	}
	void cellRange(int p, int c, int& lo, int& hi) const {
		lo = 0; hi = 0;
		switch (c) {
			case IQC_TO: hi = std::max(0, p - 1); break;
			case IQC_BY: hi = IQ_MAXBY; break;
			case IQC_PACE: hi = IQ_NPACE - 1; break;
			case IQC_SPEED: hi = IQ_NSPEED - 1; break;
			case IQC_OCT: lo = -3; hi = 3; break;
			case IQC_GATE: hi = sfs::NUM_PULSE_WIDTHS - 1; break;
		}
	}
	void cellSet(int p, int c, int v) {
		IqChannel& k = module->pl[p];
		int lo, hi;
		cellRange(p, c, lo, hi);
		v = clamp(v, lo, hi);
		switch (c) {
			case IQC_TO: k.to = v; break;
			case IQC_BY: k.by = v; break;
			case IQC_PACE: k.pace = v; break;
			case IQC_SPEED: k.speed = v; break;
			case IQC_OCT: k.oct = v; break;
			case IQC_GATE: k.gate = sfs::PULSE_MENU_ORDER[v]; break;
		}
	}
	bool cellUsed(int p, int c) {
		int r = p == 0 ? IQ_FREE : module->pl[p].rel;
		if (c == IQC_REL) return p > 0;
		if (c == IQC_TO) return p > 0 && r != IQ_FREE;
		if (c == IQC_BY) return p > 0 && r != IQ_FREE && r != IQ_TOGETHER;
		if (c == IQC_PACE) return r != IQ_CANON && r != IQ_FOLLOW && r != IQ_TOGETHER;
		if (c == IQC_SPEED) return r != IQ_CANON;
		return c != IQC_NOW;
	}
	std::string cellText(int p, int c) { return cellText(p, c, cellGet(p, c)); }
	std::string cellText(int p, int c, int v) {
		int rel = module->pl[p].rel;
		switch (c) {
			case IQC_REL: return p == 0 ? "THE LEAD" : IQ_REL_NAME[rel];
			case IQC_TO: return string::f("CHANNEL %d", v + 1);
			case IQC_BY:
				if (rel == IQ_CANON) return string::f("%d BEAT%s", v, v == 1 ? "" : "S");
				if (rel == IQ_FOLLOW) return string::f("%d PASS%s", v, v == 1 ? "" : "ES");
				return string::f("%d SEQUENCE%s", v, v == 1 ? "" : "S");
			case IQC_PACE: return IQ_PACE_NAME[v];
			case IQC_SPEED: return IQ_SPEED_NAME[v];
			case IQC_OCT: return v ? string::f("%+d", v) : "0";
			case IQC_GATE: return iqGateText(sfs::PULSE_MENU_ORDER[clamp(v, 0, sfs::NUM_PULSE_WIDTHS - 1)]);
		}
		return "";
	}
	// what channel p does, as a sentence
	std::string say(int p) {
		const IqChannel& k = module->pl[p];
		std::string me = string::f("Channel %d ", p + 1);
		int t = k.to + 1;
		const char* pl = k.by == 1 ? "" : "s";
		if (p == 0) return "Channel 1 is the lead: the other channels are kept within SPREAD of it, and its switches are below";
		if (module->spread == 0 && k.rel != IQ_CANON) return "SPREAD is 0, so every channel is on the lead's sequence";
		switch (k.rel) {
			case IQ_BEHIND: return me + (k.by ? string::f("stays at least %d sequence%s behind channel %d", k.by, pl, t)
			                                  : string::f("never goes past channel %d", t));
			case IQ_AHEAD: return me + (k.by ? string::f("keeps %d sequence%s ahead of channel %d", k.by, pl, t)
			                                 : string::f("never falls behind channel %d", t));
			case IQ_FOLLOW: return me + (k.by ? string::f("moves on %d pass%s after channel %d does", k.by, k.by == 1 ? "" : "es", t)
			                                  : string::f("moves on as soon as channel %d has", t));
			case IQ_TOGETHER: return me + string::f("is always on channel %d's sequence", t);
			case IQ_APART: return me + (k.by ? string::f("keeps at least %d sequence%s away from channel %d", k.by, pl, t) : "moves on in its own time");
			case IQ_CANON: return me + (k.by ? string::f("plays what channel %d played %d beat%s ago", t, k.by, pl)
			                                 : string::f("plays exactly what channel %d plays", t));
		}
		return me + "moves on when it has played a sequence enough times";
	}
	std::string help(Vec p) {
		if (p.y >= IQ_LY && p.y < IQ_LY + IQ_LH)
			for (int i = 0; i < 4; i++)
				if (p.x >= IQ_PRIV_X + i * IQ_PRIV_P && p.x < IQ_PRIV_X + i * IQ_PRIV_P + IQ_PRIV_W) return IQ_PRIV_HELP[i];
		int k = channelAt(p), c = colAt(p);
		if (k >= 0 && c == IQC_NUM)
			return module->pl[k].on ? string::f("Click to take channel %d out. Right-click to mute it instead, which lets it keep its place in the set", k + 1)
			                        : string::f("Click to bring channel %d in at the next bar, on the sequence of the channel furthest back", k + 1);
		if (k >= 0 && c == IQC_NOW) return "The sequence it is on, and how many of its repeats it has played";
		if (k >= 0 && c >= 0 && cellUsed(k, c)) {
			const IqChannel& q = module->pl[k];
			if (c == IQC_PACE) return string::f("Channel %d plays each sequence %s as many times as the sequence's count", k + 1, q.pace == 4 ? "exactly" : IQ_PACE_NAME[q.pace]);
			if (c == IQC_SPEED) return string::f("Channel %d plays its notes at %s the speed of the clock", k + 1, q.speed == 2 ? "exactly" : IQ_SPEED_NAME[q.speed]);
			if (c == IQC_GATE) return q.gate == sfs::PW_100 ? string::f("Channel %d's gate stays high for the whole of each note", k + 1)
				: sfs::pulseIsDuty(q.gate) ? string::f("Channel %d's gate is high for %s of each note", k + 1, iqGateText(q.gate).c_str())
				: string::f("Channel %d sends a %s trigger for each note", k + 1, iqGateText(q.gate).c_str());
			if (c == IQC_OCT) return q.oct ? string::f("Channel %d plays %d octave%s %s", k + 1, std::abs(q.oct), std::abs(q.oct) == 1 ? "" : "s", q.oct > 0 ? "up" : "down")
			                               : string::f("Channel %d plays at the pitch written", k + 1);
		}
		if (k >= 0 && c >= 0) return say(k);
		return "Point at a cell to see what it does. Click its arrows or drag it up and down to change it, or click it for a list";
	}
	std::string now(int p) const {
		const Incquencer* m = module;
		const Incquencer::Run& r = m->run[p];
		if (!m->pl[p].on) return "";
		if (r.out) return "STOPPED";
		if (!r.on) return "NOT IN YET";
		std::string q = string::f("SEQ %d", m->seqOf(p) + 1);
		if (m->pl[p].mute) return q + ", MUTED";
		if (r.held) return q + ", WAITING";
		if (p == 0 && m->leadOnNext) return q + ", TILL NEXT";
		std::string c = passText(p);
		return c.empty() ? q : q + ", " + c;
	}
	// which repeat it is on and how many it will play, when it is counting
	std::string passText(int p) const {
		const Incquencer::Run& r = module->run[p];
		int k = module->rel(p), n = module->need(p);
		if (k == IQ_CANON || k == IQ_FOLLOW || k == IQ_TOGETHER || (p == 0 && module->leadOnNext)) return "";
		return string::f("%d/%d", std::min(r.passes + 1, n), n);
	}
	bool* priv(int i) {
		return i == 0 ? &module->leadNoPass : i == 1 ? &module->leadFreeSpread : i == 2 ? &module->leadNoRest : &module->leadOnNext;
	}
	int channelAt(Vec p) {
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

	bool edits() const { return drag == D_COUNT || drag == D_LEN || drag == D_REPS || drag == D_NOTE || drag == D_MOVE || drag == D_SIZE || drag == D_VEL || drag == D_CELL; }
	~IncquencerDisplay() override { if (undoJ) json_decref(undoJ); }

	void press(Vec p, int button) {
		Incquencer* m = module;
		drag = D_NONE;
		bool right = button == GLFW_MOUSE_BUTTON_RIGHT;
		if (!right && button != GLFW_MOUSE_BUTTON_LEFT) return;
		// the header
		for (int t = 0; t < IQT_N; t++) if (!right && in(p, tabX(t), IQ_HY, tabW(t), IQ_HH)) { m->tab = t; return; }
		if (!right && slidePress(cntSlider(), p, D_COUNT)) return;
		if (!right && m->tab == IQT_SEQ && slidePress(lenSlider(), p, D_LEN)) return;
		if (!right && m->tab == IQT_SEQ && slidePress(repsSlider(), p, D_REPS)) return;
		// the arrangement's channel numbers
		if (m->tab == IQT_MAP && p.x < IQ_X0 && p.y >= IQ_MY && p.y < IQ_MY + IQ_P * IQ_MP) {
			int k = (int)((p.y - IQ_MY) / IQ_MP);
			if (right) channelMenu(k); else m->pl[k].on = !m->pl[k].on;
			return;
		}
		// the arrangement's columns, or the strip
		int c = mapCol(p);
		if (c >= 0) {
			select(c);
			if (right) seqMenu(c); else { m->tab = IQT_SEQ; drag = D_MAP; }
			return;
		}
		if (m->tab == IQT_MAP) return;
		if (m->tab == IQT_CH) { pressChannels(p, right); return; }
		// the roll
		if (right) { seqMenu(m->sel); return; }
		if (in(p, 0.f, IQ_RY, IQ_X0, IQ_RH)) { drag = D_SCROLL; dragVal = (float)m->rowBase; return; }
		if (in(p, IQ_X0, IQ_VY, IQ_XW, IQ_VH)) { drag = D_VEL; setVel(p); return; }
		if (!in(p, IQ_X0, IQ_RY, IQ_XW, IQ_RH)) return;
		int st = clamp(stepAt(p.x), 0, S().len - 1), row = rowAt(p.y);
		before = S(); moved = false;
		int n, hit = noteHit(p, n);
		if (hit) {
			noteS = n; noteRow = row; grabS = st; grabRow = row;
			drag = hit == 2 ? D_SIZE : D_MOVE;
			return;
		}
		noteS = st; noteRow = row;
		S().put(st, m->sc.degree(row), 1, 80);
		drag = D_NOTE;
	}

	// The note under p in the roll: 0 none, 1 its body (moves it), 2 its right
	// end (lengthens or shortens it).
	float gripW() { return std::min(1.6f, 0.4f * stepW()); }
	int noteHit(Vec p, int& n) {
		n = -1;
		if (!in(p, IQ_X0, IQ_RY, IQ_XW, IQ_RH)) return 0;
		int st = clamp(stepAt(p.x), 0, S().len - 1);
		n = S().noteAt(st);
		if (n < 0 || iqDegree(S().st[n].pitch, module->sc) != rowAt(p.y)) { n = -1; return 0; }
		float endX = IQ_X0 + std::min(n + (int)S().st[n].len, S().len) * stepW();
		return endX - p.x < gripW() ? 2 : 1;
	}
	std::string lenText(int L) {
		int b = module->barSteps(), t = IQ_METER[module->meter].beat;
		if (L % b == 0) return string::f("%d bar%s", L / b, L == b ? "" : "s");
		if (t > 1 && L % t == 0) return string::f("%d beat%s", L / t, L == t ? "" : "s");
		return string::f("%d step%s", L, L == 1 ? "" : "s");
	}

	void pressChannels(Vec p, bool right) {
		if (!right && p.y >= IQ_LY && p.y < IQ_LY + IQ_LH)
			for (int i = 0; i < 4; i++)
				if (p.x >= IQ_PRIV_X + i * IQ_PRIV_P && p.x < IQ_PRIV_X + i * IQ_PRIV_P + IQ_PRIV_W) { *priv(i) = !*priv(i); return; }
		int k = channelAt(p);
		if (k < 0) return;
		if (right) { channelMenu(k); return; }
		int c = colAt(p);
		if (c == IQC_NUM) { module->pl[k].on = !module->pl[k].on; return; }
		if (c <= IQC_NUM || !cellUsed(k, c)) return;
		if (c == IQC_REL) { cellMenu(k, c); return; }
		drag = D_CELL; dragP = k; dragCol = c; dragVal = (float)cellGet(k, c); moved = false; grab = 0.f;
		int a = cellArrow(p, c);
		if (a) { cellSet(k, c, cellGet(k, c) + a); grab = NAN; }
	}
	static int cellArrow(Vec p, int c) {
		if (c < 0 || c >= IQC_N) return 0;
		return p.x < IQ_COLS[c].x + IQ_CARROW ? -1 : p.x >= IQ_COLS[c].x + IQ_COLS[c].w - IQ_CARROW ? 1 : 0;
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
			case D_LEN:
			case D_REPS: {
				if (std::isnan(grab)) break;
				Slider l = sliderOf(drag);
				int v = slideV(l, p.x + grab);
				// a press on the handle alone changes nothing
				if (std::fabs(slideX(l) - (p.x + grab)) > 1e-3f) slideSet(drag, v);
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
				if (std::isnan(grab)) break;
				dragVal -= d.y * 0.45f;
				if ((int)std::round(dragVal) != cellGet(dragP, dragCol)) moved = true;
				cellSet(dragP, dragCol, (int)std::round(dragVal));
				dragVal = clamp(dragVal, (float)cellGet(dragP, dragCol) - 0.6f, (float)cellGet(dragP, dragCol) + 0.6f);
				break;
			default: break;
		}
	}
	void onDragEnd(const DragEndEvent& e) override {
		if (module) {
			// a click on a value, with no drag, opens the list of them
			bool list = drag == D_CELL && !moved && !std::isnan(grab);
			release();
			if (list) { if (undoJ) { json_decref(undoJ); undoJ = nullptr; } cellMenu(dragP, dragCol); }
			if (undoJ) { iqAfter(module, "edit", undoJ); undoJ = nullptr; }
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
		else if (module->tab == IQT_CH) drawChannels(args.vg);
		else { drawStrip(args.vg); drawRoll(args.vg); }
		if (!module->say.empty() && system::getTime() < module->sayUntil) {
			rect(args.vg, IQ_X0, 6.3f, IQ_XW, 4.2f, sfs::SCREEN_HOT);
			text(args.vg, IQ_X0 + 0.5f * IQ_XW, 8.4f, module->say, nvgRGB(0xFF, 0xFF, 0xFF));
		}
	}

	void drawHeader(NVGcontext* vg) {
		Incquencer* m = module;
		float cy = IQ_HY + 0.5f * IQ_HH;
		static const char* const TN[IQT_N] = {"SEQUENCE", "CHANNELS", "ARRANGEMENT"};
		for (int t = 0; t < IQT_N; t++) {
			bool on = m->tab == t;
			rect(vg, tabX(t), IQ_HY, tabW(t), IQ_HH, on ? sfs::SCREEN_DEEP : sfs::SCREEN_PURP);
			text(vg, tabX(t) + 0.5f * tabW(t), cy, TN[t], on ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_DIM);
		}
		if (m->tab == IQT_SEQ) {
			text(vg, 46.8f, cy, string::f("SEQ %d", m->sel + 1), sfs::SCREEN_TEXT, NVG_ALIGN_LEFT);
			int b = m->barSteps(), L = S().len;
			std::string t = L % b == 0 ? string::f("%d BAR%s", L / b, L == b ? "" : "S")
			                           : string::f("%d STEP%s", L, L == 1 ? "" : "S");
			Slider l = lenSlider();
			text(vg, l.x - ARROW - 2.f, cy, t, sfs::SCREEN_TEXT, NVG_ALIGN_RIGHT);
			drawSlider(vg, l, D_LEN);
			// how many times it is played; the roll's rows already name the key
			Slider r = repsSlider();
			int n = (int)r.v;
			text(vg, r.x - ARROW - 2.f, cy, string::f("PLAY %d TIME%s", n, n == 1 ? "" : "S"), sfs::SCREEN_TEXT, NVG_ALIGN_RIGHT);
			drawSlider(vg, r, D_REPS);
		}
		else {
			std::string key = std::string(IQ_NOTE_NAME[m->root]) + " " + m->sc.longName() + "  " + IQ_METER[m->meter].name;
			std::string st = m->finished ? "FINISHED" : m->gathering ? (m->gathered ? "GATHERED" : "GATHERING") : "";
			text(vg, 116.5f, cy, key, sfs::SCREEN_DIM, NVG_ALIGN_RIGHT);
			if (!st.empty()) text(vg, 85.8f, cy, st, sfs::SCREEN_HOT, NVG_ALIGN_LEFT);
		}
		Slider l = cntSlider();
		text(vg, l.x - ARROW - 2.f, cy, string::f("%d SEQUENCE%s", m->nSeq, m->nSeq == 1 ? "" : "S"), sfs::SCREEN_TEXT, NVG_ALIGN_RIGHT);
		drawSlider(vg, l, D_COUNT);
	}
	void drawSlider(NVGcontext* vg, const Slider& l, int d) {
		float k = s(), cy = IQ_HY + 0.5f * IQ_HH, hx = slideX(l);
		int at = drag == d ? (std::isnan(grab) ? 0 : 2) : drag == D_NONE ? slideHit(l, mouse) : 0;
		rect(vg, l.x, cy - 0.35f, l.w, 0.7f, sfs::SCREEN_PMID, 0.35f);
		rect(vg, l.x, cy - 0.35f, hx - l.x, 0.7f, sfs::SCREEN_BLUE, 0.35f);
		nvgBeginPath(vg);
		nvgCircle(vg, hx * k, cy * k, (at == 2 ? 1.5f : 1.2f) * k);
		nvgFillColor(vg, at == 2 ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_TEXT);
		nvgFill(vg);
		for (int i = -1; i <= 1; i += 2) {
			float x = i < 0 ? l.x - ARROW : l.x + l.w + ARROW;
			bool end = i < 0 ? l.v <= l.lo : l.v >= l.hi;
			nvgBeginPath(vg);
			nvgMoveTo(vg, (x - 0.5f * i) * k, (cy - 0.95f) * k);
			nvgLineTo(vg, (x + 0.75f * i) * k, cy * k);
			nvgLineTo(vg, (x - 0.5f * i) * k, (cy + 0.95f) * k);
			nvgClosePath(vg);
			nvgFillColor(vg, end ? sfs::SCREEN_PMID : at == i ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_TEXT);
			nvgFill(vg);
		}
	}

	// how far channel p is through its stay on the sequence it is on
	float through(int p, int at) const {
		const Incquencer::Run& r = module->run[p];
		float pass = (float)r.step / (float)std::max(1, module->seq[at].len);
		return module->rel(p) == IQ_CANON ? pass : clamp(((float)r.passes + pass) / module->need(p), 0.f, 1.f);
	}

	// A sequence's notes in small, so one can be told from another.
	void thumb(NVGcontext* vg, int i, float x, float y, float w, float hh, NVGcolor c) {
		const IqSeq& q = module->seq[i];
		float k = s(), lo = 1e9f, hi = -1e9f;
		for (int n = 0; n < q.len; n++) if (q.st[n].len) { lo = std::min(lo, q.st[n].pitch); hi = std::max(hi, q.st[n].pitch); }
		if (lo > hi) return;
		float mid = 0.5f * (lo + hi), span = std::max(12.f, hi - lo), sw = w / q.len, nh = std::min(0.75f, hh * 0.18f);
		nvgBeginPath(vg);
		for (int n = 0; n < q.len; n++) {
			if (!q.st[n].len) continue;
			float nw = std::min((int)q.st[n].len, q.len - n) * sw;
			float ny = y + (0.5f - (q.st[n].pitch - mid) / span) * (hh - nh);
			nvgRect(vg, (x + n * sw) * k, ny * k, std::max(0.12f, nw - std::min(0.12f, 0.3f * nw)) * k, nh * k);
		}
		nvgFillColor(vg, c);
		nvgFill(vg);
	}

	// Over the roll: a cell for each sequence with its notes in small, and under
	// them a line for each channel on that sequence, the lead's at the top.
	void drawStrip(NVGcontext* vg) {
		Incquencer* m = module;
		int N = m->count(), P = std::max(1, m->nPlay);
		float cw = IQ_XW / N, gap = std::min(0.4f, 0.12f * cw), w = cw - gap;
		float in = std::min(0.4f, 0.1f * w);
		for (int q = 0; q < N; q++) {
			bool on = q == m->sel;
			rect(vg, IQ_X0 + q * cw, IQ_TY, w, IQ_TH, on ? sfs::SCREEN_PMID : sfs::SCREEN_PURP, 0.2f);
			thumb(vg, q, IQ_X0 + q * cw + in, IQ_TY + 0.5f, w - 2.f * in, IQ_TN - 0.8f, on ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_TEXT);
		}
		float y0 = IQ_TY + IQ_TN, hh = IQ_TH - IQ_TN - 0.25f, pitch = hh / std::max(P, 4);
		for (int p = 0; p < m->nPlay; p++) {
			const Incquencer::Run& r = m->run[p];
			if (!r.on || r.out) continue;
			int at = m->seqOf(p);
			float x = IQ_X0 + at * cw, y = y0 + p * pitch, lh = pitch - 0.1f;
			rect(vg, x, y, w, lh, nvgTransRGBAf(colour(p), 0.4f), 0.f);
			if (!r.rest && !m->pl[p].mute) rect(vg, x, y, std::max(0.4f, w * through(p, at)), lh, colour(p), 0.f);
		}
		frame(vg, IQ_X0 + m->sel * cw - 0.1f, IQ_TY - 0.2f, w + 0.2f, IQ_TH + 0.4f, sfs::SCREEN_TEXT, 0.22f, 0.3f);
	}

	// The arrangement: channels down the side, the set across the top. Where each
	// channel is, how far through its stay, and which are kept waiting.
	void drawMap(NVGcontext* vg) {
		Incquencer* m = module;
		int N = m->count();
		float cw = IQ_XW / N, gap = std::min(0.4f, 0.12f * cw), w = cw - gap;
		float in = std::min(0.4f, 0.1f * w);
		int every = cw >= 3.4f ? 1 : cw >= 2.f ? 2 : 4;
		int over = drag == D_NONE ? mapCol(mouse) : -1;
		for (int q = 0; q < N; q++) {
			float x = IQ_X0 + q * cw;
			if (q % every == 0) text(vg, x + 0.5f * w, IQ_MNUM, string::f("%d", q + 1), q == over ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_DIM);
			rect(vg, x, IQ_MT, w, IQ_MTH, q == over ? sfs::SCREEN_PMID : sfs::SCREEN_PURP, 0.2f);
			thumb(vg, q, x + in, IQ_MT + 0.4f, w - 2.f * in, IQ_MTH - 0.8f, q == over ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_TEXT);
		}
		for (int p = 0; p < IQ_P; p++) {
			const Incquencer::Run& r = m->run[p];
			float y = IQ_MY + p * IQ_MP, cy = y + 0.5f * IQ_MH;
			NVGcolor c = colour(p);
			drawNumber(vg, p, 1.5f, y, 5.9f, IQ_MH, string::f("%d", p + 1));
			if (!m->pl[p].on) continue;
			int at = r.on && !r.out ? m->seqOf(p) : -1;
			for (int q = 0; q < N; q++)
				if (q != at) rect(vg, IQ_X0 + q * cw, y, w, IQ_MH, q < at ? nvgTransRGBAf(sfs::SCREEN_DEEP, 0.45f) : sfs::SCREEN_PURP, 0.2f);
			if (at < 0) continue;
			float x = IQ_X0 + at * cw;
			rect(vg, x, y, w, IQ_MH, nvgTransRGBAf(c, 0.35f), 0.2f);
			frame(vg, x + 0.12f, y + 0.12f, w - 0.24f, IQ_MH - 0.24f, c, 0.24f, 0.2f);
			if (!r.rest && !m->pl[p].mute) rect(vg, x, y, std::max(0.5f, w * through(p, at)), IQ_MH, c, 0.2f);
			if (w >= 6.f) text(vg, x + 0.5f * w, cy, passText(p), nvgRGB(0xFF, 0xFF, 0xFF));
			// held: a bar across the way forward
			if (r.held) rect(vg, x + w - 0.45f, y - 0.1f, 0.6f, IQ_MH + 0.2f, sfs::SCREEN_TEXT, 0.f);
		}
	}
	// a channel's number, which switches it on and off
	void drawNumber(NVGcontext* vg, int p, float x, float y, float w, float hh, const std::string& t) {
		bool on = module->pl[p].on, mute = module->pl[p].mute;
		rect(vg, x, y, w, hh, !on ? sfs::SCREEN_PURP : mute ? sfs::SCREEN_PMID : colour(p));
		if (drag == D_NONE && in(mouse, x, y, w, hh)) frame(vg, x, y, w, hh, nvgRGB(0xFF, 0xFF, 0xFF), 0.22f);
		text(vg, x + 0.5f * w, y + 0.5f * hh, t, on && !mute ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_DIM, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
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
		// what the mouse is over, or the note it is holding
		int hn = -1, hz = 0;
		if (drag == D_SIZE || drag == D_MOVE) { hn = noteS; hz = drag == D_SIZE ? 2 : 1; if (drag == D_MOVE && moved) hn = -1; }
		else if (drag == D_NOTE) { hn = noteS; hz = 2; }
		else if (drag == D_NONE) hz = noteHit(mouse, hn);
		if (hn >= 0 && (hn >= q.len || !q.st[hn].len)) hn = -1;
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
				if (i == hn && hz == 1) frame(vg, x + 0.5f * g, rowY(d), w - g, rh - 0.14f, nvgRGB(0xFF, 0xFF, 0xFF), 0.22f, 0.2f);
				grip(vg, x + w - 0.5f * g, rowY(d), rh - 0.14f, i == hn ? hz : 0, lit[i]);
			}
			float vh = IQ_VH * t.vel / 100.f;
			NVGcolor vc = lit[i] ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_BLUE;
			rect(vg, x + 0.5f * g, IQ_VY + IQ_VH - vh, std::max(0.7f, w - g), vh, vc, 0.f);
		}
		// the length of the note being lengthened, beside its end
		if (hn >= 0 && hz == 2 && drag != D_NONE) {
			int d = iqDegree(q.st[hn].pitch, m->sc);
			if (d >= base && d < base + n) {
				float ex = IQ_X0 + std::min(hn + (int)q.st[hn].len, q.len) * sw, cy = rowY(d) + 0.5f * rh;
				std::string t = lenText(q.st[hn].len);
				float tw = 0.95f * t.size() + 1.2f;
				bool left = ex + 0.8f + tw > IQ_X0 + IQ_XW;
				float bx = left ? ex - 0.8f - tw : ex + 0.8f;
				rect(vg, bx, cy - 1.5f, tw, 3.f, sfs::SCREEN_BG, 0.3f);
				text(vg, bx + 0.5f * tw, cy, t, nvgRGB(0xFF, 0xFF, 0xFF));
			}
		}
		text(vg, IQ_X0 - 0.9f, IQ_VY + 0.5f * IQ_VH, "VEL", sfs::SCREEN_DIM, NVG_ALIGN_RIGHT);
		if (above) arrow(vg, 1.8f, IQ_RY + 1.2f, -1.f);
		if (below) arrow(vg, 1.8f, IQ_RY + IQ_RH - 1.2f, 1.f);
		if (q.empty()) text(vg, IQ_X0 + 0.5f * IQ_XW, IQ_RY + 0.5f * IQ_RH, "Click to add notes, drag right to lengthen them", sfs::SCREEN_TEXT, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
	}
	// The right end of a note is a grip: two short lines, lit while the mouse is
	// on it. Over the rest of the note, an outline.
	void grip(NVGcontext* vg, float ex, float y, float h, int state, bool lit) {
		float gw = gripW();
		if (state == 2) rect(vg, ex - gw, y, gw, h, nvgRGBA(0xFF, 0xFF, 0xFF, lit ? 0x60 : 0xC0), 0.2f);
		NVGcolor c = state == 2 ? sfs::SCREEN_DEEP : lit ? nvgRGBA(0x1a, 0x1a, 0x32, 0x90) : nvgRGBA(0xFF, 0xFF, 0xFF, 0xA0);
		float lh = std::max(0.6f, 0.55f * h), ly = y + 0.5f * (h - lh);
		if (gw >= 1.f) {
			rect(vg, ex - 0.5f * gw - 0.35f, ly, 0.22f, lh, c, 0.f);
			rect(vg, ex - 0.5f * gw + 0.13f, ly, 0.22f, lh, c, 0.f);
		}
		else rect(vg, ex - 0.5f * gw - 0.11f, ly, 0.22f, lh, c, 0.f);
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

	void tri(NVGcontext* vg, float x, float y, float dx, float dy, NVGcolor c) {
		float k = s(), h = 0.8f;
		nvgBeginPath(vg);
		nvgMoveTo(vg, (x + h * dx) * k, (y + h * dy) * k);
		nvgLineTo(vg, (x - 0.6f * h * dx + h * dy) * k, (y - 0.6f * h * dy + h * dx) * k);
		nvgLineTo(vg, (x - 0.6f * h * dx - h * dy) * k, (y - 0.6f * h * dy - h * dx) * k);
		nvgClosePath(vg);
		nvgFillColor(vg, c);
		nvgFill(vg);
	}
	void drawChannels(NVGcontext* vg) {
		Incquencer* m = module;
		const NVGcolor white = nvgRGB(0xFF, 0xFF, 0xFF);
		for (int c = 0; c < IQC_N; c++)
			text(vg, IQ_COLS[c].x + 0.5f * IQ_COLS[c].w, IQ_PHEAD, IQ_COLS[c].name, sfs::SCREEN_DIM);
		int hp = drag == D_CELL ? dragP : drag == D_NONE ? channelAt(mouse) : -1;
		int hc = drag == D_CELL ? dragCol : drag == D_NONE ? colAt(mouse) : -1;
		for (int p = 0; p < IQ_P; p++) {
			float y = IQ_PY + p * IQ_PP, cy = y + 0.5f * IQ_PH;
			bool in = m->pl[p].on;
			NVGcolor ink = in ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM;
			drawNumber(vg, p, IQ_COLS[0].x, y, IQ_COLS[0].w, IQ_PH, string::f("%d %s", p + 1, !in ? "OFF" : m->pl[p].mute ? "MUTE" : "ON"));
			if (p == 0) text(vg, IQ_COLS[IQC_REL].x + 0.5f * IQ_COLS[IQC_REL].w, cy, "THE LEAD", in ? colour(0) : ink, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
			for (int c = IQC_REL; c < IQC_NOW; c++) {
				if (!cellUsed(p, c)) continue;
				const IqCol& k = IQ_COLS[c];
				bool hot = p == hp && c == hc;
				rect(vg, k.x, y, k.w, IQ_PH, hot ? sfs::SCREEN_PMID : sfs::SCREEN_PURP);
				if (c == IQC_REL) {
					text(vg, k.x + 0.5f * (k.w - 2.f), cy, cellText(p, c), hot ? white : ink, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
					tri(vg, k.x + k.w - 2.f, cy, 0.f, 1.f, hot ? white : sfs::SCREEN_BLUE);
					continue;
				}
				text(vg, k.x + 0.5f * k.w, cy, cellText(p, c), hot ? white : ink, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
				int lo, hi, v = cellGet(p, c), a = hot && drag == D_NONE ? cellArrow(mouse, c) : 0;
				cellRange(p, c, lo, hi);
				tri(vg, k.x + 1.7f, cy, -1.f, 0.f, v <= lo ? sfs::SCREEN_PMID : a < 0 ? white : sfs::SCREEN_BLUE);
				tri(vg, k.x + k.w - 1.7f, cy, 1.f, 0.f, v >= hi ? sfs::SCREEN_PMID : a > 0 ? white : sfs::SCREEN_BLUE);
			}
			// what it is doing, over how far it is through its stay
			const Incquencer::Run& r = m->run[p];
			const IqCol& k = IQ_COLS[IQC_NOW];
			if (in && r.on && !r.out) {
				rect(vg, k.x, y, k.w, IQ_PH, nvgTransRGBAf(colour(p), 0.2f));
				if (!r.rest && !m->pl[p].mute) rect(vg, k.x, y, std::max(0.5f, k.w * through(p, m->seqOf(p))), IQ_PH, nvgTransRGBAf(colour(p), 0.6f));
			}
			text(vg, k.x + 0.5f * k.w, cy, now(p), r.rest ? sfs::SCREEN_DIM : white);
		}
		text(vg, 1.5f, IQ_LY + 0.5f * IQ_LH, "THE LEAD", colour(0), NVG_ALIGN_LEFT);
		for (int i = 0; i < 4; i++) {
			bool on = *priv(i);
			float x = IQ_PRIV_X + i * IQ_PRIV_P, cy = IQ_LY + 0.5f * IQ_LH;
			bool hot = drag == D_NONE && in(mouse, x, IQ_LY, IQ_PRIV_W, IQ_LH);
			rect(vg, x, IQ_LY, IQ_PRIV_W, IQ_LH, hot ? sfs::SCREEN_PMID : sfs::SCREEN_PURP);
			rect(vg, x + 1.2f, cy - 1.f, 3.8f, 2.f, on ? sfs::SCREEN_HOT : sfs::SCREEN_BG, 1.f);
			rect(vg, x + (on ? 3.2f : 1.4f), cy - 0.8f, 1.6f, 1.6f, on ? white : sfs::SCREEN_DIM, 0.8f);
			text(vg, x + 6.2f, cy, IQ_PRIV_NAME[i], on || hot ? white : sfs::SCREEN_TEXT, NVG_ALIGN_LEFT);
		}
		text(vg, IQ_COLS[0].x, IQ_HELP, help(drag == D_CELL ? Vec(IQ_COLS[dragCol].x + 0.5f * IQ_COLS[dragCol].w, IQ_PY + (dragP + 0.5f) * IQ_PP) : mouse), sfs::SCREEN_TEXT, NVG_ALIGN_LEFT);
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

		static const char* const NAMES[11] = {"RUN", "RESET", "NEXT", "GATHER", "", "FOLLOW", "SPREAD", "REST", "", "ROOT", "SCALE"};
		for (int i = 0; i < 11; i++) {
			if (!NAMES[i][0]) continue;
			lbl->link(IQ_PX[i], IQ_YK, IQ_PX[i], IQ_YC);
			lbl->rogan(IQ_PX[i], IQ_YK, NAMES[i]);
		}
		lbl->divider(71.12f, 82.55f, 71.12f, 107.95f);
		lbl->divider(132.08f, 82.55f, 132.08f, 107.95f);

		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<GreenLight>>>(
			mm2px(Vec(IQ_PX[0], IQ_YK)), module, Incquencer::RUN_PARAM, Incquencer::RUN_LIGHT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(IQ_PX[1], IQ_YK)), module, Incquencer::RESET_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(IQ_PX[2], IQ_YK)), module, Incquencer::NEXT_PARAM));
		addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<WhiteLight>>>(
			mm2px(Vec(IQ_PX[3], IQ_YK)), module, Incquencer::GATHER_PARAM, Incquencer::GATHER_LIGHT));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[5], IQ_YK)), module, Incquencer::STAY_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[6], IQ_YK)), module, Incquencer::SPREAD_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[7], IQ_YK)), module, Incquencer::REST_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[9], IQ_YK)), module, Incquencer::ROOT_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(IQ_PX[10], IQ_YK)), module, Incquencer::SCALE_PARAM));

		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[0], IQ_YC)), module, Incquencer::RUN_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[1], IQ_YC)), module, Incquencer::RESET_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[2], IQ_YC)), module, Incquencer::NEXT_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[3], IQ_YC)), module, Incquencer::GATHER_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[5], IQ_YC)), module, Incquencer::STAY_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[6], IQ_YC)), module, Incquencer::SPREAD_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(IQ_PX[7], IQ_YC)), module, Incquencer::REST_INPUT));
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
			sm->addChild(createMenuItem("The sixteen a new module starts with", "", [=]() { iqEdit(m, "starting set", [=]() { m->starter(); m->meter = 2; m->sel = 0; }); }));
			sm->addChild(createMenuItem("Clear every sequence", "", [=]() { iqEdit(m, "clear sequences", [=]() { for (int i = 0; i < IQ_MAXSEQ; i++) m->seq[i].clear(); }); }));
		}));
		menu->addChild(createSubmenuItem("Set how every channel moves on", "", [=](ui::Menu* sm) {
			static const char* const E[6] = {
				"Every channel in its own time",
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
		menu->addChild(createIndexSubmenuItem("Channels come in",
			{"All together", "One at a time, a bar apart", "One at a time, 2 bars apart", "One at a time, 4 bars apart",
			 "One at a time, 8 bars apart", "At random within 8 bars"},
			[=]() { return m->entry; }, [=](size_t i) { m->entry = (int)i; }));
		menu->addChild(createIndexSubmenuItem("At the last sequence",
			{"Wait for every channel, then start again together", "Go round without waiting", "Stay on it",
			 "Wait for every channel to reach it, then each stops", "Each channel stops when it has finished it, without waiting"},
			[=]() { return m->endMode; }, [=](size_t i) { m->endMode = (int)i; }));
		menu->addChild(createIndexSubmenuItem("After a reset", {"New random choices", "The same choices again"},
			[=]() { return m->sameChoices ? 1 : 0; }, [=](size_t i) { m->sameChoices = i == 1; }));
		menu->addChild(createMenuItem("Start again with new random choices", "", [=]() { m->seedReq = true; }));
		menu->addChild(createBoolPtrMenuItem("Reset when RUN starts", "", &m->resetOnRun));
		menu->addChild(new MenuSeparator);
		menu->addChild(createSubmenuItem("Set every channel's gate length", "", [=](ui::Menu* sm) {
			for (int i = 0; i < sfs::NUM_PULSE_WIDTHS; i++) {
				int idx = sfs::PULSE_MENU_ORDER[i];
				sm->addChild(createCheckMenuItem(iqGateText(idx) + (sfs::pulseIsDuty(idx) ? " of each note" : " trigger"), "",
					[=]() { for (int p = 0; p < IQ_P; p++) if (m->pl[p].gate != idx) return false; return true; },
					[=]() { iqEdit(m, "set gate lengths", [=]() { for (int p = 0; p < IQ_P; p++) m->pl[p].gate = idx; }); }));
			}
		}));
		sfs::rootCvMenu(menu, m, Incquencer::ROOT_INPUT, m->rootCvMode);
		menu->addChild(createBoolPtrMenuItem("Screen follows the lead", "", &m->viewFollow));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Click a sequence in the arrangement to edit it, right-click it for its menu"));
		menu->addChild(createMenuLabel("Click to add a note, drag it to move it, drag its right end to lengthen it, click it to delete it"));
		menu->addChild(createMenuLabel("Drag the note names to scroll; click a channel's number to switch it on or off"));
		menu->addChild(createMenuLabel("MIDI files can also be dropped on the module"));
	}
};

Model* modelIncquencer = createModel<Incquencer, IncquencerWidget>("Incquencer");
