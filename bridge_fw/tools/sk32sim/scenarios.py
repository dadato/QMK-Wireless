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
