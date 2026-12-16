/* FR2012A BLE 射频适配层实现
 *
 * 说明（与 CH58x 的差异）：
 *   1. 本芯片只有 BLE 射频；CH58x 的 2.4G 私有用例在这里用 BLE 私有 GATT
 *      链路（0xFFF0/0xFFF1/0xFFF2，见 bridge_gatt_fr2012a.c）替代。
 *   2. 键盘侧 BLE 模式 = HOGP 直连主机（hid_service，与 CH58x 相同）。
 *   3. 接收器为 BLE 主机：扫描带 0xFFF0 服务的广播 → 连接 → 订阅 0xFFF2 通知。
 *
 * 本文件负责 GAP/中央端 GATT；私有服务端与 HOGP 的 SDK GATT 操作在同目录服务文件中。
 */
#include <string.h>

#include "gap_api.h"
#include "gatt_api.h"
#include "gatt_sig_uuid.h"
#include "ble_stack.h"
#include "driver_gpio.h"

#include "bridge_config.h"
#include "bridge_types.h"
#include "bridge_mode.h"
#include "bridge_cfg.h"
#include "bridge_crc16.h"
#include "bridge_port.h"
#include "bridge_log.h"

#include "bridge_ble_fr2012a.h"
#include "bridge_gatt_fr2012a.h"
#include "bridge_fr2012a.h"
#include "bridge_fr2012a_sdk.h"

#if !BRIDGE_BOARD_IS_DONGLE
#include "hid_service.h"
#endif

#define BRIDGE_MOD_BLE   "ble"
#define FR_CONN_NONE     0xFFu

/* 私有桥下行帧类型（接收器 → 模组） */
#define FR_LINK_DOWN_LED        0x01u
#define FR_LINK_DOWN_HOST_PWR   0x02u

/* ---------------- 2.4G 低延迟链路参数 ----------------
 * 本芯片的厂商包**不含私有 2.4G 物理层**（闭源库只提供 BLE 与 DTM 测试函数），
 * 因此 `BRIDGE_RADIO_2G4` 用一条为键盘调优的 BLE 私有链路承载：
 *   - LE 2M PHY（空中速率翻倍，缩短单包占用）
 *   - SDK fast response 启用时最小间隔 1.25ms，否则 7.5ms，slave latency 0
 *   - 接收器提交 Write Command，模组提交 Notification（数据面无 ATT 应答往返）
 *   - 请求 MTU 128，通知/写命令扣除 3B ATT 头后最多 125B；本层帧限制为 67B
 *     （隧道头最多 3B + 64B 载荷），实际 MTU 仍由双方协商
 * 若后续拿到厂商 RF_PHY 私有 2.4G 库，只需替换本文件与 bridge_gatt_fr2012a
 * 的承载层，core/ 与 port_radio_* 接口不变。
 */
#define FR_LINK_ITVL_UNITS      6u      /* 7.5ms（BLE 规范下限） */
#define FR_LINK_ITVL_FAST       1u      /* 1.25ms：仅当厂商 double rate 可用 */
#define FR_LINK_ITVL_MAX_UNITS  3200u   /* 4s */
#define FR_LINK_TIMEOUT_UNITS   400u    /* 4s */
#define FR_LINK_ADV_ITVL        0x20u   /* 20ms */
#define FR_LINK_SCAN_ITVL       0x30u   /* 30ms */

/* 返回当前 SDK 能力对应的最小连接间隔，单位 1.25ms：fast response 为 1，否则为 6。 */
static uint16_t fr_itvl_min(void)
{
    return sdk_rf_fast_response_supported() ? FR_LINK_ITVL_FAST
                                            : FR_LINK_ITVL_UNITS;
}

/* 单活动链路状态机：radio 为逻辑模式，conidx 为当前 SDK 索引（FF 表示无连接）。
 * started 是期望运行态，pairing 是配对窗口，restart 是 poll 延迟重启请求；
 * connecting/cancel_connect 区分建链与主动取消，防止旧 CONN_END 被当成新失败。 */
static uint8_t  s_radio;
static uint8_t  s_conidx = FR_CONN_NONE;
static bool     s_started;
static bool     s_pairing;
static bool     s_restart;
static bool     s_connecting;
static bool     s_cancel_connect;
#if !BRIDGE_BOARD_IS_DONGLE
static bool     s_advertising;
static bool     s_adv_stopping;
#endif
/* 模组 advertising/adv_stopping 等待 ADV_END；retiring 等待旧 DISCONNECT。
 * stop 立即撤销 conidx，但旧 SDK 事件尚未排空，此时不得启动新链路。 */
static uint8_t  s_retiring = FR_CONN_NONE;
static uint8_t  s_profile = 1u;
#if !BRIDGE_BOARD_IS_DONGLE
static uint8_t  s_last_profile;
#endif
/* profile 为当前 BLE 槽号 1~4，last_profile 为最近成功持久化的槽（0 表示无）。
 * 诊断计数会按其整数宽度回绕；tx_ok 只计 SDK 提交，不代表空中送达。 */
static uint8_t  s_last_reason;
static uint16_t s_connected_count, s_disconnected_count;
static uint16_t s_tx_ok, s_tx_fail, s_rx_any, s_rx_bad, s_pair_ok;
static uint32_t s_notify_fail;
/* interval 为 GAP 确认的实际间隔，requested_interval 为用户请求，均为 1.25ms 单位；
 * requested_interval=0 表示使用当前芯片下限。私有对端地址只用于定向删绑定。 */
static uint16_t s_interval;
static uint16_t s_requested_interval;
static gap_mac_addr_t s_private_peer;
static bool s_private_peer_valid;

#if !BRIDGE_BOARD_IS_DONGLE
/* CFG/NAMES/RF24 占用 NV ID 1/2/3；ID 4 保存四槽身份，不复制 LTK/IRK。
 * identity 是可解析到的稳定身份（非临时 RPA），slot_valid 只是本层声明，
 * 使用前仍须在 SDK 的 8 条绑定记录中查到真实密钥。bond_pending 缓存成功事件，
 * 等 SDK 绑定区可读且 IRK 一致后，再写 NV 并向 core 确认成功。 */
#define FR_NV_PROFILES 4u
#define FR_BOND_COUNT  8u
static gap_mac_addr_t s_identity[4];
static uint8_t s_slot_valid[4];
static bool s_bond_pending;
static gap_sec_evt_bond_successful_t s_bond_success;

/* a/b 均为地址结构；同时比较地址类型与 6 字节地址，返回是否同一身份。 */
static bool fr_addr_equal(const gap_mac_addr_t *a, const gap_mac_addr_t *b)
{
    return a->addr_type == b->addr_type &&
           memcmp(a->addr.addr, b->addr.addr, 6u) == 0;
}

