"""BLE 私有桥上的 VIA 功能面实测。

链路：bleak(BLE 中央) -> 模组 0xFFF0/0xFFF1/0xFFF2 -> 模组 UART(COM11) -> 本脚本扮演 LD7。
覆盖：协议版本/层数/全键表、宏区、RGB 自定义值、整层写入、自定义键码、
      越界写、未知命令、缓冲越界、连改压力、超长宏、EEPROM 复位。
"""
import asyncio
import struct
import sys
import time
import zlib

from bleak import BleakClient
from bleak.backends.device import BLEDevice

ADDR = sys.argv[1] if len(sys.argv) > 1 else 'C0:11:13:6A:F6:71'
UUID_SVC = '0000fff0-0000-1000-8000-00805f9b34fb'
UUID_RX = '0000fff1-0000-1000-8000-00805f9b34fb'
UUID_TX = '0000fff2-0000-1000-8000-00805f9b34fb'

TYPE_RAW = 0x27
LAYERS = 4
COLS = 7
DEFAULT_L0 = [0x1D, 0x1B, 0x06, 0x19, 0x04, 0xE0, 0x28]
LAYER_BYTES = COLS * 2
MACRO_SIZE = 1024

PASS, FAIL = [], []


def check(name, cond, detail=''):
    (PASS if cond else FAIL).append(name)
    print(('PASS  ' if cond else 'FAIL  ') + name + (('  |  ' + detail) if detail else ''), flush=True)


def u16(p, i):
    return (p[i] << 8) | p[i + 1]


class Kb:
    """LD7 键盘侧：VIA 语义的最小实现，跑在模组 UART 的另一端。"""

    def __init__(self):
        self.reset()

    def reset(self):
        self.keymap = [[0] * LAYERS for _ in range(COLS)]
        for c in range(COLS):
            self.keymap[c][0] = DEFAULT_L0[c]
        self.macro = bytearray(MACRO_SIZE)
        self.rgb = {'bright': 120, 'effect': 0, 'speed': 128, 'hue': 0, 'sat': 255}

    def flat(self):
        out = bytearray()
        for layer in range(LAYERS):
            for c in range(COLS):
                out += struct.pack('>H', self.keymap[c][layer])
        return out

    def apply_flat(self, off, data):
        for i, b in enumerate(data):
            pos = off + i
            if pos >= LAYERS * LAYER_BYTES:
                break
            layer = pos // LAYER_BYTES
            col = (pos % LAYER_BYTES) // 2
            kc = self.keymap[col][layer]
            if (pos % 2) == 0:
                kc = (kc & 0x00FF) | (b << 8)
            else:
                kc = (kc & 0xFF00) | b
            self.keymap[col][layer] = kc

    def handle(self, req):
        # VIA 的 _hidCommand 会把响应前 len(req) 字节与请求逐字节比对，
        # 所以响应必须先把整个请求原样回显，再在回显区之后填数据。
        p = bytearray(bytes(req[:32]).ljust(32, b'\x00'))
        cmd = req[0]
        if cmd == 0x01:                      # GET_PROTOCOL_VERSION
            p[0], p[1], p[2] = 0x01, 0x00, 0x0D
        elif cmd == 0x11:                    # GET_LAYER_COUNT
            p[0], p[1] = 0x11, LAYERS
        elif cmd == 0x02:                    # GET_KEYBOARD_VALUE
            what = req[1]
            p[0], p[1] = 0x02, what
            if what == 0x00:                 # uptime
                p[2:6] = struct.pack('>I', 12345)
            elif what == 0x01:               # layout options
                p[2:6] = b'\x00\x00\x00\x00'
            elif what == 0x02:               # switch matrix state
                p[2] = 0
            elif what == 0x03:               # firmware version
                p[2:6] = bytes((0, 0, 1, 0))
            elif what == 0x06:               # keycodes version（BCD，VIA 3 只接受 8..9）
                p[2:6] = bytes((0, 0, 0, 9))
        elif cmd == 0x03:                    # SET_KEYBOARD_VALUE
            p[0], p[1] = 0x03, req[1]
        elif cmd == 0x04:                    # GET_KEYCODE
            layer, row, col = req[1], req[2], req[3]
            kc = self.keymap[col][layer] if (layer < LAYERS and row == 0 and col < COLS) else 0
            p[0] = 0x04
            p[4], p[5] = (kc >> 8) & 0xFF, kc & 0xFF
        elif cmd == 0x05:                    # SET_KEYCODE
            layer, row, col = req[1], req[2], req[3]
            if layer < LAYERS and row == 0 and col < COLS:
                self.keymap[col][layer] = u16(req, 4)
            p[0] = 0x05
        elif cmd in (0x12, 0x13):            # KEYMAP_GET/SET_BUFFER
            off = u16(req, 1)
            n = req[3]
            flat = self.flat()
            if cmd == 0x12:
                chunk = flat[off:off + n]
                p[0] = 0x12
                p[4:4 + len(chunk)] = chunk
            else:
                self.apply_flat(off, req[4:4 + n])
                p[0] = 0x13
        elif cmd == 0x0C:                    # MACRO_GET_COUNT
            p[0], p[1] = 0x0C, 16
        elif cmd == 0x0D:                    # MACRO_GET_BUFFER_SIZE
            p[0] = 0x0D
            p[1], p[2] = (MACRO_SIZE >> 8) & 0xFF, MACRO_SIZE & 0xFF
        elif cmd in (0x0E, 0x0F):            # MACRO_GET/SET_BUFFER
            off = u16(req, 1)
            n = req[3]
            if cmd == 0x0E:
                chunk = bytes(self.macro[off:off + n])
                p[0] = 0x0E
                p[4:4 + len(chunk)] = chunk
            else:
                self.macro[off:off + n] = req[4:4 + n]
                p[0] = 0x0F
        elif cmd == 0x07:                    # CUSTOM_SET
            what, val = req[2], req[3]
            if what == 1:
                self.rgb['bright'] = val
            elif what == 2:
                self.rgb['effect'] = val
            elif what == 3:
                self.rgb['speed'] = val
            elif what == 4:
                self.rgb['hue'], self.rgb['sat'] = val, req[4]
            p[0] = 0x07
        elif cmd == 0x08:                    # CUSTOM_GET
            what = req[2]
            p[0] = 0x08
            if what == 4:
                p[3], p[4] = self.rgb['hue'], self.rgb['sat']
            else:
                p[3] = {1: self.rgb['bright'], 2: self.rgb['effect'],
                        3: self.rgb['speed']}.get(what, 0)
        elif cmd == 0x09:                    # CUSTOM_SAVE
            p[0] = 0x09
        elif cmd == 0x0A:                    # EEPROM_RESET
            self.reset()
            p[0] = 0x0A
        else:
            p[0] = 0xFF                      # UNHANDLED
        return bytes(p)


