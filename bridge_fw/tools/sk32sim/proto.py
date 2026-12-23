"""FR2012 新协议：D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE。"""
import datetime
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
TYPE_BATTERY_VOLTAGE = 0x28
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
CMD_CONFIG_BATTERY_SAMPLE = 0x41
CMD_SET_BATTERY_SOURCE = 0x42
CMD_GET_BATTERY_VOLTAGE = 0x43
CMD_SET_USB_NAME = 0x44
CMD_SET_USB_IDS = 0x45
CMD_RF_TEST_START = 0x46
CMD_RF_TEST_STOP = 0x47
CMD_RF_TEST_GET_STATUS = 0x48
CMD_SET_BLE_IDS = 0x49
CMD_GET_BUILD_TIME = 0x4A
CMD_SET_BLE_BATTERY_REPORT = 0x4B
CMD_FACTORY_RESET = 0x4C
CMD_SET_BLE_MANUFACTURER = 0x4D
CMD_SET_BLE_PRODUCT_NAME = 0x4E
CMD_SET_USB_MANUFACTURER = 0x4F
CMD_SET_USB_AUTO_SYNC = 0x50
TYPE_RF_TEST_STATUS = 0x29
TYPE_BUILD_TIME = 0x2A
RF_TEST_MODE_CW = 1
EVT_LINK_STATE_CHANGED = 0x01
EVT_BATTERY_LOW = 0x02
EVT_CHARGE_CHANGED = 0x03
EVT_PROTOCOL_ERROR = 0x04
EVT_USB_CONFIG_RESULT = 0x05
ERR_LINK_UNAVAILABLE = 0x07
EVENT_NAMES = {EVT_LINK_STATE_CHANGED: "LINK_STATE_CHANGED", EVT_BATTERY_LOW: "BATTERY_LOW",
               EVT_CHARGE_CHANGED: "CHARGE_CHANGED", EVT_PROTOCOL_ERROR: "PROTOCOL_ERROR",
               EVT_USB_CONFIG_RESULT: "USB_CONFIG_RESULT"}
BLE_TEXT_MAX = 24
MODE_BLE = 0
MODE_DONGLE = 1
MODE_USB = 2
MODE_NAMES = {0: "BLE", 1: "DONGLE", 2: "USB"}
TYPE_NAMES = {0x20: "STATUS", 0x21: "HID", 0x22: "COMMAND", 0x23: "ACK", 0x24: "EVENT", 0x25: "LED", 0x26: "GPIO", 0x27: "RAW", 0x28: "BATTERY_VOLTAGE", 0x29: "RF_TEST_STATUS", 0x2A: "BUILD_TIME"}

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
    if type == TYPE_BATTERY_VOLTAGE:
        return len(payload) == 12
    if type == TYPE_RF_TEST_STATUS:
        return len(payload) == 9
    if type == TYPE_BUILD_TIME:
        return len(payload) == 8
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
        if cmd == CMD_SET_BLE_BATTERY_REPORT:
            return n == 1 and payload[2] in (0, 1)
        if cmd == CMD_SET_BATTERY:
            return n == 2
        if cmd == CMD_CONFIG_BATTERY_SAMPLE:
            if n != 4:
                return False
            period_ms, divider_ratio = struct.unpack("<HH", payload[2:])
            return 20 <= period_ms <= 60000 and 10 <= divider_ratio <= 640
        if cmd == CMD_SET_BATTERY_SOURCE:
            return n == 1 and payload[2] in (0, 1)
        if cmd in (CMD_SET_USB_NAME, CMD_SET_USB_MANUFACTURER):
            return 1 <= n <= 21 and all(32 <= b <= 126 for b in payload[2:]) and any(b != 32 for b in payload[2:])
        if cmd == CMD_SET_USB_IDS or cmd == CMD_SET_BLE_IDS:
            return n == 4 and all(struct.unpack("<HH", payload[2:]))
        if cmd == CMD_SET_USB_AUTO_SYNC:
            return n == 1 and payload[2] in (0, 1)
        if cmd == CMD_RF_TEST_START:
            if n != 5:
                return False
            mode, channel = payload[2], payload[3]
            power_dbm = struct.unpack("<b", payload[4:5])[0]
            duration_ms = struct.unpack("<H", payload[5:7])[0]
            return mode == RF_TEST_MODE_CW and channel < 40 and -10 <= power_dbm <= 10 and 100 <= duration_ms <= 60000
        if cmd == CMD_SET_NAME:
            return n <= 12 and all(32 <= b <= 126 for b in payload[2:])
        if cmd in (CMD_SET_BLE_MANUFACTURER, CMD_SET_BLE_PRODUCT_NAME):
            return n <= BLE_TEXT_MAX and all(32 <= b <= 126 for b in payload[2:])
        if cmd == CMD_SET_PIN_CONFIG:
            return n > 0 and n % 5 == 0
        return cmd in (CMD_RECONNECT, CMD_PAIR, CMD_CLEAR_BONDING, CMD_SLEEP,
                       CMD_RESET, CMD_GET_STATUS, CMD_COMMIT_PIN_CONFIG,
                       CMD_RESET_PIN_CONFIG, CMD_GET_PIN_STATE,
                       CMD_GET_BATTERY_VOLTAGE, CMD_RF_TEST_STOP,
                       CMD_RF_TEST_GET_STATUS, CMD_GET_BUILD_TIME,
                       CMD_FACTORY_RESET) and n == 0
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


