import os, shutil, zipfile

src_dir = r"D:/Development/IEGPerTest/src/WLServerTest/x64/Release"
proj_root = r"D:/Development/IEGPerTest/src/WLServerTest"
artifact_dir = r"D:/Development/IEGPerTest/artifacts"
pack_name = "WLServerTest_V6.10.12-心跳台数与Debug日志"
pack_dir = os.path.join(artifact_dir, pack_name)

os.makedirs(os.path.join(pack_dir, "tools"), exist_ok=True)
shutil.copy2(os.path.join(src_dir, "WLServerTest.exe"), pack_dir)
shutil.copy2(os.path.join(proj_root, "RawPacketEngine.dll"), pack_dir)
shutil.copy2(os.path.join(src_dir, "clientConfig.json"), pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/src/bin/Release/x64/WLNetComm.dll", pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/tools/report_gen.py", os.path.join(pack_dir, "tools"))
shutil.copytree(os.path.join(proj_root, "policies"), os.path.join(pack_dir, "policies"), dirs_exist_ok=True)

readme = """WLServerTest V6.10.12 - 本机起压心跳台数修复 + Debug 日志默认勾选（基于 v6.10.11）

【改动】
1) 修复本机起压「30 台只起 20 台心跳」：
   - 原逻辑：并发注册时，500ms 定时器在“注册标志落下但回执未齐”时即启动心跳，
     StartSceneAfterRegister 按当时“已注册且未发心跳”数（如 20）截断，剩余 10 台在注册完成后不再起心跳。
   - 修复：定时器等待可用客户端数达到场景目标再起心跳（最多 60 秒）；连续 3 秒无新增则按现有可用数起压。
2) Debug 日志：默认勾选；debug.log 由「Debug日志」勾选控制（原来无条件写，勾选与否无差别）；
   新增关键行便于定位：HB 线程启动（本线程分配台数/目标）、策略拉取失败、APPLY_CONFIG 回读
   （count / version / policy_recv / hb_ms）。

【版本】V6.10.12（rc 五处 + 界面串 2 处 + exe 6.10.12.0，check_version_sync [OK]）。包内不含 ini。
"""
with open(os.path.join(pack_dir, "README-心跳台数与Debug日志.txt"), "w", encoding="utf-8") as f:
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