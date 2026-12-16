#include "plugin.hpp"
#include "dr_wav.h"        // implementation lives in phase.cpp; headers only here
#include "dr_flac.h"       // implementation lives in dr_flac.cpp; headers only here
extern "C" {
#include "miniz.h"         // implementation is src/miniz.c — .dslibrary is a zip
}
#include "scales.hpp"      // canonical sfs::SCALES (shared) — for the In-Key grid
#include "panel-style.hpp"
#include "fastmath.hpp"     // SFS_EXP2, for V/OCT under a held note
#include <osdialog.h>
#include <vector>
#include <string>
#include <map>
#include <set>
#include <memory>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

// ─── Play — polyphonic multisample (SFZ) player ──────────────────────────────
// Loads SFZ instruments (e.g. those written by Record, or simple third-party
// SFZ) and plays them polyphonically: V/OCT + GATE + VELOCITY (poly) pick a
// region by key & velocity, pitch-shift the sample, and mix to stereo. Several
// instruments can be loaded and switched by CV.

static const int PLAY_MAX_VOICES = 16;   // channels, so notes held at once
static const int PLAY_POOL = 64;         // voices: one note can sound several regions together
static const int PLAY_LAYERS = 16;       // regions one note can sound at once (the loudest are kept)
static const char* PLAY_NOTES[12] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};

// Push-style isomorphic pad grid — shared helpers (GRID_COLS/ROWS, gridNoteAt, …)
#include "pushgrid.hpp"

// ─── An instrument's own controls ────────────────────────────────────────────
// An .sfz is played with MIDI controllers (the mod wheel, or a library's own CC 21
// "Bow noise"), a DecentSampler preset with the knobs, menus and buttons on its
// face, and a keyswitched library with the key that picks an articulation. All of
// them are a PlayCtl: a value from 0 to 1 that starts where the file says.
struct PlayCtl {
	std::string id, name;            // id is what the patch stores: "cc21", "ui3", "art"
	int   cc = -1;
	std::vector<std::string> opts;   // a menu's choices; empty for a knob
	float lo = 0.f, hi = 1.f;        // what 0 and 1 read as (DecentSampler)
	bool  percent = true;
	float def = 0.f, val = 0.f;
	bool  unset = false;             // the file gives no value: it does nothing until it is moved
	int option(float v) const { int n = (int)opts.size(); return n < 2 ? 0 : clamp((int)std::lround(v * (n - 1)), 0, n - 1); }
	float ofOption(int i) const { return opts.size() < 2 ? 0.f : (float)i / (float)(opts.size() - 1); }
};
// The controls a patch may also read off the note itself: SFZ calls them CC 131 to 137.
enum { PLAY_NOTE_VEL, PLAY_NOTE_KEY, PLAY_NOTE_RAND, PLAY_NOTE_BIRAND, PLAY_NOTE_ALT, PLAY_NOTE_N };
static const int PLAY_CONST = -100;          // a PlayMod::ctl that is no control: its value is always 0

// One thing one control does to one region.
struct PlayMod {
	enum Kind : uint8_t { GAIN, DB, ON, PAN, CENTS, VELTRACK,
	                      GSET, OSET,          // a level or a switch several controls may set: the last one counts
	                      EG, EGSET = EG + 6 };         // delay attack hold decay sustain release: added, or set
	enum Fn : uint8_t { LINEAR, RANGE, XFIN, XFOUT, TABLE, OPTION };
	int   ctl = 0;                   // index into Instrument::ctls; below 0, -1 - PLAY_NOTE_x, or PLAY_CONST
	uint8_t kind = GAIN, fn = LINEAR;
	bool  power = true;              // XFIN, XFOUT: equal power
	int   target = 0;                // GSET and OSET with the same target are the same level or switch
	int   tab = -1;                  // into Instrument::tables
	float a = 0.f, b = 0.f;
};
typedef std::vector<std::pair<float, float>> PlayTable;
static float playTableAt(const PlayTable& t, float x) {
	if (t.empty()) return x;
	if (x <= t.front().first) return t.front().second;
	for (size_t k = 1; k < t.size(); k++) if (x < t[k].first) {
		float w = t[k].first - t[k - 1].first;
		return w > 0.f ? t[k - 1].second + (t[k].second - t[k - 1].second) * (x - t[k - 1].first) / w : t[k].second;
	}
	return t.back().second;
}

struct SfzRegion {
	std::string sample;
	int   lokey = 0, hikey = 127, keycenter = 60, lovel = 0, hivel = 127;
	float tuneCents = 0.f, volumeDb = 0.f;
	// A loop that runs through the release and a loop that stops at note-off are
	// different instruments: the first fades out inside the loop, the second
	// leaves it at loop_end and plays the recorded tail -- the string ringing
	// off, the room, the key noise. Collapsing them into one "looping" flag threw
	// that tail away on every sustain-looped library.
	enum { LOOP_NONE = 0, LOOP_CONTINUOUS = 1, LOOP_SUSTAIN = 2 };
	int   loopMode = LOOP_NONE;
	long  loopStart = -1, loopEnd = -1;      // loopEnd is one past the last frame played; -1 = as the file says
	bool  loopAsFile = false;        // no loop_mode stated: the file's own loop points decide
	bool  oneShot = false;           // loop_mode=one_shot: plays to its end whatever the gate does
	// A crossfaded loop. The end of the loop, faded into what comes before its
	// start, is worked out when the sample loads (xL, xR: xfade frames and the
	// one after them) and read in place of the sample on every pass that loops.
	float xfadeSec = 0.f; long xfade = 0;
	bool  xfadeLinear = false;
	std::vector<int16_t> xL, xR;
	// SFZ `offset` / DecentSampler `start`+`end`: the region is a WINDOW into the
	// file, not the whole file. Libraries that record several takes into one pass
	// and slice them apart afterwards (Marxophone, the Cassette Tape Organ) carry
	// their trims here, so ignoring them plays the wrong audio, or the count-in.
	long  offsetFrames = 0;          // playback starts here, not at 0
	long  endFrames = 0;             // frames to play up to (one past the last), 0 = the whole file
	float pan = 0.f;                 // -1 hard left … +1 hard right
	// DecentSampler pitchKeyTrack="0" (SFZ pitch_keytrack=0): a region that plays
	// at its recorded pitch whatever key triggers it — drums, sound effects.
	float keyTrack = 1.f;            // semitones per key
	// Which of the regions on a key play on this note. A region with seqLength > 1
	// takes turns: it counts the notes that reach it and plays on its own turn.
	// seqRandom (DecentSampler seqMode) draws the turn instead: 1 never the same
	// one twice running, 2 any. loRand/hiRand is SFZ's other way of saying it.
	// Every region that is due sounds TOGETHER with the others that are.
	int   seqLength = 1, seqPos = 1, seqRandom = 0;
	uint32_t seqCount = 0;           // notes that have reached this region (audio thread)
	float loRand = 0.f, hiRand = 1.f;
	// SFZ crossfades: the level of this region against velocity, and against key.
	// hi <= the input is full, so the defaults are no fade at all.
	int   xfinLoVel = 0, xfinHiVel = 0, xfoutLoVel = 127, xfoutHiVel = 127;
	int   xfinLoKey = 0, xfinHiKey = 0, xfoutLoKey = 127, xfoutHiKey = 127;
	bool  xfVelPower = true, xfKeyPower = true;      // equal power, or linear gain
	std::shared_ptr<std::vector<uint8_t>> embed;     // the sample's file, when the .sfz carries it (<sample> data=)
	int   swLast = -1;               // SFZ `sw_last` (keyswitch articulation), -1 = none
	// SFZ `amp_veltrack` as 0..1 (negative = inverted). <0 means the file didn't say,
	// and playVelGain() then follows velocity linearly.
	float velTrack = -2.f;
	// An SFZ file that does not state amp_veltrack, written to the standard, whose
	// default is 100 (a square law). Not set for Record's files from before
	// Record format 2 or for DecentSampler. The module's velSpec decides whether it
	// applies, so a patch from before 2.28.1 keeps the linear response.
	bool velSpec = false;
	std::shared_ptr<std::vector<float>> velCurve;    // SFZ `amp_velcurve_N`, one level per velocity
	// What cuts what off: a region that starts in group N stops the sounding ones
	// with offBy N (SFZ). Tags do the same job in DecentSampler, as bits.
	int   group = 0, offBy = 0;
	uint64_t tags = 0, offTags = 0;
	float offTime = 0.006f;          // how fast it is cut off; <0 = its own release
	bool  muteOnly = false;          // makes no sound itself, only cuts others off
	std::vector<PlayMod> mods;       // what the instrument's controls do to it
	bool  live = false;              // a control on the panel can fade it in under a held note
	bool  want = true, failed = false;       // worth loading where the controls stand; could not be loaded
	// Loaded audio, stored as int16 rather than float: these libraries run to
	// gigabytes (Salamander is 1.8 GB of 24-bit WAV) and float32 doubles that.
	std::vector<int16_t> L, R;
	long  frames = 0; float srcRate = 48000.f;
	bool  loaded = false;            // written last by the loader thread — see startLoader()
	float volGain = 1.f;
	// Amp envelope (SFZ ampeg / DecentSampler): attack·decay·release in seconds, sustain 0..1.
	float egDelay = 0.f, egAttack = 0.f, egHold = 0.f, egDecay = 0.f, egSustain = 1.f, egRelease = -1.f;   // release -1: not stated
	bool hasEnv() const { return egDelay > 0.f || egAttack > 0.f || egHold > 0.f || egDecay > 0.f || egRelease > 0.f || egSustain < 1.f; }
};

// One side of a crossfade at `x`, and the two sides together.
static inline float playXfIn(int x, int lo, int hi, bool power) {
	if (x >= hi) return 1.f;
	if (x <= lo) return 0.f;
	float t = (float)(x - lo) / (float)(hi - lo);
	return power ? std::sqrt(t) : t;
}
static inline float playXfOut(int x, int lo, int hi, bool power) {
	if (x <= lo) return 1.f;
	if (x >= hi) return 0.f;
	float t = (float)(hi - x) / (float)(hi - lo);
	return power ? std::sqrt(t) : t;
}
static inline float playXfade(const SfzRegion& r, int note, int vel) {
	return playXfIn(vel, r.xfinLoVel, r.xfinHiVel, r.xfVelPower) * playXfOut(vel, r.xfoutLoVel, r.xfoutHiVel, r.xfVelPower)
	     * playXfIn(note, r.xfinLoKey, r.xfinHiKey, r.xfKeyPower) * playXfOut(note, r.xfoutLoKey, r.xfoutHiKey, r.xfKeyPower);
}

// Velocity → gain. SFZ's amp_veltrack blends between "velocity does nothing" (0)
// and a square law, vel²/127² (100); negative values invert the curve. When the
// instrument doesn't state it we keep Play's historical linear response, because
// Record bakes velocity into the samples it writes.
static inline float playVelGain(int vel, const SfzRegion& r, float velTrack) {
	float x = clamp(vel / 127.f, 0.f, 1.f);
	if (r.velCurve) {                                 // the instrument's own curve, amp_veltrack of the way
		float g = (*r.velCurve)[clamp(vel, 0, 127)], a = (velTrack < -1.f) ? 1.f : velTrack;
		return clamp((1.f - std::fabs(a)) + std::fabs(a) * (a < 0.f ? 1.f - g : g), 0.f, 4.f);
	}
	if (velTrack < -1.f) return x;                    // opcode absent → linear
	float a = std::fabs(velTrack);
	if (velTrack < 0.f) x = 1.f - x;
	return clamp((1.f - a) + a * x * x, 0.f, 1.f);
}

struct Instrument {
	std::string name, dir, srcPath;
	// True on the first instrument of a load. One .dsbundle can yield several
	// instruments off one user action, and the patch stores what the user picked
	// — so only the head of each group is written back, or reloading a 6-preset
	// bundle would ask for it six times and come back with 36 instruments.
	bool srcHead = true;
	int grp = 0;                     // the load this came from: its instruments share one number
	std::string store;               // its folder in the patch storage, when the patch keeps a copy
	bool storeFailed = false;        // copying it failed, so it is not tried again every frame
	uint64_t bytes = 0;              // the files it plays, as they were when it was loaded
	std::vector<std::pair<std::string, std::string>> includes;     // SFZ #include: the path as written, and the file it was
	std::vector<SfzRegion> regions;
	std::vector<PlayCtl> ctls;
	std::vector<PlayTable> tables;
	int  assign[2] = {-1, -1};       // the controls on the panel's CTRL A and CTRL B, -1 = none
	int  swCtl = -1;                 // the articulation, when keys switch it, and those keys
	std::vector<std::pair<int, int>> swKeys;
	bool noteRand = false;           // something reads a random number per note
	bool allSilent = false;          // nothing sounds where the controls start: they count once one has moved
	uint32_t ctlGen = 0;             // goes up when a control moves
};

// Where an instrument's controls are for one note: the two on the panel have a CV
// of their own per channel.
struct PlayCtlSrc {
	const Instrument* in = nullptr;
	float cv[2] = {0.f, 0.f};
	bool  neutral = false;           // see Instrument::allSilent
	const float* note = nullptr;     // PLAY_NOTE_N values
	float get(int c) const {
		if (c < 0) return (note && c >= -PLAY_NOTE_N) ? note[-1 - c] : 0.f;
		float v = in->ctls[c].val;
		if (c == in->assign[0]) v += cv[0];
		if (c == in->assign[1]) v += cv[1];
		return clamp(v, 0.f, 1.f);
	}
};
// What they come to for one region.
struct PlayMix {
	bool  on = true;
	float gain = 1.f, pan = 0.f, cents = 0.f, velTrack = -9.f;       // -9: as the region says
	float eg[6] = {}, egSet[6] = {-1.f, -1.f, -1.f, -1.f, -1.f, -1.f};       // -1: not set
	bool  hasEg = false;
};
static bool playModValue(const Instrument& in, const PlayMod& m, float v, float& out) {
	if (m.ctl >= 0 && in.ctls[m.ctl].unset && v == in.ctls[m.ctl].def) return false;
	switch (m.fn) {
		default:
		case PlayMod::LINEAR: out = m.a * (m.tab >= 0 ? playTableAt(in.tables[m.tab], v) : v); return true;
		case PlayMod::RANGE:  out = (v >= m.a && v <= m.b) ? 1.f : 0.f; return true;
		case PlayMod::XFIN:   out = playXfIn((int)std::lround(v * 127.f), (int)m.a, (int)m.b, m.power); return true;
		case PlayMod::XFOUT:  out = playXfOut((int)std::lround(v * 127.f), (int)m.a, (int)m.b, m.power); return true;
		case PlayMod::TABLE:  out = playTableAt(in.tables[m.tab], v); return true;
		case PlayMod::OPTION: out = m.b; return in.ctls[m.ctl].option(v) == (int)m.a;
	}
}
static void playMix(const SfzRegion& r, const PlayCtlSrc& src, PlayMix& o) {
	if (src.neutral) return;
	const Instrument& in = *src.in;
	for (size_t i = 0; i < r.mods.size(); i++) {
		const PlayMod& m = r.mods[i];
		float x;
		bool has = playModValue(in, m, src.get(m.ctl), x);
		if (m.kind == PlayMod::GSET || m.kind == PlayMod::OSET) {        // the rest of the same target follows it
			while (i + 1 < r.mods.size() && r.mods[i + 1].kind == m.kind && r.mods[i + 1].target == m.target) {
				i++;
				float y;
				if (playModValue(in, r.mods[i], src.get(r.mods[i].ctl), y)) { x = y; has = true; }
			}
			if (has && m.kind == PlayMod::GSET) o.gain *= std::max(0.f, x);
			if (has && m.kind == PlayMod::OSET) o.on = o.on && x > 0.5f;
			continue;
		}
		if (!has) continue;
		switch (m.kind) {
			case PlayMod::GAIN:     o.gain *= std::max(0.f, x); break;
			case PlayMod::DB:       o.gain *= std::pow(10.f, x / 20.f); break;
			case PlayMod::ON:       if (x <= 0.5f) o.on = false; break;
			case PlayMod::PAN:      o.pan += x; break;
			case PlayMod::CENTS:    o.cents += x; break;
			case PlayMod::VELTRACK: o.velTrack = clamp(x, -1.f, 1.f); break;
			default: {
				int k = m.kind - PlayMod::EG;
				o.hasEg = true;
				if (k < 6) o.eg[k] += x; else o.egSet[k - 6] = std::max(0.f, x);
			}
		}
	}
}
// Can the region sound without moving anything but `a` and `b` (and the notes)?
static bool playReaches(const Instrument& in, const SfzRegion& r, const PlayCtlSrc& src, int a, int b) {
	for (size_t i = 0; i < r.mods.size(); i++) {
		const PlayMod& m = r.mods[i];
		bool free = false, has = false, set = (m.kind == PlayMod::GSET || m.kind == PlayMod::OSET);
		float x = 1.f, y;
		for (size_t k = i; k < r.mods.size() && (k == i || (set && r.mods[k].kind == m.kind && r.mods[k].target == m.target)); k++) {
			const PlayMod& q = r.mods[k];
			i = k;
			if ((q.ctl < 0 && q.ctl != PLAY_CONST) || (q.ctl >= 0 && (q.ctl == a || q.ctl == b))) free = true;
			else if (playModValue(in, q, src.get(q.ctl), y)) { x = y; has = true; }
		}
		if (free || !has) continue;
		if ((m.kind == PlayMod::ON || m.kind == PlayMod::OSET) && x <= 0.5f) return false;
		if ((m.kind == PlayMod::GAIN || m.kind == PlayMod::GSET) && x < 1e-5f) return false;
	}
	return true;
}
// Once every region and control is known: which ones do anything, which two start
// on the panel, and whether the instrument is silent as it stands.
static void playFinishControls(Instrument& in, int artic) {
	std::vector<char> used(in.ctls.size(), 0);
	std::vector<int> score(in.ctls.size(), 0), at(in.ctls.size(), -1);
	for (SfzRegion& r : in.regions) for (PlayMod& m : r.mods) {
		if (m.ctl < 0) { if (m.ctl <= -1 - PLAY_NOTE_RAND && m.ctl != PLAY_CONST) in.noteRand = true; continue; }
		used[m.ctl] = 1;
		if (m.kind == PlayMod::GAIN || m.kind == PlayMod::GSET) score[m.ctl] |= 1;      // heard under a held note
	}
	std::vector<PlayCtl> keep;
	for (size_t i = 0; i < in.ctls.size(); i++) if (used[i]) {
		at[i] = (int)keep.size();
		int cc = in.ctls[i].cc;
		// the mod wheel first, then what fades layers; level, pan and the pedal last
		int s = 4 + score[i] * 2 + (cc == 1 ? 8 : 0) - ((cc == 7 || cc == 10 || cc == 64) ? 4 : 0);
		if (cc >= 128 && cc <= 160) s = -1;                  // ARIA's own: aftertouch, the last note's length and so on
		if ((int)i == artic) { in.swCtl = at[i]; s = -1; }
		score[keep.size()] = s;
		keep.push_back(in.ctls[i]);
	}
	for (SfzRegion& r : in.regions) for (PlayMod& m : r.mods) if (m.ctl >= 0) m.ctl = at[m.ctl];
	in.ctls.swap(keep);
	for (int k = 0; k < 2; k++) {
		int best = -1;
		for (int i = 0; i < (int)in.ctls.size(); i++)
			if (i != in.assign[0] && score[i] >= 0 && (best < 0 || score[i] > score[best])) best = i;
		in.assign[k] = best;
	}
	// nothing on at all is a file that expects a controller to be moved first;
	// Play plays all of it until one is
	PlayCtlSrc src; src.in = &in;
	in.allSilent = true;
	for (const SfzRegion& r : in.regions) if (!r.muteOnly && r.volGain > 0.f && playReaches(in, r, src, -1, -1)) { in.allSilent = false; break; }
}

// ─── SFZ parsing ─────────────────────────────────────────────────────────────
// "//" starts a comment, except inside a sample path: Serum's own 909 writes
// sample=Kick//909 BD GQ 05.flac, and cutting there lost the file name.
static void sfzStripComments(std::string& s) {
	size_t line = 0;
	for (size_t i = 0; i + 1 < s.size(); i++) {
		if (s[i] == '\n') { line = i + 1; continue; }
		if (s[i] == '/' && s[i + 1] == '*') {
			size_t e = s.find("*/", i + 2);
			for (size_t q = i; q < (e == std::string::npos ? s.size() : e + 2); q++) if (s[q] != '\n') s[q] = ' ';
			continue;
		}
		if (s[i] != '/' || s[i + 1] != '/') continue;
		if (i > line && !isspace((unsigned char)s[i - 1]) && s[i - 1] != '>') {
			size_t eq = s.rfind('=', i);
			if (eq != std::string::npos && eq >= line + 6 && s.compare(eq - 6, 6, "sample") == 0) { i++; continue; }
		}
		while (i < s.size() && s[i] != '\n') s[i++] = ' ';
		line = i + 1;
	}
}

// A .sfz may carry its own audio: <sample> name=kick.wav data=... The data is the
// whole file, byte for byte, shifted by 42 with '=' as an escape and '$' at the
// end (https://sfzformat.com/headers/sample). It can contain spaces, '<' and "//",
// so it is taken out before anything else reads the text.
typedef std::map<std::string, std::shared_ptr<std::vector<uint8_t>>> SfzEmbedded;
static std::string sfzEmbedKey(std::string n) {
	for (char& c : n) if (c == '\\') c = '/';
	return string::lowercase(n);
}
static void sfzTakeEmbedded(std::string& text, SfzEmbedded& out) {
	if (text.find("<sample>") == std::string::npos) return;
	std::string rest;
	size_t pos = 0, p;
	while ((p = text.find("<sample>", pos)) != std::string::npos) {
		size_t line = text.rfind('\n', p); line = (line == std::string::npos) ? 0 : line + 1;
		size_t cm = text.find("//", std::max(line, pos));
		size_t d = text.find("data=", p + 8), q = text.find('<', p + 8);
		if ((cm != std::string::npos && cm < p) || d == std::string::npos || (q != std::string::npos && q < d)) {
			rest.append(text, pos, p + 8 - pos);             // a comment, or a header with no data
			pos = p + 8;
			continue;
		}
		rest.append(text, pos, p - pos);
		std::string name;
		size_t nm = text.find("name=", p + 8);
		if (nm != std::string::npos && nm < d) name = text.substr(nm + 5, d - nm - 5);
		while (!name.empty() && isspace((unsigned char)name.back())) name.pop_back();
		auto bytes = std::make_shared<std::vector<uint8_t>>();
		size_t i = d + 5;
		for (; i < text.size(); i++) {
			uint8_t b = (uint8_t)text[i];
			if (b == 0x24) { i++; break; }
			if (b == 0x0D || b == 0x0A) continue;
			if (b == 0x3D) {
				if (++i >= text.size()) break;
				bytes->push_back((uint8_t)((uint8_t)text[i] + 0xC0));
			}
			else bytes->push_back((uint8_t)(b + 0xD6));
		}
		if (!name.empty() && !bytes->empty()) out[sfzEmbedKey(name)] = bytes;
		rest += '\n';
		pos = i;
	}
	rest.append(text, pos, std::string::npos);
	text.swap(rest);
}
// SFZ mandates '\' as the sample-path separator (the format grew up on Windows),
// and plenty of libraries — Salamander among them — write it that way. Nothing
// else on macOS/Linux treats a backslash as a separator, so translate on load.
static void sfzFixSeparators(std::string& s) {
	for (char& c : s) if (c == '\\') c = '/';
}
static int sfzKeyNum(const std::string& v) {
	if (v.empty()) return -1;
	if (isdigit((unsigned char)v[0]) || v[0] == '-') return atoi(v.c_str());
	// note name like c4, f#3, db2
	int step[7] = {9, 11, 0, 2, 4, 5, 7};   // a b c d e f g
	int c = tolower(v[0]); if (c < 'a' || c > 'g') return -1;
	int semi = step[c - 'a']; size_t i = 1;
	if (i < v.size() && (v[i] == '#' || v[i] == 's')) { semi++; i++; }
	else if (i < v.size() && v[i] == 'b') { semi--; i++; }
	int oct = (i < v.size()) ? atoi(v.c_str() + i) : 4;
	return clamp(semi + (oct + 1) * 12, 0, 127);   // c4 = 60
}

