#include "plugin.hpp"
#include "panel-style.hpp"
#include "preview.hpp"
#include "pulse-width.hpp"
#include "root-cv.hpp"
#include "scale-bus.hpp"
#include "iq-seq.hpp"
#include "descant-engine.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// Descant: one sequence, and up to three more voices written against it by the
// rules of counterpoint (src/descant-engine.hpp; docs/descant-design.md).
//
// Lines are written on a worker thread and handed over whole, as a DcLines. A
// change -- a control, NEW, an edit, a new scale -- never cuts into what is
// playing: the new lines wait for the next bar or the next repeat of the
// phrase, and the screen shows them and counts down to them. With no clock
// running there is nothing to wait for and they are taken at once.
//
// NEW draws new seeds, which is the only random thing here. The seeds are saved,
// so a patch opens with the lines it had.
// ─────────────────────────────────────────────────────────────────────────────

static const int DC_V = descant::VOICES;
static const int DC_LINES = DC_V + 1;          // the source is line 0
static const char* const DC_RHYTHM[descant::R_STOPS] = {"AS WRITTEN", "2 AGAINST 1", "4 AGAINST 1", "TIED OVER", "MIXED"};
static const char* const DC_INDEP[descant::I_STOPS] = {"FOLLOWS", "LOOSELY", "AGAINST", "ITS OWN WAY"};
static const char* const DC_TENSION[descant::T_STOPS] = {"CONSONANT", "IN PASSING", "ON SOME BEATS", "ON MOST BEATS"};
static const char* const DC_MODE[descant::MODES] = {"FREE", "COPIES", "UPSIDE DOWN"};
static const char* const DC_MODE_LONG[descant::MODES] = {
	"Free: a line of its own, set by RHYTHM and INDEPENDENCE",
	"Copies the sequence, later and at another pitch",
	"Copies the sequence upside down, later and at another pitch"};
static const float DC_SHARE[3] = {1.f, 0.5f, 0.25f};     // how many beats NEW writes again

// everything a set of lines is written from
struct DcJob {
	IqSeq seq;
	sfs::BusScale sc;
	descant::Settings st;
	int bar = 16, beat = 4;
	bool operator==(const DcJob& o) const {
		if (seq.len != o.seq.len || bar != o.bar || beat != o.beat) return false;
		for (int i = 0; i < seq.len; i++)
			if (seq.st[i].len != o.seq.st[i].len || (seq.st[i].len && (seq.st[i].pitch != o.seq.st[i].pitch || seq.st[i].vel != o.seq.st[i].vel))) return false;
		if (sc.size != o.sc.size || sc.period != o.sc.period) return false;
		for (int k = 0; k < sc.size; k++) if (sc.intervals[k] != o.sc.intervals[k]) return false;
		if (st.rhythm != o.st.rhythm || st.indep != o.st.indep || st.tension != o.st.tension) return false;
		for (int v = 0; v < DC_V; v++) {
			if (st.mode[v] != o.st.mode[v] || st.on[v] != o.st.on[v]) return false;
			for (int b = 0; b < descant::MAXCELL; b++) if (st.seed[v][b] != o.st.seed[v][b]) return false;
		}
		return true;
	}
};
// lines ready to be played
struct DcLines {
	struct Cell { float semis = 0.f, vel = 0.f; int16_t len = 0; };     // a note begins here if len > 0
	int steps = 16;
	Cell at[DC_V][IQ_MAXSTEP];
	uint32_t news = 0;                 // how many times NEW had been asked for
	bool same(const DcLines& o) const {
		if (steps != o.steps) return false;
		for (int v = 0; v < DC_V; v++) for (int t = 0; t < steps; t++)
			if (at[v][t].len != o.at[v][t].len || (at[v][t].len && at[v][t].semis != o.at[v][t].semis)) return false;
		return true;
	}
	// the note sounding at t, and how much of it is left
	bool sounding(int v, int t, Cell& c) const {
		for (int k = 0; k < steps; k++) {
			const Cell& q = at[v][(t - k + steps) % steps];
			if (q.len) { if (q.len <= k) return false; c = q; c.len = (int16_t)(q.len - k); return true; }
		}
		return false;
	}
};

struct Descant : Module {
	enum ParamId { RHYTHM_PARAM, INDEP_PARAM, TENSION_PARAM, NEW_PARAM, REC_PARAM, ROOT_PARAM, SCALE_PARAM, PARAMS_LEN };
	enum InputId {
		CLOCK_INPUT, BAR_INPUT, RESET_INPUT, NEW_INPUT, RHYTHM_INPUT, INDEP_INPUT, TENSION_INPUT,
		ROOT_INPUT, SCALE_INPUT, REC_VOCT_INPUT, REC_GATE_INPUT, REC_VEL_INPUT, REC_INPUT, INPUTS_LEN
	};
	enum OutputId { ENUMS(VOCT_OUTPUT, DC_LINES), ENUMS(GATE_OUTPUT, DC_LINES), ENUMS(VEL_OUTPUT, DC_LINES), EOC_OUTPUT, OUTPUTS_LEN };
	enum LightId { NEW_LIGHT, REC_LIGHT, LIGHTS_LEN };

	// ── what is set on the screen ──
	IqSeq seq;
	int mode[DC_V] = {};
	bool on[DC_V] = {true, true, true};
	int oct[DC_LINES] = {};
	int meter = 2;
	bool atPhrase = true;              // new lines wait for the phrase, or only for the bar
	int share = 0;                     // DC_SHARE: how much NEW writes again
	int gateLen = sfs::PW_100;
	int rootCvMode = sfs::ROOT_CV_VOCT;
	int tab = 0;                       // 0 every line, 1 the sequence
	int lenUnit = 0;                   // the length arrows move by a bar, a beat or a step
	int rowBase = -4;
	bool centre = true;

	// ── seeds ──
	uint32_t seed[DC_V][descant::MAXCELL], seedWas[DC_V][descant::MAXCELL];
	std::atomic<int> newReq{0};        // from the screen: 1 every voice, 2..4 one of them, 5 back to the last
	std::atomic<uint32_t> newCount{0};

	// ── running ──
	dsp::SchmittTrigger clockTrig, barTrig, resetTrig, newTrig, newBtn, recBtn, recTrig;
	int pos = -1;                      // the step playing, -1 before the first
	int barPos = 0;                    // steps since the bar began
	bool barNext = false;              // a BAR came: the next clock begins one
	int sinceBar = 0, lastBar = 0;     // clocks between BARs
	double sinceEdge = 1e6, period = 0.125;
	bool skipMeasure = true;
	bool running = false;              // a clock is coming
	int root = 0;
	sfs::BusScale sc;
	int stop[3] = {};                  // where the three controls are, CV included
	sfs::GatePulse gate[DC_LINES];
	dsp::PulseGenerator eoc;           // the sequence has come round
	float vOut[DC_LINES] = {}, velOut[DC_LINES] = {};
	float semiNow[DC_LINES] = {};      // what each line is playing, from the root
	int sounding[DC_LINES] = {};       // steps left of it, for the screen
	int64_t frame = 0;
	float landed = 0.f;                // s since new lines came in, for the light

	// ── recording ──
	enum { REC_OFF, REC_WAIT, REC_ON };
	int rec = REC_OFF;
	bool recByGate = false;            // it ends when the REC gate falls, not after one pass
	IqSeq take, takeBase;              // the sequence being written over, and as it was when it last came round
	bool recNew[IQ_MAXSTEP] = {};      // which notes of the take have been recorded
	int recTick[IQ_MAXSTEP] = {}, recTicks = 0;
	int recCount = 0;                  // steps gone by since it began
	int recNotes = 0, recTotal = 0;    // notes since the sequence last came round, and in all
	IqStep recUnder;                   // what the current step had before it was cleared
	int recStep = -1;                  // where the note being recorded begins, -1 for none
	bool recEarly = false;             // that step is the next one: it was played just ahead of it
	bool recHeld = false;              // it was already sounding when recording reached it
	float recPitch = 0.f, recVel = 80.f;
	double recAge = 0.0;
	bool recGate = false;
	bool resume = false;               // the sequence is to be heard again from the next step
	bool soon = false;                 // the lines for what was recorded come in at the next bar
	IqSeq ready;                       // a take on its way to becoming the sequence
	enum { NO_TAKE, TAKE, TAKING };
	std::atomic<int> takeState{NO_TAKE};
	bool takeDue = false;
	float takeWait = 0.f;
	std::atomic<int> recSaid{0};       // for the screen: notes recorded, or -1 for none

	// ── handing lines over ──
	std::atomic<DcLines*> cur{nullptr}, pend{nullptr}, fresh{nullptr};
	std::atomic<DcLines*> gone[4];
	std::vector<std::pair<double, DcLines*>> dying;       // the worker's: freed a second later, once no draw can be reading them
	DcJob done; bool haveDone = false;                    // the worker's
	std::atomic<uint32_t> newsDone{0};                    // NEWs answered by lines that are playing
	std::thread worker;
	std::atomic<bool> alive{false};

