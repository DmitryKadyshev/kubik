#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

#define MCP_MAX_BODY 2048
#define MCP_JSON_DEPTH 8

// Validate the wire representation before cJSON loses string lengths/types.
bool mcp_json_valid(const char *text, size_t size);
bool mcp_json_unique(const cJSON *value);
