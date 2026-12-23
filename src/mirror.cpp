#include "plugin.hpp"
#include "panel-style.hpp"
#include <atomic>

// ─── Mirror: six inputs, four scaled copies of each, one knob ────────────────
// The inputs run down the middle. To the right of an input are two copies of it
// at half of MAX and at MAX, and to the left the same two inverted, so with MAX
// at 50% a row reads -50 -25 IN 25 50. MAX is shared by every row and is
// bipolar: below zero the two sides swap. Each row is polyphonic: its outputs
// have as many channels as its input.
//
// An input with nothing patched is normalled to the one above it. DROPOFF is the
// share of the top row's level that reaches the bottom row, the rows between
// going down in equal steps, so one signal into row 1 comes out at 24 levels.
//
// DELAY makes each row later than the one above by the same step, so row r's
// input is delayed by r steps. With CLOCK patched the step is a division or a
// multiple of the clock; without it the knob is the time from the first row to
// the last. The delay is a whole number of samples, so gates and pitches come
// out exactly as they went in, and a change of delay is a 10 ms crossfade to the
// new place: sweeping the read point there would play old gates in a burst.

static const int MR_N = 6;   // rows
static const int MR_C = 4;   // copies of each input
static const float MR_GAIN[MR_C] = {-1.f, -0.5f, 0.5f, 1.f};   // times MAX, left to right

static const int MR_CH = 16;
static const float MR_FREE_MAX = 10.f;   // s, first row to last, without a clock
static const float MR_BUF_SEC = 20.f;    // s, the longest delay the buffers allow for

// What DELAY does with a clock: how much later each row is than the one above,
// in clock periods. x1 is the middle of the knob.
struct MrRatio { float mult; const char* name; };
static const int MR_NRATIO = 15;
static const MrRatio MR_RATIO[MR_NRATIO] = {
	{0.f, "0"}, {1.f / 16.f, "/16"}, {1.f / 8.f, "/8"}, {1.f / 4.f, "/4"}, {1.f / 3.f, "/3"}, {1.f / 2.f, "/2"}, {3.f / 4.f, "x3/4"},
	{1.f, "x1"}, {1.5f, "x1.5"}, {2.f, "x2"}, {3.f, "x3"}, {4.f, "x4"}, {6.f, "x6"}, {8.f, "x8"}, {16.f, "x16"}};
static inline const MrRatio& mrRatio(float knob) {
	return MR_RATIO[clamp((int)std::lround(knob * (MR_NRATIO - 1)), 0, MR_NRATIO - 1)];
}
static inline float mrFreeTime(float knob) { return MR_FREE_MAX * knob * knob * knob; }
static inline std::string mrTime(float sec) {
	return sec < 0.9995f ? string::f("%.0f ms", sec * 1000.f) : string::f("%.2f s", sec);
}

struct MrDelayQ : ParamQuantity {
	std::string getDisplayValueString() override;
	void setDisplayValueString(std::string s) override;
};

struct Mirror : Module {
	enum ParamId { MAX_PARAM, DROP_PARAM, DELAY_PARAM, PARAMS_LEN };
	enum InputId { ENUMS(IN_INPUT, MR_N), MAX_CV_INPUT, DROP_CV_INPUT, CLOCK_INPUT, INPUTS_LEN };
	enum OutputId { ENUMS(OUT_OUTPUT, MR_C * MR_N), OUTPUTS_LEN };   // copy * MR_N + row
	enum LightId { LIGHTS_LEN };

	float knob = 1.f, drop = 1.f;    // the knobs after their glide
	float coef = 0.f, coefT = 0.f;   // the glide's coefficient, and the sample time it is for
	bool started = false;
	float level[MR_N];               // MAX as each row has it, for the labels

