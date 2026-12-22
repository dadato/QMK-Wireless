#ifndef BOND_STORE_H
#define BOND_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "hal_context.h"
#include "pin_map.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 持久化的配对／模式配置。存入 flash 时带 magic、版本号和 CRC32，
 * 这样被擦除（全 0xFF）或损坏的扇区永远不会被误当成有效数据。
 *
 * 一共保留三类记录：
 *   - MODE   记录 @ 0x72000：工作模式、BLE 通道、每通道地址代数、
 *                             链路意图（回连／配对）。
 *   - DONGLE 记录 @ 0x76000：要回连的 central（电脑接收器）地址。
 *   - NAME   记录 @ 0x73000：蓝牙名称里的产品部分。
 *   - BATTERY 记录 @ 0x75000：电池采样周期、分压比与电量来源。
 *
 * 名称故意单独占一个扇区。把它折进 MODE 记录会改变那条记录的大小，
 * 而它的 CRC 覆盖整个结构体 —— 于是现场每一台机器都会校验失败一次、
 * 回落默认值、丢掉通道和地址代数
 * （后果是主控不再认识那个 MAC，用户被迫重新配对）。
 * 单独一条记录只多花一个扇区，换来 MODE 的布局永远冻结。
 */

#define BOND_STORE_MAGIC            0x3354484Bu  /* "3THK"：魔数，取自 "3 Think" */
#define BOND_STORE_VERSION          0x01u
#define BOND_STORE_BLE_CHANNEL_MAX  3u

/*
 * 存储的产品名字节数（不含后缀）。与 PROTOCOL_V2_BLE_NAME_MAX 对应；
 * 单独写一份，是为了让存储层不必去 include 线上协议头文件。
 */
#define BOND_STORE_BLE_NAME_MAX     12u
/** 由平台按当前通道追加的 "-BT" 加数字后缀。 */
#define BOND_STORE_BLE_NAME_SUFFIX_LEN 4u
/** 能放进广播包／GATT 名称里的最长名字。 */
#define BOND_STORE_BLE_NAME_ADV_MAX (BOND_STORE_BLE_NAME_MAX + BOND_STORE_BLE_NAME_SUFFIX_LEN)
/** 出厂默认名，从未写过名称时使用。 */
#define BOND_STORE_BLE_NAME_DEFAULT "KB-G9750"
#define BOND_STORE_BLE_MANUFACTURER_MAX 24u
#define BOND_STORE_BLE_PRODUCT_MAX  24u
#define BOND_STORE_BLE_MANUFACTURER_DEFAULT "NUTWANG"
#define BOND_STORE_BLE_PRODUCT_DEFAULT "LD7_OLED"

/* 模组缓存的 USB 标识（VID/PID、产品名、厂商名）与配对后自动同步开关。 */
#define BOND_STORE_USB_NAME_MAX     21u
#define BOND_STORE_USB_MANUFACTURER_MAX 21u
#define BOND_STORE_USB_VID_DEFAULT  0x3A27u
#define BOND_STORE_USB_PID_DEFAULT  0xFFC1u
#define BOND_STORE_USB_NAME_DEFAULT "SK32 Wireless"
#define BOND_STORE_USB_MANUFACTURER_DEFAULT "3Thihk"

/*
 * 每通道的地址代数。广播地址的 byte4 是 0x10 + 代数，
 * 所以正是代数让「重新配对」交给主控一个它从未见过的 MAC，
 * 而「回连」重复上次配对成功时那个 MAC。
 * 0x10..0x1F 意味着每个通道有 16 代可用，之后地址才会复用。
 */
#define BOND_STORE_ADDR_GEN_MAX     15u
#define BOND_STORE_ADDR_GEN_COUNT   (BOND_STORE_ADDR_GEN_MAX + 1u) /* 0..15 */

#define BOND_STORE_MODE_ADDR        0x72000u
#define BOND_STORE_NAME_ADDR        0x73000u
#define BOND_STORE_PIN_ADDR         0x74000u
#define BOND_STORE_BATTERY_ADDR     0x75000u
#define BOND_STORE_DONGLE_ADDR      0x76000u
#ifdef FR_BOOT_TARGET_MODULE
#define BOND_STORE_HID_CCC_ADDR     0x78000u
#define BOND_STORE_BLE_PEER_ADDR    0x79000u
#define BOND_STORE_BLE_IDENTITY_ADDR 0x7B000u
#define BOND_STORE_USB_CONFIG_ADDR  0x7C000u
#else
#define BOND_STORE_HID_CCC_ADDR     0x7C000u
#define BOND_STORE_BLE_PEER_ADDR    0x7B000u
#define BOND_STORE_BLE_IDENTITY_ADDR 0x79000u
#endif
#define BOND_STORE_SECTOR_SIZE      0x1000u
#define BOND_STORE_HID_CCC_LEN      14u
#define BOND_STORE_BLE_PEER_MAX     3u
#define BOND_STORE_BLE_IDS_ADDR     0x7A000u
/* 模组专属工厂复位扇区：SDK 本地绑定、BLE 绑定、远端服务与密钥区。 */
#define BOND_STORE_LOCAL_BOND_ADDR  0x77000u
#define BOND_STORE_BLE_BOND_ADDR    0x7D000u
#define BOND_STORE_BLE_SERVICE_ADDR 0x7E000u
#define BOND_STORE_BLE_KEY_ADDR     0x7F000u

