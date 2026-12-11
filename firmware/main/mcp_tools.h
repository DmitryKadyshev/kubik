#pragma once
#include <stdbool.h>
#include "cJSON.h"

cJSON *mcp_tools_list(void);
bool mcp_tool_arguments_valid(const char *name, const cJSON *args);