	// ── delay ──
	// A ring per input and channel, allocated only once DELAY is in use, by the
	// UI thread. With the editor closed nothing calls uiService(), so after a
	// quarter of a second process() allocates for itself.
	std::atomic<float*> shared[MR_N][MR_CH];
	float* ring[MR_N][MR_CH] = {};        // the audio thread's copy of those pointers
	int64_t since[MR_N][MR_CH] = {};      // the first frame each ring contains
	std::atomic<int> want[MR_N];          // channels each input needs rings for
	int waited = 0;
	int size = 0;                         // frames in a ring, a power of two
	int64_t now = 0;                      // frame being processed
	bool writing[MR_N] = {};
	int chans[MR_N] = {};                 // channels each input had on the last frame
	int64_t goneAt[MR_N][MR_CH];          // when a channel was last dropped from the cable
	int lag[MR_N] = {}, next[MR_N] = {};  // frames of delay, and what it is fading to
	float fade[MR_N] = {};                // 0 = not fading

	// ── clock ──
	dsp::SchmittTrigger clockTrig;
	float period = 0.5f;                  // s; saved, so a patch opens with its own
	bool measured = false;
	int64_t lastEdge = -1;
	float odd = 0.f;                      // an interval waiting for a second like it
	float step = 0.f;                     // s between one row and the next

