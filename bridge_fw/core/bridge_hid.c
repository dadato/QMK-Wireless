/* HID 辅助层：断链/切模式时向主机做全键释放
 *
 * 仅接收器存在：键盘侧 UART 数据面已移除，本层不再承担“把 SK32 的 HID 报文
 * 转发到射频”的职责，也不再做报文去重（原 ERR_DUP 语义会让调用方无法区分
 * “重复”与“失败”）。报文方向只剩 2.4G → USB（见 port/fr2012a/bridge_ble_fr2012a.c）。
 */
#include "bridge_hid.h"
#include "bridge_port.h"

void bridge_hid_init(void)
{
    /* 无本地状态；保留初始化钩子以固定上电调用顺序 */
}

/* 全键释放：把各 HID 报表类型的全 0 状态推给 USB 主机。
 * 用于断链、切模式、USB 复位、SRRC 测试退出等路径，防止主机侧卡键。 */
int bridge_hid_release_all(void)
{
    port_hid_release_all();
    return BRIDGE_OK;
}
