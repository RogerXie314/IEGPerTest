# IEG 客户端注册/上线自动调用接口清单

> 依据：当前 `ieg-client` 代码（`C:/work/sasoc/code/sasoc-upgrade/tool/ieg-client`，HEAD `2ef51cc` 2026-12-25 16:02）。
> 口径实现集中在 `ConfigCategory.defaultAutoReportEndpoints()`、`CommandResponder.sendCategories()`、`Registrar`、`SimEngine.reportOnOnline()`。
> 生成日期：2026-12-25。

## 一、口径说明

1. **注册动作本身**只调用 1 个接口：`POST /USM/clientLogin.do`（`Registrar.registerOne`）。首次注册、切换平台、平台回 `cmdId=18` 后的自动重注册都走它。
2. **注册成功 / 离线→上线（心跳恢复）/ 重连** 时，按 `ConfigCategory.defaultAutoReportEndpoints()` 自动上报一轮，默认 **62 个接口**（下节按实际发送顺序列出）。
3. 该口径由 M1 开关控制：`--auto-config-report-after-register=true`（注册成功后）与 `--report-on-online=true`（上线/重连时）；模拟器默认均为 `false`（不勾选不发）。两者共用同一每设备串行队列，`markOnlineReported()` 去重，同一轮在线只报一次。
4. `--report-on-online-endpoints` 可覆盖默认集合：留空=默认 62 个，`none`=不发，`all`=全部 85 个，或逗号分隔指定接口。下面列的是**留空时的默认口径**。
5. 发送顺序与代码一致：按 `CommandResponder.doSendCategories()` 的类别顺序，`clientRefresh`/`resourceMessage` 作为全量 UPDATE 放最后（`STATE` 类）。
6. 默认集合 = 全部 28 类 / 85 个接口，扣除 `UPGRADE`（除 2 个）、`SAFE_STORE`、`UPLOAD_FILE`（除 1 个例外）、`LEGACY` 类，再补回 `/virusUpgradeConfig.do`、`/getUpgradeVersion.do`、`/upLoadSysLoadFileEX.do`；`/clientSafeReport.do` 默认取消勾选。
   - `/getUpgradeVersion.do`、`/upLoadSysLoadFileEX.do` 为 2026-12-25 按真实客户端注册日志补入；
   - `/upLoadSysLoadFileEX.do` 是文件类中唯一默认例外（真实注册日志：注册后 1 分钟内出现 1~2 次）；
   - `/clientSafeReport.do` 默认不勾（收到即为每台设备生成等保/电力 PDF，压测会拖垮 234 平台），但仍在弹窗候选中，可手工勾选。
7. 所有路径均为 `https://<host>:8441/USM` 前缀之后的相对路径。

## 二、默认自动调用的 62 个接口（按发送顺序）

