"""SpektraFilm SPA round trip through the SCRATCH REST API (SCRATCH open, REST on).

  python -I tools/rest_test.py build  [--image FILE | --input-shot UUID] [--width 3840 --height 2160] [--name SpektraSpa_test]
  python -I tools/rest_test.py snap   --out FILE [--frame 0] [--set sf_id=value ...] [--size WxH]
  python -I tools/rest_test.py bench  [--frames 24] [--size WxH]      (snapshots of never-rendered frames, log timings)
  python -I tools/rest_test.py controls                               (dump the node's controls)
  python -I tools/rest_test.py log    [--lines 40]                    (SpektraFilm lines of Assimilator.log)

build: new construct <name> (refuses a non-empty one it did not create) with
  slot 0 = Black shot carrying layer 0 = SpektraFilm node, input 0 = the image.
State (construct / carrier / node uuids) is kept in tools/.rest_state.json.
Snapshots render the carrier (slot shot), so the output size must be the construct size.
"""
import argparse, json, os, re, sys, time
import requests

URL = "http://127.0.0.1:8080/APIV2"
BLACK_TYPE = "af3395e0-b32c-11de-8a39-0800200c9a66"
SPEKTRA_TYPE = "aa0636a8-01aa-433d-a099-e65c82efd21c"
HERE = os.path.dirname(os.path.abspath(__file__))
STATE = os.path.join(HERE, ".rest_state.json")
LOG = r"C:\ProgramData\Assimilator\Settings\logs\Assimilator.log"
# Note: SCRATCH cannot read 32-bit float TIFFs (e.g. spektrafilm's portrait_leaves test
# image): it shows black plus a text line. Snapshots must be .tif (EXR -> HTTP 409).


def call(method, path, body=None, level_all=False, timeout=60):
    r = requests.request(method, URL + path, json=body, params={"Level": "ALL"} if level_all else None, timeout=timeout)
    if r.status_code != 200:
        raise SystemExit(f"{method} {path} -> HTTP {r.status_code}: {r.text[:400]}")
    return r.json() if r.content else None


def load_state():
    if not os.path.exists(STATE):
        raise SystemExit("no test construct yet: run `rest_test.py build` first")
    return json.load(open(STATE, encoding="utf-8"))


def build(a):
    group = call("GET", "/groups/current", level_all=True)
    existing = next((c for c in group.get("constructs") or [] if c.get("name") == a.name), None)
    prev = json.load(open(STATE, encoding="utf-8")) if os.path.exists(STATE) else {}
    if existing and any(sl.get("shots") for sl in existing.get("slots") or []) and prev.get("construct") != existing["uuid"]:
        raise SystemExit(f"construct '{a.name}' exists, is not empty and was not made by this script - not touching it")
    if existing and prev.get("construct") == existing["uuid"] and any(sl.get("shots") for sl in existing.get("slots") or []):
        print(f"construct '{a.name}' already built by this script: {existing['uuid']} (state kept)")
        return
    con = existing or call("POST", "/constructs/new", {"name": a.name, "resolution": {"w": a.width, "h": a.height}, "fps": 24.0})
    cid = con["uuid"]
    call("PUT", f"/constructs/{cid}", {"uuid": cid, "name": a.name, "resolution": {"w": a.width, "h": a.height}})
    size = {"size": {"width": a.width, "height": a.height}}
    span = {"handles": {"frame_in": 0, "frame_out": 999}}

    if a.input_shot:
        src = {"uuid": a.input_shot}                     # an existing shot (wiring copies it)
        print(f"source shot {a.input_shot}")
    elif a.image:
        src = call("POST", "/shot/new", {"file": a.image})
        print(f"source {src.get('uuid')}  {a.image}")
    else:
        # Black generator at the output size: enough for timing, no media needed.
        src = call("POST", "/shot/new", {"type_uuid": BLACK_TYPE})
        call("PUT", f"/shot/{src['uuid']}", {**size, **span, "name": "spektra_test_src"})
        print(f"source = Black generator {src['uuid']} (timing only; use --input-shot for a picture)")
    black = call("POST", "/shot/new", {"type_uuid": BLACK_TYPE})
    call("PATCH", f"/shot/{black['uuid']}", {"create_copy": False, "construct_uuid": cid, "slot_idx": 0, "version_idx": 0})
    call("PUT", f"/shot/{black['uuid']}", {**size, **span, "name": "spektra_test"})
    tmpl = call("POST", "/shot/new", {"type_uuid": SPEKTRA_TYPE})
    call("POST", f"/shot/{black['uuid']}/layers/new", {"name": "SpektraFilm", "fill": {"shot_uuid": tmpl["uuid"]}})
    lay = (call("GET", f"/shot/{black['uuid']}/layers", level_all=True).get("layers") or [{}])[0]
    node = (lay.get("fill") or {}).get("shot_uuid") or tmpl["uuid"]
    call("PUT", f"/shot/{node}/inputs/0", {"input_uuid": src["uuid"]})
    call("PUT", f"/shot/{node}", {**size, **span})
    json.dump({"construct": cid, "carrier": black["uuid"], "node": node, "source": src["uuid"],
               "width": a.width, "height": a.height}, open(STATE, "w", encoding="utf-8"), indent=1)
    shot = call("GET", f"/shot/{node}", level_all=True)
    print(f"construct {cid}, carrier {black['uuid']}, node {node} ({len(shot.get('controls') or [])} controls, "
          f"inputs {len(shot.get('inputs') or [])}, size {shot.get('size')})")


