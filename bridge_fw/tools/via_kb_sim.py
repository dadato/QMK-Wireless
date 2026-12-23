"""键盘侧 VIA 应答器：在 UART 上扮演 SK32 键盘，经 2.4G 隧道回应 VIA Raw HID 请求。

数据流：
  桌面 VIA / usevia.app
    -> Dongle IF2 Vendor 集合（Usage Page 0xFF60 / Usage 0x61，32B，无 Report ID）
    -> 2.4G -> 模组 -> UART TYPE_RAW(0x27, 32B)
    -> 本脚本（扮演键盘 raw_hid_receive）
    -> UART TYPE_RAW(0x27) 回程 -> 模组 -> 2.4G -> Dongle EP3 IN -> 桌面 VIA

协议语义镜像 quantum/via.c 与 dynamic_keymap.c：每个请求原样回 32B，data[0] 为命令号；
键位为 16bit 大端（data[4] 高字节 / data[5] 低字节）。本脚本只维护内存键位，不落盘。

用法：
  # 常驻应答（配合桌面 VIA 手工点键）
  python tools/via_kb_sim.py --port COM11
  # 自检：本机直接经 Dongle IF2 跑一次 VIA 往返（不启动桌面 VIA）
  python tools/via_kb_sim.py --port COM11 --selftest
"""
from __future__ import annotations

import argparse
import os
import struct
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from sk32sim import proto  # noqa: E402
from sk32sim.link import BridgeLink, SerialTransport  # noqa: E402

REPORT_LEN = 32
ROWS = 2
COLS = 3
LAYERS = 4
MACRO_SIZE = 64
VIA_PROTOCOL_VERSION = 0x000C
VIA_FIRMWARE_VERSION = 0x00000000
QMK_KEYCODES_VERSION = 0x00000008

VIA_ID = {
    "GET_PROTOCOL_VERSION": 0x01,
    "GET_KEYBOARD_VALUE": 0x02,
    "SET_KEYBOARD_VALUE": 0x03,
    "DYNAMIC_KEYMAP_GET_KEYCODE": 0x04,
    "DYNAMIC_KEYMAP_SET_KEYCODE": 0x05,
    "DYNAMIC_KEYMAP_RESET": 0x06,
    "LIGHTING_SET_VALUE": 0x07,
    "LIGHTING_GET_VALUE": 0x08,
    "LIGHTING_SAVE": 0x09,
    "EEPROM_RESET": 0x0A,
    "DYNAMIC_KEYMAP_MACRO_GET_COUNT": 0x0C,
    "DYNAMIC_KEYMAP_MACRO_GET_BUFFER_SIZE": 0x0D,
    "DYNAMIC_KEYMAP_MACRO_GET_BUFFER": 0x0E,
    "DYNAMIC_KEYMAP_MACRO_SET_BUFFER": 0x0F,
    "DYNAMIC_KEYMAP_MACRO_RESET": 0x10,
    "DYNAMIC_KEYMAP_GET_LAYER_COUNT": 0x11,
    "DYNAMIC_KEYMAP_GET_BUFFER": 0x12,
    "DYNAMIC_KEYMAP_SET_BUFFER": 0x13,
    "DYNAMIC_KEYMAP_GET_ENCODER": 0x14,
    "DYNAMIC_KEYMAP_SET_ENCODER": 0x15,
}
VIA_ID_NAMES = {v: k for k, v in VIA_ID.items()}
KEYBOARD_VALUE_IDS = {0x01: "UPTIME", 0x02: "LAYOUT_OPTIONS", 0x03: "SWITCH_MATRIX_STATE",
                      0x04: "FIRMWARE_VERSION"}

KC_A, KC_B, KC_C, KC_D, KC_E, KC_F = 0x04, 0x05, 0x06, 0x07, 0x08, 0x09
KC_TRANSPARENT, KC_NO = 0x0001, 0x0000


def default_keymap() -> list[list[list[int]]]:
    """LAYERS x ROWS x COLS 的默认键位，与 VIA 定义 JSON 的 matrix 一致。"""
    base = [[KC_A, KC_B, KC_C], [KC_D, KC_E, KC_F]]
    keymap = [[row[:] for row in base] for _ in range(LAYERS)]
    for layer in range(1, LAYERS):
        keymap[layer] = [[KC_TRANSPARENT] * COLS for _ in range(ROWS)]
    return keymap


