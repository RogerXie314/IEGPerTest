#pragma once

// 被控端：监听 9900，接收主控命令，把收到的消息投递给 UI 线程

#include "CtrlProtocol.h"

#include <map>



#define WM_AGENT_MSG   (WM_USER + 610)



class CControlServer

{

public:

    CControlServer();

    ~CControlServer();



    BOOL Start(int nPort, CWnd* pNotify);

    void Stop();

    BOOL IsRunning() const { return m_bRunning != FALSE; }

    int  Port() const { return m_nPort; }

    int  ConnCount();



    BOOL Send(int nConnId, const CCtrlMsg& msg);

    BOOL SendAll(const CCtrlMsg& msg);



private:

    struct ConnCtx

    {

        CControlServer* pSrv;

        SOCKET          sock;

        int             id;

    };



    static unsigned __stdcall ListenProc(void* p);

    static unsigned __stdcall ConnProc(void* p);



    void ListenLoop();

    void ConnLoop(ConnCtx* pCtx);

    void Deliver(int nConnId, CCtrlMsg* pMsg);



    SOCKET            m_listen;

    int               m_nPort;

    volatile BOOL     m_bRunning;

    volatile BOOL     m_bStop;

    CWnd*             m_pNotify;

    HANDLE            m_hThread;

    CRITICAL_SECTION  m_cs;

    std::map<int, SOCKET> m_conns;

    int               m_nNextId;

};

