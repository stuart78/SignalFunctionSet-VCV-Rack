#!/usr/bin/env python3
"""Generate a panel reticule SVG from a module's widget constructor.

The widget code is the single source of truth for where controls sit, so this
reads the positions straight out of it rather than asking anyone to keep a
second copy in sync. Run it again after moving anything:

    python3 tools/panel_reticules.py crystal chime fill chance

Conventions it enforces (see docs/conventions/panel-reticules.md):
  * one shape per element, so a reticule can be dragged as a unit
  * controls drawn at 99% of the real component, centred on the real position
  * screens at 100%, filled with the display blue
"""
import glob
import keyword
import math
import os
import json
import re
import sys

MM = 2.952756                      # Rack SVG px per mm (75 dpi)
HPMM = 5.08                        # 1HP — the layout grid, in both axes
def hp(n): return n * HPMM
SCALE = 0.99                       # controls sit at 99%
DISPLAY_BLUE = "#1a1a32"           # the same deep blue the displays clear to
PANEL = "#f0f0f0"
RETICULE = "#b2b2b2"               # matches the existing hand-drawn panels
PLATE = "#1a1a1a"                  # dark inset grouping a section
# Held in mm, not panel units, because a panel may be authored at a larger scale
# so its quarter-HP grid comes out integral (tools/figma_panel_template.py). A
# file's own units-per-mm then scales these, and a 75dpi file is unchanged.
# Radii as the designer's 2026-09 panels draw them (canon, flock, spool): plates
# 1.35 mm (16 units at their 300 dpi), screens 1.27 mm (15).
PLATE_R_MM = 1.35                  # corner radius
SCREEN_R_MM = 1.27
STROKE_MM = 0.5 / MM               # reticule hairline

# Real component sizes, read from Rack's own ComponentLibrary (px).
SIZES = {
    "RoundHugeBlackKnob": (53.859, 53.859), "RoundLargeBlackKnob": (36.0, 36.0),
    "RoundBlackKnob": (28.348, 28.348), "RoundSmallBlackKnob": (22.676, 22.676),
    "Trimpot": (17.856, 17.859), "PJ301MPort": (23.7, 23.7),
    "ThemedPJ301MPort": (23.7, 23.7), "Jack": (23.7, 23.7),   # sfs::Jack
    "Rogan1PBlue": (31.398, 31.398), "Rogan1PSBlue": (39.684, 39.684),
    "Rogan2PBlue": (34.293, 34.293), "Rogan3PBlue": (41.762, 41.762),
    "Rogan3PSBlue": (51.844, 51.844), "Rogan5PSGray": (59.527, 59.527),
    "Rogan1PWhite": (31.398, 31.398), "PlayCtlKnob": (31.398, 31.398), "Rogan2PWhite": (34.293, 34.293),
    "Rogan3PSWhite": (51.844, 51.844),
    "CKSS": (14.0, 20.641), "CKSSThree": (13.457, 28.348),
    "VCVButton": (18.0, 18.0), "VCVLightBezel": (21.26, 21.26),
    "VCVLightLatch": (18.0, 18.0), "VCVLightButton": (18.0, 18.0), "Fader": (19.843, 33.0 * MM), "VCVSlider": (19.843, 76.535),
    "ChimeExciteSlider": (30.48 * MM, 5.08 * MM),    # custom horizontal slider
    "WheelPitchSlider": (6.4 * MM, 16.0 * MM), "WheelLevelSlider": (6.4 * MM, 26.0 * MM),
    "TinyLight": (1.0 * MM, 1.0 * MM), "SmallLight": (2.0 * MM, 2.0 * MM),
    "MediumLight": (3.0 * MM, 3.0 * MM), "LargeLight": (5.0 * MM, 5.0 * MM),
}
ROUND = ("Knob", "Rogan", "Trimpot", "PJ301MPort", "Jack", "VCVButton", "VCVLightBezel",
         "VCVLightLatch", "Light")


def component(call):
    """Component class from create*Centered<X<Y<Z>>>(...) — outermost wins."""
    # `\s*` on both sides of the `<`: key.cpp writes `createInputCentered <PJ301MPort>`
    # and without it every one of Key's channel controls was silently skipped.
    # a namespace is dropped, so sfs::Jack reads as Jack
    m = re.search(r"create\w*?Centered\s*<\s*((?:[A-Za-z0-9_]+::)*)([A-Za-z0-9_]+)", call)
    return m.group(2) if m else None


def widget_source(src, module):
    """The body of struct <Module>Widget's constructor."""
    m = re.search(r"struct %sWidget\s*:\s*ModuleWidget\s*\{(.*?)\n\};" % module,
                  src, re.S)
    return m.group(1) if m else ""