/** 逻辑链路意图，取代原来 idx_tab[5] / RF_ACTION_t 混用造成的歧义。 */
typedef enum {
    BOND_INTENT_RECONNECT = 0u,
    BOND_INTENT_PAIRING   = 1u,
    BOND_INTENT_CLEAR     = 2u,
} bond_intent_t;

/** 模式 + 通道 + 每通道地址代数的配置。 */
typedef struct {
    uint8_t work_mode;                              /* device_mode_t 的取值 */
    uint8_t ble_channel;                            /* 0..2 */
    uint8_t intent;                                 /* bond_intent_t 的取值 */
    uint8_t addr_gen[BOND_STORE_BLE_CHANNEL_MAX];   /* 地址代数，0..15 */
} bond_config_t;

/** 外设要回连的 Dongle central 地址。 */
typedef struct {
    uint8_t peer_addr[6];
    uint8_t addr_type;
    bool    bonded;
} dongle_bond_t;

/* 落盘布局（紧凑、定长），带完整性字段。 */
typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  work_mode;
    uint8_t  ble_channel;
    uint8_t  intent;
    uint8_t  addr_gen[BOND_STORE_BLE_CHANNEL_MAX];
    uint8_t  reserved[2];
    uint32_t crc32;
} bond_config_record_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  peer_addr[6];
    uint8_t  addr_type;
    uint8_t  bonded;
    uint8_t  reserved[1];
    uint32_t crc32;
} dongle_bond_record_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  length;                        /* 取值范围 0..BOND_STORE_BLE_NAME_MAX */
    char     text[BOND_STORE_BLE_NAME_MAX];
    uint8_t  reserved[3];
    uint32_t crc32;
} ble_name_record_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  source;
    uint16_t sample_period_ms;
    uint16_t divider_ratio;
    uint8_t  reserved[2];
    uint32_t crc32;
} battery_config_record_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  length;
    uint8_t  ccc[BOND_STORE_HID_CCC_LEN];
    uint8_t  reserved[1];
    uint32_t crc32;
} hid_ccc_record_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint16_t vid;
    uint16_t pid;
    uint8_t  reserved[2];
    uint32_t crc32;
} ble_ids_record_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  manufacturer_len;
    char     manufacturer[BOND_STORE_BLE_MANUFACTURER_MAX];
    uint8_t  product_len;
    char     product[BOND_STORE_BLE_PRODUCT_MAX];
    uint8_t  reserved[2];
    uint32_t crc32;
} ble_identity_record_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  auto_sync;
    uint16_t vid;
    uint16_t pid;
    uint8_t  name_len;
    char     name[BOND_STORE_USB_NAME_MAX];
    uint8_t  manufacturer_len;
    char     manufacturer[BOND_STORE_USB_MANUFACTURER_MAX];
    uint8_t  reserved[2];
    uint32_t crc32;
} usb_config_record_t;

typedef struct {
    uint8_t local_addr[6];
    uint8_t peer_addr[6];
    uint8_t addr_type;
    uint8_t used;
} ble_peer_entry_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  count;
    ble_peer_entry_t entries[BOND_STORE_BLE_PEER_MAX];
    uint8_t  reserved[2];
    uint32_t crc32;
} ble_peer_record_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  count;                         /* 取值范围 1..PIN_MAP_MAX_ENTRIES */
    uint8_t  entries[PIN_MAP_MAX_ENTRIES * PIN_MAP_ENTRY_BYTES];
    uint8_t  reserved[2];
    uint32_t crc32;
} pin_table_record_t;

/** 绑定所有存储函数要用的 HAL flash 操作。 */
void bond_store_init(const hal_flash_ops_t *flash_ops);

/**
 * 读入模式配置。只有 magic、版本号、CRC 全对才返回 true；
 * 否则 @p out 会被填成安全默认值
 * （BLE / 通道 0 / 回连 / bond 下标全 0）。
 */
