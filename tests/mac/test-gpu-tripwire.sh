#!/bin/sh
# Checks scripts/gpu-tripwire without the GPU: a fake log program stands in for /usr/bin/log and
# plays back kernel lines like those of the 2026-12-14 panic (docs/findings.md #126), the guarded
# jobs are sleeps in process groups of their own, and the marker is in a throwaway folder.
#
# Usage: tests/mac/test-gpu-tripwire.sh
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
T=$(mktemp -d) && T=$(cd "$T" && pwd -P)
set -m   # each background job in a process group of its own, as scripts/cts.sh runs its runner
jobs_started=
trap 'for p in $jobs_started; do kill -KILL -- "-$p" 2>/dev/null; done; rm -rf "$T"' EXIT
failures=0
check() {  # <what> <command...>
    what="$1"; shift
    if "$@" >/dev/null 2>&1; then echo "ok    $what"; else echo "FAIL  $what"; failures=$((failures + 1)); fi
}
not() { ! "$@"; }
alive() { kill -0 "$1" 2>/dev/null; }

export HADRON_GPU_TRIPWIRE_MARKER="$T/tripped"
export HADRON_GPU_TRIPWIRE_LOG="$T/log"
export FAKE="$T"
# log show prints show.txt; log stream prints its header, waits delay seconds, prints stream.txt,
# and then waits (or ends, with end set).
cat > "$T/log" <<'EOF'
#!/bin/sh
case "$1" in
    show) echo "Timestamp               Ty Process[PID:TID]"; cat "$FAKE/show.txt" 2>/dev/null; exit 0 ;;
    stream)
        echo 'Filtering the log data using "process == \"kernel\" AND eventMessage CONTAINS \"GPURestartBegin\""'
        echo "Timestamp               Ty Process[PID:TID]"
        sleep "$(cat "$FAKE/delay" 2>/dev/null || echo 0)"
        cat "$FAKE/stream.txt" 2>/dev/null
        [ -e "$FAKE/end" ] && exit 0
        exec sleep 600 ;;
esac
EOF
chmod +x "$T/log"
restart='2026-12-14 18:59:52.996 F  kernel[0:7f0] (IOGPUFamily) void IOGPUScheduler::hardware_error_interrupt(IOInterruptEventSource *, int): GPURestartBegin stampIdx=0 type=1'
deny='2026-12-14 19:00:30.081 F  kernel[0:7f3] (IOGPUFamily) void IOGPUCommandQueue::retireCommandBuffer(IOGPUEventFence *): Deny submissions/ignore app[deqp-vk] with 2 GPURestarts in 1 submissions.'
hang='2026-12-14 18:59:53.009 E  WindowServer[173:58c4c6] (Metal) Execution of the command buffer was aborted due to an error during execution. Caused GPU Hang Error (00000003:kIOGPUCommandBufferCallbackErrorHang)'
own='2026-12-22 11:09:28.010 Df log[12709:71d5e6] [com.apple.log:] log run noninteractively, args: /usr/bin/log stream --predicate eventMessage CONTAINS "GPURestartBegin" OR eventMessage CONTAINS "Caused GPU Hang"'
other='2026-12-14 18:59:00.502 Df runningboardd[178:58df86] [com.apple.runningboard:process] Ignoring GPU update because this process is not GPU managed'
tw="$REPO/scripts/gpu-tripwire"
reset() { rm -f "$T/tripped" "$T/show.txt" "$T/stream.txt" "$T/end" "$T/wineserver.called"; echo 0 > "$T/delay"; }

echo "--- check"
reset
check "a quiet GPU lets a job start" "$tw" check
printf '%s\n%s\n' "$own" "$other" > "$T/show.txt"
check "log's own line and other GPU words do not count" "$tw" check
echo "$restart" > "$T/show.txt"
check "a restart in the last 10 minutes refuses" not "$tw" check
check "  and leaves no marker (it ages out)" test ! -e "$T/tripped"
echo "$hang" > "$T/show.txt"
check "Metal's GPU hang refuses" not "$tw" check
check "an unreadable log refuses" not env HADRON_GPU_TRIPWIRE_LOG=/nonexistent "$tw" check

