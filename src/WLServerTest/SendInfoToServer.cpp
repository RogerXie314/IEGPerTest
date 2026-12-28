#include "StdAfx.h"
#include "SendInfoToServer.h"

extern volatile LONG64 g_nHbSent64;
extern volatile LONG64 g_nHbAck64;
volatile LONG64 g_nPolicyInstr64    = 0;   // policy instructions parsed (TD-005)
volatile LONG64 g_nPolicyExecOk64   = 0;   // exec-result ack ok
volatile LONG64 g_nPolicyExecFail64 = 0;   // exec-result ack fail

// Global debug toggle
BOOL g_bEnableDebugOutput = FALSE;

// Helper: conditionally output debug string based on global toggle
static inline void DbgOutA(const char* psz) {
    if (g_bEnableDebugOutput) OutputDebugStringA(psz);
}


#include "wlServertest.h"


#include "../WLCData/WLSecModLogProcess.h"
#include "../include/WLUtilities/WLJsonParse.h"
#include "../include/WLUtilities/base64.h"
#include "../include/WLUtilities/StrUtil.h"
#include "../include/CmdWord/WLCmdWordDef.h"
//#include "../include/WLNetComm/HttpClient.h"
#include "../include/format/installcommon.h"
#include "../include/format/commurl.h"
#include "../include/format/license.h"
#include "../include/WLProtocal/Protocal.h"
#include "../common/WLNetCommApi.h"
#include "../WLNetComm/HttpClient.h"
#include "SimulateJson.h"
#include "../include/WLUtilities/WinUtils.h"
#include <cstdio>
#include <cstring>
#include <wchar.h>

extern BOOL g_bSamePath;

// C+: HTTP failure / key-interface response evidence -> <module dir>\logs\http_fail.log
// NOTE: src/common is gitignored/untracked; wrappers live here (tracked) as free functions.
namespace {
struct HttpLogCs { CRITICAL_SECTION cs; HttpLogCs(){ ::InitializeCriticalSection(&cs); } ~HttpLogCs(){ ::DeleteCriticalSection(&cs); } };
HttpLogCs g_csHttpLog;
void LogHttpLineW(LPCWSTR url, LPCSTR body, const char* tag)
{
	::EnterCriticalSection(&g_csHttpLog.cs);
	WCHAR mod[MAX_PATH] = {0};
	::GetModuleFileNameW(NULL, mod, MAX_PATH);
	WCHAR* pSlash = wcsrchr(mod, L'\\');
	if (pSlash) *pSlash = 0;
	WCHAR dir[MAX_PATH] = {0};
	swprintf_s(dir, L"%s\\logs", mod);
	::CreateDirectoryW(dir, NULL);
	WCHAR file[MAX_PATH] = {0};
	swprintf_s(file, L"%s\\http_fail.log", dir);
	WIN32_FILE_ATTRIBUTE_DATA fad;
	if (::GetFileAttributesExW(file, GetFileExInfoStandard, &fad))
	{
		ULARGE_INTEGER sz; sz.LowPart = fad.nFileSizeLow; sz.HighPart = fad.nFileSizeHigh;
		if (sz.QuadPart > 2ULL*1024*1024)
		{
			WCHAR oldf[MAX_PATH] = {0}; swprintf_s(oldf, L"%s\\http_fail.log.1", dir);
			::DeleteFileW(oldf); ::MoveFileW(file, oldf);
		}
	}
	SYSTEMTIME st; ::GetLocalTime(&st);
	char u8[1024] = {0};
	if (url) ::WideCharToMultiByte(CP_UTF8, 0, url, -1, u8, sizeof(u8)-1, NULL, NULL);
	char snip[520] = {0};
	if (body)
	{
		strncpy_s(snip, body, 511);
		for (int i=0; snip[i]; ++i) if (snip[i]=='\r'||snip[i]=='\n'||snip[i]=='\t') snip[i]=' ';
	}
	FILE* f = NULL; _wfopen_s(&f, file, L"a, ccs=UTF-8");
	if (f)
	{
		fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d | %s | %s | %s\n",
			st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, tag ? tag : "-", u8, snip);
		fclose(f);
	}
	::LeaveCriticalSection(&g_csHttpLog.cs);
}
}
static BOOL PostLoggedApi(CWLNetCommApi* api, LPCWSTR url, LPCSTR body, LPSTR* resp)
{
	BOOL b = (api && api->pdoPost) ? api->pdoPost(url, body, resp) : FALSE;
	if (!b) LogHttpLineW(url, (resp && *resp) ? *resp : body, "FAIL");
	else if (url && (wcsstr(url, L"clientScanStatus") || wcsstr(url, L"trustZoneCfg") || wcsstr(url, L"clientSycRegExpRule") || wcsstr(url, L"hotplugDevLog")))
		LogHttpLineW(url, (resp && *resp) ? *resp : "", "BIZ");
	return b;
}
static BOOL PostLogged(LPCWSTR url, LPCSTR body, LPSTR* resp)
{
	return PostLoggedApi(CWLNetCommApi::instance(), url, body, resp);
}
static BOOL HeartBeatLogged(LPCWSTR url, LPCSTR body, LPSTR* resp)
{
	CWLNetCommApi* api = CWLNetCommApi::instance();
	BOOL b = (api && api->pdoHeartBeat) ? api->pdoHeartBeat(url, body, resp) : FALSE;
	if (!b) LogHttpLineW(url, (resp && *resp) ? *resp : body, "HBFAIL");
	return b;
}

// Helper: inject "ComputerIP":"xxx", right after "CMDContent":{ in threat log JSON
static std::string InjectComputerIP(const std::string& sJson, const CString& csClientIP)
{
    if (sJson.empty() || csClientIP.IsEmpty())
        return sJson;

    const char* szMarker = "\"CMDContent\":{";
    size_t pos = sJson.find(szMarker);
    if (pos == std::string::npos)
    {
        DbgOutA("=== [DEBUG] InjectComputerIP: marker NOT FOUND in JSON ===\n");
        return sJson;
    }

    pos += strlen(szMarker);  // right after the opening {

    CT2A ipBuf(csClientIP);
    char szInject[256];
    sprintf_s(szInject, sizeof(szInject), "\"ComputerIP\":\"%s\",", (const char*)ipBuf);

    char szDbg[512];
    sprintf_s(szDbg, sizeof(szDbg), "=== [DEBUG] InjectComputerIP: injected \"ComputerIP\":\"%s\" at offset %zu ===\n", (const char*)ipBuf, pos);
    DbgOutA(szDbg);

    std::string sOut = sJson;
    sOut.insert(pos, szInject);
    return sOut;
}

CSendInfoToServer::CSendInfoToServer(void)
{
}
CSendInfoToServer::CSendInfoToServer(CString strServerIP, CString strServerPort,CString strIdPre) : m_strServerIP(strServerIP),m_strServerPort(strServerPort),m_strIdPre(strIdPre)
{
	m_ComputerID=_T("UnKnown");
	m_Domain=_T("UnKnown");
	m_ClientLanguage=_T("UnKnown");
	m_WindowsOSVersion=_T("UnKnown");
}
CSendInfoToServer::~CSendInfoToServer(void)
{
} 

void CSendInfoToServer::InitParm(CString sComputerID,CString sDomain,CString sClientLanguage,CString sWindowsVersion)
{
	m_ComputerID=sComputerID;
	m_Domain=sDomain;
	m_ClientLanguage=sClientLanguage;
	m_WindowsOSVersion=sWindowsVersion;
}

wchar_t*  CSendInfoToServer::char2wchar(const char* cchar) 
{     
	wchar_t* m_wchar;

	int len = MultiByteToWideChar( CP_ACP ,0,cchar ,strlen( cchar), NULL,0);     

	m_wchar = new wchar_t[len+1];


	MultiByteToWideChar( CP_ACP ,0,cchar,strlen( cchar),m_wchar,len);     


	m_wchar[len]= '\0' ;

	return m_wchar; 
}
char* CSendInfoToServer::wchar2char(const wchar_t* wchar )
{
	char* m_char;    
	int len= WideCharToMultiByte( CP_ACP ,0,wchar ,wcslen( wchar ), NULL,0, NULL ,NULL );    
	m_char= new char[len+1];     
	WideCharToMultiByte( CP_ACP ,0,wchar ,wcslen( wchar ),m_char,len, NULL ,NULL );     
	m_char[len]= '\0';     

	return m_char; 
}

BOOL CSendInfoToServer::CreateConnection(SOCKET& sockClient,CString strServerIP,const CString strServerPort)
{
	if(sockClient!=INVALID_SOCKET)
	{
		CloseConnection(sockClient);
	}
	sockClient = socket(AF_INET, SOCK_STREAM, 0);
	if(sockClient == INVALID_SOCKET)
	{
		WriteError(_T("socket() called failed!"));
		return -1;
	}
	unsigned long ul = 1;


	SOCKADDR_IN addrServer;

	addrServer.sin_addr.S_un.S_addr = inet_addr(wchar2char(strServerIP.GetBuffer()));
	addrServer.sin_family = AF_INET;
	addrServer.sin_port = htons(_ttoi(strServerPort));
	int nRes=-1;

	ioctlsocket(sockClient, FIONBIO, &ul);

	nRes = connect(sockClient, (SOCKADDR*)&addrServer, sizeof(SOCKADDR));
	if (nRes == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)//WSAETIMEDOUT
	{

		timeval tm;
		fd_set WriteSet;
		fd_set ExceptSet;
		tm.tv_sec = 2;   //??????
		tm.tv_usec = 0;
		int error = -1;
		int len = sizeof(error);

		FD_ZERO(&WriteSet);
		FD_SET(sockClient, &WriteSet);

		FD_ZERO(&ExceptSet);
		FD_SET(sockClient, &ExceptSet);

		nRes = select(0, NULL, &WriteSet,  &ExceptSet, &tm);
		if(  nRes == SOCKET_ERROR)
		{
			//fail
			WriteError(_T("select fail, ip=%S, port=%d, errno=%d"),
				strServerIP.GetBuffer(), _ttoi(strServerPort), WSAGetLastError());
			return nRes;
		}

		if (nRes == 0)
		{
			//time out
			WriteError(_T("connect timeout, ip=%S, port=%d"),
				strServerIP.GetBuffer(), _ttoi(strServerPort));
			return nRes;
		}

		if (FD_ISSET(sockClient, &ExceptSet))
		{
			WriteError(_T("socket  in ExceptSet"));

			nRes = getsockopt(sockClient, SOL_SOCKET, SO_ERROR, (char *)&error, &len);

			if (nRes == SOCKET_ERROR)
			{
				WriteError(_T("getsockopt fail, err=%d"), WSAGetLastError());

			}
			else
			{
				WriteError(_T("  sock err=%d"), error);
			}
			return nRes;

		}

		if (FD_ISSET(sockClient, &WriteSet))
		{
			//WriteInfo(_T("sock in WriteSet"));
		}
		else
		{
			WriteError(_T("sock not in WriteSet"));
			return nRes;
		}

	}

	int Res = ioctlsocket(sockClient, FIONBIO, (unsigned long*)&ul);

	if(Res == SOCKET_ERROR)
	{
		WriteError(_T("ioctlsocket  FIONBIO 2 fail, ip=%S, port=%d, errno=%d"),strServerIP.GetBuffer(0), _ttoi(strServerPort), WSAGetLastError());
		return Res;
	}

	nRes=true;

	return nRes;
}

void CSendInfoToServer::sendScanStatus(LPTSTR lpGuid, DWORD dwScanStatus)
{
	WCHAR 		TimeBuf[20] = {0};
	WCHAR 		url[100]    = {0};
	wstring 	wsTime;
	SYSTEMTIME 	time;

	GetLocalTime(&time);
	_snwprintf_s(TimeBuf, sizeof(TimeBuf),_TRUNCATE, _T("%04d-%02d-%02d %02d:%02d:%02d"),time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond	);
	wsTime = TimeBuf;

	_snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SCANSTATUS, m_strServerIP, _ttoi(m_strServerPort));

	CWLJsonParse json;
	char *retData = NULL;

	std::string sJson = json.ScanStatus_GetJson(lpGuid, 200, DATA_TO_SERVER_SCANSTATUS, dwScanStatus, 0, 0, wsTime.c_str());
	WriteInfo(_T("Send WL_SOLIDIFY_STATUS:%d, sJson:%s"), dwScanStatus, json.UTF8ToUnicode(sJson).c_str());
	if (PostLogged(url, sJson.c_str(), &retData))
	{
		if (NULL == retData)
		{
			WriteError(_T("send succ and retdata is null"));
		}
		else
		{
			Json::Reader	reader;
			Json::Value 	root;

			WriteInfo(_T("send succ and retdata is not null, retDat=%S"), retData);

			CWLNetCommApi::instance()->pdoDelete((void**)&retData);
			retData = NULL;
		}
	}
}

//1.HB:????????SendData
BOOL CSendInfoToServer::SendData(SOCKET sockSend, const char* pSendBuff, unsigned int nSendLen,int cmdID)//1.hb  
{
	BOOL bRes = FALSE;
	CProtocal protocal;
	char *pProtocalData = NULL;
	unsigned int nProtocalLen = 0;
	tstring strErr;
	int nSendCount = 0;


	//Э?????
	if (!protocal.GetPortocal(pSendBuff, nSendLen, cmdID, pProtocalData, nProtocalLen, &strErr))
	{
		WriteError(_T("GetPortocal fail, errinfo=%s"), strErr.c_str());
		bRes = TRUE;
		goto END;
	}

	char* sSendBuf = pProtocalData;


	if (!sSendBuf || nProtocalLen <= 0)
	{
		WriteError(_T("invalid param, pSendBuff=%x, nSendLen=%d"), sSendBuf, nSendLen);
		goto END;
	}

	//???????
	while(nProtocalLen - nSendCount > 0)
	{
		int nMax = 1024;
		int nSendMax = (nProtocalLen - nSendCount) > nMax ? nMax : (nProtocalLen - nSendCount);

		int nRet = send(sockSend, sSendBuf + nSendCount, nSendMax, 0);
		if (SOCKET_ERROR == nRet)
		{
			WriteError(_T("send fail, errno=%d"), WSAGetLastError());
			goto END;
		}

		nSendCount += nRet;
	}
	//WriteInfo(_T("nProtocalLen=%d  nSendCount=%d"),nProtocalLen, nSendCount);
	/*FILE *fp=fopen("c:\\new1.bin","rb");
	if (fp)
	{
	int iwrite = fwrite(sbuf,nSendCount,1024,fp);
	fclose(fp);
	}*/
	bRes = TRUE;
END:

	if (sSendBuf != NULL)
	{
		delete [] sSendBuf;
	}
	return bRes;
}

//2.ThreatLog 5??:????SendData
BOOL CSendInfoToServer::SendData_OnlyCompress(SOCKET sockSend, const char* pSendBuff, unsigned int nSendLen,int cmdID, DWORD dwDeviceID)
{
	BOOL bRes = FALSE;
	CProtocal protocal;
	// [V6.5.1] 注释掉 per-client devid 注入，避免心跳(devid=0)与日志(devid=per_client)不一致
	// if (dwDeviceID != 0) protocal.SetDeviceID(dwDeviceID);
	char *pProtocalData = NULL;
	unsigned int nProtocalLen = 0;
	tstring strErr;
	int nSendCount = 0;


	//Э?????
	if (!protocal.GetPortocal(pSendBuff, nSendLen, cmdID, em_portocal_compress_zlib, em_portocal_encrypt_none, pProtocalData, nProtocalLen, &strErr))
	{
		WriteError(_T("GetPortocal fail, errinfo=%s"), strErr.c_str());
		bRes = TRUE;
		goto END;
	}

	char* sSendBuf = pProtocalData;


	if (!sSendBuf || nProtocalLen <= 0)
	{
		WriteError(_T("invalid param, pSendBuff=%x, nSendLen=%d"), sSendBuf, nSendLen);
		goto END;
	}

	//???????
	while(nProtocalLen - nSendCount > 0)
	{
		int nMax = 1024;
		int nSendMax = (nProtocalLen - nSendCount) > nMax ? nMax : (nProtocalLen - nSendCount);

		int nRet = send(sockSend, sSendBuf + nSendCount, nSendMax, 0);
		if (SOCKET_ERROR == nRet)
		{
			WriteError(_T("send fail, errno=%d"), WSAGetLastError());
			goto END;
		}

		nSendCount += nRet;
	}
	//WriteInfo(_T("nProtocalLen=%d  nSendCount=%d"),nProtocalLen, nSendCount);
	/*FILE *fp=fopen("c:\\new1.bin","rb");
	if (fp)
	{
	int iwrite = fwrite(sbuf,nSendCount,1024,fp);
	fclose(fp);
	}*/
	bRes = TRUE;
END:

	if (sSendBuf != NULL)
	{
		delete [] sSendBuf;
	}
	return bRes;
}



char* CSendInfoToServer::RecvSockData(SOCKET sockRecv, unsigned int &nSrcLen, unsigned int &dwCmdID)//CNC
{
	BOOL bRes = TRUE;
	CProtocal protocal;
	int nHeaderLen = sizeof(WL_PORTOCAL_HEAD);
	int nBodyLen = 0;
	char *saBufHeader=new char[nHeaderLen];
	char *saBufBody=NULL;
	char *saProtocalBuf=NULL;
	char *pSrcData = NULL;
	//unsigned int nSrcLen = 0;
	tstring StrErr;
	BOOL bExit = FALSE;

	if (sockRecv == INVALID_SOCKET)
	{
		WriteError(_T(" invalid sock"));
		goto END;
	}

	//??????
	if (!RecvData(sockRecv, saBufHeader, nHeaderLen))
	{
		WriteError(_T("Recv  header fail,  nHeaderLen=%d"), nHeaderLen);
		goto END;
	}

	//У?????
	if (!protocal.IsValidHeader(saBufHeader, nHeaderLen))
	{
		WriteError(_T("invalid protocal header, buf[0]=%C, buf[1]=%C"), saBufHeader, saBufHeader+1);
		goto END;
	}

	//???????
	if (!protocal.GetProtacalBodyLen(saBufHeader, nHeaderLen, nBodyLen))
	{
		WriteError(_T("GetProtacalBodyLen fail,  nHeaderLen=%d"), nHeaderLen);
		goto END;
	}

	//???????
	if (!protocal.GetProtacalCmd(saBufHeader, nHeaderLen, dwCmdID))
	{
		WriteError(_T("GetProtacalBodyLen fail,  nHeaderLen=%d"), nHeaderLen);
		goto END;
	}

	//???????
	if (nBodyLen <= 0)
	{
		WriteError(_T("invalid nBodyLen=%d"), nBodyLen);
		goto END;
	}

	saBufBody=new char[nBodyLen];
	if (!RecvData(sockRecv, saBufBody, nBodyLen))
	{
		WriteError(_T("Recv  body fail, nBodyLen=%d"), nBodyLen);
		goto END;
	}

	saProtocalBuf=new char[nHeaderLen + nBodyLen];
	memcpy(saProtocalBuf, saBufHeader, nHeaderLen);
	memcpy(saProtocalBuf + nHeaderLen, saBufBody, nBodyLen);

	//????????
	if (!protocal.ParsePortocal(saProtocalBuf, nHeaderLen + nBodyLen, pSrcData, nSrcLen,  &StrErr))
	{
		WriteError(_T("ParsePortocal fail, errinfo=%s"), StrErr.c_str());
		goto END;
	}


	//saProtocalBuf.reset(pSrcData);

	bRes = FALSE;

END:
	if (saBufHeader!=NULL)
	{
		delete saBufHeader;
		saBufHeader = NULL;
	}

	if (saBufBody!=NULL)
	{
		delete saBufHeader;
		saBufHeader = NULL;
	}

	if (saProtocalBuf!=NULL)
	{
		delete saBufHeader;
		saBufHeader = NULL;
	}

	return pSrcData;
}

BOOL CSendInfoToServer::RecvData(SOCKET sockRecv, char *pRecvBuff, int nRecvLen)//WL_PORTOCAL_HEAD 
{
	BOOL bRes = FALSE;
	int nRecvCount = 0;
	int nRet = 0;
	int nRecvMax = 0;
	char RecvBufTemp[1024] = {0};

	if (!pRecvBuff || nRecvLen <= 0)
	{
		WriteError(_T("invalid param, pRecvBuff=%x, nRecvLen=%d"), pRecvBuff, nRecvLen);
		goto END;
	}

	int iRecvTryCount=0;

	while(nRecvLen - nRecvCount > 0)
	{
		nRecvMax = ((nRecvLen - nRecvCount) > sizeof(RecvBufTemp)) ?  sizeof(RecvBufTemp) : (nRecvLen - nRecvCount);

		nRet = recv(sockRecv, RecvBufTemp, nRecvMax, 0);
		if (nRet == SOCKET_ERROR)
		{
			int iErr = WSAGetLastError();

			iRecvTryCount++;
			Sleep(20);
		}
		else if (nRet == 0)
		{
			int iErr = WSAGetLastError();

			iRecvTryCount++;
			Sleep(20);
		}
		else
		{
			memcpy(pRecvBuff + nRecvCount, RecvBufTemp, nRet);
			nRecvCount += nRet;
			iRecvTryCount=0;
		}

		if(iRecvTryCount>100)//???????100??
		{
			goto END;
		}
	}


	bRes = TRUE;
END:
	return bRes;
}

