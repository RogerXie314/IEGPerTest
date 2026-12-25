import os, shutil, zipfile

src_dir = r"D:/Development/IEGPerTest/src/WLServerTest/x64/Release"
proj_root = r"D:/Development/IEGPerTest/src/WLServerTest"
artifact_dir = r"D:/Development/IEGPerTest/artifacts"
pack_name = "WLServerTest_V6.10.14-无缝切换恢复客户端"
pack_dir = os.path.join(artifact_dir, pack_name)

os.makedirs(os.path.join(pack_dir, "tools"), exist_ok=True)
shutil.copy2(os.path.join(src_dir, "WLServerTest.exe"), pack_dir)
shutil.copy2(os.path.join(proj_root, "RawPacketEngine.dll"), pack_dir)
shutil.copy2(os.path.join(src_dir, "clientConfig.json"), pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/src/bin/Release/x64/WLNetComm.dll", pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/tools/report_gen.py", os.path.join(pack_dir, "tools"))
shutil.copy2(r"D:/Development/IEGPerTest/tools/fetch_agent_logs.py", os.path.join(pack_dir, "tools"))
shutil.copytree(os.path.join(proj_root, "policies"), os.path.join(pack_dir, "policies"), dirs_exist_ok=True)

readme = """WLServerTest V6.10.14 - 覆盖升级无缝切换（沿用 ini 恢复已注册客户端）

【改动】
1) 启动时从 exe 同目录 WLServerTest.ini 的 PreviousRegistrationInfo_*（前缀 / 起始IP / 起始编号 / 台数）
   恢复客户端对象与计数（总注册=台数，未发心跳=台数），日志提示「已从 ini 恢复 N 台已注册客户端…可直接开始心跳」。
   覆盖新版本文件后启动即可直接点「开始心跳」让全部客户端上线，无需重新注册。
2) 注册去重：已由 ini 恢复的同 ClientID 再次注册会被跳过（debug 行 REG SKIP），避免重复添加翻倍。
3) debug 新增：RESTORE FROM INI（恢复台数/前缀/起始编号/起始IP）。

【注意】
- 包内不含 WLServerTest.ini；沿用运行目录已有 ini（这正是无缝切换的前提），旧 ini 的起始 IP/前缀等会沿用。
- 恢复假设平台侧这些客户端仍处于已注册状态；若平台侧已清理，心跳会失败，此时请重新注册或删除 ini 重来。

【版本】V6.10.14（rc 五处 + 界面串 2 处 + exe 6.10.14.0，check_version_sync [OK]）。
"""
with open(os.path.join(pack_dir, "README-无缝切换恢复客户端.txt"), "w", encoding="utf-8") as f:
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