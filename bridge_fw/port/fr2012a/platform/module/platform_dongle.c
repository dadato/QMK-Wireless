/**
  ******************************************************************************
  * @file    platform_dongle.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   Dongle（central 侧）平台后端实现。
  *          负责 FFF0 服务的广播与扫描响应组装、定向回连广播重试、
  *          绑定信息存取，以及 protocol_v2 帧的上报通道。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "link_context.h"

#include <string.h>

#include "gap_api.h"
#include "gatt_api.h"
#include "gatt_sig_uuid.h"
#include "simple_gatt_service.h"
#include "os_timer.h"
#include "sys_utils.h"
#include "common_types.h"
#include "bond_store.h"
#include "platform_context.h"
#include "protocol_v2.h"

#include "config.h"

/*
 * Dongle 平台后端。复刻原版面向 central 的行为：
 * HDC_DIRECT 回连（2 秒 × 29 次重试）与 UNDIRECT 配对、
 * FFF0 GATT 服务，以及带 nb_report 信用的 protocol_v2 帧上报通道。
 */

#define DONGLE_ADV_RETRY_MAX 29u
#define DONGLE_ADV_RETRY_MS  2000u
#define DONGLE_SCAN_RSP_MAX  31u
#define DONGLE_DEVICE_NAME   "BLE HID MOUSE"

/* 编译期断言：本地名 + 发射功率两段 AD 结构必须放得进 31 字节扫描响应。 */
typedef char dongle_scan_rsp_capacity_check[
    (2u + sizeof(DONGLE_DEVICE_NAME) - 1u + 3u) <= DONGLE_SCAN_RSP_MAX ? 1 : -1];

/* ------------------------------ 广播重试定时器 ------------------------------ */

static os_timer_t s_dongle_adv_timer;
static uint8_t s_dongle_adv_retry_count;
static dongle_bond_t s_dongle_bond;

/**
  * @fn      dongle_adv_retry_cb
  * @brief   广播重试定时器回调：重新发起一次广播，达到重试上限后停表。
  * @param   arg: 定时器透传参数（未使用）
  * @retval  None
  * @note    重试上限为 DONGLE_ADV_RETRY_MAX（29 次，间隔 2s）；
  *          一旦连上必须由 dongle_on_connected() 停表，否则会对着已建立的链路反复广播。
  */
static void dongle_adv_retry_cb(void *arg)
{
    (void)arg;
    if (++s_dongle_adv_retry_count < DONGLE_ADV_RETRY_MAX) {
        gap_start_advertising(0);
    } else {
        os_timer_stop(&s_dongle_adv_timer);
    }
}

/**
  * @fn      dongle_init
  * @brief   Dongle 后端初始化：配置 bond manager 与配对参数，注册 FFF0 服务，
  *          并建立广播重试定时器。
  * @param   None
  * @retval  恒为 true
  * @note    配对参数为「无 MITM、无安全连接、NoInputNoOutput、等待主机发起配对」，
  *          与 dongle 作为 central 被动接受配对的行为一致。
  */
static bool dongle_init(void)
{
    gap_security_param_t param;

    gap_bond_manager_init(BLE_BONDING_INFO_SAVE_ADDR,
                          BLE_REMOTE_SERVICE_SAVE_ADDR, 1, true);
    memset(&param, 0, sizeof(param));
    param.mitm = false;
    param.ble_secure_conn = false;
    param.io_cap = GAP_IO_CAP_NO_INPUT_NO_OUTPUT;
    param.pair_init_mode = GAP_PAIRING_MODE_WAIT_FOR_REQ;
    param.bond_auth = true;
    param.password = 0;
    gap_security_param_init(&param);

    os_timer_init(&s_dongle_adv_timer, dongle_adv_retry_cb, NULL);
    sp_gatt_add_service();
    return true;
}

/**
  * @fn      dongle_start_advertising
  * @brief   启动 FFF0 无定向广播，并挂上本地名 + 发射功率的扫描响应。
  * @param   is_directed: 是否希望定向广播（本实现忽略，统一用 UNDIRECT）
  * @param   is_pairing: 是否处于配对流程（本实现忽略）
  * @param   duration: 广播时长（本实现忽略）
  * @retval  true 表示已提交广播请求；false 表示协议栈服务尚未注册完成
  * @note    广播间隔以 0.625ms 为单位，min = max = 32（即 20ms）。
  */
