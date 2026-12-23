#pragma once
// 台账采集：按分钟写 CSV，字段与 tools/report_gen.py 对齐
class CStatsCollector
{
public:
    static CStatsCollector& Instance();

    BOOL Begin(LPCTSTR pszDir, LPCTSTR pszHost, LPCTSTR pszScenario);
    void End();
    void Sample(int nOnline, int nRegOk, int nHbSent, int nHbAck);
    CString FilePath() const { return m_sPath; }
    int ReadLines(CStringArray& arr, int nMax);

private:
    CStatsCollector();
    ~CStatsCollector();
    VOID WriteHeader();
    static CString NowStamp();

    FILE*            m_fp;
    CString          m_sPath;
    CString          m_sHost;
    CString          m_sScenario;
    BOOL             m_bHeader;
    CRITICAL_SECTION m_cs;
};
