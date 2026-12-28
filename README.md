# IEGPerTest — WLServerTest 压测工具

WLServerTest 是基于老 IEG 代码树持续翻新的 MFC 桌面压测工具（x64 单 exe），用于模拟客户端注册、TCP/HTTPS 心跳、威胁日志上报、白名单上传、策略配置上传，并支持 1 主控 + 多被控的分布式压测。源码统一 **GBK（CP936）+ CRLF**。

## 当前状态

- **`main` = V6.10.0**（tag `v6.10.0`，万点双模式合并主干）。
- **日常开发分支 `feature/wan-10000-multihost` = V6.10.14**（最新 tag `v6.10.14`）。
- **交付节奏（TD-009）**：日常小修出 **dev 构建**——不升版本号、不打 tag，包名带时间+短哈希，包内 `BUILD_INFO.txt` 记录提交/分支/构建时间；一批修复验证通过后才升版、写版本描述、打 tag、出正式包。启动日志会打印 `BUILD V6.10.x compiled <日期> <时间>`，拿到任何包都能对上提交。
- 最近内测包：`artifacts/WLServerTest_dev_<yyyymmdd-HHMM>_<hash>.zip`（35 个文件，**不含** `WLServerTest.ini`）。
- 里程碑 tag：`git tag -l 'milestone/*'`（6 个，见 [`docs/releases/MILESTONES.md`](docs/releases/MILESTONES.md)）。

## 主要能力

| 能力 | 说明 |
| --- | --- |
| 客户端注册 | 并发批量注册，devid 从服务端获取后持久化到 INI `[DevID]`，重启免重注册 |
| TCP 心跳 | 按 ClientID 保活，独立启停；20 终端/线程，注册回执齐后再起（≤60s） |
| HTTPS 心跳 | WinHTTP POST `/USM/clientHeartbeat.do`，忽略证书错误 |
| 威胁日志 | TCP/HTTPS 双通道，31 类分类按位掩码过滤，未勾选零开销 |
| 白名单上传 | 批量上报文件白名单到平台，支持预览 |
| 策略配置上传 | 主配置 `clientRefresh.do`（CMDID 201，182 项字段）+ 27 个策略模块（`policies/*.json`；TrustSigner 已废弃）；自动/手动/失败重试三路径统一全量 |
| 多主机控制台 | 1 主控 + 5 被控（同一 exe 双角色）；控制台 12 列、KPI、配置一致性比对（不一致列期望/实际） |
| 被控端日志 | `tools/fetch_agent_logs.py` 走 TCP 9900 直接拉取台账/debug，无需手工点「日志汇总」 |
| 无缝升级 | 覆盖新版本后启动即从 ini `PreviousRegistrationInfo_*` 恢复已注册客户端，可直接开始心跳 |
| 攻击报文回放 | 从抓包样本加载，按 stream 拆分回放（依赖 `RawPacketEngine.dll`） |

**规模**：单机 2000 台 / 2000 EPS 连续 6 小时实测稳定（V6.9.0 起）；万点 = 5 台被控 × 2000。

## 编译

推荐直接用 MSBuild（已验证；`scripts/build_wlservertest.ps1` 在 publish 阶段曾出现 600s 超时）：

```bash
MSYS_NO_PATHCONV=1 "C:/Program Files/Microsoft Visual Studio/2022/Professional/MSBuild/Current/Bin/MSBuild.exe" \
  src/WLServerTest/WLServerTest.vcxproj -p:Configuration=Release -p:Platform=x64 -m -nologo
```

产物：`src/WLServerTest/x64/Release/WLServerTest.exe`。

- 源码 GBK+CRLF，用 Python 改写须 `open(...,'wb')` 后 `encode('gbk')`；编译前由 `python tools/check_source_encoding.py` 拦截 `EF BF BD` / UTF-8 BOM 回归。
- 若出现 `LNK1103 调试信息损坏`，用 `-t:Rebuild` 全量重建即可。
- 已知无害警告：`resource.h` / `RawPacketDlg.cpp` 的 C4819。

