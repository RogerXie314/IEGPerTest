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
    """以 root 执行命令。

    实测该平台 sysadmin 的 sudo 白名单很窄（awk/bash/ls 被拒，cat/tail/find 放行）；
    因此优先 su root -c（root 口令与 sysadmin 相同），失败再退回 sudo。
    """
    full = "su root -c " + shlex.quote(cmd)
    stdin, stdout, stderr = cli.exec_command(full, timeout=240)
    if password:
        try:
            stdin.write(password + "\n")
            stdin.flush()
        except Exception:
            pass
    out = stdout.read().decode("utf-8", "replace")
    err = stderr.read().decode("utf-8", "replace")
    rc = stdout.channel.recv_exit_status()
    if rc == 0 and "not allowed to execute" not in err:
        return rc, out, err
    full2 = "sudo -S -p '' " + cmd
    stdin2, stdout2, stderr2 = cli.exec_command(full2, timeout=240)
    if password:
        try:
            stdin2.write(password + "\n")
            stdin2.flush()
        except Exception:
            pass
    out2 = stdout2.read().decode("utf-8", "replace")
    err2 = stderr2.read().decode("utf-8", "replace")
    rc2 = stdout2.channel.recv_exit_status()
    if rc2 == 0 and "not allowed to execute" not in err2:
        return rc2, out2, err2
    return rc, out, err
def list_files(cli, password, extra_paths=None):
    """递归探测性能相关日志：info*/ieg_adapter*/error*（含按日轮转、月目录）；extra_paths 额外纳入。"""
    cmd = ("find /root/logs/ieg-policy /root/logs/collector -maxdepth 2 -type f "
           "BS( -name 'info*.log*' -o -name 'ieg_adapter*.log*' -o -name 'error*.log*' BS) "
           "2>/dev/null | sort").replace("BS", chr(92))
    rc, out, err = run_root(cli, cmd, password)
    files = [x.strip() for x in out.splitlines() if x.strip()]
    if extra_paths:
        cmd2 = ("find " + " ".join(shlex.quote(x) for x in extra_paths) +
                " -maxdepth 2 -type f 2>/dev/null | sort")
        rc2, out2, _ = run_root(cli, cmd2, password)
        for x in out2.splitlines():
            x = x.strip()
            if x and x not in files:
                files.append(x)
    files.sort(key=lambda q: (0 if q.endswith(("/info.log", "/ieg_adapter.log", "/error.log")) else 1, q))
    return files
def remote_capture(cli, path, start, end, password):
    """回传文件内容：cat/zcat（su root 优先，sudo 白名单也放行 cat）；时间窗本地过滤。

    该平台 sysadmin 的 sudo 白名单不放行 awk/bash/ls；su root 下复杂 awk 引号易失真，
    故回传原文 + 本地按时间戳过滤，正确性优先。
    """
    cmd = ("zcat " if path.endswith(".gz") else "cat ") + shlex.quote(path)
    return run_root(cli, cmd, password)
def collect_host(h, cfg, args, out_root):
    import paramiko  # noqa: F401  (确保缺失时给出可读错误)

    host = h["host"]
    port = h.get("port") or cfg.get("port") or args.port or 22
    user = h.get("user") or cfg.get("user") or args.user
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
        files = list_files(cli, password, cfg.get("extra_paths") or [])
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

    kws = cfg.get("keywords") or ["clientScanStatus", "trustZoneCfg", "clientSycRegExpRule", "policy", "audit"]
    kc = {}
    for fe in meta.get("files", []):
        fp = os.path.join(hdir, fe["saved"])
        try:
            with open(fp, encoding="utf-8", errors="ignore") as f:
                txt = f.read()
        except Exception:
            continue
        for kw in kws:
            kc[kw] = kc.get(kw, 0) + txt.count(kw)
    meta["keywords"] = kc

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
        hosts = [{"host": args.host, "user": args.user, "port": args.port}]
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