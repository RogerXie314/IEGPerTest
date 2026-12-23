#pragma once
// 简易令牌桶：rate<=0 表示不限速
#include <windows.h>

class CTokenBucket
{
public:
    CTokenBucket() : m_dRate(0.0), m_dTokens(0.0), m_ullLast(0)
    {
        ::InitializeCriticalSection(&m_cs);
    }
    ~CTokenBucket()
    {
        ::DeleteCriticalSection(&m_cs);
    }

    void SetRate(double dPerSec)
    {
        ::EnterCriticalSection(&m_cs);
        m_dRate   = dPerSec;
        m_dTokens = 0.0;
        m_ullLast = 0;
        ::LeaveCriticalSection(&m_cs);
    }

    void Acquire()
    {
        for (;;)
        {
            ::EnterCriticalSection(&m_cs);
            if (m_dRate <= 0.0) { ::LeaveCriticalSection(&m_cs); return; }
            ULONGLONG now = ::GetTickCount64();
            if (m_ullLast == 0) m_ullLast = now;
            double dt = (double)(now - m_ullLast) / 1000.0;
            m_ullLast = now;
            m_dTokens += dt * m_dRate;
            if (m_dTokens > m_dRate) m_dTokens = m_dRate;   // 桶容量 = 1 秒的量
            if (m_dTokens >= 1.0)
            {
                m_dTokens -= 1.0;
                ::LeaveCriticalSection(&m_cs);
                return;
            }
            ::LeaveCriticalSection(&m_cs);
            ::Sleep(1);
        }
    }

private:
    CRITICAL_SECTION m_cs;
    double           m_dRate;
    double           m_dTokens;
    ULONGLONG        m_ullLast;
};
