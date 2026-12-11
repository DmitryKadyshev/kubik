#include "mcp_http.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

bool mcp_token_valid(const char *s) {
    if (!s || strlen(s) != MCP_TOKEN_LEN) return false;
    for (size_t i = 0; i < MCP_TOKEN_LEN; i++) {
        bool digit = s[i] >= '0' && s[i] <= '9';
        if (!digit && !(s[i] >= 'a' && s[i] <= 'f')) return false;
    }
    return true;
}

bool mcp_bearer_matches(const char *auth, const char *token) {
    if (!auth || !token || strlen(auth) != MCP_TOKEN_LEN + 7 || memcmp(auth, "Bearer ", 7)) return false;
    unsigned diff = 0;
    for (size_t i = 0; i < MCP_TOKEN_LEN; i++) diff |= (unsigned char)auth[7 + i] ^ (unsigned char)token[i];
    return diff == 0;
}

static bool equal_media(const char *start, const char *end, const char *media) {
    size_t n = strlen(media);
    if ((size_t)(end - start) != n) return false;
    for (size_t i = 0; i < n; i++) if (tolower((unsigned char)start[i]) != (unsigned char)media[i]) return false;
    return true;
}

static bool quality_allowed(const char *start, const char *end) {
    while (start < end) {
        if (*start++ != ';') continue;
        while (start < end && (*start == ' ' || *start == '\t')) start++;
        if (end - start >= 2 && tolower((unsigned char)start[0]) == 'q' && start[1] == '=') {
            char *tail;
            double q = strtod(start + 2, &tail);
            return tail > start + 2 && tail <= end && q > 0 && q <= 1;
        }
    }
    return true;
}

bool mcp_media_contains(const char *header, const char *media) {
    if (!header || !media) return false;
    const char *p = header;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        const char *end = strchr(p, ',');
        if (!end) end = p + strlen(p);
        const char *name_end = p;
        while (name_end < end && *name_end != ';') name_end++;
        const char *trim = name_end;
        while (trim > p && (trim[-1] == ' ' || trim[-1] == '\t')) trim--;
        if (equal_media(p, trim, media) && quality_allowed(name_end, end)) return true;
        p = *end ? end + 1 : end;
    }
    return false;
}
