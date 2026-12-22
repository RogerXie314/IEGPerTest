#include "stdafx.h"
#include <ws2tcpip.h>

#include <process.h>

#include "ControlClient.h"



CControlClient::CControlClient()

    : m_sock(INVALID_SOCKET)

    , m_pNotify(NULL)

    , m_bStop(FALSE)

    , m_hThread(NULL)

{

    ::InitializeCriticalSection(&m_cs);

}



CControlClient::~CControlClient()

{

    Disconnect();

    ::DeleteCriticalSection(&m_cs);

}



BOOL CControlClient::Connect(LPCTSTR pszIp, int nPort, CWnd* pNotify, int nTimeoutMs)

{

    Disconnect();



    WSADATA wsa;

    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return FALSE;



    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    if (s == INVALID_SOCKET) return FALSE;



    sockaddr_in addr = { 0 };

    addr.sin_family = AF_INET;

    addr.sin_port   = htons((u_short)nPort);

    {
        std::string sIp = CtrlCodec::ToUtf8(CString(pszIp));
        ::InetPtonA(AF_INET, sIp.c_str(), &addr.sin_addr);
    }



    u_long nNonBlock = 1;

    ::ioctlsocket(s, FIONBIO, &nNonBlock);



    int nRet = ::connect(s, (sockaddr*)&addr, sizeof(addr));

    if (nRet != 0)

    {

        fd_set wset, eset;

        FD_ZERO(&wset); FD_SET(s, &wset);

        FD_ZERO(&eset); FD_SET(s, &eset);

        timeval tv = { nTimeoutMs / 1000, (nTimeoutMs % 1000) * 1000 };

        nRet = ::select(0, NULL, &wset, &eset, &tv);

        if (nRet <= 0)

        {

            ::closesocket(s);

            return FALSE;

        }

    }



    nNonBlock = 0;

    ::ioctlsocket(s, FIONBIO, &nNonBlock);



    m_sock    = s;

    m_pNotify = pNotify;

    m_bStop   = FALSE;

    m_peer.Format(_T("%s:%d"), pszIp, nPort);

    m_hThread = (HANDLE)::_beginthreadex(NULL, 0, &CControlClient::RecvProc, this, 0, NULL);



    CCtrlMsg hello;

    hello.m_type = _T("hello");

    hello.Set(_T("role"), _T("ctrl"));

    hello.Set(_T("host"), _T("ctrl"));

    hello.SetInt(_T("version"), 1);

    Send(hello);



    CString sLog;

    sLog.Format(_T("[ctrl] 已连接 %s"), (LPCTSTR)m_peer);

    WriteInfo((TCHAR*)(LPCTSTR)sLog);

    return TRUE;

}



void CControlClient::Disconnect()

{

    m_bStop = TRUE;

    if (m_sock != INVALID_SOCKET)

    {

        ::shutdown(m_sock, SD_BOTH);

        ::closesocket(m_sock);

        m_sock = INVALID_SOCKET;

    }

    if (m_hThread)

    {

        ::WaitForSingleObject(m_hThread, 2000);

        ::CloseHandle(m_hThread);

        m_hThread = NULL;

    }

}



BOOL CControlClient::Send(const CCtrlMsg& msg)

{

    if (m_sock == INVALID_SOCKET) return FALSE;

    std::string payload = CtrlCodec::ToUtf8(msg.Build());

    payload += "\n";



    ::EnterCriticalSection(&m_cs);

    int nSent = ::send(m_sock, payload.c_str(), (int)payload.size(), 0);

    ::LeaveCriticalSection(&m_cs);

    return nSent == (int)payload.size();

}



unsigned __stdcall CControlClient::RecvProc(void* p)

{

    ((CControlClient*)p)->RecvLoop();

    return 0;

}



void CControlClient::RecvLoop()

{

    char buf[4096];

    std::string acc;



    while (!m_bStop)

    {

        int n = ::recv(m_sock, buf, sizeof(buf), 0);

        if (n <= 0) break;



        acc.append(buf, (size_t)n);

        size_t pos;

        while ((pos = acc.find('\n')) != std::string::npos)

        {

            std::string line = acc.substr(0, pos);

            acc.erase(0, pos + 1);

            if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);

            if (line.empty()) continue;



            CCtrlMsg* pMsg = new CCtrlMsg();

            CString csLine = CtrlCodec::FromUtf8(line.c_str(), (int)line.size());

            if (CCtrlMsg::Parse(csLine, *pMsg)) Deliver(pMsg);

            else delete pMsg;

        }

    }



    if (m_sock != INVALID_SOCKET)
    {
        ::shutdown(m_sock, SD_BOTH);
        ::closesocket(m_sock);
        m_sock = INVALID_SOCKET;   // 让 IsConnected() 立即为假，主控才能重连
    }

    CCtrlMsg* pBye = new CCtrlMsg();

    pBye->m_type = _T("__disconnected");

    Deliver(pBye);

}



void CControlClient::Deliver(CCtrlMsg* pMsg)

{

    if (m_pNotify && m_pNotify->GetSafeHwnd())

    {

        m_pNotify->PostMessage(WM_CTRL_MSG, (WPARAM)this, (LPARAM)pMsg);

        return;

    }



    CString sLog;

    sLog.Format(_T("[ctrl] 收到 %s"), (LPCTSTR)pMsg->Build());

    WriteInfo((TCHAR*)(LPCTSTR)sLog);

    delete pMsg;

}