bool bond_store_load_config(bond_config_t *out);

/**
 * 持久化模式配置，写完回读校验。
 * 写入结果无法校验时返回 false。重试次数由调用方控制。
 */
bool bond_store_save_config(const bond_config_t *config);

/* 电池采样周期、分压比与电量来源。无记录时返回 false，由调用方使用默认值。 */
bool bond_store_load_battery_config(uint16_t *period_ms, uint16_t *divider_ratio,
                                    uint8_t *source);
bool bond_store_save_battery_config(uint16_t period_ms, uint16_t divider_ratio,
                                    uint8_t source);

/* 绑定主机的 HID CCC 订阅状态：6 个报表 CCC + RAW CCC，共 14 字节。
   重连时 Windows 不会重写 CCC，必须在重启后恢复。 */
bool bond_store_load_hid_ccc(uint8_t ccc[BOND_STORE_HID_CCC_LEN]);
bool bond_store_save_hid_ccc(const uint8_t ccc[BOND_STORE_HID_CCC_LEN]);

/* 记录每个本地地址（通道代数）对应已绑定主机的地址，供回连定向广播使用。 */
bool bond_store_load_ble_peer(const uint8_t local_addr[6], uint8_t peer_addr[6],
                              uint8_t *addr_type);
bool bond_store_save_ble_peer(const uint8_t local_addr[6],
                              const uint8_t peer_addr[6], uint8_t addr_type);
void bond_store_clear_ble_peers(void);

/* 模组 BLE HID 的 VID/PID（DIS PnP ID），默认 0x3A27/0xFFC0。 */
bool bond_store_load_ble_ids(uint16_t *vid, uint16_t *pid);
bool bond_store_save_ble_ids(uint16_t vid, uint16_t pid);

/* 模组 DIS 制造商名称与产品名称，默认 NUTWANG / LD7_OLED。 */
bool bond_store_load_ble_identity(char *manufacturer, uint8_t *manufacturer_len,
                                  char *product, uint8_t *product_len);
bool bond_store_save_ble_identity(const char *manufacturer, uint8_t manufacturer_len,
                                  const char *product, uint8_t product_len);

/* 模组缓存的 USB 标识与自动同步开关，默认 3A27/FFC1、SK32 Wireless、3Thihk、开启同步。
 * 记录缺失/损坏时返回 false，由调用方使用默认值。 */
bool bond_store_load_usb_config(uint16_t *vid, uint16_t *pid,
                                char *name, uint8_t *name_len,
                                char *manufacturer, uint8_t *manufacturer_len,
                                bool *auto_sync);
bool bond_store_save_usb_config(uint16_t vid, uint16_t pid,
                                const char *name, uint8_t name_len,
                                const char *manufacturer, uint8_t manufacturer_len,
                                bool auto_sync);

/* 擦除模组产品记录与 BLE 绑定/服务/密钥区，恢复出厂默认。 */
bool bond_store_factory_reset(void);

/** 读入 Dongle 绑定。扇区被擦除／损坏时返回 false（bonded=false）。 */
bool bond_store_load_dongle(dongle_bond_t *out);

/** 持久化 Dongle 绑定，写完回读校验。 */
bool bond_store_save_dongle(const dongle_bond_t *bond);

/** 擦除 Dongle 记录（清配对时用）。 */
void bond_store_clear_dongle(void);

/**
 * 读入蓝牙名称的产品部分（不含后缀）。
 *
 * 没有有效记录时返回 false —— 这是正常的出厂状态，
 * 含义是「用 BOND_STORE_BLE_NAME_DEFAULT」。
 * 无论成功还是失败，函数返回时 @p out 都保证以 0 结尾，
 * 调用方可以放心地把它打印出来。
 */
bool bond_store_load_name(char *out, uint8_t capacity, uint8_t *out_length);

/**
 * 持久化蓝牙名称的产品部分。长度传 0 会擦掉记录、回到出厂默认。
 * 可打印性的校验在领域层做，不在这里。
 * 写入结果无法校验时返回 false。
 */
bool bond_store_save_name(const char *name, uint8_t length);

/**
 * 读入板级配置（引脚表）。没有有效记录时返回 false，
 * 含义是「用编译期默认表」—— 调用方不能把它当成错误。
 */
bool bond_store_load_pin_table(pin_entry_t *out, uint8_t capacity, uint8_t *out_count);

/**
 * 持久化板级配置。已经存着同一张表的记录不会被重写：
 * 主控每次开机都会重推自己的表，
 * 无条件擦+写只会白白磨损这个扇区。
 */
bool bond_store_save_pin_table(const pin_entry_t *entries, uint8_t count);

#ifdef __cplusplus
}
#endif

#endif
