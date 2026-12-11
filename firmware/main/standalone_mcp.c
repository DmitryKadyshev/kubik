// P0: bounded stateless MCP HTTP; owner provisions the token over USB.
#include "standalone_mcp.h"
#include "mcp_rpc.h"
#include "mcp_http.h"
#include "mascot_api.h"
#include "app_internal.h"
#include "app_nvs.h"
#include "wifi.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "nvs.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define PORT 8080
#define REQUEST_DEADLINE_US 3000000
static bool enabled;
static char token[MCP_TOKEN_LEN + 1];
static httpd_handle_t server;
static int64_t retry_at;
static size_t heap_before, heap_after;
static const char *TAG = "standalone_mcp";

bool standalone_mcp_enabled(void) { return enabled; }

void standalone_mcp_load(void) {
    if (KUBIK_CHARACTER != CHARACTER_TESS || app_nvs_lock() != ESP_OK) return;
    nvs_handle_t n;
    size_t len = sizeof token;
    if (app_nvs_ready_locked() && nvs_open("kubik", NVS_READONLY, &n) == ESP_OK) {
        enabled = nvs_get_str(n, "mcp_token", token, &len) == ESP_OK && mcp_token_valid(token);
        nvs_close(n);
    }
    app_nvs_unlock();
    // Standalone targets the modified Tess face, including older NVS profiles.
    if (enabled) g_settings.mascot_skin = true;
}

void standalone_mcp_config(cJSON *j, char *reply, size_t cap) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(j, "enabled");
    const char *key = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "token"));
    if (KUBIK_CHARACTER != CHARACTER_TESS || !cJSON_IsBool(item) || (cJSON_IsTrue(item) && !mcp_token_valid(key))) {
        snprintf(reply, cap, "{\"ok\":false,\"error\":\"enabled boolean and 64 lowercase hex token required\"}");
        return;
    }
    esp_err_t err = app_nvs_lock();
    if (err == ESP_OK) {
        nvs_handle_t n;
        err = app_nvs_ready_locked() ? nvs_open("kubik", NVS_READWRITE, &n) : ESP_ERR_INVALID_STATE;
        if (err == ESP_OK) {
            if (cJSON_IsTrue(item)) err = nvs_set_str(n, "mcp_token", key);
            else {
                err = nvs_erase_key(n, "mcp_token");
                if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
            }
            if (err == ESP_OK) err = nvs_commit(n);
            nvs_close(n);
        }
        app_nvs_unlock();
    }
    snprintf(reply, cap, "{\"ok\":%s,\"reboot_required\":%s}", err == ESP_OK ? "true" : "false", err == ESP_OK ? "true" : "false");
}

static esp_err_t status(httpd_req_t *req, const char *value, bool close) {
    httpd_resp_set_status(req, value);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (close) httpd_resp_set_hdr(req, "Connection", "close");
    esp_err_t err = httpd_resp_sendstr(req, "");
    return close ? ESP_FAIL : err;
}

static bool access_allowed(httpd_req_t *req) {
    // Even an empty Origin is present and must be rejected.
    char origin[2], auth[MCP_TOKEN_LEN + 8];
    if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof origin) != ESP_ERR_NOT_FOUND) {
        status(req, "403 Forbidden", true);
        return false;
    }
    if (httpd_req_get_hdr_value_str(req, "Authorization", auth, sizeof auth) != ESP_OK || !mcp_bearer_matches(auth, token)) {
        httpd_resp_set_hdr(req, "WWW-Authenticate", "Bearer");
        status(req, "401 Unauthorized", true);
        return false;
    }
    return true;
}

static bool headers_allowed(httpd_req_t *req) {
    char value[192];
    if (httpd_req_get_hdr_value_str(req, "MCP-Protocol-Version", value, sizeof value) != ESP_ERR_NOT_FOUND) {
        if (httpd_req_get_hdr_value_str(req, "MCP-Protocol-Version", value, sizeof value) != ESP_OK || !mcp_version_supported(value)) {
            status(req, "400 Bad Request", true);
            return false;
        }
    }
    if (httpd_req_get_hdr_value_str(req, "Content-Type", value, sizeof value) != ESP_OK ||
        !mcp_media_contains(value, "application/json") || strchr(value, ',')) {
        status(req, "415 Unsupported Media Type", true);
        return false;
    }
    if (httpd_req_get_hdr_value_str(req, "Accept", value, sizeof value) != ESP_OK ||
        !mcp_media_contains(value, "application/json") || !mcp_media_contains(value, "text/event-stream")) {
        status(req, "406 Not Acceptable", true);
        return false;
    }
    return true;
}

