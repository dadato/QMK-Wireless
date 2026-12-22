"""无硬件Mock测试与十万帧压力测试，不替代实机验收。"""
import queue
import struct
import threading
import time
from . import proto
from .client import BridgeClient
from .link import BridgeLink, BridgeTimeout, Transport

class MockTransport(Transport):
    def __init__(self):
        self.parser = proto.FrameParser()
        self.rx = queue.Queue()
        self.sent = []
        self.mode = 0
        self.channel = 0
        self.battery = 80
        self.state = 0
        self.battery_source = 0
        self.period_ms = 1000
        self.divider_ratio = 55
        self.usb_result = 0
        self.build_time = struct.pack("<HBBBBBB", 2026, 12, 22, 10, 55, 0, 0)
        self.ble_battery_report = 1
    def write(self, data):
        for frame in self.parser.feed(data):
            self.sent.append((time.monotonic(), frame))
            if frame.type == proto.TYPE_COMMAND:
                status = 0
                cmd, n = frame.payload[:2]
                params = frame.payload[2:]
                if n != len(params):
                    status = 2
                elif cmd == proto.CMD_SET_MODE:
                    self.mode = params[0]
                elif cmd == proto.CMD_SET_CHANNEL:
                    self.channel = params[0]
                elif cmd == proto.CMD_SET_BATTERY:
                    self.battery, self.state = params
                elif cmd == proto.CMD_CONFIG_BATTERY_SAMPLE:
                    self.period_ms, self.divider_ratio = struct.unpack("<HH", params)
                elif cmd == proto.CMD_SET_BATTERY_SOURCE:
                    self.battery_source = params[0]
                elif cmd == proto.CMD_SET_BLE_BATTERY_REPORT:
                    self.ble_battery_report = params[0]
                elif cmd in (proto.CMD_SET_USB_NAME, proto.CMD_SET_USB_IDS,
                             proto.CMD_SET_USB_MANUFACTURER,
                             proto.CMD_SET_USB_AUTO_SYNC,
                             proto.CMD_SET_BLE_IDS, proto.CMD_RF_TEST_START,
                             proto.CMD_RF_TEST_STOP, proto.CMD_FACTORY_RESET,
                             proto.CMD_SET_BLE_MANUFACTURER,
                             proto.CMD_SET_BLE_PRODUCT_NAME):
                    pass
                elif cmd not in (proto.CMD_GET_STATUS, proto.CMD_GET_BATTERY_VOLTAGE,
                                 proto.CMD_RF_TEST_GET_STATUS, proto.CMD_GET_BUILD_TIME):
                    status = 3
                self.rx.put(proto.encode(proto.TYPE_ACK, 0, bytes((frame.type, frame.seq, status))))
                if cmd in (proto.CMD_SET_USB_NAME, proto.CMD_SET_USB_IDS, proto.CMD_SET_USB_MANUFACTURER):
                    self.rx.put(proto.encode(proto.TYPE_EVENT, 2, bytes((proto.EVT_USB_CONFIG_RESULT, 3, cmd, frame.seq, self.usb_result))))
                if cmd == proto.CMD_GET_STATUS:
                    self.rx.put(proto.encode(proto.TYPE_STATUS, 1, bytes((self.mode, self.channel, 3, 0, self.battery, self.state, 1, 0))))
                elif cmd == proto.CMD_RF_TEST_GET_STATUS:
                    self.rx.put(proto.encode(proto.TYPE_RF_TEST_STATUS, 1,
                                             struct.pack("<BBBHbHB", 1, 1, 37, 2402, 6, 950, 0)))
                elif cmd == proto.CMD_GET_BATTERY_VOLTAGE:
                    payload = struct.pack("<BBHHHHH", self.battery_source, 1, 2048, 1800,
                                          1800 * self.divider_ratio // 10, self.period_ms, self.divider_ratio)
                    self.rx.put(proto.encode(proto.TYPE_BATTERY_VOLTAGE, 1, payload))
                elif cmd == proto.CMD_GET_BUILD_TIME:
                    self.rx.put(proto.encode(proto.TYPE_BUILD_TIME, 1, self.build_time))
            elif frame.type == proto.TYPE_RAW:
                self.rx.put(proto.encode(proto.TYPE_RAW, frame.seq, frame.payload))
    def read(self, timeout):
        try:
            return self.rx.get(timeout=timeout)
        except queue.Empty:
            return b""


def main():
    passed = failed = 0
    def check(ok, name):
        nonlocal passed, failed
        passed += bool(ok)
        failed += not ok
        print(f"{'PASS' if ok else 'FAIL'} {name}")
    check(proto.crc32(b"123456789") == 0xCBF43926, "CRC32标准向量")
    raw = bytes(range(32))
    encoded = proto.encode(proto.TYPE_RAW, 255, raw)
    check(len(encoded) == 42 and encoded[:6] == b"\xd3\x91\x03\x27\xff\x20", "固定线上格式")
    parser = proto.FrameParser()
    frames = []
    for b in encoded:
        frames.extend(parser.feed(bytes((b,))))
    check(frames == [proto.Frame(proto.TYPE_RAW, 255, raw)], "逐字节碎片")
    corrupted = bytearray(encoded)
    corrupted[-1] ^= 1
    parser = proto.FrameParser()
    frames = parser.feed(b"noise\xd3" + corrupted + encoded)
    check(len(frames) == 1 and parser.crc_errors == 1, "噪声坏CRC恢复")
    version = bytearray(encoded)
    version[2] = 2
    check(proto.FrameParser().feed(version) == [], "拒绝旧版本")
    check(proto.FrameParser().feed(b"\xaa\x55\x01\x00\x00\x00\x00\x00" + b"\xa5\x5a\x02\x03\x00\x00\x00\x00\x00\x00") == [], "拒绝两套旧帧头")
    parser = proto.FrameParser()
    parser.feed(encoded[:8], now=1.0)
    check(parser.feed(encoded, now=1.03) == [proto.Frame(proto.TYPE_RAW, 255, raw)] and parser.timeouts == 1, "20ms半帧超时")
    oversize = b"\xd3\x91\x03\x27\x00\x41"
    check(len(proto.FrameParser().feed(oversize + encoded)) == 1, "长度越界重同步")
    check(len(proto.encode(proto.TYPE_HID, 0, bytes((2, 0, 61)) + bytes(61))) == 74, "最大帧74字节")
    check(proto.FrameParser().feed(proto.encode(proto.TYPE_HID, 0, b"\x01" + bytes(8))) == [], "拒绝缺少flags和长度的HID")
    check(proto.FrameParser().feed(proto.encode(proto.TYPE_HID, 0, bytes((1, 1, 8)) + bytes(8))) == [], "拒绝非零保留flags")
    check(proto.FrameParser().feed(proto.encode(proto.TYPE_COMMAND, 0, b"\x3a\x01\x50")) == [], "拒绝旧电量单字节载荷")
    check(proto.FrameParser().feed(proto.encode(proto.TYPE_LED, 0, b"\x01\x00")) == [], "拒绝LED错误长度")
    try:
        proto.encode(proto.TYPE_HID, 0, bytes(65))
        check(False, "拒绝过长载荷")
    except ValueError:
        check(True, "拒绝过长载荷")
    battery_payload = struct.pack("<BBHHHHH", 1, 1, 2048, 1800, 9900, 1000, 55)
    battery_expected = dict(source=1, valid=1, raw=2048, pin_mv=1800,
                            battery_mv=9900, period_ms=1000, divider_ratio=55)
    check(proto.TYPE_NAMES[proto.TYPE_BATTERY_VOLTAGE] == "BATTERY_VOLTAGE" and
          proto.parse_battery_voltage(battery_payload) == battery_expected, "电池电压12字节小端解析")
    check(proto.FrameParser().feed(proto.encode(proto.TYPE_BATTERY_VOLTAGE, 7, battery_payload)) ==
          [proto.Frame(proto.TYPE_BATTERY_VOLTAGE, 7, battery_payload)], "电池电压帧解析")
    for payload in (b"", battery_payload[:-1], battery_payload + b"\0"):
        check(not proto.valid_payload(proto.TYPE_BATTERY_VOLTAGE, payload), "拒绝电池电压错误长度")
        try:
            proto.parse_battery_voltage(payload)
            check(False, "解析拒绝电池电压错误长度")
        except ValueError:
            check(True, "解析拒绝电池电压错误长度")
    for period_ms, divider_ratio in ((20, 10), (20, 640), (60000, 10), (60000, 640), (200, 55)):
        payload = bytes((proto.CMD_CONFIG_BATTERY_SAMPLE, 4)) + struct.pack("<HH", period_ms, divider_ratio)
        check(proto.valid_payload(proto.TYPE_COMMAND, payload), "采样参数协议边界合法")
    for period_ms, divider_ratio in ((19, 10), (60001, 10), (20, 9), (20, 641)):
        payload = bytes((proto.CMD_CONFIG_BATTERY_SAMPLE, 4)) + struct.pack("<HH", period_ms, divider_ratio)
        check(not proto.valid_payload(proto.TYPE_COMMAND, payload), "拒绝采样参数协议越界")
    for params in (b"", bytes(3), bytes(5)):
        check(not proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_CONFIG_BATTERY_SAMPLE, len(params))) + params),
              "拒绝采样配置错误长度")
    for source in (0, 1, 2, 255):
        check(proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_SET_BATTERY_SOURCE, 1, source))) == (source in (0, 1)),
              "电池来源协议边界")
    for params in (b"", bytes(2)):
        check(not proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_SET_BATTERY_SOURCE, len(params))) + params),
              "拒绝电池来源错误长度")
    check(proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_GET_BATTERY_VOLTAGE, 0))) and
          not proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_GET_BATTERY_VOLTAGE, 1, 0))), "电压查询必须无参数")
    build_payload = struct.pack("<HBBBBBB", 2026, 12, 22, 10, 55, 0, 0)
    build_expected = dict(year=2026, month=12, day=22, hour=10, minute=55, second=0,
                          text="2026-12-22 10:55:00")
    check(proto.TYPE_NAMES[proto.TYPE_BUILD_TIME] == "BUILD_TIME" and
          proto.parse_build_time(build_payload) == build_expected, "编译时间8字节小端解析")
    check(proto.FrameParser().feed(proto.encode(proto.TYPE_BUILD_TIME, 3, build_payload)) ==
          [proto.Frame(proto.TYPE_BUILD_TIME, 3, build_payload)], "编译时间帧解析")
    for payload in (b"", build_payload[:-1], build_payload + b"\0"):
        check(not proto.valid_payload(proto.TYPE_BUILD_TIME, payload), "拒绝编译时间错误长度")
    for invalid in (struct.pack("<HBBBBBB", 2026, 13, 1, 0, 0, 0, 0),
                    struct.pack("<HBBBBBB", 2026, 2, 30, 0, 0, 0, 0),
                    struct.pack("<HBBBBBB", 2026, 1, 1, 24, 0, 0, 0),
                    struct.pack("<HBBBBBB", 2026, 1, 1, 0, 0, 0, 1)):
        try:
            proto.parse_build_time(invalid)
            check(False, "解析拒绝非法编译时间字段")
        except ValueError:
            check(True, "解析拒绝非法编译时间字段")
    check(proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_GET_BUILD_TIME, 0))) and
          not proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_GET_BUILD_TIME, 1, 0))),
          "编译时间查询必须无参数")
    for enabled in (0, 1):
        check(proto.valid_payload(proto.TYPE_COMMAND,
                                  bytes((proto.CMD_SET_BLE_BATTERY_REPORT, 1, enabled))),
              "蓝牙电量上报开关边界合法")
    for payload in (bytes((proto.CMD_SET_BLE_BATTERY_REPORT, 0)),
                    bytes((proto.CMD_SET_BLE_BATTERY_REPORT, 2, 0))):
        check(not proto.valid_payload(proto.TYPE_COMMAND, payload), "拒绝蓝牙电量上报开关错误长度")
    check(proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_FACTORY_RESET, 0))) and
          not proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_FACTORY_RESET, 1, 0))),
          "工厂复位必须无参数")
    for cmd in (proto.CMD_SET_BLE_MANUFACTURER, proto.CMD_SET_BLE_PRODUCT_NAME):
        for text in ("", "A", "N" * proto.BLE_TEXT_MAX):
            check(proto.valid_payload(proto.TYPE_COMMAND, bytes((cmd, len(text))) + text.encode()),
                  "DIS名称协议边界合法")
        for text in ("N" * (proto.BLE_TEXT_MAX + 1), "bad\nname"):
            check(not proto.valid_payload(proto.TYPE_COMMAND, bytes((cmd, len(text))) + text.encode()),
                  "拒绝非法DIS名称")
    for event_id, params in ((proto.EVT_LINK_STATE_CHANGED, bytes((0, 2, 3))),
                             (proto.EVT_BATTERY_LOW, bytes((15, 4))),
                             (proto.EVT_CHARGE_CHANGED, bytes((1,)))):
        frame_payload = bytes((event_id, len(params))) + params
        check(proto.FrameParser().feed(proto.encode(proto.TYPE_EVENT, 9, frame_payload)) ==
              [proto.Frame(proto.TYPE_EVENT, 9, frame_payload)], "状态事件帧解析")
    parsed = proto.parse_event(bytes((proto.EVT_LINK_STATE_CHANGED, 3, 0, 2, 3)))
    check(parsed["name"] == "LINK_STATE_CHANGED" and parsed["link_state"] == 3 and parsed["channel"] == 2,
          "链路状态事件解析")
    parsed = proto.parse_event(bytes((proto.EVT_BATTERY_LOW, 2, 15, 4)))
    check(parsed["battery_percent"] == 15 and parsed["battery_state"] == 4, "低电量事件解析")
    parsed = proto.parse_event(bytes((proto.EVT_CHARGE_CHANGED, 1, 1)))
    check(parsed["battery_state"] == 1, "充电变化事件解析")
    rf_payload = struct.pack("<BBBHbHB", 1, 1, 37, 2402, 6, 950, 0)
    check(proto.parse_rf_test_status(rf_payload)["frequency_mhz"] == 2402, "射频状态9字节解析")
    check(not proto.valid_payload(proto.TYPE_RF_TEST_STATUS, rf_payload[:-1]), "拒绝射频状态错误长度")
    for mode, channel, power, duration in ((1, 0, -10, 100), (1, 39, 10, 60000)):
        payload = bytes((proto.CMD_RF_TEST_START, 5, mode, channel)) + struct.pack("<bH", power, duration)
        check(proto.valid_payload(proto.TYPE_COMMAND, payload), "射频启动参数边界合法")
    for mode, channel, power, duration in ((2, 0, 0, 100), (1, 40, 0, 100), (1, 0, 11, 100), (1, 0, 0, 99), (1, 0, 0, 60001)):
        payload = bytes((proto.CMD_RF_TEST_START, 5, mode, channel)) + struct.pack("<bH", power, duration)
        check(not proto.valid_payload(proto.TYPE_COMMAND, payload), "拒绝越界射频启动参数")
    transport = MockTransport()
    with BridgeLink(transport) as link:
        client = BridgeClient(link)
        check(client.get_status()["connected"], "查询ACK与STATUS独立")
        client.rf_test_start(1, 37, 6, 1000)
        check(transport.sent[-1][1].payload == bytes((proto.CMD_RF_TEST_START, 5, 1, 37)) + struct.pack("<bH", 6, 1000),
              "射频启动客户端小端编码")
        client.rf_test_stop()
        check(transport.sent[-1][1].payload == bytes((proto.CMD_RF_TEST_STOP, 0)), "射频停止无参数")
        rf_status = client.get_rf_test_status()
        check(rf_status["active"] and rf_status["channel"] == 37 and rf_status["frequency_mhz"] == 2402,
              "射频状态查询")
        for mode, channel, power, duration in ((2, 37, 6, 1000), (1, 40, 6, 1000), (1, 37, 11, 1000), (1, 37, 6, 99)):
            try:
                client.rf_test_start(mode, channel, power, duration)
                check(False, "客户端拒绝非法射频参数")
            except ValueError:
                check(True, "客户端拒绝非法射频参数")
        result = client.set_usb_name("Receiver Test")
        check(result.payload[2] == proto.CMD_SET_USB_NAME and result.payload[4] == 0, "USB名称等待接收器完成事件")
        result = client.set_usb_ids(0x3A27, 0xFFC1)
        check(result.payload[2] == proto.CMD_SET_USB_IDS and result.payload[4] == 0, "USB VID/PID等待接收器完成事件")
        result = client.set_usb_manufacturer("3Thihk")
        check(result.payload[2] == proto.CMD_SET_USB_MANUFACTURER and result.payload[4] == 0,
              "USB厂商名等待接收器完成事件")
        for name in ("A", "M" * 21):
            payload = bytes((proto.CMD_SET_USB_MANUFACTURER, len(name))) + name.encode()
            check(proto.valid_payload(proto.TYPE_COMMAND, payload), "USB厂商名协议边界合法")
        for name in ("", "M" * 22, "   ", "bad\nname"):
            payload = bytes((proto.CMD_SET_USB_MANUFACTURER, len(name))) + name.encode()
            check(not proto.valid_payload(proto.TYPE_COMMAND, payload), "拒绝非法USB厂商名")
        check(transport.sent[-1][1].payload == bytes((proto.CMD_SET_USB_MANUFACTURER, 6)) + b"3Thihk",
              "USB厂商名客户端编码")
        for enabled, expected in ((True, 1), (False, 0), (1, 1), (0, 0)):
            client.set_usb_auto_sync(enabled)
            check(transport.sent[-1][1].payload == bytes((proto.CMD_SET_USB_AUTO_SYNC, 1, expected)),
                  "USB自动同步开关编码")
        for invalid in (2, -1, "on"):
            sent_count = len(transport.sent)
            try:
                client.set_usb_auto_sync(invalid)
                check(False, "客户端拒绝非法USB自动同步开关")
            except ValueError:
                check(len(transport.sent) == sent_count, "客户端拒绝非法USB自动同步开关")
        for value in (0, 1):
            check(proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_SET_USB_AUTO_SYNC, 1, value))),
                  "USB自动同步开关协议边界合法")
        for payload in (bytes((proto.CMD_SET_USB_AUTO_SYNC, 0)), bytes((proto.CMD_SET_USB_AUTO_SYNC, 1, 2)),
                        bytes((proto.CMD_SET_USB_AUTO_SYNC, 2, 0, 0))):
            check(not proto.valid_payload(proto.TYPE_COMMAND, payload), "拒绝非法USB自动同步开关")
        for vid, pid in ((1, 1), (0x3A27, 0xFFC0), (65535, 65535)):
            payload = bytes((proto.CMD_SET_BLE_IDS, 4)) + struct.pack("<HH", vid, pid)
            check(proto.valid_payload(proto.TYPE_COMMAND, payload), "蓝牙VID/PID协议边界合法")
        for vid, pid in ((0, 1), (1, 0)):
            payload = bytes((proto.CMD_SET_BLE_IDS, 4)) + struct.pack("<HH", vid, pid)
            check(not proto.valid_payload(proto.TYPE_COMMAND, payload), "拒绝蓝牙零VID/PID")
        for params in (b"", bytes(3), bytes(5)):
            check(not proto.valid_payload(proto.TYPE_COMMAND, bytes((proto.CMD_SET_BLE_IDS, len(params))) + params),
                  "拒绝蓝牙VID/PID错误长度")
        ack = client.set_ble_ids(0x1234, 0x5678)
        check(transport.sent[-1][1].payload == bytes((proto.CMD_SET_BLE_IDS, 4)) + struct.pack("<HH", 0x1234, 0x5678),
              "蓝牙VID/PID客户端小端编码")
        check(ack.payload == bytes((proto.TYPE_COMMAND, transport.sent[-1][1].seq, 0)), "蓝牙VID/PID同步ACK")
        for vid, pid in ((0, 1), (1, 0), (65536, 1)):
            sent_count = len(transport.sent)
            try:
                client.set_ble_ids(vid, pid)
                check(False, "客户端拒绝非法蓝牙标识")
            except ValueError:
                check(len(transport.sent) == sent_count, "客户端拒绝非法蓝牙标识")
        client.set_ble_battery_report(False)
        check(transport.sent[-1][1].payload == bytes((proto.CMD_SET_BLE_BATTERY_REPORT, 1, 0)) and
              transport.ble_battery_report == 0, "蓝牙电量上报开关编码")
        client.set_ble_battery_report(True)
        check(transport.sent[-1][1].payload == bytes((proto.CMD_SET_BLE_BATTERY_REPORT, 1, 1)) and
              transport.ble_battery_report == 1, "蓝牙电量上报开启编码")
        for invalid in (2, -1, "on"):
            sent_count = len(transport.sent)
            try:
                client.set_ble_battery_report(invalid)
                check(False, "客户端拒绝非法蓝牙电量上报开关")
            except ValueError:
                check(len(transport.sent) == sent_count, "客户端拒绝非法蓝牙电量上报开关")
        client.set_ble_manufacturer("TestMfg")
        check(transport.sent[-1][1].payload == bytes((proto.CMD_SET_BLE_MANUFACTURER, 7)) + b"TestMfg",
              "制造商名称客户端编码")
        client.set_ble_product_name("")
        check(transport.sent[-1][1].payload == bytes((proto.CMD_SET_BLE_PRODUCT_NAME, 0)),
              "产品名称空参数恢复默认编码")
        for value in ("X" * (proto.BLE_TEXT_MAX + 1), "中文", "bad\nname", "   "):
            sent_count = len(transport.sent)
            try:
                client.set_ble_product_name(value)
                check(False, "客户端拒绝非法DIS名称")
            except ValueError:
                check(len(transport.sent) == sent_count, "客户端拒绝非法DIS名称")
        client.factory_reset()
        check(transport.sent[-1][1].payload == bytes((proto.CMD_FACTORY_RESET, 0)), "工厂复位命令编码")
        transport.usb_result = 7
        try:
            client.set_usb_ids(0x3A27, 0xFFC1)
            check(False, "接收器落盘失败不能仅凭UART ACK判成功")
        except Exception as error:
            check(getattr(error, "code", None) == 7, "接收器落盘失败不能仅凭UART ACK判成功")
        transport.usb_result = 0
        for invalid in ("", " " * 3, "X" * 22, "bad\nname"):
            try:
                client.set_usb_name(invalid)
                check(False, "拒绝非法USB名称")
            except ValueError:
                check(True, "拒绝非法USB名称")
        for vid, pid in ((0, 1), (1, 0), (65536, 1)):
            try:
                client.set_usb_ids(vid, pid)
                check(False, "拒绝非法USB标识")
            except ValueError:
                check(True, "拒绝非法USB标识")
        client.set_mode(1)
        client.set_channel(2)
        client.set_battery(67, 3)
        status = client.get_status()
        check(status["mode"] == 1 and status["channel"] == 2 and status["battery"] == 67 and status["battery_state"] == 3, "模式三槽电量")
        for period_ms, divider_ratio in ((20, 10), (20, 640), (60000, 10), (60000, 640), (200, 55)):
            client.config_battery_sample(period_ms, divider_ratio)
            check(transport.sent[-1][1].payload == bytes((proto.CMD_CONFIG_BATTERY_SAMPLE, 4)) +
                  struct.pack("<HH", period_ms, divider_ratio), "采样配置客户端边界与小端编码")
        for period_ms, divider_ratio in ((19, 10), (60001, 10), (20, 9), (20, 641), (-1, 10), (65536, 10)):
            sent_count = len(transport.sent)
            try:
                client.config_battery_sample(period_ms, divider_ratio)
                check(False, "客户端拒绝采样参数越界且不发送")
            except ValueError:
                check(len(transport.sent) == sent_count, "客户端拒绝采样参数越界且不发送")
        for source in (0, 1):
            client.set_battery_source(source)
            check(transport.sent[-1][1].payload == bytes((proto.CMD_SET_BATTERY_SOURCE, 1, source)), "电池来源客户端编码")
        for source in (-1, 2, 255):
            sent_count = len(transport.sent)
            try:
                client.set_battery_source(source)
                check(False, "客户端拒绝电池来源越界且不发送")
            except ValueError:
                check(len(transport.sent) == sent_count, "客户端拒绝电池来源越界且不发送")
        client.config_battery_sample(1000, 55)
        stale = proto.Frame(proto.TYPE_BATTERY_VOLTAGE, 0, bytes(12))
        preserved = proto.Frame(proto.TYPE_LED, 0, b"\x01")
        link.events.put(stale)
        link.events.put(preserved)
        check(client.get_battery_voltage() == battery_expected, "电池电压查询清旧事件并等待新响应")
        check(link.wait_event(proto.TYPE_LED) == preserved, "电压查询保留其他类型事件")
        check(transport.sent[-1][1].payload == bytes((proto.CMD_GET_BATTERY_VOLTAGE, 0)), "电压查询无参数编码")
        stale_build = proto.Frame(proto.TYPE_BUILD_TIME, 0, bytes(8))
        link.events.put(stale_build)
        link.events.put(preserved)
        check(client.get_build_time() == build_expected, "编译时间查询清旧事件并等待新响应")
        check(link.wait_event(proto.TYPE_LED) == preserved, "编译时间查询保留其他类型事件")
        check(transport.sent[-1][1].payload == bytes((proto.CMD_GET_BUILD_TIME, 0)), "编译时间查询无参数编码")
        client.raw(raw)
        check(link.wait_event(proto.TYPE_RAW).payload == raw, "32字节VIA双向Mock")
        for invalid in (b"", bytes(31), bytes(33)):
            try:
                client.raw(invalid)
                check(False, "拒绝非32字节RAW")
            except ValueError:
                check(True, "拒绝非32字节RAW")
        client.hid_keyboard([4])
        client.hid_keyboard([])
        check([f.payload for _, f in transport.sent[-2:]] == [b"\x01\x00\x08\x00\x00\x04\x00\x00\x00\x00\x00", b"\x01\x00\x08" + bytes(8)], "按下释放FIFO顺序")
        nkro = bytes(26) + b"\x01" + bytes(4)
        client.hid_report(2, nkro)
        check(transport.sent[-1][1].payload == bytes((2, 0, 31)) + nkro, "完整NKRO含usage200")
        try:
            client.hid_report(2, bytes(16))
            check(False, "拒绝旧16字节NKRO")
        except ValueError:
            check(True, "拒绝旧16字节NKRO")
        errors = []
        def worker():
            try:
                for _ in range(20):
                    link.request(proto.CMD_GET_STATUS)
            except Exception as e:
                errors.append(e)
        workers = [threading.Thread(target=worker) for _ in range(3)]
        for thread in workers:
            thread.start()
        for thread in workers:
            thread.join()
        check(not errors, "并发命令ACK匹配")
        times = [t for t, _ in transport.sent]
        check(all(b-a >= 0.0009 for a, b in zip(times, times[1:])), "出帧间隔真实write时间")
        for _ in range(260):
            link.request(proto.CMD_GET_STATUS)
        check(any(f.seq == 255 for _, f in transport.sent) and any(f.seq == 0 for _, f in transport.sent[256:]), "SEQ环绕")
    parser = proto.FrameParser()
    stress_fail = 0
    begin = time.monotonic()
    for i in range(100000):
        payload = struct.pack("<I", i) + bytes(28)
        frames = parser.feed(proto.encode(proto.TYPE_RAW, i & 255, payload))
        stress_fail += frames != [proto.Frame(proto.TYPE_RAW, i & 255, payload)]
        if (i + 1) % 10000 == 0:
            print(f"压力进度 {i+1}/100000 通过={i+1-stress_fail} 失败={stress_fail} CRC错误={parser.crc_errors}")
    check(stress_fail == 0 and parser.frames == 100000, "十万帧编解码与序号压力")
    print(f"汇总 {passed}通过 / {failed}失败，压力耗时{time.monotonic()-begin:.3f}s；仅Mock/协议软件验证")
    return int(failed > 0)

if __name__ == "__main__":
    raise SystemExit(main())
