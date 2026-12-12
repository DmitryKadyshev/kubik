#!/usr/bin/env python3
"""Single-agent Tess example. Send KEY transcripts to a local Ollama model via loopback."""
import argparse
import http.client
import ipaddress
import json
from pathlib import Path
import re
import time

VERSION = "2025-11-25"
EMOTIONS = "neutral happy joy love sad angry surprised confused sleepy thinking wink shy proud dizzy".split()
ANIMATIONS = "none wink yawn look roll sneeze hiccup puff smile".split()


def post(host, port, path, body, headers, timeout):
    conn = http.client.HTTPConnection(host, port, timeout=timeout)
    try:
        conn.request("POST", path, json.dumps(body, ensure_ascii=False).encode(), headers)
        response = conn.getresponse()
        data = response.read(65537)
        if response.status not in (200, 202) or len(data) > 65536:
            raise RuntimeError(f"{path} HTTP {response.status}")
        return json.loads(data) if data else None
    finally:
        conn.close()


def generate(model, text):
    props = {"text": {"type": "string", "maxLength": 150},
             "emotion": {"type": "string", "enum": EMOTIONS},
             "animation": {"type": "string", "enum": ANIMATIONS}}
    schema = {"type": "object", "properties": props, "required": list(props), "additionalProperties": False}
    instruction = ("Answer the user's question in their language in one short spoken sentence. "
                   "Choose a fitting facial emotion and animation. You cannot run commands or change files.")
    payload = {"model": model, "stream": False, "think": False, "format": schema,
               "messages": [{"role": "system", "content": instruction}, {"role": "user", "content": text}],
               "options": {"temperature": 0.2, "num_predict": 192}}
    result = post("127.0.0.1", 11434, "/api/chat", payload, {"Content-Type": "application/json"}, 90)
    answer = json.loads(result["message"]["content"])
    if not isinstance(answer, dict) or set(answer) != set(props):
        raise ValueError("Invalid answer")
    if answer["emotion"] not in EMOTIONS or answer["animation"] not in ANIMATIONS:
        raise ValueError("Invalid expression")
    if not isinstance(answer["text"], str) or not answer["text"].strip() or len(answer["text"].encode()) > 480:
        raise ValueError("Invalid spoken text")
    return answer


class Tess:
    def __init__(self, host, token):
        if not re.fullmatch("[0-9a-f]{64}", token):
            raise ValueError("Expected owner token file")
        self.host = host
        self.auth = {"Authorization": "Bearer " + token}
        self.serial = 0
        self.delivered = None

    def rpc(self, method, **params):
        self.serial += 1
        body = {"jsonrpc": "2.0", "method": method, "params": params}
        headers = dict(self.auth, Accept="application/json, text/event-stream")
        headers["Content-Type"] = "application/json"
        if method != "initialize":
            headers["MCP-Protocol-Version"] = VERSION
        if not method.startswith("notifications/"):
            body["id"] = self.serial
        response = post(self.host, 8080, "/mcp", body, headers, 8)
        if "id" not in body:
            return
        if not response or response.get("id") != self.serial or "result" not in response:
            raise RuntimeError("Invalid MCP response")
        return response["result"]

    def call(self, tool, **args):
        result = self.rpc("tools/call", name="kubik_" + tool, arguments=args)
        if result.get("isError"):
            raise RuntimeError("Rejected MCP tool " + tool)
        return json.loads(result["content"][0]["text"])

    def subscribe(self):
        init = self.rpc("initialize", protocolVersion=VERSION, capabilities={},
                        clientInfo={"name": "tess-ollama", "version": "1"})
        if init["protocolVersion"] != VERSION:
            raise RuntimeError("Unsupported MCP version")
        self.rpc("notifications/initialized")
        required = {"kubik_" + name for name in ("next_message", "ack_message", "speak", "set_status")}
        if not required <= {tool["name"] for tool in self.rpc("tools/list")["tools"]}:
            raise RuntimeError("Update Tess firmware first")
        conn = http.client.HTTPConnection(self.host, 8080, timeout=12)
        try:
            conn.request("GET", "/api/v1/events/stream", headers=self.auth)
            response = conn.getresponse()
            if response.status != 200:
                raise RuntimeError(f"SSE HTTP {response.status}")
            print("Connected to Tess", flush=True)
            event = b""
            while line := response.readline(2048):
                if line.startswith(b"event: "):
                    event = line[7:].strip()
                elif line.startswith(b"data: ") and event in (b"ready", b"voice_input", b"voice"):
                    message = json.loads(line[6:])
                    if message.get("type") not in ("recording", "transcribing", "speaking", "transcript"):
                        yield
            raise ConnectionError("SSE disconnected")
        finally:
            conn.close()

    def handle(self, item, model):
        message_id = item["id"]
        if self.delivered != message_id:
            self.call("set_status", status="thinking")
            answer = generate(model, item["text"])
            self.call("speak", status="completed", **answer)
            self.delivered = message_id
        ack = self.call("ack_message", id=message_id)
        if not ack.get("acknowledged"):
            raise RuntimeError("Message not acknowledged")
        print("Reply queued and input acknowledged", flush=True)

    def serve(self, model, once):
        for _ in self.subscribe():
            status = self.call("agent_status")
            if status["speech_active"] or not status["pending"]:
                continue
            item = self.call("next_message")
            if item.get("id"):
                self.handle(item, model)
                if once:
                    return


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ip", type=ipaddress.IPv4Address)
    parser.add_argument("--token-file", required=True, type=Path)
    parser.add_argument("--model", default="qwen2.5-coder:7b")
    parser.add_argument("--once", action="store_true", help="Exit after one acknowledged response")
    args = parser.parse_args()
    tess = Tess(str(args.ip), args.token_file.read_text().strip())
    for attempt in range(5):
        try:
            tess.serve(args.model, args.once)
            return
        except (OSError, http.client.HTTPException, RuntimeError, KeyError, ValueError) as error:
            print("Agent connection or request failed:", type(error).__name__, flush=True)
            if args.once or attempt == 4:
                raise SystemExit(1) from None
            time.sleep(2 ** attempt)


if __name__ == "__main__":
    main()
