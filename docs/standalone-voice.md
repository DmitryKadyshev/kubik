# Tess voice and live events

Enable Standalone MCP over USB and sign in at `http://KUBIK_IP:8080/`.
Use the numeric station IP on a trusted LAN. Owner tokens and settings,
including new keys, travel in cleartext on this local HTTP connection.
Tess saves the provider settings in NVS. A device owner with physical flash
access can recover them. Do not forward the port to the internet.

## Voice settings

Choose providers independently under **Voice**. OpenAI selects
`https://api.openai.com/v1`. For an OpenAI-compatible provider, enter the
base including any path prefix (such as `http://SERVER:8000/v1`).
Use a server reachable from Tess itself. Localhost refers to the device.
HTTPS uses the firmware CA bundle. Redirects are disabled.

Enter model names, optional two-letter recognition language, voice and playback
speed (0.25–4). Select **Save voice settings**. Empty key fields preserve saved
keys. To change the destination, supply a new key or check **Remove saved key**.
For keyless servers leave the field blank. Disable and remove the corresponding
key to stop using a provider. The API returns only a saved-key indicator.

- **Test STT** subscribes to voice events and wakes the screen. Hold KEY to
  capture and release to submit. A short press latches capture until another
  press or a tap. Speech followed by about 0.8 seconds of quiet ends capture.
  The memory limit is 8 seconds. The recording is buffered in RAM. The last
  successful transcript appears on the screen and is readable by authorized
  clients until replacement or reboot. Sleep or menu entry cancels recording.
- **Test TTS** sends the test phrase to the saved provider. Wake the screen,
  exit menus and set Speech to at least 20 first. Audio is AI-generated.
  Provider calls may incur charges. The device does not synthesize or
  recognize speech offline. No LLM conversation or automatic reply is implied.
- **Check status** shows the last voice operation. A network error, authentication
  error, rate limit, invalid transcript and playback error are reported separately.

## API

All requests below require the same Bearer token as MCP. Use JSON for POST.
The configuration route is restricted to REST. GET `/api/v1/voice` returns the
current settings. POST to the same URL with the complete configuration.
Omit `key` to retain it, send an empty string to remove it. Exclude read-only
`has_key`. A blank base disables that direction. Speed is in percent.

```json
{
  "stt":{"base":"http://SERVER:8000/v1","model":"whisper-1"},
  "tts":{"base":"http://SERVER:8000/v1","model":"tts-1"},
  "language":"ru","voice":"alloy","speed":100
}
```

POST `/api/v1/say` or call `kubik_say` with `{"text":"Hello"}` (up to 480 UTF-8
bytes). Acceptance queues the request. GET `/api/v1/voice/status` or call
`kubik_voice_status` for state, revision and last transcript. Only one voice
operation runs at once. Accepted TTS publishes `queued` before `speaking`.
`state` is the latest reported phase or outcome, not the admission lock.
`busy` and `engine_state` expose the actual local voice state
(`idle`, `config`, `prepared`, `record`, `stt`, `tts`, `finished`).
After an error, wait for `busy: false` before another request. A false value
does not guarantee admission if menus, power, volume or external audio prevent it.
The microphone cannot be opened through a LAN request.

Tess sends a multipart POST to `/audio/transcriptions` with a mono 8 kHz
PCM16 WAV file, model and optional language. Return JSON with a nonempty
`text` (up to 320 UTF-8 bytes, response up to 2048 bytes). For synthesis
it posts model, input, voice, speed and response_format=pcm to `/audio/speech`.
Return raw signed 16-bit little-endian mono PCM at 24 kHz with Content-Type
audio/pcm, audio/raw or application/octet-stream. Use content length or
chunked transfer. See the [STT](https://developers.openai.com/api/docs/guides/speech-to-text)
and [TTS](https://developers.openai.com/api/docs/guides/text-to-speech) contracts.

## Push

Select **Subscribe** or use a streaming HTTP client. For example, with
TOKEN already set in your shell:

```sh
curl -N -H "Authorization: Bearer $TOKEN" http://KUBIK_IP:8080/api/v1/events/stream
```

One SSE subscription is supported. A second receives HTTP 503. Disconnect
the browser subscriber before opening another client. The stream sends
`ready`, then `input` (type and sequence) and `voice` (type is the new state).
After KEY recognition, `voice_input` carries `id`, `text` and `language`.
Voice status shows the latest transcript. Agents should drain the separate
four-message [queue](tess-agent.md) on connect and after each voice input.
`kubik_speak` wakes an automatically sleeping screen. Manual PWR blocks speech.
A comment keeps idle connections alive.
The newest 16 pending events fit in the queue. Older events may be lost under
backpressure. Reconnect after network loss and use GET /api/v1/events for the
last eight inputs. This is a separate REST stream. MCP /mcp stays stateless.

## Optional preload

In Auto and SD preferred modes a writable [microSD](standalone-storage.md)
receives the complete TTS response before the speaker starts. RAM mode and
devices without usable cards retain adaptive streaming. This applies to
`kubik_speak`, `kubik_say` and Test TTS. KEY still records in RAM.

## Playback diagnostics

After a provider request, read `diag` from `kubik_voice_status` or
`GET /api/v1/voice/status` before the next voice operation. The existing
state and transcript remain available. No provider response body or key
is included in diagnostics.

- `stage` identifies the last step. Check `send`, `headers` and `read`
  with `errno` and `tls`. Check `http` for the HTTP status (0 before headers).
  A zero error code means no code was recorded.
- `format`, `empty_pcm` and `odd_pcm` indicate invalid audio. `pcm_alloc`,
  `ring_alloc`, `ring_write` and `drain` describe local playback stages.
  Successful requests report `done`.
- `first_ms` measures time to the first PCM block. `window_ms` is the maximum
  buffered audio duration. `played_ms` counts decoded audio. `gaps` and
  `gap_ms` count interruptions followed by more audio and their total duration.
  `total_ms` covers the request through playback. Audio counters are zero for STT.

TTS uses a 30-second network operation timeout. STT retains 10 seconds.
The worker checks a 60-second deadline between blocking network operations.
SD verification and local playback have independent 15- and 60-second budgets.
HTTPS TTS reserves a contiguous 17 KiB TLS receive workspace after the
handshake and releases it after cleanup. TLS code 32512 indicates an
allocation failure. The TTS window grows in RAM up to 1600 ms, subject to a 24 KiB reserve for
extra allocations. Fast streams start after 800 ms of audio. Slow streams
and underruns require a full window. EOF releases shorter buffered tails.

## TODO

- [ ] Stress-test long TTS replies and slow cards under simultaneous UI load.
- [ ] Evaluate microSD storage for extending STT recording from 8 to 60 seconds
  or more, including behavior when the card is missing or full.