## 交付与打包

**内测（默认）**：

```bash
python tools/make_dev_build.py "本次说明"
```

复制 exe、`RawPacketEngine.dll`、`clientConfig.json`、`WLNetComm.dll`、`tools/report_gen.py`、`tools/fetch_agent_logs.py`、`policies/`，生成 `artifacts/WLServerTest_dev_<时间>_<短哈希>.zip`，内含 `BUILD_INFO.txt`；校验包内无 ini。

**正式发布**（验证通过后）：升版本号 → 写 `VX.Y.Z-版本描述.md` → 打 tag → 用 `pack_v61xx.py` 同款逻辑出正式包（命名 `WLServerTest_VX.Y.Z-主题.zip`）→ 推送。

**归档策略**：`artifacts/` 已在 `.gitignore`；只保留最近 2 个正式包 + 当前内测包。

**部署**：整目录拷到目标机器双击 exe；若提示缺 `WLNetComm.dll`，从 `src/bin/Release/x64/` 拷入同目录。覆盖升级沿用运行目录已有 `WLServerTest.ini`（包内不带 ini）。

## 版本号与发版检查

版本号需同步 6 处（rc 文件/产品版本数值与字符串、界面标题、打包名等），发版前跑：

```bash
python tools/check_version_sync.py 6.10.14
```

细则见 `PROJECT_STATUS.md` 第 6.1.2 节。检查项：

- [ ] MSBuild 0 error；`LNK1103` 时改用 `-t:Rebuild`
- [ ] `(Get-Item ...WLServerTest.exe).VersionInfo.FileVersion` 与版本号一致
- [ ] `check_version_sync.py` 输出 `[OK]`
- [ ] 内测包含 `BUILD_INFO.txt`、无 ini、35 个文件
- [ ] 正式包额外有 `VX.Y.Z-版本描述.md` 与 tag
- [ ] 主界面标题栏版本号正确

## 文档

- [`PROJECT_STATUS.md`](PROJECT_STATUS.md) — 接手必读：当前基线、目录结构、版本号规范、编码铁律、线程安全约定、变更日志
- [`待实现清单.md`](待实现清单.md) — TD-001 ~ TD-012（TD-003 已并入 TD-002、TD-007 已并入 TD-005；TD-010~012 为接口缺口补齐）
- [`docs/IEG客户端注册上线自动调用接口清单.md`](docs/IEG客户端注册上线自动调用接口清单.md) — 真实客户端注册/上线自动调用的 62 个接口，及与工具的比对结果
- [`docs/releases/MILESTONES.md`](docs/releases/MILESTONES.md) — 里程碑 tag 一览与已清理 tag 对照
- [`docs/经验教训-日志类型实现.md`](docs/经验教训-日志类型实现.md) — 日志类型踩坑总结
- `docs/archive/` — 历史文档（项目实施文档、2000 台改造与评估、老工具对比、策略上传根因分析等）
- `docs/releases/` — 旧版本描述（V6.5.1 ~ V6.10.5）
- [`tools/README.md`](tools/README.md) — Python 白名单解析工具（CLI + GUI）

## 仓库结构（main 分支）

```
README.md
PROJECT_STATUS.md               # 项目状态 / 变更日志
待实现清单.md                    # TD 待办
src/
  ├── WLServerTest/             # 主工具源码
  │     ├── WLServerTestDlg.cpp/.h    # 主对话框 + 多主机控制台
  │     ├── MultiHostCtrlDlg.cpp/.h   # 控制台行/任务/配置下发
  │     ├── SendInfoToServer.cpp/.h   # 日志/心跳/策略/配置报文
  │     ├── ClientConfigUploader.cpp  # clientConfig.json 加载
  │     ├── policies/*.json           # 策略模板（27 在用 + TrustSigner 废弃）
  │     └── clientConfig.json         # 主配置模板
  ├── include/ bin/ lib/ …      # 编译依赖（部分仅本地）
docs/                           # 文档（archive/ 历史、releases/ 旧版本描述）
tools/                          # make_dev_build.py、fetch_agent_logs.py、check_* 等
scripts/build_wlservertest.ps1  # 一键编译（publish 阶段可能超时，优先用 MSBuild）
artifacts/                      # 打包产物（已 gitignore）
archive/                        # SimulatorApp 历史构建脚本
```

