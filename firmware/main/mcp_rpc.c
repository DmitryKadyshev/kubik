#include "mcp_rpc.h"
#include "mcp_tools.h"
#include <math.h>
#include <string.h>

bool mcp_version_supported(const char *s) {
    if (!s) return false;
    return !strcmp(s, "2025-03-26") || !strcmp(s, "2025-06-18") || !strcmp(s, MCP_PROTOCOL_VERSION);
}

static cJSON *envelope(const cJSON *id, const char *key, cJSON *data) {
    cJSON *r = cJSON_CreateObject();
    cJSON *copy = id ? cJSON_Duplicate(id, true) : cJSON_CreateNull();
    if (!r || !copy || !data || !cJSON_AddStringToObject(r, "jsonrpc", "2.0")) goto fail;
    if (!cJSON_AddItemToObject(r, "id", copy)) goto fail;
    copy = NULL;
    if (!cJSON_AddItemToObject(r, key, data)) goto fail;
    return r;
fail:
    cJSON_Delete(copy);
    cJSON_Delete(data);
    cJSON_Delete(r);
    return NULL;
}

static cJSON *error(const cJSON *id, int code, const char *message) {
    cJSON *e = cJSON_CreateObject();
    if (!e || !cJSON_AddNumberToObject(e, "code", code) || !cJSON_AddStringToObject(e, "message", message)) {
        cJSON_Delete(e);
        return NULL;
    }
    return envelope(id, "error", e);
}

static bool valid_request(const cJSON *j) {
    const char *version = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "jsonrpc"));
    const char *method = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "method"));
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(j, "id");
    if (!cJSON_IsObject(j) || !version || strcmp(version, "2.0") || !method || !*method) return false;
    if (cJSON_GetObjectItemCaseSensitive(j, "result") || cJSON_GetObjectItemCaseSensitive(j, "error")) return false;
    if (!id || cJSON_IsString(id)) return true;
    return cJSON_IsNumber(id) && isfinite(id->valuedouble) &&
        fabs(id->valuedouble) <= 9007199254740991.0 && floor(id->valuedouble) == id->valuedouble;
}

static cJSON *initialize(const cJSON *params) {
    const char *asked = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "protocolVersion"));
    if (!asked || !cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(params, "capabilities"))) return NULL;
    const cJSON *client = cJSON_GetObjectItemCaseSensitive(params, "clientInfo");
    if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(client, "name")) ||
        !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(client, "version"))) return NULL;
    cJSON *data = cJSON_Parse("{\"protocolVersion\":\"\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"kubik-standalone\",\"version\":\"0.1.1\"}}");
    if (!data) return NULL;
    cJSON *v = cJSON_GetObjectItemCaseSensitive(data, "protocolVersion");
    if (!cJSON_SetValuestring(v, mcp_version_supported(asked) ? asked : MCP_PROTOCOL_VERSION)) {
        cJSON_Delete(data);
        return NULL;
    }
    return data;
}

static bool valid_initialize(const cJSON *params) {
    const cJSON *client = cJSON_GetObjectItemCaseSensitive(params, "clientInfo");
    return cJSON_IsString(cJSON_GetObjectItemCaseSensitive(params, "protocolVersion")) &&
        cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(params, "capabilities")) &&
        cJSON_IsString(cJSON_GetObjectItemCaseSensitive(client, "name")) &&
        cJSON_IsString(cJSON_GetObjectItemCaseSensitive(client, "version"));
}

static cJSON *tool_result(const char *name, cJSON *args, mcp_tool_fn call, void *ctx) {
    // Reserve all JSON nodes and the maximum output string before a side effect.
    cJSON *data = cJSON_Parse("{\"content\":[{\"type\":\"text\",\"text\":\"\"}],\"isError\":false}");
    char *storage = cJSON_malloc(MCP_RESULT_CAP);
    if (!data || !storage) { cJSON_Delete(data); cJSON_free(storage); return NULL; }
    cJSON *text = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(data, "content"), 0), "text");
    cJSON_free(text->valuestring);
    text->valuestring = storage;
    storage[0] = 0;
    bool ok = call && call(name, args, storage, MCP_RESULT_CAP, ctx);
    storage[MCP_RESULT_CAP-1] = 0;
    cJSON_SetBoolValue(cJSON_GetObjectItemCaseSensitive(data, "isError"), !ok);
    return data;
}

static cJSON *dispatch(const cJSON *j, mcp_tool_fn call, void *ctx) {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(j, "id");
    const char *method = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "method"));
    cJSON *params = cJSON_GetObjectItemCaseSensitive(j, "params");
    if (params && !cJSON_IsObject(params)) return error(id, -32602, "Invalid params");
    cJSON *data;
    if (!strcmp(method, "initialize")) {
        if (!valid_initialize(params)) return error(id, -32602, "Invalid initialize params");
        data = initialize(params);
    } else if (!strcmp(method, "ping")) data = cJSON_CreateObject();
    else if (!strcmp(method, "tools/list")) {
        if (cJSON_GetObjectItemCaseSensitive(params, "cursor")) return error(id, -32602, "No pagination cursor");
        data = mcp_tools_list();
    } else if (!strcmp(method, "tools/call")) {
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "name"));
        cJSON *args = cJSON_GetObjectItemCaseSensitive(params, "arguments");
        if (!mcp_tool_arguments_valid(name, args)) return error(id, -32602, "Invalid tool or arguments");
        data = tool_result(name, args, call, ctx);
    } else return error(id, -32601, "Method not found");
    return envelope(id, "result", data);
}

static mcp_reply_t serialize(cJSON *r, int status) {
    char *body = r ? cJSON_PrintUnformatted(r) : NULL;
    cJSON_Delete(r);
    return (mcp_reply_t){ body ? status : 500, body };
}

mcp_reply_t mcp_rpc_process(const char *body, size_t size, mcp_tool_fn call, void *ctx) {
    if (!mcp_json_valid(body, size)) return serialize(error(NULL, -32700, "Parse error or JSON limit"), 400);
    cJSON *j = cJSON_ParseWithLengthOpts(body, size, NULL, false);
    if (!j) return (mcp_reply_t){500, NULL}; // Grammar was checked: allocation failure.
    mcp_reply_t reply;
    if (!mcp_json_unique(j) || !valid_request(j)) reply = serialize(error(NULL, -32600, "Invalid request"), 400);
    else if (!cJSON_GetObjectItemCaseSensitive(j, "id")) {
        // Notifications never execute tools, even if a caller omits the request id.
        const char *method = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "method"));
        const cJSON *params = cJSON_GetObjectItemCaseSensitive(j, "params");
        bool accepted = !strncmp(method, "notifications/", 14) && (!params || cJSON_IsObject(params));
        reply = (mcp_reply_t){ accepted ? 202 : 400, NULL };
    } else reply = serialize(dispatch(j, call, ctx), 200);
    cJSON_Delete(j);
    return reply;
}
