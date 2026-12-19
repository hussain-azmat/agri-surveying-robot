#!/usr/bin/env python3
"""Build the survey-rover RELEASE firmware (no secrets inside) and publish it to the standalone-survey branch.

    python tools/publish_survey.py [--cli path/to/arduino-cli] [--no-push] [--force]

What it does:
  1. Copies survey-rover/ to a temp folder WITHOUT secrets.h and compiles it for the ESP32 Dev Module.
  2. Refuses to go on if the image is too big for an app slot, or contains any value from your secrets.h
     (the repo is public: the .bin must never carry the WiFi password or the GitHub token).
  3. Commits firmware/version.txt (the FIRMWARE_VERSION from survey-rover/config.h) and firmware/rover.bin to the
     standalone-survey branch and pushes it. The rover reads exactly those two files.
Bump FIRMWARE_VERSION in survey-rover/config.h first: the rover only updates when the version differs.
Needs: esp32:esp32 core 3.1.x installed in arduino-cli. Uses your normal git credentials for the push.
"""
import argparse, re, shutil, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SKETCH = ROOT / "survey-rover"
BRANCH = "standalone-survey"
APP_SLOT = 1310720  # default 4 MB partition scheme (two 1.25 MB app slots)


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd))
    return subprocess.run([str(c) for c in cmd], check=True, **kw)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cli", default="arduino-cli")
    ap.add_argument("--no-push", action="store_true", help="build and check only")
    ap.add_argument("--force", action="store_true", help="publish even if this version is already on the branch")
    args = ap.parse_args()

    version = re.search(r'#define\s+FIRMWARE_VERSION\s+"([^"]+)"', (SKETCH / "config.h").read_text(encoding="utf-8")).group(1)
    secrets = []
    sp = SKETCH / "secrets.h"
    if sp.exists():
        secrets = [v for v in re.findall(r'#define\s+SECRET_\w+\s+"([^"]+)"', sp.read_text(encoding="utf-8")) if len(v) >= 4]

    tmp = Path(tempfile.mkdtemp(prefix="survey_release_"))
    try:
        stage = tmp / "survey-rover"
        stage.mkdir()
        for f in SKETCH.iterdir():
            if f.is_file() and f.suffix in (".ino", ".h") and f.name != "secrets.h":
                shutil.copy2(f, stage / f.name)
        out = tmp / "out"
        run([args.cli, "compile", "--fqbn", "esp32:esp32:esp32", "--warnings", "all", "--build-path", tmp / "build", "--output-dir", out, stage])
        binf = out / "survey-rover.ino.bin"
        data = binf.read_bytes()
        if len(data) > APP_SLOT:
            sys.exit(f"image is {len(data)} bytes, bigger than one app slot ({APP_SLOT})")
        for v in secrets:
            if v.encode() in data:
                sys.exit("REFUSING TO PUBLISH: the release image contains a value from secrets.h")
        print(f"release image: {len(data)} bytes ({len(data) * 100 // APP_SLOT}% of an app slot), no secrets inside, version {version}")

        remote = subprocess.run(["git", "-C", ROOT, "remote", "get-url", "origin"], check=True, capture_output=True, text=True).stdout.strip()
        wt = tmp / "branch"
        run(["git", "clone", "--quiet", "--depth", "1", "--branch", BRANCH, remote, wt])
        vf = wt / "firmware" / "version.txt"
        if vf.exists() and vf.read_text().strip() == version and not args.force:
            sys.exit(f"version {version} is already published on {BRANCH}: bump FIRMWARE_VERSION in survey-rover/config.h (or use --force)")
        (wt / "firmware").mkdir(exist_ok=True)
        vf.write_text(version + "\n")
        (wt / "firmware" / "rover.bin").write_bytes(data)
        run(["git", "-C", wt, "add", "firmware"])
        run(["git", "-C", wt, "commit", "--quiet", "-m", f"survey-rover firmware {version}"])
        if args.no_push:
            print("--no-push: built and committed in a temp clone only, nothing was pushed")
        else:
            run(["git", "-C", wt, "push", "--quiet", "origin", BRANCH])
            print(f"published {version} to {BRANCH}: the rover picks it up at its next boot (when it is on Wi-Fi)")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
