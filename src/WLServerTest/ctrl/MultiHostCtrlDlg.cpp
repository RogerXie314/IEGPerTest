// 万点压测控制台：M1 骨架（主机表、按钮条、KPI、事件流）
#include "stdafx.h"
#include "MultiHostCtrlDlg.h"
#include "UiTheme.h"

namespace
{
    const TCHAR* kScenarios[] = {
        _T("S1 万台注册与1小时在线"),
        _T("S2 批量下发与审计"),
        _T("S3 大流量综合"),
        _T("S4 重装恢复"),
        _T("S5 迁移与终端侧改动"),
        _T("S6 查询与导出"),
        _T("S7 批量断网与恢复"),
        _T("S8 混合版本分布")
    };
}

BEGIN_MESSAGE_MAP(CMultiHostCtrlDlg, CDialog)
    ON_BN_CLICKED(IDC_MH_BTN_ADD,      &CMultiHostCtrlDlg::OnAddHost)
    ON_BN_CLICKED(IDC_MH_BTN_DEL,      &CMultiHostCtrlDlg::OnDelHost)
    ON_BN_CLICKED(IDC_MH_BTN_PRECHECK, &CMultiHostCtrlDlg::OnPrecheck)
    ON_BN_CLICKED(IDC_MH_BTN_SETSCN,   &CMultiHostCtrlDlg::OnSetScenario)
    ON_BN_CLICKED(IDC_MH_BTN_START,    &CMultiHostCtrlDlg::OnStartAll)
    ON_BN_CLICKED(IDC_MH_BTN_STOP,     &CMultiHostCtrlDlg::OnStopAll)
    ON_BN_CLICKED(IDC_MH_BTN_COLLECT,  &CMultiHostCtrlDlg::OnCollect)
    ON_BN_CLICKED(IDC_MH_BTN_EXPORT,   &CMultiHostCtrlDlg::OnExport)
    ON_BN_CLICKED(IDC_MH_BTN_UPLOADCFG, &CMultiHostCtrlDlg::OnUploadCfg)
    ON_MESSAGE(WM_CTRL_MSG,            &CMultiHostCtrlDlg::OnCtrlMsg)
END_MESSAGE_MAP()

CMultiHostCtrlDlg::CMultiHostCtrlDlg(CWnd* pParent)
    : CDialog(CMultiHostCtrlDlg::IDD, pParent)
{
}

BOOL CMultiHostCtrlDlg::OnInitDialog()
{
    CDialog::OnInitDialog();

    CUiTheme::ApplyToChildren(this, 9);

    m_lstHosts.SubclassDlgItem(IDC_MH_LIST_HOSTS, this);
    m_cboScenario.SubclassDlgItem(IDC_MH_COMBO_SCENARIO, this);

    SetupList();
    FillScenarios();
    SetDlgItemText(IDC_MH_EDIT_ADDR, _T("127.0.0.1"));
    SetDlgItemText(IDC_MH_EDIT_HOSTTOTAL, _T("2000"));
    RefreshSummary();

    CString sTitle;
    sTitle.Format(_T("万点压测控制台 - 主控端  控制端口 %d"), g_nCtrlPort);
    SetWindowText(sTitle);

    AppendEvent(_T("控制台就绪；请先添加被控端主机，再执行预检。"));
    return TRUE;
}

void CMultiHostCtrlDlg::OnOK()
{
    // 回车不关闭窗口，避免误操作打断压测
}

void CMultiHostCtrlDlg::OnCancel()
{
    for (size_t i = 0; i < m_clients.size(); ++i)
    {
        if (m_clients[i])
        {
            m_clients[i]->Disconnect();
            delete m_clients[i];
        }
    }
    m_clients.clear();
    CDialog::OnCancel();
}

