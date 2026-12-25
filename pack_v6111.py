import os, shutil, zipfile

src_dir = r"D:/Development/IEGPerTest/src/WLServerTest/x64/Release"
proj_root = r"D:/Development/IEGPerTest/src/WLServerTest"
artifact_dir = r"D:/Development/IEGPerTest/artifacts"
pack_name = "WLServerTest_V6.10.11-配置一致性比对修复"
pack_dir = os.path.join(artifact_dir, pack_name)

os.makedirs(os.path.join(pack_dir, "tools"), exist_ok=True)
shutil.copy2(os.path.join(src_dir, "WLServerTest.exe"), pack_dir)
shutil.copy2(os.path.join(proj_root, "RawPacketEngine.dll"), pack_dir)
shutil.copy2(os.path.join(src_dir, "clientConfig.json"), pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/src/bin/Release/x64/WLNetComm.dll", pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/tools/report_gen.py", os.path.join(pack_dir, "tools"))
shutil.copytree(os.path.join(proj_root, "policies"), os.path.join(pack_dir, "policies"), dirs_exist_ok=True)

readme = """WLServerTest V6.10.11 - 配置一致性比对修复（基于 v6.10.10）

【改动】
1) 修复「配置不一致」误报：V6.10.7 列合并（13→12 列）后，apply_config 回执比对仍用旧列号
   （7=台数、9=版本），实际列已是 7=台数/在线、8=注册版本、9=最后活动，导致版本恒比对不上、恒报不一致。
   - 现在：期望台数取「台数/在线」列（ParseCntOf），期望版本取「注册版本」列（列 8）。
2) 不一致时输出具体差异项：事件流给出「被控端未应用配置 / 台数 期望X/实际Y / 版本 期望A/实际B」；
   一致时显示「一致」，状态列仍为「配置就绪」/「配置不一致」。

【版本】V6.10.11（rc 五处 + 界面串 2 处 + exe 6.10.11.0，check_version_sync [OK]）。包内不含 ini。
"""
with open(os.path.join(pack_dir, "README-配置一致性比对修复.txt"), "w", encoding="utf-8") as f:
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