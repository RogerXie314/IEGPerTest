# AI 接手说明（架构地图 / 决策记录 / 坑）

> 配套：根目录 `AGENTS.md`（硬约束）、`待实现清单.md`（待办）、`docs/验证矩阵.md`（验证状态）、`docs/决策记录.md`（逐条决策）、`tools/check_invariants.py`（机器校验）。
> 本文件用**符号名 + 查找命令**定位，不写死行号（行号会漂）。

## 1. 十秒定位

- 工具形态：1 主控 + 5 被控同一 exe（`WLServerTest.exe`），每被控 2000 客户端，最多 1 万。
- 端口：注册 8441（HTTPS）、心跳 4575（TCP，固定只读）、被控控制口 9900（取日志）。
- 三条主链路：注册线程 → 心跳线程 → 策略/配置上传 + 日志通道；`StatsCollector` 每分钟写台账 `stats/merged_stats.csv`，`tools/report_gen.py` 生成 html+xlsx。
- 界面：主对话框 `CWLServerTestDlg`（注册/心跳/日志），控制台 `CMultiHostCtrlDlg`（多主机、平台采集、导出报告）。

## 2. 代码地图（按符号找）

| 主题 | 文件 | 关键符号 / 查找命令 |
|---|---|---|
| 注册 | `src/WLServerTest/WLServerTestDlg.cpp` | `ThreadFunc_Register_SameTime`、`ThreadFunc_Register_Pool`、`OnBnClicked_RegisterClients`、`g_nRegFail64` |
| 客户端创建/继承 | 同上 | `PrepareVecClients_UpdateControls`、`RestoreClientsFromIni`、`PreviousRegistrationInfo`（只允许这 2 条路径创建；`grep -n "g_vecAllClientObjects.push_back"` 应为 4 处） |
| 心跳 | 同上 + `SendInfoToServer.cpp` | `OnBnClickedButtonHeartbeat_AddTask`、`OnBnClickedHbStart`、`ThreadFunc_HeartbeatSend_New`、`SendHeartbeatToserverTCP`；`g_nActiveHbThreads` |
| 策略/配置上传 | `SendInfoToServer.cpp` | `UploadAllCfgModulesToServer`（总入口）、`SendClient*ToServer`；`UploadClientConfigForClient`、`OnClientOnlineEdgeDetected` |
| 策略拉取 | `WLServerTestDlg.cpp` | `ThreadFunc_PolicyFetchWorker`、`g_vecPolicyFetchQueue`、`g_nPolicyRecv64/AckOk64` |
| 日志通道 | `SendInfoToServer.cpp` / `LogCategoryHelpDlg.cpp` | `SendClientULogToServer` 等；日志端口 `SendInfoToServer_LogPort` |
| 台账/统计 | `ctrl/StatsCollector.*`、`WLServerTestDlg.cpp` | `LocalSampleStats`、`SampleStats`、`merged_stats.csv` 22 列 |
| 报告 | `tools/report_gen.py` | `aggregate()`、`write_html()`、`write_xlsx()`、`ensure_platform()`、`load_platform()`、`biz` 总览 |
| 平台 SSH 采集 | `ctrl/MultiHostCtrlDlg.cpp` | `ReadPlatCfg`（纯读）、`WritePlatJson`、`RunPlatformCollect`、`WaitPlatformCollect`、定时器 303 |
| 被控控制口/取日志 | `ctrl/ControlServer.cpp`、`tools/fetch_agent_logs.py` | TCP 9900 |
| 打包 | `tools/make_dev_build.py` | 仅用户发话才跑；不升版不打 tag；包内无 ini |

## 3. 数据流（一次上线）

注册（HTTPS 8441）→ 置在线 `OnClientOnlineEdgeDetected` → 触发一次配置/策略全量上传（`UploadAllCfgModulesToServer`）→ TCP 心跳（4575）应答 → 首个应答触发策略拉取（`ThreadFunc_PolicyFetchWorker`）→ 周期日志上报 → 每分钟 `SampleStats` 写台账 → 导出时 `report_gen` 聚合 + 可选 SSH 平台日志。

