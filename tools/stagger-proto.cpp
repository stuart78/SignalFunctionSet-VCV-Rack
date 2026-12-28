// Prototype for Stagger, the harmonic delay (docs/stagger-design.md).
// Free of Rack. Prints the measurements quoted in the design doc and renders
// listening WAVs (normalised to -1 dBFS; the gain applied is printed):
//
//   clang++ -std=c++11 -O2 tools/stagger-proto.cpp -o /tmp/stagger-proto
//   /tmp/stagger-proto <outdir>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

static const float SR = 48000.f;
static const double PI = 3.14159265358979323846;
typedef std::vector<float> Buf;

// TPT state-variable bandpass, 0 dB at its centre (as sfs::SVF, times k).
struct BP {
	float ic1 = 0.f, ic2 = 0.f, a1 = 0.f, a2 = 0.f, a3 = 0.f, k = 1.f;
	void set(float f, float q) {
		float g = std::tan((float)PI * f / SR);
		k = 1.f / q; a1 = 1.f / (1.f + g * (g + k)); a2 = g * a1; a3 = g * a2;
	}
	float process(float x) {
		float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
		ic1 = 2.f * v1 - ic1; ic2 = 2.f * v2 - ic2;
		return k * v1;
	}
};
struct Band {
	BP s[2]; int stages = 2;
	void set(float f0, float n, float width) { for (BP& b : s) b.set(n * f0, std::max(0.5f, n / width)); }
	float process(float x) { for (int i = 0; i < stages; i++) x = s[i].process(x); return x; }
};
static double db(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }

// Delay added by the bank at the band's centre: stages / (pi * width * f0).
static float lag(float f0, float width, int stages) { return stages / ((float)PI * width * f0); }

// amplitude of one frequency over [a, b), Hann windowed
static double toneAmp(const Buf& x, double f, int a, int b) {
	std::complex<double> s(0, 0); double w = 0;
	for (int i = a; i < b; i++) {
		double h = 0.5 - 0.5 * std::cos(2 * PI * (i - a) / (b - a));
		s += h * (double)x[i] * std::polar(1.0, -2 * PI * f * i / SR); w += h;
	}
	return 2.0 * std::abs(s) / w;
}
static double rms(const Buf& x, int a, int b) {
	double s = 0; for (int i = a; i < b; i++) s += (double)x[i] * x[i];
	return std::sqrt(s / (b - a));
}
// band-limited saw, amplitude 1/n per harmonic
static void addNote(Buf& out, float t, float dur, float f0, float decay) {
	int a = (int)(t * SR), len = (int)(dur * SR), H = (int)(0.45f * SR / f0);
	for (int i = 0; i < len && a + i < (int)out.size(); i++) {
		double ts = i / (double)SR, v = 0;
		for (int n = 1; n <= H; n++) v += std::sin(2 * PI * f0 * n * ts) / n;
		double e = std::min(1.0, ts / 0.002) * std::min(1.0, (dur - ts) / 0.01);
		if (decay > 0) e *= std::exp(-ts / decay);
		out[a + i] += (float)(0.5 * v * e);
	}
}