| 序号 | 类别 | 请求路径（/USM 下） | 业务说明 | 备注 |
|---|---|---|---|---|
| 1 | 用户信息 | `/Userinfo.do` | 操作系统用户列表（用户名/SID/归属域） | |
| 2 | 扫描例外 | `/scanExcludeConfig.do` | 病毒扫描例外路径 | |
| 3 | 信任区审计 | `/trushPathCfg.do` | 信任路径清单 | |
| 4 | 信任区审计 | `/trushProcessCfg.do` | 信任进程清单 | |
| 5 | 信任区审计 | `/ProcessAudits.do` | 进程审计规则 | |
| 6 | 网络防护 | `/clientFirewallConfig.do` | 主机防火墙白名单 | 服务端不剥壳，单对象报文 |
| 7 | 网络防护 | `/illegalConnectConfig.do` | 非法外联防护配置 | Enable=2 为启用 |
| 8 | 网络防护 | `/clientNetServerConfig.do` | 网络服务白名单 | |
| 9 | 外设文件保护 | `/hotplugDev.do` | 外设管控：U盘/光驱/蓝牙/串并口开关与 U 盘注册 | |
| 10 | 外设文件保护 | `/FileProtect.do` | 文件保护：受保护文件/目录清单 | |
| 11 | 外设文件保护 | `/FileProtectException.do` | 文件保护例外路径 | |
| 12 | 外设文件保护 | `/USBKeyConfig.do` | USBKey（运维 Key）认证与绑定 | |
| 13 | 病毒勒索防护 | `/clientScanConfig.do` | 病毒扫描配置（扫描范围与方式） | |
| 14 | 病毒勒索防护 | `/virusProtect.do` | 病毒防护开关（CMDID 280）与详细配置（CMDID 281） | 同路径发 2 个报文 |
| 15 | 病毒勒索防护 | `/clientSuspiciousFiles.do` | 可疑文件清单 | |
| 16 | 病毒勒索防护 | `/quarantine.do` | 隔离区文件清单 | |
| 17 | 病毒勒索防护 | `/ieg/ransonwareDetect.do` | 勒索/行为监测配置（CMDID 501） | |
| 18 | 病毒勒索防护 | `/clientScanStatus.do` | 白名单扫描状态 | |
| 19 | 病毒勒索防护 | `/presetWhitelist.do` | 预置白名单查询 | 响应若带下载 URL，下载接口默认被拦截 |
| 20 | 安全检测资产 | `/safeReportMessage.do` | 安全检测周期配置 | |
| 21 | 安全检测资产 | `/clientLoginAssets.do` | 资产信息与责任人 | |
| 22 | 强制访问控制 | `/AccessControlConfig.do` | 强制访问控制主配置（主体/客体） | |
| 23 | 强制访问控制 | `/AccessControlDomainRule.do` | 强制访问控制安全域规则 | |
| 24 | 强制访问控制 | `/AccessControlObjectRule.do` | 强制访问控制例外规则 | |
| 25 | 安全基线 | `/BaseLineServiceManager.do` | 系统服务白名单 | CMDID 177，头里带 LEVEL |
| 26 | 安全基线 | `/BaseLinePortManager.do` | 端口白名单 | CMDID 178 |
| 27 | 安全基线 | `/BaseLineConfig.do` | 基线当前配置（口令策略/审计类别/安全选项等） | |
| 28 | 审计日志 | `/auditClientLogin.do` | 主机卫士登录登出日志 | 写 DB 日志表，非 ES |
| 29 | 审计日志 | `/auditUserOperateLog.do` | 主机卫士账号操作日志 | 写 DB 日志表 |
| 30 | 审计日志 | `/modifySysUsers.do` | 操作系统用户操作日志 | 写 DB 日志表 |
| 31 | 审计日志 | `/clientNetServerLog.do` | 网络服务日志 | 写 DB 日志表 |
| 32 | 审计日志 | `/auditKernelLog.do` | 系统内核操作日志 | 写 DB 日志表 |
| 33 | 注册表保护 | `/RegProtect.do` | 注册表保护策略（Enable/alarmMode） | |
| 34 | 注册表保护 | `/clientSycRegExpRule.do` | 注册表例外规则 | |
| 35 | 系统信息 | `/clientSystemInfo.do` | 设备系统信息（OS/补丁），按原始文本落库 | |
| 36 | 远程登录 | `/remoteLoginPolicy.do` | SSH 远程登录策略（最大连接数/公钥/来源 IP） | |
| 37 | 日志规格 | `/clientLogPolicy.do` | 日志存储规格（空间/周期） | |
| 38 | 日志规格 | `/LogServerConfig.do` | 日志服务器配置 | |
| 39 | 通用配置 | `/clientCommonConfig.do` | 会话超时与密码复杂度 | |
| 40 | 通用配置 | `/ClientIEGUserPasswordExpiration.do` | 密码超期强制变更 | |
| 41 | 系统加固 | `/ieg/systemProtect.do` | 系统加固项（MBR/快照/注入/进程/驱动加载等） | |
| 42 | 病毒扫描 | `/virusScan.do` | 病毒扫描任务状态 | |
| 43 | 病毒扫描 | `/syncVirusDetail.do` | 病毒详情增量上报 | 满 50 条或状态变化触发 |
| 44 | 病毒扫描 | `/SyncVirusNum.do` | 已/未处置病毒数 | 无 Head 头，body 直接是数组；大写 S |
| 45 | 病毒扫描 | `/threatdetect.do` | 威胁检测配置：诱捕/系统日志采集/数据采集/行为监测 | CMDID 320/321/322/501 分派 |
| 46 | 版本升级 | `/getUpgradeVersion.do` | 客户端/病毒库版本查询与上报 | 注册后默认调；同路径发 2 个请求（版本上报+升级查询）；响应中的下载 URL 与 `/downloadResult` 被默认白名单拦截 |
| 47 | 版本升级 | `/virusUpgradeConfig.do` | 病毒库/引擎升级配置上报 | 不是下载，是配置上传 |
| 48 | 工单上报 | `/ReportWorkSheet.do` | 工单文件清单 | 工单扩展头（多 WorkSheetID/State） |
| 49 | 工单上报 | `/ReportWorkSheetResult.do` | 工单策略执行结果 | |
| 50 | 文件上传 | `/upLoadSysLoadFileEX.do` | 开机加载文件上传（裸流） | 文件类唯一默认例外；依据 2026-12-25 真实注册日志 |
| 51 | 数据保护 | `/ieg/dataProtect.do` | 数据保护策略（受保护文件类型与处置） | CMDID 502 |
| 52 | 数据保护 | `/ieg/dataBackup.do` | 备份恢复策略（备份目录/周期） | CMDID 503 |
| 53 | 数据保护 | `/ieg/dataBackupLog.do` | 备份区操作日志 | CMDID 603/CMDTYPE 200 |
| 54 | 无线网络 | `/ieg/WiFiScan.do` | 扫描到的 WiFi 热点 | |
| 55 | 无线网络 | `/ieg/WiFiWhiteList.do` | WiFi 白名单 | |
| 56 | 远程运维 | `/ieg/remoteOM.do` | 运维模式开关 | |
| 57 | 远程运维 | `/ieg/rpc/remoteConnReq.do` | 远程运维连接申请与结果 | |
| 58 | 远程运维 | `/ieg/rpc/remoteShutdown.do` | 远程运维断连响应 | |
| 59 | 外设白名单 | `/hotplugUsbDev.do` | USB 设备白名单 | |
| 60 | 应用商店 | `/clientSafetyAppStat.do` | 应用商店安装包安装状态 | |
| 61 | 客户端状态 | `/clientRefresh.do` | 客户端状态全量刷新 | 放最后发；全量 UPDATE |
| 62 | 客户端状态 | `/resourceMessage.do` | 系统资源占用与告警阈值（CPU/内存/磁盘） | 放最后发 |

