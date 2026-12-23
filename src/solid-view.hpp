#pragma once
// SOLID THINGS DRAWN ON THE FACEPLATE, for instruments that can be turned round.
//
// The look is Wheel's: true perspective, each face a grey set by which way it
// points, hairline edges a little darker than the face, and no black outlines. Dark
// ink and orange are kept for what is sounding. Shared by Shruti and Harmonium.
//
// There is no depth buffer in nanovg, so things are painted back to front. A
// convex solid needs only its faces that face the eye, and two solids that a plane
// can separate are in the right order when the one on the eye's side is painted
// last. Scene sorts by that, on the solids' bounding boxes.
#include "plugin.hpp"
#include "panel-style.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace sfs {

struct V3 {
	float x, y, z;
	V3(float x = 0.f, float y = 0.f, float z = 0.f) : x(x), y(y), z(z) {}
	V3 operator+(const V3& o) const { return V3(x + o.x, y + o.y, z + o.z); }
	V3 operator-(const V3& o) const { return V3(x - o.x, y - o.y, z - o.z); }
	V3 operator*(float s) const { return V3(x * s, y * s, z * s); }
	float dot(const V3& o) const { return x * o.x + y * o.y + z * o.z; }
	V3 cross(const V3& o) const { return V3(y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x); }
	float len() const { return std::sqrt(dot(*this)); }
	V3 unit() const { float l = len(); return l > 1e-9f ? *this * (1.f / l) : V3(0, 1, 0); }
	float at(int i) const { return i == 0 ? x : i == 1 ? y : z; }
};

// x to the right, y up, z toward the front. yaw 0 looks from the front; `el` is
// how far above, radians.
struct Eye {
	V3 e, r, u, f;
	float k = 1.f;
	Vec o;
	void set(float yaw, float el, V3 target, float dist) {
		float ce = std::cos(el);
		f = V3(-std::sin(yaw) * ce, -std::sin(el), -std::cos(yaw) * ce);
		e = target - f * dist;
		r = V3(std::cos(yaw), 0.f, -std::sin(yaw));
		u = r.cross(f);
	}
	Vec raw(V3 p) const {
		V3 d = p - e;
		float z = std::max(1.f, d.dot(f));
		return Vec(d.dot(r) / z, -d.dot(u) / z);
	}
	Vec p(V3 q) const { return raw(q).mult(k).plus(o); }
	// the direction from the eye through a point of the picture
	V3 dir(Vec s) const { Vec q = s.minus(o).div(k); return f + r * q.x - u * q.y; }
	bool faces(V3 n, V3 on) const { return n.dot(e - on) > 0.f; }
	// scaled and moved so that every point lands inside `box`
	void fit(const std::vector<V3>& pts, Rect box) {
		Vec lo(1e9f, 1e9f), hi(-1e9f, -1e9f);
		for (const V3& q : pts) { Vec s = raw(q); lo = lo.min(s); hi = hi.max(s); }
		k = std::min(box.size.x / std::max(1e-6f, hi.x - lo.x), box.size.y / std::max(1e-6f, hi.y - lo.y));
		o = box.getCenter().minus(lo.plus(hi).mult(0.5f * k));
	}
};

// A view that a drag turns. Kept by the module, so a patch remembers it.
struct Turn {
	float yaw0, el0, yaw, el;
	Turn(float y, float e) : yaw0(y), el0(e), yaw(y), el(e) {}
	void reset() { yaw = yaw0; el = el0; }
	void drag(Vec d) {                       // px at 100% zoom
		yaw = std::remainder(yaw - d.x * 0.009f, 2.f * (float)M_PI);
		el = clamp(el + d.y * 0.007f, 0.14f, 1.35f);
	}
	void toJson(json_t* r) const {
		json_object_set_new(r, "camYaw", json_real(yaw));
		json_object_set_new(r, "camEl", json_real(el));
	}
	void fromJson(json_t* r) {
		json_t* j;
		if ((j = json_object_get(r, "camYaw")) && json_is_number(j)) yaw = std::remainder((float)json_number_value(j), 2.f * (float)M_PI);
		if ((j = json_object_get(r, "camEl")) && json_is_number(j)) el = clamp((float)json_number_value(j), 0.14f, 1.35f);
	}
};

