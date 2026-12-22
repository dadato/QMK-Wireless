#include "bridge_crc32.h"

uint32_t bridge_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    uint32_t i;
    uint8_t bit;

    if (data == 0) {
        return crc;
    }
    for (i = 0u; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (bit = 0u; bit < 8u; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
        }
    }
    return crc;
}

uint32_t bridge_crc32(const void *data, uint32_t len)
{
    return bridge_crc32_update(0xFFFFFFFFu, (const uint8_t *)data, len) ^ 0xFFFFFFFFu;
}