class ViaKeyboard:
    """raw_hid_receive 的等价实现：输入 32B 请求，输出 32B 应答。"""

    def __init__(self, verbose=True):
        self.keymap = default_keymap()
        self.macro = bytearray(MACRO_SIZE)
        self.layout_options = 0
        self.verbose = verbose
        self.t0 = time.monotonic()
        self.requests = 0
        self.writes = 0
        self.last_write = None

    def _log(self, text):
        if self.verbose:
            print(text, flush=True)

    def _clamp_index(self, layer, row, col):
        layer = layer % LAYERS
        row = min(max(row, 0), ROWS - 1)
        col = min(max(col, 0), COLS - 1)
        return layer, row, col

    def receive(self, req: bytes) -> bytes:
        data = bytearray(REPORT_LEN)
        data[:min(len(req), REPORT_LEN)] = req[:REPORT_LEN]
        command = data[0]
        self.requests += 1
        name = VIA_ID_NAMES.get(command, f"UNKNOWN_0x{command:02X}")
        detail = ""

        if command == VIA_ID["GET_PROTOCOL_VERSION"]:
            data[1] = VIA_PROTOCOL_VERSION >> 8
            data[2] = VIA_PROTOCOL_VERSION & 0xFF
            detail = f"ver=0x{VIA_PROTOCOL_VERSION:04X}"
        elif command == VIA_ID["GET_KEYBOARD_VALUE"]:
            value_id = data[1]
            detail = KEYBOARD_VALUE_IDS.get(value_id, f"id=0x{value_id:02X}")
            if value_id == 0x01:
                uptime = int(time.monotonic() - self.t0)
                data[2:6] = struct.pack("<I", uptime)
            elif value_id == 0x02:
                data[2:6] = struct.pack("<I", self.layout_options)
            elif value_id == 0x03:
                data[2:2 + ROWS * COLS] = bytes(ROWS * COLS)
            elif value_id == 0x04:
                data[2:6] = struct.pack("<I", VIA_FIRMWARE_VERSION)
                data[6:10] = struct.pack("<I", QMK_KEYCODES_VERSION)
        elif command == VIA_ID["SET_KEYBOARD_VALUE"]:
            if data[1] == 0x02:
                self.layout_options = struct.unpack("<I", bytes(data[2:6]))[0]
            detail = KEYBOARD_VALUE_IDS.get(data[1], f"id=0x{data[1]:02X}")
        elif command == VIA_ID["DYNAMIC_KEYMAP_GET_KEYCODE"]:
            layer, row, col = self._clamp_index(data[1], data[2], data[3])
            keycode = self.keymap[layer][row][col]
            data[4] = (keycode >> 8) & 0xFF
            data[5] = keycode & 0xFF
            detail = f"L{layer} ({row},{col}) -> 0x{keycode:04X}"
        elif command == VIA_ID["DYNAMIC_KEYMAP_SET_KEYCODE"]:
            layer, row, col = self._clamp_index(data[1], data[2], data[3])
            keycode = (data[4] << 8) | data[5]
            self.keymap[layer][row][col] = keycode
            self.writes += 1
            self.last_write = (layer, row, col, keycode)
            detail = f"L{layer} ({row},{col}) <- 0x{keycode:04X}"
        elif command == VIA_ID["DYNAMIC_KEYMAP_RESET"]:
            self.keymap = default_keymap()
            self.writes += 1
            detail = "keymap -> default"
        elif command == VIA_ID["EEPROM_RESET"]:
            self.keymap = default_keymap()
            self.macro[:] = bytes(MACRO_SIZE)
            self.layout_options = 0
            self.writes += 1
            detail = "eeprom -> default"
        elif command == VIA_ID["DYNAMIC_KEYMAP_MACRO_GET_COUNT"]:
            data[1] = sum(1 for b in self.macro if b != 0)
            detail = f"count={data[1]}"
        elif command == VIA_ID["DYNAMIC_KEYMAP_MACRO_GET_BUFFER_SIZE"]:
            data[1] = MACRO_SIZE & 0xFF
            data[2] = (MACRO_SIZE >> 8) & 0xFF
            detail = f"size={MACRO_SIZE}"
        elif command == VIA_ID["DYNAMIC_KEYMAP_MACRO_GET_BUFFER"]:
            offset = data[1] | (data[2] << 8)
            size = min(data[3], REPORT_LEN - 4)
            chunk = bytes(self.macro[offset:offset + size]).ljust(size, b"\x00")
            data[4:4 + size] = chunk
            detail = f"offset={offset} size={size}"
        elif command == VIA_ID["DYNAMIC_KEYMAP_MACRO_SET_BUFFER"]:
            offset = data[1] | (data[2] << 8)
            size = min(data[3], REPORT_LEN - 4)
            self.macro[offset:offset + size] = bytes(data[4:4 + size])
            self.writes += 1
            detail = f"offset={offset} size={size}"
        elif command == VIA_ID["DYNAMIC_KEYMAP_MACRO_RESET"]:
            self.macro[:] = bytes(MACRO_SIZE)
            self.writes += 1
            detail = "macro -> empty"
        elif command == VIA_ID["DYNAMIC_KEYMAP_GET_LAYER_COUNT"]:
            data[1] = LAYERS
            detail = f"layers={LAYERS}"
        elif command == VIA_ID["DYNAMIC_KEYMAP_GET_BUFFER"]:
            offset = data[1] | (data[2] << 8)
            size = min(data[3], REPORT_LEN - 4)
            flat = bytes(self._flatten())
            chunk = flat[offset:offset + size].ljust(size, b"\x00")
            data[4:4 + size] = chunk
            detail = f"offset={offset} size={size}"
        elif command == VIA_ID["DYNAMIC_KEYMAP_SET_BUFFER"]:
            offset = data[1] | (data[2] << 8)
            size = min(data[3], REPORT_LEN - 4)
            flat = bytearray(self._flatten())
            flat[offset:offset + size] = bytes(data[4:4 + size])
            self._unflatten(flat)
            self.writes += 1
            detail = f"offset={offset} size={size}"
        elif command in (VIA_ID["DYNAMIC_KEYMAP_GET_ENCODER"],
                         VIA_ID["DYNAMIC_KEYMAP_SET_ENCODER"]):
            detail = "encoder n/a（本键盘无编码器）"
        elif command in (VIA_ID["LIGHTING_SET_VALUE"], VIA_ID["LIGHTING_GET_VALUE"],
                         VIA_ID["LIGHTING_SAVE"]):
            detail = f"lighting id=0x{data[1]:02X}（本键盘无灯效）"
        else:
            detail = "未实现，仅原样回显"

        self._log(f"  [via] {name:<34} {detail}")
        return bytes(data)

    def _flatten(self) -> list[int]:
        out = bytearray()
        for layer in self.keymap:
            for row in layer:
                for keycode in row:
                    out += struct.pack("<H", keycode & 0xFFFF)
        return list(out)

    def _unflatten(self, flat: bytes):
        i = 0
        for layer in range(LAYERS):
            for row in range(ROWS):
                for col in range(COLS):
                    self.keymap[layer][row][col] = struct.unpack("<H", bytes(flat[i:i + 2]))[0]
                    i += 2


