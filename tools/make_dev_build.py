# -*- coding: utf-8 -*-
"""TD-009 内测构建打包：不升版本号、不打 tag。
包名 WLServerTest_dev_<yyyymmdd-HHMM>_<shorthash>.zip，包内 BUILD_INFO.txt 记录提交/分支/构建时间。
用法：python tools/make_dev_build.py [说明文字]
前提：已用 MSBuild 编好 x64 Release（本脚本只打包，不编译）。
"""
import os, sys, shutil, zipfile, subprocess, datetime

ROOT = r"D:/Development/IEGPerTest"
SRC = os.path.join(ROOT, "src/WLServerTest/x64/Release")
PROJ = os.path.join(ROOT, "src/WLServerTest")
ART = os.path.join(ROOT, "artifacts")


def git(*args):
    return subprocess.check_output(["git", "-C", ROOT] + list(args), text=True).strip()


def main():
    note = " ".join(sys.argv[1:]) or "(未填写说明)"
    sha = git("rev-parse", "--short", "HEAD")
    branch = git("rev-parse", "--abbrev-ref", "HEAD")
    dirty = bool(git("status", "--porcelain"))
    ts = datetime.datetime.now().strftime("%Y%m%d-%H%M")
    name = "WLServerTest_dev_%s_%s" % (ts, sha)
    pack_dir = os.path.join(ART, name)
    os.makedirs(os.path.join(pack_dir, "tools"), exist_ok=True)

    shutil.copy2(os.path.join(SRC, "WLServerTest.exe"), pack_dir)
    shutil.copy2(os.path.join(PROJ, "RawPacketEngine.dll"), pack_dir)
    shutil.copy2(os.path.join(SRC, "clientConfig.json"), pack_dir)
    shutil.copy2(os.path.join(ROOT, "src/bin/Release/x64/WLNetComm.dll"), pack_dir)
    shutil.copy2(os.path.join(ROOT, "tools/report_gen.py"), os.path.join(pack_dir, "tools"))
    shutil.copy2(os.path.join(ROOT, "tools/fetch_agent_logs.py"), os.path.join(pack_dir, "tools"))
    shutil.copy2(os.path.join(ROOT, "tools/platform_log_collect.py"), os.path.join(pack_dir, "tools"))
    shutil.copy2(os.path.join(ROOT, "tools/platform_ssh.json.example"), os.path.join(pack_dir, "tools"))
    os.makedirs(os.path.join(pack_dir, "docs"), exist_ok=True)
    shutil.copy2(os.path.join(ROOT, "docs/平台日志采集说明.md"), os.path.join(pack_dir, "docs"))
    shutil.copy2(os.path.join(ROOT, "docs/业务分类统计口径.md"), os.path.join(pack_dir, "docs"))
    shutil.copytree(os.path.join(PROJ, "policies"), os.path.join(pack_dir, "policies"), dirs_exist_ok=True)

    exe_mtime = datetime.datetime.fromtimestamp(os.path.getmtime(os.path.join(SRC, "WLServerTest.exe")))
    info = (
        "WLServerTest 内测构建（dev build，不占正式版本号）\n"
        "构建时间: %s\n"
        "git 提交: %s (%s)\n"
        "工作区状态: %s\n"
        "exe 编译时间: %s\n"
        "本次说明: %s\n"
        "注意: 包内不含 WLServerTest.ini，覆盖升级沿用运行目录已有 ini。\n"
        % (datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"), sha, branch,
           "有未提交改动（见 git status）" if dirty else "干净",
           exe_mtime.strftime("%Y-%m-%d %H:%M:%S"), note)
    )
    with open(os.path.join(pack_dir, "BUILD_INFO.txt"), "w", encoding="utf-8") as f:
        f.write(info)

    zip_path = os.path.join(ART, name + ".zip")
    n = 0
    while os.path.exists(zip_path):
        n += 1
        zip_path = os.path.join(ART, name + ("-b%d" % n) + ".zip")
    with zipfile.ZipFile(zip_path, "x", zipfile.ZIP_DEFLATED) as zf:
        for root, dirs, files in os.walk(pack_dir):
            for fn in files:
                full = os.path.join(root, fn)
                zf.write(full, name + "/" + os.path.relpath(full, pack_dir).replace("\\", "/"))
    names = zipfile.ZipFile(zip_path).namelist()
    assert not any(x.lower().endswith(".ini") for x in names), "包内不得含 ini"
    assert any(x.endswith("BUILD_INFO.txt") for x in names)
    assert any(x.endswith("tools/fetch_agent_logs.py") for x in names)
    assert any(x.endswith("tools/platform_log_collect.py") for x in names), "缺平台采集脚本"
    assert any(x.endswith("docs/平台日志采集说明.md") for x in names), "缺平台采集说明"
    assert any(x.endswith("docs/业务分类统计口径.md") for x in names), "缺业务分类口径文档"
    print("OK", zip_path)
    print("entries", len(names), "bytes", os.path.getsize(zip_path), "commit", sha, "dirty", dirty)


if __name__ == "__main__":
    main()