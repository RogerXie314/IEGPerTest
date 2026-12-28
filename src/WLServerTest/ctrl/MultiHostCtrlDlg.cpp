// 万点压测控制台：M1 骨架（主机表、按钮条、KPI、事件流）
#include "stdafx.h"
#include <algorithm>
#include "MultiHostCtrlDlg.h"
#include "../WLServerTestDlg.h"
#include "UiTheme.h"
#include <shellapi.h>   // v36: ShellExecute

#define LocalRowData 0x7FFFFFFF   // 本机行标记

// v30: 心跳发送线程计数（定义在 WLServerTestDlg.cpp），用于“已在运行不重复添加”
extern volatile LONG g_nActiveHbThreads;
extern int g_nHeartBeatSending_ClientCount;   // v34: 本机行在线列取本进程心跳客户端数

namespace
{
    // 只保留 4 个主要场景（评审意见：场景过多且难理解）
    const TCHAR* kScenarios[] = {
        _T("S1 万台注册与1小时在线"),
        _T("S2 批量下发与审计"),
        _T("S3 大流量综合")
    };
}

BEGIN_MESSAGE_MAP(CMultiHostCtrlDlg, CDialog)
    ON_BN_CLICKED(IDC_MH_BTN_ADD,      &CMultiHostCtrlDlg::OnAddHost)
    ON_BN_CLICKED(IDC_MH_BTN_DEL,      &CMultiHostCtrlDlg::OnDelHost)
    ON_BN_CLICKED(IDC_MH_BTN_PRECHECK, &CMultiHostCtrlDlg::OnPrecheck)
    ON_BN_CLICKED(IDC_MH_BTN_SETSCN,   &CMultiHostCtrlDlg::OnSetScenario)
    ON_BN_CLICKED(IDC_MH_BTN_STOP,     &CMultiHostCtrlDlg::OnStopAll)
    ON_BN_CLICKED(IDC_MH_BTN_COLLECT,  &CMultiHostCtrlDlg::OnCollect)
    ON_BN_CLICKED(IDC_MH_BTN_EXPORT,   &CMultiHostCtrlDlg::OnExport)
    ON_BN_CLICKED(IDC_MH_BTN_UPLOADCFG, &CMultiHostCtrlDlg::OnUploadCfg)
        ON_BN_CLICKED(IDC_MH_BTN_REG, &CMultiHostCtrlDlg::OnRegisterAll)
    ON_BN_CLICKED(IDC_MH_BTN_HB, &CMultiHostCtrlDlg::OnHeartbeatAll)
    ON_BN_CLICKED(IDC_MH_BTN_PHASE, &CMultiHostCtrlDlg::OnNextPhase)
    ON_BN_CLICKED(IDC_MH_BTN_LOGTASK, &CMultiHostCtrlDlg::OnLogTask)
    ON_NOTIFY(NM_DBLCLK, IDC_MH_LIST_HOSTS, &CMultiHostCtrlDlg::OnHostDblClk)
    ON_WM_TIMER()
    ON_MESSAGE(WM_CTRL_MSG,            &CMultiHostCtrlDlg::OnCtrlMsg)
END_MESSAGE_MAP()

CMultiHostCtrlDlg::CMultiHostCtrlDlg(CWnd* pParent)
    : CDialog(CMultiHostCtrlDlg::IDD, pParent)
{
    m_nMergedRows = 0;
    m_nDebugHosts = 0;
    m_nDebugLines = 0;
    m_nPhase = 0;
    m_nCollectedHosts = 0;
    m_pCfg = NULL;
    m_pAddCfg = NULL;
    m_nLocalPending = 0;
}

BOOL CMultiHostCtrlDlg::OnInitDialog()
{
    CDialog::OnInitDialog();

    CUiTheme::ApplyToChildren(this, 9);

    m_lstHosts.SubclassDlgItem(IDC_MH_LIST_HOSTS, this);
    m_cboScenario.SubclassDlgItem(IDC_MH_COMBO_SCENARIO, this);

    if (CWnd* pUploadBtn = GetDlgItem(IDC_MH_BTN_UPLOADCFG))
        pUploadBtn->ShowWindow(SW_HIDE);   // 双击主机行改配置并保存即下发，上传配置不再需要
    SetupList();
    InsertLocalRow();
    LoadHosts();   // v22: restore last host list
    RefreshLocalRow();
    SetAllChecked();
    FillScenarios();
    SetTimer(302, 2000, NULL);
    ReadPlatCfg();
    SetTimer(303, 60000, NULL);
    SetTimer(304, 60000, NULL);   // TD-006: periodic time sync
    // v24: top address/count inputs removed from console
    SetDlgItemText(IDC_MH_ST_PHASE, _T("步骤 0/4 就绪"));
    // v23: EPS/QPS/并发 inputs removed from console UI
    RefreshSummary();

    CString sTitle;
    sTitle.Format(_T("万点压测控制台 - 主控端  控制端口 %d"), g_nCtrlPort);
    SetWindowText(sTitle);

    AppendEvent(_T("控制台就绪。建议顺序：1 压测配置 → 2 添加主机 → 3 同步建连 → 4 下发场景 → 5 日志任务 → 6 日志汇总 → 7 输出报告。"));
    return TRUE;
}

void CMultiHostCtrlDlg::OnOK()
{
    // 回车不关闭窗口，避免误操作打断压测
}

void CMultiHostCtrlDlg::OnCancel()
{
    SaveHosts();   // v22: keep host list for next open
    for (size_t i = 0; i < m_clients.size(); ++i)
    {
        if (m_clients[i])
        {
            m_clients[i]->Disconnect();
            delete m_clients[i];
        }
    }
    m_clients.clear();
    KillTimer(301);
    KillTimer(302);
    if (m_pCfg) { delete m_pCfg; m_pCfg = NULL; }
    DestroyWindow();
}

static int ParseCntOf(const CString& s) { int p = s.Find(_T('/')); return p >= 0 ? _ttoi(s.Left(p)) : _ttoi(s); }
static int ParseOnlineOf(const CString& s) { int p = s.Find(_T('/')); return p >= 0 ? _ttoi(s.Mid(p + 1)) : 0; }
static ULONGLONG CtrlNowMs()
{
    FILETIME ft; ::GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER li; li.LowPart = ft.dwLowDateTime; li.HighPart = ft.dwHighDateTime;
    return (li.QuadPart - 116444736000000000ULL) / 10000ULL;
}

static CString MakeCntOnline(int nCnt, int nOnline) { CString s; s.Format(_T("%d/%d"), nCnt, nOnline); return s; }

void CMultiHostCtrlDlg::SetupList()
{
    m_lstHosts.SetExtendedStyle(LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_CHECKBOXES);
    // v34: 按用户指定顺序；删除“端口”“ClientId 段”两列
    m_lstHosts.InsertColumn(0,  _T("角色"), LVCFMT_LEFT, 40);
    m_lstHosts.InsertColumn(1,  _T("IP"), LVCFMT_LEFT, 100);
    m_lstHosts.InsertColumn(2,  _T("状态"), LVCFMT_LEFT, 70);
    m_lstHosts.InsertColumn(3,  _T("前缀"), LVCFMT_LEFT, 96);
    m_lstHosts.InsertColumn(4,  _T("起始IP"), LVCFMT_LEFT, 96);
    m_lstHosts.InsertColumn(5,  _T("起始编号"), LVCFMT_RIGHT, 60);
    m_lstHosts.InsertColumn(6,  _T("平台IP"), LVCFMT_LEFT, 110);
    m_lstHosts.InsertColumn(7,  _T("台数/在线"), LVCFMT_RIGHT, 70);
    m_lstHosts.InsertColumn(8,  _T("注册版本"), LVCFMT_LEFT, 100);
    m_lstHosts.InsertColumn(9,  _T("最后活动"), LVCFMT_LEFT, 70);
    m_lstHosts.InsertColumn(10, _T("已注册 本次/累计"), LVCFMT_RIGHT, 108);
    m_lstHosts.InsertColumn(11, _T("任务"), LVCFMT_LEFT, 140);
    m_lstHosts.InsertColumn(12, _T("对时偏差(ms)"), LVCFMT_RIGHT, 90);   // TD-006
    m_lstHosts.InsertColumn(13, _T("RTT(ms)"), LVCFMT_RIGHT, 70);
}

void CMultiHostCtrlDlg::InsertLocalRow()
{
    int nRow = m_lstHosts.InsertItem(0, _T("本机"));
    m_lstHosts.SetItemText(nRow, 1, _T("127.0.0.1"));
    m_lstHosts.SetItemText(nRow, 7, MakeCntOnline(GetLocalCount(), (int)g_nHeartBeatSending_ClientCount));   // v35: 台数/在线合并
    m_lstHosts.SetItemText(nRow, 2, _T("本机就绪"));
    m_lstHosts.SetItemText(nRow, 9, CTime::GetCurrentTime().Format(_T("%H:%M:%S")));
    m_lstHosts.SetItemText(nRow, 8, GetLocalVersion());
    m_lstHosts.SetItemText(nRow, 12, _T("--"));   // TD-006
    m_lstHosts.SetItemText(nRow, 13, _T("--"));
    {
        CfgProfile cur = m_localCfg;
        ReadLocalCfgFromMain(cur);
        m_localCfg = cur;
        CString sPlat = cur.srvIp;   // v35: 本机行平台IP只显示IP
        m_lstHosts.SetItemText(nRow, 6, sPlat);         // v30: 平台IP 真实值
        m_lstHosts.SetItemText(nRow, 11, _T("待命"));    // v35: 任务
    m_lstHosts.SetItemText(nRow, 12, _T("--"));   // TD-006
    m_lstHosts.SetItemText(nRow, 13, _T("--"));
        m_lstHosts.SetItemText(nRow, 3, cur.prefix);
        m_lstHosts.SetItemText(nRow, 4, cur.startIp);
        CString sSn; sSn.Format(_T("%d"), cur.startNo);
        m_lstHosts.SetItemText(nRow, 5, sSn);
    }
    m_lstHosts.SetItemData(nRow, LocalRowData);
    m_lstHosts.SetCheck(nRow, TRUE);
    if (m_clients.empty()) m_clients.push_back(NULL);
}

int CMultiHostCtrlDlg::GetLocalCount()
{
    if (CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent())
        return pMain->GetLocalClientCount();
    return 0;
}

CString CMultiHostCtrlDlg::GetLocalVersion()
{
    if (CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent())
    return pMain->GetSelectedClientVersion();
    return _T("V300R011C01B090");
}

void CMultiHostCtrlDlg::SetLocalRowState(LPCTSTR pszState)
{
    for (int i = 0; i < m_lstHosts.GetItemCount(); ++i)
    {
        if (m_lstHosts.GetItemData(i) == LocalRowData)
        {
            m_lstHosts.SetItemText(i, 2, pszState);
            break;
        }
    }
}

void CMultiHostCtrlDlg::FillScenarios()
{
    for (int i = 0; i < (int)(sizeof(kScenarios) / sizeof(kScenarios[0])); ++i)
        m_cboScenario.AddString(kScenarios[i]);
    m_cboScenario.SetCurSel(0);
    SetDlgItemText(IDC_MH_EDIT_TOTAL, _T("10000"));
}

CString CMultiHostCtrlDlg::RowIp(int nRow)
{
    return m_lstHosts.GetItemText(nRow, 1);
}

void CMultiHostCtrlDlg::AppendEvent(LPCTSTR pszMsg)
{
    CString sLine;
    CTime now = CTime::GetCurrentTime();
    sLine.Format(_T("[%s] %s\r\n"), (LPCTSTR)now.Format(_T("%H:%M:%S")), pszMsg);

    CEdit* pEdit = (CEdit*)GetDlgItem(IDC_MH_EDIT_EVENTS);
    if (pEdit == NULL) return;
    int nLen = pEdit->GetWindowTextLength();
    pEdit->SetSel(nLen, nLen);
    pEdit->ReplaceSel(sLine);
}

void CMultiHostCtrlDlg::RefreshSummary()
{
    // v34: 目标取顶部“目标台数”输入；在线=列表所有被控端（含本机行）在线之和
    CString sTgt; GetDlgItemText(IDC_MH_EDIT_TOTAL, sTgt);
    int nTarget = _ttoi(sTgt);
    int nOnline = 0;
    for (int i = 0; i < m_lstHosts.GetItemCount(); ++i)
        nOnline += ParseOnlineOf(m_lstHosts.GetItemText(i, 7));   // v35

    CString s1, s2;
    s1.Format(_T("在线/目标 %d/%d"), nOnline, nTarget);
    s2.Format(_T("在线率 %.1f%%"), nTarget > 0 ? nOnline * 100.0 / nTarget : 0.0);
    SetDlgItemText(IDC_MH_KPI1, s1);
    SetDlgItemText(IDC_MH_KPI2, s2);
}