class Bridge:
    """bleak GATT 侧 + 模组 UART 侧，两端各自收发 32B VIA 报文。"""

    def __init__(self, cli, ser):
        self.cli = cli
        self.ser = ser
        self.kb = Kb()
        self.pending = []
        self.buf = bytearray()
        self.raw_in = 0
        self.seq = 0
        self.stop = False
        self.task = None

    def on_notify(self, _char, data):
        raw = bytes(data)
        if len(raw) < 10 or raw[:2] != b'\xD3\x91' or raw[3] != TYPE_RAW:
            return
        payload = raw[6:6 + raw[5]]
        if len(payload) == 32:
            self.pending.append(payload)

    def parse(self):
        out = []
        buf = self.buf
        while True:
            i = buf.find(b'\xD3\x91')
            if i < 0:
                buf.clear()
                break
            if i:
                del buf[:i]
            if len(buf) < 6:
                break
            if buf[2] != 3 or buf[5] > 64:
                del buf[0]
                continue
            total = 10 + buf[5]
            if len(buf) < total:
                break
            raw = bytes(buf[:total])
            body = raw[2:total - 4]
            if (zlib.crc32(body) & 0xFFFFFFFF) != struct.unpack('<I', raw[total - 4:])[0]:
                del buf[0]
                continue
            out.append((raw[3], raw[4], raw[6:total - 4]))
            del buf[:total]
        return out

    async def pump(self):
        while not self.stop:
            d = self.ser.read(256)
            if d:
                self.buf.extend(d)
                for typ, _seq, p in self.parse():
                    if typ == TYPE_RAW and len(p) == 32:
                        self.raw_in += 1
                        reply = self.kb.handle(p)
                        body = bytes((3, TYPE_RAW, self.seq & 0xFF, 32)) + reply
                        self.seq = (self.seq + 1) & 255
                        self.ser.write(b'\xD3\x91' + body +
                                       struct.pack('<I', zlib.crc32(body) & 0xFFFFFFFF))
                        self.ser.flush()
            await asyncio.sleep(0.001)

    async def xfer(self, req, timeout=1.2):
        assert len(req) == 32
        self.pending.clear()
        body = bytes((3, TYPE_RAW, self.seq & 0xFF, 32)) + bytes(req)
        self.seq = (self.seq + 1) & 255
        frame = b'\xD3\x91' + body + struct.pack('<I', zlib.crc32(body) & 0xFFFFFFFF)
        await self.cli.write_gatt_char(UUID_RX, frame, response=True)
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if self.pending:
                return self.pending[0]
            await asyncio.sleep(0.002)
        return None


