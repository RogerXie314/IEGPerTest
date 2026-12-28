#pragma once
struct StatsSample
{
    int online, reg_ok, reg_fail, hb_sent, hb_ack, hb_fail;
    long long cfg_sent, cfg_ok, cfg_partial, cfg_retry, cfg_fail;
    long long log_sent, file_sent, policy_recv, policy_ack, policy_instr, policy_exec_ok, policy_exec_fail;
    int sync_offset_ms, sync_rtt_ms;   // TD-006
};
// 台账采集：按分钟写 CSV，字段与 tools/report_gen.py 对齐
class CStatsCollector
{
public:
    static CStatsCollector& Instance();

    BOOL Begin(LPCTSTR pszDir, LPCTSTR pszHost, LPCTSTR pszScenario);
    void End();
    void Sample(const StatsSample& s);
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
