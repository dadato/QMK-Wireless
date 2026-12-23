/**
  ******************************************************************************
  * @file    pin_map.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   板级引脚模型与引脚表编码定义。
  *          线上协议、引脚表领域层与 HAL 三方共用同一套 pin_id 编码与 flags 位定义。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  * 引脚规划摘要（整块不可变更，改动会失去对芯片的控制手段）：
  *   - PA0/PA1：芯片自带 BOOT UART 烧录口，仅用于 ROM 烧录，必须始终保留；
  *   - PD6/PD7：模组与主控通信的协议 UART（FR_UART_USE_PA01 = 0）；
  *   - PA4/PA5：复用为 UART2，仅作调试日志输出；
  *   - PC6/PC7：SW_TCK / SW_DIO 调试口。
  *
  ******************************************************************************
  */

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
/* ------------------------------ pin_id 编码 ------------------------------ */

#define PIN_MAP_ID(port, bit)   ((uint8_t)(((uint8_t)(port) << 3) | ((uint8_t)(bit) & 7u)))  /*!< 由端口号与位号合成 pin_id */
#define PIN_MAP_PORT_OF(id)     ((uint8_t)((uint8_t)(id) >> 3))                              /*!< 从 pin_id 取端口号 */
#define PIN_MAP_BIT_OF(id)      ((uint8_t)((uint8_t)(id) & 7u))                              /*!< 从 pin_id 取位号 */

#define PIN_MAP_PORT_COUNT      4u      /*!< 可用端口数：A/B/C/D */
#define PIN_MAP_ID_MAX          31u     /*!< 最大合法 pin_id（D7） */
#define PIN_MAP_ID_NONE         0xFFu   /*!< 无效 pin_id 的哨兵值 */
/* 条数上限：(64 - 2) / 5 字节每条 = 12。真实板子一般声明 2~8 只脚。 */
#define PIN_MAP_MAX_ENTRIES     12u     /*!< 引脚表最多条目数 */
#define PIN_MAP_ENTRY_BYTES     5u      /*!< 单个线上条目占用的字节数 */
#define PIN_MAP_RECORD_VERSION  3u      /*!< 引脚表持久化记录的格式版本 */

/* ------------------------------ 锁定引脚与协议 UART ------------------------------ */

/*
 * 永远不允许被重新配置的引脚。这些不是「小心点」级别的脚，
 * 而是两条会永久失去对芯片控制权的路：
 *   PC6 = SW_TCK，PC7 = SW_DIO → 调试口。改了就只剩「上电时序竞态」
 *                                 这一条恢复路径，没法再靠重新烧录救回。
 *   PA0/PA1 = 芯片自带 BOOT UART 烧录口，必须始终保留，仅用于 ROM 烧录。
 *   模组与主控通信使用 UART1：PD6 = RX、PD7 = TX（功能号 0x05）。
 * 因为两者都会被拒掉，一张坏表最坏也只是弄坏某个功能，
 * 永远不会弄坏「通过同一条串口把它改回来」的能力。
 *
 * 补充说明：PA4/PA5 复用为 UART2，只作调试日志输出，同样不在引脚表里配置。
 */
#ifndef FR_UART_USE_PA01
#define FR_UART_USE_PA01 0      /*!< 0 = 协议 UART 用 PD6/PD7；1 = 退回 PA0/PA1（仅调试用） */
#endif
#if FR_UART_USE_PA01
#define FR_UART_PORT 0u         /*!< 端口 A */
#define FR_UART_RX_BIT 0u       /*!< PA0 作接收 */
#define FR_UART_TX_BIT 1u       /*!< PA1 作发送 */
#else
#define FR_UART_PORT 3u         /*!< 端口 D */
#define FR_UART_RX_BIT 6u       /*!< PD6 作接收 */
#define FR_UART_TX_BIT 7u       /*!< PD7 作发送 */
#endif
#define FR_UART_PIN_MASK ((1u << FR_UART_RX_BIT) | (1u << FR_UART_TX_BIT))  /*!< 协议 UART 两只脚的位掩码 */
#define PIN_MAP_LOCKED_MASK     ((1uL << PIN_MAP_ID(2u, 6u)) | (1uL << PIN_MAP_ID(2u, 7u)) | \
                                 (1uL << PIN_MAP_ID(0u, 0u)) | (1uL << PIN_MAP_ID(0u, 1u)) | \
                                 (1uL << PIN_MAP_ID(FR_UART_PORT, FR_UART_RX_BIT)) | \
                                 (1uL << PIN_MAP_ID(FR_UART_PORT, FR_UART_TX_BIT)))
#define PIN_MAP_IS_LOCKED(id)   (((id) <= PIN_MAP_ID_MAX) && \
                                 (((PIN_MAP_LOCKED_MASK >> (id)) & 1uL) != 0uL))

