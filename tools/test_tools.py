"""Tests for the release/log tooling:  python -m unittest tools/test_tools.py  (from the repo root)."""
import hashlib
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bump_version  # noqa: E402
import consolidate_logs  # noqa: E402
import publish_ota  # noqa: E402
import check_image  # noqa: E402
import check_rover  # noqa: E402
import ui_preview  # noqa: E402

HEADER = "utc,uptime_ms,fix_n,fix_age_ms,gps_time,lat,lon,alt_m,fix,sats,hdop,speed_mps,course_deg,yaw_deg,pitch_deg,roll_deg,accel_x,accel_y,accel_z,gyro_x,gyro_y,gyro_z,gyro_peak,drift_deg,straight_s,mode,throttle,turn,batt_v,xte_m,wp,event"


def make_repo(version="0.1.0", slot="0x180000"):
    root = Path(tempfile.mkdtemp())
    cfgdir = root / "Software" / "Common" / "Src"
    cfgdir.mkdir(parents=True)
    (cfgdir / "config.h").write_text(f'#define FW_VERSION "{version}"\n')
    pdir = root / "Software" / "Rover" / "Src"
    pdir.mkdir(parents=True)
    (pdir / "partitions.csv").write_text(f"nvs,data,nvs,0x9000,0x5000,\napp0,app,ota_0,0x10000,{slot},\n")
    return root


def make_bin(root, size=200_000, byte=0x11):
    p = root / "app.bin"
    p.write_bytes(bytes([0xE9]) + bytes([byte]) * (size - 1))
    return p


class PublishOta(unittest.TestCase):
    def test_first_publish_writes_manifest_with_correct_md5_and_size(self):
        root = make_repo()
        b = make_bin(root)
        code, published = publish_ota.run(root, b)
        self.assertEqual((code, published), (0, True))
        m = publish_ota.read_manifest(root / "ota" / "version.txt")
        self.assertEqual(m["version"], "0.1.0")
        self.assertEqual(m["md5"], hashlib.md5(b.read_bytes()).hexdigest())
        self.assertEqual(int(m["size"]), 200_000)
        self.assertEqual((root / "ota" / "firmware.bin").read_bytes(), b.read_bytes())

    def test_changed_code_without_a_version_bump_is_not_published(self):
        root = make_repo()
        publish_ota.run(root, make_bin(root, byte=0x11))
        code, published = publish_ota.run(root, make_bin(root, byte=0x22))
        self.assertEqual((code, published), (0, False))
        self.assertEqual(publish_ota.read_manifest(root / "ota" / "version.txt")["md5"],
                         hashlib.md5(bytes([0xE9]) + bytes([0x11]) * 199_999).hexdigest())

    def test_a_newer_version_is_published_numerically_not_alphabetically(self):
        root = make_repo("0.9.0")
        publish_ota.run(root, make_bin(root, byte=0x11))
        (root / "Software" / "Common" / "Src" / "config.h").write_text('#define FW_VERSION "0.10.0"\n')
        code, published = publish_ota.run(root, make_bin(root, byte=0x22))
        self.assertEqual((code, published), (0, True))  # "0.10.0" < "0.9.0" as strings, > as versions
        self.assertEqual(publish_ota.read_manifest(root / "ota" / "version.txt")["version"], "0.10.0")

    def test_going_backwards_is_an_error(self):
        root = make_repo("0.5.0")
        publish_ota.run(root, make_bin(root))
        (root / "Software" / "Common" / "Src" / "config.h").write_text('#define FW_VERSION "0.4.0"\n')
        code, published = publish_ota.run(root, make_bin(root, byte=0x33))
        self.assertEqual((code, published), (1, False))

    def test_an_image_that_does_not_fit_an_ota_slot_is_refused(self):
        root = make_repo(slot="0x20000")  # 128 KB slot
        code, published = publish_ota.run(root, make_bin(root, size=200_000))
        self.assertEqual((code, published), (1, False))
        self.assertFalse((root / "ota").exists())

    def test_not_an_application_image_is_refused(self):
        root = make_repo()
        p = root / "x.bin"
        p.write_bytes(b"\x00" * 200_000)
        self.assertEqual(publish_ota.run(root, p), (1, False))
        tiny = root / "t.bin"
        tiny.write_bytes(b"\xE9" * 100)
        self.assertEqual(publish_ota.run(root, tiny), (1, False))

    def test_dry_run_writes_nothing(self):
        root = make_repo()
        self.assertEqual(publish_ota.run(root, make_bin(root), dry_run=True), (0, False))
        self.assertFalse((root / "ota").exists())

    def test_published_manifest_is_accepted_by_the_firmware_parser_rules(self):
        # Mirror of ota_github.cpp: version x.y.z, 32 hex md5, size between 64 KB and 16 MB.
        root = make_repo()
        publish_ota.run(root, make_bin(root))
        m = publish_ota.read_manifest(root / "ota" / "version.txt")
        publish_ota.parse_semver(m["version"])
        self.assertRegex(m["md5"], r"^[0-9a-f]{32}$")
        self.assertTrue(64 * 1024 <= int(m["size"]) <= 16 * 1024 * 1024)


