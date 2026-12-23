// Drives the real Mirror (src/mirror.cpp compiled as it is, against libRack).
//
//   R="/Applications/VCV Rack 2 Pro.app/Contents/Resources"
//   clang++ -std=c++11 -O2 -w -DARCH_MAC -I src -I ../Rack-SDK/include -I ../Rack-SDK/dep/include \
//     tools/mirror-harness.cpp -o /tmp/mirror-harness -L"$R" -lRack -Wl,-headerpad_max_install_names
//   install_name_tool -change libRack.dylib "$R/libRack.dylib" /tmp/mirror-harness && /tmp/mirror-harness
#include "../src/mirror.cpp"
#include "../src/preview.hpp"
#include <chrono>
#include <cstdio>
rack::plugin::Plugin* pluginInstance = nullptr;

static int fails = 0;
static void check(bool ok, const std::string& what) {
	printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
	if (!ok) fails++;
}

// Row 1 gets a ramp, so any sample out says exactly how old it is.
struct DelayRig {
	Mirror m; Module::ProcessArgs a; int64_t n = 0; int clk = 0; int64_t nextClk = 1; bool ui = true;
	std::vector<float> in;
	DelayRig() {
		a.sampleRate = 48000.f; a.sampleTime = 1.f / 48000.f; a.frame = 0;
		for (int o = 0; o < Mirror::OUTPUTS_LEN; o++) sfs::previewConnect(m.outputs[o], 1);
		sfs::previewConnect(m.inputs[0], 1);
		m.setRate(48000.f);
	}
	void clock(int per) { clk = per; nextClk = n + 100; if (per) sfs::previewConnect(m.inputs[Mirror::CLOCK_INPUT], 1); }
	void run(int k) {
		for (int i = 0; i < k; i++) {
			float v = (float)(n % 8000000) + 1.f;
			m.inputs[0].setVoltage(v);
			if (m.inputs[Mirror::CLOCK_INPUT].isConnected()) {
				bool hi = clk && n >= nextClk && n < nextClk + 48;
				m.inputs[Mirror::CLOCK_INPUT].setVoltage(hi ? 10.f : 0.f);
				if (clk && n == nextClk + 48) nextClk += clk;
			}
			m.process(a); a.frame++; n++;
			if (ui && n % 800 == 0) m.uiService();
		}
	}
	int age(int r) {   // frames between row r's output and row 1's
		return (int)std::lround(m.outputs[3 * MR_N].getVoltage() - m.outputs[3 * MR_N + r].getVoltage());
	}
	bool ages(int step, int tol = 0) {
		bool ok = true;
		for (int r = 0; r < MR_N; r++) ok &= std::abs(age(r) - r * step) <= tol * r;
		return ok;
	}
};

