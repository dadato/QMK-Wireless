"""FR2012 UART 921600 8N1，默认 PA0 RX / PA1 TX（与ROM烧录共用）。ACK仅表示接收确认。"""
import queue
import threading
import time
from . import proto

class BridgeTimeout(Exception):
    pass

class BridgeError(Exception):
    def __init__(self, code):
        self.code = code
        super().__init__(f"接收确认失败 status={code}")

class Transport:
    def write(self, data):
        raise NotImplementedError
    def read(self, timeout):
        raise NotImplementedError
    def close(self):
        pass

class SerialTransport(Transport):
    def __init__(self, port, baud=921600):
        if not 0 < baud <= 921600:
            raise ValueError("本轮串口波特率必须在 1..921600 范围内")
        import serial
        self._ser = serial.Serial(port, baud, bytesize=8, parity="N", stopbits=1,
                                  timeout=0.01, write_timeout=2)
    def write(self, data):
        if self._ser.write(data) != len(data):
            raise IOError("串口未完整写入")
    def read(self, timeout):
        n = self._ser.in_waiting
        if not n:
            time.sleep(min(timeout, 0.002))
            return b""
        return self._ser.read(n)
    def close(self):
        self._ser.close()

class BridgeLink:
    def __init__(self, transport, gap_ms=1.0, on_frame=None):
        self.transport = transport
        self.gap_ms = gap_ms
        self.on_frame = on_frame
        self.parser = proto.FrameParser()
        self.events = queue.Queue()
        self._pending = {}
        self._lock = threading.Lock()
        self._tx_lock = threading.Lock()
        self._seq = 0
        self._last_tx = 0.0
        self._stop = threading.Event()
        self._thread = None
        self.tx_frames = 0
        self.rx_frames = 0

    def start(self):
        self._thread = threading.Thread(target=self._rx, daemon=True)
        self._thread.start()
        return self

    def close(self):
        self._stop.set()
        if self._thread:
            self._thread.join(timeout=1)
        self.transport.close()

    def __enter__(self):
        return self.start()

    def __exit__(self, *args):
        self.close()

    def _rx(self):
        while not self._stop.is_set():
            data = self.transport.read(0.01)
            for frame in self.parser.feed(data):
                self.rx_frames += 1
                if frame.type == proto.TYPE_ACK and len(frame.payload) == 3:
                    key = (frame.payload[0], frame.payload[1])
                    with self._lock:
                        waiter = self._pending.get(key)
                        if waiter:
                            waiter.put(frame)
                else:
                    self.events.put(frame)
                if self.on_frame:
                    self.on_frame(frame)

    def _write(self, type, payload, waiter=None):
        with self._tx_lock:
            seq = self._seq
            self._seq = (self._seq + 1) & 255
            key = (type, seq)
            if waiter is not None:
                with self._lock:
                    if key in self._pending:
                        raise RuntimeError("序号仍在等待确认")
                    self._pending[key] = waiter
            deadline = self._last_tx + self.gap_ms / 1000
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    break
                time.sleep(remaining)
            try:
                self.transport.write(proto.encode(type, seq, payload))
                self._last_tx = time.monotonic()
                self.tx_frames += 1
            except Exception:
                with self._lock:
                    self._pending.pop(key, None)
                raise
            return key

    def send(self, type, payload):
        return self._write(type, bytes(payload))

    def request(self, cmd, params=b"", timeout=0.5):
        params = bytes(params)
        if len(params) > 62:
            raise ValueError("命令参数超过62字节")
        waiter = queue.Queue()
        key = self._write(proto.TYPE_COMMAND, bytes((cmd, len(params))) + params, waiter)
        try:
            frame = waiter.get(timeout=timeout)
            if frame.payload[2]:
                raise BridgeError(frame.payload[2])
            return frame
        except queue.Empty:
            raise BridgeTimeout(f"命令0x{cmd:02X}未收到ACK") from None
        finally:
            with self._lock:
                self._pending.pop(key, None)

    def wait_event(self, type, timeout=0.5):
        end = time.monotonic() + timeout
        deferred = []
        try:
            while True:
                try:
                    frame = self.events.get(timeout=max(0, end-time.monotonic()))
                except queue.Empty:
                    raise BridgeTimeout(f"未收到TYPE0x{type:02X}") from None
                if frame.type == type:
                    return frame
                deferred.append(frame)
        finally:
            for frame in deferred:
                self.events.put(frame)
