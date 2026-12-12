#include "storage_sd.h"
#include "voice_local.h"
#include "device_push.h"
#include "device_api.h"
#include "mcp_tools.h"
#include "mcp_json.h"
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
#include "lwip/sockets.h"
#include "nvs.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>

#define PORT 8080
#define REQUEST_DEADLINE_US 3000000
#define REJECT_DRAIN_LIMIT (2 * MCP_MAX_BODY)
static bool enabled;
static char token[MCP_TOKEN_LEN + 1];
static httpd_handle_t server;
static atomic_bool listening;
static int64_t retry_at;
static size_t heap_before, heap_after;
static const char *TAG = "standalone_mcp";

bool standalone_mcp_enabled(void) { return enabled; }
bool standalone_mcp_listening(void) { return atomic_load(&listening); }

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
    g_settings.mascot_skin = true;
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

static void discard_pending_input(httpd_req_t *req) {
    // Closing a TCP socket with unread data can reset the peer before it sees the response.
    // Discard only bytes already waiting in lwIP. Never wait for the rejected body.
    char pending[256];
    int fd = httpd_req_to_sockfd(req);
    for (size_t budget = REJECT_DRAIN_LIMIT; budget >= sizeof pending; budget -= sizeof pending) {
        if (lwip_recv(fd, pending, sizeof pending, MSG_DONTWAIT) <= 0) break;
    }
}

static esp_err_t status(httpd_req_t *req, const char *value, bool close) {
    httpd_resp_set_status(req, value);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (close) {
        discard_pending_input(req);
        httpd_resp_set_hdr(req, "Connection", "close");
    }
    esp_err_t err = httpd_resp_sendstr(req, "");
    return close ? ESP_FAIL : err;
}

