#include "mcp_tools.h"
#include <math.h>
#include <string.h>

static const char tools_json[] = "{\"tools\":["
"{\"name\":\"kubik_get_status\",\"description\":\"Memory and network diagnostics\",\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false}},"
"{\"name\":\"kubik_capabilities\",\"description\":\"Mascot capabilities\",\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false}},"
"{\"name\":\"kubik_animation_status\",\"description\":\"Animation queue status\",\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false}},"
"{\"name\":\"kubik_animate\",\"description\":\"Temporary Mascot overlay\",\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false,\"required\":[\"id\"],\"properties\":{"
"\"id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":32,\"pattern\":\"^[A-Za-z0-9_-]+$\"},"
"\"emotion\":{\"type\":\"string\",\"enum\":[\"neutral\",\"happy\",\"joy\",\"love\",\"sad\",\"angry\",\"surprised\",\"confused\",\"sleepy\",\"thinking\",\"wink\",\"shy\",\"proud\",\"dizzy\"]},"
"\"animation\":{\"type\":\"string\",\"enum\":[\"none\",\"wink\",\"yawn\",\"look\",\"roll\",\"sneeze\",\"hiccup\",\"puff\",\"smile\"]},"
"\"gaze\":{\"type\":\"string\",\"enum\":[\"center\",\"left\",\"right\",\"up\",\"down\"]},"
"\"sound\":{\"type\":\"string\",\"enum\":[\"none\",\"success\",\"error\",\"notify\"]},"
"\"text\":{\"type\":\"string\",\"maxLength\":96,\"description\":\"At most 96 UTF-8 bytes\"},"
"\"duration_ms\":{\"type\":\"integer\",\"minimum\":250,\"maximum\":60000},"
"\"ttl_ms\":{\"type\":\"integer\",\"minimum\":250,\"maximum\":120000},"
"\"progress\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100},"
"\"policy\":{\"type\":\"string\",\"enum\":[\"queue\",\"immediate\",\"drop_if_busy\"]}}}},"
"{\"name\":\"kubik_cancel\",\"description\":\"Cancel animation\",\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false,\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":32,\"pattern\":\"^[A-Za-z0-9_-]+$\"}}}}]}";

cJSON *mcp_tools_list(void) { return cJSON_Parse(tools_json); }

static bool one_of(const char *text, const char *choices) {
    size_t n = strlen(text);
    for (const char *p = choices; *p;) {
        const char *end = strchr(p, '|');
        size_t length = end ? (size_t)(end - p) : strlen(p);
        if (n == length && !memcmp(text, p, n)) return true;
        p += length + (end != NULL);
    }
    return false;
}

static bool valid_id(const cJSON *id) {
    const char *s = cJSON_GetStringValue(id);
    if (!s || !*s || strlen(s) > 32) return false;
    for (; *s; s++) {
        bool letter = (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z');
        if (!letter && !(*s >= '0' && *s <= '9') && *s != '-' && *s != '_') return false;
    }
    return true;
}

static bool integer(const cJSON *v, int low, int high) {
    return cJSON_IsNumber(v) && isfinite(v->valuedouble) &&
        v->valuedouble >= low && v->valuedouble <= high && v->valuedouble == v->valueint;
}

static bool animation_property(const cJSON *p) {
    const char *key = p->string;
    if (!strcmp(key, "id")) return valid_id(p);
    if (!strcmp(key, "duration_ms")) return integer(p, 250, 60000);
    if (!strcmp(key, "ttl_ms")) return integer(p, 250, 120000);
    if (!strcmp(key, "progress")) return integer(p, 0, 100);
    const char *s = cJSON_GetStringValue(p);
    if (!s) return false;
    if (!strcmp(key, "text")) return strlen(s) <= 96;
    if (!strcmp(key, "emotion")) return one_of(s, "neutral|happy|joy|love|sad|angry|surprised|confused|sleepy|thinking|wink|shy|proud|dizzy");
    if (!strcmp(key, "animation")) return one_of(s, "none|wink|yawn|look|roll|sneeze|hiccup|puff|smile");
    if (!strcmp(key, "gaze")) return one_of(s, "center|left|right|up|down");
    if (!strcmp(key, "sound")) return one_of(s, "none|success|error|notify");
    if (!strcmp(key, "policy")) return one_of(s, "queue|immediate|drop_if_busy");
    return false;
}

bool mcp_tool_arguments_valid(const char *name, const cJSON *args) {
    if (!name || (args && !cJSON_IsObject(args))) return false;
    if (one_of(name, "kubik_get_status|kubik_capabilities|kubik_animation_status")) return !args || !args->child;
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(args, "id");
    if (!valid_id(id)) return false;
    if (!strcmp(name, "kubik_cancel")) return args->child == id && !id->next;
    if (strcmp(name, "kubik_animate")) return false;
    const cJSON *p;
    cJSON_ArrayForEach(p, args) if (!animation_property(p)) return false;
    return true;
}
