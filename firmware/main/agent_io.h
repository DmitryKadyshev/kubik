#pragma once
#include "cJSON.h"
#include "mascot_overlay.h"
#include <stdbool.h>
#include <stddef.h>

bool agent_full(void);
void agent_input(const char *text, const char *language);
bool agent_message(unsigned sequence, char *out, size_t cap);
bool agent_command(const char *name, cJSON *args, char *out, size_t cap);
void agent_overlay(mascot_overlay_t *o, bool playing);
void agent_speech_done(void);
