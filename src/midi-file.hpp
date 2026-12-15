#pragma once
// A standard MIDI file, read into notes, time signatures and markers. Formats 0,
// 1 and 2. A "part" is one channel of one track, which is how both an ordinary
// multitrack file and a format 0 file with everything on one track come apart.
// No Rack in here. Nothing is trusted: every read is checked against the end of
// its track, and a file that goes wrong half way keeps what came before it.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace sfs {

struct MidiFile {
	struct Note { uint32_t at = 0, len = 0; uint8_t pitch = 0, vel = 0; int part = 0; };
	struct Part { std::string name; int track = 0, channel = 0, count = 0; };
	struct Sig { uint32_t at = 0; int num = 4, den = 4; };
	struct Mark { uint32_t at = 0; std::string name; };

	int ppq = 480;
	std::vector<Note> notes;        // in time order
	std::vector<Part> parts;        // only those with notes
	std::vector<Sig> sigs;          // the first is always at 0
	std::vector<Mark> marks;
	uint32_t end = 0;               // the end of the last note
	std::string error;

	bool load(const std::string& path) {
		FILE* f = std::fopen(path.c_str(), "rb");
		if (!f) return fail("The file could not be opened");
		std::vector<uint8_t> d;
		uint8_t buf[65536];
		size_t n;
		while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
			d.insert(d.end(), buf, buf + n);
			if (d.size() > 32u * 1024u * 1024u) { std::fclose(f); return fail("The file is too large"); }
			if (n < sizeof(buf)) break;   // end of file or an error: no further read
		}
		std::fclose(f);
		return parse(d.data(), d.size());
	}

	bool parse(const uint8_t* d, size_t size) {
		*this = MidiFile();
		size_t p = 0;
		// a .rmi file is a MIDI file inside a RIFF chunk
		if (size >= 20 && !std::memcmp(d, "RIFF", 4) && !std::memcmp(d + 8, "RMID", 4)) p = 20;
		if (size < p + 14 || std::memcmp(d + p, "MThd", 4)) return fail("Not a MIDI file");
		uint32_t hlen = u32(d + p + 4);
		int div = (d[p + 12] << 8) | d[p + 13];
		if (div & 0x8000) return fail("This file is timed in film frames, not beats");
		if (div == 0) return fail("Not a MIDI file");
		ppq = div;
		if (hlen < 6 || hlen > size - p - 8) return fail("Not a MIDI file");
		p += 8 + hlen;
		int track = 0;
		while (p + 8 <= size) {
			size_t len = std::min<size_t>(u32(d + p + 4), size - p - 8);
			if (!std::memcmp(d + p, "MTrk", 4)) readTrack(d + p + 8, len, track++);
			p += 8 + len;
		}
		if (notes.empty()) return fail("There are no notes in this file");
		std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) { return a.at < b.at; });
		std::stable_sort(marks.begin(), marks.end(), [](const Mark& a, const Mark& b) { return a.at < b.at; });
		std::stable_sort(sigs.begin(), sigs.end(), [](const Sig& a, const Sig& b) { return a.at < b.at; });
		std::vector<Sig> s;
		for (const Sig& g : sigs) {
			if (!s.empty() && s.back().at == g.at) s.back() = g;
			else if (s.empty() || s.back().num != g.num || s.back().den != g.den) s.push_back(g);
		}
		if (s.empty() || s[0].at > 0) { Sig g; s.insert(s.begin(), g); }
		sigs = s;
		return true;
	}

	uint32_t barTicks(const Sig& s) const { return std::max<uint32_t>(1, (uint32_t)((uint64_t)ppq * 4 * s.num / s.den)); }
	const Sig& sigAt(uint32_t t) const {
		size_t i = 0;
		while (i + 1 < sigs.size() && sigs[i + 1].at <= t) i++;
		return sigs[i];
	}
	// Where every bar starts, and where the last one ends. A new time signature
	// starts a bar.
	std::vector<uint32_t> bars(size_t most = 4096) const {
		std::vector<uint32_t> b;
		uint64_t t = 0;
		size_t i = 0;
		while (b.size() < most) {
			b.push_back((uint32_t)t);
			if (t >= end) break;
			while (i + 1 < sigs.size() && sigs[i + 1].at <= t) i++;
			uint64_t n = t + barTicks(sigs[i]);
			if (i + 1 < sigs.size() && sigs[i + 1].at < n) n = sigs[i + 1].at;
			if (n > 0xFFFFFFFFull) break;
			t = n;
		}
		return b;
	}

