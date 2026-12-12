#pragma once
// Private storage for audio.c. The speaker and producer hold s_ring_lock during access.
#define RING_MAX_BLOCKS 16
static uint8_t *s_ring[RING_MAX_BLOCKS];
static volatile size_t s_ring_cap;
static bool s_http_speech;
static void ring_free_locked(void) {
    for (int i = 0; i < RING_MAX_BLOCKS; i++) { heap_caps_free(s_ring[i]); s_ring[i] = NULL; }
    s_ring_cap = 0;
}
static bool ring_acquire_locked(void) {
    if (s_ring_cap) return true;
    // CPU-only ADPCM belongs in LP SRAM; leave ordinary DMA-capable SRAM for Wi-Fi.
    // Six 1200-byte LP blocks fit beside Live's 3072-byte sender stack.
    for (int i = 0; i < RING_BLOCKS; i++) {
        unsigned caps = i < 6 ? MALLOC_CAP_RTCRAM | MALLOC_CAP_8BIT : MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
        s_ring[i] = heap_caps_malloc(RING_BLOCK_BYTES, caps);
        if (!s_ring[i]) { ring_free_locked(); return false; }
    }
    s_ring_cap = RING_BYTES;
    return true;
}

// Each extra block buys 100 ms. Keep at least 24 KiB for TLS, Wi-Fi and MCP.
static unsigned ring_extend_locked(void) {
    unsigned count = s_ring_cap / RING_BLOCK_BYTES;
    const unsigned caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    while (count < RING_MAX_BLOCKS && heap_caps_get_free_size(caps) >= 24576 + RING_BLOCK_BYTES) {
        s_ring[count] = heap_caps_malloc(RING_BLOCK_BYTES, caps);
        if (!s_ring[count]) break;
        count++;
    }
    s_ring_cap = count * RING_BLOCK_BYTES;
    return (count * 100 / 40) * 40;
}

static void ring_copy(size_t position, uint8_t *linear, size_t bytes, bool into_ring) {
    for (size_t i = 0; i < bytes;) {
        size_t off = (position + i) % s_ring_cap;
        size_t block_offset = off % RING_BLOCK_BYTES;
        size_t n = RING_BLOCK_BYTES - block_offset;
        if (n > bytes - i) n = bytes - i;
        uint8_t *block = s_ring[off / RING_BLOCK_BYTES] + block_offset;
        if (into_ring) memcpy(block, linear + i, n);
        else memcpy(linear + i, block, n);
        i += n;
    }
}