// A round-robin position with no length stated (DecentSampler allows it, and some
// .sfz files forget it) takes its length from the positions on the same keys and
// velocities, among those that are on with it where the controls start.
static void playFitSequences(Instrument& in) {
	std::vector<SfzRegion>& regs = in.regions;
	std::vector<int> len(regs.size(), 0);
	std::vector<char> on(regs.size(), 1);
	PlayCtlSrc src; src.in = &in;
	if (!in.allSilent) for (size_t i = 0; i < regs.size(); i++) on[i] = playReaches(in, regs[i], src, -1, -1);
	for (size_t i = 0; i < regs.size(); i++) {
		const SfzRegion& a = regs[i];
		bool unstated = (a.seqLength <= 0) || (a.seqPos > a.seqLength);
		if (!unstated) continue;
		int n = a.seqPos;
		for (size_t k = 0; k < regs.size(); k++) {
			const SfzRegion& b = regs[k];
			if (on[k] == on[i] && b.lokey <= a.hikey && b.hikey >= a.lokey && b.lovel <= a.hivel && b.hivel >= a.lovel) n = std::max(n, b.seqPos);
		}
		len[i] = n;
	}
	for (size_t i = 0; i < regs.size(); i++) if (len[i]) regs[i].seqLength = len[i];
}

// What the MIDI world calls the controllers a library did not label.
static std::string sfzCcName(int cc) {
	switch (cc) {
		case 1: return "Mod wheel";     case 2: return "Breath";        case 4: return "Foot pedal";
		case 7: return "Volume";        case 10: return "Pan";          case 11: return "Expression";
		case 64: return "Sustain pedal"; case 66: return "Sostenuto";   case 67: return "Soft pedal";
		case 71: return "Resonance";    case 72: return "Release";      case 73: return "Attack";
		case 74: return "Brightness";   case 75: return "Decay";        case 91: return "Reverb";       case 93: return "Chorus";
	}
	return string::f("CC %d", cc);
}
// The curves SFZ numbers 1 to 6: both ways round, centred, squared and root.
static PlayTable sfzCurve(int k) {
	PlayTable t;
	for (int i = 0; i <= 64; i++) {
		float x = i / 64.f;
		float y = k == 1 ? 2.f * x - 1.f : k == 2 ? 1.f - x : k == 3 ? 1.f - 2.f * x
		        : k == 4 ? x * x : k == 5 ? std::sqrt(x) : k == 6 ? std::sqrt(1.f - x) : x;
		t.push_back({x, y});
	}
	return t;
}

// The number on the end of a CC opcode ("locc64" with prefix "locc"), or -1.
static int sfzCcNum(const std::string& k, const char* prefix) {
	size_t n = std::strlen(prefix);
	if (k.compare(0, n, prefix) != 0 || k.size() == n) return -1;
	for (size_t i = n; i < k.size(); i++) if (!isdigit((unsigned char)k[i])) return -1;
	return atoi(k.c_str() + n);
}

static bool sfzReadFile(const std::string& path, std::string& text) {
	FILE* f = std::fopen(path.c_str(), "rb");
	if (!f) return false;
	std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
	text.assign(std::max(0L, n), 0); if (std::fread(&text[0], 1, text.size(), f) != text.size()) {} std::fclose(f);
	return n >= 0;
}

// Many libraries are split into files: #include "map.sfz" pastes one in, its path
// counted from the folder of the MAIN file however deep the include is, and
// #define $KICK 36 names a value that $KICK then stands for.
struct SfzSource {
	std::string root;                                              // the main file's folder
	const std::map<std::string, std::string>* stored = nullptr;    // a copy in a patch: path as written -> file in root
	std::map<std::string, std::string> defs;
	std::vector<std::pair<std::string, std::string>> includes;
	SfzEmbedded embedded;
};
static const size_t SFZ_MAX_TEXT = 64u << 20;                      // a file that includes itself would never end
static std::string sfzExpand(const std::string& s, const std::map<std::string, std::string>& defs) {
	if (defs.empty() || s.find('$') == std::string::npos) return s;
	std::string out;
	for (size_t i = 0; i < s.size(); ) {
		if (s[i] != '$') { out += s[i++]; continue; }
		size_t e = i + 1; while (e < s.size() && (isalnum((unsigned char)s[e]) || s[e] == '_')) e++;
		// the longest name that is defined: $KICKvol is $KICK and "vol"
		std::map<std::string, std::string>::const_iterator it = defs.end();
		for (; e > i + 1; e--) if ((it = defs.find(s.substr(i, e - i))) != defs.end()) break;
		if (it == defs.end()) { out += s[i++]; continue; }
		out += it->second; i = e;
	}
	return out;
}
static void sfzExpandFile(std::string& text, const std::string& dir, SfzSource& src, std::string& out, int depth) {
	sfzTakeEmbedded(text, src.embedded);
	sfzStripComments(text);
	size_t i = 0;
	while (i < text.size() && out.size() < SFZ_MAX_TEXT) {
		// up to the next directive, which may share its line with opcodes
		size_t h = i;
		while ((h = text.find('#', h)) != std::string::npos) {
			bool start = (h == 0 || isspace((unsigned char)text[h - 1]) || text[h - 1] == '>');
			if (start && (text.compare(h, 8, "#include") == 0 || text.compare(h, 7, "#define") == 0)) break;
			h++;
		}
		out += sfzExpand(text.substr(i, (h == std::string::npos ? text.size() : h) - i), src.defs);
		if (h == std::string::npos) return;
		size_t eol = text.find_first_of("\r\n", h); if (eol == std::string::npos) eol = text.size();
		if (text.compare(h, 8, "#include") == 0) {
			size_t a = text.find('"', h), b = (a == std::string::npos) ? a : text.find('"', a + 1);
			if (b == std::string::npos || b > eol) { i = eol; continue; }
			std::string name = sfzExpand(text.substr(a + 1, b - a - 1), src.defs), file, sub;
			sfzFixSeparators(name);
			i = b + 1;
			if (src.stored) {                                      // only the files that came with the copy
				auto it = src.stored->find(name);
				if (it != src.stored->end()) file = system::join(src.root, it->second);
			} else {
				file = system::join(src.root, name);
				if (!system::isFile(file)) file = system::join(dir, name);      // some count from the file itself
			}
			if (depth >= 32 || file.empty() || !sfzReadFile(file, sub)) {
				WARN("Play: cannot include \"%s\"", name.c_str());
				continue;
			}
			src.includes.push_back({name, file});
			out += '\n';
			sfzExpandFile(sub, system::getDirectory(file), src, out, depth + 1);
			out += '\n';
		} else {
			size_t a = h + 7; while (a < eol && isspace((unsigned char)text[a])) a++;
			size_t b = a; while (b < eol && !isspace((unsigned char)text[b])) b++;
			size_t c = b; while (c < eol && isspace((unsigned char)text[c])) c++;
			size_t d = c; while (d < eol && !isspace((unsigned char)text[d])) d++;
			if (b > a + 1 && text[a] == '$') src.defs[text.substr(a, b - a)] = sfzExpand(text.substr(c, d - c), src.defs);
			i = std::max(d, b);
		}
	}
}

static bool parseSfz(const std::string& path, Instrument& inst, const std::map<std::string, std::string>* stored = nullptr) {
	std::string raw, text;
	if (!sfzReadFile(path, raw)) return false;
	// Record's files before 2.27.2 said two things they did not mean: loop_end was one
	// past the loop's last frame, where the format counts the last frame itself, and
	// an instrument without loops was one_shot, which plays on after its note ends.
	bool oldRecord = raw.find("Generated by Signal Function Set") != std::string::npos
	              && raw.find("Record format 2") == std::string::npos;
	SfzSource src;
	src.root = system::getDirectory(path);
	src.stored = stored;
	sfzExpandFile(raw, src.root, src, text, 0);
	SfzEmbedded& embedded = src.embedded;
	inst.includes = src.includes;

	inst.dir = system::getDirectory(path);
	inst.name = system::getStem(path);
	std::string defaultPath;
	std::map<std::string, std::string> gGlobal, gMaster, gGroup, gRegion;
	bool inRegion = false;
	int  swDefault = -1;   // file-wide `sw_default` — the keyswitch that's active at load
	// Every controller starts at 0, at the ones the MIDI world presets, or where the
	// file sets it.
	std::map<int, float> cc;                                   // 0..1
	cc[7] = 100.f / 127.f; cc[10] = 64.f / 127.f; cc[11] = 1.f;
	std::map<int, std::string> ccLabel;
	std::vector<int> ccOrder;                                  // as the file labels them
	std::map<int, PlayTable> curves;                           // <curve> sections, by number
	std::map<int, int> curveTab;                               // and where they went in inst.tables
	std::map<std::string, std::string> gCurve;
	std::map<int, std::string> swLabel;                        // sw_last key -> its name
	std::map<int, int> swTop;

	auto geti = [](std::map<std::string, std::string>& m, const char* k, int d) {
		auto it = m.find(k); return it == m.end() ? d : atoi(it->second.c_str()); };
	auto getf = [](std::map<std::string, std::string>& m, const char* k, float d) {
		auto it = m.find(k); return it == m.end() ? d : (float)atof(it->second.c_str()); };

	auto flush = [&]() {
		if (!inRegion) return;
		std::map<std::string, std::string> m = gGlobal;
		for (auto& kv : gMaster) m[kv.first] = kv.second;
		for (auto& kv : gGroup) m[kv.first] = kv.second;
		for (auto& kv : gRegion) m[kv.first] = kv.second;
		if (m.count("sw_default")) swDefault = sfzKeyNum(m["sw_default"]);   // capture before the filters below
		// Regions Play has no state to drive are dropped rather than mapped as
		// ordinary notes — every region on a key sounds together, so a release
		// resonance or a pedal noise would play under each note.
		std::string trig = m.count("trigger") ? m["trigger"] : "attack";
		// "first" is the note that starts a phrase and "legato" the ones joined to
		// it; without legato playing, every note is a first one
		if (trig != "attack" && trig != "first") return;
		if (m.count("sw_down") || m.count("sw_previous")) return;      // only while or after another key
		if (getf(m, "lobend", -1.f) > 0.f || getf(m, "hibend", 1.f) < 0.f) return;
		if (getf(m, "lochanaft", 0.f) > 0.f || getf(m, "lopolyaft", 0.f) > 0.f) return;

		SfzRegion r;
		// mods name the controller itself here, and its place in the list once that
		// is known; the ones a note sets are the negative numbers they stay
		bool ccPower = !(m.count("xf_cccurve") && m["xf_cccurve"] == "gain");
		std::set<int> xin, xout;
		std::map<int, std::pair<float, float>> gate;                   // the conditions on one controller are one range
		auto mod = [&](int c, uint8_t kind, uint8_t fn, float a, float b) -> PlayMod& {
			PlayMod q; q.ctl = c; q.kind = kind; q.fn = fn; q.a = a; q.b = b;
			r.mods.push_back(q);
			return r.mods.back();
		};
		static const struct { const char* name; uint8_t kind; float scale; } MODS[] = {
			{"amplitude", PlayMod::GAIN, 0.01f}, {"volume", PlayMod::DB, 1.f}, {"gain", PlayMod::DB, 1.f},
			{"pan", PlayMod::PAN, 0.01f}, {"tune", PlayMod::CENTS, 1.f}, {"pitch", PlayMod::CENTS, 1.f},
			{"ampeg_delay", PlayMod::EG, 1.f}, {"ampeg_attack", PlayMod::EG + 1, 1.f}, {"ampeg_hold", PlayMod::EG + 2, 1.f},
			{"ampeg_decay", PlayMod::EG + 3, 1.f}, {"ampeg_sustain", PlayMod::EG + 4, 0.01f}, {"ampeg_release", PlayMod::EG + 5, 1.f} };
		for (auto& kv : m) {
			const std::string& k = kv.first;
			if (k.find("cc") == std::string::npos) continue;
			if (k.compare(0, 5, "on_lo") == 0 || k.compare(0, 5, "on_hi") == 0
			 || k.compare(0, 8, "start_lo") == 0 || k.compare(0, 8, "start_hi") == 0) return;   // played BY a controller
			float v = (float)atof(kv.second.c_str());
			int c;
			if      ((c = sfzCcNum(k, "locc")) >= 0)   { gate.insert({c, {0.f, 1.f}}); gate[c].first = std::max(gate[c].first, (v - 0.01f) / 127.f); }
			else if ((c = sfzCcNum(k, "hicc")) >= 0)   { gate.insert({c, {0.f, 1.f}}); if (v < 127.f) gate[c].second = std::min(gate[c].second, (v + 0.99f) / 127.f); }
			else if ((c = sfzCcNum(k, "lohdcc")) >= 0) { gate.insert({c, {0.f, 1.f}}); gate[c].first = std::max(gate[c].first, v - 1e-4f); }
			else if ((c = sfzCcNum(k, "hihdcc")) >= 0) { gate.insert({c, {0.f, 1.f}}); gate[c].second = std::min(gate[c].second, v + 1e-4f); }
			else if ((c = sfzCcNum(k, "xfin_locc")) >= 0 || (c = sfzCcNum(k, "xfin_hicc")) >= 0) xin.insert(c);
			else if ((c = sfzCcNum(k, "xfout_locc")) >= 0 || (c = sfzCcNum(k, "xfout_hicc")) >= 0) xout.insert(c);
			else {
				// "pan_oncc10", and its older spellings "pan_cc10" and "pancc10"
				size_t e = k.find_last_not_of("0123456789") + 1;
				if (e == k.size() || e < 3 || k.compare(e - 2, 2, "cc") != 0) continue;
				c = atoi(k.c_str() + e);
				e -= 2;
				if (e > 3 && k.compare(e - 3, 3, "_on") == 0) e -= 3;
				else if (k[e - 1] == '_') e--;
				for (auto& q : MODS) {
					if (k.compare(0, e, q.name) != 0) continue;
					PlayMod& md = mod(c, q.kind, PlayMod::LINEAR, v * q.scale, 0.f);
					int cv = geti(m, (std::string(q.name) + string::f("_curvecc%d", c)).c_str(), 0);
					if (cv > 0) md.tab = -2 - cv;                      // resolved when every <curve> has been read
					break;
				}
			}
		}
		for (auto& g : gate) if (g.second.first > 0.f || g.second.second < 1.f) mod(g.first, PlayMod::ON, PlayMod::RANGE, g.second.first, g.second.second);
		for (int c : xin)
			mod(c, PlayMod::GAIN, PlayMod::XFIN, geti(m, string::f("xfin_locc%d", c).c_str(), 0),
			    geti(m, string::f("xfin_hicc%d", c).c_str(), 0)).power = ccPower;
		for (int c : xout)
			mod(c, PlayMod::GAIN, PlayMod::XFOUT, geti(m, string::f("xfout_locc%d", c).c_str(), 127),
			    geti(m, string::f("xfout_hicc%d", c).c_str(), 127)).power = ccPower;

		if (m.count("sample")) r.sample = m["sample"];
		r.group = geti(m, "group", 0); r.offBy = geti(m, "off_by", 0);
		if (m.count("off_mode") && m["off_mode"] == "normal") r.offTime = -1.f;
		else if (m.count("off_time")) r.offTime = clamp(getf(m, "off_time", 0.006f), 0.001f, 100.f);
		// end=-1, or the built-in *silence, sounds nothing but still cuts others off
		if (geti(m, "end", 0) < 0 || r.sample == "*silence") {
			if (r.group == 0) return;
			r.muteOnly = true; r.loaded = true;
		}
		if (m.count("sw_last")) r.swLast = sfzKeyNum(m["sw_last"]);
		else if (m.count("sw_lolast")) { r.swLast = sfzKeyNum(m["sw_lolast"]); swTop[r.swLast] = m.count("sw_hilast") ? sfzKeyNum(m["sw_hilast"]) : r.swLast; }
		if (r.swLast >= 0) {
			std::string& l = swLabel[r.swLast];
			if (l.empty() && m.count("sw_label")) l = m["sw_label"];
		}
		if (m.count("key")) { int k = sfzKeyNum(m["key"]); r.lokey = r.hikey = r.keycenter = k; }
		if (m.count("lokey")) r.lokey = sfzKeyNum(m["lokey"]);
		if (m.count("hikey")) r.hikey = sfzKeyNum(m["hikey"]);
		if (m.count("pitch_keycenter")) r.keycenter = sfzKeyNum(m["pitch_keycenter"]);
		r.lovel = geti(m, "lovel", 0); r.hivel = geti(m, "hivel", 127);
		r.tuneCents = getf(m, "tune", 0.f) + 100.f * getf(m, "transpose", 0.f);
		r.volumeDb = getf(m, "volume", 0.f) + getf(m, "global_volume", 0.f) + getf(m, "master_volume", 0.f)
		           + getf(m, "group_volume", 0.f);
		r.volGain = std::pow(10.f, r.volumeDb / 20.f);
		// what balances one layer against another, so it matters now they sound together
		float amp = std::max(0.f, getf(m, "amplitude", 100.f) / 100.f);
		if (amp != 1.f) r.volGain *= amp;
		if (m.count("amp_veltrack")) r.velTrack = clamp(getf(m, "amp_veltrack", 100.f) / 100.f, -1.f, 1.f);
		else r.velSpec = !oldRecord;
		r.offsetFrames = std::max(0L, (long)geti(m, "offset", 0));
		r.endFrames    = (geti(m, "end", 0) > 0) ? (long)geti(m, "end", 0) + 1 : 0;      // end is played
		r.pan          = clamp(getf(m, "pan", 0.f) / 100.f, -1.f, 1.f);
		if (m.count("pitch_keytrack")) r.keyTrack = getf(m, "pitch_keytrack", 100.f) / 100.f;
		r.egDelay   = getf(m, "ampeg_delay", 0.f);
		r.egHold    = getf(m, "ampeg_hold", 0.f);
		r.egAttack  = getf(m, "ampeg_attack", 0.f);
		r.egDecay   = getf(m, "ampeg_decay", 0.f);
		r.egSustain = clamp(getf(m, "ampeg_sustain", 100.f) / 100.f, 0.f, 1.f);
		r.egRelease = m.count("ampeg_release") ? std::max(0.f, getf(m, "ampeg_release", 0.f)) : -1.f;
		std::string lm = m.count("loop_mode") ? m["loop_mode"] : "";
		r.loopMode = (lm == "loop_sustain")    ? SfzRegion::LOOP_SUSTAIN
		           : (lm == "loop_continuous") ? SfzRegion::LOOP_CONTINUOUS
		                                       : SfzRegion::LOOP_NONE;
		r.oneShot    = (lm == "one_shot" && !oldRecord);
		r.loopAsFile = lm.empty();
		r.loopStart = m.count("loop_start") ? atol(m["loop_start"].c_str()) : -1;
		r.loopEnd   = m.count("loop_end")   ? atol(m["loop_end"].c_str()) + (oldRecord ? 0 : 1) : -1;
		r.xfadeSec  = std::max(0.f, getf(m, "loop_crossfade", 0.f));
		r.seqLength = std::max(1, geti(m, "seq_length", 1)); r.seqPos = std::max(1, geti(m, "seq_position", 1));
		r.loRand = getf(m, "lorand", 0.f); r.hiRand = getf(m, "hirand", 1.f);
		r.xfinLoVel  = geti(m, "xfin_lovel", 0);    r.xfinHiVel  = geti(m, "xfin_hivel", 0);
		r.xfoutLoVel = geti(m, "xfout_lovel", 127); r.xfoutHiVel = geti(m, "xfout_hivel", 127);
		if (m.count("xf_velcurve")) r.xfVelPower = (m["xf_velcurve"] != "gain");
		if (m.count("xfin_lokey"))  r.xfinLoKey  = sfzKeyNum(m["xfin_lokey"]);
		if (m.count("xfin_hikey"))  r.xfinHiKey  = sfzKeyNum(m["xfin_hikey"]);
		if (m.count("xfout_lokey")) r.xfoutLoKey = sfzKeyNum(m["xfout_lokey"]);
		if (m.count("xfout_hikey")) r.xfoutHiKey = sfzKeyNum(m["xfout_hikey"]);
		if (m.count("xf_keycurve")) r.xfKeyPower = (m["xf_keycurve"] != "gain");
		// amp_velcurve_N: the level at velocity N, straight lines between. 0 is
		// silent and 127 is full where the file does not say.
		std::map<int, float> vc;
		for (auto it = m.lower_bound("amp_velcurve_"); it != m.end() && it->first.compare(0, 13, "amp_velcurve_") == 0; ++it) {
			int v = sfzCcNum(it->first, "amp_velcurve_");
			if (v >= 0 && v <= 127) vc[v] = (float)atof(it->second.c_str());
		}
		if (!vc.empty()) {
			vc.insert({0, 0.f}); vc.insert({127, 1.f});
			r.velCurve = std::make_shared<std::vector<float>>(128);
			for (auto a = vc.begin(), b = std::next(a); b != vc.end(); ++a, ++b)
				for (int v = a->first; v <= b->first; v++)
					(*r.velCurve)[v] = a->second + (b->second - a->second) * (float)(v - a->first) / (float)(b->first - a->first);
		}
		if (r.muteOnly) { inst.regions.push_back(std::move(r)); return; }
		if (r.sample.empty()) return;
		auto e = embedded.find(sfzEmbedKey(r.sample));                 // by the name as written,
		if (e == embedded.end() && !defaultPath.empty()) e = embedded.find(sfzEmbedKey(defaultPath + r.sample));
		if (e != embedded.end()) r.embed = e->second;
		sfzFixSeparators(r.sample);
		if (!defaultPath.empty()) {
			std::string d = defaultPath;
			sfzFixSeparators(d);
			if (d.back() != '/') d += '/';
			r.sample = d + r.sample;
		}
		inst.regions.push_back(std::move(r));
	};
	// A <curve>: the value at a controller's position N is vN, with straight lines between.
	auto flushCurve = [&]() {
		if (gCurve.empty()) return;
		std::map<int, float> pt;
		for (auto& kv : gCurve) {
			int n = (kv.first[0] == 'v') ? sfzCcNum(kv.first, "v") : -1;
			if (n >= 0 && n <= 127) pt[n] = (float)atof(kv.second.c_str());
		}
		pt.insert({0, 0.f}); pt.insert({127, 1.f});
		PlayTable t;
		for (auto& q : pt) t.push_back({q.first / 127.f, q.second});
		curves[geti(gCurve, "curve_index", 0)] = t;
		gCurve.clear();
	};

	// tokenize on whitespace. A token WITHOUT '=' (and not a <header>) is a
	// continuation of the previous opcode's value — this is how SFZ allows spaces
	// in a value, most importantly sample paths (e.g. `sample=My Long Pad.wav`).
	// A header may have its first opcode written straight on to it:
	// <region>sample=kick.wav, which plenty of files do.
	size_t i = 0; int ctx = 0;   // 1 global, 2 group, 3 region, 4 control, 5 master, 6 anything else
	std::string* curVal = nullptr;
	while (i < text.size()) {
		while (i < text.size() && isspace((unsigned char)text[i])) i++;
		if (i >= text.size()) break;
		if (text[i] == '<') {
			size_t g = i; while (g < text.size() && text[g] != '>' && !isspace((unsigned char)text[g])) g++;
			std::string tok = text.substr(i, (g < text.size() && text[g] == '>') ? g + 1 - i : g - i);
			i += tok.size();
			curVal = nullptr;
			flush(); flushCurve(); inRegion = false;
			if (tok == "<region>")       { gRegion.clear(); inRegion = true; ctx = 3; }
			else if (tok == "<group>")   { gGroup.clear(); ctx = 2; }
			else if (tok == "<master>")  { gMaster.clear(); gGroup.clear(); ctx = 5; }
			else if (tok == "<global>")  { gGlobal.clear(); gMaster.clear(); gGroup.clear(); ctx = 1; }
			else ctx = (tok == "<control>") ? 4 : (tok == "<curve>") ? 7 : 6;
			continue;
		}
		size_t j = i; while (j < text.size() && !isspace((unsigned char)text[j])) j++;
		std::string tok = text.substr(i, j - i); i = j;
		size_t eq = tok.find('=');
		if (eq == std::string::npos) {   // continuation (value contained a space)
			if (curVal) { *curVal += ' '; *curVal += tok; }
			continue;
		}
		std::string k = tok.substr(0, eq), v = tok.substr(eq + 1);
		curVal = nullptr;
		if (ctx == 4) {
			int c;
			if (k == "default_path") { defaultPath = v; curVal = &defaultPath; }
			else if ((c = sfzCcNum(k, "label_cc")) >= 0) {
				if (!ccLabel.count(c)) ccOrder.push_back(c);
				ccLabel[c] = v; curVal = &ccLabel[c];
			}
			else if ((c = sfzCcNum(k, "set_cc")) >= 0)   cc[c] = clamp((float)atof(v.c_str()) / 127.f, 0.f, 1.f);
			else if ((c = sfzCcNum(k, "set_hdcc")) >= 0) cc[c] = clamp((float)atof(v.c_str()), 0.f, 1.f);
		}
		else if (ctx == 1) { gGlobal[k] = v; curVal = &gGlobal[k]; }
		else if (ctx == 5) { gMaster[k] = v; curVal = &gMaster[k]; }
		else if (ctx == 2) { gGroup[k] = v; curVal = &gGroup[k]; }
		else if (ctx == 3) { gRegion[k] = v; curVal = &gRegion[k]; }
		else if (ctx == 7) gCurve[k] = v;
	}
	flush(); flushCurve();

	// The controllers anything listens to, labelled ones first and in the file's order.
	std::set<int> used;
	for (const SfzRegion& r : inst.regions) for (const PlayMod& m : r.mods) used.insert(m.ctl);
	for (int c : used) if (!ccLabel.count(c)) ccOrder.push_back(c);
	std::map<int, int> ctlOf;
	ctlOf[131] = -1 - PLAY_NOTE_VEL; ctlOf[133] = -1 - PLAY_NOTE_KEY; ctlOf[135] = -1 - PLAY_NOTE_RAND;
	ctlOf[136] = -1 - PLAY_NOTE_BIRAND; ctlOf[137] = -1 - PLAY_NOTE_ALT;
	for (int c : ccOrder) {
		if (!used.count(c) || ctlOf.count(c)) continue;
		PlayCtl q;
		q.id = string::f("cc%d", c); q.cc = c;
		q.name = ccLabel.count(c) ? ccLabel[c] : sfzCcName(c);
		while (!q.name.empty() && isspace((unsigned char)q.name.back())) q.name.pop_back();
		q.def = q.val = cc[c];
		ctlOf[c] = (int)inst.ctls.size();
		inst.ctls.push_back(q);
	}
	for (SfzRegion& r : inst.regions) for (PlayMod& m : r.mods) {
		m.ctl = ctlOf[m.ctl];
		if (m.tab > -2) continue;
		int c = -2 - m.tab;
		if (!curveTab.count(c)) {
			curveTab[c] = (int)inst.tables.size();
			inst.tables.push_back(curves.count(c) ? curves[c] : sfzCurve(c));
		}
		m.tab = curveTab[c];
	}
	// Keyswitched libraries stack every articulation on the same keys, and one key
	// each, outside the playing range, says which sounds. It starts on the one the
	// file names, or the lowest when it names none (or one that is not there).
	int artic = -1;
	if (!swLabel.empty()) {
		PlayCtl q;
		q.id = "art"; q.name = "Articulation";
		std::map<int, int> at;
		for (auto& l : swLabel) {
			at[l.first] = (int)q.opts.size();
			q.opts.push_back(l.second.empty() ? string::f("%s%d", PLAY_NOTES[l.first % 12], l.first / 12 - 1) : l.second);
			inst.swKeys.push_back({l.first, swTop.count(l.first) ? swTop[l.first] : l.first});
		}
		q.def = q.val = q.ofOption(at.count(swDefault) ? at[swDefault] : 0);
		artic = (int)inst.ctls.size();
		for (SfzRegion& r : inst.regions) if (r.swLast >= 0) {
			int k = at[r.swLast];
			PlayMod m; m.ctl = artic; m.kind = PlayMod::ON; m.fn = PlayMod::RANGE;
			m.a = q.ofOption(k) - 0.499f / std::max(1, (int)q.opts.size() - 1);
			m.b = q.ofOption(k) + 0.499f / std::max(1, (int)q.opts.size() - 1);
			r.mods.push_back(m);
		}
		inst.ctls.push_back(q);
	}
	playFinishControls(inst, artic);
	playFitSequences(inst);
	for (const SfzRegion& r : inst.regions) if (!r.muteOnly) return true;
	return false;
}

