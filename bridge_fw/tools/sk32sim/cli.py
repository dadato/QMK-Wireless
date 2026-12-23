"""FR2012新UART命令行入口。"""
import argparse
import time
from . import proto, scenarios
from .client import BridgeClient
from .link import BridgeLink, SerialTransport


def main():
    parser = argparse.ArgumentParser(description="FR2012 UART 921600 8N1 PA0 RX / PA1 TX（与ROM烧录共用）")
    parser.add_argument("--port")
    parser.add_argument("--baud", type=int, default=921600)
    sub = parser.add_subparsers(dest="action", required=True)
    sub.add_parser("list")
    sub.add_parser("info")
    sub.add_parser("monitor")
    run = sub.add_parser("run")
    run.add_argument("scenario", choices=["smoke", "mode_switch_channel"])
    cmd = sub.add_parser("cmd")
    cmd.add_argument("name", choices=["get_status", "set_mode", "set_channel", "reconnect", "pair", "clear_bonding", "reset", "set_offline", "set_battery", "config_battery_sample", "set_battery_source", "get_battery_voltage", "get_build_time", "set_name", "set_usb_name", "set_usb_ids", "set_usb_manufacturer", "set_usb_auto_sync", "set_ble_ids", "set_ble_battery_report", "factory_reset", "set_ble_manufacturer", "set_ble_product_name", "rf_test_start", "rf_test_stop", "get_rf_test_status"])
    cmd.add_argument("params", nargs="*")
    raw = sub.add_parser("raw")
    raw.add_argument("hex")
    hid = sub.add_parser("hid")
    hid.add_argument("rid", type=int)
    hid.add_argument("hex")
    args = parser.parse_args()
    if args.action == "list":
        from serial.tools.list_ports import comports
        for port in comports():
            print(port.device, port.description)
        return 0
    if not args.port:
        parser.error("此操作需要--port COM端口")
    def show(frame):
        print(f"{proto.TYPE_NAMES.get(frame.type, hex(frame.type))} seq={frame.seq} {frame.payload.hex(' ')}")
    with BridgeLink(SerialTransport(args.port, args.baud), on_frame=show if args.action == "monitor" else None) as link:
        # 每次 CLI 进程独立运行，随机起始序号避免被模组当作上一进程的重复帧跳过。
        link._seq = time.time_ns() & 0xFF
        client = BridgeClient(link)
        if args.action == "info":
            print(client.get_status())
        elif args.action == "monitor":
            try:
                while True:
                    time.sleep(0.1)
            except KeyboardInterrupt:
                pass
        elif args.action == "run":
            if args.scenario == "mode_switch_channel":
                return scenarios.mode_switch_channel(client)
            return scenarios.smoke(client)
        elif args.action == "raw":
            client.raw(bytes.fromhex(args.hex))
            print("UART已写出，不代表主机已接收")
        elif args.action == "hid":
            client.hid_report(args.rid, bytes.fromhex(args.hex))
            print("UART已写出，不代表主机已接收")
        elif args.action == "cmd":
            params = args.params if args.name in ("set_name", "set_usb_name", "set_usb_manufacturer", "set_ble_manufacturer", "set_ble_product_name") else [int(p, 0) for p in args.params]
            result = getattr(client, args.name)(*params)
            print(result if args.name in ("get_status", "get_battery_voltage", "get_build_time", "get_rf_test_status") else ("接收器USB配置已保存并应用" if args.name in ("set_usb_name", "set_usb_ids", "set_usb_manufacturer") else "USB自动同步开关已保存" if args.name == "set_usb_auto_sync" else "蓝牙VID/PID已保存并应用" if args.name == "set_ble_ids" else "蓝牙DIS名称已保存并应用" if args.name in ("set_ble_manufacturer", "set_ble_product_name") else "工厂复位已受理，模组将擦除配置并复位" if args.name == "factory_reset" else "RF测试已受理，到时自动复位恢复" if args.name == "rf_test_start" else "RF测试退出已受理，模组将自动恢复" if args.name == "rf_test_stop" else "已收到接收确认；业务结果需观察状态"))
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
