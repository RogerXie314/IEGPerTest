#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""硬约束自检：换 AI 接手后先跑本脚本，全部 PASS 才算基线正常。

用法: python tools/check_invariants.py
退出码: 0 全 PASS；1 有 FAIL。
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "WLServerTest")
FAIL = []


def read_text(path):
    b = open(path, "rb").read()
    for enc in ("gbk", "utf-8"):
        try:
            return b.decode(enc)
        except Exception:
            pass
    return b.decode("gbk", errors="ignore")


def walk_sources():
    out = []
    for base, _, files in os.walk(SRC):
        for f in files:
            if f.endswith((".cpp", ".h")):
                out.append(os.path.join(base, f))
    return out


def check(name, cond, detail=""):
    print(("PASS " if cond else "FAIL ") + name + ((" | " + detail) if detail and not cond else ""))
    if not cond:
        FAIL.append(name)


def main():
    files = walk_sources()
    texts = {p: read_text(p) for p in files}

    # 1. 禁止旁路造客户端
    hits = [p for p, t in texts.items() if "EnsureClientsFromParams" in t]
    check("no EnsureClientsFromParams", not hits, str(hits))

    # 2. 不隐式写 [PlatformSSH]
    hits = [p for p, t in texts.items() if 'WritePrivateProfileString(_T("PlatformSSH")' in t]
    check("no implicit [PlatformSSH] write", not hits, str(hits))

    # 3. TrustSigner 不得有活动调用（注释行忽略）
    active = []
    for p, t in texts.items():
        for ln in t.split("\n"):
            s = ln.strip()
            if s.startswith("//"):
                continue
            if ".SendTrustSignerToServer(" in s:
                active.append((os.path.basename(p), s[:80]))
    check("TrustSigner call stays disabled", not active, str(active))

    # 4. 客户端创建点仍为 4 处
    cnt = sum(t.count("g_vecAllClientObjects.push_back") for t in texts.values())
    check("client creation points == 4", cnt == 4, "count=%d" % cnt)

    # 5. 心跳端口不得写入 8441
    bad = []
    for p, t in texts.items():
        for ln in t.split("\n"):
            if "m_strServerPortHB" in ln and "8441" in ln and "=" in ln:
                bad.append((os.path.basename(p), ln.strip()[:90]))
    check("heartbeat port never 8441", not bad, str(bad))

    # 6. 编码守卫
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "check_source_encoding.py")],
                       capture_output=True, text=True)
    check("source encoding guard", r.returncode == 0, (r.stdout + r.stderr)[-300:])

    # 7. 不得把打包产物提交进 git
    r = subprocess.run(["git", "ls-files", "artifacts"], cwd=ROOT, capture_output=True, text=True)
    tracked = [x for x in r.stdout.split("\n") if x.strip().endswith(".zip")]
    check("no packaged zip tracked in git", not tracked, str(tracked[:3]))

    print("\n%d FAIL" % len(FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())