	Mirror() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(MAX_PARAM, -1.f, 1.f, 1.f, "Maximum level", "%", 0.f, 100.f);
		configInput(MAX_CV_INPUT, "Maximum level CV (±5V = ±100%, added to the knob)");
		configParam(DROP_PARAM, 0.f, 1.f, 1.f, "Dropoff (bottom row's level as a share of the top row's)", "%", 0.f, 100.f);
		configInput(DROP_CV_INPUT, "Dropoff CV (±5V = ±100%, added to the knob)");
		std::fill(level, level + MR_N, 1.f);
		configParam<MrDelayQ>(DELAY_PARAM, 0.f, 1.f, 0.f, "Delay");
		configInput(CLOCK_INPUT, "Delay clock (with it, DELAY is a multiple or division of the clock from each row to the next)");
		for (int r = 0; r < MR_N; r++) {
			want[r] = 0;
			for (int c = 0; c < MR_CH; c++) { shared[r][c] = nullptr; goneAt[r][c] = INT64_MIN / 2; }
		}
		static const char* const N[MR_C] = {"at -MAX", "at half of -MAX",
			"at half of MAX", "at MAX"};
		for (int r = 0; r < MR_N; r++) {
			configInput(IN_INPUT + r, r ? string::f("Row %d (normalled to row %d)", r + 1, r) : "Row 1");
			for (int c = 0; c < MR_C; c++)
				configOutput(OUT_OUTPUT + c * MR_N + r, string::f("Row %d %s", r + 1, N[c]));
		}
	}

	~Mirror() { freeRings(); }

	void freeRings() {
		for (int r = 0; r < MR_N; r++)
			for (int c = 0; c < MR_CH; c++) {
				std::free(shared[r][c].exchange(nullptr));
				ring[r][c] = nullptr;
			}
	}

	// Rack calls this with the engine stopped, so the rings can go here
	void onSampleRateChange(const SampleRateChangeEvent& e) override {
		setRate(e.sampleRate);
	}
	void setRate(float sr) {
		int n = 1;
		while (n < MR_BUF_SEC * sr) n *= 2;
		if (n == size) return;
		freeRings();
		size = n;
		for (int r = 0; r < MR_N; r++) writing[r] = false;
	}

	void allocate() {
		for (int r = 0; r < MR_N; r++)
			for (int c = 0; c < want[r]; c++) {
				if (shared[r][c].load()) continue;
				float* p = (float*)std::calloc(size, sizeof(float));
				float* none = nullptr;
				if (!shared[r][c].compare_exchange_strong(none, p)) std::free(p);
			}
	}
	void uiService() { if (size) allocate(); }   // the UI thread, every frame

	json_t* dataToJson() override {
		json_t* root = json_object();
		json_object_set_new(root, "clockPeriod", json_real(period));
		return root;
	}
	void dataFromJson(json_t* root) override {
		if (json_t* j = json_object_get(root, "clockPeriod")) {
			float p = json_number_value(j);
			if (p > 0.f && p < MR_BUF_SEC) period = p;
		}
		measured = false;
	}

	void readClock(const ProcessArgs& args) {
		if (!inputs[CLOCK_INPUT].isConnected()) { lastEdge = -1; odd = 0.f; return; }
		if (!clockTrig.process(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f)) return;
		int64_t e = lastEdge;
		lastEdge = now;
		if (e < 0) return;
		float p = (now - e) * args.sampleTime;
		if (p >= MR_BUF_SEC) return;
		// The gap across a stopped clock is not a tempo: an interval over twice or
		// under half the last has to come twice before it counts.
		if (measured && (p > 2.f * period || p < 0.5f * period) && std::fabs(p - odd) > 0.1f * p) { odd = p; return; }
		odd = 0.f;
		// a clock's edges land up to a sample either side of true, and following
		// that would move every row on every edge
		if (!measured || std::fabs(p - period) > std::max(2.5f * args.sampleTime, 0.0005f * period)) period = p;
		measured = true;
	}

	float rowStep() {
		float k = params[DELAY_PARAM].getValue();
		if (!inputs[CLOCK_INPUT].isConnected()) return mrFreeTime(k) / (MR_N - 1);
		float s = mrRatio(k).mult * period;
		while (s * (MR_N - 1) > MR_BUF_SEC) s *= 0.5f;   // too long to store: halve it, still on the clock
		return s;
	}

	// Where frame `f` is in a ring. Each ring starts at a different place: the
	// allocations are all page-aligned, so without this every ring's current frame
	// would fall in the same few cache lines and push the others out.
	int at(int r, int c, int64_t f) const { return (int)((f + (r * MR_CH + c) * 1040) & (size - 1)); }

	// An input as it was `d` frames ago, 0 V before its ring begins.
	float past(int src, int c, int d) {
		if (d == 0) return inputs[IN_INPUT + src].getVoltage(c);
		if (!ring[src][c] || now - d < since[src][c]) return 0.f;
		return ring[src][c][at(src, c, now - d)];
	}

	void record(int r, bool inUse) {
		Input& in = inputs[IN_INPUT + r];
		if (r && !in.isConnected()) { writing[r] = false; return; }   // row 1 goes on, so its tail finishes
		int ch = std::max(in.getChannels(), 1);
		if (!writing[r]) {
			writing[r] = true;
			chans[r] = ch;
			for (int c = 0; c < MR_CH; c++) { since[r][c] = now; goneAt[r][c] = INT64_MIN / 2; }
		}
		for (int c = ch; c < chans[r]; c++) goneAt[r][c] = now;
		chans[r] = ch;
		if (inUse && want[r].load(std::memory_order_relaxed) < ch) want[r] = ch;
		int n = want[r].load(std::memory_order_relaxed);
		for (int c = 0; c < n; c++) {
			if (!ring[r][c]) {
				ring[r][c] = shared[r][c].load(std::memory_order_acquire);
				since[r][c] = now;
				if (!ring[r][c]) { missing = true; continue; }
			}
			ring[r][c][at(r, c, now)] = c < ch ? in.getVoltage(c) : 0.f;
		}
	}
	bool missing = false;

	void process(const ProcessArgs& args) override {
		// The knobs glide over 5 ms, because the mouse moves one in steps and on an
		// audio signal each step is a click. The CVs are applied as they arrive, so
		// envelopes keep their attack and audio-rate CV works.
		if (args.sampleTime != coefT) {
			coefT = args.sampleTime;
			coef = 1.f - std::exp(-coefT / 0.005f);
		}
		glide(knob, params[MAX_PARAM].getValue());
		glide(drop, params[DROP_PARAM].getValue());
		started = true;
		float max = clamp(knob + inputs[MAX_CV_INPUT].getVoltage() / 5.f, -1.f, 1.f);
		float d = clamp(drop + inputs[DROP_CV_INPUT].getVoltage() / 5.f, 0.f, 1.f);

		// where every row reads from
		now++;
		if (!size) setRate(args.sampleRate);
		readClock(args);
		step = rowStep();
		missing = false;
		for (int r = 0; r < MR_N; r++) record(r, step > 0.f);
		if (missing && ++waited > 0.25f * args.sampleRate) { allocate(); waited = 0; }

		int src = 0;   // the row whose cable this row is reading
		for (int r = 0; r < MR_N; r++) {
			if (inputs[IN_INPUT + r].isConnected()) src = r;
			level[r] = max * (1.f - (1.f - d) * r / (MR_N - 1));

			int to = std::min((int)std::lround(r * step * args.sampleRate), size - 1);
			if (fade[r] == 0.f && to != lag[r]) { next[r] = to; fade[r] = 1e-6f; }
			int ch = chans[src];
			if (lag[r] || next[r])   // a channel dropped from the cable is still on its way
				for (int c = MR_CH - 1; c >= ch; c--)
					if (now - goneAt[src][c] < std::max(lag[r], next[r])) { ch = c + 1; break; }

			float v[MR_CH] = {};
			if (fade[r] > 0.f) {
				for (int c = 0; c < ch; c++) v[c] = crossfade(past(src, c, lag[r]), past(src, c, next[r]), fade[r]);
				fade[r] += args.sampleTime / 0.01f;
				if (fade[r] >= 1.f) { lag[r] = next[r]; fade[r] = 0.f; }
			}
			else for (int c = 0; c < ch; c++) v[c] = past(src, c, lag[r]);

			for (int c = 0; c < MR_C; c++) {
				Output& out = outputs[OUT_OUTPUT + c * MR_N + r];
				if (!out.isConnected()) continue;
				out.setChannels(ch);
				float g = MR_GAIN[c] * level[r];
				for (int i = 0; i < ch; i += 4)
					out.setVoltageSimd(simd::float_4::load(v + i) * g, i);
			}
		}
	}

	void glide(float& v, float target) {
		if (!started || std::fabs(target - v) < 1e-5f) v = target;
		else v += (target - v) * coef;
	}
};