UINT CSendInfoToServer::RecvData(_Out_ char *pData, _In_ SOCKET sockRecv, _In_ UINT nDataLen)
{
	wstring strFormat = _T("");
	UINT uiRet = NO_ERROR;

	DWORD dwRecvLen = 0;
	DWORD dwResult = 0;
	DWORD dwRecvMaxLen = 0;
	DWORD dwRecvTimes = 0;
	char RecvBufTemp[1024] = {0};

	if (!pData || (nDataLen <= 0))
	{
		WriteError(_T("invalid param!"));
		uiRet = WSAGetLastError();
		goto END;
	}

	while (nDataLen - dwRecvLen > 0)
	{
		dwRecvMaxLen = ((nDataLen - dwRecvLen) > sizeof(RecvBufTemp)) ?  sizeof(RecvBufTemp) : (nDataLen - dwRecvLen);

		dwResult = recv(sockRecv, RecvBufTemp, dwRecvMaxLen, 0);
		if ((dwResult == SOCKET_ERROR) || (dwResult == 0)) 
		{
			dwRecvTimes++;
			Sleep(20);
		}
		else
		{
			memcpy(pData + dwRecvLen, RecvBufTemp, dwResult);
			dwRecvLen += dwResult;
			dwRecvTimes=0;
		}
		if (dwRecvTimes > 10)
		{
			WriteError(_T("Recv TimeOut!"));
			uiRet = -1;
			goto END;
		}
	}

END:

	return uiRet;
}

BOOL CSendInfoToServer::CloseConnection(SOCKET sockClose)
{

	if (sockClose != INVALID_SOCKET)
	{
		/*if (SOCKET_ERROR == shutdown(sockClose, SD_BOTH))
		{
		WriteError(_T("shutdown fail, errno=%d"), WSAGetLastError());
		}*/

		closesocket(sockClose);
		sockClose = INVALID_SOCKET;
	}
	return TRUE;
}

BOOL CSendInfoToServer::RegisterClientToServer(CString szComputerID, CString szClientID,CString szComputerIP, CString szVersion, CString szOS, DWORD* pdwOutDevID)
{
	// v5.2: WLNetComm.dll ??????????
	CWLNetCommApi* pNetApi = CWLNetCommApi::instance();
	if (!pNetApi || !pNetApi->pEnableTLSv1 || !pNetApi->pdoPost)
	{
		WriteError(_T("WLNetComm.dll δ?????????λ??????????????? WLNetComm.dll ???? exe ???"));
		return FALSE;
	}
	BOOL bResult = FALSE;

	CString str_URL;
	str_URL.Format(URL_CLIENT_INSTALL, m_strServerIP, _ttoi(m_strServerPort));
	//???氲?URL
	tstring m_wsURL_CLIENT_INSTALL = str_URL;

	str_URL.Format(URL_RESULT, m_strServerIP, _ttoi(m_strServerPort));
	tstring m_wsURL_CLIENT_INSTALL_END = str_URL;

	CWLJsonParse m_json;

	std::wstring sUserName=_T("User_Test_");
	CString sCount=szClientID.Right(4);
	sUserName+=sCount.GetBuffer();

	std::wstring sCupID=szClientID.GetBuffer();
	std::wstring wsComputerID = szComputerID.GetBuffer();

	std::wstring sCupName= m_strIdPre.GetBuffer();  
	sCupName+=sCount.GetBuffer();

	// FALSE - ????64λ???? FALSE - ???????????? TRUE - ??IEG???????SRS??
	std::string sData = m_json.SetUp_GetJson(wsComputerID, sUserName, 0x01, CMD_CLIENT_REGISTRY, sCupName, szComputerIP.GetBuffer(), _T("00-00-00-00-00-00"), (LPCTSTR)szOS, FALSE, FALSE, FALSE, TRUE, (LPCTSTR)szVersion);

	CString stMsg;
	stMsg.Format(_T("Register . IP=%s, data= %S"), m_strServerIP.GetBuffer(), (sData.c_str()));
	WriteInfo(stMsg.GetBuffer());

	char *pResult = NULL;

	//AfxMessageBox(m_wsUrlClientSetup.c_str());
	CWLNetCommApi::instance()->pEnableTLSv1();//added by lzq:???????λ?????WLNetComm.dll

	if ( !PostLogged(m_wsURL_CLIENT_INSTALL.c_str(), (LPSTR)sData.c_str(), &pResult))
	{
		CString strMsg;
		strMsg.Format(_T("doPost ERROR. URL=%s, sData= %S"), m_wsURL_CLIENT_INSTALL.c_str(), sData.c_str());
		//AfxMessageBox(strMsg);
		return FALSE;
	}	

	std::string sJson = "";
	if(  !pResult)
	{  
		CString strMsg;
		strMsg.Format(_T("doPost OK, pResult = null;"));
		//AfxMessageBox(strMsg);

		return FALSE;
	}
	else
	{
		sJson = pResult;
	}

	if( sJson.length() == 0)
	{
		CString strMsg;
		strMsg.Format(_T("doPost OK, sJson.length() = 0"));
		//AfxMessageBox(strMsg);

		return FALSE;
	}

	//????JSON
	int nErrorCode = 0;
	std::wstring wsMsg;
	if( !m_json.Setup_CheckResultByJson(sJson, nErrorCode, wsMsg))
	{
		CString strMsg;
		CWLJsonParse WLJsonParse;

		// ?????????д?????
		wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
		stMsg.Format(_T("doPost Error, Json = %s"),wJson.c_str() );
		WriteInfo(stMsg.GetBuffer());

		// ??????????????MessageBox
		int MsgPos = wJson.find(_T("MESSAGE"));
		int RstPos = wJson.find(_T("RESULT"));
		wstring WMsg = wJson.substr(MsgPos+10, RstPos-MsgPos-12);
		strMsg.Format(_T("doPost OK, Setup_CheckResultByJson =FALSE, nErrorCode = %d, reseaon:%s"), nErrorCode,WMsg.c_str());
		//AfxMessageBox(strMsg);
		return FALSE;
	}
	stMsg.Format(_T("doPost OK, Json = %S"), (sJson.c_str()));
	WriteInfo(stMsg.GetBuffer());

	// 从注册响应中提取 devid，写入协议头静态变量，解决心跳报文中 nDeviceID 一直为 0 的问题
	Json::Reader devReader;
	Json::Value devRoot;
	if (devReader.parse(sJson, devRoot) && devRoot.isArray() && devRoot.size() > 0)
	{
		Json::Value& cmdContent = devRoot[0]["CMDContent"];
		if (cmdContent.isMember("devid") && cmdContent["devid"].isInt())
		{
			DWORD dwDevID = cmdContent["devid"].asUInt();
			// [V6.5.1] 注释掉 SetUniqueID，避免静态变量竞态导致所有连接心跳 devid 被最后一个注册线程覆盖
			// CProtocal::SetUniqueID(dwDevID);
			if (pdwOutDevID) *pdwOutDevID = dwDevID;

			CString strTmp;
			strTmp.Format(_T("devid extracted from setup response: %u"), dwDevID);
			WriteInfo(strTmp.GetBuffer());
		}
	}

	CWLNetCommApi::instance()->pdoDelete((void**)&pResult);

	std::string sData1 = m_json.Setup_GetJsonInstallEnd(szClientID.GetBuffer(),szClientID.GetBuffer(), 1, 1, 0);
	//MessageBoxA(NULL, sData.c_str(), "sData=", MB_OK);

	//AfxMessageBox(m_wsUrlClientSetup.c_str());
	if ( ! PostLogged(m_wsURL_CLIENT_INSTALL_END.c_str(), (LPSTR)sData1.c_str(), &pResult))
	{
		CString strMsg;
		strMsg.Format(_T("Setup_InstallEnd URL=%s, sData= %S"), m_wsURL_CLIENT_INSTALL_END.c_str(), sData1.c_str());
		//AfxMessageBox(strMsg);
		return FALSE;
	}	


	bResult =  TRUE;

	return bResult;

}

//
/*
// ??????????????в?????????????????????????192.168.7.254 8441  JinGe
BOOL CSendInfoToServer::SendDetectLogTCP(client& pCurClient, SOCKET sockSend, std::wstring& strJson)
{
if(!SendData(sockSend, strJson.c_str(), strJson.length()-1, 1))
{
strMsg.Format(_T("SendData ERROR. IP=%s, data= %S"), m_strServerIP.GetBuffer(),  (strJson.c_str()));
WriteError(strMsg.GetBuffer());

goto END;
}
}

BOOL CSendInfoToServer::RecvDetectLogTCP(client& pCurClient, SOCKET sockSend )
{
//USM:???????????
//RecvData()
}
*/
//added by lzq:MAY19 Xia
/*
#define THREAT_EVENT_TYPE_SYSTEM			(10)
#define THREAT_EVENT_TYPE_NETWORK			(20)
#define THREAT_EVENT_TYPE_FILE				(30)
#define THREAT_EVENT_TYPE_REG				(40)
#define THREAT_EVENT_TYPE_PROC				(50)
#define THREAT_EVENT_TYPE_PROCSTART			(60)

#define THREATLOG_TYPE_FILE_OPEN		(1)
#define THREATLOG_TYPE_FILE_CREATE		(2)
#define THREATLOG_TYPE_FILE_READ		(5)
#define THREATLOG_TYPE_FILE_WRITE		(6)
#define THREATLOG_TYPE_FILE_ENDOF		(7)
#define THREATLOG_TYPE_FILE_DELETE		(8)
#define THREATLOG_TYPE_FILE_RENAME		(9)
#define THREATLOG_TYPE_FILE_SETSECURITY	(10)
#define THREATLOG_TYPE_FILE_CLOSE		(11)

*/ // TCP - ??????в??? 
BOOL CSendInfoToServer::SendThreatLog_ToserverTCP(client& pCurClient,SOCKET sockSend, DWORD dwSubTypes, BOOL bHit)//??????????????????????  ???json???????????????Sleep(100);
{
		CString strMsg = _T("");
	BOOL bResult = FALSE;

	std::wstring wtrsComputerID = pCurClient.Client_GetComputerID();
	std::wstring wstrClientIP = pCurClient.GetClientIP();
	std::wstring wstrClientID = pCurClient.GetClientID();
	CString csClientIP_TCP(wstrClientIP.c_str());
	DWORD dwDevID = pCurClient.GetDevID();  // per-client devid from registration

	//????json  ??????5??json

	WLSimulateJson Obj;
	std::string TmpJson;

	char* pSendBuf=NULL;
	UINT BufLen=0;
	
	

	//File 30
	if (dwSubTypes & 0x10000000)
	{
		TmpJson = Obj.ThreatLog_SimulateJson_File(wtrsComputerID, bHit);
		DbgOutA("=== [DEBUG] File JSON BEFORE Inject ===\n");
		DbgOutA(TmpJson.c_str());
		DbgOutA("\n");
		TmpJson = InjectComputerIP(TmpJson, csClientIP_TCP);
		DbgOutA("=== [DEBUG] File JSON AFTER  Inject ===\n");
		DbgOutA(TmpJson.c_str());
		DbgOutA("\n");

		//BufLen = Obj.ThreatLog_SimulateJson_File_ReturnBuf(wtrsComputerID,&pSendBuf);

		if(!SendData_OnlyCompress(sockSend, TmpJson.c_str(), TmpJson.length()-1, THREAT_EVENT_UPLOAD_CMDID, dwDevID))
		{
			strMsg.Format(_T("SendData ERROR. IP=%s, data= %S"), m_strServerIP.GetBuffer(), (TmpJson.c_str()));
			WriteError(strMsg.GetBuffer());

			goto END; 
		}
		Sleep(50);
	}


	//ProcStart 60
	if (dwSubTypes & 0x04000000)
	{
		TmpJson = Obj.ThreatLog_SimulateJson_ProcStart(wtrsComputerID,wstrClientID,wstrClientIP, bHit);
		DbgOutA("=== [DEBUG] ProcStart JSON BEFORE Inject ===\n");
		DbgOutA(TmpJson.c_str());
		DbgOutA("\n");
		TmpJson = InjectComputerIP(TmpJson, csClientIP_TCP);
		DbgOutA("=== [DEBUG] ProcStart JSON AFTER  Inject ===\n");
		DbgOutA(TmpJson.c_str());
		DbgOutA("\n");

		if(!SendData_OnlyCompress(sockSend, TmpJson.c_str(), TmpJson.length()-1, THREAT_EVENT_UPLOAD_CMDID, dwDevID))
		{
			strMsg.Format(_T("SendData ERROR. IP=%s, data= %S"), m_strServerIP.GetBuffer(), (TmpJson.c_str()));
			WriteError(strMsg.GetBuffer());

			goto END;
		}
		Sleep(50);
	}


	//Reg 40
	if (dwSubTypes & 0x08000000)
	{
		TmpJson = Obj.ThreatLog_SimulateJson_Reg(wtrsComputerID,wstrClientID,wstrClientIP, bHit);
		DbgOutA("=== [DEBUG] Reg JSON BEFORE Inject ===\n");
		DbgOutA(TmpJson.c_str());
		DbgOutA("\n");
		TmpJson = InjectComputerIP(TmpJson, csClientIP_TCP);
		DbgOutA("=== [DEBUG] Reg JSON AFTER  Inject ===\n");
		DbgOutA(TmpJson.c_str());
		DbgOutA("\n");

		if(!SendData_OnlyCompress(sockSend, TmpJson.c_str(), TmpJson.length()-1, THREAT_EVENT_UPLOAD_CMDID, dwDevID))
		{
			strMsg.Format(_T("SendData ERROR. IP=%s, data= %S"), m_strServerIP.GetBuffer(), (TmpJson.c_str()));
			WriteError(strMsg.GetBuffer());

			goto END;
		}
		Sleep(50);
	}


	
	// DLL Load (EventType=80)
	if (dwSubTypes & 0x20000000)
	{
		char szJson[2048];
		sprintf_s(szJson, sizeof(szJson),
			"[{\"ComputerID\":\"%S\",\"CMDTYPE\":200,\"CMDID\":21,\"CMDContent\":{\"ComputerIP\":\"%S\",\"EventType\":80,\"DllLoad.TimeStamp\":%lld,\"DllLoad.ProcessId\":1234,\"DllLoad.ProcessGuid\":\"{11111111-1111-1111-1111-111111111111}\",\"DllLoad.ProcessFileName\":\"malware_loader.exe\",\"DllLoad.ProcessName\":\"C:\\\\malware_loader.exe\",\"DllLoad.TargetDllFileName\":\"malware.dll\",\"DllLoad.TargetDllPath\":\"C:\\\\Windows\\\\System32\\\\malware.dll\",\"DllLoad.User\":\"WIN-DESKTOP\\\\DELL\",\"DllLoad.UserSid\":\"S-1-5-21-3782372158-3025124834-3246284786-1000\"}}]",
			wtrsComputerID.c_str(), csClientIP_TCP.GetBuffer(), (long long)time(NULL)*1000);
		TmpJson = szJson;
		DbgOutA("=== [DEBUG] DLL Load JSON ===\n");
		DbgOutA(TmpJson.c_str());
		DbgOutA("\n");
		if (!SendData_OnlyCompress(sockSend, TmpJson.c_str(), TmpJson.length(), THREAT_EVENT_UPLOAD_CMDID, dwDevID))
		{
			strMsg.Format(_T("SendData ERROR(DLL). IP=%s"), m_strServerIP.GetBuffer());
			WriteError(strMsg.GetBuffer());
			goto END;
		}
		Sleep(50);
	}

	// WinEventLog (EventType=10)
	if (dwSubTypes & 0x40000000)
	{
		TmpJson = Obj.ThreatLog_SimulateJson_WinEventLog(wtrsComputerID, wstrClientID, wstrClientIP);
		DbgOutA("=== [DEBUG] WinEventLog JSON BEFORE Inject ===\n");
		DbgOutA(TmpJson.c_str());
		DbgOutA("\n");
		TmpJson = InjectComputerIP(TmpJson, csClientIP_TCP);
		DbgOutA("=== [DEBUG] WinEventLog JSON AFTER  Inject ===\n");
		DbgOutA(TmpJson.c_str());
		DbgOutA("\n");
		if (!SendData_OnlyCompress(sockSend, TmpJson.c_str(), TmpJson.length()-1, THREAT_EVENT_UPLOAD_CMDID, dwDevID))
		{
			strMsg.Format(_T("SendData ERROR(WinEvent). IP=%s"), m_strServerIP.GetBuffer());
			WriteError(strMsg.GetBuffer());
			goto END;
		}
		Sleep(50);
	}
bResult = TRUE;

END:

	return bResult;
}
BOOL CSendInfoToServer::SendThreatLog_Data(SOCKET sockSend, const char *pSendBuff, unsigned int nSendLen,int cmdID)
{
	BOOL bRes = FALSE;
	CProtocal protocal;
	char *pProtocalData = NULL;
	unsigned int nProtocalLen = 0;
	tstring strErr;
	int nSendCount = 0;


	//Э?????
	if (!protocal.GetPortocal(pSendBuff, nSendLen, cmdID, pProtocalData, nProtocalLen, &strErr))
	{
		WriteError(_T("GetPortocal fail, errinfo=%s"), strErr.c_str());
		bRes = TRUE;
		goto END;
	}

	char *sbuf=pProtocalData;


	if (!sbuf || nProtocalLen <= 0)
	{
		WriteError(_T("invalid param, pSendBuff=%x, nSendLen=%d"), sbuf, nSendLen);
		goto END;
	}

	//???????
	while(nProtocalLen - nSendCount > 0)
	{
		int nMax = 1024;
		int nSendMax = (nProtocalLen - nSendCount) > nMax ? nMax : (nProtocalLen - nSendCount);

		int nRet = send(sockSend, sbuf + nSendCount, nSendMax, 0);
		if (SOCKET_ERROR == nRet)
		{
			WriteError(_T("send fail, errno=%d"), WSAGetLastError());
			goto END;
		}

		nSendCount += nRet;
	}
	//WriteInfo(_T("nProtocalLen=%d  nSendCount=%d"),nProtocalLen, nSendCount);
	/*FILE *fp=fopen("c:\\new1.bin","rb");
	if (fp)
	{
	int iwrite = fwrite(sbuf,nSendCount,1024,fp);
	fclose(fp);
	}*/
	bRes = TRUE;
END:
	if(pProtocalData !=NULL)
	{
		delete [] pProtocalData;
	}


	return bRes;

}

