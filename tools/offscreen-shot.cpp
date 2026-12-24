// Draws ONE module's widget to a PNG with no window, so a panel can be looked at
// while the Mac's screen is locked (`Rack -t` aborts then, since it cannot open
// one). The real widget and the real nanovg from libRack, into an OpenGL context
// that has no window. The module is NULL, so this is the browser thumbnail.
//
//   clang++ -std=c++11 -w -O1 -DARCH_MAC -DSRC='"../src/stray.cpp"' -DMODEL=modelStray \
//     -I ../Rack-SDK/include -I ../Rack-SDK/dep/include tools/offscreen-shot.cpp -o /tmp/shot \
//     -framework OpenGL -L"/Applications/VCV Rack 2 Pro.app/Contents/Resources" -lRack -Wl,-headerpad_max_install_names
//   install_name_tool -change libRack.dylib "/Applications/VCV Rack 2 Pro.app/Contents/Resources/libRack.dylib" /tmp/shot
//   /tmp/shot out.png [scale]        from the repository root; SFS_PREFER_DARK=1 for the dark panel
#include SRC
#include <OpenGL/OpenGL.h>
#include <cstdio>
#include <map>
#include <unistd.h>
rack::plugin::Plugin* pluginInstance = nullptr;
extern "C" { NVGcontext* nvgCreateGL2(int flags); unsigned int glewInit(); }

static NVGcontext* gVg = nullptr;
namespace rack { namespace window {
// Window has no window to belong to here, so fonts are loaded straight into the context.
std::shared_ptr<Font> Window::loadFont(const std::string& fn) {
	static std::map<std::string, std::shared_ptr<Font>> cache;
	std::shared_ptr<Font>& f = cache[fn];
	if (!f) { f = std::make_shared<Font>(); f->vg = gVg; f->handle = nvgCreateFont(gVg, fn.c_str(), fn.c_str()); if (f->handle < 0) printf("no font %s\n", fn.c_str()); }
	return f;
}
} }
static void bypassFbs(widget::Widget* w) {
	if (widget::FramebufferWidget* f = dynamic_cast<widget::FramebufferWidget*>(w)) f->bypassed = true;
	for (widget::Widget* c : w->children) bypassFbs(c);
}

int main(int argc, char** argv) {
	float scale = argc > 2 ? atof(argv[2]) : 3.f;
	CGLPixelFormatAttribute at[] = {kCGLPFAColorSize, (CGLPixelFormatAttribute)24, kCGLPFAStencilSize, (CGLPixelFormatAttribute)8, (CGLPixelFormatAttribute)0};
	CGLPixelFormatObj pf; GLint n; CGLContextObj ctx;
	if (CGLChoosePixelFormat(at, &pf, &n) || CGLCreateContext(pf, NULL, &ctx) || CGLSetCurrentContext(ctx)) { printf("no GL\n"); return 1; }
	glewInit();
	gVg = nvgCreateGL2(1 | 2);
	contextSet(new Context);
	APP->event = new widget::EventState;
	APP->window = (window::Window*)calloc(1, 4096);
	APP->window->vg = APP->window->fbVg = gVg;
	APP->window->pixelRatio = APP->window->windowRatio = 1.f;
	APP->window->internal = (window::Window::Internal*)calloc(1, 65536);
	asset::systemDir = "/Applications/VCV Rack 2 Pro.app/Contents/Resources";
	pluginInstance = new plugin::Plugin; pluginInstance->slug = "SignalFunctionSet"; pluginInstance->path = ".";
	MODEL->plugin = pluginInstance;
	app::ModuleWidget* mw = MODEL->createModuleWidget(NULL);
	bypassFbs(mw);
	int W = (int)std::ceil(mw->box.size.x * scale), H = (int)std::ceil(mw->box.size.y * scale);
	GLuint fbo, col, dep;
	glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glGenRenderbuffers(1, &col); glBindRenderbuffer(GL_RENDERBUFFER, col); glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, col);
	glGenRenderbuffers(1, &dep); glBindRenderbuffer(GL_RENDERBUFFER, dep); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, dep);
	glViewport(0, 0, W, H); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
	nvgBeginFrame(gVg, W, H, 1.f); nvgScale(gVg, scale, scale);      // as Rack does it, so a widget can read its own zoom
	widget::Widget::DrawArgs a; a.vg = gVg; a.clipBox = mw->box.zeroPos().grow(Vec(50, 50)); a.fb = NULL;
	mw->widget::Widget::draw(a);      // ModuleWidget::draw asks the scene for things there are none of
	mw->widget::Widget::drawLayer(a, 1);
	nvgEndFrame(gVg);
	std::vector<uint8_t> px(W * H * 4), out(W * H * 3);
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) for (int c = 0; c < 3; c++) out[(y * W + x) * 3 + c] = px[((H - 1 - y) * W + x) * 4 + c];
	// a BMP, which macOS's own sips turns into a PNG
	std::string bmp = std::string(argv[1]) + ".bmp";
	int row = (W * 3 + 3) & ~3; uint32_t size = 54 + row * H, h32[12] = {size, 0, 54, 40, (uint32_t)W, (uint32_t)H, 1 | (24 << 16), 0, (uint32_t)(row * H), 2835, 2835, 0}, zero = 0;
	FILE* f = fopen(bmp.c_str(), "wb"); fwrite("BM", 1, 2, f); fwrite(h32, 4, 12, f); fwrite(&zero, 4, 1, f);
	std::vector<uint8_t> line(row);
	for (int y = H - 1; y >= 0; y--) { for (int x = 0; x < W; x++) for (int c = 0; c < 3; c++) line[x * 3 + c] = out[(y * W + x) * 3 + 2 - c]; fwrite(line.data(), 1, row, f); }
	fclose(f);
	::system(("sips -s format png '" + bmp + "' --out '" + argv[1] + "' >/dev/null && rm '" + bmp + "'").c_str());
	fflush(stdout); _exit(0);
}
