#pragma once
#include <stdbool.h>

#define MCP_TOKEN_LEN 64
bool mcp_token_valid(const char *token);
bool mcp_bearer_matches(const char *authorization, const char *token);
bool mcp_media_contains(const char *header, const char *media);
