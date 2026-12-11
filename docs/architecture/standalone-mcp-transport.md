# Standalone MCP transport: provisional P0 decision

Date: 2026-12-11. Status: provisional; comparative device PoC still required.

Target: Tess with the modified Mascot face, replacing the tesseract. Plush is
outside the target and is not built by this branch workflow.

Retain the compact JSON-only transport while repairing P0. Separate portable
wire validation, RPC dispatch, schemas and HTTP header/auth helpers from the
ESP HTTP/NVS/app adapter. This creates a tested boundary for a later SDK swap.
It does not establish that the custom implementation is smaller than the SDK.

## Sources inspected

- [MCP 2025-11-25 transport](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports):
  one endpoint, optional SSE, required Accept/Origin behavior, optional sessions,
  protocol header rejection. No-SSE GET and stateless DELETE may return 405.
- [Espressif mcp-c-sdk 2.2.0](https://components.espressif.com/components/espressif/mcp-c-sdk/versions/2.2.0/readme):
  primarily MCP 2025-11-25; Xiaozhi 2026-07-28 is a discovery/tools subset,
  not generic modern MCP HTTP or Events compatibility.
- [Manifest](https://github.com/espressif/esp-iot-solution/blob/master/components/mcp-c-sdk/idf_component.yml)
  declares IDF >=5.4, cmake_utilities 0.*, and espressif/cjson 1.*.
  The Kubik build pins IDF 5.5.1 and already uses its json component.
- [Kconfig](https://github.com/espressif/esp-iot-solution/blob/master/components/mcp-c-sdk/Kconfig),
  reviewed blob `f9b33ad377cbf132726b1731017953d3789744c7`, includes SSE
  client/queue/history limits, task stacks, a recent-ID cache, optional Bearer
  auth and OAuth/JWT scaffolding. Bearer auth defaults off and its default token
  comes from build configuration, unlike Kubik's per-device NVS token.

The SDK offers a custom transport boundary, which deserves a comparison with
the tested Kubik HTTP adapter. Registry README and repository Kconfig expose
different degrees of SSE support; pin and inspect the actual release sources
before drawing a capability or memory conclusion. JWT scaffolding must never
be treated as verified authentication merely because its option is enabled.

## Compatibility boundary

P0 deliberately speaks the older initialization-based HTTP profile with three
supported 2025 versions. It offers 2025-11-25 on unknown initialize versions;
clients must accept that version or stop. Requests explicitly claiming another
HTTP protocol version are rejected. There is no 2026-07-28 metadata interface,
no Events capability and no claim that SSE alone activates an agent.

P1 must inspect and test the actual target agent's Events wire contract before
implementing subscriptions/callbacks. This decision introduces no required
Gateway, npm adapter or polling LLM on the host.

## Required follow-up comparison

Build both implementations on the same IDF/character/config, with SDK auth
before dispatch, matching body/depth/Origin/time limits, runtime NVS credentials
and no unused capabilities. Check duplicate cJSON/component symbols, ownership
and error paths. Measure binary size, before/after/min/largest heap, stack,
request latency and repeated connect/stop/restart. Validate a real MCP client.
Use the SDK if it meets those constraints. Keep measured results and source
commit/release IDs here; none have been fabricated in this provisional decision.