按类别计数：用户信息 1、扫描例外 1、信任区审计 3、网络防护 3、外设文件保护 4、病毒勒索防护 7、安全检测资产 2、强制访问控制 3、安全基线 3、审计日志 5、注册表保护 2、系统信息 1、远程登录 1、日志规格 2、通用配置 2、系统加固 1、病毒扫描 4、版本升级 2、工单上报 2、文件上传 1、数据保护 3、无线网络 2、远程运维 3、外设白名单 1、应用商店 1、客户端状态 2，合计 62。

## 三、不在默认自动调用范围内的接口

### 3.1 在弹窗候选中（78 个候选），但默认不勾选的 16 个

| 分组 | 接口 | 说明 |
|---|---|---|
| 安全检测报告 | `/clientSafeReport.do` | 默认不勾；手工勾选后注册/上线会调；平台收到即生成等保/电力 PDF |
| 客户端升级下载（6） | `/clientUpdateResult.do`、`/clientDownloadVirusDBStatus.do`、`/selfUpdateSoftwareSyncCfg.do`、`/downloadResult.do`、`/clientUpdateConfig.do`、`/ieg/upgrade/version` | 升级结果/下载进度/升级配置查询/病毒库版本查询 |
| 安全存储链路（4） | `/ieg/safestore/packageManagement/authCheck.do`、`.../queryfile.do`、`.../startVirScan.do`、`.../queryScanStatus.do` | 换 key→查包→扫码→取结果（`fileUpload` 属文件类不在候选） |
| 旧版兼容（5） | `/upLoadWhiteFileList.do`、`/upLoadSysLoadFile.do`、`/upLoadSysLog.do`、`/illegalConnectLog_old.do`、`/clientAdminLog_old.do` | 新版客户端已改走裸流上传/日志通道 |

### 3.2 完全不在自动上报弹窗的 7 个文件类接口（永远不自动发）

`/upLoadSysWhiteFile.do`、`/upLoadSysLogFile.do`、`/upLoadNotWhiteFile.do`、`/uploadClientLog.do`、`/ieg/safestore/packageManagement/fileUpload.do`、`/notLoginDownLoad/downloadPresetWhitelistByFileName.do`、`/notLoginDownLoad/downloadSoftwareAndVirusLibByFileName.do`

## 四、注册/上线流程中的非配置类调用（不在 62 内）