class BumpVersion(unittest.TestCase):
    def run_bump(self, start, how):
        d = Path(tempfile.mkdtemp()) / "config.h"
        d.write_text(f'// header\n#define FW_VERSION "{start}"\n#define OTHER "9.9.9"\n')
        code = bump_version.main([how], config=d)
        return code, d.read_text()

    def test_patch_minor_major_and_explicit(self):
        self.assertIn('"0.1.1"', self.run_bump("0.1.0", "patch")[1])
        self.assertIn('"0.2.0"', self.run_bump("0.1.7", "minor")[1])
        self.assertIn('"1.0.0"', self.run_bump("0.4.2", "major")[1])
        self.assertIn('"2.5.1"', self.run_bump("0.1.0", "2.5.1")[1])

    def test_only_fw_version_changes(self):
        code, text = self.run_bump("0.1.0", "patch")
        self.assertEqual(code, 0)
        self.assertIn('#define OTHER "9.9.9"', text)
        self.assertIn("// header", text)

    def test_garbage_is_rejected_and_file_untouched(self):
        code, text = self.run_bump("0.1.0", "banana")
        self.assertEqual(code, 1)
        self.assertIn('"0.1.0"', text)


class ConsolidateLogs(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp()) / "logs"

    def chunk(self, rover, day, name, rows, header=HEADER):
        d = self.root / rover / day
        d.mkdir(parents=True, exist_ok=True)
        lines = ([header] if header is not None else []) + list(rows)  # header=None: the rows already carry their own lines
        (d / name).write_text("\n".join(lines) + "\n")

    def test_chunks_become_one_day_file_in_order_with_one_header(self):
        self.chunk("rover-A", "2026-10-01", "000001_001.csv", ["b1", "b2"])
        self.chunk("rover-A", "2026-10-01", "000001_000.csv", ["a1", "a2"])
        self.chunk("rover-A", "2026-10-01", "000002_000.csv", ["c1"])
        merged, problems = consolidate_logs.consolidate(self.root, "2026-10-05")
        self.assertEqual(problems, [])
        text = (self.root / "rover-A" / "2026-10-01.csv").read_text().splitlines()
        self.assertEqual(text, [HEADER, "a1", "a2", "b1", "b2", "c1"])
        self.assertFalse((self.root / "rover-A" / "2026-10-01").exists())  # chunks removed

    def test_today_is_left_alone_because_rovers_may_still_be_uploading(self):
        self.chunk("rover-A", "2026-10-05", "000001_000.csv", ["x"])
        merged, _ = consolidate_logs.consolidate(self.root, "2026-10-05")
        self.assertEqual(merged, [])
        self.assertTrue((self.root / "rover-A" / "2026-10-05" / "000001_000.csv").exists())

    def test_late_chunks_are_merged_into_the_existing_day_file(self):
        self.chunk("rover-A", "2026-10-01", "000001_000.csv", ["a1"])
        consolidate_logs.consolidate(self.root, "2026-10-05")
        self.chunk("rover-A", "2026-10-01", "000009_000.csv", ["late1"])  # an offline rover catching up
        consolidate_logs.consolidate(self.root, "2026-10-06")
        text = (self.root / "rover-A" / "2026-10-01.csv").read_text().splitlines()
        self.assertEqual(text, [HEADER, "a1", "late1"])

    def test_a_chunk_with_a_different_header_is_not_mixed_in(self):
        self.chunk("rover-A", "2026-10-01", "000001_000.csv", ["a1"])
        self.chunk("rover-A", "2026-10-01", "000002_000.csv", ["z"], header="other,columns")
        merged, problems = consolidate_logs.consolidate(self.root, "2026-10-05")
        self.assertEqual(len(problems), 1)
        self.assertEqual((self.root / "rover-A" / "2026-10-01.csv").read_text().splitlines(), [HEADER, "a1"])
        self.assertTrue((self.root / "rover-A" / "2026-10-01" / "000002_000.csv").exists())

    def test_metadata_lines_are_kept_once_and_the_header_appears_once(self):
        meta = "# schema=2 fw=0.4.0 rover=rover-A"
        self.chunk("rover-A", "2026-10-01", "000001_000.csv", [meta, HEADER, "a1", "a2"], header=None)
        self.chunk("rover-A", "2026-10-01", "000001_001.csv", [meta, HEADER, "a3"], header=None)  # same file, 2nd chunk
        self.chunk("rover-A", "2026-10-01", "000002_000.csv", ["# schema=2 fw=0.5.0 rover=rover-A", HEADER, "b1"], header=None)
        merged, problems = consolidate_logs.consolidate(self.root, "2026-10-05")
        self.assertEqual(problems, [])
        text = (self.root / "rover-A" / "2026-10-01.csv").read_text().splitlines()
        self.assertEqual(text, [meta, HEADER, "a1", "a2", "a3", "# schema=2 fw=0.5.0 rover=rover-A", "b1"])

    def test_rovers_are_kept_separate_and_unsynced_is_merged_too(self):
        self.chunk("rover-A", "2026-10-01", "000001_000.csv", ["a"])
        self.chunk("rover-B", "2026-10-01", "000001_000.csv", ["b"])
        self.chunk("rover-A", "unsynced", "000003_000.csv", ["u"])
        merged, _ = consolidate_logs.consolidate(self.root, "2026-10-05")
        self.assertEqual(len(merged), 3)
        self.assertEqual((self.root / "rover-B" / "2026-10-01.csv").read_text().splitlines()[1], "b")
        self.assertTrue((self.root / "rover-A" / "unsynced.csv").exists())

    def test_missing_logs_dir_is_fine(self):
        self.assertEqual(consolidate_logs.consolidate(self.root / "nope", "2026-10-05"), ([], []))


