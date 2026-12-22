#pragma once
#include "../resource.h"

// 控制台下发的压测配置（与主界面模块一一对应）
class CCfgProfileDlg : public CDialog
{
public:
    CCfgProfileDlg(CWnd* pParent = NULL);
    enum { IDD = IDD_CFG_PROFILE };

    CString m_serverIp;   int m_serverPort;
    CString m_logIp;      int m_logPort;     BOOL m_useLog;
    CString m_prefix;     int m_startNo;     CString m_startIp;
    int     m_count;      BOOL m_same;
    int     m_hbInterval; int m_hbMinutes;
    CString m_version;
    int     m_logTotal;   int m_httpsCount;  int m_httpsEps;
    int     m_tcpCount;   int m_tcpEps;

protected:
    virtual void DoDataExchange(CDataExchange* pDX);
    virtual BOOL OnInitDialog();
    DECLARE_MESSAGE_MAP()
};
