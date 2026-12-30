#pragma once
// ─── The link between Stem, Desk, Return and Booth ──────────────────────────
// Four modules that make one mixer without cables and without standing next to
// each other. Every one of them registers with a Net, one per Rack engine (Rack
// for DAWs runs several engines in one process), and finds the others there.
//
//   Stem    a channel strip; goes to a Desk
//   Desk    the sum of its Stems; can go to another Desk, as a submix
//   Return  one of a Desk's three sends, out to an effect and back
//   Booth  filter and compressor on a Desk's mix, before the Desk's level
//
// HOW THE AUDIO CROSSES. Rack steps all modules in parallel and waits for every
// one of them before it starts the next frame. A module writes what it sends into
// one of two cells, chosen by the frame number, and readers read the other, which
// was written on the frame before. No reader ever looks at a cell being written,
// so nothing is locked, and the delay is one sample, the same as a cable. Each
// cell carries its frame number: a module that is bypassed or has not run yet
// has an old number in it and is read as nothing.
//
// The lists in a Net only change in onAdd() and onRemove(), which Rack calls with
// the engine stopped. Which Desk a module goes to can change at any time: it is an
// atomic, and `version` tells the readers to work out their lists again.
//
// A LINK IS THE DESK'S OWN NUMBER (`uid`), not its module id, because pasting or
// importing a selection gives every module a new id. When a Desk is pasted into the
// patch it was copied from, the copy gets a new number, and the modules pasted
// along with it are moved to the copy (settle()).
#include <rack.hpp>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace mix {

static const int SENDS = 3;

// One frame of output, readable by any module on the frame after.
template <class T> struct Slot {
	struct Cell { int64_t frame = INT64_MIN; T v{}; };
	Cell c[2];
	T& write(int64_t f) { Cell& x = c[f & 1]; x.frame = f; return x.v; }
	const T* read(int64_t f) const { const Cell& x = c[(f - 1) & 1]; return x.frame == f - 1 ? &x.v : nullptr; }
};

struct StemMsg { float main[2], post[SENDS][2], pre[SENDS][2]; };
struct DeskMsg {
	float mix[2];                              // before the Desk's level, for its Booth
	float main[2], post[SENDS][2], pre[SENDS][2];   // to the Desk it goes to
	float send[SENDS][2];                      // for its Returns
};
struct RetMsg { float main[2]; };
struct FinMsg { float main[2]; bool limit; };

struct Net;
struct Node {
	enum Kind { STEM, DESK, RETURN, BOOTH };
	Kind kind;
	rack::engine::Module* module;
	Net* net = nullptr;
	const void* key = nullptr;
	// the number of the Desk it goes to: `want` is what the user chose, `link` what the
	// audio thread is using, which changes once the sound has faded out. 0 is none.
	std::atomic<uint64_t> want{0}, link{0};
	bool fromPatch = false;    // it had saved data when it was added
	bool follow = true;        // still going to the same Desk as its neighbour (see the widgets)
	std::string name, autoName;   // typed, and what to show when nothing is (UI thread)
	float fade = 1.f;          // audio thread
	float peak[2] = {0.f, 0.f};   // volts, for the meters
	bool muted = false;
	std::atomic<bool> solo{false};   // SOLO, set by the audio thread
	bool silenced = false;     // by another module's SOLO
	int soloParam = -1;
	int tick = 0;              // UI frames
	float rackX = 0.f, rackY = 0.f;   // where it is, for the Desk's list (UI thread)

