# -*- coding: utf-8 -*-
"""无界面拉取被控端日志（控制端口协议，默认 9900）。

用法:
    python tools/fetch_agent_logs.py <agent_ip> [port] [out_dir]

作用:
    - 连接被控端控制端口，发送 hello(role=ctrl) 与 collect；
    - 接收 stats_chunk（台账 500 行 + debug 尾部 300 行），落地为
      <out_dir>/stats.csv 与 <out_dir>/debug.log；
    - 不依赖主控台界面，不需要手动点「日志汇总」。

说明:
    - 台账/调试行均为被控端当前内存与 logs\\<host>\\debug.log 的内容；
    - debug 行需要被控端勾选「Debug日志」（V6.10.12 起默认勾选）。
"""
import json
import os
import socket
import sys
import time


def _send(sock, obj):
    payload = json.dumps(obj, ensure_ascii=False).encode("utf-8") + b"\n"
    sock.sendall(payload)


def _recv_all(sock, timeout_sec):
    buf = b""
    msgs = []
    deadline = time.time() + timeout_sec
    while time.time() < deadline:
        sock.settimeout(max(0.3, deadline - time.time()))
        try:
            chunk = sock.recv(65536)
        except socket.timeout:
            break
        except OSError:
            break
        if not chunk:
            break
        buf += chunk
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            line = line.strip()
            if not line:
                continue
            try:
                msgs.append(json.loads(line.decode("utf-8", "replace")))
            except ValueError:
                continue
        if any(m.get("type") == "stats_chunk" and str(m.get("eof")) == "1" for m in msgs):
            break
    return msgs


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    ip = sys.argv[1]
    port = int(sys.argv[2]) if len(sys.argv) > 2 else 9900
    out = sys.argv[3] if len(sys.argv) > 3 else None

    try:
        sock = socket.create_connection((ip, port), timeout=5)
    except OSError as e:
        print("CONNECT_FAIL %s:%s -> %s" % (ip, port, e))
        return 2

    try:
        _send(sock, {"type": "hello", "role": "ctrl", "host": "dumate", "version": "1"})
        _send(sock, {"type": "collect", "from_seq": "0"})
        msgs = _recv_all(sock, 15)
    finally:
        try:
            sock.close()
        except OSError:
            pass

    chunk = None
    for m in msgs:
        if m.get("type") == "stats_chunk":
            chunk = m
    if chunk is None:
        print("NO_STATS_CHUNK recv_types=%s" % [m.get("type") for m in msgs])
        return 3

    host = chunk.get("host") or ip.replace(".", "_")
    scenario = chunk.get("scenario") or "-"
    rows = int(chunk.get("rows") or 0)
    dbg_on = str(chunk.get("dbg_on") or "0")
    dbg_rows = int(chunk.get("dbg_rows") or 0)

    out_dir = out or os.path.join("fetched_logs", host)
    os.makedirs(out_dir, exist_ok=True)

    header = ("ts,host,scenario,online,reg_ok,reg_fail,hb_sent,hb_ack,hb_fail,"
              "cfg_sent,cfg_ok,cfg_partial,cfg_retry,cfg_fail,log_sent,file_sent,"
              "threads,handles,cpu,mem_mb")
    stats_path = os.path.join(out_dir, "stats.csv")
    with open(stats_path, "w", encoding="utf-8-sig", newline="") as f:
        f.write(header + "\r\n")
        for i in range(rows):
            f.write(str(chunk.get("r%d" % i, "")).strip() + "\r\n")

    dbg_path = os.path.join(out_dir, "debug.log")
    with open(dbg_path, "w", encoding="utf-8") as f:
        for i in range(dbg_rows):
            f.write(str(chunk.get("d%d" % i, "")).rstrip("\r\n") + "\n")

    print("OK host=%s scenario=%s rows=%d dbg_on=%s dbg_rows=%d out=%s"
          % (host, scenario, rows, dbg_on, dbg_rows, out_dir))
    if dbg_on != "1":
        print("NOTE 被控端未开启 Debug 日志，debug.log 为空（V6.10.12 起默认勾选）")
    return 0


if __name__ == "__main__":
    sys.exit(main())