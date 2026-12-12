# Standalone MCP: P0 development profile

Branch `feature/kubik-standalone-mcp-microsd`
See [agent integration](tess-agent.md) and the [agent prompt](tess-agent-prompt.md).

This is experimental Tess firmware with our Mascot face in place of the tesseract.
Tess with the modified Mascot face is the only supported target for this branch.
Plush is deprecated for Standalone MCP.

Tess serves the settings page at `http://KUBIK_IP:8080/`, eighteen tools at
`/mcp` and the matching REST operations below. Enable Standalone MCP over USB
first. All three are unavailable during Wi-Fi setup and while disabled.
Only the HTML is public. Enter the owner token to read or change settings.
The page keeps the token in memory until Lock or navigation. Use the numeric
station IP. REST accepts a matching browser Origin or no Origin and always
requires the owner Bearer token. MCP rejects all Origin headers.

| REST path under `/api/v1/` | MCP tool | Input or result |
|---|---|---|
| GET status | kubik_get_status | Memory, uptime, Wi-Fi, battery, screen, levels, last speech played_ms |
| GET agent/status | kubik_agent_status | Current state, speech activity and pending message count |
| POST agent/status | kubik_set_status | Status with optional emotion, text and progress |
| POST speak | kubik_speak | Text with optional emotion, animation and status |
| GET messages/next | kubik_next_message | Oldest unacknowledged transcript or null |
| POST messages/ack | kubik_ack_message | Confirm consumption by id |
| GET capabilities | kubik_capabilities | Mascot actions and limits |
| GET animation | kubik_animation_status | Active ID and queue length |
| GET events | kubik_events | Last eight input events with sequence numbers since boot |
| POST settings | kubik_settings | One or more integer fields brightness 10–255, volume and ui_volume 0–100 |
| POST screen | kubik_screen | `{"state":"wake"}` or `{"state":"sleep"}` queued. Manual PWR lock takes priority |
| POST animate | kubik_animate | `{"id":"demo","emotion":"happy","text":"Ready","sound":"notify"}` |
| POST cancel | kubik_cancel | `{"id":"demo"}` |
| POST card | kubik_card | `{"text":"Task complete","notify":true}` wakes the display. Up to 1023 UTF-8 bytes |
| POST speech | kubik_speech | One audio packet or just its ID to stop |
| POST say | kubik_say | Synthesize text with the configured provider |
| GET storage | kubik_storage_status | Card status, selected mode, active store, capacity, fallback reason |
| GET voice/status | kubik_voice_status | State, revision and latest transcript |

See [Voice and live events](standalone-voice.md) for provider configuration,
KEY recording, streaming playback and the authenticated SSE subscription.
[Storage](standalone-storage.md) covers the optional card, TTS preload and authenticated maintenance endpoints.
The settings and stream routes are REST-only.

REST POST uses JSON with the same arguments as tools/call. Pass
`Authorization: Bearer <token>` and `Content-Type: application/json`.
Invalid arguments return 400, runtime conflicts 409. Poll events and deduplicate
by seq, resetting on reboot. This bounded snapshot can miss older events.
It includes KEY, BOOT, PWR, touch, gesture, shake and pickup events while listening.

### Client examples

Use a private file containing only the token. On a trusted LAN:

```sh
python3 tools/test-device-api.py KUBIK_IP --token-file TOKEN_FILE
python3 tools/tess-speech.py KUBIK_IP reply.wav --token-file TOKEN_FILE
```

Generate speech on the client and supply a 24 kHz mono signed 16-bit PCM WAV.
The sender uses Python audioop (install audioop-lts on Python 3.13+). Keep
the display awake, exit menus and set Speech to at least 20. Send one stream
at a time with an animation-style `id`, zero-based integer `seq`, boolean
`final` and `data` containing 1600 Base64 characters. Each packet encodes
100 ms of continuous IMA ADPCM starting from predictor/index zero, low nibble
first, without headers. Retry the same packet only on `{"error":"retry"}`.
Limit 120 seconds. A two-second stall, sleep or menu interrupts playback.
The final packet acknowledges buffering. Check played_ms for progress.

An animation is accepted into the existing
four-entry Mascot queue; acceptance does not mean that it has been displayed.
Standalone always uses the Mascot face, including when an older saved preference
selected the tesseract. Menus, voice and power state retain priority.
Status queries and rejected requests do not wake the display.

## MCP transport contract

- Stateless Streamable HTTP, JSON responses; GET and DELETE return 405.
- Supported versions: `2025-03-26`, `2025-06-18`, `2025-11-25`.
  Initialize echoes a supported requested version, otherwise offers `2025-11-25`.
  A client must stop if it cannot use the offered version.
  Unsupported explicit `MCP-Protocol-Version` headers return 400.
- Each POST requires `Content-Type: application/json`,
  `Accept: application/json, text/event-stream`, and the owner Bearer token.
- Origin-bearing requests, including an empty Origin, return 403. This profile
  supports native clients; it does not enable cross-origin browser clients.
- No HTTP sessions, SSE, OAuth discovery, Events, resources or task capability.
  Initialize/initialized is the client lifecycle; no global client-initialized
  flag is shared between independent clients.
- Missing/wrong auth returns 401 before body parsing. Body limit: 2048 bytes;
  JSON depth: eight containers. Body read deadline: three seconds, checked
  between receives with a one-second socket timeout (a blocked receive may
  add up to one second). Three sockets bound the connection count. For rejected
  requests, the server discards up to 4096 already buffered bytes before
  closing, without waiting for the rest of the body.
- Reject malformed JSON, raw/escaped NUL, invalid UTF-8/surrogates, duplicate
  decoded object keys, fractional/nonfinite/unsafe numeric IDs and batches.
  The NUL restriction is deliberate because cJSON strings have no length.
