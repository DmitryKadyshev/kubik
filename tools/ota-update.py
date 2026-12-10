#!/usr/bin/env python3
"""Sign and upload Kubik Tess A/B application images. Requires Python 3 and OpenSSL."""
import argparse
import getpass
import hashlib
import http.client
import ipaddress
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_KEY = Path.home() / ".config/kubik/ota.pem"
DEFAULT_BUNDLE = ROOT / "dist/kubik-firmware-tess.zip"
META = struct.Struct(">4sII32s32s")
HEADER = struct.Struct(">4sII32s32sH")
APP_MAX = 0x400000
ASSET_MAX = 0x7E0000
SIG_MAX = 80
PARTS = {
    "bootloader.bin": (0, 0x8000),
    "partition-table.bin": (0x8000, 0x1000),
    "ota_data_initial.bin": (0x10000, 0x2000),
    "kubik.bin": (0x20000, APP_MAX),
    "assets.bin": (0x820000, ASSET_MAX),
}
LAYOUT = {
    "nvs": (1, 2, 0x9000, 0x6000),
    "phy_init": (1, 1, 0xF000, 0x1000),
    "otadata": (1, 0, 0x10000, 0x2000),
    "ota_0": (0, 0x10, 0x20000, APP_MAX),
    "ota_1": (0, 0x11, 0x420000, APP_MAX),
    "assets": (1, 0x40, 0x820000, ASSET_MAX),
}


def openssl(*args, data=None):
    return subprocess.run(["openssl", *map(str, args)], input=data, stdout=subprocess.PIPE,
                          check=True).stdout


def keygen(path):
    path = path.expanduser()
    if path.exists():
        raise ValueError(f"Refusing to overwrite owner key: {path}")
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    private = openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:prime256v1")
    fd = os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    with os.fdopen(fd, "wb") as file:
        file.write(private)
    print(f"Owner signing key created: {path}; back it up securely.")


def public_der(key):
    der = openssl("pkey", "-in", key.expanduser(), "-pubout", "-outform", "DER")
    # OpenSSL prime256v1 public SPKI uses the OID 1.2.840.10045.3.1.7.
    if len(der) > 160 or bytes.fromhex("06082a8648ce3d030107") not in der:
        raise ValueError("Use an EC P-256 (prime256v1) signing key")
    return der


def usb_config(command, port=None):
    args = ["node", str(ROOT / "tools/usb-bridge/bridge.mjs")]
    if port:
        args += ["--port", port]
    args += ["config", json.dumps(command, separators=(",", ":"))]
    result = subprocess.run(args, check=True, stdout=subprocess.PIPE, text=True, timeout=30)
    reply = json.loads(result.stdout.strip())
    if not isinstance(reply, dict) or reply.get("ok") is not True:
        raise ValueError(f"Device rejected command: {reply}")
    return reply


def provision(key, port=None):
    der = public_der(key)
    usb_config({"cmd": "ota-key", "key": der.hex()}, port)
    print(f"Owner public key installed; SHA256 {hashlib.sha256(der).hexdigest()}")
    print("Private key remains on this host.")


def verify_layout(data):
    parsed = {}
    for off in range(0, len(data) - 31, 32):
        magic, kind, subtype, addr, size, label, flags = struct.unpack_from("<HBBII16sI", data, off)
        if magic != 0x50AA:
            break
        label = label.split(b"\0", 1)[0].decode("ascii")
        if label in parsed or flags != 0:
            raise ValueError("Unexpected OTA partition flags or duplicate partition")
        parsed[label] = (kind, subtype, addr, size)
    if parsed != LAYOUT:
        raise ValueError("USB bundle does not have the expected Tess OTA A/B partition table")


def verified_bundle(path):
    with zipfile.ZipFile(path) as z:
        if len(set(z.namelist())) != len(z.namelist()):
            raise ValueError("Duplicate archive entries")
        if z.getinfo("manifest.json").file_size > 65536:
            raise ValueError("Oversized USB manifest")
        manifest = json.loads(z.read("manifest.json"))
        if (manifest.get("character"), manifest.get("chip"), manifest.get("flash_size")) != ("Tess", "esp32c6", "16MB"):
            raise ValueError("OTA supports only Kubik Tess ESP32-C6 16 MB")
        parts = manifest.get("parts", [])
        if len(parts) != len(PARTS) or {p.get("file") for p in parts} != set(PARTS):
            raise ValueError("Expected a migrated five-image OTA USB bundle")
        result = {}
        for p in parts:
            name = p["file"]
            offset, limit = PARTS[name]
            if p.get("offset") != offset or not 0 < p.get("size", 0) <= limit:
                raise ValueError(f"Unexpected image offset or size: {name}")
            if z.getinfo(name).file_size != p["size"]:
                raise ValueError(f"Wrong archive length: {name}")
            data = z.read(name)
            if hashlib.sha256(data).hexdigest() != p.get("sha256"):
                raise ValueError(f"USB bundle hash mismatch: {name}")
            result[name] = data
    verify_layout(result["partition-table.bin"])
    if result["ota_data_initial.bin"] != b"\xff" * 0x2000:
        raise ValueError("OTA Data must be initialized empty for USB migration")
    app, assets = result["kubik.bin"], result["assets.bin"]
    if len(app) < 256 or app[0] != 0xE9 or struct.unpack_from("<H", app, 12)[0] != 13:
        raise ValueError("Not an ESP32-C6 application image")
    if len(assets) < 40 or assets[:4] != b"KAST":
        raise ValueError("Invalid assets pack")
    return app, assets


