#pragma once
#include <algorithm>
#include <cmath>

namespace sfs {

// Turns the gain down over the millisecond before a peak gets out, instead of bending
// the wave. Shared by Squeezebox and Shiver. The delay is 64 samples.
struct PeakLimiter {
	static const int LOOK = 64;
	static constexpr float CEIL = 7.f;                   // V
	float buf[2][LOOK] = {}, top[5] = {}, g = 1.f, to = 1.f, up = 0.f, down = 0.f;
	int at = 0;
	void setSampleRate(float sr) { up = 1.f - std::exp(-1.f / (0.15f * sr)); down = 1.f - std::exp(-5.f / LOOK); }
	void run(float& l, float& r) {
		float a = buf[0][at], b = buf[1][at];
		buf[0][at] = l; buf[1][at] = r;
		// the highest peak in each sixteen samples, and so in all that are on their way out
		int k = at % 16;
		if (k == 0) { for (int i = 4; i > 0; i--) top[i] = top[i - 1]; top[0] = 0.f; }
		top[0] = std::max(top[0], std::max(std::fabs(l), std::fabs(r)));
		float t = top[0];
		for (int i = 1; i < 5; i++) t = std::max(t, top[i]);
		to = t > CEIL ? CEIL / t : 1.f;
		g += (to - g) * (to < g ? down : up);
		at = (at + 1) % LOOK;
		l = a * g; r = b * g;
	}
};

} // namespace sfs