/* ------------------------------ 充电检测（模组固定占用） ------------------------------ */

/* 模组板载充电检测 PC2（高有效）与充满检测 PD5（低有效）。 */
#define PIN_MAP_CHARGE_PIN_ID    PIN_MAP_ID(2u, 2u)      /*!< 充电检测 PC2 */
#define PIN_MAP_FULL_PIN_ID      PIN_MAP_ID(3u, 5u)      /*!< 充满检测 PD5 */
#define PIN_MAP_CHARGE_ACTIVE_LEVEL 1u                   /*!< 充电检测高有效 */
#define PIN_MAP_FULL_ACTIVE_LEVEL   0u                   /*!< 充满检测低有效 */
#define PIN_MAP_RESERVED_MASK    ((1uL << PIN_MAP_CHARGE_PIN_ID) | \
                                  (1uL << PIN_MAP_FULL_PIN_ID))  /*!< 固定占用引脚的位掩码 */
#define PIN_MAP_IS_RESERVED(id) (((id) <= PIN_MAP_ID_MAX) && \
                                 (((PIN_MAP_RESERVED_MASK >> (id)) & 1uL) != 0uL))  /*!< 判断 pin_id 是否已被固定占用 */

/* ------------------------------ 功能号与 flags 位定义 ------------------------------ */

/*
 * 功能号取 SDK 的 PORT_FUNC_* / PORTxY_FUNC_* 值。
 * 这里只镜像固件自己需要的那几个，
 * 这样领域层就不必去 include 驱动头文件。
 */
#define PIN_MAP_FUNC_GPIO       0x00u   /*!< 普通 GPIO 功能号 */

/* 单个线上条目的 flags 字节 ---------------------------------------------- */
#define PIN_FLAG_OWNER_MASK     0x03u   /*!< 归属域字段掩码 */
#define PIN_FLAG_OWNER_AUTO     0x00u   /*!< 交给固件自己判断（见下面的 AUTO 规则） */
#define PIN_FLAG_OWNER_CPU      0x01u   /*!< 归属 CPU 域 */
#define PIN_FLAG_OWNER_PMU      0x02u   /*!< 归属 PMU（常开）域 */
#define PIN_FLAG_DIR_OUTPUT     0x04u   /*!< 置位表示输出，清零表示输入 */
#define PIN_FLAG_PULL_MASK      0x18u   /*!< 上下拉字段掩码 */
#define PIN_FLAG_PULL_SHIFT     3u      /*!< 上下拉字段的右移位数 */
#define PIN_FLAG_PULL_NONE      0u      /*!< 无上下拉 */
#define PIN_FLAG_PULL_UP        1u      /*!< 上拉 */
#define PIN_FLAG_PULL_DOWN      2u      /*!< 下拉 */
#define PIN_FLAG_LEVEL_HIGH     0x20u   /*!< 输出的初始电平 */

/* AUTO默认使用CPU域，PMU域须显式指定。 */
#define PIN_FLAG_LEVEL_SHIFT    5u      /*!< 初始电平字段的右移位数 */

/* ------------------------------ 引脚表条目 ------------------------------ */

/* 模块只接受通用GPIO；充电检测为固定专用引脚，不通过GPIO表声明。 */
typedef enum {
    PIN_ROLE_NONE = 0u,     /*!< 无特殊角色，仅作通用 GPIO */
} pin_role_t;

/* 线上传输时的条目原样（5 字节，不涉及字节序）。 */
typedef struct {
    uint8_t pin_id;     /*!< 引脚编号：port * 8 + bit */
    uint8_t flags;      /*!< PIN_FLAG_* 位组合：归属域、方向、上下拉与初始电平 */
    uint8_t func;       /* 取自 driver_system.h 的 PORT_FUNC_*；0x00 = 普通 GPIO */
    uint8_t role;       /*!< pin_role_t 取值；通用 GPIO 必须为 PIN_ROLE_NONE */
    uint8_t role_opt;   /* 保留，通用GPIO必须为0。 */
} pin_entry_t;

/* HAL 使用的 RAM 形式，flags 已经拆成字段。 */
typedef struct {
    uint8_t pin_id;     /*!< 引脚编号：port * 8 + bit */
    uint8_t owner;      /* PIN_FLAG_OWNER_* 之一 */
    uint8_t is_output;  /*!< 非 0 表示配置为输出 */
    uint8_t pull;       /* PIN_FLAG_PULL_* 之一 */
    uint8_t func;       /*!< 复用功能号，普通 GPIO 为 PIN_MAP_FUNC_GPIO */
    uint8_t level;      /*!< 输出模式下的初始电平，非 0 为高 */
} pin_setup_t;

#ifdef __cplusplus
}
#endif

#endif
