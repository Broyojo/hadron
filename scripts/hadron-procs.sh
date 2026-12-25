# Which processes are Hadron's: sourced by scripts/stop and scripts/watchdog, with ROOT set.
#
# A process is Hadron's when it has files from this checkout mapped, which leaves the native
# Mac Steam client and other Wine installations (CrossOver etc.) alone.

# Wine processes, one "pid rss_kb start" line each. start is the process's start time (without
# spaces or colons), which tells a reused PID from the process that had it before.
# A Wine process shows its Windows command line, which need not name a drive or Wine: WiX's
# installers run "C:\ProgramData\Package Cache\...\VC_redist.x86.exe -q -burn.elevated ..." and
# "msiexec /qn ...". The name the system accounts a process under is that of the file it ran,
# which Wine does not change: wine for every Wine process, and wineserver. A zombie (state Z) has
# ended and keeps only its name.
hadron_candidates() {
    ps -Ao pid=,rss=,stat=,lstart=,ucomm= | awk '$3 !~ /^Z/ && $9 ~ /^wine/ {
        start = $4 $5 $6 $7 $8; gsub(":", "", start); print $1, $2, start }'
}

# This runtime's real path: lsof reports mapped files by it, and ROOT may be reached through a
# symlink (Steam launches go through ~/Library/Application Support/Hadron/runtime). For an
# installed app, games run from a copy of the runtime, and "this runtime" is the copy the script
# was started from (scripts/runtime-versions.sh).
HADRON_REAL_ROOT="$(cd "$ROOT" && pwd -P)"
# Two builds can be running side by side, each from its copy: the memory watchdog and
# scripts/stop mean all of them, so for a copy "this runtime" is the folder the copies are in.
case "$HADRON_REAL_ROOT" in
    */runtimes/*) [ ! -f "$HADRON_REAL_ROOT/BUILD-ID" ] || HADRON_REAL_ROOT="${HADRON_REAL_ROOT%/*}" ;;
esac

# Whether process $1 belongs to this checkout.
is_hadron_process() {
    lsof -a -p "$1" -d txt -Fn 2>/dev/null | grep -qF "$HADRON_REAL_ROOT/"
}