def evaluate(expr, env):
    """Positions may be written on the 1HP grid as hp(n), so the grid helper has
    to exist in the evaluation namespace too."""
    # strip C++ float suffixes: 76.31f, 4.f and .5f all appear in these widgets
    e = re.sub(r"(?<=[\d.])f\b", "", expr)
    e = e.replace("M_PI", "3.141592653589793")
    e = re.sub(r"\(\s*(?:float|int|double)\s*\)", "", e)
    e = e.replace("std::", "").replace("::", "_")
    ns = dict(env)
    # A C++ local may be named `as`, `is`, `in`, `not`, `lambda`... all legal
    # there and all reserved here. Gravity names its sector angle `as`, and the
    # SyntaxError that caused took twelve controls off the panel in silence.
    for name in [n for n in ns if keyword.iskeyword(n)]:
        ns[name + "__kw"] = ns.pop(name)
        e = re.sub(r"\b%s\b" % re.escape(name), name + "__kw", e)
    ns.setdefault("hp", hp)
    for fn in ("sin", "cos", "tan", "sqrt", "floor", "ceil", "fabs", "pow", "atan2"):
        ns.setdefault(fn, getattr(math, fn))
    ns.setdefault("M_PI", math.pi)
    return float(eval(e, {"__builtins__": {}}, ns))


def constants(seed, *sources):
    """Constants the position expressions refer to, from widget body and file
    scope alike. Handles `const float a = 1.f, b = 2.f;` — declaring several per
    line is normal in these widgets and missing them silently drops controls."""
    env = dict(seed)
    for text in sources:
        for m in re.finditer(r"(?:static\s+)?const\s+float\s+(\w+)\s*\[\s*\w*\s*\]\s*=\s*\{([^}]*)\}", text):
            # Each element is EVALUATED, not just parsed as a literal: a column
            # table written on the grid is `{hp(3), hp(8), ...}`, and reading
            # only bare numbers silently dropped every control that used one.
            try:
                env[m.group(1)] = [evaluate(v, env)
                                   for v in m.group(2).split(",") if v.strip()]
            except Exception:
                pass
        for m in re.finditer(r"(?:static\s+)?const\s+int\s+(\w+)\s*=\s*(-?\d+)\s*;", text):
            env.setdefault(m.group(1), float(m.group(2)))
        for m in re.finditer(r"(?:static\s+)?const\s+float\s+([^;\[]+);", text):
            for decl in m.group(1).split(","):
                if "=" not in decl:
                    continue
                name, _, val = decl.partition("=")
                try:
                    env[name.strip()] = evaluate(val, env)
                except Exception:
                    pass
    return env


def struct_arrays(*sources):
    """`const S arr[N] = {{...}, ...}` as {(arr, field): [v0, v1, ...]}.

    A widget that states a column as a table of structs is not being clever, it
    is being readable -- but `lc[i].py` is opaque to an expression evaluator, so
    without this every control in such a loop is dropped without a word."""
    out = {}
    for text in sources:
        for sm in re.finditer(r"struct\s+(\w+)\s*\{([^}]*)\}\s*;", text):
            sname, fields = sm.group(1), re.findall(r"\b(?:int|float|bool)\s+([\w,\s]+);", sm.group(2))
            names = [f.strip() for grp in fields for f in grp.split(",") if f.strip()]
            if not names:
                continue
            for am in re.finditer(r"(?:static\s+)?const\s+%s\s+(\w+)\s*\[[^\]]*\]\s*=\s*\{(.*?)\}\s*;"
                                  % re.escape(sname), text, re.S):
                arr, body = am.group(1), am.group(2)
                rows = re.findall(r"\{([^{}]*)\}", body)
                for fi, fname in enumerate(names):
                    vals = []
                    for row in rows:
                        cells = [c.strip() for c in row.split(",")]
                        if fi >= len(cells):
                            vals.append(None); continue
                        cell = cells[fi].strip()
                        if cell in ("true", "false"):
                            vals.append(1.0 if cell == "true" else 0.0)
                            continue
                        try:
                            vals.append(float(cell.rstrip("f")))
                        except ValueError:
                            vals.append(None)      # an enum name, not a coordinate
                    out[(arr, fname)] = vals
    return out


def struct_strings(*sources):
    """`const S arr[N] = {{..., "NAME"}, ...}` as {(arr, field): ["NAME", ...]}.

    struct_arrays deliberately keeps only int/float fields, because it exists to
    resolve coordinates. Label text lives in the same tables as `const char*`,
    and without this a panel that states its jack row as a table -- which is the
    readable way to write it -- exports with every one of those labels missing.
    """
    out = {}
    for text in sources:
        for sm in re.finditer(r"struct\s+(\w+)\s*\{([^}]*)\}\s*;", text):
            sname = sm.group(1)
            # field order must match the initialiser, so read ALL fields, then
            # record which of them are strings.
            decls = re.findall(r"\b(?:const\s+char\s*\*|int|float|bool)\s+([\w,\s]+);",
                               sm.group(2))
            kinds = re.findall(r"\b(const\s+char\s*\*|int|float|bool)\s+[\w,\s]+;",
                               sm.group(2))
            names, isstr = [], []
            for kind, grp in zip(kinds, decls):
                for f in grp.split(","):
                    if f.strip():
                        names.append(f.strip())
                        isstr.append("char" in kind)
            if not any(isstr):
                continue
            for am in re.finditer(r"(?:static\s+)?const\s+%s\s+(\w+)\s*\[[^\]]*\]\s*=\s*\{(.*?)\}\s*;"
                                  % re.escape(sname), text, re.S):
                arr, abody = am.group(1), am.group(2)
                rows = re.findall(r"\{([^{}]*)\}", abody)
                for fi, fname in enumerate(names):
                    if not isstr[fi]:
                        continue
                    vals = []
                    for row in rows:
                        cells = split_top(row)
                        cell = cells[fi].strip() if fi < len(cells) else ""
                        m = re.match(r'^"(.*)"$', cell)
                        vals.append(m.group(1) if m else None)
                    out[(arr, fname)] = vals
    return out


