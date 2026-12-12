#pragma once
#include <stdbool.h>
#include <string.h>
typedef enum { STORAGE_MODE_AUTO, STORAGE_MODE_RAM, STORAGE_MODE_SD } storage_mode_t;

static inline const char *storage_reason(storage_mode_t mode, bool ready, const char *error) {
    if (mode == STORAGE_MODE_RAM) return "ram_selected";
    if (ready) return NULL;
    return error ? error : "unmounted";
}