void CMultiHostCtrlDlg::SetupList()
{
    m_lstHosts.SetExtendedStyle(LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    m_lstHosts.InsertColumn(0, _T("角色"), LVCFMT_LEFT, 56);
    m_lstHosts.InsertColumn(1, _T("IP"), LVCFMT_LEFT, 120);
    m_lstHosts.InsertColumn(2, _T("端口"), LVCFMT_RIGHT, 56);
    m_lstHosts.InsertColumn(3, _T("台数"), LVCFMT_RIGHT, 64);
    m_lstHosts.InsertColumn(4, _T("ClientId 段"), LVCFMT_LEFT, 120);
    m_lstHosts.InsertColumn(5, _T("在线"), LVCFMT_RIGHT, 64);
    m_lstHosts.InsertColumn(6, _T("状态"), LVCFMT_LEFT, 96);
    m_lstHosts.InsertColumn(7, _T("首包时刻"), LVCFMT_LEFT, 96);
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
    int nOnline = 0, nTarget = 0;
    for (int i = 0; i < m_lstHosts.GetItemCount(); ++i)
    {
        nTarget += _ttoi(m_lstHosts.GetItemText(i, 3));
        nOnline += _ttoi(m_lstHosts.GetItemText(i, 5));
    }

    CString s1, s2;
    s1.Format(_T("在线/目标 %d/%d"), nOnline, nTarget);
    s2.Format(_T("在线率 %.1f%%"), nTarget > 0 ? nOnline * 100.0 / nTarget : 0.0);
    SetDlgItemText(IDC_MH_KPI1, s1);
    SetDlgItemText(IDC_MH_KPI2, s2);
}

void CMultiHostCtrlDlg::OnAddHost()
{
    CString sAddr;
    GetDlgItemText(IDC_MH_EDIT_ADDR, sAddr);
    sAddr.Trim();
    if (sAddr.IsEmpty())
    {
        AppendEvent(_T("请先填写被控端地址（IP 或 IP:端口）。"));
        if (CWnd* pEdit = GetDlgItem(IDC_MH_EDIT_ADDR)) pEdit->SetFocus();
        return;
    }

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
        AppendEvent(_T("被控端地址格式不正确，应为 IP 或 IP:端口。"));
        return;
    }

    int nTotal = GetDlgItemInt(IDC_MH_EDIT_HOSTTOTAL, NULL, FALSE);
    if (nTotal <= 0) nTotal = 2000;

    int nRow = m_lstHosts.GetItemCount();
    CString sRole;
    if (nRow < 26) sRole.Format(_T("%c"), (TCHAR)(_T('A') + nRow));
    else          sRole.Format(_T("N%02d"), nRow + 1);

    int nBase = 0;
    for (int i = 0; i < nRow; ++i) nBase += _ttoi(m_lstHosts.GetItemText(i, 3));

    m_lstHosts.InsertItem(nRow, sRole);
    m_lstHosts.SetItemText(nRow, 1, sIp);
    CString sTmp; sTmp.Format(_T("%d"), nPort);
    m_lstHosts.SetItemText(nRow, 2, sTmp);
    sTmp.Format(_T("%d"), nTotal);
    m_lstHosts.SetItemText(nRow, 3, sTmp);
    CString sSeg; sSeg.Format(_T("%d-%d"), nBase + 1, nBase + nTotal);
    m_lstHosts.SetItemText(nRow, 4, sSeg);
    m_lstHosts.SetItemText(nRow, 5, _T("0"));
    m_lstHosts.SetItemText(nRow, 6, _T("未连接"));

    CString sEvt;
    sEvt.Format(_T("已添加主机 %s：%s:%d，%d 台，ClientId %s"),
        (LPCTSTR)sRole, (LPCTSTR)sIp, nPort, nTotal, (LPCTSTR)sSeg);
    AppendEvent(sEvt);
    RefreshSummary();
}

void CMultiHostCtrlDlg::OnDelHost()
{
    POSITION pos = m_lstHosts.GetFirstSelectedItemPosition();
    if (pos == NULL) { AppendEvent(_T("请先选中一行再删除。")); return; }

    int nRow = m_lstHosts.GetNextSelectedItem(pos);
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
}

