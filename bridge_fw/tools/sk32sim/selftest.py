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
                elif cmd != proto.CMD_GET_STATUS:
                    status = 3
                self.rx.put(proto.encode(proto.TYPE_ACK, 0, bytes((frame.type, frame.seq, status))))
                if cmd == proto.CMD_GET_STATUS:
                    self.rx.put(proto.encode(proto.TYPE_STATUS, 1, bytes((self.mode, self.channel, 3, 0, self.battery, self.state, 1, 0))))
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
    transport = MockTransport()
    with BridgeLink(transport) as link:
        client = BridgeClient(link)
        check(client.get_status()["connected"], "查询ACK与STATUS独立")
        client.set_mode(1)
        client.set_channel(2)
        client.set_battery(67, 3)
        status = client.get_status()
        check(status["mode"] == 1 and status["channel"] == 2 and status["battery"] == 67 and status["battery_state"] == 3, "模式三槽电量")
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