	Node(Kind k, rack::engine::Module* m) : kind(k), module(m) {}
	virtual ~Node() {}
	virtual Node* lastLane() { return this; }     // the one at the right-hand end of its module
	uint64_t to(bool ui) const { return (ui ? want : link).load(std::memory_order_relaxed); }
	// Audio thread: 5 ms out, the new link, 5 ms in. `other` is another change that
	// has to happen in silence; returns true on the sample when it may.
	bool runFade(float dt, bool other = false);
	void meter(float l, float r, float decay) {
		l = std::fabs(l); r = std::fabs(r);
		peak[0] = l > peak[0] ? l : peak[0] * decay;
		peak[1] = r > peak[1] ? r : peak[1] * decay;
	}
	void linkToJson(json_t* root);
	void linkFromJson(json_t* root);
};
// One lane of a Stem. A Stem joins with all the lanes it could have, since the lists
// can only change with the engine stopped; `on` says which of them are open.
struct StemNode : Node {
	Slot<StemMsg> out;
	std::atomic<bool> on{true};
	int lane = 0;
	StemNode(rack::engine::Module* m) : Node(STEM, m) {}
};
struct RetNode : Node {
	Slot<RetMsg> out;
	std::atomic<int> letter{0};
	RetNode(rack::engine::Module* m) : Node(RETURN, m) {}
};
// What comes in at a Desk, listed by its audio thread each time the Net changes. The
// lists are given room for the whole Net by join(), so filling them allocates nothing.
struct DeskNode : Node {
	Slot<DeskMsg> out;
	uint64_t uid = 0;
	int colour = -1;
	std::atomic<bool> soloLocal{false};   // menu: a SOLO in this submix leaves the rest of the mixer alone
	std::vector<const StemNode*> stems;
	std::vector<const DeskNode*> kids;
	std::vector<const RetNode*> rets;
	DeskNode(rack::engine::Module* m) : Node(DESK, m) {}
};
struct FinNode : Node { Slot<FinMsg> out; FinNode(rack::engine::Module* m) : Node(BOOTH, m) {} };

static const int COLOURS = 8;

struct Net {
	std::vector<StemNode*> stems;
	std::vector<DeskNode*> desks;
	std::vector<RetNode*> rets;
	std::vector<FinNode*> fins;
	std::atomic<uint32_t> version{1};
	std::vector<Node*> fresh;                            // added with saved data, not settled yet
	std::vector<std::pair<uint64_t, uint64_t>> remap;    // pasted Desks: old number, new number

