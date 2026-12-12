#include "device_api.h"
#include "frame_diagnostics.h"
#include "app_lab.h"
#include "app_status.h"
#include "app_journal.h"
#include "app_game_probe.h"
#include "app_internal.h"
#include "standalone_mcp.h"
#include "mascot_api.h"
#include "setup_request.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "agent_protocol.h"
#include "audio.h"
#include "board.h"
#include "cJSON.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "heap_probe.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_private/esp_clk.h"
#include "esp_pm.h"
#include "setup.h"
#include "version.h"
#include "wifi.h"
#include "tess.h"
#include "ui_text.h"
static int protocol_integer(cJSON *object, const char *key, int min, int max) {
    cJSON *number = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(number) || number->valuedouble < min || number->valuedouble > max ||
        number->valuedouble != (double)number->valueint) return -1;
    return number->valueint;
}
static int protocol_volume(cJSON *object, const char *key) {
    return protocol_integer(object, key, 0, 100);
}
static bool config_save_network(cJSON *request, bool *changed, char *reply, size_t cap) {
    const cJSON *ssid = cJSON_GetObjectItemCaseSensitive(request, "ssid");
    const cJSON *pass = cJSON_GetObjectItemCaseSensitive(request, "pass");
    *changed = ssid || pass;
    if (!*changed) return true;
    const char *name = ssid ? cJSON_GetStringValue(ssid) : g_settings.wifi_ssid;
    const char *password = pass ? cJSON_GetStringValue(pass) : (ssid ? "" : g_settings.wifi_pass);
    if (!password || setup_validate_credentials(name, password)) {
        snprintf(reply, cap, "{\"ok\":false,\"error\":\"invalid Wi-Fi settings\"}");
        return false;
    }
    if (settings_save_connection(name, password, NULL) == ESP_OK) return true;
    snprintf(reply, cap, "{\"ok\":false,\"error\":\"could not save Wi-Fi settings\"}");
    return false;
}
static void config_set_values(cJSON *j, char *reply, size_t cap) {
    cJSON *personality = cJSON_GetObjectItem(j,"personality");
    if (personality && (!cJSON_IsNumber(personality) || personality->valueint<0 || personality->valueint>=ML_COUNT || personality->valuedouble!=personality->valueint)) {
        snprintf(reply,cap,"{\"ok\":false,\"error\":\"personality must be integer 0..5\"}"); return;
    }
    cJSON *lang = cJSON_GetObjectItem(j, "language");
    if (lang && (!cJSON_IsString(lang) || (strcmp(lang->valuestring,"en") && strcmp(lang->valuestring,"ru")))) {
        snprintf(reply,cap,"{\"ok\":false,\"error\":\"language must be en or ru\"}");
        return;
    }
    if (cJSON_GetObjectItemCaseSensitive(j, "url") || cJSON_GetObjectItemCaseSensitive(j, "agent") ||
        cJSON_GetObjectItemCaseSensitive(j, "usb_preferred") || cJSON_GetObjectItemCaseSensitive(j, "toy_mode") ||
        cJSON_GetObjectItemCaseSensitive(j, "mascot_skin")) {
        snprintf(reply, cap, "{\"ok\":false,\"error\":\"setting unavailable in Standalone MCP\"}");
        return;
    }
    bool connection_change;
    if (!config_save_network(j, &connection_change, reply, cap)) return;
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(j, "name"));
    if (name) snprintf(g_settings.name, sizeof g_settings.name, "%s", name);
    cJSON *volume = cJSON_GetObjectItem(j, "volume");
    if (cJSON_IsNumber(volume)) {
        g_settings.volume = volume->valueint < 0 ? 0 : volume->valueint > 100 ? 100 : volume->valueint;
        audio_set_volume(g_settings.volume);
        device_state_volume_report(true);
    }
    int ui_volume = protocol_volume(j, "ui_volume");
    if (ui_volume >= 0) {
        g_settings.ui_volume = ui_volume;
        audio_set_ui_volume(ui_volume);
    }
    cJSON *brightness = cJSON_GetObjectItem(j, "brightness");
    if (cJSON_IsNumber(brightness) && brightness->valueint >= 10 && brightness->valueint <= 255) {
        g_settings.brightness = brightness->valueint;
        if (!power_is_asleep(s_power)) disp_brightness_fade(power_brightness(s_power, brightness->valueint), 300);
    }
    if (personality) {
        g_settings.personality=personality->valueint;
        face_lock(); ml_select(&g_face.life,g_settings.personality); if(g_face.mode==MODE_IDLE) face_set_emotion(&g_face,EMO_NEUTRAL,-1); face_unlock();
        menu_sync(); disp_wake();
    }
    if (lang) {
        g_settings.ui_lang = !strcmp(lang->valuestring,"ru") ? UI_LANG_RU : UI_LANG_EN;
        ui_set_language((ui_language_t)g_settings.ui_lang);
        menu_sync();
    }
    settings_save();
    snprintf(reply, cap, "{\"ok\":true,\"rebooting\":%s}", connection_change ? "true" : "false");
    if (connection_change) app_post(EV_BOOT_LONG, 1, 0);
}
void app_set_preferences(cJSON *j, char *reply, size_t cap) {
    app_wake_configuration_busy(true);
    config_set_values(j, reply, cap);
    app_wake_configuration_busy(false);
}
// Hooks that last for a `ms` given (or their default): the view turns about a changing axis (as in `sim rotate`),
// a finger rubs the character (as in `sim rub vigorous`), or the Wi-Fi session stops (routing test; nothing is saved).
static bool sim_timed_hook(cJSON *j, const char *event) {
    cJSON *ms = cJSON_GetObjectItem(j, "ms");
    int64_t given = cJSON_IsNumber(ms) && ms->valueint > 0 ? ms->valueint : 0;
    if (!strcmp(event, "spin")) s_debug_spin_until = now_ms() + (given ? given : 8000);
    else if (!strcmp(event, "rub")) s_debug_rub_until = now_ms() + (given ? given : 9000);
    else if (!strcmp(event, "wifi")) link_pause_wifi(given ? (uint32_t)given : 30000);
    else if (!strcmp(event, "power-network") && link_usb_host_present())
        s_debug_network_until = now_ms() + (given > 120000 ? 120000 : given ? given : 120000);
    else return false;
    return true;
}
static void sim_mood_hook(cJSON *j) {  // Native Tess mood diagnostics.
    if (KUBIK_CHARACTER != CHARACTER_TESS) return;
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(j, "mood"));
    cJSON *level = cJSON_GetObjectItem(j, "level");
    for (int mood = 0; name && mood < MOOD_COUNT; mood++) {
        if (strcmp(name, mood_name((mood_t)mood))) continue;
        face_lock();
        face_force_mood(&g_face, (mood_t)mood, cJSON_IsNumber(level) ? (float)level->valuedouble : 1.f);
        face_unlock();
    }
}

