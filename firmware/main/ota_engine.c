// Owner-authorized, physically armed application-only A/B update.
#include "ota_engine.h"
#include "ota_format.h"
#include "app_internal.h"
#include "app_nvs.h"
#include "audio.h"
#include "audio_sfx.h"
#include "board.h"
#include "character.h"
#include "wifi.h"
#include "ui_text.h"
#include "font.h"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "sdkconfig.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OTA_PORT 18792
#define KEY_MAX 160
#define CHUNK 2048
#define ARM_US (120LL * 1000000)
#define TRANSFER_US (240LL * 1000000)
static const char *TAG = "kubik_ota";
typedef enum { O_IDLE, O_ARMING, O_WAIT, O_VERIFY, O_WRITE, O_DONE, O_FAIL, O_CANCEL } ota_state_t;
typedef enum { B_UNSUPPORTED, B_PENDING, B_VALID, B_ERROR } boot_state_t;
typedef enum { E_NONE, E_KEY, E_WIFI, E_POWER, E_BUSY, E_LAYOUT, E_PACKET, E_SIGNATURE, E_ASSETS, E_TRANSFER, E_FLASH, E_SERVER, E_TIMEOUT } ota_error_t;
static atomic_int s_state, s_error, s_progress, s_boot;
static atomic_bool s_key_ready, s_main_ready, s_frame_seen;
static atomic_uint s_display_ms;
static httpd_handle_t s_http;
static esp_timer_handle_t s_boot_timer;
static int64_t s_boot_at, s_arm_until, s_terminal_at;
static bool s_maintenance;
static uint8_t s_public_key[KEY_MAX];
static size_t s_public_len;
static char s_token[OTA_TOKEN_CHARS + 1], s_ip[16];

static const esp_partition_t *asset_partition(void) {
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "assets");
}
static bool layout_ok(void) {
#if defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
    if (KUBIK_CHARACTER != CHARACTER_TESS) return false;
    const esp_partition_t *a = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, "ota_0");
    const esp_partition_t *b = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, "ota_1");
    const esp_partition_t *d = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, "otadata");
    const esp_partition_t *p = asset_partition();
    return a && b && d && p && a->address == 0x20000 && b->address == 0x420000 &&
           a->size == OTA_APP_MAX && b->size == OTA_APP_MAX &&
           d->address == 0x10000 && d->size == 0x2000 &&
           p->address == 0x820000 && p->size == OTA_ASSET_MAX;
#else
    return false;