def parse_value(v):
    if v.lower() in ("true", "false"):
        return v.lower() == "true"
    try:
        return float(v)
    except ValueError:
        return v


def set_controls(node, pairs):
    if not pairs:
        return
    ctrls = []
    for p in pairs:
        k, v = p.split("=", 1)
        ctrls.append({"id": k, "value": parse_value(v)})
    call("PUT", f"/shot/{node}/controls", {"controls": ctrls})


def set_size(st, size):
    if not size:
        return
    w, h = (int(x) for x in size.lower().split("x"))
    call("PUT", f"/constructs/{st['construct']}", {"uuid": st["construct"], "resolution": {"w": w, "h": h}})
    for sid in (st["carrier"], st["node"]):
        call("PUT", f"/shot/{sid}", {"size": {"width": w, "height": h}})
    st["width"], st["height"] = w, h
    json.dump(st, open(STATE, "w", encoding="utf-8"), indent=1)


def snapshot(st, frame, out):
    t0 = time.time()
    call("POST", "/application/tools/image", {"uuid": st["carrier"], "frame": frame, "proxy": False, "file": out}, timeout=900)
    return time.time() - t0


def snap(a):
    st = load_state()
    set_size(st, a.size)
    set_controls(st["node"], a.set)
    dt = snapshot(st, a.frame, a.out)
    try:
        import cv2
        img = cv2.imread(a.out, cv2.IMREAD_UNCHANGED)
        shape = None if img is None else img.shape
    except ImportError:
        shape = "cv2 missing"
    print(f"{a.out}: {shape}, expected {st['height']}x{st['width']}, {dt:.2f} s")


def log_lines(n, since=None):
    if not os.path.exists(LOG):
        return []
    with open(LOG, encoding="utf-8", errors="replace") as f:
        lines = [l.rstrip() for l in f if "SpektraFilm" in l]
    return lines[-n:]


def bench(a):
    st = load_state()
    set_size(st, a.size)
    base = a.start if a.start is not None else int(time.time()) % 150 + 20   # pick frames not rendered with these settings (snapshot cache)
    times = []
    for i in range(a.frames):
        out = os.path.join(os.environ.get("TEMP", "."), f"spektra_bench_{i % 2}.tif")
        times.append(snapshot(st, base + i, out))
    times.sort()
    print(f"{a.frames} snapshots at {st['width']}x{st['height']}: median {times[len(times)//2]*1000:.0f} ms, "
          f"min {times[0]*1000:.0f} ms (REST + SCRATCH + file write included)")
    for l in log_lines(6):
        print(" ", l)


def controls(a):
    st = load_state()
    shot = call("GET", f"/shot/{st['node']}", level_all=True)
    for c in shot.get("controls") or []:
        print(f"{c.get('id'):32s} {str(c.get('type')):10s} {c.get('value')!r:30s} {c.get('name')}")


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build"); b.add_argument("--image"); b.add_argument("--input-shot")
    b.add_argument("--width", type=int, default=3840); b.add_argument("--height", type=int, default=2160)
    b.add_argument("--name", default="SpektraSpa_test")
    s = sub.add_parser("snap"); s.add_argument("--out", required=True); s.add_argument("--frame", type=int, default=0)
    s.add_argument("--set", nargs="*", default=[]); s.add_argument("--size")
    be = sub.add_parser("bench"); be.add_argument("--frames", type=int, default=24); be.add_argument("--size"); be.add_argument("--start", type=int)
    sub.add_parser("controls")
    lg = sub.add_parser("log"); lg.add_argument("--lines", type=int, default=40)
    a = ap.parse_args()
    if a.cmd == "build": build(a)
    elif a.cmd == "snap": snap(a)
    elif a.cmd == "bench": bench(a)
    elif a.cmd == "controls": controls(a)
    elif a.cmd == "log":
        for l in log_lines(a.lines): print(l)


if __name__ == "__main__":
    main()