def make_responder(keyboard: ViaKeyboard, link: BridgeLink):
    """把 UART TYPE_RAW 请求交给键盘应答，并回 TYPE_RAW 应答帧。"""

    def on_frame(frame):
        if frame.type != proto.TYPE_RAW:
            if frame.type not in (proto.TYPE_ACK,):
                print(f"  [uart] {proto.TYPE_NAMES.get(frame.type, hex(frame.type))} "
                      f"{frame.payload.hex(' ')}", flush=True)
            return
        link.send(proto.TYPE_ACK, bytes((proto.TYPE_RAW, frame.seq, 0)))
        reply = keyboard.receive(frame.payload)
        link.send(proto.TYPE_RAW, reply)
        print(f"  [uart] RAW seq={frame.seq} {frame.payload.hex(' ')}", flush=True)
        print(f"  [uart] RAW out     {reply.hex(' ')}", flush=True)

    return on_frame


def open_dongle_raw_hid():
    import hid

    best = None
    for dev in hid.enumerate(0x3A27, 0xFFC1):
        if dev.get("interface_number", -1) == -1:
            continue
        if dev.get("usage_page") != 0xFF60 or dev.get("usage") != 0x61:
            continue
        if dev.get("product_string") != "SK32 Wireless":
            continue
        best = dev
    if best is None:
        return None
    handle = hid.device()
    handle.open_path(best["path"])
    handle.set_nonblocking(0)
    return handle