static void delayChecks() {
	{
		DelayRig g; g.run(1000);
		check(g.ages(0) && !g.m.shared[0][0].load(), "DELAY at 0: every row is the input, and no buffer is allocated");
		g.m.params[Mirror::DELAY_PARAM].setValue(std::cbrt(1.f / 10.f));
		g.run(200000);
		check(g.ages(9600), "free, 1 s from first to last: each row is 200 ms after the one above, to the sample");
		g.m.params[Mirror::DELAY_PARAM].setValue(1.f);
		g.run(600000);
		check(g.ages(96000), "free, fully right: 10 s from first to last");
		g.m.params[Mirror::DELAY_PARAM].setValue(0.f);
		g.run(1000);
		check(g.ages(0), "back at 0, every row is the input again");
	}
	{
		DelayRig g; g.ui = false;
		g.m.params[Mirror::DELAY_PARAM].setValue(std::cbrt(0.5f / 10.f));
		g.run(60000);
		check(g.ages(4800), "works with nothing calling uiService(), as with a closed editor");
	}
	{
		DelayRig g; g.clock(12000);
		bool ok = true;
		for (int i = 0; i < MR_NRATIO; i++) {
			g.m.params[Mirror::DELAY_PARAM].setValue(i / (MR_NRATIO - 1.f));
			g.run(i < 12 ? 400000 : 1000000);
			float s = MR_RATIO[i].mult * 12000.f;
			while (s * 5 > 20.f * 48000.f) s *= 0.5f;
			bool one = true;
			for (int r = 0; r < MR_N; r++) one &= g.age(r) == (int)std::lround(r * s);
			if (!one) printf("       %s: row 2 is %d frames late\n", MR_RATIO[i].name, g.age(1));
			ok &= one;
		}
		check(ok, "clocked, 250 ms: every ratio from /16 to x16 is exact on every row");

		g.m.params[Mirror::DELAY_PARAM].setValue(0.5f); g.run(400000);
		g.clock(15000); g.run(400000);
		check(g.ages(15000), "a new tempo is followed");
		g.clock(0); g.run(300000); bool still = g.ages(15000);
		g.clock(15000); g.run(20000);
		check(still && g.ages(15000), "a stopped clock keeps its tempo, and the gap is not read as one");
		g.clock(60000); g.run(700000);
		check(g.ages(60000), "a clock four times slower is followed once it repeats");
		json_t* j = g.m.dataToJson();
		DelayRig h; h.m.dataFromJson(j); json_decref(j);
		check(std::fabs(h.m.period - 1.25f) < 1e-4f, "the tempo is saved");
	}
	{
		// jitter of a sample either way must not move the rows
		DelayRig g; g.m.params[Mirror::DELAY_PARAM].setValue(0.5f); g.clock(12000); g.run(200000);
		int moves = 0;
		for (int k = 0; k < 40; k++) { g.clk = 12000 + (k % 3) - 1; g.run(12000); if (g.m.fade[5] > 0.f || g.age(5) != 60000) moves++; }
		check(moves == 0, "a clock one sample early or late leaves the rows where they are");
	}
	{
		// a gate on a 3-channel cable that drops to 1: the tail still has 3
		DelayRig g; g.m.params[Mirror::DELAY_PARAM].setValue(std::cbrt(0.5f / 10.f));
		g.m.inputs[0].setChannels(3);
		for (int i = 0; i < 20000; i++) { g.m.inputs[0].setVoltage(5.f, 1); g.m.inputs[0].setVoltage(7.f, 2); g.run(1); }
		g.m.inputs[0].setChannels(1);
		g.run(2400);
		Output& o = g.m.outputs[3 * MR_N + 1];
		bool ok = g.m.outputs[3 * MR_N].getChannels() == 1 && o.getChannels() == 3 && o.getVoltage(2) == 7.f;
		g.run(2500);
		ok &= o.getChannels() == 1;
		check(ok, "channels dropped from the cable play out their delay, then go");
	}
	{
		// a second cable on row 3: rows 3 to 6 read it, delayed by their own place
		DelayRig g; g.m.params[Mirror::DELAY_PARAM].setValue(std::cbrt(0.5f / 10.f)); g.run(60000);
		sfs::previewConnect(g.m.inputs[2], 1); g.m.inputs[2].setVoltage(3.f);
		g.run(9600); bool before = g.m.outputs[3 * MR_N + 2].getVoltage() == 0.f;
		g.run(802); bool after = g.m.outputs[3 * MR_N + 2].getVoltage() == 3.f;
		check(after && g.age(1) == 4800, string::f("a cable on row 3 is delayed by row 3's two steps%s", before ? "" : " (early)"));
		if (!before) fails++;
	}
	{
		DelayRig g; g.m.params[Mirror::DELAY_PARAM].setValue(0.3f); g.run(60000);
		float big = 0.f, prev = 0.f;
		// a sine, with DELAY jumping once the ramp has left the rings: no step larger than the sine's own plus the fade's
		for (int i = 0; i < 384000; i++) {
			g.m.inputs[0].setVoltage(5.f * std::sin(2.f * M_PI * 220.f * i / 48000.f));
			if (i % 4800 == 0) g.m.params[Mirror::DELAY_PARAM].setValue(0.3f + 0.2f * ((i / 4800) % 3));
			g.m.process(g.a); if (i % 800 == 0) g.m.uiService();
			float v = g.m.outputs[3 * MR_N + 5].getVoltage();
			if (i > 288000) big = std::max(big, std::fabs(v - prev));
			prev = v;
		}
		check(big < 0.17f, string::f("DELAY jumping on a 220 Hz sine moves at most %.3f V a sample (the sine alone: 0.144)", big));
	}
}

