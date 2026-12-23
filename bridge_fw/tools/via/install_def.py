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


def normalize(definition: dict) -> dict:
    """把 KLE 形式的 layouts.keymap 转成 VIA 运行期使用的 layouts.keys。

    VIA 桌面版的运行时定义（Redux / IndexedDB keyval-store）是归一化结构：
    layouts.keys 为 {row,col,x,y,...} 列表。只写 localStorage 的 KLE 形式时 VIA 会把
    设备显示出来，但启动时在 getSelectedKeyDefinitions 处抛
    `Cannot read properties of undefined (reading 'concat')`（layouts.keys 不存在）。
    """
    out = dict(definition)
    layouts = dict(out.get("layouts") or {})
    keymap = layouts.pop("keymap", None)
    if "keys" not in layouts and keymap:
        keys = []
        for y, row in enumerate(keymap):
            x = 0
            for item in row:
                label = item if isinstance(item, str) else item.get("key")
                if not label:
                    raise SystemExit(f"不支持的 layouts.keymap 项：{item!r}（仅支持 'row,col' 字符串）")
                r, c = (int(v) for v in label.split(","))
                keys.append({"row": r, "col": c, "x": x, "y": y, "r": 0, "rx": 0, "ry": 0,
                             "d": False, "h": 1, "w": 1, "color": "alpha"})
                x += 1
        layouts.setdefault("labels", [])
        layouts.setdefault("optionKeys", {})
        layouts["keys"] = keys
        layouts["width"] = max(k["x"] for k in keys) + 1.25
        layouts["height"] = max(k["y"] for k in keys) + 1.25
    out["layouts"] = layouts
    out.setdefault("firmwareVersion", 0)
    out.setdefault("vendorProductId", int(out["vendorId"], 16) * 65536 + int(out["productId"], 16))
    # isVIADefinitionV3 用 ajv 的 VIADefinitionV3Schema 校验（additionalProperties:false），
    # 只允许 name/vendorProductId/firmwareVersion/menus/keycodes/matrix/layouts 等字段，
    # 带着 vendorId/productId/lighting 会被判定为非 V3，进而 ConfigureGrid 拿不到 Keymap 页、
    # 键位不可点、键码选择器为空。
    allowed = {"name", "vendorProductId", "firmwareVersion", "menus", "keycodes",
               "matrix", "layouts", "customKeycodes"}
    out = {k: v for k, v in out.items() if k in allowed}
    out.setdefault("menus", [])
    out.setdefault("keycodes", [])
    return out


def main() -> int:
    args = sys.argv[1:]
    port = 9222
    if "--port" in args:
        i = args.index("--port")
        port = int(args[i + 1])
        del args[i:i + 2]
    path = Path(args[0]) if args else DEFAULT_DEF
    raw = json.loads(path.read_text(encoding="utf-8"))
    definition = normalize(raw)
    vpid = definition["vendorProductId"]

    js = """
(async () => {
  const key = 'via-app-store';
  const raw = localStorage.getItem(key);
  if (!raw) return 'no-store: VIA 页面尚未完成初始化';
  const s = JSON.parse(raw);
  const vpid = %d;
  const rawDef = %s;
  const normDef = %s;
  s.definitions = s.definitions || {};
  s.definitions[vpid] = s.definitions[vpid] || {};
  s.definitions[vpid].v3 = rawDef;
  s.definitionIndex = s.definitionIndex || {};
  s.definitionIndex.supportedVendorProductIdMap = s.definitionIndex.supportedVendorProductIdMap || {};
  s.definitionIndex.supportedVendorProductIdMap[vpid] = { v3: true };
  localStorage.setItem(key, JSON.stringify(s));
  /* VIA 运行时从 IndexedDB(keyval-store) 读归一化定义，这里同步写入同一份 */
  let idb = 'idb-ok';
  try {
    const db = await new Promise((ok, bad) => {
      const q = indexedDB.open('keyval-store');
      q.onsuccess = () => ok(q.result); q.onerror = () => bad(q.error);
    });
    await new Promise((ok, bad) => {
      const tx = db.transaction('keyval', 'readwrite');
      const rq = tx.objectStore('keyval').put({ v3: normDef }, vpid);
      rq.onsuccess = () => ok(); rq.onerror = () => bad(rq.error);
    });
    db.close();
  } catch (e) { idb = 'idb-fail:' + e.message; }
  const after = JSON.parse(localStorage.getItem(key));
  return 'ok vpid=' + vpid + ' name=' + after.definitions[vpid].v3.name + ' keys=' + normDef.layouts.keys.length + ' ' + idb;
})()
""" % (vpid, json.dumps(raw, ensure_ascii=False), json.dumps(definition, ensure_ascii=False))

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