std::string MrDelayQ::getDisplayValueString() {
	Mirror* m = dynamic_cast<Mirror*>(module);
	float k = getValue();
	if (m && m->inputs[Mirror::CLOCK_INPUT].isConnected())
		return string::f("%s of the clock (%s) from each row to the next", mrRatio(k).name, mrTime(m->step).c_str());
	return mrTime(mrFreeTime(k)) + " from the first row to the last";
}
// typed in: milliseconds with "ms", seconds otherwise; a ratio's name with a clock
void MrDelayQ::setDisplayValueString(std::string s) {
	Mirror* m = dynamic_cast<Mirror*>(module);
	s = string::trim(s);
	if (m && m->inputs[Mirror::CLOCK_INPUT].isConnected()) {
		for (int i = 0; i < MR_NRATIO; i++)
			if (s == MR_RATIO[i].name) setValue(i / (MR_NRATIO - 1.f));
		return;
	}
	char* end = nullptr;
	float t = std::strtof(s.c_str(), &end);
	if (end == s.c_str()) return;
	if (string::trim(end).substr(0, 2) == "ms") t /= 1000.f;
	setValue(std::cbrt(clamp(t / MR_FREE_MAX, 0.f, 1.f)));
}

// Quarter-HP grid. The outputs are in two pairs, each on its own plate.
static const float MR_X[5] = {10.16f, 20.32f, 30.48f, 40.64f, 50.8f};
static const float MR_Y0 = 57.15f, MR_DY = 12.7f;
static const float MR_KY = 25.4f, MR_SY = 21.59f, MR_JY = 39.37f;   // MAX; DELAY and DROPOFF; their jacks
// Under the standard 5.8 mm a label would be nearer the jack above than its own.
static const float MR_LABEL = 5.3f;

// Over each output, the level it is at now, knobs and CVs together, and under
// DELAY what it is set to: a time, or with a clock its ratio.
struct MirrorLevels : Widget {
	Mirror* module = nullptr;
	void draw(const DrawArgs& args) override {
		std::shared_ptr<Font> f = sfs::panelFont();
		if (!f || f->handle < 0) return;
		nvgFontFaceId(args.vg, f->handle);
		nvgFontSize(args.vg, mm2px(sfs::NVG_EM * sfs::TYPE_LABEL));
		nvgTextLetterSpacing(args.vg, 0.f);
		nvgFillColor(args.vg, sfs::theme().plateInk);
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_BASELINE);
		{
			float k = module ? module->params[Mirror::DELAY_PARAM].getValue() : 0.f;
			bool clocked = module && module->inputs[Mirror::CLOCK_INPUT].isConnected();
			std::string t = clocked ? mrRatio(k).name : mrTime(mrFreeTime(k));
			nvgFillColor(args.vg, sfs::theme().ink);
			nvgText(args.vg, mm2px(MR_X[0]), mm2px(MR_SY + 8.2f), t.c_str(), NULL);
			nvgFillColor(args.vg, sfs::theme().plateInk);
		}
		for (int r = 0; r < MR_N; r++)
			for (int c = 0; c < MR_C; c++) {
				// whole percent, so the text does not jump about under a moving CV
				int v = (int)std::lround(MR_GAIN[c] * (module ? module->level[r] : 1.f) * 100.f);
				nvgText(args.vg, mm2px(MR_X[c < 2 ? c : c + 1]),
				        mm2px(MR_Y0 + r * MR_DY - MR_LABEL), string::f("%d%%", v).c_str(), NULL);
			}
	}
};