def split_top(row):
    """Split a struct initialiser on commas that are not inside quotes."""
    out, cur, q = [], "", False
    for ch in row:
        if ch == '"':
            q = not q
        if ch == "," and not q:
            out.append(cur); cur = ""; continue
        cur += ch
    out.append(cur)
    return out


def vec_args(text, start=0):
    """The two expressions inside the first mm2px(Vec( ... )) at or after `start`.
    Split on the top-level comma with balanced parens -- a naive [^)]+ truncates
    hp(2) to "hp(2" the moment positions are written on the grid."""
    m = re.search(r"mm2px\(\s*Vec\(", text[start:])
    if not m:
        return None
    i = start + m.end()
    depth, j, comma = 1, i, -1
    while j < len(text):
        if text[j] == "(":
            depth += 1
        elif text[j] == ")":
            depth -= 1
            if depth == 0:
                break
        elif text[j] == "," and depth == 1:
            comma = j
        j += 1
    if comma < 0 or depth != 0:
        return None
    return text[i:comma], text[comma + 1:j], j


def vec_var(name, scope):
    """`Vec gp(x, y);` or `Vec gp = Vec(x, y);` -> the two expressions.

    Gravity builds its sector ring in polar coordinates and passes the Vec, so
    mm2px(gp) carries no coordinates at the call site at all. Twelve jacks and
    twelve lights were missing from its export because of it."""
    m = re.search(r"Vec\s+%s\s*(?:=\s*Vec\s*)?\(" % re.escape(name), scope)
    if not m:
        return None
    i, depth, j, comma = m.end(), 1, m.end(), -1
    while j < len(scope):
        if scope[j] == "(": depth += 1
        elif scope[j] == ")":
            depth -= 1
            if depth == 0: break
        elif scope[j] == "," and depth == 1: comma = j
        j += 1
    if comma < 0 or depth != 0:
        return None
    return scope[i:comma], scope[comma + 1:j]


def loop_ranges(body, env, extra_defs):
    """Every `for (int v = 0; v < N; v++)` as (var, count, start, end), where the
    range is found by matching braces — testing whether the loop variable appears
    in the position text instead would fire on the `c` in `Vec`."""
    out = []
    # The bound may be qualified -- `i < SlideXMessage::NCH` is how an expander
    # states its own width. Without the `::` this matched nothing and every row
    # in the loop was dropped in silence, which is the one thing this tool must
    # not do; SLIDE X exported with zero reticules that way.
    for m in re.finditer(r"for\s*\(\s*int\s+(\w+)\s*=\s*0;\s*\1\s*<\s*([A-Za-z0-9_:]+)\s*;", body):
        n = m.group(2)
        if not n.isdigit():
            bare = n.split("::")[-1]
            n = env.get(n, extra_defs.get(n, env.get(bare, extra_defs.get(bare, 0))))
        n = int(n or 0)
        if not n:
            continue
        i = body.find("{", m.end())
        nl = body.find("\n", m.end())
        if i < 0 or (nl >= 0 and i > nl):        # braceless single-statement body
            end = body.find(";", m.end()) + 1
            out.append((m.group(1), n, m.end(), end))
            continue
        depth, j = 0, i
        while j < len(body):
            if body[j] == "{":
                depth += 1
            elif body[j] == "}":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        out.append((m.group(1), n, i, j))
    return out