// TCP - ????????????????????????????????????????????????????????HTTPS????????????????????
DWORD CSendInfoToServer::RecvThreatLog_(SOCKET sockRecv)
{
	BOOL bRes = TRUE;
	CProtocal protocal;
	int nHeaderLen = sizeof(WL_PORTOCAL_HEAD);
	int nBodyLen = 0;
	char *saBufHeader=new char[nHeaderLen];
	char *saBufBody=NULL;
	char *saProtocalBuf=NULL;

	DWORD dwRet = 0;
	UINT uiCmdID = 0;

	tstring StrErr;
	BOOL bExit = FALSE;

	if (sockRecv == INVALID_SOCKET)
	{
		WriteError(_T(" invalid sock"));
		goto END;
	}

	//??????
	if (!RecvData(sockRecv, saBufHeader, nHeaderLen))
	{
		WriteError(_T("Recv  header fail,  nHeaderLen=%d"), nHeaderLen);
		goto END;
	}

	//У?????
	if (!protocal.IsValidHeader(saBufHeader, nHeaderLen))
	{
		WriteError(_T("invalid protocal header, buf[0]=%C, buf[1]=%C"), saBufHeader, saBufHeader+1);
		goto END;
	}

	//???????
	if (!protocal.GetProtacalBodyLen(saBufHeader, nHeaderLen, nBodyLen))
	{
		WriteError(_T("GetProtacalBodyLen fail,  nHeaderLen=%d"), nHeaderLen);
		goto END;
	}

	//???????
	if (!protocal.GetProtacalCmd(saBufHeader, nHeaderLen, uiCmdID))
	{
		WriteError(_T("GetProtacalBodyLen fail,  nHeaderLen=%d"), nHeaderLen);
		goto END;
	}

	//???????а?????е???????????????
	if (nBodyLen > 0)
	{
		saBufBody = new char[nBodyLen];
		RecvData(sockRecv, saBufBody, nBodyLen);
	}

	dwRet = uiCmdID;

END:
	if (saBufHeader!=NULL)
	{
		delete saBufHeader;
		saBufHeader = NULL;
	}

	if (saBufBody!=NULL)
	{
		delete saBufHeader;
		saBufHeader = NULL;
	}

	if (saProtocalBuf!=NULL)
	{
		delete saBufHeader;
		saBufHeader = NULL;
	}

	return dwRet;


}
UINT CSendInfoToServer::RecvData_ThreatLog_(_Out_ char *pData, _In_ SOCKET sockRecv, _In_ UINT nDataLen)
{
	wstring strFormat = _T("");
	UINT uiRet = NO_ERROR;

	DWORD dwRecvLen = 0;
	DWORD dwResult = 0;
	DWORD dwRecvMaxLen = 0;
	DWORD dwRecvTimes = 0;
	char RecvBufTemp[1024] = {0};

	if (!pData || (nDataLen <= 0))
	{
		WriteError(_T("invalid param!"));
		uiRet = WSAGetLastError();
		goto END;
	}

	while (nDataLen - dwRecvLen > 0)
	{
		dwRecvMaxLen = ((nDataLen - dwRecvLen) > sizeof(RecvBufTemp)) ?  sizeof(RecvBufTemp) : (nDataLen - dwRecvLen);

		dwResult = recv(sockRecv, RecvBufTemp, dwRecvMaxLen, 0);
		if ((dwResult == SOCKET_ERROR) || (dwResult == 0)) 
		{
			dwRecvTimes++;
			Sleep(20);
		}
		else
		{
			memcpy(pData + dwRecvLen, RecvBufTemp, dwResult);
			dwRecvLen += dwResult;
			dwRecvTimes=0;
		}
		if (dwRecvTimes > 10)
		{
			WriteError(_T("Recv TimeOut!"));
			uiRet = -1;
			goto END;
		}
	}

END:

	return uiRet;

}

// HTTPS - ????????hm
BOOL CSendInfoToServer::SendThreatLog_(client& curClient)
{

	CWLJsonParse cJson;
	char *retData = NULL;

	WCHAR url[100] = {0};
	std::string strJson = "";

	CString strErrLog = _T("");
	BOOL bResult = FALSE;

	CString strIP = m_strServerIP;
	DWORD dwPort = _tcstoul(_T("8441"), NULL, 10); //10????CString to DWORD

	_snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_HEARTBEAT, strIP, dwPort);

	int iCpuUseValue = (int)rand() % 100;
	int iMemoryUseValue = (int)rand() % 100;

	std::wstring wtrsComputerID = curClient.Client_GetComputerID();
	std::wstring wstrClientIP = curClient.GetClientIP();
	std::wstring wstrClientID = curClient.GetClientID();
	strJson = cJson.HeartBeat_GetJson(wtrsComputerID, CMDTYPE_CMD, DATA_TO_SERVER_HEARTBEAT, _T("test.com"), iCpuUseValue, iMemoryUseValue, (LPCTSTR)m_WindowsOSVersion,wstrClientID, wstrClientIP);

	InterlockedIncrement64(&g_nHbSent64);
	if (HeartBeatLogged(url, strJson.c_str(), &retData))
	{
		InterlockedIncrement64(&g_nHbAck64);
		bResult = TRUE;

		if (NULL == retData)
		{
			WriteDebug(_T("recv heart beat succ, retData=NULL, %S"), strJson);
		}
		else
		{
			WriteDebug(_T("recv heart beat succ, new data = %S"), retData);

			//????????????USM?????Json??????????
			m_ComputerID = curClient.Client_GetComputerID();
			DWORD dwParse = ParseRevData(retData); 

			CWLNetCommApi::instance()->pdoDelete((void**)&retData);
		}
	}
	else
	{
		WriteError(_T("recv heart beat failed, url = %s, json = %s"), url, cJson.UTF8ToUnicode(strJson).c_str());
		bResult = FALSE;
	}

	return bResult;

}

// HTTPS - ???????HTTPS??????????
DWORD CSendInfoToServer::ParseRevData_ThreatLog(std::string strJson)
{
	Json::Value root;
	Json::Value CMDContent;
	Json::FastWriter writer;
	Json::Reader	reader;
	Json::Value cmd;

	try
	{
		WriteInfo(_T("---start-- json = %S\n"), strJson.c_str());
		if (!reader.parse(strJson, root))
		{
			WriteError(_T("parse error:%S"), strJson.c_str());
			return 3;
		}

		UINT CMDTYPE = 0, CMDID = 0;
		UINT uiTcpPort = 0;

		for (unsigned int i=0; i<root.size(); i++)
		{
			if (!root[i].isMember("ComputerID")
				|| !root[i].isMember("CMDTYPE")
				|| !root[i].isMember("CMDID"))
			{
				WriteError(_T("error cmd:%s"), writer.write(root[i]).c_str());
				continue;
			}

			CMDTYPE = root[i]["CMDTYPE"].asUInt();
			CMDID = root[i]["CMDID"].asUInt();

			if (CMD_CLIENT_NOREGINFO == CMDID)
			{
				WriteFatal(_T("no reg info"));
				return 4;
			}

			// ???????
			char *pResultJson = NULL;
			int iResult = ERROR_SUCCESS;

			//todo ?????????????????Json??pResultJson????????????????USM

			if(NULL != pResultJson && strlen(pResultJson) > 0)
			{
				if(!SendExecResult(CMDID, iResult, pResultJson))
				{
					WriteError(_T("CWLPolicyThread::MainThread: sendExecResult Failed, nPly=%d, iResult = %d, strReslutJson=%S"), CMDID, iResult, pResultJson);
					continue;
				}
			}
			else
			{
				if(!SendExecResult(CMDID, iResult))
				{
					WriteError(_T("CWLPolicyThread::MainThread: sendExecResult Failed, nPly=%d, iResult=%d"), CMDID, iResult);
					continue;
				}
			}

		}
	}
	catch (...)
	{
		WriteError(_T("catch exception"));
		return 4;
	}

	return ERROR_SUCCESS;


}


//added by lzq:MAY19 Shang

BOOL CSendInfoToServer::SendHeartbeatToserverTCP(client& pCurClient, SOCKET sockSend)//CC
{
	CWLJsonParse cJson;

	CString strMsg = _T("");
	BOOL bResult = FALSE;

	std::string strJson = "";

	std::wstring wtrsComputerID = pCurClient.Client_GetComputerID();
	std::wstring wstrClientIP = pCurClient.GetClientIP();
	std::wstring wstrClientID = pCurClient.GetClientID();
	strJson = cJson.HeartBeat_GetJson(wtrsComputerID, CMDTYPE_CMD, DATA_TO_SERVER_HEARTBEAT, _T("test.com"), rand()%100, rand()%100, (LPCTSTR)m_WindowsOSVersion, wstrClientID, wstrClientIP);

	//strMsg.Format(_T("SendData . IP=%s, data= %S"), m_strServerIP.GetBuffer(),  (sJson.c_str()));
	if(!SendData(sockSend, strJson.c_str(), strJson.length()-1, 1))
	{
		strMsg.Format(_T("SendData ERROR. IP=%s, data= %S"), m_strServerIP.GetBuffer(), (strJson.c_str()));
		WriteError(strMsg.GetBuffer());

		goto END;
	}

	bResult = TRUE;

END:

	return bResult;
}

DWORD CSendInfoToServer::RecvHeartbeat(SOCKET sockRecv)
{
	BOOL bRes = TRUE;
	CProtocal protocal;
	int nHeaderLen = sizeof(WL_PORTOCAL_HEAD);
	int nBodyLen = 0;
	char *saBufHeader=new char[nHeaderLen];
	char *saBufBody=NULL;
	char *saProtocalBuf=NULL;

	DWORD dwRet = 0;
	UINT uiCmdID = 0;

	tstring StrErr;
	BOOL bExit = FALSE;

	if (sockRecv == INVALID_SOCKET)
	{
		WriteError(_T(" invalid sock"));
		goto END;
	}

	//??????
	if (!RecvData(sockRecv, saBufHeader, nHeaderLen))
	{
		WriteError(_T("Recv (WL_PORTOCAL_HEAD)header fail,  nHeaderLen=%d"), nHeaderLen);
		goto END;
	}

	//У?????
	if (!protocal.IsValidHeader(saBufHeader, nHeaderLen))
	{
		WriteError(_T("invalid protocal header, buf[0]=%C, buf[1]=%C"), saBufHeader, saBufHeader+1);
		goto END;
	}

	//???????
	if (!protocal.GetProtacalBodyLen(saBufHeader, nHeaderLen, nBodyLen))
	{
		WriteError(_T("GetProtacalBodyLen fail,  nHeaderLen=%d"), nHeaderLen);
		goto END;
	}

	//???????
	if (!protocal.GetProtacalCmd(saBufHeader, nHeaderLen, uiCmdID))
	{
		WriteError(_T("GetProtacalBodyLen fail,  nHeaderLen=%d"), nHeaderLen);
		goto END;
	}

	//???????а?????е???????????????
	if (nBodyLen > 0)
	{
		saBufBody = new char[nBodyLen];
		RecvData(sockRecv, saBufBody, nBodyLen);
	}

	dwRet = uiCmdID;

	// TD-008: reply CMD type counters (BACK=1 / POLICY=17 / NOREGISTER=18 / other), summary every 60s
	if (uiCmdID != 0)
	{
		static volatile LONG64 s_nAckBack = 0, s_nAckPolicy = 0, s_nAckNoReg = 0, s_nAckOther = 0;
		static volatile LONG64 s_nAckLastLog = 0;
		if (uiCmdID == 1) ::InterlockedIncrement64(&s_nAckBack);
		else if (uiCmdID == 17) ::InterlockedIncrement64(&s_nAckPolicy);
		else if (uiCmdID == 18) ::InterlockedIncrement64(&s_nAckNoReg);
		else ::InterlockedIncrement64(&s_nAckOther);
		ULONGLONG _ackNow = ::GetTickCount64();
		LONG64 _ackLast = ::InterlockedCompareExchange64(&s_nAckLastLog, (LONG64)_ackNow, 0);
		if (_ackLast == 0 || _ackNow - (ULONGLONG)_ackLast >= 60000)
		{
			::InterlockedExchange64(&s_nAckLastLog, (LONG64)_ackNow);
			WriteInfo(_T("[HB-ACK] cmd types: back=%lld policy=%lld noreg=%lld other=%lld"),
				(LONG64)s_nAckBack, (LONG64)s_nAckPolicy, (LONG64)s_nAckNoReg, (LONG64)s_nAckOther);
		}
	}
END:
	if (saBufHeader!=NULL)
	{
		delete saBufHeader;
		saBufHeader = NULL;
	}

	if (saBufBody!=NULL)
	{
		delete saBufHeader;
		saBufHeader = NULL;
	}

	if (saProtocalBuf!=NULL)
	{
		delete saBufHeader;
		saBufHeader = NULL;
	}

	return dwRet;
}

// HTTPS??????÷???????????????? :
BOOL CSendInfoToServer::SendHeartbeat(client& curClient)//lzq:https??????   ??????USM????????
{
	CWLJsonParse cJson;
	char *retData = NULL;

	WCHAR url[100] = {0};
	std::string strJson = "";

	CString strErrLog = _T("");
	BOOL bResult = FALSE;

	CString strIP = m_strServerIP;
	DWORD dwPort = _tcstoul(_T("8440"), NULL, 10); //10????CString to DWORD   //modified by lzq:June19    8441-->8440 ;;???

	_snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_HEARTBEAT, strIP, dwPort);

	int iCpuUseValue = (int)rand() % 100;
	int iMemoryUseValue = (int)rand() % 100;

	std::wstring wtrsComputerID = curClient.Client_GetComputerID();
	std::wstring wstrClientIP = curClient.GetClientIP();
	std::wstring wstrClientID = curClient.GetClientID();
	strJson = cJson.HeartBeat_GetJson(wtrsComputerID, CMDTYPE_CMD, DATA_TO_SERVER_HEARTBEAT, _T("test.com"), iCpuUseValue, iMemoryUseValue, (LPCTSTR)m_WindowsOSVersion,wstrClientID, wstrClientIP);

	InterlockedIncrement64(&g_nHbSent64);
	if (HeartBeatLogged(url, strJson.c_str(), &retData))
	{
		InterlockedIncrement64(&g_nHbAck64);
		bResult = TRUE;

		if (NULL == retData)
		{
			WriteDebug(_T("recv heart beat succ, retData=NULL, %S"), strJson);
		}
		else
		{
			WriteDebug(_T("recv heart beat succ, new data = %S"), retData);

			//????????????USM?????Json??????????
			m_ComputerID = curClient.Client_GetComputerID();
			DWORD dwParse = ParseRevData(retData);   

			CWLNetCommApi::instance()->pdoDelete((void**)&retData);
		}
	}
	else
	{
		WriteError(_T("recv heart beat failed, url = %s, json = %s"), url, cJson.UTF8ToUnicode(strJson).c_str());
		bResult = FALSE;
	}

	return bResult;
}

DWORD CSendInfoToServer::ParseRevData(std::string strJson)
{
	Json::Value root;
	Json::Value CMDContent;
	Json::FastWriter writer;
	Json::Reader	reader;
	Json::Value cmd;

	try
	{
		WriteInfo(_T("---start-- json = %S\n"), strJson.c_str());
		if (!reader.parse(strJson, root))
		{
			WriteError(_T("parse error:%S"), strJson.c_str());
			return 3;
		}

		UINT CMDTYPE = 0, CMDID = 0;
		UINT uiTcpPort = 0;

		for (unsigned int i=0; i<root.size(); i++)
		{
			if (!root[i].isMember("ComputerID")
				|| !root[i].isMember("CMDTYPE")
				|| !root[i].isMember("CMDID"))
			{
				WriteError(_T("error cmd:%s"), writer.write(root[i]).c_str());
				continue;
			}

			CMDTYPE = root[i]["CMDTYPE"].asUInt();
			CMDID = root[i]["CMDID"].asUInt();
			::InterlockedIncrement64(&g_nPolicyInstr64);

			if (CMD_CLIENT_NOREGINFO == CMDID)
			{
				WriteFatal(_T("no reg info"));
				return 4;
			}

			// ???????
			char* pResultJson = NULL;
			int  iResult = ERROR_SUCCESS;

			//todo ?????????????????Json??pResultJson????????????????USM

			if(NULL != pResultJson && strlen(pResultJson) > 0)//NeverEnter
			{
				if(!SendExecResult(CMDID, iResult, pResultJson))//NEVER
				{
					::InterlockedIncrement64(&g_nPolicyExecFail64);
					WriteError(_T("CWLPolicyThread::MainThread: sendExecResult Failed, nPly=%d, iResult = %d, strReslutJson=%S"), CMDID, iResult, pResultJson);
					continue;
				}
				::InterlockedIncrement64(&g_nPolicyExecOk64);
			}
			else
			{
				if(!SendExecResult(CMDID, iResult)) //??????ò???????????????USM
				{
					::InterlockedIncrement64(&g_nPolicyExecFail64);
					WriteError(_T("CWLPolicyThread::MainThread: sendExecResult Failed, nPly=%d, iResult=%d"), CMDID, iResult);
					continue;
				}
				::InterlockedIncrement64(&g_nPolicyExecOk64);
			}

		}
	}
	catch (...)
	{
		WriteError(_T("catch exception"));
		return 4;
	}

	return ERROR_SUCCESS;
}

// HTTPS - ????????????USM
BOOL CSendInfoToServer::SendExecResult(WORD CMDID, int nDealResult, char *pResultJson)
{
	if ( 3 == CMDID )
	{
		return TRUE;
	}

	BOOL bRet = FALSE;
	WCHAR url[100] = {0};
	DWORD dwPort = _tcstoul(m_strServerPort, NULL, 10); //?????

	_snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_RESULT, m_strServerIP, dwPort);

	CWLJsonParse json;
	char *retData = NULL;
	if (PostLogged(url, pResultJson, &retData))
	{
		WriteInfo(_T("send result succ = %d-%d"), CMDID, nDealResult);
		bRet = TRUE;

		if (NULL != retData)
		{
			CWLNetCommApi::instance()->pdoDelete((void**)&retData);
		}
	}
	else
	{
		WriteError(_T("send result failed = %d - %d"), CMDID, nDealResult);
	}
	return bRet;
}

// HTTPS - ????????????USM
BOOL CSendInfoToServer::SendExecResult(WORD CMDID, int nDealResult)
{
	if ( 3 == CMDID )
	{
		return TRUE;
	}

	BOOL bRet = FALSE;
	WCHAR url[100] = {0}; 
	DWORD dwPort = _tcstoul(m_strServerPort, NULL, 10); //?????

	_snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_RESULT, m_strServerIP, dwPort);

	CWLJsonParse json;
	char *retData = NULL;

	std::string strResult = json.Result_GetJsonByDealResult(m_ComputerID.GetString(), GetCMDTYPE(CMDID), CMDID, nDealResult);
	if (PostLogged(url, strResult.c_str(), &retData))
	{
		WriteInfo(_T("send result succ = %d - %d, json = %S"), CMDID, nDealResult, strResult.c_str());
		bRet = TRUE;

		if (NULL != retData)
		{
			CWLNetCommApi::instance()->pdoDelete((void**)&retData);
		}
	}
	else
	{
		WriteError(_T("send result failed = %d - %d"), CMDID, nDealResult);
	}
	return bRet;
}

// HTTPS - ????CMDID??????????????
WORD CSendInfoToServer::GetCMDTYPE(WORD CMDID)
{
	WORD CMDTYPE = -1;

	if (CMDID == PLY_CLIENT_SAFETYAPP_UKEY_SET)
	{
		CMDTYPE = CMDTYPE_SAFETYAPP_POLICY;
	}
	else if ( PLY_CLIENT_UPLOAD_SPEED == CMDID ||  PLY_CLIENT_WHITELIST_SCAN_SPEED == CMDID)
	{ 
		CMDTYPE = CMDTYPE_POLICY;
	}
	else if ((CMDID>0) && (CMDID<50))
	{
		CMDTYPE = 1;
	}
	else if ((CMDID>=50) && (CMDID<100))
	{
		CMDTYPE = 50;
	}
	else if ((CMDID>=100) && (CMDID<150))
	{
		CMDTYPE = 100;
	}
	else if ((CMDID>=150) && (CMDID<200))
	{
		CMDTYPE = 150;
	}
	else if ((CMDID>=200) && (CMDID<250))
	{
		CMDTYPE = 200;
	}

	return CMDTYPE;
}