void CMultiHostCtrlDlg::RefreshKpi()
{
    // v34: 在线/目标与在线率由 RefreshSummary 统一口径；
    //      心跳应答率、配置就绪度无可靠态势数据源，已去掉；只保留日志/文件累计。
    int nLog = 0, nFile = 0, nPR = (int)g_nPolicyRecv64, nPA = (int)g_nPolicyAckOk64;   // v35
    for (std::map<int, HostStat>::iterator it = m_hostStats.begin(); it != m_hostStats.end(); ++it)
    {
        nLog  += it->second.logSent; nFile += it->second.fileSent;
        nPR   += it->second.policyRecv; nPA += it->second.policyAck;
    }
    CString s;
    s.Format(_T("日志累计 %d"), nLog);  SetDlgItemText(IDC_MH_KPI3, s);
    s.Format(_T("文件累计 %d"), nFile); SetDlgItemText(IDC_MH_KPI4, s);
    s.Format(_T("策略接收 %d/回执 %d"), nPR, nPA); SetDlgItemText(IDC_MH_KPI5, s);   // v35
}

void CMultiHostCtrlDlg::OnAddHost()
{
    // v26: 添加主机与配置合并为一个窗口：被控地址 + 全部压测参数，一步完成
    static CString   sLastAddr;
    static CfgProfile sLastCfg;
    static BOOL      bHasLast = FALSE;

    if (m_pAddCfg == NULL) m_pAddCfg = new CCfgProfileDlg(this);
    m_pAddCfg->m_bAddMode = TRUE;
    CfgProfile seed;
    seed = bHasLast ? sLastCfg : m_defCfg;
    if (!bHasLast)
    {
        CfgProfile fromMain = seed;
        ReadLocalCfgFromMain(fromMain);          // 平台/日志/心跳/版本取主界面（本机已验证能注册）
        fromMain.prefix = seed.prefix;
        fromMain.count = seed.count;
        fromMain.startIp = seed.startIp;
        fromMain.startNo = seed.startNo;
        seed = fromMain;
    }
    m_pAddCfg->LoadFrom(seed);
    m_pAddCfg->m_addr = sLastAddr;
    if (m_pAddCfg->DoModal() != IDOK) return;

    CString sAddr = m_pAddCfg->m_addr;
    sAddr.Trim();
    CfgProfile cfg;
    m_pAddCfg->StoreTo(cfg);
    sLastAddr = sAddr;
    sLastCfg = cfg;
    bHasLast = TRUE;

    CString sIp = sAddr;
    int nPort = 9900;
    int nColon = sAddr.ReverseFind(_T(':'));
    if (nColon > 0)
    {
        sIp = sAddr.Left(nColon);
        int nTmp = _ttoi(sAddr.Mid(nColon + 1));
        if (nTmp > 0 && nTmp < 65536) nPort = nTmp;
    }
    sIp.Trim();
    if (sIp.IsEmpty())
    {
        AppendEvent(_T("被控端地址为空，未添加主机。"));
        return;
    }

    int nTotal = cfg.count;
    if (nTotal <= 0) nTotal = 2000;
    cfg.count = nTotal;

    int nRow = m_lstHosts.GetItemCount();
    int nRemote = nRow - 1;          // 第 0 行为本机行，远程主机从 A 开始
    CString sRole;
    if (nRemote < 26) sRole.Format(_T("%c"), (TCHAR)(_T('A') + nRemote));
    else              sRole.Format(_T("N%02d"), nRemote + 1);

    m_lstHosts.InsertItem(nRow, sRole);
    m_lstHosts.SetItemText(nRow, 1, sIp);
    // v34: 端口不再占列，改存 CfgProfile.ctrlPort
    cfg.ctrlPort = nPort;
    CString sTmp; sTmp.Format(_T("%d"), nTotal);
    m_lstHosts.SetItemText(nRow, 7, MakeCntOnline(_ttoi(sTmp), 0));   // v35
    m_lstHosts.SetItemText(nRow, 2, _T("未连接"));
    m_lstHosts.SetItemText(nRow, 8, cfg.version);
    {
        CString sPlat; sPlat.Format(_T("%s:%d"), (LPCTSTR)cfg.srvIp, cfg.srvPort);
        m_lstHosts.SetItemText(nRow, 6, sPlat);          // v30: 平台IP
    }
    m_lstHosts.SetItemText(nRow, 11, _T("待命"));         // v35: 任务
    m_lstHosts.SetItemText(nRow, 3, cfg.prefix);
    m_lstHosts.SetItemText(nRow, 4, cfg.startIp);
    {
        CString sSn; sSn.Format(_T("%d"), cfg.startNo);
        m_lstHosts.SetItemText(nRow, 5, sSn);
    }
    m_lstHosts.SetItemData(nRow, nRow);
    m_lstHosts.SetCheck(nRow, TRUE);
    RowCfg(nRow) = cfg;

    // 添加即自动连接并下发配置（同步建连口径：连接 + 下发 + 回执核对）
    while ((int)m_clients.size() <= nRow) m_clients.push_back(NULL);
    if (m_clients[nRow]) { m_clients[nRow]->Disconnect(); delete m_clients[nRow]; }
    m_clients[nRow] = new CControlClient();
    BOOL bConn = m_clients[nRow]->Connect(sIp, nPort, this, 1500);
    m_lstHosts.SetItemText(nRow, 2, bConn ? _T("已连接") : _T("连接失败"));
    if (bConn) SendApplyConfig(nRow);

    CString sEvt;
    sEvt.Format(_T("已添加主机 %s：%s:%d，%d 台，前缀 %s，起始IP %s，版本 %s（地址与配置同窗完成）"),
        (LPCTSTR)sRole, (LPCTSTR)sIp, nPort, nTotal,
        (LPCTSTR)cfg.prefix, (LPCTSTR)cfg.startIp, (LPCTSTR)cfg.version);
    AppendEvent(sEvt);
    RefreshSummary();
    SaveHosts();   // v33: 添加即落盘，不依赖关闭窗口
}

void CMultiHostCtrlDlg::OnDelHost()
{
    POSITION pos = m_lstHosts.GetFirstSelectedItemPosition();
    if (pos == NULL) { AppendEvent(_T("请先选中一行再删除。")); return; }

    int nRow = m_lstHosts.GetNextSelectedItem(pos);
    if (m_lstHosts.GetItemData(nRow) == LocalRowData)
    {
        AppendEvent(_T("本机行为固定行，不能删除。"));
        return;
    }
    int nIdx = (int)m_lstHosts.GetItemData(nRow);
    if (nIdx >= 0 && nIdx < (int)m_clients.size() && m_clients[nIdx])
    {
        m_clients[nIdx]->Disconnect();
        delete m_clients[nIdx];
        m_clients[nIdx] = NULL;
    }

    m_lstHosts.DeleteItem(nRow);
    AppendEvent(_T("已删除选中主机。"));
    RefreshSummary();
    SaveHosts();   // v33: 删除即落盘（下次打开不会“复活”）
}

void CMultiHostCtrlDlg::OnPrecheck()
{
    int nCount = m_lstHosts.GetItemCount();
    if (nCount == 0) { AppendEvent(_T("主机表为空，先添加主机。")); return; }
    if (CountChecked() == 0 && !WantLocalRow())
    {
        AppendEvent(_T("没有勾选任何主机：请先勾选需要同步建连的行（本机行勾选后参与本机动作）。"));
        return;
    }

    while ((int)m_clients.size() < nCount) m_clients.push_back(NULL);

    for (int i = 0; i < nCount; ++i)
    {
        if (m_lstHosts.GetItemData(i) == LocalRowData)
        {
            int nLoc = GetLocalCount();
            m_lstHosts.SetItemText(i, 7, MakeCntOnline(nLoc, ParseOnlineOf(m_lstHosts.GetItemText(i, 7))));   // v35
            m_lstHosts.SetItemText(i, 8, GetLocalVersion());
            if (!WantLocalRow()) m_lstHosts.SetItemText(i, 2, _T("未勾选跳过"));
            else m_lstHosts.SetItemText(i, 2, nLoc > 0 ? _T("本机就绪") : _T("本机无台数"));
            continue;
        }
        if (!WantRow(i)) { m_lstHosts.SetItemText(i, 2, _T("未勾选跳过")); continue; }
        m_lstHosts.SetItemData(i, i);
        if (m_clients[i] == NULL) m_clients[i] = new CControlClient();

        CString sIp = RowIp(i);
        int nPort = RowCfg(i).ctrlPort;

        if (!m_clients[i]->IsConnected())
        {
            BOOL bOk = m_clients[i]->Connect(sIp, nPort, this, 1500);
            m_lstHosts.SetItemText(i, 2, bOk ? _T("已连接") : _T("连接失败"));
            CString sEvt;
            sEvt.Format(_T("主机 %s:%d 连接%s"), (LPCTSTR)sIp, nPort, bOk ? _T("成功") : _T("失败"));
            AppendEvent(sEvt);
            if (!bOk) continue;
        }
        SendApplyConfig(i);
    }
    AppendEvent(_T("同步建连：仅对勾选主机执行（连接 + 配置下发 + 回执核对）。"));
    int nConn = 0, nFail = 0, nSkip = 0;
    for (int i = 0; i < nCount; ++i)
    {
        if (m_lstHosts.GetItemData(i) == LocalRowData) continue;
        if (!WantRow(i)) { ++nSkip; continue; }
        if (i < (int)m_clients.size() && m_clients[i] && m_clients[i]->IsConnected()) ++nConn;
        else ++nFail;
    }
    int nLocCnt = GetLocalCount();
    CString sSum;
    if (WantLocalRow() && nLocCnt > 0)
        sSum.Format(_T("同步建连完成：%d 台远程已连接并下发配置，%d 台未连接，%d 台未勾选；本机 %d 台（进程内）。"), nConn, nFail, nSkip, nLocCnt);
    else
        sSum.Format(_T("同步建连完成：%d 台远程已连接并下发配置，%d 台未连接，%d 台未勾选；本机未勾选。"), nConn, nFail, nSkip);
    AppendEvent(sSum);
    RefreshLocalRow();
    RefreshSummary();
}

void CMultiHostCtrlDlg::OnSetScenario()
{
    int nSel = m_cboScenario.GetCurSel();
    if (nSel == CB_ERR) { AppendEvent(_T("请先选择场景。")); return; }

    int nRowCount = m_lstHosts.GetItemCount();
    if (nRowCount == 0) { AppendEvent(_T("主机表为空，先添加主机。")); return; }
    if ((int)m_clients.size() < nRowCount)
    {
        AppendEvent(_T("请先执行「同步建连」，建立连接后再下发场景。"));
        return;
    }

    CString sScn;
    m_cboScenario.GetLBText(nSel, sScn);

    int nTarget = GetDlgItemInt(IDC_MH_EDIT_TOTAL, NULL, FALSE);
    int nLogEps = 100;    // v23: EPS/QPS/并发 inputs removed from console UI
    int nCfgQps = 10;
    int nFileConc = 4;
    int nSum = 0, nSent = 0;
    for (int i = 0; i < nRowCount; ++i)
    {
        if (m_lstHosts.GetItemData(i) == LocalRowData) continue;
        int nHost = _ttoi(m_lstHosts.GetItemText(i, 7));
        if (nHost <= 0) nHost = 2000;
        nSum += nHost;

        CCtrlMsg msg;
        msg.m_type = _T("set_scenario");
        msg.Set(_T("name"), sScn);
        msg.SetInt(_T("total_clients"), nHost);   // 本机台数，不是总目标
        msg.SetInt(_T("host_index"), i + 1);
        msg.SetInt(_T("total_all"), nTarget);
        msg.SetInt(_T("log_eps"), nLogEps);
        msg.SetInt(_T("cfg_qps"), nCfgQps);
        msg.SetInt(_T("file_conc"), nFileConc);
        msg.Set(_T("client_ver"), m_lstHosts.GetItemText(i, 9));
        if (i < (int)m_clients.size() && m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg))
            ++nSent;
    }

    CString sEvt;
    sEvt.Format(_T("已下发场景「%s」到 %d 台主机，各机台数合计 %d（目标 %d）%s"),
        (LPCTSTR)sScn, nSent, nSum, nTarget,
        (nTarget > 0 && nSum != nTarget) ? _T("，与目标不一致，请核对") : _T(""));
    AppendEvent(sEvt);
}

