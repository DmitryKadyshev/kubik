#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "render.h"
#include "esp_err.h"

void kubik_ota_boot_init(void);
void kubik_ota_boot_main_ready(void);
void kubik_ota_display_alive(bool presented);
bool kubik_ota_active(void);
bool kubik_ota_tick(void);  // app task: true while maintenance owns the UI
void kubik_ota_arm(void);   // only called by a physical menu tap
void kubik_ota_cancel(void);
bool kubik_ota_draw(scene_t *scene);  // display task
esp_err_t kubik_ota_provision_key(const char *der_hex); // USB config only
void kubik_ota_info(char *reply, size_t capacity);