def collect(body, env, extra_defs):
    """Every placed element as (kind, cx_px, cy_px, w_px, h_px)."""
    out = []
    env = dict(env)
    env.update(extra_defs)
    tables = struct_arrays(body)

    # displays / custom children: box.pos + box.size in mm
    for m in re.finditer(r"(\w+)->box\.pos\s*=\s*(mm2px.*?);\s*\1->box\.size\s*=\s*(mm2px.*?);",
                         body, re.S):
        try:
            pv, sv = vec_args(m.group(2)), vec_args(m.group(3))
            if not pv or not sv:
                continue
            x, y = evaluate(pv[0], env), evaluate(pv[1], env)
            w, h = evaluate(sv[0], env), evaluate(sv[1], env)
            if w >= 20.0 and h >= 8.0:       # a thin text readout is not a screen; Count's strip is
                out.append(("screen", (x + w / 2) * MM, (y + h / 2) * MM, w * MM, h * MM))
        except Exception:
            pass

    loops = loop_ranges(body, env, extra_defs)

    for call in re.finditer(r"(add(?:Param|Input|Output|Child))\s*\((.*?)\);", body, re.S):
        text = call.group(2)
        pos = vec_args(text)
        comp = component(text)
        if not comp:
            continue
        # the position may have been built into a Vec first
        indirect = None
        if not pos:
            vm = re.search(r"mm2px\s*\(\s*(\w+)\s*\)", text)
            indirect = vm.group(1) if vm else None
            if not indirect:
                continue
        size = None
        for key, val in SIZES.items():
            if key in comp:
                size = val
                break
        if size is None:
            size = SIZES["PJ301MPort"] if "Port" in comp else SIZES["Trimpot"]

        # innermost enclosing loop, plus any `float v = ...;` it declares
        var, count, locals_src = None, 1, ""
        for lv, lc, ls, le in loops:
            if ls <= call.start() <= le:
                var, count = lv, lc
                locals_src = body[ls:le]
        decls = re.findall(r"float\s+(\w+)\s*=\s*([^;]+);", locals_src) if var else []
        if indirect:
            pos = vec_var(indirect, locals_src) or vec_var(indirect, body)
            if not pos:
                continue

        for i in range(count):
            e = dict(env)
            px, py = pos[0], pos[1]
            if var:
                e[var] = i
                # `lc[i].py` -> the value in row i of the table
                for (arr, field), vals in tables.items():
                    if i < len(vals) and vals[i] is not None:
                        pat = r"\b%s\s*\[\s*%s\s*\]\s*\.\s*%s\b" % (
                            re.escape(arr), re.escape(var), re.escape(field))
                        px = re.sub(pat, repr(vals[i]), px)
                        py = re.sub(pat, repr(vals[i]), py)
                for name, expr in decls:
                    try:
                        e[name] = evaluate(expr, e)
                    except Exception:
                        pass
            try:
                x, y = evaluate(px, e), evaluate(py, e)
            except Exception as err:
                print("    DROPPED %s at %s: cannot evaluate (%s, %s) -- %s"
                      % (comp, call.group(1), px.strip(), py.strip(), err))
                break
            kind = "round" if any(r in comp for r in ROUND) else "flat"
            out.append((kind, x * MM, y * MM, size[0], size[1]))
    return out


def group_range(svg, gid):
    """Balanced <g id="gid"> ... </g> span, tolerating nested groups."""
    m = re.search(r'<g id="%s"[^>]*>' % re.escape(gid), svg)
    if not m:
        return None
    i, depth = m.end(), 1
    for tag in re.finditer(r"<g\b[^>]*>|</g>", svg[m.end():]):
        depth += 1 if tag.group(0).startswith("<g") else -1
        if depth == 0:
            return (m.start(), m.end(), m.end() + tag.start(), m.end() + tag.end())
    return None


def inner_corners(plates, r=PLATE_R_MM):
    """The inward corners where two overlapping plates make an L: (x, y, dx, dy),
    with dx, dy pointing out of both plates, to be rounded like the outer ones."""
    out = []
    for i, (ax, ay, aw, ah) in enumerate(plates):          # a's vertical side
        for j, (bx, by, bw, bh) in enumerate(plates):      # b's horizontal side
            if i == j:
                continue
            for x, dx in ((ax, -1), (ax + aw, 1)):
                for y, dy in ((by, -1), (by + bh, 1)):
                    if bx + r <= x <= bx + bw - r and ay + r <= y <= ay + ah - r:
                        out.append((x, y, dx, dy))
    return out

def art_shapes(elems, indent="    ", plates=(), upmm=MM, screens="filled"):
    """What the player SEES: the dark plates and the screens.

    `screens="none"` is for a module that draws its display straight onto the
    faceplate with no slab behind it. This file is BOTH the designer's guide and
    the panel Rack renders, so emitting the blue rect anyway would put the slab
    back on every regeneration -- which it did, silently, the first time Wheel
    was regenerated after its background was removed."""
    out = []
    pr, sr = PLATE_R_MM * upmm, SCREEN_R_MM * upmm
    for (x, y, w, h) in plates:
        out.append(f'{indent}<rect x="{x:.2f}" y="{y:.2f}" width="{w:.2f}" '
                   f'height="{h:.2f}" rx="{pr:.2f}" fill="{PLATE}"/>')
    for (x, y, dx, dy) in inner_corners(plates, pr):
        e = 0.2 * upmm                                     # tucked under both plates, so no seam shows
        out.append(f'{indent}<path d="M{x + dx * pr:.2f} {y:.2f}A{pr:.2f} {pr:.2f} 0 0 {0 if dx == dy else 1} {x:.2f} {y + dy * pr:.2f}'
                   f'H{x - dx * e:.2f}V{y - dy * e:.2f}H{x + dx * pr:.2f}Z" fill="{PLATE}"/>')
    if screens == "none":
        return out
    for k, cx, cy, w, h in elems:
        if k == "screen":
            out.append(f'{indent}<rect x="{cx-w/2:.2f}" y="{cy-h/2:.2f}" width="{w:.2f}" '
                       f'height="{h:.2f}" rx="{sr:.2f}" fill="{DISPLAY_BLUE}"/>')
    return out


