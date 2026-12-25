#!/bin/sh
# Replay runtime policies without starting a game or changing machine settings.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
. "$ROOT/scripts/watchdog-policy.sh"
unset HADRON_MEM_LIMIT_GB HADRON_SWAP_LIMIT_MB HADRON_DISK_MIN_GB
checks=0
disk=100000
now=0
check() {  # <footprint> <pressure> <swap growth> <stop: 0|1> <warning: 0|1>
    footprint=$1 pressure=$2 swap_growth=$3
    watchdog_decide
    stopped=0
    [ -z "$reason" ] || stopped=1
    [ "$stopped" = "$4" ] && [ "$warning" = "$5" ] || {
        echo "FAIL: mode=$mode footprint=$1 pressure=$2 swap=$3 disk=$disk reason=$reason warning=$warning" >&2
        exit 1
    }
    checks=$((checks + 1))
}
[ "$(watchdog_runtime_mode '/support/Hadron/runtimes/build-id' '/support/Hadron/runtimes')" = installed ]
[ "$(watchdog_runtime_mode '/support/Hadron/runtimes-copy/build-id' '/support/Hadron/runtimes')" = checkout ]
[ "$(watchdog_runtime_mode '/support/Hadron/runtimes' '/support/Hadron/runtimes')" = checkout ]
[ "$(watchdog_runtime_mode '/source/Hadron' '/support/Hadron/runtimes')" = checkout ]
[ "$(watchdog_runtime_mode '/Application Support/Hadron/runtimes/build' '/Application Support/Hadron/runtimes')" = installed ]

watchdog_limits 16384 installed
check 4400 1 0 0 0
# Recorded progressing loads warn and continue in installed runtimes.
check 8206 2 996 0 1
check 10878 2 2021 0 1
check 20000 2 20000 0 1
check 15000 1 0 0 1
check 4400 1 4097 0 1
# Critical pressure stops the game only once it has lasted 3 s; a moment of it
# while a game loads (Subnautica 2's menu, 2026-12-07) warns and continues.
now=100; check 11340 4 700 0 1
now=101; check 11340 4 700 0 1
now=102; check 11340 4 700 0 1
now=103; check 11340 4 700 1 0
now=104; check 11000 2 700 0 1
now=105; check 11000 4 700 0 1
now=106; check 11000 1 700 0 1
now=107; check 11000 4 700 0 1
now=110; check 11000 4 700 1 0
now=111; check 4400 1 0 0 0
disk=5000
check 4400 1 0 0 0
disk=1024
check 4400 1 0 0 0
disk=1023
check 4400 1 0 1 0

watchdog_limits 16384 checkout
disk=100000
check 4400 1 0 0 0
check 8192 1 2048 0 0
check 8206 1 0 1 0
check 4400 1 2049 1 0
check 4400 2 0 0 1
now=200; check 4400 4 0 0 1
now=203; check 4400 4 0 1 0
now=204; check 4400 1 0 0 0
disk=5120
check 4400 1 0 0 0
disk=5119
check 4400 1 0 1 0

for runtime_mode in installed checkout; do
    disk=100000
    HADRON_MEM_LIMIT_GB=8
    watchdog_limits 16384 "$runtime_mode"
    check 8206 1 0 1 0
    HADRON_MEM_LIMIT_GB=32
    watchdog_limits 16384 "$runtime_mode"
    check 10878 1 0 0 1
    HADRON_MEM_LIMIT_GB=0
    watchdog_limits 16384 "$runtime_mode"
    check 1 1 0 1 0
    unset HADRON_MEM_LIMIT_GB
    HADRON_SWAP_LIMIT_MB=2048
    watchdog_limits 16384 "$runtime_mode"
    check 4400 1 2049 1 0
    HADRON_SWAP_LIMIT_MB=0
    watchdog_limits 16384 "$runtime_mode"
    check 4400 1 1 1 0
    unset HADRON_SWAP_LIMIT_MB
    HADRON_DISK_MIN_GB=5
    watchdog_limits 16384 "$runtime_mode"
    disk=4000
    check 4400 1 0 1 0
    unset HADRON_DISK_MIN_GB
    for variable in HADRON_MEM_LIMIT_GB HADRON_SWAP_LIMIT_MB HADRON_DISK_MIN_GB; do
        for bad in 08 -1 1.5 abc 9999999; do
            if (export "$variable=$bad"; watchdog_limits 16384 "$runtime_mode") >/dev/null 2>&1; then
                echo "FAIL: invalid $variable accepted: $bad" >&2
                exit 1
            fi
        done
    done
done
if watchdog_limits 16384 invalid >/dev/null 2>&1; then
    echo 'FAIL: invalid runtime mode accepted' >&2
    exit 1
fi
echo "watchdog policy: $checks decisions and runtime/invalid-input checks passed"

# The real launch path must reject invalid settings before detaching the guard or Wine.
probe=$(mktemp -d)
trap 'rm -rf "$probe"' EXIT HUP INT TERM
for variable in HADRON_MEM_LIMIT_GB HADRON_SWAP_LIMIT_MB HADRON_DISK_MIN_GB; do
    if env "$variable=abc" "$ROOT/scripts/play" 0 "$probe/game.exe" > "$probe/output" 2>&1; then
        echo "FAIL: play accepted invalid $variable" >&2
        exit 1
    fi
    grep -q 'watchdog: limits must be' "$probe/output"
    if grep -q 'memory log in\|Mac Steam not found\|logging to' "$probe/output"; then
        echo "FAIL: play continued after invalid $variable" >&2
        exit 1
    fi
done
echo 'watchdog startup: invalid limits rejected synchronously'
