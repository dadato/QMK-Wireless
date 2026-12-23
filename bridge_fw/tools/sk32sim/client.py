"""新协议主控客户端；不提供旧OTA/NV/心跳指令。"""
import struct
import time
from .link import BridgeError, BridgeTimeout
from . import proto

class BridgeClient:
    def __init__(self, link):
        self.link = link
    def request(self, command, params=b"", timeout=0.5, total_timeout=8.0):
        """发命令并等 ACK；模组软复位期间会回 LINK_UNAVAILABLE(或干脆不响应)，自动重试。

        复位前模组会先「预告」，这期间命令一定拿不到 ACK，所以只能靠重试穿过黑窗。
        """
        end = time.monotonic() + total_timeout
        while True:
            try:
                return self.link.request(command, params, timeout=timeout)
            except BridgeError as exc:
                if exc.code != proto.ERR_LINK_UNAVAILABLE or time.monotonic() >= end:
                    raise
            except BridgeTimeout:
                if time.monotonic() >= end:
                    raise
            time.sleep(0.1)
    def get_status(self, total_timeout=8.0):
        # 先移除旧周期状态，避免把发送前的状态当作查询结果。
        deferred = []
        while not self.link.events.empty():
            frame = self.link.events.get_nowait()
            if frame.type != proto.TYPE_STATUS:
                deferred.append(frame)
        for frame in deferred:
            self.link.events.put(frame)
        self.request(proto.CMD_GET_STATUS, total_timeout=total_timeout)
        return proto.parse_status(self.link.wait_event(proto.TYPE_STATUS).payload)
    def wait_ready(self, timeout=8.0):
        """等模组真正醒来：软复位期间命令会回 LINK_UNAVAILABLE 或没有 ACK。

        只有「命令拿到 ACK」才算就绪——复位前推上来的周期 STATUS 是旧值，不可信。
        """
        return self.get_status(timeout)

    def set_mode(self, mode):
        if mode not in proto.MODE_NAMES:
            raise ValueError("模式必须0 BLE / 1 DONGLE / 2 USB")
        try:
            self.request(proto.CMD_SET_MODE, bytes((mode,)), total_timeout=0.6)
        except (BridgeTimeout, BridgeError):
            pass  # 切换模式会触发软复位，ACK 可能正好被复位吞掉；靠就绪探测兜底
        return self.wait_ready()
    def set_channel(self, channel):
        if channel not in range(3):
            raise ValueError("BLE槽必须0..2")
        return self.request(proto.CMD_SET_CHANNEL, bytes((channel,)))
    def reconnect(self):
        return self.link.request(proto.CMD_RECONNECT)
    def pair(self):
        return self.link.request(proto.CMD_PAIR)
    def clear_bonding(self):
        return self.link.request(proto.CMD_CLEAR_BONDING)
    def reset(self):
        return self.link.request(proto.CMD_RESET)
    def set_offline(self, offline):
        return self.link.request(proto.CMD_SET_OFFLINE, bytes((bool(offline),)))
    def set_battery(self, percent, state=0):
        if not 0 <= percent <= 100 or not 0 <= state <= 7:
            raise ValueError("电量0..100，状态位0..7")
        return self.link.request(proto.CMD_SET_BATTERY, bytes((percent, state)))
    def config_battery_sample(self, period_ms, divider_ratio):
        if not 20 <= period_ms <= 60000 or not 10 <= divider_ratio <= 640:
            raise ValueError("采样周期20..60000ms，分压比倍率×10为10..640（55表示1:5.5）")
        return self.link.request(proto.CMD_CONFIG_BATTERY_SAMPLE, struct.pack("<HH", period_ms, divider_ratio))
    def set_battery_source(self, source):
        if source not in (0, 1):
            raise ValueError("电池来源必须0外部 / 1自采样")
        return self.link.request(proto.CMD_SET_BATTERY_SOURCE, bytes((source,)))
    def get_battery_voltage(self):
        deferred = []
        while not self.link.events.empty():
            frame = self.link.events.get_nowait()
            if frame.type != proto.TYPE_BATTERY_VOLTAGE:
                deferred.append(frame)
        for frame in deferred:
            self.link.events.put(frame)
        self.link.request(proto.CMD_GET_BATTERY_VOLTAGE)
        return proto.parse_battery_voltage(self.link.wait_event(proto.TYPE_BATTERY_VOLTAGE).payload)
    def get_build_time(self):
        deferred = []
        while not self.link.events.empty():
            frame = self.link.events.get_nowait()
            if frame.type != proto.TYPE_BUILD_TIME:
                deferred.append(frame)
        for frame in deferred:
            self.link.events.put(frame)
        self.link.request(proto.CMD_GET_BUILD_TIME)
        return proto.parse_build_time(self.link.wait_event(proto.TYPE_BUILD_TIME).payload)
    def _usb_config(self, command, params):
        ack = self.link.request(command, params)
        sequence = ack.payload[1]
        deadline = time.monotonic() + 8
        deferred = []
        try:
            while time.monotonic() < deadline:
                frame = self.link.wait_event(proto.TYPE_EVENT, max(0, deadline - time.monotonic()))
                if len(frame.payload) == 5 and frame.payload[:4] == bytes((proto.EVT_USB_CONFIG_RESULT, 3, command, sequence)):
                    if frame.payload[4]:
                        raise BridgeError(frame.payload[4])
                    return frame
                deferred.append(frame)
            raise BridgeTimeout("未收到接收器USB配置完成事件")
        finally:
            for frame in deferred:
                self.link.events.put(frame)
    def set_usb_name(self, name):
        data = name.encode("ascii")
        if not 1 <= len(data) <= 21 or any(b < 32 or b > 126 for b in data) or not data.strip():
            raise ValueError("USB产品名为1..21字节可打印ASCII，不能全为空格")
        return self._usb_config(proto.CMD_SET_USB_NAME, data)
    def set_usb_ids(self, vid, pid):
        if not 1 <= vid <= 65535 or not 1 <= pid <= 65535:
            raise ValueError("VID/PID必须1..65535")
        return self._usb_config(proto.CMD_SET_USB_IDS, struct.pack("<HH", vid, pid))
    def set_usb_manufacturer(self, name):
        data = name.encode("ascii")
        if not 1 <= len(data) <= 21 or any(b < 32 or b > 126 for b in data) or not data.strip():
            raise ValueError("USB厂商名为1..21字节可打印ASCII，不能全为空格")
        return self._usb_config(proto.CMD_SET_USB_MANUFACTURER, data)
    def set_usb_auto_sync(self, enabled):
        if enabled not in (0, 1, False, True):
            raise ValueError("USB自动同步开关必须为0或1")
        return self.link.request(proto.CMD_SET_USB_AUTO_SYNC,
                                 bytes((1 if enabled else 0,)))
    def set_ble_ids(self, vid, pid):
        if not 1 <= vid <= 65535 or not 1 <= pid <= 65535:
            raise ValueError("VID/PID必须1..65535")
        return self.link.request(proto.CMD_SET_BLE_IDS, struct.pack("<HH", vid, pid))
    def set_ble_battery_report(self, enabled):
        if enabled not in (0, 1, False, True):
            raise ValueError("蓝牙电量上报开关必须为0或1")
        return self.link.request(proto.CMD_SET_BLE_BATTERY_REPORT,
                                 bytes((1 if enabled else 0,)))
    def factory_reset(self):
        return self.link.request(proto.CMD_FACTORY_RESET)
    def _set_ble_text(self, command, value, label):
        if not isinstance(value, str):
            raise ValueError(label + "必须为字符串")
        data = value.encode("ascii", errors="strict") if all(ord(c) < 128 for c in value) else b""
        if len(value) != len(data) or len(data) > proto.BLE_TEXT_MAX or any(b < 32 or b > 126 for b in data):
            raise ValueError(f"{label}最多{proto.BLE_TEXT_MAX}字节可打印ASCII")
        if data and not data.strip():
            raise ValueError(label + "不能全为空格")
        return self.link.request(command, data)
    def set_ble_manufacturer(self, name):
        return self._set_ble_text(proto.CMD_SET_BLE_MANUFACTURER, name, "制造商名称")
    def set_ble_product_name(self, name):
        return self._set_ble_text(proto.CMD_SET_BLE_PRODUCT_NAME, name, "产品名称")
    def rf_test_start(self, mode, channel, power_dbm, duration_ms):
        if mode != proto.RF_TEST_MODE_CW:
            raise ValueError("当前仅支持mode=1 CW未调制连续波")
        if not 0 <= channel < 40:
            raise ValueError("BLE射频通道必须0..39")
        if not -10 <= power_dbm <= 10:
            raise ValueError("发射功率必须-10..10 dBm")
        if not 100 <= duration_ms <= 60000:
            raise ValueError("测试时长必须100..60000ms")
        params = bytes((mode, channel)) + struct.pack("<bH", power_dbm, duration_ms)
        return self.link.request(proto.CMD_RF_TEST_START, params)
    def rf_test_stop(self):
        return self.link.request(proto.CMD_RF_TEST_STOP)
    def get_rf_test_status(self):
        deferred = []
        while not self.link.events.empty():
            frame = self.link.events.get_nowait()
            if frame.type != proto.TYPE_RF_TEST_STATUS:
                deferred.append(frame)
        for frame in deferred:
            self.link.events.put(frame)
        self.link.request(proto.CMD_RF_TEST_GET_STATUS)
        return proto.parse_rf_test_status(self.link.wait_event(proto.TYPE_RF_TEST_STATUS).payload)
    def set_name(self, name):
        data = name.encode("ascii")
        if len(data) > 12 or any(b < 32 or b > 126 for b in data):
            raise ValueError("名称最多12字节可打印ASCII")
        return self.link.request(proto.CMD_SET_NAME, data)
    def hid_report(self, rid, data):
        data = bytes(data)
        lengths = {1: 8, 2: 31, 3: 4, 4: 2, 5: 1}
        if rid not in lengths or len(data) != lengths[rid]:
            raise ValueError("HID报告ID或长度错误")
        return self.link.send(proto.TYPE_HID, bytes((rid, 0, len(data))) + data)
    def hid_keyboard(self, keys=(), modifier=0):
        return self.hid_report(1, bytes((modifier, 0)) + bytes(keys)[:6].ljust(6, b"\0"))
    def raw(self, data):
        data = bytes(data)
        if len(data) != 32:
            raise ValueError("VIA Raw HID必须32字节，无Report ID前缀")
        return self.link.send(proto.TYPE_RAW, data)
