r"""把本目录的 VIA v3 定义注入 VIA 桌面版(Electron)的本地定义库，让自定义 VID/PID 被识别。

背景：VIA 4 只连接其定义库已收录的 VID/PID。0x3A27/0xFFC1 不在 usevia.app 的定义
服务器上，因此不注入时界面会一直停在“正在搜索设备……”。

前置：用远程调试端口启动 VIA（否则无法注入）：

    & "$env:LOCALAPPDATA\Programs\via-nativia\VIA.exe" --remote-debugging-port=9222

用法：

    python install_def.py                       # 注入同目录 sk32_wireless_3a27_ffc1.json
    python install_def.py <definition.json>     # 注入指定定义
    python install_def.py --port 9223 <def>     # 指定调试端口

注入后回到 VIA 按 F5 / 重新打开页面即可看到设备。依赖 websocket-client。
"""
from __future__ import annotations

import json
import sys
import urllib.request
from pathlib import Path

import websocket

DEFAULT_DEF = Path(__file__).with_name("sk32_wireless_3a27_ffc1.json")


def page_ws(port: int) -> str:
    with urllib.request.urlopen(f"http://127.0.0.1:{port}/json") as resp:
        for target in json.load(resp):
            if target.get("type") == "page":
                return target["webSocketDebuggerUrl"]
    raise SystemExit("no page target (VIA 是否用 --remote-debugging-port 启动？)")


def main() -> int:
    args = sys.argv[1:]
    port = 9222
    if "--port" in args:
        i = args.index("--port")
        port = int(args[i + 1])
        del args[i:i + 2]
    path = Path(args[0]) if args else DEFAULT_DEF
    definition = json.loads(path.read_text(encoding="utf-8"))
    vpid = int(definition["vendorId"], 16) * 65536 + int(definition["productId"], 16)

    js = """
(() => {
  const key = 'via-app-store';
  const raw = localStorage.getItem(key);
  if (!raw) return 'no-store: VIA 页面尚未完成初始化';
  const s = JSON.parse(raw);
  const vpid = %d;
  s.definitions = s.definitions || {};
  s.definitions[vpid] = s.definitions[vpid] || {};
  s.definitions[vpid].v3 = %s;
  s.definitionIndex = s.definitionIndex || {};
  s.definitionIndex.supportedVendorProductIdMap = s.definitionIndex.supportedVendorProductIdMap || {};
  s.definitionIndex.supportedVendorProductIdMap[vpid] = { v3: true };
  localStorage.setItem(key, JSON.stringify(s));
  const after = JSON.parse(localStorage.getItem(key));
  return 'ok vpid=' + vpid + ' name=' + after.definitions[vpid].v3.name;
})()
""" % (vpid, json.dumps(definition, ensure_ascii=False))

    ws = websocket.create_connection(page_ws(port), timeout=30, suppress_origin=True)
    try:
        ws.send(json.dumps({"id": 1, "method": "Runtime.evaluate",
                            "params": {"expression": js, "returnByValue": True, "awaitPromise": True}}))
        while True:
            msg = json.loads(ws.recv())
            if msg.get("id") == 1:
                print(msg.get("result", {}).get("result", {}).get("value", msg))
                return 0
    finally:
        ws.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