BOOL CSendInfoToServer::SendClientNwlLogToServer_SingleRule(LPTSTR lpComputerID)
{
	const DWORD iLen = 100;
	WCHAR		URL_PROCESS_LOG[iLen] = {0};

	int			nSize;
	UCHAR*		pTmpData=NULL;

	int  iLogHeadBodyLen  =   (sizeof(IPC_LOG_COMMON)+sizeof(WARNING_LOG_STRUCT));

	BYTE*  pLogBuf;
	pLogBuf = new BYTE[iLogHeadBodyLen];
	memset(pLogBuf, 0, iLogHeadBodyLen);

	IPC_LOG_COMMON* ipclogcomm = (IPC_LOG_COMMON*)pLogBuf;
	ipclogcomm->dwLogType = WL_IPC_LOG_TYPE_ALARM;
	ipclogcomm->dwDetailLogTypeLevel1 = WL_IPC_LOG_TYPE_LEVE_1_PROCESS_WHITELIST;
	//	ipclogcomm->dwDetailLogTypeLevel2 = WL_IPC_LOG_TYPE_LEVE_2_PROCESS_UNWHITELIST_ALLOW;
	ipclogcomm->dwSize = sizeof(WARNING_LOG_STRUCT);

	PWARNING_LOG_STRUCT pLog        = (PWARNING_LOG_STRUCT)ipclogcomm->data;
	pLog->bHoldback                 = 0;
	//pLog->nSubType                  = OPTYPE_PWL_SYSFILE_CHECK;
	WLUtils::WarningLog_Type_2_DB(OPTYPE_PWL_SYSFILE_CHECK, 0, pLog->nSubType);
	pLog->bCertCheckFailed          = 1;
	pLog->bIntegrityCheckFailed     = 1;  

	pLog->llTime = _time32(NULL);  

	_tcscpy(pLog->szFullPath,_T("c:\\Tmp\\June10.exe"));
	_tcslwr(pLog->szFullPath);
	_tcscpy(pLog->szVersion,_T("7893"));
	_tcscpy(pLog->szCompany,_T("Some Company"));
	_tcscpy(pLog->szProduct,_T("SomeProduct"));
	_tcscpy(pLog->szDefIntegrity,_T("Some defintegrity"));
	/*
	//????????????????????
	typedef enum TYPE_OPTYPE_PWL
	{
	OPTYPE_PWL_CONTROL = 1,
	OPTYPE_PWL_AUDIT,
	OPTYPE_PWL_MODIFY_FILE,
	OPTYPE_PWL_SYSFILE_CHECK, 
	OPTYPE_PWL_AUTO_APPROVE,
	OPTYPE_PWL_COUNT,
	OPTYPE_PBL_CONTROL,
	OPTYPE_VIRUS_CONTROL  
	}TYPE_OPTYPE_PWL;
	*/
	pLog->nSubType = OPTYPE_PWL_SYSFILE_CHECK;
	pLog->processId = 0x7893;


	//GetProductInfo(pLog);
	//DWORD dwRet = m_WLWarnLogSender.SendLog(ipclogcomm);

	CWLMetaData*  pMData = new CWLMetaData(iLogHeadBodyLen,pLogBuf);

	std::vector<CWLMetaData*>  vecLog;

	vecLog.push_back(pMData);



	CWLJsonParse json;
	std::string  sJson;

	_snwprintf_s(URL_PROCESS_LOG, sizeof(URL_PROCESS_LOG)/sizeof(URL_PROCESS_LOG[0]), _TRUNCATE, URL_LOG_PROCESS, m_strServerIP, _ttoi(m_strServerPort));
	sJson = json.WarningLog_GetJsonByVector(lpComputerID, 200, DATA_TO_SERVER_PROCESS_ALERT_LOG, vecLog);  //????????json?????


	delete pMData;
	delete pLogBuf;  

	CWLNetCommApi* objTmp = CWLNetCommApi::instance();

	char*		pResult = NULL;
	BOOL		bRet = FALSE;
	bRet = PostLoggedApi(objTmp, URL_PROCESS_LOG, (LPSTR)sJson.c_str(), &pResult);
	if (bRet)
	{
		if( pResult)
			CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	}
	else
	{
		CWLJsonParse WLJsonParse;

		wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
		WriteError(_T("send Admin Operation log Error:%s"), wJson.c_str());
	}

	return bRet;
}

/*
OPTYPE_PWL_CONTROL = 1,
OPTYPE_PWL_AUDIT,
OPTYPE_PWL_MODIFY_FILE,
OPTYPE_PWL_SYSFILE_CHECK,
OPTYPE_PWL_AUTO_APPROVE,
*/
/*
//????????????????????
typedef enum TYPE_OPTYPE_PWL
{
OPTYPE_PWL_CONTROL = 1,
OPTYPE_PWL_AUDIT,
OPTYPE_PWL_MODIFY_FILE,
OPTYPE_PWL_SYSFILE_CHECK, 
OPTYPE_PWL_AUTO_APPROVE,
OPTYPE_PWL_COUNT,
OPTYPE_PBL_CONTROL,
OPTYPE_VIRUS_CONTROL  
}TYPE_OPTYPE_PWL;
*/

BOOL CSendInfoToServer::SendClientNwlLogToServer_FiveType(LPTSTR lpComputerID)
{
	WCHAR		URL_PROCESS_LOG[100] = {0};

	_snwprintf_s(URL_PROCESS_LOG, sizeof(URL_PROCESS_LOG)/sizeof(URL_PROCESS_LOG[0]), _TRUNCATE, URL_LOG_PROCESS, m_strServerIP, _ttoi(m_strServerPort));

	int  iLogHeadBodyLen  = (sizeof(IPC_LOG_COMMON)+sizeof(WARNING_LOG_STRUCT));

	std::vector<CWLMetaData*>  vecLog;

	CWLMetaData*  pMData_SysFileCheck = NULL;
	BYTE*         pLogBuf_SysFileCheck = NULL;

	CWLMetaData*  pMData_Control = NULL;
	BYTE*         pLogBuf_Control = NULL;

	CWLMetaData*  pMData_Audit = NULL;
	BYTE*         pLogBuf_Audit = NULL;

	CWLMetaData*  pMData_Modify = NULL;
	BYTE*         pLogBuf_Modify = NULL;

	CWLMetaData*  pMData_Auto = NULL;
	BYTE*         pLogBuf_Auto = NULL;

	// ?????·?????
	std::wstring wsThreadId = _T("");
	std::wstring wsTime     = _T("");
	if (!g_bSamePath)
	{
		DWORD dwThreadId = GetCurrentThreadId(); // ??????ID
		wchar_t buffer[20] = {0};
		// ??? _itow_s ???????
		_itow_s(dwThreadId, buffer, sizeof(buffer) / sizeof(wchar_t), 10);
		wsThreadId = buffer;

		DWORD dwTime = time(NULL);
		memset(buffer, 0, 20 * 2);
		_itow_s(dwTime, buffer, sizeof(buffer) / sizeof(wchar_t), 10);
		wsTime = buffer;
	}

	//1.OPTYPE_PWL_SYSFILE_CHECK
	{
		pLogBuf_SysFileCheck = new BYTE[iLogHeadBodyLen];
		memset(pLogBuf_SysFileCheck, 0, iLogHeadBodyLen);

		IPC_LOG_COMMON* ipclogcomm = (IPC_LOG_COMMON*)pLogBuf_SysFileCheck;
		ipclogcomm->dwLogType = WL_IPC_LOG_TYPE_ALARM;
		ipclogcomm->dwDetailLogTypeLevel1 = WL_IPC_LOG_TYPE_LEVE_1_PROCESS_WHITELIST;
		//	ipclogcomm->dwDetailLogTypeLevel2 = WL_IPC_LOG_TYPE_LEVE_2_PROCESS_UNWHITELIST_ALLOW;
		ipclogcomm->dwSize = sizeof(WARNING_LOG_STRUCT);

		PWARNING_LOG_STRUCT pLog        = (PWARNING_LOG_STRUCT)ipclogcomm->data;
		pLog->bHoldback                 = 0;
		//pLog->nSubType                  = OPTYPE_PWL_SYSFILE_CHECK;
		WLUtils::WarningLog_Type_2_DB(OPTYPE_PWL_SYSFILE_CHECK, 0, pLog->nSubType);
		pLog->bCertCheckFailed          = 1;
		pLog->bIntegrityCheckFailed     = 1;  

		pLog->llTime = _time32(NULL);  

		std::wstring wsPath = _T("c:\\Tmp\\OPTYPE_PWL_SYSFILE_CHECK");
		if (!g_bSamePath)
		{
			wsPath += _T("_");
			wsPath += wsThreadId;
			wsPath += _T("_");
			wsPath += wsTime;
		}
		wsPath += _T(".exe");

		_tcscpy(pLog->szFullPath, wsPath.c_str());
		_tcslwr(pLog->szFullPath);
		_tcscpy(pLog->szVersion,_T("7893"));
		_tcscpy(pLog->szCompany,_T("Some Company"));
		_tcscpy(pLog->szProduct,_T("SomeProduct"));
		_tcscpy(pLog->szDefIntegrity,_T("Some defintegrity"));

		pLog->nSubType = OPTYPE_PWL_SYSFILE_CHECK;
		pLog->processId = 0x7893;



		pMData_SysFileCheck = new CWLMetaData(iLogHeadBodyLen,pLogBuf_SysFileCheck);


		vecLog.push_back(pMData_SysFileCheck);
	}
	//2.OPTYPE_PWL_CONTROL
	{
		pLogBuf_Control = new BYTE[iLogHeadBodyLen];
		memset(pLogBuf_Control, 0, iLogHeadBodyLen);

		IPC_LOG_COMMON* ipclogcomm = (IPC_LOG_COMMON*)pLogBuf_Control;
		ipclogcomm->dwLogType = WL_IPC_LOG_TYPE_ALARM;
		ipclogcomm->dwDetailLogTypeLevel1 = WL_IPC_LOG_TYPE_LEVE_1_PROCESS_WHITELIST;
		//	ipclogcomm->dwDetailLogTypeLevel2 = WL_IPC_LOG_TYPE_LEVE_2_PROCESS_UNWHITELIST_ALLOW;
		ipclogcomm->dwSize = sizeof(WARNING_LOG_STRUCT);

		PWARNING_LOG_STRUCT pLog        = (PWARNING_LOG_STRUCT)ipclogcomm->data;
		pLog->bHoldback                 = 0;
		//pLog->nSubType                  = OPTYPE_PWL_SYSFILE_CHECK;
		WLUtils::WarningLog_Type_2_DB(OPTYPE_PWL_CONTROL, 0, pLog->nSubType);
		pLog->bCertCheckFailed          = 1;
		pLog->bIntegrityCheckFailed     = 1;  

		pLog->llTime = _time32(NULL);  

		std::wstring wsPath = _T("c:\\Tmp\\OPTYPE_PWL_CONTROL");
		if (!g_bSamePath)
		{
			wsPath += _T("_");
			wsPath += wsThreadId;
			wsPath += _T("_");
			wsPath += wsTime;
		}
		wsPath += _T(".exe");

		_tcscpy(pLog->szFullPath, wsPath.c_str());
		_tcslwr(pLog->szFullPath);
		_tcscpy(pLog->szVersion,_T("7893"));
		_tcscpy(pLog->szCompany,_T("Some Company"));
		_tcscpy(pLog->szProduct,_T("SomeProduct"));
		_tcscpy(pLog->szDefIntegrity,_T("Some defintegrity"));

		pLog->nSubType = OPTYPE_PWL_CONTROL;
		pLog->processId = 0x7893;



		pMData_Control = new CWLMetaData(iLogHeadBodyLen,pLogBuf_Control);


		vecLog.push_back(pMData_Control);
	}
	//3.OPTYPE_PWL_AUDIT
	{
		pLogBuf_Audit = new BYTE[iLogHeadBodyLen];
		memset(pLogBuf_Audit, 0, iLogHeadBodyLen);

		IPC_LOG_COMMON* ipclogcomm = (IPC_LOG_COMMON*)pLogBuf_Audit;
		ipclogcomm->dwLogType = WL_IPC_LOG_TYPE_ALARM;
		ipclogcomm->dwDetailLogTypeLevel1 = WL_IPC_LOG_TYPE_LEVE_1_PROCESS_WHITELIST;
		//	ipclogcomm->dwDetailLogTypeLevel2 = WL_IPC_LOG_TYPE_LEVE_2_PROCESS_UNWHITELIST_ALLOW;
		ipclogcomm->dwSize = sizeof(WARNING_LOG_STRUCT);

		PWARNING_LOG_STRUCT pLog        = (PWARNING_LOG_STRUCT)ipclogcomm->data;
		pLog->bHoldback                 = 0;
		//pLog->nSubType                  = OPTYPE_PWL_SYSFILE_CHECK;
		WLUtils::WarningLog_Type_2_DB(OPTYPE_PWL_AUDIT, 0, pLog->nSubType);
		pLog->bCertCheckFailed          = 1;
		pLog->bIntegrityCheckFailed     = 1;  

		pLog->llTime = _time32(NULL);  

		std::wstring wsPath = _T("c:\\Tmp\\OPTYPE_PWL_AUDIT");
		if (!g_bSamePath)
		{
			wsPath += _T("_");
			wsPath += wsThreadId;
			wsPath += _T("_");
			wsPath += wsTime;
		}
		wsPath += _T(".exe");

		_tcscpy(pLog->szFullPath, wsPath.c_str());
		_tcslwr(pLog->szFullPath);
		_tcscpy(pLog->szVersion,_T("7893"));
		_tcscpy(pLog->szCompany,_T("Some Company"));
		_tcscpy(pLog->szProduct,_T("SomeProduct"));
		_tcscpy(pLog->szDefIntegrity,_T("Some defintegrity"));

		pLog->nSubType = OPTYPE_PWL_AUDIT;
		pLog->processId = 0x7893;

		pMData_Audit = new CWLMetaData(iLogHeadBodyLen,pLogBuf_Audit);


		vecLog.push_back(pMData_Audit);
	}
	//4.OPTYPE_PWL_MODIFY_FILE
	{
		pLogBuf_Modify = new BYTE[iLogHeadBodyLen];
		memset(pLogBuf_Modify, 0, iLogHeadBodyLen);

		IPC_LOG_COMMON* ipclogcomm = (IPC_LOG_COMMON*)pLogBuf_Modify;
		ipclogcomm->dwLogType = WL_IPC_LOG_TYPE_ALARM;
		ipclogcomm->dwDetailLogTypeLevel1 = WL_IPC_LOG_TYPE_LEVE_1_PROCESS_WHITELIST;
		//	ipclogcomm->dwDetailLogTypeLevel2 = WL_IPC_LOG_TYPE_LEVE_2_PROCESS_UNWHITELIST_ALLOW;
		ipclogcomm->dwSize = sizeof(WARNING_LOG_STRUCT);

		PWARNING_LOG_STRUCT pLog        = (PWARNING_LOG_STRUCT)ipclogcomm->data;
		pLog->bHoldback                 = 0;
		//pLog->nSubType                  = OPTYPE_PWL_SYSFILE_CHECK;
		WLUtils::WarningLog_Type_2_DB(OPTYPE_PWL_MODIFY_FILE, 0, pLog->nSubType);
		pLog->bCertCheckFailed          = 1;
		pLog->bIntegrityCheckFailed     = 1;  

		pLog->llTime = _time32(NULL);  

		std::wstring wsPath = _T("c:\\Tmp\\OPTYPE_PWL_MODIFY_FILE");
		if (!g_bSamePath)
		{
			wsPath += _T("_");
			wsPath += wsThreadId;
			wsPath += _T("_");
			wsPath += wsTime;
		}
		wsPath += _T(".exe");

		_tcscpy(pLog->szFullPath, wsPath.c_str());
		_tcslwr(pLog->szFullPath);
		_tcscpy(pLog->szVersion,_T("7893"));
		_tcscpy(pLog->szCompany,_T("Some Company"));
		_tcscpy(pLog->szProduct,_T("SomeProduct"));
		_tcscpy(pLog->szDefIntegrity,_T("Some defintegrity"));

		pLog->nSubType = OPTYPE_PWL_MODIFY_FILE;
		pLog->processId = 0x7893;



		pMData_Modify = new CWLMetaData(iLogHeadBodyLen,pLogBuf_Modify);


		vecLog.push_back(pMData_Modify);
	}


	CWLJsonParse json;
	std::string  sJson_FinalFive;
	sJson_FinalFive = json.WarningLog_GetJsonByVector(lpComputerID, 200, DATA_TO_SERVER_PROCESS_ALERT_LOG, vecLog);  //????????json?????
sJson_FinalFive = InjectComputerIP(sJson_FinalFive, m_strClientIP);

	if (NULL != pMData_Control)
	{
		delete pMData_Control;
	}
	if (NULL != pLogBuf_Control)
	{
		delete [] pLogBuf_Control;
	}
	if (NULL != pMData_Audit)
	{
		delete pMData_Audit;
	}
	if (NULL != pLogBuf_Audit)
	{
		delete [] pLogBuf_Audit;
	}
	if (NULL != pMData_Modify)
	{
		delete pMData_Modify;
	}
	if (NULL != pLogBuf_Modify)
	{
		delete [] pLogBuf_Modify;
	}
	if (NULL != pMData_SysFileCheck)
	{
		delete pMData_SysFileCheck;
	}
	if (NULL != pLogBuf_SysFileCheck)
	{
		delete [] pLogBuf_SysFileCheck;
	}
	if (NULL != pMData_Auto)
	{
		delete pMData_Auto;
	}
	if (NULL != pLogBuf_Auto)
	{
		delete [] pLogBuf_Auto;
	}

	//?????????jsonw
	CWLNetCommApi* objTmp = CWLNetCommApi::instance();

	char*		pResult = NULL;
	BOOL		bRet = FALSE;
	bRet = PostLoggedApi(objTmp, URL_PROCESS_LOG, (LPSTR)sJson_FinalFive.c_str(), &pResult);
	if (bRet)
	{
		if( pResult)
			CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	}
	else
	{
		CWLJsonParse WLJsonParse;

		wstring wJson = WLJsonParse.UTF8ToUnicode(sJson_FinalFive);
		WriteError(_T("NWL:send Admin Operation log Error:%s"), wJson.c_str());
	}

	return bRet;
}

BOOL CSendInfoToServer::SendClientOptLogToServer(LPTSTR lpComputerID)
{
	BOOL bRet = FALSE;
	CString strOpt=_T("");
	WCHAR URL_OPERATORLOG[100] = {0};

	_snwprintf_s(URL_OPERATORLOG, sizeof(URL_OPERATORLOG)/sizeof(URL_OPERATORLOG[0]), _TRUNCATE, URL_LOG_OPERATOR, m_strServerIP, _ttoi(m_strServerPort));

	ADMIN_OPERATION_LOG_STRUCT OperationLogStruct = {0};
	OperationLogStruct.llTime = _time32(NULL);
	OperationLogStruct.dwIsSuccess=1;
	_tcscpy(OperationLogStruct.szUserName, _T("Admin"));

	char chGuid[MAX_PATH]= {0};
	CreateGuidString((LPTSTR)chGuid);
	strOpt.Format(_T("??????Σ????????--WLServerTest--?????????%s"),chGuid);
	_tcscpy(OperationLogStruct.szLogContent, strOpt.GetBuffer());

	std::vector<ADMIN_OPERATION_LOG_STRUCT*> vec;
	vec.push_back(&OperationLogStruct);
	CWLJsonParse json;
	std::string sJson = json.UserActionLog_GetJsonByVector(lpComputerID, DATA_TO_SERVER_HEARTBEAT, DATA_TO_SERVER_PROCESS_ALERT_LOG, vec);
sJson = InjectComputerIP(sJson, m_strClientIP);


	char *pResult = NULL;

	CWLNetCommApi* objTmp = CWLNetCommApi::instance();

	if ( objTmp->pdoPost == NULL )
	{
		ToolLog(_T("Function pointer null!"));
	} 

	bRet = PostLoggedApi(objTmp, URL_OPERATORLOG, (LPSTR)sJson.c_str(), &pResult);

	if (bRet)
	{
		if( pResult)
			CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	}
	else
	{
		CWLJsonParse WLJsonParse;
		wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
		WriteError(_T("send Admin Operation log Error:%s"), wJson.c_str());
	}
	return bRet; 
}

//added by lzq:JUNE06
//??????????
/*
BOOL CSendInfoToServer::SendClientThtLogToServer(LPTSTR lpComputerID,int iCurUsedClient)
{
client  sObj;// g_vecAllClientObjects[iCurUsedClient];
CString strCount;

SOCKET sockTemp;
CSendInfoToServer* sSendInfo = {0};

sSendInfo = new CSendInfoToServer();
sSendInfo->CreateConnection(sockTemp,g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);

if(!g_WLServerTestDlg->SendHeartbeatToserver_TCP_ThreatLog(sObj,sockTemp))
{
sSendInfo->CreateConnection(sockTemp,g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);
g_WLServerTestDlg->SendHeartbeatToserver_TCP_ThreatLog(sObj, sockTemp);
}

DWORD dwRet = g_WLServerTestDlg->RecvHeartBeatBack_TCP_ThreatLog(sockTemp);
if (HEARTBEAT_CMD_BACK == dwRet)
{
// 
}
else if (HEARTBEAT_CMD_POLCY == dwRet)
{
dwRet = g_WLServerTestDlg->SendHeartbeat_ThreatLog(sObj);
if (ERROR_SUCCESS != dwRet)
{
WriteError(_T("CWLHeartBeat::instance()->sendHeartBeat() get policy change failed"));
}
}
else
{

}
sSendInfo->CloseConnection(sockTemp);
delete sSendInfo;
sSendInfo=NULL;

return 0;
}*/

