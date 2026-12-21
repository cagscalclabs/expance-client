#!/usr/bin/env python3
"""Smoke-test the CEbox MCP server over stdio, the way an MCP client would:
initialize, list tools, open the base state, send EXPANCE, attach the USB
ethernet adapter, launch, connect (1, ENTER), and save a screenshot of the
shipyard to /tmp/mcp_shot.png. Needs the server container up.

    python3 harness/mcp_probe.py /client/harness/.state/base.cebox /client/bin/EXPANCE.8xp
"""
import json, subprocess, sys, time, base64, os
p = subprocess.Popen(["tools/emu.sh", "mcp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
n = 0
def rpc(method, params=None, notify=False):
    global n
    msg = {"jsonrpc": "2.0", "method": method}
    if params is not None: msg["params"] = params
    if not notify:
        n += 1; msg["id"] = n
    p.stdin.write(json.dumps(msg) + "\n"); p.stdin.flush()
    if notify: return None
    while True:
        line = p.stdout.readline()
        if not line:
            print("EOF; stderr:", p.stderr.read()[-2000:]); sys.exit(1)
        try: r = json.loads(line)
        except ValueError: continue
        if r.get("id") == n: return r
r = rpc("initialize", {"protocolVersion": "2024-11-05", "capabilities": {}, "clientInfo": {"name": "probe", "version": "0"}})
print("server:", r.get("result", {}).get("serverInfo"))
rpc("notifications/initialized", notify=True)
tools = rpc("tools/list")["result"]["tools"]
print("tools:", ", ".join(t["name"] for t in tools))
def call(name, **args):
    r = rpc("tools/call", {"name": name, "arguments": args})
    if "error" in r: print(name, "ERROR", r["error"]); return None
    return r["result"]
st = sys.argv[1]
print("open:", str(call("open", state=st))[:200])
print("send:", str(call("send_file", paths=sys.argv[2:]))[:200])
print("usb:", str(call("usb_attach", device="ethernet"))[:200])
print("launch:", str(call("launch", program="EXPANCE"))[:200])
call("run", frames=180)
def tap(k):
    call("key", key=k, down=True); call("run", frames=12); call("key", key=k, down=False); call("run", frames=12)
tap("1"); call("run", frames=60); tap("enter")
for _ in range(20):                       # realtime-ish: let the network move
    call("run", frames=30); time.sleep(0.5)
res = call("screenshot")
for c in (res or {}).get("content", []):
    if c.get("type") == "image":
        open("/tmp/mcp_shot.png", "wb").write(base64.b64decode(c["data"])); print("screenshot saved")
    elif c.get("type") == "text":
        print("text:", c["text"][:200])
p.stdin.close(); p.terminate()