def selftest(link: BridgeLink, keyboard: ViaKeyboard) -> int:
    handle = open_dongle_raw_hid()
    if handle is None:
        print("FAIL 未找到 Dongle 的 0xFF60/0x61 Vendor 集合（先确认已烧录新固件）")
        return 1
    print("Dongle IF2 0xFF60/0x61 已打开（32B，无 Report ID）")

    def drain():
        try:
            while handle.read(64, 5):
                pass
        except Exception:  # noqa: BLE001
            pass

    def roundtrip(req: bytes, timeout: float = 1.5):
        # hidapi 的 write()/read() 首位是 Report ID：本键盘 Raw HID 无编号集合，
        # 写侧须显式补 0x00，读侧按长度判断是否带前缀。
        drain()
        handle.write(b"\x00" + req)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            raw = bytes(handle.read(64, 100))
            if not raw:
                continue
            data = raw[1:1 + REPORT_LEN] if len(raw) > REPORT_LEN else raw[:REPORT_LEN]
            if data and data[0] == req[0]:
                return data
        return None

    failures = 0

    def check(name, req, expect):
        nonlocal failures
        got = roundtrip(bytes(req) + bytes(REPORT_LEN - len(req)))
        ok = got is not None and expect(got)
        print(f"{'PASS' if ok else 'FAIL'} {name} -> {got.hex(' ') if got else 'TIMEOUT'}")
        if not ok:
            failures += 1

    check("GET_PROTOCOL_VERSION", [0x01],
          lambda r: r[0] == 0x01 and r[1] == 0x00 and r[2] == VIA_PROTOCOL_VERSION)
    check("GET_LAYER_COUNT", [0x11], lambda r: r[0] == 0x11 and r[1] == LAYERS)
    check("GET_KEYCODE L0(0,0)=A", [0x04, 0x00, 0x00, 0x00],
          lambda r: r[0] == 0x04 and r[4] == 0x00 and r[5] == KC_A)
    check("SET_KEYCODE L0(0,0)=KC_Z", [0x05, 0x00, 0x00, 0x00, 0x00, 0x1D],
          lambda r: r[0] == 0x05)
    time.sleep(0.05)
    check("GET_KEYCODE L0(0,0)=Z", [0x04, 0x00, 0x00, 0x00],
          lambda r: r[0] == 0x04 and r[4] == 0x00 and r[5] == 0x1D)
    check("RESET keymap", [0x06], lambda r: r[0] == 0x06)
    time.sleep(0.05)
    check("GET_KEYCODE L0(0,0)=A(复位后)", [0x04, 0x00, 0x00, 0x00],
          lambda r: r[0] == 0x04 and r[4] == 0x00 and r[5] == KC_A)

    handle.close()
    print(f"SUMMARY 请求={keyboard.requests} 写={keyboard.writes} FAIL={failures}")
    return 0 if failures == 0 else 1


def main() -> int:
    parser = argparse.ArgumentParser(description="键盘侧 VIA 应答器（经 2.4G 隧道）")
    parser.add_argument("--port", required=True, help="映射到模组 UART 业务口的 COM 口")
    parser.add_argument("--baud", type=int, default=921600)
    parser.add_argument("--selftest", action="store_true", help="本机经 Dongle IF2 跑一次 VIA 往返")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()

    keyboard = ViaKeyboard(verbose=not args.quiet)
    link = BridgeLink(SerialTransport(args.port, args.baud))
    link.on_frame = make_responder(keyboard, link)
    link.start()
    print(f"UART {args.port}@{args.baud} 已打开，START")
    try:
        if args.selftest:
            return selftest(link, keyboard)
        print("等待 VIA 请求（Ctrl+C 结束）…")
        while True:
            time.sleep(0.2)
    except KeyboardInterrupt:
        print("\n结束")
        return 0
    finally:
        if keyboard.last_write is not None:
            layer, row, col, keycode = keyboard.last_write
            print(f"最近一次改键：L{layer} ({row},{col}) = 0x{keycode:04X}")
        link.close()


if __name__ == "__main__":
    sys.exit(main())
