#include "mcp_json.h"
#include <stdint.h>
#include <string.h>

typedef struct { const unsigned char *p, *end; } reader_t;

static void whitespace(reader_t *r) {
    while (r->p < r->end && strchr(" \t\r\n", *r->p)) r->p++;
}

static int hex(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool code_unit(reader_t *r, unsigned *unit) {
    if (r->end - r->p < 4) return false;
    *unit = 0;
    for (int i = 0; i < 4; i++) {
        int n = hex(*r->p++);
        if (n < 0) return false;
        *unit = (*unit << 4) | (unsigned)n;
    }
    return true;
}

static bool unicode_escape(reader_t *r) {
    unsigned u, low;
    if (!code_unit(r, &u) || !u) return false; // cJSON cannot represent NUL.
    if (u < 0xd800 || u > 0xdfff) return true;
    if (u > 0xdbff || r->end - r->p < 6 || r->p[0] != '\\' || r->p[1] != 'u') return false;
    r->p += 2;
    return code_unit(r, &low) && low >= 0xdc00 && low <= 0xdfff;
}

static bool utf8(reader_t *r, unsigned char first) {
    unsigned code, minimum;
    int extra;
    if (first >= 0xc2 && first <= 0xdf) { code = first & 31; minimum = 0x80; extra = 1; }
    else if (first >= 0xe0 && first <= 0xef) { code = first & 15; minimum = 0x800; extra = 2; }
    else if (first >= 0xf0 && first <= 0xf4) { code = first & 7; minimum = 0x10000; extra = 3; }
    else return false;
    if (r->end - r->p < extra) return false;
    for (int i = 0; i < extra; i++) {
        unsigned char c = *r->p++;
        if ((c & 0xc0) != 0x80) return false;
        code = (code << 6) | (c & 63);
    }
    return code >= minimum && code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff);
}

static bool string(reader_t *r) {
    if (r->p == r->end || *r->p++ != '"') return false;
    while (r->p < r->end) {
        unsigned char c = *r->p++;
        if (c == '"') return true;
        if (c < 0x20) return false;
        if (c >= 0x80 && !utf8(r, c)) return false;
        if (c != '\\') continue;
        if (r->p == r->end) return false;
        c = *r->p++;
        if (c == 'u') { if (!unicode_escape(r)) return false; }
        else if (!strchr("\"\\/bfnrt", c)) return false;
    }
    return false;
}

static bool digits(reader_t *r) {
    const unsigned char *start = r->p;
    while (r->p < r->end && *r->p >= '0' && *r->p <= '9') r->p++;
    return start != r->p;
}

static bool number(reader_t *r) {
    if (r->p < r->end && *r->p == '-') r->p++;
    if (r->p == r->end) return false;
    if (*r->p == '0') r->p++;
    else if (*r->p < '1' || *r->p > '9' || !digits(r)) return false;
    if (r->p < r->end && *r->p == '.') { r->p++; if (!digits(r)) return false; }
    if (r->p < r->end && (*r->p == 'e' || *r->p == 'E')) {
        r->p++;
        if (r->p < r->end && (*r->p == '+' || *r->p == '-')) r->p++;
        if (!digits(r)) return false;
    }
    return true;
}

static bool value(reader_t *r, unsigned depth);

static bool container(reader_t *r, unsigned depth) {
    if (depth >= MCP_JSON_DEPTH) return false;
    bool object = *r->p++ == '{';
    unsigned char close = object ? '}' : ']';
    whitespace(r);
    if (r->p < r->end && *r->p == close) { r->p++; return true; }
    while (r->p < r->end) {
        if (object) {
            if (!string(r)) return false;
            whitespace(r);
            if (r->p == r->end || *r->p++ != ':') return false;
        }
        if (!value(r, depth + 1)) return false;
        whitespace(r);
        if (r->p == r->end) return false;
        if (*r->p == close) { r->p++; return true; }
        if (*r->p++ != ',') return false;
        whitespace(r);
    }
    return false;
}

static bool literal(reader_t *r, const char *s) {
    size_t n = strlen(s);
    if ((size_t)(r->end - r->p) < n || memcmp(r->p, s, n)) return false;
    r->p += n;
    return true;
}

static bool value(reader_t *r, unsigned depth) {
    whitespace(r);
    if (r->p == r->end) return false;
    switch (*r->p) {
    case '{': case '[': return container(r, depth);
    case '"': return string(r);
    case 't': return literal(r, "true");
    case 'f': return literal(r, "false");
    case 'n': return literal(r, "null");
    default: return number(r);
    }
}

bool mcp_json_valid(const char *text, size_t size) {
    if (!text || !size || size > MCP_MAX_BODY || memchr(text, 0, size)) return false;
    reader_t r = { (const unsigned char *)text, (const unsigned char *)text + size };
    if (!value(&r, 0)) return false;
    whitespace(&r);
    return r.p == r.end;
}

bool mcp_json_unique(const cJSON *value) {
    const cJSON *item;
    cJSON_ArrayForEach(item, value) {
        if (cJSON_IsObject(value)) {
            for (const cJSON *other = item->next; other; other = other->next)
                if (!strcmp(item->string, other->string)) return false;
        }
        if (!mcp_json_unique(item)) return false;
    }
    return true;
}
