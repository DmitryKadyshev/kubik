#!/usr/bin/env python3
"""Exercise host signing, C envelope parser and rejection of damaged/incompatible packages."""
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import threading
import zipfile
from http.server import BaseHTTPRequestHandler, HTTPServer

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("ota", ROOT / "tools/ota-update.py")
ota = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ota)


def expect_fail(fn):
    try:
        fn()
    except (ValueError, KeyError):
        return
    raise AssertionError("Invalid input accepted")


def fixture(path, bad_hash=False, legacy=False, wrong_chip=False):
    app = bytearray(512)
    app[0] = 0xE9
    struct.pack_into("<H", app, 12, 9 if wrong_chip else 13)
    assets = b"KAST" + struct.pack("<I", 1) + struct.pack("<24sII", b"wake/tessa", 40, 4) + b"test"
    table = b"".join(struct.pack("<HBBII16sI", 0x50AA, kind, subtype, addr, size, name.encode(), 0)
                     for name, (kind, subtype, addr, size) in ota.LAYOUT.items())
    data = {"bootloader.bin": b"boot", "partition-table.bin": table,
            "ota_data_initial.bin": b"\xff" * 8192, "kubik.bin": bytes(app), "assets.bin": assets}
    parts = [{"file": name, "offset": ota.PARTS[name][0], "size": len(blob),
              "sha256": hashlib.sha256(blob).hexdigest()} for name, blob in data.items()]
    if bad_hash:
        parts[-1]["sha256"] = "0" * 64
    if legacy:
        parts[-1]["offset"] = 0x320000
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr("manifest.json", json.dumps({"character":"Tess", "chip":"esp32c6",
            "flash_size":"16MB", "parts":parts}))
        for name, blob in data.items():
            archive.writestr(name, blob)
    return bytes(app), assets


def main():
    with tempfile.TemporaryDirectory(prefix="kubik-ota-test-") as tmp:
        d = Path(tmp)
        key = d / "owner.pem"
        ota.keygen(key)
        expect_fail(lambda: ota.keygen(key))
        bundle = d / "usb.zip"
        app, assets = fixture(bundle)
        assert ota.verified_bundle(bundle) == (app, assets)
        packet = ota.sign_bundle(bundle, key, d / "update.kota")
        meta, signature, got, asset_hash = ota.parse_envelope(packet)
        assert got == app and asset_hash == hashlib.sha256(assets).digest()
        (d / "pub.pem").write_bytes(ota.openssl("pkey", "-in", key, "-pubout"))
        (d / "meta.bin").write_bytes(meta)
        (d / "signature.bin").write_bytes(signature)
        subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(d / "pub.pem"),
                        "-signature", str(d / "signature.bin"), str(d / "meta.bin")], check=True)
        changed = bytearray(meta); changed[44] ^= 1
        (d / "meta.bin").write_bytes(changed)
        assert subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(d / "pub.pem"),
                               "-signature", str(d / "signature.bin"), str(d / "meta.bin")],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0
        expect_fail(lambda: ota.parse_envelope(packet[:-1]))
        expect_fail(lambda: ota.parse_envelope(packet[:-1] + bytes([packet[-1] ^ 1])))
        expect_fail(lambda: ota.parse_envelope(b"BAD!" + packet[4:]))
        fixture(bundle, bad_hash=True)
        expect_fail(lambda: ota.verified_bundle(bundle))
        fixture(bundle, legacy=True)
        expect_fail(lambda: ota.verified_bundle(bundle))
        fixture(bundle, wrong_chip=True)
        expect_fail(lambda: ota.verified_bundle(bundle))
        exe = d / "ota-format"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-I", str(ROOT / "firmware/main"),
                        str(ROOT / "firmware/sim/ota_format_test.c"), "-o", str(exe)], check=True)
        subprocess.run([str(exe), str(d / "update.kota")], check=True)

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self):
                data = self.rfile.read(int(self.headers["Content-Length"]))
                good = self.path == "/ota" and self.headers["X-Kubik-OTA-Token"] == "0123456789abcdef" and data == packet
                self.send_response(200 if good else 403)
                self.end_headers()
                self.wfile.write(json.dumps({"ok":good, "rebooting":good}).encode())
            def log_message(self, *_):
                pass
        server = HTTPServer(("127.0.0.1", 0), Handler)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            assert ota.upload("127.0.0.1", packet, "0123456789abcdef", server.server_port, False)["ok"]
            expect_fail(lambda: ota.upload("127.0.0.1", packet, "0000000000000000", server.server_port, False))
        finally:
            server.shutdown()
            server.server_close()
            thread.join()
        if len(sys.argv) > 1:
            real = Path(sys.argv[1])
            ota.sign_bundle(real, key, d / "real.kota")
            subprocess.run([str(exe), str(d / "real.kota")], check=True)
    print("OTA signing, format, asset binding, tamper rejection and mock HTTP upload: OK")


if __name__ == "__main__":
    main()
