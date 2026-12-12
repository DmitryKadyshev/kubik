#include "mcp_rpc.h"
#include "mcp_http.h"
#include "mcp_tools.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned calls;
static bool tool_ok = true;
static size_t attempts, fail_at, outstanding;

static void *allocate(size_t size) {
    if (++attempts == fail_at) return NULL;
    void *p = malloc(size);
    if (p) outstanding++;
    return p;
}

static void release(void *p) {
    if (p) { assert(outstanding); outstanding--; free(p); }
}

static bool tool(const char *name, cJSON *args, char *out, size_t cap, void *ctx) {
    (void)name; (void)args; (void)ctx;
    calls++;
    snprintf(out, cap, "{\"status\":\"%s\"}", tool_ok ? "queued" : "busy");
    return tool_ok;
}

static cJSON *request(const char *wire, int status) {
    mcp_reply_t reply = mcp_rpc_process(wire, strlen(wire), tool, NULL);
    assert(reply.status == status);
    cJSON *json = reply.body ? cJSON_Parse(reply.body) : NULL;
    assert(!reply.body || json);
    cJSON_free(reply.body);
    return json;
}

static void expect_error(const char *wire, int status, int code) {
    unsigned before = calls;
    cJSON *r = request(wire, status);
    const cJSON *e = cJSON_GetObjectItemCaseSensitive(r, "error");
    assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(e, "code")) == code);
    assert(calls == before);
    cJSON_Delete(r);
}

static void protocol(void) {
    const char *versions[] = {"2025-03-26", "2025-06-18", MCP_PROTOCOL_VERSION, "2026-07-28"};
    for (unsigned i = 0; i < 4; i++) {
        char wire[384];
        snprintf(wire, sizeof wire, "{\"jsonrpc\":\"2.0\",\"id\":\"a\",\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"%s\",\"capabilities\":{},\"clientInfo\":{\"name\":\"native\",\"version\":\"1\"}}}", versions[i]);
        cJSON *r = request(wire, 200);
        cJSON *data = cJSON_GetObjectItemCaseSensitive(r, "result");
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "protocolVersion")), versions[i < 3 ? i : 2]));
        cJSON_Delete(r);
    }
    cJSON_Delete(request("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}", 200));
    assert(!request("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}", 202));
    assert(!request("{\"jsonrpc\":\"2.0\",\"method\":\"tools/call\"}", 400));
    expect_error("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\"}", 200, -32602);
    expect_error("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"unknown\"}", 200, -32601);
    expect_error("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\",\"params\":null}", 200, -32602);
    expect_error("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{\"cursor\":\"bad\"}}", 200, -32602);
    cJSON *r = request("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/list\"}", 200);
    cJSON *data = cJSON_GetObjectItemCaseSensitive(r, "result");
    assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(data, "tools")) == 18);
    cJSON_Delete(r);
}

static void malformed(void) {
    const char *bad[] = {"{", "{}x", "{\"a\":01}", "{\"a\":1.}", "{\"a\":1e}", "{\"a\":true,}",
        "{\"a\":\"\\u0000\"}", "{\"a\":\"\\ud800\"}", "{\"a\":\"\xc0\xaf\"}", "{\"a\":\"\xed\xa0\x80\"}"};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) expect_error(bad[i], 400, -32700);
    const char *invalid[] = {"[]", "{}", "null", "{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"ping\"}",
        "{\"jsonrpc\":\"2.0\",\"id\":1.5,\"method\":\"ping\"}",
        "{\"jsonrpc\":\"2.0\",\"id\":1e999,\"method\":\"ping\"}",
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\",\"method\":\"tools/call\"}",
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\",\"params\":{\"a\":1,\"\\u0061\":2}}"};
    for (unsigned i = 0; i < sizeof invalid / sizeof *invalid; i++) expect_error(invalid[i], 400, -32600);
    assert(mcp_json_valid("{\"text\":\"�ਢ�� \\ud83d\\ude00\"}", strlen("{\"text\":\"�ਢ�� \\ud83d\\ude00\"}")));
    char deep[64];
    memset(deep, '[', 9); memset(deep + 9, ']', 9); deep[18] = 0;
    assert(!mcp_json_valid(deep, 18));
    char huge[MCP_MAX_BODY + 1]; memset(huge, ' ', sizeof huge);
    assert(!mcp_json_valid(huge, sizeof huge));
    const char nul[] = {'{', '}', 0, 'x'};
    assert(!mcp_json_valid(nul, sizeof nul));
}

static void arguments(void) {
    const char *bad[] = {"null", "[]", "{}", "{\"id\":\"bad space\",\"emotion\":\"happy\"}",
        "{\"id\":\"a\",\"emotion\":4}", "{\"id\":\"a\",\"emotion\":null}",
        "{\"id\":\"a\",\"emotion\":\"unknown\"}", "{\"id\":\"a\",\"duration_ms\":249}",
        "{\"id\":\"a\",\"progress\":1.5}", "{\"id\":\"a\",\"extra\":true}"};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        char wire[512];
        snprintf(wire, sizeof wire, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"kubik_animate\",\"arguments\":%s}}", bad[i]);
        expect_error(wire, 200, -32602);
    }
    const char *wire = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"kubik_animate\",\"arguments\":{\"id\":\"test-1\",\"emotion\":\"happy\",\"ttl_ms\":250}}}";
    unsigned before = calls;
    cJSON_Delete(request(wire, 200)); assert(calls == before + 1);
    tool_ok = false;
    cJSON *r = request(wire, 200);
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "result"), "isError")));
    cJSON_Delete(r); tool_ok = true;
    assert(!mcp_tool_arguments_valid("unknown", NULL));
    cJSON *a = cJSON_Parse("{\"id\":\"x\",\"text\":\"extra\"}");
    assert(!mcp_tool_arguments_valid("kubik_cancel", a));
    assert(!mcp_tool_arguments_valid("kubik_get_status", a));
    cJSON_Delete(a);
}