//added by lzq:MAY17 //??????????
/*
BOOL CSendInfoToServer::SendClientThtLogToServer(LPTSTR lpComputerID)
{
BOOL bRet = FALSE;
CString strOpt=_T("");
WCHAR URL_OPERATORLOG[100] = {0};

WLSimulateJson  objSJ;
_snwprintf_s(URL_OPERATORLOG, sizeof(URL_OPERATORLOG)/sizeof(URL_OPERATORLOG[0]), _TRUNCATE, URL_LOG_OPERATOR, m_strServerIP, _ttoi(m_strServerPort));

char* pResult = NULL;

std::string sJson = "";

//???WinEventLog
{
sJson = objSJ.ThreatLog_SimulateJson_WinEventLog(lpComputerID);
bRet = PostLogged(URL_OPERATORLOG, (LPSTR)sJson.c_str(), &pResult);
if (bRet)
{
if( pResult)
CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
} 
else
{
CWLJsonParse WLJsonParse;
wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
WriteError(_T("send threat log Error:%s"), wJson.c_str());
}
}
//???FileAccess
{
sJson =  objSJ.ThreatLog_SimulateJson_File(lpComputerID);
bRet = PostLogged(URL_OPERATORLOG, (LPSTR)sJson.c_str(), &pResult);
if (bRet)
{
if( pResult)
CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
}
else
{
CWLJsonParse WLJsonParse;
wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
WriteError(_T("send threat log Error:%s"), wJson.c_str());
}
}
//?????????ProcessAccess
{
sJson =  objSJ.ThreatLog_SimulateJson_Proc(lpComputerID);
bRet = PostLogged(URL_OPERATORLOG, (LPSTR)sJson.c_str(), &pResult);
if (bRet)
{
if( pResult)
CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
}
else
{
CWLJsonParse WLJsonParse;
wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
WriteError(_T("send threat log Error:%s"), wJson.c_str());
}
}
//??????????Process
{
sJson =  objSJ.ThreatLog_SimulateJson_ProcStart(lpComputerID);
bRet = PostLogged(URL_OPERATORLOG, (LPSTR)sJson.c_str(), &pResult);
if (bRet)
{
if( pResult)
CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
}
else
{
CWLJsonParse WLJsonParse;
wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
WriteError(_T("send threat log Error:%s"), wJson.c_str());
}
}
//???Registry
{
sJson = objSJ.ThreatLog_SimulateJson_Reg(lpComputerID);
bRet = PostLogged(URL_OPERATORLOG, (LPSTR)sJson.c_str(), &pResult);
if (bRet)
{
if( pResult)
CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
}
else
{
CWLJsonParse WLJsonParse;
wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
WriteError(_T("send threat log Error:%s"), wJson.c_str());
}
}

return bRet;
}
*/

BOOL CSendInfoToServer::UkeyToNotifyUSM(LPTSTR lpComputerID, WORD cmdType, WORD cmdID, BASELINE_PL_NEW_ST *pSecbStatus, BASELINE_PL_NEW_ST *pSecbParam, DWORD dwLevel)
{	
	// ????Json??
	std::string sJson;
	CWLJsonParse jsonParser;

	BOOL bRet = FALSE;
	char *pResult = NULL;
	WCHAR url[100] = {0};
	CString cstrComputerID = lpComputerID;
	//WCHAR computerID[MAX_PATH] = {0};

	//sJson = jsonParser.baseLine_PL_New_Status_GetJson(strComputerID, cmdType, cmdID, pSecbStatus, pSecbParam, dwLevel);
	sJson = jsonParser.baseLine_PL_New_Status_GetJson(lpComputerID, cmdType, cmdID, pSecbStatus, pSecbParam, dwLevel);

	WriteDebug(_T("Notify USM, cmdType = %d, cmdID = %d, dwLevel = %d, Json = %S"), cmdType, cmdID, dwLevel, sJson.c_str());

	//_snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SECB_REPORT, strip, iPort);
	_snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SECB_REPORT, m_strServerIP, _ttoi(m_strServerPort));

	WriteDebug(_T("pdoPost url is %s"), url);

	WriteInfo(_T("Ready to post base line, computerID=%s"), cstrComputerID);
	bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
	if(!bRet)
	{
		// ???????
		WriteError(_T("BaseLIne pdoPost Error, computerID=%s"), cstrComputerID);
		if (NULL == pResult)
		{
			WriteInfo(_T("BaseLine send error and pResult is null, computerID=%s"),cstrComputerID );
		}
	}
	else if (NULL != pResult)
	{
		WriteInfo(_T("BaseLine send succ and pResult is not null, pResult=%S"), pResult);
		CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	}
	else
	{
		WriteInfo(_T("BaseLine send succ and pResult is null, computerID=%s"),cstrComputerID);
	}
	return TRUE;
}

BOOL CSendInfoToServer::SendBaseLineToServer(LPTSTR lpComputerID)
{
	CWLJsonParse json;
	std::wstring strFilePath = _T("");
	std::string sJson = "";
	int nErr = 0;

	strFilePath = POLICY_DATA_W_HOSTBASELINE_NEW;
	if( !PathFileExists(strFilePath.c_str())) 
	{
		WriteWarn(_T("path=%s is not exist"), strFilePath.c_str());
		return TRUE;
	}
	sJson = json.ReadJsonFile(strFilePath);

	BASELINE_PL_NEW_ST stSecbParam = {0};
	BASELINE_PL_NEW_ST stSecbStatus = {0};
	DWORD dwLevel = 0;
	//json.baseLine_PL_New_GetValue(sJson, &stSecbParam, dwLevel);

	return UkeyToNotifyUSM(lpComputerID, 150, PLY_CLIENT_BASELINE_NEW, &stSecbStatus, &stSecbParam, dwLevel);
}

BOOL CSendInfoToServer::BOSendUSM_AllUsers_DoPost(LPTSTR lpComputerID, __in ST_USERS_INFO_HEAD & stUsersHead, VEC_ST_USERS_USM & vecUSMUsersSend)
{
	BOOL bRet = TRUE;
	char* pResult = NULL;
	std::string sData; 
	WCHAR URL_SERVER_USBKEY[100] = {0};
	CWLJsonParse jsonParse;

	/* ???json?? */
	sData = jsonParse.OSUser_GetJson(lpComputerID, stUsersHead, vecUSMUsersSend);

	WriteDebug(_T("SendUSM_AllUsers_DoPost Json =  %s"), jsonParse.UTF8ToUnicode(sData).c_str());

	/* ?????USM */
	_snwprintf_s(URL_SERVER_USBKEY, sizeof(URL_SERVER_USBKEY)/sizeof(URL_SERVER_USBKEY[0]), _TRUNCATE, URL_USBKEY_INFO, m_strServerIP, _ttoi(m_strServerPort));
	//if (! doPost(m_wsURL_USBKEY.c_str(), (LPSTR)sData.c_str(), &pResult))
	if (! PostLogged(URL_SERVER_USBKEY, (LPSTR)sData.c_str(), &pResult))
	{
		WriteError(_T("UKey SendUSM_AllUsers_DoPost ERROR. URL=%s, sData= %s"), URL_SERVER_USBKEY, jsonParse.UTF8ToUnicode(sData).c_str());
		bRet = FALSE;
		goto END;
	}
	else
	{
		if( pResult)
		{
			WriteInfo(_T("Ukey send UKey succ and pResult is not null, pResult=%S"), pResult);
			CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
		}
		else
		{
			WriteInfo(_T("Ukey send UKey succ and pResult is null, computerIS=%s"), lpComputerID);
		}
	}

	WriteDebug(_T("SendUSM_AllUsers_DoPost end"));
	bRet = TRUE;

END:
	return bRet;
}

BOOL CSendInfoToServer::SendUSBKeyManageToServer(LPTSTR lpComputerID,VEC_ST_USERS_USM &vecUSMUsersSend)
{
	BOOL				bRet = FALSE;
	UK_MANAGER_ST		usbKeyManagerInfo;
	std::string			strJsonA;
	ST_USERS_INFO_HEAD  stUsersHead;        /* ?????????????? */


	//bRet = USBKeyManagerInfo_DoPost(lpComputerID, usbKeyManagerInfo, strJsonA, err);
	bRet = BOSendUSM_AllUsers_DoPost(lpComputerID, stUsersHead, vecUSMUsersSend);
	if (!bRet)
	{
		//bRet = USBKeyManagerInfo_DoPost(lpComputerID, usbKeyManagerInfo, strJsonA, err);
		bRet = BOSendUSM_AllUsers_DoPost(lpComputerID, stUsersHead, vecUSMUsersSend);
		if (!bRet)
		{
			WriteError(_T("Ukey DoPost fail, computerID = %s"), lpComputerID);
		}
	}

	return bRet;
}

BOOL CSendInfoToServer::Send_FileLog_WL_ToServer(LPTSTR lpComputerID, CString cstrWLFilePath)
{
	BOOL bRet = FALSE;
	WCHAR url[1024] = {0};
	WLUtils::EM_LOGSERVER_TYPE nType;
	tstring StrIp;
	WORD nPort;
	tstring StrErr;

	//????USM?????????С???
	sendScanStatus(lpComputerID,WL_SOLIDIFY_UPLOAD);

	//????URL?????·??????????
	int nLen = wcslen(cstrWLFilePath);
	WCHAR szPath[MAX_PATH] = {0};
	for (int i = 0, j = 0; i < nLen; i++)
	{
		if (L':' == cstrWLFilePath[i])
		{
			continue;
		}
		else if (L'\\' == cstrWLFilePath[i])
		{
			szPath[j++] = L'-';
		}
		else
		{
			szPath[j++] = cstrWLFilePath[i];
		}
	}

	CBase64 base64;
	//URL?а????????·???????Base64
	CString cstrUrlWlFilePath = szPath;
	std::string strTemp = CT2A(cstrUrlWlFilePath.GetString());
	char szTmp[FU_MAX_FILE_LEN] = {0};
	base64.Base64URLEncode(strTemp.c_str(), strTemp.length(), szTmp, FU_MAX_FILE_LEN);
	std::wstring wstrPath = CStrUtil::UTF8ToUnicode(szTmp);

	//URL??ComputerID?????Base64
	strTemp = CStrUtil::UnicodeToUTF8(lpComputerID).c_str();
	base64.Base64URLEncode(strTemp.c_str(), strTemp.length(), szTmp, FU_MAX_FILE_LEN);
	std::wstring wsClientID = CStrUtil::UTF8ToUnicode(szTmp);

	//???URL
	_snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_UPLOAD_WHITE_FILE_LIST,
		m_strServerIP, _ttoi(m_strServerPort), wsClientID.c_str(), wstrPath.c_str());

	//??????
	DWORD re = CWLNetCommApi::instance()->puploadFile(url, cstrWLFilePath);
	if( ERROR_SUCCESS == re)
	{
		// ????????USM?????????????
		sendScanStatus(lpComputerID,WL_SOLIDIFY_UPDATE);
		return TRUE;
	}
	else
	{
		WriteError(_T("?????????????????%lu"),re);
	}
	return bRet;
}

BOOL CSendInfoToServer::CreateGuidString(LPTSTR lpGuid)
{
	if (NULL == lpGuid)
	{
		return FALSE;
	}

	GUID guid;

	if (S_OK != ::CoCreateGuid(&guid))
	{
		return FALSE;
	}

	_stprintf(lpGuid, _T("%08X%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X"),\
		guid.Data1, guid.Data2, guid.Data3, \
		guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3], \
		guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7] );


	return TRUE;
}

/*
* @fn           SendClientDataProtectLogToServer
* @brief        ??????????
* @param[in]    lpComputerID
* @param[out]   
* @return       
*               
* @detail      
* @author       yxd
* @date         2024-3-1
*/
BOOL CSendInfoToServer::SendClientDataProtectLogToServer(LPTSTR lpComputerID)
{
	BOOL bRet = FALSE;
	CString strOpt=_T("");
	WCHAR URL_DataGuard_WarningLog[100] = {0};

	CWLMetaData*  pMData_DataProtectLog = NULL;
	BYTE*         pLogBuf_DataProtectLog = NULL;
	std::vector<CWLMetaData*>  vecLog;

	{
		int  iLogHeadBodyLen  = (sizeof(IPC_LOG_COMMON)+sizeof(EVENT_DATA_PROTECT));
		pLogBuf_DataProtectLog = new BYTE[iLogHeadBodyLen];
		memset(pLogBuf_DataProtectLog, 0, iLogHeadBodyLen);

		IPC_LOG_COMMON* ipclogcomm = (IPC_LOG_COMMON*)pLogBuf_DataProtectLog;
		ipclogcomm->dwLogType = WL_IPC_LOG_TYPE_ALARM;
		ipclogcomm->dwDetailLogTypeLevel1 = WL_IPC_LOG_TYPE_LEVE_1_DATA_PROTECT;
		ipclogcomm->dwSize = sizeof(EVENT_DATA_PROTECT);

		PEVENT_DATA_PROTECT pLog        = (PEVENT_DATA_PROTECT)ipclogcomm->data;

		pLog->TimeStamp = _time32(NULL); 
		pLog->Result = 1;
		pLog->Action = 1;

		_tcscpy(pLog->Subject, _T("C:\\Windows\\System32\\notepad.exe"));
		_tcscpy(pLog->Object, _T("C:\\Users\\admin\\Documents\\secret.doc"));

		pMData_DataProtectLog = new CWLMetaData(iLogHeadBodyLen,pLogBuf_DataProtectLog);

		vecLog.push_back(pMData_DataProtectLog);
	}

	_snwprintf_s(URL_DataGuard_WarningLog, sizeof(URL_DataGuard_WarningLog)/sizeof(URL_DataGuard_WarningLog[0]), _TRUNCATE, URL_SYNC_DATAGUARD_LOG, m_strServerIP, _ttoi(m_strServerPort));

	CWLJsonParse json;
	std::string sJson = json.DPLog_GetJsonByVector(lpComputerID, DATA_TO_SERVER_HEARTBEAT, PLY_DATAPROTECT_POST_LOG, vecLog);
sJson = InjectComputerIP(sJson, m_strClientIP);


	char *pResult = NULL;

	CWLNetCommApi* objTmp = CWLNetCommApi::instance();

	if ( objTmp->pdoPost == NULL )
	{
		ToolLog(_T("Function pointer null!"));
	} 

	bRet = PostLoggedApi(objTmp, URL_DataGuard_WarningLog, (LPSTR)sJson.c_str(), &pResult);

	if (bRet)
	{
		if( pResult)
			CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	}
	else
	{
		CWLJsonParse WLJsonParse;
		wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
		WriteError(_T("send Admin Operation log Error:%s"), wJson.c_str());
	}

	if (NULL != pMData_DataProtectLog)
	{
		delete pMData_DataProtectLog;
	}
	if (NULL != pLogBuf_DataProtectLog)
	{
		delete [] pLogBuf_DataProtectLog;
	}

	return bRet; 
}

/*
* @fn           SendClientSysProtectLogToServer
* @brief        ?????????
* @param[in]    lpComputerID
* @param[out]   
* @return       
*               
* @detail      
* @author       yxd
* @date         2024-3-1
*/
BOOL CSendInfoToServer::SendClientSysProtectLogToServer(LPTSTR lpComputerID)
{
	BOOL bRet = FALSE;
	CString strOpt=_T("");
	WCHAR URL_SysProtect_WarningLog[100] = {0};

	CWLMetaData*  pMData_SysProtectLog = NULL;
	BYTE*         pLogBuf_SysProtectLog = NULL;
	std::vector<CWLMetaData*>  vecLog;

	{
		int  iLogHeadBodyLen  = (sizeof(IPC_LOG_COMMON)+sizeof(SYSTEM_GUARD_LOG));
		pLogBuf_SysProtectLog = new BYTE[iLogHeadBodyLen];
		memset(pLogBuf_SysProtectLog, 0, iLogHeadBodyLen);

		IPC_LOG_COMMON* ipclogcomm = (IPC_LOG_COMMON*)pLogBuf_SysProtectLog;
		ipclogcomm->dwLogType = WL_IPC_LOG_TYPE_ALARM;
		ipclogcomm->dwDetailLogTypeLevel1 = WL_IPC_LOG_TYPE_LEVE_1_SYSTEM_GUARD_LOG;
		ipclogcomm->dwSize = sizeof(SYSTEM_GUARD_LOG);

		PSYSTEM_GUARD_LOG pLog        = (PSYSTEM_GUARD_LOG)ipclogcomm->data;

		pLog->TimeStamp = _time32(NULL); 
		pLog->Result = 1;
		pLog->Action = 1;

		_tcscpy(pLog->Subject, _T("C:\\Windows\\System32\\cmd.exe"));
		_tcscpy(pLog->Object, _T("C:\\Windows\\System32\\Tasks\\evil.dll"));

		pMData_SysProtectLog = new CWLMetaData(iLogHeadBodyLen,pLogBuf_SysProtectLog);

		vecLog.push_back(pMData_SysProtectLog);
	}

	_snwprintf_s(URL_SysProtect_WarningLog, sizeof(URL_SysProtect_WarningLog)/sizeof(URL_SysProtect_WarningLog[0]), _TRUNCATE, URL_SYSTEM_GUARD_LOG, m_strServerIP, _ttoi(m_strServerPort));

	CWLJsonParse json;
	std::string sJson = json.SysGuardLog_GetJsonByVector(lpComputerID, DATA_TO_SERVER_HEARTBEAT, DATA_TO_SERVER_SYSGUARD_LOG, vecLog);
sJson = InjectComputerIP(sJson, m_strClientIP);

	char *pResult = NULL;

	CWLNetCommApi* objTmp = CWLNetCommApi::instance();

	if ( objTmp->pdoPost == NULL )
	{
		ToolLog(_T("Function pointer null!"));
	} 

	bRet = PostLoggedApi(objTmp, URL_SysProtect_WarningLog, (LPSTR)sJson.c_str(), &pResult);

	if (bRet)
	{
		if( pResult)
			CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	}
	else
	{
		CWLJsonParse WLJsonParse;
		wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
		WriteError(_T("send Admin Operation log Error:%s, errorcode = 0x%08x"), wJson.c_str(), GetLastError());
	}

	if (NULL != pMData_SysProtectLog)
	{
		delete pMData_SysProtectLog;
	}
	if (NULL != pLogBuf_SysProtectLog)
	{
		delete [] pLogBuf_SysProtectLog;
	}

	return bRet; 
}

/*
* @fn           SendClientBackupLogToServer
* @brief        ????????????
* @param[in]    lpComputerID
* @param[out]   
* @return       
*               
* @detail      
* @author       yxd
* @date         2024-3-8
*/
BOOL CSendInfoToServer::SendClientBackupLogToServer(LPTSTR lpComputerID)
{
	BOOL bRet = FALSE;
	WCHAR URL_Backup_WarningLog[100] = {0};

	std::vector<BACKUP_FILE_INFO_ST> vecLog;
	BACKUP_FILE_INFO_ST stBackup;

	stBackup.ID = _T("4DBE9C130678C1393162507A6E902ADF04413DE9E9273B4ABF5C3093F6058DDF");
	stBackup.uuid = _T("37D2F730603548CC9EA50297B3A89F12");
	stBackup.wstrFileName = _T("C:\\????????????????.txt");
	stBackup.wstrProcessName = _T("C:\\????????????????.exe");
	stBackup.wstrHashValue = _T("81659AE1A757A783D8847896027723E8DDC7AB2EA2CB698C3E943A6C0BCC276E");
	stBackup.wstrFileType = _T(".txt");
	stBackup.llFileSize = 1;
	stBackup.llBackupTime = ::time (NULL);
	stBackup.llUpdateTime = ::time (NULL);
	stBackup.llCreateTime = ::time (NULL);
	stBackup.llAccessTime = ::time (NULL);
	stBackup.nAction = BFA_FILE_OPEN;
	stBackup.nReport = eADD_UNREPORTED;

	vecLog.push_back(stBackup);

	_snwprintf_s(URL_Backup_WarningLog, sizeof(URL_Backup_WarningLog)/sizeof(URL_Backup_WarningLog[0]), _TRUNCATE, URL_SYNC_BACKUPLOG, m_strServerIP, _ttoi(m_strServerPort));

	CWLJsonParse json;
	std::string sJson = json.Backup_FileInfo_GetJson(vecLog, NULL, NULL, lpComputerID);

	char *pResult = NULL;

	CWLNetCommApi* objTmp = CWLNetCommApi::instance();

	if ( objTmp->pdoPost == NULL )
	{
		ToolLog(_T("Function pointer null!"));
	} 

	bRet = PostLoggedApi(objTmp, URL_Backup_WarningLog, (LPSTR)sJson.c_str(), &pResult);

	if (bRet)
	{
		if( pResult)
			CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	}
	else
	{
		CWLJsonParse WLJsonParse;
		wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
		WriteError(_T("send Admin Operation log Error:%s, errorcode = 0x%08x"), wJson.c_str(), GetLastError());
	}

	return bRet; 
}

