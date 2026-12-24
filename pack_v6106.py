import os
import shutil
import zipfile

src_dir = r"D:/Development/IEGPerTest/src/WLServerTest/x64/Release"
proj_root = r"D:/Development/IEGPerTest/src/WLServerTest"
artifact_dir = r"D:/Development/IEGPerTest/artifacts"
pack_name = "WLServerTest_V6.10.6-控制台列与指标完善"
pack_dir = os.path.join(artifact_dir, pack_name)

if os.path.exists(pack_dir):
    shutil.rmtree(pack_dir)
os.makedirs(pack_dir)

shutil.copy2(os.path.join(src_dir, "WLServerTest.exe"), pack_dir)
shutil.copy2(os.path.join(proj_root, "RawPacketEngine.dll"), pack_dir)
shutil.copy2(os.path.join(src_dir, "clientConfig.json"), pack_dir)
shutil.copy2(r"D:/Development/IEGPerTest/src/bin/Release/x64/WLNetComm.dll", pack_dir)
shutil.copytree(os.path.join(proj_root, "policies"), os.path.join(pack_dir, "policies"))

readme = """WLServerTest V6.10.6 - 控制台列与指标完善（基于 v6.10.5 Tag 后继续）

【四项改动】
1) 删除「端口」「ClientId 段」两列
   端口不再占列：改由行配置 CfgProfile.ctrlPort 保存（默认 9900），
   添加主机/重连/持久化（SaveHosts/LoadHosts 第 2 字段）均走该字段，行为不变。
   ClientId 段列及其刷新函数 RefreshSegments 一并删除。

2) 列顺序按指定排列（共 13 列）
   角色 / IP / 状态 / 前缀 / 起始IP / 起始编号 / 平台IP / 台数 / 在线 /
   注册版本 / 最后活动 / 已注册 本次/累计 / 任务。

3) 任务列显示当前实际运行的任务
   被控端 status 上报改为按运行标志拼接：注册 / 心跳 / 短连接日志 / 威胁检测日志
   （HTTPS 通道>0 记短连接日志，TCP 通道>0 记威胁检测日志，两者都有记
   「短连接+威胁检测日志」），无任务记「待命」。
   本机行任务列随本进程运行标志 2 秒同步；不再显示固定的「配置已应用」类回执文本。
   说明：白名单上传当前无独立运行标志，暂不在任务列单列（如需要可加标志）。

4) 关键指标口径修正
   目标 = 顶部「目标台数」输入框当前值；
   在线 = 列表所有行（含本机行）在线列之和；本机行在线列取本进程在发心跳的客户端数；
   在线率 = 在线 / 目标。
   删除「心跳应答率」「配置就绪度」两项：前者无真实应答统计（恒 0），
   后者与状态列语义重复且分母常为 0，控制台感知不到可靠数据。
   保留「日志累计」「文件累计」（取自被控端 status 的 log_sent / file_sent）。

【验证要点】
- 表头 13 列且顺序与上面一致，无「端口」「ClientId 段」「配置」列。
- 起注册/起心跳/起日志任务后，对应行任务列出现「注册」「心跳」「短连接日志」
  「威胁检测日志」等组合；停止后回「待命」。
- 关键指标：目标随顶部输入变化；在线=各行在线之和（含本机）；在线率随之变化。
- 关掉控制台再打开：主机行仍在（持久化），自动重连并按行配置重发。

【说明】
- 版本号 V6.10.6（rc 五处 + 界面串两处 + exe 文件版本，check_version_sync [OK]）。
- v6.10.5 已打 tag（提交 a677929，注册/心跳/日志经用户实测验收），本版在其之后；
  v6.10.6 待实测验收后再打 tag。
- 包内不含 ini（心跳端口写死 4575，ini 的 ServerPortHB 不再被读取）。

【日志位置】
  debug：<exe目录>\\logs\\<主机名>\\debug.log
  info ：C:\\Windows\\System32\\wllog\\WLTest.log
"""
with open(os.path.join(pack_dir, "README-控制台列与指标完善.txt"), "w", encoding="utf-8") as f:
    f.write(readme)

zip_path = os.path.join(artifact_dir, pack_name + ".zip")
if os.path.exists(zip_path):
    os.remove(zip_path)
with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
    for root, dirs, files in os.walk(pack_dir):
        for fn in files:
            full = os.path.join(root, fn)
            arc = pack_name + "/" + os.path.relpath(full, pack_dir).replace("\\", "/")
            zf.write(full, arc)

z = zipfile.ZipFile(zip_path)
names = z.namelist()
print("entries=", len(names))
for n in names:
    if "/policies/" not in n:
        print("  ", n, z.getinfo(n).file_size)
print("policies=", len([n for n in names if "/policies/" in n]))
assert not any(n.lower().endswith(".ini") for n in names), "ini must not be packed"
print("zip bytes=", os.path.getsize(zip_path))
print("exe bytes=", os.path.getsize(os.path.join(pack_dir, "WLServerTest.exe")))
print("OK:", zip_path)