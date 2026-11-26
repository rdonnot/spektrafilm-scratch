"""Exclusive GPU lock for timing / gate runs shared by several worktrees.

  python -I tools\\gpu_lock.py run -- <command> [args...]
  python -I tools\\gpu_lock.py status

Waits until no other holder has the lock file (SPEKTRA_GPU_LOCK, default
%TEMP%\\spektraspa_gpu.lock), runs the command, releases.
A lock older than 30 minutes, or whose owner process is gone, is considered stale and taken over.
"""
import json, os, subprocess, sys, time

LOCK = os.environ.get("SPEKTRA_GPU_LOCK") or os.path.join(os.environ.get("TEMP", "."), "spektraspa_gpu.lock")
STALE_S = 30 * 60


def pid_alive(pid):
    out = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/FO", "CSV", "/NH"], capture_output=True, text=True).stdout
    return str(pid) in out


def read_lock():
    try:
        with open(LOCK, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def acquire(label):
    announced = False
    while True:
        try:
            fd = os.open(LOCK, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            with os.fdopen(fd, "w", encoding="utf-8") as f:
                json.dump({"pid": os.getpid(), "since": time.time(), "label": label}, f)
            return
        except FileExistsError:
            info = read_lock()
            if info is None or time.time() - info.get("since", 0) > STALE_S or not pid_alive(info.get("pid", -1)):
                try:
                    os.remove(LOCK)
                except OSError:
                    pass
                continue
            if not announced:
                print(f"[gpu_lock] waiting for: {info.get('label')} (pid {info.get('pid')})", flush=True)
                announced = True
            time.sleep(2)


def release():
    info = read_lock()
    if info and info.get("pid") == os.getpid():
        os.remove(LOCK)


def main():
    if len(sys.argv) >= 2 and sys.argv[1] == "status":
        print(read_lock() or "free")
        return
    if len(sys.argv) < 4 or sys.argv[1] != "run" or sys.argv[2] != "--":
        print(__doc__)
        sys.exit(2)
    cmd = sys.argv[3:]
    acquire(" ".join(cmd)[:200] + f"  [cwd {os.getcwd()}]")
    try:
        t0 = time.time()
        rc = subprocess.call(cmd)
        print(f"[gpu_lock] held {time.time() - t0:.0f}s, exit {rc}", flush=True)
    finally:
        release()
    sys.exit(rc)


if __name__ == "__main__":
    main()