/* 按 identity 查 SDK 绑定；info 为输出/遍历暂存，返回 0~7 索引或 -1。
 * 不依赖未公开 bond_flag，要求身份匹配且 LTK 既非全零也非全 FF；
 * 返回索引只对当前绑定表有效，删除记录后不能复用缓存索引。 */
static int fr_bond_find(const gap_mac_addr_t *identity, gap_bond_info_t *info)
{
    for (uint8_t i = 0u; i < FR_BOND_COUNT; ++i) {
        memset(info, 0, sizeof(*info));
        gap_bond_manager_get_info(i, info);
        bool key_zero = true, key_erased = true;
        for (uint8_t k = 0u; k < 16u; ++k) {
            key_zero = key_zero && info->peer_ltk[k] == 0u;
            key_erased = key_erased && info->peer_ltk[k] == 0xFFu;
        }
        /* bond_flag有效值未公开：核对真实身份和非擦除LTK，不猜标志位。 */
        if (!key_zero && !key_erased && identity->addr_type <= 1u &&
            fr_addr_equal(&info->peer_idAddr, identity)) {
            return i;
        }
    }
    return -1;
}

/* 写 64B 身份记录到 NV ID 4，返回 port_nv_write 结果：
 * [0..2]=FR/版本1，[3]=最近槽；[4..35] 每槽 8B（有效位/类型/6B地址），
 * [36..61] 保留为零，[62..63] 为前 62B 的 CCITT CRC，小端存储。 */
static int fr_profiles_store(void)
{
    uint8_t blob[64] = {0};
    blob[0] = 0x46u; blob[1] = 0x52u; blob[2] = 1u;
    blob[3] = s_last_profile;
    for (uint8_t i = 0u; i < 4u; ++i) {
        uint8_t off = (uint8_t)(4u + i * 8u);
        blob[off] = s_slot_valid[i];
        blob[off + 1u] = s_identity[i].addr_type;
        memcpy(&blob[off + 2u], s_identity[i].addr.addr, 6u);
    }
    uint16_t crc = bridge_crc16_ccitt(blob, 62u);
    blob[62] = (uint8_t)crc; blob[63] = (uint8_t)(crc >> 8);
    return port_nv_write(FR_NV_PROFILES, blob, sizeof(blob));
}

/* 启动时读取四槽身份；读失败、签名/版本/CRC 不符则保留初始空槽。
 * 最近槽只接受 0~4，有效槽要求标志为 1 且地址类型为 public/random identity。 */
static void fr_profiles_load(void)
{
    uint8_t blob[64];
    if (port_nv_read(FR_NV_PROFILES, blob, sizeof(blob)) != BRIDGE_OK ||
        blob[0] != 0x46u || blob[1] != 0x52u || blob[2] != 1u ||
        bridge_crc16_ccitt(blob, 62u) != (uint16_t)(blob[62] | ((uint16_t)blob[63] << 8))) {
        return;
    }
    s_last_profile = blob[3] <= 4u ? blob[3] : 0u;
    for (uint8_t i = 0u; i < 4u; ++i) {
        uint8_t off = (uint8_t)(4u + i * 8u);
        s_slot_valid[i] = blob[off] == 1u && blob[off + 1u] <= 1u;
        s_identity[i].addr_type = blob[off + 1u];
        memcpy(s_identity[i].addr.addr, &blob[off + 2u], 6u);
    }
}
#endif

#if BRIDGE_BOARD_IS_DONGLE
/* 接收器扫描节流时间（毫秒）；client_id 是 SDK 注册 ID，属性下标不是 ATT 句柄。
 * 客户端表 0=FFF1 下行写，1=FFF2 上行通知。 */
static uint32_t s_last_scan_ms;
static uint8_t  s_client_id;
static const uint8_t s_bridge_svc_uuid[2] = {
    LO_UINT16(BRIDGE_GATT_SVC_UUID), HI_UINT16(BRIDGE_GATT_SVC_UUID)
};
static const gatt_uuid_t s_client_att_tb[2] = {
    { UUID_SIZE_2, UUID16_ARR(BRIDGE_GATT_RX_UUID) },
    { UUID_SIZE_2, UUID16_ARR(BRIDGE_GATT_TX_UUID) },
};
#else
/* 模组广播名暂存，额外 1B 存 NUL，供广告启动日志；重建时来源为配置名称。 */
static uint8_t  s_adv_name[BRIDGE_NAME_MAX + 1u];
#endif

/* ============================ 公共工具 ============================ */

/* 查询活动 LL 连接，不包含 GATT 订阅或绑定持久化就绪判据。 */
bool bridge_fr_ble_is_connected(void)
{
    return (s_conidx != FR_CONN_NONE);
}

/* conidx 为刚建立的 SDK 连接索引；请求用户间隔或芯片下限、latency 0、2M PHY。
 * 主/从两侧都主动调优；间隔单位 1.25ms，监督超时单位 10ms（400=4s）。
 * 下限在 fast response 下为 1.25ms，否则为 7.5ms；这里仅请求，实际值等 GAP 更新。 */
static void fr_link_tune(uint8_t conidx)
{
    uint16_t itvl = s_requested_interval ? s_requested_interval : fr_itvl_min();

    gap_conn_param_update(conidx, itvl, itvl, 0u, FR_LINK_TIMEOUT_UNITS);
    /* SDK v2.2 追加 coded_rate 参数（非 Coded PHY 传 0） */
    gap_conn_phy_update(conidx, GAP_PHY_2MBPS, GAP_PHY_2MBPS, 0u);
}

#if !BRIDGE_BOARD_IS_DONGLE

/* HOGP 报表索引（与 hid_service.c 的 hid_rpt_info[] 对应） */
#define FR_RPT_MOUSE      0u
#define FR_RPT_CONSUMER   1u
#define FR_RPT_KEYBOARD   2u
#define FR_RPT_SYSTEM     4u

/* 从配置重建 31B legacy 广播：Flags + 模式服务 UUID + 最多 20B 名称。
 * HOGP 模式同时声明 1812/FFF0，私有模式仅 FFF0；名称来源仍为配置。 */
static void fr_adv_update(void)
{
    uint8_t  adv[31];
    uint8_t  i = 0u;
    const char *name = bridge_cfg_ble_name();
    uint8_t  nlen = bridge_cfg_ble_name_len();

    if (nlen > 20u) {
        nlen = 20u;
    }

    adv[i++] = 2u;                  /* Flags */
    adv[i++] = 0x01;
    adv[i++] = 0x06;                /* LE General Discoverable + BR/EDR Not Supported */

    if (s_radio == BRIDGE_RADIO_2G4) {
        /* 2.4G 私有链路：只广播桥服务，避免手机/PC 把它当 HOGP 键盘抢连 */
        adv[i++] = 3u;
        adv[i++] = GAP_ADVTYPE_16BIT_COMPLETE;
        adv[i++] = LO_UINT16(BRIDGE_GATT_SVC_UUID);
        adv[i++] = HI_UINT16(BRIDGE_GATT_SVC_UUID);
    } else {
        /* BLE 模式：HOGP(0x1812) + 私有桥服务(0xFFF0) */
        adv[i++] = 5u;
        adv[i++] = GAP_ADVTYPE_16BIT_COMPLETE;
        adv[i++] = LO_UINT16(0x1812u);
        adv[i++] = HI_UINT16(0x1812u);
        adv[i++] = LO_UINT16(BRIDGE_GATT_SVC_UUID);
        adv[i++] = HI_UINT16(BRIDGE_GATT_SVC_UUID);
    }

    adv[i++] = (uint8_t)(nlen + 1u);
    adv[i++] = GAP_ADVTYPE_LOCAL_NAME_COMPLETE;
    memcpy(&adv[i], name, nlen);
    i = (uint8_t)(i + nlen);

    gap_set_advertising_data(adv, i);

    memcpy(s_adv_name, name, nlen);
    s_adv_name[nlen] = 0u;
}

