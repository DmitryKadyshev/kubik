// Native ESP HTTP/NVS/app doubles. Production handler code is inserted below.
#include "mcp_rpc.h"
#include "mcp_tools.h"
#include "mcp_json.h"
#include "mcp_http.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <stdatomic.h>

typedef int esp_err_t;
typedef unsigned nvs_handle_t;
typedef void *httpd_handle_t;
enum { ESP_OK, ESP_FAIL, ESP_ERR_NOT_FOUND, ESP_ERR_INVALID_STATE, ESP_ERR_NVS_NOT_FOUND, ESP_ERR_TRUNCATED };
enum { CHARACTER_TESS = 1, KUBIK_CHARACTER = 1, NVS_READONLY, NVS_READWRITE, MALLOC_CAP_INTERNAL = 1, MALLOC_CAP_8BIT = 2 };
enum { HTTP_POST, HTTP_GET, HTTP_DELETE };
static void log_stub(const char *tag, const char *format, ...) { (void)tag; (void)format; }
#define ESP_LOGI log_stub
#define ESP_LOGD log_stub
static bool s_setup, connected = true, ap, fail_start, fail_register;
static bool mutex_held;
static struct { bool mascot_skin; } g_settings;
static const char g_device_id[] = "kubik-native";
static char saved_token[65];
static unsigned tool_calls, starts, stops;
static const char *mascot_error;
static size_t pending_bytes, discarded_bytes;
static int64_t clock_us = 1000000, recv_time;

typedef struct {
    void *user_ctx; int method;
    size_t content_len, offset, fragment;
    const char *body;
    cJSON *headers;
    char status[48], response[12288], type[48];
    bool closed, no_store, challenge, allow;
} httpd_req_t;
typedef struct {
    int server_port, ctrl_port, stack_size, max_open_sockets; unsigned max_uri_handlers;
    int recv_wait_timeout, send_wait_timeout;
    bool lru_purge_enable;
} httpd_config_t;
typedef struct { const char *uri; int method; esp_err_t (*handler)(httpd_req_t *); void *user_ctx; } httpd_uri_t;
#define HTTPD_DEFAULT_CONFIG() ((httpd_config_t){0})

static esp_err_t app_nvs_lock(void) { assert(!mutex_held); mutex_held = true; return ESP_OK; }
static void app_nvs_unlock(void) { assert(mutex_held); mutex_held = false; }
static bool app_nvs_ready_locked(void) { return mutex_held; }
static esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *n) {
    (void)ns; (void)mode; assert(mutex_held); *n = 1; return ESP_OK;
}
static void nvs_close(nvs_handle_t n) { (void)n; }
static esp_err_t nvs_get_str(nvs_handle_t n, const char *key, char *out, size_t *len) {
    (void)n; (void)key;
    if (!saved_token[0]) return ESP_ERR_NVS_NOT_FOUND;
    assert(*len >= sizeof saved_token); strcpy(out, saved_token); return ESP_OK;
}
static esp_err_t nvs_set_str(nvs_handle_t n, const char *key, const char *in) {
    (void)n; (void)key; strcpy(saved_token, in); return ESP_OK;
}
static esp_err_t nvs_erase_key(nvs_handle_t n, const char *key) {
    (void)n; (void)key; saved_token[0] = 0; return ESP_OK;
}
static esp_err_t nvs_commit(nvs_handle_t n) { (void)n; return ESP_OK; }
static bool wifi_sta_connected(void) { return connected; }
static bool wifi_ap_active(void) { return ap; }
static unsigned esp_get_free_heap_size(void) { return 100000; }
static unsigned esp_get_minimum_free_heap_size(void) { return 90000; }
static size_t heap_caps_get_largest_free_block(int caps) { (void)caps; return 50000; }
static unsigned uxTaskGetStackHighWaterMark(void *task) { (void)task; return 2048; }
static int64_t esp_timer_get_time(void) { return clock_us; }
static void mascot_api_command(cJSON *args, const char *type, uint32_t session, char *out, size_t cap) {
    (void)session; tool_calls++;
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(args, "id"));
    snprintf(out, cap, "{\"id\":\"%s\",\"status\":\"%s\"}",
             id ? id : "",
             mascot_error ? mascot_error : !strcmp(type, "mascot.animate") ? "queued" : "cancel_requested");
}

static esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *name, char *out, size_t cap) {
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(r->headers, name));
    if (!v) return ESP_ERR_NOT_FOUND;
    if (strlen(v) >= cap) return ESP_ERR_TRUNCATED;
    strcpy(out, v); return ESP_OK;
}
static esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *value) {
    snprintf(r->status, sizeof r->status, "%s", value); return ESP_OK;
}
static esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *key, const char *value) {
    if (!strcmp(key, "Connection")) r->closed = !strcmp(value, "close");
    if (!strcmp(key, "Cache-Control")) r->no_store = !strcmp(value, "no-store");
    if (!strcmp(key, "WWW-Authenticate")) r->challenge = true;
    if (!strcmp(key, "Allow")) r->allow = true;
    return ESP_OK;
}
static esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *body) {
    assert(strlen(body) < sizeof r->response); strcpy(r->response, body); return ESP_OK;
}
static esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *value) {
    snprintf(r->type, sizeof r->type, "%s", value); return ESP_OK;
}
static int httpd_req_recv(httpd_req_t *r, char *out, size_t count) {
    clock_us += recv_time;
    if (!r->body) return -1;
    if (r->fragment && count > r->fragment) count = r->fragment;
    memcpy(out, r->body + r->offset, count); r->offset += count; return (int)count;
}
static int httpd_req_to_sockfd(httpd_req_t *r) { assert(r); return 42; }
static ssize_t lwip_recv(int fd, void *out, size_t len, int flags) {
    assert(fd == 42 && out && flags == MSG_DONTWAIT);
    if (len > pending_bytes) len = pending_bytes;
    pending_bytes -= len;
    discarded_bytes += len;
    return len ? (ssize_t)len : -1;
}
static esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *cfg) {
    assert(cfg->max_open_sockets == 3); starts++;
    if (fail_start) return ESP_FAIL;
    *handle = (void *)1; return ESP_OK;
}
static esp_err_t httpd_stop(httpd_handle_t handle) { assert(handle); stops++; return ESP_OK; }
static esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri) {
    assert(handle && uri->uri && uri->handler); return fail_register ? ESP_FAIL : ESP_OK;
}

const char _binary_dashboard_html_start[] = "Device settings";
static bool device_origin(const char *origin) { return !strcmp(origin,"http://192.168.1.2:8080"); }
static void device_status_fields(char *out, size_t cap) { snprintf(out,cap,"\"brightness\":90"); }
static bool device_command(const char *name, cJSON *args, char *out, size_t cap) {
    (void)name; (void)args;
    tool_calls++;
    snprintf(out,cap,"{}");
    return true;
}

static bool push_active(void) { return false; }
static esp_err_t push_subscribe(httpd_req_t *req) { (void)req; return ESP_OK; }
static void sd_card_info(char *out,size_t cap) { snprintf(out,cap,"{}"); }
static int storage_command(const char *action,const cJSON *args) { (void)action;(void)args;return 409; }
static bool voice_save(const cJSON *args) { (void)args; return false; }
static bool voice_busy(void) { return false; }
static char *voice_public_config(void) { return NULL; }
/* PRODUCTION_STANDALONE_MCP */

static httpd_req_t make_request(const char *body) {
    httpd_req_t r = {.body = body, .content_len = body ? strlen(body) : 0};
    strcpy(r.status, "200 OK");
    r.headers = cJSON_CreateObject();
    char auth[72]; snprintf(auth, sizeof auth, "Bearer %s", token);
    cJSON_AddStringToObject(r.headers, "Authorization", auth);
    cJSON_AddStringToObject(r.headers, "Content-Type", "application/json");
    cJSON_AddStringToObject(r.headers, "Accept", "application/json, text/event-stream");
    return r;
}
static void set_header(httpd_req_t *r, const char *name, const char *value) {
    cJSON_DeleteItemFromObject(r->headers, name);
    if (value) cJSON_AddStringToObject(r->headers, name, value);
}
static void check_request(httpd_req_t *r, int expected, bool side_effect) {
    unsigned before = tool_calls;
    post(r);
    assert(atoi(r->status) == expected); assert(r->no_store);
    assert(tool_calls == before + side_effect);
    cJSON_Delete(r->headers);
}
static void rest_paths(void) {
    const char *bodies[] = {"{}", "{\"volume\":101}", "{\"brightness\":9}", "{\"ssid\":\"no\"}",
                            "{\"volume\":2,\"volume\":3}", "{\"ui_volume\":2.5}", "{\"volume\":0,\"brightness\":255}"};
    unsigned before = tool_calls;
    for (unsigned i = 0; i < sizeof bodies / sizeof *bodies; i++) {
        httpd_req_t r = make_request(bodies[i]);
        r.user_ctx = "kubik_settings";
        set_header(&r, "Origin", "http://192.168.1.2:8080");
        rest(&r);
        assert(atoi(r.status) == (i == 6 ? 200 : 400));
        cJSON_Delete(r.headers);
    }
    httpd_req_t r = make_request("{\"volume\":1}");
    r.user_ctx = "kubik_settings";
    set_header(&r,"Origin","http://example.org");
    rest(&r);
    assert(atoi(r.status) == 403 && !r.offset && tool_calls == before + 1);
    cJSON_Delete(r.headers);
}