// Test hooks beyond plain input events: force a face mode, open the setup screen, show a pairing code, flush the
// display statistics (tools/test-device.mjs).
static bool sim_screen_hook(cJSON *j, const char *event) {
    if (!strcmp(event, "mode")) {
        cJSON *mode = cJSON_GetObjectItem(j, "mode"), *ms = cJSON_GetObjectItem(j, "ms");
        s_debug_mode = cJSON_IsNumber(mode) ? mode->valueint : MODE_IDLE;
        s_debug_until = now_ms() + (cJSON_IsNumber(ms) ? ms->valueint : 15000);
        atomic_store(&g_mode_report, true);
    } else if (!strcmp(event, "setup")) {
        app_post(EV_SETUP_START, SETUP_BY_USER, 0);
    } else if (!strcmp(event, "mood")) {
        sim_mood_hook(j);

    } else {
        return false;
    }
    return true;
}
static bool sim_drag_hook(cJSON *j, const char *event) {
    if (strcmp(event, "drag")) return false;
    cJSON *x = cJSON_GetObjectItem(j, "x"), *y = cJSON_GetObjectItem(j, "y");
    if (!cJSON_IsNumber(x) || !cJSON_IsNumber(y) || x->valueint < 0 || x->valueint > 479 ||
        y->valueint < 0 || y->valueint > 479) return false;
    bool first = cJSON_IsTrue(cJSON_GetObjectItem(j, "first"));
    bool last = cJSON_IsTrue(cJSON_GetObjectItem(j, "last"));
    app_post(EV_DRAG, x->valueint | (first ? 1 << 16 : 0) | (last ? 1 << 17 : 0), y->valueint);
    return true;
}
static bool sim_hook(cJSON *j, const char *event) {
    return sim_drag_hook(j, event) || sim_screen_hook(j, event) || sim_timed_hook(j, event);
}
static void config_sim(cJSON *j, char *reply, size_t cap) {
    const char *event = cJSON_GetStringValue(cJSON_GetObjectItem(j, "ev"));
    if (event && !strcmp(event, "stats")) {
        frame_diagnostics_reply(reply, cap); return;
    }
    if (app_game_probe(j, reply, cap)) return;
    static const struct {
        const char *name;
        app_ev_type_t ev;
    } events[] = {{"ptt_down", EV_PTT_DOWN}, {"ptt_up", EV_PTT_UP}, {"tap", EV_TAP},
                  {"hold", EV_MENU_HOLD}, {"pet", EV_PET}, {"shake", EV_SHAKE}, {"pickup", EV_PICKUP},
                  {"boot", EV_BOOT_SHORT}, {"pwr", EV_PWR_SHORT}, {"menu", EV_BOOT_LONG},
                  {"pwr_long", EV_PWR_LONG}};
    cJSON *x = cJSON_GetObjectItem(j, "x"), *y = cJSON_GetObjectItem(j, "y");
    bool found = event && sim_hook(j, event);
    for (size_t i = 0; event && i < sizeof(events) / sizeof(events[0]); i++) {
        if (!strcmp(event, events[i].name)) {
            app_post(events[i].ev, cJSON_IsNumber(x) ? x->valueint : 240, cJSON_IsNumber(y) ? y->valueint : 240);
            found = true;
        }
    }
    snprintf(reply, cap, "{\"ok\":%s}", found ? "true" : "false");
}
void app_card(cJSON *j, char *reply, size_t cap) {
    bool notify = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"notify"));
    const char *text = cJSON_GetStringValue(cJSON_GetObjectItem(j, "text"));
    portENTER_CRITICAL(&s_text_mux);
    s_text_receipt = s_text_session = 0;
    s_text_notify = notify;
    snprintf(s_text_rx, sizeof s_text_rx, "%s", text ? text : "");
    uint32_t revision = ++s_text_revision;
    portEXIT_CRITICAL(&s_text_mux);
    app_post(EV_SRV_TEXT, (int32_t)revision, 0);
    snprintf(reply, cap, "{\"ok\":true}");
}
static void config_lcd(char *reply, size_t cap) {
    disp_reinit();
    snprintf(reply, cap, "{\"ok\":true}");
}
static void config_reboot(char *reply, size_t cap) {
    snprintf(reply, cap, "{\"ok\":true}");
    app_post(EV_BOOT_LONG, 1, 0);
}
static void config_reset(char *reply, size_t cap) {
    esp_err_t err = factory_reset();
    if (err == ESP_OK) snprintf(reply, cap, "{\"ok\":true}");
    else snprintf(reply, cap, "{\"ok\":false,\"error\":\"%s\"}", esp_err_to_name(err));
}
static void config_info(char *reply, size_t cap) {
    power_status_t power;
    pmic_read(&power);
    audio_mic_status_t mic;
    audio_mic_status(&mic);
    status_json_t object;
    status_json_t *info = &object;
    status_json_begin(info, reply, cap);
    status_json_bool(info, "ok", true);
    status_json_string(info, "device", g_device_id);
    status_json_string(info, "fw", KUBIK_FW_VERSION);
    status_json_integer(info, "uptime_ms", esp_timer_get_time() / 1000);
    status_json_string(info, "ssid", g_settings.wifi_ssid);
    if (setup_active()) {
        setup_labels_t labels;
        setup_labels(&labels);
        status_json_string(info, "setup_ap", labels.ap_ssid);
        status_json_string(info, "setup_pass", labels.ap_pass);
    }
    status_json_integer(info, "volume", g_settings.volume);
    status_json_integer(info, "ui_volume", g_settings.ui_volume);
    status_json_bool(info, "sound_menu", g_face.menu.sound);
    status_json_integer(info, "brightness", g_settings.brightness);
    status_json_string(info, "character", character_name(KUBIK_CHARACTER));
    status_json_string(info, "via", "usb");
    status_json_bool(info, "mcp_only", true);
    status_json_bool(info, "offline_play", s_offline_play);
    status_json_bool(info, "menu", s_menu);
    status_json_bool(info, "screen_lab", app_lab_active());
    status_json_string(info, "lab_screen", app_lab_screen());
    status_json_bool(info, "audio_dozing", mic.dozing);
    status_json_bool(info, "wake_listening", app_wake_listening());
    status_json_bool(info, "auto_recording", app_wake_recording());
    status_json_integer(info, "wake_inference_max_us", app_wake_max_us());
    status_json_integer(info, "wake_probability", app_wake_probability());
    status_json_integer(info, "wake_peak_probability", app_wake_peak_probability());
    status_json_integer(info, "wake_inference_average_us", app_wake_average_us());
    status_json_bool(info, "mic_open", mic.open);
    status_json_bool(info, "mic_enabled", mic.enabled);
    status_json_bool(info, "mic_rx_enabled", mic.rx_enabled);
    status_json_integer(info, "mic_reads", mic.reads);
    status_json_integer(info, "mic_idle_reads", mic.idle_reads);
    app_status_info(info);
    status_json_bool(info, "screen_dark", power_is_dark(s_power));
    status_json_bool(info, "screen_dimmed", s_power == PWR_DIMMED);
    status_json_integer(info, "cpu_mhz", esp_clk_cpu_freq() / 1000000);
    esp_pm_config_t clocks; ESP_ERROR_CHECK(esp_pm_get_configuration(&clocks));
    status_json_integer(info, "cpu_min_mhz", clocks.min_freq_mhz);
    status_json_bool(info, "screen_sleeping", power_is_asleep(s_power));
    status_json_integer(info, "idle_ms", now_ms() - s_last_activity);
    status_json_bool(info, "sfx_playing", audio_sfx_playing());
    status_json_integer(info, "battery_mv", power.battery_mv);
    status_json_integer(info, "battery_pct", power.battery_pct);
    status_json_bool(info, "charging", power.charging);
    status_json_bool(info, "usb_power", power.usb_power);
    status_json_bool(info, "power_known", power.power_known);
    status_json_string(info, "language", g_settings.ui_lang ? "ru" : "en");
    status_json_integer(info, "personality",g_settings.personality);
    status_json_bool(info, "standalone_mcp", standalone_mcp_enabled());
    status_json_bool(info, "mascot_skin", KUBIK_CHARACTER == CHARACTER_TESS && g_settings.mascot_skin);
    status_json_bool(info, "wifi_connected", wifi_sta_connected());
    status_json_integer(info, "wifi_reason", wifi_last_reason());
    status_json_integer(info, "wifi_attempts", wifi_attempts());
    status_json_bool(info, "wifi_setup", s_setup);
    status_json_bool(info, "wifi_radio_started", wifi_radio_started());
    status_json_integer(info, "network_phase", app_network_phase());
    status_json_integer(info, "network_transitions", app_network_transitions());
    status_json_bool(info, "network_diagnostic", now_ms() < s_debug_network_until);
    status_json_bool(info, "cpu_light_sleep", power_light_sleep_enabled());
    status_json_integer(info, "heap", esp_get_free_heap_size());
    status_json_integer(info, "heap_min", esp_get_minimum_free_heap_size());
    status_json_integer(info, "heap_failures", hp_allocation_failures());
    if (!status_json_end(info))
        snprintf(reply, cap, "{\"ok\":false,\"error\":\"status unavailable\"}");
}
static void dispatch_config(cJSON *j, const char *command, char *reply, size_t cap) {
    if (!strcmp(command,"standalone_mcp")) standalone_mcp_config(j,reply,cap);
    else if (!strncmp(command,"mascot.",7)) mascot_api_command(j,command,0,reply,cap);
    else if (!strcmp(command, "set")) app_set_preferences(j, reply, cap);
    else if (!strcmp(command, "sim")) config_sim(j, reply, cap);
    else if (!strcmp(command, "speech")) app_speech_diagnostics(reply, cap);
    else if (!strcmp(command, "card")) app_card(j, reply, cap);
    else if (!strcmp(command, "lcd")) config_lcd(reply, cap);
    else if (!strcmp(command, "reboot")) config_reboot(reply, cap);
    else if (!strcmp(command, "reset")) config_reset(reply, cap);
    else if (!strcmp(command, "info")) config_info(reply, cap);
    else snprintf(reply, cap, "{\"ok\":false,\"error\":\"unknown command\"}");
}
void app_usb_config(const char *json, size_t len, char *reply, size_t cap) {
    cJSON *j = cJSON_ParseWithLength(json, len);
    const char *command = j ? cJSON_GetStringValue(cJSON_GetObjectItem(j, "cmd")) : NULL;
    if (!command) snprintf(reply, cap, "{\"ok\":false,\"error\":\"bad command\"}");
    else dispatch_config(j, command, reply, cap);
    cJSON_Delete(j);
}
