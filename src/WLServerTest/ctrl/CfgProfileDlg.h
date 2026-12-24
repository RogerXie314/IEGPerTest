#pragma once
#include "../resource.h"

// 控制台下发的压测配置（与主界面模块一一对应）
struct CfgProfile
{
    CString srvIp; int srvPort;
    CString logIp; int logPort; BOOL useLog;
    CString prefix; int startNo; CString startIp;
    int count; BOOL same;
    int hbInterval; int hbMinutes;
    CString version;
    int logTotal; int httpsCount; int httpsEps; int tcpCount; int tcpEps;
    int ctrlPort;   // v34: 被控控制端口（原“端口”列，列删除后由字段保存）

    CfgProfile()
        : srvPort(8441), logPort(0), useLog(FALSE), startNo(1), count(2000), same(FALSE),
          hbInterval(30000), hbMinutes(7200), logTotal(1000),
          httpsCount(0), httpsEps(0), tcpCount(5), tcpEps(1), ctrlPort(9900)
    {
        prefix = _T("WLClient_");
        startIp = _T("6.6.6.6");
        version = _T("V300R011C01B090");
    }
};
class CCfgProfileDlg : public CDialog
{
public:
    CCfgProfileDlg(CWnd* pParent = NULL);
    enum { IDD = IDD_CFG_PROFILE };

    BOOL    m_bAddMode;   // v26: TRUE = 添加主机模式（显示「被控地址」行）
    CString m_addr;       // v26: 被控地址（IP 或 IP:端口），仅添加模式使用

    CString m_serverIp;   int m_serverPort;
    CString m_logIp;      int m_logPort;     BOOL m_useLog;
    CString m_prefix;     int m_startNo;     CString m_startIp;
    int     m_count;
    BOOL    m_same;
    int     m_hbInterval; int m_hbMinutes;
    CString m_version;
    void LoadFrom(const CfgProfile& c);
    void StoreTo(CfgProfile& c) const;
    int     m_logTotal;   int m_httpsCount;  int m_httpsEps;
    int     m_tcpCount;   int m_tcpEps;

protected:
    virtual void DoDataExchange(CDataExchange* pDX);
    virtual BOOL OnInitDialog();
    virtual void OnOK();
    DECLARE_MESSAGE_MAP()
};