// ─── DecentSampler (.dspreset) parsing ───────────────────────────────────────
// XML: <DecentSampler><groups ...><group ...><sample path= rootNote= loNote= .../>.
// Attributes cascade groups→group→sample; tuning and volume accumulate across
// levels (DecentSampler convention), everything else overrides. Mapped onto the
// same SfzRegion so the voice engine is shared.
static std::map<std::string, std::string> dsAttrs(const std::string& s) {
	std::map<std::string, std::string> m;
	size_t i = 0;
	while (i < s.size()) {
		while (i < s.size() && !(isalpha((unsigned char)s[i]) || s[i] == '_')) i++;
		if (i >= s.size()) break;
		size_t j = i;
		while (j < s.size() && (isalnum((unsigned char)s[j]) || s[j] == '_' || s[j] == '-' || s[j] == ':')) j++;
		std::string key = s.substr(i, j - i);
		size_t k = j; while (k < s.size() && isspace((unsigned char)s[k])) k++;
		if (k >= s.size() || s[k] != '=') { i = j + 1; continue; }
		k++; while (k < s.size() && isspace((unsigned char)s[k])) k++;
		if (k >= s.size()) break;
		char q = s[k];
		if (q == '"' || q == '\'') {
			k++; size_t e = k; while (e < s.size() && s[e] != q) e++;
			m[key] = s.substr(k, e - k); i = e + 1;
		} else {
			size_t e = k; while (e < s.size() && !isspace((unsigned char)s[e]) && s[e] != '/' && s[e] != '>') e++;
			m[key] = s.substr(k, e - k); i = e;
		}
	}
	return m;
}
static float dsVolToDb(const std::string& v) {
	if (v.empty()) return 0.f;
	size_t n = v.size();
	if (n >= 2 && (v[n - 1] == 'B' || v[n - 1] == 'b') && (v[n - 2] == 'd' || v[n - 2] == 'D'))
		return (float)atof(v.c_str());           // "-6dB"
	float g = (float)atof(v.c_str());             // linear gain
	if (g == 0.f) return -200.f;                  // "0" is silence, not 0 dB
	return g > 0.f ? 20.f * std::log10(g) : 0.f;
}

// A preset's knobs, menus and buttons set levels, envelopes, pan and tuning and
// switch groups on and off, for the whole preset, a group, or whatever has a tag.
// DecentSampler applies every one of them when the preset opens.
struct DsBind {
	int ctl = 0, option = -1;                    // the option of a menu or button this belongs to, -1 for a knob
	uint8_t kind = PlayMod::GSET;
	int group = -1; std::vector<std::string> tags;       // neither: the whole preset
	bool levelTag = false, levelInst = false;
	PlayTable tab;                               // the control's 0..1 to what it sets
	std::string target;
};
static std::vector<std::string> dsTags(const std::string& s) {
	std::vector<std::string> out;
	size_t i = 0;
	while (i <= s.size()) {
		size_t j = s.find(',', i); if (j == std::string::npos) j = s.size();
		size_t a = i, b = j;
		while (a < b && isspace((unsigned char)s[a])) a++;
		while (b > a && isspace((unsigned char)s[b - 1])) b--;
		if (b > a) out.push_back(s.substr(a, b - a));
		i = j + 1;
	}
	return out;
}
static bool dsTrue(const std::string& s) { std::string l = string::lowercase(s); return l == "true" || (atof(l.c_str()) != 0.0); }
static bool dsBinding(std::map<std::string, std::string>& b, const PlayCtl& ctl, float optValue, DsBind& out) {
	auto get = [&](const char* k) { auto it = b.find(k); return it == b.end() ? std::string() : it->second; };
	std::string par = get("parameter"), level = get("level"), type = get("type");
	if (get("enabled") == "false" || type == "modulator" || type == "effect" || type == "note_binding") return false;
	float scale = 1.f;
	static const char* ENV[6] = {"", "ENV_ATTACK", "ENV_HOLD", "ENV_DECAY", "ENV_SUSTAIN", "ENV_RELEASE"};
	int env = 0; for (int k = 1; k < 6; k++) if (par == ENV[k]) env = k;
	if (par == "AMP_VOLUME" || par == "TAG_VOLUME" || par == "GROUP_VOLUME") out.kind = PlayMod::GSET;
	else if (par == "ENABLED" || par == "TAG_ENABLED") out.kind = PlayMod::OSET;
	else if (env) out.kind = PlayMod::EGSET + env;
	else if (par == "PAN") { out.kind = PlayMod::PAN; scale = 0.01f; }
	else if (par == "GLOBAL_TUNING" || par == "GROUP_TUNING") { out.kind = PlayMod::CENTS; scale = 100.f; }
	else if (par == "AMP_VEL_TRACK") out.kind = PlayMod::VELTRACK;
	else return false;
	if (level == "instrument") { out.levelInst = true; if (out.kind == PlayMod::OSET) return false; }
	else if (level == "group") {
		std::string pos = get("position"); if (pos.empty()) pos = get("groupIndex");
		if (pos.empty()) return false;
		out.group = atoi(pos.c_str());
	}
	else if (level == "tag") {
		out.levelTag = true;
		out.tags = dsTags(get("identifier").empty() ? get("tags") : get("identifier"));
		if (out.tags.empty()) return false;
	}
	else return false;

	// value -> what it sets, as straight lines over the control's travel
	float lo = out.option >= 0 ? optValue : ctl.lo, hi = out.option >= 0 ? optValue : ctl.hi;
	float factor = get("factor").empty() ? 1.f : (float)atof(get("factor").c_str());
	std::string tr = get("translation");
	if (tr == "fixed_value") {
		std::string raw = get("translationValue");
		float y = (out.kind == PlayMod::OSET) ? (dsTrue(raw) ? 1.f : 0.f) : (float)atof(raw.c_str());
		out.tab = {{0.f, y}};
	}
	else if (tr == "table") {
		PlayTable t;
		std::string tab = get("translationTable"); if (tab.empty()) tab = "0,0;1,1";
		for (size_t i = 0; i < tab.size(); ) {
			size_t e = tab.find(';', i); if (e == std::string::npos) e = tab.size();
			std::string q = tab.substr(i, e - i); size_t c = q.find(',');
			if (c != std::string::npos) t.push_back({(float)atof(q.c_str()), (float)atof(q.c_str() + c + 1)});
			i = e + 1;
		}
		if (hi == lo || factor <= 0.f) out.tab = {{0.f, playTableAt(t, lo * factor)}};
		else for (auto& q : t) out.tab.push_back({(q.first / factor - lo) / (hi - lo), q.second});
	}
	else if (!get("translationOutputMin").empty() || !get("translationOutputMax").empty()) {
		float oLo = get("translationOutputMin").empty() ? 0.f : (float)atof(get("translationOutputMin").c_str());
		float oHi = get("translationOutputMax").empty() ? 1.f : (float)atof(get("translationOutputMax").c_str());
		if (get("translationReversed") == "true") std::swap(oLo, oHi);
		if (hi == lo) out.tab = {{0.f, oLo}}; else out.tab = {{0.f, oLo}, {1.f, oHi}};
	}
	else if (hi == lo) out.tab = {{0.f, lo * factor}};
	else out.tab = {{0.f, lo * factor}, {1.f, hi * factor}};
	if (out.tab.empty()) return false;
	for (auto& q : out.tab) q.second *= scale;
	out.target = level + ":" + string::f("%d:%d", out.kind, out.group);
	return true;
}

static bool parseDecentSampler(const std::string& path, Instrument& inst) {
	FILE* f = std::fopen(path.c_str(), "rb");
	if (!f) return false;
	std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
	std::string text(n, 0); if (std::fread(&text[0], 1, n, f) != (size_t)n) {} std::fclose(f);
	for (size_t p = text.find("<!--"); p != std::string::npos; p = text.find("<!--")) {
		size_t e = text.find("-->", p);
		if (e == std::string::npos) { text.erase(p); break; }
		text.erase(p, e + 3 - p);
	}
	inst.dir = system::getDirectory(path);
	inst.name = system::getStem(path);

	std::map<std::string, std::string> gGlobal, gGroup;
	std::vector<DsBind> binds;
	int group = -1;                              // index of the <group> being read: what a binding's position counts
	bool inGroup = false;                        // a <group> need not have any attributes
	enum { CTL_NONE, CTL_KNOB, CTL_MENU, CTL_BUTTON };
	int ctl = CTL_NONE, option = 0, nUi = 0;
	std::vector<int> regGroup; std::vector<std::vector<std::string>> regTags;
	std::vector<float> groupDb; std::vector<char> groupOn;
	std::vector<std::string> tagNames;
	size_t i = 0;
	while ((i = text.find('<', i)) != std::string::npos) {
		if (text.compare(i, 2, "<?") == 0 || text.compare(i, 2, "<!") == 0) {
			size_t e = text.find('>', i); if (e == std::string::npos) break; i = e + 1; continue;
		}
		size_t end = text.find('>', i); if (end == std::string::npos) break;
		std::string tag = text.substr(i + 1, end - i - 1); i = end + 1;
		size_t ns = 0; while (ns < tag.size() && isspace((unsigned char)tag[ns])) ns++;
		bool closing = (ns < tag.size() && tag[ns] == '/'); if (closing) ns++;
		size_t ne = ns; while (ne < tag.size() && !isspace((unsigned char)tag[ne]) && tag[ne] != '/' && tag[ne] != '>') ne++;
		std::string name = tag.substr(ns, ne - ns), body = tag.substr(ne);

		bool knob = (name == "labeled-knob" || name == "control"), menu = (name == "menu"), button = (name == "button");
		if (closing) {
			if (name == "group") { gGroup.clear(); inGroup = false; }
			if (knob || menu || button) ctl = CTL_NONE;
			continue;
		}
		if (name == "groups") { gGlobal = dsAttrs(body); continue; }
		if (name == "group") { gGroup = dsAttrs(body); group++; inGroup = true; continue; }
		if (knob || menu || button) {
			std::map<std::string, std::string> a = dsAttrs(body);
			bool selfClosed = !body.empty() && body.back() == '/';
			ctl = selfClosed ? CTL_NONE : knob ? CTL_KNOB : menu ? CTL_MENU : CTL_BUTTON;
			PlayCtl q;
			q.id = string::f("ui%d", ++nUi);
			q.name = !a["parameterName"].empty() ? a["parameterName"] : !a["label"].empty() ? a["label"] : a["tooltip"];
			float v = (float)atof(a["value"].c_str());
			if (knob) {
				if (q.name.empty()) q.name = string::f("Knob %d", nUi);
				q.lo = (float)atof(a["minValue"].c_str());
				q.hi = a["maxValue"].empty() ? 1.f : (float)atof(a["maxValue"].c_str());
				if (q.hi <= q.lo) q.hi = q.lo + 1.f;
				q.percent = (q.lo == 0.f && q.hi == 1.f);
				q.unset = a["value"].empty();
				q.def = clamp((v - q.lo) / (q.hi - q.lo), 0.f, 1.f);
			} else {
				if (q.name.empty()) q.name = string::f("%s %d", menu ? "Menu" : "Button", nUi);
				q.def = v - (menu ? 1.f : 0.f);          // which option: a menu counts from 1, a button from 0
			}
			option = -1;
			if (ctl != CTL_NONE) inst.ctls.push_back(q);
			continue;
		}
		if ((name == "option" || name == "state") && (ctl == CTL_MENU || ctl == CTL_BUTTON)) {
			std::map<std::string, std::string> a = dsAttrs(body);
			option++;
			inst.ctls.back().opts.push_back(a["name"].empty() ? string::f("%d", option + 1) : a["name"]);
			continue;
		}
		if (name == "binding" && ctl != CTL_NONE) {
			std::map<std::string, std::string> b = dsAttrs(body);
			DsBind q;
			q.ctl = (int)inst.ctls.size() - 1;
			if (ctl != CTL_KNOB) q.option = std::max(0, option);
			if (dsBinding(b, inst.ctls.back(), (float)(option + (ctl == CTL_MENU ? 1 : 0)), q)) {
				// what DecentSampler itself starts these at
				PlayCtl& c = inst.ctls.back();
				if (c.unset && (q.kind == PlayMod::GSET || q.kind == PlayMod::VELTRACK || q.kind == PlayMod::EGSET + 4))
					c.def = clamp((1.f - c.lo) / (c.hi - c.lo), 0.f, 1.f);
				binds.push_back(q);
			}
			continue;
		}
		if (name != "sample") continue;

		std::map<std::string, std::string> sa = dsAttrs(body);
		auto pick = [&](const char* k) -> std::string {
			auto it = sa.find(k); if (it != sa.end()) return it->second;
			it = gGroup.find(k); if (it != gGroup.end()) return it->second;
			it = gGlobal.find(k); if (it != gGlobal.end()) return it->second;
			return std::string();
		};
		std::string sp = pick("path"); if (sp.empty()) continue;
		{ std::string t = pick("trigger"); if (!t.empty() && t != "attack") continue; }   // as in parseSfz()
		sfzFixSeparators(sp);
		SfzRegion r;
		r.sample = sp;
		int root = -1;
		{ std::string s = pick("rootNote"); if (s.empty()) s = pick("rootKey"); if (s.empty()) s = pick("pitchKeyCenter"); if (!s.empty()) root = sfzKeyNum(s); }
		std::string loS = pick("loNote"); if (loS.empty()) loS = pick("loKey");
		std::string hiS = pick("hiNote"); if (hiS.empty()) hiS = pick("hiKey");
		r.lokey = !loS.empty() ? sfzKeyNum(loS) : (root >= 0 ? root : 0);
		r.hikey = !hiS.empty() ? sfzKeyNum(hiS) : (root >= 0 ? root : 127);
		r.keycenter = root >= 0 ? root : r.lokey;
		{ std::string s = pick("loVel"); r.lovel = s.empty() ? 0 : atoi(s.c_str()); }
		{ std::string s = pick("hiVel"); r.hivel = s.empty() ? 127 : atoi(s.c_str()); }
		float tuning = 0.f, volDb = 0.f;
		std::map<std::string, std::string>* levels[3] = { &gGlobal, &gGroup, &sa };
		for (auto* mp : levels) {
			auto t = mp->find("tuning"); if (t != mp->end()) tuning += (float)atof(t->second.c_str());
			auto v = mp->find("volume"); if (v != mp->end()) volDb += dsVolToDb(v->second);
		}
		r.tuneCents = tuning * 100.f;
		r.volumeDb = volDb; r.volGain = std::pow(10.f, volDb / 20.f);
		// DecentSampler states looping with loopEnabled, and names the kind in
		// loopMode. A file may carry loopMode="sustain" with no loopEnabled at
		// all, so naming the mode counts as enabling it.
		{
			std::string en = pick("loopEnabled"), md = string::lowercase(pick("loopMode"));
			bool on = (en == "true" || en == "1") || md == "sustain" || md == "forward";
			r.loopMode = !on ? SfzRegion::LOOP_NONE
			           : (md == "sustain") ? SfzRegion::LOOP_SUSTAIN
			                               : SfzRegion::LOOP_CONTINUOUS;
		}
		{ std::string s = pick("loopStart"); if (!s.empty()) r.loopStart = atol(s.c_str()); }
		{ std::string s = pick("loopEnd"); if (!s.empty()) r.loopEnd = atol(s.c_str()) + 1; }      // the last frame, as in SFZ
		{ std::string s = pick("loopCrossfade"); if (!s.empty()) r.xfade = std::max(0L, atol(s.c_str())); }
		r.xfadeLinear = (pick("loopCrossfadeMode") == "linear");
		// seqMode "always" is the default: every matching sample sounds together,
		// whatever its position. Otherwise they take turns, and a length that is
		// not stated is worked out from the positions (playFitSequences).
		{
			std::string md = string::lowercase(pick("seqMode"));
			if (md == "round_robin" || md == "random" || md == "true_random") {
				std::string l = pick("seqLength"), q = pick("seqPosition");
				r.seqLength = l.empty() ? 0 : atoi(l.c_str());
				r.seqPos = q.empty() ? 1 : std::max(1, atoi(q.c_str()));
				r.seqRandom = (md == "random") ? 1 : (md == "true_random") ? 2 : 0;
			}
		}
		// start/end are written as floats by several editors ("83859.000"), so
		// they are parsed as such and then truncated — atol() would stop at the
		// point on some, and reading them as ints is how a trim silently becomes
		// "play the whole file".
		{ std::string s = pick("start"); if (!s.empty()) r.offsetFrames = std::max(0.0, atof(s.c_str())); }
		{ std::string s = pick("end");   if (!s.empty() && atof(s.c_str()) > 0.0) r.endFrames = (long)atof(s.c_str()) + 1; }
		{ std::string s = pick("pan");   if (!s.empty()) r.pan = clamp((float)atof(s.c_str()) / 100.f, -1.f, 1.f); }
		{ std::string s = pick("pitchKeyTrack"); if (!s.empty()) r.keyTrack = (float)atof(s.c_str()); }
		// DecentSampler states velocity→amplitude as 0..1 and defaults to 1;
		// Play's velTrack is the same idea on SFZ's 0..100 scale. A library that
		// says ampVelTrack="0" has baked its dynamics into the layers already,
		// and scaling them again by velocity is what makes it play quiet.
		{ std::string s = pick("ampVelTrack"); if (!s.empty()) r.velTrack = clamp((float)atof(s.c_str()), -1.f, 1.f); }
		// Amp envelope (DecentSampler: seconds; sustain 0..1)
		{ std::string s = pick("attack");  if (!s.empty()) r.egAttack  = (float)atof(s.c_str()); }
		{ std::string s = pick("decay");   if (!s.empty()) r.egDecay   = (float)atof(s.c_str()); }
		{ std::string s = pick("sustain"); if (!s.empty()) r.egSustain = clamp((float)atof(s.c_str()), 0.f, 1.f); }
		{ std::string s = pick("release"); if (!s.empty()) r.egRelease = (float)atof(s.c_str()); }
		regGroup.push_back(inGroup ? group : -1);
		std::vector<std::string> tags = dsTags(gGroup.count("tags") ? gGroup["tags"] : "");
		if (sa.count("tags")) for (const std::string& t : dsTags(sa["tags"])) tags.push_back(t);
		regTags.push_back(tags);
		// drums that cut each other off: tags and silencedByTags, as bits
		auto bits = [&](const std::vector<std::string>& v) {
			uint64_t b = 0;
			for (const std::string& t : v) {
				size_t k = 0; while (k < tagNames.size() && tagNames[k] != t) k++;
				if (k == tagNames.size() && k < 64) tagNames.push_back(t);
				if (k < 64) b |= 1ull << k;
			}
			return b;
		};
		{
			std::string by = pick("silencedByTags"), mode = pick("silencingMode"), dec = pick("silencingDecay");
			r.offTags = bits(dsTags(by));
			r.tags = bits(tags);
			if (atof(dec.c_str()) > 0.0) r.offTime = (float)atof(dec.c_str()); else if (mode == "normal") r.offTime = -1.f;
		}
		groupDb.push_back(gGroup.count("volume") ? dsVolToDb(gGroup["volume"]) : 0.f);
		groupOn.push_back(!(gGroup.count("enabled") && !dsTrue(gGroup["enabled"])));
		inst.regions.push_back(std::move(r));
	}
	// the controls, now that every one of them has been read (the <ui> may come last)
	for (PlayCtl& q : inst.ctls) {
		if (!q.opts.empty()) q.def = q.ofOption(clamp((int)std::lround(q.def), 0, (int)q.opts.size() - 1));
		q.val = q.def;
	}
	std::map<std::string, int> targets;
	std::vector<std::vector<int>> byTarget;                  // in the order they were written, so the last one counts
	for (size_t k = 0; k < binds.size(); k++) {
		std::vector<std::string> names = binds[k].tags.empty() ? std::vector<std::string>{""} : binds[k].tags;
		for (const std::string& t : names) {
			auto it = targets.insert({binds[k].target + ":" + t, (int)byTarget.size()});
			if (it.second) byTarget.push_back({});
			byTarget[it.first->second].push_back((int)k);
		}
		inst.tables.push_back(binds[k].tab);
	}
	std::vector<std::string> targetTag(byTarget.size());
	for (auto& t : targets) targetTag[t.second] = t.first.substr(t.first.rfind(':') + 1);
	// A knob for the level of the whole preset is read against where it starts, so
	// the preset plays at the level its samples and groups give it.
	std::vector<float> instLevel(binds.size(), 1.f);
	for (size_t k = 0; k < binds.size(); k++) if (binds[k].levelInst && binds[k].kind == PlayMod::GSET) {
		float g = playTableAt(binds[k].tab, inst.ctls[binds[k].ctl].def);
		if (g > 1e-4f) instLevel[k] = 1.f / g;
	}
	for (size_t q = 0; q < inst.regions.size(); q++) {
		SfzRegion& r = inst.regions[q];
		bool switched = false;                               // a control decides whether the group is on
		for (size_t t = 0; t < byTarget.size(); t++) {
			const DsBind& head = binds[byTarget[t][0]];
			if (head.levelTag ? std::find(regTags[q].begin(), regTags[q].end(), targetTag[t]) == regTags[q].end()
			                  : (!head.levelInst && head.group != regGroup[q])) continue;
			if (head.kind == PlayMod::OSET && !head.levelTag) {
				switched = true;
				PlayMod m;                                   // as the group says, for a menu option that does not
				m.ctl = PLAY_CONST; m.kind = PlayMod::OSET; m.target = (int)t; m.fn = PlayMod::LINEAR;
				m.tab = (int)inst.tables.size() + (groupOn[q] ? 1 : 0);
				m.a = 1.f;
				r.mods.push_back(m);
			}
			for (int k : byTarget[t]) {
				const DsBind& b = binds[k];
				PlayMod m;
				m.ctl = b.ctl; m.kind = b.kind; m.target = (int)t; m.tab = k;
				if (b.option >= 0) { m.fn = PlayMod::OPTION; m.a = (float)b.option; m.b = b.tab[0].second * instLevel[k]; }
				else { m.fn = PlayMod::LINEAR; m.a = instLevel[k]; }
				// a knob on a group's volume sets the same volume the group states
				if (b.kind == PlayMod::GSET && b.group >= 0 && !b.levelTag) {
					float g = 1.f / std::pow(10.f, groupDb[q] / 20.f);
					if (b.option >= 0) m.b *= g; else m.a *= g;
				}
				r.mods.push_back(m);
			}
		}
		if (!switched && !groupOn[q]) {
			PlayMod m; m.ctl = PLAY_CONST; m.kind = PlayMod::ON; m.tab = (int)inst.tables.size(); m.a = 1.f;
			r.mods.push_back(m);
		}
	}
	inst.tables.push_back({{0.f, 0.f}});                     // off, and on, whatever the note
	inst.tables.push_back({{0.f, 1.f}});
	playFinishControls(inst, -1);
	playFitSequences(inst);
	return !inst.regions.empty();
}

