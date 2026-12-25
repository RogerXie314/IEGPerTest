import os, shutil, zipfile

src_dir = r"D:/Development/IEGPerTest/src/WLServerTest/x64/Release"
proj_root = r"D:/Development/IEGPerTest/src/WLServerTest"
artifact_dir = r"D:/Development/IEGPerTest/artifacts"
pack_name = "WLServerTest_V6.10.13-心跳0台复位"
pack_dir = os.path.join(artifact_dir, pack_name)

os.makedirs(os.path.join(pack_dir, "tools"), exist_ok=True)
shutil.copy2(os.path.join(src_dir, "WLServerTest.exe"), pack_dir)
shutil.copy2(os.path.join(proj_root, "RawPacketEngine.dll"), pack_dir)
shutil.copy2(os.path.join(src_dir, "clientConfig.json"), pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/src/bin/Release/x64/WLNetComm.dll", pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/tools/report_gen.py", os.path.join(pack_dir, "tools"))
shutil.copy2(r"D:/Development/IEGPerTest/tools/fetch_agent_logs.py", os.path.join(pack_dir, "tools"))
shutil.copytree(os.path.join(proj_root, "policies"), os.path.join(pack_dir, "policies"), dirs_exist_ok=True)

readme = """WLServerTest V6.10.13 - 心跳任务 0 台复位（基于 v6.10.12）

【改动】
1) 修复「心跳任务已添加但 0 台在线」：当没有活动心跳线程时，客户端可能残留
   “已标记发心跳”状态（注册同时发心跳路径会置位而无线程），导致新任务分配 0 台。
   现在点「开始心跳」时若无活动线程，先复位全部客户端的发送标志并同步计数
   （sending=0、notSending=已注册数），再正常分配线程。
2) 新增 debug 行：HB STATE RESET（复位发生记录）。
3) 包内新增 tools/fetch_agent_logs.py：无界面拉取被控端台账与 debug.log。

【说明】
- 包内不含 WLServerTest.ini；升级请直接覆盖 exe/dll，旧 ini 会保留（历史起始 IP 会沿用）。
- 若需干净配置，覆盖前删除 WLServerTest.ini。

【版本】V6.10.13（rc 五处 + 界面串 2 处 + exe 6.10.13.0，check_version_sync [OK]）。
"""
with open(os.path.join(pack_dir, "README-心跳0台复位.txt"), "w", encoding="utf-8") as f:
    f.write(readme)

zip_path = os.path.join(artifact_dir, pack_name + ".zip")
n = 0
while os.path.exists(zip_path):
    n += 1
    zip_path = os.path.join(artifact_dir, pack_name + ("-b%d" % n) + ".zip")

with zipfile.ZipFile(zip_path, "x", zipfile.ZIP_DEFLATED) as zf:
    for root, dirs, files in os.walk(pack_dir):
        for fn in files:
            full = os.path.join(root, fn)
            zf.write(full, pack_name + "/" + os.path.relpath(full, pack_dir).replace("\\", "/"))

names = zipfile.ZipFile(zip_path).namelist()
assert not any(x.lower().endswith(".ini") for x in names)
assert any(x.endswith("tools/report_gen.py") for x in names)
assert any(x.endswith("tools/fetch_agent_logs.py") for x in names)
print("entries", len(names), "zip bytes", os.path.getsize(zip_path))