static bool dongle_start_advertising(bool is_directed, bool is_pairing, uint16_t duration)
{
    uint8_t adv_data[] = {
        0x03, GAP_ADVTYPE_16BIT_MORE, 0xF0, 0xFF,
    };
    uint8_t scan_rsp_data[DONGLE_SCAN_RSP_MAX];
    uint8_t adv_rsp_len;
    gap_adv_param_t adv_param;

    (void)is_directed;
    (void)is_pairing;
    (void)duration;

    /*
     * 协议栈还没准备好接受请求之前先拒绝掉：
     * gap_start_advertising() 返回 void，在 GATT 服务注册完成之前
     * 请求会被静默丢弃，而调用方却会以为设备已经在广播。
     * GAP_EVT_ALL_SVC_ADDED 到达后会由 GAP 适配层重试一次。
     */
    if (!platform_services_ready()) {
        return false;
    }

    memset(&adv_param, 0, sizeof(adv_param));
    adv_param.adv_addr_type = GAP_ADDR_TYPE_PUBLIC;
    adv_param.adv_chnl_map = GAP_ADV_CHAN_ALL;
    adv_param.adv_filt_policy = GAP_ADV_ALLOW_SCAN_ANY_CON_ANY;
    adv_param.adv_intv_min = 32;
    adv_param.adv_intv_max = 32;
    /*
     * 接收器是持续扫描 FFF0 的 central，只对带 FFF0 广播数据的
     * 无定向广播发起连接；HDC_DIRECT 不带广播数据（且未绑定时
     * 对端地址为全 0），接收器永远不会识别它。
     * 因此配对与回连统一使用带 FFF0 的 UNDIRECT 广播，持续发送。
     */
    adv_param.adv_mode = GAP_ADV_MODE_UNDIRECT;
    gap_set_advertising_param(&adv_param);

    {
        const char name[] = DONGLE_DEVICE_NAME;
        adv_rsp_len = 0u;
        scan_rsp_data[adv_rsp_len++] = (uint8_t)(sizeof(name) - 1u + 1u);
        scan_rsp_data[adv_rsp_len++] = GAP_ADVTYPE_LOCAL_NAME_COMPLETE;
        memcpy(&scan_rsp_data[adv_rsp_len], name, sizeof(name) - 1u);
        adv_rsp_len += (uint8_t)(sizeof(name) - 1u);
        scan_rsp_data[adv_rsp_len++] = 0x02;
        scan_rsp_data[adv_rsp_len++] = GAP_ADVTYPE_POWER_LEVEL;
        scan_rsp_data[adv_rsp_len++] = 0u;
    }
    gap_set_advertising_data(adv_data, sizeof(adv_data));
    gap_set_advertising_rsp_data(scan_rsp_data, adv_rsp_len);
    gap_start_advertising(0);
    return true;
}

/**
  * @fn      dongle_stop_advertising
  * @brief   停止广播并停掉广播重试定时器。
  * @param   None
  * @retval  恒为 true
  */
static bool dongle_stop_advertising(void)
{
    os_timer_stop(&s_dongle_adv_timer);
    gap_stop_advertising();
    return true;
}

/*
 * D-06：一旦连上就取消定向广播的重试定时器，
 * 否则它会对着一条已经建立的链路反复调 gap_start_advertising()。
 */
/**
  * @fn      dongle_on_connected
  * @brief   链路建立后的通知：停掉广播重试定时器并清零重试计数。
  * @param   None
  * @retval  恒为 true
  */
static bool dongle_on_connected(void)
{
    os_timer_stop(&s_dongle_adv_timer);
    s_dongle_adv_retry_count = 0u;
    return true;
}

/**
  * @fn      dongle_disconnect
  * @brief   主动断开指定链路。
  * @param   conidx: 链路索引
  * @retval  恒为 true
  */
static bool dongle_disconnect(uint8_t conidx)
{
    gap_disconnect_req(conidx);
    return true;
}

/**
  * @fn      dongle_send_report
  * @brief   把链路控制器已编码好的 protocol_v2 帧通过 FFF0 服务发出去。
  * @param   data: 完整帧首地址
  * @param   length: 帧长度，合法范围 1..255
  * @retval  true 表示已发送；false 表示长度非法或发送失败
  */