/*
* @fn           SendClientBackupLogToServer
* @brief        ???????
* @param[in]    lpComputerID
* @param[out]   
* @return       
*               
* @detail      
* @author       yxd
* @date         2025-3-5
*/
BOOL CSendInfoToServer::SendClientVirusLogToServer(LPTSTR lpComputerID)
{
	BOOL bRet = FALSE;
	CString strOpt=_T("");
	WCHAR URL_Virus_WarningLog[100] = {0};

	CWLMetaData*  pMData_VirusLog = NULL;
	BYTE*         pLogBuf_VirusLog = NULL;
	std::vector<CWLMetaData*>  vecLog;

	{
		int  iLogHeadBodyLen  = (sizeof(IPC_LOG_COMMON)+sizeof(VP_ScanVirusLog));
		pLogBuf_VirusLog = new BYTE[iLogHeadBodyLen];
		memset(pLogBuf_VirusLog, 0, iLogHeadBodyLen);

		IPC_LOG_COMMON* ipclogcomm = (IPC_LOG_COMMON*)pLogBuf_VirusLog;
		ipclogcomm->dwLogType = WL_IPC_LOG_TYPE_ALARM;
		ipclogcomm->dwDetailLogTypeLevel1 = WL_IPC_LOG_TYPE_LEVE_1_SYSTEM_GUARD_LOG;
		ipclogcomm->dwSize = sizeof(VP_ScanVirusLog);

		PVP_ScanVirusLog pLog        = (PVP_ScanVirusLog)ipclogcomm->data;

		pLog->llTime = time(NULL);
		pLog->dwVirusType = 33;  //vtRansom
		pLog->dwResult = eVKR_UNDISPOSED;
		pLog->dwScore = 0;
		pLog->dwLevel = emLV_IGNORE;
		pLog->dwFrom = emFromRTProtect;
		_tcsncpy_s(pLog->wszVirusName, SAFE_PATH_LEN, _T("????????"), SAFE_PATH_LEN);
		_tcsncpy_s(pLog->wszVirusPath,_countof(pLog->wszVirusPath), _T("C:\\VirusPath.exe"),_TRUNCATE);
		_tcsncpy_s(pLog->wszVirusSubPath, SAFE_PATH_LEN, _T("C:\\SubPath.exe"), SAFE_PATH_LEN);

		pMData_VirusLog = new CWLMetaData(iLogHeadBodyLen,pLogBuf_VirusLog);

		vecLog.push_back(pMData_VirusLog);
	}

	_snwprintf_s(URL_Virus_WarningLog, sizeof(URL_Virus_WarningLog)/sizeof(URL_Virus_WarningLog[0]), _TRUNCATE, URL_VIRUS_PROTECT_LOG, m_strServerIP, _ttoi(m_strServerPort));

	CWLJsonParse json;
	std::string sJson = json.VirusLog_GetJsonByVector(lpComputerID, DATA_TO_SERVER_HEARTBEAT, DATA_TO_SERVER_VIRUS_LOG, vecLog);

	char *pResult = NULL;

	CWLNetCommApi* objTmp = CWLNetCommApi::instance();

	if ( objTmp->pdoPost == NULL )
	{
		ToolLog(_T("Function pointer null!"));
	} 

	bRet = PostLoggedApi(objTmp, URL_Virus_WarningLog, (LPSTR)sJson.c_str(), &pResult);

	if (bRet)
	{
		if( pResult)
			CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	}
	else
	{
		CWLJsonParse WLJsonParse;
		wstring wJson = WLJsonParse.UTF8ToUnicode(sJson);
		WriteError(_T("send Admin Virus log Error:%s, errorcode = 0x%08x"), wJson.c_str(), GetLastError());
	}

	if (NULL != pMData_VirusLog)
	{
		delete pMData_VirusLog;
	}
	if (NULL != pLogBuf_VirusLog)
	{
		delete [] pLogBuf_VirusLog;
	}

	return bRet; 
}
// Helper: build current local time string "YYYY-MM-DD HH:MM:SS"
static void BuildNowTimeStr(char* buf, size_t cch)
{
	SYSTEMTIME st;
	GetLocalTime(&st);
	sprintf_s(buf, cch, "%04d-%02d-%02d %02d:%02d:%02d",
		st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// NetAdapter: network interface Up/Down event (hotplugDevLog.do, CMDID=204, CMDVER=4, OtherDevType=7)
// Reference: WLUtilities/WLJsonParse.cpp::UsbDiskPlugLog_GetJsonByVector (CMDVER=4 branch, DEV_TYPE_NET)
BOOL CSendInfoToServer::SendClientNetAdapterLogToServer(LPTSTR lpComputerID)
{
	BOOL bRet = FALSE;
	WCHAR URL_NetAdapterLog[100] = {0};
	_snwprintf_s(URL_NetAdapterLog, sizeof(URL_NetAdapterLog)/sizeof(URL_NetAdapterLog[0]), _TRUNCATE, URL_PLUG_UDISK_INFO, m_strServerIP, _ttoi(m_strServerPort));

	char szTime[32] = {0};
	BuildNowTimeStr(szTime, _countof(szTime));

	CStringA sComputerID(lpComputerID);
	CStringA sClientIP(m_strClientIP);
	// CMDVER appears once. Fields match IEG client: Time, Name, IP, Mac, PlugEvent, OtherDevType=7.
	std::string sJson = "[{\"ComputerID\":\"" + std::string(sComputerID) + "\","
		"\"CMDTYPE\":200,\"CMDID\":204,\"CMDVER\":4,"
		"\"CMDContent\":[],\"CMDUsbContent\":[],"
		"\"CMDContentOtherDev\":[{"
			"\"Time\":\"" + std::string(szTime) + "\","
			"\"Name\":\"Ethernet\","
			"\"IP\":\"" + std::string(sClientIP) + "\","
			"\"Mac\":\"00:11:22:33:44:55\","
			"\"PlugEvent\":2,"
			"\"OtherDevType\":7"
		"}]}]";

	char *pResult = NULL;
	CWLNetCommApi* objTmp = CWLNetCommApi::instance();
	if (objTmp->pdoPost == NULL)
	{
		return FALSE;
	}
	bRet = PostLoggedApi(objTmp, URL_NetAdapterLog, (LPSTR)sJson.c_str(), &pResult);
	WriteInfo(_T("[NETADAPTER] pdoPost ret=%d, json=%S, resp=%S"),
		bRet, sJson.c_str(), pResult ? pResult : "(null)");
	if (pResult)
		CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	return bRet;
}

// ExtDev: external device control (clientULog.do, CMDID=204, various UsbType values)
// dwSubTypeMask: bitmask of selected ExtDev sub-types (same encoding as dwTypes)
// Reference: WLUtilities/WLJsonParse.cpp::ExtDevLog_GetJsonByVector (else branch)
//   Fields per entry: Time, UsbType, LogContent, UserName, FullPath
// IMPORTANT: source file is stored as GBK without BOM; never use wide-char Chinese
//   literals here. Use explicit UTF-8 byte escapes so the compiled bytes are
//   deterministic regardless of compiler /source-charset.
BOOL CSendInfoToServer::SendClientExtDevLogToServer(LPTSTR lpComputerID, DWORD dwSubTypeMask)
{
	BOOL bRet = FALSE;
	WCHAR URL_ExtDevLog[100] = {0};
	_snwprintf_s(URL_ExtDevLog, sizeof(URL_ExtDevLog)/sizeof(URL_ExtDevLog[0]), _TRUNCATE, URL_LOG_USB, m_strServerIP, _ttoi(m_strServerPort));

	// UsbType values aligned with IEG kernel constants UDISK_LOG_TYPE_* and the
	// known-good C# SimulatorApp implementation (commit fbb6f91, LogCategory.cs::GetExtDevUsbType):
	//   USBPORT=15, WPD=14, CDROM=4, WIRELESS=5, USB_ETHERNET_ADAPTER=20,
	//   FD=13, BLUETOOTH=6, SERIALPORT=7, PARALLELPORT=8
	struct ExtDevEntry { DWORD mask; int usbType; const char* nameUtf8; };
	static const ExtDevEntry entries[] = {
		// USB接口使用??禁???
		{ 0x00020000, 15, "USB\xE6\x8E\xA5\xE5\x8F\xA3\xE4\xBD\xBF\xE7\x94\xA8\xE8\xA2\xAB\xE7\xA6\x81\xE6\xAD\xA2" },
		// 移动设???使用???禁???
		{ 0x00040000, 14, "\xE7\xA7\xBB\xE5\x8A\xA8\xE8\xAE\xBE\xE5\xA4\x87\xE4\xBD\xBF\xE7\x94\xA8\xE8\xA2\xAB\xE7\xA6\x81\xE6\xAD\xA2" },
		// CDROM使用??禁???
		{ 0x00080000,  4, "CDROM\xE4\xBD\xBF\xE7\x94\xA8\xE8\xA2\xAB\xE7\xA6\x81\xE6\xAD\xA2" },
		// wifi使用??禁???
		{ 0x00100000,  5, "wifi\xE4\xBD\xBF\xE7\x94\xA8\xE8\xA2\xAB\xE7\xA6\x81\xE6\xAD\xA2" },
		// USB网卡使用??禁???
		{ 0x00200000, 20, "USB\xE7\xBD\x91\xE5\x8D\xA1\xE4\xBD\xBF\xE7\x94\xA8\xE8\xA2\xAB\xE7\xA6\x81\xE6\xAD\xA2" },
		// ??盘使用???禁???
		{ 0x00400000, 13, "\xE8\xBD\xAF\xE7\x9B\x98\xE4\xBD\xBF\xE7\x94\xA8\xE8\xA2\xAB\xE7\xA6\x81\xE6\xAD\xA2" },
		// 蓝牙使用??禁???
		{ 0x00800000,  6, "\xE8\x93\x9D\xE7\x89\x99\xE4\xBD\xBF\xE7\x94\xA8\xE8\xA2\xAB\xE7\xA6\x81\xE6\xAD\xA2" },
		// 串口使用??禁???
		{ 0x01000000,  7, "\xE4\xB8\xB2\xE5\x8F\xA3\xE4\xBD\xBF\xE7\x94\xA8\xE8\xA2\xAB\xE7\xA6\x81\xE6\xAD\xA2" },
		// 并口使用??禁???
		{ 0x02000000,  8, "\xE5\xB9\xB6\xE5\x8F\xA3\xE4\xBD\xBF\xE7\x94\xA8\xE8\xA2\xAB\xE7\xA6\x81\xE6\xAD\xA2" },
	};

	char *pResult = NULL;
	CWLNetCommApi* objTmp = CWLNetCommApi::instance();
	if (objTmp->pdoPost == NULL) return FALSE;

	CStringA sCID(lpComputerID);
	for (int i = 0; i < _countof(entries); ++i)
	{
		if (!(dwSubTypeMask & entries[i].mask)) continue;

		char szTime[32] = {0};
		BuildNowTimeStr(szTime, _countof(szTime));

		char szUsbType[16];
		_itoa_s(entries[i].usbType, szUsbType, 10);

		// Fields aligned with C# SimulatorApp BuildUsbDeviceLog (working version,
		// commit fbb6f91): Time, UsbType, LogContent, UserName only (no FullPath).
		std::string sJson = "[{\"ComputerID\":\"" + std::string(sCID) + "\","
			"\"CMDTYPE\":200,\"CMDID\":204,"
			"\"CMDContent\":[{"
				"\"Time\":\"" + std::string(szTime) + "\","
				"\"UsbType\":" + std::string(szUsbType) + ","
				"\"LogContent\":\"" + std::string(entries[i].nameUtf8) + "\","
				"\"UserName\":\"-\""
			"}]}]";

		pResult = NULL;
		BOOL bThis = PostLoggedApi(objTmp, URL_ExtDevLog, (LPSTR)sJson.c_str(), &pResult);
		WriteInfo(_T("[EXTDEV] UsbType=%d, pdoPost ret=%d, json=%S, resp=%S"),
			entries[i].usbType, bThis, sJson.c_str(), pResult ? pResult : "(null)");
		if (pResult)
			CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
		if (bThis) bRet = TRUE;
	}
	return bRet;
}

BOOL CSendInfoToServer::SendClientSysFileCheckLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR URL_PROCESS_LOG[100] = {0};
    _snwprintf_s(URL_PROCESS_LOG, sizeof(URL_PROCESS_LOG)/sizeof(URL_PROCESS_LOG[0]), _TRUNCATE, URL_LOG_PROCESS, m_strServerIP, _ttoi(m_strServerPort));

    int iLogHeadBodyLen = (sizeof(IPC_LOG_COMMON)+sizeof(WARNING_LOG_STRUCT));
    BYTE* pLogBuf = new BYTE[iLogHeadBodyLen];
    memset(pLogBuf, 0, iLogHeadBodyLen);

    IPC_LOG_COMMON* ipclogcomm = (IPC_LOG_COMMON*)pLogBuf;
    ipclogcomm->dwLogType = WL_IPC_LOG_TYPE_ALARM;
    ipclogcomm->dwDetailLogTypeLevel1 = WL_IPC_LOG_TYPE_LEVE_1_PROCESS_WHITELIST;
    ipclogcomm->dwSize = sizeof(WARNING_LOG_STRUCT);

    PWARNING_LOG_STRUCT pLog = (PWARNING_LOG_STRUCT)ipclogcomm->data;
    pLog->bHoldback = 0;
    WLUtils::WarningLog_Type_2_DB(OPTYPE_PWL_SYSFILE_CHECK, 0, pLog->nSubType);
    pLog->bCertCheckFailed = 1;
    pLog->bIntegrityCheckFailed = 1;
    pLog->llTime = _time32(NULL);
    _tcscpy(pLog->szFullPath, _T("c:\Tmp\OPTYPE_PWL_SYSFILE_CHECK.exe"));
    _tcslwr(pLog->szFullPath);
    _tcscpy(pLog->szVersion, _T("7893"));
    _tcscpy(pLog->szCompany, _T("Some Company"));
    _tcscpy(pLog->szProduct, _T("SomeProduct"));
    _tcscpy(pLog->szDefIntegrity, _T("Some defintegrity"));
    pLog->nSubType = OPTYPE_PWL_SYSFILE_CHECK;
    pLog->processId = 0x7893;

    CWLMetaData* pMData = new CWLMetaData(iLogHeadBodyLen, pLogBuf);
    std::vector<CWLMetaData*> vecLog;
    vecLog.push_back(pMData);

    CWLJsonParse json;
    std::string sJson = json.WarningLog_GetJsonByVector(lpComputerID, DATA_TO_SERVER_HEARTBEAT, DATA_TO_SERVER_PROCESS_ALERT_LOG, vecLog);

    char* pResult = NULL;
    bRet = PostLogged(URL_PROCESS_LOG, (LPSTR)sJson.c_str(), &pResult);
    if (!bRet) WriteError(_T("SendClientSysFileCheckLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);

    delete pMData;
    delete[] pLogBuf;
    return bRet;
}



// New per-category HTTPS senders (aligned with C# SimulatorApp)

BOOL CSendInfoToServer::SendClientProcessAlertLogToServer(LPTSTR lpComputerID, int type, int subType)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_LOG_PROCESS, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":201,\"CMDContent\":[{\"Time\":\"%s\",\"HoldBack\":0,\"IntegrityCheck\":0,\"CertCheck\":0,\"Type\":%d,\"SubType\":%d,\"FullPath\":\"C:\\\\Windows\\\\System32\\\\cmd.exe\",\"ParentProcess\":\"explorer.exe\",\"CompanyName\":\"Microsoft\",\"ProductName\":\"Windows\",\"Version\":\"10.0\",\"UserName\":\"Admin\",\"Hash\":\"-\",\"IEGHash\":\"-\",\"DefIntegrity\":\"-\"}]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime, type, subType);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientProcessAlertLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientAdminLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_LOG_OPERATOR, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":203,\"CMDContent\":[{\"Time\":\"%s\",\"UserName\":\"Admin\",\"LogContent\":\"WLServerTest simulated admin operation\",\"dwIsSuccess\":1}]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientAdminLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientUsbLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_LOG_USB, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":204,\"CMDVER\":1,\"CMDContent\":[{\"Time\":\"%s\",\"UsbType\":15,\"LogContent\":\"USB device plugged\"}],\"CMDUsbContent\":[],\"CMDContentOtherDev\":[]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientUsbLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientUsbWarningLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_LOG_ACCESS_USB_WARNING, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":209,\"CMDContent\":[{\"Time\":\"%s\",\"LogContent\":\"USB access warning\",\"UsbType\":\"storage\"}]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientUsbWarningLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientFirewallLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_LOG_FIREWALL, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":205,\"CMDContent\":[{\"Time\":\"%s\",\"Type\":0,\"LogContent\":\"Firewall rule triggered\"}]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientFirewallLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientOsResourceLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_UPLOAD_OS_RES, m_strServerIP, _ttoi(m_strServerPort));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":206,\"CMDContent\":[{\"Time\":%lld,\"Message\":\"OS resource alert\",\"ResourceType\":1}]}]"),
        (LPCTSTR)lpComputerID, (long long)time(NULL));
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientOsResourceLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientRegProtectLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_REPORT_REGPROTECT, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":208,\"CMDContent\":[{\"Time\":\"%s\",\"Block\":1,\"FullPath\":\"HKLM\\\\Software\\\\Demo\",\"LogContent\":\"1\",\"LogType\":2,\"ProcessName\":\"regedit.exe\",\"Username\":\"Admin\"}]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientRegProtectLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientMacProtectLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_HOSTREINFORCE_MAC_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":208,\"CMDContent\":[{\"Time\":\"%s\",\"Block\":1,\"FullPath\":\"C:\\\\Temp\\\\demo.txt\",\"LogContent\":\"1\",\"LogType\":4,\"ProcessName\":\"notepad.exe\",\"Username\":\"Admin\"}]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientMacProtectLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientSafetyStoreLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SAFETY_APPSTORE_LOG_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":212,\"CMDContent\":[{\"Time\":\"%s\",\"AppName\":\"demo-app\",\"Version\":\"1.0\",\"Action\":\"install\",\"Result\":\"success\"}]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientSafetyStoreLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientThreatFakeLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_LOG_THREATFAKE, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":210,\"CMDContent\":[{\"FakeIP\":\"10.0.0.1\",\"FakePort\":3389,\"Protocol\":\"RDP\",\"StartTime\":\"%s\",\"Type\":1}]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientThreatFakeLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

// UDiskPlug: USB device plug/unplug event (hotplugDevLog.do, CMDID=204, CMDVER=1)
// Reference: WLUtilities/WLJsonParse.cpp::UsbDiskPlugLog_GetJsonByVector (else branch)
//   Fields: Time, UDiskType, serialID, registerStatus, DiskDriverLetter (array), plugEvent
BOOL CSendInfoToServer::SendClientUDiskPlugLogToServer(LPTSTR lpComputerID)
{
	BOOL bRet = FALSE;
	WCHAR URL_UDiskLog[100] = {0};
	_snwprintf_s(URL_UDiskLog, sizeof(URL_UDiskLog)/sizeof(URL_UDiskLog[0]), _TRUNCATE, URL_PLUG_UDISK_INFO, m_strServerIP, _ttoi(m_strServerPort));

	char szTime[32] = {0};
	BuildNowTimeStr(szTime, _countof(szTime));

	CStringA sComputerID(lpComputerID);
	std::string sJson = "[{\"ComputerID\":\"" + std::string(sComputerID) + "\","
		"\"CMDTYPE\":200,\"CMDID\":204,\"CMDVER\":1,"
		"\"CMDContent\":[{"
			"\"Time\":\"" + std::string(szTime) + "\","
			"\"UDiskType\":1,"
			"\"serialID\":\"SIM-001\","
			"\"registerStatus\":0,"
			"\"DiskDriverLetter\":[\"E:\\\\\"],"
			"\"plugEvent\":1"
		"}]}]";

	char *pResult = NULL;
	CWLNetCommApi* objTmp = CWLNetCommApi::instance();
	if (objTmp->pdoPost == NULL) return FALSE;
	bRet = PostLoggedApi(objTmp, URL_UDiskLog, (LPSTR)sJson.c_str(), &pResult);
	WriteInfo(_T("[UDISKPLUG] pdoPost ret=%d, json=%S, resp=%S"),
		bRet, sJson.c_str(), pResult ? pResult : "(null)");
	if (pResult)
		CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
	return bRet;
}
BOOL CSendInfoToServer::SendClientVulDefenseLogToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_LOG_VUL, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":207,\"CMDContent\":[{\"Time\":\"%s\",\"VulType\":1,\"VulLevel\":1,\"ControlMode\":0,\"SrcPort\":445,\"DstPort\":445,\"Protocol\":\"TCP\",\"SrcIp\":\"192.168.1.100\",\"DstIp\":\"192.168.1.1\"}]}]"),
        (LPCTSTR)lpComputerID, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientVulDefenseLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientHostDefenceLogToServer(LPTSTR lpComputerID, int logType)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_UPLOAD_HOSTDEFENCE_WARNING, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    CString sJson;
    sJson.Format(_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":208,\"CMDContent\":[{\"Block\":1,\"FullPath\":\"C:\\\\Temp\\\\demo.txt\",\"LogContent\":\"1\",\"LogType\":%d,\"ProcessName\":\"notepad.exe\",\"Time\":\"%s\",\"Username\":\"Admin\"}]}]"),
        (LPCTSTR)lpComputerID, logType, (LPCTSTR)sTime);
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)(LPCSTR)CStringA(sJson), &pResult);
    if (!bRet) WriteError(_T("SendClientHostDefenceLogToServer failed"));
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

