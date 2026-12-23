#!/bin/sh
# Checks how scripts/play makes a missing prefix, with a fake Wine and a fake lockf: a wineboot
# that fails after writing system.reg leaves no prefix that later launches take for made, a folder
# that held files before is never deleted, and the lock's messages say what happened. No Wine runs,
# and Hadron's real folders in the Library are not touched (HADRON_SUPPORT).
#
# Usage: tests/mac/test-play-prefix-make.sh
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
T=$(mktemp -d) && T=$(cd "$T" && pwd -P)
trap 'rm -rf "$T"' EXIT
failures=0
check() {  # <what> <command...>
    what="$1"; shift
    if "$@" >/dev/null 2>&1; then echo "ok    $what"; else echo "FAIL  $what"; failures=$((failures + 1)); fi
}
not() { ! "$@"; }

# A runtime with the checkout's scripts and a Wine that only makes prefixes. play runs Wine with a
# clean environment, so the fake reads what to do from a file beside it: ok, or fail (write
# system.reg, then fail, as a wineboot that stops part way does).
RT="$T/rt"
mkdir -p "$RT/dist/bin" "$T/bin" "$T/support"
cp -R "$REPO/scripts" "$RT/scripts"
cat > "$RT/dist/bin/wine" <<'EOF'
#!/bin/sh
here="$(dirname "$0")"
echo "wine $*" >> "$here/calls"
if [ "$1" = wineboot ]; then
    mkdir -p "$WINEPREFIX/drive_c/windows/system32"
    : > "$WINEPREFIX/system.reg"
    [ "$(cat "$here/mode")" = ok ]
    exit
fi
exit 0
EOF
cat > "$RT/dist/bin/wineserver" <<'EOF'
#!/bin/sh
echo "wineserver $*" >> "$(dirname "$0")/calls"
EOF
chmod +x "$RT/dist/bin/wine" "$RT/dist/bin/wineserver"
: > "$T/game.exe"
export HADRON_SUPPORT="$T/support" HADRON_PROGRAM=1 HADRON_WATCHDOG=0
play() {  # <prefix> <wine mode>: play's output in $T/out; past the prefix it stops for want of Mesa
    echo "$2" > "$RT/dist/bin/mode"; : > "$RT/dist/bin/calls"
    WINEPREFIX="$1" "$RT/scripts/play" 0 "$T/game.exe" > "$T/out" 2>&1
}
booted() { grep -q '^wine wineboot' "$RT/dist/bin/calls"; }

echo "--- a new prefix"
play "$T/new" ok
check "wineboot makes it" test -f "$T/new/system.reg"
check "and it counts as made" not test -e "$T/new/.hadron-play-creating"
play "$T/new" ok
check "the next launch does not make it again" not booted

echo "--- a wineboot that fails after writing system.reg"
play "$T/broken" fail
check "the launch fails" not grep -q '^wine .*game.exe' "$RT/dist/bin/calls"
check "the half-made prefix is removed" not test -e "$T/broken"
check "its Wine processes are stopped" grep -q '^wineserver -k' "$RT/dist/bin/calls"
check "and it says so" grep -q 'failed; it is removed again' "$T/out"
play "$T/broken" ok
check "the next launch makes it" test -f "$T/broken/system.reg"

echo "--- a folder that held files"
mkdir -p "$T/kept"; echo save > "$T/kept/mine.txt"
play "$T/kept" fail
check "is not deleted" test "$(cat "$T/kept/mine.txt")" = save
check "is not taken for made, though system.reg is there" test -f "$T/kept/.hadron-play-creating"
check "and it says so" grep -q 'it held files before' "$T/out"
play "$T/kept" ok
check "the next launch runs wineboot again" booted
check "which makes it" not test -e "$T/kept/.hadron-play-creating"
check "and keeps the files" test "$(cat "$T/kept/mine.txt")" = save

echo "--- the lock"
printf '#!/bin/sh\nexit 75\n' > "$T/bin/lockf"; chmod +x "$T/bin/lockf"
PATH="$T/bin:$PATH" play "$T/locked" ok
check "a lock still held after the wait says so" grep -q 'for ten minutes' "$T/out"
check "and makes nothing" not booted
printf '#!/bin/sh\nexit 73\n' > "$T/bin/lockf"
PATH="$T/bin:$PATH" play "$T/locked" ok
check "another lockf failure names its status" grep -q 'lockf exit status 73' "$T/out"
check "and is not called a wait" not grep -q 'ten minutes' "$T/out"

[ "$failures" -eq 0 ] && echo "all passed" || { echo "$failures failed"; exit 1; }