// A .dsbundle is a folder holding a .dspreset (+ a Samples/ folder) — and often
// SEVERAL .dspresets, one per articulation (Marxophone ships 6, Phase8 ships 25).
// Returns all of them, sorted, because `system::getEntries` hands back directory
// order: picking "the first one" meant the bundle loaded whichever patch the
// filesystem happened to name first, and said nothing about the others.
static std::vector<std::string> findDspresetsIn(const std::string& dir, int depth = 2);
static std::string findDspresetIn(const std::string& dir) {
	std::vector<std::string> v = findDspresetsIn(dir);
	return v.empty() ? std::string() : v[0];
}

// A .dslibrary is a ZIP of a .dspreset plus its samples — the format DecentSampler
// packs are actually distributed in. Rack's own unarchiver runs `tar --zstd` and
// nothing else, and no libarchive or zlib symbol is exported from libRack, so a
// plugin that wants to read a zip has to carry the decompressor: hence miniz,
// vendored beside dr_wav and dr_flac for the same reason.
//
// Entry names come out of an untrusted archive, so they are validated rather
// than trusted: an absolute path or a ".." segment would let an archive write
// anywhere the user can write, and unzipping a sample pack is not a thing that
// should be able to do that.
static bool dsSafeEntryName(const std::string& n) {
	if (n.empty() || n[0] == '/' || n[0] == '\\') return false;
	if (n.size() > 1 && n[1] == ':') return false;              // C:\…
	size_t i = 0;
	while (i < n.size()) {
		size_t j = n.find_first_of("/\\", i);
		std::string seg = n.substr(i, (j == std::string::npos ? n.size() : j) - i);
		if (seg == "..") return false;
		if (j == std::string::npos) break;
		i = j + 1;
	}
	return true;
}

static bool unzipToDirectory(const std::string& zipPath, const std::string& dir, std::string& err) {
	mz_zip_archive z;
	std::memset(&z, 0, sizeof(z));
	if (!mz_zip_reader_init_file(&z, zipPath.c_str(), 0)) {
		err = "not a readable zip";
		WARN("Play: %s is not a readable zip archive", zipPath.c_str());
		return false;
	}
	mz_uint n = mz_zip_reader_get_num_files(&z);
	int wrote = 0, skipped = 0;
	for (mz_uint i = 0; i < n; i++) {
		mz_zip_archive_file_stat st;
		if (!mz_zip_reader_file_stat(&z, i, &st)) { skipped++; continue; }
		std::string name = st.m_filename;
		for (char& c : name) if (c == '\\') c = '/';
		if (!dsSafeEntryName(name)) {
			WARN("Play: refusing archive entry \"%s\" — it points outside the unpack folder", st.m_filename);
			skipped++; continue;
		}
		std::string out = system::join(dir, name);
		if (mz_zip_reader_is_file_a_directory(&z, i)) { system::createDirectories(out); continue; }
		// __MACOSX/ resource forks and .DS_Store ride along in most of these
		// archives; they are not samples and writing them out is just litter.
		if (name.compare(0, 9, "__MACOSX/") == 0 || system::getFilename(name) == ".DS_Store") continue;
		system::createDirectories(system::getDirectory(out));
		if (mz_zip_reader_extract_to_file(&z, i, out.c_str(), 0)) wrote++;
		else { WARN("Play: could not write \"%s\"", out.c_str()); skipped++; }
	}
	mz_zip_reader_end(&z);
	if (!wrote) { err = "archive was empty"; return false; }
	if (skipped) WARN("Play: %d of %u archive entries skipped", skipped, (unsigned)n);
	return true;
}

static std::string unpackDslibrary(const std::string& path, std::string& err) {
	std::string dir = asset::user("SignalFunctionSet/dslibrary/" + system::getStem(path));
	if (!findDspresetIn(dir).empty()) return dir;               // already unpacked
	system::createDirectories(dir);
	if (!unzipToDirectory(path, dir, err)) { system::removeRecursively(dir); return ""; }
	if (findDspresetIn(dir).empty()) {
		// It unpacked, but there is no instrument in it.
		WARN("Play: no .dspreset inside \"%s\"", path.c_str());
		err = "no .dspreset inside";
		system::removeRecursively(dir);
		return "";
	}
	return dir;
}

static std::vector<std::string> findDspresetsIn(const std::string& dir, int depth) {
	std::vector<std::string> out;
	if (!system::isDirectory(dir)) return out;
	for (const std::string& e : system::getEntries(dir))
		if (string::lowercase(system::getExtension(e)) == ".dspreset") out.push_back(e);
	if (out.empty() && depth > 0) {                          // then look further in
		for (const std::string& e : system::getEntries(dir)) {
			if (!system::isDirectory(e)) continue;
			std::vector<std::string> sub = findDspresetsIn(e, depth - 1);
			out.insert(out.end(), sub.begin(), sub.end());
			if (!out.empty()) break;                         // one folder's worth
		}
	}
	std::sort(out.begin(), out.end());
	return out;
}

// Decode one region's file to interleaved int16. WAV and FLAC are both common in
// SFZ libraries (VCSL ships FLAC throughout); we pick by extension and fall back
// to the other decoder, since a mislabelled extension is easier to hit than a
// genuinely broken file. Caller frees with std::free().
// `loop` receives the WAV's own first loop, if it has one.
struct WavLoop { long start = -1, end = -1; };                 // end one past the last frame
static int16_t* playReadWav(drwav& w, unsigned int& ch, unsigned int& sr, uint64_t& frames, WavLoop& loop) {
	ch = w.channels; sr = w.sampleRate;
	for (drwav_uint32 m = 0; m < w.metadataCount && loop.end < 0; m++) {
		if (w.pMetadata[m].type != drwav_metadata_type_smpl) continue;
		const drwav_smpl& s = w.pMetadata[m].data.smpl;
		if (s.sampleLoopCount > 0 && s.pLoops) {                // in frames, whatever dr_wav calls them
			loop.start = (long)s.pLoops[0].firstSampleByteOffset;
			loop.end = (long)s.pLoops[0].lastSampleByteOffset + 1;
		}
	}
	int16_t* d = nullptr;
	uint64_t n = w.totalPCMFrameCount;
	if (ch > 0 && n > 0 && n < ((uint64_t)1 << 33) / ch) d = (int16_t*)std::malloc((size_t)(n * ch) * sizeof(int16_t));
	frames = d ? drwav_read_pcm_frames_s16(&w, n, d) : 0;
	drwav_uninit(&w);
	if (d && frames == 0) { std::free(d); d = nullptr; }
	const long total = (long)frames;
	const bool valid = loop.start >= 0 && loop.start < loop.end && loop.end <= total;
	if (!valid) loop = WavLoop();
	return d;
}
static int16_t* playDecodeFile(const std::string& p, unsigned int& ch, unsigned int& sr, uint64_t& frames, WavLoop& loop) {
	std::string ext = string::lowercase(system::getExtension(p));
	bool flacFirst = (ext == ".flac");
	for (int attempt = 0; attempt < 2; attempt++) {
		bool tryFlac = (attempt == 0) ? flacFirst : !flacFirst;
		if (tryFlac) {
			drflac_uint64 n = 0;
			drflac_int16* d = drflac_open_file_and_read_pcm_frames_s16(p.c_str(), &ch, &sr, &n, NULL);
			if (d && ch > 0 && n > 0) { frames = n; return (int16_t*)d; }
			if (d) drflac_free(d, NULL);
		} else {
			drwav w;
			if (drwav_init_file_with_metadata(&w, p.c_str(), 0, NULL))
				if (int16_t* d = playReadWav(w, ch, sr, frames, loop)) return d;
		}
	}
	return nullptr;
}

// The same for a file carried inside the .sfz.
static int16_t* playDecodeMemory(const std::vector<uint8_t>& b, unsigned int& ch, unsigned int& sr, uint64_t& frames, WavLoop& loop) {
	if (b.size() > 4 && std::memcmp(b.data(), "fLaC", 4) == 0) {
		drflac_uint64 n = 0;
		drflac_int16* d = drflac_open_memory_and_read_pcm_frames_s16(b.data(), b.size(), &ch, &sr, &n, NULL);
		if (d && ch > 0 && n > 0) { frames = n; return (int16_t*)d; }
		if (d) drflac_free(d, NULL);
		return nullptr;
	}
	drwav w;
	return drwav_init_memory_with_metadata(&w, b.data(), b.size(), 0, NULL) ? playReadWav(w, ch, sr, frames, loop) : nullptr;
}

// The end of a crossfaded loop: the last `xfade` frames before loopEnd fading out
// while the same number before loopStart fade in, so the loop arrives at its start
// already playing it. The level is held through the fade by what the two pieces
// measure as having in common, so neither a pure tone (which linear suits) nor a
// choir (which equal power suits) swells or dips.
static void playMakeLoopFade(SfzRegion& r) {
	long len = r.loopEnd - r.loopStart;
	long n = r.xfade > 0 ? r.xfade : (long)(r.xfadeSec * r.srcRate);
	n = std::min(n, std::min(r.loopStart, len));
	r.xfade = 0;
	if (n < 2 || len <= 0) return;
	long a = r.loopEnd - n, b = r.loopStart - n;
	double ab = 0, aa = 0, bb = 0;
	for (long k = 0; k < n; k++) {
		double x = (double)r.L[a + k] + r.R[a + k], y = (double)r.L[b + k] + r.R[b + k];
		ab += x * y; aa += x * x; bb += y * y;
	}
	double rho = (aa > 0 && bb > 0) ? std::max(0.0, std::min(1.0, ab / std::sqrt(aa * bb))) : 0.0;
	if (r.xfadeLinear) rho = 1.0;
	r.xL.resize(n + 1); r.xR.resize(n + 1);
	for (long k = 0; k <= n; k++) {
		double t = (double)k / n, o = 1.0 - t, g = 1.0 / std::sqrt(o * o + t * t + 2.0 * rho * o * t);
		long p = std::min(a + k, r.frames - 1);
		r.xL[k] = (int16_t)std::lround(std::max(-32768.0, std::min(32767.0, g * (o * r.L[p] + t * r.L[b + k]))));
		r.xR[k] = (int16_t)std::lround(std::max(-32768.0, std::min(32767.0, g * (o * r.R[p] + t * r.R[b + k]))));
	}
	r.xfade = n;
}

static void loadRegionAudio(SfzRegion& r, const std::string& dir) {
	std::string p = system::join(dir, r.sample);
	unsigned int ch = 0, sr = 0; uint64_t frames = 0;
	WavLoop loop;
	int16_t* data = r.embed ? playDecodeMemory(*r.embed, ch, sr, frames, loop) : playDecodeFile(p, ch, sr, frames, loop);
	if (!data) return;
	r.embed.reset();                  // decoded now; the last region to use it frees the encoded copy
	r.srcRate = (float)sr; r.frames = (long)frames;
	r.L.resize(frames); r.R.resize(frames);
	for (uint64_t i = 0; i < frames; i++) {
		r.L[i] = data[i * ch];
		r.R[i] = (ch > 1) ? data[i * ch + 1] : data[i * ch];
	}
	std::free(data);
	if (r.endFrames > 0 && r.endFrames < r.frames) r.frames = r.endFrames;
	// loop points the instrument does not state are the file's own, and a file that
	// has a loop is looped unless the instrument says otherwise
	if (r.loopAsFile && loop.end > 0) r.loopMode = SfzRegion::LOOP_CONTINUOUS;
	if (r.loopStart < 0 && loop.end > 0) r.loopStart = loop.start;
	if (r.loopEnd <= 0 && loop.end > 0) r.loopEnd = loop.end;
	if (r.loopEnd <= 0 || r.loopEnd > r.frames) r.loopEnd = r.frames;
	if (r.loopStart < 0 || r.loopStart >= r.loopEnd) r.loopStart = 0;
	if (r.loopMode != SfzRegion::LOOP_NONE) playMakeLoopFade(r);
	if (r.offsetFrames >= r.frames) r.offsetFrames = 0;
	// Publish the audio before the flag: the engine thread reads `loaded` first
	// and only then touches L/R, so this pairs with the acquire in process().
	std::atomic_thread_fence(std::memory_order_release);
	r.loaded = true;
}

// ─── Module ──────────────────────────────────────────────────────────────────
struct Play;

// The INSTR knob used to span a fixed 0..15 whatever was loaded, so with three
// instruments thirteen of its sixteen positions did nothing and the tooltip read
// "Instrument: 7" — a number that named nothing. `maxValue` now follows the list
// (see Play::syncInstrParam) and the tooltip says which instrument that is.
// CTRL A and CTRL B are whichever of the instrument's controls they are set to, so
// their names, values and where a double-click puts them all come from it.
struct PlayCtlQuantity : ParamQuantity {
	int k = 0;
	const PlayCtl* ctl();
	std::string getLabel() override;
	float getDefaultValue() override;
	std::string getDisplayValueString() override;
	void setDisplayValueString(std::string s) override;
};
struct PlayInstrQuantity : ParamQuantity {
	std::string getDisplayValueString() override;
	void setDisplayValueString(std::string s) override;
};
struct PlayDisplay : OpaqueWidget {
	Play* module = nullptr;
	std::shared_ptr<Font> font;
	bool dragging = false;
	Vec dragPos;

	// The second tab used to be an 88-key map of the loaded instrument. It was a
	// picture of something the grid already shows in colour, on a surface you
	// could not play as well as the grid — while the thing you actually come to
	// this module to do, put an instrument in it, was buried in the right-click
	// menu. It is a list and a LOAD button now.
	int   listScroll = 0;         // first visible row
	int   hoverRow = -1;          // row under the cursor, or -1
	bool  hoverLoad = false;
	bool  loadReq = false;        // set by the button, acted on in step()
	int   removeReq = -1;

	void drawLayer(const DrawArgs& args, int layer) override;
	void drawTabs(NVGcontext* vg, int view);
	void drawList(NVGcontext* vg);
	void drawGrid(NVGcontext* vg, const uint8_t* mapped, const uint8_t* root, const uint8_t* playing,
	              int layout, int gRoot, int gScale, int gBase);

	// Geometry (px, widget-local) — shared by draw + hit-test
	void tabRects(Rect out[2]) const {
		float tw = (box.size.x - 12.f - 4.f) * 0.5f;
		out[0] = Rect(Vec(6.f, 4.f), Vec(tw, 15.f));
		out[1] = Rect(Vec(6.f + tw + 4.f, 4.f), Vec(tw, 15.f));
	}
	// The pads fill the space there is, taller than they are wide.
	void gridGeom(float& x0, float& y0, float& padW, float& padH) const {
		x0 = 5.f; y0 = 34.f;
		padW = (box.size.x - 2.f * x0) / GRID_COLS;
		padH = std::min(padW * 1.6f, (box.size.y - 4.f - ctlH() - y0) / GRID_ROWS);
	}
	// The instrument's own controls, at the foot of both views and above the knobs
	// that turn them: CTRL A, CTRL B, and the articulation when neither is it. A
	// line is clicked to choose what it is.
	static constexpr float CTL_LINE = 13.f;
	int   ctlLines(int* which = nullptr) const;       // 0, 1: the knobs; 2: the articulation
	float ctlH() const { int n = ctlLines(); return n ? n * CTL_LINE + 3.f : 0.f; }
	Rect  ctlRect(int i) const { return Rect(Vec(6.f, box.size.y - 3.f - ctlH() + 1.f + i * CTL_LINE), Vec(box.size.x - 12.f, CTL_LINE - 2.f)); }
	void  drawControls(NVGcontext* vg);
	// LOAD sits at the foot, out of the list's way: it is a thing you reach for
	// once and then stop looking at, so it does not need the height a row does.
	Rect loadRect() const { return Rect(Vec(6.f, box.size.y - 20.f - ctlH()), Vec(box.size.x - 12.f, 14.f)); }
	static constexpr float ROW_H = 17.f, LIST_TOP = 34.f;
	int   rowsVisible() const { return std::max(1, (int)((box.size.y - 22.f - ctlH() - LIST_TOP) / ROW_H)); }
	int   hitTab(Vec p) const { Rect r[2]; tabRects(r); for (int i = 0; i < 2; i++) if (r[i].contains(p)) return i; return -1; }
	int   hitPad(Vec p) const;    // grid pad under cursor → MIDI note or -1
	int   rowAt(Vec p) const;     // instrument row under cursor, or -1
	// The remove cross only appears on the row the cursor is over: a delete
	// target sitting permanently on every row is a delete waiting to be misclicked.
	// Drawn as a square the same 2 px in from the top, bottom and right of the
	// row's bar (which is ROW_H - 2 high and ends 3 px from the screen's edge).
	// The click area is the whole right-hand end of the row, so it is larger.
	Rect  removeRect(int visRow) const {
		const float s = ROW_H - 2.f - 4.f;
		return Rect(Vec(box.size.x - 3.f - 2.f - s, LIST_TOP + visRow * ROW_H + 2.f), Vec(s, s));
	}
	Rect  removeHit(int visRow) const {
		return Rect(Vec(box.size.x - 20.f, LIST_TOP + visRow * ROW_H), Vec(17.f, ROW_H));
	}

	void step() override;
	void onButton(const ButtonEvent& e) override;
	void onHover(const HoverEvent& e) override;
	void onLeave(const LeaveEvent& e) override;
	void onHoverScroll(const HoverScrollEvent& e) override;
	void onDragStart(const DragStartEvent& e) override { OpaqueWidget::onDragStart(e); }
	void onDragMove(const DragMoveEvent& e) override;
	void onDragEnd(const DragEndEvent& e) override;
};

struct Play : Module {
	enum ParamId { INSTR_PARAM, LEVEL_PARAM, CTLA_PARAM, CTLB_PARAM, PARAMS_LEN };
	enum InputId { VOCT_INPUT, GATE_INPUT, VEL_INPUT, INSTR_CV_INPUT, LEVEL_CV_INPUT, CTLA_INPUT, CTLB_INPUT, INPUTS_LEN };
	enum OutputId { L_OUTPUT, R_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	struct Voice {
		bool active = false, held = false;
		int chan = -1, instr = -1, reg = -1, note = 60;
		double pos = 0, ratio = 1; float amp = 1.f, env = 0.f;
		float lvl = 1.f;                                     // this voice's channel's LEVEL, refreshed every sample
		float panL = 1.f, panR = 1.f;                        // the region's pan, resolved at note-on
		uint32_t id = 0;                                     // the note it belongs to: its regions share one
		int   envStage = 0;                                 // 0 attack, 1 decay, 2 sustain, 3 release
		float cA = 1.f, cD = 1.f, cR = 1.f, susL = 1.f;     // one-pole coefficients resolved at note-on
		// The instrument's own envelope: a straight attack, then a decay and a
		// release that fall by the same ratio every sample (cA the step, cD and cR
		// the ratios). Stage 4 is being cut off, by ratio cC.
		bool  ratio8 = false; long wait = 0, holdN = 0; float cC = 0.f;
		float bend = 1.f;                                    // V/OCT under the held note
		// What the instrument's controls are doing to it, and where that is going
		bool  modded = false;
		float nval[PLAY_NOTE_N] = {};
		float mG = 1.f, mGT = 1.f, mB = 1.f, mBT = 1.f, pLT = 1.f, pRT = 1.f;
		float seenA = 0.f, seenB = 0.f; uint32_t seenGen = 0;
		bool  inFade = false;                                // in a loop's crossfade, so it will loop
	};
	Voice voices[PLAY_POOL];
	uint32_t noteId = 0;
	std::vector<Instrument> instruments;
	int curInstrument = 0;
	// Which channel the SCREEN follows, now that INSTR is polyphonic: the
	// instrument list's selection, the grid's key map and the audition all
	// belong to one channel's instrument, and this says whose (menu).
	int dispChan = 0;
	// L and R carry one channel per GATE/V/OCT channel instead of the mix (issue #22).
	// outN is how many the voice mixer fills this sample, 0 when the outs are the mix.
	bool polyOut = false;
	int outN = 0;
	float chL[PLAY_MAX_VOICES] = {}, chR[PLAY_MAX_VOICES] = {};
	uint32_t rng = 0x9E3779B9u;              // random layers and takes (audio thread)
	int lastTake[65] = {};                   // per sequence length: the take the last random draw gave
	bool oneShot = false;                   // true = play samples through, ignoring gate-off (drums)
	// Amp-envelope mode: Off = fast anti-click AR (legacy); SFZ = the instrument's own ampeg
	// (falls back to Off's shape if the region defines none); Default = one fixed smooth ADSR.
	enum EnvMode { ENV_OFF, ENV_SFZ, ENV_DEFAULT };
	int envMode = ENV_SFZ;
	// Times as the formats mean them: a release of 1 s is over in 1 s. Play read
	// them as time constants until 2.27.2, about eight times too long, and a patch
	// from before keeps that until its envelope is chosen again in the menu.
	bool envExact = true;
	// V/OCT moves a note while its gate is high: glides, vibrato, pitches between
	// the keys. Off, it is rounded to a semitone and read once, as before 2.27.2.
	bool followPitch = true;
	// An SFZ file that does not state amp_veltrack follows velocity on a square law,
	// the format's default. Before 2.28.1 it followed velocity linearly, and a patch
	// from before keeps that until the menu item is changed.
	bool velSpec = true;
	float chanBend[PLAY_MAX_VOICES], chanSemis[PLAY_MAX_VOICES] = {};
	int chanNote[PLAY_MAX_VOICES] = {};
	bool suspended = false;                 // true while the instrument list is being restructured
	bool gateWas[PLAY_MAX_VOICES] = {};

