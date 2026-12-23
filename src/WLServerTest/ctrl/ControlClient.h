#pragma once

// 主控端：连接 1~5 台被控端，接收状态与台账回传

#include "CtrlProtocol.h"



#define WM_CTRL_MSG    (WM_USER + 611)



class CControlClient

{

public:

    CControlClient();

    ~CControlClient();



    BOOL Connect(LPCTSTR pszIp, int nPort, CWnd* pNotify, int nTimeoutMs = 3000);

    void Disconnect();

    BOOL IsConnected() const { return m_sock != INVALID_SOCKET; }

    BOOL Send(const CCtrlMsg& msg);

    CString Peer() const { return m_peer; }



private:

    static unsigned __stdcall RecvProc(void* p);

    void RecvLoop();

    void Deliver(CCtrlMsg* pMsg);



    SOCKET            m_sock;

    CString           m_peer;

    CWnd*             m_pNotify;

    volatile BOOL     m_bStop;

    HANDLE            m_hThread;

    CRITICAL_SECTION  m_cs;

};