static bool dongle_send_report(const uint8_t *data, uint16_t length)
{
    /* 链路控制器已编码完整 protocol_v2 帧。 */
    if (length == 0u || length > 255u) {
        return false;
    }
    return dongle_mode_sent_data(data, (uint8_t)length) != 0u;
}

/**
  * @fn      dongle_clear_bond_info
  * @brief   清除 dongle 绑定：清空本地缓存并擦除持久化记录。
  * @param   None
  * @retval  恒为 true
  */
static bool dongle_clear_bond_info(void)
{
    memset(&s_dongle_bond, 0, sizeof(s_dongle_bond));
    bond_store_clear_dongle();
    return true;
}

/**
  * @fn      dongle_notify_battery
  * @brief   以 STATUS 类型的 protocol_v2 帧上报电量与设备状态。
  * @param   percent: 电量百分比，合法范围 0..100
  * @retval  true 表示帧已发出；false 表示电量越界或编码／发送失败
  * @note    帧载荷固定 8 字节：模式、通道、链路状态、LED 掩码、电量、
  *          电池状态、链路意图、状态序号。
  */
static bool dongle_notify_battery(uint8_t percent)
{
    static uint8_t battery_seq;
    protocol_v2_frame_t frame;
    uint8_t outgoing[PROTOCOL_V2_HEADER_SIZE + 8u + PROTOCOL_V2_CRC_SIZE];
    device_state_t *device = &app_get_context()->device;
    uint16_t length;

    if (percent > 100u) {
        return false;
    }
    memset(&frame, 0, sizeof(frame));
    frame.type = PROTOCOL_V2_TYPE_STATUS;
    frame.seq = battery_seq++;
    frame.payload_len = 8u;
    frame.payload[0] = (uint8_t)device->mode;
    frame.payload[1] = device->channel;
    frame.payload[2] = (uint8_t)device->link_state;
    frame.payload[3] = device->led_mask;
    frame.payload[4] = percent;
    frame.payload[5] = device->battery_state;
    frame.payload[6] = (uint8_t)device->link_intent;
    frame.payload[7] = device->status_seq;
    length = protocol_v2_encode(&frame, outgoing, sizeof(outgoing));
    return length != 0u && dongle_mode_sent_data(outgoing, (uint8_t)length) != 0u;
}

/**
  * @fn      dongle_store_bond_info
  * @brief   记录对端地址并持久化 dongle 绑定信息。
  * @param   peer_address: 对端 6 字节地址
  * @retval  true 表示保存成功
  */
static bool dongle_store_bond_info(const uint8_t peer_address[6])
{
    memset(&s_dongle_bond, 0, sizeof(s_dongle_bond));
    memcpy(s_dongle_bond.peer_addr, peer_address, 6u);
    s_dongle_bond.bonded = true;
    return bond_store_save_dongle(&s_dongle_bond);
}

/**
  * @fn      dongle_load_bond_info
  * @brief   装载 dongle 绑定信息，并给出对端地址与是否已绑定。
  * @param   peer_address: 输出参数，返回对端 6 字节地址
  * @param   is_bonded: 输出参数，返回是否已绑定
  * @retval  true 表示存在有效的绑定记录
  * @note    is_bonded 为 NULL 时直接返回 false；无记录时也会把 *is_bonded 置 false。
  */
static bool dongle_load_bond_info(uint8_t peer_address[6], bool *is_bonded)
{
    if (is_bonded == NULL) {
        return false;
    }
    if (!bond_store_load_dongle(&s_dongle_bond)) {
        *is_bonded = false;
        return false;
    }
    memcpy(peer_address, s_dongle_bond.peer_addr, 6u);
    *is_bonded = true;
    return true;
}

/* Dongle 后端函数表：成员顺序必须与 link_dongle_backend_t 的字段顺序一致。 */
const link_dongle_backend_t platform_dongle_backend = {
    dongle_init,
    dongle_start_advertising,
    dongle_stop_advertising,
    dongle_on_connected,
    dongle_disconnect,
    dongle_send_report,
    dongle_store_bond_info,
    dongle_load_bond_info,
    dongle_clear_bond_info,
    dongle_notify_battery,
};
