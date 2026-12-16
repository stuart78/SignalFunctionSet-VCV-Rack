// Sigma's voice limit (issue #14) against the real module: a mono gate with a long
// release never sounds more voices than the menu's limit, a held chord on fewer
// voices than notes gives the voice to the newest note and does not pass it back
// and forth, and the setting is saved.
//
//   clang++ -std=c++11 -O2 -w -DARCH_MAC -I src -I ../Rack-SDK/include -I ../Rack-SDK/dep/include \
//     tools/sigma-voices-harness.cpp -o /tmp/sigma-voices \
//     -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack -Wl,-headerpad_max_install_names
//   install_name_tool -change libRack.dylib "/Applications/VCV Rack 2 Pro.app/Contents/Resources/libRack.dylib" /tmp/sigma-voices
//   /tmp/sigma-voices
#include "../src/sigma.cpp"
rack::plugin::Plugin* pluginInstance = nullptr;
static int fails = 0;
static void check(bool ok, const std::string& s) { printf("  %s  %s\n", ok ? "ok  " : "FAIL", s.c_str()); if (!ok) fails++; }
static int sounding(Sigma* m) { int v = 0; for (int k = 0; k < SG_VOICES; k++) v += m->voice[k].mStage != Sigma::ST_IDLE; return v; }
int main() {
	Module::ProcessArgs a; a.sampleRate = 48000.f; a.sampleTime = 1.f / 48000.f; a.frame = 0;
	auto mk = [](int lim) { Sigma* m = new Sigma(); m->maxVoices = lim; m->params[Sigma::RELEASE_PARAM].setValue(0.8f); m->outputs[0].channels = m->outputs[1].channels = 1; return m; };
	// a mono gate, a note every 100 ms held 50 ms, with Sigma's default release
	for (int lim : {16, 4, 1}) {
		Sigma* m = mk(lim); int peak = 0, used = 0;
		m->inputs[Sigma::GATE_INPUT].channels = m->inputs[Sigma::VOCT_INPUT].channels = 1;
		for (int i = 0; i < 48000 * 3; i++) {
			int ph = i % 4800;
			m->inputs[Sigma::GATE_INPUT].setVoltage(ph < 2400 ? 10.f : 0.f, 0);
			m->inputs[Sigma::VOCT_INPUT].setVoltage((i / 4800 % 7) / 12.f, 0);
			m->process(a); a.frame++;
			peak = std::max(peak, sounding(m));
			for (int k = lim; k < SG_VOICES; k++) used += m->voice[k].mStage != Sigma::ST_IDLE;
		}
		check(peak <= lim && used == 0 && (lim < 16 || peak > 4), string::f("mono gate, limit %d: at most %d sounding (peak %d)", lim, lim, peak));
		delete m;
	}
	// a held four-note chord on one voice: the newest note sounds, the others wait for their gates
	{
		Sigma* m = mk(1);
		m->inputs[Sigma::GATE_INPUT].channels = m->inputs[Sigma::VOCT_INPUT].channels = 4;
		for (int c = 0; c < 4; c++) { m->inputs[Sigma::GATE_INPUT].setVoltage(10.f, c); m->inputs[Sigma::VOCT_INPUT].setVoltage(c / 12.f, c); }
		m->process(a); a.frame++;
		float first = m->voice[0].pitch; int changes = 0;
		for (int i = 0; i < 48000; i++) {
			m->process(a); a.frame++;
			if (m->voice[0].pitch != first) changes++;
		}
		check(first == 3.f / 12.f && changes == 0 && sounding(m) == 1 && m->voice[0].on,
			string::f("4 held channels on 1 voice: the newest sounds and keeps it (%.3f, %d changes)", first, changes));
		// the last channel lets go: the voice releases; the others stay quiet until their gates fall and rise
		m->inputs[Sigma::GATE_INPUT].setVoltage(0.f, 3);
		for (int i = 0; i < 4800; i++) { m->process(a); a.frame++; }
		check(!m->voice[0].on, "the channel that owns it releases it");
		m->inputs[Sigma::GATE_INPUT].setVoltage(0.f, 0);
		for (int i = 0; i < 10; i++) { m->process(a); a.frame++; }
		m->inputs[Sigma::GATE_INPUT].setVoltage(10.f, 0);
		for (int i = 0; i < 10; i++) { m->process(a); a.frame++; }
		check(m->voice[0].on && m->voice[0].pitch == 0.f, "a channel that lost its voice plays again on its next gate");
		json_t* j = m->dataToJson(); Sigma* n = new Sigma(); n->dataFromJson(j); json_decref(j);
		check(n->maxVoices == 1, "saved with the patch");
		json_t* o = json_object(); n->dataFromJson(o); json_decref(o);
		check(n->maxVoices == SG_VOICES, "a patch without it has sixteen");
		delete n; delete m;
	}
	printf(fails ? "FAILED (%d)\n" : "all passed\n", fails);
	return fails ? 1 : 0;
}