int main() {
	Mirror m;
	Module::ProcessArgs a; a.sampleRate = 48000.f; a.sampleTime = 1.f / 48000.f; a.frame = 0;
	auto run = [&](int n) { for (int i = 0; i < n; i++) { m.process(a); a.frame++; } };
	for (int o = 0; o < Mirror::OUTPUTS_LEN; o++) sfs::previewConnect(m.outputs[o], 1);

	m.params[Mirror::MAX_PARAM].setValue(0.5f);
	for (int r = 0; r < MR_N; r++) {
		sfs::previewConnect(m.inputs[r], 1);
		m.inputs[r].setVoltage(r + 1.f);
	}
	run(1);
	bool ok = true;
	static const float want[MR_C] = {-0.5f, -0.25f, 0.25f, 0.5f};
	for (int r = 0; r < MR_N; r++)
		for (int c = 0; c < MR_C; c++)
			ok &= std::fabs(m.outputs[c * MR_N + r].getVoltage() - want[c] * (r + 1.f)) < 1e-6f;
	check(ok, "MAX 50%: every row is -50 -25 25 50 from the first sample");

	for (float k : {0.f, -1.f, -0.5f, 1.f}) {
		m.params[Mirror::MAX_PARAM].setValue(k);
		run(48000);
		ok = true;
		for (int r = 0; r < MR_N; r++)
			for (int c = 0; c < MR_C; c++)
				ok &= m.outputs[c * MR_N + r].getVoltage() == MR_GAIN[c] * k * (r + 1.f);
		check(ok, string::f("MAX %g%% is exact once it has settled", k * 100.f));
	}

	// a jump of the whole knob moves the output gradually
	m.params[Mirror::MAX_PARAM].setValue(0.f); run(48000);
	m.params[Mirror::MAX_PARAM].setValue(1.f);
	float prev = 0.f, step = 0.f;
	for (int i = 0; i < 4800; i++) {
		run(1);
		float v = m.outputs[3 * MR_N].getVoltage();
		step = std::max(step, std::fabs(v - prev)); prev = v;
	}
	check(step < 0.01f && prev == 1.f, string::f("a full jump of MAX on 1 V moves at most %.4f V a sample", step));

	// the CV: added to the knob, with no glide, and clamped to the knob's range
	Input& cv = m.inputs[Mirror::MAX_CV_INPUT];
	sfs::previewConnect(cv, 1);
	struct { float k, v, want; } const T[] = {{0.f, 5.f, 1.f}, {0.f, -2.5f, -0.5f}, {1.f, -10.f, -1.f}, {1.f, 5.f, 1.f}, {0.5f, -2.5f, 0.f}};
	ok = true;
	for (auto& t : T) {
		cv.setVoltage(0.f);
		m.params[Mirror::MAX_PARAM].setValue(t.k); run(48000);
		cv.setVoltage(t.v); run(1);
		ok &= m.outputs[3 * MR_N].getVoltage() == t.want && m.outputs[0].getVoltage() == -t.want && m.level[0] == t.want;
	}
	check(ok, "CV adds 20% a volt to the knob in one sample, clamped at 100% either way, and the labels follow");
	cv.setVoltage(0.f); m.params[Mirror::MAX_PARAM].setValue(1.f); run(48000);

	// DROPOFF: 100% leaves every row alike, 0% ends in silence, equal steps between
	Input& dcv = m.inputs[Mirror::DROP_CV_INPUT];
	sfs::previewConnect(dcv, 1);
	ok = true;
	for (float k : {0.f, 0.5f, 1.f})
		for (float v : {0.f, 2.5f, -5.f, 5.f}) {
			m.params[Mirror::DROP_PARAM].setValue(k); dcv.setVoltage(v); run(48000);
			float d = clamp(k + v / 5.f, 0.f, 1.f);
			for (int r = 0; r < MR_N; r++) {
				float want = 1.f + (d - 1.f) * r / 5.f;
				ok &= std::fabs(m.level[r] - want) < 1e-6f
				   && std::fabs(m.outputs[r].getVoltage() + want * (r + 1.f)) < 1e-5f;
			}
		}
	check(ok, "DROPOFF and its CV: the bottom row is that share of the top, in equal steps");
	m.params[Mirror::DROP_PARAM].setValue(1.f); dcv.setVoltage(0.f); run(48000);

	m.inputs[2].setChannels(7);
	for (int i = 0; i < 7; i++) m.inputs[2].setVoltage(i - 3.f, i);
	run(1);
	ok = true;
	for (int c = 0; c < MR_C; c++) {
		ok &= m.outputs[c * MR_N + 2].getChannels() == 7;
		for (int i = 0; i < 7; i++) ok &= m.outputs[c * MR_N + 2].getVoltage(i) == MR_GAIN[c] * (i - 3.f);
	}
	ok &= m.outputs[0].getChannels() == 1;
	check(ok, "a 7-channel input gives 7 channels on its own row only");

	// Normalling. As Rack leaves an input when its cable goes: no channels, 0 V.
	auto unpatch = [&](int r) { m.inputs[r].channels = 0; for (int i = 0; i < 16; i++) m.inputs[r].voltages[i] = 0.f; };
	auto readsFrom = [&](int r, int s) {
		bool ok = true;
		int ch = std::max((int)m.inputs[s].getChannels(), 1);
		for (int c = 0; c < MR_C; c++) {
			ok &= m.outputs[c * MR_N + r].getChannels() == ch;
			for (int i = 0; i < ch; i++) ok &= m.outputs[c * MR_N + r].getVoltage(i) == MR_GAIN[c] * m.inputs[s].getVoltage(i);
		}
		return ok;
	};
	unpatch(1); unpatch(3); unpatch(4); run(1);
	check(readsFrom(0, 0) && readsFrom(1, 0) && readsFrom(2, 2) && readsFrom(3, 2) && readsFrom(4, 2) && readsFrom(5, 5),
	      "an unpatched row reads the nearest patched one above, with its channels");
	unpatch(0); run(1);
	check(readsFrom(0, 0) && readsFrom(1, 0) && m.outputs[0].getVoltage() == 0.f && readsFrom(3, 2), "rows with nothing above them are 0 V");

	for (int r = 0; r < MR_N; r++) sfs::previewConnect(m.inputs[r], 1);
	delayChecks();

	for (int r = 0; r < MR_N; r++) m.inputs[r].setChannels(16);
	auto t0 = std::chrono::steady_clock::now();
	run(480000);   // ten seconds
	double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	printf("  cost, every row at 16 channels: %.3f%% of a core\n", s / 10. * 100.);
	for (int k = 0; k < 2; k++) {
		for (int r = 0; r < MR_N; r++) if (k) m.inputs[r].setChannels(16); else { m.inputs[r].channels = r ? 0 : 1; }
		if (!k) printf("  (one mono cable first, then six 16-channel cables)\n");
	m.params[Mirror::DELAY_PARAM].setValue(0.5f); run(16); m.uiService(); run(48000);
	t0 = std::chrono::steady_clock::now();
	run(480000);
	s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	printf("  cost with DELAY on: %.3f%% of a core\n", s / 10. * 100.);
	}
	printf(fails ? "%d FAILED\n" : "all ok\n", fails);
	return fails != 0;
}
