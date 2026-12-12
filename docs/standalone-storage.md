# Optional microSD on standalone Tess

Use a FAT32 microSD with 512-byte logical sectors. Insert it before power-on.
Tess never formats a card. If mounting or the write/read check fails, the
device keeps working with adaptive RAM streaming. The card is optional for
MCP, the dashboard and all voice commands. KEY recording remains in RAM
with the existing eight-second limit.

## Settings and removal

Open `http://KUBIK_IP:8080/` on a trusted LAN, connect with the owner token,
then open **Storage**. Choose a mode and press **Save mode**.

| Mode | TTS policy |
|---|---|
| Auto (default) | Preload on a ready card, otherwise stream in RAM |
| RAM | Stream even with a mounted card |
| SD preferred | Prefer preload, report the reason when RAM is used |

Auto and SD preferred currently select the same path. The choice is saved
in NVS. A user-requested unmount lasts until Rescan or restart.

**Test card** writes, closes, reads back and deletes a small probe.
**Clear temporary files** removes only Tess temporary files. Press
**Unmount** and wait for **Unmounted** before removing the card. Do not pull
a card during I/O. Use **Rescan** after insertion or recovery from a fault.
Without a dedicated card detect line, the displayed snapshot can remain
unchanged until an operation touches the card. An electrical failure and an
absent card may produce the same mount error.

## Data handling

Tess uses only `/KUBIK/TMP` on the card. `OWNER.ID` identifies the workspace.
The reserved names are `TEST.PRM` and `TTS.PCM`. An unmarked directory with
either filename is left alone. Avoid putting user data at these paths.
Temporary audio is unencrypted. Removal is ordinary filesystem deletion.
After interrupted power or removal a temporary file can remain until the
next successful mount and cleanup. No API credentials are stored on the card.

A new request checks free space for 60 seconds of PCM plus 512 KiB.
Tess downloads mono 24 kHz signed 16-bit PCM in blocks of up to 4096 bytes,
checks HTTP completion and sample alignment, closes the HTTPS connection,
then reopens the file and verifies size and CRC32 before decoding audio.
The existing speaker path drives volume and mouth animation. Network delay
can increase the wait before speech. Slow local media can still cause gaps.

On storage failure during a response, Tess stops, attempts cleanup and uses
RAM for subsequent requests until rescan or reboot. It never automatically
submits the paid request a second time. A network timeout can discard the
current download without disabling a healthy card.

## API

All routes require the same Bearer token as [standalone MCP](standalone-mcp.md).
The only new MCP tool is `kubik_storage_status`, with no arguments.
Its result matches `GET /api/v1/storage`. The control routes are REST only.

| Route under `/api/v1/storage` | JSON body | Effect |
|---|---|---|
| GET | none | Cached status without touching the card |
| POST /settings | `{"mode":"auto"}`, `{"mode":"ram"}` or `{"mode":"sd"}` | Persist mode |
| POST /test | `{}` | Check write and read |
| POST /cleanup | `{}` | Remove temporary files |
| POST /unmount | `{}` | Release the card |
| POST /rescan | `{}` | Retry mount and verification |

Maintenance returns HTTP 202. Read status until `busy` clears, then check
`state` and `last_error`. An active lease rejects conflicting actions with
409. Invalid arguments return 400. There is no file browser or format API.

`mode` is the preference, `active` and `tts_mode` describe the selected path.
`mounted`, `writable`, `filesystem`, `capacity_bytes` and `free_bytes` describe
the last volume check. `fallback` explains RAM selection. The final
`kubik_voice_status.diag` reports the actual `storage` and `playback_mode`,
`file_bytes`, `download_ms`, `playback_start_ms` and any fallback.
Times are measured from request start. Playback start means the first frame
decoded for the speaker. RAM download time includes streaming backpressure.
See [voice diagnostics](standalone-voice.md) for gap and error counters.

## Hardware and limits

On the [Waveshare ESP32-C6-Touch-AMOLED-2.16 schematic](https://files.waveshare.com/wiki/ESP32-C6-Touch-AMOLED-2.16/ESP32-C6-Touch-AMOLED-2.16-Schematic.pdf)
the SD slot shares SPI2 with the display. CLK, MOSI, MISO and SD CS use
GPIO 0, 1, 2 and 6 respectively. LCD CS remains GPIO 15. The card enters SPI
mode before panel traffic. SDSPI runs at up to 10 MHz and the QSPI panel at
40 MHz. The display releases its DMA bus lease between frames when storage
requests it. This build uses one FatFs drive, numbered 0.

## Device checks

Tess mounted the installed FAT32 volume with 31,335,120,896 usable bytes.
Test, cleanup, unmount and rescan completed. The selected RAM mode survived
restart. An unmount request during SD preload returned 409. With the card
unmounted, speech completed via RAM. Auto was restored. Physical removal
during operation and cold boot with an empty slot were not tested.

These are individual RouterAI calls with the same two prompts in each mode.
The network delivery rate and generated length varied between calls.

| Metric (ms unless noted) | Short RAM | Short SD | Long RAM | Long SD |
|---|---:|---:|---:|---:|
| First audio decoded | 3652 | 8177 | 3727 | — |
| Download complete | 4149 | 7772 | 26336 | — |
| Audio decoded | 1280 | 1280 | 3840 | 0 |
| Gaps / duration | 0 / 0 | 0 / 0 | 1 / 19700 | — |
| TLS error | 0 | 0 | 0 | 76 |
| Total | 5037 | 9566 | 27360 | 53221 |
| Heap low-water mark since boot (bytes) | 14104 | 16244 | 13876 | 16244 |

The long SD request stopped at a network read error after 98,304 bytes.
A separate long download exceeded its deadline. Neither partial file played.
These samples do not establish comparative network performance.

A temporary diagnostic build supplied 240,000 bytes of silent PCM locally
with a 1.6-second delivery pause during SD preload. The physical card path
completed download at 2840 ms and began decoding at 3871 ms. All 5000 ms
played with zero recorded gaps. This checks the storage path independently
of RouterAI and does not measure subjective speaker or display quality.
The release build excludes the fixture.

Long stress runs, larger STT recordings and persistent audio caching are deferred.
