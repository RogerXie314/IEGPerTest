# -*- coding: utf-8 -*-
"""版本号同步校验：界面串 / 资源版本 / exe 文件版本。

用法: python tools/check_version_sync.py 6.9.3
返回码 0 = 通过，1 = 存在问题。

只检查真正承载"工具版本号"的位置，不做全量正则，避免把坐标、客户端版本字段误判：
  1. rc: CAPTION "WLServerTest Vx.y.z"
  2. rc: FILEVERSION / PRODUCTVERSION x,y,z,0
  3. rc: VALUE "FileVersion" / "ProductVersion", "x, y, z, 0"
  4. 代码: "WLServerTest Vx.y.z" 界面串（忽略注释行）
  5. exe: FileVersion 资源、旧界面串残留
"""
import sys, os, re, ctypes
from ctypes import wintypes as w

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC  = os.path.join(ROOT, "src", "WLServerTest")
EXE  = os.path.join(SRC, "x64", "Release", "WLServerTest.exe")

def file_version(path):
    size = ctypes.windll.version.GetFileVersionInfoSizeW(path, None)
    if not size:
        return None
    buf = ctypes.create_string_buffer(size)
    if not ctypes.windll.version.GetFileVersionInfoW(path, 0, size, buf):
        return None
    ptr = ctypes.c_void_p(); n = w.UINT(0)
    if not ctypes.windll.version.VerQueryValueW(buf, "\\", ctypes.byref(ptr), ctypes.byref(n)):
        return None
    class VS_FIXEDFILEINFO(ctypes.Structure):
        _fields_ = [("dwSignature", w.DWORD), ("dwStrucVersion", w.DWORD),
                    ("dwFileVersionMS", w.DWORD), ("dwFileVersionLS", w.DWORD),
                    ("dwProductVersionMS", w.DWORD), ("dwProductVersionLS", w.DWORD),
                    ("dwFileFlagsMask", w.DWORD), ("dwFileFlags", w.DWORD),
                    ("dwFileOS", w.DWORD), ("dwFileType", w.DWORD),
                    ("dwFileSubtype", w.DWORD), ("dwFileDateMS", w.DWORD), ("dwFileDateLS", w.DWORD)]
    fi = ctypes.cast(ptr, ctypes.POINTER(VS_FIXEDFILEINFO)).contents
    return "%d.%d.%d.%d" % (fi.dwFileVersionMS >> 16, fi.dwFileVersionMS & 0xFFFF,
                            fi.dwFileVersionLS >> 16, fi.dwFileVersionLS & 0xFFFF)

def main():
    want = (sys.argv[1] if len(sys.argv) > 1 else "6.9.3").lstrip("Vv")
    parts = want.split(".")
    assert len(parts) == 3, "版本号格式应为 x.y.z"
    want4 = "%s,%s,%s,0" % tuple(parts)
    want_loose = "%s, %s, %s, 0" % tuple(parts)
    problems = []

    rc = os.path.join(SRC, "WLServerTest.rc")
    raw = open(rc, "rb").read()
    m = re.search(rb'CAPTION\s+"WLServerTest\s+V([0-9.]+)"', raw)
    if not m:
        problems.append("rc: 未找到 CAPTION 版本串")
    elif m.group(1).decode() != want:
        problems.append('rc CAPTION = V%s != V%s' % (m.group(1).decode(), want))
    for key in (b"FILEVERSION", b"PRODUCTVERSION"):
        m = re.search(key + rb"\s+([0-9, ]+)", raw)
        if not m:
            problems.append("rc: 未找到 %s" % key.decode())
        elif m.group(1).decode().replace(" ", "") != want4:
            problems.append("rc %s = %s != %s" % (key.decode(), m.group(1).decode().strip(), want4.replace(",", ",")))
    for key in (b'VALUE "FileVersion"', b'VALUE "ProductVersion"'):
        m = re.search(key + rb'\s*,\s*"([0-9, ]+)"', raw)
        if not m:
            problems.append("rc: 未找到 %s" % key.decode())
        elif m.group(1).decode().strip() != want_loose:
            problems.append('rc %s = "%s" != "%s"' % (key.decode(), m.group(1).decode().strip(), want_loose))
    print("rc: CAPTION / FILEVERSION / PRODUCTVERSION / FileVersion / ProductVersion 已检查")

    pat = re.compile(r"WLServerTest\s+V([0-9]+\.[0-9]+\.[0-9]+)")
    found = 0
    for root, _, files in os.walk(SRC):
        if "x64" in root:
            continue
        for f in files:
            if not f.lower().endswith((".cpp", ".h")):
                continue
            p = os.path.join(root, f)
            text = open(p, "rb").read().decode("gbk", "replace")
            for i, line in enumerate(text.splitlines(), 1):
                st = line.lstrip()
                if st.startswith("//") or st.startswith("*"):
                    continue
                for g in pat.findall(line):
                    found += 1
                    if g != want:
                        problems.append("%s:%d 界面串 V%s != V%s" % (os.path.relpath(p, ROOT), i, g, want))
    print("代码界面串: %d 处" % found)
    if found == 0:
        problems.append('未找到任何 "WLServerTest Vx.y.z" 界面串')

    if os.path.isfile(EXE):
        fv = file_version(EXE)
        print("exe FileVersion:", fv)
        if fv != want.replace(",", ".") + ".0":
            problems.append("exe FileVersion %s != %s.0" % (fv, want))
        raw = open(EXE, "rb").read()
        hit = raw.count(("WLServerTest V" + want).encode("utf-16-le"))
        print('exe 内 "WLServerTest V%s": %d 处' % (want, hit))
        if hit <= 0:
            problems.append("exe 内未找到 V%s 界面串" % want)
        old = set()
        for g in re.findall(rb"WLServerTest\s+V([0-9]+\.[0-9]+\.[0-9]+)", raw.replace(b"\x00", b"")):
            if g.decode() != want:
                old.add(g.decode())
        if old:
            problems.append("exe 内仍有旧界面串: %s" % ", ".join("V" + x for x in sorted(old)))
    else:
        problems.append("未找到 exe: %s" % EXE)

    if problems:
        for p in problems:
            print("[FAIL]", p)
        return 1
    print("[OK] 版本号已同步: V%s（界面串 / 资源版本 / exe 文件版本一致，无旧串残留）" % want)
    return 0

if __name__ == "__main__":
    sys.exit(main())