def guide_shapes(elems, indent="    ", upmm=MM):
    """The placement guides. These are for DRAWING against and are hidden in the
    shipped panel — Rack covers most of them with the components, but not all,
    and a stray outline on a finished faceplate reads as a mistake."""
    out = []
    sw = STROKE_MM * upmm
    for k, cx, cy, w, h in elems:
        if k == "round":
            out.append(f'{indent}<circle cx="{cx:.2f}" cy="{cy:.2f}" r="{w/2*SCALE:.2f}" '
                       f'fill="none" stroke="{RETICULE}" stroke-width="{sw:.2f}"/>')
        elif k == "flat":
            out.append(f'{indent}<rect x="{cx-w*SCALE/2:.2f}" y="{cy-h*SCALE/2:.2f}" '
                       f'width="{w*SCALE:.2f}" height="{h*SCALE:.2f}" rx="{w*0.12:.2f}" '
                       f'fill="none" stroke="{RETICULE}" stroke-width="{sw:.2f}"/>')
    return out


def splice(path, old, elems, plates=(), upmm=MM, screens="filled", wmm=None, logo_top=6.35):
    """Rewrite the two layers this tool owns -- PanelArt and Reticules -- and
    leave every other layer of the designer's file alone. PanelArt carries the
    Signal Function Set mark top right, placed as the designer places it
    (tools/panel_logo.py), so a code-drawn panel is not missing it."""
    art = art_shapes(elems, "    ", plates, upmm, screens)
    if wmm:
        import panel_logo
        art.append(panel_logo.group(wmm, upmm, top=logo_top))
    guides = guide_shapes(elems, "    ", upmm)
    out = old
    for gid in ("Screens", "PanelArt", "Reticules"):   # drop whatever is there now
        r = group_range(out, gid)
        if r:
            out = out[:r[0]] + out[r[3]:]
    block = ('  <g id="PanelArt">\n' + "\n".join(art) + "\n  </g>\n"
             '  <g id="Reticules" style="display:none">\n'
             + "\n".join(guides) + "\n  </g>\n")
    out = out.replace("</svg>", block + "</svg>")
    out = re.sub(r"\n\s*\n", "\n", out)
    open(path, "w").write(out)
    return sum(1 for e in elems if e[0] != "screen"), sum(1 for e in elems if e[0] == "screen")