#endif
}
static bool power_ok(void) {
    power_status_t p;
    pmic_read(&p);
    return p.power_known && (p.usb_power || (p.battery_present && p.battery_pct >= 30));
}
static bool public_key_valid(const uint8_t *der, size_t size) {
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    bool ok = mbedtls_pk_parse_public_key(&pk, der, size) == 0 &&
              mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECDSA) && mbedtls_pk_get_bitlen(&pk) == 256;
    mbedtls_pk_free(&pk);
    return ok;
}
static bool load_key(uint8_t *der, size_t *size) {
    if (app_nvs_lock() != ESP_OK) return false;
    nvs_handle_t n;
    esp_err_t err = app_nvs_ready_locked() ? nvs_open("kubik", NVS_READONLY, &n) : ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) {
        err = nvs_get_blob(n, "ota_pub", der, size);
        nvs_close(n);
    }
    app_nvs_unlock();
    return err == ESP_OK && public_key_valid(der, *size);
}
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
esp_err_t kubik_ota_provision_key(const char *hex) {
    if (atomic_load(&s_boot) != B_VALID || kubik_ota_active() || !hex) return ESP_ERR_INVALID_STATE;
    size_t chars = strlen(hex);
    if (chars < 64 || chars > KEY_MAX * 2 || chars % 2) return ESP_ERR_INVALID_ARG;
    uint8_t der[KEY_MAX];
    size_t n = chars / 2;
    for (size_t i = 0; i < n; ++i) {
        int a = hexval(hex[i * 2]), b = hexval(hex[i * 2 + 1]);
        if (a < 0 || b < 0) return ESP_ERR_INVALID_ARG;
        der[i] = (uint8_t)((a << 4) | b);
    }
    if (!public_key_valid(der, n)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = app_nvs_lock();
    if (err != ESP_OK) return err;
    nvs_handle_t h;
    if (kubik_ota_active() || !app_nvs_ready_locked()) err = ESP_ERR_INVALID_STATE;
    else if ((err = nvs_open("kubik", NVS_READWRITE, &h)) == ESP_OK) {
        err = nvs_set_blob(h, "ota_pub", der, n);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    app_nvs_unlock();
    if (err == ESP_OK) atomic_store(&s_key_ready, true);
    return err;
}
bool kubik_ota_active(void) { return atomic_load(&s_state) != O_IDLE; }
static void rollback_timeout(void *arg) {
    (void)arg;
    if (atomic_load(&s_boot) == B_PENDING) {
        ESP_LOGE(TAG, "OTA health deadline expired; rebooting for rollback");
        esp_restart();
    }
}
void kubik_ota_boot_init(void) {
    if (!layout_ok()) return;
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK) {
        atomic_store(&s_boot, B_ERROR);
        ESP_LOGE(TAG, "No valid OTA selection; USB migration required");
        return;
    }
    if (state == ESP_OTA_IMG_VALID) {
        atomic_store(&s_boot, B_VALID);
        return;
    }
    if (state != ESP_OTA_IMG_PENDING_VERIFY) {
        atomic_store(&s_boot, B_ERROR);
        return;
    }
    atomic_store(&s_boot, B_PENDING);
    s_boot_at = esp_timer_get_time();
    const esp_timer_create_args_t args = {.callback = rollback_timeout, .name = "ota_health"};
    ESP_ERROR_CHECK(esp_timer_create(&args, &s_boot_timer));
    ESP_ERROR_CHECK(esp_timer_start_once(s_boot_timer, 45000000));
    ESP_LOGI(TAG, "New application pending health check");
}
void kubik_ota_boot_main_ready(void) {
    atomic_store(&s_main_ready, true);
    if (atomic_load(&s_boot) == B_VALID || atomic_load(&s_boot) == B_PENDING) {
        uint8_t der[KEY_MAX]; size_t size = sizeof der;
        atomic_store(&s_key_ready, load_key(der, &size));
    }
}
void kubik_ota_display_alive(bool presented) {
    if (presented) atomic_store(&s_frame_seen, true);
    atomic_store(&s_display_ms, (unsigned)(esp_timer_get_time() / 1000));
}
static void boot_tick(void) {
    if (atomic_load(&s_boot) != B_PENDING || !atomic_load(&s_main_ready) ||
        !atomic_load(&s_frame_seen) ||
        (unsigned)(esp_timer_get_time() / 1000) - atomic_load(&s_display_ms) > 2000 ||
        esp_timer_get_time() - s_boot_at < 12000000) return;
    if (app_nvs_lock() != ESP_OK) return;
    bool nvs_ok = app_nvs_ready_locked();
    app_nvs_unlock();
    if (!nvs_ok) return;
    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        atomic_store(&s_boot, B_VALID);
        esp_timer_stop(s_boot_timer);
        ESP_LOGI(TAG, "OTA application confirmed after startup and display check");
    }
}
void kubik_ota_info(char *reply, size_t capacity) {
    const esp_partition_t *p = esp_ota_get_running_partition();
    const esp_app_desc_t *d = esp_app_get_description();
    char build[17] = {0};
    for (unsigned i = 0; i < 8; ++i) snprintf(build + i * 2, 3, "%02x", d->app_elf_sha256[i]);
    snprintf(reply, capacity,
             "{\"ok\":true,\"supported\":%s,\"confirmed\":%s,\"key\":%s,\"slot\":\"%s\",\"build\":\"%s\",\"state\":%d,\"progress\":%d}",
             atomic_load(&s_boot) != B_UNSUPPORTED ? "true" : "false",
             atomic_load(&s_boot) == B_VALID ? "true" : "false",
             atomic_load(&s_key_ready) ? "true" : "false", p ? p->label : "", build,
             atomic_load(&s_state), atomic_load(&s_progress));
}
static bool verify_signature(const uint8_t *meta, const uint8_t *sig, size_t size) {
    mbedtls_pk_context pk;
    uint8_t hash[32];
    mbedtls_pk_init(&pk);
    bool ok = mbedtls_sha256(meta, OTA_META_BYTES, hash, 0) == 0 &&
              mbedtls_pk_parse_public_key(&pk, s_public_key, s_public_len) == 0 &&
              mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECDSA) &&
              mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof hash, sig, size) == 0;
    mbedtls_pk_free(&pk);
    return ok;
}
// Confirm exact packed asset length and contents, not unused flash padding.
static bool assets_match(const ota_metadata_t *m, uint8_t *buf) {
    const esp_partition_t *p = asset_partition();
    uint8_t header[8], entry[32], digest[32];
    if (!p || m->assets_size > p->size ||
        esp_partition_read(p, 0, header, sizeof header) != ESP_OK || memcmp(header, "KAST", 4)) return false;
    uint32_t count = ota_le32(header + 4);
    if (!count || count > 1024 || 8 + count * 32 > m->assets_size) return false;
    uint32_t end = 8 + count * 32;
    for (uint32_t i = 0; i < count; ++i) {
        if (esp_partition_read(p, 8 + i * 32, entry, sizeof entry) != ESP_OK) return false;
        uint32_t off = ota_le32(entry + 24), len = ota_le32(entry + 28);
        if (off < 8 + count * 32 || off > m->assets_size || len > m->assets_size - off) return false;
        if (off + len > end) end = off + len;
    }
    if (((end + 3u) & ~3u) != m->assets_size) return false;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    bool ok = mbedtls_sha256_starts(&sha, 0) == 0;
    for (uint32_t at = 0; ok && at < m->assets_size;) {
        uint32_t n = m->assets_size - at;
        if (n > CHUNK) n = CHUNK;
        ok = esp_partition_read(p, at, buf, n) == ESP_OK && mbedtls_sha256_update(&sha, buf, n) == 0;
        at += n;
    }
    if (ok) ok = mbedtls_sha256_finish(&sha, digest) == 0 && ota_equal(digest, m->assets_hash, 32);
    mbedtls_sha256_free(&sha);
    return ok;
}
static bool read_exact(httpd_req_t *req, void *data, size_t n, int64_t deadline) {
    uint8_t *p = data;
    while (n && esp_timer_get_time() < deadline) {
        int got = httpd_req_recv(req, (char *)p, n);
        if (got <= 0) return false; // including receive timeout/disconnect
        p += got; n -= (size_t)got;
    }
    return n == 0;
}
static esp_err_t response(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}
static esp_err_t reject(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_hdr(req, "Connection", "close");
    response(req, status, body);
    return ESP_FAIL;  // never drain a rejected firmware body or reuse its connection
}
static void terminal(ota_state_t state, ota_error_t err) {
    atomic_store(&s_error, err);
    atomic_store(&s_state, state);
}
static esp_err_t upload(httpd_req_t *req) {
    char token[OTA_TOKEN_CHARS + 1];
    if (atomic_load(&s_state) != O_WAIT || esp_timer_get_time() >= s_arm_until ||
        httpd_req_get_hdr_value_str(req, "X-Kubik-OTA-Token", token, sizeof token) != ESP_OK ||
        strlen(token) != OTA_TOKEN_CHARS ||
        !ota_equal((const uint8_t *)token, (const uint8_t *)s_token, OTA_TOKEN_CHARS))
        return reject(req, "403 Forbidden", "{\"ok\":false,\"error\":\"not armed or bad token\"}");
    int waiting = O_WAIT;
    if (!atomic_compare_exchange_strong(&s_state, &waiting, O_VERIFY))
        return reject(req, "409 Conflict", "{\"ok\":false,\"error\":\"busy\"}");
    ota_error_t error = E_PACKET;
    const char *detail = "invalid OTA envelope";
    int64_t deadline = esp_timer_get_time() + TRANSFER_US;
    uint8_t h[OTA_HEADER_BYTES], sig[OTA_SIG_MAX], digest[32];
    ota_metadata_t meta;
    uint8_t *buf = NULL;
    esp_ota_handle_t handle = 0;
    bool opened = false;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!layout_ok() || !next || !running || next->address == running->address || next->size != OTA_APP_MAX) {
        error = E_LAYOUT; detail = "incompatible flash layout"; goto fail;
    }
    if (req->content_len < OTA_HEADER_BYTES || req->content_len > OTA_HEADER_BYTES + OTA_SIG_MAX + OTA_APP_MAX ||
        !read_exact(req, h, sizeof h, deadline) || !ota_decode_header(h, req->content_len, &meta) ||
        !read_exact(req, sig, meta.signature_size, deadline)) goto fail;
    error = E_SIGNATURE; detail = "signature rejected";
    if (!verify_signature(h, sig, meta.signature_size)) goto fail;
    error = E_POWER; detail = "insufficient or unknown power";
    if (!power_ok()) goto fail;
    error = E_FLASH; detail = "OTA buffer allocation failed";
    buf = malloc(CHUNK);
    if (!buf) goto fail;
    error = E_ASSETS; detail = "assets differ; use USB package";
    if (!assets_match(&meta, buf)) goto fail;
    error = E_FLASH; detail = "cannot begin OTA";
    if (esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) goto fail;
    opened = true;
    if (mbedtls_sha256_starts(&sha, 0)) goto fail;
    atomic_store(&s_state, O_WRITE);
    int64_t power_at = esp_timer_get_time();
    for (uint32_t at = 0; at < meta.app_size;) {
        uint32_t n = meta.app_size - at;
        if (n > CHUNK) n = CHUNK;
        error = E_TRANSFER; detail = "upload interrupted or timed out";
        if (!read_exact(req, buf, n, deadline)) goto fail;
        if (esp_timer_get_time() - power_at > 1000000) {
            error = E_POWER; detail = "power lost or battery too low";
            if (!power_ok()) goto fail;
            power_at = esp_timer_get_time();
        }
        error = E_FLASH; detail = "flash write failed";
        if (mbedtls_sha256_update(&sha, buf, n) || esp_ota_write(handle, buf, n) != ESP_OK) goto fail;
        at += n;
        atomic_store(&s_progress, (int)((uint64_t)at * 100 / meta.app_size));
    }
    error = E_SIGNATURE; detail = "application hash differs";
    if (mbedtls_sha256_finish(&sha, digest) || !ota_equal(digest, meta.app_hash, 32)) goto fail;
    error = E_FLASH; detail = "invalid ESP application";
    esp_err_t end = esp_ota_end(handle);
    opened = false;
    if (end != ESP_OK) goto fail;
    error = E_POWER; detail = "power lost before boot selection";
    if (!power_ok()) goto fail;
    error = E_FLASH; detail = "cannot select new application";
    if (esp_ota_set_boot_partition(next) != ESP_OK) goto fail;
    free(buf);
    mbedtls_sha256_free(&sha);
    ESP_LOGI(TAG, "OTA image verified; next boot %s", next->label);
    esp_err_t result = response(req, "200 OK", "{\"ok\":true,\"rebooting\":true}");
    terminal(O_DONE, E_NONE);
    return result;
