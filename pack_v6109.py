import os, shutil, zipfile

src_dir = r"D:/Development/IEGPerTest/src/WLServerTest/x64/Release"
proj_root = r"D:/Development/IEGPerTest/src/WLServerTest"
artifact_dir = r"D:/Development/IEGPerTest/artifacts"
pack_name = "WLServerTest_V6.10.9-停止本机日志任务"
pack_dir = os.path.join(artifact_dir, pack_name)

os.makedirs(os.path.join(pack_dir, "tools"), exist_ok=True)
shutil.copy2(os.path.join(src_dir, "WLServerTest.exe"), pack_dir)
shutil.copy2(os.path.join(proj_root, "RawPacketEngine.dll"), pack_dir)
shutil.copy2(os.path.join(src_dir, "clientConfig.json"), pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/src/bin/Release/x64/WLNetComm.dll", pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/tools/report_gen.py", os.path.join(pack_dir, "tools"))
shutil.copytree(os.path.join(proj_root, "policies"), os.path.join(pack_dir, "policies"), dirs_exist_ok=True)

readme = """WLServerTest V6.10.9 - 控制台「停止」补齐本机日志任务（基于 v6.10.8）

【改动】
1) 控制台「停止」现在对勾选的本机行同样生效：本机正在运行的短连接/威胁检测日志任务随停止一起停掉。
   原问题：OnStopAll 只调 StopLocalScene()，而 StopLocalScene 只停场景（注册+心跳），从不调用日志停止；
   且 if (!m_bLocalSceneOn) return; 在“只起日志未起场景”时把停止请求整体丢弃。
   修复：StopLocalScene 拆成两段独立停止——场景在跑则停计时器/心跳/场景标志；本机日志在跑则调
   OnBnClickedLogStop()（与被控端远程停止、手动「停止任务」同一路径）。
2) 其余按钮语义、远程下发未改动。

【版本】V6.10.9（rc 五处 + 界面串 2 处 + exe 6.10.9.0，check_version_sync [OK]）。包内不含 ini。
"""
with open(os.path.join(pack_dir, "README-停止本机日志任务.txt"), "w", encoding="utf-8") as f:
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
assert any(x.endswith("WLServerTest.exe") for x in names)
print("entries", len(names), "zip bytes", os.path.getsize(zip_path))