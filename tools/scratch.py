"""Start / stop the local SCRATCH (Assimilator.exe) - and reinstall the plugin in between.

  python -I scratch.py status
  python -I scratch.py stop     [--force]
  python -I scratch.py start    [--no-resume]
  python -I scratch.py restart  [--force] [--no-resume]
  python -I scratch.py install  [--force] [--no-resume] [--config Release]

stop     asks SCRATCH to shut down via REST (POST /application/shutdown) and waits
         until Assimilator.exe and ScratchBGT.exe are gone. Remembers the open
         project + construct so `start` can return there. Only with --force are
         processes still running after the timeout killed (unsaved changes lost).
start    launches Assimilator.exe, waits for the REST server, re-enters the
         remembered project / construct (unless --no-resume).
install  stop -> cmake --install of the plugin build -> start. The loaded .spa
         is locked by Windows, so this is the way to deploy a new build.
"""
import argparse, json, os, subprocess, sys, time
import requests

EXE      = r"C:\Program Files\Assimilate\bin64\Assimilator.exe"
URL      = "http://127.0.0.1:8080/APIV2"
PROCS    = ("Assimilator.exe", "ScratchBGT.exe")
HERE     = os.path.dirname(os.path.abspath(__file__))
BUILD    = os.path.join(HERE, "..", "build")
STATE    = os.path.join(HERE, ".scratch_state.json")


def running():
    out = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, text=True).stdout
    found = {}
    for line in out.splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if parts and parts[0] in PROCS:
            found.setdefault(parts[0], []).append(int(parts[1]))
    return found


def rest(method, path, timeout=5):
    try:
        r = requests.request(method, URL + path, timeout=timeout)
        return r if r.status_code == 200 else None
    except requests.RequestException:
        return None


def status():
    procs = running()
    app = rest("GET", "/application")
    print("processes:", ", ".join(f"{k} {v}" for k, v in procs.items()) or "none")
    if app:
        prj = rest("GET", "/projects/current"); con = rest("GET", "/constructs/current")
        print("REST: up   project:", (prj.json() or {}).get("name") if prj else "-",
              "  construct:", (con.json() or {}).get("name") if con else "-")
    else:
        print("REST: not answering")
    return procs, app


def remember():
    prj = rest("GET", "/projects/current"); con = rest("GET", "/constructs/current")
    st = {"project": (prj.json() or {}).get("name") if prj else None,
          "construct_uuid": (con.json() or {}).get("uuid") if con else None,
          "construct": (con.json() or {}).get("name") if con else None}
    if st["project"]:
        json.dump(st, open(STATE, "w"), indent=2)
        print(f"remembered project '{st['project']}', construct '{st['construct']}'")


def stop(force, timeout=90):
    if not running():
        print("SCRATCH is not running"); return True
    if rest("GET", "/application"):
        remember()
        print("asking SCRATCH to shut down ...")
        rest("POST", "/application/shutdown", timeout=15)
    else:
        print("REST not answering - cannot ask for a clean shutdown")
    t0 = time.time()
    while time.time() - t0 < timeout:
        if not running():
            print(f"stopped ({time.time() - t0:.0f}s)"); return True
        time.sleep(1)
    left = running()
    if not force:
        print(f"still running after {timeout}s: {left}  - close it by hand or use --force")
        return False
    for name in left:
        subprocess.run(["taskkill", "/IM", name, "/T", "/F"], capture_output=True)
        print(f"killed {name}")
    time.sleep(2)
    return not running()


def start(resume, timeout=240):
    if running() and rest("GET", "/application"):
        print("SCRATCH already running");
    else:
        if not running():
            print("starting", EXE)
            subprocess.Popen([EXE], cwd=os.path.dirname(EXE),
                             creationflags=subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP)
        t0 = time.time()
        while not rest("GET", "/application"):
            if time.time() - t0 > timeout:
                print(f"REST server not up after {timeout}s (is it enabled in SCRATCH's settings?)"); return False
            time.sleep(2)
        print(f"REST up ({time.time() - t0:.0f}s)")
    if resume and os.path.exists(STATE):
        st = json.load(open(STATE))
        if st.get("project"):
            r = requests.post(f"{URL}/application/project/enter/{st['project']}", timeout=120)
            print(f"enter project '{st['project']}' -> HTTP {r.status_code}")
            if r.status_code == 200 and st.get("construct_uuid"):
                time.sleep(1)
                r = requests.post(f"{URL}/constructs/{st['construct_uuid']}", timeout=60)
                print(f"select construct '{st.get('construct')}' -> HTTP {r.status_code}")
    return True


def install(config):
    r = subprocess.run(["cmake", "--install", BUILD, "--config", config], capture_output=True, text=True)
    print(r.stdout.strip() or r.stderr.strip())
    return r.returncode == 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["status", "stop", "start", "restart", "install"])
    ap.add_argument("--force", action="store_true", help="kill processes that don't exit after the clean shutdown")
    ap.add_argument("--no-resume", action="store_true", help="don't re-enter the remembered project/construct")
    ap.add_argument("--config", default="Release")
    a = ap.parse_args()
    if a.cmd == "status":
        status(); return
    if a.cmd == "start":
        sys.exit(0 if start(not a.no_resume) else 1)
    if not stop(a.force):
        sys.exit(1)
    if a.cmd == "install" and not install(a.config):
        sys.exit(1)
    if a.cmd in ("restart", "install"):
        sys.exit(0 if start(not a.no_resume) else 1)


if __name__ == "__main__":
    main()