def make_envelope(app, assets, key):
    public_der(key)
    if not 256 <= len(app) <= APP_MAX or not 40 <= len(assets) <= ASSET_MAX:
        raise ValueError("Application or assets size outside OTA limits")
    meta = META.pack(b"KOT1", len(app), len(assets), hashlib.sha256(app).digest(), hashlib.sha256(assets).digest())
    sig = openssl("dgst", "-sha256", "-sign", key.expanduser(), data=meta)
    if not 8 <= len(sig) <= SIG_MAX:
        raise ValueError("Unexpected ECDSA signature length")
    return meta + struct.pack(">H", len(sig)) + sig + app


def parse_envelope(data):
    if len(data) < HEADER.size or len(data) > HEADER.size + SIG_MAX + APP_MAX:
        raise ValueError("Invalid OTA package length")
    magic, app_size, asset_size, app_hash, asset_hash, sig_size = HEADER.unpack_from(data)
    if (magic != b"KOT1" or not 256 <= app_size <= APP_MAX or not 40 <= asset_size <= ASSET_MAX
            or not 8 <= sig_size <= SIG_MAX or len(data) != HEADER.size + sig_size + app_size):
        raise ValueError("Invalid OTA package header")
    app = data[HEADER.size + sig_size:]
    if hashlib.sha256(app).digest() != app_hash:
        raise ValueError("Application hash mismatch in OTA package")
    return data[:META.size], data[HEADER.size:HEADER.size + sig_size], app, asset_hash


def sign_bundle(bundle, key, output):
    app, assets = verified_bundle(bundle)
    data = make_envelope(app, assets, key)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(data)
    print(f"Signed {output} ({len(app):,} application bytes; assets unchanged)")
    return data


def upload(device, data, token, port=18792, progress=True):
    ip = str(ipaddress.IPv4Address(device))
    if len(token) != 16 or any(c not in "0123456789abcdefABCDEF" for c in token):
        raise ValueError("Enter the 16 hexadecimal characters shown on the Kubik screen")
    parse_envelope(data)
    conn = http.client.HTTPConnection(ip, port, timeout=40)
    try:
        conn.putrequest("POST", "/ota")
        conn.putheader("Content-Type", "application/octet-stream")
        conn.putheader("Content-Length", str(len(data)))
        conn.putheader("X-Kubik-OTA-Token", token.lower())
        conn.putheader("Connection", "close")
        conn.endheaders()
        last = -10
        try:
            for offset in range(0, len(data), 16384):
                end = min(offset + 16384, len(data))
                conn.send(memoryview(data)[offset:end])
                percent = end * 100 // len(data)
                if progress and (percent >= last + 10 or end == len(data)):
                    print(f"Sent {percent}% (device still verifies/commits)", flush=True)
                    last = percent
        except (BrokenPipeError, ConnectionResetError):
            # A device may reject the signature/token before consuming the body.
            pass
        response = conn.getresponse()
        reply = json.loads(response.read(4096))
        if response.status != 200 or reply.get("ok") is not True or reply.get("rebooting") is not True:
            raise ValueError(f"Kubik rejected OTA: HTTP {response.status}, {reply}")
        print("Device accepted the signed image and selected the new boot slot.")
        print("This is not yet a health confirmation. Check ota-info after reboot.")
        return reply
    finally:
        conn.close()


def read_token():
    return os.environ.get("KUBIK_OTA_TOKEN") or getpass.getpass("OTA code from Kubik screen: ").strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    p = sub.add_parser("keygen", help="create a private owner key once")
    p.add_argument("--key", type=Path, default=DEFAULT_KEY)
    p = sub.add_parser("provision", help="install/replace public key over USB; stop USB bridge first")
    p.add_argument("--key", type=Path, default=DEFAULT_KEY)
    p.add_argument("--port", help="USB serial port")
    p = sub.add_parser("info", help="query OTA slot and health over USB")
    p.add_argument("--port", help="USB serial port")
    p = sub.add_parser("sign", help="sign application from a verified five-image USB ZIP")
    p.add_argument("--bundle", type=Path, default=DEFAULT_BUNDLE)
    p.add_argument("--key", type=Path, default=DEFAULT_KEY)
    p.add_argument("--output", type=Path, default=ROOT / "dist/kubik-update.kota")
    p = sub.add_parser("upload", help="upload an already signed .kota package")
    p.add_argument("--device", required=True)
    p.add_argument("--image", type=Path, required=True)
    p.add_argument("--port", type=int, default=18792, help="OTA TCP port")
    p = sub.add_parser("update", help="verify USB ZIP, sign it locally and upload")
    p.add_argument("--bundle", type=Path, default=DEFAULT_BUNDLE)
    p.add_argument("--key", type=Path, default=DEFAULT_KEY)
    p.add_argument("--device", required=True)
    p.add_argument("--port", type=int, default=18792)
    args = parser.parse_args()
    if args.action == "keygen":
        keygen(args.key)
    elif args.action == "provision":
        provision(args.key, args.port)
    elif args.action == "info":
        print(json.dumps(usb_config({"cmd": "ota-info"}, args.port), indent=2))
    elif args.action == "sign":
        sign_bundle(args.bundle, args.key, args.output)
    elif args.action == "upload":
        if args.image.stat().st_size > HEADER.size + SIG_MAX + APP_MAX:
            raise ValueError("Oversized OTA package")
        upload(args.device, args.image.read_bytes(), read_token(), args.port)
    elif args.action == "update":
        app, assets = verified_bundle(args.bundle)
        data = make_envelope(app, assets, args.key)
        upload(args.device, data, read_token(), args.port)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError,
            zipfile.BadZipFile, http.client.HTTPException) as error:
        print(f"OTA failed: {error}", file=sys.stderr)
        sys.exit(1)
