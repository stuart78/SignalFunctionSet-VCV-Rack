#!/usr/bin/env bash
# Static analysis, the way the VCV Library runs it.
#
# THE LIBRARY RUNS TWO CHECKERS, cppcheck AND clang-tidy. This script ran only
# cppcheck, which is how 2.18.0 shipped with fourteen clang-tidy findings in it
# (issue #12) after we had declared static analysis clean. cppcheck agreed with
# us exactly -- the gap was never a disagreement, it was a checker we simply
# never ran. If you add a checker to the pipeline, add it here first.
#
# Running these before submitting means finding our own bugs instead of being
# told about them, and it has earned that twice: cppcheck caught Fill importing
# a bank with an uninitialised taste struct and a read one past the end of the
# Hann table (issue #11), and clang-tidy caught a file-read loop that treated a
# disk error as end-of-file and imported the truncated result (issue #12).
#
# Vendored third-party sources are filtered out. dr_wav.h, dr_flac.h and miniz alone
# produce well over a hundred style notes that are not ours to fix, and the
# signal disappears underneath them. Everything under src/msfa is upstream
# Google code and is reported but flagged, since we do sometimes patch it.
#
# Exit status is the number of findings in our own code, so this can gate a
# release: `./tools/static-check.sh && ./build.sh prod`.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RACK_DIR="${RACK_DIR:-$ROOT/../Rack-SDK}"

command -v cppcheck >/dev/null || {
    echo "cppcheck not found.  brew install cppcheck"; exit 127; }

# warning + performance + portability matches what the Library reports; error-
# level checks are always on. --enable=style adds several hundred "consider
# std::any_of" notes that it does not report, so it is left off here.
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)"
[ "$JOBS" -gt 2 ] && JOBS=$((JOBS - 2))      # leave the machine usable
raw="$(cppcheck -j "$JOBS" \
    --enable=warning,performance,portability \
    --inline-suppr --std=c++11 --quiet \
    --suppress=missingIncludeSystem --suppress=unusedFunction \
    -I "$ROOT/src" -I "$RACK_DIR/include" \
    "$ROOT/src" 2>&1 | grep "^src/\|^$ROOT/src/" | sed "s|^$ROOT/||")"

ours="$(   printf '%s\n' "$raw" | grep -v "^src/dr_wav.h\|^src/dr_flac.h\|^src/miniz\.\|^src/msfa/" | grep . || true)"
vendored="$(printf '%s\n' "$raw" | grep    "^src/msfa/" | grep . || true)"

if [ -n "$vendored" ]; then
    echo "── vendored (src/msfa, upstream Google DX7 code) ──"
    printf '%s\n' "$vendored"
    echo
fi

n=0
if [ -n "$ours" ]; then
    echo "── ours ──"
    printf '%s\n' "$ours"
    n=$(printf '%s\n' "$ours" | wc -l | tr -d ' ')
    echo
fi
# ── clang-tidy ──────────────────────────────────────────────────────────────
# The Library runs the clang-analyzer-* checks. Everything else clang-tidy can
# do is off: the readability and modernize packs produce thousands of notes it
# does not report, and a checker that cries wolf is how a real finding gets
# missed. optin.* is excluded for the same reason -- it is opt-in, the Library's
# report contains none of it, and its padding check wants struct fields
# reordered for six bytes.
TIDY="$(command -v clang-tidy || true)"
[ -n "$TIDY" ] || TIDY="$(ls /opt/homebrew/opt/llvm/bin/clang-tidy 2>/dev/null || true)"

tn=0
if [ -z "$TIDY" ]; then
    echo
    echo "clang-tidy NOT INSTALLED -- the Library runs it and this check is being"
    echo "skipped.  brew install llvm"
    echo "Findings it reports will arrive as a GitHub issue instead."
    tn=0
