#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"
void standalone_mcp_load(void);
bool standalone_mcp_enabled(void);
bool standalone_mcp_listening(void);
void standalone_mcp_tick(void);
void standalone_mcp_config(cJSON *j,char *reply,size_t cap);
