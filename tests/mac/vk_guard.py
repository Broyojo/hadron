"""For the GPU tests beside this file: run the calling script under scripts/gpu-tripwire, which refuses
to start after a GPU restart and stops the run at the first one (status 75, as scripts/cts.sh)."""
import os, pathlib, signal, subprocess, sys

def guard(log):
    if os.environ.get("VK_GUARDED"): return
    tripwire = pathlib.Path(__file__).resolve().parents[2] / "scripts" / "gpu-tripwire"
    if subprocess.run([tripwire, "check"]).returncode: sys.exit(75)
    # A process group of its own, which the tripwire stops.
    run = subprocess.Popen([sys.executable, *sys.argv], env={**os.environ, "VK_GUARDED": "1"}, start_new_session=True)
    watch = subprocess.Popen([tripwire, "guard", str(run.pid), log, "--pgid", str(run.pid)])
    try: status = run.wait()
    except KeyboardInterrupt:
        os.killpg(run.pid, signal.SIGTERM); run.wait(); watch.wait(); sys.exit(130)
    # After a run of a second or so the tripwire can miss the end: stop it and read the log instead.
    try: tripped = watch.wait(10)
    except subprocess.TimeoutExpired:
        watch.terminate(); watch.wait(); tripped = subprocess.run([tripwire, "check"]).returncode
    if tripped: print(f"stopped: the GPU tripwire tripped or could not watch the run, see {log}"); sys.exit(75)
    sys.exit(status if status >= 0 else 128 - status)