/* 空闲且无退役链路时启动 20ms 广播（0.625ms 单位的 0x20）。
 * 普通 BLE 重连只允许当前有效槽的身份白名单，随机身份同时装载 IRK 解析表；
 * 空槽/丢失 SDK 密钥不自动接受陌生主机，须显式配对。私有/配对窗口不设白名单。 */
static void fr_adv_start(void)
{
    gap_adv_param_t param;

    if (!s_started || s_retiring != FR_CONN_NONE || s_conidx != FR_CONN_NONE) {
        return;
    }
    gap_rmv_wl(NULL, 0u);
    if (s_radio == BRIDGE_RADIO_BLE && !s_pairing) {
        gap_bond_info_t bond;
        if (!s_slot_valid[s_profile - 1u] ||
            fr_bond_find(&s_identity[s_profile - 1u], &bond) < 0) {
            return; /* 空槽或失效绑定只能在配对窗口接受新主机。 */
        }
        gap_set_wl(&bond.peer_idAddr, 1u);
        if (bond.peer_idAddr.addr_type == 1u) {
            gap_ral_t ral;
            ral.addr = bond.peer_idAddr;
            memcpy(ral.peer_irk, bond.peer_irk, sizeof(ral.peer_irk));
            gap_set_ral(&ral, 1u);
        }
    }
    memset(&param, 0, sizeof(param));
    param.adv_mode       = GAP_ADV_MODE_UNDIRECT;
    param.adv_addr_type  = GAP_ADDR_TYPE_PUBLIC;
    param.phy_mode       = GAP_PHY_1MBPS;
    param.adv_intv_min   = FR_LINK_ADV_ITVL;
    param.adv_intv_max   = FR_LINK_ADV_ITVL;
    param.adv_chnl_map   = GAP_ADV_CHAN_ALL;
    param.adv_filt_policy = (s_radio == BRIDGE_RADIO_BLE && !s_pairing)
                         ? GAP_ADV_ALLOW_SCAN_WLST_CON_WLST : GAP_ADV_ALLOW_SCAN_ANY_CON_ANY;
    param.disc_mode      = s_pairing ? GAP_ADV_DISC_MODE_GEN_DISC : GAP_ADV_DISC_MODE_NON_DISC;

    gap_set_advertising_param(&param);
    gap_start_advertising(0);
    s_advertising = true;
    LOG_I(BRIDGE_MOD_BLE, "adv start name=%s", s_adv_name);
}

#endif /* !BRIDGE_BOARD_IS_DONGLE */

#if BRIDGE_BOARD_IS_DONGLE

/* 接收器启动连续 1M PHY 扫描，间隔=窗口=30ms（0.625ms 单位），不去重。
 * 记录毫秒时间，供未建链时每秒重新提交扫描；调用者负责运行/退役状态判定。 */
static void fr_scan_start(void)
{
    gap_scan_param_t param;

    memset(&param, 0, sizeof(param));
    param.scan_mode   = GAP_SCAN_MODE_GEN_DISC;
    param.dup_filt_pol = 0;
    param.phy_mode    = GAP_PHY_1MBPS;
    param.scan_intv   = FR_LINK_SCAN_ITVL;
    param.scan_window = FR_LINK_SCAN_ITVL;
    param.duration    = 0;          /* 持续扫描 */

    gap_start_scan(&param);
    s_last_scan_ms = port_millis();
    LOG_I(BRIDGE_MOD_BLE, "scan start");
}

/* rpt 为 SDK 广播报告；按 AD 长度安全遍历完整/不完整 16 位 UUID 列表。
 * 返回是否含小端 FFF0，遇截断/非法长度停止，不以名称或 RSSI 判定对端身份。 */
static bool fr_adv_is_bridge(const gap_evt_adv_report_t *rpt)
{
    uint16_t i = 0u;

    while ((uint16_t)(i + 1u) < rpt->length) {
        uint8_t len = rpt->data[i];

        if (len < 1u || (uint16_t)(len + 1u) > (uint16_t)(rpt->length - i)) {
            break;
        }
        if ((rpt->data[i + 1u] == GAP_ADVTYPE_16BIT_COMPLETE) ||
            (rpt->data[i + 1u] == GAP_ADVTYPE_16BIT_MORE)) {
            for (uint16_t k = i + 2u; k + 1u < i + 1u + len; k += 2u) {
                if ((rpt->data[k] == LO_UINT16(BRIDGE_GATT_SVC_UUID)) &&
                    (rpt->data[k + 1u] == HI_UINT16(BRIDGE_GATT_SVC_UUID))) {
                    return true;
                }
            }
        }
        i = (uint16_t)(i + 1u + len);
    }
    return false;
}

/* 服务发现后等待 FFF2 CCCD 写请求完成，不能把 LL 连上视作私有配对成功。 */
static bool s_cccd_pending;

/* data/len 是已封包的下行帧及字节数；以客户端属性 0（FFF1）发 Write Command。
 * 无连接/空输入返回 STATE，否则 OK 仅表示交给 SDK（void API），非对端接收确认。 */
static int fr_link_write(const uint8_t *data, uint8_t len)
{
    gatt_client_write_t wr;

    if ((s_conidx == FR_CONN_NONE) || data == NULL || len == 0u) {
        return BRIDGE_ERR_STATE;
    }
    wr.conidx    = s_conidx;
    wr.client_id = s_client_id;
    wr.att_idx   = 0u;              /* 0xFFF1（RX，写） */
    wr.p_data    = (uint8_t *)data;
    wr.data_len  = len;
    gatt_client_write_cmd(wr);
    return BRIDGE_OK;
}

/* msg 为接收器客户端事件：当前链路通知转交 port，服务发现后订阅 TX CCCD，
 * 等 WRITE_REQ 成功再上报私有 ready；发现/订阅失败只在配对窗口报失败。
 * 退役/非当前链路的数据与成功事件不参与新会话；无读响应数据，返回 0。 */
