#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"
#include "mcp_json.h"

#define MCP_RESULT_CAP 1152
#define MCP_PROTOCOL_VERSION "2025-11-25"

typedef bool (*mcp_tool_fn)(const char *name, cJSON *args, char *out, size_t cap, void *ctx);
typedef struct { int status; char *body; } mcp_reply_t;

bool mcp_version_supported(const char *version);
// body is cJSON-owned; caller frees with cJSON_free. NULL body on 202/500.
mcp_reply_t mcp_rpc_process(const char *body, size_t size, mcp_tool_fn call, void *ctx);