int CSendInfoToServer::SendClientConfigToServer(LPTSTR lpComputerID, LPTSTR lpComputerIP, LPCSTR lpConfigJsonUtf8)
{
	if (lpComputerID == NULL || lpConfigJsonUtf8 == NULL)
	{
		WriteError(_T("SendClientConfigToServer: invalid param"));
		return CFG_UPLOAD_RET_NET_ERROR;
	}

	// 1. 解析 CMDContent 级模板（UTF-8，来自 CClientConfigUploader）
	Json::Value cmdRoot;
	Json::Reader reader;
	if (!reader.parse(std::string(lpConfigJsonUtf8), cmdRoot) || !cmdRoot.isObject())
	{
		WriteError(_T("SendClientConfigToServer: parse template failed, computerID=%s"), lpComputerID);
		return CFG_UPLOAD_RET_FAIL_REPLY;
	}

	// 2. 动态替换 ComputerID / ComputerIP（模板优先级低时按终端回填）
	// cmdRoot["ComputerName"] = CStrUtil::UnicodeToUTF8(lpComputerID);  // Fix9: do not overwrite ComputerName with ComputerID
	if (lpComputerIP != NULL && lpComputerIP[0] != _T('\0'))
	{
		cmdRoot["ComputerIP"] = CStrUtil::UnicodeToUTF8(lpComputerIP);
	}

	// 3. 组装外层报文：[{ComputerID,CMDTYPE,CMDID,CMDContent:{...}}]
	Json::Value outer(Json::arrayValue);
	Json::Value item;
	item["ComputerID"] = CStrUtil::UnicodeToUTF8(lpComputerID);
	item["CMDTYPE"] = CMDTYPE_CMD;                        // 200
	item["CMDID"] = DATA_TO_SERVER_UPDATE_CLIENT_STATUS;  // 201
	item["CMDContent"] = cmdRoot;
	outer.append(item);

	Json::FastWriter writer;
	std::string sJson = writer.write(outer);

	// 4. POST /USM/clientRefresh.do
	WCHAR url[256] = {0};
	_snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_UPDATESTATUS, m_strServerIP.GetString(), _ttoi(m_strServerPort));
	CString stMsg;
	stMsg.Format(_T("UploadClientConfig . IP=%s, ComputerID=%s, data= %S"), m_strServerIP.GetString(), lpComputerID, sJson.c_str());
	WriteInfo(stMsg.GetBuffer());

	char* pResult = NULL;
	if (!PostLogged(url, (LPSTR)sJson.c_str(), &pResult))
	{
		WriteError(_T("SendClientConfigToServer: pdoPost failed, computerID=%s, url=%s"), lpComputerID, url);
		if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
		return CFG_UPLOAD_RET_NET_ERROR;
	}
	if (pResult == NULL)
	{
		WriteError(_T("SendClientConfigToServer: pResult is NULL, computerID=%s"), lpComputerID);
		return CFG_UPLOAD_RET_FAIL_REPLY;
	}

	// 5. 解析回包：期望 [{...,"CMDContent":{"RESULT":"SUC"/"FAIL"}}]
	std::string sResp(pResult);
	CWLNetCommApi::instance()->pdoDelete((void**)&pResult);

	Json::Value respRoot;
	Json::Reader respReader;
	BOOL bSucc = FALSE;
	if (respReader.parse(sResp, respRoot) && respRoot.isArray() && respRoot.size() > 0)
	{
		const Json::Value& first = respRoot[0u];
		if (first.isMember("CMDContent") && first["CMDContent"].isObject())
		{
			const Json::Value& cc = first["CMDContent"];
			if (cc.isMember("RESULT") && cc["RESULT"].isString())
			{
				bSucc = (cc["RESULT"].asString() == "SUC");
			}
		}
	}
	else
	{
		WriteError(_T("SendClientConfigToServer: response parse failed, computerID=%s, resp=%S"), lpComputerID, sResp.c_str());
		return CFG_UPLOAD_RET_FAIL_REPLY;
	}

	if (bSucc)
	{
		stMsg.Format(_T("SendClientConfigToServer OK, computerID=%s"), lpComputerID);
		WriteInfo(stMsg.GetBuffer());
		return CFG_UPLOAD_RET_OK;
	}

	WriteError(_T("SendClientConfigToServer: server reply FAIL, computerID=%s, resp=%S"), lpComputerID, sResp.c_str());
	return CFG_UPLOAD_RET_FAIL_REPLY;
}


// ---------------------------------------------------------------------------
// Full-spec policy rule upload implementations (aligned with IEG real client)
// ---------------------------------------------------------------------------

// Fix11b helper: read policy JSON "items" (array OR object) from exe_dir\policies\<fname>.json
static std::string LoadPolicyJsonFromFileFlex(LPCTSTR lpComputerID, const wchar_t* wszFileName)
{
    TCHAR szPath[MAX_PATH] = {0};
    DWORD dwLen = ::GetModuleFileName(NULL, szPath, MAX_PATH - 1);
    if (dwLen == 0) return "";
    std::wstring strFull(szPath);
    size_t nPos = strFull.find_last_of(L"\\/");
    if (nPos == std::wstring::npos) return "";
    std::wstring strDir = strFull.substr(0, nPos);
    std::wstring strJsonPath = strDir + L"\\policies\\" + wszFileName;
    HANDLE hFile = ::CreateFileW(strJsonPath.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return "";
    DWORD dwSize = ::GetFileSize(hFile, NULL);
    if (dwSize == 0 || dwSize > 16*1024*1024) { ::CloseHandle(hFile); return ""; }
    std::string sBuf(dwSize, 0);
    DWORD dwRead = 0;
    BOOL bOk = ::ReadFile(hFile, &sBuf[0], dwSize, &dwRead, NULL);
    ::CloseHandle(hFile);
    if (!bOk || dwRead != dwSize) return "";
    if (sBuf.size() >= 3 && (unsigned char)sBuf[0] == 0xEF && (unsigned char)sBuf[1] == 0xBB && (unsigned char)sBuf[2] == 0xBF)
        sBuf = sBuf.substr(3);
    Json::Value root;
    Json::Reader reader;
    if (!reader.parse(sBuf, root) || !root.isObject()) return "";
    if (!root.isMember("items")) return "";
    const Json::Value& val = root["items"];
    if (!val.isArray() && !val.isObject()) return "";
    Json::FastWriter writer;
    std::string sOut = writer.write(val);
    std::string::size_type nEnd = sOut.find_last_not_of("\r\n");
    if (nEnd == std::string::npos) sOut.clear();
    else sOut.erase(nEnd + 1);
    return sOut;
}

// Fix11b helper: read dual array fields items1/items2 (MAC subject/object module)
static std::string LoadPolicyJsonFromFileDual(LPCTSTR lpComputerID, const wchar_t* wszFileName, std::string& sJson1, std::string& sJson2)
{
    TCHAR szPath[MAX_PATH] = {0};
    DWORD dwLen = ::GetModuleFileName(NULL, szPath, MAX_PATH - 1);
    if (dwLen == 0) return "";
    std::wstring strFull(szPath);
    size_t nPos = strFull.find_last_of(L"\\/");
    if (nPos == std::wstring::npos) return "";
    std::wstring strDir = strFull.substr(0, nPos);
    std::wstring strJsonPath = strDir + L"\\policies\\" + wszFileName;
    HANDLE hFile = ::CreateFileW(strJsonPath.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return "";
    DWORD dwSize = ::GetFileSize(hFile, NULL);
    if (dwSize == 0 || dwSize > 16*1024*1024) { ::CloseHandle(hFile); return ""; }
    std::string sBuf(dwSize, 0);
    DWORD dwRead = 0;
    BOOL bOk = ::ReadFile(hFile, &sBuf[0], dwSize, &dwRead, NULL);
    ::CloseHandle(hFile);
    if (!bOk || dwRead != dwSize) return "";
    if (sBuf.size() >= 3 && (unsigned char)sBuf[0] == 0xEF && (unsigned char)sBuf[1] == 0xBB && (unsigned char)sBuf[2] == 0xBF)
        sBuf = sBuf.substr(3);
    Json::Value root;
    Json::Reader reader;
    if (!reader.parse(sBuf, root) || !root.isObject()) return "";
    if (!root.isMember("items1") || !root["items1"].isArray()) return "";
    if (!root.isMember("items2") || !root["items2"].isArray()) return "";
    const Json::Value& arr1 = root["items1"];
    const Json::Value& arr2 = root["items2"];
    Json::FastWriter writer;
    std::string sOut1 = writer.write(arr1);
    std::string sOut2 = writer.write(arr2);
    std::string::size_type nEnd1 = sOut1.find_last_not_of("\r\n");
    if (nEnd1 == std::string::npos) sOut1.clear(); else sOut1.erase(nEnd1 + 1);
    std::string::size_type nEnd2 = sOut2.find_last_not_of("\r\n");
    if (nEnd2 == std::string::npos) sOut2.clear(); else sOut2.erase(nEnd2 + 1);
    sJson1 = sOut1;
    sJson2 = sOut2;
    return "OK";
}

static std::string BuildJsonString_OSUser(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":185,\"operateType\":5,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"Time\":\"2026-10-15 10:00:00\",\"UserName\":\"user_%04d\",\"Password\":\"\",\"RoleID\":1,\"authority\":62,\"IsDefault\":0,\"IsFirstLogin\":0,\"PwdUpdateTime\":1760000000}", i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}

static std::string BuildJsonString_FileProtect(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":241,\"Enable\":1,\"alarmMode\":1,\"addOrFull\":1,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[256];
        sprintf_s(buf, sizeof(buf), "{\"FullPath\":\"C:\\\\Test\\\\FileProtect\\\\path_%04d.txt\"}", i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}

static std::string BuildJsonString_RegProtect(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":240,\"addOrFull\":1,\"section\":0,\"Enable\":1,\"alarmMode\":1,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"RegItem\":\"HKLM\\\\SOFTWARE\\\\Demo\\\\RegItem_%04d\",\"RegType\":1}", i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}

static std::string BuildJsonString_ProcessAudit(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":243,\"Enable\":1,\"KeepOldAuditSwitch\":0,\"JustReload\":1,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[256];
        sprintf_s(buf, sizeof(buf), "{\"FileName\":\"C:\\\\Test\\\\Audit\\\\proc_audit_%04d.exe\"}", i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}

static std::string BuildJsonString_MacSubObj(LPTSTR lpComputerID, int nUserCount, int nFileCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":181,\"Flag\":1,\"Enable\":1,\"Operation\":1,\"CMDContent_1\":[";
    for (int i = 0; i < nUserCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"ProcessName\":\"mac_proc_%04d.exe\",\"UserName\":\"User_%04d\",\"DomainID\":%d}", i, i, (i % 5) + 1);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "],\"CMDContent_2\":[";
    for (int i = 0; i < nFileCount; ++i)
    {
        char buf[256];
        sprintf_s(buf, sizeof(buf), "{\"Filename\":\"C:\\\\Test\\\\MAC\\\\file_%04d.txt\",\"DomainID\":%d}", i, (i % 5) + 1);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}

static std::string BuildJsonString_TrustProcess(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"CMDID\":247,\"CMDTYPE\":150,\"CMDVER\":1,\"Operation\":\"replace\",\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"TrustChild\":%d,\"FileName\":\"C:\\\\Test\\\\Trust\\\\trust_proc_%04d.exe\",\"id\":%d}", (i % 2), i, i + 1);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}

static std::string BuildJsonString_TrustPath(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"CMDID\":248,\"CMDTYPE\":150,\"CMDVER\":1,\"Operation\":\"replace\",\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[256];
        sprintf_s(buf, sizeof(buf), "{\"Path\":\"C:\\Test\\TrustPath\\path_%04d\"}", i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}

static std::string BuildJsonString_FileProtectException(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":242,\"addOrFull\":1,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[256];
        sprintf_s(buf, sizeof(buf), "{\"FullPath\":\"C:\\\\Test\\\\FileProtectExc\\\\path_%04d.txt\"}", i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}

static std::string BuildJsonString_RegProtectException(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":121,\"addOrFull\":1,\"section\":0,\"Enable\":1,\"alarmMode\":1,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"RegItem\":\"HKLM\\\\SOFTWARE\\\\Demo\\\\RegExc_%04d\",\"RegType\":1}", i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}

BOOL CSendInfoToServer::SendClientOSUserToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_USER_INFO, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_osuser.json");
    if (sJson.empty()) sJson = BuildJsonString_OSUser(lpComputerID, 50);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":185,\"operateType\":5,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] OSUser computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientFileProtectToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_REPORT_FILEPROTECT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_fileprotect.json");
    if (sJson.empty()) sJson = BuildJsonString_FileProtect(lpComputerID, 1000);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":241,\"Enable\":1,\"alarmMode\":1,\"addOrFull\":1,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] FileProtect computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientRegProtectToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_REPORT_REGPROTECT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_regprotect.json");
    if (sJson.empty()) sJson = BuildJsonString_RegProtect(lpComputerID, 1000);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":240,\"addOrFull\":1,\"section\":0,\"Enable\":1,\"alarmMode\":1,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] RegProtect computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientProcessAuditToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_REPORT_PROCESSAUDIT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_processaudit.json");
    if (sJson.empty()) sJson = BuildJsonString_ProcessAudit(lpComputerID, 1000);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":243,\"Enable\":1,\"KeepOldAuditSwitch\":0,\"JustReload\":1,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] ProcessAudit computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientMacSubObjToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_HOSTREINFORCE_MAC_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson1, sJson2;
    std::string sJson = LoadPolicyJsonFromFileDual(lpComputerID, L"policy_macsubobj.json", sJson1, sJson2);
    if (sJson.empty()) sJson = BuildJsonString_MacSubObj(lpComputerID, 5000, 5000);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":181,\"Flag\":1,\"Enable\":1,\"Operation\":1,\"CMDContent_1\":" + sJson1 + ",\"CMDContent_2\":" + sJson2 + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] MAC_SubObj computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientTrustProcessToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_TRUSTPROCESS_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_trustprocess.json");
    if (sJson.empty()) sJson = BuildJsonString_TrustProcess(lpComputerID, 256);
    else { std::string wrap = "[{\"CMDID\":247,\"CMDTYPE\":150,\"CMDVER\":1,\"Operation\":\"replace\",\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] TrustProcess computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientTrustPathToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_TRUSTPATH_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_trustpath.json");
    if (sJson.empty()) sJson = BuildJsonString_TrustPath(lpComputerID, 64);
    else { std::string wrap = "[{\"CMDID\":248,\"CMDTYPE\":150,\"CMDVER\":1,\"Operation\":\"replace\",\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] TrustPath computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}
// Local URL constants for interface alignment (src/include is untracked; keep them in tracked source)
static const WCHAR URL_TRUSTZONE_CONFIG[] = L"https://%s:%d/USM/trustZoneCfg.do";
static const WCHAR URL_CLIENT_SYC_REG_EXP_RULE[] = L"https://%s:%d/USM/clientSycRegExpRule.do";
static const WCHAR URL_SYNC_SURVEIL_LINUX[] = L"https://%s:%d/USM/ieg/ransonwareDetect.do";
static const WCHAR URL_CLIENT_SCAN_STATUS[] = L"https://%s:%d/USM/clientScanStatus.do";
// Trust zone V2 (Windows): CMDID 292, CMDVER 2, Operation=replace, rules+limitedTrust
// clientScanStatus whiteListCountBody (interface list 1.4): WLFileCount/Time/WlTimeStamp only, no ScanStatus
// CMDID is not specified by the interface list yet -> 0 = pending platform confirmation.
BOOL CSendInfoToServer::SendClientScanStatusWhiteListCountToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_CLIENT_SCAN_STATUS, m_strServerIP, _ttoi(m_strServerPort));
    CString sTime = CTime::GetCurrentTime().Format(_T("%Y-%m-%d %H:%M:%S"));
    std::string sBody = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) +
        "\",\"CMDTYPE\":150,\"CMDID\":0,\"CMDContent\":{\"whiteListCountBody\":{\"WLFileCount\":1,\"Time\":\"" +
        std::string((LPCSTR)CStringA(sTime)) + "\",\"WlTimeStamp\":\"" + std::string((LPCSTR)CStringA(sTime)) + "\"}}}";
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sBody.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] ScanStatus.WhiteListCount computerID=%s ret=%d (CMDID 0 pending platform confirm)"), lpComputerID, bRet);
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientTrustZoneToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_TRUSTZONE_CONFIG, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_trustzone.json");
    if (sJson.empty())
    {
        sJson = "{\"rules\":[{\"type\":1,\"path\":\"D:/Tools/trust.exe\"}],\"limitedTrust\":[{\"process\":\"trust.exe\",\"signer\":\"Demo\"}]}";
    }
    std::string sBody = "[{\"CMDID\":292,\"CMDTYPE\":150,\"CMDVER\":2,\"Operation\":\"replace\",\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDContent\":" + sJson + "}]";
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sBody.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] TrustZone computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sBody.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

// Registry exception (Windows real route clientSycRegExpRule.do; old RegProtectException only for legacy)
BOOL CSendInfoToServer::SendClientSycRegExpRuleToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_CLIENT_SYC_REG_EXP_RULE, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_regprotectexception.json");
    if (sJson.empty()) sJson = BuildJsonString_RegProtectException(lpComputerID, 255);
    std::string sBody = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":121,\"addOrFull\":1,\"section\":0,\"CMDContent\":" + sJson + "}]";
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sBody.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] SycRegExpRule computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sBody.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}
BOOL CSendInfoToServer::SendClientFileProtectExceptionToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_REPORT_FILEPROTECT_EXCEPTION, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_fileprotectexception.json");
    if (sJson.empty()) sJson = BuildJsonString_FileProtectException(lpComputerID, 1000);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":242,\"addOrFull\":1,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] FileProtectException computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

BOOL CSendInfoToServer::SendClientRegProtectExceptionToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_REPORT_REGPROTECT_EXCEPTION, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_regprotectexception.json");
    if (sJson.empty()) sJson = BuildJsonString_RegProtectException(lpComputerID, 255);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":121,\"addOrFull\":1,\"section\":0,\"Enable\":1,\"alarmMode\":1,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] RegProtectException computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

// ---------------------------------------------------------------------------
// Fix11: missing policy modules implementations
// ---------------------------------------------------------------------------