	Descant() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configSwitch(RHYTHM_PARAM, 0.f, descant::R_STOPS - 1, 1.f, "Rhythm of the voices against the sequence", {
			"as written: the sequence's own rhythm", "2 against 1", "4 against 1: one voice runs at a time", "tied over: notes tied over the beat", "mixed: all of these"});
		configSwitch(INDEP_PARAM, 0.f, descant::I_STOPS - 1, 2.f, "Independence", {
			"follows: moves the same way as the sequence", "loosely: follows it about half the time", "against: moves the opposite way", "its own way: moves without following the sequence"});
		configSwitch(TENSION_PARAM, 0.f, descant::T_STOPS - 1, 1.f, "Tension", {
			"consonant: no dissonance", "in passing: dissonance between the beats", "on some beats: dissonance on about a third of the beats, then resolved by step", "on most beats: dissonance on most beats, then resolved by step"});
		configButton(NEW_PARAM, "New lines, by the same rules");
		configButton(REC_PARAM, "Record over the sequence for one pass, from the next bar (press again to stop sooner and keep it)");
		configSwitch(ROOT_PARAM, 0.f, 11.f, 0.f, "Root", {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"});
		std::vector<std::string> names;
		for (int i = 0; i < sfs::NUM_SCALES; i++) names.push_back(sfs::SCALES[i].longName);
		// Major and not the bottom of the list, as in Canon: counterpoint is written in
		// the degrees of a scale, and Chromatic gives it no key to write in.
		configSwitch(SCALE_PARAM, 0.f, sfs::NUM_SCALES - 1, 1.f, "Scale", names);
		configInput(CLOCK_INPUT, "Clock (one pulse a sixteenth)");
		configInput(BAR_INPUT, "Bar (lines the sequence up with the bar)");
		configInput(RESET_INPUT, "Reset (the next clock plays the first step)");
		configInput(NEW_INPUT, "New lines, on a rising gate");
		configInput(RHYTHM_INPUT, "Rhythm CV (1 V per setting)");
		configInput(INDEP_INPUT, "Independence CV (1 V per setting)");
		configInput(TENSION_INPUT, "Tension CV (1 V per setting)");
		configInput(ROOT_INPUT, sfs::rootCvName(sfs::ROOT_CV_VOCT));
		configInput(SCALE_INPUT, "Scale CV (1V/scale, or a whole scale from Key)");
		configInput(REC_VOCT_INPUT, "1V/oct to record");
		configInput(REC_GATE_INPUT, "Gate to record");
		configInput(REC_VEL_INPUT, "Velocity to record (0-10 V)");
		configInput(REC_INPUT, "Record gate (what is played is written into the sequence while this is high)");
		for (int l = 0; l < DC_LINES; l++) {
			std::string who = l ? string::f("Voice %d", l) : "Sequence";
			configOutput(VOCT_OUTPUT + l, who + " 1V/oct");
			configOutput(GATE_OUTPUT + l, who + " gate");
			configOutput(VEL_OUTPUT + l, who + " velocity (0-10 V)");
		}
		configOutput(EOC_OUTPUT, "End of cycle (a trigger each time the sequence starts again)");
		for (std::atomic<DcLines*>& g : gone) g = nullptr;
		sfs::busScaleFromIndex(1, sc);
		starter();
	}
	~Descant() override {
		stopWorker();
		delete cur.load(); delete pend.load(); delete fresh.load();
		for (std::atomic<DcLines*>& g : gone) delete g.load();
		for (std::pair<double, DcLines*>& d : dying) delete d.second;
	}

	void starter() {
		iqParse(seq, 64, "0/8 4/4 5/4 7/12 9/4 12/8 11/4 9/4 7/8 -/4 2/4");
		drawSeeds(0, 1.f);
		std::memcpy(seedWas, seed, sizeof(seed));
	}
	void onReset() override {
		for (int v = 0; v < DC_V; v++) { mode[v] = 0; on[v] = true; }
		for (int& o : oct) o = 0;
		meter = 2; atPhrase = true; share = 0; gateLen = sfs::PW_100; lenUnit = 0; tab = 0; centre = true;
		rec = REC_OFF; recStep = -1; takeDue = soon = resume = false; takeState = NO_TAKE;
		starter();
		restart();
	}
	void onRandomize() override { newReq = 1; }        // the lines, not the key or the controls

	void onAdd(const AddEvent& e) override { Module::onAdd(e); startWorker(); }
	void onRemove(const RemoveEvent& e) override { stopWorker(); Module::onRemove(e); }
	void startWorker() {
		if (alive.exchange(true)) return;
		worker = std::thread([this]() {
			while (alive) {
				serviceOnce(system::getTime());
				std::this_thread::sleep_for(std::chrono::milliseconds(4));
			}
		});
	}
	void stopWorker() { alive = false; if (worker.joinable()) worker.join(); }

	int barSteps() const { return IQ_METER[clamp(meter, 0, IQ_NMETER - 1)].steps; }
	int beatSteps() const { return IQ_METER[clamp(meter, 0, IQ_NMETER - 1)].beat; }

	// ── the worker ──────────────────────────────────────────────────────
	void serviceOnce(double t) {
		for (std::atomic<DcLines*>& g : gone) if (DcLines* p = g.exchange(nullptr)) dying.push_back({t, p});
		for (size_t i = 0; i < dying.size();)
			if (t - dying[i].first > 1.0) { delete dying[i].second; dying.erase(dying.begin() + i); } else i++;
		if (fresh.load()) return;                         // the last ones have not been picked up yet
		std::unique_ptr<DcJob> j(new DcJob);
		uint32_t news = newCount.load();
		j->seq = seq; j->sc = sc; j->bar = barSteps(); j->beat = beatSteps();
		j->seq.len = clamp(j->seq.len, 1, IQ_MAXSTEP);
		j->st.rhythm = stop[0]; j->st.indep = descant::INDEP_STOP[stop[1]]; j->st.tension = descant::TENSION_STOP[stop[2]];
		for (int v = 0; v < DC_V; v++) { j->st.mode[v] = mode[v]; j->st.on[v] = on[v]; }
		std::memcpy(j->st.seed, seed, sizeof(seed));
		if (haveDone && *j == done && news == doneNews) return;
		done = *j; doneNews = news; haveDone = true;
		DcLines* l = writeLines(*j);
		l->news = news;
		fresh = l;
	}
	uint32_t doneNews = 0;

	static DcLines* writeLines(const DcJob& j) {
		std::vector<descant::Note> n;
		for (int i = 0; i < j.seq.len; i++) {
			const IqStep& s = j.seq.st[i];
			if (s.len) n.push_back({i, std::min((int)s.len, j.seq.len - i), sfs::busSnap(s.pitch, j.sc), 0.01f * s.vel});
		}
		for (size_t i = 0; i + 1 < n.size(); i++) n[i].len = std::min(n[i].len, n[i + 1].start - n[i].start);
		descant::Scale S;
		S.n = clamp(j.sc.size, 1, 32); S.period = j.sc.period;
		for (int k = 0; k < S.n; k++) S.iv[k] = j.sc.intervals[k];
		descant::Writer w;
		w.write(n, j.seq.len, j.bar, j.beat, S, j.st);
		DcLines* l = new DcLines;
		l->steps = j.seq.len;
		for (int v = 0; v < DC_V; v++)
			for (const descant::Note& q : w.voice[v]) {
				DcLines::Cell& c = l->at[v][q.start % l->steps];
				c.semis = q.semis; c.vel = q.vel; c.len = (int16_t)q.len;
			}
		return l;
	}

	// ── taking new lines ────────────────────────────────────────────────
	bool discard(DcLines* p) {
		if (!p) return true;
		for (std::atomic<DcLines*>& g : gone) {
			DcLines* none = nullptr;
			if (g.compare_exchange_strong(none, p)) return true;
		}
		return false;
	}
	int spareSlots() { int n = 0; for (std::atomic<DcLines*>& g : gone) n += g.load() == nullptr; return n; }

	void collect() {
		if (!fresh.load() || spareSlots() < 2) return;
		DcLines* f = fresh.exchange(nullptr);
		DcLines* old = pend.load();
		if (cur.load() && f->same(*cur.load())) {         // turned away and back again: nothing is coming
			pend = nullptr;
			newsDone = f->news;
			soon = false;
			discard(f);
		}
		else pend = f;
		discard(old);
		if (!running) land();
	}
	void land() {
		DcLines* p = pend.load();
		if (!p || !spareSlots()) return;
		DcLines* old = cur.load();
		cur = p;
		pend = nullptr;
		newsDone = p->news;
		landed = 0.25f;
		soon = false;
		discard(old);
		swapped = true;
	}
	bool swapped = false;
	// is something coming, or being written
	bool coming() const { return pend.load() != nullptr || newsDone.load() != newCount.load(); }
	// clocks until what is coming comes in
	int stepsToGo() const {
		int phrase = std::max(1, seq.len - std::max(0, pos));
		return atPhrase && !soon ? phrase : std::min(phrase, std::max(1, barSteps() - barPos));
	}

	// voice 0 every one, otherwise that one (1..3)
	void drawSeeds(int voice, float part) {
		for (int v = 0; v < DC_V; v++) {
			if (voice && v != voice - 1) continue;
			bool any = false;
			for (int b = 0; b < descant::MAXCELL; b++)
				if (part >= 1.f || random::uniform() < part) { seed[v][b] = random::u32(); any = any || b * beatSteps() < seq.len; }
			if (!any) { int cells = std::max(1, seq.len / beatSteps()); seed[v][std::min(cells - 1, (int)(random::uniform() * cells))] = random::u32(); }
		}
	}
	void newLines(int what) {
		if (what == 5) std::swap(seed, seedWas);
		else {
			std::memcpy(seedWas, seed, sizeof(seed));
			drawSeeds(what - 1, DC_SHARE[clamp(share, 0, 2)]);
		}
		newCount++;
	}

	void readKnobs() {
		root = ((int)std::round(params[ROOT_PARAM].getValue() + sfs::rootCvSemis(inputs[ROOT_INPUT].getVoltage(), rootCvMode)) % 12 + 12) % 12;
		sc = iqFold(sfs::busResolve(inputs[SCALE_INPUT], (int)std::round(params[SCALE_PARAM].getValue())));
		static const int N[3] = {descant::R_STOPS, descant::I_STOPS, descant::T_STOPS};
		for (int k = 0; k < 3; k++)
			stop[k] = clamp((int)std::round(params[RHYTHM_PARAM + k].getValue() + inputs[RHYTHM_INPUT + k].getVoltage()), 0, N[k] - 1);
	}

	// ── playing ─────────────────────────────────────────────────────────
	void startNote(int l, float semis, float vel, int steps) {
		semiNow[l] = semis; velOut[l] = vel; sounding[l] = steps;
		sfs::firePulse(gate[l], gateLen, (float)(steps * period));
	}
	void endNote(int l) {
		bool high = gate[l].isHigh();
		gate[l].reset();
		if (high) gate[l].lowFor = 0.0;
		sounding[l] = 0;
	}
	// play what begins on `pos`; after a jump, or new lines, also what is under way
	void playStep(bool jumped) {
		for (int& s : sounding) if (s > 0) s--;
		int s0 = pos;
		if (!passing()) {
			const IqSeq& q = heard();
			const IqStep& s = q.st[s0];
			if (s.len) startNote(0, s.pitch, 0.01f * s.vel, std::min((int)s.len, q.len - s0));
			else if (jumped || resume) {
				int n = q.noteAt(s0);
				if (n >= 0) startNote(0, q.st[n].pitch, 0.01f * q.st[n].vel, n + q.st[n].len - s0);
				else endNote(0);
			}
			resume = false;
		}
		const DcLines* c = cur.load();
		for (int v = 0; v < DC_V; v++) {
			if (!c || !on[v]) { if (sounding[v + 1] || gate[v + 1].isHigh()) endNote(v + 1); continue; }
			int t = s0 % c->steps;
			const DcLines::Cell& q = c->at[v][t];
			DcLines::Cell u;
			if (q.len) startNote(v + 1, q.semis, q.vel, q.len);
			else if (jumped || swapped) {
				if (!c->sounding(v, t, u)) endNote(v + 1);
				// the same note in the new lines goes on sounding
				else if (sounding[v + 1] != u.len || semiNow[v + 1] != u.semis) startNote(v + 1, u.semis, u.vel, u.len);
			}
		}
		swapped = false;
	}

	void advance() {
		int len = clamp(seq.len, 1, IQ_MAXSTEP), b = barSteps();
		bool first = pos < 0, jumped = false;
		int was = pos, next = first ? 0 : (pos + 1) % len;
		barPos = first ? 0 : (barPos + 1) % b;
		if (barNext) {
			barNext = false;
			barPos = 0;
			// A sequence that is not whole bars long runs against the bar on purpose, so
			// BAR leaves it where it is.
			if (len % b == 0 && next % b) {
				int r = next % b;
				next = (r <= b / 2 ? next - r : next + b - r) % len;
				jumped = true;
			}
		}
		else if (len % b == 0) barPos = next % b;
		bool phrase = next == 0;
		pos = next;
		if (phrase && !first) eoc.trigger(1e-3f);      // every line loops with the sequence, so one trigger is all of them
		recordStep(was);
		if (atPhrase && !soon ? phrase : barPos == 0 || phrase) land();
		playStep(jumped);
	}
	void restart() {
		if (rec == REC_ON) closeAt(nearEnd());
		pos = -1; barPos = 0; barNext = false; skipMeasure = true;
		for (int l = 0; l < DC_LINES; l++) endNote(l);
	}
	// The BAR input says how long a bar is, once it has said it twice.
	// `late`: the clock that began this bar has been counted already.
	void measureBar(bool late) {
		if (late) sinceBar--;
		if (sinceBar == lastBar && sinceBar != barSteps())
			for (int m = 0; m < IQ_NMETER; m++) if (IQ_METER[m].steps == sinceBar) { meter = m; break; }
		lastBar = sinceBar;
		sinceBar = late ? 1 : 0;
	}

	// ── recording ───────────────────────────────────────────────────────
	// While REC is on, what comes in is written over the sequence at the step it is
	// played on, and the steps nothing is played on are cleared. The REC gate starts and
	// stops it at the nearest step. The button waits for a bar and records one pass, or
	// until it is pressed again. However it ends, what was played is kept, unless
	// nothing was.
	//
	// A note goes on the step it began nearest to, so one played just before a step
	// belongs to that step.
	bool passing() const { return rec == REC_ON || (rec == REC_WAIT && !recByGate); }      // the input is heard on the SEQ outputs
	// the sequence, or a take that is about to become it
	const IqSeq& heard() const { return takeState.load() != NO_TAKE ? ready : seq; }
	bool firstHalf() const { return pos >= 0 && sinceEdge < 0.5 * period; }
	int nearEnd() const { return firstHalf() ? pos : pos + 1; }

	void openNote() {
		recEarly = !firstHalf();
		recStep = recEarly ? (pos + 1) % std::max(1, take.len) : pos;
		recHeld = false;
	}
	// the note being recorded ends before step `end`
	void closeAt(int end) {
		if (recStep < 0) return;
		int n = recEarly ? 1 : end - recStep;
		// one left over from before, let go in the first half of the step
		if (!(recHeld && n <= 0)) {
			take.put(recStep, recPitch, std::max(1, n), (int)std::round(recVel));
			recNew[recStep] = true; recTick[recStep] = recTicks;
			recNotes++; recTotal++;
		}
		recStep = -1; recEarly = recHeld = false;
	}
	// recording reaches step p: what was there goes, unless it was played just now
	void cover(int p) {
		recUnder = IqStep();
		if (recNew[p] && recTicks - recTick[p] <= 1) return;
		int n = take.noteAt(p);
		if (n >= 0 && n < p) take.st[n].len = (uint8_t)(p - n);
		recUnder = take.st[p];
		take.st[p] = IqStep();
		recNew[p] = false;
	}
	void beginRecord() {
		take = takeBase = heard();
		std::fill(recNew, recNew + IQ_MAXSTEP, false);
		rec = REC_ON;
		recCount = recNotes = recTotal = 0;
		recStep = -1;
		endNote(0);
		cover(pos);
		holdOn();
	}
	// a note already sounding when recording comes to this step
	void holdOn() {
		if (!recGate || recStep >= 0) return;
		recStep = pos; recEarly = false;
		recHeld = recAge >= 0.5 * period + sinceEdge;
	}
	void recordStep(int was) {
		recTicks++;
		if (rec == REC_WAIT && (recByGate || barPos == 0 || pos == 0)) { beginRecord(); return; }
		if (rec != REC_ON) return;
		take.len = clamp(seq.len, 1, IQ_MAXSTEP);
		if (recStep >= 0) {
			if (recEarly) { recEarly = false; recStep = pos; }
			else if (pos != was + 1) closeAt(was + 1);          // the end of the sequence, or a jump
		}
		recCount++;
		if (!recByGate && recCount >= take.len) {
			if (recStep == pos) recStep = -1;               // it belongs to the next time round
			closeAt(pos);
			endRecord();
			return;
		}
		// Under the gate, what there is so far is used each time the sequence comes round,
		// and recording goes on. A time round with nothing played changes nothing.
		if (recByGate && pos == 0) {
			if (recNotes) { takeBase = take; takeDue = true; } else take = takeBase;
			recNotes = 0;
		}
		cover(pos);
		holdOn();
	}
	void stopRecord() {
		if (rec == REC_ON) {
			if (firstHalf() && recCount > 0) {                  // it ended with the step before
				if (recStep == pos) recStep = -1;
				closeAt(pos);
				if (!recNew[pos]) take.st[pos] = recUnder;
			}
			else {
				if (recEarly) recStep = -1;
				closeAt(pos + 1);
			}
			endRecord();
		}
		rec = REC_OFF;
	}
	void endRecord() {
		rec = REC_OFF; recStep = -1; recEarly = recHeld = false;
		if (recNotes) { takeBase = take; takeDue = true; }
		recSaid = recTotal ? recTotal : -1;
		resume = true;
	}
	void recordIn(float dt) {
		bool g = inputs[REC_GATE_INPUT].getVoltage() >= (recGate ? 0.1f : 1.f);
		float p = inputs[REC_VOCT_INPUT].getVoltage() * 12.f - root;
		if (g && !recGate) {
			recAge = 0.0;
			recPitch = p;
			recVel = inputs[REC_VEL_INPUT].isConnected() ? clamp(inputs[REC_VEL_INPUT].getVoltage() * 10.f, 1.f, 100.f) : 80.f;
			if (rec == REC_ON) openNote();
		}
		// a pitch that arrives a moment after its gate is still that note's
		else if (g && recAge < 0.003) recPitch = p;
		// under one long gate, a new pitch is a new note
		else if (g && std::fabs(p - recPitch) > 0.4f) {
			if (rec == REC_ON) {
				int e = nearEnd();
				if (recStep >= 0 && !recEarly && e > recStep) closeAt(e);
				openNote();
			}
			recPitch = p; recAge = 0.0;
		}
		recAge += dt;
		if (!g && recGate && rec == REC_ON) closeAt(nearEnd());
		recGate = g;
	}
	// The take becomes the sequence: from the screen, so that it can be undone, or
	// from here if there is no screen.
	bool useTake() {
		int want = TAKE;
		if (!takeState.compare_exchange_strong(want, TAKING)) return false;
		int r = seq.reps;
		seq = ready; seq.reps = r;
		takeState = NO_TAKE;
		return true;
	}

	void process(const ProcessArgs& args) override {
		float dt = args.sampleTime;
		frame++;
		if ((frame & 31) == 1) readKnobs();
		collect();

		int ask = newReq.load() ? newReq.exchange(0) : 0;
		if (newBtn.process(params[NEW_PARAM].getValue() > 0.5f ? 10.f : 0.f, 0.1f, 1.f)) ask = 1;
		if (newTrig.process(inputs[NEW_INPUT].getVoltage(), 0.1f, 1.f)) ask = 1;
		if (ask) newLines(ask);

		if (recBtn.process(params[REC_PARAM].getValue() > 0.5f ? 10.f : 0.f, 0.1f, 1.f)) {
			if (rec == REC_OFF) { rec = REC_WAIT; recByGate = false; endNote(0); }
			else stopRecord();
		}
		if (resetTrig.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f)) restart();

		sinceEdge += dt;
		bool bar = barTrig.process(inputs[BAR_INPUT].getVoltage(), 0.1f, 1.f);
		bool clk = clockTrig.process(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f);
		if (bar) {
			// a bar up to 5 ms after its clock belongs to that clock
			bool late = !clk && pos >= 0 && sinceEdge < std::min(0.005, 0.25 * period);
			measureBar(late);
			if (late) {
				int b = barSteps(), len = clamp(seq.len, 1, IQ_MAXSTEP);
				if (barPos) {
					barPos = 0;
					if (len % b == 0 && pos % b) { int r = pos % b; pos = (r <= b / 2 ? pos - r : pos + b - r) % len; }
					if (pos == 0) eoc.trigger(1e-3f);
					if (!atPhrase || pos == 0) land();
					playStep(true);
				}
			}
			else barNext = true;
		}
		if (clk) {
			if (!skipMeasure && sinceEdge > 0.002 && sinceEdge < 4.0) period = sinceEdge;
			skipMeasure = false;
			sinceEdge = 0.0;
			running = true;
			sinceBar++;
			readKnobs();
			advance();
		}
		else if (running && sinceEdge > std::max(1.0, 3.0 * period)) {
			// the clock has stopped: nothing to wait for any more
			running = false;
			skipMeasure = true;
			if (rec == REC_ON) {
				bool again = recByGate;
				stopRecord();
				if (again) rec = REC_WAIT;                      // the gate is still high: from the next clock
			}
			land();
			swapped = false;
		}
		if (recTrig.process(inputs[REC_INPUT].getVoltage(), 0.1f, 1.f)) {
			recByGate = true;
			if (rec != REC_ON) { rec = REC_WAIT; if (running && firstHalf()) beginRecord(); }
		}
		else if (recByGate && rec != REC_OFF && !recTrig.isHigh()) stopRecord();
		recordIn(dt);
		if (takeDue && takeState.load() == NO_TAKE) { ready = takeBase; takeDue = false; takeWait = 0.f; soon = true; takeState = TAKE; }
		if (takeState.load() == TAKE && (takeWait += dt) > 0.25f) useTake();

		for (int l = 0; l < DC_LINES; l++) {
			bool g = gate[l].process(dt);
			float v = (sfs::busSnap(semiNow[l], sc) + root) / 12.f + oct[l], w = velOut[l] * 10.f;
			if (l == 0 && passing()) {                 // what is being recorded is heard on its own outputs
				g = recGate; v = inputs[REC_VOCT_INPUT].getVoltage(); w = recVel * 0.1f;
			}
			// the pitch stays where it was while nothing sounds
			outputs[VOCT_OUTPUT + l].setVoltage(v);
			outputs[GATE_OUTPUT + l].setVoltage(g ? 10.f : 0.f);
			outputs[VEL_OUTPUT + l].setVoltage(w);
		}
		outputs[EOC_OUTPUT].setVoltage(eoc.process(dt) ? 10.f : 0.f);
		if (landed > 0.f) landed -= dt;
		if ((frame & 255) == 0) {
			bool blink = std::fmod(frame * dt, 0.3f) < 0.15f;
			lights[NEW_LIGHT].setBrightness(landed > 0.f ? 1.f : coming() && blink ? 0.8f : 0.f);
			lights[REC_LIGHT].setBrightness(rec == REC_ON ? 1.f : rec == REC_WAIT && blink ? 0.8f : 0.f);
		}
	}