static uint16_t fr_central_gatt_msg(gatt_msg_t *msg)
{
    switch (msg->msg_evt) {
    case GATTC_MSG_NTF_REQ:
        if (s_started && s_retiring == FR_CONN_NONE && msg->conn_idx == s_conidx) {
            if (msg->param.msg.msg_len == 0u || msg->param.msg.msg_len > 67u) {
                ++s_rx_bad;
                break;
            }
            ++s_rx_any;
            bridge_fr2012a_link_rx(msg->param.msg.p_msg_data,
                                   (uint8_t)msg->param.msg.msg_len);
        }
        break;

    case GATTC_MSG_CMP_EVT:
        if (s_started && s_retiring == FR_CONN_NONE && msg->conn_idx == s_conidx &&
            msg->param.op.operation == GATT_OP_PEER_SVC_REGISTERED && msg->param.op.status == 0u) {
            gatt_client_enable_ntf_t en;

            en.conidx    = msg->conn_idx;
            en.client_id = s_client_id;
            en.att_idx   = 1u;      /* 0xFFF2（TX，通知） */
            s_cccd_pending = true;
            gatt_client_enable_ntf(en);
            LOG_I(BRIDGE_MOD_BLE, "bridge svc discovered, CCCD pending");
        } else if (s_started && s_retiring == FR_CONN_NONE && msg->conn_idx == s_conidx &&
                   s_cccd_pending && msg->param.op.operation == GATT_OP_WRITE_REQ) {
            s_cccd_pending = false;
            if (msg->param.op.status == GATT_RES_NO_ERR) {
                bridge_fr_ble_private_ready(msg->conn_idx);
            } else if (s_pairing) {
                s_pairing = false;
                bridge_fr2012a_radio_evt(BRIDGE_RADIO_EVT_PAIR_FAILED);
            }
        } else if (s_pairing && msg->conn_idx == s_conidx &&
                   msg->param.op.operation == GATT_OP_PEER_SVC_REGISTERED &&
                   msg->param.op.status != GATT_RES_NO_ERR) {
            s_pairing = false;
            bridge_fr2012a_radio_evt(BRIDGE_RADIO_EVT_PAIR_FAILED);
        }
        break;

    case GATTC_MSG_LINK_LOST:
        if (msg->conn_idx == s_conidx) { bridge_gatt_set_link(msg->conn_idx, false); }
        break;

    default:
        break;
    }
    return 0;
}

#endif /* BRIDGE_BOARD_IS_DONGLE */

/* ============================ GAP 事件 ============================ */

/* peer 为 SDK 主/从连接参数，间隔单位 1.25ms。
 * stop/restart 期间迟到的 CONNECT 立即退役断开；正常链路建立后清 GATT 订阅并调优。
 * 普通 BLE 非配对可报告 LL CONNECTED，私有链路必须另等 CCCD，配对必须等绑定确认。 */
static void fr_connected(conn_peer_param_t *peer)
{
    s_connecting = false;
    if (!s_started || s_retiring != FR_CONN_NONE || s_restart) {
        s_retiring = peer->conidx;
        gap_disconnect_req(peer->conidx);
        return;
    }
#if !BRIDGE_BOARD_IS_DONGLE
    s_advertising = false;
#endif
    s_conidx = peer->conidx;
    s_interval = peer->con_interval;
    if (s_radio == BRIDGE_RADIO_2G4) {
        s_private_peer.addr = peer->peer_addr;
        s_private_peer.addr_type = peer->addr_type;
        s_private_peer_valid = true;
    }
    ++s_connected_count;
    bridge_gatt_set_link(s_conidx, true);
    fr_link_tune(s_conidx);
    bridge_fr2012a_set_connected(true);
    if (!s_pairing && s_radio == BRIDGE_RADIO_BLE) {
        bridge_fr2012a_radio_evt(BRIDGE_RADIO_EVT_CONNECTED);
    }
}

/* SDK GAP 回调：只推进链路/安全状态，重启动作主要延后到 poll。
 * evt 的 union 成员仅在对应 type 下有效；异步旧链路事件按 retiring/conidx 隔离。 */