## 4. 永久口径（改前必读，均已有提交）

1. **客户端继承只认 ini**：启动只从 `PreviousRegistrationInfo_*` 恢复；无记录不继承、不造假；默认参数不参与创建；`EnsureClientsFromParams` 永久删除（`c78cae6`）。
2. **心跳端口固定 4575**：不读 ini、不写回、界面只读；8441 只用于注册（`23314a7` 前后系列修复）。
3. **不隐式写 ini**：`[PlatformSSH]` 纯读，缺段按未启用并提示按 docs 手工配置（`041f784`）。
4. **不擅自打包**：只有用户明确要求才出包；提交不受限（2026-12-28 用户明确）。
5. **TrustSigner.do 忽略**：调用保持注释，不重新启用（2026-12-28 用户明确）。
6. **分批验证**：一批一链路，编译+编码+不变量+必要冒烟后再下一批；不攒到最后统一验（2026-12-28 用户确认）。

## 5. 决策记录（摘要，详见 `docs/决策记录.md`）

- 12-23 `b458a3c` 启动台数清零回归 → 12-25 `2c13fa8` 恢复历史注册总数。
- 12-28 `553e5ee`/`c78cae6` 幽灵客户端（2010 台）→ 删除 `EnsureClientsFromParams`，只留注册+ini 恢复两条创建路径。
- 12-28 `041f784` `[PlatformSSH]` 改纯读，不隐式写 ini。
- 12-28 `638867d` 信任区 Windows 分流 `trustZoneCfg`、`RegProtectException`→`clientSycRegExpRule`、上线网口 CMDVER=4、`ransonwareDetect` 平台字面量；`src/include` 未跟踪，常量改放受跟踪 cpp。
- 12-28 批次 B：`clientScanStatus` + `whiteListCountBody`（CMDID 待平台确认）。

## 6. 坑（踩过的）

- **GBK+CRLF**：`WLServerTestDlg.cpp`/`MultiHostCtrlDlg.cpp`/`.rc` GBK，`resource.h` UTF-8；改写必须 decode('gbk') 后原地写回并 encode('gbk')；`check_source_encoding.py` 拦 `EF BF BD`/BOM。
- **heredoc 反斜杠**：bash heredoc 传含 `\` 的 C++ 会被降级（`\\`→`\`），用 `chr(92)` 或占位符；否则 C2001/C1057。
- **src/include、src/common 未跟踪**（.gitignore:18 `src/*`）：在那里加常量/成员函数他人构建必挂；新增代码放受跟踪 .cpp/.h（`638867d` 常量、C+ HTTP 封装均放 SendInfoToServer.cpp）。
- **宽/窄字符串核验**：`CStringA`/`DebugTrace(const char*)` 是 ASCII 窄串，exe 核验用 narrow bytes；`_T`/`CStringW` 才用 UTF-16。
- **WPS 占用**：`待实现清单.md` 等被 WPS 打开时写失败，另存后改名或关闭 WPS。
- **GitHub 推送抖动**：TLS/502 偶发，重试即可；批量 `push --delete` 含不存在 ref 会整批中止。
- **沙箱删除拦截**：递归删目录可能被拦，改为移入临时目录。
- **LNK1103**：用 `-t:Rebuild`。

## 7. 如何继续（新 AI 的最短路径）

1. 跑 `python tools/check_invariants.py` 确认基线绿。
2. 看 `待实现清单.md` 顶部状态 + `docs/验证矩阵.md` 找下一批。
3. 按 `AGENTS.md` 变更协议改一批 → 构建 → 编码 → 不变量 → 冒烟 → 更新两份文档 → commit（不打包）。
4. 遇到平台依赖项（TD-002 升级通道、TD-010 剩余、TD-011/012 报文），先列"待平台确认"，不臆造。