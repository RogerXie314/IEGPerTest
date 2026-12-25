# WLServerTest 项目状态文档

> 本文档用于帮助新协作者快速进入开发状态。最后更新：2026-12-24（V6.10.4）（**源码目录已从 `external/IEG_Code/code/` 迁出至 `src/`**，编译依赖随迁，`external/` 老树可整体删除；主线仍为 V6.9.2，tag `v6.9.2`）。

---

## 1. 项目概述

WLServerTest 是一款 C++ MFC 桌面工具，用于模拟 IEG 终端安全管控客户端的注册、心跳、策略配置上传、日志上报等核心行为，用于测试服务端接口兼容性。

- **仓库**：`https://github.com/RogerXie314/IEGPerTest.git`
- **当前分支**：主线 `main`（= `fcfee3b`，由 `refactor/scale-2000-per-host` 快进转正；原改造分支保留，工作可继续在其上进行）
- **当前版本**：`V6.10.4`（= V6.10.0 + 配置对话框恢复注册参数 + 添加主机与配置单窗口 + 本机行双向同步；main 保持在 tag `v6.10.0`）
- **最新 Tag**：`v6.9.2`（旧基线见 `v6.8.1`）
- **实机状态**：**2000 台模拟上线 + 1000 台×1 条威胁检测（2000 EPS）连续 6 小时稳定运行**（用户用 V6.9.0 验证，2026-11-17）——注册上线与威胁日志路径已实测通过；配置上传路径另有已知失败、24h soak 与平台入库比对待办。
- **本分支专项文档**：[`docs/archive/改造-单机2000台规模化实施说明.md`](docs/archive/改造-单机2000台规模化实施说明.md)

---

## 2. 技术栈

| 维度 | 说明 |
|---|---|
| 语言 | C++（MFC 对话框应用） |
| IDE | Visual Studio 2022 Professional |
| 目标平台 | Windows x64 |
| 构建配置 | Release x64 |
| 依赖库 | WLNetComm.dll（外部通信库，单例，线程安全性不可控） |
| 辅助脚本 | Python 3.13（用于打包、策略模板生成、批量修复） |

---

## 3. 目录结构

```
D:\Development\IEGPerTest/
├── src/                                   ← 项目源码与编译依赖（2026-12-04 迁出 external 树）
│   ├── WLServerTest/                      ← 核心源码目录
│   │   ├── WLServerTest.cpp / .h          ← 程序入口
│   │   ├── WLServerTestDlg.cpp / .h       ← 主对话框逻辑（核心修改区）
│   │   ├── SendInfoToServer.cpp           ← 策略上传函数实现（29 个模块）
│   │   ├── WLServerTest.rc                ← 资源文件（含版本号、对话框布局）
│   │   ├── resource.h                     ← 控件 ID 定义
│   │   ├── policies/                      ← 28 个策略模板 JSON（随发布包交付）
│   │   ├── clientConfig.json              ← 客户端默认配置模板
│   │   ├── WLServerTest.ini               ← 运行时配置
│   │   ├── build_verify.bat               ← Release x64 编译脚本
│   │   └── x64/Release/                   ← 编译输出目录
│   ├── common/ WLNetComm/ include/        ← 编译依赖（老 IEG 树精选，仅本地不入库）
│   ├── lib/                               ← 链接库（Release/x64 8 个 .lib + lib/x64 zlibstat + boost_regex）
│   ├── bin/Release/x64/                   ← WLNetComm.dll / RawPacketEngine.dll
│   └── WLCData/ WLCConfig/ WLBaseModule/ WLCUDisk/ WLLoginUI/ WLScan/  ← 散头文件
├── pack_fix5.py                           ← 打包脚本（生成 zip 发布包）
├── artifacts/                             ← 打包产物输出目录
├── PROJECT_STATUS.md                      ← 本文档
└── README.md                              ← 项目对外说明
```

---

## 4. 构建与打包

### 4.1 编译（Release x64）

```bash
cd src/WLServerTest
cmd //c "build_verify.bat"
```

- **成功标志**：最后输出 `BUILD_EXITCODE=0`
- **编译产物**：`x64/Release/WLServerTest.exe`
- **已知 Warning**：`resource.h` / `RawPacketDlg.cpp` 的 `C4819` 编码警告（已有，不影响构建）

### 4.2 打包

```bash
python pack_fix5.py
```

- **输出**：`artifacts/WLServerTest_V6.8.1.zip`
- **包含内容**：exe、dll、`clientConfig.json`、`WLServerTest.ini`、`policies/`（28 个 JSON 模板）
- **验证**：zip 内文件数应为 32 个（含 28 个策略模板）

---

## 5. 版本号管理规范

每次发版本必须同步更新以下 **6 处**，缺一不可：

