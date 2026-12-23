"""常驻键盘侧应答器：占住模组业务串口，扮演 LD7 应答 VIA 报文。

真 VIA 桌面/网页通过 BLE HID 的 0xFF60 集合发请求，模组转到 UART；
本进程负责回包并确认模组上行帧，便于人工操作 VIA 界面时键盘侧有响应。

用法：python kb_uart_server.py [COM口]，默认 COM11。
该进程会独占串口，烧录前必须先停掉。
"""
import json
import os
import struct
import sys
import time
import zlib

import serial

from ble_via_func import Kb, TYPE_RAW

TYPE_ACK = 0x23
NEED_ACK = set(range(0x20, 0x28)) - {TYPE_ACK}
PORT = sys.argv[1] if len(sys.argv) > 1 else 'COM11'
LOG = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'kb_uart_server.json')
KB = Kb()
SEQ = 0
STAT = {'raw_in': 0, 'acked': 0, 'cmds': {}, 'started': time.time()}


def send(ser, typ, payload):
    global SEQ
    body = bytes((3, typ, SEQ & 0xFF, len(payload))) + payload
    SEQ = (SEQ + 1) & 0xFF
    ser.write(b'\xD3\x91' + body + struct.pack('<I', zlib.crc32(body) & 0xFFFFFFFF))
    ser.flush()


def save():
    STAT['uptime'] = round(time.time() - STAT['started'], 1)
    with open(LOG, 'w', encoding='utf-8') as f:
        json.dump(STAT, f, ensure_ascii=False, indent=2)


def main():
    ser = serial.Serial(PORT, 921600, timeout=0)
    buf = bytearray()
    last_save = 0.0
    while True:
        d = ser.read(512)
        if d:
            buf.extend(d)
            while True:
                i = buf.find(b'\xD3\x91')
                if i < 0:
                    # 保留末尾可能是半截 SOF 的字节：读缓冲恰好在 D3|91 之间切开时，
                    # 直接 clear 会把这个 0xD3 丢掉，连带整帧丢失。
                    keep = 1 if (buf and buf[-1] == 0xD3) else 0
                    del buf[:len(buf) - keep]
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
                    STAT['crc_err'] = STAT.get('crc_err', 0) + 1
                    del buf[0]
                    continue
                typ, seq, payload = raw[3], raw[4], raw[6:total - 4]
                del buf[:total]
                if typ == TYPE_RAW and len(payload) == 32:
                    STAT['raw_in'] += 1
                    STAT.setdefault('raw_seqs', []).append(seq)
                    if len(STAT['raw_seqs']) > 60:
                        del STAT['raw_seqs'][:20]
                    cmd = payload[0]
                    STAT['cmds'][hex(cmd)] = STAT['cmds'].get(hex(cmd), 0) + 1
                    STAT.setdefault('req_log', []).append(payload[:8].hex(' ').upper())
                    if len(STAT['req_log']) > 40:
                        del STAT['req_log'][:20]
                    send(ser, TYPE_RAW, KB.handle(payload))
                elif typ == 0x20 and len(payload) == 8:
                    STAT['acked'] += 1
                    STAT['status'] = payload.hex(' ')
                    send(ser, TYPE_ACK, bytes((typ, seq, 0)))
                elif typ in NEED_ACK:
                    STAT['acked'] += 1
                    send(ser, TYPE_ACK, bytes((typ, seq, 0)))
        now = time.time()
        if now - last_save > 5.0:
            save()
            last_save = now
        else:
            time.sleep(0.001)


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        save()