	DeskNode* find(uint64_t uid) const {
		if (uid) for (DeskNode* d : desks) if (d->uid == uid) return d;
		return nullptr;
	}
	// The first Desk that goes to no other.
	DeskNode* mainDesk(bool ui) const {
		for (DeskNode* d : desks) if (!d->to(ui)) return d;
		return nullptr;
	}
	// Where a Stem, a Return or a Booth goes. If its Desk is gone it goes to the main
	// one, and back to its own if that returns (an undone delete).
	DeskNode* deskOf(const Node* n, bool ui) const {
		DeskNode* d = find(n->to(ui));
		return d ? d : mainDesk(ui);
	}
	DeskNode* rawParent(const DeskNode* d, bool ui) const {
		uint64_t to = d->to(ui);
		if (!to) return nullptr;
		DeskNode* p = find(to);
		return p ? p : mainDesk(ui);
	}
	// The Desk a Desk goes to, or null. A ring of Desks goes nowhere.
	DeskNode* parentOf(const DeskNode* d, bool ui) const {
		DeskNode* p = rawParent(d, ui);
		const DeskNode* q = p;
		for (size_t i = 0; q && i <= desks.size(); i++) {
			if (q == d) return nullptr;
			q = rawParent(q, ui);
		}
		return q ? nullptr : p;      // still walking: a ring further up
	}
	bool feeds(const DeskNode* d, const DeskNode* target, bool ui) const {   // d reaches target
		for (size_t i = 0; d && i <= desks.size(); i++) { if (d == target) return true; d = rawParent(d, ui); }
		return false;
	}
	// The Booth that works on this Desk: the first one linked to it.
	FinNode* boothOf(const DeskNode* d, bool ui) const {
		for (FinNode* f : fins) if (deskOf(f, ui) == d) return f;
		return nullptr;
	}
	RetNode* returnOf(const DeskNode* d, int letter, bool ui) const {
		for (RetNode* r : rets) if (r->letter.load(std::memory_order_relaxed) == letter && deskOf(r, ui) == d) return r;
		return nullptr;
	}
	// Where a send of this letter ends up from this Desk: its own Return, or the nearest
	// one above it.
	RetNode* returnFrom(const DeskNode* d, int letter, bool ui) const {
		for (size_t i = 0; d && i <= desks.size(); i++) {
			if (RetNode* r = returnOf(d, letter, ui)) return r;
			d = parentOf(d, ui);
		}
		return nullptr;
	}
	// SOLO. It works within one mixer: a main Desk and everything that reaches it. A
	// submix can be set to keep the SOLOs of what goes to it to itself (`soloLocal`), so
	// each one has a Desk it reaches up to: its scope. While anything with a scope is
	// soloed, a Stem in that scope is heard only if it is soloed there itself, or if a
	// submix it goes through is. Returns are always heard, so a soloed Stem keeps its
	// effects.
	const DeskNode* rootOf(const DeskNode* d, bool ui) const {
		for (size_t i = 0; d && i <= desks.size(); i++) {
			const DeskNode* p = parentOf(d, ui);
			if (!p) return d;
			d = p;
		}
		return d;
	}
	bool anySolo(const DeskNode* root, bool ui) const {
		for (const StemNode* s : stems) if (s->solo && rootOf(deskOf(s, ui), ui) == root) return true;
		for (const DeskNode* d : desks) if (d->solo && d != root && rootOf(d, ui) == root) return true;
		return false;
	}
	// From the Desk it goes to, up. Null for a main Desk, whose SOLO only clears the others.
	const DeskNode* soloScope(const DeskNode* d, bool ui) const {
		for (size_t i = 0; d && i <= desks.size(); i++) {
			const DeskNode* p = parentOf(d, ui);
			if (!p || d->soloLocal) return d;
			d = p;
		}
		return d;
	}
	bool soloIn(const DeskNode* scope, bool ui) const {
		for (const StemNode* s : stems) if (s->solo && soloScope(deskOf(s, ui), ui) == scope) return true;
		for (const DeskNode* d : desks) if (d->solo && soloScope(parentOf(d, ui), ui) == scope) return true;
		return false;
	}
	bool heard(const StemNode* s, bool ui) const {
		// up from the Stem; `by` is the scope of the last SOLO met on the way. A scope never
		// ends below one already passed, so the last is the only one that can still count
		const DeskNode* d = deskOf(s, ui);
		const DeskNode* by = s->solo ? soloScope(d, ui) : nullptr;
		for (size_t i = 0; d && i <= desks.size(); i++) {
			const DeskNode* p = parentOf(d, ui);
			if ((!p || d->soloLocal) && by != d && soloIn(d, ui)) return false;
			if (p && d->solo) by = soloScope(p, ui);
			d = p;
		}
		return true;
	}
	void changed() { version.fetch_add(1, std::memory_order_release); }

	// UI thread. A paste adds all its modules in one go; by the next time anything is
	// drawn or saved they are all here, and those that came with a copied Desk move to it.
	void settle() {
		if (fresh.empty() && remap.empty()) return;
		for (Node* n : fresh)
			for (const std::pair<uint64_t, uint64_t>& m : remap)
				if (n->want == m.first) { n->want = m.second; break; }
		fresh.clear();
		remap.clear();
	}
};

struct Nets {
	std::mutex mu;
	std::map<const void*, std::unique_ptr<Net>> map;
	static Nets& get() { static Nets n; return n; }
};

inline uint64_t newUid() { return (rack::random::u64() >> 2) | 1u; }

template <class T, class U> inline void drop(std::vector<T*>& v, U* x) {
	for (size_t i = 0; i < v.size(); i++) if (static_cast<U*>(v[i]) == x) { v.erase(v.begin() + i); return; }
}