| 位置 | 文件 | 示例值 | 说明 |
|---|---|---|---|
| 主界面标题 | `WLServerTest.rc` L108 | `CAPTION "WLServerTest V6.8.1"` | 窗口标题栏 |
| 文件版本（数值） | `WLServerTest.rc` L297 | `FILEVERSION 6,8,1,0` | Win32 VERSIONINFO |
| 产品版本（数值） | `WLServerTest.rc` L298 | `PRODUCTVERSION 6,8,1,0` | Win32 VERSIONINFO |
| 文件版本（字符串） | `WLServerTest.rc` L314 | `VALUE "FileVersion", "6, 8, 1, 0"` | 文件属性页 |
| 产品版本（字符串） | `WLServerTest.rc` L319 | `VALUE "ProductVersion", "6, 8, 1, 0"` | 文件属性页 |
| 打包名称 | `pack_fix5.py` L7 | `pack_name = "WLServerTest_V6.8.1"` | zip 文件名 |

**验证方式**：编译后执行 `powershell -Command "(Get-Item x64/Release/WLServerTest.exe).VersionInfo.FileVersion"`，应返回 `6, 8, 1, 0`。

---

## 6. 编码铁律

### 6.1 源码文件（.cpp / .h / .rc）
- **编码**：GBK（CP936）
- **行尾**：CRLF（`\r\n`）
- **Python 写入时必须**：`open(path, 'wb')` + `data.encode('gbk')`，**禁止**用默认 UTF-8 模式写入

#### 6.1.1 已发生的乱码事故与防复发（必读）
- **现象**：任务面板「状态」列显示 `锟斤拷始锟斤拷`，日志输出显示 `[LOG] TCP 锟斤拷胁通锟斤拷...`（2026-11-17 截图）。
- **根因**：GBK 源码被以 **UTF-8 + errors='replace'** 读取后写回。每个无法解码的 GBK 字节变成 U+FFFD，落盘即 `EF BF BD`；MSVC 按 ANSI/GBK 解释该字节序列，运行时就显示成「锟斤拷」。这不是字体/显示问题，而是**源码字节已损坏**。已确认 `WLServerTestDlg.cpp` 在 Fix9（`903beac`，2026-10-14）由 0 个 `EF BF BD` 突增到 865 个；Fix13 后仍有 759 个，另有 5 个旧文件（注释）也有污染。
- **修复方式**：从干净历史版本（`5a11d74` / `3f13aab` 等 0 污染 blob）按行还原；新增/手工修复 14 行（`请输入客户端信息`、`已停止`、`执行中`、`开始中`、`[LOG] TCP 威胁通道任务已添加` 等）；所有受影响源文件现在 `EF BF BD` 计数为 0，运行时中文串与干净版本逐条一致。
- **防复发（强制）**：
  1. 编译前自动运行 `python tools/check_source_encoding.py`——扫描所有 git 跟踪的 `.cpp/.h/.rc/.bat`，发现 `EF BF BD` 或 UTF-8 BOM 即报错并中止编译。`scripts/build_wlservertest.ps1` 与源码目录 `build_verify.bat` 已接入；`tools/verify_scale_build.py` 也包含该检查。
  2. 任何编辑 **必须**走字节级 GBK 写入（见上方规则）；禁止用默认 UTF-8 的文本编辑器/API 直接保存 `.cpp/.h/.rc`。
  3. 新增中文字符串若担心工具链，优先用 GBK 字节写入，或像 JSON 里那样用 `\xNN` 字节转义（与源文件编码无关）。
  4. 提交前自检：`python tools/check_source_encoding.py` 必须输出 `[OK]`。

#### 6.1.2 版本号同步（强制）

改版本号时**必须四处一次改齐**，禁止只改文件名或只改其中一部分：

1. **界面显示的版本号**：`WLServerTest.rc` 的 `CAPTION "WLServerTest Vx.y.z"`（主窗口标题）；代码里硬编码的版本串也要一并改（`AgentBanner()` 被控横幅、`ApplyRunMode()` 恢复标题、任何关于框）。
2. **文件（资源）版本号**：`WLServerTest.rc` 的 `FILEVERSION x,y,z,0` 与 `PRODUCTVERSION x,y,z,0`。
3. **VERSIONINFO 字符串**：`VALUE "FileVersion", "x, y, z, 0"` 与 `VALUE "ProductVersion", "x, y, z, 0"`。
4. **交付物名称**：`artifacts/WLServerTest_Vx.y.z.../` 目录名、同名 zip、README 标题里的版本。

**校验（强制，发版前必跑）**：

```bash
python tools/check_version_sync.py 6.9.3
```

- 扫描 `src/WLServerTest` 下 `.cpp/.h/.rc/.bat` 全部 `Vx.y.z` 与 `x, y, z, 0`，与期望版本不一致即报错；
- 读取 `x64/Release/WLServerTest.exe` 的 `FileVersion` 与期望比对；
- 检查 exe 内 UTF-16LE 版本串：新版本必须命中，旧版本必须为 0；
- 只有输出 `[OK]` 才允许打包发版。

