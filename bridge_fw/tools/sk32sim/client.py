"""新协议主控客户端；不提供旧OTA/NV/心跳指令。"""
from . import proto

class BridgeClient:
    def __init__(self, link):
        self.link = link
    def get_status(self):
        # 先移除旧周期状态，避免把发送前的状态当作查询结果。
        deferred = []
        while not self.link.events.empty():
            frame = self.link.events.get_nowait()
            if frame.type != proto.TYPE_STATUS:
                deferred.append(frame)
        for frame in deferred:
            self.link.events.put(frame)
        self.link.request(proto.CMD_GET_STATUS)
        return proto.parse_status(self.link.wait_event(proto.TYPE_STATUS).payload)
    def set_mode(self, mode):
        if mode not in proto.MODE_NAMES:
            raise ValueError("模式必须0 BLE / 1 DONGLE / 2 USB")
        return self.link.request(proto.CMD_SET_MODE, bytes((mode,)))
    def set_channel(self, channel):
        if channel not in range(3):
            raise ValueError("BLE槽必须0..2")
        return self.link.request(proto.CMD_SET_CHANNEL, bytes((channel,)))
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