def req(*b):
    p = bytearray(32)
    p[:len(b)] = bytes(b)
    return bytes(p)


def breq(cmd, off, data):
    p = bytearray(32)
    p[0] = cmd
    p[1] = (off >> 8) & 0xFF
    p[2] = off & 0xFF
    p[3] = len(data)
    p[4:4 + len(data)] = data
    return bytes(p)


async def main():
    import serial
    dev = BLEDevice(ADDR, 'KB-G9750-BT3', None)
    ser = serial.Serial('COM11', 921600, timeout=0.005, write_timeout=2)
    async with BleakClient(dev, timeout=20.0, winrt={'use_cached_services': False}) as cli:
        print('connected mtu', getattr(cli, 'mtu_size', '?'), flush=True)
        br = Bridge(cli, ser)
        await cli.start_notify(UUID_TX, br.on_notify)
        br.task = asyncio.ensure_future(br.pump())
        try:
            async def keycode(layer, col):
                r = await br.xfer(req(0x04, layer, 0, col))
                return u16(r, 4) if r else None

            r = await br.xfer(req(0x01))
            check('GET_PROTOCOL_VERSION=0x000D', r and u16(r, 1) == 0x0D,
                  r[:4].hex(' ').upper() if r else 'no reply')

            r = await br.xfer(req(0x11))
            check('GET_LAYER_COUNT=4', r and r[1] == LAYERS, str(r[1]) if r else 'no reply')

            buf = b''
            for off in (0, 28):
                r = await br.xfer(req(0x12, (off >> 8) & 0xFF, off & 0xFF, 28))
                buf += bytes(r[4:32])
            per_key = []
            for layer in range(LAYERS):
                for col in range(COLS):
                    per_key.append(await keycode(layer, col))
            buf_keys = [u16(buf, i * 2) for i in range(LAYERS * COLS)]
            check('KEYMAP_GET_BUFFER 与逐键读取一致', buf_keys == per_key, '56B')

            r = await br.xfer(req(0x0C))
            check('MACRO_GET_COUNT=16', r and r[1] == 16, str(r[1]) if r else 'no reply')
            r = await br.xfer(req(0x0D))
            check('MACRO_GET_BUFFER_SIZE=1024', r and u16(r, 1) == MACRO_SIZE,
                  str(u16(r, 1)) if r else 'no reply')

            macro = bytes([0x02, 0x01, 0x04]) + b'a' + bytes([0x00])
            await br.xfer(breq(0x0F, 0, macro))
            r = await br.xfer(req(0x0E, 0x00, 0x00, len(macro)))
            check('MACRO_SET/GET_BUFFER 往返', r and bytes(r[4:4 + len(macro)]) == macro,
                  r[4:4 + len(macro)].hex(' ').upper() if r else 'no reply')

            await br.xfer(req(0x07, 3, 3, 200))
            r = await br.xfer(req(0x08, 3, 3))
            check('CUSTOM RGB 速度 set/get', r and r[3] == 200, str(r[3]) if r else 'no reply')
            await br.xfer(req(0x07, 3, 4, 128, 255))
            r = await br.xfer(req(0x08, 3, 4))
            check('CUSTOM RGB 颜色 set/get', r and (r[3], r[4]) == (128, 255),
                  '%d,%d' % (r[3], r[4]) if r else 'no reply')
            r = await br.xfer(req(0x09, 3))
            check('CUSTOM_SAVE 应答', r and r[0] == 0x09)

            pat = [0x0100 + c for c in range(COLS)]
            data = b''.join(bytes([(kc >> 8) & 0xFF, kc & 0xFF]) for kc in pat)
            await br.xfer(breq(0x13, 2 * LAYER_BYTES, data))
            back = [await keycode(2, c) for c in range(COLS)]
            check('KEYMAP_SET_BUFFER 整层写入 L2', back == pat, ' '.join(hex(v) for v in back))

            await br.xfer(req(0x05, 0, 0, 1, 0x52, 0x21))
            check('自定义键码 0x5221 写入回读', await keycode(0, 1) == 0x5221,
                  hex(await keycode(0, 1)))
            await br.xfer(req(0x05, 0, 0, 1, 0x00, DEFAULT_L0[1]))

            before = [await keycode(0, c) for c in range(COLS)]
            await br.xfer(req(0x05, 5, 0, 0, 0x00, 0x04))
            await br.xfer(req(0x05, 0, 0, 9, 0x00, 0x04))
            after = [await keycode(0, c) for c in range(COLS)]
            check('越界 layer/col 写入被忽略', before == after)

            r = await br.xfer(req(0x7F))
            check('未知命令回 0xFF(UNHANDLED)', r and r[0] == 0xFF,
                  '0x%02X' % r[0] if r else 'no reply')

            r = await br.xfer(req(0x12, 0x00, 0x30, 28))
            check('GET_BUFFER 越界尾部被截断', r and r[0] == 0x12,
                  r[4:12].hex(' ').upper() if r else 'no reply')

            t_all = time.monotonic()
            loss = mismatch = 0
            lat = []
            for i in range(60):
                col = i % COLS
                kc = 0x0100 + (i % 200)
                t0 = time.monotonic()
                r = await br.xfer(req(0x05, 1, 0, col, (kc >> 8) & 0xFF, kc & 0xFF))
                if not r or r[0] != 0x05:
                    loss += 1
                else:
                    if await keycode(1, col) != kc:
                        mismatch += 1
                lat.append((time.monotonic() - t0) * 1000.0)
            lat.sort()
            check('连改 60 轮无丢帧/无错值', loss == 0 and mismatch == 0,
                  'loss=%d mismatch=%d 总耗=%.1fs 中位=%.1fms p95=%.1fms max=%.1fms'
                  % (loss, mismatch, time.monotonic() - t_all, lat[len(lat) // 2],
                     lat[int(len(lat) * 0.95)], lat[-1]))

            blob = bytes((i * 7 + 3) & 0xFF for i in range(MACRO_SIZE))
            for off in range(0, MACRO_SIZE, 28):
                n = min(28, MACRO_SIZE - off)
                await br.xfer(breq(0x0F, off, blob[off:off + n]))
            got = b''
            for off in range(0, MACRO_SIZE, 28):
                n = min(28, MACRO_SIZE - off)
                r = await br.xfer(req(0x0E, (off >> 8) & 0xFF, off & 0xFF, n))
                got += bytes(r[4:4 + n]) if r else bytes(n)
            check('超长宏 1024B 全量写入回读一致', got == blob,
                  'diff=%d/1024' % sum(1 for a, b in zip(blob, got) if a != b))

            await br.xfer(req(0x05, 0, 0, 0, 0x00, 0x04))
            await br.xfer(req(0x0A))
            l0 = [await keycode(0, c) for c in range(COLS)]
            check('EEPROM_RESET 恢复默认键位', l0 == DEFAULT_L0,
                  ' '.join(hex(v) for v in l0))

            await br.xfer(req(0x05, 0, 0, 0, 0x00, 0x14))
            await br.xfer(req(0x05, 1, 0, 0, 0x00, 0x59))
            check('还原状态 L0C0=Q / L1C0=P1',
                  await keycode(0, 0) == 0x0014 and await keycode(1, 0) == 0x0059)
            print('UART 侧收到的 RAW 帧数:', br.raw_in, flush=True)
        finally:
            br.stop = True
            if br.task:
                br.task.cancel()
            try:
                await cli.stop_notify(UUID_TX)
            except Exception:
                pass
            ser.close()

    print('\n==== 汇总 ====')
    print('PASS %d ｜ FAIL %d' % (len(PASS), len(FAIL)))
    if FAIL:
        print('FAILED: ' + ', '.join(FAIL))
    return 0 if not FAIL else 1


if __name__ == '__main__':
    sys.exit(asyncio.run(main()))