	// ── saving ──────────────────────────────────────────────────────────
	json_t* dataToJson() override {
		json_t* r = json_object();
		json_t* q = json_object();
		json_object_set_new(q, "len", json_integer(seq.len));
		json_t* ns = json_array();
		for (int i = 0; i < IQ_MAXSTEP; i++)
			if (seq.st[i].len) json_array_append_new(ns, json_pack("[i,f,i,i]", i, (double)seq.st[i].pitch, (int)seq.st[i].len, (int)seq.st[i].vel));
		json_object_set_new(q, "notes", ns);
		json_object_set_new(r, "sequence", q);
		json_t* vs = json_array();
		for (int v = 0; v < DC_V; v++) {
			json_t* k = json_object();
			json_object_set_new(k, "on", json_boolean(on[v]));
			json_object_set_new(k, "mode", json_integer(mode[v]));
			std::string h, w;
			for (int b = 0; b < descant::MAXCELL; b++) { h += string::f("%08x", seed[v][b]); w += string::f("%08x", seedWas[v][b]); }
			json_object_set_new(k, "seeds", json_string(h.c_str()));
			json_object_set_new(k, "seedsBefore", json_string(w.c_str()));
			json_array_append_new(vs, k);
		}
		json_object_set_new(r, "voices", vs);
		json_t* os = json_array();
		for (int o : oct) json_array_append_new(os, json_integer(o));
		json_object_set_new(r, "octaves", os);
		json_object_set_new(r, "meter", json_integer(meter));
		json_object_set_new(r, "atPhrase", json_boolean(atPhrase));
		json_object_set_new(r, "share", json_integer(share));
		json_object_set_new(r, "gateLen", json_integer(gateLen));
		json_object_set_new(r, "tab", json_integer(tab));
		json_object_set_new(r, "lenUnit", json_integer(lenUnit));
		json_object_set_new(r, "rowBase", json_integer(rowBase));
		sfs::rootCvToJson(r, rootCvMode);
		return r;
	}
	static int gi(json_t* o, const char* k, int def, int lo, int hi) {
		json_t* v = json_object_get(o, k);
		return v ? clamp((int)json_integer_value(v), lo, hi) : def;
	}
	static void seedsFrom(json_t* k, const char* name, uint32_t* out) {
		const char* h = json_string_value(json_object_get(k, name));
		if (!h) return;
		std::string s = h;
		for (int b = 0; b < descant::MAXCELL && (size_t)(b + 1) * 8 <= s.size(); b++) out[b] = (uint32_t)std::strtoul(s.substr(b * 8, 8).c_str(), NULL, 16);
	}
	void dataFromJson(json_t* r) override {
		if (json_t* q = json_object_get(r, "sequence")) {
			IqSeq n;
			n.len = gi(q, "len", 16, 1, IQ_MAXSTEP);
			json_t* ns = json_object_get(q, "notes");
			for (size_t i = 0; i < json_array_size(ns); i++) {
				json_t* a = json_array_get(ns, i);
				int s = (int)json_integer_value(json_array_get(a, 0));
				if (s < 0 || s >= IQ_MAXSTEP) continue;
				n.st[s].pitch = clamp((float)json_number_value(json_array_get(a, 1)), -120.f, 120.f);
				n.st[s].len = (uint8_t)clamp((int)json_integer_value(json_array_get(a, 2)), 1, IQ_MAXSTEP - s);
				n.st[s].vel = (uint8_t)clamp((int)json_integer_value(json_array_get(a, 3)), 1, 100);
			}
			seq = n;
		}
		json_t* vs = json_object_get(r, "voices");
		for (int v = 0; v < std::min(DC_V, (int)json_array_size(vs)); v++) {
			json_t* k = json_array_get(vs, v);
			json_t* o = json_object_get(k, "on");
			on[v] = o ? json_boolean_value(o) : true;
			mode[v] = gi(k, "mode", 0, 0, descant::MODES - 1);
			seedsFrom(k, "seeds", seed[v]);
			seedsFrom(k, "seedsBefore", seedWas[v]);
		}
		json_t* os = json_object_get(r, "octaves");
		for (int l = 0; l < std::min(DC_LINES, (int)json_array_size(os)); l++) oct[l] = clamp((int)json_integer_value(json_array_get(os, l)), -3, 3);
		meter = gi(r, "meter", 2, 0, IQ_NMETER - 1);
		if (json_t* a = json_object_get(r, "atPhrase")) atPhrase = json_boolean_value(a);
		share = gi(r, "share", 0, 0, 2);
		gateLen = gi(r, "gateLen", sfs::PW_100, 0, sfs::NUM_PULSE_WIDTHS - 1);
		tab = gi(r, "tab", 0, 0, 1);
		lenUnit = gi(r, "lenUnit", 0, 0, 2);
		rowBase = gi(r, "rowBase", 0, -200, 200);
		centre = !json_object_get(r, "rowBase");
		sfs::rootCvFromJson(r, this, ROOT_INPUT, rootCvMode);
	}
};