static void fr_gap_evt_cb(gap_event_t *evt)
{
    switch (evt->type) {
    /* 本地服务注册结束，仅记录；射频启动仍由 start/poll 驱动。 */
    case GAP_EVT_ALL_SVC_ADDED:
        LOG_I(BRIDGE_MOD_BLE, "all svc added");
        break;

#if !BRIDGE_BOARD_IS_DONGLE
    /* 模组作为外设接受连接；共用建立流程处理迟到连接。 */
    case GAP_EVT_SLAVE_CONNECT:
        fr_connected(&evt->param.slave_connect);
        break;
#else
    /* 仅空闲运行态识别 FFF0；找到即停扫描，以芯片下限/latency 0 建链。 */
    case GAP_EVT_ADV_REPORT:
        if (!s_started || s_restart || s_connecting || s_retiring != FR_CONN_NONE || (s_conidx != FR_CONN_NONE)) {
            break;
        }
        if (fr_adv_is_bridge(evt->param.adv_rpt)) {
            uint16_t itvl = fr_itvl_min();

            gap_stop_scan();
            s_connecting = true;
            gap_start_conn(&evt->param.adv_rpt->src_addr.addr,
                           evt->param.adv_rpt->src_addr.addr_type,
                           itvl, itvl, 0u, FR_LINK_TIMEOUT_UNITS);
            LOG_I(BRIDGE_MOD_BLE, "bridge peer found, connecting");
        }
        break;

    /* 接收器 LL 连上后交换 MTU、发现 FFF0；真正数据就绪等客户端 CCCD 写完成。 */
    case GAP_EVT_MASTER_CONNECT:
        fr_connected(&evt->param.master_connect);
        if (s_conidx == FR_CONN_NONE) {
            break;
        }
        gatt_mtu_exchange_req(s_conidx);
        gatt_discovery_peer_svc(s_client_id, s_conidx, 2u,
                                (uint8_t *)s_bridge_svc_uuid);
        LOG_I(BRIDGE_MOD_BLE, "connected conidx=%u", (unsigned)s_conidx);
        break;
#endif

    /* 退役连接只释放屏障并请求重启；陌生索引忽略，当前链路才清状态/上报。
     * 当前配对中的断链报失败；接收器下轮重扫，模组按当前槽白名单恢复广播。 */
    case GAP_EVT_DISCONNECT:
        if (evt->param.disconnect.conidx == s_retiring) {
            s_last_reason = evt->param.disconnect.reason;
            ++s_disconnected_count;
            s_retiring = FR_CONN_NONE;
            s_restart = s_started;
            break;
        }
        if (evt->param.disconnect.conidx != s_conidx) {
            break;
        }
        s_last_reason = evt->param.disconnect.reason;
        ++s_disconnected_count;
#if !BRIDGE_BOARD_IS_DONGLE
        s_bond_pending = false;
#endif
        if (s_pairing) {
            s_pairing = false;
            bridge_fr2012a_radio_evt(BRIDGE_RADIO_EVT_PAIR_FAILED);
        }
        if (evt->param.disconnect.conidx == s_conidx) {
            s_conidx = FR_CONN_NONE;
            bridge_gatt_set_link(evt->param.disconnect.conidx, false);
            bridge_fr2012a_set_connected(false);
            bridge_fr2012a_radio_evt(BRIDGE_RADIO_EVT_DISCONNECTED);
            LOG_I(BRIDGE_MOD_BLE, "disconnect reason=0x%02x",
                  (unsigned)evt->param.disconnect.reason);
        }
#if BRIDGE_BOARD_IS_DONGLE
        if (s_started) {
            s_last_scan_ms = port_millis() - 1000u;  /* 下一轮 poll 立即重扫 */
        }
#else
        /* 模组侧：断链后立刻恢复可发现/可连接（主机掉线后自动回连） */
        if (s_started) {
            fr_adv_start();
        }
#endif
        break;

#if !BRIDGE_BOARD_IS_DONGLE
    /* ADV_END 释放停止广播屏障，避免改名/切槽时新旧广播并存。 */
    case GAP_EVT_ADV_END:
        s_advertising = false;
        s_adv_stopping = false;
        break;
#endif

    /* 建链结束释放 connecting；主动取消只恢复运行态，不算新配对失败。 */
    case GAP_EVT_CONN_END:
        s_connecting = false;
        if (s_cancel_connect) {
            s_cancel_connect = false;
            s_restart = s_started;
            break;
        }
        if (s_started) {
            s_restart = true;
        }
        if (s_pairing) {
            s_pairing = false;
            bridge_fr2012a_radio_evt(BRIDGE_RADIO_EVT_PAIR_FAILED);
        }
        break;

    /* 只采纳当前连接协商后的实际间隔（1.25ms 单位），不改用户请求。 */
    case GAP_EVT_LINK_PARAM_UPDATE:
        if (evt->param.link_update.conidx == s_conidx) {
            s_interval = evt->param.link_update.con_interval;
        }
        break;

    /* 仅当前 BLE 配对窗口接受安全请求，双方请求身份密钥分发；私有链路拒绝此入口。 */
    case GAP_SEC_EVT_BOND_START:
        gap_pairing_rsp_v2(evt->param.bond_start_conidx,
                          s_started && s_radio == BRIDGE_RADIO_BLE &&
                          s_retiring == FR_CONN_NONE && s_pairing &&
                          evt->param.bond_start_conidx == s_conidx,
                          GAP_SEC_KEY_KDIST_IDKEY, GAP_SEC_KEY_KDIST_IDKEY);
        break;

    /* 私有模式更新稳定对端身份供解绑；模组 BLE 缓存安全成功信息，
     * 不能在事件到达时就认定 SDK 密钥已写好，须 poll 比对身份/IRK 后持久化槽。 */
    case GAP_SEC_EVT_BOND_SUCCESS_INFO:
        if (s_started && s_radio == BRIDGE_RADIO_2G4 && s_retiring == FR_CONN_NONE &&
            evt->param.bond_successful.conidx == s_conidx) {
            s_private_peer = evt->param.bond_successful.perr_iaddr;
            s_private_peer_valid = true;
        }
#if !BRIDGE_BOARD_IS_DONGLE
        if (s_started && s_pairing && s_radio == BRIDGE_RADIO_BLE &&
            s_retiring == FR_CONN_NONE && evt->param.bond_successful.conidx == s_conidx) {
            s_bond_success = evt->param.bond_successful;
            s_bond_pending = true; /* 等SDK绑定区实际含有该身份和IRK后才确认成功。 */
        }
#endif
        break;

    /* 只让当前窗口的失败结束配对，清待确认绑定，不擦已有槽。 */
    case GAP_SEC_EVT_BOND_FAIL:
        if (s_pairing && evt->param.bond_fail.conidx == s_conidx) {
            s_pairing = false;
#if !BRIDGE_BOARD_IS_DONGLE
            s_bond_pending = false;
#endif
            bridge_fr2012a_radio_evt(BRIDGE_RADIO_EVT_PAIR_FAILED);
        }
        break;

    /* MTU 为协商后的 ATT 字节上限；这里只记录，不等于私有服务已订阅。 */
    case GAP_EVT_MTU:
        LOG_I(BRIDGE_MOD_BLE, "mtu=%u", (unsigned)evt->param.mtu.value);
        break;

    default:
        break;
    }
}

/* ============================ 对外接口 ============================ */

/* 栈就绪后初始化安全与 GATT 角色：无输入输出、无 MITM 的安全连接绑定，
 * 由本层响应配对请求；请求 MTU 128，模组加载身份槽并注册 HOGP，接收器注册客户端。 */
void bridge_fr_ble_init(void)
{
    gap_security_param_t sec;
    const char *name = bridge_cfg_ble_name();
    uint8_t     nlen = bridge_cfg_ble_name_len();

    gap_set_cb_func(fr_gap_evt_cb);

    memset(&sec, 0, sizeof(sec));
    sec.mitm           = false;
    sec.ble_secure_conn = true;
    sec.io_cap         = GAP_IO_CAP_NO_INPUT_NO_OUTPUT;
    sec.pair_init_mode = GAP_PAIRING_MODE_WAIT_FOR_REQ;
    sec.bond_auth      = true;
    sec.password       = 0u;
    gap_security_param_init(&sec);
    gap_user_pairing_rsp_enable(true);

    gap_dev_name_set((uint8_t *)name, nlen);
    gap_set_mtu(128u);

#if !BRIDGE_BOARD_IS_DONGLE
    fr_profiles_load();
    s_profile = bridge_cfg_get()->ble_profile;
    if (s_profile < 1u || s_profile > 4u) { s_profile = 1u; }
    hid_gatt_add_service();
#else
    {
        gatt_client_t client;

        client.p_att_tb           = s_client_att_tb;
        client.att_nb             = 2u;
        client.att_tb_initialized = 0u;
        client.gatt_msg_handler   = fr_central_gatt_msg;
        s_client_id               = gatt_add_client(&client);
    }
#endif
    LOG_I(BRIDGE_MOD_BLE, "init name=%s", name);
}

/* radio 为 BLE/2G4，返回 OK 或 PARAM；切换时先 stop，poll 等旧事件排空后启动。 */
int bridge_fr_ble_start(uint8_t radio)
{
    if ((radio != BRIDGE_RADIO_BLE) && (radio != BRIDGE_RADIO_2G4)) {
        return BRIDGE_ERR_PARAM;
    }

    if (s_started || s_conidx != FR_CONN_NONE || s_connecting) {
        bridge_fr_ble_stop();
    }
    s_radio   = radio;
    s_started = true;
    s_restart = true; /* 等旧断链/连接结束事件排空后由poll恢复。 */
    return BRIDGE_OK;
}

