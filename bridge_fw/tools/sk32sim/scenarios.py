"""硬件冒烟只查询状态，不改变绑定/Flash或发送按键。"""
from . import proto

def smoke(client):
    status = client.get_status()
    checks = (status["mode"] in proto.MODE_NAMES, 0 <= status["channel"] < 3,
              0 <= status["battery"] <= 100 or status["battery"] == 0xFF)
    for name, ok in zip(("模式", "BLE槽", "电量"), checks):
        print(f"{'PASS' if ok else 'FAIL'} {name}")
    print(status)
    print("此测试仅覆盖UART状态查询，不证明BLE、VIA或USB实机通过。")
    return sum(not ok for ok in checks)


def mode_switch_channel(client, target=1):
    """回归：模式切换触发软复位，复位窗口内紧跟的 SET_CHANNEL 必须最终生效。

    模组在复位前会回 LINK_UNAVAILABLE，客户端必须靠重试穿过黑窗；
    旧固件会静默吞掉这一帧（无 ACK 也不生效），这正是本次修复的缺陷。
    """
    fails = 0
    for round_no in range(2):
        client.set_mode(proto.MODE_DONGLE)
        client.set_mode(proto.MODE_BLE)
        try:
            client.set_channel(target)
        except Exception as exc:
            print(f"FAIL 第{round_no}轮 set_channel 异常 {type(exc).__name__}: {exc}")
            fails += 1
            continue
        status = client.get_status()
        ok = status["channel"] == target
        print(f"{'PASS' if ok else 'FAIL'} 第{round_no}轮 模式切换后立即切槽 "
              f"→ channel={status['channel']} link={status['link_state']}")
        fails += not ok
        client.set_channel(0)
    client.set_mode(proto.MODE_DONGLE)
    return fails