# Dark plates: the inset slabs that group a section. Rack draws components on
# top of their own footprint, so a plate is one of the few things in the SVG the
# player actually sees. Stated in mm as (x, y, w, h) — design intent, so it lives
# here rather than being inferred from control positions.
PLATES = {
    # every jack is at the foot, so the only thing separating the four outputs
    # from the three CV inputs beside them is this plate
    "slice": [(60.96, 109.98, 47.50, 17.10)],   # mm, read from the design file
    # the output matrix, one row per lane, plus LOOP under it. Tall enough to
    # carry the column labels, which sit above the first row of jacks.
    "trace": [(146.00, 7.50, 25.20, 63.10)],
    # A plate bleeds about a cell past its outermost control -- enough to read as
    # a region rather than a box, without running the width of the panel.
    "chime": [(hp(7.25), hp(13.5), hp(20.0), hp(6.0)),   # the eight note out rows
              (hp(22.25), hp(21.5), hp(5.0), hp(3.25))], # the stereo mix pair
    "crystal": [],
    # the three outputs at the foot, so they read as a group against the
    # three inputs beside them
    # PHASE is an OUTPUT, so it belongs on the plate with the other two.
    # Left off it, its label was drawn in the on-plate white and vanished
    # into the light panel.
    "helix": [(41.0, 100.33, 39.0, 16.17)],     # top raised 2026-10-05 for the measured label gap
    # the five outputs at the foot, right of the startle button
    "flock": [(40.64, 114.5, 50.8, 13.0)],
    # each channel's V/OCT + GATE pair at the foot
    "count": [],
    # the three outputs at the foot
    "carillon": [(87.5, 110.5, 43.5, 13.5)],
    "strata": [(44.45, 110.49, 72.39, 16.51)],
    # the two outputs at the foot
    "cistern": [(80.01, 110.49, 26.67, 16.51)],
    # the CV, GATE, L and R columns of the eight channel rows
    "hocket": [(65.53, 12.70, 41.66, 114.30)],
    # each lane's L over R, then the mix on its own plate
    "concrete": [(89.92, 95.25, 51.31, 30.73), (144.53, 95.25, 13.21, 30.73)],
    "concretein": [],
    # the three outputs at the foot
    "canopy": [(82.55, 110.49, 57.79, 16.51)],
    # the two outputs at the foot
    "pole": [(62.23, 110.49, 34.29, 16.51)],
    "stray": [(35.56, 110.49, 40.64, 16.51)],
    # the three outputs at the foot
    "stagger": [(59.69, 110.49, 36.83, 16.51)],
    "return": [(1.27, 110.49, 17.78, 16.51)],
    "desk": [(24.13, 110.49, 21.59, 16.51)],
    "garamut": [(62.23, 110.49, 34.29, 16.51)],
    # EOC and the output grid
    "battery": [(104.14, 80.01, 63.5, 46.99)],
    "wake": [(93.98, 73.66, 41.91, 50.8)],
    # the two outputs at the foot
    "diapason": [(171.45, 110.49, 26.67, 16.51)],
    # the six outputs at the foot
    "incquencer": [(81.28, 110.49, 86.36, 16.51)],
    "incquencerout": [(10.16, 12.70, 50.8, 114.30)],
    # the inverted pair, then the pair the right way up
    "mirror": [(5.08, 45.72, 20.32, 81.28), (35.56, 45.72, 20.32, 81.28)],
    "descant": [(116.84, 74.93, 40.64, 49.53), (101.6, 109.22, 25.4, 15.24)],
    # the three outputs at the foot
    "shruti": [(93.98, 110.49, 43.18, 16.51)],
    "harmonium": [(119.38, 110.49, 39.37, 16.51)],
    "squeezebox": [(82.55, 110.49, 39.37, 16.51)],
    "shiver": [(78.74, 112.40, 50.8, 14.60)],
    "churn": [(99.695, 36.83, 67.945, 54.61)],
    "canon": [],
    "brigade": [(41.0, 100.33, 39.0, 16.17)],
    # only the MIX pair. The per-tape outs are interleaved with their inputs so
    # each tape keeps its own column, and a plate over that row would cover four
    # inputs too.
    "loop": [(78.9, 111.5, 25.5, 15.0)],
    "fill": [(117.0, 8.0, 43.0, 116.0)],           # swing + the three output columns
    "chance": [],
    # the four channels read as one block, so they sit on one plate
    "key": [(hp(0.8), hp(16.6), hp(12.6), hp(9.0))],
    "slide": [(hp(18.2), hp(22.6), hp(7.0), hp(2.9))],
    # the eight string columns, and the mix pair at the foot
    "loom": [(hp(6.2), hp(15.8), hp(19.0), hp(4.7)),
             (hp(23.5), hp(20.9), hp(4.2), hp(2.9))],
    "slidex": [], "opmorph": [], "gravity": [],
    # MIN and MAX columns joined by the A-D row: the old art's U, in three rects
    "drift": [(0.85, 91.44, 10.93, 32.17), (38.18, 91.44, 11.77, 32.17),
              (0.85, 108.37, 49.10, 15.24)],
}