/* 立即撤销运行/配对/上层连接态，再异步停扫描/连接/广播并断开当前连接。
 * retiring、cancel_connect、adv_stopping 保留到 SDK 对应结束事件，阻止过早重连。 */
void bridge_fr_ble_stop(void)
{
    s_started = false;
    s_pairing = false;
    s_restart = false;
#if !BRIDGE_BOARD_IS_DONGLE
    s_bond_pending = false;
#endif
#if BRIDGE_BOARD_IS_DONGLE
    s_cccd_pending = false;
    gap_stop_scan();
    if (s_connecting) { s_cancel_connect = true; gap_stop_conn(); }
#else
    s_adv_stopping = s_advertising;
    gap_stop_advertising();
#endif
    if (s_conidx != FR_CONN_NONE) {
        s_retiring = s_conidx;
        bridge_gatt_set_link(s_conidx, false);
        gap_disconnect_req(s_conidx);
    }
    s_conidx  = FR_CONN_NONE;
    bridge_fr2012a_set_connected(false);
    LOG_I(BRIDGE_MOD_BLE, "radio stopped");
}

/* payload/len 为裸 HID 及字节数；认可键盘/鼠标/消费/系统/NKRO 长度。
 * 私有帧 [F0,00,HID...] 不加 Report ID，由接收端按长度分派；返回 PARAM 或发送结果。 */
static int fr_private_hid_send(const uint8_t *payload, uint8_t len)
{
    uint8_t frame[BRIDGE_REPORT_NKRO_LEN + 2u];
    if (len != BRIDGE_REPORT_KEYBOARD_LEN && len != BRIDGE_REPORT_MOUSE_LEN &&
        len != BRIDGE_REPORT_CONSUMER_LEN && len != BRIDGE_REPORT_SYSTEM_LEN &&
        len != BRIDGE_REPORT_NKRO_LEN) { return BRIDGE_ERR_PARAM; }
    frame[0] = 0xF0u;
    frame[1] = 0u; /* 私有上行HID类型，和CFG/TUNNEL互斥；保留全部NKRO字节。 */
    memcpy(frame + 2u, payload, len);
    return bridge_fr_ble_control_send(frame, (uint8_t)(len + 2u));
}

/* 裸 HID 出站：私有模式统一 F0/00 封包；模组 BLE 按长度映射 HOGP 索引。
 * HOGP 本表不支持 NKRO；返回 PARAM/STATE/UNSUPPORTED 或通知提交结果，并记提交计数。 */
int bridge_fr_ble_send(const uint8_t *payload, uint8_t len)
{
    if (payload == NULL || len == 0u) {
        return BRIDGE_ERR_PARAM;
    }
    if (s_conidx == FR_CONN_NONE) {
        return BRIDGE_ERR_STATE;
    }

#if BRIDGE_BOARD_IS_DONGLE
    return fr_private_hid_send(payload, len);
#else
    /* 私有桥链路（接收器）与 HOGP 直连主机的报表分派 */
    if (s_radio == BRIDGE_RADIO_2G4) {
        return fr_private_hid_send(payload, len);
    }

    uint8_t report;
    switch (len) {
    case BRIDGE_REPORT_KEYBOARD_LEN: report = FR_RPT_KEYBOARD; break;
    case BRIDGE_REPORT_CONSUMER_LEN: report = FR_RPT_CONSUMER; break;
    case BRIDGE_REPORT_MOUSE_LEN: report = FR_RPT_MOUSE; break;
    case BRIDGE_REPORT_SYSTEM_LEN: report = FR_RPT_SYSTEM; break;
    default: return BRIDGE_ERR_UNSUPPORTED;
    }
    int rc = hid_gatt_report_send(s_conidx, report, (uint8_t *)payload, len);
    if (rc == BRIDGE_OK) { ++s_tx_ok; } else { ++s_tx_fail; }
    return rc;
#endif
}

/* leds 为原始 LED 位图；构造 [01,leds] 私有下行，返回 control_send 的提交结果。 */
int bridge_fr_ble_send_led(uint8_t leds)
{
    uint8_t frame[2];

    frame[0] = FR_LINK_DOWN_LED;
    frame[1] = leds;
    return bridge_fr_ble_control_send(frame, sizeof(frame));
}

/* state 为上层主机电源状态原值；构造 [02,state] 私有下行，返回发送结果。 */
int bridge_fr_ble_send_host_power(uint8_t state)
{
    uint8_t frame[2];

    frame[0] = FR_LINK_DOWN_HOST_PWR;
    frame[1] = state;
    return bridge_fr_ble_control_send(frame, sizeof(frame));
}

/* ms 为整数毫秒；乘 4/5 向下换算为 1.25ms 单位，夹到芯片下限~3200（4s）。
 * 未连接也保存请求，后续 fr_link_tune 使用；已连接时请求 min=max、latency 0。
 * 返回 OK 仅表示保存/请求，实际协商值由 GAP 更新；监督超时固定 4s，未随间隔调整。 */
int bridge_fr_ble_set_interval_ms(uint16_t ms)
{
    uint32_t units = ((uint32_t)ms * 4u) / 5u;

    if (units < fr_itvl_min()) {
        units = fr_itvl_min();
    }
    if (units > FR_LINK_ITVL_MAX_UNITS) {
        units = FR_LINK_ITVL_MAX_UNITS;
    }
    s_requested_interval = (uint16_t)units;
    if (s_conidx == FR_CONN_NONE) { return BRIDGE_OK; }
    gap_conn_param_update(s_conidx, (uint16_t)units, (uint16_t)units,
                          0u, FR_LINK_TIMEOUT_UNITS);
    return BRIDGE_OK;
}

/* 保留当前 radio，停止旧会话后异步重启配对窗口；不清已有身份/SDK 绑定。 */
void bridge_fr_ble_pair_start(void)
{
    uint8_t radio = s_radio;
    bridge_fr_ble_stop();
    s_radio = radio;
    s_started = true;
    s_pairing = true;
    s_restart = true;
}

/* radio 为 BLE/2G4；非当前窗口无操作，当前窗口停链并按原运行态恢复。
 * 返回 OK/PARAM 或 start 结果，不把主动停止当配对成功。 */
