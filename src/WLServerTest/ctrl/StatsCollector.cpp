#include "stdafx.h"
#include "StatsCollector.h"

CStatsCollector& CStatsCollector::Instance()
{
    static CStatsCollector s_inst;
    return s_inst;
}

CStatsCollector::CStatsCollector()
    : m_fp(NULL), m_bHeader(FALSE)
{
    ::InitializeCriticalSection(&m_cs);
}

CStatsCollector::~CStatsCollector()
{
    End();
    ::DeleteCriticalSection(&m_cs);
}

CString CStatsCollector::NowStamp()
{
    CTime now = CTime::GetCurrentTime();
    return now.Format(_T("%Y-%m-%d %H:%M:%S"));
}

BOOL CStatsCollector::Begin(LPCTSTR pszDir, LPCTSTR pszHost, LPCTSTR pszScenario)
{
    End();

    ::EnterCriticalSection(&m_cs);
    m_sHost     = pszHost;
    m_sScenario = pszScenario;
    m_sPath     = CString(pszDir) + _T("\\") + CString(pszHost) + _T("\\stats.csv");
    m_bHeader   = FALSE;

    CString sDir = CString(pszDir) + _T("\\") + CString(pszHost);
    ::CreateDirectory(pszDir, NULL);
    ::CreateDirectory(sDir, NULL);

    errno_t err = _tfopen_s(&m_fp, m_sPath, _T("a+"));   // 追加且可回读，供收数回传
    if (err != 0 || m_fp == NULL)
    {
        m_fp = NULL;
        ::LeaveCriticalSection(&m_cs);
        return FALSE;
    }

    // 文件为空时补表头
    fseek(m_fp, 0, SEEK_END);
    if (ftell(m_fp) == 0) WriteHeader();
    else m_bHeader = TRUE;                  // 已有文件不再重复写表头

    ::LeaveCriticalSection(&m_cs);
    return TRUE;
}

void CStatsCollector::WriteHeader()
{
    if (m_fp == NULL) return;
    fputs("ts,host,scenario,online,reg_ok,reg_fail,hb_sent,hb_ack,hb_fail,"
          "cfg_sent,cfg_ok,cfg_partial,cfg_retry,cfg_fail,log_sent,file_sent,"
          "policy_recv,policy_ack,policy_instr,policy_exec_ok,policy_exec_fail,threads,handles,cpu,mem_mb,sync_offset_ms,sync_rtt_ms\r\n", m_fp);
    fflush(m_fp);
    m_bHeader = TRUE;
}

void CStatsCollector::Sample(const StatsSample& s)
{
    ::EnterCriticalSection(&m_cs);
    if (m_fp != NULL)
    {
        if (!m_bHeader) WriteHeader();
        CStringA line;
        line.Format("%s,%s,%s,%d,%d,%d,%d,%d,%d,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%d,%d,%d,%d\r\n",
                    (LPCSTR)CT2A(NowStamp()), (LPCSTR)CT2A(m_sHost), (LPCSTR)CT2A(m_sScenario),
                    s.online, s.reg_ok, s.reg_fail, s.hb_sent, s.hb_ack, s.hb_fail,
                    s.cfg_sent, s.cfg_ok, s.cfg_partial, s.cfg_retry, s.cfg_fail,
                    s.log_sent, s.file_sent, s.policy_recv, s.policy_ack, s.policy_instr, s.policy_exec_ok, s.policy_exec_fail,
                    0, 0, 0, 0, s.sync_offset_ms, s.sync_rtt_ms);
        fputs((LPCSTR)line, m_fp);
        fflush(m_fp);
    }
    ::LeaveCriticalSection(&m_cs);
}

int CStatsCollector::ReadLines(CStringArray& arr, int nMax)
{
    ::EnterCriticalSection(&m_cs);
    if (m_fp == NULL) { ::LeaveCriticalSection(&m_cs); return 0; }
    fflush(m_fp);
    long pos = ftell(m_fp);
    fseek(m_fp, 0, SEEK_SET);
    TCHAR szLine[2048];
    int n = 0;
    _fgetts(szLine, 2048, m_fp);          // 跳过表头
    while (n < nMax && _fgetts(szLine, 2048, m_fp) != NULL)
    {
        CString s = szLine;
        s.TrimRight(_T("\r\n"));
        if (!s.IsEmpty()) { arr.Add(s); ++n; }
    }
    fseek(m_fp, pos, SEEK_SET);
    ::LeaveCriticalSection(&m_cs);
    return n;
}

void CStatsCollector::End()
{
    ::EnterCriticalSection(&m_cs);
    if (m_fp != NULL)
    {
        fclose(m_fp);
        m_fp = NULL;
    }
    ::LeaveCriticalSection(&m_cs);
}