else
    # -isysroot is NOT optional. Homebrew's clang does not find the macOS SDK on
    # its own, every translation unit fails on <inttypes.h>, and clang-tidy then
    # analyses NOTHING while exiting 0. With stderr discarded that reads as a
    # clean run. A checker that cannot tell "clean" from "did not run" is worse
    # than no checker, so the compile is verified below rather than assumed.
    SDKROOT_PATH="$(xcrun --show-sdk-path 2>/dev/null || true)"
    TFLAGS=(-std=c++11 -I "$ROOT/src" -I "$RACK_DIR/include" -I "$RACK_DIR/dep/include")
    [ -n "$SDKROOT_PATH" ] && TFLAGS+=(-isysroot "$SDKROOT_PATH")

    # One clang-tidy per file, JOBS at a time, each writing its own output file:
    # one after another the plugin took over ten minutes, long enough that the
    # check was stopped before it finished.
    traw=""; broke=""
    TOUT="$(mktemp -d)"
    trap 'rm -rf "$TOUT"' EXIT
    export TIDY TOUT
    ls "$ROOT"/src/*.cpp | grep -v '/dr_flac\.cpp$' | tr '\n' '\0' \
        | xargs -0 -n 1 -P "$JOBS" bash -c '
            f="${!#}"
            "$TIDY" --quiet --checks="-*,clang-analyzer-*,-clang-analyzer-optin.*" "$f" \
                -- "${@:1:$#-1}" > "$TOUT/$(basename "$f").txt" 2>&1
            echo "exit $?" > "$TOUT/$(basename "$f").done"' _ "${TFLAGS[@]}" || true
    for f in "$ROOT"/src/*.cpp; do
        case "$(basename "$f")" in dr_flac.cpp) continue ;; esac
        # No .done file means the checker never ran on it, which is not a pass.
        if [ ! -f "$TOUT/$(basename "$f").done" ]; then
            broke+="$(basename "$f")(not run) "
            continue
        fi
        out="$(cat "$TOUT/$(basename "$f").txt")"
        # A file that would not compile was not analysed. Say so; do not count
        # its silence as a pass.
        if printf '%s' "$out" | grep -q "clang-diagnostic-error"; then
            broke+="$(basename "$f") "
            continue
        fi
        # WARNINGS ONLY. clang-tidy prints a "note:" trace under each warning
        # explaining the path it took, and counting those turned fourteen real
        # findings into a hundred and seventeen. The notes are worth reading, but
        # they are not findings.
        traw+="$(printf '%s' "$out" | grep -E "^$ROOT/src/[a-z_-]+\\.(cpp|hpp):.*warning:" \
                 | grep -v "/msfa/" | sed "s|^$ROOT/||" || true)
"
    done
    if [ -n "$broke" ]; then
        echo
        echo "── clang-tidy COULD NOT ANALYSE these; they did not compile ──"
        echo "   $broke"
        echo "   Treat this as a failure, not a pass. Check the SDK path."
        tn=$((tn + 1))
    fi
    traw="$(printf '%s\n' "$traw" | grep . || true)"
    if [ -n "$traw" ]; then
        echo
        echo "── clang-tidy (ours) ──"
        printf '%s\n' "$traw"
        tn=$(printf '%s\n' "$traw" | wc -l | tr -d ' ')
    fi
fi

# The manifest, which the Library checks at the same time: tags it knows, and
# a modularGridUrl on every Hardware clone.
"$ROOT/tools/check-manifest.sh"
mn=$?

# Dark panels: every panel loads through sfs::themedPanel(), and its dark art in
# res/dark/ is what tools/panel_dark.py makes from the light art today. Wave and
# Ratio are hidden placeholders and are converted when they are finished.
dn=0
light="$(grep -l 'setPanel(createPanel' "$ROOT"/src/*.cpp | grep -v -E '/(wave|ratio)\.cpp$' || true)"
if [ -n "$light" ]; then
    echo
    echo "── panels with no dark version (use sfs::themedPanel) ──"
    printf '%s\n' "$light" | sed "s|^$ROOT/||"
    dn=$(printf '%s\n' "$light" | wc -l | tr -d ' ')
fi
if ! out="$(python3 "$ROOT/tools/panel_dark.py" --check 2>&1)"; then
    echo
    echo "── dark panel art missing or out of date (python3 tools/panel_dark.py) ──"
    printf '%s\n' "$out"
    dn=$((dn + $(printf '%s\n' "$out" | grep -c .)))
fi

# Browser thumbnails: every live thumbnail built against its budget (5 ms a
# rebuild, 20 ms the first build; src/preview.hpp), through tools/perf. Timing
# depends on what else the machine is doing, so a run over budget is repeated
# once before it counts, and the load average is printed beside it.
pn=0
if "$ROOT/tools/perf/build.sh" >/dev/null 2>&1; then
    if ! out="$(BENCH_PREVIEWS=1 "$ROOT/tools/perf/build/bench" all "$ROOT" 2>&1)"; then
        out="$(BENCH_PREVIEWS=1 "$ROOT/tools/perf/build/bench" all "$ROOT" 2>&1)"
        pn=$?
        if [ "$pn" -ne 0 ]; then
            echo
            echo "── browser thumbnails over budget ($(uptime | sed 's/.*load/load/')) ──"
            printf '%s\n' "$out" | grep "OVER BUDGET"
        fi
    fi
else
    echo
    echo "── tools/perf did not build, so the thumbnails were not timed ──"
    pn=1
fi

# No thread_local anywhere. On macOS a dylib with thread-local storage can never
# be unloaded, and Rack's restart after a plugin update runs main() again in the
# same process: the old plugin stayed in memory, the update loaded the OLD code
# against the NEW plugin.json, and Rack rejected the plugin (2.23.0 to 2.28.0,
# from one thread_local in cistern-engine.hpp). Users saw the update offered
# again, modules reported missing, and a crash on the second update.
ln=0
tl="$(grep -rn -E '^[^/]*\b(thread_local|__thread|_Thread_local)\b' "$ROOT"/src --include='*.cpp' --include='*.hpp' --include='*.h' --include='*.c' | grep -v -E '/(dr_wav|dr_flac|miniz)\.' || true)"
if [ -n "$tl" ]; then
    echo
    echo "── thread_local in the plugin (it can then never be unloaded) ──"
    printf '%s\n' "$tl" | sed "s|^$ROOT/||"
    ln=$(printf '%s\n' "$tl" | wc -l | tr -d ' ')
fi
if [ -f "$ROOT/plugin.dylib" ] && otool -l "$ROOT/plugin.dylib" 2>/dev/null | grep -q __thread_vars; then
    echo
    echo "── plugin.dylib has a __thread_vars section (thread-local storage) ──"
    ln=$((ln + 1))
fi

total=$((n + tn + mn + dn + pn + ln))
echo
echo "$n cppcheck + $tn clang-tidy + $mn manifest + $dn dark panels + $pn thumbnails + $ln thread-local = $total finding(s) in our own sources."
exit "$total"