// ── the screen ──────────────────────────────────────────────────────────────
static const float DC_SX = 5.08f, DC_SY = 10.16f, DC_SW = 152.4f, DC_SH = 60.96f;
static const float DC_HY = 1.3f, DC_HH = 4.2f;                        // the header row
static const float DC_X0 = 8.2f, DC_XW = 142.7f;                      // the roll
static const float DC_RY = 6.8f, DC_RH = 36.4f;                       // every line
static const float DC_EH = 28.f, DC_VY = 35.8f, DC_VH = 7.4f;         // the sequence, and its velocities
static const float DC_CY = 44.6f, DC_CH = 4.6f, DC_CP = 35.9f, DC_CW = 35.f, DC_CN = 7.4f, DC_CO = 13.4f;   // a cell for each line
static const float DC_FY = 50.8f, DC_FH = 8.8f;                       // the foot: over the knobs, what each is set to
static const float DC_STATX = 109.4f, DC_STATW = 41.5f;
// panel columns
static const float DC_KY = 86.36f, DC_JY = 101.6f, DC_BY = 118.11f;
static const float DC_KX[6] = {10.16f, 30.48f, 50.8f, 71.12f, 91.44f, 106.68f};
static const float DC_BX[8] = {10.16f, 22.86f, 35.56f, 50.8f, 60.96f, 72.39f, 82.55f, 92.71f};
static const float DC_EX = 106.68f;                                   // EOC, in line with the VEL outputs
static const float DC_OX[DC_LINES] = {121.92f, 132.08f, 142.24f, 152.4f};
static const float DC_OY[3] = {90.17f, 104.14f, 118.11f};

template <class F> static void dcEdit(Descant* m, const char* name, F f) {
	json_t* b = iqBefore(m);
	f();
	iqAfter(m, name, b);
}

static Descant* descantPreview() {
	Descant* m = new Descant();
	for (int v = 0; v < DC_V; v++) for (int b = 0; b < descant::MAXCELL; b++) m->seed[v][b] = descant::mix(v * 97u + b + 5u);
	m->params[Descant::RHYTHM_PARAM].setValue(2.f);
	m->readKnobs();
	m->serviceOnce(0.0);
	m->collect();
	// a variation on its way
	for (int v = 0; v < DC_V; v++) for (int b = 8; b < 16; b++) m->seed[v][b] = descant::mix(v * 53u + b + 900u);
	m->newCount++;
	m->running = true;
	m->pos = 21; m->barPos = 5;
	m->serviceOnce(0.0);
	m->collect();
	return m;
}
SFS_PREVIEW(Descant, descantPreview);

