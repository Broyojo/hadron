#!/bin/sh
# Checks that a program's first run in a new prefix gets Hadron's Direct3D: mtld3d for D3D9 and
# DXMT for D3D10/11, never Wine's own on wined3d. scripts/play put mtld3d into a prefix only if
# the prefix existed, and one that did not was made by the program's own start, after that step:
# the first run had wined3d (docs/findings.md #127). Runs tests/win/d3d-modules.c (64- and 32-bit)
# through scripts/play in throwaway prefixes: first runs, second runs, and two first runs at once.
# Loads the DLLs only, no device or window.
#
# Usage: tests/mac/test-prefix-first-run.sh
#   HADRON_RUNTIME  the runtime to test (a folder with scripts/play and dist/; default this checkout)
#   MINGW           llvm-mingw's bin folder (default toolchains/llvm-mingw/bin)
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
RT="${HADRON_RUNTIME:-$REPO}"
MINGW="${MINGW:-$REPO/toolchains/llvm-mingw/bin}"
[ -f "$RT/dist/lib/hadron/d3d9/i386/d3d9.dll" ] || { echo "no mtld3d in $RT/dist; run scripts/build-mtld3d.sh"; exit 1; }
T=$(mktemp -d) && T=$(cd "$T" && pwd -P)
export HADRON_SUPPORT="$T/support" HADRON_PROGRAM=1 HADRON_WATCHDOG=0
stop_prefixes() {
    for p in "$T"/pfx-*; do [ -d "$p" ] && WINEPREFIX="$p" "$RT/dist/bin/wineserver" -k 2>/dev/null; done
}
trap 'stop_prefixes; rm -rf "$T"' EXIT
mkdir -p "$HADRON_SUPPORT"
for arch in x86_64 i686; do
    "$MINGW/$arch-w64-mingw32-clang" -O1 -o "$T/d3d-modules-$arch.exe" "$REPO/tests/win/d3d-modules.c" ||
        { echo "could not build d3d-modules.exe for $arch"; exit 1; }
done

failures=0
check() {  # <name> <output file>
    want="d3d9.dll native
mtld3d.dll loaded
winemetal.dll loaded
wined3d.dll not loaded
d3d11.dll builtin
d3d10core.dll builtin
dxgi.dll builtin"
    bad=$(printf '%s\n' "$want" | while read -r dll state; do
        grep -q "^$dll $state" "$2" || printf ' %s' "$dll"
    done)
    if [ -z "$bad" ]; then echo "ok    $1"
    else echo "FAIL  $1: not Hadron's:$bad"; sed 's/^/      /' "$2"; failures=$((failures + 1)); fi
}
run() {  # <prefix> <arch> <output file>
    WINEPREFIX="$1" "$RT/scripts/play" 0 "$T/d3d-modules-$2.exe" > "$3" 2> "$3.err"
}
for arch in x86_64 i686; do
    run "$T/pfx-$arch" "$arch" "$T/first-$arch"
    check "$arch first run in a new prefix" "$T/first-$arch"
    run "$T/pfx-$arch" "$arch" "$T/second-$arch"
    check "$arch second run" "$T/second-$arch"
done
# Two first runs at once: one makes the prefix, the other waits for it.
run "$T/pfx-together" x86_64 "$T/together-1" & a=$!
run "$T/pfx-together" x86_64 "$T/together-2" & b=$!
wait $a; wait $b
check "first of two runs at once" "$T/together-1"
check "second of two runs at once" "$T/together-2"
[ "$failures" -eq 0 ] && echo "all passed" || { echo "$failures failed"; exit 1; }
