#!/bin/sh
# Checks what scripts/play hands Wine for hardware TSO, with a fake Wine that writes down its
# environment: hardware TSO is on unless HADRON_HARDWARE_TSO=0, and each mode keeps FEX's
# translated code in a cache of its own (docs/findings.md #128), in both directions. No Wine runs,
# and Hadron's real folders in the Library are not touched (HADRON_SUPPORT).
#
# Usage: tests/mac/test-play-hardware-tso.sh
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
unset HADRON_HARDWARE_TSO FEX_DISKCACHEPATH
play() {  # [NAME=value...]: run the fake game; the environment Wine got is in $RT/dist/bin/env
    rm -f "$RT/dist/bin/env"
    env "$@" WINEPREFIX="$T/pfx" "$RT/scripts/play" 0 "$T/game.exe" > "$T/out" 2>&1
}
got() { grep -qx "$1" "$RT/dist/bin/env"; }
has() { grep -q "^$1=" "$RT/dist/bin/env"; }
tso_cache='FEX_DISKCACHEPATH=C:\\users\\'"$USER"'\\AppData\\Local\\fex-emu\\DiskCache-HardwareTSO\\'

echo "--- by default"
play
check "Wine is started" test -f "$RT/dist/bin/env"
check "with hardware TSO" got HADRON_HARDWARE_TSO=1
check "and its own FEX cache" got "$tso_cache"

echo "--- HADRON_HARDWARE_TSO=0"
play HADRON_HARDWARE_TSO=0
check "is passed on" got HADRON_HARDWARE_TSO=0
check "and FEX keeps its own cache folder" not has FEX_DISKCACHEPATH

echo "--- back to the default after a run without"
play
check "hardware TSO again" got HADRON_HARDWARE_TSO=1
check "with its own cache again" got "$tso_cache"

echo "--- HADRON_HARDWARE_TSO=1, as before it was the default"
play HADRON_HARDWARE_TSO=1
check "hardware TSO" got HADRON_HARDWARE_TSO=1
check "its own cache" got "$tso_cache"

echo "--- a FEX_DISKCACHEPATH of the user's"
play 'FEX_DISKCACHEPATH=C:\mine\'
check "is kept" got 'FEX_DISKCACHEPATH=C:\\mine\\'

[ "$failures" = 0 ] && echo "all passed" || { echo "$failures failed"; exit 1; }