struct Settings {
	int bands = 16, stages = 2;
	float time = 0.4f, tilt = 0.f, curve = 1.f, oddEven = 0.f, feedback = 0.f, width = 0.15f;
	bool compensate = true;
	float timeOf(int n) const {                     // n = 1..bands
		float p = (n - 1) / (float)(bands - 1);
		float c = tilt >= 0.f ? std::pow(p, curve) : std::pow(1.f - p, curve);
		return time * (1.f + std::fabs(tilt) * c + (n % 2 == 0 ? oddEven : 0.f));
	}
};
// f0(t) is given per sample, as V/OCT would be. filterFirst=false puts the
// delay (and its loop) before the filter, for comparison.
static Buf render(const Buf& in, const Buf& f0, const Settings& s, bool filterFirst = true) {
	Buf out(in.size(), 0.f);
	for (int n = 1; n <= s.bands; n++) {
		Band b; b.stages = s.stages;
		Buf line(in.size(), 0.f);
		float last = -1.f;
		for (size_t i = 0; i < in.size(); i++) {
			if (f0[i] != last) { last = f0[i]; b.set(last, n, s.width); }
			float comp = s.compensate ? lag(f0[i], s.width, s.stages) : 0.f;
			// The compensation applies to the first pass only; the loop's
			// period is the full delay time.
			int loop = (int)(s.timeOf(n) * SR), c = std::min((int)(comp * SR), loop);
			long r = (long)i - loop;
			float fb = r >= 0 ? line[r] : 0.f, fresh = 0.f;
			line[i] = (filterFirst ? b.process(in[i]) : in[i]) + s.feedback * fb;
			long rc = r + c;
			fresh = rc >= 0 ? line[rc] : 0.f;
			out[i] += filterFirst ? fresh : b.process(fresh);
		}
	}
	return out;
}
static void writeWav(const std::string& path, Buf x) {
	float pk = 1e-9f; for (float v : x) pk = std::max(pk, std::fabs(v));
	float g = 0.891f / pk;
	printf("  %-34s gain %+5.1f dB\n", path.substr(path.rfind('/') + 1).c_str(), db(g));
	FILE* f = fopen(path.c_str(), "wb"); if (!f) return;
	uint32_t n = x.size() * 2, sr = (uint32_t)SR, u; uint16_t h;
	fwrite("RIFF", 1, 4, f); u = 36 + n; fwrite(&u, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
	u = 16; fwrite(&u, 4, 1, f); h = 1; fwrite(&h, 2, 1, f); fwrite(&h, 2, 1, f); fwrite(&sr, 4, 1, f);
	u = sr * 2; fwrite(&u, 4, 1, f); h = 2; fwrite(&h, 2, 1, f); h = 16; fwrite(&h, 2, 1, f);
	fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f);
	for (float v : x) { int16_t q = (int16_t)std::lrint(v * g * 32767.f); fwrite(&q, 2, 1, f); }
	fclose(f);
}
static void fft(std::vector<std::complex<double>>& a, bool inv) {
	size_t n = a.size();
	for (size_t i = 1, j = 0; i < n; i++) { size_t b = n >> 1; for (; j & b; b >>= 1) j ^= b; j ^= b; if (i < j) std::swap(a[i], a[j]); }
	for (size_t len = 2; len <= n; len <<= 1) {
		std::complex<double> wl = std::polar(1.0, (inv ? 2 : -2) * PI / len);
		for (size_t i = 0; i < n; i += len) { std::complex<double> w(1, 0);
			for (size_t k = 0; k < len / 2; k++) { auto u = a[i + k], v = a[i + k + len / 2] * w; a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl; } }
	}
}
// sfs::PitchTracker's detection (src/pitchtrack.hpp) on the 4096 samples before `end`
static float detect(const Buf& x, int end) {
	const int N = 4096; std::vector<std::complex<double>> a(N);
	for (int i = 0; i < N; i++) { int k = end - N + i; a[i] = (k >= 0 ? x[k] : 0.f) * (0.5 - 0.5 * std::cos(2 * PI * i / (N - 1))); }
	fft(a, false); for (auto& v : a) v = std::norm(v); fft(a, true);
	int lo = 24, hi = 1200, from = lo; double z = a[0].real(), g = 0;
	while (from < hi && a[from].real() > 0.35 * z) from++;
	if (from >= hi) return 0.f;
	for (int t = from; t <= hi; t++) g = std::max(g, a[t].real());
	for (int t = from; t <= hi; t++) if (a[t].real() >= 0.85 * g) {
		while (t + 1 <= hi && a[t + 1].real() > a[t].real()) t++;
		if (t <= from || t >= hi || g < 0.05 * z) return 0.f;
		double p = a[t-1].real(), q = a[t].real(), r = a[t+1].real(), d = 0.5 * (p - r) / (p - 2*q + r);
		return (float)(SR / (t + d));
	}
	return 0.f;
}