	// Sample decoding runs on its own thread — a full piano library is gigabytes,
	// and doing that inline would freeze Rack's UI for the duration. Regions are
	// silent until their `loaded` flag flips, so the instrument fades in as it
	// decodes. Every structural change to `instruments` joins the loader first,
	// which is what keeps the captured Instrument& valid.
	std::thread loader;
	std::atomic<bool> loaderRun{false}, loaderCancel{false};
	std::atomic<int>  loadDone{0}, loadTotal{0};

	~Play() { joinLoader(); storeCancel = true; if (storer.joinable()) storer.join(); }

	void joinLoader() {
		if (loader.joinable()) { loaderCancel = true; loader.join(); }
		loaderCancel = false; loaderRun = false;
	}

	// A keyswitched library can hold ten instruments' worth of samples. Only what can
	// sound is read: the articulation chosen, and the groups the controls have on.
	// What CTRL A and CTRL B (and their CVs) can reach counts, so they never meet a
	// sample that is not there. Choosing something else reads it then, and what has
	// been read stays.
	std::atomic<bool> wantDirty{false};          // also set from the audio thread, by a keyswitch
	void wantRegions(Instrument& in) {
		PlayCtlSrc src; src.in = &in;
		for (SfzRegion& r : in.regions) {
			r.want = r.muteOnly || in.allSilent || playReaches(in, r, src, in.assign[0], in.assign[1]);
			r.live = false;
			for (const PlayMod& m : r.mods)
				if (m.ctl >= 0 && (m.ctl == in.assign[0] || m.ctl == in.assign[1])
				    && (m.kind == PlayMod::GAIN || m.kind == PlayMod::GSET || m.kind == PlayMod::DB)) r.live = true;
		}
	}
	void loadService() {                          // every frame, from the display
		if (!wantDirty.exchange(false)) return;
		joinLoader();
		startLoader();
	}

	// Loads EVERY region that is wanted and not loaded yet, across all instruments. It used
	// to take a single instrument index, and since every structural change joins
	// (which cancels) the loader first, loading a second instrument abandoned the
	// first one's remaining regions for good — they stayed silent forever. Worse
	// on patch load, where instruments are added in a loop, so all but the last
	// were cancelled part-way. Scanning for unloaded regions makes a cancel a
	// pause rather than an abort.
	void startLoader() {
		int tot = 0;
		wantDirty = false;
		for (auto& in : instruments) {
			wantRegions(in);
			for (auto& r : in.regions) if (r.want && !r.loaded && !r.failed) tot++;
		}
		if (tot == 0) return;
		loadDone = 0;
		loadTotal = tot;
		loaderRun = true;
		loader = std::thread([this]() {
			int failed = 0;
			for (auto& in : instruments) {
				for (auto& r : in.regions) {
					if (loaderCancel) { loaderRun = false; return; }
					if (r.loaded || !r.want || r.failed) continue;
					loadRegionAudio(r, in.dir);
					if (!r.loaded) r.failed = true;
					if (!r.loaded && ++failed <= 8)
						WARN("Play: could not load sample \"%s\"", system::join(in.dir, r.sample).c_str());
					loadDone++;
				}
			}
			if (failed) WARN("Play: %d samples failed to load", failed);
			loaderRun = false;
		});
	}

	// Keyboard surface view (tab-switched on the display) + Push grid config
	// 0 = instrument list, 1 = pad grid. A NEW module opens on the list, because
	// a new Play has nothing in it and the list is where you put something; the
	// choice is persisted, so anyone who moves to the grid stays there.
	int kbView = 0;
	int gridLayout = 0;    // 0 = chromatic 4ths, 1 = in-key
	int gridRoot = 0;      // 0..11 (C..B) — key root / highlight
	int gridScale = 1;     // sfs::SCALES index (default Major)
	int gridBase = 36;     // MIDI note of the bottom-left pad (C2)
	// Mouse audition: widget writes uiNote (-1 = none), audio thread edge-detects
	int uiNote = -1, uiNotePrev = -1;

	// display mirrors
	char dispName[48] = {0}, dispInfo[48] = {0}, dispErr[64] = {0};
	uint8_t dispMapped[128] = {0}, dispRoot[128] = {0}, dispPlaying[128] = {0};
	int dispCount = 0, statusDiv = 0, ctlDiv = 0;

	Play() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		// Configured wide and narrowed later, never the other way round:
		// Module::paramsFromJson() restores through ParamQuantity, which CLAMPS to
		// the range in force at that moment — and it runs BEFORE dataFromJson(),
		// where the instruments are actually loaded. Starting narrow would clip a
		// saved knob position down to 1 on every patch load.
		configParam<PlayInstrQuantity>(INSTR_PARAM, 0.f, 15.f, 0.f, "Instrument");
		getParamQuantity(INSTR_PARAM)->snapEnabled = true;
		configParam(LEVEL_PARAM, 0.f, 2.f, 1.f, "Level");
		configInput(VOCT_INPUT, "V/oct (poly)");
		configInput(GATE_INPUT, "Gate (poly)");
		configInput(VEL_INPUT, "Velocity (poly)");
		configInput(INSTR_CV_INPUT, "Instrument select CV (poly: one per voice)");
		configInput(LEVEL_CV_INPUT, "Level CV (VCA; poly: one per voice)");
		for (int k = 0; k < 2; k++) {
			configParam<PlayCtlQuantity>(CTLA_PARAM + k, 0.f, 1.f, 0.f, k ? "Control B" : "Control A");
			static_cast<PlayCtlQuantity*>(getParamQuantity(CTLA_PARAM + k))->k = k;
			configInput(CTLA_INPUT + k, k ? "Control B CV (poly: one per voice)" : "Control A CV (poly: one per voice)");
		}
		configOutput(L_OUTPUT, "Left");
		configOutput(R_OUTPUT, "Right");
		rng = random::u32() | 1u;
		for (float& b : chanBend) b = 1.f;
		refreshDisplay();
	}

	// INSTR and LEVEL are POLYPHONIC: each voice takes its instrument and its
	// level from ITS OWN CHANNEL of the two CVs, so a poly INSTR cable plays a
	// different instrument per note and a poly LEVEL cable is sixteen VCAs.
	// getPolyVoltage() hands channel 0 to every voice when the cable is mono,
	// so a mono patch is exactly what it was.
	int instrumentFor(int chan) {
		float sel = params[INSTR_PARAM].getValue();
		if (inputs[INSTR_CV_INPUT].isConnected()) sel += inputs[INSTR_CV_INPUT].getPolyVoltage(std::max(chan, 0)) / 10.f * 15.f;
		return clamp((int)std::round(sel), 0, std::max(0, (int)instruments.size() - 1));
	}
	float levelFor(int chan) {
		float lvl = params[LEVEL_PARAM].getValue();
		if (inputs[LEVEL_CV_INPUT].isConnected())
			lvl *= std::max(0.f, inputs[LEVEL_CV_INPUT].getPolyVoltage(std::max(chan, 0)) * 0.1f);
		return lvl;
	}

	// The knobs belong to the instrument on screen, as Kit's do to the drum: showing
	// another one puts its own settings on them.
	int ctlShown = -1, knobCtl[2] = {-1, -1};
	void syncControls() {
		if (curInstrument < 0 || curInstrument >= (int)instruments.size()) { ctlShown = -1; return; }
		Instrument& in = instruments[curInstrument];
		for (int k = 0; k < 2; k++) {
			if (in.assign[k] < 0) continue;
			PlayCtl& c = in.ctls[in.assign[k]];
			if (ctlShown != curInstrument || knobCtl[k] != in.assign[k]) params[CTLA_PARAM + k].setValue(c.val);
			else { float v = params[CTLA_PARAM + k].getValue(); if (v != c.val) { c.val = v; in.ctlGen++; } }
			knobCtl[k] = in.assign[k];
		}
		ctlShown = curInstrument;
	}
	// Any control, from the menu or a keyswitch.
	void setCtl(int instr, int c, float v) {
		if (instr < 0 || instr >= (int)instruments.size()) return;
		Instrument& in = instruments[instr];
		if (c < 0 || c >= (int)in.ctls.size()) return;
		v = clamp(v, 0.f, 1.f);
		if (in.ctls[c].val == v) return;
		in.ctls[c].val = v; in.ctlGen++;
		bool onPanel = false;
		for (int k = 0; k < 2; k++) if (in.assign[k] == c) { onPanel = true; if (instr == ctlShown) params[CTLA_PARAM + k].setValue(v); }
		if (!onPanel) wantDirty = true;
	}
	void assignCtl(int instr, int k, int c) {
		if (instr < 0 || instr >= (int)instruments.size()) return;
		Instrument& in = instruments[instr];
		if (c >= 0 && in.assign[1 - k] == c) in.assign[1 - k] = in.assign[k];       // it changes places
		in.assign[k] = c;
		in.ctlGen++;                              // syncControls() puts its value on the knob
		wantDirty = true;
	}
	void resetCtls(int instr) {
		if (instr < 0 || instr >= (int)instruments.size()) return;
		for (int c = 0; c < (int)instruments[instr].ctls.size(); c++) setCtl(instr, c, instruments[instr].ctls[c].def);
	}
	// 10 V is a control's whole travel.
	PlayCtlSrc ctlSrc(int instr, int chan) {
		PlayCtlSrc s; s.in = &instruments[instr];
		int ch = std::max(0, chan == GRID_UI_CHAN ? dispChan : chan);
		for (int k = 0; k < 2; k++) if (inputs[CTLA_INPUT + k].isConnected()) s.cv[k] = inputs[CTLA_INPUT + k].getPolyVoltage(ch) * 0.1f;
		if (s.in->allSilent) {
			s.neutral = (s.cv[0] == 0.f && s.cv[1] == 0.f);
			for (const PlayCtl& c : s.in->ctls) s.neutral = s.neutral && c.val == c.def;
		}
		return s;
	}

	struct Layer { int reg; float gain, rank; };
	uint32_t noteCount = 0;                  // for what alternates from note to note

	// A region that starts cuts off the sounding ones that name its group.
	void cutOff(const SfzRegion& by, uint32_t except) {
		if (by.group == 0 && by.tags == 0) return;
		float sr = (float)APP->engine->getSampleRate();
		for (Voice& v : voices) {
			if (!v.active || v.id == except || v.instr != curInstrument || v.envStage == 4) continue;
			const SfzRegion& r = instruments[v.instr].regions[v.reg];
			if (!((r.offBy != 0 && r.offBy == by.group) || (r.offTags & by.tags))) continue;
			if (r.offTime < 0.f) v.envStage = std::max(v.envStage, 3);             // by its own release
			else { v.envStage = 4; v.cC = std::exp(-8.f / (std::max(r.offTime, 0.001f) * sr)); }
		}
	}