**事故记录**：2026-12-18 发布 `WLServerTest_V6.9.3-万点双模式` 时只改了目录名与 zip 名，rc 的 `CAPTION` 与 `FILEVERSION` 仍停留在 V6.9.2，界面上看不出任何版本变化，由用户当场指出。此后按本节执行。

### 6.2 Python 辅助脚本
- 代码正文使用 ASCII 半角标点
- 用户输入含全角标点时，先 `replace` 成半角再嵌入源码
- 写 `.sh` 文件前确保 `content.replace(/\r\n/g, "\n")`

### 6.3 路径规范
- Git Bash 命令行路径：`"/c/Users/..."`（正斜杠 + `/c/` 盘符）
- Python/Node 代码内部路径：`"C:/Users/..."`（正斜杠）

---

## 7. 当前代码基线

- **Commit**：`30124d3`
- **Tag**：`v6.8.1`
- **核心变更**：Fix13 — 自动上传全量配置修复 + 版本号升级

### 7.1 Fix13 核心修复摘要

**问题**：勾选"自动上传配置"后，客户端上线自动上传的配置只有个别模块，与手动点击"上传配置"按钮结果不一致。

**根因**：自动上传在客户端上线边缘触发，部分策略模块请求可能因网络/服务器未就绪而失败。旧版重试线程**仅补传主配置（CMDID 201）**，其余 28 个策略模块失败后永不补齐。

**修复**：
1. 新增 `CWLServerTestDlg::UploadAllCfgModulesToServer` 统一全量上传函数（主配置 + 29 个策略模块）
2. 自动上传入口 `UploadClientConfigForClient`、手动上传后台线程、失败重试线程 **三条路径统一调用该函数**
3. 重试线程从"只补主配置"改为"全量重试"，彻底消除模块缺失

### 7.2 涉及的 29 个策略模块

| # | 模块 | CMDID | 说明 |
|---|---|---|---|
| 1 | 主配置 | 201 | 客户端基础配置 |
| 2 | 文件保护 | 241 | FileProtect |
| 3 | 注册表保护 | 240 | RegProtect |
| 4 | 进程审计 | 243 | ProcessAudit |
| 5 | MAC 强制访问控制 | 181 | MacSubObj |
| 6 | 信任进程 | - | TrustProcess |
| 7 | 信任路径 | - | TrustPath |
| 8 | 文件保护例外 | - | FileProtectException |
| 9 | 注册表保护例外 | - | RegProtectException |
| 10 | OS 用户 | - | OSUser |
| 11 | OS 资源 | 361 | OSResource |
| 12 | 扫描例外 | 152 | ScanExclude |
| 13 | 外设白名单 | 122 | UsbWhitelist |
| 14 | UDisk | 120 | UDisk |
| 15 | WiFi | 615 | WiFi |
| 16 | 违规外联 | - | IllegalConnect |
| 17 | 微隔离 | - | Firewall |
| 18 | 安全基线 | 167 | BaseLine |
| 19 | USBKey | 171 | USBKey |
| 20 | 域用户 | 182 | MacDomain |
| 21 | 威胁采集 | - | ThreatDetect |
| 22 | 工单 | - | WorkSheet |
| 23 | 工单结果 | - | WorkSheetResult |
| 24 | MAC 例外 | - | MacException |
| 25 | 信任签名 | - | TrustSigner |
| 26 | 病毒升级 | - | VirusUpgrade |
| 27 | 监视 | - | Surveil |
| 28 | 数据保护 | - | DataGuard |
| 29 | 备份 | - | Backup |

---

## 8. 开发注意事项

### 8.1 线程安全
- `CWLNetCommApi` 是单例，其内部 `pdoPost` 来自外部库 `WLNetComm.dll`，线程安全性不可控
- 后台线程（手动上传、重试）通过 `PostMessage(WM_APP + 101)` 回刷 UI，避免直接操作控件
- `g_csCfgRetryQueue` 互斥锁保护重试队列

### 8.2 策略模板加载
- `CClientConfigUploader::LoadClientConfigTemplate` 加载 `clientConfig.json`
- 各策略模块的 JSON 模板位于 `policies/*.json`，共 28 个文件
- `policy_macsubobj.json` 使用 `items1`/`items2` 结构（非标准 `items`），加载时需兼容

### 8.3 网络通信
- 所有策略上传通过 `CSendInfoToServer` 的 `pdoPost` 发送
- 失败判定：`nRet != CFG_UPLOAD_RET_OK`（其中 `CFG_UPLOAD_RET_OK` 为成功返回值）
- 重试机制：指数退避（1s -> 2s -> 4s -> 8s...），最多 `g_nCfgRetryMaxAttempts` 次

### 8.4 修改禁区
- **禁止**更新 git config
- **禁止**执行 `push --force` 或 `hard reset`
- **禁止**跳过 pre-commit hooks
- 修改前必须先读取现有文件（先读后写原则）

---

## 9. 快速验证 Checklist

发版前必做：

