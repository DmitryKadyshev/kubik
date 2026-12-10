#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// KOT1 = ESP32-C6 Tess, A/B 4 MiB, unchanged KAST assets.
// First 76 bytes are signed with ECDSA/SHA-256 (DER signature).
#define OTA_META_BYTES 76u
#define OTA_HEADER_BYTES 78u
#define OTA_SIG_MAX 80u
#define OTA_APP_MAX 0x400000u
#define OTA_ASSET_MAX 0x7e0000u
#define OTA_TOKEN_CHARS 16u
typedef struct {
    uint32_t app_size, assets_size;
    uint16_t signature_size;
    uint8_t app_hash[32], assets_hash[32];
} ota_metadata_t;

static inline uint32_t ota_be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline uint32_t ota_le32(const uint8_t *p) {
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}
static inline bool ota_decode_header(const uint8_t h[OTA_HEADER_BYTES], size_t total, ota_metadata_t *m) {
    if (memcmp(h, "KOT1", 4)) return false;
    m->app_size = ota_be32(h + 4);
    m->assets_size = ota_be32(h + 8);
    memcpy(m->app_hash, h + 12, 32);
    memcpy(m->assets_hash, h + 44, 32);
    m->signature_size = (uint16_t)((uint16_t)h[76] << 8 | h[77]);
    return m->app_size >= 256 && m->app_size <= OTA_APP_MAX &&
           m->assets_size >= 40 && m->assets_size <= OTA_ASSET_MAX &&
           m->signature_size >= 8 && m->signature_size <= OTA_SIG_MAX &&
           total == OTA_HEADER_BYTES + m->signature_size + m->app_size;
}
static inline bool ota_equal(const uint8_t *a, const uint8_t *b, size_t n) {
    unsigned diff = 0;
    for (size_t i = 0; i < n; ++i) diff |= a[i] ^ b[i];
    return diff == 0;
}