static bool call_tool(const char *name, cJSON *args, char *out, size_t cap, void *ctx) {
    (void)ctx;
    if (!strcmp(name, "kubik_get_status")) {
        snprintf(out, cap, "{\"device\":\"%s\",\"mode\":\"standalone\",\"heap\":%u,\"heap_min\":%u,\"largest\":%u,\"heap_before_server\":%u,\"heap_after_server\":%u,\"stack_min_bytes\":%u,\"uptime_ms\":%lld,\"wifi\":%s}",
                 g_device_id, (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size(),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_before, (unsigned)heap_after, (unsigned)uxTaskGetStackHighWaterMark(NULL),
                 (long long)(esp_timer_get_time() / 1000), wifi_sta_connected() ? "true" : "false");
        return true;
    }
    const char *type = NULL;
    if (!strcmp(name, "kubik_animate")) type = "mascot.animate";
    else if (!strcmp(name, "kubik_cancel")) type = "mascot.cancel";
    else if (!strcmp(name, "kubik_capabilities")) type = "mascot.capabilities";
    else if (!strcmp(name, "kubik_animation_status")) type = "mascot.status";
    if (!type) return false;
    mascot_api_command(args, type, 0, out, cap);
    if (!strcmp(type, "mascot.animate")) return strstr(out, "\"queued\"") != NULL;
    if (!strcmp(type, "mascot.cancel")) return strstr(out, "\"cancel_requested\"") != NULL;
    return true;
}

static char *read_body(httpd_req_t *req) {
    char *buf = malloc(req->content_len + 1);
    if (!buf) { status(req, "500 Internal Server Error", true); return NULL; }
    size_t off = 0;
    int64_t deadline = esp_timer_get_time() + REQUEST_DEADLINE_US;
    while (off < req->content_len) {
        if (esp_timer_get_time() >= deadline) break;
        int n = httpd_req_recv(req, buf + off, req->content_len - off);
        if (n <= 0) break;
        off += n;
    }
    if (off != req->content_len || esp_timer_get_time() > deadline) {
        free(buf);
        status(req, "408 Request Timeout", true);
        return NULL;
    }
    buf[off] = 0;
    return buf;
}

static esp_err_t post(httpd_req_t *req) {
    if (!access_allowed(req) || !headers_allowed(req)) return ESP_FAIL;
    if (!req->content_len) return status(req, "400 Bad Request", true);
    if (req->content_len > MCP_MAX_BODY) return status(req, "413 Payload Too Large", true);
    int64_t start = esp_timer_get_time();
    char *body = read_body(req);
    if (!body) return ESP_FAIL;
    mcp_reply_t reply = mcp_rpc_process(body, req->content_len, call_tool, NULL);
    free(body);
    if (!reply.body) return status(req, reply.status == 202 ? "202 Accepted" :
                                  reply.status == 400 ? "400 Bad Request" : "500 Internal Server Error", reply.status != 202);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (reply.status == 400) httpd_resp_set_status(req, "400 Bad Request");
    esp_err_t err = httpd_resp_sendstr(req, reply.body);
    cJSON_free(reply.body);
    ESP_LOGD(TAG, "phase=request status=%d elapsed_us=%lld", reply.status, (long long)(esp_timer_get_time() - start));
    return err;
}

static esp_err_t other(httpd_req_t *req) {
    if (!access_allowed(req)) return ESP_FAIL;
    httpd_resp_set_hdr(req, "Allow", "POST");
    return status(req, "405 Method Not Allowed", true);
}

void standalone_mcp_tick(void) {
    if (!enabled) return;
    bool ready = wifi_sta_connected() && !wifi_ap_active() && !s_setup;
    if (!ready) {
        if (server) { httpd_stop(server); server = NULL; }
        return;
    }
    if (server || esp_timer_get_time() < retry_at) return;
    retry_at = esp_timer_get_time() + 10000000;
    heap_before = esp_get_free_heap_size();
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = PORT;
    cfg.ctrl_port = 32771;
    cfg.stack_size = 6144;
    cfg.max_open_sockets = 2;
    cfg.max_uri_handlers = 3;
    cfg.recv_wait_timeout = 1;
    cfg.send_wait_timeout = 3;
    cfg.lru_purge_enable = true;
    if (httpd_start(&server, &cfg) != ESP_OK) { server = NULL; return; }
    const httpd_uri_t p = {.uri = "/mcp", .method = HTTP_POST, .handler = post};
    const httpd_uri_t g = {.uri = "/mcp", .method = HTTP_GET, .handler = other};
    const httpd_uri_t d = {.uri = "/mcp", .method = HTTP_DELETE, .handler = other};
    if (httpd_register_uri_handler(server, &p) != ESP_OK || httpd_register_uri_handler(server, &g) != ESP_OK ||
        httpd_register_uri_handler(server, &d) != ESP_OK) {
        httpd_stop(server);
        server = NULL;
        return;
    }
    heap_after = esp_get_free_heap_size();
    ESP_LOGI(TAG, "phase=start port=%d heap_before=%u heap_after=%u", PORT, (unsigned)heap_before, (unsigned)heap_after);
}