- Parse/structural errors use HTTP 400 and JSON-RPC -32700/-32600; unknown
  methods and invalid tool arguments use -32601/-32602. Runtime tool failures
  return `result.isError`. Notifications never invoke tools and receive an
  empty 202 only for notification method names with object/absent params.
- Animations have ASCII IDs of 1–32 bytes, text of at most 96 UTF-8 bytes,
  integer duration 250–60000 ms, TTL 250–120000 ms, progress 0–100.
  The tool list describes enums and rejects unknown properties.

Plain HTTP exposes Bearer credentials to the local network. Use only a trusted
isolated LAN for P0. HTTPS and a secure setup portal remain P2 work; do not
expose this endpoint to the Internet.

## Provision and smoke test

Start the Node USB bridge in configuration mode and open its local setup page at
`http://127.0.0.1:18791/`.

```sh
node tools/usb-bridge/bridge.mjs --port /dev/ttyACM0 --no-usb-route
```

Choose **Enable Standalone MCP** and copy the generated
bearer token into your MCP client. The page requests a restart and checks the
result. **Disable Standalone MCP** closes the endpoint and leaves USB setup
available. Find the endpoint under **Settings → MCP**. Use **Settings → Status →
Network → Wi-Fi** for the phone wizard on Kubik’s setup network. It saves Wi-Fi
profiles.

For automation, the same bridge accepts an F_CONFIG command:
`{"cmd":"standalone_mcp","enabled":true,"token":"<64 lowercase hex characters>"}`.
Generate a fresh random 32-byte token locally; keep it private. After a successful
reply, reboot. The saved token enables the endpoint and USB setup stays
available. Disable with
`{"cmd":"standalone_mcp","enabled":false}` followed by reboot.
Wi-Fi profiles are preserved. The image omits Kubik agent transport, host
pairing and discovery, WebSocket client and the Muse runtime.

```sh
curl --fail-with-body http://KUBIK_IP:8080/mcp \
  -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' \
  -H 'Accept: application/json, text/event-stream' \
  --data '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"smoke","version":"1"}}}'
```

Send `notifications/initialized` without an ID, then `tools/list` and tool calls.
Use `kubik_animate` with `{"id":"smoke-1","emotion":"happy","duration_ms":1500}`;
poll `kubik_animation_status`, then try cancel, overflow, and expiry while a menu
is open. Reusing an active animation ID returns a tool error instead of replay.

The earlier five-tool WSL2 USB smoke run on one Tess verified Wi-Fi initialization,
HTTP rejection responses, invalid arguments, animation queueing and cancellation,
and 100 status calls while the display stayed off. The test disabled standalone
again and confirmed that the device rejoined its saved network.

Hardware checklist for release:

1. Compare cold boot heap/FPS before and after enabling MCP on the same board.
   Record heap/current minimum/largest block and HTTP task stack minimum from
   `kubik_get_status`; confirm no secrets in responses or logs.
2. Verify missing/wrong token → 401, Origin → 403, wrong content type → 415,
   unacceptable Accept → 406, oversized body → 413, malformed/duplicate JSON
   → 400, invalid arguments → RPC error and no animation.
3. Keep querying status with the screen automatically and manually dark;
   verify Wi-Fi remains reachable and status does not wake the panel.
   Confirm animations still obey current power/menu/voice priority.
4. Disconnect/reconnect Wi-Fi; enter/exit setup; confirm endpoint closes/restarts
   and does not replay a queued command merely because a socket reconnects.
5. Run 100+ calls and a prolonged idle test, checking heap/stack/FPS, watchdogs,
   socket recovery and rejected slow clients. A two-socket cap is not a complete
   flood/rate-limit defense; resource behavior still needs measurement.
6. Disable standalone/reboot and verify the MCP port closes and USB setup works.

## App backup and rollback over USB

In WSL2 attach the ESP32-C6 with usbipd, release the serial port from the bridge,
and confirm the device path. With Python and esptool 4.12.0 installed, run:

```sh
python3 tools/rollback-app.py backup backup/pre-mcp --port /dev/ttyACM0
python3 tools/rollback-app.py check backup/pre-mcp
```

The manifest records the flashed build version, ESP-IDF version and checksums.
Use this backup for app-only updates on devices with one factory app partition.
Check that the new build uses the same partition layout and compatible assets
before updating. Keep the backup outside a release bundle.

```sh
python3 tools/rollback-app.py restore backup/pre-mcp --port /dev/ttyACM0
```

Restore checks the original device and partition table before writing the app.
It preserves bootloader, NVS and assets. Reopen the bridge after USB work.
If USB/IP drops flash read packets, detach the board from WSL2 and run the
same script with Windows Python and the board's COM port.

## Automated checks and remaining gates

After exporting ESP-IDF 5.5.1, run `python3 tools/test-standalone-mcp.py`.
It compiles the production JSON/RPC/tool/auth helpers with the same cJSON as
the firmware, ASan/UBSan and warnings as errors. Tests cover negotiation, tool
dispatch/errors, malformed inputs, headers, and injected cJSON allocation
failures. These core tests do not emulate the ESP HTTP server or physical I/O.
The branch workflow builds Tess with the Mascot face, checks the native Mascot layout,
verifies/packages the Tess USB images, and emits SHA256SUMS plus commit ID.

P0 is not complete until the SDK comparison PoC, actual MCP-client integration,
HTTP-server lifecycle/load tests, Mascot scheduler regression tests and hardware
checks have passed. See the [transport decision](architecture/standalone-mcp-transport.md).
Future work includes longer STT recording to SD, voice claim/reply and audited MCP
Events delivery. P2 is secure provisioning/HTTPS and product integration.