`.dumate/`、`.tmp/`、`.local-archive/` 为本地缓存，已在 `.gitignore` 排除。

## 分支结构（重要）

| 分支 | 主推工具 | 架构 | 版本 |
| --- | --- | --- | --- |
| **`main`** | **WLServerTest** | MFC + 原生 C++ | **V6.10.0** |
| `feature/wan-10000-multihost` | WLServerTest | 同上（万点迭代） | **V6.10.14** |
| `simulator-subprocess` | SimulatorApp | C# WPF + NativeRunner.exe 子进程 | v3.9.7 |
| `simulator-inproc-dll` | SimulatorApp | C# WPF + NativeSender.dll 同进程 | v3.7.31 |

`main` 不保留 SimulatorApp 源码；编译/修改 SimulatorApp 请切到对应分支。

## 技术栈

| 模块 | 技术 |
| --- | --- |
| WLServerTest | MFC + VS2022 + C++17 + 静态链接 WLUtilities/WLProtocal/WLCData + `RawPacketEngine.dll` |
| 通信 | 自研 `CWLNetCommApi`（TCP 心跳/日志/注册）+ WinHTTP（HTTPS 心跳、策略/配置上传） |
| 持久化 | `WLServerTest.ini`（服务器、`[DevID]`、`[CtrlHosts]`、`PreviousRegistrationInfo_*`、上传重试参数）/ `Clients.log` |
| 辅助脚本 | Python 3.13（打包、日志拉取、版本/编码校验） |

## 历史版本

| 版本 | 关键内容 |
| --- | --- |
| V6.10.14 | 覆盖升级无缝切换：启动从 ini 恢复已注册客户端与计数，注册同 ID 去重 |
| V6.10.13 | 心跳 0 台复位（reg_same 路径残留标志） |
| V6.10.12 | 本机起压等注册回执齐再起心跳；Debug 日志默认勾选并新增关键行 |
| V6.10.11 | 配置一致性比对修复（列错位导致误报），不一致列出期望/实际 |
| V6.10.10 | 策略接收门控 + 「策略收到」统计（AckOk），删除恒 0 的「心跳回包」 |
| V6.10.9 | 「停止」拆为场景/本机日志两段独立停止 |
| V6.10.7 | 控制台列合并为 12 列，任务列按运行标志显示 |
| V6.10.0 | 万点双模式（1 主控 + 5 被控）合并 main |
| V6.9.2 | 单机 2000 台规模化改造转正；2000 台/2000 EPS/6h 实测 |
| V6.8.1 | Fix13 自动上传全量配置三路径统一 |
| V6.7 | 配置上传 182 项字段 + 28 个策略模块 + policies 模板随包 |
| V6.5.1 | 高并发日志掉线修复（devid 竞态/心跳日志 devid 一致） |

## 已知限制与待办

- 配置上传路径在 V6.9.0 实测有约 49% 最终失败，后续版本未复测，需重新验证（TD-007 一并覆盖）。
- 24h soak 与平台入库比对仍待办。
- TD-008 诊断日志补全（启动横幅已落地，注册失败明细/心跳停止原因等待做）。
- 工具与真实客户端的接口差异见 `docs/IEG客户端注册上线自动调用接口清单.md` 第 2～3 节（逐项接口与路由修正）及同目录《核查意见》。
- Git 代理（如需）：`git config --global http.https://github.com.proxy http://127.0.0.1:7897`。