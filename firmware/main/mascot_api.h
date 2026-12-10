#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"
void mascot_api_init(void);
void mascot_api_command(cJSON *j,const char *type,uint32_t session,char *reply,size_t cap);
void mascot_api_tick(void);
