#!/bin/sh
# Checks what scripts/play hands Wine for msync, with a fake Wine that writes down its environment:
# msync is on (WINEMSYNC=1) unless HADRON_MSYNC is something other than 1, and a WINEMSYNC of the
# caller's does not override that (docs/findings.md #144). Also checks that scripts/steam-run sets
# WINEMSYNC the same way before it starts any Wine process. No Wine runs, and Hadron's real folders
# in the Library are not touched (HADRON_SUPPORT).
#
# Usage: tests/mac/test-play-msync.sh
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
T=$(mktemp -d) && T=$(cd "$T" && pwd -P)
trap 'rm -rf "$T"' EXIT
failures=0
check() {  # <what> <command...>
    what="$1"; shift
    if "$@" >/dev/null 2>&1; then echo "ok    $what"; else echo "FAIL  $what"; failures=$((failures + 1)); fi
}
not() { ! "$@"; }

# A runtime with the checkout's scripts, a Wine that makes prefixes and records the environment
# it is started with, and empty files where play looks for KosmicKrisp and Zink.
RT="$T/rt"
mkdir -p "$RT/dist/bin" "$RT/dist/mesa/share/vulkan/icd.d" "$RT/dist/mesa-zink/lib" "$T/support"
cp -R "$REPO/scripts" "$RT/scripts"
: > "$RT/dist/mesa/share/vulkan/icd.d/kosmickrisp_mesa_icd.aarch64.json"
: > "$RT/dist/mesa-zink/lib/libEGL.1.dylib"
cat > "$RT/dist/bin/wine" <<'EOF'
#!/bin/sh
if [ "$1" = wineboot ]; then
    mkdir -p "$WINEPREFIX/drive_c/windows/system32"
    : > "$WINEPREFIX/system.reg"
    exit 0
fi
# play starts it through a link in the game's app bundle: the file goes beside the real one
env > "$(dirname "$(/bin/realpath "$0")")/env"
EOF
printf '#!/bin/sh\n' > "$RT/dist/bin/wineserver"
chmod +x "$RT/dist/bin/wine" "$RT/dist/bin/wineserver"
: > "$T/game.exe"
export HADRON_SUPPORT="$T/support" HADRON_PROGRAM=1 HADRON_WATCHDOG=0
unset HADRON_MSYNC WINEMSYNC
play() {  # [NAME=value...]: run the fake game; the environment Wine got is in $RT/dist/bin/env
    rm -f "$RT/dist/bin/env"
    env "$@" WINEPREFIX="$T/pfx" "$RT/scripts/play" 0 "$T/game.exe" > "$T/out" 2>&1
}
got() { grep -qx "$1" "$RT/dist/bin/env"; }

echo "--- by default"
play
check "Wine is started" test -f "$RT/dist/bin/env"
check "with msync" got WINEMSYNC=1
check "and HADRON_MSYNC=1" got HADRON_MSYNC=1

echo "--- HADRON_MSYNC=0"
play HADRON_MSYNC=0
check "msync is off" got WINEMSYNC=0
check "HADRON_MSYNC is passed on" got HADRON_MSYNC=0

echo "--- back to the default after a run without"
play
check "msync again" got WINEMSYNC=1

echo "--- HADRON_MSYNC=1, as before it was the default"
play HADRON_MSYNC=1
check "msync" got WINEMSYNC=1

echo "--- any value other than 1 turns it off"
play HADRON_MSYNC=yes
check "HADRON_MSYNC=yes: off" got WINEMSYNC=0
play HADRON_MSYNC=
check "HADRON_MSYNC empty: on (unset)" got WINEMSYNC=1

echo "--- a WINEMSYNC of the caller's does not decide"
play WINEMSYNC=0
check "WINEMSYNC=0 alone: still on" got WINEMSYNC=1
play HADRON_MSYNC=0 WINEMSYNC=1
check "HADRON_MSYNC=0 with WINEMSYNC=1: off" got WINEMSYNC=0

echo "--- scripts/steam-run exports the same before any Wine process"
# the lines of steam-run that set it, run alone in a clean shell
lines=$(sed -n '/^export HADRON_MSYNC=/,/^if \[ "\$HADRON_MSYNC" = 1 \]/p' "$REPO/scripts/steam-run")
check "steam-run has them" test -n "$lines"
sr() { env -i PATH=/usr/bin:/bin "$@" sh -c "$lines"'; echo "WINEMSYNC=$WINEMSYNC HADRON_MSYNC=$HADRON_MSYNC"'; }
check "steam-run default: on" test "$(sr)" = "WINEMSYNC=1 HADRON_MSYNC=1"
check "steam-run HADRON_MSYNC=0: off" test "$(sr HADRON_MSYNC=0)" = "WINEMSYNC=0 HADRON_MSYNC=0"
check "steam-run other values: off" test "$(sr HADRON_MSYNC=2)" = "WINEMSYNC=0 HADRON_MSYNC=2"

[ "$failures" = 0 ] && echo "all passed" || { echo "$failures failed"; exit 1; }