- [ ] `build_verify.bat` 输出 `BUILD_EXITCODE=0`
- [ ] `powershell -Command "(Get-Item x64/Release/WLServerTest.exe).VersionInfo.FileVersion"` 返回目标版本号
- [ ] `python pack_fix5.py` 成功生成 zip，文件数 32 个
- [ ] zip 内 `WLServerTest.exe` 与 `x64/Release/WLServerTest.exe` 字节级一致
- [ ] 主界面标题栏显示正确版本号
- [ ] GitHub Tag 已推送（`git push origin vX.Y.Z`）

---

## 10. 联系方式

- 仓库 Owner：`RogerXie314`
- 项目路径：`D:\Development\IEGPerTest`

---

## 11. 强制协作规则（每次修改必须执行）

> 本规则为项目级强制约定，任何账号、任何会话都必须遵守，用于保证切换账号后能快速接手项目。

- **更新时机**：每次对项目做出任何实质修改（代码、配置、脚本、文档、版本号、构建产物、Git 分支/tag 变更等）后，完成提交前，必须同步更新本文件。
- **更新内容**：在下方「变更日志」追加一条新记录，至少包含：日期、修改人/账号、修改内容摘要、涉及文件路径、影响说明（如需）、下一步计划；并同步刷新第 1 节项目概述、当前版本号、当前基线等受影响字段，使其反映最新状态。
- **口径要求**：状态描述必须与代码、打包产物、远程仓库实际情况一致；版本号以第 1 节记录的当前基线（含 Git tag）为准。
- **增量原则**：变更日志只追加、不覆盖、不删除历史条目，保留完整演进轨迹。
- **交接要求**：本规则本身不得被任何后续修改删除或弱化；若确需调整，须先经仓库 Owner 明确同意。

### 变更日志