echo "--- guard: a restart while the job runs"
reset
echo 2 > "$T/delay"
printf '%s\n%s\n' "$other" "$restart" > "$T/stream.txt"
sleep 300 & job=$!; jobs_started="$jobs_started $job"
sleep 300 & bystander=$!; jobs_started="$jobs_started $bystander"
"$tw" guard "$job" "$T/guard.log" --pgid "$job"; status=$?
sleep 0.2
check "the guard exits 3" test "$status" = 3
check "the guarded group is stopped" not alive "$job"
check "another group is left alone" alive "$bystander"
check "the marker is left" test -s "$T/tripped"
check "it names the first sign" grep -q GPURestartBegin "$T/tripped"
check "the guard's log says why" grep -q "GPU restart or hang" "$T/guard.log"
echo "--- after it tripped"
check "check refuses" not "$tw" check
check "status says tripped" not "$tw" status
check "clear without a terminal refuses" not "$tw" clear < /dev/null
check "  and the marker stays" test -e "$T/tripped"
kill -KILL -- "-$bystander" 2>/dev/null

echo "--- guard: Deny submissions, and a restart before the stream started"
reset
echo "$deny" > "$T/stream.txt"
sleep 300 & job=$!; jobs_started="$jobs_started $job"
"$tw" guard "$job" "$T/guard.log" --pgid "$job"; status=$?
sleep 0.2
check "Deny submissions trips" test "$status" = 3
check "  and stops the job" not alive "$job"
reset
echo "$restart" > "$T/show.txt"
sleep 300 & job=$!; jobs_started="$jobs_started $job"
"$tw" guard "$job" "$T/guard.log" --pgid "$job"; status=$?
sleep 0.2
check "a restart between the job's start and the stream's trips" test "$status" = 3
check "  and stops the job" not alive "$job"

echo "--- guard: no restart"
reset
sleep 3 & job=$!; jobs_started="$jobs_started $job"
"$tw" guard "$job" "$T/guard.log" --pgid "$job"; status=$?
check "the guard ends with the job, status 0" test "$status" = 0
check "no marker" test ! -e "$T/tripped"

reset
echo "$own" > "$T/stream.txt"
sleep 4 & job=$!; jobs_started="$jobs_started $job"
"$tw" guard "$job" "$T/guard.log" --pgid "$job"; status=$?
check "log's own line in the stream does not trip" test "$status" = 0

echo "--- guard: what it refuses"
reset
own_group=$(ps -o pgid= -p $$ | tr -d ' ')
sleep 300 & job=$!; jobs_started="$jobs_started $job"
set +m   # the guard in this script's own group, as a caller's
"$tw" guard "$job" "$T/guard.log" --pgid "$own_group" 2>/dev/null; status=$?
set -m
check "the guard's own process group is refused" test "$status" = 2
check "  and nothing is stopped" alive "$job"
"$tw" guard "$job" "$T/guard.log" --pgid 1 2>/dev/null; status=$?
check "group 1 is refused" test "$status" = 2
kill -KILL -- "-$job" 2>/dev/null

echo "--- guard: the stream ends while the job runs"
reset
touch "$T/end"
sleep 300 & job=$!; jobs_started="$jobs_started $job"
"$tw" guard "$job" "$T/guard.log" --pgid "$job" 2>/dev/null; status=$?
sleep 0.2
check "the guard exits 4" test "$status" = 4
check "  the unguarded job is stopped" not alive "$job"
check "  no marker: it was no GPU restart" test ! -e "$T/tripped"

echo "--- guard: a Wine prefix"
reset
mkdir -p "$T/prefix"
cat > "$T/wineserver" <<'EOF'
#!/bin/sh
echo "$WINEPREFIX $*" > "$FAKE/wineserver.called"
EOF
chmod +x "$T/wineserver"
echo 1 > "$T/delay"
echo "$restart" > "$T/stream.txt"
sleep 300 & job=$!; jobs_started="$jobs_started $job"
"$tw" guard "$job" "$T/guard.log" --wineprefix "$T/prefix" --wineserver "$T/wineserver"; status=$?
sleep 0.2
check "the guard exits 3" test "$status" = 3
check "the prefix's wineserver was told to stop it" grep -qx "$T/prefix -k" "$T/wineserver.called"
check "the session it watched got TERM" not alive "$job"

echo
if [ "$failures" -eq 0 ]; then echo "all passed"; else echo "$failures failed"; exit 1; fi
