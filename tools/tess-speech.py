#!/usr/bin/env python3
"""Send 24 kHz mono 16-bit PCM WAV to an awake Tess. Python 3.13+ needs audioop-lts."""
import argparse
import audioop
import base64
import http.client
import ipaddress
import json
from pathlib import Path
import secrets
import sys
import time
import wave

SWAP = bytes((n >> 4) | ((n & 15) << 4) for n in range(256))


def send(conn, headers, packet):
    for _ in range(30):
        conn.request("POST", "/api/v1/speech", json.dumps(packet), headers)
        response = conn.getresponse()
        raw = response.read()
        if response.status == 200:
            return
        if response.status != 409:
            raise RuntimeError(f"HTTP {response.status}")
        error = json.loads(raw)["error"]
        if error != "retry":
            raise RuntimeError(error)
        time.sleep(.05)
    raise TimeoutError("Playback buffer stayed full")


def play(source, conn, headers):
    if (source.getframerate(), source.getnchannels(), source.getsampwidth()) != (24000, 1, 2):
        raise ValueError("Expected 24 kHz mono 16-bit PCM")
    count = (source.getnframes() + 2399) // 2400
    if not 1 <= count <= 1200:
        raise ValueError("Expected non-empty WAV of up to 120 seconds")
    state = None
    stream = secrets.token_hex(8)
    for seq in range(count):
        pcm = source.readframes(2400)
        if not pcm:
            raise ValueError("Truncated WAV")
        if sys.byteorder == "big":
            pcm = audioop.byteswap(pcm, 2)
        encoded, state = audioop.lin2adpcm(pcm.ljust(4800, b"\0"), 2, state)
        data = base64.b64encode(encoded.translate(SWAP)).decode("ascii")
        send(conn, headers, dict(id=stream, seq=seq, final=seq == count - 1, data=data))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ip", type=ipaddress.IPv4Address)
    parser.add_argument("wav")
    parser.add_argument("--token-file", required=True, type=Path)
    args = parser.parse_args()
    headers = {"Authorization": "Bearer " + args.token_file.read_text().strip(), "Content-Type": "application/json"}
    conn = http.client.HTTPConnection(str(args.ip), 8080, timeout=4)
    try:
        with wave.open(args.wav, "rb") as source:
            play(source, conn, headers)
    finally:
        conn.close()


if __name__ == "__main__":
    main()