static void rejection_paths(void) {
    const char *wire = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"kubik_animate\",\"arguments\":{\"id\":\"native\",\"emotion\":\"happy\"}}}";
    httpd_req_t r = make_request(wire); r.fragment = 7; check_request(&r, 200, true);
    r = make_request(wire); set_header(&r, "Authorization", NULL); check_request(&r, 401, false); assert(r.challenge && r.closed && !r.offset);
    r = make_request(wire); set_header(&r, "Authorization", "Bearer bad"); check_request(&r, 401, false);
    r = make_request(wire); set_header(&r, "Origin", ""); check_request(&r, 403, false);
    r = make_request(wire); set_header(&r, "Origin", "https://bad.example"); check_request(&r, 403, false);
    r = make_request(wire); set_header(&r, "Content-Type", "text/plain"); check_request(&r, 415, false);
    r = make_request(wire); set_header(&r, "Accept", "application/json"); check_request(&r, 406, false);
    r = make_request(wire); set_header(&r, "MCP-Protocol-Version", "2026-07-28"); check_request(&r, 400, false);
    r = make_request(wire); r.content_len = MCP_MAX_BODY + 1;
    pending_bytes = REJECT_DRAIN_LIMIT + 1;
    check_request(&r, 413, false);
    assert(!r.offset && discarded_bytes == REJECT_DRAIN_LIMIT && pending_bytes == 1);
    pending_bytes = 0;
    r = make_request(""); check_request(&r, 400, false);
    r = make_request("{"); check_request(&r, 400, false);
    r = make_request(wire); r.body = NULL; check_request(&r, 408, false);
    r = make_request(wire); r.fragment = 1; recv_time = 1000000; check_request(&r, 408, false); recv_time = 0;
    r = make_request("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}"); check_request(&r, 202, false); assert(!r.response[0]);
    r = make_request(""); other(&r); assert(atoi(r.status) == 405 && r.allow); cJSON_Delete(r.headers);
}

static void lifecycle(void) {
    assert(!enabled);
    memset(saved_token, 'a', 64); saved_token[64] = 0;
    standalone_mcp_load(); assert(enabled && g_settings.mascot_skin);
    standalone_mcp_tick(); assert(server && standalone_mcp_listening() && starts == 1);
    connected = false; standalone_mcp_tick(); assert(!server && !standalone_mcp_listening() && stops == 1);
    connected = true; clock_us += 11000000; standalone_mcp_tick(); assert(server && starts == 2);
    ap = true; standalone_mcp_tick(); assert(!server && stops == 2);
    ap = false; s_setup = true; clock_us += 11000000; standalone_mcp_tick(); assert(!server);
    s_setup = false; fail_start = true; standalone_mcp_tick(); assert(!server && starts == 3);
    fail_start = false; standalone_mcp_tick(); assert(starts == 3);
    clock_us += 11000000; fail_register = true; standalone_mcp_tick(); assert(!server && stops == 3);
    fail_register = false; clock_us += 11000000; standalone_mcp_tick(); assert(server);
    cJSON *j = cJSON_Parse("{\"enabled\":false}"); char out[128];
    standalone_mcp_config(j, out, sizeof out); assert(!saved_token[0] && strstr(out, "true")); cJSON_Delete(j);
}

static void mascot_status_matches_field(void) {
    const char *animate = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"kubik_animate\",\"arguments\":{\"id\":\"queued\",\"emotion\":\"happy\"}}}";
    const char *cancel = "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"kubik_cancel\",\"arguments\":{\"id\":\"cancel_requested\"}}}";
    mascot_error = "duplicate";
    httpd_req_t r = make_request(animate);
    check_request(&r, 200, true);
    assert(strstr(r.response, "\"isError\":true"));
    mascot_error = "not_found";
    r = make_request(cancel);
    check_request(&r, 200, true);
    assert(strstr(r.response, "\"isError\":true"));
    mascot_error = NULL;
    r = make_request(animate);
    check_request(&r, 200, true);
    assert(strstr(r.response, "\"isError\":false"));
    r = make_request(cancel);
    check_request(&r, 200, true);
    assert(strstr(r.response, "\"isError\":false"));
}

static void bridge(void) {
    // Test-only line protocol: Python maps actual HTTP into the production handlers.
    char input[16384];
    while (fgets(input, sizeof input, stdin)) {
        cJSON *j = cJSON_Parse(input); assert(j);
        const char *body = cJSON_GetStringValue(cJSON_GetObjectItem(j, "body"));
        httpd_req_t r = make_request(body ? body : "");
        cJSON_Delete(r.headers); r.headers = cJSON_Duplicate(cJSON_GetObjectItem(j, "headers"), true);
        const char *method = cJSON_GetStringValue(cJSON_GetObjectItem(j, "method"));
        if (method && !strcmp(method, "POST")) post(&r); else other(&r);
        cJSON *out = cJSON_CreateObject(); cJSON_AddNumberToObject(out, "status", atoi(r.status));
        cJSON_AddStringToObject(out, "body", r.response); cJSON_AddStringToObject(out, "type", r.type);
        char *line = cJSON_PrintUnformatted(out); puts(line); fflush(stdout);
        cJSON_free(line); cJSON_Delete(out); cJSON_Delete(r.headers); cJSON_Delete(j);
    }
}

int main(int argc, char **argv) {
    lifecycle(); rest_paths(); rejection_paths(); mascot_status_matches_field();
    if (argc > 1 && !strcmp(argv[1], "--bridge")) bridge();
    else puts("MCP HTTP adapter: auth, rejection before dispatch, deadlines, NVS and reconnect passed");
    return 0;
}