struct MirrorWidget : ModuleWidget {
	MirrorWidget(Mirror* module) {
		setModule(module);
		setPanel(sfs::themedPanel("mirror"));
		sfs::PanelLabels* lbl = new sfs::PanelLabels();
		lbl->box.size = box.size;
		addChild(lbl);
		lbl->title("MIRROR");
		lbl->rogan(MR_X[0], MR_SY, "DELAY");
		lbl->jack(MR_X[0], MR_JY, "CLOCK");
		lbl->add(MR_X[2], MR_SY - sfs::LABEL_GAP_ROGAN, "MAX");   // level with the labels either side
		lbl->zeroMark(MR_X[2], MR_KY, 8.78f);
		lbl->link(MR_X[2], MR_KY, MR_X[2], MR_JY);
		lbl->rogan(MR_X[4], MR_SY, "DROPOFF");
		lbl->link(MR_X[4], MR_SY, MR_X[4], MR_JY);
		lbl->add(MR_X[2], MR_Y0 - MR_LABEL, "IN");
		for (int r = 0; r < MR_N; r++) {
			float y = MR_Y0 + r * MR_DY;
			lbl->link(MR_X[0], y, 25.4f, y, true);
			lbl->link(25.4f, y, 35.56f, y);
			lbl->link(35.56f, y, MR_X[4], y, true);
			if (r) lbl->chevronDown(MR_X[2], y - 0.5f * MR_DY);
		}
		MirrorLevels* lv = new MirrorLevels();
		lv->module = module;
		lv->box.size = box.size;
		addChild(lv);

		addParam(createParamCentered<Rogan3PSWhite>(mm2px(Vec(MR_X[2], MR_KY)), module, Mirror::MAX_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(MR_X[2], MR_JY)), module, Mirror::MAX_CV_INPUT));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(MR_X[4], MR_SY)), module, Mirror::DROP_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(MR_X[4], MR_JY)), module, Mirror::DROP_CV_INPUT));
		addParam(createParamCentered<Rogan1PWhite>(mm2px(Vec(MR_X[0], MR_SY)), module, Mirror::DELAY_PARAM));
		addInput(createInputCentered<sfs::Jack>(mm2px(Vec(MR_X[0], MR_JY)), module, Mirror::CLOCK_INPUT));
		for (int r = 0; r < MR_N; r++) {
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(MR_X[0], MR_Y0 + r * MR_DY)), module, Mirror::OUT_OUTPUT + 0 * MR_N + r));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(MR_X[1], MR_Y0 + r * MR_DY)), module, Mirror::OUT_OUTPUT + 1 * MR_N + r));
			addInput(createInputCentered<sfs::Jack>(mm2px(Vec(MR_X[2], MR_Y0 + r * MR_DY)), module, Mirror::IN_INPUT + r));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(MR_X[3], MR_Y0 + r * MR_DY)), module, Mirror::OUT_OUTPUT + 2 * MR_N + r));
			addOutput(createOutputCentered<sfs::Jack>(mm2px(Vec(MR_X[4], MR_Y0 + r * MR_DY)), module, Mirror::OUT_OUTPUT + 3 * MR_N + r));
		}
	}

	void step() override {
		if (Mirror* m = getModule<Mirror>()) m->uiService();
		ModuleWidget::step();
	}
};

Model* modelMirror = createModel<Mirror, MirrorWidget>("Mirror");
