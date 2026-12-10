#include "ota_format.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    uint8_t h[OTA_HEADER_BYTES] = {0};
    memcpy(h, "KOT1", 4);
    h[6] = 1;                 // application 256 bytes
    h[11] = 40;               // assets 40 bytes
    h[12] = 0x11; h[44] = 0x22;
    h[77] = 72;
    ota_metadata_t m;
    size_t total = OTA_HEADER_BYTES + 72 + 256;
    assert(ota_decode_header(h, total, &m));
    assert(m.app_size == 256 && m.assets_size == 40 && m.signature_size == 72);
    assert(m.app_hash[0] == 0x11 && m.assets_hash[0] == 0x22);
    assert(!ota_decode_header(h, total + 1, &m));
    assert(!ota_decode_header(h, total - 1, &m));
    h[0] = 'X'; assert(!ota_decode_header(h, total, &m)); h[0] = 'K';
    h[77] = 81; assert(!ota_decode_header(h, OTA_HEADER_BYTES + 81 + 256, &m)); h[77] = 72;
    h[4] = 1; assert(!ota_decode_header(h, total, &m)); h[4] = 0;
    h[11] = 39; assert(!ota_decode_header(h, total, &m)); h[11] = 40;
    assert(ota_equal(h, h, sizeof h));
    assert(!ota_equal(h, h+1, 4));
    if (argc == 2) {
        FILE *f = fopen(argv[1], "rb");
        assert(f);
        assert(fread(h, 1, sizeof h, f) == sizeof h);
        assert(fseek(f, 0, SEEK_END) == 0);
        long size = ftell(f);
        assert(size > 0 && ota_decode_header(h, (size_t)size, &m));
        fclose(f);
    }
    puts("OTA C envelope parser: OK");
    return 0;
}
