#!/usr/bin/env python3
"""Serve the production HTTP adapter with native I/O doubles for the real SDK."""
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import os
from pathlib import Path
import subprocess
import sys
import threading

ROOT = Path(__file__).resolve().parent.parent


def handler(process):
    class Handler(BaseHTTPRequestHandler):
        def exchange(self):
            length = int(self.headers.get("Content-Length", 0))
            wire = {"method": self.command, "headers": dict(self.headers),
                    "body": self.rfile.read(length).decode("utf-8")}
            process.stdin.write(json.dumps(wire) + "\n")
            process.stdin.flush()
            line = process.stdout.readline()
            if not line:
                raise RuntimeError("Native HTTP adapter terminated")
            result = json.loads(line)
            body = result["body"].encode("utf-8")
            self.send_response(result["status"])
            self.send_header("Content-Type", result["type"] or "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        do_POST = exchange
        do_GET = exchange
        do_DELETE = exchange

        def log_message(self, *_args):
            pass

    return Handler


def main():
    process = subprocess.Popen([sys.argv[1], "--bridge"], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, text=True, encoding="utf-8")
    server = HTTPServer(("127.0.0.1", 0), handler(process))
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    try:
        env = dict(os.environ, MCP_TEST_URL=f"http://127.0.0.1:{server.server_port}/mcp")
        subprocess.run(["node", "tools/test-mcp-sdk.mjs"], cwd=ROOT, env=env, check=True, timeout=40)
    finally:
        server.shutdown()
        server.server_close()
        worker.join(timeout=5)
        process.stdin.close()
        try:
            code = process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise RuntimeError("Native adapter did not exit")
        if code:
            raise RuntimeError(f"Native adapter failed: {code}")


if __name__ == "__main__":
    main()