	// The regions one note plays, loudest first when there are too many. Every
	// region on the key and velocity sounds together, unless it belongs to a
	// round-robin or a random set, and then only when its turn has come.
	int pickLayers(std::vector<SfzRegion>& regs, int note, int vel, const PlayCtlSrc& src, Layer* out) {
		// What the controls say: whether a region is on, and how loud. One they have
		// down plays all the same when a knob on the panel can bring it up.
		auto level = [&](const SfzRegion& r) {
			if (r.mods.empty()) return 1.f;
			PlayMix m;
			playMix(r, src, m);
			if (!m.on || (m.gain < 1e-5f && !r.live)) return -1.f;
			return m.gain;
		};
		auto velDist = [&](const SfzRegion& r) { return vel < r.lovel ? r.lovel - vel : vel > r.hivel ? vel - r.hivel : 0; };
		// A library whose velocity layers do not reach 127 is common — Phase8's
		// MidVel patches stop at 98, and Play's own default velocity is 100, so
		// the instrument loaded, mapped the whole keyboard, and made no sound at
		// all. Nothing on screen could have told you why. Fall back to the
		// nearest layer on that key rather than to silence: a note the user asked
		// for, played slightly outside its recorded dynamic, beats nothing.
		int near = 1 << 30;
		for (const SfzRegion& r : regs)
			if (r.loaded && note >= r.lokey && note <= r.hikey && level(r) >= 0.f) near = std::min(near, velDist(r));
		if (near == 1 << 30) return 0;

		auto rnd = [&]() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float)(rng >> 8) * (1.f / 16777216.f); };
		float u = -1.f;                                        // one draw per note: every mic of a take agrees
		int drawn[65]; bool isDrawn[65] = {};
		int n = 0, missBest = 1 << 30, first = -1;
		auto add = [&](int i, float g, float ctl) {
			if (g <= 0.f) return;
			int at = n;
			float rank = g * ctl;
			if (n < PLAY_LAYERS) n++;
			else {
				at = 0; for (int k = 1; k < n; k++) if (out[k].rank < out[at].rank) at = k;
				if (out[at].rank >= rank) return;
			}
			out[at].reg = i; out[at].gain = g; out[at].rank = rank;
		};
		// the second pass only runs when the take whose turn it is does not exist
		// (its sample is missing, or still loading): the next one along plays
		for (int pass = 0; pass < 2; pass++) {
			bool due = false;
			for (int i = 0; i < (int)regs.size(); i++) {
				SfzRegion& r = regs[i];
				if (!r.loaded || note < r.lokey || note > r.hikey || velDist(r) != near) continue;
				std::atomic_thread_fence(std::memory_order_acquire);   // pairs with loadRegionAudio()'s release
				float ctl = level(r);
				if (ctl < 0.f) continue;
				if (r.loRand > 0.f || r.hiRand < 1.f) {
					if (u < 0.f) u = rnd();
					if (u < r.loRand || u >= r.hiRand) continue;
				}
				int wait = 0;
				if (r.seqLength > 1) {
					int turn;
					if (r.seqRandom) {
						int L = std::min(r.seqLength, 64);
						if (!isDrawn[L]) {
							int t = std::min((int)(rnd() * L), L - 1);
							if (r.seqRandom == 1 && L > 2 && t + 1 == lastTake[L]) t = (t + 1 + std::min((int)(rnd() * (L - 1)), L - 2)) % L;
							isDrawn[L] = true; drawn[L] = t; lastTake[L] = t + 1;
						}
						turn = drawn[L];
					}
					else turn = (int)((pass == 0 ? r.seqCount++ : r.seqCount - 1) % (uint32_t)r.seqLength);
					wait = (r.seqPos - 1 - turn) % r.seqLength; if (wait < 0) wait += r.seqLength;
				}
				if (pass == 0) { missBest = std::min(missBest, wait); if (wait) continue; }
				else if (wait != missBest) continue;
				due = true;
				if (r.muteOnly) { cutOff(r, 0); continue; }
				if (first < 0) first = i;
				add(i, playXfade(r, note, clamp(vel, r.lovel, r.hivel)), ctl);
			}
			if (due || missBest == 1 << 30) break;
		}
		// outside the recorded velocities, where every layer has faded to nothing
		if (n == 0 && near > 0 && first >= 0) add(first, 1.f, 1.f);
		return n;
	}

	void noteOn(int chan, int note, int vel) {
		if (curInstrument < 0 || curInstrument >= (int)instruments.size()) return;
		Instrument& in = instruments[curInstrument];
		auto& regs = in.regions;
		// a key that switches the articulation does that first, and sounds whatever
		// else is on it
		for (size_t k = 0; k < in.swKeys.size(); k++)
			if (note >= in.swKeys[k].first && note <= in.swKeys[k].second) setCtl(curInstrument, in.swCtl, in.ctls[in.swCtl].ofOption((int)k));
		PlayCtlSrc src = ctlSrc(curInstrument, chan);
		float nv[PLAY_NOTE_N] = { vel / 127.f, note / 127.f, 0.f, 0.f, (noteCount++ & 1) ? 1.f : 0.f };
		if (in.noteRand) {
			rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
			nv[PLAY_NOTE_RAND] = (float)(rng >> 8) * (1.f / 16777216.f);
			nv[PLAY_NOTE_BIRAND] = 2.f * nv[PLAY_NOTE_RAND] - 1.f;
		}
		src.note = nv;
		Layer layer[PLAY_LAYERS];
		int need = pickLayers(regs, note, vel, src, layer);
		if (need == 0) return;
		for (int k = 0; k < need; k++) cutOff(regs[layer[k].reg], 0);      // before any of this note sounds
		// Room for all of it. A whole note gives way, never one layer of it: the
		// oldest that has been let go, or the oldest of all.
		int room = 0;
		for (Voice& v : voices) if (!v.active) room++;
		while (room < need) {
			int old = -1;
			for (int i = 0; i < PLAY_POOL; i++) {
				const Voice& v = voices[i];
				if (!v.active) continue;
				if (old < 0 || (v.held != voices[old].held ? !v.held : (int32_t)(v.id - voices[old].id) < 0)) old = i;
			}
			uint32_t id = voices[old].id;
			for (Voice& v : voices) if (v.active && v.id == id) { v.active = false; room++; }
		}
		noteId++;
		float sr = (float)APP->engine->getSampleRate();
		for (int k = 0, slot = 0; k < need; k++) {
			while (voices[slot].active) slot++;
			SfzRegion* r = &regs[layer[k].reg];
			Voice& v = voices[slot];
			v.active = true; v.held = true; v.chan = chan; v.instr = curInstrument; v.reg = layer[k].reg; v.note = note;
			v.id = noteId;
			PlayMix mix;
			if (!r->mods.empty()) playMix(*r, src, mix);
			v.pos = (double)r->offsetFrames;
			v.amp = playVelGain(vel, *r, mix.velTrack > -9.f ? mix.velTrack
			                           : (velSpec && r->velSpec) ? 1.f : r->velTrack) * layer[k].gain;
			v.bend = 1.f; v.inFade = false;
			v.envStage = 0;                                                   // attack from wherever env is (smooth on steal)
			// a voice whose sample simply ran out is left with its envelope open,
			// which would skip an instrument's own slow attack
			if (envMode == ENV_SFZ && (envExact ? (r->hasEnv() || mix.hasEg) : r->egAttack > 0.005f)) v.env = 0.f;
			double semis = (note - r->keycenter) * (double)r->keyTrack + r->tuneCents / 100.0;
			v.ratio = std::pow(2.0, semis / 12.0) * (r->srcRate / APP->engine->getSampleRate());
			// Equal-power, as everywhere else in the plugin. A region pan of 0
			// leaves both gains at 1/√2·√2 = 1, so an unpanned instrument is
			// bit-identical to what it was before panning existed.
			setPan(v, r->pan + mix.pan);
			v.panL = v.pLT; v.panR = v.pRT;
			v.modded = !r->mods.empty();
			for (int q = 0; q < PLAY_NOTE_N; q++) v.nval[q] = nv[q];
			v.mG = v.mGT = mix.gain;
			v.mB = v.mBT = (mix.cents == 0.f) ? 1.f : std::exp2(mix.cents / 1200.f);
			v.seenA = src.cv[0]; v.seenB = src.cv[1]; v.seenGen = in.ctlGen;
			resolveEnv(v, *r, sr, mix);
		}
	}

	void setPan(Voice& v, float pan) {
		float th = (clamp(pan, -1.f, 1.f) + 1.f) * 0.7853981634f;             // (pan+1)·π/4
		v.pLT = std::cos(th); v.pRT = std::sin(th);
	}
	// The controls have moved under a sounding note: its level, pan and pitch follow.
	// What is on, and the envelope, were settled when it started.
	void followControls(Voice& v) {
		const Instrument& in = instruments[v.instr];
		PlayCtlSrc src = ctlSrc(v.instr, v.chan);
		if (src.cv[0] == v.seenA && src.cv[1] == v.seenB && in.ctlGen == v.seenGen) return;
		v.seenA = src.cv[0]; v.seenB = src.cv[1]; v.seenGen = in.ctlGen;
		src.note = v.nval;
		PlayMix mix;
		const SfzRegion& r = in.regions[v.reg];
		playMix(r, src, mix);
		v.mGT = mix.gain;
		v.mBT = (mix.cents == 0.f) ? 1.f : std::exp2(mix.cents / 1200.f);
		setPan(v, r.pan + mix.pan);
	}

	// Resolve a voice's ADSR (one-pole coefficients) from the current envelope mode + region.
	void resolveEnv(Voice& v, const SfzRegion& r, float sr, const PlayMix& mix) {
		float A, D, S, R;
		bool sfzHasEnv = r.hasEnv() || (envExact && mix.hasEg);
		v.ratio8 = (envMode == ENV_SFZ && envExact && sfzHasEnv);
		v.wait = v.holdN = 0;
		if (v.ratio8) {
			// a fall of exp(-8), about 70 dB, in the stated time, as ARIA does it;
			// 30 ms of release where the instrument does not say, also ARIA's
			auto fall = [&](float t) { return std::exp(-8.f / (std::max(t, 0.005f) * sr)); };
			float eg[6] = { r.egDelay, r.egAttack, r.egHold, r.egDecay, r.egSustain, r.egRelease < 0.f ? 0.03f : r.egRelease };
			if (mix.hasEg) for (int k = 0; k < 6; k++) eg[k] = std::max(0.f, (mix.egSet[k] >= 0.f ? mix.egSet[k] : eg[k]) + mix.eg[k]);
			v.cA = (eg[1] <= 0.f && r.offsetFrames == 0) ? 1.f : 1.f / std::max(1.f, std::max(eg[1], 0.001f) * sr);
			v.cD = fall(eg[3]); v.cR = fall(eg[5]);
			v.susL = clamp(eg[4], 0.f, 1.f);
			v.wait = (long)(eg[0] * sr); v.holdN = (long)(eg[2] * sr);
			return;
		}
		switch (envMode) {
			default:
			case ENV_OFF:     A = 0.002f; D = 0.f; S = 1.f; R = 0.030f; break;
			case ENV_SFZ:     if (sfzHasEnv) { A = r.egAttack; D = r.egDecay; S = r.egSustain; R = r.egRelease; }
			                  else           { A = 0.002f; D = 0.f; S = 1.f; R = 0.030f; }   // no ampeg → Off shape
			                  break;
			case ENV_DEFAULT: A = 0.005f; D = 0.f; S = 1.f; R = 0.200f; break;
		}
		A = std::max(A, 0.001f); R = std::max(R, 0.002f);   // anti-click floors so A/R=0 doesn't click
		auto coef = [&](float t) { return 1.f - std::exp(-1.f / (std::max(t, 1e-5f) * sr)); };
		v.cA = coef(A); v.cD = (D > 1e-5f) ? coef(D) : 1.f; v.cR = coef(R); v.susL = clamp(S, 0.f, 1.f);
	}

	void process(const ProcessArgs& args) override {
		// what the screen and the knob's tooltip call "the" instrument is
		// the displayed channel's; the UI audition plays that one
		curInstrument = instrumentFor(dispChan);

		if (suspended || instruments.empty()) {
			outputs[L_OUTPUT].setChannels(1); outputs[R_OUTPUT].setChannels(1);
			outputs[L_OUTPUT].setVoltage(0.f); outputs[R_OUTPUT].setVoltage(0.f);
			ctlShown = -1;
			return;
		}
		syncControls();

		int nch = std::max(1, std::max(inputs[VOCT_INPUT].getChannels(), inputs[GATE_INPUT].getChannels()));
		for (int c = 0; c < nch; c++) {
			bool g = inputs[GATE_INPUT].getVoltage(c) >= 1.f;
			if (g && !gateWas[c]) {
				// getPolyVoltage → a mono V/oct or velocity cable applies to every voice
				int note = clamp((int)std::round(inputs[VOCT_INPUT].getPolyVoltage(c) * 12.f + 60.f), 0, 127);
				int vel  = inputs[VEL_INPUT].isConnected()
					? clamp((int)std::round(inputs[VEL_INPUT].getPolyVoltage(c) * 12.7f), 1, 127) : 100;
				// noteOn() reads curInstrument, so it is pointed at this
				// channel's instrument for the call (the harness extracts
				// noteOn verbatim, which is why the signature stays)
				int shown = curInstrument;
				curInstrument = instrumentFor(c);
				chanNote[c] = note; chanSemis[c] = 0.f; chanBend[c] = 1.f;
				noteOn(c, note, vel);
				curInstrument = shown;
			} else if (!g && gateWas[c]) {
				for (auto& v : voices) if (v.active && v.chan == c) v.held = false;
			}
			gateWas[c] = g;
			if (followPitch && g) {
				float off = clamp(inputs[VOCT_INPUT].getPolyVoltage(c) * 12.f + 60.f - chanNote[c], -120.f, 120.f);
				if (off != chanSemis[c]) { chanSemis[c] = off; chanBend[c] = SFS_EXP2(off / 12.f); }
			}
		}

		// Mouse audition from the on-screen keyboard / grid (reserved channel)
		if (uiNote != uiNotePrev) {
			for (auto& v : voices) if (v.active && v.chan == GRID_UI_CHAN) v.held = false;
			if (uiNote >= 0) noteOn(GRID_UI_CHAN, uiNote, 100);
			uiNotePrev = uiNote;
		}

		for (auto& v : voices)
			if (v.active) {
				v.lvl = (v.chan == GRID_UI_CHAN) ? levelFor(dispChan) : levelFor(v.chan);
				if (followPitch && v.held && v.chan != GRID_UI_CHAN && chanBend[v.chan] != v.bend) {
					float track = instruments[v.instr].regions[v.reg].keyTrack;
					v.bend = (track == 1.f) ? chanBend[v.chan] : (track == 0.f) ? 1.f : SFS_EXP2(chanSemis[v.chan] * track / 12.f);
				}
			}
		if (++ctlDiv >= 16) {
			ctlDiv = 0;
			for (auto& v : voices) if (v.active && v.modded) followControls(v);
		}
		const float ctlK = std::min(1.f, 200.f * args.sampleTime);        // 5 ms
		outN = polyOut ? nch : 0;
		for (int c = 0; c < outN; c++) chL[c] = chR[c] = 0.f;
		float outL = 0.f, outR = 0.f;
		for (auto& v : voices) {
			if (!v.active) continue;
			Instrument& in = instruments[v.instr];
			if (v.reg < 0 || v.reg >= (int)in.regions.size()) { v.active = false; continue; }
			SfzRegion& r = in.regions[v.reg];
			long i0 = (long)v.pos;
			// A continuous loop keeps wrapping through the release, so the note
			// fades out inside the loop. A SUSTAIN loop only wraps while the note
			// is held: at note-off it runs on past loop_end into the recorded
			// tail, under the release envelope. That is what loop_mode=loop_sustain
			// and DecentSampler's loopMode="sustain" mean, and Play used to treat
			// both kinds the same -- so every sustain-looped library lost its tail.
			// The break happens AT loop_end, not at note-off: the voice finishes
			// the pass it is in, exactly as the spec reads -- and goes round once
			// more if it is already in the loop's crossfade, which leads to the
			// loop's start and nowhere else.
			bool loops = r.loopEnd > r.loopStart && (r.loopMode == SfzRegion::LOOP_CONTINUOUS
			                                      || (r.loopMode == SfzRegion::LOOP_SUSTAIN && (v.held || v.inFade)));
			if (i0 < 0 || (i0 >= r.frames - 1 && !loops)) { v.active = false; continue; }
			float f = (float)(v.pos - i0);
			const float S16 = 1.f / 32768.f;
			const int16_t *dl = r.L.data() + i0, *dr = r.R.data() + i0;
			const int16_t *el = dl + 1, *er = dr + 1;
			if (loops && i0 >= r.loopEnd - std::max(r.xfade, 1L)) {
				if (r.xfade > 0) {
					long k = std::max(0L, std::min(i0 - (r.loopEnd - r.xfade), r.xfade - 1));
					dl = r.xL.data() + k; dr = r.xR.data() + k; el = dl + 1; er = dr + 1;
					v.inFade = true;
				}
				else { el = r.L.data() + r.loopStart; er = r.R.data() + r.loopStart; }      // the loop's last frame leads to its first
			}
			float sl = (*dl * (1.f - f) + *el * f) * S16;
			float sr = (*dr * (1.f - f) + *er * f) * S16;
			// Per-voice ADSR (coefficients resolved at note-on). Gate-off starts the
			// release; one-shot mode ignores gate-off and plays the sample through.
			if (!v.held && !oneShot && !r.oneShot && v.envStage < 3) v.envStage = 3;
			if (v.envStage == 4) v.env *= v.cC;
			else if (v.ratio8) switch (v.envStage) {
				case 0:
					if (v.wait > 0) { v.wait--; continue; }                    // the sample waits too
					v.env += v.cA; if (v.env >= 1.f) { v.env = 1.f; v.envStage = 1; }
					break;
				case 1:
					if (v.holdN > 0) { v.holdN--; break; }
					v.env *= v.cD; if (v.env <= v.susL) { v.env = v.susL; v.envStage = 2; }
					if (v.env < 2e-4f) { v.active = false; }
					break;
				case 2: v.env = v.susL; break;
				case 3: v.env *= v.cR; break;
			}
			else switch (v.envStage) {
				case 0: v.env += (1.f - v.env) * v.cA;    if (v.env >= 0.999f) { v.env = 1.f; v.envStage = 1; } break;
				case 1: v.env += (v.susL - v.env) * v.cD; if (std::fabs(v.env - v.susL) < 0.001f) { v.env = v.susL; v.envStage = 2; } break;
				case 2: v.env = v.susL; break;
				case 3: v.env += (0.f - v.env) * v.cR; break;
			}
			if (!v.active) continue;
			if (v.envStage >= 3 && v.env < (v.ratio8 || v.envStage == 4 ? 2e-4f : 0.0008f)) { v.active = false; continue; }
			if (v.modded) {
				v.mG += (v.mGT - v.mG) * ctlK; v.mB += (v.mBT - v.mB) * ctlK;
				v.panL += (v.pLT - v.panL) * ctlK; v.panR += (v.pRT - v.panR) * ctlK;
			}
			float ggain = v.amp * v.env * r.volGain * v.lvl * v.mG;
			outL += sl * ggain * v.panL * 1.4142135624f;
			outR += sr * ggain * v.panR * 1.4142135624f;
			if (outN > 0) {
				// a note from the screen sounds on the channel the screen shows
				int c = (v.chan == GRID_UI_CHAN) ? dispChan : v.chan;
				if (c < 0 || c >= outN) c = 0;
				chL[c] += sl * ggain * v.panL * 1.4142135624f;
				chR[c] += sr * ggain * v.panR * 1.4142135624f;
			}
			v.pos += v.ratio * v.bend * v.mB;
			if (loops && v.pos >= r.loopEnd) {
				double len = (double)(r.loopEnd - r.loopStart);
				v.pos -= len;
				if (v.pos >= r.loopEnd) v.pos = r.loopStart + std::fmod(v.pos - r.loopStart, len);      // faster than the loop is long
				v.inFade = false;
			}
		}
		// -- output -- (LEVEL and its CV are already in each voice's v.lvl)
		if (outN > 0) {
			outputs[L_OUTPUT].setChannels(outN);
			outputs[R_OUTPUT].setChannels(outN);
			for (int c = 0; c < outN; c++) {
				outputs[L_OUTPUT].setVoltage(clamp(chL[c] * 5.f, -10.f, 10.f), c);
				outputs[R_OUTPUT].setVoltage(clamp(chR[c] * 5.f, -10.f, 10.f), c);
			}
		}
		else {
			outputs[L_OUTPUT].setChannels(1);
			outputs[R_OUTPUT].setChannels(1);
			outputs[L_OUTPUT].setVoltage(clamp(outL * 5.f, -10.f, 10.f));
			outputs[R_OUTPUT].setVoltage(clamp(outR * 5.f, -10.f, 10.f));
		}

		if (++statusDiv >= 256) { statusDiv = 0; refreshDisplay(); }
	}

	void refreshDisplay() {
		std::memset(dispMapped, 0, sizeof(dispMapped));
		std::memset(dispRoot, 0, sizeof(dispRoot));
		std::memset(dispPlaying, 0, sizeof(dispPlaying));
		if (curInstrument >= 0 && curInstrument < (int)instruments.size()) {
			Instrument& in = instruments[curInstrument];
			for (auto& r : in.regions) {
				if (!r.want) continue;
				for (int k = r.lokey; k <= r.hikey && k < 128; k++) if (k >= 0) dispMapped[k] = 1;
				if (r.keycenter >= 0 && r.keycenter < 128) dispRoot[r.keycenter] = 1;
			}
			snprintf(dispName, sizeof(dispName), "%d/%d %s", curInstrument + 1, (int)instruments.size(), in.name.c_str());
			int loaded = 0, tot = 0;
			for (auto& r : in.regions) if (r.want) { tot++; if (r.loaded) loaded++; }
			if (loaderRun.load())          snprintf(dispInfo, sizeof(dispInfo), "loading %d/%d…", loadDone.load(), loadTotal.load());
			else if (storeRun.load())      snprintf(dispInfo, sizeof(dispInfo), "storing %d/%d…", storeDone.load(), storeTotal.load());
			else if (loaded == 0 && tot)   snprintf(dispInfo, sizeof(dispInfo), "no samples found");
			else if (loaded < tot)         snprintf(dispInfo, sizeof(dispInfo), "%d/%d samples missing", tot - loaded, tot);
			else                           snprintf(dispInfo, sizeof(dispInfo), "%d regions", tot);
		} else { snprintf(dispName, sizeof(dispName), "no instrument"); snprintf(dispInfo, sizeof(dispInfo), "load .sfz"); }
		// Notes are counted, however many regions each one sounds; only those
		// playing the instrument on screen are marked on its keys, since a note
		// on another instrument has no key of this one to sit on.
		int cnt = 0;
		for (int i = 0; i < PLAY_POOL; i++) if (voices[i].active) {
			Voice& v = voices[i];
			bool first = true;
			for (int k = 0; k < i && first; k++) first = !(voices[k].active && voices[k].id == v.id);
			if (first) cnt++;
			if (v.instr == curInstrument && v.note >= 0 && v.note < 128) dispPlaying[v.note] = 1;
		}
		dispCount = cnt;
	}

	// A load can fail for half a dozen reasons and every one of them used to end
	// in a log line the user never sees — the module simply carried on showing
	// the instrument it already had. `dispErr` is what the display reads back;
	// it is written here, on the UI thread, and nowhere else.
	void setLoadError(const std::string& e) { snprintf(dispErr, sizeof(dispErr), "%s", e.c_str()); }

	// Fit the INSTR knob's travel to the instruments that exist. Floored at 1
	// rather than 0 because ParamQuantity documents maxValue as "must be greater
	// than minValue", and a zero-width range would leave the knob widget dividing
	// by it. A shrink also pulls the current value in, so a patch that comes back
	// with fewer instruments than it saved does not leave the knob past its stop.
	void syncInstrParam() {
		ParamQuantity* pq = getParamQuantity(INSTR_PARAM);
		if (!pq) return;
		pq->maxValue = (float)clamp((int)instruments.size() - 1, 1, 15);
		if (pq->getValue() > pq->maxValue) pq->setImmediateValue(pq->maxValue);
	}

	// What one thing the user picked holds: a .sfz or .dspreset is itself, a bundle
	// or a .dslibrary is every preset inside it.
	static std::vector<std::string> presetsOf(const std::string& path, bool& bundle, std::string& err) {
		std::string ext = string::lowercase(system::getExtension(path));
		// A .dsbundle is a folder holding a .dspreset + samples — find the presets
		// inside and load them; sample paths resolve relative to the bundle.
		std::string root = path;                  // where samples resolve from
		bundle = false;
		if (ext == ".dslibrary") {
			root = unpackDslibrary(path, err);
			if (root.empty()) return {};
		}
		bundle = (ext == ".dsbundle") || (ext == ".dslibrary") || system::isDirectory(root);
		if (!bundle) return {path};
		std::vector<std::string> presets = findDspresetsIn(root);
		if (presets.empty()) { WARN("Play: no .dspreset inside \"%s\"", path.c_str()); err = "no .dspreset inside"; }
		return presets;
	}
	static bool parsePreset(const std::string& file, Instrument& in, const std::map<std::string, std::string>* stored = nullptr) {
		return (string::lowercase(system::getExtension(file)) == ".dspreset") ? parseDecentSampler(file, in) : parseSfz(file, in, stored);
	}
	// One instrument per preset, named by the preset — a bundle's patches are what
	// the INSTR knob is for, and naming them all after the bundle would make six
	// identical menu entries.
	static std::string presetName(const std::string& path, const std::string& file, bool bundle, size_t count) {
		return (bundle && count == 1) ? system::getStem(path) : system::getStem(file);
	}

	// The size of the files an instrument plays. `seen` runs over a whole load,
	// since the presets of a bundle share samples.
	static uint64_t fileBytes(const std::string& def, const Instrument& in, std::set<std::string>& seen) {
		uint64_t n = system::getFileSize(def);
		for (auto& q : in.includes) if (seen.insert(q.second).second) n += system::getFileSize(q.second);
		for (const SfzRegion& r : in.regions) {
			if (r.embed || r.muteOnly) continue;
			std::string f = system::join(in.dir, r.sample);
			if (seen.insert(f).second && system::isFile(f)) n += system::getFileSize(f);
		}
		return n;
	}

	// Both of these only append instruments: the caller has joined the loader and
	// suspended the engine, and starts the loader again afterwards.
	int addFromPath(const std::string& path, std::string& err) {
		bool bundle = false;
		std::vector<std::string> presets = presetsOf(path, bundle, err);
		int added = 0;
		std::set<std::string> seen;
		nextGrp++;
		for (const std::string& presetPath : presets) {
			Instrument in;
			if (!parsePreset(presetPath, in)) { WARN("Play: failed to parse \"%s\"", presetPath.c_str()); continue; }
			in.srcPath = path;                    // persist what the user picked (bundle or file)
			in.srcHead = (added == 0);
			in.grp = nextGrp;
			in.name = presetName(path, presetPath, bundle, presets.size());
			in.bytes = fileBytes(presetPath, in, seen);
			instruments.push_back(std::move(in));
			added++;
		}
		if (!added && err.empty()) err = "could not read " + system::getFilename(path);
		return added;
	}
	// A copy the patch carries. Its file names come out of a patch that may have
	// been sent by anybody, so none of them may lead out of the folder.
	int addFromStore(const std::string& store, const std::string& path) {
		std::string dir = storageDir();
		if (dir.empty() || !plainName(store)) return 0;
		dir = system::join(dir, store);
		std::string mf = system::join(dir, "instrument.json");
		if (!system::isFile(mf)) return 0;
		json_error_t je;
		std::vector<uint8_t> txt;
		try { txt = system::readFile(mf); } catch (Exception& e) { return 0; }
		json_t* root = json_loadb((const char*)txt.data(), txt.size(), 0, &je);
		if (!root) { WARN("Play: cannot read \"%s\": %s", mf.c_str(), je.text); return 0; }
		int added = 0;
		std::set<std::string> seen;
		nextGrp++;
		size_t i; json_t* pj;
		json_array_foreach(json_object_get(root, "presets"), i, pj) {
			const char* file = json_string_value(json_object_get(pj, "file"));
			const char* name = json_string_value(json_object_get(pj, "name"));
			json_t* samples = json_object_get(pj, "samples");
			if (!file || !plainName(file)) continue;
			Instrument in;
			std::map<std::string, std::string> inc;
			const char* key; json_t* val;
			json_object_foreach(json_object_get(pj, "includes"), key, val) {
				const char* f = json_string_value(val);
				if (f && plainName(f)) inc[key] = f;
			}
			if (!parsePreset(system::join(dir, file), in, &inc)) { WARN("Play: failed to parse the stored \"%s\"", file); continue; }
			for (SfzRegion& r : in.regions) {
				if (r.embed || r.muteOnly) continue;
				const char* f = json_string_value(json_object_get(samples, r.sample.c_str()));
				if (f && plainName(f)) r.sample = f;
			}
			in.name = name ? name : system::getStem(path);
			in.srcPath = path;
			in.srcHead = (added == 0);
			in.grp = nextGrp;
			in.store = store;
			in.bytes = fileBytes(system::join(dir, file), in, seen);
			instruments.push_back(std::move(in));
			added++;
		}
		json_decref(root);
		return added;
	}

	void loadInstrument(const std::string& path) {
		joinLoader();                         // no structural change while the loader holds a reference
		suspended = true; ctlShown = -1;
		for (auto& v : voices) v.active = false;
		std::string err;
		addFromPath(path, err);
		setLoadError(err);
		suspended = false;                        // regions are still unloaded, so still silent
		startLoader();                            // a failed load must not strand the others
		syncInstrParam();
		refreshDisplay();
	}
	void removeInstrument(int idx) {
		if (idx < 0 || idx >= (int)instruments.size()) return;
		joinLoader();
		suspended = true; ctlShown = -1;
		for (auto& v : voices) v.active = false;
		// Only the head of a load group carries its path into the patch, so
		// removing the head of a multi-preset bundle would drop the rest of it on
		// the next reload. Hand the flag to the next one from the same load.
		if (instruments[idx].srcHead && idx + 1 < (int)instruments.size()
		    && instruments[idx + 1].grp == instruments[idx].grp)
			instruments[idx + 1].srcHead = true;
		instruments.erase(instruments.begin() + idx);
		suspended = false;
		startLoader();                        // anything still unloaded carries on
		syncInstrParam();
		refreshDisplay();
	}

	// ── keeping the instruments in the patch ──
	// Rack archives a module's storage folder with the patch, so an instrument is
	// kept by copying it there: its definition file as it is, the samples the
	// definition plays (as they are, so a FLAC stays a FLAC) and instrument.json
	// saying which is which. The copy is written by its own thread into a folder
	// that takes its final name only when it is complete. Everything else here
	// runs on the UI thread.
	bool storeInPatch = false;
	int nextGrp = 0;
	struct StoreJob {
		int grp = 0;
		std::string dir, name, manifest, err;                       // dir: the patch storage
		std::vector<std::pair<std::string, std::string>> files;     // from, name in the copy
		bool ok = false;
	};
	std::vector<StoreJob> storeJobs;                                // the thread's, while storeRun
	std::thread storer;
	std::atomic<bool> storeRun{false}, storeCancel{false};
	std::atomic<int>  storeDone{0}, storeTotal{0};

	static bool plainName(const std::string& n) {
		return !n.empty() && n[0] != '.' && n.find_first_of("/\\:") == std::string::npos;
	}
	std::string storageDir() { return (id >= 0 && APP->patch) ? getPatchStorageDirectory() : std::string(); }

	// What has to be copied for one load, read afresh from the original.
	bool planStore(const Instrument& head, const std::string& dir, StoreJob& job) {
		bool bundle = false;
		job.grp = head.grp;
		job.dir = dir;
		job.name = string::f("inst-%016llx", (unsigned long long)random::u64());
		std::vector<std::string> presets;
		if (system::exists(head.srcPath)) presets = presetsOf(head.srcPath, bundle, job.err);
		std::map<std::string, std::string> have;                    // a sample several regions share is copied once
		json_t* root = json_object();
		json_t* list = json_array();
		json_object_set_new(root, "version", json_integer(1));
		for (const std::string& file : presets) {
			Instrument in;
			if (!parsePreset(file, in)) continue;
			std::string def = string::f("preset-%d%s", (int)json_array_size(list) + 1, string::lowercase(system::getExtension(file)).c_str());
			job.files.push_back({file, def});
			json_t* pj = json_object();
			json_t* samples = json_object();
			json_object_set_new(pj, "file", json_string(def.c_str()));
			json_object_set_new(pj, "name", json_string(presetName(head.srcPath, file, bundle, presets.size()).c_str()));
			json_t* incs = json_object();
			for (auto& q : in.includes) {
				auto it = have.find(q.second);
				if (it == have.end()) {
					std::string name = string::f("include-%04d.sfz", (int)have.size() + 1);
					job.files.push_back({q.second, name});
					it = have.insert({q.second, name}).first;
				}
				json_object_set_new(incs, q.first.c_str(), json_string(it->second.c_str()));
			}
			json_object_set_new(pj, "includes", incs);
			for (const SfzRegion& r : in.regions) {
				if (r.embed || r.muteOnly) continue;                // already inside the definition, or no sample at all
				std::string src = system::join(in.dir, r.sample);
				auto it = have.find(src);
				if (it == have.end()) {
					std::string name;
					if (system::isFile(src)) {
						std::string ext = string::lowercase(system::getExtension(src));
						name = string::f("sample-%04d%s", (int)have.size() + 1, ext.c_str());
						job.files.push_back({src, name});
					}
					it = have.insert({src, name}).first;
				}
				if (!it->second.empty()) json_object_set_new(samples, r.sample.c_str(), json_string(it->second.c_str()));
			}
			json_object_set_new(pj, "samples", samples);
			json_array_append_new(list, pj);
		}
		bool any = json_array_size(list) > 0;
		json_object_set_new(root, "presets", list);
		char* txt = json_dumps(root, JSON_INDENT(1));
		if (txt) { job.manifest = txt; std::free(txt); }
		json_decref(root);
		return any && !job.manifest.empty();
	}
	static void runStore(StoreJob& j, std::atomic<int>& done, std::atomic<bool>& cancel) {
		std::string tmp = system::join(j.dir, "tmp-" + j.name);
		system::createDirectories(tmp);
		bool ok = system::isDirectory(tmp);
		for (auto& f : j.files) {
			if (!ok || cancel) { ok = false; break; }
			std::string dst = system::join(tmp, f.second);
			ok = system::copy(f.first, dst) && system::getFileSize(dst) == system::getFileSize(f.first);
			done++;
		}
		if (ok) {
			FILE* f = std::fopen(system::join(tmp, "instrument.json").c_str(), "wb");
			ok = f && std::fwrite(j.manifest.data(), 1, j.manifest.size(), f) == j.manifest.size();
			if (f) ok = (std::fclose(f) == 0) && ok;
		}
		if (ok) ok = system::rename(tmp, system::join(j.dir, j.name));
		if (!ok) system::removeRecursively(tmp);
		j.ok = ok;
	}
	void startStore() {
		std::string dir = storageDir();
		if (dir.empty() || storer.joinable()) return;
		storeJobs.clear();
		int total = 0;
		for (Instrument& in : instruments) {
			if (!in.srcHead || !in.store.empty() || in.storeFailed) continue;
			StoreJob job;
			if (planStore(in, dir, job)) { total += (int)job.files.size(); storeJobs.push_back(std::move(job)); }
			else {
				in.storeFailed = true;
				setLoadError("not in the patch: no " + system::getFilename(in.srcPath));
			}
		}
		if (storeJobs.empty()) return;
		createPatchStorageDirectory();
		storeDone = 0; storeTotal = total; storeCancel = false; storeRun = true;
		storer = std::thread([this]() {
			for (StoreJob& j : storeJobs) runStore(j, storeDone, storeCancel);
			storeRun = false;
		});
	}
	// Takes in what the thread finished. Waits for it when told to.
	void finishStore(bool wait) {
		if (!storer.joinable() || (storeRun && !wait)) return;
		storer.join();
		for (StoreJob& j : storeJobs)
			for (Instrument& in : instruments) {
				if (in.grp != j.grp) continue;
				if (j.ok) in.store = j.name;
				else if (!storeCancel) {
					in.storeFailed = true;
					if (in.srcHead) setLoadError("could not copy " + system::getFilename(in.srcPath) + " into the patch");
				}
			}
		storeJobs.clear();
		refreshDisplay();
	}
	void storeService() {                         // every frame, from the display
		finishStore(false);
		if (storeInPatch) startStore();
	}
	void setStoreInPatch(bool on) {
		storeInPatch = on;
		for (Instrument& in : instruments) in.storeFailed = false;
		if (!on) storeCancel = true;
	}
	bool originalExists(const Instrument& in) { return system::exists(in.srcPath); }

	uint64_t storeBytes() {
		uint64_t n = 0;
		for (const Instrument& in : instruments) n += in.bytes;
		return n;
	}

	// Reads every instrument from its original again and drops the copies, so the
	// patch stores them as they are now.
	void reloadOriginals() {
		finishStore(true);
		joinLoader();
		suspended = true; ctlShown = -1;
		for (auto& v : voices) v.active = false;
		std::vector<std::pair<std::string, std::string>> src;
		for (Instrument& in : instruments) if (in.srcHead) src.push_back({in.srcPath, in.store});
		json_t* ctls = controlsToJson();
		instruments.clear();
		std::string err;
		for (auto& q : src) {
			std::string e;
			int n = system::exists(q.first) ? addFromPath(q.first, e) : 0;
			if (!n) n = addFromStore(q.second, q.first);
			if (!n) err = e;
		}
		controlsFromJson(ctls);
		json_decref(ctls);
		setLoadError(err);
		suspended = false;
		startLoader();
		syncInstrParam();
		refreshDisplay();
	}

	// Rack calls this when the patch is saved, and before a module is duplicated,
	// but not for its autosave. So this is where the copies have to be complete,
	// and where the ones nothing refers to any more are removed.
	void onSave(const SaveEvent& e) override {
		Module::onSave(e);
		std::string dir = storageDir();
		if (dir.empty()) return;
		finishStore(true);
		if (storeInPatch) { startStore(); finishStore(true); }
		else if (!loaderRun) {
			// switched off: a copy goes, unless it is all there is
			for (Instrument& in : instruments) if (!in.store.empty() && originalExists(in)) in.store = "";
		}
		if (!system::isDirectory(dir)) return;
		std::set<std::string> keep;
		for (Instrument& in : instruments) if (!in.store.empty()) keep.insert(in.store);
		for (const std::string& f : system::getEntries(dir)) {
			std::string n = system::getFilename(f);
			if ((n.compare(0, 5, "inst-") == 0 || n.compare(0, 4, "tmp-") == 0) && !keep.count(n)) system::removeRecursively(f);
		}
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		json_t* arr = json_array();
		for (auto& in : instruments)
			if (in.srcHead) json_array_append_new(arr, json_string(in.srcPath.c_str()));
		json_object_set_new(root, "sfzPaths", arr);
		json_object_set_new(root, "storeInPatch", json_boolean(storeInPatch));
		json_t* st = json_array();                // the copy of each, "" where there is none
		bool anyStore = false;
		for (auto& in : instruments)
			if (in.srcHead) { json_array_append_new(st, json_string(in.store.c_str())); anyStore = anyStore || !in.store.empty(); }
		if (anyStore) json_object_set_new(root, "stores", st); else json_decref(st);
		json_t* cj = controlsToJson();
		if (json_array_size(cj)) json_object_set_new(root, "controls", cj); else json_decref(cj);
		json_object_set_new(root, "oneShot", json_boolean(oneShot));
		if (polyOut) json_object_set_new(root, "polyOut", json_true());
		json_object_set_new(root, "dispChan", json_integer(dispChan));
		json_object_set_new(root, "envMode", json_integer(envMode));
		json_object_set_new(root, "envExact", json_boolean(envExact));
		json_object_set_new(root, "followPitch", json_boolean(followPitch));
		json_object_set_new(root, "velSpec", json_boolean(velSpec));
		json_object_set_new(root, "kbView", json_integer(kbView));
		json_object_set_new(root, "gridLayout", json_integer(gridLayout));
		json_object_set_new(root, "gridRoot", json_integer(gridRoot));
		json_object_set_new(root, "gridScale", json_integer(gridScale));
		json_object_set_new(root, "gridBase", json_integer(gridBase));
		return root;
	}
	// The controls that are not where their instrument starts, and the two on the
	// panel, found again by the path and the preset's name.
	json_t* controlsToJson() {
		json_t* cj = json_array();
		for (const Instrument& in : instruments) {
			if (in.ctls.empty()) continue;
			json_t* o = json_object();
			json_object_set_new(o, "path", json_string(in.srcPath.c_str()));
			json_object_set_new(o, "name", json_string(in.name.c_str()));
			json_object_set_new(o, "a", json_string(in.assign[0] < 0 ? "" : in.ctls[in.assign[0]].id.c_str()));
			json_object_set_new(o, "b", json_string(in.assign[1] < 0 ? "" : in.ctls[in.assign[1]].id.c_str()));
			json_t* vals = json_object();
			for (const PlayCtl& c : in.ctls) if (c.val != c.def) json_object_set_new(vals, c.id.c_str(), json_real(c.val));
			json_object_set_new(o, "values", vals);
			json_array_append_new(cj, o);
		}
		return cj;
	}
	void controlsFromJson(json_t* arr) {
		std::vector<char> done(instruments.size(), 0);
		size_t i; json_t* o;
		json_array_foreach(arr, i, o) {
			const char* path = json_string_value(json_object_get(o, "path"));
			const char* name = json_string_value(json_object_get(o, "name"));
			if (!path || !name) continue;
			for (size_t n = 0; n < instruments.size(); n++) {
				Instrument& in = instruments[n];
				if (done[n] || in.srcPath != path || in.name != name) continue;
				done[n] = 1;
				auto find = [&](const char* id) { for (int c = 0; c < (int)in.ctls.size(); c++) if (in.ctls[c].id == id) return c; return -1; };
				const char* a = json_string_value(json_object_get(o, "a"));
				const char* b = json_string_value(json_object_get(o, "b"));
				if (a) in.assign[0] = find(a);
				if (b) in.assign[1] = find(b);
				const char* key; json_t* v;
				json_object_foreach(json_object_get(o, "values"), key, v) {
					int c = find(key);
					if (c >= 0) in.ctls[c].val = clamp((float)json_number_value(v), 0.f, 1.f);
				}
				break;
			}
		}
	}
	void dataFromJson(json_t* root) override {
		if (json_t* j = json_object_get(root, "oneShot")) oneShot = json_boolean_value(j);
		polyOut = json_boolean_value(json_object_get(root, "polyOut"));
		if (json_t* j = json_object_get(root, "dispChan")) dispChan = clamp((int)json_integer_value(j), 0, 15);
		// a patch from before these existed plays as it did
		json_t* em = json_object_get(root, "envMode");
		envMode = em ? clamp((int)json_integer_value(em), 0, 2) : (int)ENV_OFF;
		envExact = json_boolean_value(json_object_get(root, "envExact"));
		followPitch = json_boolean_value(json_object_get(root, "followPitch"));
		velSpec = json_boolean_value(json_object_get(root, "velSpec"));
		if (json_t* j = json_object_get(root, "kbView")) kbView = clamp((int)json_integer_value(j), 0, 1);
		if (json_t* j = json_object_get(root, "gridLayout")) gridLayout = clamp((int)json_integer_value(j), 0, 2);
		if (json_t* j = json_object_get(root, "gridRoot")) gridRoot = clamp((int)json_integer_value(j), 0, 11);
		if (json_t* j = json_object_get(root, "gridScale")) gridScale = clamp((int)json_integer_value(j), 0, sfs::NUM_SCALES - 1);
		if (json_t* j = json_object_get(root, "gridBase")) gridBase = clamp((int)json_integer_value(j), 0, 115);
		json_t* arr = json_object_get(root, "sfzPaths");
		storeInPatch = json_boolean_value(json_object_get(root, "storeInPatch"));
		if (!arr) return;
		finishStore(true);
		joinLoader();
		suspended = true; ctlShown = -1;
		for (auto& v : voices) v.active = false;
		instruments.clear();
		json_t* st = json_object_get(root, "stores");
		std::string err;
		// hold the loader off until every instrument is in place, then load them
		// all in one pass — starting per instrument cancels the previous one
		for (size_t i = 0; i < json_array_size(arr); i++) {
			const char* path = json_string_value(json_array_get(arr, i));
			const char* store = json_string_value(json_array_get(st, i));
			if (!path) continue;
			// the copy in the patch first, so the patch plays the same everywhere
			if (store && store[0] && addFromStore(store, path) > 0) continue;
			std::string e;
			if (!addFromPath(path, e)) err = e;
		}
		controlsFromJson(json_object_get(root, "controls"));
		setLoadError(err);
		suspended = false;
		startLoader();
		syncInstrParam();
		refreshDisplay();
	}
};

