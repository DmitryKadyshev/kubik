#!/usr/bin/env python3
"""Short read-only and validation checks for a provisioned Tess on a trusted LAN."""
import argparse
import http.client
import ipaddress
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ip", type=ipaddress.IPv4Address)
    parser.add_argument("--token-file", required=True, type=Path)
    args = parser.parse_args()
    secret = args.token_file.read_text().strip()
    assert len(secret) == 64 and all(c in "0123456789abcdef" for c in secret)
    origin = f"http://{args.ip}:8080"

    def request(path, data=None, expected=200, **extra):
        headers = {"Authorization": f"Bearer {secret}", "Content-Type": "application/json",
                   "Accept": "application/json, text/event-stream", **extra}
        conn = http.client.HTTPConnection(str(args.ip), 8080, timeout=6)
        try:
            body = json.dumps(data) if data is not None else None
            conn.request("POST" if body else "GET", path, body, headers)
            response = conn.getresponse()
            raw = response.read()
            assert response.status == expected, (path, response.status, expected)
            assert secret.encode() not in raw
            return json.loads(raw) if raw else None
        finally:
            conn.close()

    def rpc(method, **params):
        return request("/mcp", dict(jsonrpc="2.0", id=1, method=method, params=params))["result"]

    request("/api/v1/status", expected=401, Authorization="Bearer invalid")
    request("/api/v1/settings", {"volume": -1}, 403, Origin="https://invalid.example")
    request("/api/v1/settings", {"volume": -1}, 400, Origin=origin)
    request("/api/v1/screen", {"state": "restart"}, 400)
    request("/api/v1/events/stream", expected=401, Authorization="Bearer invalid")
    request("/api/v1/voice", expected=401, Authorization="Bearer invalid")
    request("/api/v1/storage", expected=401, Authorization="Bearer invalid")
    for action in ("unmount", "test", "cleanup", "rescan", "settings"):
        request("/api/v1/storage/" + action, {}, 401, Authorization="Bearer invalid")
        request("/api/v1/storage/" + action, {"path": "/other"}, 400)
    request("/api/v1/storage/settings", {"mode": "bad"}, 400)
    settings = request("/api/v1/voice")
    for direction in ("stt", "tts"):
        assert "key" not in settings[direction] and isinstance(settings[direction]["has_key"], bool)
    request("/api/v1/say", {"text": "   "}, 400)
    request("/api/v1/speak", {"text": " ", "emotion": "happy"}, 400)
    request("/api/v1/agent/status", {"status": "invalid"}, 400)
    request("/api/v1/messages/ack", {"id": "not-a-message"}, 409)
    rpc("initialize", protocolVersion="2025-11-25", capabilities={}, clientInfo=dict(name="smoke", version="1"))
    request("/mcp", dict(jsonrpc="2.0", method="notifications/initialized"), 202)
    tools = {t["name"] for t in rpc("tools/list")["tools"]}
    routes = {"storage": "storage_status", "status": "get_status", "capabilities": "capabilities",
              "animation": "animation_status", "events": "events", "voice/status": "voice_status",
              "agent/status": "agent_status", "messages/next": "next_message"}
    assert tools == {"kubik_" + t for t in [*routes.values(), "settings", "animate", "cancel", "screen", "speech", "card", "say", "set_status", "speak", "ack_message"]}
    for path, name in routes.items():
        data = request("/api/v1/" + path)
        result = rpc("tools/call", name="kubik_" + name, arguments={})
        assert not result["isError"]
        assert data.keys() == json.loads(result["content"][0]["text"]).keys()
    print("Tess REST and MCP checks passed")


if __name__ == "__main__":
    main()
