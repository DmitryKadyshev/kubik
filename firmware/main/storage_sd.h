#pragma once
#include "cJSON.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// After SPI2 and LCD CS are initialized, before the first LCD transaction.
void sd_card_boot(void);
bool storage_bus_requested(void);
void sd_card_info(char *out, size_t cap);
int storage_command(const char *action, const cJSON *args);

// Only the voice worker owns a successful lease until storage_finish.
#define STORAGE_AUDIO_MAX (48000u * 60)
const char *storage_begin(void); // NULL on success, otherwise a static RAM reason
bool storage_write(const void *data, size_t bytes);
bool storage_verify(void *scratch, size_t cap, bool (*cancelled)(void));
int storage_read(void *data, size_t bytes);
bool storage_finish(void);
