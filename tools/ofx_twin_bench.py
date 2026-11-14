"""Build an OFX spektrafilm twin of the SPA test construct and time snapshots (same clip, same effects)."""
import json, os, sys, time
import requests

U = "http://127.0.0.1:8080/APIV2"
BLACK = "af3395e0-b32c-11de-8a39-0800200c9a66"
OFX = "org.spektrafilm.dev"
CLIP = "7523e33d-044f-400f-8bbd-d19d4193a673"
HERE = os.path.dirname(os.path.abspath(__file__))
STATE = os.path.join(HERE, ".ofx_twin_state.json")


def call(m, p, body=None, lvl=False, timeout=60):
    r = requests.request(m, U + p, json=body, params={"Level": "ALL"} if lvl else None, timeout=timeout)
    if r.status_code != 200:
        raise SystemExit(f"{m} {p} -> {r.status_code} {r.text[:300]}")
    return r.json() if r.content else None


def build(w, h):
    if os.path.exists(STATE):
        return json.load(open(STATE))
    g = call("GET", "/groups/current", lvl=True)
    if any(c.get("name") == "SpektraOfx_test" for c in g.get("constructs") or []):
        raise SystemExit("SpektraOfx_test exists but no state file - not touching it")
    con = call("POST", "/constructs/new", {"name": "SpektraOfx_test", "resolution": {"w": w, "h": h}, "fps": 24.0})
    cid = con["uuid"]
    call("PUT", f"/constructs/{cid}", {"uuid": cid, "name": "SpektraOfx_test", "resolution": {"w": w, "h": h}})
    black = call("POST", "/shot/new", {"type_uuid": BLACK})
    call("PATCH", f"/shot/{black['uuid']}", {"create_copy": False, "construct_uuid": cid, "slot_idx": 0, "version_idx": 0})
    span = {"handles": {"frame_in": 0, "frame_out": 999}}
    call("PUT", f"/shot/{black['uuid']}", {"size": {"width": w, "height": h}, **span, "name": "ofx_test"})
    tmpl = call("POST", "/shot/new", {"type_uuid": OFX})
    call("POST", f"/shot/{black['uuid']}/layers/new", {"name": "spektrafilm OFX", "fill": {"shot_uuid": tmpl["uuid"]}})
    lay = (call("GET", f"/shot/{black['uuid']}/layers", lvl=True).get("layers") or [{}])[0]
    node = (lay.get("fill") or {}).get("shot_uuid") or tmpl["uuid"]
    call("PUT", f"/shot/{node}/inputs/0", {"input_uuid": CLIP})
    call("PUT", f"/shot/{node}", {"size": {"width": w, "height": h}, **span})
    st = {"construct": cid, "carrier": black["uuid"], "node": node}
    json.dump(st, open(STATE, "w"), indent=1)
    return st


def main():
    cmd = sys.argv[1]
    if cmd == "build":
        st = build(3840, 2160)
        shot = call("GET", f"/shot/{st['node']}", lvl=True)
        for c in shot.get("controls") or []:
            print(f"{c.get('id'):34s} {str(c.get('type')):10s} {c.get('value')!r}")
    elif cmd == "set":
        st = json.load(open(STATE))
        ctrls = []
        for kv in sys.argv[2:]:
            k, v = kv.split("=", 1)
            val = v == "true" if v in ("true", "false") else (float(v) if v.replace(".", "", 1).replace("-", "", 1).isdigit() else v)
            ctrls.append({"id": k, "value": val})
        print(call("PUT", f"/shot/{st['node']}/controls", {"controls": ctrls}) and "set")
    elif cmd == "bench":
        st = json.load(open(STATE))
        size, start, n = sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
        w, h = (int(x) for x in size.split("x"))
        call("PUT", f"/constructs/{st['construct']}", {"uuid": st["construct"], "resolution": {"w": w, "h": h}})
        for sid in (st["carrier"], st["node"]):
            call("PUT", f"/shot/{sid}", {"size": {"width": w, "height": h}})
        ts = []
        for i in range(n):
            out = os.path.join(HERE, f"ofx_bench_{i % 2}.tif")
            t0 = time.time()
            call("POST", "/application/tools/image", {"uuid": st["carrier"], "frame": start + i, "proxy": False, "file": out}, timeout=900)
            ts.append(time.time() - t0)
        ts.sort()
        print(f"OFX {n} snapshots at {size}: median {ts[n // 2] * 1000:.0f} ms, min {ts[0] * 1000:.0f} ms")
    elif cmd == "snap":
        st = json.load(open(STATE))
        call("POST", "/application/tools/image", {"uuid": st["carrier"], "frame": int(sys.argv[2]), "proxy": False, "file": sys.argv[3]}, timeout=900)
        print("ok")


if __name__ == "__main__":
    main()