// From onAdd(). `key` is the engine.
inline void join(Node* n, const void* key) {
	Nets& all = Nets::get();
	std::lock_guard<std::mutex> lock(all.mu);
	std::unique_ptr<Net>& p = all.map[key];
	if (!p) p.reset(new Net);
	Net* net = p.get();
	if (n->kind == Node::DESK) {
		DeskNode* d = static_cast<DeskNode*>(n);
		if (!d->uid) d->uid = newUid();
		else if (net->find(d->uid)) {
			uint64_t old = d->uid;
			d->uid = newUid();
			net->remap.push_back({old, d->uid});
		}
		if (!d->fromPatch) {
			DeskNode* m = net->mainDesk(true);
			d->want = m ? m->uid : 0;
		}
		for (int c = 0; d->colour < 0; c++) {
			bool used = false;
			for (DeskNode* o : net->desks) used |= o->colour == c;
			if (!used || c >= COLOURS) d->colour = c % COLOURS;
		}
		net->desks.push_back(d);
	}
	else if (n->kind == Node::STEM) net->stems.push_back(static_cast<StemNode*>(n));
	else if (n->kind == Node::RETURN) net->rets.push_back(static_cast<RetNode*>(n));
	else net->fins.push_back(static_cast<FinNode*>(n));
	if (n->fromPatch) net->fresh.push_back(n);
	for (DeskNode* d : net->desks) {
		d->stems.reserve(net->stems.size());
		d->kids.reserve(net->desks.size());
		d->rets.reserve(net->rets.size());
	}
	n->net = net;
	n->key = key;
	n->link = n->want.load();
	net->changed();
}

// From onRemove().
inline void leave(Node* n) {
	Nets& all = Nets::get();
	std::lock_guard<std::mutex> lock(all.mu);
	Net* net = n->net;
	if (!net) return;
	drop(net->stems, n); drop(net->desks, n); drop(net->rets, n); drop(net->fins, n); drop(net->fresh, n);
	n->net = nullptr;
	net->changed();
	if (net->stems.empty() && net->desks.empty() && net->rets.empty() && net->fins.empty()) all.map.erase(n->key);
}

// Audio thread: SOLO has been pressed, or this one has been bypassed.
inline void setSolo(Node* n, bool on) {
	if (n->solo == on) return;
	n->solo = on;
	if (n->net) n->net->changed();
}

inline bool Node::runFade(float dt, bool other) {
	uint64_t w = want.load(std::memory_order_relaxed);
	bool move = w != link.load(std::memory_order_relaxed);
	if (move || other) {
		fade -= dt / 0.005f;
		if (fade > 0.f) return false;
		fade = 0.f;
		if (move) link.store(w, std::memory_order_relaxed);
		if (net) net->changed();
		return true;
	}
	if (fade < 1.f) fade = std::min(fade + dt / 0.005f, 1.f);
	return false;
}

inline void Node::linkToJson(json_t* root) {
	if (net) net->settle();
	json_object_set_new(root, "desk", json_integer((json_int_t)want.load()));
	json_object_set_new(root, "follow", json_boolean(follow));
	if (!name.empty()) json_object_set_new(root, "name", json_string(name.c_str()));
}
inline void Node::linkFromJson(json_t* root) {
	fromPatch = true;
	json_t* j = json_object_get(root, "desk");
	if (json_is_integer(j)) want = (uint64_t)json_integer_value(j);
	j = json_object_get(root, "follow");
	follow = j ? json_boolean_value(j) : false;
	j = json_object_get(root, "name");
	name = json_is_string(j) ? json_string_value(j) : "";
}

// ── gains ───────────────────────────────────────────────────────────────────
inline void slew(float& y, float t, float k) {
	y += (t - y) * k;
	if (std::fabs(t - y) < 1e-5f) y = t;
}
// LEVEL and the sends are square laws: gain = v * v, so v = sqrt(2) is +6 dB.
struct GainQuantity : rack::engine::ParamQuantity {
	std::string getDisplayValueString() override {
		float g = getValue() * getValue();
		return g < 1e-4f ? "-inf" : rack::string::f("%+.1f", 20.f * std::log10(g));
	}
	std::string getUnit() override { return " dB"; }
	void setDisplayValueString(std::string s) override {
		if (s.find("inf") != std::string::npos) { setValue(0.f); return; }
		float db;
		if (std::sscanf(s.c_str(), "%f", &db) == 1) setValue(std::pow(10.f, db / 40.f));
	}
};
// 0 to 10 V, and full where nothing is patched.
inline float levelCv(rack::engine::Input& in) {
	return in.isConnected() ? rack::math::clamp(in.getVoltage() * 0.1f, 0.f, 1.f) : 1.f;
}
inline float meterDecay(float dt) { return std::exp(-dt / 0.18f); }   // about 48 dB a second

} // namespace mix
