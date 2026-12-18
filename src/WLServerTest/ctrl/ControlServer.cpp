#include "stdafx.h"

#include <process.h>

#include "ControlServer.h"



CControlServer::CControlServer()

    : m_listen(INVALID_SOCKET)

    , m_nPort(CTRL_DEFAULT_PORT)

    , m_bRunning(FALSE)

    , m_bStop(FALSE)

    , m_pNotify(NULL)

    , m_hThread(NULL)

    , m_nNextId(0)

{

    ::InitializeCriticalSection(&m_cs);

}



CControlServer::~CControlServer()

{

    Stop();

    ::DeleteCriticalSection(&m_cs);

}



BOOL CControlServer::Start(int nPort, CWnd* pNotify)

{

    if (m_bRunning) return TRUE;



    WSADATA wsa;

    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0)

    {

        WriteError(_T("[ctrl] WSAStartup 失败"));

        return FALSE;

    }



    m_listen = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    if (m_listen == INVALID_SOCKET)

    {

        WriteError(_T("[ctrl] socket 创建失败"));

        return FALSE;

    }



    BOOL bReuse = TRUE;

    ::setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, (const char*)&bReuse, sizeof(bReuse));



    sockaddr_in addr = { 0 };

    addr.sin_family = AF_INET;

    addr.sin_addr.s_addr = INADDR_ANY;

    addr.sin_port = htons((u_short)nPort);



    if (::bind(m_listen, (sockaddr*)&addr, sizeof(addr)) != 0)

    {

        WriteError(_T("[ctrl] 端口绑定失败，端口可能被占用"));

        ::closesocket(m_listen);

        m_listen = INVALID_SOCKET;

        return FALSE;

    }

    if (::listen(m_listen, SOMAXCONN) != 0)

    {

        WriteError(_T("[ctrl] listen 失败"));

        ::closesocket(m_listen);

        m_listen = INVALID_SOCKET;

        return FALSE;

    }



    m_nPort    = nPort;

    m_pNotify  = pNotify;

    m_bStop    = FALSE;

    m_bRunning = TRUE;

    m_hThread  = (HANDLE)::_beginthreadex(NULL, 0, &CControlServer::ListenProc, this, 0, NULL);



    CString sLog;

    sLog.Format(_T("[ctrl] 被控端已监听 %d"), nPort);

    WriteInfo((TCHAR*)(LPCTSTR)sLog);

    return TRUE;

}



void CControlServer::Stop()

{

    if (!m_bRunning) return;



    m_bStop    = TRUE;

    m_bRunning = FALSE;



    if (m_listen != INVALID_SOCKET)

    {

        ::shutdown(m_listen, SD_BOTH);

        ::closesocket(m_listen);

        m_listen = INVALID_SOCKET;

    }



    ::EnterCriticalSection(&m_cs);

    for (std::map<int, SOCKET>::iterator it = m_conns.begin(); it != m_conns.end(); ++it)

    {

        ::shutdown(it->second, SD_BOTH);

        ::closesocket(it->second);

    }

    m_conns.clear();

    ::LeaveCriticalSection(&m_cs);



    if (m_hThread)

    {

        ::WaitForSingleObject(m_hThread, 3000);

        ::CloseHandle(m_hThread);

        m_hThread = NULL;

    }

    WriteInfo(_T("[ctrl] 被控端已停止"));

}



int CControlServer::ConnCount()

{

    ::EnterCriticalSection(&m_cs);

    int n = (int)m_conns.size();

    ::LeaveCriticalSection(&m_cs);

    return n;

}



unsigned __stdcall CControlServer::ListenProc(void* p)

{

    ((CControlServer*)p)->ListenLoop();

    return 0;

}



unsigned __stdcall CControlServer::ConnProc(void* p)

{

    ConnCtx* pCtx = (ConnCtx*)p;

    pCtx->pSrv->ConnLoop(pCtx);

    return 0;

}



void CControlServer::ListenLoop()

{

    while (!m_bStop)

    {

        sockaddr_in addr = { 0 };

        int nLen = sizeof(addr);

        SOCKET s = ::accept(m_listen, (sockaddr*)&addr, &nLen);

        if (s == INVALID_SOCKET)

        {

            if (m_bStop) break;

            ::Sleep(50);

            continue;

        }



        int nId = ::InterlockedIncrement((LONG*)&m_nNextId);

        ::EnterCriticalSection(&m_cs);

        m_conns[nId] = s;

        ::LeaveCriticalSection(&m_cs);



        ConnCtx* pCtx = new ConnCtx;

        pCtx->pSrv  = this;

        pCtx->sock  = s;

        pCtx->id    = nId;

        ::CloseHandle((HANDLE)::_beginthreadex(NULL, 0, &CControlServer::ConnProc, pCtx, 0, NULL));

    }

}



void CControlServer::ConnLoop(ConnCtx* pCtx)

{

    char buf[4096];

    std::string acc;



    while (!m_bStop)

    {

        int n = ::recv(pCtx->sock, buf, sizeof(buf), 0);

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

            if (CCtrlMsg::Parse(csLine, *pMsg)) Deliver(pCtx->id, pMsg);

            else delete pMsg;

        }

    }



    ::EnterCriticalSection(&m_cs);

    m_conns.erase(pCtx->id);

    ::LeaveCriticalSection(&m_cs);

    ::closesocket(pCtx->sock);



    CCtrlMsg* pBye = new CCtrlMsg();

    pBye->m_type = _T("__disconnected");

    pBye->SetInt(_T("conn"), pCtx->id);

    Deliver(pCtx->id, pBye);



    delete pCtx;

}



void CControlServer::Deliver(int nConnId, CCtrlMsg* pMsg)

{

    if (m_pNotify && m_pNotify->GetSafeHwnd())

    {

        m_pNotify->PostMessage(WM_AGENT_MSG, (WPARAM)nConnId, (LPARAM)pMsg);

        return;

    }



    CString sLog;

    sLog.Format(_T("[ctrl][conn %d] %s"), nConnId, (LPCTSTR)pMsg->Build());

    WriteInfo((TCHAR*)(LPCTSTR)sLog);

    delete pMsg;

}



BOOL CControlServer::Send(int nConnId, const CCtrlMsg& msg)

{

    std::string payload = CtrlCodec::ToUtf8(msg.Build());

    payload += "\n";



    BOOL bOk = FALSE;

    ::EnterCriticalSection(&m_cs);

    std::map<int, SOCKET>::iterator it = m_conns.find(nConnId);

    if (it != m_conns.end())

    {

        int nSent = ::send(it->second, payload.c_str(), (int)payload.size(), 0);

        bOk = (nSent == (int)payload.size());

    }

    ::LeaveCriticalSection(&m_cs);

    return bOk;

}



BOOL CControlServer::SendAll(const CCtrlMsg& msg)

{

    std::vector<int> ids;

    ::EnterCriticalSection(&m_cs);

    for (std::map<int, SOCKET>::iterator it = m_conns.begin(); it != m_conns.end(); ++it)

        ids.push_back(it->first);

    ::LeaveCriticalSection(&m_cs);



    BOOL bAll = !ids.empty();

    for (size_t i = 0; i < ids.size(); ++i)

        if (!Send(ids[i], msg)) bAll = FALSE;

    return bAll;

}

