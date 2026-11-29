// Renders Diapason's 3D case drawing (menu "Case drawing: In 3D") to SVG: the
// real drawing code in src/diapason.cpp, with the nanovg calls it makes
// redirected to an SVG writer, so the view can be checked without a window
// (Rack -t cannot open one while the screen is locked). A full organ is drawn
// with a chord held on each division.
//
//   clang++ -std=c++11 -O1 -DARCH_MAC -I ../Rack-SDK/include -I ../Rack-SDK/dep/include \
//     tools/diapason-case-svg.cpp -o /tmp/dp-case -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" \
//     -lRack -Wl,-headerpad_max_install_names
//   install_name_tool -change libRack.dylib "/Applications/VCV Rack 2 Pro.app/Contents/Resources/libRack.dylib" /tmp/dp-case
//   /tmp/dp-case out.svg [yaw elev swell]      (DARK=1 for the dark palette)
//   rsvg-convert out.svg -o out.png
#include "../src/plugin.hpp"
#include <string>
#include <cstdio>
#include <unistd.h>
static std::string skPath, skOut;
static NVGcolor skFill, skStroke; static float skW = 1.f;
static std::string col(NVGcolor c) { char b[80]; snprintf(b, 80, "rgba(%d,%d,%d,%.3f)", (int)(c.r*255), (int)(c.g*255), (int)(c.b*255), c.a); return b; }
static void skBegin() { skPath.clear(); }
static void skMove(float x, float y) { char b[64]; snprintf(b, 64, "M%.2f %.2f ", x, y); skPath += b; }
static void skLine(float x, float y) { char b[64]; snprintf(b, 64, "L%.2f %.2f ", x, y); skPath += b; }
static void skClose() { skPath += "Z "; }
static void skEll(float cx, float cy, float a, float b) {
	char s[200]; snprintf(s, 200, "M%.2f %.2f a%.2f %.2f 0 1 0 %.2f 0 a%.2f %.2f 0 1 0 %.2f 0 Z ", cx - a, cy, a, b, 2*a, a, b, -2*a); skPath += s; }
static void skRect(float x, float y, float w, float h) { skMove(x, y); skLine(x + w, y); skLine(x + w, y + h); skLine(x, y + h); skClose(); }
static void skFillNow() { skOut += "<path d=\"" + skPath + "\" fill=\"" + col(skFill) + "\"/>\n"; }
static void skStrokeNow() { char b[40]; snprintf(b, 40, "%.2f", skW); skOut += "<path d=\"" + skPath + "\" fill=\"none\" stroke-linejoin=\"round\" stroke=\"" + col(skStroke) + "\" stroke-width=\"" + b + "\"/>\n"; }
#include "../src/panel-style.hpp"
#include "../src/preview.hpp"
#define nvgBeginPath(v) skBegin()
#define nvgMoveTo(v, x, y) skMove(x, y)
#define nvgLineTo(v, x, y) skLine(x, y)
#define nvgClosePath(v) skClose()
#define nvgEllipse(v, a, b, c, d) skEll(a, b, c, d)
#define nvgRect(v, a, b, c, d) skRect(a, b, c, d)
#define nvgFillColor(v, c) (skFill = (c))
#define nvgStrokeColor(v, c) (skStroke = (c))
#define nvgStrokeWidth(v, w) (skW = (w))
#define nvgFill(v) skFillNow()
#define nvgStroke(v) skStrokeNow()
#include "../src/diapason.cpp"
rack::plugin::Plugin* pluginInstance = nullptr;

int main(int argc, char** argv) {
	static rack::plugin::Plugin plug; plug.slug = "SignalFunctionSet"; plug.path = ".";
	pluginInstance = &plug; modelDiapason->plugin = &plug;
	Diapason* m = new Diapason();
	m->model = modelDiapason;
	rack::engine::Module::ProcessArgs a; a.sampleRate = 48000.f; a.sampleTime = 1.f / 48000.f;
	for (int i = 0; i < Diapason::INPUTS_LEN; i++) { sfs::previewConnect(m->inputs[i], 4); for (int c = 0; c < 4; c++) m->inputs[i].setVoltage(0.f, c); }
	m->params[Diapason::ROOM_PARAM].setValue(0.f);
	for (int s = 0; s < NSTOP; s++) m->params[Diapason::STOP_PARAM + s].setValue(1.f);
	m->params[Diapason::SWELL_PARAM].setValue(argc > 4 ? atof(argv[4]) : 1.f);
	for (int64_t f = 0; f < 200; f++) { a.frame = f; m->process(a); }
	const float gk[4] = {0.f, 4.f / 12.f, 7.f / 12.f, 1.f}, sk[3] = {-1.f, 0.f + 3.f/12.f, 0.5f}, pk[1] = {-1.f};
	for (int c = 0; c < 4; c++) { m->inputs[Diapason::GREAT_VOCT_INPUT].setVoltage(gk[c], c); m->inputs[Diapason::GREAT_GATE_INPUT].setVoltage(10.f, c); }
	for (int c = 0; c < 3; c++) { m->inputs[Diapason::SWELL_VOCT_INPUT].setVoltage(sk[c], c); m->inputs[Diapason::SWELL_GATE_INPUT].setVoltage(10.f, c); }
	m->inputs[Diapason::PEDAL_VOCT_INPUT].setVoltage(pk[0], 0); m->inputs[Diapason::PEDAL_GATE_INPUT].setVoltage(10.f, 0);
	for (int64_t f = 200; f < 48000; f++) { a.frame = f; m->process(a); }
	m->view = 1;
	if (getenv("DARK")) settings::preferDarkPanels = true;
	m->camYaw = argc > 2 ? atof(argv[2]) : DP_YAW0;
	m->camElev = argc > 3 ? atof(argv[3]) : DP_ELEV0;
	DiapasonDisplay d; d.module = m;
	float W = mm2px(193.04f), H = mm2px(46.99f);
	d.box.size = Vec(W, H);
	d.draw3D(nullptr, dpPal(), W, H - mm2px(4.2f));
	FILE* f = fopen(argv[1], "w");
	fprintf(f, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.0f\" height=\"%.0f\" viewBox=\"0 0 %.1f %.1f\"><rect width=\"100%%\" height=\"100%%\" fill=\"%s\"/>\n%s</svg>\n", W * 3, H * 3, W, H, getenv("DARK") ? "#3a3a3e" : "#f0f0f0", skOut.c_str());
	fclose(f);
	_exit(0);
}
