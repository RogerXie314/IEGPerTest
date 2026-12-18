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

    errno_t err = _tfopen_s(&m_fp, m_sPath, _T("a"));
    if (err != 0 || m_fp == NULL)
    {
        m_fp = NULL;
        ::LeaveCriticalSection(&m_cs);
        return FALSE;
    }

    // 文件为空时补表头
    fseek(m_fp, 0, SEEK_END);
    if (ftell(m_fp) == 0) WriteHeader();

    ::LeaveCriticalSection(&m_cs);
    return TRUE;
}

void CStatsCollector::WriteHeader()
{
    if (m_fp == NULL) return;
    fputs("ts,host,scenario,online,reg_ok,reg_fail,hb_sent,hb_ack,hb_fail,"
          "cfg_sent,cfg_ok,cfg_partial,cfg_retry,cfg_fail,log_sent,file_sent,"
          "threads,handles,cpu,mem_mb\r\n", m_fp);
    fflush(m_fp);
    m_bHeader = TRUE;
}

void CStatsCollector::Sample(int nOnline, int nRegOk, int nHbSent, int nHbAck)
{
    ::EnterCriticalSection(&m_cs);
    if (m_fp != NULL)
    {
        if (!m_bHeader) WriteHeader();

        CStringA line;
        line.Format("%s,%s,%s,%d,%d,0,%d,%d,0,0,0,0,0,0,0,0,0,0,0,0\r\n",
                    (LPCSTR)CT2A(NowStamp()), (LPCSTR)CT2A(m_sHost), (LPCSTR)CT2A(m_sScenario),
                    nOnline, nRegOk, nHbSent, nHbAck);
        fputs((LPCSTR)line, m_fp);
        fflush(m_fp);
    }
    ::LeaveCriticalSection(&m_cs);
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
