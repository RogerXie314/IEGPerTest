#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""平台侧日志采集（TD-001）。

通过 SSH 登录平台，按场景时间窗拉取平台日志，落盘到 stats/platform/<host>/，
供 report_gen.py 生成平台侧指标。设计要点（沿用历史实现已踩坑修复）：

- 时间段直填（本地场景起止），不做“分钟前”换算；
- 优先 sudo/su root 提权，输出不污染日志内容；
- 大文件在服务端用 awk 按时间戳过滤后回传，gz 用 zcat；
- 目录探测不到时 journalctl 兜底；
- 定时增量 + 结束补差：按窗口过滤 + 行哈希去重（seen 落 offsets.json）；
- 凭据不写日志：密码从环境变量/文件读取，只记录“已配置”。

用法（单机）：
  python platform_log_collect.py --host 192.168.123.49 --user sysadmin \
      --password-env PLATFORM_SSH_PASSWORD --from "2026-12-28 10:00:00" \
      --to "2026-12-28 12:00:00" --out stats/platform

用法（多机，控制台调用）：
  python platform_log_collect.py --config tools/platform_ssh.json \
      --from ... --to ... --out stats/platform
"""
import argparse
import gzip
import hashlib
import io
import json
import os
import re
import shlex
import sys
import time

TS_RE = re.compile(r"(\d{4}-\d{2}-\d{2})[ T](\d{2}:\d{2}:\d{2})")
LOG_DIRS = ["/root/logs/ieg-policy", "/root/logs/collector"]
LOG_FILES = [
    "/root/logs/ieg-policy/info.log",
    "/root/logs/collector/info.log",
    "/root/logs/collector/ieg_adapter.log",
]


def norm_ts(s):
    m = TS_RE.search(s)
    return (m.group(1) + " " + m.group(2)) if m else None


def load_cfg(path):
    with open(path, encoding="utf-8-sig") as f:
        return json.load(f)


def read_secret(cfg, args):
    pf = args.password_file or cfg.get("password_file")
    if pf:
        with open(pf, encoding="utf-8-sig") as f:
            return f.read().strip()
    env = args.password_env or cfg.get("password_env")
    if env:
        return os.environ.get(env, "")
    return ""


def ssh_connect(host, port, user, password, key_file):
    import paramiko
    cli = paramiko.SSHClient()
    cli.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    kw = dict(hostname=host, port=int(port or 22), username=user,
              timeout=12, banner_timeout=12, auth_timeout=20)
    if key_file:
        kw["key_filename"] = key_file
    if password:
        kw["password"] = password
        kw["look_for_keys"] = False
        kw["allow_agent"] = False
    cli.connect(**kw)
    return cli


def run_root(cli, cmd, password):
    """以 root 执行命令；优先 sudo，其次 su root -c。返回 (rc, out, err)。"""
    q = "sudo -S -p '' bash -c " + shlex.quote(cmd)
    chk = "command -v sudo >/dev/null 2>&1 && echo SUDO || echo SU"
    _, so, se = cli.exec_command(chk, timeout=10)
    mode = (so.read().decode("utf-8", "replace") or "").strip()
    full = q if "SUDO" in mode else ("su root -c " + shlex.quote(cmd))
    stdin, stdout, stderr = cli.exec_command(full, timeout=60)
    if password:
        try:
            stdin.write(password + "\n")
            stdin.flush()
        except Exception:
            pass
    out = stdout.read().decode("utf-8", "replace")
    err = stderr.read().decode("utf-8", "replace")
    rc = stdout.channel.recv_exit_status()
    return rc, out, err


def list_files(cli, password):
    """探测日志目录与轮转文件，返回远端路径列表。"""
    cmd = "ls -1 " + " ".join(LOG_DIRS) + " 2>/dev/null || true"
    rc, out, err = run_root(cli, cmd, password)
    names = set()
    for line in out.splitlines():
        line = line.strip()
        if not line:
            continue
        names.add(line)
    files = []
    for d in LOG_DIRS:
        base = d.rsplit("/", 1)[-1]
        for n in ("info.log", "ieg_adapter.log"):
            if n in names:
                p = d + "/" + n
                files.append(p)
                # 轮转副本
                for i in range(1, 6):
                    for suf in (".%d" % i, ".%d.gz" % i):
                        files.append(p + suf)
    return files


def remote_capture(cli, path, start, end, password):
    """服务端过滤后回传文件内容；.gz 用 zcat。"""
    awk = (r"""awk -v c='%s' -v e='%s' '"""
           r"""match($0,/\[?[0-9]{4}-[0-9]{2}-[0-9]{2}[ T][0-9]{2}:[0-9]{2}:[0-9]{2}/){"""
           r"""ts=substr($0,RSTART,19); gsub(/T/," ",ts); if(ts>=c && ts<=e) print}"""
           r"""'""" % (start, end))
    if path.endswith(".gz"):
        cmd = "zcat %s | %s" % (shlex.quote(path), awk)
    else:
        cmd = "%s %s" % (awk, shlex.quote(path))
    return run_root(cli, cmd, password)


