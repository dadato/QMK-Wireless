"""FR2012 新协议：D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE。"""
import struct
import time
import zlib
from dataclasses import dataclass

SOF = b"\xd3\x91"
VERSION = 3
MAX_PAYLOAD = 64
FRAME_OVERHEAD = 10
TYPE_STATUS = 0x20
TYPE_HID = 0x21
TYPE_COMMAND = 0x22
TYPE_ACK = 0x23
TYPE_EVENT = 0x24
TYPE_LED = 0x25
TYPE_GPIO = 0x26
TYPE_RAW = 0x27
CMD_SET_MODE = 0x31
CMD_SET_CHANNEL = 0x32
CMD_RECONNECT = 0x33
CMD_PAIR = 0x34
CMD_CLEAR_BONDING = 0x35
CMD_SLEEP = 0x36
CMD_RESET = 0x37
CMD_GET_STATUS = 0x38
CMD_SET_OFFLINE = 0x39
CMD_SET_BATTERY = 0x3A
CMD_SET_NAME = 0x3B
CMD_SET_PIN_CONFIG = 0x3C
CMD_COMMIT_PIN_CONFIG = 0x3D
CMD_RESET_PIN_CONFIG = 0x3E
CMD_GET_PIN_STATE = 0x40
MODE_BLE = 0
MODE_DONGLE = 1
MODE_USB = 2
MODE_NAMES = {0: "BLE", 1: "DONGLE", 2: "USB"}
TYPE_NAMES = {0x20: "STATUS", 0x21: "HID", 0x22: "COMMAND", 0x23: "ACK", 0x24: "EVENT", 0x25: "LED", 0x26: "GPIO", 0x27: "RAW"}

@dataclass(frozen=True)
class Frame:
    type: int
    seq: int
    payload: bytes = b""


def crc32(data):
    return zlib.crc32(data) & 0xFFFFFFFF


def encode(type, seq, payload=b""):
    payload = bytes(payload)
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("载荷超过64字节")
    body = bytes((VERSION, type, seq, len(payload))) + payload
    return SOF + body + struct.pack("<I", crc32(body))


def valid_payload(type, payload):
    if type in (TYPE_STATUS, TYPE_GPIO):
        return len(payload) == 8
    if type == TYPE_ACK:
        return len(payload) == 3
    if type == TYPE_LED:
        return len(payload) == 1
    if type == TYPE_RAW:
        return len(payload) == 32
    if type == TYPE_HID:
        return len(payload) >= 3 and payload[1] == 0 and payload[2] <= 61 and len(payload) == 3 + payload[2]
    if type == TYPE_EVENT:
        return len(payload) >= 2 and len(payload) == 2 + payload[1]
    if type == TYPE_COMMAND:
        if len(payload) < 2 or len(payload) != payload[1] + 2:
            return False
        cmd, n = payload[:2]
        if cmd in (CMD_SET_MODE, CMD_SET_CHANNEL, CMD_SET_OFFLINE):
            return n == 1
        if cmd == CMD_SET_BATTERY:
            return n == 2
        if cmd == CMD_SET_NAME:
            return n <= 12 and all(32 <= b <= 126 for b in payload[2:])
        if cmd == CMD_SET_PIN_CONFIG:
            return n > 0 and n % 5 == 0
        return cmd in (CMD_RECONNECT, CMD_PAIR, CMD_CLEAR_BONDING, CMD_SLEEP,
                       CMD_RESET, CMD_GET_STATUS, CMD_COMMIT_PIN_CONFIG,
                       CMD_RESET_PIN_CONFIG, CMD_GET_PIN_STATE) and n == 0
    return False


class FrameParser:
    def __init__(self):
        self._buf = bytearray()
        self._last_rx = None
        self.crc_errors = 0
        self.frames = 0
        self.timeouts = 0

    def feed(self, data, now=None):
        now = time.monotonic() if now is None else now
        if self._buf and self._last_rx is not None and now - self._last_rx >= 0.020:
            self._buf.clear()
            self.timeouts += 1
        self._last_rx = now
        self._buf.extend(data)
        out = []
        while True:
            i = self._buf.find(SOF)
            if i < 0:
                self._buf[:] = self._buf[-1:] if self._buf[-1:] == SOF[:1] else b""
                break
            del self._buf[:i]
            if len(self._buf) < 6:
                break
            if self._buf[2] != VERSION or self._buf[5] > MAX_PAYLOAD:
                del self._buf[0]
                continue
            total = FRAME_OVERHEAD + self._buf[5]
            if len(self._buf) < total:
                break
            body = bytes(self._buf[2:total - 4])
            if crc32(body) != struct.unpack("<I", self._buf[total - 4:total])[0]:
                self.crc_errors += 1
                del self._buf[0]
                continue
            if valid_payload(body[1], body[4:]):
                out.append(Frame(body[1], body[2], body[4:]))
                self.frames += 1
            del self._buf[:total]
        return out


def parse_status(payload):
    if len(payload) != 8:
        raise ValueError("STATUS必须8字节")
    mode, channel, state, led, battery, flags, intent, tag = payload
    return dict(mode=mode, mode_name=MODE_NAMES.get(mode, "INVALID"), channel=channel,
                connected=state == 3, link_state=state, led=led, battery=battery,
                battery_state=flags, intent=intent, profile_tag=tag)