- `2026-10-21` | 账号: 当前会话 | 新增第 11 节「强制协作规则」，约定每次修改后必须同步更新本文件并向变更日志追加记录；提交到 main 分支。
- `2026-11-02` | 账号: 当前会话 | 新增评估报告 `docs/评估-单机2000台终端重构理论可行性.html`：面向「5 台主机 × 2000 台 = 10000 台」目标，评估单机承载 2000 台的重构理论可行性（瓶颈定位 / 资源模型 / 6 条重构路径 / 风险边界 / 证据索引）；未改动代码与版本号，仅新增文档。
- `2026-11-02` | 账号: 当前会话 | 修订上述评估报告：新增第 6 节「历史弯路对照与修正」，依据 BUG-2026-001（git e1adb96）、C++ 老工具实测（500/主机、4000 EPS）与历史踩坑记录，把方案定性从「从零重构」修正为「回归＋移植已验证设计」；补充平台 watchdog 90s、短连接端口/TIME_WAIT、发布依赖与 GBK 编码等边界；风险与结论章节顺延为第 7、8 节。
- `2026-11-02` | 账号: 当前会话 | 二次修订上述评估报告（可靠性再评估）：查实 C# 版正是日志压力下落线并被放弃的一方（其在 4000 EPS 量级下被 C++ 老工具反证，修复仅验证到 1000 EPS），据此纠正「把 C# 当已验证参照」的误判——对标对象改为 C++ 老工具；新增第 6.4 节「可靠性判定」，明确「2000 台/主机」为已验证水位（约 500 台/主机）的 4 倍外推、目标吞吐（≈5460 EPS/主机）约为已验证（~1000 EPS/主机）的 5.5 倍，定性为「方向可行、量级高风险、需分阶段实测证伪」。
- `2026-11-09` | 账号: 当前会话 | 仓库整理（**未改动任何源码、未变更版本号**）：① `README.md` 从 V6.5.1 更新到当前基线 V6.8.1——重写版本特性段（V6.7 配置上传 / V6.8 修复 / V6.8.1 Fix13）、补双轨上报表（CMDTYPE 200 vs 150）、补发版检查清单与 `pack_fix5.py` 打包说明、修正产物路径为 `artifacts/WLServerTest_V6.8.1/`、文档索引补 `PROJECT_STATUS.md` 与根因分析；② `.gitignore` 新增 `.dumate/`、`.tmp/`、`.local-archive/` 与源码目录内备份/VS 临时文件规则（DuMate 等本地开发缓存只在本地保留、不入库），并补 `policies/*.json` 可跟踪规则；③ 清理源码目录历史备份：删除 `Backup`~`Backup6`、`.bak_cfg_upload/` 及 `*.bak_fix10`、`*.bak_policy_fix6`、`*.rc.backup`、`*.rc.decoded.txt`、`*.aps`、`*.suo`、`*.user`、`UpgradeLog.htm` 共 16 项（19 个文件），删除前全部打包归档到 `.local-archive/WLServerTest_source_backups_2026-11-09.zip` 并生成 md5 清单 json（已校验条目数与字节数一致；其中 `SendInfoToServer.cpp.bak_policy_fix6` 等 9 个中间态未进过 git，仅存在于该归档）；④ 同步修正 `策略上传根因分析.md` 第 7 节回滚路径，指向归档包与 git 提交 `6c1f544`。影响文件：`README.md`、`.gitignore`、`PROJECT_STATUS.md`、`策略上传根因分析.md`。
- `2026-11-10` | 账号: 当前会话 | 仓库整理收尾（**未改动任何源码、未变更版本号**）：① 源码目录一次性修复脚本 `inspect_dlg.py`/`package_fix3.py`/`patch_dlg2.py`/`patch_dlg_policy.py`/`patch_policy_upload.py` 与 VS 缓存目录 `.vs/` 已清理，脚本先归档到 `.local-archive/WLServerTest_oneshot_scripts_2026-11-10.zip`（5 文件，md5 校验通过）；② `.gitignore` 增加 `.workbuddy/`（工作区记忆目录不入库）；③ 源码目录现仅保留可编译的 26 个 `.cpp/.h`、资源文件、`policies/`（28 个 JSON）与 `x64/Release` 产物。影响文件：`.gitignore`、`PROJECT_STATUS.md`。
- `2026-11-16` | 账号: 当前会话 | **新分支 `refactor/scale-2000-per-host`**（基线 `origin/main` @ `96e89a1`），依据 `docs/评估-单机2000台终端重构理论可行性.html` 实施规模化改造，版本升到 V6.9.0（本分支专用，`main` 不变）。改动：R1 `g_sock[1000]`→`std::vector<SOCKET>` 动态表 + 按客户端索引写入 + 原子计数/越界保护；R2a 心跳由 1 终端 1 线程改为 20 终端/线程（ceil 线程数、末线程实际装载数、启动错峰 500→20ms，保留 `_New` 路径）；R3 日志与心跳统一 `THREAD_PRIORITY_ABOVE_NORMAL`；R4 POLICY 回包不再在 HB 线程同步 HTTPS，改为单工作线程 + 有界队列；R5 注册由每客户端 1 线程改为固定 32 工作线程；R6 重连后发布新 socket + 日志线程每轮刷新 + UI 下拉加 2000。新增 `docs/archive/改造-单机2000台规模化实施说明.md` 与 `tools/verify_scale_build.py`（15 项静态检查全过）。验证：`build_verify.bat` → `BUILD_EXITCODE=0`；exe 文件/产品版本 `6,9,0,0`；`python pack_fix5.py` → `artifacts/WLServerTest_V6.9.0.zip`（32 文件）。**未做实机压测**；R2b 日志池化 / per-socket 发送锁 / R3 实测确认仍为待办，详见专项文档第 5 节。影响文件：`WLServerTestDlg.cpp/.h`、`WLServerTest.rc`、`pack_fix5.py`、`README.md`、`PROJECT_STATUS.md`、新增 2 个文档/脚本。
- `2026-11-17` | 账号: 当前会话 | **修复界面/日志中文乱码（编码回归）**：定位到根因是 GBK 源码被 UTF-8 replace 模式重写，产生 `EF BF BD` 替换字符字节（`锟斤拷`）；首次污染在 Fix9 `903beac`（0→865 个），Fix13 后残留 759 个 + 5 个旧文件注释。按干净历史 blob 逐行还原 111 行、手工修复剩余 14 行，覆盖任务面板状态（`开始中`/`执行中`/`已停止`）、`[LOG] TCP 威胁通道任务已添加`、各 AfxMessageBox 提示与注释；6 个受影响源文件现均无 `EF BF BD`，运行时中文串与干净历史版本逐条比对一致。新增 `tools/check_source_encoding.py` 防复发守卫，接入两个编译脚本与 `verify_scale_build.py`；根因与规则写入第 6.1.1 节。影响文件：`WLServerTestDlg.cpp`、`ProfileConfig.cpp/.h`、`VersionManagementDlg.h`、`client.h`、`RawPacketDlg.cpp`、`build_verify.bat`、`PROJECT_STATUS.md`、新增 `tools/check_source_encoding.py`、`scripts/build_wlservertest.ps1`、`tools/verify_scale_build.py`。
- `2026-11-17` | 账号: 当前会话 | **发布 V6.9.1**（本分支专用，`main` V6.8.1 不变；V6.9.0 产物保留不覆盖，规避运行中 exe 占用）：在 V6.9.0 规模化改造 + 编码乱码修复基础上，版本号整体前进一步——`WLServerTest.rc` 5 处（CAPTION / FILEVERSION / PRODUCTVERSION / StringFileInfo 的 FileVersion、ProductVersion）、`pack_fix5.py` 包名、`tools/verify_scale_build.py` 检查项同步到 `V6.9.1` / `6,9,1,0` / `6, 9, 1, 0`。README 当前 checkout 与版本历史、专项实施说明的版本/验证表同步更新。验证：`BUILD_EXITCODE=0`，exe 版本 `6,9,1,0`，`artifacts/WLServerTest_V6.9.1.zip` 32 文件，`check_source_encoding.py` 与 `verify_scale_build.py` 全通过。影响文件：`WLServerTest.rc`、`pack_fix5.py`、`tools/verify_scale_build.py`、`README.md`、`PROJECT_STATUS.md`、`docs/archive/改造-单机2000台规模化实施说明.md`。
- `2026-11-17` | 账号: 当前会话 | **发布 V6.9.2**（本分支专用，`main` V6.8.1 不变；继 V6.9.1 之后的全部改动，用户用 VS2022 打开 `WLServerTest.vcxproj` 后手动调整界面并打包验证）：① **主对话框 UI 布局调整**——`WLServerTest.rc` 的 `IDD_WLSERVERTEST_DIALOG` 约 42 处控件坐标变化，含日志区按钮下移（`IDC_BUTTON_LOG_ADD` y375→436、`IDC_BUTTON_LOG_STOP` y375→435）、白名单区按钮下移（上传/停止/预览 y232→260、并发输入 y214→236）、心跳区按钮与上传配置按钮微调、多个分类复选框宽度收窄（如 `IDC_CAT_MANDATORY_ACCESS`/`IDC_CAT_OUTBOUND` 87→64 等）；② **VS 资源编辑器规范化**——`WLServerTest.rc` 由 CONTROL 十六进制样式改写为符号样式（BS_AUTOCHECKBOX/LTEXT/GROUPBOX/DEFPUSHBUTTON 等）、段落重排，控件 ID 与标题均保留；VS 同时自动补全 `WLServerTest.vcxproj` 的 manifest 引用与 `WLServerTest.vcxproj.filters` 中 4 个已有 cpp 条目（LogCategoryHelpDlg/RawPacketDlg/WhitelistPreviewDlg/VersionManagementDlg），均为安全变更；③ **清理残留控件引用**——手动删除的 `IDC_STATIC_HB_BADGE`（TCP/Windows 徽标）仍有 1 处 DDX 绑定 + 3 处 `SetWindowText`（`WLServerTestDlg.cpp`）与 1 处成员声明（`WLServerTestDlg.h`），会导致 MFC 启动时绑定不存在控件抛异常，按用户选择从代码移除，共删 5 行；另排查确认 `IDC_LIST_HEARTBEAT_ListShowWindow` 等 4 个缺失 ID 为 V6.9.1 历史遗留、非本次引入；④ **版本号前进一步**——`WLServerTest.rc` 5 处、`pack_fix5.py` 包名、`tools/verify_scale_build.py` 检查项同步到 `V6.9.2` / `6,9,2,0` / `6, 9, 2, 0`，README 当前 checkout 与版本历史、专项实施说明版本引用、本文件头部与当前版本同步。验证：编码守卫 27 文件无 `EF BF BD`/BOM；编译 `BUILD_EXITCODE=0`；exe CAPTION V6.9.2(UTF-16LE)=1、V6.9.1=0、HB_BADGE 引用=0；`artifacts/WLServerTest_V6.9.2.zip` 32 文件；`verify_scale_build.py` 静态检查通过。备份 `.tmp/WLServerTest_*_v692_backup.*`（gitignore，未入库）。影响文件：`WLServerTest.rc`、`WLServerTest.vcxproj`、`WLServerTest.vcxproj.filters`、`WLServerTestDlg.cpp/.h`、`pack_fix5.py`、`tools/verify_scale_build.py`、`README.md`、`PROJECT_STATUS.md`、`docs/archive/改造-单机2000台规模化实施说明.md`（如同步）。**未做实机压测（注：该状态已于本日稍后被用户实测更新，见下条）**。
- `2026-11-17` | 账号: 当前会话 | **主干转正 + 打 tag**：应用户要求，将 `refactor/scale-2000-per-host`（`fcfee3b`）以 `--ff-only` 快进合并到 `main`（`96e89a1`→`fcfee3b`，17 文件），并创建 annotated tag `v6.9.2`（对齐 `v6.8.1` 命名），已推送 `main` 与 tag。远程默认分支仍为 `main`（内容已更新为 V6.9.2），改造分支保留。影响：分支结构与 tag，未改代码。
- `2026-11-17` | 账号: 当前会话 | **实机压测结果回填（用户实测，V6.9.0）**：用户以 **2000 台模拟上线 + 1000 台×1 条威胁检测、合计 2000 EPS，连续运行 6 小时稳定**（无掉线/无异常）。结论：规模化改造的**注册上线路径**（R1 动态 socket 表 / R5 注册 32 并发 / R3 优先级）与**威胁日志路径**（R2a 心跳 20 终端/线程 / R3 日志心跳同级优先级 / R6 重连 socket 发布）在 2000 台 / 2000 EPS 下**已实测通过**；评估报告 §6.4 此前"高风险外推、需实测证伪"的判定，**就这两条路径已被实测证伪**（外推成立）。**如实记录验证边界、不得扩大解释**：① 实测版本为 V6.9.0，V6.9.1/V6.9.2 未改规模化核心逻辑但未单独再跑 6h；② **配置上传路径未纳入本次实测**——V6.9.1 曾在 2000 主机 / 2000 EPS / 5h 下最终失败约 48.75%（`1025/975/1025`），仍是已知短板，需按前述方向（线程池化 + 队列扩容 + 分模块部分成功 + 去重）修复后复测；③ 未做 24h soak、未做平台侧 Flume 入库比对，"稳定"仅为工具侧运行观察；④ 白名单上传、HTTPS 策略拉取等路径未在该规模验证；⑤ per-socket 发送锁未加，2000 EPS 下未观察到碰撞但竞态风险仍在。同步更新：README 开头状态、实施说明 §3/§3.1/§4/§5、PROJECT_STATUS 头部与第 1 节。影响文件：`README.md`、`PROJECT_STATUS.md`、`docs/archive/改造-单机2000台规模化实施说明.md`。**用户指示不打新 tag**（沿用 `v6.9.2`）。
- `2026-12-04` | 账号: 当前会话 | **目录结构迁移：源码从 `external/IEG_Code/code/` 迁出至 `src/`（未改任何源码逻辑、未变更版本号）**。背景：`external/IEG_Code/code/` 是约 100 模块的老 IEG 代码树，仅 `WLServerTest/` 被仓库跟踪，其余依赖目录只存在于本地磁盘；为让用户可安全删除老树，将编译依赖闭包整体随迁。迁移方式（保持 `../` 相对布局，**vcxproj 与源码零改动**）：① `git mv external/IEG_Code/code/WLServerTest src/WLServerTest`（64 个跟踪文件保留历史）；② `mv common/ WLNetComm/ include/` → `src/`；③ 精选拷贝（仅本地不入库）：`lib/Release/x64/` 8 个 .lib、`lib/x64/zlibstat.lib` + `lib/x64/boost/libboost_regex-vc142-mt-s-x64-1_72.lib`、`bin/Release/x64/` WLNetComm.dll + RawPacketEngine.dll、散头文件 `WLCData/{WLSecModLogProcess,wlthread}.h`、`WLCConfig/WLOSUserManage.h`、`WLBaseModule/WLMetaData.h`、`WLCUDisk/PeripheralDevice/{xUSBRule,DevInfo,LinuxOs,WindowsOs}.h`、`WLLoginUI/crypto/sha1.h`、`WLScan/VirusLevelHelper.h`。脚本同步更新：`build_verify.bat`（cd 路径 + 守卫相对路径）、`pack_fix5.py`、`scripts/build_wlservertest.ps1`（5 处）、`tools/check_source_encoding.py`、`tools/verify_scale_build.py`、`.gitignore`（external 白名单段重写为 `src/*` + `!src/WLServerTest/` 段）。验证：编码守卫 27 文件 [OK]；`build_wlservertest.ps1` Release|x64 编译链接通过（exe 版本 6,9,2,0）；`verify_scale_build.py` 16/16 通过；`pack_fix5.py` 重出 32 文件 zip。**验证边界**：仅验证 Release|x64（构建脚本所用配置）；Debug / Win32 / 64bitST 配置引用的 `lib/Debug`、`bin/Release`（32 位）等未随迁，如需这些配置需再补。影响文件：`src/` 整体（git mv）、`.gitignore`、`pack_fix5.py`、`scripts/build_wlservertest.ps1`、`tools/check_source_encoding.py`、`tools/verify_scale_build.py`、`src/WLServerTest/build_verify.bat`（未跟踪文件）、`README.md`、`PROJECT_STATUS.md`。`external/` 剩余老树自此不再被构建引用，可整体删除。
- `2026-12-04` | 账号: 当前会话 | **清理老树最后 1 个 git 跟踪文件**：`external/IEG_Code/code/bin/Release/x64/WLNetComm.dll`（历史遗留、唯一位于 WLServerTest 之外的跟踪文件）执行 `git rm`；dll 已有本地副本 `src/bin/Release/x64/WLNetComm.dll`（与其他二进制依赖一致，不入库）。此后 git 跟踪的 `external/` 路径为 0，删除 `external/` 目录不会产生任何 git 变更。提交 `6876f3b`，`main` 与 `refactor/scale-2000-per-host` 同步快进，**均未推送远程**（待用户确认后 `git push origin main refactor/scale-2000-per-host`）。影响文件：仅 git 跟踪列表。

