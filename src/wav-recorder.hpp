#pragma once
// Records two channels from the audio thread to a WAV file, on a thread of its own.
//
// The audio thread calls start(), push() and stop(), which only write to a ring and
// a short list of marks. The writer opens a file at a start mark, writes what lies
// before the stop mark, and closes it. The header is rewritten every second, so a
// file is playable up to its last second if Rack stops without closing it.
#include <rack.hpp>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sfs {

struct WavRecorder {
	static const uint32_t N = 1u << 18;       // frames, 5.4 s at 48 kHz
	static const uint32_t MARKS = 64;
	struct Mark { uint64_t at; bool start; float sr; };

	std::unique_ptr<float[]> ring;
	std::atomic<uint64_t> wr{0}, rd{0};
	Mark marks[MARKS] = {};
	std::atomic<uint32_t> mw{0}, mr{0};
	std::atomic<uint32_t> lost{0};            // frames the disk was too slow for, this take
	std::atomic<uint64_t> frames{0};          // recorded so far, this take
	std::atomic<float> rate{48000.f};
	bool on = false;                          // audio thread
	uint64_t maxBytes = 4000000000ull;        // of samples in one file; a WAV cannot pass 4 GB

	// what a file is called and where it goes, set by the UI thread
	std::mutex mu;
	std::string dir, base = "Untitled";
	int bits = 24;                            // 16, 24, or 32 for float
	std::string last, error;                  // the last finished file, and what went wrong

	std::thread th;
	std::condition_variable cv;
	bool quit = false;

	// writer's own
	std::FILE* f = nullptr;
	std::string path, takeName;
	int part = 1, fmt = 24;
	float fsr = 48000.f;
	uint64_t bytes = 0, sinceHeader = 0;
	bool taking = false;
	uint32_t rng = 1;
	std::vector<uint8_t> buf;

	~WavRecorder() { finish(); }
	void prepare() { if (!ring) ring.reset(new float[2 * (size_t)N]); }
	void run() {
		prepare();
		if (th.joinable()) return;
		quit = false;
		th = std::thread([this]() {
			std::unique_lock<std::mutex> lock(mu);
			while (!quit) {
				lock.unlock();
				service();
				lock.lock();
				if (!quit) cv.wait_for(lock, std::chrono::milliseconds(taking ? 20 : 100));
			}
		});
	}
	// Not the audio thread. Writes what is left and closes the file.
	void finish() {
		if (th.joinable()) {
			{ std::lock_guard<std::mutex> lock(mu); quit = true; }
			cv.notify_all();
			th.join();
		}
		if (ring) service();
		close();
	}

	// ── audio thread ──
	bool mark(bool start, float sr) {
		uint32_t w = mw.load(std::memory_order_relaxed);
		if (w - mr.load(std::memory_order_acquire) >= MARKS) return false;
		marks[w % MARKS] = {wr.load(std::memory_order_relaxed), start, sr};
		mw.store(w + 1, std::memory_order_release);
		return true;
	}
	void start(float sr) {
		if (on || !ring || !mark(true, sr)) return;
		on = true;
		frames = 0; lost = 0; rate = sr;
	}
	void stop() { if (on && mark(false, 0.f)) on = false; }
	void push(float l, float r) {
		if (!on) return;
		uint64_t w = wr.load(std::memory_order_relaxed);
		if (w - rd.load(std::memory_order_acquire) >= N) { lost.fetch_add(1, std::memory_order_relaxed); return; }
		float* p = &ring[2 * (size_t)(w % N)];
		p[0] = l; p[1] = r;
		wr.store(w + 1, std::memory_order_release);
		frames.fetch_add(1, std::memory_order_relaxed);
	}

