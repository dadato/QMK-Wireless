#ifndef PIN_MAP_H
#define PIN_MAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 线上协议、引脚表和 HAL 三方共用的板级引脚模型。
 *
 * 主控只可声明通用GPIO；充电/充满检测引脚由模组固定占用，
 * 不允许在GPIO表中重新配置。
 *
 * pin_id 的编码是固定的，必须每一层都一致：pin_id = port * 8 + bit。
 *   A0 = 0 … A7 = 7，B0 = 8 … B7 = 15，C0 = 16 … C7 = 23，D0 = 24 … D7 = 31
 * 端口号遵循 enum system_port_t：A=0，B=1，C=2，D=3。
 */
#define PIN_MAP_ID(port, bit)   ((uint8_t)(((uint8_t)(port) << 3) | ((uint8_t)(bit) & 7u)))
#define PIN_MAP_PORT_OF(id)     ((uint8_t)((uint8_t)(id) >> 3))
#define PIN_MAP_BIT_OF(id)      ((uint8_t)((uint8_t)(id) & 7u))

#define PIN_MAP_PORT_COUNT      4u
#define PIN_MAP_ID_MAX          31u
#define PIN_MAP_ID_NONE         0xFFu
/* 条数上限：(64 - 2) / 5 字节每条 = 12。真实板子一般声明 2~8 只脚。 */
#define PIN_MAP_MAX_ENTRIES     12u
#define PIN_MAP_ENTRY_BYTES     5u
#define PIN_MAP_RECORD_VERSION  3u

/*
 * 永远不允许被重新配置的引脚。这些不是「小心点」级别的脚，
 * 而是两条会永久失去对芯片控制权的路：
 *   PC6 = SW_TCK，PC7 = SW_DIO → 调试口。改了就只剩「上电时序竞态」
 *                                 这一条恢复路径，没法再靠重新烧录救回。
 *   PA0/PA1 = 芯片自带 BOOT UART 烧录口，必须始终保留，仅用于 ROM 烧录。
 *   模组与主控通信使用 UART1：PD6 = RX、PD7 = TX（功能号 0x05）。
 * 因为两者都会被拒掉，一张坏表最坏也只是弄坏某个功能，
 * 永远不会弄坏「通过同一条串口把它改回来」的能力。
 */
#ifndef FR_UART_USE_PA01
#define FR_UART_USE_PA01 0
#endif
#if FR_UART_USE_PA01
#define FR_UART_PORT 0u
#define FR_UART_RX_BIT 0u
#define FR_UART_TX_BIT 1u
#else
#define FR_UART_PORT 3u
#define FR_UART_RX_BIT 6u
#define FR_UART_TX_BIT 7u
#endif
#define FR_UART_PIN_MASK ((1u << FR_UART_RX_BIT) | (1u << FR_UART_TX_BIT))
#define PIN_MAP_LOCKED_MASK     ((1uL << PIN_MAP_ID(2u, 6u)) | (1uL << PIN_MAP_ID(2u, 7u)) | \
                                 (1uL << PIN_MAP_ID(0u, 0u)) | (1uL << PIN_MAP_ID(0u, 1u)) | \
                                 (1uL << PIN_MAP_ID(FR_UART_PORT, FR_UART_RX_BIT)) | \
                                 (1uL << PIN_MAP_ID(FR_UART_PORT, FR_UART_TX_BIT)))
#define PIN_MAP_IS_LOCKED(id)   (((id) <= PIN_MAP_ID_MAX) && \
                                 (((PIN_MAP_LOCKED_MASK >> (id)) & 1uL) != 0uL))

/* 模组板载充电检测 PC2（高有效）与充满检测 PD5（低有效）。 */
#define PIN_MAP_CHARGE_PIN_ID    PIN_MAP_ID(2u, 2u)
#define PIN_MAP_FULL_PIN_ID      PIN_MAP_ID(3u, 5u)
#define PIN_MAP_CHARGE_ACTIVE_LEVEL 1u
#define PIN_MAP_FULL_ACTIVE_LEVEL   0u
#define PIN_MAP_RESERVED_MASK    ((1uL << PIN_MAP_CHARGE_PIN_ID) | \
                                  (1uL << PIN_MAP_FULL_PIN_ID))
#define PIN_MAP_IS_RESERVED(id) (((id) <= PIN_MAP_ID_MAX) && \
                                 (((PIN_MAP_RESERVED_MASK >> (id)) & 1uL) != 0uL))

/*
 * 功能号取 SDK 的 PORT_FUNC_* / PORTxY_FUNC_* 值。
 * 这里只镜像固件自己需要的那几个，
 * 这样领域层就不必去 include 驱动头文件。
 */
#define PIN_MAP_FUNC_GPIO       0x00u

/* 单个线上条目的 flags 字节 ---------------------------------------------- */
#define PIN_FLAG_OWNER_MASK     0x03u
#define PIN_FLAG_OWNER_AUTO     0x00u   /* 交给固件自己判断（见下面的 AUTO 规则） */
#define PIN_FLAG_OWNER_CPU      0x01u
#define PIN_FLAG_OWNER_PMU      0x02u
#define PIN_FLAG_DIR_OUTPUT     0x04u
#define PIN_FLAG_PULL_MASK      0x18u
#define PIN_FLAG_PULL_SHIFT     3u
#define PIN_FLAG_PULL_NONE      0u
#define PIN_FLAG_PULL_UP        1u
#define PIN_FLAG_PULL_DOWN      2u
#define PIN_FLAG_LEVEL_HIGH     0x20u   /* 输出的初始电平 */

/* AUTO默认使用CPU域，PMU域须显式指定。 */
#define PIN_FLAG_LEVEL_SHIFT    5u

/* 模块只接受通用GPIO；充电检测为固定专用引脚，不通过GPIO表声明。 */
typedef enum {
    PIN_ROLE_NONE = 0u,
} pin_role_t;

/* 线上传输时的条目原样（5 字节，不涉及字节序）。 */
typedef struct {
    uint8_t pin_id;
    uint8_t flags;
    uint8_t func;       /* 取自 driver_system.h 的 PORT_FUNC_*；0x00 = 普通 GPIO */
    uint8_t role;
    uint8_t role_opt;   /* 保留，通用GPIO必须为0。 */
} pin_entry_t;

/* HAL 使用的 RAM 形式，flags 已经拆成字段。 */
typedef struct {
    uint8_t pin_id;
    uint8_t owner;      /* PIN_FLAG_OWNER_* 之一 */
    uint8_t is_output;
    uint8_t pull;       /* PIN_FLAG_PULL_* 之一 */
    uint8_t func;
    uint8_t level;
} pin_setup_t;

#ifdef __cplusplus
}
#endif

#endif