static void headers(void) {
    char token[MCP_TOKEN_LEN + 1], auth[MCP_TOKEN_LEN + 8];
    memset(token, 'a', MCP_TOKEN_LEN); token[MCP_TOKEN_LEN] = 0;
    snprintf(auth, sizeof auth, "Bearer %s", token);
    assert(mcp_token_valid(token)); assert(mcp_bearer_matches(auth, token));
    auth[7] = 'b'; assert(!mcp_bearer_matches(auth, token));
    token[0] = 'A'; assert(!mcp_token_valid(token));
    assert(!mcp_token_valid("short")); assert(!mcp_bearer_matches(NULL, token));
    assert(mcp_media_contains("Application/JSON; charset=utf-8", "application/json"));
    assert(mcp_media_contains("text/event-stream, application/json", "application/json"));
    assert(!mcp_media_contains("application/jsonx", "application/json"));
    assert(!mcp_media_contains("application/json;q=0", "application/json"));
    assert(!mcp_media_contains(NULL, "application/json"));
    assert(!mcp_version_supported("2026-07-28"));
}

static void allocation_failures(void) {
    const char *wires[] = {
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}",
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"kubik_animate\",\"arguments\":{\"id\":\"a\",\"emotion\":\"happy\"}}}",
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-11-25\",\"capabilities\":{},\"clientInfo\":{\"name\":\"native\",\"version\":\"1\"}}}",
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"unknown\"}"};
    cJSON_Hooks hooks = {allocate, release};
    cJSON_InitHooks(&hooks);
    for (unsigned i = 0; i < sizeof wires / sizeof *wires; i++) {
        attempts = 0; fail_at = 0;
        mcp_reply_t baseline = mcp_rpc_process(wires[i], strlen(wires[i]), tool, NULL);
        assert(baseline.status == 200); cJSON_free(baseline.body);
        size_t allocations = attempts;
        for (size_t n = 1; n <= allocations; n++) {
            attempts = 0; fail_at = n;
            mcp_reply_t r = mcp_rpc_process(wires[i], strlen(wires[i]), tool, NULL);
            assert(r.status == 500 || r.status == 200);
            cJSON_free(r.body); assert(outstanding == 0);
        }
    }
    fail_at = 0; cJSON_InitHooks(NULL);
}

static void agent_arguments_test(void) {
    cJSON *j=cJSON_Parse("{\"status\":\"coding\",\"progress\":50}");
    assert(mcp_tool_arguments_valid("kubik_set_status",j));
    assert(!mcp_tool_arguments_valid("kubik_speak",j));
    cJSON_SetNumberValue(cJSON_GetObjectItem(j,"progress"),101);
    assert(!mcp_tool_arguments_valid("kubik_set_status",j));
    cJSON_Delete(j);
    j=cJSON_Parse("{\"text\":\"Ready\",\"emotion\":\"joy\",\"animation\":\"smile\"}");
    assert(mcp_tool_arguments_valid("kubik_speak",j));
    assert(!mcp_tool_arguments_valid("kubik_set_status",j));
    cJSON_AddStringToObject(j,"status","invalid");
    assert(!mcp_tool_arguments_valid("kubik_speak",j));
    cJSON_Delete(j);
    j=cJSON_Parse("{\"id\":\"msg-42\"}");
    assert(mcp_tool_arguments_valid("kubik_ack_message",j));
    assert(!mcp_tool_arguments_valid("kubik_next_message",j));
    assert(!mcp_tool_arguments_valid("kubik_ack_message",NULL));
    assert(mcp_tool_arguments_valid("kubik_next_message",NULL));
    cJSON_Delete(j);
}

static void device_arguments(void) {
    cJSON *args = cJSON_Parse("{\"text\":\"Hello\",\"notify\":true}");
    assert(mcp_tool_arguments_valid("kubik_card", args));
    cJSON_SetValuestring(cJSON_GetObjectItem(args,"text"),"   ");
    assert(!mcp_tool_arguments_valid("kubik_card", args));
    cJSON_Delete(args);
    args = cJSON_Parse("{\"state\":\"sleep\"}");
    assert(mcp_tool_arguments_valid("kubik_screen",args));
    assert(!mcp_tool_arguments_valid("kubik_events",args));
    cJSON_AddNumberToObject(args,"extra",1);
    assert(!mcp_tool_arguments_valid("kubik_screen",args));
    cJSON_Delete(args);
    args = cJSON_Parse("{\"id\":\"speech\"}");
    assert(mcp_tool_arguments_valid("kubik_speech",args));
    cJSON_AddNumberToObject(args,"seq",1199);
    cJSON *final = cJSON_AddBoolToObject(args,"final",false);
    char packet[1601];
    memset(packet,'A',1600);
    packet[1600] = 0;
    cJSON *data = cJSON_AddStringToObject(args,"data",packet);
    assert(!mcp_tool_arguments_valid("kubik_speech",args));
    cJSON_SetBoolValue(final,true);
    assert(mcp_tool_arguments_valid("kubik_speech",args));
    data->valuestring[1599] = '=';
    assert(!mcp_tool_arguments_valid("kubik_speech",args));
    cJSON_Delete(args);
}

int main(void) {
    agent_arguments_test();
    device_arguments();
    protocol(); malformed(); arguments(); headers(); allocation_failures();
    puts("MCP native: protocol, validation, headers and allocation failures passed");
    return 0;
}
