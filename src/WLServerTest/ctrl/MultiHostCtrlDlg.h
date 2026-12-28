#pragma once
// 万点压测控制台：1 主控 + 5 被控的一屏入口（M1 骨架）
#include "../resource.h"
#include "CtrlProtocol.h"
#include "ControlClient.h"
#include "CfgProfileDlg.h"

extern volatile LONG64 g_nPolicyRecv64;   // v35
extern volatile LONG64 g_nPolicyAckOk64;  // v35
#include <vector>

class CMultiHostCtrlDlg : public CDialog
{
public:
    CMultiHostCtrlDlg(CWnd* pParent = NULL);
    enum { IDD = IDD_MULTIHOST_CTRL };

    void AppendEvent(LPCTSTR pszMsg);
    void SetLocalRowState(LPCTSTR pszState);

protected:
    virtual BOOL OnInitDialog();
    virtual void OnOK();
    virtual void OnCancel();

    afx_msg void OnAddHost();
    afx_msg void OnDelHost();
    afx_msg void OnPrecheck();
    afx_msg void OnSetScenario();
    afx_msg void OnStopAll();
    afx_msg void OnCollect();
    afx_msg void OnExport();
    afx_msg void OnUploadCfg();
    afx_msg void OnCfgProfile();
    afx_msg void OnRegisterAll();
    afx_msg void OnHeartbeatAll();
    afx_msg void OnLogTask();
    afx_msg void OnHostDblClk(NMHDR* pNMHDR, LRESULT* pResult);
    void OnLocalRowDblClk();   // v22: local row editable, applies to main dialog
    void RefreshLocalRow();     // v26: 本机行整行随主界面双向同步
    void RefreshSegments();     // v26: 按各行台数重算 ClientId 段
    void ReadLocalCfgFromMain(CfgProfile& c);
    void WriteLocalCfgToMain(const CfgProfile& c);
    void SaveHosts();          // v22: persist host list across close/reopen
    void LoadHosts();          // v22: restore host list on open
    afx_msg void OnNextPhase();
    afx_msg void OnTimer(UINT_PTR nIDEvent);
    afx_msg LRESULT OnCtrlMsg(WPARAM wParam, LPARAM lParam);

    DECLARE_MESSAGE_MAP()

private:
    void SetupList();
    void FillScenarios();
    void RefreshSummary();
    void RefreshKpi();
    void DoPhase(int nPhase);
    void InsertLocalRow();
    int  GetLocalCount();
    CString GetLocalVersion();
    void SendApplyConfig(int nRow);
    CString RowIp(int nRow);

    CListCtrl m_lstHosts;
    CComboBox m_cboScenario;
    std::vector<CControlClient*> m_clients;
    CString ExeDir();
    int m_nMergedRows;
    int m_nDebugHosts;                   // v29: 已合并 debug 的主机数
    int m_nDebugLines;                   // v29: 已合并 debug 行数
    int m_nCollectedHosts;
    std::map<CString, int, CStringLess> m_mapHostRows;
    struct HostStat
    {
        int online, target, regOk, regThis, hbSent, hbAck, cfgSent, cfgOk, cfgFail, cfgPartial, logSent, fileSent;
        int policyRecv, policyAck;   // v35: 策略接收/回执成功
        int syncOffset = 0, syncRtt = 0;   // TD-006: median clock offset / RTT (ms)
        HostStat() : online(0), target(0), regOk(0), regThis(0), hbSent(0), hbAck(0), cfgSent(0), cfgOk(0), cfgFail(0), cfgPartial(0), logSent(0), fileSent(0), policyRecv(0), policyAck(0) {}
    };
    std::map<int, HostStat> m_hostStats;
    int m_nPhase;
    CCfgProfileDlg* m_pCfg;
    CCfgProfileDlg* m_pAddCfg;           // v26: 添加主机（地址 + 配置同窗）
    CfgProfile m_localCfg;               // v26: 本机行配置（与主界面双向同步）
    CfgProfile m_defCfg;                 // 默认配置（新增主机时复制）
    std::vector<CfgProfile> m_rowCfg;    // 各远程行配置（与行号对齐）
    CfgProfile& RowCfg(int nRow);
    bool AnyRowChecked();
    bool WantRow(int nRow);
    bool WantLocalRow();               // v27: 本机行是否勾选
    int  CountChecked();               // v27: 已勾选远程主机数
    void SetAllChecked();              // v27: 默认全选
    void MergeLocalStats();
    int m_nLocalPending;
    // TD-006: time sync (master side)
    void SendSyncReq(int nRow);
    void StartSyncRound(int nRow);
    std::map<int, __int64> m_mapSyncT0;
    std::map<int, std::vector<std::pair<int,int> > > m_mapSyncSamples;
    // TD-001: 平台 SSH 日志采集（ini [PlatformSSH]）
    void ReadPlatCfg();
    BOOL WritePlatJson(CString& sJsonPath);
    BOOL BuildPlatWindow(CString& sFrom, CString& sTo);
    BOOL RunPlatformCollect(BOOL bAuto);
    BOOL WaitPlatformCollect(DWORD dwMs);
    BOOL m_bPlatEnabled;
    CString m_sPlatHosts, m_sPlatUser, m_sPlatKeyFile, m_sPlatPwdFile, m_sPlatPwdEnv;
    int m_nPlatPort, m_nPlatAutoMin;
    BOOL m_bPlatRunning;
    PROCESS_INFORMATION m_piPlat;
    DWORD m_dwPlatLastRun;
};