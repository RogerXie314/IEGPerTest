#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""万点压测报告生成器。

输入：merged_stats.csv（5 机合并的分钟级台账）+ scenario.json
输出：性能测试报告_<场景>_<时间戳>.xlsx、report.html

图表策略：
  1) 安装了 matplotlib -> 输出 PNG，嵌入 xlsx 并内联到 html（base64）
  2) 未安装 matplotlib -> xlsx 用 openpyxl 原生折线图；html 用内联 SVG
中文字体：matplotlib 显式指定雅黑，缺失回退黑体并在首页标注。
"""
import argparse
import base64
import csv
import io
import json
import os
import subprocess
import sys
from collections import defaultdict
from datetime import datetime

try:
    import openpyxl
    from openpyxl.chart import LineChart, Reference
    from openpyxl.styles import Alignment, Border, Font, PatternFill, Side
except ImportError:
    openpyxl = None

try:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib import font_manager
except Exception:
    plt = None
    font_manager = None


def pick_cjk_font():
    """返回可用的中文字体名；无则返回 None。"""
    if font_manager is None:
        return None
    names = {f.name for f in font_manager.fontManager.ttflist}
    for cand in ("Microsoft YaHei", "Microsoft YaHei UI", "SimHei", "SimSun"):
        if cand in names:
            return cand
    return None


def load_scenario(path):
    if path and os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    return {}


def load_stats(path):
    rows = []
    seen = set()
    with open(path, encoding="utf-8-sig", newline="") as f:
        for r in csv.DictReader(f):
            ts = (r.get("ts") or "").strip()
            host = (r.get("host") or "").strip()
            if not ts:
                continue
            key = (ts, host)
            if key in seen:          # 同一时间点同一主机只保留一行，避免重复汇总
                continue
            seen.add(key)
            try:
                rows.append({
                    "ts": ts, "host": host,
                    "scenario": (r.get("scenario") or "").strip(),
                    "online": int(float(r.get("online") or 0)),
                    "reg_ok": int(float(r.get("reg_ok") or 0)),
                    "reg_fail": int(float(r.get("reg_fail") or 0)),
                    "hb_sent": int(float(r.get("hb_sent") or 0)),
                    "hb_ack": int(float(r.get("hb_ack") or 0)),
                    "hb_fail": int(float(r.get("hb_fail") or 0)),
                    "cfg_sent": int(float(r.get("cfg_sent") or 0)),
                    "cfg_ok": int(float(r.get("cfg_ok") or 0)),
                    "cfg_partial": int(float(r.get("cfg_partial") or 0)),
                    "cfg_retry": int(float(r.get("cfg_retry") or 0)),
                    "cfg_fail": int(float(r.get("cfg_fail") or 0)),
                    "log_sent": int(float(r.get("log_sent") or 0)),
                    "file_sent": int(float(r.get("file_sent") or 0)),
                    "policy_recv": int(float(r.get("policy_recv") or 0)),
                    "policy_ack": int(float(r.get("policy_ack") or 0)),
                    "policy_instr": int(float(r.get("policy_instr") or 0)),
                    "policy_exec_ok": int(float(r.get("policy_exec_ok") or 0)),
                    "policy_exec_fail": int(float(r.get("policy_exec_fail") or 0)),
                    "sync_offset_ms": int(float(r.get("sync_offset_ms") or 0)),
                    "sync_rtt_ms": int(float(r.get("sync_rtt_ms") or 0)),
                })
            except (TypeError, ValueError):
                continue
    rows.sort(key=lambda x: (x["ts"], x["host"]))
    return rows


def aggregate(rows, target):
    """按时间点聚合多台机器的计数，并给出分主机明细。"""
    KEYS = ("online", "reg_ok", "reg_fail", "hb_sent", "hb_ack", "hb_fail",
            "cfg_sent", "cfg_ok", "cfg_partial", "cfg_retry", "cfg_fail",
            "log_sent", "file_sent", "policy_recv", "policy_ack", "policy_instr", "policy_exec_ok", "policy_exec_fail", "sync_offset_ms", "sync_rtt_ms")
    by_ts = defaultdict(lambda: defaultdict(int))
    for r in rows:
        for k in KEYS:
            by_ts[r["ts"]][k] += r[k]

    series = [(ts, v) for ts, v in sorted(by_ts.items())]
    total = lambda k: sum(v[k] for _, v in series)

    online_vals = [v["online"] for _, v in series] or [0]
    online_peak = max(online_vals)

    reg_ok, reg_fail = total("reg_ok"), total("reg_fail")
    reg_rate = reg_ok / (reg_ok + reg_fail) * 100.0 if (reg_ok + reg_fail) else 0.0

    hb_sent, hb_ack = total("hb_sent"), total("hb_ack")
    hb_rate = hb_ack / hb_sent * 100.0 if hb_sent else 0.0

    cfg_sent = total("cfg_sent")
    cfg_ready = (total("cfg_ok") + total("cfg_partial")) / cfg_sent * 100.0 if cfg_sent else 0.0

    policy_recv, policy_ack = total("policy_recv"), total("policy_ack")
    policy_rate = policy_ack / policy_recv * 100.0 if policy_recv else 0.0

    # EPS 用相邻采样的真实间隔计算，不假定 60 秒
    def parse_ts(s):
        try:
            return datetime.strptime(s, "%Y-%m-%d %H:%M:%S")
        except Exception:
            return None
    eps_series = []
    eps_peak = 0.0
    prev = None
    for ts, v in series:
        if prev is not None:
            dt = None
            a, b = parse_ts(prev[0]), parse_ts(ts)
            if a and b:
                dt = (b - a).total_seconds()
            if dt and dt > 0:
                d = v["log_sent"] - prev[1]
                eps = (d / dt) if d > 0 else 0.0
                eps_series.append((ts, round(eps, 1)))
                if eps > eps_peak:
                    eps_peak = eps
        prev = (ts, v["log_sent"])

    # 分主机明细：在线取峰值，计数取该主机总和
    per_host = {}
    for r in rows:
        h = per_host.setdefault(r["host"], {"online_peak": 0, "reg_ok": 0, "reg_fail": 0,
                                            "hb_sent": 0, "hb_ack": 0, "cfg_sent": 0,
                                            "cfg_ok": 0, "cfg_fail": 0,
                                            "log_sent": 0, "file_sent": 0,
                                            "policy_recv": 0, "policy_ack": 0})
        h["online_peak"] = max(h["online_peak"], r["online"])
        for k in ("reg_ok", "reg_fail", "hb_sent", "hb_ack", "cfg_sent", "cfg_ok",
                  "cfg_fail", "log_sent", "file_sent", "policy_recv", "policy_ack"):
            h[k] += r[k]

    # 数据质量：全 0 的计数类字段标注为未采集，不冒充 0
    missing = []
    if hb_sent == 0:
        missing.append("心跳请求/应答（hb_sent/hb_ack）")
    if cfg_sent == 0:
        missing.append("配置下发（cfg_sent/cfg_ok/cfg_fail）")
    if total("log_sent") == 0:
        missing.append("日志上报（log_sent）")
    if total("file_sent") == 0:
        missing.append("文件上传（file_sent）")
    if policy_recv == 0:
        missing.append("策略接收/回执（policy_recv/policy_ack）")

    # TD-004: 业务域总览（biz_* 命名）；未实现业务显式标「未采集」（None），不冒充 0
    def _rate(ok, base):
        return ok / base * 100.0 if base else None
    cfg_ok_t, cfg_partial_t = total("cfg_ok"), total("cfg_partial")
    cfg_fail_t, cfg_retry_t = total("cfg_fail"), total("cfg_retry")
    hb_fail_t = total("hb_fail")
    log_t, file_t = total("log_sent"), total("file_sent")
    biz = [
        {"domain": "biz_reg", "name": "注册", "target": reg_ok + reg_fail,
         "ok": reg_ok, "fail": reg_fail, "rate": _rate(reg_ok, reg_ok + reg_fail),
         "note": "目标=成功+失败（无独立下发计数）"},
        {"domain": "biz_hb", "name": "心跳", "target": hb_sent,
         "ok": hb_ack, "fail": hb_fail_t, "rate": _rate(hb_ack, hb_sent),
         "note": "目标=请求次数；失败为发送失败计数"},
        {"domain": "biz_policy", "name": "策略应用", "target": policy_recv,
         "ok": policy_ack, "fail": max(policy_recv - policy_ack, 0),
         "rate": _rate(policy_ack, policy_recv),
         "note": "协议级接收/回执；按台落地与分类耗时待 TD-005"},
        {"domain": "biz_cfg", "name": "配置上传", "target": cfg_sent,
         "ok": cfg_ok_t, "fail": cfg_fail_t,
         "rate": _rate(cfg_ok_t + cfg_partial_t, cfg_sent),
         "note": "成功率含 partial；retry=%d" % cfg_retry_t},
        {"domain": "biz_log", "name": "日志上报", "target": log_t,
         "ok": None, "fail": None, "rate": None,
         "note": "仅发送计数；成败与通道×类别矩阵未采集"},
        {"domain": "biz_file", "name": "白名单文件上传", "target": file_t,
         "ok": None, "fail": None, "rate": None,
         "note": "仅发送计数；回执未采集"},
        {"domain": "biz_upg", "name": "版本升级", "target": None, "ok": None,
         "fail": None, "rate": None, "note": "未采集（待 TD-002 真实下载+回执）"},
        {"domain": "biz_avdb", "name": "病毒库更新", "target": None, "ok": None,
         "fail": None, "rate": None, "note": "未采集（待 TD-002）"},
        {"domain": "biz_sync", "name": "对时", "target": None, "ok": None,
         "fail": None, "rate": None, "note": "未采集（待 TD-006）"},
    ]

    tgt = target or (online_peak if online_peak else 0)
    online_rate = online_peak / tgt * 100.0 if tgt else 0.0
    eps_avg = (sum(v for _, v in eps_series) / len(eps_series)) if eps_series else 0.0

    pol = {"recv": policy_recv, "ack": policy_ack,
           "instr": total("policy_instr"), "ok": total("policy_exec_ok"), "fail": total("policy_exec_fail")}
    pol["rate"] = (pol["ok"] / (pol["ok"] + pol["fail"]) * 100.0) if (pol["ok"] + pol["fail"]) else None

    sync = {}
    for r in rows:
        sync[r["host"]] = {"offset": r["sync_offset_ms"], "rtt": r["sync_rtt_ms"]}

    return {
        "online_peak": online_peak,
        "online_rate": online_rate,
        "reg_rate": reg_rate,
        "hb_rate": hb_rate,
        "cfg_ready": cfg_ready,
        "policy_rate": policy_rate,
        "eps_peak": eps_peak,
        "eps_avg": eps_avg,
        "hb_sent_total": hb_sent,
        "hb_ack_total": hb_ack,
        "cfg_sent_total": cfg_sent,
        "cfg_fail_total": total("cfg_fail"),
        "log_total": total("log_sent"),
        "file_total": total("file_sent"),
        "policy_recv_total": policy_recv,
        "policy_ack_total": policy_ack,
        "online_series": [(ts, v["online"]) for ts, v in series],
        "eps_series": eps_series,
        "per_host": per_host,
        "missing": missing,
        "biz": biz,
        "policy": pol,
        "sync": sync,
        "rows": len(rows),
        "first_ts": rows[0]["ts"] if rows else "",
        "last_ts": rows[-1]["ts"] if rows else "",
    }


KPI_ROWS = [
    ("在线峰值（台）", "online_peak", "{:.0f}", "目标台数"),
    ("在线率（%）", "online_rate", "{:.1f}", "100%"),
    ("注册成功率（%）", "reg_rate", "{:.1f}", "--"),
    ("心跳应答率（%）", "hb_rate", "{:.1f}", "--"),
    ("配置就绪度（%）", "cfg_ready", "{:.1f}", "--"),
    ("日志 EPS 峰值", "eps_peak", "{:.1f}", "--"),
    ("日志 EPS 均值", "eps_avg", "{:.1f}", "--"),
    ("心跳请求（次）", "hb_sent_total", "{:.0f}", "--"),
    ("心跳应答（次）", "hb_ack_total", "{:.0f}", "--"),
    ("配置下发（份）", "cfg_sent_total", "{:.0f}", "--"),
    ("配置失败（份）", "cfg_fail_total", "{:.0f}", "--"),
    ("日志总量（条）", "log_total", "{:.0f}", "--"),
    ("文件上传（份）", "file_total", "{:.0f}", "--"),
    ("策略回执率（%）", "policy_rate", "{:.1f}", "--"),
]


def write_xlsx(agg, scn, out_path, font_note, ts_label):
    if openpyxl is None:
        return False

    wb = openpyxl.Workbook()
    ws = wb.active
    ws.title = "概览"

    thin = Side(style="thin", color="BFBFBF")
    bd = Border(left=thin, right=thin, top=thin, bottom=thin)
    hdr_fill = PatternFill("solid", fgColor="4472C4")

    ws["A1"] = "万点IEG 性能测试报告"
    ws["A1"].font = Font(bold=True, size=16)
    ws.merge_cells("A1:D1")

    info = [
        ("场景", scn.get("name", "-")),
        ("工具版本", scn.get("tool_version", "WLServerTest V6.9.2")),
        ("执行时间", ts_label),
        ("拓扑", "1 主控 + 5 被控（每台 2000 台）"),
        ("数据区间", "{} ~ {}".format(agg["first_ts"], agg["last_ts"])),
        ("样本行数", agg["rows"]),
    ]
    if font_note:
        info.append(("字体提示", font_note))

    r = 3
    for k, v in info:
        ws.cell(r, 1, k).font = Font(bold=True)
        ws.cell(r, 2, v)
        ws.cell(r, 1).border = bd
        ws.cell(r, 2).border = bd
        r += 1

    r += 1
    hdr = ["指标", "参考值", "实测值", "备注"]
    for c, h in enumerate(hdr, 1):
        cell = ws.cell(r, c, h)
        cell.font = Font(bold=True, color="FFFFFF")
        cell.fill = hdr_fill
        cell.alignment = Alignment(horizontal="center")
        cell.border = bd
    r += 1

    for label, key, fmt, ref in KPI_ROWS:
        ws.cell(r, 1, label).border = bd
        ws.cell(r, 2, ref).border = bd
        ws.cell(r, 3, fmt.format(agg[key])).border = bd
        ws.cell(r, 4, "").border = bd
        r += 1

    ws.cell(r + 1, 1, "结论（人工填写）").font = Font(bold=True)
    ws.cell(r + 2, 1, "问题与建议（人工填写）")
    ws.column_dimensions["A"].width = 24
    ws.column_dimensions["B"].width = 20
    ws.column_dimensions["C"].width = 16
    ws.column_dimensions["D"].width = 40

    # 曲线数据页
    ws2 = wb.create_sheet("曲线数据")
    ws2.cell(1, 1, "时间").font = Font(bold=True)
    ws2.cell(1, 2, "在线数").font = Font(bold=True)
    for i, (ts, val) in enumerate(agg["online_series"], 2):
        ws2.cell(i, 1, ts)
        ws2.cell(i, 2, val)
    ws2.column_dimensions["A"].width = 22
    ws2.column_dimensions["B"].width = 12

    n = len(agg["online_series"])
    if n >= 2:
        chart = LineChart()
        chart.title = "在线数随时间变化"
        chart.y_axis.title = "在线台数"
        chart.x_axis.title = "时间"
        data = Reference(ws2, min_col=2, min_row=1, max_row=n + 1)
        cats = Reference(ws2, min_col=1, min_row=2, max_row=n + 1)
        chart.add_data(data, titles_from_data=True)
        chart.set_categories(cats)
        chart.height = 9
        chart.width = 22
        ws.cell(1, 6, "在线数曲线").font = Font(bold=True)
        ws.column_dimensions["F"].width = 20
        wb["概览"].add_chart(chart, "F3")

    # 明细页
    ws3 = wb.create_sheet("明细（前200行）")
    ws3.append(["时间", "在线", "注册成功", "注册失败", "心跳发送", "心跳应答"])
    for c in range(1, 7):
        ws3.cell(1, c).font = Font(bold=True)
    for ts, v in list(agg.get("detail", []))[:200]:
        ws3.append([ts, v["online"], v["reg_ok"], v["reg_fail"], v["hb_sent"], v["hb_ack"]])

    # TD-004: 业务总览页（行=业务域；失败>0 标红；缺失标「未采集」）
    ws4 = wb.create_sheet("业务总览")
    biz_hdr = ["业务域", "业务", "目标/下发", "成功", "失败", "成功率(%)", "P95耗时(ms)", "备注"]
    ws4.append(biz_hdr)
    for c in range(1, len(biz_hdr) + 1):
        cell = ws4.cell(1, c)
        cell.font = Font(bold=True, color="FFFFFF")
        cell.fill = hdr_fill
        cell.border = bd
    na = "未采集"
    for b in agg.get("biz", []):
        ws4.append([b["domain"], b["name"],
                    b["target"] if b["target"] is not None else na,
                    b["ok"] if b["ok"] is not None else na,
                    b["fail"] if b["fail"] is not None else na,
                    round(b["rate"], 1) if b["rate"] is not None else na,
                    na, b["note"]])
        ridx = ws4.max_row
        for c in range(1, len(biz_hdr) + 1):
            ws4.cell(ridx, c).border = bd
        if (b["fail"] or 0) > 0:
            for c in range(1, len(biz_hdr) + 1):
                ws4.cell(ridx, c).font = Font(color="B91C1C")
    for col, w in zip("ABCDEFGH", (12, 16, 12, 10, 10, 12, 14, 46)):
        ws4.column_dimensions[col].width = w

    wb.save(out_path)
    return True


def svg_polyline(series, width=760, height=220, label="在线数"):
    if not series:
        return "<p>无数据</p>"
    vals = [v for _, v in series]
    vmax = max(vals) or 1
    vmin = min(vals)
    span = max(vmax - vmin, 1)
    n = len(series)
    pts = []
    for i, (_, v) in enumerate(series):
        x = 40 + (width - 60) * i / max(n - 1, 1)
        y = height - 30 - (height - 60) * (v - vmin) / span
        pts.append("{:.1f},{:.1f}".format(x, y))
    return (
        '<svg width="{w}" height="{h}" viewBox="0 0 {w} {h}" '
        'xmlns="http://www.w3.org/2000/svg" role="img" aria-label="{label}曲线">'
        '<rect x="0" y="0" width="{w}" height="{h}" fill="#fafafa" stroke="#ddd"/>'
        '<polyline fill="none" stroke="#1f6fd0" stroke-width="2" points="{p}"/>'
        '<text x="8" y="16" font-size="12" fill="#666">{label}（峰值 {vm}）</text>'
        '<text x="8" y="{h2}" font-size="11" fill="#999">{t0}</text>'
        '<text x="{w3}" y="{h2}" font-size="11" fill="#999">{t1}</text>'
        '</svg>'
    ).format(w=width, h=height, p=" ".join(pts), vm=vmax, label=label, h2=height - 8,
             t0=series[0][0], t1=series[-1][0], w3=width - 150)


def png_base64(series, cjk_font):
    """matplotlib 出图并转 base64；失败返回 None。"""
    if plt is None:
        return None
    try:
        if cjk_font:
            plt.rcParams["font.sans-serif"] = [cjk_font, "DejaVu Sans"]
        plt.rcParams["axes.unicode_minus"] = False

        xs = [t for t, _ in series]
        ys = [v for _, v in series]
        fig, ax = plt.subplots(figsize=(9, 2.8), dpi=110)
        ax.plot(range(len(ys)), ys, color="#1f6fd0", linewidth=1.6)
        ax.set_title("在线数随时间变化")
        ax.set_ylabel("在线台数")
        step = max(len(xs) // 8, 1)
        ax.set_xticks(list(range(0, len(xs), step)))
        ax.set_xticklabels([xs[i] for i in range(0, len(xs), step)], rotation=20, fontsize=7)
        ax.grid(alpha=0.25)
        fig.tight_layout()

        buf = io.BytesIO()
        fig.savefig(buf, format="png")
        plt.close(fig)
        return base64.b64encode(buf.getvalue()).decode("ascii")
    except Exception:
        return None


def ensure_platform(out_dir, t0, t1):
    """TD-001: 导出报告前触发平台侧 SSH 日志采集（配置存在时）。"""
    here = os.path.dirname(os.path.abspath(__file__))
    cfg = os.path.join(here, "platform_ssh.json")
    if not os.path.exists(cfg):
        return None
    script = os.path.join(here, "platform_log_collect.py")
    if not os.path.exists(script):
        return None
    out = os.path.join(out_dir, "platform")
    log_path = os.path.join(out_dir, "platform_collect.log")
    cmd = [sys.executable, script, "--config", cfg,
           "--from", t0, "--to", t1, "--out", out]
    try:
        with open(log_path, "w", encoding="utf-8") as lf:
            r = subprocess.run(cmd, stdout=lf, stderr=subprocess.STDOUT, timeout=300)
        return {"rc": r.returncode, "log": log_path}
    except Exception as e:
        try:
            with open(log_path, "a", encoding="utf-8") as lf:
                lf.write("平台日志采集调用失败: %s\n" % e)
        except Exception:
            pass
        return {"rc": -1, "log": log_path, "error": str(e)}


def load_platform(out_dir):
    p = os.path.join(out_dir, "platform", "platform_summary.json")
    if not os.path.exists(p):
        return None
    try:
        with open(p, encoding="utf-8-sig") as f:
            return json.load(f)
    except Exception:
        return None


def load_http_fail(stats_path, out_dir):
    """C+: 读 <模块目录>/logs/http_fail.log（相对 stats/out 多候选），按 接口+类型 聚合。"""
    cands = []
    if stats_path:
        d = os.path.dirname(os.path.abspath(stats_path))
        cands += [os.path.join(d, "logs", "http_fail.log"),
                  os.path.join(d, "..", "logs", "http_fail.log")]
    if out_dir:
        cands += [os.path.join(out_dir, "logs", "http_fail.log"),
                  os.path.join(out_dir, "..", "logs", "http_fail.log")]
    path = next((x for x in cands if os.path.exists(x)), None)
    if not path:
        return {"path": None, "rows": []}
    agg = {}
    try:
        with open(path, encoding="utf-8-sig", errors="replace") as f:
            for ln in f:
                parts = ln.rstrip(chr(10)).split(" | ", 3)
                if len(parts) < 4:
                    continue
                ts, tag, url, body = parts
                e = agg.setdefault((url, tag), {"count": 0, "last_ts": ts, "last_body": body})
                e["count"] += 1
                e["last_ts"] = ts
                e["last_body"] = body
    except Exception:
        return {"path": path, "rows": []}
    rows = [{"url": u, "tag": tg, "count": v["count"], "last_ts": v["last_ts"], "last_body": v["last_body"]}
            for (u, tg), v in agg.items()]
    rows.sort(key=lambda r: (-r["count"], r["url"]))
    return {"path": path, "rows": rows}


def write_html(agg, scn, out_path, ts_label, img_b64, cjk_font, plat=None):
    rows = []
    for label, key, fmt, ref in KPI_ROWS:
        rows.append(
            "<tr><td>{}</td><td>{}</td><td class='v'>{}</td><td></td></tr>".format(
                label, ref, fmt.format(agg[key])))
    kpi_html = "\n".join(rows)

    if img_b64:
        chart_html = '<img alt="在线数曲线" src="data:image/png;base64,{}">'.format(img_b64)
    else:
        chart_html = svg_polyline(agg["online_series"])
        if not cjk_font:
            chart_html += ('<p class="warn">未检测到中文字体，图表中文可能显示为方块；'
                           '建议安装 Microsoft YaHei 后重跑。</p>')

    eps_html = (svg_polyline(agg["eps_series"], label="日志 EPS")
                if agg.get("eps_series") else '<p class="note">无 EPS 数据（日志计数未变化或采样不足）。</p>')

    host_rows = []
    for hname, h in sorted(agg.get("per_host", {}).items()):
        host_rows.append(
            "<tr><td>{}</td><td class='v'>{}</td><td class='v'>{}/{}</td>"
            "<td class='v'>{}/{}</td><td class='v'>{}/{}/{}</td>"
            "<td class='v'>{}</td><td class='v'>{}</td><td class='v'>{}/{}</td></tr>".format(
                hname, h["online_peak"], h["reg_ok"], h["reg_fail"],
                h["hb_sent"], h["hb_ack"], h["cfg_sent"], h["cfg_ok"], h["cfg_fail"],
                h["log_sent"], h["file_sent"], h["policy_recv"], h["policy_ack"]))
    host_html = "\n".join(host_rows)

    # TD-004: 业务总览（缺失显式标「未采集」；失败>0 标红）
    def _biz_cell(x, pct=False):
        if x is None:
            return "<td class='v na'>未采集</td>"
        return "<td class='v'>{}</td>".format(("%.1f" % x) if pct else "{:,}".format(x))
    biz_rows = []
    for b in agg.get("biz", []):
        tr_style = " style='color:#b91c1c'" if (b["fail"] or 0) > 0 else ""
        biz_rows.append(
            "<tr{}><td>{}</td><td>{}</td>{}{}{}{}<td class='v na'>未采集</td><td>{}</td></tr>".format(
                tr_style, b["domain"], b["name"], _biz_cell(b["target"]),
                _biz_cell(b["ok"]), _biz_cell(b["fail"]), _biz_cell(b["rate"], True), b["note"]))
    biz_html = (
        "<table><thead><tr><th>业务域</th><th>业务</th><th>目标/下发</th><th>成功</th>"
        "<th>失败</th><th>成功率(%)</th><th>P95耗时(ms)</th><th>备注</th></tr></thead>"
        "<tbody>{}</tbody></table>"
        "<p class='note'>失败原因下钻与日志通道×内容类别矩阵未采集（待分类计数与 TD-002/005/006）；"
        "P95 耗时待有真实响应计时后补。缺失业务显式标「未采集」，不冒充 0。</p>").format("".join(biz_rows))

    # TD-005: 策略对账（工具侧；平台审计未采集）
    pol = agg.get("policy", {})
    def _pol_cell(x, pct=False):
        if x is None:
            return "<td class='v na'>未采集</td>"
        return "<td class='v'>{}</td>".format(("%.1f" % x) if pct else "{:,}".format(x))
    pol_html = (
        "<table><thead><tr><th>接收</th><th>回执</th><th>指令数</th>"
        "<th>回执成功</th><th>回执失败</th><th>回执成功率(%)</th></tr></thead><tbody><tr>"
        "{}{}{}{}{}{}</tr></tbody></table>"
        "<p class='note'>平台侧审计未采集：TD-001 已采集平台原始日志，审计/入库命中解析未实现；"
        "客户端落地（clientcfgs）待平台字段确认。缺失项标「未采集」，不冒充 0。</p>").format(
        _pol_cell(pol.get("recv")), _pol_cell(pol.get("ack")), _pol_cell(pol.get("instr")),
        _pol_cell(pol.get("ok")), _pol_cell(pol.get("fail")), _pol_cell(pol.get("rate"), True))

    # TD-006: 对时（每主机最近一次测量；无数据标未采集）
    sync = agg.get("sync", {})
    if sync:
        srows = "".join("<tr><td>{}</td><td class='v'>{}</td><td class='v'>{}</td></tr>".format(
            h, v["offset"], v["rtt"]) for h, v in sorted(sync.items()))
        sync_html = ("<table><thead><tr><th>主机</th><th>时钟偏差(ms)</th><th>RTT(ms)</th></tr></thead>"
                     "<tbody>" + srows + "</tbody></table>"
                     "<p class='note'>5 次采样取中位；offset=((t1-t0)+(t2-t3))/2，RTT=(t3-t0)-(t2-t1)；"
                     "正值表示被控时钟快于主控。校正虚拟时钟未实现（当前仅测量/展示/入台账）。</p>")
    else:
        sync_html = '<p class="warn">对时未采集：台账无 sync 测量数据（需主控/被控在线并开始心跳后自动对时）。</p>' 

    # 平台侧日志（TD-001）
    if not plat:
        plat_html = ('<p class="warn">平台侧日志未采集：未配置 tools/platform_ssh.json，'
                     '或采集失败（见 stats/platform_collect.log）。</p>')
    else:
        prows = []
        for h in plat.get("hosts", []):
            nfiles = len(h.get("files", []))
            nlines = sum(int(x.get("lines", 0)) for x in h.get("files", []))
            errs = len(h.get("errors", []))
            prows.append("<tr><td>{}</td><td class='v'>{}</td><td class='v'>{}</td>"
                         "<td class='v'>{}</td><td class='v'>{}</td></tr>".format(
                             h.get("host", "-"), nfiles, nlines,
                             "正常" if errs == 0 else ("异常 %d" % errs),
                             (h.get("user") or "-")))
        plat_html = ("<p class='note'>采集窗口 {} ~ {}，来源：平台 SSH（增量+补差）。</p>"
                     "<table><thead><tr><th>主机</th><th>文件数</th><th>总行数</th>"
                     "<th>状态</th><th>账号</th></tr></thead><tbody>{}</tbody></table>".format(
                         plat.get("from", "-"), plat.get("to", "-"), "".join(prows)))
        kws = set()
        for h in plat.get("hosts", []):
            kws.update((h.get("keywords") or {}).keys())
        if kws:
            kws = sorted(kws)
            head = "".join("<th>{}</th>".format(k) for k in kws)
            krows = []
            for h in plat.get("hosts", []):
                kc = h.get("keywords") or {}
                cells = "".join("<td class='v'>{}</td>".format(kc.get(k, 0)) for k in kws)
                krows.append("<tr><td>{}</td>{}</tr>".format(h.get("host", "-"), cells))
            plat_html += ("<h3 style='font-size:14px;margin:14px 0 6px'>平台侧关键词命中</h3>"
                          "<table><thead><tr><th>主机</th>{}</tr></thead><tbody>{}</tbody></table>"
                          "<p class='note'>关键词命中=采集窗口内平台日志含该词的行数，用于佐证平台受理；"
                          "非平台入库判定。</p>").format(head, "".join(krows))

    hf = agg.get("httpfail") or {"rows": []}
    if hf.get("rows"):
        hrows = "".join(
            "<tr><td>{}</td><td>{}</td><td class='v'>{}</td><td>{}</td><td>{}</td></tr>".format(
                r["url"], r["tag"], r["count"], r["last_ts"],
                (r["last_body"] or "")[:160].replace("<", "&lt;"))
            for r in hf["rows"])
        httpfail_html = ("<table><thead><tr><th>接口</th><th>类型</th><th>次数</th>"
                         "<th>最近时间</th><th>最近返回摘要</th></tr></thead><tbody>{}</tbody></table>"
                         "<p class='note'>FAIL=调用返回失败；BIZ=关键接口响应留证；HBFAIL=心跳失败。"
                         "DLL 仅回 BOOL+响应体，无 HTTP 状态码，故不展示状态码。</p>").format(hrows)
    else:
        httpfail_html = '<p class="note">本轮无 HTTP 失败/关键接口记录（logs/http_fail.log 未生成或为空）。</p>'

    miss_html = ""
    if agg.get("missing"):
        miss_html = ('<p class="warn">未采集字段（计数全 0，按缺失标注、不冒充 0）：'
                     + "、".join(agg["missing"]) + "</p>")

    html = """<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<title>万点IEG 性能测试报告 - {name}</title>
