"""FR2012新UART命令行入口。"""
import argparse
import time
from . import proto, scenarios
from .client import BridgeClient
from .link import BridgeLink, SerialTransport


def main():
    parser = argparse.ArgumentParser(description="FR2012 UART 921600 8N1 PD6/PD7（可选PA0/PA1）")
    parser.add_argument("--port")
    parser.add_argument("--baud", type=int, default=921600)
    sub = parser.add_subparsers(dest="action", required=True)
    sub.add_parser("list")
    sub.add_parser("info")
    sub.add_parser("monitor")
    run = sub.add_parser("run")
    run.add_argument("scenario", choices=["smoke"])
    cmd = sub.add_parser("cmd")
    cmd.add_argument("name", choices=["get_status", "set_mode", "set_channel", "reconnect", "pair", "clear_bonding", "reset", "set_offline", "set_battery", "set_name"])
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
            return scenarios.smoke(client)
        elif args.action == "raw":
            client.raw(bytes.fromhex(args.hex))
            print("UART已写出，不代表主机已接收")
        elif args.action == "hid":
            client.hid_report(args.rid, bytes.fromhex(args.hex))
            print("UART已写出，不代表主机已接收")
        elif args.action == "cmd":
            params = args.params if args.name == "set_name" else [int(p, 0) for p in args.params]
            result = getattr(client, args.name)(*params)
            print(result if args.name == "get_status" else "已收到接收确认；业务结果需观察状态")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