inline bool insidePoly(const std::vector<Vec>& q, Vec p) {
	bool in = false;
	for (size_t i = 0, j = q.size() - 1; i < q.size(); j = i++)
		if ((q[i].y > p.y) != (q[j].y > p.y) && p.x < (q[j].x - q[i].x) * (p.y - q[i].y) / (q[j].y - q[i].y) + q[i].x) in = !in;
	return in;
}
inline std::vector<Vec> hullOf(std::vector<Vec> p) {
	std::sort(p.begin(), p.end(), [](const Vec& a, const Vec& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
	std::vector<Vec> h(2 * p.size() + 1);
	size_t k = 0;
	auto turn = [](Vec a, Vec b, Vec c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); };
	for (size_t i = 0; i < p.size(); i++) { while (k >= 2 && turn(h[k - 2], h[k - 1], p[i]) <= 0) k--; h[k++] = p[i]; }
	for (size_t i = p.size() - 1, t = k + 1; i > 0; i--) { while (k >= t && turn(h[k - 2], h[k - 1], p[i - 1]) <= 0) k--; h[k++] = p[i - 1]; }
	h.resize(k > 1 ? k - 1 : k);
	return h;
}

struct Box3 {
	V3 lo, hi;
	V3 c(int i) const { return V3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z); }
};

struct SolidPainter {
	NVGcontext* vg;
	const Eye& eye;
	float hair = mm2px(0.14f);
	SolidPainter(NVGcontext* vg, const Eye& e) : vg(vg), eye(e) { if (vg) nvgLineJoin(vg, NVG_ROUND); }

	// light from above, over the left shoulder
	static float light(V3 n) { return 0.85f + 0.15f * n.dot(V3(-0.36f, 0.83f, 0.43f)); }
	static NVGcolor times(NVGcolor c, float s) { return nvgRGBAf(c.r * s, c.g * s, c.b * s, c.a); }
	static NVGcolor shade(NVGcolor c, V3 n) { return times(c, light(n)); }