// The knob reads back as the instrument it selects, not as an index into a list
// the user cannot see. Reports the KNOB's own choice rather than what is sounding:
// with INSTR CV patched those differ, and a knob's tooltip should describe the
// knob. Clamped, because a shrunk list can leave the stored value past the end
// for as long as it takes syncInstrParam() to pull it in.
std::string PlayInstrQuantity::getDisplayValueString() {
	Play* m = dynamic_cast<Play*>(module);
	if (!m || m->instruments.empty()) return "none loaded";
	int n = (int)m->instruments.size();
	int i = clamp((int)std::round(getValue()), 0, n - 1);
	return string::f("%d/%d %s", i + 1, n, m->instruments[i].name.c_str());
}

// Right-clicking a knob in Rack opens a text field over that same string, so the
// number it accepts has to be the number it prints: 1-based, not the 0-based
// index the base class would parse back out of "3/6 Kalimba".
void PlayInstrQuantity::setDisplayValueString(std::string s) {
	int v = atoi(s.c_str());
	if (v >= 1) setImmediateValue((float)(v - 1));
}

const PlayCtl* PlayCtlQuantity::ctl() {
	Play* m = dynamic_cast<Play*>(module);
	if (!m || m->curInstrument < 0 || m->curInstrument >= (int)m->instruments.size()) return nullptr;
	Instrument& in = m->instruments[m->curInstrument];
	return in.assign[k] < 0 ? nullptr : &in.ctls[in.assign[k]];
}
// How a control reads: the choice of a menu, the preset's own numbers, or percent.
static std::string playCtlText(const PlayCtl& c, float v) {
	if (!c.opts.empty()) return c.opts[c.option(v)];
	if (c.percent) return string::f("%.0f%%", v * 100.f);
	return string::f("%.3g", c.lo + (c.hi - c.lo) * v);
}
std::string PlayCtlQuantity::getLabel() {
	const PlayCtl* c = ctl();
	std::string n = k ? "Control B" : "Control A";
	return c ? n + ": " + c->name : n;
}
float PlayCtlQuantity::getDefaultValue() { const PlayCtl* c = ctl(); return c ? c->def : 0.f; }
std::string PlayCtlQuantity::getDisplayValueString() {
	const PlayCtl* c = ctl();
	return c ? playCtlText(*c, getValue()) : "not used by this instrument";
}
void PlayCtlQuantity::setDisplayValueString(std::string s) {
	const PlayCtl* c = ctl();
	if (!c) return;
	if (!c->opts.empty()) {
		for (int i = 0; i < (int)c->opts.size(); i++) if (string::lowercase(c->opts[i]) == string::lowercase(s)) { setImmediateValue(c->ofOption(i)); return; }
		return;
	}
	char* end = nullptr;
	float v = std::strtof(s.c_str(), &end);
	if (end == s.c_str()) return;
	setImmediateValue(c->percent ? v / 100.f : (v - c->lo) / (c->hi - c->lo));
}

// ─── Display ─────────────────────────────────────────────────────────────────
// Tabs, left→right: INSTRUMENTS (view 0) then GRID (view 1). The list leads
// because it is the first thing you need — there is nothing to play until
// something is loaded — and it is where a new module opens.
static const int PLAY_TAB_VIEW[2] = { 0, 1 };
static const char* PLAY_TAB_LABEL[2] = { "INSTRUMENTS", "GRID" };
void PlayDisplay::drawTabs(NVGcontext* vg, int view) {
	Rect r[2]; tabRects(r);
	for (int i = 0; i < 2; i++) {
		bool active = (view == PLAY_TAB_VIEW[i]);
		nvgBeginPath(vg); nvgRoundedRect(vg, r[i].pos.x, r[i].pos.y, r[i].size.x, r[i].size.y, 2.f);
		nvgFillColor(vg, active ? nvgRGB(0x0d, 0x59, 0x86) : sfs::screenTone(nvgRGB(0x2a, 0x2a, 0x3e))); nvgFill(vg);
		if (font) {
			nvgFontFaceId(vg, font->handle); nvgFontSize(vg, 9.f);
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			nvgFillColor(vg, active ? nvgRGB(0xe6, 0xe6, 0xf0) : nvgRGB(0x6a, 0x6a, 0x88));
			nvgText(vg, r[i].pos.x + r[i].size.x * 0.5f, r[i].pos.y + r[i].size.y * 0.5f + 0.5f, PLAY_TAB_LABEL[i], NULL);
		}
	}
}

void PlayDisplay::drawGrid(NVGcontext* vg, const uint8_t* mapped, const uint8_t* root, const uint8_t* playing,
                           int layout, int gRoot, int gScale, int gBase) {
	float x0, y0, padW, padH; gridGeom(x0, y0, padW, padH);
	const float gap = 1.4f, pw = padW - gap, ph = padH - gap;
	for (int rr = 0; rr < GRID_ROWS; rr++) {           // rr = display row (0 = top)
		int row = GRID_ROWS - 1 - rr;                  // musical row (0 = bottom)
		for (int col = 0; col < GRID_COLS; col++) {
			int n = gridNoteAt(layout, gRoot, gScale, gBase, row, col);
			float px = x0 + col * padW + gap * 0.5f, py = y0 + rr * padH + gap * 0.5f;
			bool inScale = (n >= 0) && gridNoteInScale(n, gRoot, gScale);
			bool isKeyRoot = (n >= 0) && (((n - gRoot) % 12 + 12) % 12 == 0);
			NVGcolor c;
			if (n < 0)              c = sfs::screenTone(nvgRGB(0x14, 0x14, 0x22));
			else if (playing[n])    c = nvgRGB(0x00, 0xc8, 0xff);
			else if (root[n])       c = nvgRGB(0x00, 0x97, 0xde);
			else if (mapped[n])     c = nvgRGB(0x25, 0x4c, 0x66);
			else if (layout == 2)   c = sfs::screenTone(nvgRGB(0x40, 0x40, 0x54));
			else                    c = inScale ? sfs::screenTone(nvgRGB(0x3a, 0x3a, 0x4a)) : sfs::screenTone(nvgRGB(0x20, 0x20, 0x2c));
			// chromatic grid: darken accidental (black-key) columns across every tier
			// so they read as a piano-roll overlay even inside the lit/mapped region
			if (layout == 2 && n >= 0 && !playing[n] && gridIsAccidental(n))
				c = nvgRGBf(c.r * 0.55f, c.g * 0.55f, c.b * 0.55f);
			nvgBeginPath(vg); nvgRoundedRect(vg, px, py, pw, ph, 1.5f);
			nvgFillColor(vg, c); nvgFill(vg);
			if (isKeyRoot) {   // key-root pads: bright ring + label
				nvgBeginPath(vg); nvgRoundedRect(vg, px + 0.5f, py + 0.5f, pw - 1.f, ph - 1.f, 1.5f);
				nvgStrokeColor(vg, nvgRGBA(0xff, 0xd0, 0x60, 0xcc)); nvgStrokeWidth(vg, 1.2f); nvgStroke(vg);
				if (font) {
					nvgFontFaceId(vg, font->handle); nvgFontSize(vg, 6.5f);
					nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
					nvgFillColor(vg, nvgRGBA(0xff, 0xff, 0xff, 0xdd));
					nvgText(vg, px + pw * 0.5f, py + ph * 0.5f, string::f("%s%d", PLAY_NOTES[((n % 12) + 12) % 12], n / 12 - 1).c_str(), NULL);
				}
			}
		}
	}
}

void PlayDisplay::drawLayer(const DrawArgs& args, int layer) {
	if (layer != 1) { OpaqueWidget::drawLayer(args, layer); return; }
	if (!font) font = APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
	NVGcontext* vg = args.vg; const float w = box.size.x, h = box.size.y;
	nvgBeginPath(vg); nvgRoundedRect(vg, 0, 0, w, h, 3.f);
	nvgFillColor(vg, sfs::SCREEN_BG); nvgFill(vg);

	const char* name = "Piano"; const char* info = "12 regions"; const char* err = "";
	uint8_t mapped[128] = {0}, root[128] = {0}, playing[128] = {0}; int cnt = 0;
	int view = 1, layout = 0, gRoot = 0, gScale = 1, gBase = 36;
	if (module) { name = module->dispName; info = module->dispInfo; err = module->dispErr;
		std::memcpy(mapped, module->dispMapped, 128); std::memcpy(root, module->dispRoot, 128);
		std::memcpy(playing, module->dispPlaying, 128); cnt = module->dispCount;
		view = module->kbView; layout = module->gridLayout; gRoot = module->gridRoot;
		gScale = module->gridScale; gBase = module->gridBase; }
	else { for (int n = 48; n <= 72; n++) mapped[n] = 1; for (int n = 48; n <= 72; n += 3) root[n] = 1; layout = 2; }

	drawTabs(vg, view);
	if (font) {
		nvgFontFaceId(vg, font->handle);
		nvgFontSize(vg, 10.f);

		// The right-hand slot carries the load progress while there IS load
		// progress and the voice count otherwise. `info` used to draw only on the
		// piano tab, so on the grid — the default view — a library still decoding
		// looked exactly like one that had finished and gone silent.
		bool loading = module && (module->loaderRun.load() || module->storeRun.load());
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, loading ? nvgRGB(0xec, 0x65, 0x2e) : nvgRGB(0x00, 0xc8, 0xff));
		std::string stat = loading ? info : string::f("%d voices", cnt);
		nvgText(vg, w - 6, 30, stat.c_str(), NULL);
		float end = w - 6 - nvgTextBounds(vg, 0, 0, stat.c_str(), NULL, NULL) - 6.f;
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, nvgRGB(0xc8, 0xc8, 0xe0));
		nvgSave(vg); nvgIntersectScissor(vg, 6, 20, end - 6.f, 14);
		nvgText(vg, 6, 30, name, NULL);
		nvgRestore(vg);
	}

	if (view == 1) drawGrid(vg, mapped, root, playing, layout, gRoot, gScale, gBase);
	else           drawList(vg);
	drawControls(vg);

	// The load error goes over whichever view is showing, in the plugin's orange
	// — a message that only appeared on one of two tabs would still be a module
	// that failed without saying so. Directly under the header: the foot belongs
	// to the LOAD button now, and covering that is covering the thing you need to
	// reach after a failed load.
	if (font && err && err[0]) {
		nvgBeginPath(vg); nvgRoundedRect(vg, 3, 33, w - 6, 15, 2.f);
		nvgFillColor(vg, nvgRGBA(0x2a, 0x14, 0x0c, 0xf0)); nvgFill(vg);
		nvgFontFaceId(vg, font->handle); nvgFontSize(vg, 9.f);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
		nvgFillColor(vg, nvgRGB(0xec, 0x65, 0x2e));
		nvgText(vg, 8, 44, err, NULL);
	}
}

// One row per loaded instrument, and a LOAD button you cannot miss. Reads
// `module->instruments` directly rather than through the dispXxx snapshot:
// those exist because refreshDisplay() runs on the AUDIO thread, whereas this
// and every load run on the GUI thread, so they cannot race each other. The
// loader thread only fills regions that already exist — it never resizes the
// vectors, and every structural change joins it first.
void PlayDisplay::drawList(NVGcontext* vg) {
	const float w = box.size.x;
	const Rect lb = loadRect();
	const int n = module ? (int)module->instruments.size() : 0;
	const float top = LIST_TOP;
	const int vis = rowsVisible();

	auto drawLoad = [&]() {
		nvgBeginPath(vg); nvgRoundedRect(vg, lb.pos.x, lb.pos.y, lb.size.x, lb.size.y, 3.f);
		nvgFillColor(vg, hoverLoad ? nvgRGB(0x12, 0x74, 0xad) : nvgRGB(0x0d, 0x59, 0x86)); nvgFill(vg);
		nvgStrokeColor(vg, nvgRGB(0x00, 0x97, 0xde)); nvgStrokeWidth(vg, 1.f); nvgStroke(vg);
		if (!font) return;
		nvgFontFaceId(vg, font->handle); nvgFontSize(vg, 9.f);
		nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, nvgRGB(0xe6, 0xe6, 0xf0));
		nvgText(vg, lb.pos.x + lb.size.x * 0.5f, lb.pos.y + lb.size.y * 0.5f + 0.5f, "+  LOAD INSTRUMENT", NULL);
	};

	if (n == 0) {
		if (font) {
			// Centred in the list area rather than pinned under the header — an
			// empty pane with its message in the top corner reads as broken.
			float mid = (top + lb.pos.y) * 0.5f;
			nvgFontFaceId(vg, font->handle); nvgFontSize(vg, 9.f);
			nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			nvgFillColor(vg, nvgRGB(0x6a, 0x6a, 0x88));
			nvgText(vg, w * 0.5f, mid - 8.f, "no instruments loaded", NULL);
			nvgFontSize(vg, 8.f);
			nvgFillColor(vg, sfs::SCREEN_PMID);
			nvgText(vg, w * 0.5f, mid + 8.f, ".sfz  .dspreset  .dsbundle  .dslibrary", NULL);
		}
		drawLoad();
		return;
	}

	int first = clamp(listScroll, 0, std::max(0, n - vis));
	for (int v = 0; v < vis && first + v < n; v++) {
		int i = first + v;
		const Instrument& in = module->instruments[i];
		float y = top + v * ROW_H;
		bool sel = (i == module->curInstrument);
		bool hov = (i == hoverRow);
		if (sel || hov) {
			nvgBeginPath(vg); nvgRoundedRect(vg, 3, y, w - 6, ROW_H - 2.f, 2.f);
			nvgFillColor(vg, sel ? nvgRGB(0x0d, 0x59, 0x86) : sfs::screenTone(nvgRGB(0x2a, 0x2a, 0x3e))); nvgFill(vg);
		}
		if (!font) continue;
		nvgFontFaceId(vg, font->handle);
		float mid = y + (ROW_H - 2.f) * 0.5f + 0.5f;

		nvgFontSize(vg, 8.f);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, sel ? nvgRGB(0xa0, 0xd8, 0xf4) : sfs::screenTone(nvgRGB(0x5a, 0x5a, 0x78)));
		nvgText(vg, 8, mid, string::f("%d", i + 1).c_str(), NULL);

		// How far along this instrument is, per instrument — the header only ever
		// spoke for the selected one, so a library still decoding in the
		// background looked identical to one that had failed.
		int tot = 0, loaded = 0;
		for (const auto& r : in.regions) if (r.want) { tot++; if (r.loaded) loaded++; }
		std::string status = (loaded == tot) ? string::f("%d", tot)
		                   : string::f("%d/%d", loaded, tot);
		nvgFontSize(vg, 8.f);
		nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
		// Every colour on a row has to clear the row's OWN background: the dim
		// grey that reads as secondary against #1a1a2e disappears into the
		// selected row's blue, so the selected row gets its own pair.
		nvgFillColor(vg, (loaded != tot) ? nvgRGB(0xec, 0x65, 0x2e)
		                 : sel           ? nvgRGB(0xa0, 0xd8, 0xf4)
		                                 : sfs::screenTone(nvgRGB(0x5a, 0x5a, 0x78)));
		const float right = w - (hov ? 21.f : 10.f);
		nvgText(vg, right, mid, status.c_str(), NULL);
		const float nameEnd = right - nvgTextBounds(vg, 0, 0, status.c_str(), NULL, NULL) - 5.f;

		// Name, clipped to its column rather than measured and truncated — the
		// column is the truth about how much room there is.
		nvgSave(vg);
		nvgIntersectScissor(vg, 20, y, nameEnd - 20.f, ROW_H);
		nvgFontSize(vg, 9.5f);
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		nvgFillColor(vg, sel ? nvgRGB(0xe6, 0xe6, 0xf0) : nvgRGB(0xa8, 0xa8, 0xc4));
		nvgText(vg, 20, mid, in.name.c_str(), NULL);
		nvgRestore(vg);

		if (hov) {
			Rect rr = removeRect(v);
			nvgBeginPath(vg); nvgRoundedRect(vg, rr.pos.x, rr.pos.y, rr.size.x, rr.size.y, 2.f);
			nvgFillColor(vg, nvgRGB(0x3a, 0x22, 0x22)); nvgFill(vg);
			float cx = rr.pos.x + rr.size.x * 0.5f, cy = rr.pos.y + rr.size.y * 0.5f, a = 2.6f;
			nvgBeginPath(vg);
			nvgMoveTo(vg, cx - a, cy - a); nvgLineTo(vg, cx + a, cy + a);
			nvgMoveTo(vg, cx + a, cy - a); nvgLineTo(vg, cx - a, cy + a);
			nvgStrokeColor(vg, nvgRGB(0xec, 0x65, 0x2e)); nvgStrokeWidth(vg, 1.3f);
			nvgLineCap(vg, NVG_ROUND); nvgStroke(vg);
		}
	}

	// Scroll marker — only when there is something off the ends.
	if (n > vis) {
		float trackH = vis * ROW_H;
		float kh = std::max(10.f, trackH * vis / n);
		float ky = top + (trackH - kh) * (float)first / (float)(n - vis);
		nvgBeginPath(vg); nvgRoundedRect(vg, w - 4.5f, ky, 2.f, kh, 1.f);
		nvgFillColor(vg, sfs::SCREEN_PMID); nvgFill(vg);
	}
	drawLoad();
}