private:
	bool fail(const char* e) { error = e; return false; }
	static uint32_t u32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
	static bool var(const uint8_t* d, size_t n, size_t& p, uint32_t& v) {
		v = 0;
		for (int i = 0; i < 4; i++) {
			if (p >= n) return false;
			uint8_t b = d[p++];
			v = (v << 7) | (b & 0x7F);
			if (!(b & 0x80)) return true;
		}
		return false;
	}

	void readTrack(const uint8_t* d, size_t n, int track) {
		struct Open { uint32_t at; uint8_t pitch, vel, ch; };
		std::vector<Open> open;
		int partOf[16];
		for (int c = 0; c < 16; c++) partOf[c] = -1;
		std::string name;
		std::vector<Mark> cues;
		size_t firstPart = parts.size(), firstMark = marks.size();
		size_t p = 0;
		uint64_t t = 0;
		uint8_t status = 0;

		auto close = [&](size_t i, uint32_t at) {
			const Open o = open[i];
			open.erase(open.begin() + (long)i);
			if (partOf[o.ch] < 0) {
				partOf[o.ch] = (int)parts.size();
				Part q; q.track = track; q.channel = o.ch;
				parts.push_back(q);
			}
			Note k;
			k.at = o.at; k.len = std::max<uint32_t>(1, at - o.at); k.pitch = o.pitch; k.vel = o.vel; k.part = partOf[o.ch];
			notes.push_back(k);
			parts[(size_t)k.part].count++;
			end = std::max(end, k.at + k.len);
		};
		auto off = [&](uint8_t ch, uint8_t pitch) {
			for (size_t i = 0; i < open.size(); i++)
				if (open[i].ch == ch && open[i].pitch == pitch) { close(i, (uint32_t)t); return; }
		};

		while (p < n) {
			uint32_t dt;
			if (!var(d, n, p, dt) || p >= n) break;
			t += dt;
			if (t > 0x7FFFFFFFull) { t = 0x7FFFFFFF; break; }
			uint8_t b = d[p];
			if (b & 0x80) { status = b; p++; }
			else if (!(status & 0x80)) break;
			if (status == 0xFF) {
				if (p >= n) break;
				uint8_t type = d[p++];
				uint32_t len;
				if (!var(d, n, p, len) || len > n - p) break;
				const uint8_t* m = d + p;
				if (type == 0x03 && name.empty()) name = clean(m, len);
				if (type == 0x06) { Mark k; k.at = (uint32_t)t; k.name = clean(m, len); marks.push_back(k); }
				if (type == 0x07) { Mark k; k.at = (uint32_t)t; k.name = clean(m, len); cues.push_back(k); }
				if (type == 0x58 && len >= 2 && m[0] > 0 && m[1] <= 6) {
					Sig s; s.at = (uint32_t)t; s.num = m[0]; s.den = 1 << m[1];
					sigs.push_back(s);
				}
				p += len;
				status = 0;
				if (type == 0x2F) break;
			}
			else if (status == 0xF0 || status == 0xF7) {
				uint32_t len;
				if (!var(d, n, p, len) || len > n - p) break;
				p += len;
				status = 0;
			}
			else if (status >= 0xF0) break;
			else {
				uint8_t kind = status & 0xF0, ch = status & 0x0F;
				size_t want = (kind == 0xC0 || kind == 0xD0) ? 1 : 2;
				if (n - p < want) break;
				uint8_t a = d[p] & 0x7F, v = want == 2 ? d[p + 1] & 0x7F : 0;
				p += want;
				if (kind == 0x90 && v > 0 && open.size() < 1024) { Open o = {(uint32_t)t, a, v, ch}; open.push_back(o); }
				else if (kind == 0x80 || kind == 0x90) off(ch, a);
			}
		}
		while (!open.empty()) close(0, (uint32_t)t);
		// cue points stand in for markers in a track that has none
		if (marks.size() == firstMark) marks.insert(marks.end(), cues.begin(), cues.end());
		for (size_t i = firstPart; i < parts.size(); i++) parts[i].name = name;
	}
	static std::string clean(const uint8_t* m, uint32_t len) {
		std::string s;
		for (uint32_t i = 0; i < len && s.size() < 40; i++) s += m[i] < 32 ? ' ' : (char)m[i];
		while (!s.empty() && s.back() == ' ') s.pop_back();
		return s;
	}
};

}  // namespace sfs