- `2026-12-23` | �˺�: ��ǰ�Ự | **���� V6.10.0**����֧ feature/wan-10000-multihost������ ȫ�� 55 ��������Ϊ��־�������ToolLog/ToolLogConfirm�����޸���־�ؼ� ES_READONLY �� ReplaceSel ��Ĭ���֣��� ע����·�����·� count/prefix/start_no/start_ip��Զ�̷�֧�� UpdateData(TRUE) ���ָ�Զ��У�飬ͳ�Ƹġ�����/�ۼơ����������㣻�� ����ͬ�������·�̨������/ʱ������ ע��/����/��־����/��ѹ����ָ���ݵȣ��ظ�ָ��ֻ��ִ already=1�����������񣻢� �޸��������б�־δ��ʼ�������״��·����С��������С���ʵ��ע�� 0/ʧ�� 0���� ���������ĵ������롢�Ƴ�����̨�������ص�ַ/̨���������б��־û���[CtrlHosts]�����б�����ǰ׺/��ʼIP/��ʼ��š�������˫��д�벢�ض�У�飻�� ����ģʽ�ûҲ��롸ֹͣ���񡹣��� 9 ���LogTask ������λ��ɾ�� EPS/QPS/��������򡢡�ѹ�����á�������������ͬ�������Ƴ���ע���飻�� DebugTrace ��� exe Ŀ¼ logs/������/debug.log����־���ܺϲ�Ϊ merged_debug.log���汾���Ĵ�ͬ���� V6.10.0��rc 5 �� + ������洮 2 ������check_version_sync.py 6.10.0 [OK]��exe FileVersion 6.10.0.0������ artifacts/WLServerTest_V6.10.0-���˫ģʽ.zip��34 �ļ���3,312,888 �ֽڣ������� OK������ʵ�����飺�״�ע��/�������������ظ��������������stop �����������������ʼ IP ��Ч��WLC_A2 ǰ׺��ʾ����־ԭ�ġ�
- `2026-12-24` | 账号: 当前会话 | **发布 V6.10.1（feature/wan-10000-multihost）**：①配置对话框（IDD_CFG_PROFILE）恢复【注册参数】组——前缀/起始编号/起始IP/台数/同时注册，补 5 条 DDX 与 OnOK 校验（台数>0、起始IP a.b.c.d、前缀与平台 Host 非空），本机与被控端均可直接设置；②添加主机与配置合并为单窗口：新增 IDC_CFG_ADDR(60119)/IDC_CFG_ADDR_LBL(60120)/IDC_CFG_ADDR_TIP(60121)/IDC_CFG_TIP(60122)，CCfgProfileDlg 增加 m_bAddMode/m_addr，编辑模式隐藏地址行；OnAddHost 改走同一对话框，取消“先添加再双击配置”两步；③本机行双向同步：新增 RefreshLocalRow/RefreshSegments/ReadLocalCfgFromMain/WriteLocalCfgToMain，定时器 302 由“只同步台数/版本”扩为整行同步，双击本机行以主界面当前值为初值、保存写回主界面并回读；行台数变化后重算 ClientId 段。编译 Release|x64 0 error；实测 15 项（配置对话框控件齐全、添加窗口同含地址与配置、被控端收到 WLAdd_/5 台/起始编号 3/起始 IP 10.9.8.7、本机行随主界面显示 WLAgain_、双击本机行修改后主界面回写 WLBtn_/6/9/10.8.7.6）；check_version_sync 6.10.1 [OK]；交付包 artifacts/WLServerTest_V6.10.1-万点双模式.zip（34 文件 3,315,138 字节）。main 保持 tag v6.10.0，验收后再合。
- `2026-12-24` | 账号: 当前会话 | **发布 V6.10.2**：①「配置同步」改名「同步」，语义改为按勾选下发配置+汇总状态，不再打开配置窗口（配置在添加主机窗口定稿、双击行可改）；②被控端小批量注册强制逐台（≤200 台），逐条失败可见并输出准确汇总，修复并发池路径提前打印 0/0 与失败未计数；register_only 附带平台地址；③勾选驱动：默认全选，所有指令只作用于勾选行，本机行勾选后才参与，全未勾选时提示且不下发。实测 7/7；check_version_sync 6.10.2 [OK]；交付包 artifacts/WLServerTest_V6.10.2-万点双模式.zip。
- `2026-12-24` | 账号: 当前会话 | **发布 V6.10.3**：①「日志汇总」合并被控端 Debug 日志（被控端勾选 Debug 后随 collect 回传最近 300 行，控制台与本机 debug 合并到 stats\merged_debug.log，agent/local 分段）；②注册失败可定位：逐台日志带客户端 ID/IP 与平台 ip:port，开始行打印平台地址，地址为空中止并提示先「同步」，RegisterClientToServer 结果写 debug.log（REG result=…）。实测 8/8；check_version_sync 6.10.3 [OK]；交付包 artifacts/WLServerTest_V6.10.3-万点双模式.zip。
- `2026-12-24` | 账号: 当前会话 | **发布 V6.10.4（被控端注册可诊断）**：用户指出“本机注册成功、仅被控端失败”，故修正前版归因。①添加主机默认继承主界面平台/日志/心跳/版本（本机已验证可用）；②被控端注册前做平台端口 TCP 探测，失败记录错误码（10061/10060/11001）区分地址错与网络不通；③register 回执带实际参数，主控事件显示“被控端受理注册：将使用平台 X:Y…”。实测 5/5；check_version_sync 6.10.4 [OK]；交付包 artifacts/WLServerTest_V6.10.4-万点双模式.zip。
