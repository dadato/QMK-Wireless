#ifndef BRIDGE_CRC32_H
#define BRIDGE_CRC32_H

#include <stdint.h>

/* 标准反射 CRC32（IEEE 802.3）：poly 0xEDB88320，init 0xFFFFFFFF，xorout 0xFFFFFFFF。
 * 与 BOOT 元数据/OTA 镜像、v3 帧、模组 bond_store 使用同一算法。 */
uint32_t bridge_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len);
uint32_t bridge_crc32(const void *data, uint32_t len);

#endif /* BRIDGE_CRC32_H */