// Fix11 helper: read policy JSON item array from exe_dir\policies\<fname>.json
static std::string LoadPolicyJsonFromFile(LPCTSTR lpComputerID, const wchar_t* wszFileName)
{
    TCHAR szPath[MAX_PATH] = {0};
    DWORD dwLen = ::GetModuleFileName(NULL, szPath, MAX_PATH - 1);
    if (dwLen == 0) return "";
    std::wstring strFull(szPath);
    size_t nPos = strFull.find_last_of(L"\\/");
    if (nPos == std::wstring::npos) return "";
    std::wstring strDir = strFull.substr(0, nPos);
    std::wstring strJsonPath = strDir + L"\\policies\\" + wszFileName;
    HANDLE hFile = ::CreateFileW(strJsonPath.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return "";
    DWORD dwSize = ::GetFileSize(hFile, NULL);
    if (dwSize == 0 || dwSize > 16*1024*1024) { ::CloseHandle(hFile); return ""; }
    std::string sBuf(dwSize, 0);
    DWORD dwRead = 0;
    BOOL bOk = ::ReadFile(hFile, &sBuf[0], dwSize, &dwRead, NULL);
    ::CloseHandle(hFile);
    if (!bOk || dwRead != dwSize) return "";
    if (sBuf.size() >= 3 && (unsigned char)sBuf[0] == 0xEF && (unsigned char)sBuf[1] == 0xBB && (unsigned char)sBuf[2] == 0xBF)
        sBuf = sBuf.substr(3);
    Json::Value root;
    Json::Reader reader;
    if (!reader.parse(sBuf, root) || !root.isObject()) return "";
    if (!root.isMember("items") || !root["items"].isArray()) return "";
    const Json::Value& arr = root["items"];
    Json::Value outArr(Json::arrayValue);
    for (Json::Value::const_iterator it = arr.begin(); it != arr.end(); ++it)
        outArr.append(*it);
    Json::FastWriter writer;
    std::string sOut = writer.write(outArr);
    std::string::size_type nEnd = sOut.find_last_not_of("\r\n");
    if (nEnd == std::string::npos) sOut.clear();
    else sOut.erase(nEnd + 1);
    return sOut;
}



static std::string BuildJsonString_OSResource(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":361,\"CMDContent\":[{";
    sJson += "\"Enable\":1,\"CpuThreshold\":80,\"MemoryThreshold\":85,\"DiskThreshold\":90,\"AlertInterval\":300";
    sJson += "}]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientOSResourceToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_CLIENT_OSRESOURCE_CONFIG, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_osresource.json");
    if (sJson.empty()) sJson = BuildJsonString_OSResource(lpComputerID, 1);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":361,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] OSResource computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_ScanExclude(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"Enable\":1,\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":152,\"CMDContent\":[";
    const char* szScanPaths[] = {
        "C:\\Windows\\Temp",
        "C:\\Users\\Default\\AppData\\Local\\Temp",
        "C:\\Program Files\\Common Files",
        "C:\\Test\\Exclude\\file_0001.txt",
        "C:\\Test\\Exclude\\file_0002.txt",
        "HKLM\\SOFTWARE\\Demo\\ExcludeKey1",
        "HKLM\\SOFTWARE\\Demo\\ExcludeKey2"
    };
    int nPath = sizeof(szScanPaths) / sizeof(szScanPaths[0]);
    for (int i = 0; i < nPath; ++i)
    {
        if (i > 0) sJson += ",";
        sJson += "{\"NoScanPath\":\"";
        sJson += szScanPaths[i];
        sJson += "\",\"WarnException\":0}";
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientScanExcludeToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SCAN_EXPORT_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_scanexclude.json");
    if (sJson.empty()) sJson = BuildJsonString_ScanExclude(lpComputerID, 1);
    else { std::string wrap = "[{\"Enable\":1,\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":152,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] ScanExclude computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_UsbWhitelist(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":100,\"CMDID\":122,\"Operation\":\"replace\",\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"PID\":\"%04X\",\"VID\":\"%04X\",\"ProductDesc\":\"USB-Dev-%04d\",\"VendorDesc\":\"Vendor-%04d\",\"IsWhiteList\":1,\"plugState\":1,\"description\":\"USB device %04d (Vendor-%04d)\"}", i+0x1234, 0x5678+(i%8), i, (i%8)+1, i, (i%8)+1);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientUsbWhitelistToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_USB_WHITELIST_INFO, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_usbwhitelist.json");
    if (sJson.empty()) sJson = BuildJsonString_UsbWhitelist(lpComputerID, 100);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":100,\"CMDID\":122,\"Operation\":\"replace\",\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] UsbWhitelist computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_UDisk(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":120,\"cdrom\":1,\"wireless\":1,\"usbEthernet\":1,\"blueTooth\":1,\"serialPort\":1,\"parallelPort\":1,\"floppyDisk\":1,\"usbDevice\":1,\"wpd\":1,\"WifiWhiteList\":1,\"UsbStorageCtrl\":1,\"usbSwitch\":1,\"NoRegComUSB\":7,\"NoRegSafeUSB\":7,\"KillVirusAreaofComUSB\":1,\"KillVirusAreaofSafeUSB\":3,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[1024];
        if (i % 3 == 0)
            sprintf_s(buf, sizeof(buf), "{\"type\":1,\"USBClass\":8,\"plugState\":1,\"serialID\":\"UDISK-SN-%04d\",\"registerStatus\":1,\"time\":\"2026-01-01 10:00:00\",\"description\":\"UDisk Desc %04d\",\"UDiskType\":%d,\"RegisterVersion\":0,\"DiskDriverLetter\":[\"E:\\\\\"],\"VolumeName\":[\"Safe%04d\",\"Pub%04d\"],\"RegAuthority\":%d,\"ComKillVirusSign\":1,\"PubliceAreaKillVirusSign\":0,\"secureAreaKillVirusSign\":0}", i, i, (i%3)+1, i, i, (i%2)?5:7);
        else
            sprintf_s(buf, sizeof(buf), "{\"type\":1,\"USBClass\":8,\"plugState\":1,\"serialID\":\"UDISK-SN-%04d\",\"registerStatus\":1,\"time\":\"2026-01-01 10:00:00\",\"description\":\"UDisk Desc %04d\",\"UDiskType\":%d,\"RegisterVersion\":0,\"DiskDriverLetter\":[\"E:\\\\\"],\"VolumeName\":[\"UData%04d\"],\"RegAuthority\":%d,\"ComKillVirusSign\":1,\"PubliceAreaKillVirusSign\":0,\"secureAreaKillVirusSign\":0}", i, i, (i%3)+1, i, (i%2)?5:7);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientUDiskToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_REGISTER_UDISK_INFO, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_udisk.json");
    if (sJson.empty()) sJson = BuildJsonString_UDisk(lpComputerID, 50);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":120,\"cdrom\":1,\"wireless\":1,\"usbEthernet\":1,\"blueTooth\":1,\"serialPort\":1,\"parallelPort\":1,\"floppyDisk\":1,\"usbDevice\":1,\"wpd\":1,\"WifiWhiteList\":1,\"UsbStorageCtrl\":1,\"usbSwitch\":1,\"NoRegComUSB\":7,\"NoRegSafeUSB\":7,\"KillVirusAreaofComUSB\":1,\"KillVirusAreaofSafeUSB\":3,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] UDisk computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_WiFi(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":615,\"CMDVER\":1,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"SSID\":\"Corp-WiFi-%04d\",\"MAC\":\"AA:BB:CC:DD:EE:%02X\",\"IsWhiteList\":1,\"Source\":0,\"WLTime\":\"2026-01-01 00:00:00\"}", i, i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientWiFiToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_WIFI_WHITELIST, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_wifi.json");
    if (sJson.empty()) sJson = BuildJsonString_WiFi(lpComputerID, 50);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":615,\"CMDVER\":1,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] WiFi computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_IllegalConnect(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":169,\"Enable\":1,\"ApplyEnable\":0,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"host\":\"blocked-%04d.example.com\",\"desc\":\"block-%04d\",\"Enable\":1}", i, i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientIllegalConnectToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_ILLEGAL_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_illegalconnect.json");
    if (sJson.empty()) sJson = BuildJsonString_IllegalConnect(lpComputerID, 50);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":169,\"Enable\":1,\"ApplyEnable\":0,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] IllegalConnect computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_Firewall(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":162,\"FireWall\":1,\"FireWallState\":1,\"SynDefence\":0,\"FWDefaultIn\":0,\"FWDefaultOut\":0,\"FwItems\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[1024];
        sprintf_s(buf, sizeof(buf), "{\"RuleName\":\"Rule-%04d\",\"FullPath\":\"C:\\\\Test\\\\Firewall\\\\app_%04d.exe\",\"LocalIP\":\"10.0.0.%d\",\"RemoteIP\":\"192.168.%d.%d\",\"LocalPort\":\"%d\",\"RemotePort\":\"%d\",\"ProtocalType\":%d,\"Operation\":1,\"Direction\":%d}", i, i, i, i, i+1, 1000+i, 80+i, (i%2)?17:6, (i%2)+1);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientFirewallToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_NW_PLY_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_firewall.json");
    if (sJson.empty()) sJson = BuildJsonString_Firewall(lpComputerID, 100);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":162,\"FireWall\":1,\"FireWallState\":1,\"SynDefence\":0,\"FWDefaultIn\":0,\"FWDefaultOut\":0,\"FwItems\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] Firewall computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_BaseLine(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":167,\"LEVEL\":0,\"CMDContent\":{";
    sJson += "\"dwPasswordComplexity\":\"1,1\",\"dwMin_passwd_len\":\"1,8\",\"dwPassword_hist_len\":\"1,5\",\"dwMax_passwd_age\":\"1,90\",\"dwLockout_threshold\":\"1,5\",\"dwDisable_guest\":\"1,1\",\"dwUsrmod3_lockout_observation_window\":\"1,30\",\"dwUsrmod3_lockout_duration\":\"1,30\",\"dwAuditCategoryLogon\":\"1,1\",\"dwAuditCategoryAccountManagement\":\"1,1\",\"dwAuditCategoryAccountLogon\":\"1,1\",\"dwAuditCategoryObjectAccess\":\"1,1\",\"dwAuditCategoryPolicyChange\":\"1,1\",\"dwAuditCategoryPrivilegeUse\":\"1,1\",\"dwAuditCategorySystem\":\"1,1\",\"dwAuditCategoryDetailedTracking\":\"1,1\",\"dwAuditCategoryDirectoryServiceAccess\":\"1,1\",\"dwClearPageShutDown\":\"1,1\",\"dwDontDisplayLastUserName\":\"1,1\",\"dwDisableCAD\":\"1,1\",\"dwRestrictAnonymousSam\":\"1,1\",\"dwRestrictAnonymous\":\"1,1\",\"dwAutoRun\":\"0,0\",\"dwShare\":\"0,0\",\"dwApplicationLog\":\"1,1\",\"dwSeclog\":\"1,1\",\"dwSystemLog\":\"1,1\",\"dwCachedLogonsCount\":\"1,10\",\"dwDisableDomainCreds\":\"1,1\",\"dwEnableUac\":\"1,1\",\"dwForbidAutoLogin\":\"1,1\",\"dwForbidAutoReboot\":\"1,1\",\"dwForbidAutoShutdown\":\"1,1\",\"dwForbidChangeIp\":\"1,1\",\"dwForbidChangeName\":\"1,1\",\"dwForbidConsoleAutoLogin\":\"1,1\",\"dwForbidFloppyCopy\":\"1,1\",\"dwForbidGethelp\":\"1,1\",\"dwForcedLogoff\":\"1,1\",\"dwRdpRortNum\":\"1,1\",\"dwDepIn\":\"1,1\",\"dwDepOut\":\"1,1\",\"dwDeleteIpForwardEntry\":\"1,1\",\"dwRemoteHostRDP\":\"1,1\",\"dwRemoteLoginTime\":\"1,1\",\"dwScrnSave\":\"1,1\",\"dwForbidAdminToTurnOff\":\"1,1\",\"dwSynAttackDetectionDesign\":\"1,1\",\"dwPasswordExpiryWarning\":\"1,1\",\"dwForbidDefaultOPTUser\":\"1,1\"";
    sJson += "}}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientBaseLineToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SECB_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_baseline.json");
    if (sJson.empty()) sJson = BuildJsonString_BaseLine(lpComputerID, 1);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":167,\"LEVEL\":0,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] BaseLine computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_USBKey(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":200,\"CMDID\":171,\"USBKeyAuth\":1,\"OsAuth\":1,\"Safemode\":0,\"BindDomain\":1,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[1024];
        sprintf_s(buf, sizeof(buf), "{\"KeySerialID\":\"UK-SN-%04d\",\"KeyName\":\"USBKey-%04d\",\"ProductId\":\"PID-%04d\",\"UserName\":\"user%04d\",\"Domain\":\"CORP\",\"BoundleTime\":\"2026-01-01 10:00:00\"}", i, i, i, i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientUSBKeyToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_USBKEY_INFO, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_usbkey.json");
    if (sJson.empty()) sJson = BuildJsonString_USBKey(lpComputerID, 50);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":200,\"CMDID\":171,\"USBKeyAuth\":1,\"OsAuth\":1,\"Safemode\":0,\"BindDomain\":1,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] USBKey computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_MacDomain(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":182,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[1024];
        sprintf_s(buf, sizeof(buf), "{\"DomainID\":%d,\"DomainName\":\"Domain-%02d\",\"InDomainAction\":%d,\"ExDomainAction\":%d,\"ExceptionDomainRule\":[{\"exDomainID\":%d,\"Action\":%d}]}", i+1, i, i%2, (i+1)%2, i+2, i%2);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientMacDomainToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_HOSTREINFORCE_MAC_GLOBALDOMAIN_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_macdomain.json");
    if (sJson.empty()) sJson = BuildJsonString_MacDomain(lpComputerID, 50);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":182,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] MacDomain computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_ThreatDetect(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":320,\"CMDContent\":[{";
    sJson += "\"Enable\":1,\"EventID\":\"5156,4688,4624,4634\",\"Channel\":\"Security\",\"Level\":0";
    sJson += "}]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientThreatDetectToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_THREAT_DETECT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_threatdetect.json");
    if (sJson.empty()) sJson = BuildJsonString_ThreatDetect(lpComputerID, 1);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":320,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] ThreatDetect computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_WorkSheet(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":174,\"WorkSheetID\":\"WS-001\",\"WorkSheetName\":\"Update-001\",\"WorkSheetState\":1,\"UserName\":\"admin\",\"StartTime\":\"2026-01-01 09:00:00\",\"EndTime\":\"2026-01-01 18:00:00\",\"Total\":10,\"Succeed\":8,\"WLToDB\":2,\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[1024];
        sprintf_s(buf, sizeof(buf), "{\"FileName\":\"file_%04d.exe\",\"HashValue\":\"hash%04d\",\"executable\":1,\"UpdateTime\":\"2026-01-01 10:00:00\",\"ActionType\":1,\"State\":1}", i, i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientWorkSheetToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_WORK_SHEET_TO_USM, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_worksheet.json");
    if (sJson.empty()) sJson = BuildJsonString_WorkSheet(lpComputerID, 50);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":174,\"WorkSheetID\":\"WS-001\",\"WorkSheetName\":\"Update-001\",\"WorkSheetState\":1,\"UserName\":\"admin\",\"StartTime\":\"2026-01-01 09:00:00\",\"EndTime\":\"2026-01-01 18:00:00\",\"Total\":10,\"Succeed\":8,\"WLToDB\":2,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] WorkSheet computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_WorkSheetResult(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":176,\"WorkSheetID\":\"WS-001\",\"WorkSheetName\":\"Update-001\",\"WorkSheetState\":1,\"UserName\":\"admin\",\"RESULT\":\"SUC\",\"CMDContent\":[{";
    sJson += "\"WorkSheetID\":\"WS-001\",\"RESULT\":\"SUC\"";
    sJson += "}]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientWorkSheetResultToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_WORK_SHEET_RETURN_TO_USM, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFile(lpComputerID, L"policy_worksheetresult.json");
    if (sJson.empty()) sJson = BuildJsonString_WorkSheetResult(lpComputerID, 1);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":176,\"WorkSheetID\":\"WS-001\",\"WorkSheetName\":\"Update-001\",\"WorkSheetState\":1,\"UserName\":\"admin\",\"RESULT\":\"SUC\",\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] WorkSheetResult computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}


// ---------------------------------------------------------------------------
// Fix11b: additional policy rule upload modules (aligned with IEG real client)
// ---------------------------------------------------------------------------

static std::string BuildJsonString_MacException(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":183,\"operation\":\"replace\",\"CMDContent\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"Filename\":\"C:\\\\Test\\\\MAC\\\\exc_%04d.txt\",\"UserName\":\"User_%04d\",\"process\":\"proc_%04d.exe\",\"DomainID\":%d,\"Action\":0}", i, i, i, (i % 5) + 1);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientMacExceptionToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_HOSTREINFORCE_MAC_EXCEPTION_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_macexception.json");
    if (sJson.empty()) sJson = BuildJsonString_MacException(lpComputerID, 20);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":183,\"operation\":\"replace\",\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] MacException computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_TrustSigner(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"CMDVER\":1,\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":296,\"CMDContent\":{\"trust_cert\":[";
    for (int i = 0; i < nCount; ++i)
    {
        char buf[512];
        sprintf_s(buf, sizeof(buf), "{\"vendor\":\"Vendor%04d\",\"description\":\"Trust signer %04d\"}", i, i);
        if (i > 0) sJson += ",";
        sJson += buf;
    }
    sJson += "]}}]";
    return sJson;
}
// [DEPRECATED 2026-12-25] TrustSigner（/USM/TrustSigner.do, CMDID 296）属旧 ARS 接口，
// 已从全量上传链注释下线；函数与模板保留仅作参考，勿再调用。
BOOL CSendInfoToServer::SendClientTrustSignerToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_TRUSTSIGNER_REPORT, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_trustsigner.json");
    if (sJson.empty()) sJson = BuildJsonString_TrustSigner(lpComputerID, 3);
    else { std::string wrap = "[{\"CMDVER\":1,\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":296,\"CMDContent\":{\"trust_cert\":" + sJson + "}}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] TrustSigner computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_VirusUpgrade(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":354,\"CMDContent\":{";
    sJson += "\"Protocol\":\"https\",\"Address\":\"192.168.7.80\",\"Port\":8440,\"CycleItem\":1,\"CycleDay\":1,\"CycleHour\":14,\"CycleMinute\":0";
    sJson += "}}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientVirusUpgradeToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_VIRUS_UPGRADE_CONFIG, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_virusupgrade.json");
    if (sJson.empty()) sJson = BuildJsonString_VirusUpgrade(lpComputerID, 1);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":354,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] VirusUpgrade computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_Surveil(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":501,\"CMDContent\":{";
    sJson += "\"enable\":1,\"static_trap\":1,\"dynamic_trap\":1,\"behavior_analysis\":1,\"ignore_trust_state\":0,\"deal_mode\":0";
    sJson += "}}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientSurveilToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    if (m_WindowsOSVersion.Find(_T("Linux")) >= 0)
        _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SYNC_SURVEIL_LINUX, m_strServerIP, _ttoi(m_strServerPort));
    else
        _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SYNC_SURVEIL, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_surveil.json");
    if (sJson.empty()) sJson = BuildJsonString_Surveil(lpComputerID, 1);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":501,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] Surveil computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_DataGuard(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":502,\"CMDContent\":{";
    sJson += "\"enable\":1,\"deal_mode\":0,\"exts\":[{\"name\":\"doc\",\"description\":\"Word\"},{\"name\":\"pdf\",\"description\":\"PDF\"},{\"name\":\"xls\",\"description\":\"Excel\"}]";
    sJson += "}}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientDataGuardToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SYNC_DATAGUARD, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_dataguard.json");
    if (sJson.empty()) sJson = BuildJsonString_DataGuard(lpComputerID, 1);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":502,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] DataGuard computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}

static std::string BuildJsonString_Backup(LPTSTR lpComputerID, int nCount)
{
    std::string sJson = "[{\"ComputerID\":\"";
    sJson += (LPCSTR)CStringA(lpComputerID);
    sJson += "\",\"CMDTYPE\":150,\"CMDID\":503,\"CMDContent\":{";
    sJson += "\"enable\":1,\"path\":\"D:\\\\backup\",\"max_disk_space\":1024,\"max_times\":10,\"trusted_process_backup\":1,\"expiration_period\":30,\"max_file_size\":100,\"file_types\":[{\"ext\":\"doc\",\"description\":\"Word\"},{\"ext\":\"pdf\",\"description\":\"PDF\"}]";
    sJson += "}}]";
    return sJson;
}
BOOL CSendInfoToServer::SendClientBackupToServer(LPTSTR lpComputerID)
{
    BOOL bRet = FALSE;
    WCHAR url[256] = {0};
    _snwprintf_s(url, sizeof(url)/sizeof(url[0]), _TRUNCATE, URL_SYNC_BACKUP, m_strServerIP, _ttoi(m_strServerPort));
    std::string sJson = LoadPolicyJsonFromFileFlex(lpComputerID, L"policy_databackup.json");
    if (sJson.empty()) sJson = BuildJsonString_Backup(lpComputerID, 1);
    else { std::string wrap = "[{\"ComputerID\":\"" + std::string((LPCSTR)CStringA(lpComputerID)) + "\",\"CMDTYPE\":150,\"CMDID\":503,\"CMDContent\":" + sJson + "}]"; sJson = wrap; }
    char* pResult = NULL;
    bRet = PostLogged(url, (LPSTR)sJson.c_str(), &pResult);
    WriteInfo(_T("[POLICY-UPLOAD] Backup computerID=%s ret=%d size=%d"), lpComputerID, bRet, (int)sJson.length());
    if (pResult) CWLNetCommApi::instance()->pdoDelete((void**)&pResult);
    return bRet;
}