	// ── writer ──
	void service() {
		// the write position first: anything recorded before it has its marks in the list
		uint64_t w = wr.load(std::memory_order_acquire), r = rd.load(std::memory_order_relaxed);
		while (true) {
			uint32_t m = mr.load(std::memory_order_relaxed);
			bool have = m != mw.load(std::memory_order_acquire);
			Mark mk = have ? marks[m % MARKS] : Mark{0, false, 0.f};
			uint64_t to = have && mk.at < w ? mk.at : w;
			if (taking && f) write(r, to);
			if (to > r) { r = to; rd.store(r, std::memory_order_release); }
			if (!have || mk.at > w) break;
			mr.store(m + 1, std::memory_order_release);
			if (mk.start) begin(mk.sr);
			else { close(); taking = false; }
		}
	}
	static std::string clean(const std::string& s) {
		std::string o;
		for (char c : s) o += ((unsigned char)c < 32 || std::strchr("/\\:*?\"<>|", c)) ? '-' : c;
		while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
		while (!o.empty() && (o[0] == ' ' || o[0] == '.')) o.erase(0, 1);
		return o;
	}
	void begin(float sr) {
		close();
		taking = true; part = 1; fsr = sr;
		{
			std::lock_guard<std::mutex> lock(mu);
			fmt = bits;
			error.clear();
			takeName = rack::system::join(dir, base + " " + rack::string::formatTime("%Y-%m-%d %H.%M.%S", rack::system::getUnixTime()));
			rack::system::createDirectories(dir);
		}
		open();
	}
	void open() {
		path = takeName + (part > 1 ? rack::string::f(" part %d", part) : "") + ".wav";
		for (int k = 2; rack::system::exists(path); k++)
			path = takeName + (part > 1 ? rack::string::f(" part %d", part) : "") + rack::string::f(" (%d)", k) + ".wav";
		bytes = sinceHeader = 0;
		f = std::fopen(path.c_str(), "wb");
		if (!f || !header()) fail("could not write to the folder");
	}
	void fail(const std::string& why) {
		if (f) std::fclose(f);
		f = nullptr;
		std::lock_guard<std::mutex> lock(mu);
		error = why;
		if (bytes) last = path;
	}
	bool header() {
		uint32_t ba = 2 * fmt / 8, sr = (uint32_t)std::lround(fsr), data = (uint32_t)bytes;
		uint8_t h[44];
		auto u32 = [&](int i, uint32_t v) { for (int k = 0; k < 4; k++) h[i + k] = (uint8_t)(v >> (8 * k)); };
		auto u16 = [&](int i, uint32_t v) { h[i] = (uint8_t)v; h[i + 1] = (uint8_t)(v >> 8); };
		std::memcpy(h, "RIFF", 4); u32(4, 36 + data); std::memcpy(h + 8, "WAVEfmt ", 8);
		u32(16, 16); u16(20, fmt == 32 ? 3 : 1); u16(22, 2); u32(24, sr); u32(28, sr * ba); u16(32, ba); u16(34, fmt);
		std::memcpy(h + 36, "data", 4); u32(40, data);
		return !std::fseek(f, 0, SEEK_SET) && std::fwrite(h, 1, 44, f) == 44 && !std::fseek(f, 0, SEEK_END) && !std::fflush(f);
	}
	void close() {
		if (!f) return;
		bool ok = header();
		std::fclose(f);
		f = nullptr;
		if (!bytes) { rack::system::remove(path); return; }
		std::lock_guard<std::mutex> lock(mu);
		last = path;
		if (!ok) error = "the disk may be full";
	}
	void write(uint64_t a, uint64_t b) {
		const int ba = 2 * fmt / 8;
		while (a < b && f) {
			uint64_t n = std::min<uint64_t>(b - a, 4096);
			n = std::min(n, (maxBytes - bytes) / ba);
			if (!n) { close(); part++; open(); continue; }
			buf.resize((size_t)(n * ba));
			uint8_t* p = buf.data();
			for (uint64_t i = 0; i < n; i++)
				for (int c = 0; c < 2; c++) {
					float x = ring[2 * (size_t)((a + i) % N) + c] * 0.1f;     // 10 V is full scale
					if (fmt == 32) { std::memcpy(p, &x, 4); p += 4; continue; }
					double top = fmt == 16 ? 32767.0 : 8388607.0, v = x * top;
					if (fmt == 16) v += noise() - noise();                    // dither
					int32_t s = (int32_t)std::lround(std::max(-top - 1.0, std::min(top, v)));
					for (int k = 0; k < fmt / 8; k++) *p++ = (uint8_t)(s >> (8 * k));
				}
			if (std::fwrite(buf.data(), 1, buf.size(), f) != buf.size()) { fail("the disk is full"); return; }
			bytes += buf.size(); a += n; sinceHeader += n;
			if (sinceHeader >= (uint64_t)fsr) { sinceHeader = 0; if (!header()) { fail("the disk is full"); return; } }
		}
	}
	double noise() { rng = rng * 1664525u + 1013904223u; return rng / 4294967296.0; }
};

} // namespace sfs
