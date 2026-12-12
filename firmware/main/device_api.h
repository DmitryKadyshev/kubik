#pragma once
#include "app_mailbox.h"
#include "cJSON.h"
void device_input(const app_ev_t *event);
void device_screen_tick(void);
bool device_origin(const char *origin);
void device_status_fields(char *out, size_t cap);
bool device_command(const char *name, cJSON *args, char *out, size_t cap);
void app_set_preferences(cJSON *request, char *reply, size_t cap);
void app_card(cJSON *request, char *reply, size_t cap);
void device_speech_tick(void);
bool device_speech(cJSON *args, char *out, size_t cap);
