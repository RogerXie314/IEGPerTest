import os, shutil, zipfile

src_dir = r"D:/Development/IEGPerTest/src/WLServerTest/x64/Release"
proj_root = r"D:/Development/IEGPerTest/src/WLServerTest"
artifact_dir = r"D:/Development/IEGPerTest/artifacts"
pack_name = "WLServerTest_V6.10.10-策略接收与策略收到统计"
pack_dir = os.path.join(artifact_dir, pack_name)

os.makedirs(os.path.join(pack_dir, "tools"), exist_ok=True)
shutil.copy2(os.path.join(src_dir, "WLServerTest.exe"), pack_dir)
shutil.copy2(os.path.join(proj_root, "RawPacketEngine.dll"), pack_dir)
shutil.copy2(os.path.join(src_dir, "clientConfig.json"), pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/src/bin/Release/x64/WLNetComm.dll", pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/tools/report_gen.py", os.path.join(pack_dir, "tools"))
shutil.copytree(os.path.join(proj_root, "policies"), os.path.join(pack_dir, "policies"), dirs_exist_ok=True)

readme = """WLServerTest V6.10.10 - 策略接收生效 + 策略收到统计（基于 v6.10.9）

【改动】
1) 「策略接收」勾选真正生效：心跳回包发现策略变更（HEARTBEAT_CMD_POLCY）时，
   仅当勾选「策略接收」才发起 HTTPS 策略拉取与回执；未勾选则跳过（日志记录 Policy recv OFF）。
   - 控制台「同步建连」下发的 policy_recv 会设置被控端该勾选状态，可远程控制。
2) 「策略收到」统计实现：心跳统计面板显示策略拉取成功次数（g_nPolicyAckOk64），每 2 秒刷新。
3) 删除「心跳回包」统计：控件、DDX 绑定、成员、资源 ID 一并移除，心跳统计组高度收窄。

【说明】
- 平台策略审计的「成功」仍以回执为准；客户端配置页面是否显示生效取决于平台读取配置的数据源，
  工具当前不落地配置（每客户端配置文件模拟方案见 待实现清单 TD-007）。

【版本】V6.10.10（rc 五处 + 界面串 2 处 + exe 6.10.10.0，check_version_sync [OK]）。包内不含 ini。
"""
with open(os.path.join(pack_dir, "README-策略接收与策略收到统计.txt"), "w", encoding="utf-8") as f:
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