int PlayDisplay::ctlLines(int* which) const {
	if (!module) { if (which) { which[0] = 0; which[1] = 1; } return 2; }      // the browser's picture
	int n = 0;
	if (module->curInstrument < 0 || module->curInstrument >= (int)module->instruments.size()) return 0;
	const Instrument& in = module->instruments[module->curInstrument];
	for (int k = 0; k < 2; k++) if (in.assign[k] >= 0 || !in.ctls.empty()) { if (which) which[n] = k; n++; }
	if (in.swCtl >= 0 && in.assign[0] != in.swCtl && in.assign[1] != in.swCtl) { if (which) which[n] = 2; n++; }
	return n;
}
void PlayDisplay::drawControls(NVGcontext* vg) {
	int which[3], n = ctlLines(which);
	for (int i = 0; i < n; i++) {
		Rect q = ctlRect(i);
		std::string name, val, tag = which[i] == 0 ? "A" : which[i] == 1 ? "B" : "";
		float v = -1.f;
		if (!module) { name = i ? "Release" : "Mod wheel"; v = i ? 0.3f : 0.64f; val = i ? "30%" : "64%"; }
		else {
			const Instrument& in = module->instruments[module->curInstrument];
			int c = which[i] == 2 ? in.swCtl : in.assign[which[i] == 1 ? 1 : 0];
			if (c >= 0) {
				v = module->ctlSrc(module->curInstrument, GRID_UI_CHAN).get(c);
				val = playCtlText(in.ctls[c], v); name = in.ctls[c].name;
				if (which[i] == 2) { name = ""; v = -1.f; }                    // its own name says what it is
			}
			else name = "not assigned";
		}
		nvgBeginPath(vg); nvgRoundedRect(vg, q.pos.x, q.pos.y, q.size.x, q.size.y, 2.f);
		nvgFillColor(vg, sfs::screenTone(nvgRGB(0x2a, 0x2a, 0x3e))); nvgFill(vg);
		if (v > 0.f) {
			nvgSave(vg);
			nvgIntersectScissor(vg, q.pos.x, q.pos.y, q.size.x * v, q.size.y);
			nvgBeginPath(vg); nvgRoundedRect(vg, q.pos.x, q.pos.y, q.size.x, q.size.y, 2.f);
			nvgFillColor(vg, nvgRGB(0x0d, 0x59, 0x86)); nvgFill(vg);
			nvgRestore(vg);
		}
		if (!font) continue;
		const float mid = q.pos.y + q.size.y * 0.5f + 0.5f, x1 = q.pos.x + q.size.x - 4.f;
		nvgFontFaceId(vg, font->handle); nvgFontSize(vg, 9.f);
		float x = q.pos.x + 4.f;
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		if (!tag.empty()) { nvgFillColor(vg, nvgRGB(0x00, 0xc8, 0xff)); nvgText(vg, x, mid, tag.c_str(), NULL); x += 10.f; }
		nvgFillColor(vg, nvgRGB(0xe6, 0xe6, 0xf0));
		float end = x1;
		if (name.empty()) { name = val; val = ""; }
		if (!val.empty()) {
			nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
			// a menu's choice can be as long as its name: each has half the line
			float vw = std::min(nvgTextBounds(vg, 0, 0, val.c_str(), NULL, NULL), (x1 - x) * 0.5f);
			nvgSave(vg); nvgIntersectScissor(vg, x1 - vw, q.pos.y, vw + 1.f, q.size.y);
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
			nvgText(vg, x1 - vw, mid, val.c_str(), NULL);
			nvgRestore(vg);
			end = x1 - vw - 5.f;
		}
		nvgSave(vg); nvgIntersectScissor(vg, x, q.pos.y, end - x, q.size.y);
		nvgFillColor(vg, v < 0.f && name == "not assigned" ? nvgRGB(0x8a, 0x8a, 0xa8) : nvgRGB(0xe6, 0xe6, 0xf0));
		nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		nvgText(vg, x, mid, name.c_str(), NULL);
		nvgRestore(vg);
	}
}

// The menus for them, from the module's menu, the knobs' and the screen's.
struct PlayCtlSliderQuantity : Quantity {
	Play* m; int instr, c;
	PlayCtlSliderQuantity(Play* m, int instr, int c) : m(m), instr(instr), c(c) {}
	const PlayCtl* q() { return (instr < (int)m->instruments.size() && c < (int)m->instruments[instr].ctls.size()) ? &m->instruments[instr].ctls[c] : nullptr; }
	void setValue(float v) override { m->setCtl(instr, c, v); }
	float getValue() override { return q() ? q()->val : 0.f; }
	float getDefaultValue() override { return q() ? q()->def : 0.f; }
	std::string getLabel() override { return q() ? q()->name : ""; }
	std::string getDisplayValueString() override { return q() ? playCtlText(*q(), q()->val) : ""; }
	std::string getString() override { return getLabel() + ": " + getDisplayValueString(); }
};
struct PlayCtlSlider : ui::Slider {
	PlayCtlSlider(Play* m, int instr, int c) { quantity = new PlayCtlSliderQuantity(m, instr, c); box.size.x = 220.f; }
	~PlayCtlSlider() { delete quantity; }
};
static void playOptionItems(Menu* menu, Play* m, int instr, int c) {
	if (instr >= (int)m->instruments.size() || c >= (int)m->instruments[instr].ctls.size()) return;
	const PlayCtl& q = m->instruments[instr].ctls[c];
	for (int i = 0; i < (int)q.opts.size(); i++)
		menu->addChild(createCheckMenuItem(q.opts[i], "",
			[=]() { return instr < (int)m->instruments.size() && c < (int)m->instruments[instr].ctls.size()
			            && m->instruments[instr].ctls[c].option(m->instruments[instr].ctls[c].val) == i; },
			[=]() { if (instr < (int)m->instruments.size() && c < (int)m->instruments[instr].ctls.size()) m->setCtl(instr, c, m->instruments[instr].ctls[c].ofOption(i)); }));
}
static void playAssignItems(Menu* menu, Play* m, int instr, int k) {
	if (instr < 0 || instr >= (int)m->instruments.size()) return;
	const Instrument& in = m->instruments[instr];
	if (in.ctls.empty()) { menu->addChild(createMenuLabel("This instrument has no controls")); return; }
	auto item = [&](const std::string& name, int c) {
		menu->addChild(createCheckMenuItem(name, "",
			[=]() { return instr < (int)m->instruments.size() && m->instruments[instr].assign[k] == c; },
			[=]() { m->assignCtl(instr, k, c); }));
	};
	for (int c = 0; c < (int)in.ctls.size(); c++) item(in.ctls[c].name, c);
	item("None", -1);
}
struct PlayCtlKnob : Rogan1PWhite {
	void appendContextMenu(Menu* menu) override {
		Play* m = dynamic_cast<Play*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Turns"));
		playAssignItems(menu, m, m->curInstrument, paramId == Play::CTLB_PARAM ? 1 : 0);
	}
};

int PlayDisplay::hitPad(Vec p) const {
	if (!module) return -1;
	float x0, y0, padW, padH; gridGeom(x0, y0, padW, padH);
	if (p.x < x0 || p.y < y0) return -1;
	int col = (int)((p.x - x0) / padW), rr = (int)((p.y - y0) / padH);
	if (col < 0 || col >= GRID_COLS || rr < 0 || rr >= GRID_ROWS) return -1;
	return gridNoteAt(module->gridLayout, module->gridRoot, module->gridScale, module->gridBase, GRID_ROWS - 1 - rr, col);
}

int PlayDisplay::rowAt(Vec p) const {
	if (!module || module->instruments.empty()) return -1;
	float top = LIST_TOP;
	if (p.y < top || p.x < 3 || p.x > box.size.x - 3) return -1;
	int v = (int)((p.y - top) / ROW_H);
	if (v < 0 || v >= rowsVisible()) return -1;
	int n = (int)module->instruments.size();
	int i = clamp(listScroll, 0, std::max(0, n - rowsVisible())) + v;
	return (i < n) ? i : -1;
}

// A file dialog opened from inside an event handler eats the mouse-release that
// belongs to the click that opened it, and Rack is left thinking the button is
// still down. Record already defers its folder prompt to the widget's step() for
// the same reason; this follows it.
void PlayDisplay::step() {
	OpaqueWidget::step();
	if (!module) return;
	module->loadService();
	module->storeService();
	if (removeReq >= 0) { int i = removeReq; removeReq = -1; module->removeInstrument(i); }
	// Follow the selection: INSTR is a knob and a CV as well as a list, so the
	// row that is playing has to come to the cursor rather than wait for it.
	int n = (int)module->instruments.size(), vis = rowsVisible();
	listScroll = clamp(listScroll, 0, std::max(0, n - vis));
	if (module->curInstrument < listScroll) listScroll = module->curInstrument;
	else if (module->curInstrument >= listScroll + vis) listScroll = module->curInstrument - vis + 1;
	if (loadReq) {
		loadReq = false;
		char* path = osdialog_file(OSDIALOG_OPEN, NULL, NULL,
			osdialog_filters_parse("Instrument:sfz,dspreset,dsbundle,dslibrary"));
		if (path) { module->loadInstrument(path); std::free(path); }
	}
}

void PlayDisplay::onHover(const HoverEvent& e) {
	OpaqueWidget::onHover(e);
	if (!module || module->kbView != 0) { hoverRow = -1; hoverLoad = false; return; }
	hoverLoad = loadRect().contains(e.pos);
	hoverRow  = rowAt(e.pos);
}
void PlayDisplay::onLeave(const LeaveEvent& e) {
	hoverRow = -1; hoverLoad = false;
	OpaqueWidget::onLeave(e);
}
void PlayDisplay::onHoverScroll(const HoverScrollEvent& e) {
	if (!module || module->kbView != 0) { OpaqueWidget::onHoverScroll(e); return; }
	int n = (int)module->instruments.size(), vis = rowsVisible();
	if (n <= vis) { OpaqueWidget::onHoverScroll(e); return; }
	listScroll = clamp(listScroll - (int)std::round(e.scrollDelta.y / 20.f), 0, n - vis);
	e.consume(this);
}

void PlayDisplay::onButton(const ButtonEvent& e) {
	if (!module) { OpaqueWidget::onButton(e); return; }
	if (e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_PRESS) {
		Vec p = e.pos;
		int t = hitTab(p);
		if (t >= 0) { module->kbView = PLAY_TAB_VIEW[t]; e.consume(this); return; }
		int which[3], nc = ctlLines(which);
		for (int i = 0; i < nc; i++) if (ctlRect(i).contains(p)) {
			Menu* menu = createMenu();
			int cur = module->curInstrument;
			if (which[i] == 2) { menu->addChild(createMenuLabel("Articulation")); playOptionItems(menu, module, cur, module->instruments[cur].swCtl); }
			else { menu->addChild(createMenuLabel(which[i] ? "Control B" : "Control A")); playAssignItems(menu, module, cur, which[i]); }
			e.consume(this); return;
		}
		if (module->kbView == 0) {
			if (loadRect().contains(p)) { loadReq = true; e.consume(this); return; }
			int i = rowAt(p);
			if (i >= 0) {
				int vis = rowsVisible(), n = (int)module->instruments.size();
				int v = i - clamp(listScroll, 0, std::max(0, n - vis));
				// The cross is only drawn on the hovered row, so it is only a
				// target on the hovered row.
				if (i == hoverRow && removeHit(v).contains(p)) { removeReq = i; e.consume(this); return; }
				module->params[Play::INSTR_PARAM].setValue((float)i);
				e.consume(this); return;
			}
			OpaqueWidget::onButton(e); return;
		}
		int n = hitPad(p);
		if (n >= 0) { module->uiNote = n; dragging = true; dragPos = p; e.consume(this); return; }
	}
	if (e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_RELEASE && dragging) {
		module->uiNote = -1; dragging = false; e.consume(this); return;
	}
	OpaqueWidget::onButton(e);
}
void PlayDisplay::onDragMove(const DragMoveEvent& e) {
	if (!module || !dragging) { OpaqueWidget::onDragMove(e); return; }
	float zoom = getAbsoluteZoom(); if (zoom <= 0.f) zoom = 1.f;
	dragPos = dragPos.plus(e.mouseDelta.div(zoom));
	int n = hitPad(dragPos);
	if (n >= 0) module->uiNote = n;
}
void PlayDisplay::onDragEnd(const DragEndEvent& e) {
	if (module && dragging) { module->uiNote = -1; dragging = false; }
	OpaqueWidget::onDragEnd(e);
}

// ─── Widget ──────────────────────────────────────────────────────────────────
struct PlayWidget : ModuleWidget {
	PlayWidget(Play* module) {
		setModule(module);
		// Redrawn 2026-11 in the code-drawn house style, so it follows "Use dark
		// panels if available". Every control is where it was.
		setPanel(sfs::themedPanel("play"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("PLAY");
		// four knobs, each over its CV, and one row of jacks, on 12HP
		static const float KX[4] = {7.62f, 22.86f, 38.10f, 53.34f};
		static const char* KN[4] = {"INSTR", "LEVEL", "CTRL A", "CTRL B"};
		const float Y_KNOB = 86.36f, Y_CV = 100.33f, Y_FOOT = 118.11f;
		for (int i = 0; i < 4; i++) {
			lbl->rogan(KX[i], Y_KNOB, KN[i]);
			lbl->link(KX[i], Y_KNOB, KX[i], Y_CV);
		}
		lbl->jack(7.62f, Y_FOOT, "V/OCT");
		lbl->jack(19.05f, Y_FOOT, "GATE");
		lbl->jack(30.48f, Y_FOOT, "VEL");
		lbl->jackOnPlate(41.91f, Y_FOOT, "LEFT");
		lbl->jackOnPlate(53.34f, Y_FOOT, "RIGHT");
		// No virtual screws — see CLAUDE.md.

		PlayDisplay* disp = new PlayDisplay();
		disp->module = module;
		disp->box.pos = mm2px(Vec(5.08f, 10.16f));
		disp->box.size = mm2px(Vec(50.80f, 64.77f));
		addChild(disp);

		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(7.62f, 86.36f)), module, Play::INSTR_PARAM));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(22.86f, 86.36f)), module, Play::LEVEL_PARAM));
		addParam(createParamCentered<PlayCtlKnob>(mm2px(Vec(38.10f, 86.36f)), module, Play::CTLA_PARAM));
		addParam(createParamCentered<PlayCtlKnob>(mm2px(Vec(53.34f, 86.36f)), module, Play::CTLB_PARAM));

		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(7.62f, 100.33f)), module, Play::INSTR_CV_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(22.86f, 100.33f)), module, Play::LEVEL_CV_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(38.10f, 100.33f)), module, Play::CTLA_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(53.34f, 100.33f)), module, Play::CTLB_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(7.62f, 118.11f)), module, Play::VOCT_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(19.05f, 118.11f)), module, Play::GATE_INPUT));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(30.48f, 118.11f)), module, Play::VEL_INPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(41.91f, 118.11f)), module, Play::L_OUTPUT));
		addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(53.34f, 118.11f)), module, Play::R_OUTPUT));
	}

	void appendContextMenu(Menu* menu) override {
		Play* m = dynamic_cast<Play*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Load instrument (.sfz / .dspreset / .dsbundle / .dslibrary)…", "", [m]() {
			char* p = osdialog_file(OSDIALOG_OPEN, NULL, NULL, osdialog_filters_parse("Instrument:sfz,dspreset,dsbundle,dslibrary"));
			if (p) { m->loadInstrument(p); std::free(p); }
		}));
		// Fallback for when .dsbundle is a plain folder (not a registered package):
		// pick the bundle folder directly.
		menu->addChild(createMenuItem("Load DecentSampler bundle (folder)…", "", [m]() {
			char* p = osdialog_file(OSDIALOG_OPEN_DIR, NULL, NULL, NULL);
			if (p) { m->loadInstrument(p); std::free(p); }
		}));
		for (int i = 0; i < (int)m->instruments.size(); i++) {
			std::string label = string::f("%d: %s", i + 1, m->instruments[i].name.c_str());
			menu->addChild(createCheckMenuItem(label, "",
				[m, i]() { return m->curInstrument == i; },
				[m, i]() { m->params[Play::INSTR_PARAM].setValue((float)i); }));
		}
		if (!m->instruments.empty())
			menu->addChild(createMenuItem("Remove current instrument", "", [m]() { m->removeInstrument(m->curInstrument); }));
		int cur = m->curInstrument;
		if (cur >= 0 && cur < (int)m->instruments.size() && !m->instruments[cur].ctls.empty()) {
			menu->addChild(new MenuSeparator);
			menu->addChild(createMenuLabel("Controls of " + m->instruments[cur].name));
			int sw = m->instruments[cur].swCtl;
			if (sw >= 0) {
				const PlayCtl& a = m->instruments[cur].ctls[sw];
				menu->addChild(createSubmenuItem("Articulation", a.opts[a.option(a.val)], [=](Menu* sub) { playOptionItems(sub, m, cur, sw); }));
			}
			for (int k = 0; k < 2; k++) {
				int c = m->instruments[cur].assign[k];
				menu->addChild(createSubmenuItem(k ? "Control B turns" : "Control A turns", c < 0 ? "none" : m->instruments[cur].ctls[c].name,
					[=](Menu* sub) { playAssignItems(sub, m, cur, k); }));
			}
			menu->addChild(createSubmenuItem("All controls", "", [=](Menu* sub) {
				if (cur >= (int)m->instruments.size()) return;
				const Instrument& in = m->instruments[cur];
				for (int c = 0; c < (int)in.ctls.size(); c++) {
					if (in.ctls[c].opts.empty()) sub->addChild(new PlayCtlSlider(m, cur, c));
					else sub->addChild(createSubmenuItem(in.ctls[c].name, in.ctls[c].opts[in.ctls[c].option(in.ctls[c].val)], [=](Menu* s2) { playOptionItems(s2, m, cur, c); }));
				}
			}));
			menu->addChild(createMenuItem("Put them back where the instrument starts", "", [=]() { m->resetCtls(cur); }));
		}
		menu->addChild(new MenuSeparator);
		{
			double mb = m->storeBytes() / 1e6;
			std::string size = m->instruments.empty() ? "" : mb >= 1000.0 ? string::f("%.1f GB", mb / 1000.0) : string::f("%.0f MB", std::max(1.0, mb));
			menu->addChild(createCheckMenuItem("Store instruments in the patch", size,
				[m]() { return m->storeInPatch; }, [m]() { m->setStoreInPatch(!m->storeInPatch); }));
			bool stored = false, orphan = false;
			for (Instrument& in : m->instruments) if (!in.store.empty()) { stored = true; if (!m->originalExists(in)) orphan = true; }
			if (stored && m->storeInPatch)
				menu->addChild(createMenuItem("Store them again from the original files", "", [m]() { m->reloadOriginals(); }));
			if (orphan) menu->addChild(createMenuLabel("The original files are not on this computer"));
		}
		menu->addChild(createBoolPtrMenuItem("One-shot (play through, ignore gate-off)", "", &m->oneShot));
		menu->addChild(createIndexSubmenuItem("LEFT and RIGHT outputs",
			{"The mix of every note", "One channel per GATE channel"},
			[m]() { return (size_t)(m->polyOut ? 1 : 0); }, [m](size_t i) { m->polyOut = (i == 1); }));
		{
			std::vector<std::string> chans;
			for (int c = 0; c < 16; c++) chans.push_back(string::f("Channel %d", c + 1));
			menu->addChild(createIndexPtrSubmenuItem("Screen shows (instrument of)", chans, &m->dispChan));
		}
		menu->addChild(createIndexSubmenuItem("Amp envelope",
			{"Off (fast release)", "The instrument's own", "Default ADSR (smooth)"},
			[m]() { return (size_t)m->envMode; }, [m](size_t i) { m->envMode = (int)i; m->envExact = true; }));
		menu->addChild(createBoolPtrMenuItem("V/OCT moves a held note", "", &m->followPitch));
		menu->addChild(createIndexSubmenuItem("SFZ velocity when the file sets no amp_veltrack",
			{"Squared (the SFZ default)", "Linear (Play before 2.28.1)"},
			[m]() { return (size_t)(m->velSpec ? 0 : 1); }, [m](size_t i) { m->velSpec = (i == 0); }));

		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Grid view"));
		menu->addChild(createIndexSubmenuItem("Layout", {"Chromatic (4ths)", "In-Key (scale)", "Chromatic grid (C0)"},
			[m]() { return m->gridLayout; }, [m](int i) { m->gridLayout = i; }));
		static const char* NOTE_NAMES[12] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
		std::vector<std::string> roots(NOTE_NAMES, NOTE_NAMES + 12);
		menu->addChild(createIndexSubmenuItem("Root", roots,
			[m]() { return m->gridRoot; }, [m](int i) { m->gridRoot = i; }));
		std::vector<std::string> scales;
		for (int i = 0; i < sfs::NUM_SCALES; i++) scales.push_back(sfs::SCALES[i].longName);
		menu->addChild(createIndexSubmenuItem("Scale (In-Key)", scales,
			[m]() { return m->gridScale; }, [m](int i) { m->gridScale = i; }));
		menu->addChild(createMenuItem("Octave up", "", [m]() { if (m->gridBase <= 103) m->gridBase += 12; }));
		menu->addChild(createMenuItem("Octave down", "", [m]() { if (m->gridBase >= 12) m->gridBase -= 12; }));
	}
};

Model* modelPlay = createModel<Play, PlayWidget>("Play");
