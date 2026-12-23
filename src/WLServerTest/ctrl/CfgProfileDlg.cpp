#include "stdafx.h"
#include "CfgProfileDlg.h"

CCfgProfileDlg::CCfgProfileDlg(CWnd* pParent)
    : CDialog(CCfgProfileDlg::IDD, pParent)
{
    m_serverPort = 8441;
    m_logPort    = 0;
    m_useLog     = FALSE;
    m_prefix     = _T("WLClient_");
    m_startNo    = 1;
    m_startIp    = _T("6.6.6.6");
    m_count      = 2000;
    m_same       = FALSE;
    m_hbInterval = 30000;
    m_hbMinutes  = 7200;
    m_version    = _T("V300R011C01B090");
    m_logTotal   = 1000;
    m_httpsCount = 0;  m_httpsEps = 0;
    m_tcpCount   = 5;  m_tcpEps   = 1;
}

void CCfgProfileDlg::DoDataExchange(CDataExchange* pDX)
{
    CDialog::DoDataExchange(pDX);
    DDX_Text (pDX, IDC_CFG_SERVER_IP,   m_serverIp);
    DDX_Text (pDX, IDC_CFG_SERVER_PORT, m_serverPort);
    DDX_Text (pDX, IDC_CFG_LOG_IP,      m_logIp);
    DDX_Text (pDX, IDC_CFG_LOG_PORT,    m_logPort);
    DDX_Check(pDX, IDC_CFG_USE_LOG,     m_useLog);
    DDX_Text (pDX, IDC_CFG_PREFIX,      m_prefix);
    DDX_Text (pDX, IDC_CFG_START_NO,    m_startNo);
    DDX_Text (pDX, IDC_CFG_START_IP,    m_startIp);
    DDX_Text (pDX, IDC_CFG_COUNT,       m_count);
    DDX_Check(pDX, IDC_CFG_SAME_TIME,   m_same);
    DDX_Text (pDX, IDC_CFG_HB_MS,       m_hbInterval);
    DDX_Text (pDX, IDC_CFG_HB_MIN,      m_hbMinutes);
    DDX_Text (pDX, IDC_CFG_VERSION,     m_version);
    DDX_Text (pDX, IDC_CFG_LOG_TOTAL,   m_logTotal);
    DDX_Text (pDX, IDC_CFG_HTTPS_CNT,   m_httpsCount);
    DDX_Text (pDX, IDC_CFG_HTTPS_EPS,   m_httpsEps);
    DDX_Text (pDX, IDC_CFG_TCP_CNT,     m_tcpCount);
    DDX_Text (pDX, IDC_CFG_TCP_EPS,     m_tcpEps);
}

void CCfgProfileDlg::LoadFrom(const CfgProfile& c)
{
    m_serverIp = c.srvIp;      m_serverPort = c.srvPort;
    m_logIp = c.logIp;         m_logPort = c.logPort;        m_useLog = c.useLog;
    m_prefix = c.prefix;       m_startNo = c.startNo;        m_startIp = c.startIp;
    m_count = c.count;         m_same = c.same;
    m_hbInterval = c.hbInterval; m_hbMinutes = c.hbMinutes;
    m_version = c.version;
    m_logTotal = c.logTotal;   m_httpsCount = c.httpsCount;  m_httpsEps = c.httpsEps;
    m_tcpCount = c.tcpCount;   m_tcpEps = c.tcpEps;
}

void CCfgProfileDlg::StoreTo(CfgProfile& c) const
{
    c.srvIp = m_serverIp;      c.srvPort = m_serverPort;
    c.logIp = m_logIp;         c.logPort = m_logPort;        c.useLog = m_useLog;
    c.prefix = m_prefix;       c.startNo = m_startNo;        c.startIp = m_startIp;
    c.count = m_count;         c.same = m_same;
    c.hbInterval = m_hbInterval; c.hbMinutes = m_hbMinutes;
    c.version = m_version;
    c.logTotal = m_logTotal;   c.httpsCount = m_httpsCount;  c.httpsEps = m_httpsEps;
    c.tcpCount = m_tcpCount;   c.tcpEps = m_tcpEps;
}

BEGIN_MESSAGE_MAP(CCfgProfileDlg, CDialog)
END_MESSAGE_MAP()

BOOL CCfgProfileDlg::OnInitDialog()
{
    CDialog::OnInitDialog();
    return TRUE;
}