<style>
body{{font-family:"Microsoft YaHei",SimSun,Arial,sans-serif;margin:24px;color:#222;background:#fff}}
h1{{font-size:22px;margin:0 0 4px}}
.meta{{color:#666;font-size:13px;margin-bottom:16px}}
table{{border-collapse:collapse;width:100%;max-width:880px}}
th,td{{border:1px solid #d9d9d9;padding:6px 8px;font-size:13px}}
th{{background:#4472c4;color:#fff;font-weight:600;text-align:left}}
td.v{{text-align:right;font-variant-numeric:tabular-nums}}
.warn{{color:#b45309;font-size:13px}}
.na{{color:#999}}
.note{{color:#666;font-size:12px;margin-top:20px}}
</style></head><body>
<h1>万点IEG 性能测试报告</h1>
<div class="meta">场景：{name} ｜ 执行时间：{ts} ｜ 拓扑：1 主控 + 5 被控 ｜ 数据区间：{t0} ~ {t1}</div>
<table><thead><tr><th>指标</th><th>参考值</th><th>实测值</th><th>备注</th></tr></thead>
<tbody>
{kpi}
</tbody></table>
<h2 style="font-size:16px;margin:22px 0 8px">业务总览（TD-004）</h2>
{biz}
<h2 style="font-size:16px;margin:22px 0 8px">策略对账（TD-005）</h2>
{policy}
<h2 style="font-size:16px;margin:22px 0 8px">对时（TD-006）</h2>
{sync}
<h2 style="font-size:16px;margin:22px 0 8px">在线数曲线</h2>
{chart}
<h2 style="font-size:16px;margin:22px 0 8px">日志 EPS 曲线</h2>
{eps}
<h2 style="font-size:16px;margin:22px 0 8px">分主机明细</h2>
<table><thead><tr><th>主机</th><th>在线峰值</th><th>注册 成功/失败</th><th>心跳 请求/应答</th><th>配置 下发/成功/失败</th><th>日志（条）</th><th>文件（份）</th><th>策略 接收/回执</th></tr></thead>
<tbody>
{hosts}
</tbody></table>
<h2 style="font-size:16px;margin:22px 0 8px">平台侧日志（SSH 采集）</h2>
{plat}
<h2 style="font-size:16px;margin:22px 0 8px">接口失败明细（HTTP）</h2>
{httpfail}
{miss}
<p class="note">本报告只呈现实测值与参考值，不作通过/失败判定；结论由执行人结合平台界面观察填写。台账按（时间, 主机）去重，EPS 用相邻采样真实间隔计算。</p>
</body></html>""".format(
        name=scn.get("name", "-"), ts=ts_label,
        t0=agg["first_ts"], t1=agg["last_ts"], kpi=kpi_html, chart=chart_html,
        eps=eps_html, hosts=host_html, plat=plat_html, miss=miss_html, biz=biz_html, policy=pol_html, sync=sync_html, httpfail=httpfail_html)

    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(html)


def main():
    ap = argparse.ArgumentParser(description="万点压测报告生成")
    ap.add_argument("--stats", required=True, help="merged_stats.csv")
    ap.add_argument("--scenario", default="", help="scenario.json")
    ap.add_argument("--out", required=True, help="输出目录")
    ap.add_argument("--total", type=int, default=0, help="目标台数（缺省取峰值）")
    args = ap.parse_args()

    scn = load_scenario(args.scenario)
    rows = load_stats(args.stats)
    if not rows:
        print("台账为空，无法生成报告")
        return 2

    target = args.total or scn.get("total_clients", 0)
    if rows:
        ensure_platform(args.out, rows[0]["ts"], rows[-1]["ts"])
    plat = load_platform(args.out)
    agg = aggregate(rows, target)
    agg["detail"] = [(r["ts"], r) for r in rows]
    agg["httpfail"] = load_http_fail(args.stats, args.out)

    ts_label = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    name = scn.get("name", "scenario")
    safe = "".join(c for c in name if c not in '\\/:*?"<>|')[:40]

    os.makedirs(args.out, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    base = "性能测试报告_{}_{}".format(safe, stamp)

    cjk = pick_cjk_font()
    font_note = "" if cjk else "未检测到中文字体，图表中文可能显示为方块"
    img = png_base64(agg["online_series"], cjk)

    xlsx_path = os.path.join(args.out, base + ".xlsx")
    html_path = os.path.join(args.out, "report.html")
    ok_xlsx = write_xlsx(agg, scn, xlsx_path, font_note, ts_label)
    write_html(agg, scn, html_path, ts_label, img, cjk, plat)

    print("xlsx:", xlsx_path if ok_xlsx else "跳过（openpyxl 未安装）")
    print("html:", html_path)
    print("图表引擎:", "matplotlib" if img else ("openpyxl 原生图 + SVG" if ok_xlsx else "SVG"))
    print("KPI: 在线峰值 %d，在线率 %.1f%%，心跳应答率 %.1f%%，配置就绪度 %.1f%%" % (
        agg["online_peak"], agg["online_rate"], agg["hb_rate"], agg["cfg_ready"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())