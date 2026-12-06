#!/usr/bin/env python3
"""Check a firmware file BEFORE it is flashed: is it really our firmware, in the layout the rover needs?

    python tools/check_image.py agri_rover.ino.merged.bin          # the one-file image flashed at address 0
    python tools/check_image.py ota/firmware.bin --manifest ota/version.txt    # the over-the-air app image

For a merged image it checks the bootloader, the partition table (against Software/Rover/Src/partitions.csv: two OTA slots,
NVS, flash filesystem) and the application at the first OTA slot. For any image it checks the ESP32 application header and
finds our firmware's own version string inside it. With --manifest it also checks the size and MD5 the rovers will verify.
Reads the file only; touches no hardware. Exit code 0 = every check passed.
"""
import argparse
import hashlib
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PARTITIONS_CSV = ROOT / "Software" / "Rover" / "Src" / "partitions.csv"
VERSION_RE = re.compile(rb"agri rover firmware v(\d+\.\d+\.\d+) starting")
APP_DESC_MAGIC = 0xABCD5432


def parse_partition_table(blob, base=0x8000):
    """[(name, offset, size)] from the partition table inside a merged image."""
    entries = []
    for k in range(0, 0x1000, 32):
        raw = blob[base + k: base + k + 32]
        if len(raw) < 32:
            break
        magic = struct.unpack_from("<H", raw, 0)[0]
        if magic == 0xEBEB:  # the MD5 entry that ends the table
            break
        if magic != 0x50AA:
            break
        _type, _sub, off, size = struct.unpack_from("<BBII", raw, 2)
        name = raw[12:28].split(b"\0", 1)[0].decode("ascii", errors="replace")
        entries.append((name, off, size))
    return entries


def parse_csv(path):
    out = {}
    for line in Path(path).read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        p = [x.strip() for x in line.split(",")]
        if len(p) >= 5:
            out[p[0]] = (int(p[3], 0), int(p[4], 0))
    return out


def check_app(app, label="application"):
    """Returns (problems, info) for an application image (starting at its 0xE9 header byte)."""
    problems, info = [], []
    if len(app) < 64 or app[0] != 0xE9:
        return [f"{label}: does not start with the ESP32 image marker 0xE9"], info
    segs = app[1]
    info.append(f"{label}: ESP32 image, {segs} segments, {len(app)} bytes")
    if struct.unpack_from("<I", app, 32)[0] != APP_DESC_MAGIC:
        problems.append(f"{label}: no application descriptor where the Arduino/IDF build puts it")
    m = VERSION_RE.search(app)
    if not m:
        problems.append(f"{label}: our firmware's version string was not found: this is NOT our firmware")
    else:
        info.append(f"{label}: our firmware, version {m.group(1).decode()}")
    return problems, info


def check_merged(blob):
    problems, info = [], []
    if len(blob) < 0x10100:
        return ["file is too small to be a merged image"], info
    if blob[0x1000] != 0xE9:
        problems.append("no bootloader at 0x1000")
    else:
        info.append("bootloader present at 0x1000")
    table = parse_partition_table(blob)
    if not table:
        return problems + ["no partition table at 0x8000"], info
    want = parse_csv(PARTITIONS_CSV)
    got = {n: (o, s) for n, o, s in table}
    for name, (off, size) in want.items():
        if name not in got:
            problems.append(f"partition '{name}' missing from the image's partition table")
        elif got[name] != (off, size):
            problems.append(f"partition '{name}' is at {got[name][0]:#x} size {got[name][1]:#x}, "
                            f"partitions.csv says {off:#x} size {size:#x}")
    if not problems:
        info.append("partition table matches partitions.csv: " + ", ".join(f"{n}@{o:#x}" for n, o, _ in table))
    app0 = got.get("app0", (0x10000, 0))[0]
    p, i = check_app(blob[app0:], "app0 (first OTA slot)")
    return problems + p, info + i


def read_manifest(path):
    d = {}
    for line in Path(path).read_text().splitlines():
        if "=" in line and not line.strip().startswith("#"):
            k, v = line.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image")
    ap.add_argument("--manifest", help="ota/version.txt: also check this app image's size and MD5 against it")
    args = ap.parse_args(argv)
    blob = Path(args.image).read_bytes()
    merged = len(blob) > 0x10000 and blob[0x8000:0x8002] == b"\xaa\x50"
    if merged:
        problems, info = check_merged(blob)
    else:
        problems, info = check_app(blob, Path(args.image).name)
    if args.manifest:
        man = read_manifest(args.manifest)
        if merged:
            problems.append("--manifest is for the app image (ota/firmware.bin), not a merged image")
        else:
            if str(len(blob)) != man.get("size"):
                problems.append(f"size {len(blob)} differs from the manifest's {man.get('size')}")
            md5 = hashlib.md5(blob).hexdigest()
            if md5 != man.get("md5", "").lower():
                problems.append(f"MD5 {md5} differs from the manifest's {man.get('md5')}")
            else:
                info.append(f"size and MD5 match the manifest (version {man.get('version')})")
    for line in info:
        print("ok   ", line)
    for line in problems:
        print("FAIL ", line)
    print("RESULT:", "every check passed" if not problems else f"{len(problems)} problem(s)")
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
