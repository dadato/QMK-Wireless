"""直接按 BOOT v3 帧协议（web/ota/js/frame.js + serial_ota.js）用 pyserial 烧写模组。"""
import os
import struct
import sys
import time
import zlib

import serial

SOF0, SOF1, VER = 0xD3, 0x91, 3
MAX_PAYLOAD = 64
T_STATUS, T_COMMAND, T_ACK = 0x20, 0x22, 0x23
C_GET_STATUS, C_ENTER_BOOT = 0x38, 0x08
C_FW_BEGIN, C_FW_DATA, C_FW_END, C_FW_ABORT = 0x21, 0x22, 0x23, 0x24
BOOT_MODE = 5
MIN_GAP = 0.005
CHUNK_MAX = 56
MODULE_MAX_IMAGE = 160 * 1024
_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(_ROOT, "build", "module-fr2012a", "bridge_module.bin")


def crc32(b):
    return zlib.crc32(b) & 0xFFFFFFFF


def encode(ftype, seq, payload=b""):
    body = bytes([VER, ftype, seq & 0xFF, len(payload)]) + payload
    return bytes([SOF0, SOF1]) + body + struct.pack("<I", crc32(body))


def build_command(cmd, params=b""):
    return bytes([cmd, len(params)]) + params


class Ota:
    def __init__(self, port, baud=921600):
        self.ser = serial.Serial(port, baud, timeout=0.05, write_timeout=2)
        self.buf = bytearray()
        self.seq = 0
        self.last_tx = 0.0
        self.status_q = []
        self.chunk_max = CHUNK_MAX

    def close(self):
        try:
            self.ser.close()
        except Exception:
            pass

    def _frames(self):
        out = []
        buf = self.buf
        while True:
            start = -1
            for k in range(len(buf) - 1):
                if buf[k] == SOF0 and buf[k + 1] == SOF1:
                    start = k
                    break
            if start < 0:
                self.buf = bytearray([SOF0]) if (buf and buf[-1] == SOF0) else bytearray()
                return out
            if start:
                del buf[:start]
            if len(buf) < 6:
                return out
            if buf[2] != VER or buf[5] > MAX_PAYLOAD:
                del buf[0]
                continue
            total = 10 + buf[5]
            if len(buf) < total:
                return out
            raw = bytes(buf[:total])
            body = raw[2:6 + raw[5]]
            if crc32(body) != struct.unpack("<I", raw[6 + raw[5]:total])[0]:
                del buf[0]
                continue
            out.append((raw[3], raw[4], raw[6:6 + raw[5]]))
            del buf[:total]

    def _pump(self, until):
        got = []
        while time.time() < until:
            d = self.ser.read(64)
            if d:
                if os.environ.get("OTA_DEBUG"):
                    print("  rx:", d.hex(" "))
                self.buf.extend(d)
                got.extend(self._frames())
        return got

    def _write(self, raw):
        wire = len(raw) * 10 / self.ser.baudrate
        wait = max(MIN_GAP, wire + 0.0005) - (time.time() - self.last_tx)
        if wait > 0:
            time.sleep(wait)
        self.ser.write(raw)
        self.last_tx = time.time()

    def request(self, cmd, params=b"", timeout=0.8, retries=1):
        self.seq = (self.seq + 1) & 0xFF
        seq = self.seq
        raw = encode(T_COMMAND, seq, build_command(cmd, params))
        for attempt in range(retries + 1):
            self._write(raw)
            deadline = time.time() + timeout
            acked = False
            while time.time() < deadline and not acked:
                # 一批 RX 里可能 ACK 紧跟 STATUS：必须先把整批帧都归档再返回，
                # 否则 STATUS 会被提前 return 丢掉，导致 getStatus 永远等不到。
                for t, s, p in self._pump(min(deadline, time.time() + 0.02)):
                    if t == T_STATUS and len(p) == 8:
                        self.status_q.append(p)
                    elif t == T_ACK and len(p) == 3:
                        if p[0] == T_COMMAND and p[1] == seq:
                            if p[2] != 0:
                                raise RuntimeError("cmd 0x%02X 返回错误 status=%d" % (cmd, p[2]))
                            acked = True
            if acked:
                return True
            if attempt < retries:
                print("  WARN cmd 0x%02X 无 ACK，重发 seq=%d" % (cmd, seq))
        raise RuntimeError("cmd 0x%02X 等待 ACK 超时" % cmd)

    def take_status(self, timeout=1.2):
        if self.status_q:
            return self.status_q.pop(0)
        deadline = time.time() + timeout
        while time.time() < deadline:
            self._pump(min(deadline, time.time() + 0.02))
            if self.status_q:
                return self.status_q.pop(0)
        raise RuntimeError("等待 STATUS 超时")

    def get_status(self, timeout=0.8, retries=1):
        self.status_q = []
        self.request(C_GET_STATUS, b"", timeout, retries)
        p = self.take_status(timeout + 0.4)
        if p[0] == BOOT_MODE:
            ver = "%d.%d.%d" % (p[2], p[3], p[4])
            return {"boot": True, "role": p[1], "version": ver,
                    "versionCode": (p[2] << 16) | (p[3] << 8) | p[4],
                    "chunkMax": p[5], "appValid": p[6] != 0}
        return {"boot": False, "mode": p[0], "battery": p[4]}

    def enter_boot(self, timeout=8.0):
        st = None
        try:
            st = self.get_status(0.8, 1)
        except Exception as e:
            print("  getStatus:", e)
        if st and st["boot"]:
            print("已在 BOOT v%s 分片 %dB" % (st["version"], st["chunkMax"]))
            self.chunk_max = st["chunkMax"]
            return st
        print("当前 APP mode=%s，发送 ENTER_BOOT" % (st or {}).get("mode"))
        try:
            self.request(C_ENTER_BOOT, b"", 1.2, 1)
        except Exception as e:
            print("  ENTER_BOOT:", e)
        deadline = time.time() + timeout
        # 复位条件是「≥20ms 且 UART 空闲」：先静默等待，别用 GET_STATUS 把链路占忙。
        time.sleep(2.0)
        while time.time() < deadline:
            try:
                s = self.get_status(0.6, 0)
                print("  poll: boot=%s mode=%s" % (s.get("boot"), s.get("mode")))
                if s["boot"]:
                    print("已进入 BOOT v%s 分片 %dB" % (s["version"], s["chunkMax"]))
                    self.chunk_max = s["chunkMax"]
                    return s
            except Exception as e:
                print("  poll:", e)
            time.sleep(0.5)
        raise RuntimeError("未能进入 BOOT")

    def flash(self, path):
        raw = open(path, "rb").read()
        total = (len(raw) + 3) // 4 * 4
        data = raw + b"\xff" * (total - len(raw))
        if total > MODULE_MAX_IMAGE:
            raise RuntimeError("镜像 %dB 超过模组上限 %dB" % (total, MODULE_MAX_IMAGE))
        crc = crc32(data)
        self.enter_boot()
        print("镜像 %dB → 补齐 %dB, CRC32 0x%08X" % (len(raw), total, crc))
        self.request(C_FW_BEGIN, struct.pack("<II", total, crc), 1.5, 2)
        n = self.chunk_max - self.chunk_max % 4
        print("FW_BEGIN 通过，分片 %dB，共 %d 帧" % (n, (total + n - 1) // n))
        t0 = time.time()
        off = 0
        while off < total:
            self.request(C_FW_DATA, struct.pack("<I", off) + data[off:off + n], 1.5, 4)
            off += n
            if (off // n) % 250 == 0:
                print("  %d/%d B  %.1fs" % (off, total, time.time() - t0))
        print("数据发送完毕 %.1fs，FW_END" % (time.time() - t0))
        self.request(C_FW_END, b"", 2.0, 0)
        time.sleep(0.5)
        deadline = time.time() + 12
        while time.time() < deadline:
            try:
                s = self.get_status(0.7, 0)
                if not s["boot"]:
                    print("新 APP 已应答 STATUS mode=%s — 升级完成" % s["mode"])
                    return True
            except Exception:
                pass
            time.sleep(0.3)
        raise RuntimeError("FW_END 后未等到新 APP")


if __name__ == "__main__":
    port = sys.argv[1] if len(sys.argv) > 1 else "COM11"
    o = Ota(port)
    try:
        o.flash(BIN)
    finally:
        o.close()