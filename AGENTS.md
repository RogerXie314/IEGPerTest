# AGENTS.md — 接手本仓库必读（万点IEG压测工具 WLServerTest）

任何 AI 或新同学接手，按顺序读：本文件 → `docs/AI_HANDOVER.md` → `待实现清单.md`，动手前先跑 `python tools/check_invariants.py`。
本文件是硬约束清单，违反任一条都视为"改坏"。

## 1. 这是什么

1 主控 + 5 被控共用同一 exe，模拟最多 10000 个 IEG 客户端：
注册（8441 HTTPS）→ TCP 心跳（4575）→ 策略拉取 → 配置/策略上传 → 日志通道 → 台账 stats → report_gen 报告。
工具只造场景，不做通过判定。

## 2. 硬约束（`tools/check_invariants.py` 可查）

1. 客户端只允许两处创建：注册流程、启动按 ini `PreviousRegistrationInfo_*` 恢复。没有记录就不继承，绝不造假；`WLClient_`/`6.6.6.6`/2000 只是界面占位，禁止参与创建；`EnsureClientsFromParams` 永久删除。
2. 心跳端口固定 4575，界面只读；禁止把注册端口 8441 写入心跳端口。
3. 不隐式写 ini（含 `[PlatformSSH]`）：缺段按未启用处理，提示按 `docs/平台日志采集说明.md` 手工配置。
4. 不擅自打包：只有用户明确要求才跑 `python tools/make_dev_build.py`；提交可随时做。
5. 源码 GBK+CRLF；改完必跑 `python tools/check_source_encoding.py`。
6. `TrustSigner.do` 已按用户要求忽略，不得重新启用默认发送。
7. 不编造平台参数/CMDID；不确定的标「待平台确认」，不冒充已验证。
8. `src/include`、`src/common` 是 gitignore 未跟踪目录（.gitignore:18 `src/*`）：不要依赖在那里加常量/成员函数，新增代码放受跟踪的 .cpp/.h（C+ 封装即放 SendInfoToServer.cpp）。

## 3. 构建与校验

```bash
# 构建（必须 0 错误）
MSYS_NO_PATHCONV=1 "C:/Program Files/Microsoft Visual Studio/2022/Professional/MSBuild/Current/Bin/MSBuild.exe" \
  src/WLServerTest/WLServerTest.vcxproj -t:Rebuild -p:Configuration=Release -p:Platform=x64 -m -nologo

python tools/check_source_encoding.py     # 编码守卫
python tools/check_invariants.py          # 不变量（必须全 PASS）
python tools/report_gen.py --stats <merged_stats.csv> --out <dir> --total <N>   # 报告
```

## 4. 变更协议（每批）

读清单 → 选一批 → 改码 → 构建 0 错 → 编码守卫 → 不变量 → 必要冒烟（热路径 1~2 台本机）→ 更新 `docs/验证矩阵.md` + `docs/决策记录.md` → commit（不打包）→ 汇报。
一批只动一条链路，不混无关改动；同一文件多处改动按顺序小批提交。

## 5. 去哪找

- 架构地图/数据流/符号表/决策/坑：`docs/AI_HANDOVER.md`
- 待办：`待实现清单.md`
- 验证状态：`docs/验证矩阵.md`
- 接口口径：`docs/IEG客户端注册上线自动调用接口清单.md` + 同目录《核查意见》
- 平台日志采集：`docs/平台日志采集说明.md`
- 业务统计口径：`docs/业务分类统计口径.md`