def parse_battery_voltage(payload):
    if len(payload) != 12:
        raise ValueError("BATTERY_VOLTAGE必须12字节")
    source, valid, raw, pin_mv, battery_mv, period_ms, divider_ratio = struct.unpack("<BBHHHHH", payload)
    return dict(source=source, valid=valid, raw=raw, pin_mv=pin_mv,
                battery_mv=battery_mv, period_ms=period_ms, divider_ratio=divider_ratio)


def parse_rf_test_status(payload):
    if len(payload) != 9:
        raise ValueError("RF_TEST_STATUS必须9字节")
    state, mode, channel, frequency_mhz, power_dbm, remaining_ms, error = struct.unpack("<BBBHbHB", payload)
    return dict(active=state == 1, state=state, mode=mode, channel=channel,
                frequency_mhz=frequency_mhz, power_dbm=power_dbm,
                remaining_ms=remaining_ms, error=error)


def parse_build_time(payload):
    if len(payload) != 8:
        raise ValueError("BUILD_TIME必须8字节")
    year, month, day, hour, minute, second, reserved = struct.unpack("<HBBBBBB", payload)
    if reserved != 0:
        raise ValueError("BUILD_TIME保留字节必须为0")
    try:
        datetime.datetime(year, month, day, hour, minute, second)
    except ValueError as exc:
        raise ValueError("BUILD_TIME字段非法") from exc
    text = f"{year:04d}-{month:02d}-{day:02d} {hour:02d}:{minute:02d}:{second:02d}"
    return dict(year=year, month=month, day=day, hour=hour, minute=minute,
                second=second, text=text)


def parse_event(payload):
    if len(payload) < 2 or len(payload) != 2 + payload[1]:
        raise ValueError("EVENT载荷长度错误")
    event_id = payload[0]
    params = payload[2:]
    out = dict(event_id=event_id, name=EVENT_NAMES.get(event_id, f"EVENT_{event_id}"),
               params=params)
    if event_id == EVT_LINK_STATE_CHANGED and len(params) == 3:
        out.update(mode=params[0], channel=params[1], link_state=params[2])
    elif event_id == EVT_BATTERY_LOW and len(params) == 2:
        out.update(battery_percent=params[0], battery_state=params[1])
    elif event_id == EVT_CHARGE_CHANGED and len(params) == 1:
        out.update(battery_state=params[0])
    elif event_id == EVT_USB_CONFIG_RESULT and len(params) == 3:
        out.update(command=params[0], command_seq=params[1], status=params[2])
    elif event_id == EVT_PROTOCOL_ERROR and len(params) >= 1:
        out.update(error=params[0])
    return out