fail:
    if (opened) esp_ota_abort(handle);
    free(buf);
    mbedtls_sha256_free(&sha);
    ESP_LOGW(TAG, "OTA rejected: %s", detail);
    char body[128];
    snprintf(body, sizeof body, "{\"ok\":false,\"error\":\"%s\"}", detail);
    esp_err_t result_fail = reject(req, "400 Bad Request", body);
    terminal(O_FAIL, error);
    return result_fail;
}
static bool station_ip(void) {
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    if (!netif || esp_netif_get_ip_info(netif, &ip) != ESP_OK || !ip.ip.addr) return false;
    snprintf(s_ip, sizeof s_ip, IPSTR, IP2STR(&ip.ip));
    return true;
}
void kubik_ota_arm(void) {
    if (kubik_ota_active()) return;
    if (s_setup || s_power_off_at || s_pair_code[0] || s_talk != TALK_IDLE || s_srv != SS_IDLE ||
        s_act_own || atomic_load(&s_gen) >= 0 || audio_stream_playing() || audio_mic_is_open() || app_voice_live_active() || app_wake_recording()) {
        ESP_LOGW(TAG, "OTA unavailable during active conversation"); return;
    }
    menu_close(false);
    wake(false);
    atomic_store(&s_progress, 0);
    atomic_store(&s_error, E_NONE);
    atomic_store(&s_state, O_ARMING);
    s_terminal_at = 0;
    if (atomic_load(&s_boot) != B_VALID || !layout_ok()) { terminal(O_FAIL, E_LAYOUT); return; }
    s_public_len = sizeof s_public_key;
    if (!load_key(s_public_key, &s_public_len)) { terminal(O_FAIL, E_KEY); return; }
    if (g_settings.toy_mode || !wifi_sta_connected() || wifi_ap_active() || !station_ip()) {
        terminal(O_FAIL, E_WIFI); return;
    }
    if (!power_ok()) { terminal(O_FAIL, E_POWER); return; }
    // Suspend wake word and upstream TLS before allocating the OTA server.
    // Once maintenance begins, all terminal paths reboot to restore a clean link state.
    s_maintenance = true;
    app_wake_configuration_busy(true);
    app_wake_suspend();
    link_set_wifi_allowed(false);
    power_light_sleep_allow(false);
    wifi_set_doze(false);
    wifi_set_fast(true);
    audio_sfx_quiet();
    audio_doze(true);
    uint8_t random[8];
    esp_fill_random(random, sizeof random);
    for (unsigned i = 0; i < sizeof random; ++i) snprintf(s_token + i * 2, 3, "%02x", random[i]);
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = OTA_PORT;
    cfg.ctrl_port = 32769;
    cfg.stack_size = 6144;
    cfg.max_open_sockets = 2;
    cfg.max_uri_handlers = 1;
    cfg.recv_wait_timeout = 8;
    cfg.send_wait_timeout = 8;
    cfg.lru_purge_enable = true;
    if (httpd_start(&s_http, &cfg) != ESP_OK) { s_http = NULL; terminal(O_FAIL, E_SERVER); return; }
    const httpd_uri_t uri = {.uri = "/ota", .method = HTTP_POST, .handler = upload};
    if (httpd_register_uri_handler(s_http, &uri) != ESP_OK) { terminal(O_FAIL, E_SERVER); return; }
    s_arm_until = esp_timer_get_time() + ARM_US;
    atomic_store(&s_state, O_WAIT);
    ESP_LOGI(TAG, "OTA armed for 120 s on port %d", OTA_PORT);
    disp_wake();
}
void kubik_ota_cancel(void) {
    int waiting = O_WAIT;
    if (atomic_compare_exchange_strong(&s_state, &waiting, O_CANCEL)) return;
    // Do not cancel once a signed transfer is being verified/written.
}
bool kubik_ota_tick(void) {
    boot_tick();
    ota_state_t state = atomic_load(&s_state);
    if (state == O_IDLE) return false;
    wake(false);
    if (state == O_WAIT && esp_timer_get_time() >= s_arm_until) {
        int expected = O_WAIT;
        if (atomic_compare_exchange_strong(&s_state, &expected, O_CANCEL)) atomic_store(&s_error, E_TIMEOUT);
    }
    if (state == O_DONE || state == O_FAIL || state == O_CANCEL) {
        if (!s_terminal_at) s_terminal_at = esp_timer_get_time();
        if (esp_timer_get_time() - s_terminal_at >= (state == O_DONE ? 2000000 : 5000000)) {
            if (s_http) { httpd_stop(s_http); s_http = NULL; }
            memset(s_token, 0, sizeof s_token);
            if (s_maintenance) esp_restart();
            s_terminal_at = 0;
            atomic_store(&s_state, O_IDLE);
        }
    }
    return true;
}
static const char *error_text(ota_error_t e) {
    switch (e) {
    case E_KEY: return ui_local("Install owner key via USB", "Установите ключ через USB");
    case E_WIFI: return ui_local("Connect Wi-Fi in Assistant", "Нужен Wi-Fi в режиме помощника");
    case E_POWER: return ui_local("Connect power or charge to 30%", "Подключите питание или зарядите");
    case E_LAYOUT: return ui_local("USB migration required", "Нужна прошивка через USB");
    case E_SIGNATURE: return ui_local("Signature or hash rejected", "Неверная подпись или хеш");
    case E_ASSETS: return ui_local("Assets changed: use USB", "Ресурсы изменились: нужен USB");
    case E_TRANSFER: return ui_local("Transfer interrupted", "Передача прервана");
    case E_FLASH: return ui_local("Flash or image error", "Ошибка записи или образа");
    case E_SERVER: return ui_local("Cannot start OTA server", "Не удалось запустить OTA");
    case E_PACKET: return ui_local("Invalid update package", "Неверный пакет обновления");
    default: return ui_local("Update not installed", "Обновление не установлено");
    }
}
bool kubik_ota_draw(scene_t *s) {
    ota_state_t state = atomic_load(&s_state);
    if (state == O_IDLE) return false;
    scene_begin(s, 0);
    const uint32_t ink = 0xFFF4FA, accent = 0xB99AEF, pink = 0xFFA0B6;
    sc_label(s, TXT_PAGE_TITLE, ui_local("Firmware update", "Обновление"), 240, 40, 0, accent, 1);
    // Compact eyes; no animation resource or extra framebuffer is required.
    for (int i = 0; i < 2; ++i) {
        float x = i ? 325 : 155;
        sc_rbox(s, x, 148, 48, 61, 43, 0, ink, 1);
        sc_rbox(s, x, 148, 27, 38, 25, 0, 0x7651A9, 1);
        sc_rbox(s, x - 5, 147, 15, 23, 14, 0, 0x25172F, 1);
        sc_rbox(s, x - 14, 132, 7, 7, 7, 0, ink, 1);
    }
    sc_rbox(s, 240, 220, 26, 6, 6, 0, pink, 1);
    if (state == O_WAIT) {
        char ip[32];
        snprintf(ip, sizeof ip, "%s:%d", s_ip, OTA_PORT);
        sc_label(s, TXT_ACTION, ui_local("Send signed image", "Отправьте подписанный образ"), 240, 264, 0, ink, 1);
        sc_label(s, TXT_ACTION, ip, 240, 304, 0, ink, 1);
        sc_label(s, TXT_CHOICE, s_token, 240, 348, 0, accent, 1);
        sc_rbox(s, 240, 430, 135, 32, 22, 0, 0x30263E, 1);
        sc_label(s, TXT_CHOICE, ui_local("Cancel", "Отмена"), 240, 430, 0, ink, 1);
    } else if (state == O_VERIFY || state == O_WRITE || state == O_ARMING) {
        int percent = atomic_load(&s_progress);
        char text[16]; snprintf(text, sizeof text, "%d%%", percent);
        sc_label(s, TXT_CHOICE, state == O_WRITE ? ui_local("Installing", "Установка") : ui_local("Verifying", "Проверка"), 240, 270, 0, ink, 1);
        sc_label(s, TXT_NUMBER, text, 240, 320, 0, accent, 1);
        sc_rbox(s, 240, 380, 164, 9, 9, 0, 0x30263E, 1);
        if (percent > 0) sc_rbox(s, 76 + 164 * percent / 100.f, 380, 164 * percent / 100.f, 9, 7, 0, accent, 1);
        sc_label(s, TXT_ACTION, ui_local("Keep power connected", "Не отключайте питание"), 240, 430, 0, ink, 1);
    } else {
        const char *title = state == O_DONE ? ui_local("Installed", "Установлено") :
                            state == O_CANCEL ? ui_local("Cancelled", "Отменено") : ui_local("Update failed", "Ошибка обновления");
        sc_label(s, TXT_CHOICE, title, 240, 290, 0, state == O_DONE ? accent : pink, 1);
        sc_label(s, TXT_ACTION, state == O_DONE ? ui_local("Restarting", "Перезагрузка") :
                               state == O_CANCEL ? ui_local("Old firmware kept", "Старая прошивка сохранена") :
                               error_text(atomic_load(&s_error)), 240, 345, 0, ink, 1);
    }
    return true;
}