def collect_host(h, cfg, args, out_root):
    import paramiko  # noqa: F401  (确保缺失时给出可读错误)

    host = h["host"]
    port = h.get("port", cfg.get("port", 22))
    user = h.get("user") or cfg.get("user")
    password = h.get("password") or read_secret(cfg, args)
    key_file = h.get("key_file") or cfg.get("key_file") or args.key_file

    hdir = os.path.join(out_root, host)
    os.makedirs(hdir, exist_ok=True)
    meta = {
        "host": host, "port": port, "user": user,
        "from": args.frm, "to": args.to,
        "started": time.strftime("%Y-%m-%d %H:%M:%S"),
        "auth": "key" if key_file else ("password" if password else "none"),
        "files": [], "errors": [], "journalctl": False,
    }
    seen_path = os.path.join(hdir, "offsets.json")
    seen = set()
    if args.incremental and os.path.exists(seen_path):
        try:
            with open(seen_path, encoding="utf-8") as f:
                seen = set(json.load(f).get("seen", []))
        except Exception:
            seen = set()

    cli = None
    try:
        cli = ssh_connect(host, port, user, password, key_file)
    except Exception as e:
        meta["errors"].append("SSH 连接失败: %s" % e)
        meta["finished"] = time.strftime("%Y-%m-%d %H:%M:%S")
        with open(os.path.join(hdir, "collect_meta.json"), "w", encoding="utf-8") as f:
            json.dump(meta, f, ensure_ascii=False, indent=2)
        print("[FAIL] %s: %s" % (host, e))
        return meta

    try:
        files = list_files(cli, password)
        existing = [p for p in files if True]
        got_any = False
        for path in existing:
            label = path.replace("/root/logs/", "").replace("/", "_")
            rc, out, err = remote_capture(cli, path, args.frm, args.to, password)
            if rc != 0:
                meta["errors"].append("%s: rc=%d %s" % (path, rc, err.strip()[:200]))
                continue
            lines, new_lines = [], 0
            for ln in out.splitlines():
                ts = norm_ts(ln)
                if ts is None:
                    continue
                if ts < args.frm or ts > args.to:
                    continue
                hkey = hashlib.md5(ln.encode("utf-8", "replace")).hexdigest()
                if hkey in seen:
                    continue
                seen.add(hkey)
                lines.append(ln)
                new_lines += 1
            if lines:
                dst = os.path.join(hdir, label)
                with open(dst, "a", encoding="utf-8", newline="\n") as f:
                    for ln in lines:
                        f.write(ln + "\n")
                got_any = True
                meta["files"].append({"path": path, "saved": label,
                                      "lines": new_lines,
                                      "bytes": os.path.getsize(dst)})
                print("[OK] %s %s (+%d 行)" % (host, label, new_lines))

        if not got_any and args.journalctl:
            since = args.frm
            until = args.to
            cmd = ("journalctl --since '%s' --until '%s' --no-pager -q 2>/dev/null | head -20000"
                   % (since, until))
            rc, out, err = run_root(cli, cmd, password)
            if rc == 0 and out.strip():
                dst = os.path.join(hdir, "journalctl.log")
                with open(dst, "a", encoding="utf-8", newline="\n") as f:
                    for ln in out.splitlines():
                        ts = norm_ts(ln)
                        if ts is None:
                            f.write(ln + "\n")
                            continue
                        if args.frm <= ts <= args.to:
                            f.write(ln + "\n")
                meta["journalctl"] = True
                meta["files"].append({"path": "journalctl", "saved": "journalctl.log",
                                      "lines": len(out.splitlines()),
                                      "bytes": os.path.getsize(dst)})
                print("[OK] %s journalctl（兜底）" % host)
            else:
                meta["errors"].append("journalctl 兜底无内容或失败")
    finally:
        try:
            if cli:
                cli.close()
        except Exception:
            pass

    if args.incremental:
        try:
            with open(seen_path, "w", encoding="utf-8") as f:
                json.dump({"seen": list(seen)[-200000:]}, f)
        except Exception:
            pass

    meta["finished"] = time.strftime("%Y-%m-%d %H:%M:%S")
    with open(os.path.join(hdir, "collect_meta.json"), "w", encoding="utf-8") as f:
        json.dump(meta, f, ensure_ascii=False, indent=2)
    return meta


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config")
    ap.add_argument("--host")
    ap.add_argument("--port", type=int, default=22)
    ap.add_argument("--user")
    ap.add_argument("--key-file", default="")
    ap.add_argument("--password-env", default="")
    ap.add_argument("--password-file", default="")
    ap.add_argument("--from", dest="frm", required=True)
    ap.add_argument("--to", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--incremental", action="store_true", default=True)
    ap.add_argument("--journalctl", action="store_true", default=True)
    args = ap.parse_args()

    cfg = {}
    hosts = []
    if args.config:
        cfg = load_cfg(args.config)
        hosts = cfg.get("hosts", [])
        if isinstance(hosts, str):
            hosts = [hosts]
        hosts = [{"host": h} if isinstance(h, str) else h for h in hosts]
    elif args.host:
        hosts = [{"host": args.host}]
    else:
        print("需要 --config 或 --host", file=sys.stderr)
        return 2

    os.makedirs(args.out, exist_ok=True)
    results = []
    fails = 0
    for h in hosts:
        try:
            m = collect_host(h, cfg, args, args.out)
            results.append(m)
            if m.get("errors") and not m.get("files"):
                fails += 1
        except Exception as e:
            fails += 1
            print("[FAIL] %s: %s" % (h.get("host"), e))

    with open(os.path.join(args.out, "platform_summary.json"), "w", encoding="utf-8") as f:
        json.dump({"from": args.frm, "to": args.to, "hosts": results}, f,
                  ensure_ascii=False, indent=2)
    print("平台日志采集完成：%d 台，失败 %d 台；输出 %s" % (len(results), fails, args.out))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())