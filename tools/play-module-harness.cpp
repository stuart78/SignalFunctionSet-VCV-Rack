// Drives the REAL Play -- src/play.cpp compiled as-is against libRack -- on small
// instruments it writes itself, and checks what docs/play-manual.md says: regions
// on a key sound together, velocity crossfades follow the .sfz's curves, round
// robins and random takes play one at a time, a note gives way whole, samples
// carried inside the .sfz decode byte for byte, and an instrument stored in the
// patch plays the same when the original files are gone.
//
//   clang -O2 -w -c src/miniz.c -o /tmp/miniz.o
//   clang++ -std=c++11 -O2 -w -DARCH_MAC -I ../Rack-SDK/include -I ../Rack-SDK/dep/include \
//     tools/play-module-harness.cpp /tmp/miniz.o -o /tmp/play-module-harness \
//     -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack -Wl,-headerpad_max_install_names
//   install_name_tool -change libRack.dylib "/Applications/VCV Rack 2 Pro.app/Contents/Resources/libRack.dylib" /tmp/play-module-harness
//   /tmp/play-module-harness <an empty scratch folder>
#define DR_WAV_IMPLEMENTATION
#define DR_FLAC_IMPLEMENTATION
#include "../src/play.cpp"
#include <chrono>
#include <patch.hpp>
#include <unistd.h>
rack::plugin::Plugin* pluginInstance = nullptr;

static const float SR = 48000.f;
static int fails = 0;
static void check(bool ok, const std::string& what) { printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) fails++; }
static void put(const std::string& path, const std::string& s) { FILE* f = fopen(path.c_str(), "wb"); fwrite(s.data(), 1, s.size(), f); fclose(f); }

// a mono 16-bit WAV of n frames
static std::string wav(const std::vector<int16_t>& d) {
	std::string s; auto u32 = [&](uint32_t v) { s.append((char*)&v, 4); }; auto u16 = [&](uint16_t v) { s.append((char*)&v, 2); };
	uint32_t n = (uint32_t)d.size() * 2;
	s += "RIFF"; u32(36 + n); s += "WAVEfmt "; u32(16); u16(1); u16(1); u32(48000); u32(96000); u16(2); u16(16);
	s += "data"; u32(n); s.append((const char*)d.data(), n);
	return s;
}
// the same with a loop in its smpl chunk, first and last frame
static std::string wavLoop(const std::vector<int16_t>& d, uint32_t a, uint32_t b) {
	std::string s = wav(d); auto u32 = [&](uint32_t v) { s.append((char*)&v, 4); };
	s += "smpl"; u32(60); for (int i = 0; i < 7; i++) u32(0); u32(1); u32(0); u32(0); u32(0); u32(a); u32(b); u32(0); u32(0);
	uint32_t riff = (uint32_t)s.size() - 8; std::memcpy(&s[4], &riff, 4);
	return s;
}
static std::vector<int16_t> sine(double hz, int n, double amp = 12000) { std::vector<int16_t> d(n); for (int i = 0; i < n; i++) d[i] = (int16_t)std::lround(amp * std::sin(2 * M_PI * hz * i / 48000)); return d; }
// frequency from positive zero crossings
static double freq(const std::vector<float>& st, size_t from) {
	double first = -1, last = -1; int n = 0;
	for (size_t i = from + 1; i < st.size() / 2; i++) { float a = st[2 * i - 2], b = st[2 * i]; if (a < 0 && b >= 0) { last = i - 1 + a / (a - b); if (first < 0) first = last; else n++; } }
	return n ? 48000.0 * n / (last - first) : 0;
}
static std::vector<int16_t> dc(int v, int n = 48000) { return std::vector<int16_t>(n, (int16_t)v); }
// the <sample> encoding, from the spec
static std::string encode(const std::string& in) {
	std::string o;
	for (unsigned char c : in) {
		unsigned char e = (unsigned char)(c + 0x2A);
		if (e == 0x3D || e == 0x00 || e == 0x09 || e == 0x0A || e == 0x0D || e == 0x24) { o += (char)0x3D; o += (char)(unsigned char)(c + 0x40); }
		else o += (char)e;
	}
	return o + (char)0x24;
}

struct Rig {
	Play* m;
	rack::engine::Module::ProcessArgs a;
	Rig(int64_t id = -1) {
		m = new Play(); m->id = id;
		a.sampleRate = SR; a.sampleTime = 1.f / SR; a.frame = 0;
		for (auto& in : m->inputs) in.channels = 0;
		for (auto& o : m->outputs) o.channels = 1;
		m->inputs[Play::VOCT_INPUT].channels = m->inputs[Play::GATE_INPUT].channels = m->inputs[Play::VEL_INPUT].channels = 16;
		m->envMode = Play::ENV_OFF;               // unless a check is about envelopes
		for (int c = 0; c < 16; c++) { m->inputs[Play::GATE_INPUT].voltages[c] = 0.f; m->inputs[Play::VOCT_INPUT].voltages[c] = 0.f; m->inputs[Play::VEL_INPUT].voltages[c] = 100.f / 12.7f; }
	}
	~Rig() { delete m; }
	void load(const std::string& p) { m->loadInstrument(p); wait(); }
	void wait() { if (m->loader.joinable()) m->loader.join(); m->loaderRun = false; }
	void run(int n, std::vector<float>* out = nullptr) {
		for (int i = 0; i < n; i++) { m->process(a); a.frame++; if (out) { out->push_back(m->outputs[0].getVoltage()); out->push_back(m->outputs[1].getVoltage()); } }
	}
	// one note, its settled level on both sides, then let go and left to finish
	std::pair<float, float> level(int vel, int note = 60) {
		m->inputs[Play::VEL_INPUT].voltages[0] = vel / 12.7f;
		m->inputs[Play::VOCT_INPUT].voltages[0] = (note - 60) / 12.f;
		m->inputs[Play::GATE_INPUT].voltages[0] = 10.f;
		run(2400);
		std::pair<float, float> r(m->outputs[0].getVoltage() / 5.f, m->outputs[1].getVoltage() / 5.f);
		m->inputs[Play::GATE_INPUT].voltages[0] = 0.f;
		run(14400);
		return r;
	}
	int active() { int n = 0; for (auto& v : m->voices) n += v.active; return n; }
};

