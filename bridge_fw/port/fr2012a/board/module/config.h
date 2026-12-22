#ifndef CONFIG_H__
#define CONFIG_H__


#define DEBUG_HID_SEND      // 使能发送调试打印
#define DEBUG_MODE_MANAGER      // 使能模式切换管理调试打印
//#define DEBUG_HID_BOND      // 使能绑定状态调试打印

/* 时钟与波特率 */
#define UART_BAUDRATE               921600


/* 充电检测 GPIO */
#define CHARGE_GPIO_PORT        GPIO_PORT_C
#define CHARGE_GPIO_PIN         GPIO_BIT_2
#define CHARGE_ACTIVE_LEVEL     1      // 0=低电平表示没有在充电，1=高电平表示充电中

/* 充满检测 GPIO */
#define FULL_GPIO_PORT          GPIO_PORT_D
#define FULL_GPIO_PIN           GPIO_PIN_5
#define FULL_ACTIVE_LEVEL       0      // 0=低电平表示充满

/* ADC采样 */
#define ADC_SAMPLE_COUNT            10
/* 硬件配置为内部 1.2V 参考 (ADC_REF_1P2V)，换算必须使用 1200mV，
   否则电量读数会系统性偏大 (复审 2.x)。 */
#define ADC_REF_VOLTAGE_MV          1200    /* 内部参考电压 1.2V */
#define ADC_RESOLUTION              1024    /* 10位ADC */
/* 电池分压网络：ADC 引脚电压 = 电池电压 / BATTERY_DIVIDER_RATIO。
   若硬件分压比与此不符，只需改这一个常量。
   1/3 是错的：按 1.2V 参考反算，主控观测到的 raw 114~170 对应
   2805~4184 mV，分压比应为 1/21。主控侧 Inc/rf_v2_adapter.h 必须同步，
   否则两端算出的电量互相矛盾。 */
#define BATTERY_DIVIDER_RATIO       21      /* 1/21 分压 */

/* 电池电压阈值 (mV) */
#define BATTERY_LOW_VOLTAGE_MV      3000
#define BATTERY_FULL_VOLTAGE_MV     4180

/* UART DMA缓冲区 */
#define UART_RX_BUF_SIZE            36
#define UART_TX_BUF_SIZE            68     /* 68*2 对齐原有设计 */

/* Flash存储地址 */
#define FLASH_SAVE_ADDR             0x72000
#define FLASH_SAVE_SIZE             0x1000

/* BLE bond manager storage (4Mb flash layout, matches app_config.h).
   Centralised here so platform backends do not depend on app_config.h. */
#define BLE_BONDING_INFO_SAVE_ADDR  0x7D000
#define BLE_REMOTE_SERVICE_SAVE_ADDR 0x7E000

/* 连接状态 */
#define STA_Huilian                 0
#define STA_Pairing                 1
#define STA_Disconnect              2
#define STA_Connect                 3

/* 工作模式 */
#define BLE_MODE                    0
#define DONGLE_MODE                 1
#define USB_MODE                    2

/* HID报告ID (自定义) */
#define HID_RPT_MOUSE               0xA1
#define HID_RPT_KEY_NKEY            0xA2
#define HID_RPT_MULTIMEDIA          0xA3
#define HID_RPT_POWER               0xA4
#define HID_RPT_KEY_6KRO            0xA5
#define HID_RPT_VENDOR              0xA6
#define HID_RPT_RF_CMD              0xB6
#define HID_RPT_RF_CHECK            0xB7

#endif