class PinChecks(unittest.TestCase):
    """The compile-time pin checks in config.h must catch real wiring mistakes."""

    CONFIG = Path(__file__).resolve().parent.parent / "Software" / "Common" / "Src" / "config.h"

    def compiles(self, mutate=None):
        import shutil
        import subprocess
        gpp = shutil.which("g++")
        if not gpp:
            self.skipTest("g++ not available")
        text = self.CONFIG.read_text(encoding="utf-8")
        if mutate:
            mutated = mutate(text)
            self.assertNotEqual(mutated, text, "mutation did not change config.h")
            text = mutated
        d = Path(tempfile.mkdtemp())
        (d / "config.h").write_text(text, encoding="utf-8")
        (d / "t.cpp").write_text('#include "config.h"\nint main(){return 0;}\n')
        p = subprocess.run([gpp, "-std=c++17", "-fsyntax-only", str(d / "t.cpp")], capture_output=True, text=True)
        return p.returncode == 0, p.stderr

    def test_shipped_pin_map_is_valid(self):
        ok, err = self.compiles()
        self.assertTrue(ok, err)

    @staticmethod
    def en_wired(text, en="{13, 23, 4, 16}"):
        # The EN pins are only checked in the EN-wired design (as built: jumpers fitted, MOTOR_EN_WIRED false). Switch it on,
        # and move the GPS RX off GPIO 16 so that the only thing under test is the EN list.
        return (text.replace("MOTOR_EN_WIRED = false", "MOTOR_EN_WIRED = true")
                    .replace("PIN_GPS_RX = 16", "PIN_GPS_RX = 34")
                    .replace("{13, 23, 4, 16}", en))

    def test_the_target_en_wired_pin_map_is_valid(self):
        ok, err = self.compiles(lambda t: self.en_wired(t))
        self.assertTrue(ok, err)

    def test_the_original_sketch_clash_is_rejected(self):
        # The Oct-10 sketch used GPIO 21 for BR_EN, which is also the IMU's I2C SDA.
        ok, err = self.compiles(lambda t: self.en_wired(t, "{13, 23, 4, 21}"))
        self.assertFalse(ok)
        self.assertIn("share one GPIO", err)

    def test_a_flash_pin_or_boot_pin_for_enable_is_rejected(self):
        ok, _ = self.compiles(lambda t: self.en_wired(t, "{13, 23, 4, 9}"))   # flash pin
        self.assertFalse(ok)
        ok, _ = self.compiles(lambda t: self.en_wired(t, "{13, 23, 4, 12}"))  # boot-strap pin
        self.assertFalse(ok)
        ok, _ = self.compiles(lambda t: self.en_wired(t, "{13, 23, 4, 36}"))  # input-only
        self.assertFalse(ok)


