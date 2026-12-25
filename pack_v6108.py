import os, shutil, zipfile, glob

src_dir = r"D:/Development/IEGPerTest/src/WLServerTest/x64/Release"
proj_root = r"D:/Development/IEGPerTest/src/WLServerTest"
artifact_dir = r"D:/Development/IEGPerTest/artifacts"
pack_name = "WLServerTest_V6.10.8-输出报告一键生成"
pack_dir = os.path.join(artifact_dir, pack_name)

os.makedirs(os.path.join(pack_dir, "tools"), exist_ok=True)
shutil.copy2(os.path.join(src_dir, "WLServerTest.exe"), pack_dir)
shutil.copy2(os.path.join(proj_root, "RawPacketEngine.dll"), pack_dir)
shutil.copy2(os.path.join(src_dir, "clientConfig.json"), pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/src/bin/Release/x64/WLNetComm.dll", pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/tools/report_gen.py", os.path.join(pack_dir, "tools"))
shutil.copytree(os.path.join(proj_root, "policies"), os.path.join(pack_dir, "policies"), dirs_exist_ok=True)

readme = """WLServerTest V6.10.8 - 输出报告一键生成（基于 v6.10.7）

【改动】
1) 「输出报告」= 导出 + 直接生成报告并打开：
   - 仍导出 stats/merged_stats.csv、summary.txt；
   - 自动查找 tools/report_gen.py（再退到 exe 同级），隐藏窗口调用 python（失败回退 py）：
     --stats stats/merged_stats.csv --out stats --total <目标台数>；有 stats/scenario.json 时一并传入；
   - 最长等待 180 秒，校验 stats/report.html：成功则事件流给出 report.html 与 性能测试报告_*.xlsx 路径并自动打开；超时/失败给出对应原因与退出码。
2) 包内新增 tools/report_gen.py（依赖 openpyxl；无 matplotlib 时图表走 SVG + openpyxl 原生图）。

【前置】
- 目标机可调用 python 或 py；xlsx 需 openpyxl（缺失时仅生成 HTML）。

【版本】V6.10.8（rc 五处 + 界面串 + exe 6.10.8.0，check_version_sync [OK]）。包内不含 ini。
"""
with open(os.path.join(pack_dir, "README-输出报告一键生成.txt"), "w", encoding="utf-8") as f:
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
print("entries", len(names), "zip bytes", os.path.getsize(zip_path))
print("OK", zip_path)