static bool access_allowed(httpd_req_t *req, bool browser) {
    if (!standalone_mcp_listening()) {
        status(req,"503 Service Unavailable",true);
        return false;
    }
    // Even an empty Origin is present and must be rejected.
    char origin[48], auth[MCP_TOKEN_LEN + 8];
    esp_err_t found = httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof origin);
    if (found != ESP_ERR_NOT_FOUND && !(browser && found == ESP_OK && device_origin(origin))) {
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
    if (!strcmp(name,"kubik_storage_status")) { sd_card_info(out,cap); return true; }
    if (!strcmp(name, "kubik_get_status")) {
        char fields[200];
        device_status_fields(fields, sizeof fields);
        snprintf(out, cap, "{%s,\"device\":\"%s\",\"mode\":\"standalone\",\"heap\":%u,\"heap_min\":%u,\"largest\":%u,\"heap_before_server\":%u,\"heap_after_server\":%u,\"stack_min_bytes\":%u,\"uptime_ms\":%lld,\"wifi\":%s}",
                 fields, g_device_id, (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size(),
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
    if (!type) return device_command(name, args, out, cap);
    mascot_api_command(args, type, 0, out, cap);
    if (!strcmp(type, "mascot.animate")) return strstr(out, "\"status\":\"queued\"") != NULL;
    if (!strcmp(type, "mascot.cancel")) return strstr(out, "\"status\":\"cancel_requested\"") != NULL;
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
    if (!access_allowed(req, false) || !headers_allowed(req)) return ESP_FAIL;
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
    if (!access_allowed(req, false)) return ESP_FAIL;
    httpd_resp_set_hdr(req, "Allow", "POST");
    return status(req, "405 Method Not Allowed", true);
}

static esp_err_t dashboard(httpd_req_t *req) {
    extern const char page[] __asm__("_binary_dashboard_html_start");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
        "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; form-action 'none'");
    return httpd_resp_sendstr(req, page);
}

static cJSON *rest_args(httpd_req_t *req) {
    char media[96];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", media, sizeof media) != ESP_OK ||
        !mcp_media_contains(media, "application/json") || strchr(media, ',')) {
        status(req, "415 Unsupported Media Type", true);
        return NULL;
    }
    if (!req->content_len || req->content_len > MCP_MAX_BODY) {
        status(req, req->content_len ? "413 Payload Too Large" : "400 Bad Request", true);
        return NULL;
    }
    char *body = read_body(req);
    if (!body) return NULL;
    cJSON *args = mcp_json_valid(body, req->content_len) ? cJSON_Parse(body) : NULL;
    free(body);
    if (cJSON_IsObject(args) && mcp_json_unique(args)) return args;
    cJSON_Delete(args);
    status(req, "400 Bad Request", true);
    return NULL;
}

static esp_err_t rest(httpd_req_t *req) {
    if (!access_allowed(req, true)) return ESP_FAIL;
    const char *name = req->user_ctx;
    cJSON *args = NULL;
    if (req->method == HTTP_POST) {
        args = rest_args(req);
        if (!args) return ESP_FAIL;
    } else if (req->content_len) return status(req, "400 Bad Request", true);
    if (!mcp_tool_arguments_valid(name, args)) {
        cJSON_Delete(args);
        return status(req, "400 Bad Request", true);
    }
    char result[MCP_RESULT_CAP] = {0};
    bool ok = call_tool(name, args, result, sizeof result, NULL);
    cJSON_Delete(args);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (!ok) httpd_resp_set_status(req, "409 Conflict");
    return httpd_resp_sendstr(req, result);
}

static esp_err_t subscribe(httpd_req_t *req) {
    if (!access_allowed(req,true)) return ESP_FAIL;
    if (req->content_len) return status(req,"400 Bad Request",true);
    return push_subscribe(req);
}

static esp_err_t voice_settings(httpd_req_t *req) {
    if (!access_allowed(req,true)) return ESP_FAIL;
    if (req->method==HTTP_POST) {
        cJSON *args=rest_args(req);
        if (!args) return ESP_FAIL;
        bool ok=voice_save(args);
        cJSON_Delete(args);
        if (!ok) return status(req,voice_busy() ? "409 Conflict" : "400 Bad Request",true);
    } else if (req->content_len) return status(req,"400 Bad Request",true);
    char *config=voice_public_config();
    if (!config) return status(req,"500 Internal Server Error",true);
    httpd_resp_set_type(req,"application/json");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    esp_err_t err=httpd_resp_sendstr(req,config);
    cJSON_free(config);
    return err;
}

static esp_err_t storage_action(httpd_req_t *req) {
    if (!access_allowed(req,true)) return ESP_FAIL;
    cJSON *args=rest_args(req);
    if (!args) return ESP_FAIL;
    int code=storage_command(req->user_ctx,args);
    cJSON_Delete(args);
    if (code==400) return status(req,"400 Bad Request",true);
    if (code==409) return status(req,"409 Conflict",true);
    if (code>=500) return status(req,"503 Service Unavailable",true);
    char out[448];
    sd_card_info(out,sizeof out);
    if (code==202) httpd_resp_set_status(req,"202 Accepted");
    httpd_resp_set_type(req,"application/json");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    return httpd_resp_sendstr(req,out);
}

static const httpd_uri_t routes[] = {
    {.uri="/api/v1/storage",.method=HTTP_GET,.handler=rest,.user_ctx="kubik_storage_status"},
    {.uri="/api/v1/storage/settings",.method=HTTP_POST,.handler=storage_action,.user_ctx="settings"},
    {.uri="/api/v1/storage/test",.method=HTTP_POST,.handler=storage_action,.user_ctx="test"},
    {.uri="/api/v1/storage/cleanup",.method=HTTP_POST,.handler=storage_action,.user_ctx="cleanup"},
    {.uri="/api/v1/storage/unmount",.method=HTTP_POST,.handler=storage_action,.user_ctx="unmount"},
    {.uri="/api/v1/storage/rescan",.method=HTTP_POST,.handler=storage_action,.user_ctx="rescan"},
    {.uri="/api/v1/agent/status", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_set_status"},
    {.uri="/api/v1/agent/status", .method=HTTP_GET, .handler=rest, .user_ctx="kubik_agent_status"},
    {.uri="/api/v1/speak", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_speak"},
    {.uri="/api/v1/messages/next", .method=HTTP_GET, .handler=rest, .user_ctx="kubik_next_message"},
    {.uri="/api/v1/messages/ack", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_ack_message"},
    {.uri="/api/v1/events/stream", .method=HTTP_GET, .handler=subscribe},
    {.uri="/api/v1/voice", .method=HTTP_GET, .handler=voice_settings},
    {.uri="/api/v1/voice", .method=HTTP_POST, .handler=voice_settings},
    {.uri="/api/v1/voice/status", .method=HTTP_GET, .handler=rest, .user_ctx="kubik_voice_status"},
    {.uri="/api/v1/say", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_say"},
    {.uri="/", .method=HTTP_GET, .handler=dashboard},
    {.uri="/mcp", .method=HTTP_POST, .handler=post},
    {.uri="/mcp", .method=HTTP_GET, .handler=other},
    {.uri="/mcp", .method=HTTP_DELETE, .handler=other},
    {.uri="/api/v1/status", .method=HTTP_GET, .handler=rest, .user_ctx="kubik_get_status"},
    {.uri="/api/v1/capabilities", .method=HTTP_GET, .handler=rest, .user_ctx="kubik_capabilities"},
    {.uri="/api/v1/animation", .method=HTTP_GET, .handler=rest, .user_ctx="kubik_animation_status"},
    {.uri="/api/v1/events", .method=HTTP_GET, .handler=rest, .user_ctx="kubik_events"},
    {.uri="/api/v1/animate", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_animate"},
    {.uri="/api/v1/cancel", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_cancel"},
    {.uri="/api/v1/card", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_card"},
    {.uri="/api/v1/speech", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_speech"},
    {.uri="/api/v1/settings", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_settings"},
    {.uri="/api/v1/screen", .method=HTTP_POST, .handler=rest, .user_ctx="kubik_screen"},
};

static bool station_ready(void) {
    return wifi_sta_connected() && !wifi_ap_active() && !s_setup;
}

void standalone_mcp_tick(void) {
    if (!enabled) return;
    bool ready = station_ready();
    if (!ready || (server && !standalone_mcp_listening())) {
        atomic_store(&listening, false);
        if (push_active()) return;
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
    cfg.max_open_sockets = 3;
    cfg.max_uri_handlers = sizeof routes / sizeof *routes;
    cfg.recv_wait_timeout = 1;
    cfg.send_wait_timeout = 3;
    cfg.lru_purge_enable = true;
    if (httpd_start(&server, &cfg) != ESP_OK) { server = NULL; return; }
    for (unsigned i = 0; i < cfg.max_uri_handlers; i++) {
        if (httpd_register_uri_handler(server, &routes[i]) == ESP_OK) continue;
        httpd_stop(server);
        server = NULL;
        return;
    }
    heap_after = esp_get_free_heap_size();
    atomic_store(&listening, true);
    ESP_LOGI(TAG, "phase=start port=%d heap_before=%u heap_after=%u", PORT, (unsigned)heap_before, (unsigned)heap_after);
}
