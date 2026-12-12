#!/usr/bin/env python3
"""Back up, check or restore an ESP32-C6 factory application over USB."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

TABLE_OFFSET = 0x8000
SECTOR = 0x1000
APP = "factory.bin"


def esptool(*args, port=None, capture=False):
    command = [sys.executable, "-u", "-m", "esptool", "--chip", "esp32c6"]
    if port:
        command += ["--port", port]
    result = subprocess.run([*command, *map(str, args)], check=True, text=True,
                            stdout=subprocess.PIPE if capture else None, timeout=300)
    return result.stdout


def device_mac(port):
    output = esptool("read_mac", port=port, capture=True)
    found = re.search(r"^(?:BASE )?MAC: ((?:[0-9a-f]{2}:){5}[0-9a-f]{2})\s*$", output, re.MULTILINE)
    if not found:
        raise ValueError("ESP32-C6 MAC not found")
    return found[1]


def read_table(port, directory):
    path = directory / "partition-table.bin"
    esptool("read_flash", hex(TABLE_OFFSET), hex(SECTOR), path, "--no-progress", port=port)
    return path.read_bytes()


def application_entries(table):
    if len(table) != SECTOR:
        raise ValueError("Incorrect partition table length")
    apps = []
    for pos in range(0, SECTOR, 32):
        entry = table[pos:pos + 32]
        if entry == b"\xff" * 32:
            break
        if entry[:2] == b"\xeb\xeb":
            if hashlib.md5(table[:pos]).digest() != entry[16:]:
                raise ValueError("Partition table checksum mismatch")
            break
        magic, kind, subtype, offset, size, _, flags = struct.unpack("<HBBII16sI", entry)
        if magic != 0x50AA:
            raise ValueError("Invalid partition entry")
        if kind == 0:
            apps.append((subtype, offset, size, flags))
    return apps


def factory_region(table):
    apps = application_entries(table)
    if len(apps) != 1:
        raise ValueError("Expected exactly one application partition")
    subtype, offset, size, flags = apps[0]
    if subtype or flags or offset < 0x10000 or offset % 0x10000 or not 0 < size <= 0x800000 or size % SECTOR:
        raise ValueError("Expected an unencrypted, writable factory partition")
    return offset, size


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def image_details(image):
    if image[:1] != b"\xe9" or image[32:36] != b"\x32\x54\xcd\xab":
        raise ValueError("Application has no ESP-IDF image descriptor")
    return {name: image[start:start + width].split(b"\0", 1)[0].decode("ascii")
            for name, start, width in (("version", 48, 32), ("project", 80, 32),
                                       ("time", 112, 16), ("date", 128, 16),
                                       ("idf", 144, 32))}


def manifest(table, image, mac):
    offset, size = factory_region(table)
    if len(image) != size:
        raise ValueError("Incorrect factory image length")
    return {"mac": mac, "offset": offset, "size": size, "table_sha256": sha256(table),
            "image_sha256": sha256(image), "app": image_details(image)}


def capture_app(directory, port):
    mac = device_mac(port)
    table = read_table(port, directory)
    offset, size = factory_region(table)
    app = directory / APP
    esptool("read_flash", hex(offset), hex(size), app, "--no-progress", port=port)
    details = manifest(table, app.read_bytes(), mac)
    esptool("verify_flash", hex(offset), app, port=port)
    print(json.dumps(details, indent=2))
    (directory / "manifest.json").write_text(json.dumps(details, indent=2) + "\n")


def backup(directory, port):
    if directory.exists():
        raise ValueError(f"Backup directory already exists: {directory}")
    directory.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".kubik-backup-", dir=directory.parent) as temp:
        staging = Path(temp)
        capture_app(staging, port)
        staging.rename(directory)


def check(directory):
    saved = json.loads((directory / "manifest.json").read_text())
    actual = manifest((directory / "partition-table.bin").read_bytes(),
                      (directory / APP).read_bytes(), saved["mac"])
    if saved != actual:
        raise ValueError("Backup metadata or checksum mismatch")
    return actual


def restore(directory, port, saved):
    if device_mac(port) != saved["mac"]:
        raise ValueError("USB device differs from the backed-up device")
    with tempfile.TemporaryDirectory(prefix="kubik-partitions-") as temp:
        current = read_table(port, Path(temp))
    if sha256(current) != saved["table_sha256"]:
        raise ValueError("Device partition table differs from the backup")
    offset, app = hex(saved["offset"]), directory / APP
    esptool("write_flash", offset, app, port=port)
    esptool("verify_flash", offset, app, port=port)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("backup", "check", "restore"))
    parser.add_argument("directory", type=Path)
    parser.add_argument("--port", help="Explicit serial port for backup or restore")
    args = parser.parse_args()
    if args.action != "check" and not args.port:
        parser.error("--port is required for backup and restore")
    try:
        if args.action == "backup":
            backup(args.directory, args.port)
        else:
            saved = check(args.directory)
            print(json.dumps(saved, indent=2))
            if args.action == "restore":
                restore(args.directory, args.port, saved)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