MODULES = {
    "crystal": ("Crystal", "src/crystal.cpp", "res/crystal.svg", {"CR_NL": 4}),
    "chime":   ("Chime",   "src/chime.cpp",   "res/chime.svg",   {"CHIME_NCH": 8}),
    "fill":    ("Fill",    "src/fill.cpp",    "res/fill.svg",    {"FILL_NCH": 8}),
    "chance":  ("Chance",  "src/chance.cpp",  "res/chance.svg",  {"NUM_NODES": 8}),
    "key":     ("Key",     "src/key.cpp",     "res/key.svg",     {"KEY_NCH": 4}),
    "slide":   ("Slide",   "src/slide.cpp",   "res/slide.svg",   {"SLIDE_NCH": 8}),
    "loom":    ("Loom",    "src/loom.cpp",    "res/loom.svg",    {"LOOM_N": 8}),
    "gravity": ("Gravity", "src/gravity.cpp", "res/gravity.svg", {}),
    "touch":   ("Touch",   "src/touch.cpp",   "res/touch.svg",   {"ART_COUNT": 6}),
    "slidex":  ("SlideX",  "src/slidex.cpp",  "res/slidex.svg",  {"NCH": 8}),
    "slice": ("Slice", "src/slice.cpp", "res/slice.svg",
               {"SLICE_NXF": 7}),
    "opmorph": ("OpMorph", "src/opmorph.cpp", "res/opmorph.svg", {"OPM_COLS": 4, "OPM_ROWS": 4, "OPM_SLOTS": 16}),
    "kit":     ("Kit",     "src/kit.cpp",     "res/kit.svg",     {}),
    "trace":   ("Trace",   "src/trace.cpp",   "res/trace.svg",   {"TR_LANES": 4}),
    "sigma":   ("Sigma",   "src/sigma.cpp",   "res/sigma.svg",   {"SG_PARTIALS": 16}),
    "helix":   ("Helix",   "src/helix.cpp",   "res/helix.svg",   {}),
    "brigade": ("Brigade", "src/brigade.cpp", "res/brigade.svg", {}),
    "spool":   ("Spool",   "src/spool.cpp",   "res/spool.svg",   {}),
    "flock":   ("Flock",   "src/flock.cpp",   "res/flock.svg",   {}),
    "flockin": ("FlockIn", "src/flockin.cpp", "res/flockin.svg", {}),
    "canon":   ("Canon",   "src/canon.cpp",   "res/canon.svg",   {"CN_CH": 4}),
    "count":   ("Count",   "src/count.cpp",   "res/count.svg",   {"CT_N": 6}),
    "carillon":    ("Carillon",    "src/carillon.cpp",    "res/carillon.svg",    {}),
    "strata":      ("Strata",      "src/strata.cpp",      "res/strata.svg",      {}),
    "cistern":     ("Cistern",     "src/cistern.cpp",     "res/cistern.svg",     {}),
    "hocket":      ("Hocket",      "src/hocket.cpp",      "res/hocket.svg",      {"HK_N": 8}),
    "concrete":    ("Concrete",    "src/concrete.cpp",    "res/concrete.svg",    {"CC_N": 4}),
    "concretein":  ("ConcreteIn",  "src/concretein.cpp",  "res/concretein.svg",  {"CONCRETE_LANES": 4}),
    "polykitin": ("PolyKitIn", "src/polykitin.cpp", "res/polykit-in.svg", {"PK_NCOL": 13, "PK_NCH": 8}),
    "field":   ("Field",   "src/field.cpp",   "res/field.svg",   {"FD_N": 19}),
    "canopy":  ("Canopy",  "src/canopy.cpp",  "res/canopy.svg",  {}),
    "pole":    ("Pole",    "src/pole.cpp",    "res/pole.svg",    {}),
    "stray":   ("Stray",   "src/stray.cpp",   "res/stray.svg",   {}),
    "stagger": ("Stagger", "src/stagger.cpp", "res/stagger.svg", {}),
    "stem": ("Stem", "src/stem.cpp", "res/stem.svg", {"x0": 0.0, "mix_FADER_Y": 91.7, "mix_CV_Y": 104.14}),
    "desk": ("Desk", "src/desk.cpp", "res/desk.svg", {"mix_FADER_Y": 91.7, "mix_CV_Y": 104.14}),
    "return": ("Return", "src/return.cpp", "res/return.svg", {"mix_FADER_Y": 91.7, "mix_CV_Y": 104.14}),
    "booth": ("Booth", "src/booth.cpp", "res/booth.svg", {}),
    "garamut": ("Garamut", "src/garamut.cpp", "res/garamut.svg", {}),
    "battery": ("Battery", "src/battery.cpp", "res/battery.svg", {}),
    "wake": ("Wake", "src/wake.cpp", "res/wake.svg", {}),
    "diapason": ("Diapason", "src/diapason.cpp", "res/diapason.svg", {}),
    "incquencer": ("Incquencer", "src/incquencer.cpp", "res/incquencer.svg", {}),
    "incquencerout": ("IncquencerOut", "src/incquencerout.cpp", "res/incquencerout.svg", {"IQO_NCOL": 5, "IQO_NCH": 8}),
    "mirror": ("Mirror", "src/mirror.cpp", "res/mirror.svg", {"MR_N": 6}),
    "descant": ("Descant", "src/descant.cpp", "res/descant.svg", {"DC_LINES": 4}),
    "shruti": ("Shruti", "src/shruti.cpp", "res/shruti.svg", {"SH_NV": 13}),
    "harmonium": ("Harmonium", "src/harmonium.cpp", "res/harmonium.svg", {}),
    "squeezebox": ("Squeezebox", "src/squeezebox.cpp", "res/squeezebox.svg", {}),
    "shiver": ("Shiver", "src/shiver.cpp", "res/shiver.svg", {}),
    "churn": ("Churn", "src/churn.cpp", "res/churn.svg", {}),
    "drift":   ("Drift",   "src/quadlfo.cpp", "res/drift.svg",   {}),
    # the legacy panels, redrawn in code for dark panels (2026-11)
    "gsx": ("Gsx", "src/gsx.cpp", "res/gsx.svg", {}),
    "fugue": ("Fugue", "src/fugue.cpp", "res/fugue.svg", {}),
    "phase": ("Phase", "src/phase.cpp", "res/phase.svg", {}),
    "overtone": ("Overtone", "src/overtone.cpp", "res/overtone.svg", {}),
    "intone": ("Intone", "src/intone.cpp", "res/intone.svg", {}),
    "tine": ("Tine", "src/tine.cpp", "res/tine.svg", {}),
    "fuguex": ("FugueX", "src/fugue-expander.cpp", "res/fugue-expander.svg", {}),
    "metafugue": ("MetaFugue", "src/metafugue.cpp", "res/metafugue.svg", {}),
    "meter": ("Meter", "src/meter.cpp", "res/meter.svg", {}),
    "meterx": ("MeterX", "src/meterx.cpp", "res/meterx.svg", {}),
    "beat": ("Beat", "src/beat.cpp", "res/beat.svg", {}),
    "note": ("Note", "src/note.cpp", "res/note.svg", {}),
    "swell": ("Swell", "src/swell.cpp", "res/swell.svg", {}),
    "shift": ("Shift", "src/shift.cpp", "res/shift.svg", {}),
    "vac": ("Vac", "src/vac.cpp", "res/vac.svg", {}),
    "muse": ("Muse", "src/muse.cpp", "res/muse.svg", {}),
    "band": ("Band", "src/band.cpp", "res/band.svg", {}),
    "cycle": ("Cycle", "src/cycle.cpp", "res/cycle.svg", {}),
    "operator": ("Bell", "src/bell.cpp", "res/operator.svg", {}),
    "openv": ("OpEnv", "src/op_env.cpp", "res/op_env.svg", {}),
    "record": ("Record", "src/record.cpp", "res/record.svg", {}),
    "play": ("Play", "src/play.cpp", "res/play.svg", {}),
    "arrange": ("Arrange", "src/arrange.cpp", "res/arrange.svg", {}),
    "wheel":   ("Wheel",   "src/wheel.cpp",   "res/wheel.svg",   {"WH_V": 6, "WH_TRP": 5}),
}

