#pragma once
// 万点压测控制台：1 主控 + 5 被控的一屏入口（M1 骨架）
#include "../resource.h"
#include "CtrlProtocol.h"
#include "ControlClient.h"
#include <vector>

class CMultiHostCtrlDlg : public CDialog
{
public:
    CMultiHostCtrlDlg(CWnd* pParent = NULL);
    enum { IDD = IDD_MULTIHOST_CTRL };

    void AppendEvent(LPCTSTR pszMsg);

protected:
    virtual BOOL OnInitDialog();
    virtual void OnOK();
    virtual void OnCancel();

    afx_msg void OnAddHost();
    afx_msg void OnDelHost();
    afx_msg void OnPrecheck();
    afx_msg void OnSetScenario();
    afx_msg void OnStartAll();
    afx_msg void OnStopAll();
    afx_msg void OnCollect();
    afx_msg void OnExport();
    afx_msg void OnUploadCfg();
    afx_msg LRESULT OnCtrlMsg(WPARAM wParam, LPARAM lParam);

    DECLARE_MESSAGE_MAP()

private:
    void SetupList();
    void FillScenarios();
    void RefreshSummary();
    CString RowIp(int nRow);

    CListCtrl m_lstHosts;
    CComboBox m_cboScenario;
    std::vector<CControlClient*> m_clients;
};