int bridge_fr_ble_pair_stop(uint8_t radio)
{
    if (radio != BRIDGE_RADIO_BLE && radio != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    if (radio != s_radio || !s_pairing) { return BRIDGE_OK; }
    bool resume = s_started;
    bridge_fr_ble_stop();
    if (resume) { return bridge_fr_ble_start(radio); }
    return BRIDGE_OK;
}

/* profile 为 1~4：模组 BLE 切槽后按身份白名单重连；2G4 不使用槽，仅启动。
 * 返回 OK/PARAM，接收器 BLE 槽接口返回 UNSUPPORTED；此处不写身份 NV。 */
int bridge_fr_ble_connect_profile(uint8_t radio, uint8_t profile)
{
    if (profile < 1u || profile > 4u) { return BRIDGE_ERR_PARAM; }
    if (radio != BRIDGE_RADIO_BLE) {
        return radio == BRIDGE_RADIO_2G4 ? bridge_fr_ble_start(radio) : BRIDGE_ERR_PARAM;
    }
#if BRIDGE_BOARD_IS_DONGLE
    return BRIDGE_ERR_UNSUPPORTED;
#else
    bridge_fr_ble_stop();
    s_profile = profile;
    return bridge_fr_ble_start(radio);
#endif
}

/* radio 指定逻辑链路，profile 为 1~4 或 FF（全部 BLE 槽）。
 * BLE 每次按身份重新查 SDK 索引后删密钥，清槽并持久化；当前/全部槽先停链。
 * 私有模式只删已知对端且未被 BLE 槽引用的密钥，再重启，不全局清 SDK 绑定。
 * 返回 PARAM/UNSUPPORTED/IO 或 NV/start 结果；SDK 删除与 NV 写入并非原子事务。 */
int bridge_fr_ble_unpair_profile(uint8_t radio, uint8_t profile)
{
    if (profile != 0xFFu && (profile < 1u || profile > 4u)) { return BRIDGE_ERR_PARAM; }
    if (radio == BRIDGE_RADIO_2G4) {
        bridge_fr_ble_stop();
        if (s_private_peer_valid) {
            for (uint8_t idx = 0u; idx < 8u; ++idx) {
                gap_bond_info_t bond;
                memset(&bond, 0, sizeof(bond));
                gap_bond_manager_get_info(idx, &bond);
                bool matches = (bond.peer_addr.addr_type == s_private_peer.addr_type &&
                    memcmp(bond.peer_addr.addr.addr, s_private_peer.addr.addr, 6u) == 0) ||
                    (bond.peer_idAddr.addr_type == s_private_peer.addr_type &&
                    memcmp(bond.peer_idAddr.addr.addr, s_private_peer.addr.addr, 6u) == 0);
                if (!matches) { continue; }
#if !BRIDGE_BOARD_IS_DONGLE
                /* 私有链路不能清掉任何BLE主机槽的密钥。 */
                bool shared = false;
                for (uint8_t i = 0u; i < 4u; ++i) {
                    shared = shared || (s_slot_valid[i] && fr_addr_equal(&s_identity[i], &bond.peer_idAddr));
                }
                if (shared) { continue; }
#endif
                if (!gap_bond_manager_delete_by_idx(idx)) { return BRIDGE_ERR_IO; }
                break;
            }
        }
        s_private_peer_valid = false;
        return bridge_fr_ble_start(radio);
    }
    if (radio != BRIDGE_RADIO_BLE) { return BRIDGE_ERR_PARAM; }
#if BRIDGE_BOARD_IS_DONGLE
    return BRIDGE_ERR_UNSUPPORTED;
#else
    if (profile == s_profile || profile == 0xFFu) { bridge_fr_ble_stop(); }
    for (uint8_t i = 0u; i < 4u; ++i) {
        if (profile != 0xFFu && profile != i + 1u) { continue; }
        if (s_slot_valid[i]) {
            gap_bond_info_t bond;
            int idx = fr_bond_find(&s_identity[i], &bond);
            if (idx >= 0 && !gap_bond_manager_delete_by_idx((uint8_t)idx)) {
                return BRIDGE_ERR_IO;
            }
        }
        s_slot_valid[i] = 0u;
        memset(&s_identity[i], 0, sizeof(s_identity[i]));
        if (s_last_profile == i + 1u) { s_last_profile = 0u; }
    }
    return fr_profiles_store();
#endif
}

/* 兼容入口：仅删当前 BLE 槽，内部错误由有返回值的 unpair_profile 接口提供。 */
void bridge_fr_ble_unpair(void)
{
    (void)bridge_fr_ble_unpair_profile(BRIDGE_RADIO_BLE, s_profile);
}

/* out 至少 5B：四槽有效标志必须同时有身份与 SDK 密钥，第五字节为有效最近槽号。
 * 返回 OK/PARAM/UNSUPPORTED（接收器）；不把仅有 NV 身份当成已绑定。 */
int bridge_fr_ble_slots(uint8_t out[5])
{
    if (out == NULL) { return BRIDGE_ERR_PARAM; }
    memset(out, 0, 5u);
#if BRIDGE_BOARD_IS_DONGLE
    return BRIDGE_ERR_UNSUPPORTED;
#else
    for (uint8_t i = 0u; i < 4u; ++i) {
        gap_bond_info_t bond;
        out[i] = s_slot_valid[i] && fr_bond_find(&s_identity[i], &bond) >= 0;
    }
    out[4] = s_last_profile != 0u && out[s_last_profile - 1u] ? s_last_profile : 0u;
    return BRIDGE_OK;
#endif
}

/* data/len 为已封装的私有帧（1~67B）：F0/00/HID，F0/CFG/配置帧，
 * 或 F0/TUNNEL/kind/载荷；LED/电源短帧使用独立 01/02 首字节。
 * 接收器写 FFF1，模组通知 FFF2；返回 PARAM/STATE 或提交结果并计数。
 * 模组必须收到 TX CCCD 订阅；SDK void 接口没有空中完成/忙状态可供确认。 */
int bridge_fr_ble_control_send(const uint8_t *data, uint8_t len)
{
    int rc;
    if (data == NULL || len == 0u || len > 67u) { return BRIDGE_ERR_PARAM; }
    if (!s_started || s_conidx == FR_CONN_NONE || s_retiring != FR_CONN_NONE) {
        ++s_tx_fail;
        return BRIDGE_ERR_STATE;
    }
#if BRIDGE_BOARD_IS_DONGLE
    rc = fr_link_write(data, len);
#else
    rc = bridge_gatt_notify(data, len);
#endif
    if (rc == BRIDGE_OK) { ++s_tx_ok; } else { ++s_tx_fail; }
    return rc;
}

/* out 至少 2B，将 value 编码为小端 16 位诊断字段。 */
static void fr_put16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)value; out[1] = (uint8_t)(value >> 8);
}

/* out 至少 24B，out_len 写 24；返回 OK/PARAM。
 * [0..2]启动/连接/当前槽绑定，[6..7]实际间隔整数 ms，[8..11]提交成功/失败，
 * [18..23]接收/配对成功/坏帧计数均为小端 uint16，未公开项保持零。 */