# Panels drawn on the faceplate, with no screen, so the tool does not fill a slab.
LOGO_TOP = {"desk": 3.81, "booth": 3.81}   # their titles are level with a Stem's
NO_LOGO = {"stem", "return"}     # 4HP, and the room is needed
NO_SCREEN_SLAB = {"wheel", "flock", "carillon", "canopy", "garamut", "diapason", "shruti", "harmonium", "squeezebox", "shiver", "churn", "desk", "booth"}

# Panels whose ART is now the specification: the designer has drawn them, their
# screens and plates are flattened into the export, and regenerating over one
# lays a SECOND screen on top of the designer's. opmorph and spool joined the
# list in 2026-09 -- opmorph twice picked up a stray #1a1a32 rect from a run
# aimed at another panel, which is exactly the failure this set exists to stop.
# Naming one is not enough to run over it, only --force is: a run that named
# slice put a plate over its white output labels, and that shipped in 2.24.0.
FINISHED = {"crystal", "chime", "loom", "slide", "slidex", "fill", "gravity", "key",
            "slice", "kit", "trace", "sigma", "wheel", "opmorph", "spool", "polykitin", "field",
            "flock", "flockin", "canon", "count", "carillon"}

if __name__ == "__main__":
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    args = sys.argv[1:]
    force = "--force" in args
    keys = [a for a in args if a != "--force"]
    for key in (keys or MODULES.keys()):
        if key in FINISHED and not force:
            print(f"{key}: skipped — finished artwork, layout comes FROM the panel (--force to draw over it)")
            continue
        mod, cpp, svg, defs = MODULES[key]
        # A panel may keep its plates, loop constants and screen mode in its own
        # file, tools/panel-layout/<key>.json, so panels can be laid out without
        # editing this one: {"plates": [[x, y, w, h], ...] (mm), "defs": {...},
        # "screens": "filled" | "none"}.
        lay_path = os.path.join(root, "tools", "panel-layout", key + ".json")
        lay = json.load(open(lay_path)) if os.path.exists(lay_path) else {}
        defs = dict(defs, **lay.get("defs", {}))
        src = open(os.path.join(root, cpp)).read()
        body = widget_source(src, mod)
        if not body:
            print(f"{key}: could not find {mod}Widget"); continue
        # Panel size in mm comes from the existing file (so HP never changes by
        # accident), but the viewBox is rebuilt at Rack's own 75dpi. That makes a
        # coordinate in the SVG the same number as in mm2px() — Illustrator's
        # default 72dpi export silently breaks that correspondence.
        p = os.path.join(root, svg)
        old = open(p).read()
        wmm = float(re.search(r'width="([0-9.]+)mm"', old).group(1))
        vb = re.search(r'viewBox="0 0 ([0-9.]+) ([0-9.]+)"', old)
        # Work in the panel's own coordinate space. Illustrator exports at 72dpi
        # while Rack's mm2px() is 75dpi, so this factor is what keeps generated
        # shapes aligned with hand-drawn artwork.
        upmm = float(vb.group(1)) / wmm
        env = constants(defs, body, src)
        elems = [(k, x / MM * upmm, y / MM * upmm, w / MM * upmm, h / MM * upmm)
                 for (k, x, y, w, h) in collect(body, env, defs)]
        plates = PLATES.get(key) or [tuple(r) for r in lay.get("plates", [])]
        pl = [(x * upmm, y * upmm, w * upmm, h * upmm) for (x, y, w, h) in plates]
        screens = "none" if key in NO_SCREEN_SLAB else lay.get("screens", "filled")
        nc, ns = splice(p, old, elems, pl, upmm, screens, None if key in NO_LOGO else wmm,
                        LOGO_TOP.get(key, 6.35))
        print(f"{key:8} {nc:3} controls, {ns} screen(s) -> {svg}  ({upmm:.4f} units/mm)")