| 接口/通道 | 说明 | 依据 |
|---|---|---|
| `POST /USM/clientLogin.do` | 注册本身：首次注册、切换平台、平台回 `cmdId=18` 自动重注册 | `Registrar.registerOne` |
| TCP 长连接心跳（`CMD_HEARTBEAT=1`） | 上线后的周期心跳走 TCP 长连接；`ProtocolConstants.API_HEARTBEAT` 常量在代码中无 HTTP 调用点 | `WlTcpClient`、`ProtocolConstants` |
| `/USM/clientResult.do` | 收到平台指令后的回执（运行期，不是注册/上线固定触发） | `CommandResponder` |
| `/USM/clientRefresh.do` + `/USM/resourceMessage.do` 或 `/USM/Userinfo.do` | 平台下发指令回执后的补报（`cmdId=186` 补 Userinfo，其余补状态），不是注册/上线固定触发 | `CommandResponder.needsStateReport/wantsUserReport` |

## 五、建议与客户端研发核对的 6 个点

1. **62 个里哪些是首次注册必发，哪些是条件调用**：接口清单 xlsx 的 I 列标注了大量"条件调用：初始化/注册同步/待传数据"。代码默认集合把它们全部当作注册后自动发一轮，需要确认真实客户端是否每次注册/上线都对 62 个全量发，还是只在首次/配置同步时发。
2. **`/getUpgradeVersion.do` 同路径 2 个请求**：升级版本上报（351 分支）+ 升级查询；响应下发升级 URL 时是否会立刻下载（模拟器默认拦截下载与 `/downloadResult`）。
3. **`/upLoadSysLoadFileEX.do`**：注册后 1 分钟内 1~2 次是否稳定；后续开机加载文件解析任务是否还会再传。
4. **`/clientSafeReport.do`**：真实客户端是注册即报，还是仅在安全检测任务完成/平台请求报告时报；默认不勾是否与客户端行为一致。
5. **心跳通道**：真实客户端是 TCP 长连接心跳还是 HTTPS `/clientHeartbeat.do`，或两者并存（接口清单 I 列写"是（网络版且注册/服务端信息有效）"）；模拟器当前未发 HTTP 心跳。
6. **`/presetWhitelist.do`**：响应带下载 URL 时是否立即触发 `/notLoginDownLoad/downloadPresetWhitelistByFileName.do` 下载；代码默认 `--preset-whitelist-download=false` 且该下载在自动上报排除集合内。

## 六、代码依据

| 文件 | 位置 | 作用 |
|---|---|---|
| `net/ConfigCategory.java` | 枚举 48–208；`defaultAutoReportEndpoints()` 305–327；`DEFAULT_AUTO_REPORT_UNCHECKED_ENDPOINTS` 336–337；`ONLINE_REPORT_BITS/EXCLUDED` 400–418；`DEFAULT_AUTO_FILE_EXCEPTIONS` 266–271 | 接口分类、默认 62 口径、排除项 |
| `net/CommandResponder.java` | `doSendCategories()` 648–746；`sendCategories()` 579–615；`sendAutoReportScoped()` 521–533 | 实际发送接口与顺序 |
| `net/Registrar.java` | `registerOne()` 343–433 | 注册只调 `/clientLogin.do` |
| `engine/SimEngine.java` | 950–957（注册后 `reportOnOnline`）；1005–1025（注册后自动上报）；1362–1405（上线/重连触发） | 触发时机 |
| `OnlineReportPolicyTest.java` | 27–134 | 断言默认 62 个、候选 78 个、排除集合 |
| git HEAD | `2ef51cc`（2026-12-25 16:02） | 按真实客户端注册日志补齐 `/getUpgradeVersion.do`、`/upLoadSysLoadFileEX.do` |

## 七、与 WLServerTest 现状比对（2026-12-25）

比对对象：本文 62 个接口 vs 工具源码（`src/WLServerTest/*.cpp|*.h` 与 `policies/*.json`）实际出现的接口路径（含 `src/include/format/commurl.h` 的 URL 常量）。

### 7.1 结论

| 分类 | 数量 | 说明 |
| --- | --- | --- |
| 完全一致 | 19 | 路径同名，工具已在发 |
| 同功能不同路径名 | 6 | 工具沿用旧 IEG 命名，平台是否兼容待确认（风险项） |
| 尚未实现 | 37 | 工具完全不发 |
| 工具多出 | 1 | `/USM/clientHeartbeat.do`（HTTP 心跳）；`/USM/TrustSigner.do` 已于 2026-12-25 注释下线 |

> 注：本文依据的 `ieg-client` 源码（`C:/work/sasoc/code/sasoc-upgrade/tool/ieg-client`）在本机不存在，未能对客户端侧做二次审计；仅完成文档内部一致性（62 行、类别合计 62）与工具侧比对。