int main(int argc, char** argv) {
	if (argc < 2 || !system::isDirectory(argv[1])) { printf("usage: play-module-harness <an empty scratch folder>\n"); return 2; }
	std::string D = argv[1];
	rack::logger::init();
	rack::random::init();
	contextSet(new Context);
	APP->engine = new rack::engine::Engine;
	APP->engine->setSampleRate(SR);
	APP->patch = new rack::patch::Manager;
	APP->patch->autosavePath = system::join(D, "autosave-a");      // never the real one
	std::string L = system::join(D, "library/Samples");
	system::createDirectories(L);
	std::string lib = system::join(D, "library");
	put(L + "/a.wav", wav(dc(8000))); put(L + "/b.wav", wav(dc(16000))); put(L + "/c.wav", wav(dc(24000)));
	const float A = 8000.f / 32768.f, B = 16000.f / 32768.f, C = 24000.f / 32768.f;
	auto near = [](float x, float y, float t = 0.002f) { return std::fabs(x - y) < t; };

	printf("regions together\n");
	{
		put(lib + "/stack.sfz", "<global>amp_veltrack=0\n<region>sample=Samples\\a.wav pan=-100\n<region>sample=Samples/b.wav pan=100\n");
		Rig r; r.load(lib + "/stack.sfz");
		for (int k = 0; k < 2; k++) {
			auto v = r.level(100);
			check(near(v.first, A * 1.41421f) && near(v.second, B * 1.41421f), string::f("hit %d: both regions, hard left and hard right (%.3f %.3f)", k + 1, v.first, v.second));
		}
	}
	printf("amp_veltrack when the file gives none (issue #23)\n");
	{
		put(lib + "/nvt.sfz", "<region>sample=Samples/a.wav\n");
		put(lib + "/nvt-old.sfz", "// Generated by Signal Function Set Record\n<region>sample=Samples/a.wav\n");
		put(lib + "/vt100.sfz", "<region>sample=Samples/a.wav amp_veltrack=100\n");
		Rig r; r.load(lib + "/nvt.sfz");
		Rig e; e.load(lib + "/vt100.sfz");
		float full = r.level(127).first, a64 = r.level(64).first, e64 = e.level(64).first, x = 64.f / 127.f;
		check(full > 0.01f && near(a64, e64) && near(a64, full * x * x), string::f("plays as amp_veltrack=100, a square law (%.4f %.4f of %.4f)", a64, e64, full));
		Rig o; o.load(lib + "/nvt-old.sfz");
		check(near(o.level(64).first, full * x), "Record's files from before format 2 stay linear");
		json_t* old = json_object(); json_object_set_new(old, "envMode", json_integer(0));
		Rig p; p.m->dataFromJson(old); json_decref(old);
		p.load(lib + "/nvt.sfz");
		check(!p.m->velSpec && near(p.level(64).first, full * x), "a patch from before stays linear");
		json_t* j = r.m->dataToJson(); Rig n; n.m->velSpec = false; n.m->dataFromJson(j); json_decref(j);
		check(n.m->velSpec, "and a new one saves the setting");
	}
	printf("one output channel per GATE channel (issue #22)\n");
	{
		put(lib + "/po.sfz", "<global>amp_veltrack=0\n<region>sample=Samples/b.wav pan=-100\n");
		auto two = [&](Rig& r) {
			r.m->inputs[Play::GATE_INPUT].channels = r.m->inputs[Play::VOCT_INPUT].channels = 2;
			r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f;
			r.run(2400);
			r.m->inputs[Play::GATE_INPUT].voltages[1] = 10.f;
			r.run(2400);
		};
		Rig mix; mix.load(lib + "/po.sfz"); two(mix);
		Rig r; r.load(lib + "/po.sfz"); r.m->polyOut = true; two(r);
		Output& L = r.m->outputs[Play::L_OUTPUT];
		float m0 = mix.m->outputs[Play::L_OUTPUT].getVoltage();
		check(mix.m->outputs[Play::L_OUTPUT].getChannels() == 1, "off: the mix, one channel");
		check(L.getChannels() == 2 && near(L.getVoltage(0), L.getVoltage(1)) && near(L.getVoltage(0) + L.getVoltage(1), m0, 0.01f),
			string::f("on: two channels, one note each, summing to the mix (%.3f + %.3f = %.3f)", L.getVoltage(0), L.getVoltage(1), m0));
		check(near(r.m->outputs[Play::R_OUTPUT].getVoltage(0), 0.f), "and each keeps its own pan");
		r.m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; r.run(9600);        // past the release, and the 16000-frame sample still plays on channel 2
		check(std::fabs(L.getVoltage(0)) < 0.01f && L.getVoltage(1) > 0.1f, string::f("a released note leaves only its own channel (%.3f %.3f, %d voices)", L.getVoltage(0), L.getVoltage(1), r.active()));
		json_t* j = r.m->dataToJson(); Rig n; n.m->dataFromJson(j); json_decref(j);
		check(n.m->polyOut, "saved with the patch");
	}
	printf("velocity crossfades\n");
	for (int curve = 0; curve < 2; curve++) {
		std::string cv = curve ? " xf_velcurve=gain" : "";
		put(lib + "/xf.sfz", "<group>amp_veltrack=0" + cv + "\n<region>sample=Samples/a.wav xfout_lovel=20 xfout_hivel=100\n<region>sample=Samples/c.wav xfin_lovel=20 xfin_hivel=100\n");
		Rig r; r.load(lib + "/xf.sfz");
		bool ok = true; float worst = 0.f;
		for (int vel = 1; vel <= 127; vel += 3) {
			float t = clamp((vel - 20) / 80.f, 0.f, 1.f);
			float want = curve ? A * (1 - t) + C * t : A * std::sqrt(1 - t) + C * std::sqrt(t);
			float got = r.level(vel).first;
			worst = std::max(worst, std::fabs(got - want)); ok = ok && near(got, want);
		}
		check(ok, string::f("%s curve at every velocity (worst error %.5f)", curve ? "gain" : "power (the default)", worst));
	}
	{
		put(lib + "/xfk.sfz", "<group>amp_veltrack=0 pitch_keytrack=0 xf_keycurve=gain\n<region>sample=Samples/a.wav xfout_lokey=c3 xfout_hikey=c5\n<region>sample=Samples/c.wav xfin_lokey=c3 xfin_hikey=c5\n");
		Rig r; r.load(lib + "/xfk.sfz");
		check(near(r.level(100, 48).first, A) && near(r.level(100, 60).first, 0.5f * (A + C)) && near(r.level(100, 72).first, C), "and across the keys (xfin_lokey...)");
	}
	printf("turns\n");
	{
		put(lib + "/rr.sfz", "<group>amp_veltrack=0 seq_length=3\n<region>seq_position=1 sample=Samples/a.wav\n<region>seq_position=2 sample=Samples/b.wav\n<region>seq_position=3 sample=Samples/c.wav\n"
		                     "<group>amp_veltrack=0\n<region>sample=Samples/a.wav volume=-6.0206\n");
		Rig r; r.load(lib + "/rr.sfz");
		float w[3] = {A, B, C}; bool ok = true;
		for (int k = 0; k < 7; k++) ok = ok && near(r.level(100).first, w[k % 3] + 0.5f * A);
		check(ok, "a round robin takes turns 1 2 3 1 2 3 1 under a layer that always plays");
		put(lib + "/rrmiss.sfz", "<group>amp_veltrack=0 seq_length=3\n<region>seq_position=1 sample=Samples/a.wav\n<region>seq_position=2 sample=Samples/gone.wav\n<region>seq_position=3 sample=Samples/c.wav\n");
		Rig q; q.load(lib + "/rrmiss.sfz"); ok = true; float wm[3] = {A, C, C};
		for (int k = 0; k < 6; k++) ok = ok && near(q.level(100).first, wm[k % 3]);
		check(ok, "a missing take is covered by the next one, not by silence");
		put(lib + "/rand.sfz", "<group>amp_veltrack=0\n<region>hirand=0.25 sample=Samples/a.wav\n<region>lorand=0.25 sample=Samples/c.wav\n");
		Rig p; p.load(lib + "/rand.sfz"); int na = 0, nc = 0, other = 0;
		for (int k = 0; k < 400; k++) { float v = p.level(100).first; if (near(v, A)) na++; else if (near(v, C)) nc++; else other++; }
		check(other == 0 && na > 65 && na < 135, string::f("lorand/hirand: one region a note, %d%% / %d%% of them", na / 4, nc / 4));
	}
	{
		put(lib + "/r.dspreset", "<DecentSampler><groups seqMode=\"random\" ampVelTrack=\"0\" rootNote=\"60\" loNote=\"0\" hiNote=\"127\"><group tags=\"near\"><sample path=\"Samples/a.wav\" seqPosition=\"1\"/><sample path=\"Samples/b.wav\" seqPosition=\"2\"/><sample path=\"Samples/c.wav\" seqPosition=\"3\"/></group>"
		    "<group tags=\"far\"><sample path=\"Samples/a.wav\" seqPosition=\"1\"/><sample path=\"Samples/b.wav\" seqPosition=\"2\"/><sample path=\"Samples/c.wav\" seqPosition=\"3\"/></group></groups></DecentSampler>");
		Rig r; r.load(lib + "/r.dspreset"); bool two = true, again = false; float last = 0.f;
		for (int k = 0; k < 200; k++) { float v = r.level(100).first; two = two && (near(v, 2 * A) || near(v, 2 * B) || near(v, 2 * C)); if (near(v, last)) again = true; last = v; }
		check(two && !again, "DecentSampler random: both mics play the same take, never the same one twice running");
		put(lib + "/ui.dspreset", "<DecentSampler><ui><tab><labeled-knob value=\"0.5\" minValue=\"0\" maxValue=\"1\"><binding type=\"amp\" level=\"tag\" identifier=\"x\" parameter=\"AMP_VOLUME\"/></labeled-knob>"
		    "<menu value=\"2\"><option name=\"1\"><binding type=\"general\" level=\"group\" position=\"1\" parameter=\"ENABLED\" translation=\"fixed_value\" translationValue=\"true\"/></option>"
		    "<option name=\"2\"><binding type=\"general\" level=\"group\" position=\"1\" parameter=\"ENABLED\" translation=\"fixed_value\" translationValue=\"false\"/></option></menu></tab></ui>"
		    "<groups ampVelTrack=\"0\" rootNote=\"60\" loNote=\"0\" hiNote=\"127\"><group tags=\"x\"><sample path=\"Samples/a.wav\"/></group><group><sample path=\"Samples/c.wav\"/></group></groups></DecentSampler>");
		Rig q; q.load(lib + "/ui.dspreset");
		check(near(q.level(100).first, 0.5f * A), "a preset plays with its knobs and menus where it opens");
		put(lib + "/zero.dspreset", "<DecentSampler><groups ampVelTrack=\"0\" rootNote=\"60\" loNote=\"0\" hiNote=\"127\"><group volume=\"0\"><sample path=\"Samples/c.wav\"/></group><group volume=\"0.5\"><sample path=\"Samples/a.wav\"/></group></groups></DecentSampler>");
		Rig z; z.load(lib + "/zero.dspreset");
		check(near(z.level(100).first, 0.5f * A), "a group at volume=\"0\" is silent");
	}
	printf("what is dropped\n");
	{
		put(lib + "/cc.sfz", "<control>set_cc20=127\n<global>amp_veltrack=0\n<region>sample=Samples/a.wav\n<region>sample=Samples/c.wav locc64=64\n<region>sample=Samples/c.wav hicc20=10\n"
		    "<region>sample=Samples/c.wav xfin_locc1=0 xfin_hicc1=127\n<region>sample=Samples/c.wav amplitude_oncc1=100\n<region>sample=Samples/c.wav on_locc64=127\n<region>sample=Samples/c.wav trigger=release\n<region>sample=Samples/c.wav end=-1\n"
		    "<master>sw_last=24\n<region>sample=Samples/b.wav\n<master>sw_last=25\n<region>sample=Samples/c.wav\n");
		Rig r; r.load(lib + "/cc.sfz");
		check(near(r.level(100).first, A + B), "regions waiting on a pedal, a controller, a release or another keyswitch stay silent");
	}
	printf("voices\n");
	{
		std::string s = "<global>amp_veltrack=0 loop_mode=loop_continuous ampeg_release=20\n";
		for (int i = 0; i < 5; i++) s += "<region>sample=Samples/a.wav volume=-40\n";
		put(lib + "/five.sfz", s);
		Rig r; r.load(lib + "/five.sfz"); r.m->envMode = Play::ENV_SFZ; r.m->envExact = false;
		bool whole = true;
		for (int k = 0; k < 40; k++) {
			int c = k % 12;
			r.m->inputs[Play::GATE_INPUT].voltages[c] = 0.f; r.run(8);
			r.m->inputs[Play::GATE_INPUT].voltages[c] = 10.f; r.run(8);
			std::map<uint32_t, int> n; for (auto& v : r.m->voices) if (v.active) n[v.id]++;
			for (auto& q : n) whole = whole && q.second == 5;
		}
		int held = 0; for (auto& v : r.m->voices) held += v.active && v.held;
		check(whole && r.active() == 60 && held == 60, string::f("five layers a note: notes give way whole, the released ones first (%d voices, %d held)", r.active(), held));
		auto t0 = std::chrono::steady_clock::now(); r.run(480000);
		double pc = 100.0 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / 10.0;
		#if defined(__has_feature) && (__has_feature(address_sanitizer) || __has_feature(thread_sanitizer))
		pc = 0.0;                                 // a sanitizer's own cost
#endif
		check(pc < 5.0, string::f("60 voices sounding: %.2f%% of a core", pc));
	}
	printf("samples inside the .sfz\n");
	{
		std::vector<int16_t> d(60000); uint32_t x = 1; for (auto& q : d) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; q = (int16_t)(x >> 16); }
		std::string w = wav(d), e = encode(w);
		put(L + "/noise.wav", w);
		check(e.compare(0, 4, "|spp") == 0, "a WAV's header encodes as the spec says (|spp)");
		check(e.find(' ') != std::string::npos && e.find('<') != std::string::npos && e.find("//") != std::string::npos, "this one's data contains spaces, '<' and \"//\"");
		std::string broken; for (size_t i = 0; i < e.size(); i++) { broken += e[i]; if (i % 997 == 0 && e[i] != 0x3D && i + 1 < e.size()) broken += "\r\n"; }
		put(lib + "/file.sfz", "<region> sample=Samples/noise.wav\n");
		put(lib + "/embed.sfz", "// a <sample> in a comment\n<region> sample=My Noise.wav amp_veltrack=0\n<sample> name=my noise.wav data=" + broken + "\n<region> sample=two.wav key=100 amp_veltrack=0\n<sample>name=two.wav\ndata=" + encode(wav(dc(16000))));
		Rig f, g; f.load(lib + "/file.sfz"); g.load(lib + "/embed.sfz");
		bool got = g.m->instruments.size() == 1 && g.m->instruments[0].regions.size() == 2;
		check(got && g.m->instruments[0].regions[0].L == f.m->instruments[0].regions[0].L, "it decodes to exactly the samples of the file");
		check(got && g.m->instruments[0].regions[1].loaded && near(g.level(100, 100).first, B, 0.5f), "and so does a second one after it");
		g.level(100, 60);
	}
	printf("split files\n");
	{
		system::createDirectories(lib + "/split/data/deep");
		put(lib + "/split/main.sfz", "#define $LOW c3\n/* a block\n <region> sample=no.wav */\n#include \"data/head.txt\"\n#define $EXT wav\n#define $NAME a\n<group>key=$LOW #include \"data/one.txt\"\n#define $NAME b\n<group>key=c4\n#include \"data\\one.txt\"\n<group>key=c5 #include \"data/deep.txt\"\n#include \"data/self.txt\"\n");
		put(lib + "/split/data/head.txt", "<control>default_path=../Samples/\n<global>amp_veltrack=0");
		put(lib + "/split/data/one.txt", "<region>sample=$NAME.$EXT volume=-$NAMEDB");
		put(lib + "/split/data/deep.txt", "#define $V 64\n#include \"data/deep/leaf.txt\"");      // from the main file's folder
		put(lib + "/split/data/deep/leaf.txt", "<region>sample=c.$EXT locc$V=0 hicc$V=10 // $V is the pedal\n");
		put(lib + "/split/data/self.txt", "#include \"data/self.txt\"\n");
		Rig r; r.load(lib + "/split/main.sfz");
		check(near(r.level(100, 48).first, A) && near(r.level(100, 60).first, B) && near(r.level(100, 72).first, C),
			"#include, nested, counted from the main file; #define, redefined between two uses; a file that includes itself ends");
	}
	printf("one shots and cutting off\n");
	{
		put(lib + "/os.sfz", "<global>amp_veltrack=0\n<region>sample=Samples/a.wav key=60 loop_mode=one_shot\n<region>sample=Samples/a.wav key=62 loop_mode=no_loop\n");
		Rig r; r.load(lib + "/os.sfz");
		auto after = [&](int note) { r.m->inputs[Play::VOCT_INPUT].voltages[0] = (note - 60) / 12.f; r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(48); r.m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; r.run(24000); return r.m->outputs[0].getVoltage() / 5.f; };
		check(near(after(60), A) && after(62) == 0.f, "one_shot plays on after a 1 ms trigger; no_loop stops");
		put(lib + "/hat.sfz", "<global>amp_veltrack=0 loop_mode=one_shot\n<region>sample=Samples/c.wav key=60 group=1 off_by=2\n<region>sample=Samples/c.wav key=61 group=1 off_by=2 off_mode=normal ampeg_release=0.5\n<region>sample=Samples/a.wav key=62 group=2\n<region>sample=*silence key=63 group=2\n<region>sample=Samples/c.wav key=64 group=1 off_by=2 end=-1\n");
		for (int which = 0; which < 4; which++) {
			Rig q; q.load(lib + "/hat.sfz"); q.m->envMode = Play::ENV_SFZ;
			int open = which == 2 ? 61 : 60, shut = which == 1 ? 63 : 62;
			auto trig = [&](int c, int note) { q.m->inputs[Play::VOCT_INPUT].voltages[c] = (note - 60) / 12.f; q.m->inputs[Play::GATE_INPUT].voltages[c] = 10.f; q.run(48); q.m->inputs[Play::GATE_INPUT].voltages[c] = 0.f; };
			trig(0, open); q.run(4800);
			float before = q.m->outputs[0].getVoltage() / 5.f;
			trig(1, which == 3 ? 60 : shut); q.run(480);
			float v = q.m->outputs[0].getVoltage() / 5.f;
			if (which == 0) check(near(before, C) && near(v, A), "a closed hat cuts the open one off within 10 ms");
			if (which == 1) check(near(v, 0.f), "so does a silent region in the same group");
			if (which == 2) check(v > A + 0.3f * C && v < A + C, "off_mode=normal: it dies away by its own release instead");
			if (which == 3) check(near(v, 2 * C, 0.01f), "and a hit in another group leaves it ringing");
		}
	}
	printf("velocity curves\n");
	{
		put(lib + "/vc.sfz", "<region>sample=Samples/c.wav key=60 amp_velcurve_1=0.5\n<region>sample=Samples/c.wav key=62 hivel=63 amp_velcurve_63=1\n<region>sample=Samples/c.wav key=64 amp_velcurve_1=0.5 amp_veltrack=50\n");
		Rig r; r.load(lib + "/vc.sfz");
		check(near(r.level(1).first, 0.5f * C) && near(r.level(127).first, C) && near(r.level(64).first, 0.75f * C), "amp_velcurve_1=0.5: half at velocity 1, full at 127, a straight line between");
		check(near(r.level(63, 62).first, C) && near(r.level(21, 62).first, C / 3.f), "a layer at full level at the top of its range");
		check(near(r.level(1, 64).first, 0.75f * C), "amp_veltrack=50 applies half of it");
	}
	printf("loops\n");
	{
		// 100 frames a cycle: one frame too many or too few is 17 cents
		put(L + "/cycle.wav", wavLoop(sine(480, 2000), 1000, 1099));
		put(L + "/whole.wav", wav(sine(480, 4800)));
		put(lib + "/loop.sfz", "<global>amp_veltrack=0\n<region>sample=Samples/cycle.wav key=60\n<region>sample=Samples/cycle.wav key=61 pitch_keycenter=61 loop_mode=no_loop\n<region>sample=Samples/whole.wav key=62 pitch_keycenter=62 loop_mode=loop_continuous\n"
		    "<region>sample=Samples/whole.wav key=63 pitch_keycenter=63 loop_mode=loop_sustain loop_start=1000 loop_end=1099\n");
		auto hold = [&](int note, int n) { Rig r; r.load(lib + "/loop.sfz"); std::vector<float> o; r.m->inputs[Play::VOCT_INPUT].voltages[0] = (note - 60) / 12.f; r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(n, &o); return o; };
		auto step = [](const std::vector<float>& o, size_t from) { float m = 0; for (size_t i = from; i < o.size() / 2; i++) m = std::max(m, std::fabs(o[2 * i] - o[2 * i - 2])); return m; };
		std::vector<float> o = hold(60, 48000);
		float smooth = (float)(12000.0 / 32768 * 5 * 2 * M_PI * 480 / 48000) * 1.01f;
		check(std::fabs(freq(o, 24000) - 480) < 0.02 && step(o, 3000) < smooth, string::f("the WAV's own loop is used, in tune (%.3f Hz) and without a step", freq(o, 24000)));
		o = hold(61, 48000); check(o.back() == 0.f, "unless the instrument says no_loop");
		o = hold(62, 48000); check(std::fabs(freq(o, 24000) - 480) < 0.02 && step(o, 3000) < smooth, "loop_mode with no points anywhere loops the whole file, and keeps going");
		o = hold(63, 48000); check(std::fabs(freq(o, 24000) - 480) < 0.02 && step(o, 3000) < smooth, "loop_end is the last frame played, as the format says");
		// the same loop as Record used to write it, one past
		put(lib + "/rec.sfz", "// Generated by Signal Function Set — Record\n<group>\namp_veltrack=0\nloop_mode=loop_continuous\n<region> sample=Samples/whole.wav loop_start=1000 loop_end=1100\n");
		{ Rig r; r.load(lib + "/rec.sfz"); std::vector<float> q; r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(48000, &q); check(std::fabs(freq(q, 24000) - 480) < 0.02, "an instrument Record made before still loops where it did"); }
		put(lib + "/recos.sfz", "// Generated by Signal Function Set — Record\n<group>\namp_veltrack=0\nloop_mode=one_shot\n<region> sample=Samples/a.wav\n");
		{ Rig r; r.load(lib + "/recos.sfz"); r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(480); r.m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; r.run(24000); check(r.active() == 0, "and one without loops still stops with its gate"); }

		// a loop that does not meet itself: noise, and a tone cut mid-cycle
		std::vector<int16_t> nz(96000); uint32_t x = 7; for (auto& q : nz) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; q = (int16_t)((int)(x >> 17) - 16384) / 2; }
		put(L + "/nz.wav", wav(nz)); put(L + "/tone.wav", wav(sine(441.3, 96000)));
		for (int k = 0; k < 2; k++) for (int xf = 0; xf < 2; xf++) {
			put(lib + "/xl.sfz", string::f("<region>amp_veltrack=0 sample=Samples/%s.wav loop_mode=loop_continuous loop_start=30000 loop_end=69972%s\n", k ? "tone" : "nz", xf ? " loop_crossfade=0.2" : ""));
			Rig r; r.load(lib + "/xl.sfz"); std::vector<float> q; r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(160000, &q);
			auto rms = [&](size_t a, size_t b) { double e = 0; for (size_t i = a; i < b; i++) e += q[2 * i] * q[2 * i]; return std::sqrt(e / (b - a)); };
			double lo = 1e9, hi = 0, ref = rms(5000, 55000);
			for (size_t a = 58000; a < 72000; a += 1000) { double v = rms(a, a + 2000); lo = std::min(lo, v); hi = std::max(hi, v); }
			float st = 0; for (size_t i = 69950; i < 69990; i++) st = std::max(st, std::fabs(q[2 * i] - q[2 * i - 2]));
			if (k == 1 && !xf) check(st > 2.f, string::f("a tone looped mid-cycle steps by %.2f V with no crossfade", st));
			if (k == 1 && xf) check(st < 0.12f, string::f("loop_crossfade removes the step (%.3f V, the tone's own slope)", st));
			if (k == 0 && xf) check(lo > 0.9 * ref && hi < 1.1 * ref, string::f("and holds the level of noise through the fade (%.2f to %.2f of it)", lo / ref, hi / ref));
		}
		// let go inside the fade of a sustain loop: it goes round once and then plays the tail
		put(lib + "/xs.sfz", "<region>amp_veltrack=0 ampeg_release=50 sample=Samples/tone.wav loop_mode=loop_sustain loop_start=30000 loop_end=70011 loop_crossfade=0.2\n");
		{ Rig r; r.load(lib + "/xs.sfz"); r.m->envMode = Play::ENV_SFZ; std::vector<float> q; r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(65000, &q); r.m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; r.run(60000, &q);
		  check(step(q, 100) < 0.13f && r.m->voices[0].active && r.m->voices[0].pos > 70100, "let go inside the fade, it goes round once more and into the tail, with no click"); }
	}
	printf("the instrument's own envelope\n");
	{
		put(lib + "/env.sfz", "<region>amp_veltrack=0 sample=Samples/c.wav loop_mode=loop_continuous ampeg_delay=0.1 ampeg_attack=0.2 ampeg_hold=0.1 ampeg_decay=0.4 ampeg_sustain=50 ampeg_release=0.3\n");
		Rig r; r.load(lib + "/env.sfz"); r.m->envMode = Play().envMode; std::vector<float> q;
		check(Play().envMode == Play::ENV_SFZ, "is what a new module uses");
		r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(48000, &q); r.m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; r.run(24000, &q);
		auto at = [&](double t) { return q[2 * (size_t)(t * 48000)] / 5.f / C; };
		check(at(0.09) == 0.f && near(at(0.2), 0.5f, 0.01f) && near(at(0.31), 1.f, 0.01f) && near(at(0.39), 1.f, 0.01f), "delay, a straight attack, hold");
		check(near(at(0.6), 0.5f, 0.01f) && near(at(0.42), std::exp(-8 * 0.02f / 0.4f), 0.01f) && near(at(0.95), 0.5f, 0.01f), "decay to the sustain level");
		check(near(at(1.15), 0.5f * std::exp(-4.f), 0.01f) && std::fabs(at(1.3)) < 0.001f && r.active() == 0, "a 0.3 s release is over in 0.3 s");
	}
	printf("V/OCT under a held note\n");
	{
		put(L + "/t.wav", wav(sine(480, 240000)));
		put(lib + "/v.sfz", "<global>amp_veltrack=0\n<region>sample=Samples/t.wav hikey=80\n<region>sample=Samples/t.wav lokey=81 pitch_keytrack=0\n");
		Rig r; r.load(lib + "/v.sfz");
		auto play = [&](Rig& r, float v) { std::vector<float> q; r.m->inputs[Play::VOCT_INPUT].voltages[0] = v; r.run(9600, &q); return freq(q, 4800); };
		r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f;
		double f0 = play(r, 0.5f / 12.f), f1 = play(r, 3.3f / 12.f), f2 = play(r, -1.f);
		check(std::fabs(1200 * std::log2(f0 / 480) - 50) < 0.5 && std::fabs(1200 * std::log2(f1 / 480) - 330) < 0.5 && std::fabs(f2 - 240) < 0.2, string::f("it follows: +50, +330 and -1200 cents (%.1f %.1f %.1f)", 1200 * std::log2(f0 / 480), 1200 * std::log2(f1 / 480), 1200 * std::log2(f2 / 480)));
		r.m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; r.m->inputs[Play::VOCT_INPUT].voltages[0] = 2.f;
		{ std::vector<float> q; r.run(1200, &q); check(std::fabs(freq(q, 0) - 240) < 2, "but not after the gate has fallen"); }
		r.run(48000); r.m->inputs[Play::VOCT_INPUT].voltages[0] = 24.f / 12.f; r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(4800);
		check(std::fabs(play(r, 25.5f / 12.f) - 480) < 0.1, "a drum with pitch_keytrack=0 stays at its pitch");
		Rig o; o.load(lib + "/v.sfz"); o.m->followPitch = false; o.m->inputs[Play::VOCT_INPUT].voltages[0] = 0.4f / 12.f; o.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f;
		check(std::fabs(play(o, 0.4f / 12.f) - 480) < 0.1 && std::fabs(play(o, 1.f) - 480) < 0.1, "off: rounded to a semitone and read once");
		json_t* old = json_object(); json_object_set_new(old, "envMode", json_integer(1));
		Rig p; p.m->dataFromJson(old); check(!p.m->followPitch && !p.m->envExact && p.m->envMode == 1, "a patch from before keeps both as they were"); json_decref(old);
		Rig n; json_t* j = n.m->dataToJson(); Rig n2; n2.m->followPitch = n2.m->envExact = false; n2.m->dataFromJson(j); check(n2.m->followPitch && n2.m->envExact, "and a new one saves them"); json_decref(j);
	}
	printf("controls\n");
	{
		// two layers the mod wheel fades between, and a bow knob with a name and a curve
		put(lib + "/ctl.sfz", "<control>\nset_cc1=0\nset_cc21=127\nlabel_cc21=Bow noise\nlabel_cc99=Does nothing\n<curve>curve_index=9 v000=0 v064=0.25 v127=1\n"
			"<group>amp_veltrack=0 xf_cccurve=gain loop_mode=loop_continuous\n"
			"<region>sample=Samples/a.wav xfout_locc1=0 xfout_hicc1=127\n<region>sample=Samples/c.wav xfin_locc1=0 xfin_hicc1=127\n"
			"<region>sample=Samples/b.wav amplitude_oncc21=100 amplitude_curvecc21=9 pan_oncc10=0\n");
		Rig r; r.load(lib + "/ctl.sfz");
		Play* m = r.m; Instrument& in = m->instruments[0];
		check(in.ctls.size() == 3 && in.ctls[0].name == "Bow noise" && in.ctls[1].name == "Mod wheel", "the controls that do something are listed, by the file's names or the usual ones");
		check(in.assign[0] == 1 && in.assign[1] == 0, "the mod wheel is on CTRL A, the next on CTRL B");
		r.run(1);
		check(m->params[Play::CTLA_PARAM].getValue() == 0.f && m->params[Play::CTLB_PARAM].getValue() == 1.f, "and the knobs stand where the file starts them");
		check(near(r.level(100).first, A + B), "which is what it plays");
		// a held note
		m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(4800);
		std::vector<float> st;
		m->params[Play::CTLA_PARAM].setValue(1.f); r.run(4800, &st);
		float step = 0; for (size_t i = 2; i < st.size(); i += 2) step = std::max(step, std::fabs(st[i] - st[i - 2]));
		check(near(st[st.size() - 2] / 5.f, C + B, 0.004f), "turning CTRL A under a held note brings in the layer that was silent");
		check(step < 0.02f, string::f("without a step (largest %.4f V)", step));
		m->params[Play::CTLB_PARAM].setValue(0.5f); r.run(4800);
		check(near(m->outputs[0].getVoltage() / 5.f, C + B * (0.25f * 0.5f * 127.f / 64.f), 0.004f), "a <curve> shapes CTRL B");
		m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; r.run(9600);
		// the CV, one per channel
		m->params[Play::CTLA_PARAM].setValue(0.f); m->params[Play::CTLB_PARAM].setValue(0.f);
		m->inputs[Play::CTLA_INPUT].channels = 2; m->inputs[Play::CTLA_INPUT].voltages[0] = 0.f; m->inputs[Play::CTLA_INPUT].voltages[1] = 10.f;
		for (int c = 0; c < 2; c++) m->inputs[Play::GATE_INPUT].voltages[c] = 10.f;
		r.run(4800);
		float g[2] = {0, 0};
		for (auto& v : m->voices) if (v.active && v.reg == 1) g[v.chan] = v.mG;
		check(near(g[0], 0.f) && near(g[1], 1.f), "a polyphonic CV gives each note its own position, 10 V the whole travel");
		for (int c = 0; c < 2; c++) m->inputs[Play::GATE_INPUT].voltages[c] = 0.f;
		m->inputs[Play::CTLA_INPUT].channels = 0; r.run(9600);
		// saved, and back
		m->params[Play::CTLA_PARAM].setValue(0.25f); r.run(1);
		m->assignCtl(0, 1, -1); m->setCtl(0, 0, 0.75f); r.run(1);
		check(m->params[Play::CTLA_PARAM].getValue() == 0.25f && near(in.ctls[0].val, 0.75f), "a control taken off the panel keeps its value, and the menu moves it");
		json_t* j = m->dataToJson();
		Rig q; q.m->dataFromJson(j); q.wait(); q.run(1);
		Instrument& k = q.m->instruments[0];
		check(near(k.ctls[1].val, 0.25f) && near(k.ctls[0].val, 0.75f) && k.assign[0] == 1 && k.assign[1] == -1 && near(q.m->params[Play::CTLA_PARAM].getValue(), 0.25f), "the patch keeps the values and what is on the panel");
		json_decref(j);
		m->resetCtls(0); r.run(1);
		check(near(in.ctls[0].val, 1.f) && near(m->params[Play::CTLA_PARAM].getValue(), 0.f), "and they go back to where the file starts them");
		// a second instrument has its own
		put(lib + "/ctl2.sfz", "<control>set_cc1=127\n<region>amp_veltrack=0 sample=Samples/a.wav amplitude_oncc1=100\n");
		r.load(lib + "/ctl2.sfz"); m->params[Play::CTLA_PARAM].setValue(0.f); r.run(1);
		m->params[Play::INSTR_PARAM].setValue(1.f); r.run(2);
		float there = m->params[Play::CTLA_PARAM].getValue(); m->params[Play::CTLA_PARAM].setValue(0.5f); r.run(1);
		m->params[Play::INSTR_PARAM].setValue(0.f); r.run(2);
		check(near(there, 1.f) && near(m->params[Play::CTLA_PARAM].getValue(), 0.f) && near(m->instruments[1].ctls[0].val, 0.5f), "each instrument keeps its own positions on the knobs");
	}
	{
		// conditions, envelope and tuning
		put(lib + "/ctl3.sfz", "<global>amp_veltrack=0\n<region>sample=Samples/a.wav hicc64=63\n<region>sample=Samples/b.wav locc64=64\n");
		Rig r; r.load(lib + "/ctl3.sfz"); Play* m = r.m;
		float up = r.level(100).first; m->params[Play::CTLA_PARAM].setValue(1.f); float down = r.level(100).first;
		check(near(up, A) && near(down, B), "locc and hicc choose between samples, here by the pedal");
		put(L + "/tone2.wav", wav(sine(480, 96000)));
		put(lib + "/ctl4.sfz", "<region>sample=Samples/tone2.wav loop_mode=loop_continuous loop_start=0 loop_end=95999 tune_oncc20=1200 ampeg_release=0.05 ampeg_release_oncc21=2\n");
		Rig q; q.load(lib + "/ctl4.sfz"); q.m->envMode = Play::ENV_SFZ;
		q.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; q.run(2400);
		q.m->params[Play::CTLA_PARAM].setValue(1.f); std::vector<float> st; q.run(24000, &st);
		check(std::fabs(freq(st, 9600) - 960) < 0.5, string::f("tune_oncc moves a held note (%.1f Hz from 480)", freq(st, 9600)));
		q.m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; q.run(4800); int a0 = q.active();
		q.m->params[Play::CTLB_PARAM].setValue(1.f);
		q.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; q.run(2400); q.m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; q.run(48000);
		check(a0 == 0 && q.active() == 1, "ampeg_release_oncc lengthens the release of the next note");
	}
	printf("articulations\n");
	{
		put(lib + "/ks.sfz", "<global>amp_veltrack=0 lokey=48 hikey=84 sw_lokey=24 sw_hikey=26 sw_default=25\n"
			"<group>sw_last=24 sw_label=Long bow\n<region>sample=Samples/a.wav\n<group>sw_last=25 sw_label=Plucked\n<region>sample=Samples/b.wav\n<group>sw_last=26\n<region>sample=Samples/c.wav\n");
		Rig r; r.load(lib + "/ks.sfz"); Play* m = r.m; Instrument& in = m->instruments[0];
		const PlayCtl& art = in.ctls[in.swCtl];
		check(art.opts.size() == 3 && art.opts[0] == "Long bow" && art.opts[2] == "D1" && art.option(art.val) == 1, "named by sw_label or the key, starting on sw_default");
		check(near(r.level(100).first, B) && !in.regions[0].loaded && in.regions[1].loaded, "only the one that is on has been read");
		r.level(100, 24); m->loadService(); r.wait();
		check(art.option(art.val) == 0 && near(r.level(100).first, A), "the key switches it, and its samples are read then");
		m->setCtl(0, in.swCtl, art.ofOption(2)); m->loadService(); r.wait();
		check(near(r.level(100).first, C), "so does the menu");
		m->assignCtl(0, 0, in.swCtl); m->loadService(); r.wait(); r.run(1);
		m->inputs[Play::CTLA_INPUT].channels = 1;
		m->params[Play::CTLA_PARAM].setValue(0.f);
		float v[3]; for (int k = 0; k < 3; k++) { m->inputs[Play::CTLA_INPUT].voltages[0] = k * 5.f; v[k] = r.level(100).first; }
		check(near(v[0], A) && near(v[1], B) && near(v[2], C), "and on CTRL A a CV picks one per note");
	}
	printf("DecentSampler's own controls\n");
	{
		system::createDirectories(D + "/dsc");
		put(D + "/dsc/w.wav", wav(dc(8000))); put(D + "/dsc/x.wav", wav(dc(16000)));
		put(D + "/dsc/p.dspreset", "<DecentSampler><ui><tab>"
			"<labeled-knob label=\"V\" parameterName=\"Air\" minValue=\"0\" maxValue=\"2\" value=\"0\"><binding type=\"amp\" level=\"tag\" identifier=\"air\" parameter=\"AMP_VOLUME\"/></labeled-knob>"
			"<labeled-knob label=\"Release\" minValue=\"0.1\" maxValue=\"4.1\" value=\"0.1\"><binding type=\"amp\" level=\"instrument\" position=\"0\" parameter=\"ENV_RELEASE\"/></labeled-knob>"
			"<labeled-knob label=\"Reverb\" value=\"0.3\"><binding type=\"effect\" level=\"instrument\" position=\"0\" parameter=\"FX_MIX\"/></labeled-knob>"
			"<menu value=\"1\"><option name=\"Soft\"><binding type=\"general\" level=\"group\" position=\"0\" parameter=\"ENABLED\" translation=\"fixed_value\" translationValue=\"true\"/>"
			"<binding type=\"general\" level=\"group\" position=\"1\" parameter=\"ENABLED\" translation=\"fixed_value\" translationValue=\"false\"/></option>"
			"<option name=\"Hard\"><binding type=\"general\" level=\"group\" position=\"0\" parameter=\"ENABLED\" translation=\"fixed_value\" translationValue=\"false\"/>"
			"<binding type=\"general\" level=\"group\" position=\"1\" parameter=\"ENABLED\" translation=\"fixed_value\" translationValue=\"true\"/></option></menu></tab></ui>"
			"<groups ampVelTrack=\"0\"><group><sample path=\"w.wav\" rootNote=\"60\" loNote=\"0\" hiNote=\"127\"/></group><group><sample path=\"x.wav\" rootNote=\"60\" loNote=\"0\" hiNote=\"127\"/></group>"
			"<group tags=\"air\"><sample path=\"x.wav\" rootNote=\"60\" loNote=\"0\" hiNote=\"127\"/></group></groups></DecentSampler>");
		Rig r; r.load(D + "/dsc/p.dspreset"); Play* m = r.m; Instrument& in = m->instruments[0];
		check(in.ctls.size() == 3 && in.ctls[0].name == "Air" && in.ctls[1].name == "Release" && in.ctls[2].opts.size() == 2, "its knobs and menus that Play can act on are listed");
		check(near(r.level(100).first, A), "it plays as the preset opens");
		int hard = 2; m->setCtl(0, hard, 1.f); m->loadService(); r.wait();
		check(near(r.level(100).first, B), "a menu switches groups");
		for (int k = 0; k < 2; k++) if (in.assign[k] == 0) m->params[Play::CTLA_PARAM + k].setValue(0.5f);
		check(near(r.level(100).first, 2 * B, 0.004f), "and a knob brings up what has its tag");
	}
	printf("stored in the patch\n");
	{
		// two presets of one bundle sharing samples, a .sfz that reaches outside its
		// folder, and a .sfz carrying its own audio
		std::string b = system::join(D, "Bundle.dsbundle"); system::createDirectories(b + "/Samples");
		put(b + "/Samples/x.wav", wav(dc(12000))); put(b + "/Samples/y.wav", wav(dc(20000)));
		put(b + "/One.dspreset", "<DecentSampler><groups ampVelTrack=\"0\" rootNote=\"60\" loNote=\"0\" hiNote=\"127\"><group><sample path=\"Samples/x.wav\"/></group></groups></DecentSampler>");
		put(b + "/Two.dspreset", "<DecentSampler><groups ampVelTrack=\"0\" rootNote=\"60\" loNote=\"0\" hiNote=\"127\"><group><sample path=\"Samples/x.wav\"/><sample path=\"Samples/y.wav\"/></group></groups></DecentSampler>");
		system::createDirectories(lib + "/defs");
		put(lib + "/defs/out.sfz", "<control>default_path=../Samples\n<global>amp_veltrack=0\n<region>sample=c.wav lovel=1\n<region>sample=noise.wav volume=-12\n");
		put(L + "/unused.wav", wav(dc(1, 400000)));

		auto all = [&](Rig& r) {
			std::vector<float> out;
			for (auto& v : r.m->voices) { v.active = false; v.env = 0.f; }      // as a new module
			for (int k = 0; k < (int)r.m->instruments.size(); k++) {
				r.m->params[Play::INSTR_PARAM].setValue((float)k);
				r.m->inputs[Play::GATE_INPUT].voltages[0] = 10.f; r.run(6000, &out);
				r.m->inputs[Play::GATE_INPUT].voltages[0] = 0.f; r.run(9000, &out);
			}
			return out;
		};
		auto names = [](Play* m) { std::string s; for (auto& i : m->instruments) s += i.name + ","; return s; };
		auto folder = [](const std::string& d) { int n = 0; if (system::isDirectory(d)) n = (int)system::getEntries(d).size(); return n; };

		Rig r(77); r.load(b); r.load(lib + "/defs/out.sfz"); r.load(lib + "/embed.sfz"); r.load(lib + "/split/main.sfz");
		std::string store = r.m->getPatchStorageDirectory();
		rack::engine::Module::SaveEvent se;
		r.m->onSave(se);
		check(!system::exists(store), "off: saving writes nothing into the patch");
		r.m->setStoreInPatch(true);
		r.m->onSave(se);                              // at once, with nothing copied yet: the save waits for it
		json_t* j = r.m->dataToJson();
		check(folder(store) == 4 && json_array_size(json_object_get(j, "stores")) == 4, "on: saving at once stores all four loads, complete");
		uint64_t bytes = 0; int files = 0;
		for (auto& e : system::getEntries(store, 5)) if (system::isFile(e)) { files++; bytes += system::getFileSize(e); }
		uint64_t want = 0; for (auto f : {b + "/Samples/x.wav", b + "/Samples/y.wav", b + "/One.dspreset", b + "/Two.dspreset", L + "/c.wav", L + "/noise.wav", lib + "/defs/out.sfz", lib + "/embed.sfz",
			lib + "/split/main.sfz", lib + "/split/data/head.txt", lib + "/split/data/one.txt", lib + "/split/data/deep.txt", lib + "/split/data/deep/leaf.txt", lib + "/split/data/self.txt", L + "/a.wav", L + "/b.wav", L + "/c.wav"}) want += system::getFileSize(f);
		check(files == 21 && bytes - want < 4000, string::f("only the files they play, each once (%d files, %.0f kB)", files, bytes / 1e3));
		check(r.m->storeBytes() == want, string::f("the menu's size is right (%.0f kB)", r.m->storeBytes() / 1e3));
		std::vector<float> before = all(r);

		// somebody else's computer: the patch's storage, and none of the originals
		std::string other = system::join(D, "autosave-b/modules/77");
		system::createDirectories(system::getDirectory(other));
		system::copy(store, other);
		std::string hidden = system::join(D, "hidden"); system::createDirectory(hidden);
		system::rename(b, hidden + "/b"); system::rename(lib, hidden + "/lib");
		APP->patch->autosavePath = system::join(D, "autosave-b");
		{
			Rig q(77); q.m->dataFromJson(j); q.wait();
			check(names(q.m) == names(r.m), "the instruments come back with their names: " + names(q.m));
			std::vector<float> after = all(q);
			check(after == before, "and play sample for sample the same without the original files");
			q.m->setStoreInPatch(false); q.m->onSave(se);
			check(folder(other) == 4, "switched off there, the copies stay: they are all there is");
			json_t* j2 = q.m->dataToJson();
			Rig z(77); z.m->dataFromJson(j2); z.wait();
			check(all(z) == before, "so the patch still plays when it is saved again and reopened");
			json_decref(j2);
		}
		// a stored copy wins over an original that has changed
		system::rename(hidden + "/b", b); system::rename(hidden + "/lib", lib);
		APP->patch->autosavePath = system::join(D, "autosave-a");
		put(L + "/c.wav", wav(dc(4000)));
		{
			Rig q(77); q.m->dataFromJson(j); q.wait();
			check(all(q) == before, "with the originals back but edited, the patch still plays its copy");
			q.m->reloadOriginals(); q.wait();
			std::vector<float> now = all(q);
			check(now != before, "\"Store them again\" reads the edited file");
			q.m->onSave(se);
			check(folder(store) == 4, "and the old copies are removed at the next save");
			json_t* j3 = q.m->dataToJson();
			Rig z(77); z.m->dataFromJson(j3); z.wait(); check(all(z) == now, "which the patch then keeps"); json_decref(j3);
			q.m->removeInstrument(3); q.m->onSave(se);
			check(folder(store) == 3, "removing an instrument removes its copy at the next save");
			q.m->setStoreInPatch(false); q.m->onSave(se);
			check(folder(store) == 0, "switched off with the originals there, the copies go");
			json_t* j4 = q.m->dataToJson();
			check(!json_object_get(j4, "stores"), "and the patch is back to paths only"); json_decref(j4);
		}
		// hostile names in a patch from somewhere else
		check(!Play::plainName("../x") && !Play::plainName("a/b") && !Play::plainName("c:\\x") && !Play::plainName("..") && Play::plainName("sample-0001.flac"), "a copy's file names cannot lead out of its folder");
		// an instrument that cannot be copied says so, once, and the save goes on
		{
			Rig q(78); q.load(lib + "/stack.sfz"); system::rename(lib + "/stack.sfz", lib + "/moved.sfz");
			q.m->setStoreInPatch(true); q.m->onSave(se);
			check(q.m->instruments[0].storeFailed && q.m->dispErr[0], std::string("an original that has gone is reported: ") + q.m->dispErr);
		}
		json_decref(j);
	}
	printf("%s (%d failed)\n", fails ? "FAILED" : "all passed", fails);
	fflush(stdout);
	_exit(fails ? 1 : 0);                             // no Rack teardown: it would clean the autosave folder
}