int bridge_fr_ble_radio_diag(uint8_t *out, uint8_t *out_len)
{
    if (out == NULL || out_len == NULL) { return BRIDGE_ERR_PARAM; }
    memset(out, 0, 24u);
    /* FR私有2G4复用BLE后端，initialized表示该共享后端已经启动。 */
    out[0] = s_started; out[1] = s_conidx != FR_CONN_NONE;
#if !BRIDGE_BOARD_IS_DONGLE
    gap_bond_info_t bond;
    out[2] = s_slot_valid[s_profile - 1u] && fr_bond_find(&s_identity[s_profile - 1u], &bond) >= 0;
#endif
    /* SDK无发送完成/队列/心跳接口，只报告实际提交计数，未知项保持0。 */
    fr_put16(out + 6u, (uint16_t)(((uint32_t)s_interval * 5u) / 4u));
    fr_put16(out + 8u, s_tx_ok); fr_put16(out + 10u, s_tx_fail);
    fr_put16(out + 18u, s_rx_any); fr_put16(out + 20u, s_pair_ok);
    fr_put16(out + 22u, s_rx_bad);
    *out_len = 24u;
    return BRIDGE_OK;
}

/* out 至少 32B，out_len 写 32；返回 OK/PARAM。
 * [0]注册结果，[1..8]未知句柄 FF，[9..10]报表/属性数，[14..17]通知失败小端32位，
 * [26..27]最近断链原因/角色，[28..31]连接/断开小端16位计数；未知项为零或 FF。 */
int bridge_fr_ble_hid_diag(uint8_t *out, uint8_t *out_len)
{
    if (out == NULL || out_len == NULL) { return BRIDGE_ERR_PARAM; }
    memset(out, 0, 32u);
    out[0] = 0xFFu;
    memset(out + 1u, 0xFF, 8u); /* SDK服务ID/属性下标不是ATT句柄，未知句柄用0xFFFF。 */
#if !BRIDGE_BOARD_IS_DONGLE
    out[0] = hid_gatt_registration_result();
    out[9] = HID_NUM_REPORTS; out[10] = HID_ATT_NB;
    s_notify_fail = hid_gatt_notify_failures();
#endif
    out[11] = 0xFFu;
    for (uint8_t i = 0u; i < 4u; ++i) { out[14u + i] = (uint8_t)(s_notify_fail >> (8u * i)); }
    out[26] = s_last_reason;
    out[27] = BRIDGE_BOARD_IS_DONGLE ? 0u : 1u;
    fr_put16(out + 28u, s_connected_count); fr_put16(out + 30u, s_disconnected_count);
    *out_len = 32u;
    return BRIDGE_OK;
}

/* name/len 为非 NUL 必需的名称字节串，截到配置上限，空输入忽略。
 * 更新 GAP 名称但不持久化；模组未连接时停广告，等 ADV_END 后从配置重建广播。 */
void bridge_fr_ble_set_name(const uint8_t *name, uint8_t len)
{
    uint8_t n = (len > BRIDGE_NAME_MAX) ? (uint8_t)BRIDGE_NAME_MAX : len;

    if (name == NULL || n == 0u) {
        return;
    }
    gap_dev_name_set((uint8_t *)name, n);

#if !BRIDGE_BOARD_IS_DONGLE
    memcpy(s_adv_name, name, n);
    s_adv_name[n] = 0u;
    if (s_started && s_conidx == FR_CONN_NONE) {
        s_adv_stopping = s_advertising;
        gap_stop_advertising();
        s_restart = true;
    }
#endif
}

/* conidx 为 TX CCCD 已成功启用的连接；仅当前运行中的非退役私有链路有效。
 * 配对窗口在此结束并报 PAIRED，否则报 CONNECTED；LL 连接不满足此边界。 */
void bridge_fr_ble_private_ready(uint8_t conidx)
{
    if (s_started && s_radio == BRIDGE_RADIO_2G4 &&
        s_retiring == FR_CONN_NONE && conidx == s_conidx) {
        if (s_pairing) {
            s_pairing = false;
            ++s_pair_ok;
            bridge_fr2012a_radio_evt(BRIDGE_RADIO_EVT_PAIRED);
        } else {
            bridge_fr2012a_radio_evt(BRIDGE_RADIO_EVT_CONNECTED);
        }
    }
}

/* 非阻塞主循环服务：只在退役连接、建链和停止广播屏障均释放后重启。
 * 接收器空闲时每秒重扫；模组安全成功后等待 SDK 身份/LTK/IRK 可读并匹配，
 * 同一身份只归属一槽，身份 NV 写失败恢复旧内存槽，再报配对失败（不回滚 SDK 密钥）。 */
void bridge_fr_ble_poll(void)
{
    if (s_started && s_restart && s_retiring == FR_CONN_NONE && !s_connecting
#if !BRIDGE_BOARD_IS_DONGLE
        && !s_adv_stopping
#endif
    ) {
        s_restart = false;
#if BRIDGE_BOARD_IS_DONGLE
        fr_scan_start();
#else
        fr_adv_update();
        fr_adv_start();
#endif
    }
#if BRIDGE_BOARD_IS_DONGLE
    if (s_started && !s_connecting && s_retiring == FR_CONN_NONE && (s_conidx == FR_CONN_NONE) &&
        ((port_millis() - s_last_scan_ms) >= 1000u)) {
        fr_scan_start();
    }
#else
    if (s_bond_pending && s_pairing && s_conidx == s_bond_success.conidx) {
        gap_bond_info_t bond;
        if (fr_bond_find(&s_bond_success.perr_iaddr, &bond) >= 0 &&
            memcmp(bond.peer_irk, s_bond_success.peer_irk, 16u) == 0) {
            s_bond_pending = false;
            gap_mac_addr_t old_identity[4];
            uint8_t old_valid[4];
            uint8_t old_last = s_last_profile;
            memcpy(old_identity, s_identity, sizeof(old_identity));
            memcpy(old_valid, s_slot_valid, sizeof(old_valid));
            /* 同一主机身份只归属一个槽；删除后SDK索引可能变化。 */
            for (uint8_t i = 0u; i < 4u; ++i) {
                if (fr_addr_equal(&s_identity[i], &bond.peer_idAddr)) { s_slot_valid[i] = 0u; }
            }
            s_identity[s_profile - 1u] = bond.peer_idAddr;
            s_slot_valid[s_profile - 1u] = 1u;
            s_last_profile = s_profile;
            int rc = fr_profiles_store();
            s_pairing = false;
            if (rc == BRIDGE_OK) { ++s_pair_ok; }
            else {
                memcpy(s_identity, old_identity, sizeof(old_identity));
                memcpy(s_slot_valid, old_valid, sizeof(old_valid));
                s_last_profile = old_last;
            }
            bridge_fr2012a_radio_evt(rc == BRIDGE_OK ? BRIDGE_RADIO_EVT_PAIRED : BRIDGE_RADIO_EVT_PAIR_FAILED);
        }
    }
#endif
}

/* ============================ HID 报表 → core ============================ */

#if !BRIDGE_BOARD_IS_DONGLE
/* 覆盖 hid_service.c 弱回调：leds 为 Output Report 首字节 LED 位图，
 * 以 1B HID 输入转交 port/core，不把 LED 写入当通知订阅。 */
void bridge_fr_hid_out_report(uint8_t leds)
{
    bridge_fr2012a_hid_in(&leds, 1u);
}
#endif