### 7.2 一致（19）

`/Userinfo.do`、`/scanExcludeConfig.do`、`/clientFirewallConfig.do`、`/illegalConnectConfig.do`、`/hotplugDev.do`、`/FileProtectException.do`、`/USBKeyConfig.do`、`/AccessControlConfig.do`、`/AccessControlDomainRule.do`、`/AccessControlObjectRule.do`、`/BaseLineConfig.do`、`/ReportWorkSheet.do`、`/ReportWorkSheetResult.do`、`/hotplugUsbDev.do`、`/ieg/WiFiWhiteList.do`、`/resourceMessage.do`、`/threatdetect.do`、`/virusUpgradeConfig.do`、`/clientRefresh.do`（经 `URL_UPDATESTATUS` 常量发送）。

### 7.3 同功能不同路径（6，需确认平台是否兼容别名）

| 工具实际路径 | 本文路径 | 模块 |
| --- | --- | --- |
| `/FileProtectConfig.do` | `/FileProtect.do` | 文件保护 |
| `/ProcessAuditConfig.do` | `/ProcessAudits.do` | 进程审计 |
| `/RegProtectConfig.do` | `/RegProtect.do` | 注册表保护 |
| `/RegProtectException.do` | `/clientSycRegExpRule.do` | 注册表例外 |
| `/TrustPath.do` | `/trushPathCfg.do` | 信任路径 |
| `/TrustProcess.do` | `/trushProcessCfg.do` | 信任进程 |

另：`/TrustSigner.do`（信任签名）属旧 ARS 接口，已于 2026-12-25 从工具注释下线、不再上传；本文 62 无对应项，无需补列。

### 7.4 尚未实现（37，按类别）

- 网络防护（1）：`/clientNetServerConfig.do`
- 病毒勒索防护（7）：`/clientScanConfig.do`、`/virusProtect.do`、`/clientSuspiciousFiles.do`、`/quarantine.do`、`/ieg/ransonwareDetect.do`、`/clientScanStatus.do`、`/presetWhitelist.do`
- 安全检测资产（2）：`/safeReportMessage.do`、`/clientLoginAssets.do`
- 安全基线（2）：`/BaseLineServiceManager.do`、`/BaseLinePortManager.do`
- 审计日志（5）：`/auditClientLogin.do`、`/auditUserOperateLog.do`、`/modifySysUsers.do`、`/clientNetServerLog.do`、`/auditKernelLog.do`
- 系统信息（1）：`/clientSystemInfo.do`
- 远程登录（1）：`/remoteLoginPolicy.do`
- 日志规格（2）：`/clientLogPolicy.do`、`/LogServerConfig.do`
- 通用配置（2）：`/clientCommonConfig.do`、`/ClientIEGUserPasswordExpiration.do`
- 系统加固（1）：`/ieg/systemProtect.do`
- 病毒扫描（3）：`/virusScan.do`、`/syncVirusDetail.do`、`/SyncVirusNum.do`
- 版本升级（1）：`/getUpgradeVersion.do`
- 文件上传（1）：`/upLoadSysLoadFileEX.do`
- 数据保护（3）：`/ieg/dataProtect.do`、`/ieg/dataBackup.do`、`/ieg/dataBackupLog.do`
- 无线网络（1）：`/ieg/WiFiScan.do`
- 远程运维（3）：`/ieg/remoteOM.do`、`/ieg/rpc/remoteConnReq.do`、`/ieg/rpc/remoteShutdown.do`
- 应用商店（1）：`/clientSafetyAppStat.do`

### 7.5 工具多出（2）

- `/USM/clientHeartbeat.do`：工具用于 Linux HTTPS 心跳；本文口径为 TCP 长连接心跳（第四节已注明），HTTP 心跳是否真实存在待与客户端确认。

> `/USM/TrustSigner.do` 已于 2026-12-25 下线（旧 ARS 接口），不再属于工具行为。

### 7.6 建议优先级

1. **先确认 6 个别名路径**（文件保护/进程审计/注册表/信任区）：若平台不认旧名，这 6 个模块的配置上传等于无效，压测数据会缺 6 类策略。
2. 病毒勒索防护 7 项与审计日志 5 项是平台侧最易观测的入库数据，建议次优先补齐。
3. 版本升级/文件上传/远程运维类对压测保真度影响小，可按需补。