class ControlPage(unittest.TestCase):
    """The control page lives in a C++ string, so the compiler cannot catch a mistake in it: check it here."""

    @classmethod
    def setUpClass(cls):
        cls.html = ui_preview.extract_page("UI_CONTROL_HTML")

    def test_page_is_self_contained_and_small(self):
        self.assertLess(len(self.html), 48_000)  # it sits in the firmware image
        import re
        urls = re.findall(r"""(?:src|href)\s*=\s*["']https?://""", self.html)
        self.assertEqual(urls, [], "the page must work with no internet: no external scripts or styles")
        self.assertNotIn("innerHTML", self.html, "server text must only be inserted with textContent")

    def test_every_control_the_script_uses_exists(self):
        import re
        ids = set(re.findall(r"""\bid=["']([A-Za-z0-9_-]+)["']""", self.html))
        used = set(re.findall(r"""\$\('([A-Za-z0-9_-]+)'\)""", self.html))
        self.assertEqual(sorted(used - ids), [], "the script refers to elements that are not in the page")

    def test_remote_controls_are_present(self):
        for needle in ("ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight", "KeyW", "KeyA", "KeyS", "KeyD", "Escape", "Space",
                       'id="stop"', 'id="arm"', 'id="disarm"', 'id="spd"', "data-d=\"fl\"", "data-d=\"br\"", 'id="map"'):
            self.assertIn(needle, self.html)

    def test_javascript_is_syntactically_valid(self):
        import re
        import shutil
        import subprocess
        node = shutil.which("node")
        if not node:
            self.skipTest("node not available")
        js = re.search(r"<script>(.*?)</script>", self.html, re.S).group(1)
        d = Path(tempfile.mkdtemp())
        (d / "page.js").write_text(js, encoding="utf-8")
        p = subprocess.run([node, "--check", str(d / "page.js")], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_setup_page_is_still_present(self):
        self.assertIn("Rover WiFi setup", ui_preview.extract_page("UI_SETUP_HTML"))


class SimulatedRover(unittest.TestCase):
    """tools/ui_preview.py must speak the same API as remote.cpp, or the preview would mislead."""

    def test_arm_drive_stop(self):
        r = ui_preview.SimRover()
        self.assertEqual(r.act("drive", {"t": "1", "s": "0"})["ok"], False)  # not armed: refused, as the firmware does
        self.assertTrue(r.act("arm", {})["ok"])
        r.act("drive", {"t": "0.5", "s": "-0.25"})
        self.assertEqual((r.t, r.s), (0.5, -0.25))
        self.assertEqual(r.status()["mode"], "MANUAL")
        self.assertTrue(r.act("stop", {})["ok"])
        s = r.status()
        self.assertEqual((s["mode"], s["reason"]), ("DISARMED", "USER_STOP"))

    def test_status_has_every_field_the_page_reads(self):
        s = ui_preview.SimRover().status()
        for k in ("id", "ver", "net", "ip", "host", "clock", "mode", "reason", "up", "heap", "cap", "rssi", "gps", "imu",
                  "follow", "rec", "recN", "path", "log", "ota", "wheels"):
            self.assertIn(k, s)


class ImageCheck(unittest.TestCase):
    """tools/check_image.py must accept our firmware, reject anything else, and notice a layout that would not boot."""

    @staticmethod
    def fake_app(version="0.4.0", size=2000):
        app = bytearray(size)
        app[0] = 0xE9
        app[1] = 5
        app[32:36] = (0xABCD5432).to_bytes(4, "little")
        text = f"agri rover firmware v{version} starting".encode()
        app[200:200 + len(text)] = text
        return bytes(app)

    @staticmethod
    def fake_merged(app, table=None):
        import struct
        want = check_image.parse_csv(check_image.PARTITIONS_CSV)
        blob = bytearray(0x10000) + bytearray(app)
        blob[0x1000] = 0xE9
        for k, (name, (off, size)) in enumerate(want.items()):
            if table and name in table:
                off, size = table[name]
            ent = b"\xaa\x50" + struct.pack("<BBII", 1, 0, off, size) + name.encode().ljust(16, bytes([0])) + bytes(4)
            blob[0x8000 + 32 * k: 0x8000 + 32 * k + 32] = ent
        blob[0x10000:0x10000 + len(app)] = app
        return bytes(blob)

    def run_check(self, data, manifest=None):
        import contextlib
        import io
        d = Path(tempfile.mkdtemp())
        (d / "image.bin").write_bytes(data)
        argv = [str(d / "image.bin")]
        if manifest is not None:
            (d / "version.txt").write_text(manifest)
            argv += ["--manifest", str(d / "version.txt")]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = check_image.main(argv)
        return code, out.getvalue()

    def test_our_app_image_passes_with_a_matching_manifest(self):
        app = self.fake_app()
        manifest = f"version=0.4.0\nmd5={hashlib.md5(app).hexdigest()}\nsize={len(app)}\n"
        code, out = self.run_check(app, manifest)
        self.assertEqual(code, 0, out)
        self.assertIn("version 0.4.0", out)

    def test_a_manifest_that_does_not_match_is_caught(self):
        app = self.fake_app()
        code, out = self.run_check(app, "version=0.4.0\nmd5=" + "0" * 32 + "\nsize=1\n")
        self.assertEqual(code, 1)
        self.assertIn("MD5", out)

    def test_someone_elses_firmware_or_junk_is_rejected(self):
        code, out = self.run_check(bytes(2000))
        self.assertEqual(code, 1)
        other = bytearray(self.fake_app())
        other[200:260] = bytes(60)  # a valid ESP32 image without our version string
        code, out = self.run_check(bytes(other))
        self.assertEqual(code, 1)
        self.assertIn("NOT our firmware", out)

    def test_a_merged_image_with_the_right_layout_passes(self):
        code, out = self.run_check(self.fake_merged(self.fake_app()))
        self.assertEqual(code, 0, out)
        self.assertIn("partition table matches", out)

    def test_a_merged_image_with_a_moved_partition_fails(self):
        code, out = self.run_check(self.fake_merged(self.fake_app(), table={"app1": (0x200000, 0x180000)}))
        self.assertEqual(code, 1)
        self.assertIn("app1", out)


class RoverCheck(unittest.TestCase):
    """tools/check_rover.py against the simulated rover (ours) and against another program's web page (not ours)."""

    @staticmethod
    def serve(handler_factory):
        import http.server
        import threading
        srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler_factory)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        return srv, f"127.0.0.1:{srv.server_address[1]}"

    def test_our_firmware_is_recognised_with_its_version(self):
        srv, host = self.serve(ui_preview.make_handler(ui_preview.SimRover(), ui_preview.extract_page))
        try:
            ok, lines = check_rover.check(host, expect=ui_preview.fw_version())
            self.assertTrue(ok, lines)
            self.assertIn("OUR FIRMWARE", lines[0])
            ok, lines = check_rover.check(host, expect="9.9.9")
            self.assertFalse(ok)
            self.assertTrue(any("VERSION MISMATCH" in l for l in lines))
        finally:
            srv.shutdown()

    def test_another_programs_page_is_reported_as_not_ours(self):
        import http.server

        class Other(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                body = b"<html><head><title>Agri Survey Robot</title></head><body>Status: ARMED (MAX SPEED)</body></html>"
                self.send_response(200)
                self.send_header("Content-Type", "text/html")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        srv, host = self.serve(Other)
        try:
            ok, lines = check_rover.check(host)
            self.assertFalse(ok)
            self.assertIn("NOT OUR FIRMWARE", lines[0])
            self.assertTrue(any("Agri Survey Robot" in l for l in lines))
        finally:
            srv.shutdown()

    def test_nothing_listening_is_reported_not_crashed(self):
        ok, lines = check_rover.check("127.0.0.1:9", timeout=1.0)
        self.assertFalse(ok)
        self.assertIn("NO ANSWER", lines[0])


if __name__ == "__main__":
    unittest.main()