void CMultiHostCtrlDlg::OnPrecheck()
{
    int nCount = m_lstHosts.GetItemCount();
    if (nCount == 0) { AppendEvent(_T("主机表为空，先添加主机。")); return; }

    while ((int)m_clients.size() < nCount) m_clients.push_back(NULL);

    for (int i = 0; i < nCount; ++i)
    {
        if (m_clients[i]) { m_clients[i]->Disconnect(); delete m_clients[i]; }
        m_clients[i] = new CControlClient();
        m_lstHosts.SetItemData(i, i);

        CString sIp = RowIp(i);
        int nPort = _ttoi(m_lstHosts.GetItemText(i, 2));
        BOOL bOk = m_clients[i]->Connect(sIp, nPort, this, 1500);

        m_lstHosts.SetItemText(i, 6, bOk ? _T("已连接") : _T("连接失败"));

        CString sEvt;
        sEvt.Format(_T("主机 %s:%d 预检%s"), (LPCTSTR)sIp, nPort, bOk ? _T("通过") : _T("失败"));
        AppendEvent(sEvt);
    }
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
        AppendEvent(_T("请先执行「全部预检」，建立连接后再下发场景。"));
        return;
    }

    CString sScn;
    m_cboScenario.GetLBText(nSel, sScn);

    int nTarget = GetDlgItemInt(IDC_MH_EDIT_TOTAL, NULL, FALSE);
    int nSum = 0, nSent = 0;
    for (int i = 0; i < nRowCount; ++i)
    {
        int nHost = _ttoi(m_lstHosts.GetItemText(i, 3));
        if (nHost <= 0) nHost = 2000;
        nSum += nHost;

        CCtrlMsg msg;
        msg.m_type = _T("set_scenario");
        msg.Set(_T("name"), sScn);
        msg.SetInt(_T("total_clients"), nHost);   // 本机台数，不是总目标
        msg.SetInt(_T("host_index"), i + 1);
        msg.SetInt(_T("total_all"), nTarget);
        if (i < (int)m_clients.size() && m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg))
            ++nSent;
    }

    CString sEvt;
    sEvt.Format(_T("已下发场景「%s」到 %d 台主机，各机台数合计 %d（目标 %d）%s"),
        (LPCTSTR)sScn, nSent, nSum, nTarget,
        (nTarget > 0 && nSum != nTarget) ? _T("，与目标不一致，请核对") : _T(""));
    AppendEvent(sEvt);
}

void CMultiHostCtrlDlg::OnStartAll()
{
    CCtrlMsg msg;
    // 统一 t0：留 5 秒对时余量，5 台到点同时起压
    FILETIME ft = { 0 };
    ::GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER li;
    li.LowPart  = ft.dwLowDateTime;
    li.HighPart = ft.dwHighDateTime;
    ULONGLONG nowMs = (li.QuadPart - 116444736000000000ULL) / 10000ULL;
    ULONGLONG t0 = nowMs + 5000;

    msg.m_type = _T("start");
    msg.SetInt64(_T("t0"), (__int64)t0);

    int nSent = 0;
    for (size_t i = 0; i < m_clients.size(); ++i)
        if (m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg)) ++nSent;

    CString sEvt;
    sEvt.Format(_T("已发出起压指令（t0=%I64d），%d 台主机受理"), (__int64)t0, nSent);
    AppendEvent(sEvt);
}

void CMultiHostCtrlDlg::OnStopAll()
{
    CCtrlMsg msg;
    msg.m_type = _T("stop");
    msg.Set(_T("reason"), _T("operator"));

    int nSent = 0;
    for (size_t i = 0; i < m_clients.size(); ++i)
        if (m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg)) ++nSent;

    CString sEvt;
    sEvt.Format(_T("已发出停止指令，%d 台主机受理"), nSent);
    AppendEvent(sEvt);
}

void CMultiHostCtrlDlg::OnCollect()
{
    CCtrlMsg msg;
    msg.m_type = _T("collect");
    msg.SetInt(_T("from_seq"), 0);

    int nSent = 0;
    for (size_t i = 0; i < m_clients.size(); ++i)
        if (m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg)) ++nSent;

    CString sEvt;
    sEvt.Format(_T("已请求收数，%d 台主机受理（合并与台账在 M3）"), nSent);
    AppendEvent(sEvt);
}

void CMultiHostCtrlDlg::OnExport()
{
    AppendEvent(_T("导出台账：M3 实现（merged_stats.csv / 场景执行记录.xlsx / summary.txt）。"));
}

LRESULT CMultiHostCtrlDlg::OnCtrlMsg(WPARAM, LPARAM lParam)
{
    CCtrlMsg* pMsg = (CCtrlMsg*)lParam;
    if (pMsg == NULL) return 0;

    if (pMsg->m_type == _T("status"))
    {
        CString sEvt;
        sEvt.Format(_T("状态回传：在线 %d / 注册 %d / 心跳 %d"),
                    pMsg->GetInt(_T("online")),
                    pMsg->GetInt(_T("reg_ok")),
                    pMsg->GetInt(_T("hb_sent")));
        AppendEvent(sEvt);
    }
    else if (pMsg->m_type == _T("__disconnected"))
    {
        AppendEvent(_T("有主机连接断开。"));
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
        if (m_clients[i] && m_clients[i]->IsConnected() && m_clients[i]->Send(msg)) ++nSent;

    CString sEvt;
    sEvt.Format(_T("已下发配置上传指令，%d 台主机受理"), nSent);
    AppendEvent(sEvt);
}
