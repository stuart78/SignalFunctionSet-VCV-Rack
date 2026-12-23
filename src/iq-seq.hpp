#pragma once
// A short monophonic sequence in sixteenths, and what a piano roll of it needs:
// Incquencer's, shared with Descant. The clipboard is shared too, so a sequence
// copied in one can be pasted into the other.
#include "plugin.hpp"
#include "scale-bus.hpp"
#include <cmath>
#include <cstdint>

static const int IQ_MAXBARS = 8;
static const int IQ_MAXSTEP = IQ_MAXBARS * 20;   // 8 bars of 5/4 in sixteenths
static const int IQ_MAXREPS = 64;     // times a sequence is played

struct IqMeter { const char* name; int steps; int beat; };
static const int IQ_NMETER = 6;
static const IqMeter IQ_METER[IQ_NMETER] = {
	{"2/4", 8, 4}, {"3/4", 12, 4}, {"4/4", 16, 4}, {"5/4", 20, 4}, {"6/8", 12, 6}, {"7/8", 14, 2}};

static const char* const IQ_NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};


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

// A compact way to write a sequence down: "pitch/steps", "-/steps" for a rest.
inline void iqParse(IqSeq& q, int steps, const char* t) {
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
// The scale with every degree inside one period and in order (the harmonic
// series climbs past its own), so a row of the piano roll is always one step up.
inline sfs::BusScale iqFold(sfs::BusScale s) {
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
inline int iqDegree(float semis, const sfs::BusScale& s) {
	float v = sfs::busSnap(semis, s);
	int rep = (int)std::floor((v + 0.01f) / s.period);
	float in = v - rep * s.period;
	int best = 0;
	for (int k = 1; k < s.size; k++)
		if (std::fabs(s.intervals[k] - in) < std::fabs(s.intervals[best] - in)) best = k;
	return rep * s.size + best;
}

inline IqSeq& iqClip() { static IqSeq c; return c; }
inline bool& iqClipSet() { static bool b = false; return b; }

// Ctrl/Cmd-Z for what is done on the screen and from the menus. The module is
// saved before and after, as Rack does for a preset. `before` is taken over.
inline json_t* iqBefore(Module* m) { return APP && APP->engine && m ? APP->engine->moduleToJson(m) : nullptr; }
inline void iqAfter(Module* m, const char* name, json_t* before) {
	if (!before) return;
	history::ModuleChange* c = new history::ModuleChange;
	c->name = name;
	c->moduleId = m->id;
	c->oldModuleJ = before;
	c->newModuleJ = APP->engine->moduleToJson(m);
	APP->history->push(c);
}