	// The harnesses keep a list of the flat faces painted, to compare the order they
	// went on with how far each is from the eye.
#ifdef SFS_SOLID_LOG
	static std::vector<std::vector<V3>>& log() { static std::vector<std::vector<V3>> l; return l; }
	void mark(const V3* v, int n) { log().push_back(std::vector<V3>(v, v + n)); }
#else
	void mark(const V3*, int) {}
#endif
	void path(const Vec* q, int n) {
		nvgBeginPath(vg);
		for (int i = 0; i < n; i++) i ? nvgLineTo(vg, q[i].x, q[i].y) : nvgMoveTo(vg, q[i].x, q[i].y);
		nvgClosePath(vg);
	}
	// a face and its hairline edge
	void fill(const Vec* q, int n, NVGcolor c, float edge = 0.86f) {
		path(q, n);
		nvgFillColor(vg, c); nvgFill(vg);
		nvgStrokeColor(vg, times(c, edge)); nvgStrokeWidth(vg, hair); nvgStroke(vg);
	}
	// a flat face, painted if it faces the eye; `away` is a point behind it
	bool face(const V3* v, int n, V3 away, NVGcolor c, float edge = 0.86f) {
		V3 nn = (v[1] - v[0]).cross(v[2] - v[0]).unit();
		if (nn.dot(v[0] - away) < 0.f) nn = nn * -1.f;
		if (!eye.faces(nn, v[0])) return false;
		Vec q[24];
		n = std::min(n, 24);
		for (int i = 0; i < n; i++) q[i] = eye.p(v[i]);
		mark(v, n);
		fill(q, n, shade(c, nn), edge);
		return true;
	}
	// Eight corners, numbered by bit: 1 right, 2 top, 4 front.
	void hexa(const V3* c, NVGcolor col, float edge = 0.86f) {
		static const int F[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
		V3 m;
		for (int i = 0; i < 8; i++) m = m + c[i] * 0.125f;
		for (int f = 0; f < 6; f++) { V3 v[4] = {c[F[f][0]], c[F[f][1]], c[F[f][2]], c[F[f][3]]}; face(v, 4, m, col, edge); }
	}
	void box(const Box3& b, NVGcolor col, float edge = 0.86f) {
		V3 c[8];
		for (int i = 0; i < 8; i++) c[i] = b.c(i);
		hexa(c, col, edge);
	}
	std::vector<Vec> outline(const V3* v, int n) const {
		std::vector<Vec> q;
		for (int i = 0; i < n; i++) q.push_back(eye.p(v[i]));
		return hullOf(q);
	}
	// a convex flat shape with thickness: `up` is its thickness and direction
	void slab(const std::vector<V3>& base, V3 up, NVGcolor col) {
		std::vector<Vec> all, cap;
		bool top = eye.faces(up, base[0] + up);
		for (const V3& b : base) { all.push_back(eye.p(b)); all.push_back(eye.p(b + up)); cap.push_back(all[all.size() - (top ? 1 : 2)]); }
		all = hullOf(all);
		fill(all.data(), (int)all.size(), times(col, 0.72f), 0.8f);
		fill(cap.data(), (int)cap.size(), shade(col, (up * (top ? 1.f : -1.f)).unit()));
	}
	static std::vector<V3> ring(V3 c, V3 axis, float r, int n = 20) {
		V3 w = axis.unit(), a = std::fabs(w.y) < 0.9f ? w.cross(V3(0, 1, 0)).unit() : w.cross(V3(1, 0, 0)).unit(), b = w.cross(a);
		std::vector<V3> v;
		for (int i = 0; i < n; i++) { float t = 2.f * (float)M_PI * i / n; v.push_back(c + a * (r * std::cos(t)) + b * (r * std::sin(t))); }
		return v;
	}
	void disc(V3 c, V3 axis, float r, NVGcolor col, float edge = 0.86f) {
		std::vector<Vec> q;
		for (const V3& v : ring(c, axis, r)) q.push_back(eye.p(v));
		fill(q.data(), (int)q.size(), col, edge);
	}
	// a turned piece: a run of radii along an axis, rounded by its shading
	struct Turned { float h, r; };
	void turned(V3 o, V3 axis, const Turned* t, int n, NVGcolor col) {
		V3 w = axis.unit();
		bool toward = eye.faces(w, o + w * t[n - 1].h);
		Vec d = eye.p(o + w * t[n - 1].h).minus(eye.p(o)), side(-d.y, d.x);
		side = side.norm() > 1e-3f ? side.normalize() : Vec(1, 0);
		if (side.x > 0.f) side = side.neg();         // the lit side is the left
		for (int j = 0; j < n - 1; j++) {
			int i = toward ? j : n - 2 - j;
			std::vector<Vec> q;
			for (int s = 0; s < 2; s++) for (const V3& v : ring(o + w * t[i + s].h, w, t[i + s].r)) q.push_back(eye.p(v));
			q = hullOf(q);
			Vec m = eye.p(o + w * t[i].h);
			float r = std::max(t[i].r, t[i + 1].r) * eye.k / std::max(1.f, (o - eye.e).dot(eye.f));
			path(q.data(), (int)q.size());
			Vec a = m.plus(side.mult(r)), b = m.minus(side.mult(r));
			nvgFillPaint(vg, nvgLinearGradient(vg, a.x, a.y, b.x, b.y, times(col, 0.93f), times(col, 0.66f)));
			nvgFill(vg);
			nvgStrokeColor(vg, times(col, 0.6f)); nvgStrokeWidth(vg, hair); nvgStroke(vg);
			int cap = toward ? i + 1 : i;
			if (t[cap].r > 0.f) disc(o + w * t[cap].h, w, t[cap].r, shade(col, toward ? w : w * -1.f));
		}
	}
	// a hole in a flat face: its floor, and the wall seen across it
	void hole(V3 c, V3 n, float r, float deep, NVGcolor wall, NVGcolor floor) {
		if (!eye.faces(n, c)) return;
		std::vector<Vec> rim, bed;
		for (const V3& v : ring(c, n, r)) rim.push_back(eye.p(v));
		for (const V3& v : ring(c - n.unit() * deep, n, r)) bed.push_back(eye.p(v));
		fill(rim.data(), (int)rim.size(), wall);
		// the floor shows only through the rim: both are convex, so clip one by the other
		std::vector<Vec> q = clip(bed, rim);
		if (q.size() > 2) { path(q.data(), (int)q.size()); nvgFillColor(vg, floor); nvgFill(vg); }
	}
	static std::vector<Vec> clip(std::vector<Vec> q, const std::vector<Vec>& by) {
		Vec m; for (const Vec& v : by) m = m.plus(v.mult(1.f / by.size()));
		for (size_t i = 0; i < by.size() && !q.empty(); i++) {
			Vec a = by[i], d = by[(i + 1) % by.size()].minus(a);
			auto side = [&](Vec p) { return d.x * (p.y - a.y) - d.y * (p.x - a.x); };
			float s = side(m) < 0.f ? -1.f : 1.f;
			std::vector<Vec> r;
			for (size_t j = 0; j < q.size(); j++) {
				Vec p = q[j], n = q[(j + 1) % q.size()];
				float u = s * side(p), v = s * side(n);
				if (u >= 0.f) r.push_back(p);
				if ((u >= 0.f) != (v >= 0.f)) r.push_back(p.plus(n.minus(p).mult(u / (u - v))));
			}
			q = r;
		}
		return q;
	}
	// what stands on the table darkens it a little, less further from it
	void shadow(const std::vector<V3>& foot, NVGcolor c) {
		for (int i = 9; i >= 0; i--) {
			std::vector<Vec> q;
			for (const V3& v : foot) for (const V3& g : ring(v, V3(0, 1, 0), 0.3f + 0.75f * i, 16)) q.push_back(eye.p(g));
			q = hullOf(q);
			path(q.data(), (int)q.size()); nvgFillColor(vg, c); nvgFill(vg);
		}
	}
	// from here to nvgRestore, x and y are mm on the plane at o, along ex and ey
	void onto(V3 o, V3 ex, V3 ey) {
		Vec p = eye.p(o), a = eye.p(o + ex).minus(p), b = eye.p(o + ey).minus(p);
		nvgSave(vg);
		nvgTransform(vg, a.x, a.y, b.x, b.y, p.x, p.y);
	}
};

// Solids to be painted back to front.
struct Scene {
	struct Item { Box3 b; std::function<void()> draw; };
	std::vector<Item> items;
	void add(const Box3& b, std::function<void()> f) { items.push_back({b, f}); }
	// a plane between them, with the eye on y's side of it
	static bool clear(const Box3& x, const Box3& y, V3 e) {
		for (int i = 0; i < 3; i++) {
			if (x.hi.at(i) <= y.lo.at(i) + 0.02f && e.at(i) > x.hi.at(i)) return true;
			if (y.hi.at(i) <= x.lo.at(i) + 0.02f && e.at(i) < x.lo.at(i)) return true;
		}
		return false;
	}
	// returns how many times no order was right, for the harness
	int paint(const Eye& eye) {
		int stuck = 0;
		std::vector<int> left;
		for (size_t i = 0; i < items.size(); i++) left.push_back((int)i);
		while (!left.empty()) {
			size_t pick = left.size();
			for (size_t a = 0; a < left.size() && pick == left.size(); a++) {
				bool ok = true;
				for (size_t b = 0; b < left.size() && ok; b++) ok = a == b || clear(items[left[a]].b, items[left[b]].b, eye.e);
				if (ok) pick = a;
			}
			if (pick == left.size()) { pick = 0; stuck++; }
			if (items[left[pick]].draw) items[left[pick]].draw();
			left.erase(left.begin() + pick);
		}
		return stuck;
	}
};

// A bellows: a wedge of pleated cloth hinged along one edge, and the board that
// closes it. `rim(x, h, a)` is the point at x across it, h from the hinge, swung out
// by a radians. Planes through the hinge separate the folds from each other and from
// the board.
typedef std::function<V3(float, float, float)> Rim;
inline float eyeSwing(const Eye& eye, const Rim& rim) {
	V3 o = rim(0.f, 0.f, 0.f), d = eye.e - o;
	return std::atan2(d.dot(rim(0.f, 1.f, 0.5f * (float)M_PI) - o), d.dot(rim(0.f, 1.f, 0.f) - o));
}
inline void paintBellows(SolidPainter& P, const Rim& rim, float halfW, float h, float swing, int pleats, NVGcolor cloth, std::function<void()> board) {
	const float in = 0.88f;
	float at = eyeSwing(P.eye, rim);
	int n = 2 * pleats;
	auto angle = [&](int s) { return swing * s / n; };
	auto edge = [&](int s, int side) {               // the cloth's edge at the s-th crease, every other one drawn in
		float k = s & 1 ? in : 1.f;
		return rim((side ? 1.f : -1.f) * (halfW - (1.f - k) * h), h * k, angle(s));
	};
	auto fold = [&](int s) {
		V3 core = rim(0.f, 0.5f * h, 0.5f * (angle(s) + angle(s + 1)));
		for (int side = 0; side < 2; side++) {
			V3 t[3] = {rim(side ? halfW : -halfW, 0.f, 0.f), edge(s, side), edge(s + 1, side)};
			if (!P.eye.faces(V3(side ? 1.f : -1.f, 0.f, 0.f), t[0])) continue;
			Vec v[3] = {P.eye.p(t[0]), P.eye.p(t[1]), P.eye.p(t[2])};
			P.mark(t, 3);
			P.fill(v, 3, SolidPainter::times(cloth, s & 1 ? 0.70f : 0.86f), 0.9f);
		}
		V3 q[4] = {edge(s, 0), edge(s, 1), edge(s + 1, 1), edge(s + 1, 0)};
		P.face(q, 4, core, cloth, 0.9f);
	};
	// piece s and the next, the board being the last, are parted by the plane at
	// angle(s + 1): whichever is on the far side of it from the eye goes first
	std::vector<char> done(n + 1, 0);
	auto beyond = [&](int s) { return std::sin(at - angle(s)) > 0.f; };
	std::function<void(int)> paint = [&](int s) {
		if (done[s]) return;
		done[s] = 1;
		if (s > 0 && beyond(s)) paint(s - 1);
		if (s < n && !beyond(s + 1)) paint(s + 1);
		if (s < n) fold(s); else board();
	};
	for (int s = 0; s <= n; s++) paint(s);
}

} // namespace sfs