struct DescantDisplay : OpaqueWidget {
	Descant* module = nullptr;
	sfs::PreviewInstance<Descant> preview;
	std::shared_ptr<Font> font;
	enum Drag { D_NONE, D_SCROLL, D_NOTE, D_MOVE, D_SIZE, D_VEL };
	Drag drag = D_NONE;
	Vec dragPos, mouse = Vec(-1.f, -1.f);
	float dragVal = 0.f;
	IqSeq before;                 // the sequence as it was when a note was picked up
	int noteS = 0, noteRow = 0, grabS = 0, grabRow = 0;
	bool moved = false;
	json_t* undoJ = nullptr;
	double saidAt = -100.0;
	int said = 0;
	~DescantDisplay() override { if (undoJ) json_decref(undoJ); }

	float s() const { return box.size.x / DC_SW; }
	IqSeq& S() { return module->seq; }
	static bool in(Vec p, float x, float y, float w, float h) { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
	static float tabX(int t) { return t ? 19.4f : 1.5f; }
	static float tabW(int t) { return t ? 16.4f : 17.4f; }
	static float cellX(int l) { return DC_X0 - 1.f + l * DC_CP; }
	NVGcolor colour(int l) const {
		return l == 0 ? sfs::SCREEN_TEXT : l == 1 ? sfs::SCREEN_BLUE : l == 2 ? nvgRGB(0xB0, 0x6A, 0xE0) : nvgRGB(0x5F, 0xC9, 0x6A);
	}
	int unit() const { return module->lenUnit == 0 ? module->barSteps() : module->lenUnit == 1 ? module->beatSteps() : 1; }

	void onHover(const HoverEvent& e) override { mouse = e.pos.div(s()); OpaqueWidget::onHover(e); }
	void onLeave(const LeaveEvent& e) override { mouse = Vec(-1.f, -1.f); OpaqueWidget::onLeave(e); }

	// ── the sequence's roll ─────────────────────────────────────────────
	int rows() const { return clamp(2 * module->sc.size + 1, 12, 20); }
	float rowH() const { return DC_EH / rows(); }
	float stepW() const { return DC_XW / std::max(1, module->seq.len); }
	int stepAt(float x) const { return (int)std::floor((x - DC_X0) / stepW()); }
	int rowAt(float y) const { return module->rowBase + rows() - 1 - (int)std::floor((y - DC_RY) / rowH()); }
	float rowY(int deg) const { return DC_RY + (rows() - 1 - (deg - module->rowBase)) * rowH(); }
	void fit() {
		int lo = 10000, hi = -10000, n = rows();
		const IqSeq& q = S();
		for (int i = 0; i < q.len; i++)
			if (q.st[i].len) { int d = iqDegree(q.st[i].pitch, module->sc); lo = std::min(lo, d); hi = std::max(hi, d); }
		if (lo > hi) return;
		if (module->centre || lo < module->rowBase || hi >= module->rowBase + n) module->rowBase = lo - std::max(0, (n - (hi - lo + 1)) / 2);
		module->centre = false;
	}
	float gripW() const { return std::min(1.6f, 0.4f * stepW()); }
	int noteHit(Vec p, int& n) {          // 0 none, 1 its body (moves it), 2 its right end (its length)
		n = -1;
		if (!in(p, DC_X0, DC_RY, DC_XW, DC_EH)) return 0;
		n = S().noteAt(clamp(stepAt(p.x), 0, S().len - 1));
		if (n < 0 || iqDegree(S().st[n].pitch, module->sc) != rowAt(p.y)) { n = -1; return 0; }
		return DC_X0 + std::min(n + (int)S().st[n].len, S().len) * stepW() - p.x < gripW() ? 2 : 1;
	}
	std::string lenText(int L) const {
		int b = module->barSteps(), t = module->beatSteps();
		if (L % b == 0) return string::f("%d BAR%s", L / b, L == b ? "" : "S");
		if (t > 1 && L % t == 0) return string::f("%d BEAT%s", L / t, L == t ? "" : "S");
		return string::f("%d STEP%s", L, L == 1 ? "" : "S");
	}

	// ── menus ───────────────────────────────────────────────────────────
	void lineMenu(int l) {
		Descant* m = module;
		ui::Menu* menu = createMenu();
		menu->addChild(createMenuLabel(l ? string::f("Voice %d", l) : "Sequence"));
		if (l) {
			int v = l - 1;
			menu->addChild(createCheckMenuItem("On", "", [=]() { return m->on[v]; }, [=]() { dcEdit(m, "switch voice", [=]() { m->on[v] = !m->on[v]; }); }));
			menu->addChild(createMenuItem("New line for this voice", "", [=]() { m->newReq = l + 1; }));
			menu->addChild(new MenuSeparator);
			for (int k = 0; k < descant::MODES; k++)
				menu->addChild(createCheckMenuItem(DC_MODE_LONG[k], "", [=]() { return m->mode[v] == k; }, [=]() { dcEdit(m, "set voice", [=]() { m->mode[v] = k; }); }));
			menu->addChild(new MenuSeparator);
		}
		for (int o = 3; o >= -3; o--)
			menu->addChild(createCheckMenuItem(o ? string::f("%d octave%s %s", std::abs(o), std::abs(o) == 1 ? "" : "s", o > 0 ? "up" : "down") : "No octave shift", "",
				[=]() { return m->oct[l] == o; }, [=]() { dcEdit(m, "set octave", [=]() { m->oct[l] = o; }); }));
	}
	void lengthMenu() {
		Descant* m = module;
		ui::Menu* menu = createMenu();
		menu->addChild(createMenuLabel("Length of the sequence"));
		for (int b = 1; b <= IQ_MAXBARS; b++)
			menu->addChild(createCheckMenuItem(string::f("%d bar%s", b, b == 1 ? "" : "s"), "", [=]() { return m->seq.len == b * m->barSteps(); },
				[=]() { dcEdit(m, "set length", [=]() { m->seq.setLen(b * m->barSteps()); }); }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexPtrSubmenuItem("The arrows change it by", {"a bar", "a beat", "a step"}, &m->lenUnit));
	}
	static void seqItems(ui::Menu* menu, Descant* m) {
		auto move = [m](int deg, int per) {
			for (int i = 0; i < IQ_MAXSTEP; i++) if (m->seq.st[i].len) {
				IqStep& t = m->seq.st[i];
				t.pitch = deg ? m->sc.degree(iqDegree(t.pitch, m->sc) + deg) : t.pitch + per * m->sc.period;
			}
			m->centre = true;
		};
		menu->addChild(createMenuItem("Copy", "", [=]() { iqClip() = m->seq; iqClipSet() = true; }));
		menu->addChild(createMenuItem("Paste", "also from Incquencer", [=]() { dcEdit(m, "paste", [=]() { m->seq = iqClip(); m->centre = true; }); }, !iqClipSet()));
		menu->addChild(createMenuItem("Clear", "", [=]() { dcEdit(m, "clear", [=]() { m->seq.clear(); }); }));
		menu->addChild(createMenuItem("Up one step of the scale", "", [=]() { dcEdit(m, "transpose", [=]() { move(1, 0); }); }));
		menu->addChild(createMenuItem("Down one step of the scale", "", [=]() { dcEdit(m, "transpose", [=]() { move(-1, 0); }); }));
		menu->addChild(createMenuItem("Up an octave", "", [=]() { dcEdit(m, "transpose", [=]() { move(0, 1); }); }));
		menu->addChild(createMenuItem("Down an octave", "", [=]() { dcEdit(m, "transpose", [=]() { move(0, -1); }); }));
	}

	// ── mouse ───────────────────────────────────────────────────────────
	void onButton(const ButtonEvent& e) override {
		if (!module || e.action != GLFW_PRESS) { OpaqueWidget::onButton(e); return; }
		if (undoJ) json_decref(undoJ);
		undoJ = e.button == GLFW_MOUSE_BUTTON_LEFT ? iqBefore(module) : nullptr;
		press(e.pos.div(s()), e.button);
		dragPos = e.pos;
		if (undoJ && (drag == D_NONE || drag == D_SCROLL)) { json_decref(undoJ); undoJ = nullptr; }
		e.consume(this);
	}
	void press(Vec p, int button) {
		Descant* m = module;
		drag = D_NONE;
		bool right = button == GLFW_MOUSE_BUTTON_RIGHT;
		if (!right && button != GLFW_MOUSE_BUTTON_LEFT) return;
		if (p.y < DC_RY - 0.4f) {
			for (int t = 0; t < 2; t++) if (in(p, tabX(t), DC_HY, tabW(t), DC_HH)) { m->tab = t; if (t) fit(); return; }
			if (in(p, 48.f, 0.f, 26.f, 6.f)) {
				if (right || (p.x >= 53.f && p.x < 69.f)) { lengthMenu(); return; }
				int u = unit(), k = p.x < 53.f ? (S().len + u - 1) / u - 1 : S().len / u + 1;
				k = clamp(k * u, u, IQ_MAXBARS * m->barSteps());
				dcEdit(m, "set length", [=]() { m->seq.setLen(k); });
				return;
			}
			if (in(p, 119.f, DC_HY, 13.f, DC_HH)) dcEdit(m, "new lines at the bar", [=]() { m->atPhrase = false; });
			else if (in(p, 132.6f, DC_HY, 18.3f, DC_HH)) dcEdit(m, "new lines at the phrase", [=]() { m->atPhrase = true; });
			return;
		}
		if (p.y >= DC_CY && p.y < DC_CY + DC_CH) {
			int l = clamp((int)std::floor((p.x - cellX(0)) / DC_CP), 0, DC_LINES - 1);
			float x = p.x - cellX(l);
			if (x < 0.f || x >= DC_CW) return;
			if (right) { lineMenu(l); return; }
			if (x >= DC_CW - DC_CO) {
				int d = x < DC_CW - 0.5f * DC_CO ? -1 : 1;
				dcEdit(m, "set octave", [=]() { m->oct[l] = clamp(m->oct[l] + d, -3, 3); });
			}
			else if (l && x < DC_CN) dcEdit(m, "switch voice", [=]() { m->on[l - 1] = !m->on[l - 1]; });
			else if (l) dcEdit(m, "set voice", [=]() { m->mode[l - 1] = (m->mode[l - 1] + 1) % descant::MODES; });
			return;
		}
		if (m->tab == 0) return;
		if (right && in(p, 0.f, DC_RY, DC_SW, DC_RH)) { ui::Menu* menu = createMenu(); menu->addChild(createMenuLabel("Sequence")); seqItems(menu, m); return; }
		if (right) return;
		if (in(p, 0.f, DC_RY, DC_X0, DC_EH)) { drag = D_SCROLL; dragVal = (float)m->rowBase; return; }
		if (in(p, DC_X0, DC_VY, DC_XW, DC_VH)) { drag = D_VEL; setVel(p); return; }
		if (!in(p, DC_X0, DC_RY, DC_XW, DC_EH)) return;
		int st = clamp(stepAt(p.x), 0, S().len - 1), row = rowAt(p.y), n, hit = noteHit(p, n);
		before = S(); moved = false;
		if (hit) { noteS = n; noteRow = row; grabS = st; grabRow = row; drag = hit == 2 ? D_SIZE : D_MOVE; return; }
		noteS = st; noteRow = row;
		S().put(st, m->sc.degree(row), 1, 80);
		drag = D_NOTE;
	}
	void setVel(Vec p) {
		int st = stepAt(p.x);
		if (st < 0 || st >= S().len) return;
		int n = S().noteAt(st);
		if (n >= 0) S().st[n].vel = (uint8_t)clamp((int)std::round(100.f * (1.f - (p.y - DC_VY) / DC_VH)), 1, 100);
	}
	void onDragMove(const DragMoveEvent& e) override {
		if (!module || drag == D_NONE) return;
		float z = getAbsoluteZoom();
		Vec d = e.mouseDelta.div(z > 0.f ? z : 1.f);
		dragPos = dragPos.plus(d);
		dragTo(dragPos.div(s()), d.div(s()));
	}
	void dragTo(Vec p, Vec d) {
		Descant* m = module;
		int st = clamp(stepAt(p.x), noteS, S().len - 1);
		if (drag == D_SCROLL) { dragVal = clamp(dragVal + d.y / rowH(), -200.f, 200.f); m->rowBase = (int)std::round(dragVal); }
		else if (drag == D_VEL) setVel(p);
		else if (drag == D_NOTE) { IqSeq q = before; q.put(noteS, m->sc.degree(noteRow), st - noteS + 1, 80); S() = q; }
		else if (drag == D_SIZE) {
			moved = true;
			IqSeq q = before; IqStep n = q.st[noteS];
			q.st[noteS].len = 0; q.put(noteS, n.pitch, st - noteS + 1, n.vel); S() = q;
		}
		else if (drag == D_MOVE) {
			int ds = stepAt(p.x) - grabS, dr = rowAt(p.y) - grabRow;
			if (!moved && !ds && !dr) return;
			moved = true;
			IqSeq q = before; IqStep n = q.st[noteS];
			q.st[noteS].len = 0;
			q.put(clamp(noteS + ds, 0, q.len - 1), dr ? m->sc.degree(noteRow + dr) : n.pitch, n.len, n.vel);
			S() = q;
		}
	}
	void onDragEnd(const DragEndEvent& e) override {
		if (module) {
			// a click on a note, with no drag, removes it
			if ((drag == D_MOVE || drag == D_SIZE) && !moved) S().st[noteS].len = 0;
			drag = D_NONE;
			if (undoJ) { iqAfter(module, "edit sequence", undoJ); undoJ = nullptr; }
		}
		OpaqueWidget::onDragEnd(e);
	}
	void step() override {
		preview.step();
		if (Descant* m = module) {
			if (m->takeState.load() == Descant::TAKE) { dcEdit(m, "record sequence", [=]() { m->useTake(); }); m->centre = true; }
			if (m->centre && m->tab == 1) fit();
			if (int k = m->recSaid.exchange(0)) { said = k; saidAt = system::getTime(); }
		}
		OpaqueWidget::step();
	}

	// ── drawing ─────────────────────────────────────────────────────────
	void rect(NVGcontext* vg, float x, float y, float w, float h, NVGcolor c, float r = 0.f) {
		float k = s();
		nvgBeginPath(vg);
		if (r > 0.f) nvgRoundedRect(vg, x * k, y * k, w * k, h * k, r * k); else nvgRect(vg, x * k, y * k, w * k, h * k);
		nvgFillColor(vg, c); nvgFill(vg);
	}
	void frame(NVGcontext* vg, float x, float y, float w, float h, NVGcolor c, float lw = 0.25f, float r = 0.2f) {
		float k = s();
		nvgBeginPath(vg);
		nvgRoundedRect(vg, x * k, y * k, w * k, h * k, r * k);
		nvgStrokeColor(vg, c); nvgStrokeWidth(vg, lw * k); nvgStroke(vg);
	}
	void text(NVGcontext* vg, float x, float y, const std::string& t, NVGcolor c, int align = NVG_ALIGN_CENTER, float size = sfs::TYPE_SCREEN_SMALL) {
		sfs::screenFont(vg, font, size);
		nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, c);
		nvgText(vg, x * s(), y * s(), t.c_str(), NULL);
	}
	void tri(NVGcontext* vg, float x, float y, float dir, NVGcolor c) {
		float k = s();
		nvgBeginPath(vg);
		nvgMoveTo(vg, (x + 0.75f * dir) * k, y * k); nvgLineTo(vg, (x - 0.55f * dir) * k, (y - 0.95f) * k); nvgLineTo(vg, (x - 0.55f * dir) * k, (y + 0.95f) * k);
		nvgClosePath(vg); nvgFillColor(vg, c); nvgFill(vg);
	}
	void button(NVGcontext* vg, float x, float y, float w, float h, const std::string& t, bool lit) {
		rect(vg, x, y, w, h, lit ? sfs::SCREEN_DEEP : sfs::SCREEN_PURP, 0.4f);
		text(vg, x + 0.5f * w, y + 0.5f * h, t, lit ? nvgRGB(0xFF, 0xFF, 0xFF) : sfs::SCREEN_DIM);
	}

	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, mm2px(1.27f));
		nvgFillColor(args.vg, sfs::SCREEN_BG);
		nvgFill(args.vg);
	}
	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) { OpaqueWidget::drawLayer(args, layer); return; }
		Descant* real = module;
		if (!module) module = preview.draw(descantPreview);
		font = sfs::screenFontFace();
		if (font) {
			NVGcontext* vg = args.vg;
			nvgSave(vg);
			nvgScissor(vg, 0, 0, box.size.x, box.size.y);
			drawHeader(vg);
			if (module->tab == 0) drawLines(vg); else drawSequence(vg);
			drawCells(vg);
			drawFoot(vg);
			nvgRestore(vg);
		}
		module = real;
	}
	void drawHeader(NVGcontext* vg) {
		Descant* m = module;
		static const char* const T[2] = {"ALL LINES", "SEQUENCE"};
		for (int t = 0; t < 2; t++) button(vg, tabX(t), DC_HY, tabW(t), DC_HH, T[t], m->tab == t);
		float y = DC_HY + 0.5f * DC_HH;
		text(vg, 40.f, y, "LENGTH", sfs::SCREEN_DIM, NVG_ALIGN_LEFT);
		tri(vg, 51.5f, y, -1.f, sfs::SCREEN_TEXT);
		text(vg, 61.f, y, lenText(m->seq.len), sfs::SCREEN_TEXT);
		tri(vg, 70.5f, y, 1.f, sfs::SCREEN_TEXT);
		text(vg, 118.f, y, "NEW LINES COME IN AT THE NEXT", sfs::SCREEN_DIM, NVG_ALIGN_RIGHT);
		button(vg, 119.f, DC_HY, 13.f, DC_HH, "BAR", !m->atPhrase);
		button(vg, 132.6f, DC_HY, 18.3f, DC_HH, "PHRASE", m->atPhrase);
	}
	void grid(NVGcontext* vg, float y, float h) {
		Descant* m = module;
		int len = m->seq.len, bar = m->barSteps(), beat = m->beatSteps();
		float sw = stepW();
		for (int i = 0; i <= len; i++) {
			bool B = i % bar == 0, T = i % beat == 0;
			if (!B && !T && sw < 1.5f) continue;
			float lw = B ? 0.32f : T ? 0.2f : 0.1f;
			rect(vg, DC_X0 + i * sw - 0.5f * lw, y, lw, h, B ? sfs::SCREEN_DIM : nvgTransRGBAf(sfs::SCREEN_DIM, T ? 0.45f : 0.25f));
		}
	}
	// where the new lines take over: a line down the roll with their arrival on it
	void arrival(NVGcontext* vg, float y, float h) {
		Descant* m = module;
		if (!m->running || !m->pend.load()) return;
		int at = std::max(0, m->pos) + m->stepsToGo();
		float x = DC_X0 + (at >= m->seq.len ? 0 : at) * stepW();
		rect(vg, x - 0.3f, y, 0.6f, h, sfs::SCREEN_HOT);
		rect(vg, x - 0.3f, y, 7.4f, 2.8f, sfs::SCREEN_HOT);
		text(vg, x + 3.4f, y + 1.45f, "NEW", sfs::SCREEN_BG);
	}

	bool recorded(int i) const { return module->rec == Descant::REC_ON && module->recNew[i]; }
	// Every line on one pitch axis. What is coming is drawn as outlines over what is
	// playing, which dims.
	void drawLines(NVGcontext* vg) {
		Descant* m = module;
		const DcLines* c = m->cur.load(); const DcLines* p = m->pend.load();
		const IqSeq& q = m->rec == Descant::REC_ON ? m->take : m->seq;
		float lo = 1e9f, hi = -1e9f;
		auto see = [&](float v) { lo = std::min(lo, v); hi = std::max(hi, v); };
		for (int i = 0; i < q.len; i++) if (q.st[i].len) see(sfs::busSnap(q.st[i].pitch, m->sc) + 12.f * m->oct[0]);
		for (const DcLines* l : {c, p}) if (l) for (int v = 0; v < DC_V; v++) if (m->on[v]) for (int t = 0; t < l->steps; t++) if (l->at[v][t].len) see(l->at[v][t].semis + 12.f * m->oct[v + 1]);
		if (lo > hi) { lo = 0.f; hi = 12.f; }
		lo -= 1.5f; hi += 1.5f;
		if (hi - lo < 24.f) { float a = 0.5f * (24.f - hi + lo); lo -= a; hi += a; }
		float k = DC_RH / (hi - lo), nh = clamp(k * 0.95f, 0.75f, 1.6f), sw = stepW();
		auto Y = [&](float v) { return DC_RY + (hi - v) * k - 0.5f * nh; };
		rect(vg, DC_X0, DC_RY, DC_XW, DC_RH, nvgTransRGBAf(sfs::SCREEN_PURP, 0.55f));
		for (int o = (int)std::ceil(lo / 12.f); o * 12.f < hi; o++) {
			float y = DC_RY + (hi - o * 12.f) * k;
			rect(vg, DC_X0, y - 0.1f, DC_XW, 0.2f, sfs::SCREEN_PMID);
			text(vg, DC_X0 - 0.9f, y, string::f("%s%d", IQ_NOTE_NAME[m->root % 12], 4 + o), sfs::SCREEN_DIM, NVG_ALIGN_RIGHT, 1.7f);
		}
		grid(vg, DC_RY, DC_RH);
		int now = m->pos;
		if (now >= 0) rect(vg, DC_X0 + now * sw, DC_RY, std::max(0.5f, sw), DC_RH, nvgTransRGBAf(sfs::SCREEN_TEXT, 0.14f));
		// a note, in two pieces where it runs past the end of the loop
		auto bar = [&](int t, int n, int L, float v, NVGcolor col, bool outline) {
			for (int part = 0; part < 2; part++) {
				int a = part ? 0 : t, b = part ? t + n - L : std::min(L, t + n);
				if (b <= a) continue;
				float x = DC_X0 + a * sw + 0.12f, w = (b - a) * sw - 0.24f;
				if (outline) frame(vg, x, Y(v), w, nh, col, 0.24f, 0.15f); else rect(vg, x, Y(v), w, nh, col, 0.15f);
			}
		};
		bool coming = p && m->running;
		if (c) for (int v = DC_V - 1; v >= 0; v--) if (m->on[v]) for (int t = 0; t < c->steps; t++) {
			const DcLines::Cell& e = c->at[v][t];
			if (!e.len) continue;
			bool lit = now >= 0 && m->running && (now % c->steps - t + c->steps) % c->steps < e.len;
			bar(t, e.len, c->steps, e.semis + 12.f * m->oct[v + 1], lit ? nvgRGB(0xFF, 0xFF, 0xFF) : nvgTransRGBAf(colour(v + 1), coming ? 0.42f : 0.95f), false);
		}
		for (int i = 0; i < q.len; i++) if (q.st[i].len)
			bar(i, std::min((int)q.st[i].len, q.len - i), q.len, sfs::busSnap(q.st[i].pitch, m->sc) + 12.f * m->oct[0], recorded(i) ? sfs::SCREEN_HOT : nvgTransRGBAf(colour(0), coming ? 0.6f : 0.85f), false);
		int rs = m->recStep;
		if (m->rec == Descant::REC_ON && rs >= 0 && rs < q.len)
			bar(rs, std::max(1, now + 1 - rs), q.len, sfs::busSnap(m->recPitch, m->sc) + 12.f * m->oct[0], sfs::SCREEN_HOT, false);
		if (coming) for (int v = DC_V - 1; v >= 0; v--) if (m->on[v]) for (int t = 0; t < p->steps; t++) {
			const DcLines::Cell& e = p->at[v][t];
			if (e.len) bar(t, e.len, p->steps, e.semis + 12.f * m->oct[v + 1], colour(v + 1), true);
		}
		arrival(vg, DC_RY, DC_RH);
		if (q.empty()) text(vg, DC_X0 + 0.5f * DC_XW, DC_RY + 0.5f * DC_RH, "Edit the sequence on the SEQUENCE tab, or press REC to record one", sfs::SCREEN_TEXT, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
	}

	void drawSequence(NVGcontext* vg) {
		Descant* m = module;
		const IqSeq& q = m->rec == Descant::REC_ON ? m->take : m->seq;
		int n = rows(), base = m->rowBase, z = std::max(1, m->sc.size);
		float rh = rowH(), sw = stepW();
		for (int d = base; d < base + n; d++) {
			int deg = ((d % z) + z) % z;
			rect(vg, DC_X0, rowY(d), DC_XW, rh - 0.14f, deg == 0 ? sfs::SCREEN_PMID : sfs::SCREEN_PURP);
			if (deg && (rh < 1.7f || z > 9)) continue;
			int si = (int)std::floor(m->sc.degree(d) + m->root + 0.5f);
			text(vg, DC_X0 - 0.9f, rowY(d) + 0.5f * rh, string::f("%s%d", IQ_NOTE_NAME[((si % 12) + 12) % 12], 4 + (int)std::floor(si / 12.f)),
			     deg ? sfs::SCREEN_DIM : sfs::SCREEN_TEXT, NVG_ALIGN_RIGHT, std::min(1.9f, std::max(1.5f, rh * 1.15f)));
		}
		rect(vg, DC_X0, DC_VY, DC_XW, DC_VH, sfs::SCREEN_PURP);
		grid(vg, DC_RY, DC_VY + DC_VH - DC_RY);
		int now = m->pos, lit = -1;
		if (now >= 0 && now < q.len) {
			rect(vg, DC_X0 + now * sw, DC_RY, std::max(0.5f, sw), DC_EH, nvgTransRGBAf(sfs::SCREEN_TEXT, 0.16f));
			if (m->running) lit = q.noteAt(now);
		}
		int hn = -1, hz = 0;
		if (drag == D_SIZE || (drag == D_MOVE && !moved)) { hn = noteS; hz = drag == D_SIZE ? 2 : 1; }
		else if (drag == D_NOTE) { hn = noteS; hz = 2; }
		else if (drag == D_NONE) hz = noteHit(mouse, hn);
		int above = 0, below = 0;
		for (int i = 0; i < q.len; i++) {
			const IqStep& t = q.st[i];
			if (!t.len) continue;
			int d = iqDegree(t.pitch, m->sc);
			float x = DC_X0 + i * sw + 0.08f, w = std::min((int)t.len, q.len - i) * sw - 0.16f;
			NVGcolor c = i == lit ? nvgRGB(0xFF, 0xFF, 0xFF) : recorded(i) ? sfs::SCREEN_HOT : nvgTransRGBAf(sfs::SCREEN_BLUE, 0.45f + 0.0055f * t.vel);
			if (d >= base + n) above++;
			else if (d < base) below++;
			else {
				rect(vg, x, rowY(d), w, rh - 0.14f, sfs::SCREEN_BG, 0.2f);
				rect(vg, x, rowY(d), w, rh - 0.14f, c, 0.2f);
				if (i == hn && hz == 1) frame(vg, x, rowY(d), w, rh - 0.14f, nvgRGB(0xFF, 0xFF, 0xFF), 0.22f);
				rect(vg, x + w - gripW(), rowY(d), i == hn && hz == 2 ? gripW() : 0.2f, rh - 0.14f, nvgRGBA(0xFF, 0xFF, 0xFF, i == hn && hz == 2 ? 0xC0 : 0x50));
			}
			float vh = DC_VH * t.vel / 100.f;
			rect(vg, x, DC_VY + DC_VH - vh, std::max(0.7f, w), vh, c);
		}
		int rs = m->recStep;
		if (m->rec == Descant::REC_ON && rs >= 0 && rs < q.len) {         // the note being played in
			int d = iqDegree(m->recPitch, m->sc);
			float x = DC_X0 + rs * sw + 0.08f, w = std::max(1, now + 1 - rs) * sw - 0.16f, vh = DC_VH * m->recVel / 100.f;
			if (d >= base && d < base + n) rect(vg, x, rowY(d), w, rh - 0.14f, sfs::SCREEN_HOT, 0.2f);
			rect(vg, x, DC_VY + DC_VH - vh, w, vh, sfs::SCREEN_HOT);
		}
		text(vg, DC_X0 - 0.9f, DC_VY + 0.5f * DC_VH, "VEL", sfs::SCREEN_DIM, NVG_ALIGN_RIGHT);
		if (above) text(vg, 0.5f * DC_X0 + 0.5f * DC_SW, DC_RY + 1.3f, "notes above", sfs::SCREEN_TEXT);
		if (below) text(vg, 0.5f * DC_X0 + 0.5f * DC_SW, DC_RY + DC_EH - 1.3f, "notes below", sfs::SCREEN_TEXT);
		arrival(vg, DC_RY, DC_EH);
		if (q.empty() && m->rec == Descant::REC_OFF) text(vg, DC_X0 + 0.5f * DC_XW, DC_RY + 0.5f * DC_EH, "Click to add notes, drag right to lengthen them", sfs::SCREEN_TEXT, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
	}

	void drawCells(NVGcontext* vg) {
		Descant* m = module;
		for (int l = 0; l < DC_LINES; l++) {
			float x = cellX(l), y = DC_CY + 0.5f * DC_CH;
			bool on = !l || m->on[l - 1];
			rect(vg, x, DC_CY, DC_CW, DC_CH, nvgTransRGBAf(sfs::SCREEN_PURP, on ? 1.f : 0.5f), 0.4f);
			rect(vg, x, DC_CY, DC_CN, DC_CH, on ? colour(l) : sfs::SCREEN_PMID, 0.4f);
			text(vg, x + 0.5f * DC_CN, y, l ? string::f("%d", l) : "SEQ", on ? sfs::SCREEN_BG : sfs::SCREEN_DIM);
			if (l) text(vg, x + DC_CN + 1.2f, y, on ? DC_MODE[m->mode[l - 1]] : "OFF", on ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM, NVG_ALIGN_LEFT);
			tri(vg, x + DC_CW - DC_CO + 1.8f, y, -1.f, sfs::SCREEN_DIM);
			text(vg, x + DC_CW - 0.5f * DC_CO, y, m->oct[l] ? string::f("%+d OCT", m->oct[l]) : "0 OCT", m->oct[l] ? sfs::SCREEN_TEXT : sfs::SCREEN_DIM);
			tri(vg, x + DC_CW - 1.8f, y, 1.f, sfs::SCREEN_DIM);
		}
	}

	void drawFoot(NVGcontext* vg) {
		Descant* m = module;
		static const char* const* const NAMES[3] = {DC_RHYTHM, DC_INDEP, DC_TENSION};
		static const int N[3] = {descant::R_STOPS, descant::I_STOPS, descant::T_STOPS};
		for (int k = 0; k < 3; k++) {
			float cx = DC_KX[k + 1] - DC_SX;
			text(vg, cx, DC_FY + 2.4f, NAMES[k][m->stop[k]], sfs::SCREEN_TEXT, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
			for (int i = 0; i < N[k]; i++)
				rect(vg, cx + (i - 0.5f * N[k]) * 3.f + 0.3f, DC_FY + 5.6f, 2.4f, 1.3f, i == m->stop[k] ? sfs::SCREEN_BLUE : sfs::SCREEN_PMID, 0.2f);
		}
		float cx = 0.5f * (DC_KX[4] + DC_KX[5]) - DC_SX;
		text(vg, cx, DC_FY + 2.4f, IQ_NOTE_NAME[m->root % 12], sfs::SCREEN_TEXT, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
		text(vg, cx, DC_FY + 6.2f, string::uppercase(m->sc.label()), sfs::SCREEN_DIM);
		// what happens next
		std::string a, b;
		bool hot = false;
		int bar = m->barSteps(), beat = m->beatSteps();
		if (m->rec == Descant::REC_ON) { 
			int g = m->seq.len - m->recCount, bt = (g + beat - 1) / beat;
			a = "RECORDING";
			b = m->recByGate ? "WHILE REC GATE IS HIGH" : g > bar ? string::f("%d MORE BARS", (g + bar - 1) / bar) : string::f("%d MORE BEAT%s", bt, bt == 1 ? "" : "S");
			hot = true;
		 }
		else if (m->rec == Descant::REC_WAIT) { a = "READY TO RECORD"; b = m->running ? m->recByGate ? "FROM THE NEXT STEP" : "FROM THE NEXT BAR" : "WHEN THE CLOCK STARTS"; hot = true; }
		else if (system::getTime() - saidAt < 3.0) {
			a = said > 0 ? string::f("%d NOTE%s RECORDED", said, said == 1 ? "" : "S") : "NOTHING RECORDED";
			b = said > 0 ? "" : "NO NOTES CAME IN AT GATE";
			hot = said < 0;
		}
		else if (m->running && m->coming()) {
			int g = m->stepsToGo(), bt = (g + beat - 1) / beat;
			a = "NEW LINES";
			b = g > bar ? string::f("IN %d BARS", (g + bar - 1) / bar) : string::f("IN %d BEAT%s", bt, bt == 1 ? "" : "S");
			hot = true;
		}
		else if (!m->running) a = "WAITING FOR A CLOCK";
		else if (m->seq.len > bar) a = string::f("BAR %d OF %d", std::max(0, m->pos) / bar + 1, (m->seq.len + bar - 1) / bar);
		if (hot) rect(vg, DC_STATX, DC_FY, DC_STATW, DC_FH, sfs::SCREEN_HOT, 0.6f);
		else frame(vg, DC_STATX, DC_FY, DC_STATW, DC_FH, sfs::SCREEN_PMID, 0.25f, 0.6f);
		float mx = DC_STATX + 0.5f * DC_STATW;
		text(vg, mx, DC_FY + (b.empty() ? 0.5f * DC_FH : 2.9f), a, hot ? sfs::SCREEN_BG : sfs::SCREEN_DIM, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
		if (!b.empty()) text(vg, mx, DC_FY + 6.1f, b, sfs::SCREEN_BG, NVG_ALIGN_CENTER, sfs::TYPE_SCREEN);
	}
};

struct DescantWidget : ModuleWidget {
	DescantWidget(Descant* module) {
		setModule(module);
		setPanel(sfs::themedPanel("descant"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("DESCANT");

		DescantDisplay* disp = new DescantDisplay();
		disp->module = module;
		disp->box.pos = mm2px(Vec(DC_SX, DC_SY));
		disp->box.size = mm2px(Vec(DC_SW, DC_SH));
		addChild(disp);

		static const char* const TOP[6] = {"NEW", "RHYTHM", "INDEPENDENCE", "TENSION", "ROOT", "SCALE"};
		for (int i = 0; i < 6; i++) { lbl->link(DC_KX[i], DC_KY, DC_KX[i], DC_JY); lbl->rogan(DC_KX[i], DC_KY, TOP[i]); }
		static const char* const FOOT[8] = {"CLOCK", "BAR", "RESET", "REC", "REC GATE", "V/OCT", "GATE", "VEL"};
		for (int i = 0; i < 8; i++) lbl->jack(DC_BX[i], DC_BY, FOOT[i]);
		lbl->link(DC_BX[3], DC_BY, DC_BX[7], DC_BY);
		lbl->divider(81.28f, 78.74f, 81.28f, 106.68f);
		lbl->divider(5.08f, 109.22f, 97.79f, 109.22f);
		lbl->divider(43.18f, 111.76f, 43.18f, 123.19f);
		static const char* const HEAD[DC_LINES] = {"SEQ", "1", "2", "3"};
		static const char* const ROWS[3] = {"V/OCT", "GATE", "VEL"};
		for (int l = 0; l < DC_LINES; l++) {
			lbl->add(DC_OX[l], 79.5f, HEAD[l], sfs::PanelLabels::ON_PLATE);
			for (int k = 0; k < 3; k++) lbl->jackOnPlate(DC_OX[l], DC_OY[k], ROWS[k]);
		}

		lbl->jackOnPlate(DC_EX, DC_BY, "EOC");

		addParam(createLightParamCentered<VCVLightButton<MediumSimpleLight<WhiteLight>>>(mm2px(Vec(DC_KX[0], DC_KY)), module, Descant::NEW_PARAM, Descant::NEW_LIGHT));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(DC_KX[1], DC_KY)), module, Descant::RHYTHM_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(DC_KX[2], DC_KY)), module, Descant::INDEP_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(DC_KX[3], DC_KY)), module, Descant::TENSION_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(DC_KX[4], DC_KY)), module, Descant::ROOT_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(DC_KX[5], DC_KY)), module, Descant::SCALE_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_KX[0], DC_JY)), module, Descant::NEW_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_KX[1], DC_JY)), module, Descant::RHYTHM_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_KX[2], DC_JY)), module, Descant::INDEP_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_KX[3], DC_JY)), module, Descant::TENSION_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_KX[4], DC_JY)), module, Descant::ROOT_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_KX[5], DC_JY)), module, Descant::SCALE_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_BX[0], DC_BY)), module, Descant::CLOCK_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_BX[1], DC_BY)), module, Descant::BAR_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_BX[2], DC_BY)), module, Descant::RESET_INPUT));
		addParam(createLightParamCentered<VCVLightButton<MediumSimpleLight<RedLight>>>(mm2px(Vec(DC_BX[3], DC_BY)), module, Descant::REC_PARAM, Descant::REC_LIGHT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_BX[4], DC_BY)), module, Descant::REC_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_BX[5], DC_BY)), module, Descant::REC_VOCT_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_BX[6], DC_BY)), module, Descant::REC_GATE_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(DC_BX[7], DC_BY)), module, Descant::REC_VEL_INPUT));
		for (int l = 0; l < DC_LINES; l++) {
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(DC_OX[l], DC_OY[0])), module, Descant::VOCT_OUTPUT + l));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(DC_OX[l], DC_OY[1])), module, Descant::GATE_OUTPUT + l));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(DC_OX[l], DC_OY[2])), module, Descant::VEL_OUTPUT + l));
		}
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(DC_EX, DC_BY)), module, Descant::EOC_OUTPUT));
	}

	void appendContextMenu(Menu* menu) override {
		Descant* m = getModule<Descant>();
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("New lines", "", [=]() { m->newReq = 1; }));
		menu->addChild(createMenuItem("Go back to the lines before NEW", "", [=]() { m->newReq = 5; }));
		menu->addChild(createIndexPtrSubmenuItem("NEW rewrites", {"every beat", "about half the beats", "about a quarter of the beats"}, &m->share));
		menu->addChild(createIndexSubmenuItem("New lines come in at", {"the next bar", "the next repeat of the phrase"},
			[=]() { return (size_t)m->atPhrase; }, [=](size_t i) { m->atPhrase = i == 1; }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createSubmenuItem("Sequence", "", [=](Menu* sub) { DescantDisplay::seqItems(sub, m); }));
		std::vector<std::string> names;
		for (int i = 0; i < IQ_NMETER; i++) names.push_back(IQ_METER[i].name);
		menu->addChild(createIndexPtrSubmenuItem("Time signature (BAR sets it when patched)", names, &m->meter));
		sfs::addPulseWidthMenu(menu, &m->gateLen, "Gate length", true);
		sfs::rootCvMenu(menu, m, Descant::ROOT_INPUT, m->rootCvMode);
	}
};

Model* modelDescant = createModel<Descant, DescantWidget>("Descant");