void CMultiHostCtrlDlg::MergeLocalStats()
{
    // 与 RunLocalScene 写入一致：<exe>\logs\<机器名>_local\stats.csv
    TCHAR szPath[MAX_PATH] = { 0 };
    ::GetModuleFileName(NULL, szPath, MAX_PATH);
    CString sExe = szPath;
    CString sBase = sExe.Left(sExe.ReverseFind(_T('\\')) + 1);
    TCHAR szLocalHost[64] = { 0 };
    DWORD dwLocalLen = sizeof(szLocalHost) / sizeof(szLocalHost[0]);
    ::GetComputerName(szLocalHost, &dwLocalLen);
    CString sLocal = sBase + _T("logs\\") + szLocalHost + _T("_local\\stats.csv");
    CString sOutDir = sBase + _T("stats");
    ::CreateDirectory(sOutDir, NULL);
    CString sOut = sOutDir + _T("\\merged_stats.csv");
    FILE* fIn = NULL;
    if (_tfopen_s(&fIn, sLocal, _T("rt")) != 0 || fIn == NULL)
    {
        // 文件缺失（如起压未采样/被清理）：直接写一行本机状态快照，保证本机台账并入
        int nLoc = GetLocalCount();
        if (nLoc <= 0) return;
        FILE* fOutS = NULL;
        if (_tfopen_s(&fOutS, sOut, _T("a")) == 0 && fOutS != NULL)
        {
            fseek(fOutS, 0, SEEK_END);
            if (ftell(fOutS) == 0)
                _fputts(_T("ts,host,scenario,online,reg_ok,reg_fail,hb_sent,hb_ack,hb_fail,cfg_sent,cfg_ok,cfg_partial,cfg_retry,cfg_fail,log_sent,file_sent,threads,handles,cpu,mem_mb\r\n"), fOutS);
            CString sTs = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
            CString sSnapshot;
            sSnapshot.Format(_T("%s,%s,local,%d,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0\r\n"),
                (LPCTSTR)sTs, szLocalHost, nLoc);
            _fputts(sSnapshot, fOutS);
            fclose(fOutS);
            m_nMergedRows += 1;
            m_mapHostRows[_T("本机")] += 1;
            ++m_nCollectedHosts;
            CString sEvtS;
            sEvtS.Format(_T("收到台账：本机 1 行（当前状态快照：%d 台）已并入 merged_stats.csv，累计 %d 行 / %d 台已收"),
                nLoc, m_nMergedRows, m_nCollectedHosts);
            AppendEvent(sEvtS);
        }
        return;
    }
    int nRows = 0;
    FILE* fOut = NULL;
    if (_tfopen_s(&fOut, sOut, _T("a")) == 0 && fOut != NULL)
    {
        fseek(fOut, 0, SEEK_END);
        if (ftell(fOut) == 0)
            _fputts(_T("ts,host,scenario,online,reg_ok,reg_fail,hb_sent,hb_ack,hb_fail,cfg_sent,cfg_ok,cfg_partial,cfg_retry,cfg_fail,log_sent,file_sent,threads,handles,cpu,mem_mb\r\n"), fOut);
        TCHAR line[4096];
        bool bFirst = true;
        while (_fgetts(line, 4096, fIn) != NULL)
        {
            if (bFirst && _tcsncmp(line, _T("ts,"), 3) == 0) { bFirst = false; continue; }
            bFirst = false;
            if (line[0] == 0 || line[0] == 0x0A || line[0] == 0x0D) continue;
            _fputts(line, fOut);
            ++nRows;
        }
        fclose(fOut);
    }
    fclose(fIn);
    if (nRows > 0)
    {
        m_nMergedRows += nRows;
        m_mapHostRows[_T("本机")] += nRows;
        ++m_nCollectedHosts;
        CString sEvt;
        sEvt.Format(_T("收到台账：本机 %d 行（已并入 merged_stats.csv，累计 %d 行 / %d 台已收）"),
            nRows, m_nMergedRows, m_nCollectedHosts);
        AppendEvent(sEvt);
    }
}


void CMultiHostCtrlDlg::OnStopAll()
{
    CCtrlMsg msg;
    msg.m_type = _T("stop");
    msg.Set(_T("reason"), _T("operator"));

    int nSent = 0;
    for (size_t i = 0; i < m_clients.size(); ++i)
    {
        if (!WantRow((int)i)) continue;
        if (m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg)) ++nSent;
    }

    CString sEvt;
    sEvt.Format(_T("已发出停止指令，%d 台主机受理"), nSent);
    AppendEvent(sEvt);

    if (CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent())
    {
        pMain->StopLocalScene();
        for (int i = 0; i < m_lstHosts.GetItemCount(); ++i)
            if (m_lstHosts.GetItemData(i) == LocalRowData)
                m_lstHosts.SetItemText(i, 2, _T("本机已停止"));
    }
}

void CMultiHostCtrlDlg::OnCollect()
{
    m_nDebugHosts = 0;
    m_nDebugLines = 0;
    CCtrlMsg msg;
    msg.m_type = _T("collect");
    msg.SetInt(_T("from_seq"), 0);

    int nSent = 0;
    for (size_t i = 0; i < m_clients.size(); ++i)
    {
        if (!WantRow((int)i)) continue;
        if (m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg)) ++nSent;
    }

    CString sEvt;
    sEvt.Format(_T("已请求收数，%d 台主机受理"), nSent);
    AppendEvent(sEvt);
    MergeLocalStats();

    // v22: merge local debug log so failures can be located from the report folder
    {
        TCHAR szHost[64] = { 0 }; DWORD dwHost = 64;
        ::GetComputerName(szHost, &dwHost);
        CString sSrc = ExeDir() + _T("\\logs\\") + szHost + _T("\\debug.log");
        CString sStats = ExeDir() + _T("\\stats");
        ::CreateDirectory(sStats, NULL);
        if (PathFileExists(sSrc))
        {
            CStdioFile fIn;
            if (fIn.Open(sSrc, CFile::modeRead | CFile::typeText))
            {
                FILE* fd = NULL;
                if (_tfopen_s(&fd, sStats + _T("\\merged_debug.log"), _T("a")) == 0 && fd != NULL)
                {
                    _ftprintf(fd, _T("\r\n===== local %s =====\r\n"),
                        (LPCTSTR)CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S")));
                    CString sLine; int nLoc = 0;
                    while (fIn.ReadString(sLine) && nLoc < 300)
                    { _ftprintf(fd, _T("%s\r\n"), (LPCTSTR)sLine); ++nLoc; }
                    fclose(fd);
                    m_nDebugLines += nLoc;
                    ++m_nDebugHosts;
                }
                fIn.Close();
            }

            AppendEvent(_T("本机 debug 日志已追加到 stats\\merged_debug.log（被控端勾选 Debug 日志后，随「日志汇总」一并收集）"));
        }
    }
}

