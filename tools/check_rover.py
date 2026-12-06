#!/usr/bin/env python3
"""Is the thing on the network OUR rover firmware, and which version?  (Run it from a laptop or phone-hotspot-joined PC.)

    python tools/check_rover.py [host] [--key ACCESS_CODE] [--expect 0.4.0]

`host` is the rover's IP address or name (default 192.168.4.1, the address of the rover's own WiFi network: join
"RoverSetup-xxxx" or the rover's network first). The check uses only what our firmware's web server answers:

    /api/ping     -> {"ok":true,"id":"rover-..."}
    /api/status   -> JSON with "ver" (firmware version), "mode", "gps", "imu", "log", ...

and prints a verdict. Anything else (another program's page, no answer) is reported as NOT our firmware, with the page title,
so you can see what it is. Exit code 0 only if it IS our firmware (and the version matches --expect, when given).
"""
import argparse
import json
import re
import sys
import urllib.error
import urllib.parse
import urllib.request

REQUIRED_STATUS_KEYS = ("id", "ver", "mode", "gps", "imu", "log", "wheels")


def fetch(url, timeout=4.0):
    """(http status, body text) or (None, error text)."""
    try:
        with urllib.request.urlopen(url, timeout=timeout) as r:
            return r.status, r.read(200_000).decode("utf-8", errors="replace")
    except urllib.error.HTTPError as e:
        return e.code, e.read(20_000).decode("utf-8", errors="replace")
    except Exception as e:  # no route, refused, timeout...
        return None, str(e)


def title_of(html):
    m = re.search(r"<title[^>]*>(.*?)</title>", html, re.I | re.S)
    return m.group(1).strip() if m else ""


def check(host, key="", expect=None, timeout=4.0):
    """Returns (is_ours, lines): a verdict and the lines to show."""
    base = host if host.startswith("http") else "http://" + host
    base = base.rstrip("/")
    lines = []
    code, body = fetch(base + "/api/ping", timeout)
    if code is None:
        return False, [f"NO ANSWER from {base}: {body}",
                       "Is your phone/laptop on the rover's WiFi (RoverSetup-xxxx or the same network)? Is the rover powered?"]
    ping = None
    try:
        ping = json.loads(body)
    except ValueError:
        pass
    if not (code == 200 and isinstance(ping, dict) and ping.get("ok") is True and "id" in ping):
        _, page = fetch(base + "/", timeout)
        lines.append(f"NOT OUR FIRMWARE. {base}/api/ping did not answer like it (HTTP {code}).")
        t = title_of(page) if page else ""
        lines.append(f"The page at {base}/ is titled: {t!r}" if t else f"The page at {base}/ has no title.")
        lines.append("Our firmware's page is titled 'Rover control'. Flash v0.4.0 (docs/CONTRIBUTOR_GUIDE.md, Part 2).")
        return False, lines

    code, body = fetch(base + "/api/status?" + urllib.parse.urlencode({"k": key}), timeout)
    if code == 401:
        return True, [f"OUR FIRMWARE (id {ping['id']}), but it wants the access code: run again with --key <code>."]
    try:
        st = json.loads(body)
    except ValueError:
        st = None
    missing = [k for k in REQUIRED_STATUS_KEYS if not isinstance(st, dict) or k not in st]
    if code != 200 or missing:
        return False, [f"NOT OUR FIRMWARE, or a broken one: /api/status gave HTTP {code}, missing {missing or 'everything'}."]

    lines.append(f"OUR FIRMWARE   id {st['id']}   version {st['ver']}   mode {st['mode']}")
    g, i, lg = st["gps"], st["imu"], st["log"]
    lines.append(f"  GPS   {'fix' if g.get('fix') else ('searching' if g.get('ok') else 'NO DATA')}, {g.get('sats', 0)} satellites, "
                 f"HDOP {g.get('hdop')}, {g.get('hz')} Hz")
    lines.append(f"  IMU   {'answering' if i.get('ok') else 'NOT ANSWERING'}, {'calibrated' if i.get('cal') else 'not calibrated'}, "
                 f"heading {'aligned' if i.get('yawOk') else 'not aligned'}, tilt {i.get('tilt')} deg")
    lines.append(f"  Log   {lg.get('files')} file(s) queued, {lg.get('rows')} rows this boot, GitHub token {'set' if lg.get('tok') else 'NOT set'}")
    ok = True
    if expect and st["ver"] != expect:
        ok = False
        lines.append(f"  VERSION MISMATCH: expected {expect}, the rover runs {st['ver']}.")
    return ok, lines


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("host", nargs="?", default="192.168.4.1")
    ap.add_argument("--key", default="", help="access code (not needed on the rover's own WiFi)")
    ap.add_argument("--expect", help="the firmware version you expect, e.g. 0.4.0")
    args = ap.parse_args(argv)
    ok, lines = check(args.host, args.key, args.expect)
    print("\n".join(lines))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