int main(int argc, char** argv) {
	std::string dir = argc > 1 ? argv[1] : ".";
	printf("1. rise of one band to 50%% of a gated sine at its harmonic, ms (f0 110)\n");
	for (float w : {0.15f, 0.5f, 1.f}) for (int st : {1, 2}) {
		printf("  width %.2f %d-pole  lag formula %5.1f |", w, st * 2, 1000 * lag(110, w, st));
		for (int n : {1, 2, 4, 8, 16}) {
			Band b; b.stages = st; b.set(110, n, w);
			int L = (int)SR; double c = 0, s = 0; float hit = -1; Buf y(L);
			for (int i = 0; i < L; i++) y[i] = b.process((float)std::sin(2 * PI * 110 * n * i / SR));
			int P = (int)(SR / 110); (void)c; (void)s;
			for (int i = P; i < L; i++) { double a = toneAmp(y, 110.0 * n, i - P, i); if (a >= 0.5) { hit = (i - P / 2) / SR; break; } }
			printf(" n%d %5.1f", n, hit * 1000);
		}
		printf("\n");
	}
	printf("2. steady saw 110 Hz, equal times: harmonic levels of the wet sum against the input, dB\n");
	for (float w : {0.05f, 0.15f, 0.5f, 1.f}) for (int st : {1, 2}) {
		Buf in(2 * (int)SR, 0.f); addNote(in, 0, 2, 110, 0);
		Settings s; s.width = w; s.stages = st; s.time = 0.f; s.compensate = false;
		Buf o = render(in, Buf(in.size(), 110.f), s);
		printf("  width %.2f %d-pole |", w, st * 2); double lo = 99, hi = -99;
		for (int n = 1; n <= 16; n++) { double d = db(toneAmp(o, 110 * n, 48000, 91200) / toneAmp(in, 110 * n, 48000, 91200)); lo = std::min(lo, d); hi = std::max(hi, d); if (n==1||n==2||n==8||n==16) printf(" n%d %+5.1f", n, d); }
		double nb = 0; { Band b; b.stages = st; b.set(110, 4, w); Buf y(48000); for (int i = 0; i < 48000; i++) y[i] = b.process((float)std::sin(2*PI*550*i/SR)); nb = db(toneAmp(y, 550, 24000, 48000)); }
		printf(" | range %+.1f..%+.1f | next harmonic in band 4 %+.1f\n", lo, hi, nb);
	}
	printf("3. note change 110 -> 146.83 Hz (a fourth), feedback 70%%: third repeat of note 1, during note 2's pitch\n");
	for (int order = 0; order < 2; order++) {
		Buf in(3 * (int)SR, 0.f), f(in.size()); addNote(in, 0, 0.3f, 110, 0);
		for (size_t i = 0; i < f.size(); i++) f[i] = i < 0.4 * SR ? 110.f : 146.83f;
		Settings s; s.feedback = 0.7f; s.time = 0.4f;
		Buf o = render(in, f, s, order == 0);
		Buf ref = render(in, Buf(in.size(), 110.f), s, order == 0);
		int a = (int)(1.2 * SR), b = (int)(1.5 * SR);
		printf("  %-22s level against no pitch change %+.1f dB; at 110 Hz %+.1f dB\n", order == 0 ? "filter, then delay" : "delay, then filter",
			db(rms(o, a, b) / rms(ref, a, b)), db(toneAmp(o, 110, a, b) / toneAmp(ref, 110, a, b)));
	}
	printf("4. centre of a 120 ms note's first echo against TIME (400 ms), ms late\n");
	for (float f0 : {55.f, 110.f, 220.f, 440.f}) for (int c = 0; c < 2; c++) {
		Buf in((int)(1.5 * SR), 0.f); addNote(in, 0.1f, 0.12f, f0, 0);
		Settings s; s.compensate = c; Buf o = render(in, Buf(in.size(), f0), s);
		double si = 0, wi = 0, so = 0, wo = 0;
		for (size_t i = 0; i < in.size(); i++) { double p = in[i]*in[i], q = o[i]*o[i]; si += p*i; wi += p; so += q*i; wo += q; }
		printf("  f0 %3.0f %-13s %+6.1f\n", f0, c ? "compensated" : "uncompensated", 1000 * ((so/wo - si/wi) / SR - 0.4));
	}
	printf("5. pitch detection after a legato change, ms until within 1%%\n");
	{ float ps[4][2] = {{110, 146.83f}, {220, 246.94f}, {82.4f, 164.8f}, {440, 220}};
	for (auto& p : ps) { Buf in((int)SR, 0.f); addNote(in, 0, 0.5f, p[0], 0); addNote(in, 0.49f, 0.5f, p[1], 0);
		int t0 = (int)(0.49 * SR); float worst = 0, best = 1e9, sum = 0; int nn = 0;
		for (int ph = 0; ph < 2048; ph += 128) { int e = t0 + ph; while (e < (int)in.size() && std::fabs(detect(in, e) / p[1] - 1) > 0.01f) e += 2048;
			float ms = 1000.f * (e - t0) / SR; worst = std::max(worst, ms); best = std::min(best, ms); sum += ms; nn++; }
		printf("  %.0f -> %.0f Hz: %.0f to %.0f, mean %.0f\n", p[0], p[1], best, worst, sum / nn); } }
	printf("6. share of a saw's power in the first N harmonics\n ");
	{ double tot = PI * PI / 6, a = 0; for (int n = 1; n <= 32; n++) { a += 1.0 / (n * n); if (n==4||n==8||n==16||n==32) printf(" %d: %.1f%%", n, 100 * a / tot); } printf("\n"); }
	printf("7. cost\n");
	{ const int S = 48000 * 20; Band b[2][16]; std::vector<Buf> L(32, Buf(1 << 18, 0.f)); for (int c = 0; c < 2; c++) for (int n = 0; n < 16; n++) b[c][n].set(110, n + 1, 0.15f);
		float acc = 0, x = 0.3f; auto t = std::chrono::steady_clock::now(); int mask = (1 << 18) - 1;
		for (int i = 0; i < S; i++) { x = x * 3.9f * (1 - x); for (int c = 0; c < 2; c++) for (int n = 0; n < 16; n++) { Buf& l = L[c * 16 + n]; float d = 19200.f + 1200.f * n, fr = 0.25f; int r = i - (int)d; float y = l[r & mask] * (1 - fr) + l[(r - 1) & mask] * fr; l[i & mask] = b[c][n].process(x) + 0.5f * y; acc += y; } }
		double e = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); printf("  32 bands with delay lines: %.2f%% of one core here (%g)\n", 100 * e / 20.0, acc * 0.0); }

	printf("WAVs\n");
	float notes[8] = {110, 110, 164.81f, 146.83f, 98, 98, 130.81f, 110};
	Buf in(12 * (int)SR, 0.f), f(in.size(), 110.f);
	for (int i = 0; i < 8; i++) { addNote(in, 0.1f + i, 0.35f, notes[i], 0.15f); for (size_t k = (size_t)((0.09f + i) * SR); k < f.size(); k++) f[k] = notes[i]; }
	auto mixed = [&](const Settings& s) { Buf o = render(in, f, s); for (size_t i = 0; i < o.size(); i++) o[i] += 0.5f * in[i]; return o; };
	Settings s; s.time = 0.25f; writeWav(dir + "/01-dry.wav", in);
	writeWav(dir + "/02-equal-times.wav", mixed(s));
	s.tilt = 3.f; writeWav(dir + "/03-tilt-up.wav", mixed(s));
	s.tilt = -3.f; writeWav(dir + "/04-tilt-down.wav", mixed(s));
	s.tilt = 0.f; s.oddEven = 0.5f; s.feedback = 0.6f; writeWav(dir + "/05-odd-even-feedback.wav", mixed(s));
	s.oddEven = 0.f; s.tilt = 3.f; s.feedback = 0.6f; writeWav(dir + "/06-tilt-up-feedback.wav", mixed(s));
	return 0;
}