static bool sFileExists(const CString& sPath)
{
    DWORD a = ::GetFileAttributes(sPath);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// 在 PATH 与常见安装目录中查找 Python（python.exe 优先，其次 py.exe -3）
extern volatile LONG g_nActiveHbThreads;

static bool FindPythonExe(CString& sExe, CString& sPreArgs)
{
    TCHAR buf[MAX_PATH] = { 0 };
    if (::SearchPath(NULL, _T("python.exe"), NULL, MAX_PATH, buf, NULL) && sFileExists(buf))
    { sExe = buf; sPreArgs = _T(""); return true; }
    if (::SearchPath(NULL, _T("py.exe"), NULL, MAX_PATH, buf, NULL) && sFileExists(buf))
    { sExe = buf; sPreArgs = _T("-3"); return true; }

    CString sRoots[] = {
        _T("%LOCALAPPDATA%\\Programs\\Python\\Python*"),
        _T("C:\\Python*"),
        _T("%ProgramFiles%\\Python*")
    };
    for (int i = 0; i < 3; ++i)
    {
        TCHAR szExp[MAX_PATH * 2] = { 0 };
        if (!::ExpandEnvironmentStrings(sRoots[i], szExp, MAX_PATH * 2)) continue;
        CString sBase = szExp;
        int p = sBase.ReverseFind(_T('\\'));
        if (p < 0) continue;
        sBase = sBase.Left(p + 1);
        WIN32_FIND_DATA fd = { 0 };
        HANDLE h = ::FindFirstFile(szExp, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        CString sBest; int nBest = -1;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            CString sName = fd.cFileName;
            CString sDigits;
            for (int k = 0; k < sName.GetLength(); ++k)
                if (_istdigit(sName[k])) sDigits += sName[k];
            CString sFull = sBase + sName + _T("\\python.exe");
            if (sFileExists(sFull) && _ttoi(sDigits) > nBest) { nBest = _ttoi(sDigits); sBest = sFull; }
        } while (::FindNextFile(h, &fd));
        ::FindClose(h);
        if (!sBest.IsEmpty()) { sExe = sBest; sPreArgs = _T(""); return true; }
    }
    return false;
}

// 读文件末尾（把脚本 stderr 显示到事件流）
static void ReadFileTail(const CString& sPath, CString& sTail, int nMax)
{
    sTail.Empty();
    CFile f; CFileException e;
    if (!f.Open(sPath, CFile::modeRead | CFile::shareDenyNone, &e)) return;
    ULONGLONG nLen = f.GetLength();
    ULONGLONG nRead = nLen > (ULONGLONG)nMax ? (ULONGLONG)nMax : nLen;
    f.Seek(nLen - nRead, CFile::begin);
    std::vector<char> buf((size_t)nRead + 1, 0);
    UINT n = f.Read(&buf[0], (UINT)nRead);
    f.Close();
    CStringA sA(&buf[0], n);
    sTail = CString(sA);
    sTail.Replace(_T("\r"), _T(" "));
    sTail.Replace(_T("\n"), _T(" "));
    sTail.Trim();
}

void CMultiHostCtrlDlg::OnExport()
{
    if (m_nMergedRows <= 0) { AppendEvent(_T("尚无可导出台账，请先点「日志汇总」。")); return; }

    CString sDir = ExeDir() + _T("\\stats");
    ::CreateDirectory(sDir, NULL);
    CString sSum = sDir + _T("\\summary.txt");
    FILE* fp = NULL;
    if (_tfopen_s(&fp, sSum, _T("w")) == 0 && fp != NULL)
    {
        CTime now = CTime::GetCurrentTime();
        _ftprintf(fp, _T("万点IEG 压测台账汇总 %s\r\n"), (LPCTSTR)now.Format(_T("%Y-%m-%d %H:%M:%S")));
        _ftprintf(fp, _T("合并行数: %d\r\n"), m_nMergedRows);
        _ftprintf(fp, _T("已收主机: %d\r\n"), m_nCollectedHosts);
        for (std::map<CString, int, CStringLess>::iterator it = m_mapHostRows.begin(); it != m_mapHostRows.end(); ++it)
            _ftprintf(fp, _T("  %s: %d 行\r\n"), (LPCTSTR)it->first, it->second);
        fclose(fp);
    }

    // TD-001: 导出报告前先做一次平台日志补差（配置启用时等待采集完成，最多 300 秒）
    if (m_bPlatEnabled)
    {
        if (RunPlatformCollect(FALSE))
        {
            AppendEvent(_T("平台日志采集中，报告等待采集完成（最多 300 秒）…"));
            WaitPlatformCollect(300000);
        }
    }


    // v39: 导出后直接调用本机 Python 生成报告（修正路径转义；不再只提示手工执行）
    CString sPy = ExeDir() + _T("\\tools\\report_gen.py");
    if (::GetFileAttributes(sPy) == INVALID_FILE_ATTRIBUTES) sPy = ExeDir() + _T("\\report_gen.py");
    if (::GetFileAttributes(sPy) == INVALID_FILE_ATTRIBUTES)
    {
        CString sEvt;
        sEvt.Format(_T("未找到 report_gen.py：已检查 %s\\tools\\report_gen.py 与 %s\\report_gen.py；csv/summary 已导出到 %s。"),
            (LPCTSTR)ExeDir(), (LPCTSTR)ExeDir(), (LPCTSTR)sDir);
        AppendEvent(sEvt);
        return;
    }
    CString sTgt; GetDlgItemText(IDC_MH_EDIT_TOTAL, sTgt);
    CString sStats = sDir + _T("\\merged_stats.csv");
    CString sScn   = sDir + _T("\\scenario.json");
    CString sArgs;
    sArgs.Format(_T("--stats \"%s\" --out \"%s\" --total %d"), (LPCTSTR)sStats, (LPCTSTR)sDir, _ttoi(sTgt));
    if (::GetFileAttributes(sScn) != INVALID_FILE_ATTRIBUTES)
        sArgs += CString(_T(" --scenario \"")) + sScn + _T("\"");

    CString sPyExe, sPyPre;
    if (!FindPythonExe(sPyExe, sPyPre))
    {
        AppendEvent(_T("报告未生成：PATH 与常见安装目录均未找到 python.exe / py.exe；csv/summary 已导出到 stats 目录。"));
        return;
    }

    CString sOutLog = sDir + _T("\\report_stdout.txt");
    CString sErrLog = sDir + _T("\\report_stderr.txt");
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFO si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    HANDLE hOut = ::CreateFile(sOutLog, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE hErr = ::CreateFile(sErrLog, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    si.hStdOutput = hOut; si.hStdError = hErr; si.hStdInput = NULL;

    CString sCmd;
    sCmd.Format(_T("\"%s\" %s \"%s\" %s"), (LPCTSTR)sPyExe, (LPCTSTR)sPyPre, (LPCTSTR)sPy, (LPCTSTR)sArgs);
    std::vector<TCHAR> cmd(sCmd.GetLength() + 1, 0);
    _tcscpy_s(&cmd[0], cmd.size(), (LPCTSTR)sCmd);

    PROCESS_INFORMATION pi = { 0 };
    BOOL bRun = ::CreateProcess(NULL, &cmd[0], NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    DWORD dwSpawnErr = ::GetLastError();
    if (hOut != INVALID_HANDLE_VALUE) ::CloseHandle(hOut);
    if (hErr != INVALID_HANDLE_VALUE) ::CloseHandle(hErr);
    if (!bRun)
    {
        CString sF;
        sF.Format(_T("报告生成失败：无法启动 Python（%s，GetLastError=%lu）；csv/summary 已导出。"), (LPCTSTR)sPyExe, dwSpawnErr);
        AppendEvent(sF);
        return;
    }
    DWORD dwWait = ::WaitForSingleObject(pi.hProcess, 180000);
    DWORD dwCode = (DWORD)-1;
    ::GetExitCodeProcess(pi.hProcess, &dwCode);
    ::CloseHandle(pi.hThread); ::CloseHandle(pi.hProcess);

    CString sHtml = sDir + _T("\\report.html");
    if (dwWait == WAIT_TIMEOUT)
    {
        AppendEvent(_T("报告生成超时（>180 秒）：脚本可能仍在运行，稍后打开 stats\\report.html 查看。"));
        return;
    }
    if (dwCode == 0 && ::GetFileAttributes(sHtml) != INVALID_FILE_ATTRIBUTES)
    {
        CString sEvt;
        sEvt.Format(_T("报告已生成：%s\\report.html 与 性能测试报告_*.xlsx（%s 退出码 %lu），正在打开。"), (LPCTSTR)sDir, (LPCTSTR)sPyExe, dwCode);
        AppendEvent(sEvt);
        ::ShellExecute(NULL, _T("open"), sHtml, NULL, NULL, SW_SHOWNORMAL);
    }
    else
    {
        CString sTail; ReadFileTail(sErrLog, sTail, 1200);
        CString sEvt;
        sEvt.Format(_T("报告生成失败（退出码 %lu，Python=%s）。stderr：%s"), dwCode, (LPCTSTR)sPyExe, sTail.IsEmpty() ? _T("(空)") : (LPCTSTR)sTail);
        AppendEvent(sEvt);
    }
}


CString CMultiHostCtrlDlg::ExeDir()
{
    TCHAR szPath[MAX_PATH] = { 0 };
    ::GetModuleFileName(NULL, szPath, MAX_PATH);
    CString sExe = szPath;
    int nPos = sExe.ReverseFind(_T('\\'));
    return nPos > 0 ? sExe.Left(nPos) : sExe;
}

LRESULT CMultiHostCtrlDlg::OnCtrlMsg(WPARAM wParam, LPARAM lParam)
{
    CCtrlMsg* pMsg = (CCtrlMsg*)lParam;
    if (pMsg == NULL) return 0;

    if (pMsg->m_type == _T("hello_ack"))
    {
        // v41: 连接成功即向被控端拉取已有注册配置（有则填充本行，无则置空待填）
        CControlClient* pCli = (CControlClient*)wParam;
        int nRow = -1;
        for (size_t i = 0; i < m_clients.size(); ++i)
            if (m_clients[i] == pCli) { nRow = (int)i; break; }
        if (nRow >= 0)
        {
            m_lstHosts.SetItemText(nRow, 2, _T("已连接"));
            CCtrlMsg q; q.m_type = _T("get_cfg");
            pCli->Send(q);
            AppendEvent(_T("已连接：正在从被控端拉取已有注册配置…"));
        }
        delete pMsg;
        return 0;
    }
    else if (pMsg->m_type == _T("sync_ack"))
    {
        CControlClient* pCli = (CControlClient*)wParam;
        int nRow = -1;
        for (size_t i = 0; i < m_clients.size(); ++i)
            if (m_clients[i] == pCli) { nRow = (int)i; break; }
        if (nRow >= 0)
        {
            __int64 t0 = m_mapSyncT0[nRow];
            __int64 t1 = pMsg->GetInt64(_T("t1"), 0);
            __int64 t2 = pMsg->GetInt64(_T("t2"), 0);
            __int64 t3 = (__int64)CtrlNowMs();
            if (t0 > 0 && t1 > 0 && t2 > 0 && t3 >= t0)
            {
                int off = (int)(((t1 - t0) + (t2 - t3)) / 2);
                int rtt = (int)((t3 - t0) - (t2 - t1));
                if (rtt < 0) rtt = 0;
                m_mapSyncSamples[nRow].push_back(std::make_pair(off, rtt));
                if ((int)m_mapSyncSamples[nRow].size() < 5)
                {
                    SendSyncReq(nRow);
                }
                else
                {
                    std::vector<std::pair<int,int> > v = m_mapSyncSamples[nRow];
                    std::sort(v.begin(), v.end());
                    int mOff = v[v.size()/2].first, mRtt = v[v.size()/2].second;
                    m_hostStats[nRow].syncOffset = mOff;
                    m_hostStats[nRow].syncRtt = mRtt;
                    CString s1, s2; s1.Format(_T("%d"), mOff); s2.Format(_T("%d"), mRtt);
                    m_lstHosts.SetItemText(nRow, 12, s1);
                    m_lstHosts.SetItemText(nRow, 13, s2);
                    CCtrlMsg r; r.m_type = _T("sync_result");
                    r.SetInt(_T("offset"), mOff); r.SetInt(_T("rtt"), mRtt);
                    if (m_clients[nRow]) m_clients[nRow]->Send(r);
                    CString e; e.Format(_T("对时完成：%s 偏差 %d ms，RTT %d ms（5 次取中位）。"),
                        (LPCTSTR)m_lstHosts.GetItemText(nRow, 1), mOff, mRtt);
                    AppendEvent(e);
                    m_mapSyncSamples[nRow].clear();
                }
            }
        }
        delete pMsg;
        return 0;
    }
    else if (pMsg->m_type == _T("status"))
    if (pMsg->m_type == _T("status"))
    {
        CControlClient* pCli = (CControlClient*)wParam;
        int nRow = -1;
        for (size_t i = 0; i < m_clients.size(); ++i)
            if (m_clients[i] == pCli) { nRow = (int)i; break; }

        HostStat st;
        st.online   = pMsg->GetInt(_T("online"));
        st.hbSent   = pMsg->GetInt(_T("hb_sent"));
        st.hbAck    = pMsg->GetInt(_T("hb_ack"));
        st.cfgSent  = pMsg->GetInt(_T("cfg_sent"));
        st.cfgOk    = pMsg->GetInt(_T("cfg_ok"));
        st.cfgPartial = pMsg->GetInt(_T("cfg_partial"));
        st.cfgFail    = pMsg->GetInt(_T("cfg_fail"));
        st.logSent  = pMsg->GetInt(_T("log_sent"));
        st.fileSent = pMsg->GetInt(_T("file_sent"));
        st.policyRecv = (int)pMsg->GetInt64(_T("policy_recv"), 0);   // v35
        st.policyAck  = (int)pMsg->GetInt64(_T("policy_ack"), 0);        if (nRow >= 0)
        {
            st.target = _ttoi(m_lstHosts.GetItemText(nRow, 7));
            if (st.target == 0)
            {
                int nRegOk = pMsg->GetInt(_T("reg_ok"), 0);
                if (nRegOk > 0) st.target = nRegOk;
            }
            bool bFirst = (m_hostStats.find(nRow) == m_hostStats.end());
            m_hostStats[nRow] = st;
            if (bFirst)
            {
                CString sEvt;
                CString sPlatPort; sPlatPort.Format(_T("%d"), RowCfg(nRow).ctrlPort);
                sEvt.Format(_T("主机状态已上报：%s:%s 在线 %d / 台数 %d / 已注册 %d / 平台 %s / 任务 %s"),
                    (LPCTSTR)m_lstHosts.GetItemText(nRow, 1),
                    (LPCTSTR)sPlatPort,
                    st.online, st.target, st.regThis,
                    (LPCTSTR)pMsg->Get(_T("plat"), _T("-")),
                    (LPCTSTR)pMsg->Get(_T("task"), _T("-")));
                AppendEvent(sEvt);
            }
            m_lstHosts.SetItemText(nRow, 7, MakeCntOnline(st.target, st.online));   // v35: 台数/在线
            CString sPrev = m_lstHosts.GetItemText(nRow, 2);
            CString sState = _T("已连接");
            if (st.cfgFail > 0) sState = (st.cfgOk > 0) ? _T("部分成功") : _T("上传失败");
            else if (sPrev == _T("配置就绪") || sPrev == _T("配置不一致") || sPrev == _T("配置下发中")) sState = sPrev;
            m_lstHosts.SetItemText(nRow, 2, sState);
            m_lstHosts.SetItemText(nRow, 9, CTime::GetCurrentTime().Format(_T("%H:%M:%S")));
            CString sRegCol; sRegCol.Format(_T("%d/%d"), pMsg->GetInt(_T("reg_this")), pMsg->GetInt(_T("reg_ok")));
            m_lstHosts.SetItemText(nRow, 10, sRegCol);
            m_lstHosts.SetItemText(nRow, 6, pMsg->Get(_T("plat")));
            m_lstHosts.SetItemText(nRow, 11, pMsg->Get(_T("task")));
        }
        RefreshKpi();
        delete pMsg;
        return 0;
    }
    else if (pMsg->m_type == _T("stats_chunk"))
    {
        CString sHost = pMsg->Get(_T("host"), _T("unknown"));
        int nRows = pMsg->GetInt(_T("rows"));
        CString sDir = ExeDir() + _T("\\stats");
        ::CreateDirectory(sDir, NULL);
        CString sPath = sDir + _T("\\merged_stats.csv");
        FILE* fp = NULL;
        if (_tfopen_s(&fp, sPath, _T("a")) == 0 && fp != NULL)
        {
            fseek(fp, 0, SEEK_END);
            if (ftell(fp) == 0)
                fputs("ts,host,scenario,online,reg_ok,reg_fail,hb_sent,hb_ack,hb_fail,"
                      "cfg_sent,cfg_ok,cfg_partial,cfg_retry,cfg_fail,log_sent,file_sent,"
                      "threads,handles,cpu,mem_mb\r\n", fp);
            for (int i = 0; i < nRows; ++i)
            {
                CString k; k.Format(_T("r%d"), i);
                CString sLine = pMsg->Get(k);
                if (sLine.IsEmpty()) continue;
                _ftprintf(fp, _T("%s\r\n"), (LPCTSTR)sLine);
            }
            fclose(fp);
        }
        int nDbgOn = pMsg->GetInt(_T("dbg_on"), 0);
        int nDbg = pMsg->GetInt(_T("dbg_rows"), 0);
        if (nDbgOn && nDbg > 0)
        {
            CString sDst = sDir + _T("\\merged_debug.log");
            FILE* fd = NULL;
            if (_tfopen_s(&fd, sDst, _T("a")) == 0 && fd != NULL)
            {
                _ftprintf(fd, _T("\r\n===== agent %s (%s) %s =====\r\n"), (LPCTSTR)sHost,
                    (LPCTSTR)pMsg->Get(_T("scenario"), _T("-")),
                    (LPCTSTR)CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S")));
                for (int i = 0; i < nDbg; ++i)
                {
                    CString k; k.Format(_T("d%d"), i);
                    _ftprintf(fd, _T("%s\r\n"), (LPCTSTR)pMsg->Get(k));
                }
                fclose(fd);
            }
            m_nDebugLines += nDbg;
            ++m_nDebugHosts;
            CString sDbgEvt;
            sDbgEvt.Format(_T("已合并被控端 debug：%s %d 行（累计 %d 行 / %d 台）→ stats\\merged_debug.log"),
                (LPCTSTR)sHost, nDbg, m_nDebugLines, m_nDebugHosts);
            AppendEvent(sDbgEvt);
        }
        else if (nDbgOn == 0)
        {
            AppendEvent(_T("该主机未开启 Debug 日志：被控端勾选「Debug日志」后，日志汇总会一并收集。"));
        }
        else if (nDbgOn == 1 && nDbg == 0)
        {
            AppendEvent(_T("该主机已开启 Debug，但 debug.log 暂无调试行（可先跑一次注册/上传再汇总）。"));
        }
        m_nMergedRows += nRows;
        m_mapHostRows[sHost] += nRows;
        if (pMsg->GetInt(_T("eof")) == 1) ++m_nCollectedHosts;
        CString sEvt;
        sEvt.Format(_T("收到台账：%s %d 行（累计 %d 行 / %d 台已收）"),
            (LPCTSTR)sHost, nRows, m_nMergedRows, m_nCollectedHosts);
        AppendEvent(sEvt);
    }
    else if (pMsg->m_type == _T("__disconnected"))
    {
        for (size_t i = 0; i < m_clients.size(); ++i)
        {
            if (m_clients[i] && !m_clients[i]->IsConnected())
                m_lstHosts.SetItemText((int)i, 2, _T("断线"));
        }
        AppendEvent(_T("有主机连接断开，5 秒后自动重连。"));
        SetTimer(300, 5000, NULL);
    }
    else if (pMsg->m_type == _T("ack"))
    {
        CString sStage = pMsg->Get(_T("stage"));
        if (sStage == _T("cfg"))
        {
            CControlClient* pCli = (CControlClient*)wParam;
            int nRow = -1;
            for (size_t i = 0; i < m_clients.size(); ++i)
                if (m_clients[i] == pCli) { nRow = (int)i; break; }
            if (nRow >= 0)
            {
                int nHas = pMsg->GetInt(_T("has_cfg"), 0);
                if (nHas)
                {
                    CString sPf = pMsg->Get(_T("prefix"));
                    CString sIp = pMsg->Get(_T("start_ip"));
                    int nNo = pMsg->GetInt(_T("start_no"), 0);
                    int nCnt = pMsg->GetInt(_T("count"), 0);
                    int nOnline = pMsg->GetInt(_T("online"), 0);
                    m_lstHosts.SetItemText(nRow, 3, sPf);
                    m_lstHosts.SetItemText(nRow, 4, sIp);
                    CString sNo; sNo.Format(_T("%d"), nNo);
                    m_lstHosts.SetItemText(nRow, 5, sNo);
                    m_lstHosts.SetItemText(nRow, 7, MakeCntOnline(nCnt, nOnline));
                    m_lstHosts.SetItemText(nRow, 2, _T("配置已拉取"));
                    CString s;
                    s.Format(_T("已从被控端拉取配置：前缀 %s，起始IP %s，起始编号 %d，%d 台（在线 %d）。"),
                        (LPCTSTR)sPf, (LPCTSTR)sIp, nNo, nCnt, nOnline);
                    AppendEvent(s);
                }
                else
                {
                    m_lstHosts.SetItemText(nRow, 3, _T(""));
                    m_lstHosts.SetItemText(nRow, 4, _T(""));
                    m_lstHosts.SetItemText(nRow, 5, _T(""));
                    m_lstHosts.SetItemText(nRow, 2, _T("无配置，请填写"));
                    AppendEvent(_T("被控端无历史注册配置：请在本行填写前缀/起始IP/起始编号/台数后再开始。"));
                }
                RefreshSummary();
            }
        }
        else if (sStage == _T("apply_config"))
        if (sStage == _T("apply_config"))
        {
            CControlClient* pCli = (CControlClient*)wParam;
            int nRow = -1;
            for (size_t i = 0; i < m_clients.size(); ++i)
                if (m_clients[i] == pCli) { nRow = (int)i; break; }
            if (nRow >= 0)
            {
                int nCount = pMsg->GetInt(_T("count"));
                CString sVer = pMsg->Get(_T("version"));
                int nHb = pMsg->GetInt(_T("hb_ms"));
                int nExpect = ParseCntOf(m_lstHosts.GetItemText(nRow, 7));   // v36: 列7 为 台数/在线
                CString sExpectVer = m_lstHosts.GetItemText(nRow, 8);   // v36: 列8 为 注册版本（V6.10.7 起）
                int nApplied = pMsg->GetInt(_T("applied"), 0);
					CString sDiff;
					if (nApplied != 1) sDiff += _T("被控端未应用配置；");
					if (nCount != nExpect)
					{
						CString t; t.Format(_T("台数 期望%d/实际%d；"), nExpect, nCount);
						sDiff += t;
					}
					if (sVer != sExpectVer)
					{
						CString t; t.Format(_T("版本 期望%s/实际%s；"),
							sExpectVer.IsEmpty() ? _T("(空)") : (LPCTSTR)sExpectVer,
							sVer.IsEmpty() ? _T("(空)") : (LPCTSTR)sVer);
						sDiff += t;
					}
					sDiff.TrimRight(_T("；"));
					BOOL bMatch = sDiff.IsEmpty();
					CString sMatchText = bMatch ? CString(_T("一致")) : (CString(_T("不一致：")) + sDiff);
                CString sCfg; sCfg.Format(_T("%d台/%s/%dms"), nCount, (LPCTSTR)sVer, nHb);
                m_lstHosts.SetItemText(nRow, 2, bMatch ? _T("配置就绪") : _T("配置不一致"));
                CString sEvt;
                sEvt.Format(_T("主机 %s 配置回执：%s（%s）"),
                    (LPCTSTR)m_lstHosts.GetItemText(nRow, 1), (LPCTSTR)sCfg,
                    (LPCTSTR)sMatchText);
                AppendEvent(sEvt);
            }
        }
        else if (sStage == _T("register"))
        {
            {   // v30: 任务列反映当前任务
                CControlClient* pCli = (CControlClient*)wParam;
                for (size_t i = 0; i < m_clients.size(); ++i)
                    if (m_clients[i] == pCli) { m_lstHosts.SetItemText((int)i, 11, _T("注册中")); break; }
            }
            CString sEvt;
            sEvt.Format(_T("被控端受理注册：将使用平台 %s:%d，%d 台，前缀 %s，起始IP %s（如与本机不同，请核对该行配置）"),
                (LPCTSTR)pMsg->Get(_T("srv_ip")), pMsg->GetInt(_T("srv_port")),
                pMsg->GetInt(_T("count")), (LPCTSTR)pMsg->Get(_T("prefix")),
                (LPCTSTR)pMsg->Get(_T("start_ip")));
            AppendEvent(sEvt);
        }
        else
        {
            if (sStage == _T("log_task"))
            {   // v30: 任务列反映日志任务
                CControlClient* pCli = (CControlClient*)wParam;
                for (size_t i = 0; i < m_clients.size(); ++i)
                    if (m_clients[i] == pCli) { m_lstHosts.SetItemText((int)i, 11, _T("日志任务")); break; }
            }
            CString sEvt;
            sEvt.Format(_T("收到回执：%s"), (LPCTSTR)sStage);
            AppendEvent(sEvt);
        }
    }
    else
    {
        CString sEvt;
        sEvt.Format(_T("收到消息：%s"), (LPCTSTR)pMsg->Build());
        AppendEvent(sEvt);
    }

    delete pMsg;
    return 0;
}

void CMultiHostCtrlDlg::OnUploadCfg()
{
    CCtrlMsg msg;
    msg.m_type = _T("upload_cfg");

    int nSent = 0;
    for (size_t i = 0; i < m_clients.size(); ++i)
    {
        if (!WantRow((int)i)) continue;
        if (m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg)) ++nSent;
    }

    CString sEvt;
    sEvt.Format(_T("已触发配置文件上传（不改变压测参数），%d 台主机受理"), nSent);
    AppendEvent(sEvt);
}

void CMultiHostCtrlDlg::OnCfgProfile()
{
    // v27: 仅用于双击主机行修改该行配置（「同步」按钮不再打开配置窗口）
    POSITION pos = m_lstHosts.GetFirstSelectedItemPosition();
    int nRow = (pos != NULL) ? m_lstHosts.GetNextSelectedItem(pos) : -1;
    BOOL bRow = (nRow >= 0 && nRow < m_lstHosts.GetItemCount() &&
                 m_lstHosts.GetItemData(nRow) != LocalRowData);
    if (!bRow)
    {
        AppendEvent(_T("请双击需要修改配置的主机行；新增主机请点「添加主机」。本机行双击可改本机参数。"));
        return;
    }
    if (m_pCfg == NULL) m_pCfg = new CCfgProfileDlg(this);
    m_pCfg->m_bAddMode = FALSE;
    CfgProfile& target = RowCfg(nRow);
    m_pCfg->LoadFrom(target);
    if (m_pCfg->DoModal() != IDOK) return;
    m_pCfg->StoreTo(target);

    CString s;
    s.Format(_T("主机 %s 配置已保存：平台 %s:%d，前缀 %s，%d 台，版本 %s，起始IP %s，起始编号 %d"),
        (LPCTSTR)m_lstHosts.GetItemText(nRow, 1),
        (LPCTSTR)target.srvIp, target.srvPort, (LPCTSTR)target.prefix,
        target.count, (LPCTSTR)target.version, (LPCTSTR)target.startIp, target.startNo);
    AppendEvent(s);
    CString sCnt; sCnt.Format(_T("%d"), target.count);
    m_lstHosts.SetItemText(nRow, 7, MakeCntOnline(_ttoi(sCnt), ParseOnlineOf(m_lstHosts.GetItemText(nRow, 7))));   // v35
    m_lstHosts.SetItemText(nRow, 8, target.version);
    CString sPlat; sPlat.Format(_T("%s:%d"), (LPCTSTR)target.srvIp, target.srvPort);
    m_lstHosts.SetItemText(nRow, 6, sPlat);
    m_lstHosts.SetItemText(nRow, 3, target.prefix);
    m_lstHosts.SetItemText(nRow, 4, target.startIp);
    CString sSn; sSn.Format(_T("%d"), target.startNo);
    m_lstHosts.SetItemText(nRow, 5, sSn);
    if (nRow < (int)m_clients.size() && m_clients[nRow] && m_clients[nRow]->IsConnected())
    {
        SendApplyConfig(nRow);
        AppendEvent(_T("已按该主机配置立即下发（其余行配置彼此独立）。"));
    }
    else AppendEvent(_T("该主机未连接：配置已保存，点「同步建连」连接后按本行配置下发。"));
    SaveHosts();   // v33: 编辑即落盘
}

bool CMultiHostCtrlDlg::AnyRowChecked()
{
    int n = m_lstHosts.GetItemCount();
    for (int i = 0; i < n; ++i)
        if (m_lstHosts.GetItemData(i) != LocalRowData && m_lstHosts.GetCheck(i)) return true;
    return false;
}

bool CMultiHostCtrlDlg::WantRow(int nRow)
{
    // v27: 只对勾选行下发，未勾选一律跳过（不再“未勾选=全部”）
    if (nRow < 0 || nRow >= m_lstHosts.GetItemCount()) return false;
    if (m_lstHosts.GetItemData(nRow) == LocalRowData) return false;
    return m_lstHosts.GetCheck(nRow) != FALSE;
}

bool CMultiHostCtrlDlg::WantLocalRow()
{
    for (int i = 0; i < m_lstHosts.GetItemCount(); ++i)
        if (m_lstHosts.GetItemData(i) == LocalRowData)
            return m_lstHosts.GetCheck(i) != FALSE;
    return false;
}

int CMultiHostCtrlDlg::CountChecked()
{
    int n = 0;
    for (int i = 0; i < m_lstHosts.GetItemCount(); ++i)
        if (m_lstHosts.GetItemData(i) != LocalRowData && m_lstHosts.GetCheck(i)) ++n;
    return n;
}

void CMultiHostCtrlDlg::SetAllChecked()
{
    for (int i = 0; i < m_lstHosts.GetItemCount(); ++i)
        m_lstHosts.SetCheck(i, TRUE);
    AppendEvent(_T("主机表已默认全选：不勾选的行不会收到任何下发指令。"));
}

void CMultiHostCtrlDlg::OnHostDblClk(NMHDR* pNMHDR, LRESULT* pResult)
{
    LPNMITEMACTIVATE p = (LPNMITEMACTIVATE)pNMHDR;
    *pResult = 0;
    if (p == NULL || p->iItem < 0) return;
    // v22: local row is editable too; its config is applied to the main dialog
    if (m_lstHosts.GetItemData(p->iItem) == LocalRowData)
    {
        m_lstHosts.SetItemState(p->iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        OnLocalRowDblClk();
        return;
    }
    m_lstHosts.SetItemState(p->iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    OnCfgProfile();
}

void CMultiHostCtrlDlg::SaveHosts()
{
    CString sIni = ExeDir() + _T("\\WLServerTest.ini");
    int nRowCount = m_lstHosts.GetItemCount();
    int nSaved = 0;
    for (int i = 1; i < nRowCount; ++i)
    {
        if (m_lstHosts.GetItemData(i) == LocalRowData) continue;
        CfgProfile& c = RowCfg(i);
        CString sVal;
        // v33: 一并持久化平台与日志参数，恢复后配置完整（旧 7 字段仍兼容）
        sVal.Format(_T("%s|%d|%d|%s|%s|%d|%s|%s|%d|%d|%d|%d|%d|%d"),
            (LPCTSTR)m_lstHosts.GetItemText(i, 1), c.ctrlPort,
            c.count, (LPCTSTR)c.prefix, (LPCTSTR)c.startIp,
            c.startNo, (LPCTSTR)c.version,
            (LPCTSTR)c.srvIp, c.srvPort, c.logTotal,
            c.httpsCount, c.httpsEps, c.tcpCount, c.tcpEps);
        CString sKey; sKey.Format(_T("Host%d"), nSaved + 1);
        ::WritePrivateProfileString(_T("CtrlHosts"), sKey, sVal, sIni);
        ++nSaved;
    }
    CString sCnt; sCnt.Format(_T("%d"), nSaved);
    ::WritePrivateProfileString(_T("CtrlHosts"), _T("Count"), sCnt, sIni);
}

void CMultiHostCtrlDlg::LoadHosts()
{
    CString sIni = ExeDir() + _T("\\WLServerTest.ini");
    int nCount = (int)::GetPrivateProfileInt(_T("CtrlHosts"), _T("Count"), 0, sIni);
    if (nCount <= 0) return;
    int nRestored = 0;
    for (int k = 1; k <= nCount; ++k)
    {
        CString sKey; sKey.Format(_T("Host%d"), k);
        TCHAR szBuf[1024] = { 0 };
        ::GetPrivateProfileString(_T("CtrlHosts"), sKey, _T(""), szBuf, 1024, sIni);
        CString sVal = szBuf;
        if (sVal.IsEmpty()) continue;
        CString a[14];
        for (int f = 0; f < 14; ++f) AfxExtractSubString(a[f], sVal, f, _T('|'));
        CString sIp = a[0]; sIp.Trim();
        if (sIp.IsEmpty()) continue;

        int nRow = m_lstHosts.GetItemCount();
        int nRemote = nRow - 1;
        CString sRole;
        if (nRemote < 26) sRole.Format(_T("%c"), (TCHAR)(_T('A') + nRemote));
        else              sRole.Format(_T("N%02d"), nRemote + 1);
        m_lstHosts.InsertItem(nRow, sRole);
        m_lstHosts.SetItemText(nRow, 1, sIp);
        m_lstHosts.SetItemText(nRow, 7, MakeCntOnline(_ttoi(a[2]), 0));   // v35
        m_lstHosts.SetItemText(nRow, 2, _T("连接中…"));   // v30: 恢复后自动重连，不再停在“未连接（已恢复）”
        m_lstHosts.SetItemText(nRow, 8, a[6]);
        m_lstHosts.SetItemText(nRow, 6, _T("-"));        // 平台IP 待 status 回填
        m_lstHosts.SetItemText(nRow, 11, _T("待命"));     // v35: 任务
        m_lstHosts.SetItemData(nRow, nRow);

        CfgProfile& c = RowCfg(nRow);
        c.ctrlPort = _ttoi(a[1]);
        c.prefix = a[3];
        c.startIp = a[4];
        c.startNo = _ttoi(a[5]);
        c.version = a[6];
        c.count = _ttoi(a[2]);
        // v33: 旧格式（7 字段）时这些为空，保持 CfgProfile 默认值
        if (!a[7].IsEmpty())  c.srvIp = a[7];
        if (!a[8].IsEmpty())  c.srvPort = _ttoi(a[8]);
        if (!a[9].IsEmpty())  c.logTotal = _ttoi(a[9]);
        if (!a[10].IsEmpty()) c.httpsCount = _ttoi(a[10]);
        if (!a[11].IsEmpty()) c.httpsEps = _ttoi(a[11]);
        if (!a[12].IsEmpty()) c.tcpCount = _ttoi(a[12]);
        if (!a[13].IsEmpty()) c.tcpEps = _ttoi(a[13]);
        if (!c.srvIp.IsEmpty())
        {
            CString sPlat; sPlat.Format(_T("%s:%d"), (LPCTSTR)c.srvIp, c.srvPort);
            m_lstHosts.SetItemText(nRow, 6, sPlat);
        }
        m_lstHosts.SetItemText(nRow, 3, a[3]);
        m_lstHosts.SetItemText(nRow, 4, a[4]);
        m_lstHosts.SetItemText(nRow, 5, a[5]);

        while ((int)m_clients.size() <= nRow) m_clients.push_back(NULL);
        if (m_clients[nRow] == NULL) m_clients[nRow] = new CControlClient();   // v30: 建 client 才能自动重连
        ++nRestored;
    }
    if (nRestored > 0)
    {
        SetTimer(300, 300, NULL);   // v30: 交给既有重连逻辑自动连接并按行下发配置
        CString sEvt;
        sEvt.Format(_T("已恢复上次添加的 %d 台被控端，正在自动重连（无需再点同步建连）。"), nRestored);
        AppendEvent(sEvt);
    }
}
void CMultiHostCtrlDlg::OnLocalRowDblClk()
{
    // v26: 本机行双向同步——以主界面当前值为初值，保存后写回主界面并回读更新本行
    if (m_pCfg == NULL) m_pCfg = new CCfgProfileDlg(this);
    m_pCfg->m_bAddMode = FALSE;
    CfgProfile loc;
    loc = m_localCfg;
    ReadLocalCfgFromMain(loc);
    m_pCfg->LoadFrom(loc);
    if (m_pCfg->DoModal() != IDOK) return;

    CfgProfile cfg;
    m_pCfg->StoreTo(cfg);
    m_localCfg = cfg;
    WriteLocalCfgToMain(cfg);
    RefreshLocalRow();

    AppendEvent(_T("本机配置已保存：已写回主界面，本机行同步刷新。"));
    if (CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent())
        pMain->AppendLogOutput(_T("本机配置已由控制台更新（双击本机行修改）。"));
}

void CMultiHostCtrlDlg::OnLogTask()
{
    int nSent = 0, nSkip = 0;
    for (size_t i = 0; i < m_clients.size(); ++i)
    {
        if (!WantRow((int)i)) { ++nSkip; continue; }
        CfgProfile& c = RowCfg((int)i);
        CCtrlMsg msg;
        msg.m_type = _T("log_task");
        // v32: 日志任务内容由该行配置决定（0 即该通道不添加，不再由被控端兜底成 1）
        msg.SetInt(_T("log_total"),     c.logTotal);
        msg.SetInt(_T("https_clients"), c.httpsCount);
        msg.SetInt(_T("https_eps"),     c.httpsEps);
        msg.SetInt(_T("tcp_clients"),   c.tcpCount);
        msg.SetInt(_T("tcp_eps"),       c.tcpEps);
        if (m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg)) ++nSent;
    }
    CString sEvt;
    sEvt.Format(_T("已发出日志任务指令：%d 台主机受理，%d 台未勾选（取该行日志条数/通道配置）"), nSent, nSkip);
    AppendEvent(sEvt);
    if (WantLocalRow())
    {
        if (CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent())
        {
            if (GetLocalCount() > 0)
            {
                // v31: 日志任务已在运行时不重复添加（查任务行状态“执行中”）
                BOOL bLogBusy = FALSE;
                for (int iRow : pMain->m_setLogTaskRows)
                    if (pMain->m_listHeartBeat_MainWindow.GetItemText(iRow, 2) == _T("执行中")) { bLogBusy = TRUE; break; }
                if (bLogBusy)
                    AppendEvent(_T("本机日志任务已在运行，本次不重复添加（需先「停止任务」再添加）。"));
                else
                {
                    pMain->StartLocalLogTask();
                    AppendEvent(_T("本机开始日志任务（进程内）。"));
                }
            }
        }
    }
    else AppendEvent(_T("本机行未勾选，本机不参与日志任务。"));
}

CfgProfile& CMultiHostCtrlDlg::RowCfg(int nRow)
{
    while ((int)m_rowCfg.size() <= nRow) m_rowCfg.push_back(m_defCfg);
    return m_rowCfg[nRow];
}

void CMultiHostCtrlDlg::SendApplyConfig(int nRow)
{
    if (nRow < 0 || nRow >= (int)m_clients.size()) return;
    if (m_clients[nRow] == NULL || !m_clients[nRow]->IsConnected()) return;

    CfgProfile& c = RowCfg(nRow);
    CCtrlMsg msg;
    msg.m_type = _T("apply_config");
    msg.Set(_T("srv_ip"), c.srvIp);
    msg.SetInt(_T("srv_port"), c.srvPort);
    msg.Set(_T("log_ip"), c.logIp);
    msg.SetInt(_T("log_port"), c.logPort);
    msg.SetInt(_T("use_log"), c.useLog ? 1 : 0);
    msg.Set(_T("prefix"), c.prefix);
    msg.SetInt(_T("start_no"), c.startNo);
    msg.Set(_T("start_ip"), c.startIp);
    int nHost = c.count;
    if (nHost <= 0) nHost = _ttoi(m_lstHosts.GetItemText(nRow, 7));
    msg.SetInt(_T("count"), nHost);
    msg.Set(_T("version"), c.version);
    msg.SetInt(_T("reg_same"), c.same ? 1 : 0);
	// v35: 策略接收勾选随配置下发
	msg.SetInt(_T("policy_recv"), (GetParent()->IsDlgButtonChecked(IDC_CHECK_POLICY_RECV) == BST_CHECKED) ? 1 : 0);
    msg.SetInt(_T("hb_ms"), c.hbInterval);
    msg.SetInt(_T("hb_min"), c.hbMinutes);
        msg.Set(_T("srv_ip"), c.srvIp);      // 心跳只带平台 IP；心跳端口(4575)为平台独立配置，不随注册端口下发
    msg.SetInt(_T("log_total"), c.logTotal);
    msg.SetInt(_T("https_clients"), c.httpsCount);
    msg.SetInt(_T("https_eps"), c.httpsEps);
    msg.SetInt(_T("tcp_clients"), c.tcpCount);
    msg.SetInt(_T("tcp_eps"), c.tcpEps);

    if (m_clients[nRow]->Send(msg))
        m_lstHosts.SetItemText(nRow, 2, _T("配置下发中"));
}

void CMultiHostCtrlDlg::OnRegisterAll()
{
    // v27: 只对勾选行下发；本机行勾选才启动本机注册
    if (CountChecked() == 0 && !WantLocalRow())
    {
        AppendEvent(_T("没有勾选任何主机：请先勾选需要注册的行（本机行勾选后本机才启动注册）。"));
        return;
    }
    int nSent = 0, nOffline = 0, nSkip = 0;
    for (int i = 0; i < (int)m_clients.size(); ++i)
    {
        if (m_lstHosts.GetItemData(i) == LocalRowData) continue;
        if (!WantRow(i)) { ++nSkip; m_lstHosts.SetItemText(i, 2, _T("未勾选跳过")); continue; }
        if (!m_clients[i] || !m_clients[i]->IsConnected()) { ++nOffline; m_lstHosts.SetItemText(i, 2, _T("未连接")); continue; }
        CfgProfile& c = RowCfg(i);
        CCtrlMsg msg;
        msg.m_type = _T("register_only");
        msg.SetInt(_T("count"), c.count);
        msg.Set(_T("prefix"), c.prefix);
        msg.SetInt(_T("start_no"), c.startNo);
        msg.Set(_T("start_ip"), c.startIp);
        msg.Set(_T("srv_ip"), c.srvIp);
        msg.SetInt(_T("srv_port"), c.srvPort);
        if (m_clients[i]->Send(msg)) { ++nSent; m_lstHosts.SetItemText(i, 2, _T("注册指令已发")); }
    }
    CString sEvt;
    sEvt.Format(_T("已发出开始注册指令：%d 台主机受理，%d 台未连接，%d 台未勾选。"), nSent, nOffline, nSkip);
    AppendEvent(sEvt);
    if (WantLocalRow())
    {
        int nLocal = GetLocalCount();
        if (nLocal > 0)
        {
            CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent();
            if (pMain) pMain->StartLocalRegister();
            CString s; s.Format(_T("本机开始注册 %d 台（进程内）。"), nLocal);
            AppendEvent(s);
        }
        else AppendEvent(_T("本机行已勾选，但主界面台数为 0，本机未启动注册。"));
    }
    else AppendEvent(_T("本机行未勾选，本机不参与注册。"));
    RefreshSummary();
}

void CMultiHostCtrlDlg::OnHeartbeatAll()
{
    if (CountChecked() == 0 && !WantLocalRow())
    {
        AppendEvent(_T("没有勾选任何主机：请先勾选需要心跳的行（本机行勾选后本机才启动心跳）。"));
        return;
    }
    int nSent = 0, nSkip = 0;
    for (size_t i = 0; i < m_clients.size(); ++i)
    {
        if (!WantRow((int)i)) { ++nSkip; continue; }
        if (!m_clients[i] || !m_clients[i]->IsConnected()) continue;
        CfgProfile& c = RowCfg((int)i);
        CCtrlMsg msg;
        msg.m_type = _T("hb_only");
        msg.SetInt(_T("count"), c.count);
        msg.SetInt(_T("hb_ms"), c.hbInterval);
        msg.SetInt(_T("hb_min"), c.hbMinutes);
        if (m_clients[i]->Send(msg)) ++nSent;
    }
    CString sEvt;
    sEvt.Format(_T("已发出开始心跳指令：%d 台主机受理，%d 台未勾选。"), nSent, nSkip);
    AppendEvent(sEvt);
    // TD-006: start a time-sync round for connected checked hosts
    for (size_t i = 0; i < m_clients.size(); ++i)
        if (WantRow((int)i) && m_clients[i] && m_clients[i]->IsConnected())
            StartSyncRound((int)i);
    if (WantLocalRow())
    {
        int nLocal = GetLocalCount();
        if (nLocal > 0)
        {
            if (CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent())
            {
            	int nLocalRow = -1;
            	for (int r = 0; r < (int)m_clients.size(); ++r)
            		if (m_lstHosts.GetItemData(r) == LocalRowData) { nLocalRow = r; break; }
            	if (nLocalRow >= 0)
            	{
            		CfgProfile& lc = RowCfg(nLocalRow);
            		pMain->ApplyServerForRemote(lc.srvIp, lc.srvPort);   // 本机心跳同样对齐平台端口
            	}
            	// v30: 心跳任务已在运行时不重复添加（与被控端 bHbBusy 拦截同一口径）
            	if (g_nActiveHbThreads > 0)
            	{
            		AppendEvent(_T("本机心跳任务已在运行，本次不重复添加。"));
            	}
            	else
            	{
            		pMain->StartLocalHeartbeat();
            		CString s; s.Format(_T("本机开始心跳 %d 台（进程内）。"), nLocal);
            		AppendEvent(s);
            	}
            }
        }
    }
    else AppendEvent(_T("本机行未勾选，本机不参与心跳。"));
    RefreshSummary();
}

void CMultiHostCtrlDlg::OnNextPhase()
{
    int n = (m_nPhase >= 4) ? 1 : m_nPhase + 1;
    DoPhase(n);
}

void CMultiHostCtrlDlg::DoPhase(int nPhase)
{
    m_nPhase = nPhase;
    CString s;
    switch (nPhase)
    {
    case 0:
        s = _T("步骤 0/4 就绪");
        break;
    case 1:
        s = _T("步骤 1/4 下发场景");
        OnSetScenario();
        break;
    case 2:
        s = _T("步骤 2/4 日志任务");
        OnLogTask();
        break;
    case 3:
        s = _T("步骤 3/4 运行观察（60 秒后自动收数）");
        SetTimer(200, 60000, NULL);
        break;
    case 4:
        s = _T("步骤 4/4 日志汇总");
        KillTimer(200);
        OnCollect();
        m_nPhase = 0;
        break;
    }
    SetDlgItemText(IDC_MH_ST_PHASE, s);
    CString sEvt;
    sEvt.Format(_T("步骤推进：%s"), (LPCTSTR)s);
    AppendEvent(sEvt);
}

// TD-006: send one time-sync probe to a connected host
void CMultiHostCtrlDlg::SendSyncReq(int nRow)
{
    if (nRow < 0 || nRow >= (int)m_clients.size() || !m_clients[nRow] || !m_clients[nRow]->IsConnected()) return;
    CCtrlMsg q; q.m_type = _T("sync_req");
    __int64 t0 = (__int64)CtrlNowMs();
    q.SetInt64(_T("t0"), t0);
    m_mapSyncT0[nRow] = t0;
    m_clients[nRow]->Send(q);
}

void CMultiHostCtrlDlg::StartSyncRound(int nRow)
{
    m_mapSyncSamples[nRow].clear();
    SendSyncReq(nRow);
}

void CMultiHostCtrlDlg::OnTimer(UINT_PTR nIDEvent)
{
        if (nIDEvent == 302)   // v26: 本机行整行跟随主界面（台数/前缀/起始IP/起始编号/版本）
    {
        RefreshLocalRow();
        return;
    }
    if (nIDEvent == 300)
    {
        KillTimer(300);
        bool bRetry = false;
        for (int i = 0; i < m_lstHosts.GetItemCount(); ++i)
        {
            if (i >= (int)m_clients.size() || m_clients[i] == NULL) continue;
            if (m_clients[i]->IsConnected()) continue;
            if (m_lstHosts.GetItemText(i, 1).IsEmpty()) continue;
            CString sIp = m_lstHosts.GetItemText(i, 1);
            int nPort = RowCfg(i).ctrlPort;
            if (m_clients[i]->Connect(sIp, nPort, this, 1500))
            {
                m_lstHosts.SetItemText(i, 2, _T("已重连"));
                AppendEvent(_T("重连成功：") + sIp);
                SendApplyConfig(i);   // 重连后自动按该行配置重发
                AppendEvent(_T("重连后已自动重发该主机配置。"));
            }
            else { bRetry = true; AppendEvent(_T("重连失败：") + sIp); }
        }
        if (bRetry) SetTimer(300, 5000, NULL);
        return;
    }
    if (nIDEvent == 200)
    {
        KillTimer(200);
        DoPhase(4);
        return;
    }
    if (nIDEvent == 303)
    {
        if (m_bPlatRunning && m_piPlat.hProcess)
        {
            if (WaitForSingleObject(m_piPlat.hProcess, 0) == WAIT_OBJECT_0)
            {
                DWORD code = 0; GetExitCodeProcess(m_piPlat.hProcess, &code);
                CloseHandle(m_piPlat.hThread); CloseHandle(m_piPlat.hProcess);
                m_piPlat.hThread = NULL; m_piPlat.hProcess = NULL; m_bPlatRunning = FALSE;
                CString s; s.Format(_T("平台日志采集结束：退出码 %lu；输出 %s\\stats\\platform（日志 platform_collect_auto.log）。"), code, (LPCTSTR)ExeDir());
                AppendEvent(s);
            }
            return;
        }
        bool bRunning = (g_nActiveHbThreads > 0);
        if (!bRunning)
        {
            CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent();
            if (pMain && pMain->m_bLocalSceneOn) bRunning = true;
        }
        if (bRunning && m_bPlatEnabled && m_nPlatAutoMin > 0 &&
            (GetTickCount() - m_dwPlatLastRun) >= (DWORD)m_nPlatAutoMin * 60000)
            RunPlatformCollect(TRUE);
        return;
    }
    if (nIDEvent == 304)   // TD-006: periodic time sync while scenario running
    {
        bool bRunning = (g_nActiveHbThreads > 0);
        if (!bRunning)
        {
            CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent();
            if (pMain && pMain->m_bLocalSceneOn) bRunning = true;
        }
        if (bRunning)
        {
            for (size_t i = 0; i < m_clients.size(); ++i)
                if (m_clients[i] && m_clients[i]->IsConnected())
                    StartSyncRound((int)i);
        }
        return;
    }
    CDialog::OnTimer(nIDEvent);
}

void CMultiHostCtrlDlg::RefreshLocalRow()
{
    for (int i = 0; i < m_lstHosts.GetItemCount(); ++i)
    {
        if (m_lstHosts.GetItemData(i) != LocalRowData) continue;
        CfgProfile cur = m_localCfg;
        ReadLocalCfgFromMain(cur);
        m_localCfg = cur;

        CString s;
        CString sMerged = MakeCntOnline(cur.count, ParseOnlineOf(m_lstHosts.GetItemText(i, 7)));   // v35
        if (m_lstHosts.GetItemText(i, 7) != sMerged) m_lstHosts.SetItemText(i, 7, sMerged);
        if (m_lstHosts.GetItemText(i, 8) != cur.version) m_lstHosts.SetItemText(i, 8, cur.version);
        if (m_lstHosts.GetItemText(i, 3) != cur.prefix) m_lstHosts.SetItemText(i, 3, cur.prefix);
        if (m_lstHosts.GetItemText(i, 4) != cur.startIp) m_lstHosts.SetItemText(i, 4, cur.startIp);
        s.Format(_T("%d"), cur.startNo);
        if (m_lstHosts.GetItemText(i, 5) != s) m_lstHosts.SetItemText(i, 5, s);
        CString sPlat = cur.srvIp;   // v35: 本机行平台IP只显示IP
        if (m_lstHosts.GetItemText(i, 6) != sPlat) m_lstHosts.SetItemText(i, 6, sPlat);
        // v34: 本机行任务列跟随本进程实际运行任务
        if (CWLServerTestDlg* pM = (CWLServerTestDlg*)GetParent())
        {
            CString sTask = pM->GetActiveTaskText();
            if (m_lstHosts.GetItemText(i, 11) != sTask) m_lstHosts.SetItemText(i, 11, sTask);
            CString sReg = pM->GetLocalRegText();   // v35: 本机已注册 本次/累计
            if (m_lstHosts.GetItemText(i, 10) != sReg) m_lstHosts.SetItemText(i, 10, sReg);
        }
        break;
    }
}



void CMultiHostCtrlDlg::ReadLocalCfgFromMain(CfgProfile& c)
{
    CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent();
    if (pMain == NULL) return;
    CString s;
    if (pMain->GetDlgItemText(IDC_EDIT_SERV_IP, s) > 0 && !s.IsEmpty()) c.srvIp = s;
    if (pMain->GetDlgItemText(IDC_EDIT_SERV_PORT, s) > 0 && _ttoi(s) > 0) c.srvPort = _ttoi(s);
    if (pMain->GetDlgItemText(IDC_EDIT_LOG_HOST, s) > 0) c.logIp = s;
    if (pMain->GetDlgItemText(IDC_EDIT_LOG_PORT, s) > 0) c.logPort = _ttoi(s);
    c.useLog = (pMain->IsDlgButtonChecked(IDC_CHECK_USE_LOG_SERVER) == BST_CHECKED) ? TRUE : FALSE;
    if (pMain->GetDlgItemText(IDC_EDIT_IDPRE, s) > 0 && !s.IsEmpty()) c.prefix = s;
    if (pMain->GetDlgItemText(IDC_EDIT_STARTNUM, s) > 0 && _ttoi(s) > 0) c.startNo = _ttoi(s);
    if (CWnd* pIpWnd = pMain->GetDlgItem(IDC_IPADDRESS_CLIENT))
    {
        CIPAddressCtrl* pIp = (CIPAddressCtrl*)pIpWnd;
        BYTE a = 0, b = 0, cc = 0, d = 0;
        pIp->GetAddress(a, b, cc, d);
        if (a || b || cc || d)
        {
            CString t; t.Format(_T("%d.%d.%d.%d"), a, b, cc, d);
            c.startIp = t;
        }
    }
    int nCnt = GetLocalCount(); if (nCnt > 0) c.count = nCnt;
    CString sVer = GetLocalVersion(); if (!sVer.IsEmpty()) c.version = sVer;
    if (pMain->GetDlgItemText(IDC_EDIT_HB_INTERVAL, s) > 0 && _ttoi(s) > 0) c.hbInterval = _ttoi(s);
    if (pMain->GetDlgItemText(IDC_EDIT_HB_DURATION, s) > 0 && _ttoi(s) > 0) c.hbMinutes = _ttoi(s);
    if (pMain->GetDlgItemText(IDC_EDIT_LOG_TOTAL, s) > 0 && _ttoi(s) > 0) c.logTotal = _ttoi(s);
    if (pMain->GetDlgItemText(IDC_EDIT_HTTPS_COUNT, s) > 0) c.httpsCount = _ttoi(s);
    if (pMain->GetDlgItemText(IDC_EDIT_HTTPS_EPS, s) > 0) c.httpsEps = _ttoi(s);
    if (pMain->GetDlgItemText(IDC_EDIT_TCP_COUNT, s) > 0) c.tcpCount = _ttoi(s);
    if (pMain->GetDlgItemText(IDC_EDIT_TCP_EPS, s) > 0) c.tcpEps = _ttoi(s);
}

void CMultiHostCtrlDlg::WriteLocalCfgToMain(const CfgProfile& c)
{
    CWLServerTestDlg* pMain = (CWLServerTestDlg*)GetParent();
    if (pMain == NULL) return;
    CString s;
    if (!c.srvIp.IsEmpty()) pMain->SetDlgItemText(IDC_EDIT_SERV_IP, c.srvIp);
    if (c.srvPort > 0)
    {
        s.Format(_T("%d"), c.srvPort);
        pMain->SetDlgItemText(IDC_EDIT_SERV_PORT, s);
        pMain->SetDlgItemText(IDC_EDIT_SERV_PORT2, s);
    }
    if (!c.logIp.IsEmpty()) pMain->SetDlgItemText(IDC_EDIT_LOG_HOST, c.logIp);
    s.Format(_T("%d"), c.logPort);
    pMain->SetDlgItemText(IDC_EDIT_LOG_PORT, s);
    pMain->CheckDlgButton(IDC_CHECK_USE_LOG_SERVER, c.useLog ? BST_CHECKED : BST_UNCHECKED);
    if (!c.prefix.IsEmpty()) pMain->SetDlgItemText(IDC_EDIT_IDPRE, c.prefix);
    if (c.startNo > 0)
    {
        s.Format(_T("%d"), c.startNo);
        pMain->SetDlgItemText(IDC_EDIT_STARTNUM, s);
    }
    {
        int a = 0, b = 0, cc = 0, d = 0;
        if (_stscanf_s(c.startIp, _T("%d.%d.%d.%d"), &a, &b, &cc, &d) == 4)
        {
            CIPAddressCtrl* pIp = (CIPAddressCtrl*)pMain->GetDlgItem(IDC_IPADDRESS_CLIENT);
            if (pIp) pIp->SetAddress((BYTE)a, (BYTE)b, (BYTE)cc, (BYTE)d);
        }
    }
    if (c.count > 0)
    {
        s.Format(_T("%d"), c.count);
        pMain->SetDlgItemText(IDC_COMBO_REG_COUNT, s);
    }
    if (!c.version.IsEmpty())
    {
        CComboBox* pVer = (CComboBox*)pMain->GetDlgItem(IDC_COMBO_CLIENT_VERSION);
        if (pVer)
        {
            int nIdx = pVer->FindStringExact(-1, c.version);
            if (nIdx == CB_ERR) nIdx = pVer->AddString(c.version);
            pVer->SetCurSel(nIdx);
        }
    }
    if (c.hbInterval > 0) { s.Format(_T("%d"), c.hbInterval); pMain->SetDlgItemText(IDC_EDIT_HB_INTERVAL, s); }
    if (c.hbMinutes > 0)  { s.Format(_T("%d"), c.hbMinutes);  pMain->SetDlgItemText(IDC_EDIT_HB_DURATION, s); }
    s.Format(_T("%d"), c.logTotal);   pMain->SetDlgItemText(IDC_EDIT_LOG_TOTAL, s);
    s.Format(_T("%d"), c.httpsCount); pMain->SetDlgItemText(IDC_EDIT_HTTPS_COUNT, s);
    s.Format(_T("%d"), c.httpsEps);   pMain->SetDlgItemText(IDC_EDIT_HTTPS_EPS, s);
    s.Format(_T("%d"), c.tcpCount);   pMain->SetDlgItemText(IDC_EDIT_TCP_COUNT, s);
    s.Format(_T("%d"), c.tcpEps);     pMain->SetDlgItemText(IDC_EDIT_TCP_EPS, s);

    // 让主界面 DDX 成员与控件一致（注册取前缀/起始编号用成员值）
    if (!pMain->UpdateData(TRUE))
        AppendEvent(_T("提示：主界面部分字段未同步为成员值，请检查主界面输入后再注册。"));
}
// ---------------- TD-001: 平台 SSH 日志采集 ----------------
void CMultiHostCtrlDlg::ReadPlatCfg()
{
    CString sIni = ExeDir() + _T("\\WLServerTest.ini");
    // 纯读：不隐式写 ini。缺 [PlatformSSH] 段时按未启用处理；配置见 docs/平台日志采集说明.md
    m_bPlatEnabled = GetPrivateProfileInt(_T("PlatformSSH"), _T("Enabled"), 0, sIni) > 0;
    m_nPlatPort = GetPrivateProfileInt(_T("PlatformSSH"), _T("Port"), 22, sIni);
    m_nPlatAutoMin = GetPrivateProfileInt(_T("PlatformSSH"), _T("AutoMinutes"), 0, sIni);
    TCHAR buf[2048];
    GetPrivateProfileString(_T("PlatformSSH"), _T("Hosts"), _T(""), buf, 2048, sIni); m_sPlatHosts = buf; m_sPlatHosts.Trim();
    GetPrivateProfileString(_T("PlatformSSH"), _T("User"), _T(""), buf, 2048, sIni); m_sPlatUser = buf; m_sPlatUser.Trim();
    GetPrivateProfileString(_T("PlatformSSH"), _T("KeyFile"), _T(""), buf, 2048, sIni); m_sPlatKeyFile = buf; m_sPlatKeyFile.Trim();
    GetPrivateProfileString(_T("PlatformSSH"), _T("PasswordFile"), _T(""), buf, 2048, sIni); m_sPlatPwdFile = buf; m_sPlatPwdFile.Trim();
    GetPrivateProfileString(_T("PlatformSSH"), _T("PasswordEnv"), _T(""), buf, 2048, sIni); m_sPlatPwdEnv = buf; m_sPlatPwdEnv.Trim();
}

static CString JsonEsc(const CString& s)
{
    CString r = s;
    r.Replace(_T("\\"), _T("\\\\"));
    r.Replace(_T("\""), _T("\\\""));
    return r;
}

BOOL CMultiHostCtrlDlg::WritePlatJson(CString& sJsonPath)
{
    sJsonPath = ExeDir() + _T("\\tools\\platform_ssh.json");
    CStringArray hosts;
    int s = 0;
    while (s < m_sPlatHosts.GetLength())
    {
        int c = m_sPlatHosts.Find(_T(','), s);
        CString item = (c < 0) ? m_sPlatHosts.Mid(s) : m_sPlatHosts.Mid(s, c - s);
        item.Trim();
        if (!item.IsEmpty()) hosts.Add(item);
        if (c < 0) break;
        s = c + 1;
    }
    if (hosts.GetSize() == 0) return FALSE;
    CString sHostsJson;
    for (int i = 0; i < hosts.GetSize(); ++i)
    {
        if (i) sHostsJson += _T(",");
        sHostsJson += _T("\"") + JsonEsc(hosts[i]) + _T("\"");
    }
    FILE* fp = NULL;
    if (_tfopen_s(&fp, sJsonPath, _T("w")) != 0 || fp == NULL) return FALSE;
    _ftprintf(fp,
        _T("{\n  \"port\": %d,\n  \"user\": \"%s\",\n  \"password_env\": \"%s\",\n  \"password_file\": \"%s\",\n  \"key_file\": \"%s\",\n  \"hosts\": [%s]\n}\n"),
        m_nPlatPort, (LPCTSTR)JsonEsc(m_sPlatUser), (LPCTSTR)JsonEsc(m_sPlatPwdEnv),
        (LPCTSTR)JsonEsc(m_sPlatPwdFile), (LPCTSTR)JsonEsc(m_sPlatKeyFile), (LPCTSTR)sHostsJson);
    fclose(fp);
    return TRUE;
}

BOOL CMultiHostCtrlDlg::BuildPlatWindow(CString& sFrom, CString& sTo)
{
    sTo = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    sFrom.Empty();
    CStdioFile f;
    CString sPath = ExeDir() + _T("\\stats\\merged_stats.csv");
    if (f.Open(sPath, CFile::modeRead | CFile::typeText))
    {
        CString line; bool bFirst = true;
        while (f.ReadString(line))
        {
            line.Trim();
            if (line.IsEmpty()) continue;
            int p = line.Find(_T(','));
            if (p <= 0) continue;
            CString ts = line.Left(p);
            if (ts.CompareNoCase(_T("ts")) == 0) continue;
            if (bFirst) { sFrom = ts; bFirst = false; }
            sTo = ts;
        }
        f.Close();
    }
    if (sFrom.IsEmpty())
        sFrom = (CTime::GetCurrentTime() - CTimeSpan(1, 0, 0, 0)).Format(_T("%Y-%m-%d %H:%M:%S"));
    return TRUE;
}

BOOL CMultiHostCtrlDlg::RunPlatformCollect(BOOL bAuto)
{
    if (m_bPlatRunning) return TRUE;
    ReadPlatCfg();
    if (!m_bPlatEnabled)
    {
        if (!bAuto) AppendEvent(_T("平台日志采集未启用：ini 无 [PlatformSSH] 段或 Enabled=0（本工具不隐式写 ini；请按 docs/平台日志采集说明.md 手工添加 [PlatformSSH]，设 Enabled=1、Hosts=平台IP）。"));
        return FALSE;
    }
    if (m_sPlatHosts.IsEmpty())
    {
        if (!bAuto) AppendEvent(_T("平台日志采集缺少 Hosts：请在 [PlatformSSH] 填平台 IP（多个用逗号分隔）。"));
        return FALSE;
    }
    CString sJson;
    if (!WritePlatJson(sJson))
    {
        if (!bAuto) AppendEvent(_T("平台日志采集配置写入失败：请检查 tools 目录可写。"));
        return FALSE;
    }
    CString sPy = ExeDir() + _T("\\tools\\platform_log_collect.py");
    if (::GetFileAttributes(sPy) == INVALID_FILE_ATTRIBUTES)
    {
        if (!bAuto) AppendEvent(_T("平台日志采集缺少脚本 tools\\platform_log_collect.py。"));
        return FALSE;
    }
    CString sPyExe, sPyPre;
    if (!FindPythonExe(sPyExe, sPyPre))
    {
        if (!bAuto) AppendEvent(_T("平台日志采集未启动：未找到 python.exe / py.exe。"));
        return FALSE;
    }
    CString sFrom, sTo; BuildPlatWindow(sFrom, sTo);
    CString sOut = ExeDir() + _T("\\stats\\platform");
    CString sArgs;
    sArgs.Format(_T("--config \"%s\" --from \"%s\" --to \"%s\" --out \"%s\""),
        (LPCTSTR)sJson, (LPCTSTR)sFrom, (LPCTSTR)sTo, (LPCTSTR)sOut);
    CString sCmd;
    sCmd.Format(_T("\"%s\" %s \"%s\" %s"), (LPCTSTR)sPyExe, (LPCTSTR)sPyPre, (LPCTSTR)sPy, (LPCTSTR)sArgs);
    CString sLog = ExeDir() + _T("\\stats\\platform_collect_auto.log");
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFO si = { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    HANDLE hOut = ::CreateFile(sLog, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    si.hStdOutput = hOut; si.hStdError = hOut; si.hStdInput = NULL;
    std::vector<TCHAR> cmd(sCmd.GetLength() + 1, 0);
    _tcscpy_s(&cmd[0], cmd.size(), (LPCTSTR)sCmd);
    BOOL ok = ::CreateProcess(NULL, &cmd[0], NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &m_piPlat);
    if (hOut) ::CloseHandle(hOut);
    if (!ok)
    {
        if (!bAuto) AppendEvent(_T("平台日志采集启动失败：CreateProcess 返回错误。"));
        return FALSE;
    }
    m_bPlatRunning = TRUE;
    m_dwPlatLastRun = GetTickCount();
    CString s; s.Format(_T("平台日志采集已启动（窗口 %s ~ %s），后台执行，完成会在此提示。"), (LPCTSTR)sFrom, (LPCTSTR)sTo);
    AppendEvent(s);
    return TRUE;
}
BOOL CMultiHostCtrlDlg::WaitPlatformCollect(DWORD dwMs)
{
    if (!m_bPlatRunning || m_piPlat.hProcess == NULL) return TRUE;
    DWORD w = WaitForSingleObject(m_piPlat.hProcess, dwMs);
    DWORD code = 0;
    if (w == WAIT_OBJECT_0) GetExitCodeProcess(m_piPlat.hProcess, &code);
    CloseHandle(m_piPlat.hThread); CloseHandle(m_piPlat.hProcess);
    m_piPlat.hThread = NULL; m_piPlat.hProcess = NULL; m_bPlatRunning = FALSE;
    if (w != WAIT_OBJECT_0)
    {
        AppendEvent(_T("平台日志采集等待超时（300 秒），报告按已采集部分生成。"));
        return FALSE;
    }
    CString s; s.Format(_T("平台日志采集完成（退出码 %lu）。"), code);
    AppendEvent(s);
    return code == 0;
}
