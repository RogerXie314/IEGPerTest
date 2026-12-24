?// WLServerTestDlg.cpp : ??




//









#include "stdafx.h"




#include "WLServerTest.h"
#include "WLServerTestDlg.h"
#include "ctrl/ControlServer.h"
#include "ctrl/StatsCollector.h"
#include "ctrl/CtrlProtocol.h"
#include "ctrl/MultiHostCtrlDlg.h"
#include "WhitelistPreviewDlg.h"
#include "VersionManagementDlg.h"
#include "LogCategoryHelpDlg.h"
#include "RawPacketDlg.h"

#include "ProfileConfig.h"




#include "SendInfoToServer.h"
#include "ClientConfigUploader.h"




#include "client.h"




#include <sstream>



#include <string>




#include <set>








// Forward declarations for new sub-dialog classes



class CWhitelistPreviewDlg;



class CVersionManagementDlg;



class CLogCategoryHelpDlg;



class CRawPacketDlg;

















#ifdef _DEBUG




#define new DEBUG_NEW




#endif









int g_nTotalRegistered_ClientCount = 0;		              //?????









int g_nHeartBeatSending_ClientCount = 0;









volatile long g_nHeartBeatNotSending_ClientCount = 0;     //?δ??




volatile long g_nFileLogNotSending_ClientCount = 0;       //?δ????









volatile long g_nMsgLogNotSending_ClientCount = 0;        //?δ????   volatile long









volatile int g_iThreadCount_RegSameTime = 0;        //









CString  g_strDefaultPrefix			= _T("WLClient_");




CString  g_strDefaultStartNum		= _T("1");




CString  g_strDefaultStartIP		= _T("6.6.6.6");














CString g_cstrIPAd;		              //?????IP?









vector<client> g_vecAllClientObjects; //е??????














CCriticalSection g_csApplogCount;	    // ???




CCriticalSection g_csApplogListCtrl;	// ?б?




CCriticalSection g_csVecClients;        // g_*???









CSingleLock g_singleLockGManage(&g_csVecClients);     // ??




CSingleLock g_singleLockApplogCount(&g_csApplogCount);// ??




CSingleLock g_singleLockListCtrl(&g_csApplogListCtrl);// ?	









BOOL g_bStopTask = FALSE;
BOOL g_bStopLogTask = FALSE; // r3: log-only stop flag
volatile LONG g_nActiveHbThreads = 0; // v16: active HB thread counter for safe Reset

// ---- cfg upload retry queue (t6) ----
struct CfgUploadRetryItem
{
    CString    strComputerID;
    CString    strClientIP;
    int        nRetryCount;          // attempted retry count
    ULONGLONG  ullNextRetryTick;     // next retry time (GetTickCount64)
};

struct CfgManualUploadThreadArg
{
    std::vector<std::pair<CString, CString>> vecTargets;
    std::string strCfgJson;
    CString strServerIP;
    CString strServerPort;
    CString strIdPre;
    HWND hWnd;
    CWLServerTestDlg* pDlg;
};
std::vector<CfgUploadRetryItem> g_vecCfgRetryQueue;
CCriticalSection g_csCfgRetryQueue;   // guards g_vecCfgRetryQueue
int g_nCfgRetryMaxAttempts = 4;           // max retry attempts (INI overridable)
const int g_nCfgRetryQueueLimit  = 1024;  // queue capacity
int g_nCfgRetryBaseDelayMs = 1000;        // backoff base ms (INI overridable)
volatile LONG64 g_nCfgUploadOk64    = 0;  // final upload ok count
volatile LONG64 g_nCfgUploadFail64  = 0;  // final upload fail count
volatile LONG64 g_nCfgUploadRetry64 = 0;  // total retry attempts count









volatile LONG g_nSocketCount = 0;
// ---- R1/R6: dynamic socket table (replaces fixed g_sock[1000]) ----
static const int MAX_SUPPORTED_CLIENTS = 4096;
std::vector<SOCKET> g_vecSockTable;
CCriticalSection g_csSockTable;

static void InitSocketTable(int nCapacity)
{
    CSingleLock lk(&g_csSockTable, TRUE);
    if (nCapacity > MAX_SUPPORTED_CLIENTS) nCapacity = MAX_SUPPORTED_CLIENTS;
    if ((int)g_vecSockTable.size() < nCapacity)
        g_vecSockTable.resize(nCapacity, INVALID_SOCKET);
}

static void ClearSocketTable()
{
    CSingleLock lk(&g_csSockTable, TRUE);
    for (size_t i = 0; i < g_vecSockTable.size(); ++i) g_vecSockTable[i] = INVALID_SOCKET;
    g_nSocketCount = 0;
}

static BOOL SetSocketForClient(int nClientIndex, SOCKET s)
{
    if (nClientIndex < 0 || nClientIndex >= MAX_SUPPORTED_CLIENTS) return FALSE;
    CSingleLock lk(&g_csSockTable, TRUE);
    if ((int)g_vecSockTable.size() <= nClientIndex)
        g_vecSockTable.resize(nClientIndex + 1, INVALID_SOCKET);
    BOOL bNewSlot = (g_vecSockTable[nClientIndex] == INVALID_SOCKET && s != INVALID_SOCKET);
    g_vecSockTable[nClientIndex] = s;
    if (bNewSlot) ::InterlockedIncrement(&g_nSocketCount);
    return TRUE;
}

static SOCKET GetSocketForClient(int nClientIndex)
{
    CSingleLock lk(&g_csSockTable, TRUE);
    if (nClientIndex < 0 || nClientIndex >= (int)g_vecSockTable.size()) return INVALID_SOCKET;
    return g_vecSockTable[nClientIndex];
}

// ---- R4: detach synchronous HTTPS policy fetch from heartbeat threads ----
static CCriticalSection g_csPolicyFetchQueue;
static std::vector<int> g_vecPolicyFetchQueue;
static volatile LONG g_nPolicyWorkerStarted = 0;
static volatile BOOL g_bPolicyWorkerStop = FALSE;

unsigned int ThreadFunc_PolicyFetchWorker(LPVOID)
{
    while (!g_bPolicyWorkerStop)
    {
        int nClientIndex = -1;
        {
            CSingleLock lk(&g_csPolicyFetchQueue, TRUE);
            if (!g_vecPolicyFetchQueue.empty())
            {
                nClientIndex = g_vecPolicyFetchQueue.front();
                g_vecPolicyFetchQueue.erase(g_vecPolicyFetchQueue.begin());
            }
        }
        if (nClientIndex < 0) { Sleep(50); continue; }
        if (nClientIndex < (int)g_vecAllClientObjects.size())
        {
            if (!g_WLServerTestDlg->SendHeartbeat(g_vecAllClientObjects[nClientIndex]))
                WriteWarn(_T("ST:Async policy fetch failed. Client index:%d"), nClientIndex);
        }
    }
    return 0;
}

static void EnqueuePolicyFetch(int nClientIndex)
{
    if (nClientIndex < 0) return;
    if (::InterlockedCompareExchange(&g_nPolicyWorkerStarted, 1, 0) == 0)
        AfxBeginThread((AFX_THREADPROC)ThreadFunc_PolicyFetchWorker, NULL, THREAD_PRIORITY_NORMAL, 0, 0, NULL);
    CSingleLock lk(&g_csPolicyFetchQueue, TRUE);
    if (g_vecPolicyFetchQueue.size() < (size_t)MAX_SUPPORTED_CLIENTS)
        g_vecPolicyFetchQueue.push_back(nClientIndex);
}





// R1: fixed g_sock[1000] replaced by g_vecSockTable (see helpers above)









BOOL g_bSamePath = FALSE;









// ?ó???? CAboutDlg ?









class CAboutDlg : public CDialog




{




public:




	CAboutDlg();









// ?




	enum { IDD = IDD_ABOUTBOX };









	protected:




	virtual void DoDataExchange(CDataExchange* pDX);    // DDX/DDV ?









// ?




protected:




	DECLARE_MESSAGE_MAP()




};









CAboutDlg::CAboutDlg() : CDialog(CAboutDlg::IDD)




{




}









void CAboutDlg::DoDataExchange(CDataExchange* pDX)




{




	CDialog::DoDataExchange(pDX);




}









BEGIN_MESSAGE_MAP(CAboutDlg, CDialog)




ON_BN_CLICKED(IDC_RADIO_OS_WINDOWS, &CWLServerTestDlg::OnBnClickedOsWindows)



ON_BN_CLICKED(IDC_RADIO_OS_LINUX, &CWLServerTestDlg::OnBnClickedOsLinux)



ON_BN_CLICKED(IDC_BUTTON_HB_START, &CWLServerTestDlg::OnBnClickedHbStart)



ON_BN_CLICKED(IDC_BUTTON_HB_STOP, &CWLServerTestDlg::OnBnClickedHbStop)



ON_BN_CLICKED(IDC_BUTTON_LOG_ADD, &CWLServerTestDlg::OnBnClickedLogAdd)



ON_BN_CLICKED(IDC_BUTTON_LOG_STOP, &CWLServerTestDlg::OnBnClickedLogStop)



ON_BN_CLICKED(IDC_BUTTON_WL_UPLOAD, &CWLServerTestDlg::OnBnClickedWlUpload)



ON_BN_CLICKED(IDC_BUTTON_WL_STOP2, &CWLServerTestDlg::OnBnClickedWlStop2)



ON_BN_CLICKED(IDC_BUTTON_WL_PREVIEW, &CWLServerTestDlg::OnBnClickedWlPreview)



ON_BN_CLICKED(IDC_BUTTON_VER_MGMT, &CWLServerTestDlg::OnBnClickedVerMgmt)



ON_BN_CLICKED(IDC_BUTTON_LOG_HELP, &CWLServerTestDlg::OnBnClickedLogHelp)






ON_CBN_SELCHANGE(IDC_COMBO_CLIENT_VERSION, &CWLServerTestDlg::OnClientVersionSelChange)



ON_WM_TIMER()






ON_WM_ERASEBKGND()



ON_WM_DESTROY()



ON_MESSAGE(WM_APP+100, &CWLServerTestDlg::OnAppendLogOutput)



END_MESSAGE_MAP()
namespace {
	void DebugTrace(const char* szMsg) {
		// v22: land debug log under <exe>\logs\<host>\debug.log so it can be collected
		char szDbgPath[MAX_PATH] = { 0 };
		::GetModuleFileNameA(NULL, szDbgPath, MAX_PATH);
		char* pSlash = strrchr(szDbgPath, '\\');
		if (pSlash) *(pSlash + 1) = 0; else szDbgPath[0] = 0;
		strcat_s(szDbgPath, MAX_PATH, "logs");
		::CreateDirectoryA(szDbgPath, NULL);
		char szDbgHost[64] = { 0 }; DWORD dwDbgHost = 64;
		::GetComputerNameA(szDbgHost, &dwDbgHost);
		strcat_s(szDbgPath, MAX_PATH, "\\"); strcat_s(szDbgPath, MAX_PATH, szDbgHost);
		::CreateDirectoryA(szDbgPath, NULL);
		strcat_s(szDbgPath, MAX_PATH, "\\debug.log");
		HANDLE hFile = CreateFileA(szDbgPath, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (hFile != INVALID_HANDLE_VALUE) {
			DWORD dwWritten = 0;
			SetFilePointer(hFile, 0, NULL, FILE_END);
			WriteFile(hFile, szMsg, (DWORD)strlen(szMsg), &dwWritten, NULL);
			const char szNewLine[2] = { 13, 10 };
			WriteFile(hFile, szNewLine, 2, &dwWritten, NULL);
			CloseHandle(hFile);
		}
	}
}





  









// CWLServerTestDlg ?









// WLHeartBeat.h?и?




#define HEARTBEAT_CMD_NOREGISTER	18		//TCP??δ?




#define HEARTBEAT_CMD_POLCY			17		//???




#define HEARTBEAT_CMD_BACK			1		//?









CWLServerTestDlg* g_WLServerTestDlg = NULL;









CWLServerTestDlg::CWLServerTestDlg(CWnd* pParent): CDialog(CWLServerTestDlg::IDD, pParent), m_lMsgLogSuccessCount(0),m_lUploadState_SuccessCount(0), m_lFileLog_WL_SuccessCount(0),
  m_hBrushDlg(NULL), m_hBrushWhite(NULL), m_hBrushPlug(NULL), m_hBrushExt(NULL), m_hBrushThreat(NULL), m_nHoverBtnID(0), m_bMouseInDlg(false), m_nLinuxHbIntervalMs(30000) //?Ini??????дIni




{  
	m_pAgentServer = NULL;
	m_pCtrlDlg     = NULL;




	// ip




	m_strServerIP = CProfileConfig::GetProfileConfigInstance()->ReadServerIP_FromIni();




	if(m_strServerIP.GetLength() == 0)




	{




		m_strServerIP = _T("192.168.7.254");




		




		CProfileConfig::GetProfileConfigInstance()->WriteServerIP_ToIni(m_strServerIP);




	}




 




	// ?




	m_strServerPort = CProfileConfig::GetProfileConfigInstance()->ReadServerPort_FromIni();




	if(m_strServerPort.GetLength() == 0)




	{




		m_strServerPort = _T("8441");









		CProfileConfig::GetProfileConfigInstance()->WriteServerPort_ToIni(m_strServerPort);




	}









	// ?




	// 心跳端口固定 4575：不读 ini、不判空、不写回，也不接受远程下发或界面修改
	m_strServerPortHB = _T("4575");









	m_hIcon = AfxGetApp()->LoadIcon(IDR_MAINFRAME);




}









void CWLServerTestDlg::DoDataExchange(CDataExchange* pDX)




{




    CDialog::DoDataExchange(pDX);




    DDX_Text(pDX, IDC_EDIT_SERV_IP,		m_strServerIP);




    DDX_Text(pDX, IDC_EDIT_SERV_PORT,	m_strServerPort);




    // 心跳端口固定 4575：不参与 DDX，避免界面值回写成员














    DDX_Text(pDX, IDC_EDIT_IDPRE,			m_strEditCtrl_ToRegisterClient_ClientIDPrefix);




    DDX_Text(pDX, IDC_EDIT_STARTNUM,		m_strEditCtrl_ToRegisterClient_StartNum);




    DDX_Control(pDX, IDC_COMBO_REG_COUNT,	m_comRegButton_ToRegisterClient_ClientCount);




    DDX_Control(pDX, IDC_IPADDRESS_CLIENT,  m_ctrlBox_ToRegisterClient_FirstClientIP);














    DDX_Control(pDX, IDC_COMBO_HEARTBEAT_ClientCount, m_comHB_ClientCount);




    DDX_Control(pDX, IDC_COMBO_HEARTBEAT_IntervalTime, m_comHB_Interval);




    DDX_Control(pDX, IDC_COMBO_HEARTBEAT_TotalMimutes, m_comHB_TotalMinutes);
    DDX_Control(pDX, IDC_EDIT_HB_DURATION, m_editHbDuration);




    DDX_Control(pDX, IDC_LIST_HEARTBEAT_ListShowWindow, m_listHeartBeat_MainWindow);














    DDX_Control(pDX, IDC_COMBO_APPLOG_COUNT, m_comAppLog_Task_ClientCount);




    DDX_Control(pDX, IDC_COMBO_APPLOG_HZ, m_comAppLog_Task_EachClientTotalItems);




    DDX_Control(pDX, IDC_COMBO_APPLOG_TIME, m_comAppLog_Task_EachClientPerSecondItems);









    DDX_Control(pDX, IDC_LIST_LOWPART_ListShowWindow, m_listLowPart_MainWindow);




    DDX_Control(pDX, IDC_STATIC_APPLOG, m_staticApplog);




    DDX_Control(pDX, IDC_STATIC_HEARTBEAT_OnlineClientCountRigthData, m_OnlineClientCountRigthData);




    DDX_Control(pDX, IDC_STATIC_RegisteredClientCount, m_cRegisteredClientCounts);




    



    



    








    DDX_Control(pDX, IDC_STATIC_FILELOG, m_staticFilelog);  // ??(?/):




    DDX_Control(pDX, IDC_WL_FILE_PATH_EDIT, m_WLFilePathEdit);//???




    DDX_Control(pDX, IDC_STATIC_WL_SUC_NUM, m_WL_SuccessNum_Left);




    DDX_Control(pDX, IDC_STATIC_STATE_ALL_NUM, m_StateUKey_BLine_AllNum_RightTotal);




    DDX_Control(pDX, IDC_STATIC_LOG_SUC_NUM, mMsgLog_ThreatOpt_SuccessCount_Left);




    DDX_Control(pDX, IDC_STATIC_STATE_SUC_NUM, m_StateUKey_BLine_SuccessNum_Left);




    DDX_Control(pDX, IDC_STATIC_WL_ALL_NUM, m_WL_TatalNum_RightTotal);




    DDX_Control(pDX, IDC_STATIC_LOG_ALL_NUM, mMsgLog_ThreatOpt_TotalCount_RightTotal);




    DDX_Control(pDX, IDC_EDIT_SERV_IP, m_ServerIPAddress);




    DDX_Control(pDX, IDC_EDIT_SERV_PORT, m_ServerRegPort);




    DDX_Control(pDX, IDC_EDIT_SERV_PORT2, m_ServerHBPort);




    DDX_Control(pDX, IDC_OPT_REGISTER_SAMETIME, m_bRegisterSameTime);




    DDX_Control(pDX, IDC_RegisteredThreadCount, m_RegisterThreadCount);




    DDX_Control(pDX, IDC_EDIT_REGFAIL_CD, m_EditRegFailCD);




    DDX_Control(pDX, IDC_UPLOADWLCOUNT, m_StaticUploadWLCount);



    // === Phase 4: New control bindings ===



    DDX_Control(pDX, IDC_CHECK_USE_LOG_SERVER,   m_chkUseLogServer);
    DDX_Control(pDX, IDC_CHECK_DEBUG,          m_chkDebug);



    DDX_Control(pDX, IDC_EDIT_LOG_HOST,          m_editLogHost);



    DDX_Control(pDX, IDC_EDIT_LOG_PORT,          m_editLogPort);



    DDX_Control(pDX, IDC_RADIO_OS_WINDOWS,       m_radioOsWin);



    DDX_Control(pDX, IDC_RADIO_OS_LINUX,         m_radioOsLinux);



    DDX_Control(pDX, IDC_COMBO_CLIENT_VERSION,   m_comboClientVersion);



    DDX_Control(pDX, IDC_COMBO_PROJECT_TYPE,     m_comboProjectType);



    DDX_Control(pDX, IDC_CAT_CLIENT_OPS,         m_catClientOps);



    DDX_Control(pDX, IDC_CAT_OS,                 m_catOs);



    DDX_Control(pDX, IDC_CAT_OUTBOUND,           m_catOutbound);



    DDX_Control(pDX, IDC_CAT_FILE_PROTECT,       m_catFileProtect);



    DDX_Control(pDX, IDC_CAT_REG_PROTECT,        m_catRegProtect);



    DDX_Control(pDX, IDC_CAT_MANDATORY_ACCESS,   m_catMandatoryAccess);



    DDX_Control(pDX, IDC_CAT_VIRUS_ALERT,        m_catVirusAlert);



    DDX_Control(pDX, IDC_CAT_USB,                m_catUsb);



    DDX_Control(pDX, IDC_CAT_USB_WARNING,        m_catUsbWarning);
	DDX_Control(pDX, IDC_CAT_USB,               m_catUsb);



    DDX_Control(pDX, IDC_CAT_FIREWALL,           m_catFirewall);



    DDX_Control(pDX, IDC_CAT_VULN_PROTECT,       m_catVulnProtect);



    DDX_Control(pDX, IDC_CAT_PROC_AUDIT,         m_catProcAudit);



    DDX_Control(pDX, IDC_CAT_NON_WHITELIST,      m_catNonWhitelist);



    DDX_Control(pDX, IDC_CAT_WL_TAMPER,          m_catWlTamper);



    DDX_Control(pDX, IDC_CAT_SYS_GUARD,          m_catSysGuard);



    DDX_Control(pDX, IDC_CAT_UDISK_PLUG,         m_catUDiskPlug);



    DDX_Control(pDX, IDC_CAT_NET_ADAPTER,        m_catNetAdapter);



    DDX_Control(pDX, IDC_CAT_EXT_USB_PORT,       m_catExtUsbPort);



    DDX_Control(pDX, IDC_CAT_EXT_WPD,            m_catExtWpd);



    DDX_Control(pDX, IDC_CAT_EXT_CDROM,          m_catExtCdrom);



    DDX_Control(pDX, IDC_CAT_EXT_WLAN,           m_catExtWlan);



    DDX_Control(pDX, IDC_CAT_EXT_USB_ETH,        m_catExtUsbEth);



    DDX_Control(pDX, IDC_CAT_EXT_FLOPPY,         m_catExtFloppy);



    DDX_Control(pDX, IDC_CAT_EXT_BT,             m_catExtBt);



    DDX_Control(pDX, IDC_CAT_EXT_SERIAL,         m_catExtSerial);



    DDX_Control(pDX, IDC_CAT_EXT_PARALLEL,       m_catExtParallel);



    DDX_Control(pDX, IDC_CAT_THREAT_PROC,        m_catThreatProc);



    DDX_Control(pDX, IDC_CAT_THREAT_REG,         m_catThreatReg);



    DDX_Control(pDX, IDC_CAT_THREAT_FILE,        m_catThreatFile);



    DDX_Control(pDX, IDC_CAT_THREAT_DLL,         m_catThreatDll);



    DDX_Control(pDX, IDC_CAT_THREAT_OS,          m_catThreatOs);



    DDX_Control(pDX, IDC_EDIT_HB_INTERVAL,       m_editHbInterval);



    DDX_Control(pDX, IDC_CHECK_POLICY_RECV,      m_chkPolicyRecv);






    DDX_Control(pDX, IDC_EDIT_WL_CONCURRENT,     m_editWlConcurrent);



    DDX_Control(pDX, IDC_CHECK_AUTO_WL,          m_chkAutoWl);
    DDX_Control(pDX, IDC_CHECK_AUTO_UPLOAD_CFG,   m_chkAutoUploadCfg);
    DDX_Control(pDX, IDC_STATIC_CFG_UPLOAD_STAT,  m_stCfgUploadStat);



    DDX_Control(pDX, IDC_EDIT_LOG_TOTAL,         m_editLogTotal);



    DDX_Control(pDX, IDC_EDIT_HTTPS_COUNT,       m_editHttpsCount);



    DDX_Control(pDX, IDC_EDIT_HTTPS_EPS,         m_editHttpsEps);



    DDX_Control(pDX, IDC_EDIT_TCP_COUNT,         m_editTcpCount);



    DDX_Control(pDX, IDC_EDIT_TCP_EPS,           m_editTcpEps);



    DDX_Control(pDX, IDC_EDIT_TCP_HIT,           m_editTcpHit);



    DDX_Control(pDX, IDC_STATIC_REG_TOTAL,       m_stRegTotal);



    DDX_Control(pDX, IDC_STATIC_REG_SUCC,        m_stRegSucc);



    DDX_Control(pDX, IDC_STATIC_REG_FAIL,        m_stRegFail);



    DDX_Control(pDX, IDC_STATIC_HB_ONLINE,       m_stHbOnline);



    DDX_Control(pDX, IDC_STATIC_HB_TOTAL,        m_stHbTotal);



    DDX_Control(pDX, IDC_STATIC_HB_POLICY,       m_stHbPolicy);



    DDX_Control(pDX, IDC_STATIC_LOG_SUCC2,       m_stLogSucc2);



    DDX_Control(pDX, IDC_STATIC_LOG_FAIL,        m_stLogFail);



    DDX_Control(pDX, IDC_STATIC_WL_SUCC2,        m_stWlSucc2);



    DDX_Control(pDX, IDC_STATIC_WL_FAIL2,        m_stWlFail2);



    DDX_Control(pDX, IDC_STATIC_HB_RESP,         m_stHbResp);



    DDX_Control(pDX, IDC_EDIT_LOG_OUTPUT,        m_editLogOutput);



    DDX_Control(pDX, IDC_STATIC_OSINFO_TEXT,     m_staticOsInfo);








}









static UINT __stdcall LocalRegProc(LPVOID);
static UINT __stdcall LocalHbProc(LPVOID);
static UINT __stdcall LocalSceneProc(LPVOID);
static UINT __stdcall LocalLogProc(LPVOID);

BEGIN_MESSAGE_MAP(CWLServerTestDlg, CDialog)
	ON_BN_CLICKED(IDC_RADIO_MODE_CTRL, &CWLServerTestDlg::OnModeSelect)
	ON_BN_CLICKED(IDC_RADIO_MODE_AGENT, &CWLServerTestDlg::OnModeSelect)
	ON_BN_CLICKED(IDC_BTN_OPEN_CTRL, &CWLServerTestDlg::OnBnClickedOpenCtrl)
    ON_MESSAGE(WM_AGENT_MSG, &CWLServerTestDlg::OnAgentMsg)
    ON_MESSAGE(WM_AGENT_START_REMOTE, &CWLServerTestDlg::OnAgentStartRemote)
	ON_MESSAGE(WM_APP_CLICK_BTN, &CWLServerTestDlg::OnClickBtnPosted)
	ON_MESSAGE(WM_APP_SCENE_RUN, &CWLServerTestDlg::OnSceneRunPosted)




	ON_WM_SYSCOMMAND()




	ON_WM_PAINT()




	ON_WM_QUERYDRAGICON()




	//}}AFX_MSG_MAP




	ON_BN_CLICKED(IDC_BUTTON_REG_REG, &CWLServerTestDlg::OnBnClicked_RegisterClients)




	ON_BN_CLICKED(IDC_BUTTON_HEARTBEAT_AddTask, &CWLServerTestDlg::OnBnClickedButtonHeartbeat_AddTask)








	ON_BN_CLICKED(IDC_BUTTON_REG_RESET, &CWLServerTestDlg::OnBnClicked_ClientReg_Reset)




	ON_BN_CLICKED(IDC_Btn_TestConn, &CWLServerTestDlg::OnBnClicked_PortsTest)








//	ON_WM_DROPFILES()
	ON_BN_CLICKED(IDC_WL_FILE_CHOOSE_BUTTON, &CWLServerTestDlg::OnBnClickedWlFileChooseButton)




//ON_WM_DROPFILES()




ON_BN_CLICKED(IDC_BUTTON_STOP_TASK, &CWLServerTestDlg::OnBnClicked_Lowest_StopTask)




ON_WM_VSCROLL()
















































ON_BN_CLICKED(IDC_OPT_REGISTER_SAMETIME, &CWLServerTestDlg::OnBnClickedOptRegisterSametime)




ON_BN_CLICKED(IDC_RADIO_OS_WINDOWS, &CWLServerTestDlg::OnBnClickedOsWindows)



ON_BN_CLICKED(IDC_RADIO_OS_LINUX, &CWLServerTestDlg::OnBnClickedOsLinux)



ON_BN_CLICKED(IDC_BUTTON_HB_START, &CWLServerTestDlg::OnBnClickedHbStart)



ON_BN_CLICKED(IDC_BUTTON_HB_STOP, &CWLServerTestDlg::OnBnClickedHbStop)



ON_BN_CLICKED(IDC_BUTTON_LOG_ADD, &CWLServerTestDlg::OnBnClickedLogAdd)



ON_BN_CLICKED(IDC_BUTTON_LOG_STOP, &CWLServerTestDlg::OnBnClickedLogStop)



ON_BN_CLICKED(IDC_BUTTON_WL_UPLOAD, &CWLServerTestDlg::OnBnClickedWlUpload)




ON_BN_CLICKED(IDC_BUTTON_UPLOAD_CFG, &CWLServerTestDlg::OnBnClickedUploadCfg)




ON_BN_CLICKED(IDC_CHECK_AUTO_UPLOAD_CFG, &CWLServerTestDlg::OnBnClickedChkAutoUploadCfg)



ON_BN_CLICKED(IDC_BUTTON_WL_STOP2, &CWLServerTestDlg::OnBnClickedWlStop2)



ON_BN_CLICKED(IDC_BUTTON_WL_PREVIEW, &CWLServerTestDlg::OnBnClickedWlPreview)



ON_BN_CLICKED(IDC_BUTTON_VER_MGMT, &CWLServerTestDlg::OnBnClickedVerMgmt)



ON_BN_CLICKED(IDC_BUTTON_LOG_HELP, &CWLServerTestDlg::OnBnClickedLogHelp)







ON_WM_TIMER()



ON_MESSAGE(WM_APP+100, &CWLServerTestDlg::OnAppendLogOutput)




ON_CBN_SELCHANGE(IDC_COMBO_PROJECT_TYPE, &CWLServerTestDlg::OnProjectTypeSelChange)

ON_BN_CLICKED(IDC_BUTTON_RAWPACKET, &CWLServerTestDlg::OnBnClickedRawPacket)
	ON_BN_CLICKED(IDC_BTN_UNSELECT_ALL, &CWLServerTestDlg::OnBnClickedUnselectAll)
	ON_BN_CLICKED(IDC_CHECK_DEBUG, &CWLServerTestDlg::OnBnClickedDebug)
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_MESSAGE(WM_APP+101, &CWLServerTestDlg::OnCfgUploadStatUpdate)
END_MESSAGE_MAP()














 




int Check_FirstIP_TotalRegCount_Overflow(int IPAddrClips[4],int iRegCount)//?1?0??IP?2




{




	//??IP?X.0.0.0,?




	if (IPAddrClips[1] == 0 && IPAddrClips[2] == 0  && IPAddrClips[3] == 0)




	{




		return 0;




	}









	//IP?ж?




	int maxIPAddrClips[4] = {0};




	maxIPAddrClips[3] = (IPAddrClips[3] + iRegCount) % 255;




	maxIPAddrClips[2] = (IPAddrClips[2] + ((IPAddrClips[3] + iRegCount) / 255)) % 255;




	maxIPAddrClips[1] = (IPAddrClips[1] + (IPAddrClips[2] + ((IPAddrClips[3] + iRegCount) / 255)) / 255) % 255;




	maxIPAddrClips[0] = IPAddrClips[0] 




	+ (IPAddrClips[1] + (IPAddrClips[2] + ((IPAddrClips[3] + iRegCount) / 255)) / 255) / 255;









	if (maxIPAddrClips[0] >= 255)//???IP254.254.254.254?




	{




		return 2;




	}









	return 1;




}









void CWLServerTestDlg::PrepareVecClients_UpdateControls()




{









	USES_CONVERSION;




	char* pstr_Tmp_PreviousRegistered_StartIP = T2A(m_strPreviousRegistered_StartIP); 




	int nFirstIP_FromIni[4] = {0};						//?Ini?FirstClientIP--4int




	sscanf(pstr_Tmp_PreviousRegistered_StartIP, "%d.%d.%d.%d", &nFirstIP_FromIni[0],&nFirstIP_FromIni[1],&nFirstIP_FromIni[2],&nFirstIP_FromIni[3]);









	int iTmpRet = Check_FirstIP_TotalRegCount_Overflow(nFirstIP_FromIni,m_iPreviousRegistered_ClientCount);




	if (0 == iTmpRet)




	{




		ToolLog(_T("起始IP地址格式不正确"));




		return;




	}




	else if(2 == iTmpRet)




	{




		ToolLog(_T("注册结束，IP地址超出范围"));




		return;




	}









	int iClientStartNum=_ttoi(m_strPreviousRegistered_StartNum.GetBuffer());









	int i = 0;




	int tmpIPAddrClips[4] = {0};




	CString szThisClientIP=_T("");




	CString szClientID_PrefixNum = _T("");









	CString sThisClientIndex=_T("");









	for ( i = 0; i< m_iPreviousRegistered_ClientCount; i++)




	{




		sThisClientIndex=_T("");




		sThisClientIndex.Format(_T("%04d"),iClientStartNum + i);




		szClientID_PrefixNum = m_strEditCtrl_ToRegisterClient_ClientIDPrefix;




		szClientID_PrefixNum.Append(sThisClientIndex);//???+ClientNum









		tmpIPAddrClips[3] = (nFirstIP_FromIni[3] + i) % 255;




		tmpIPAddrClips[2] = (nFirstIP_FromIni[2] + ((nFirstIP_FromIni[3] + i) / 255)) % 255;




		tmpIPAddrClips[1] = (nFirstIP_FromIni[1] + (nFirstIP_FromIni[2] + ((nFirstIP_FromIni[3] + i) / 255)) / 255) % 255;




		tmpIPAddrClips[0] =  nFirstIP_FromIni[0] + (nFirstIP_FromIni[1] + (nFirstIP_FromIni[2] + ((nFirstIP_FromIni[3] + i) / 255)) / 255) / 255;




		szThisClientIP=_T("");




		szThisClientIP.Format(_T("%d.%d.%d.%d"),tmpIPAddrClips[0],tmpIPAddrClips[1],tmpIPAddrClips[2],tmpIPAddrClips[3]);









		client objTmpClient(szClientID_PrefixNum,szThisClientIP);




		objTmpClient.Client_SetComputerID();
		// v6.5: restore server-assigned devid from INI
		DWORD dwSavedDevID = CProfileConfig::GetProfileConfigInstance()->ReadDevID_FromIni(objTmpClient.GetClientID());
		if (dwSavedDevID != 0) objTmpClient.SetDevID(dwSavedDevID);









		g_nHeartBeatNotSending_ClientCount++; //??ClientCount. ???ù




		g_nMsgLogNotSending_ClientCount++;




		g_nFileLogNotSending_ClientCount++;









		g_vecAllClientObjects.push_back(objTmpClient); 




	}




	




	CString strPreRegCount;




	strPreRegCount.Format(_T("已注册: %d"), m_iPreviousRegistered_ClientCount);




	m_cRegisteredClientCounts.SetWindowText(strPreRegCount);




	  




	{//Client???




		




		//??Client???????????StartNum   IP  




		sThisClientIndex=_T("");




		sThisClientIndex.Format(_T("%04d"),iClientStartNum + i);









		tmpIPAddrClips[3] = (nFirstIP_FromIni[3] + i) % 255;




		tmpIPAddrClips[2] = (nFirstIP_FromIni[2] + ((nFirstIP_FromIni[3] + i) / 255)) % 255;




		tmpIPAddrClips[1] = (nFirstIP_FromIni[1] + (nFirstIP_FromIni[2] + ((nFirstIP_FromIni[3] + i) / 255)) / 255) % 255;




		tmpIPAddrClips[0] =  nFirstIP_FromIni[0] + (nFirstIP_FromIni[1] + (nFirstIP_FromIni[2] + ((nFirstIP_FromIni[3] + i) / 255)) / 255) / 255;




		szThisClientIP=_T("");




		szThisClientIP.Format(_T("%d.%d.%d.%d"),tmpIPAddrClips[0],tmpIPAddrClips[1],tmpIPAddrClips[2],tmpIPAddrClips[3]);




		




		//2.?StartIP (2.2.2.2) ? SetWindowsText




		//m_ctrlBox_ToRegisterClient_FirstClientIP.SetWindowText(szThisClientIP); // v5: ????结束??IP




			 




		//3.SetWindowsText IDPrefix




		GetDlgItem(IDC_EDIT_IDPRE)->SetWindowText(m_strEditCtrl_ToRegisterClient_ClientIDPrefix);









		//4.?StartNum (200+10) ? SetWindowsText 




		GetDlgItem(IDC_EDIT_STARTNUM)->SetWindowText(sThisClientIndex);




	}














	//?  ? ?????  ?




};









BOOL CWLServerTestDlg::OnInitDialog()




{




	CDialog::OnInitDialog();

	// 运行模式：界面单选（主控/被控互斥），默认主控；被控端只等指令
	m_pAgentServer   = NULL;
	m_sAgentScenario.Empty();
	m_nAgentClients  = 0;
	m_nAgentHbMinutes = 7200;
	m_bLocalSceneOn = FALSE;
	m_nLocalPendingCount = 0;
	m_nSceneHbPending = 0;
	m_bAgentRunning  = 0;
	m_bAgentRegRunning = FALSE;
	m_bAgentHbRunning  = FALSE;
	m_bAgentLogRunning = FALSE;
	m_bLogTaskRemote = FALSE;	m_bLogParamsProvided = FALSE;
	m_bAgentModeOn   = FALSE;
	m_nLogEps        = 0;
	m_nCfgQps        = 0;
	m_nFileConc      = 0;
	{
		BOOL bAgent = (g_eAppRole == ROLE_AGENT);
		CheckRadioButton(IDC_RADIO_MODE_CTRL, IDC_RADIO_MODE_AGENT,
			bAgent ? IDC_RADIO_MODE_AGENT : IDC_RADIO_MODE_CTRL);
	}
	ApplyRunMode(TRUE);
	SetTimer(303, 500, NULL);   // 被控模式按钮状态同步（注册/心跳线程可能恢复按钮）









	// ...?????С









	// IDM_ABOUTBOX ???Χ??




	ASSERT((IDM_ABOUTBOX & 0xFFF0) == IDM_ABOUTBOX);




	ASSERT(IDM_ABOUTBOX < 0xF000);









	CMenu* pSysMenu = GetSystemMenu(FALSE);




	if (pSysMenu != NULL)




	{




		BOOL bNameValid;




		CString strAboutMenu;




		bNameValid = strAboutMenu.LoadString(IDS_ABOUTBOX);




		ASSERT(bNameValid);




		if (!strAboutMenu.IsEmpty())




		{




			pSysMenu->AppendMenu(MF_SEPARATOR);




			pSysMenu->AppendMenu(MF_STRING, IDM_ABOUTBOX, strAboutMenu);




		}




	}  









	// ??????ó???????д??




	SetIcon(m_hIcon, TRUE);			// ??




	SetIcon(m_hIcon, FALSE);		// С?









	// TODO: ?????




	DWORD dwStyle = m_listHeartBeat_MainWindow.GetExtendedStyle(); 




	dwStyle |= LVS_EX_FULLROWSELECT /*| LVS_EX_GRIDLINES*/ | LVS_EX_FLATSB | LVS_EX_SUBITEMIMAGES /*| LVS_EX_CHECKBOXES*/; 




	m_listHeartBeat_MainWindow.SetExtendedStyle(dwStyle);




	  m_listLowPart_MainWindow.SetExtendedStyle(dwStyle);









	WORD wVersionRequested;




	WSAData wsaData;




	wVersionRequested = MAKEWORD( 2, 2 );









	int err;




	err = WSAStartup(wVersionRequested, &wsaData);




	if (err != 0 )




	{




		ToolLog(_T("WSAStartup() called failed!"));




		return -1;




	}




	else




	{




		//printf("WSAStartup() called successful!\n");









	}




	CString strHeartBeat_TitleLine;




	CString strLog_MSGFILE_TitleLine;




	    strHeartBeat_TitleLine.Format(_T("序号,50;开始时间,136;客户端数,80;心跳/发送间隔(ms),100;心跳时长(min),0;活跃客户端/消息日志,130;状态,90;更新时间/文件日志,136;失败客户端数,150"));




	  strLog_MSGFILE_TitleLine.Format(_T("序号,50;开始时间,150;客户端数,80; 发送间隔(ms),100;发送时长(min),0;消息日志,130;文件日志,100;状态,100"));









	m_listHeartBeat_MainWindow.SetHeadings(strHeartBeat_TitleLine);




	  m_listLowPart_MainWindow.SetHeadings(strLog_MSGFILE_TitleLine);









	m_listHeartBeat_MainWindow.SetEnableSort(FALSE);




	  m_listLowPart_MainWindow.SetEnableSort(FALSE);









    m_comRegButton_ToRegisterClient_ClientCount.SetWindowText(_T("1"));
        GetDlgItem(IDC_EDIT_STARTNUM)->SetWindowText(_T("1"));









	




	//m_comHB_ClientCount.Create(CBS_DROPDOWNLIST | WS_VISIBLE | WS_CHILD, CRect(10, 10, 150, 300), pParentWnd, IDC_COMBO_BOX);




	m_comHB_ClientCount.AddString(_T("1"));




	m_comHB_ClientCount.AddString(_T("10"));




	m_comHB_ClientCount.AddString(_T("20"));




	m_comHB_ClientCount.AddString(_T("50"));




	m_comHB_ClientCount.AddString(_T("100"));




	m_comHB_ClientCount.AddString(_T("200"));




	m_comHB_ClientCount.AddString(_T("300"));




	m_comHB_ClientCount.AddString(_T("400"));




	m_comHB_ClientCount.AddString(_T("500"));




	m_comHB_ClientCount.AddString(_T("1000"));
	m_comHB_ClientCount.AddString(_T("2000"));




	m_comHB_ClientCount.SetCurSel(0);









	m_comHB_Interval.AddString(_T("30000"));




	m_comHB_Interval.SetCurSel(0);




	









	m_comHB_TotalMinutes.AddString(_T("1"));




	m_comHB_TotalMinutes.AddString(_T("10"));




	m_comHB_TotalMinutes.AddString(_T("15"));




	m_comHB_TotalMinutes.AddString(_T("30"));




	m_comHB_TotalMinutes.AddString(_T("60"));




	m_comHB_TotalMinutes.AddString(_T("120"));




	m_comHB_TotalMinutes.AddString(_T("300"));




	m_comHB_TotalMinutes.AddString(_T("600"));




	m_comHB_TotalMinutes.AddString(_T("1200"));




	m_comHB_TotalMinutes.AddString(_T("2400"));




	m_comHB_TotalMinutes.AddString(_T("4800"));




	m_comHB_TotalMinutes.AddString(_T("7200"));




	m_comHB_TotalMinutes.AddString(_T("14400")); // r8: 10 天，作为新UI默认




	m_comHB_TotalMinutes.SetCurSel(m_comHB_TotalMinutes.GetCount() - 1); // r8: 默认选 14400 分钟 (10 天)

// v5.2: 心跳时长输入框默认 7200 分钟
	if (m_editHbDuration.GetSafeHwnd()) m_editHbDuration.SetWindowText(_T("7200"));



















	m_comAppLog_Task_ClientCount.AddString(_T("1"));




	m_comAppLog_Task_ClientCount.AddString(_T("2"));




	m_comAppLog_Task_ClientCount.AddString(_T("5"));




	m_comAppLog_Task_ClientCount.AddString(_T("10"));




	m_comAppLog_Task_ClientCount.AddString(_T("20"));




	m_comAppLog_Task_ClientCount.AddString(_T("50"));




	m_comAppLog_Task_ClientCount.AddString(_T("100"));




	m_comAppLog_Task_ClientCount.AddString(_T("200"));




	m_comAppLog_Task_ClientCount.AddString(_T("300"));




	m_comAppLog_Task_ClientCount.AddString(_T("400"));




	m_comAppLog_Task_ClientCount.AddString(_T("500"));




	m_comAppLog_Task_ClientCount.AddString(_T("1000"));
	m_comAppLog_Task_ClientCount.AddString(_T("2000"));




	m_comAppLog_Task_ClientCount.SetCurSel(0);









	m_comAppLog_Task_EachClientTotalItems.AddString(_T("5"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("10"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("50"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("100"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("500"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("1000"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("5000"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("10000"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("50000"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("100000"));




	m_comAppLog_Task_EachClientTotalItems.AddString(_T("500000"));




	m_comAppLog_Task_EachClientTotalItems.SetCurSel(0);









	m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("1"));




	m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("2"));




	m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("5"));




	m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("10"));




	m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("20"));




	m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("50"));




	m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("100"));




	//m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("200"));




	//m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("500"));




	//m_comAppLog_Task_EachClientPerSecondItems.AddString(_T("1000"));




	m_comAppLog_Task_EachClientPerSecondItems.SetCurSel(0);









	g_WLServerTestDlg = this;




	




	m_bRegisterSameTime_Now = FALSE;




	m_EditRegFailCD.SetWindowText(_T("30"));




	m_ulSametimeRegister_UploadWLCount = 0;




	









	/*??



	SCROLLINFO ScrInfo;



	GetScrollInfo(SB_VERT, &ScrInfo, SIF_ALL);



	ScrInfo.nPage = 10; //??



	ScrInfo.nMax = 100; //ùλ?0C100



	SetScrollInfo(SB_VERT, &ScrInfo, SIF_ALL);




	*/














	SCROLLINFO si;



	si.cbSize = sizeof(SCROLLINFO);



	si.fMask = SIF_ALL;




	GetScrollInfo(SB_VERT, &si);









	// Modify the scroll range and page size values to hide the scrollbar




	si.nPos = 0;




	si.nMin = 0;




	si.nMax = 0;




	si.nPage = 1;




	// Set the modified scroll info to hide the scrollbar




	SetScrollInfo(SB_VERT, &si, TRUE);



















	m_ServerIPAddress.SetWindowText(m_strServerIP); 




	  m_ServerRegPort.SetWindowText(m_strServerPort);




	   m_ServerHBPort.SetWindowText(m_strServerPortHB);
	   m_ServerHBPort.SetReadOnly(TRUE);









	//1.?????




	m_iPreviousRegistered_ClientCount = CProfileConfig::GetProfileConfigInstance()->ReadTotalClientCount_FromIni();//?У???-1




	if (m_iPreviousRegistered_ClientCount > 0)




	{




		




		g_nTotalRegistered_ClientCount = 0;   // v22: history stays in m_iPreviousRegistered_ClientCount, not counted as this-run//lzq:Dlg?????????Ini-->g_nTotalRegistered_ClientCount




	




		//2.?StartIP




		m_strPreviousRegistered_StartIP = CProfileConfig::GetProfileConfigInstance()->ReadClientStartIp_FromIni();




		if (0 != m_strPreviousRegistered_StartIP.GetLength())




		{




			




			//m_cFirstClientIP_CtrBox.SetWindowText(csFirstClientIp_FromIni);




		}




		else




		{




			m_strPreviousRegistered_StartIP = g_strDefaultStartIP;









			CProfileConfig::GetProfileConfigInstance()->WriteClientStartIp_ToIni(g_strDefaultStartIP);




		}




		//3.?IDPrefix




		m_strEditCtrl_ToRegisterClient_ClientIDPrefix = CProfileConfig::GetProfileConfigInstance()->ReadEachClientIdPrefix_FromIni();




		if(0 != m_strEditCtrl_ToRegisterClient_ClientIDPrefix.GetLength())




		{




			




		}




		else




		{




			m_strEditCtrl_ToRegisterClient_ClientIDPrefix = g_strDefaultPrefix;









			CProfileConfig::GetProfileConfigInstance()->WriteClientIdPrefix_ToIni(g_strDefaultPrefix);	




		}




		//4.?StartNum




		m_strPreviousRegistered_StartNum = CProfileConfig::GetProfileConfigInstance()->ReadClientStartNum_FromIni();




		if( 0 != m_strPreviousRegistered_StartNum.GetLength())




		{




			




		}




		else




		{




			m_strPreviousRegistered_StartNum = g_strDefaultStartNum;









			CProfileConfig::GetProfileConfigInstance()->WriteClientStartNum_ToIni(g_strDefaultStartNum);




		}









		PrepareVecClients_UpdateControls();//lzq:Dlg????????????Client?????????? FileLog MsgLog(??з?)




	}




	else




	{




		m_iPreviousRegistered_ClientCount = 0;




		   g_nTotalRegistered_ClientCount = 0;









		CString strTmp;




		strTmp.Format(_T("已注册: %d"),g_nTotalRegistered_ClientCount);




		m_cRegisteredClientCounts.SetWindowText(strTmp);














		CProfileConfig::GetProfileConfigInstance()->WriteClientIdPrefix_ToIni(g_strDefaultPrefix);




		CProfileConfig::GetProfileConfigInstance()->WriteClientStartIp_ToIni(g_strDefaultStartIP);




		CProfileConfig::GetProfileConfigInstance()->WriteClientStartNum_ToIni(g_strDefaultStartNum);









		GetDlgItem(IDC_EDIT_IDPRE)->SetWindowText(g_strDefaultPrefix);




		GetDlgItem(IDC_EDIT_STARTNUM)->SetWindowText(g_strDefaultStartNum);




		m_ctrlBox_ToRegisterClient_FirstClientIP.SetWindowText(g_strDefaultStartIP);




 




 




		CProfileConfig::GetProfileConfigInstance()->WriteTotalClientCount_ToIni(m_iPreviousRegistered_ClientCount);   //???????????-1д0PreviousRegisteredClientCount=0
		CProfileConfig::GetProfileConfigInstance()->ClearAllDevIDs_FromIni();  // v6.5




	}













	// === Phase 4: New UI initialization ===



	// ProjectType Combo



	m_comboProjectType.AddString(_T("IEG"));



	m_comboProjectType.AddString(_T("EDR"));



	m_comboProjectType.SetCurSel(0);







	ApplyProjectTypeSelection(); // ??? IEG ??

	// Disable Visual Styles on buttons for custom coloring via OnCtlColor
	HMODULE hUxTheme = ::LoadLibrary(_T("uxtheme.dll"));
	if (hUxTheme)
	{
		typedef HRESULT (WINAPI *pfnSetWindowTheme)(HWND, LPCWSTR, LPCWSTR);
		pfnSetWindowTheme fnSetWindowTheme = (pfnSetWindowTheme)::GetProcAddress(hUxTheme, "SetWindowTheme");
		if (fnSetWindowTheme)
		{
			UINT themeBtns[] = { IDC_BUTTON_REG_REG, IDC_BUTTON_REG_RESET,
				IDC_BUTTON_HB_START, IDC_BUTTON_HB_STOP,
				IDC_BUTTON_LOG_ADD, IDC_BUTTON_LOG_STOP,
				IDC_BUTTON_STOP_TASK, IDC_BUTTON_WL_UPLOAD, IDC_BUTTON_WL_STOP2, IDC_BUTTON_WL_PREVIEW };
			for (int i = 0; i < _countof(themeBtns); ++i)
			{
				fnSetWindowTheme(::GetDlgItem(m_hWnd, themeBtns[i]), L"", L"");
				GetDlgItem(themeBtns[i])->InvalidateRect(NULL, TRUE);
			}
		}
		::FreeLibrary(hUxTheme);
	}









	// ???????????????????????????????棨RC ???δ?????
// t7: load cfg-upload settings (auto-upload switch + retry params) from INI
LoadCfgUploadSettingsFromIni();

// OS Type: default Windows



	m_radioOsWin.SetCheck(BST_CHECKED);



	m_radioOsLinux.SetCheck(BST_UNCHECKED);







	// Load client version combo (Windows list by default)



	LoadClientVersionCombo();







	// HB Interval default



	m_editHbInterval.SetWindowText(_T("30000"));







	// Log send defaults



	m_editLogTotal.SetWindowText(_T("1000"));



	m_editHttpsCount.SetWindowText(_T("0"));



	m_editHttpsEps.SetWindowText(_T("0"));



	m_editTcpCount.SetWindowText(_T("5"));



	m_editTcpEps.SetWindowText(_T("1"));



	m_editTcpHit.SetWindowText(_T("71"));







	// Whitelist concurrency default



	m_editWlConcurrent.SetWindowText(_T("4"));







	// HB badge default










	// OsInfo text



	UpdateOsInfoText();







	// Linux HB thread control



	m_bLinuxHbRunning = FALSE;



	m_hLinuxHbThread = NULL;







	// Start 1-second stats refresh timer



	SetTimer(1, 1000, NULL);

	// UI Theming: color brushes + fonts
	m_hBrushDlg   = ::CreateSolidBrush(RGB(242, 245, 250));
	m_hBrushWhite = ::CreateSolidBrush(RGB(255, 255, 255));
	LOGFONT lf = {};
	lf.lfHeight    = -10;
	lf.lfWeight    = FW_BOLD;
	lf.lfCharSet   = GB2312_CHARSET;
	_tcscpy_s(lf.lfFaceName, LF_FACESIZE, _T("Microsoft YaHei UI"));
	m_fontBold.CreateFontIndirect(&lf);
	lf.lfWeight    = FW_NORMAL;
	m_fontNormal.CreateFontIndirect(&lf);
	for (CWnd* pCh = GetWindow(GW_CHILD); pCh; pCh = pCh->GetWindow(GW_HWNDNEXT))
	{
		TCHAR szCls[64] = {};
		::GetClassName(pCh->GetSafeHwnd(), szCls, 64);
		if (_tcsicmp(szCls, _T("Button")) == 0)
		{
			LONG st = ::GetWindowLong(pCh->GetSafeHwnd(), GWL_STYLE);
			if ((st & BS_TYPEMASK) == BS_GROUPBOX)
				pCh->SetFont(&m_fontBold, FALSE);
			else
				pCh->SetFont(&m_fontNormal, FALSE);
		}
		else
			pCh->SetFont(&m_fontNormal, FALSE);
	}

	return TRUE;  // ???? TRUE




}









void CWLServerTestDlg::OnSysCommand(UINT nID, LPARAM lParam)




{




	if ((nID & 0xFFF0) == IDM_ABOUTBOX)




	{




		CAboutDlg dlgAbout;




		dlgAbout.DoModal();




	}




	else




	{




		CDialog::OnSysCommand(nID, lParam);




	}




}









//  ?С????




//  ??????/??? MFC ?ó




//  ????????ɡ









void CWLServerTestDlg::OnPaint()




{




	if (IsIconic())




	{




		CPaintDC dc(this); // ????????









		SendMessage(WM_ICONERASEBKGND, reinterpret_cast<WPARAM>(dc.GetSafeHdc()), 0);









		// ???о




		int cxIcon = GetSystemMetrics(SM_CXICON);




		int cyIcon = GetSystemMetrics(SM_CYICON);




		CRect rect;




		GetClientRect(&rect);




		int x = (rect.Width() - cxIcon + 1) / 2;




		int y = (rect.Height() - cyIcon + 1) / 2;









		// ?




		dc.DrawIcon(x, y, m_hIcon);




	}




	else




	{




		CDialog::OnPaint();




	}




}









//??С??????ù??




HCURSOR CWLServerTestDlg::OnQueryDragIcon()




{




	return static_cast<HCURSOR>(m_hIcon);




}









BOOL CWLServerTestDlg::CreateGuidString(LPTSTR lpGuid)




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









	_stprintf(lpGuid, _T("%04d"),rand()%10000);














	return TRUE;




}









BOOL CWLServerTestDlg::CheckServer_IP_Port_HBPort_NotEmpty()




{




	UpdateData(TRUE);




	if (0 == m_strServerIP.GetLength() || 0 == m_strServerPort.GetLength()|| 0 == m_strServerPortHB.GetLength())




	{




		return FALSE;




	}









	return TRUE;




}









BOOL CWLServerTestDlg::RegisterClientToServer(CString szComputerID, CString szClientID,CString szClientIP, DWORD* pdwOutDevID)




{
	// v6: ?????? UI ??е?汾?? OS
	CString strVer = _T("V300R011C01B090");
	int nSel = m_comboClientVersion.GetCurSel();
	if (nSel >= 0) m_comboClientVersion.GetLBText(nSel, strVer);
	BOOL bLinux = (m_radioOsLinux.GetCheck() == BST_CHECKED);
	CString strOS = bLinux ? _T("Linux centos7") : _T("Windows 10");





	CSendInfoToServer SendInfoToServer(m_strServerIP, m_strServerPort,m_strEditCtrl_ToRegisterClient_ClientIDPrefix);




	// v30: 注册前探测平台端口，失败时记录错误码，区分“地址/端口错”与“网络不通”
	{
		USES_CONVERSION;
		SOCKET sProbe = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (sProbe != INVALID_SOCKET)
		{
			sockaddr_in saProbe = { 0 };
			saProbe.sin_family = AF_INET;
			saProbe.sin_port = htons((u_short)_ttoi(m_strServerPort));
 			saProbe.sin_addr.S_un.S_addr = ::inet_addr(CT2A(m_strServerIP));
			int nPRet = ::connect(sProbe, (sockaddr*)&saProbe, sizeof(saProbe));
			int nPErr = (nPRet == 0) ? 0 : ::WSAGetLastError();
			::closesocket(sProbe);
			if (nPRet != 0)
			{
				CString sProbe;
				sProbe.Format(_T("平台探测失败：%s:%s 不可达（err=%d；10061 端口未监听/被拒，10060 超时，11001 解析失败）"),
					(LPCTSTR)m_strServerIP, (LPCTSTR)m_strServerPort, nPErr);
				AppendLogOutput(sProbe);
				DebugTrace(W2A(sProbe));
			}
		}
	}
	BOOL bRegRet = SendInfoToServer.RegisterClientToServer(szComputerID,szClientID,szClientIP,strVer,strOS, pdwOutDevID);
	USES_CONVERSION;
	CString sDbg;
	sDbg.Format(_T("REG result=%d client=%s ip=%s platform=%s:%s ver=%s"),
		bRegRet ? 1 : 0, (LPCTSTR)szClientID, (LPCTSTR)szClientIP,
		(LPCTSTR)m_strServerIP, (LPCTSTR)m_strServerPort, (LPCTSTR)strVer);
	DebugTrace(W2A(sDbg));
	return bRegRet;




}









BOOL CWLServerTestDlg::SendHeartbeatToserver_TCP(client& pCurClient,SOCKET sock)




{




	CSendInfoToServer SendInfoToServer(m_strServerIP, m_strServerPortHB,m_strEditCtrl_ToRegisterClient_ClientIDPrefix);
	SendInfoToServer.m_WindowsOSVersion = (m_radioOsLinux.GetCheck() == BST_CHECKED) ? _T("Linux centos7") : _T("Windows 10");



	return SendInfoToServer.SendHeartbeatToserverTCP(pCurClient,sock);




}









DWORD CWLServerTestDlg::RecvHeartBeatBack_TCP(SOCKET sockRecv)




{




    CSendInfoToServer SendInfoToServer(m_strServerIP, m_strServerPortHB,m_strEditCtrl_ToRegisterClient_ClientIDPrefix);




    return SendInfoToServer.RecvHeartbeat(sockRecv);




}









BOOL CWLServerTestDlg::SendHeartbeat(client& curClient)




{




    CSendInfoToServer SendInfoToServer(m_strServerIP, m_strServerPort,m_strEditCtrl_ToRegisterClient_ClientIDPrefix);
    SendInfoToServer.m_WindowsOSVersion = (m_radioOsLinux.GetCheck() == BST_CHECKED) ? _T("Linux centos7") : _T("Windows 10");



    return SendInfoToServer.SendHeartbeat(curClient);




}









//added by lzq




//added by lzq:MAY19 \/




BOOL CWLServerTestDlg::SendUsingHBPort_ThreatLog(client& pCurClient,SOCKET sock)




{




	CSendInfoToServer SendInfoToServer(m_strServerIP, m_strServerPortHB,m_strEditCtrl_ToRegisterClient_ClientIDPrefix);




	m_logBucket.Acquire();   // 令牌桶限速（log_eps<=0 时不限）
	return SendInfoToServer.SendThreatLog_ToserverTCP(pCurClient,sock);




}









DWORD CWLServerTestDlg::RecvHeartBeatBack_TCP_ThreatLog(SOCKET sockRecv) //lzq:wy




{




	CSendInfoToServer SendInfoToServer(m_strServerIP, m_strServerPortHB,m_strEditCtrl_ToRegisterClient_ClientIDPrefix);




	return SendInfoToServer.RecvThreatLog_(sockRecv);




}









BOOL CWLServerTestDlg::SendHeartbeat_ThreatLog(client& curClient)//lzq:wy




{




	CSendInfoToServer SendInfoToServer(m_strServerIP, m_strServerPort,m_strEditCtrl_ToRegisterClient_ClientIDPrefix);
	SendInfoToServer.m_WindowsOSVersion = (m_radioOsLinux.GetCheck() == BST_CHECKED) ? _T("Linux centos7") : _T("Windows 10");



	return SendInfoToServer.SendHeartbeat(curClient);




}









unsigned int ThreadFunc_HeartbeatSend_JustSend(PVOID JustSend) //??




{




    ULONGLONG ulHBTotal_MilSeconds = 600*60*1000;	




    ULONGLONG ulTime_First = GetTickCount();//???СulHBTotalMilSec




    ULONGLONG ulTime_Second = 0; //added by lzq;




    ULONGLONG ulTime_During = 0; //added by lzq;




    PJUST_SEND_HEART pJustSend = (PJUST_SEND_HEART)JustSend;




    client *cclient = (client *)pJustSend->pClient;









    SOCKET sock = INVALID_SOCKET;




    CSendInfoToServer* pSendInfo = new CSendInfoToServer;









    pSendInfo->CreateConnection(sock,g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);









    do 




    {  




        if(!g_WLServerTestDlg->SendHeartbeatToserver_TCP(*cclient,sock))




        {




            pSendInfo->CreateConnection(sock,g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);




            if(!g_WLServerTestDlg->SendHeartbeatToserver_TCP(*cclient,sock))




            {




                WriteError(_T("ST:HB SendHeartbeatToserver_TCP second time fails!"));
                cclient->Client_SetOnline(FALSE);  // t4: send fail -> offline




            }




            else




            {




                WriteInfo(_T("ST:HB SendHeartbeatToserver_TCP successes but at second time!"));




            }




        }




        else




        {




            WriteInfo(_T("ST:HB SendHeartbeatToserver_TCP successes at first time!"));




        }









        DWORD dwRet = g_WLServerTestDlg->RecvHeartBeatBack_TCP(sock);




        if (HEARTBEAT_CMD_BACK == dwRet)




        {




            WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP returns HEARTBEAT_CMD_BACK!"));
            g_WLServerTestDlg->OnClientOnlineEdgeDetected(*cclient);  // t4: heartbeat ack -> online edge




        }




        else if (HEARTBEAT_CMD_POLCY == dwRet)




        {




            WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP returns HEARTBEAT_CMD_POLCY!"));
            g_WLServerTestDlg->OnClientOnlineEdgeDetected(*cclient);  // t4: policy reply -> online edge




            dwRet = g_WLServerTestDlg->SendHeartbeat(*cclient);//??https,??ó????




            if (ERROR_SUCCESS != dwRet)




            {




                WriteError(_T("ST:HB CWLHeartBeat::instance()->sendHeartBeat() get policy change failed!"));	             




            }




        }




        else if (HEARTBEAT_CMD_NOREGISTER == dwRet)//δ?




        {




            WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP returns HEARTBEAT_CMD_NOREGISTER!"));




            pSendInfo->CloseConnection(sock);





            DWORD dwDevID = 0;            if (g_WLServerTestDlg->RegisterClientToServer(cclient->Client_GetComputerID(),




                cclient->GetClientID(),




                cclient->GetClientIP(), &dwDevID))




            {




                cclient->Client_SetRegistered(TRUE);
                if (dwDevID != 0) { cclient->SetDevID(dwDevID); CProfileConfig::GetProfileConfigInstance()->WriteDevID_ToIni(cclient->GetClientID(), dwDevID); }




                pSendInfo->CreateConnection(sock,g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);




                g_WLServerTestDlg->SendHeartbeatToserver_TCP(*cclient,sock);




                WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP Re RegisterClientToServer Succ!"));
                g_WLServerTestDlg->OnClientOnlineEdgeDetected(*cclient, TRUE);  // t4: register ok -> online edge (force trigger for optional callback)




            }




            else




            {




                cclient->Client_SetRegistered(FALSE);




                WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP Re RegisterClientToServer Fail!"));
                cclient->Client_SetOnline(FALSE);  // t4: re-register fail -> offline




            }




        }




        else




        {




            WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP returns neither!"));
            cclient->Client_SetOnline(FALSE);  // t4: unexpected reply -> offline




        }









        if (g_bStopTask) break; // v9: ????????
        if (g_bStopTask) break; // v9: ????????
        { for (int _si=0;_si<300&&!g_bStopTask;_si++) Sleep(100); } //v13: cancellable 30s









        ulTime_Second = GetTickCount();




        ulTime_During = ulTime_Second - ulTime_First;









        if ( ulTime_During > ulHBTotal_MilSeconds)//lzq:??




        {




            WriteInfo(_T("ST:HB Actual during time:%lld;Interval time %lld"),ulTime_During,ulHBTotal_MilSeconds);




            break;




        }




        




        if (pJustSend->bExit)




        {




            break;




        }









    } while ( 1 );









    pSendInfo->CloseConnection(sock);




    delete pSendInfo;




    pSendInfo=NULL;









    _endthreadex( 0 );









    return 0;




}









unsigned int ThreadFunc_Register_SameTime(PVOID pIndex)




{




    if (!pIndex)




    {




        return 0;




    }




    




    client *pClient = (client *)pIndex;




    




    CString strThreadCount_RegSameTime;




    g_singleLockGManage.Lock();




    g_iThreadCount_RegSameTime ++;




    strThreadCount_RegSameTime.Format(_T("%d"),g_iThreadCount_RegSameTime);




    g_WLServerTestDlg->m_RegisterThreadCount.SetWindowText(strThreadCount_RegSameTime);




    g_singleLockGManage.Unlock();




    




    CString strRegFailCD;




    int iRegFailCD = 0;




    g_WLServerTestDlg->m_EditRegFailCD.GetWindowText(strRegFailCD);




    if (strRegFailCD.GetLength() > 0)




    {




        iRegFailCD = _ttoi(strRegFailCD.GetBuffer());




    }




    




    if (iRegFailCD <= 0)




    {




        iRegFailCD = 30;




    }




    




    while(TRUE)




    {




        if (!g_WLServerTestDlg->m_bRegisterSameTime_Now)




        {




            Sleep(200);




            continue;




        }




        




        WriteInfo(_T("RegisterClientToServer Begin, ClientID = %s"), pClient->GetClientID().GetBuffer());

        DWORD dwDevID = 0;




        if (g_WLServerTestDlg->RegisterClientToServer(pClient->Client_GetComputerID(),pClient->GetClientID(),pClient->GetClientIP(), &dwDevID))




        {




            WriteInfo(_T("RegisterClientToServer Success, ClientID = %s"), pClient->GetClientID().GetBuffer());




            




            ::InterlockedIncrement((LONG*)&g_nTotalRegistered_ClientCount); // v5.3: 并发原子递增，修复多线程注册时计数丢更新









            g_nHeartBeatNotSending_ClientCount++;









            g_nMsgLogNotSending_ClientCount++;




            g_nFileLogNotSending_ClientCount++;









            pClient->Client_SetRegistered(TRUE);
            if (dwDevID != 0) { pClient->SetDevID(dwDevID); CProfileConfig::GetProfileConfigInstance()->WriteDevID_ToIni(pClient->GetClientID(), dwDevID); }




            




            CString strTmpRegisteredClientCount;




            




            g_singleLockGManage.Lock();




            




            strTmpRegisteredClientCount.Format(_T("已注册: %d"), g_nTotalRegistered_ClientCount);




            g_WLServerTestDlg->m_cRegisteredClientCounts.SetWindowText(strTmpRegisteredClientCount);




            g_iThreadCount_RegSameTime --;




            strThreadCount_RegSameTime.Format(_T("%d"),g_iThreadCount_RegSameTime);




            g_WLServerTestDlg->m_RegisterThreadCount.SetWindowText(strThreadCount_RegSameTime);




            




            g_singleLockGManage.Unlock();




            




            break;




        }




        




        WriteInfo(_T("RegisterClientToServer Failed, ClientID = %s"), pClient->GetClientID().GetBuffer());




        




        Sleep(iRegFailCD * 1000);




    }




    




    if (FALSE)




    {




        //???




        PJUST_SEND_HEART pJustSend = (PJUST_SEND_HEART)malloc(sizeof(JUST_SEND_HEART));




        pJustSend->pClient = pIndex;




        pJustSend->bExit = FALSE;




        AfxBeginThread((AFX_THREADPROC)ThreadFunc_HeartbeatSend_JustSend, pJustSend, THREAD_PRIORITY_NORMAL, 0, 0, NULL); 




        




        CString strWhiteListFilePath = _T("");




        g_WLServerTestDlg->m_WLFilePathEdit.GetWindowText(strWhiteListFilePath);









        CSendInfoToServer SendInfoToServer(g_WLServerTestDlg->m_strServerIP, g_WLServerTestDlg->m_strServerPort,g_WLServerTestDlg->m_strEditCtrl_ToRegisterClient_ClientIDPrefix);









        BOOL bRet = SendInfoToServer.Send_FileLog_WL_ToServer(pClient->Client_GetComputerID().GetBuffer(), strWhiteListFilePath);




        if (bRet)




        {




            CString strWL_Success_Count = _T("");




            




            g_singleLockApplogCount.Lock();




            




            g_WLServerTestDlg->m_ulSametimeRegister_UploadWLCount++;




            strWL_Success_Count.Format(_T("%d"), g_WLServerTestDlg->m_ulSametimeRegister_UploadWLCount);




            g_WLServerTestDlg->m_StaticUploadWLCount.SetWindowText(strWL_Success_Count);




            




            g_singleLockApplogCount.Unlock();




        }




        




        pJustSend->bExit = TRUE;




    }









    _endthreadex( 0 );









    return 0;




}














//added by lzq:/\




 




// ---- R5: fixed-size registration pool (replaces one thread per client) ----
struct REG_POOL_ARG
{
    int nStart;
    int nEnd;
};

static LONG s_nRegPoolWorkers = 0;
static LONG s_nRegPoolClients = 0;
static LONG s_nRegPoolBase    = 0;

unsigned int ThreadFunc_Register_Pool(PVOID pArgument)
{
    REG_POOL_ARG* pArg = (REG_POOL_ARG*)pArgument;
    if (!pArg) return 0;
    for (int i = pArg->nStart; i < pArg->nEnd; ++i)
    {
        if (!g_WLServerTestDlg->m_bRegisterSameTime_Now)
        {
            g_WLServerTestDlg->AppendLogOutput(_T("注册已停止：未执行的客户端按失败计入。"));
            break;
        }
        ThreadFunc_Register_SameTime((PVOID)&g_vecAllClientObjects[i]);
    }
    delete pArg;
    if (0 == ::InterlockedDecrement(&s_nRegPoolWorkers))
    {
        int nClients = (int)s_nRegPoolClients;
        int nSuccess = (int)g_nTotalRegistered_ClientCount - (int)s_nRegPoolBase;
        if (nSuccess < 0) nSuccess = 0;
        int nFail = nClients - nSuccess;
        if (nFail < 0) nFail = 0;
        g_WLServerTestDlg->m_bRegisterSameTime_Now = FALSE;
        CString sDone;
        sDone.Format(_T("注册完成（并发池）：本次成功 %d 台，失败 %d 台（累计 %d 台）。"),
            nSuccess, nFail, (int)g_nTotalRegistered_ClientCount);
        g_WLServerTestDlg->AppendLogOutput(sDone);
    }
    return 0;
}

void CWLServerTestDlg::OnBnClicked_RegisterClients() //lzq:????




{
	UpdateData(TRUE);   // 控件→成员：用界面当前值，避免沿用 ini/上次的旧端口
	// 本次注册统计基线（远程/手动均按本次结果汇报，避免累计值混淆）
	int nRegBase = (int)g_nTotalRegistered_ClientCount;
	int nRegFailThisRun = 0;










	if (!CheckServer_IP_Port_HBPort_NotEmpty())




	{




		ToolLog(_T("请输入客户端信息"));




		return;




	}




	if (0 == m_strEditCtrl_ToRegisterClient_ClientIDPrefix.GetLength())




	{




		ToolLog(_T("请输入客户端ID前缀"));




		return;




	}









	// 远程调用时补齐默认前缀与起始 IP，避免空值导致注册失败
	if (m_bRemoteInvoke)
	{
		UpdateData(TRUE);   // v22: remote invoke must sync controls->members like a real click
		if (m_strServerIP.IsEmpty() || m_strServerIP == _T("0.0.0.0"))
		{
			AppendLogOutput(_T("远程注册中止：平台地址为空。请先在主控点「同步」下发平台地址/端口。"));
			return;
		}
		if (m_strEditCtrl_ToRegisterClient_ClientIDPrefix.IsEmpty())
			m_strEditCtrl_ToRegisterClient_ClientIDPrefix = _T("client");
	}

	CString strRegClientCount;




	m_comRegButton_ToRegisterClient_ClientCount.GetWindowText(strRegClientCount);









	int iNeedToRegClientCount = _ttoi(strRegClientCount);




	if (iNeedToRegClientCount <= 0)




	{




		ToolLog(_T("注册未执行：注册台数为 0，请先下发配置或填写台数"));




		return;




	}









	CString strFirstClientIPToRegister;




	m_ctrlBox_ToRegisterClient_FirstClientIP.GetWindowText(strFirstClientIPToRegister);




	if (0 == strFirstClientIPToRegister.GetLength())




	{




		ToolLog(_T("请输入起始IP地址"));




		return;




	}









	USES_CONVERSION;




	char* pcFirstClientIPToRegister = T2A(strFirstClientIPToRegister); 




	int IPAddrClips_FourInt[4] = {0};




	sscanf(pcFirstClientIPToRegister, "%d.%d.%d.%d", &IPAddrClips_FourInt[0],&IPAddrClips_FourInt[1],&IPAddrClips_FourInt[2],&IPAddrClips_FourInt[3]);









	if (0 == Check_FirstIP_TotalRegCount_Overflow(IPAddrClips_FourInt,iNeedToRegClientCount))




	{




		ToolLog(_T("起始IP地址格式不正确"));




		return;




	}




	else if(2 == Check_FirstIP_TotalRegCount_Overflow(IPAddrClips_FourInt,iNeedToRegClientCount))




	{




		ToolLog(_T("注册结束，IP地址超出范围"));




		return;




	}




	




		// 远程/本机起压统一走并发池：客户端对象立即入库、不弹模态框、不阻塞界面
	{
		CString sEvtReg;
		sEvtReg.Format(_T("开始注册 %d 台（前缀 %s，起始IP %s，平台 %s:%s）"), iNeedToRegClientCount,
			(LPCTSTR)m_strEditCtrl_ToRegisterClient_ClientIDPrefix, (LPCTSTR)strFirstClientIPToRegister,
			(LPCTSTR)m_strServerIP, (LPCTSTR)m_strServerPort);
		AppendLogOutput(sEvtReg);
		{ USES_CONVERSION; DebugTrace(W2A(sEvtReg)); }
	}

	BOOL bRegisterSameTime = m_bRegisterSameTime.GetCheck();
	if (m_bRemoteInvoke && bRegisterSameTime && iNeedToRegClientCount <= 200)
	{
		bRegisterSameTime = FALSE;
		AppendLogOutput(_T("远程注册：小规模（≤200 台）走逐台路径，逐条输出结果。"));
	}




	




	if (bRegisterSameTime)




	{




        if (FALSE /*removed*/)




        {




            CString strWhiteListFilePath = _T("");




            m_WLFilePathEdit.GetWindowText(strWhiteListFilePath);









            if(!PathFileExists(strWhiteListFilePath))




            {




                ToolLog(_T("请选择文件路径"));




                return;




            }




        }




        else




        {




        }




	}









					  GetDlgItem(IDC_BUTTON_REG_REG)->EnableWindow(FALSE);




					GetDlgItem(IDC_BUTTON_REG_RESET)->EnableWindow(FALSE);




			GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask)->EnableWindow(FALSE);




	



			   GetDlgItem(IDC_WL_FILE_CHOOSE_BUTTON)->EnableWindow(FALSE);




	




	//???? --> ? client




	int iClientStartNum= _ttoi(m_strEditCtrl_ToRegisterClient_StartNum.GetBuffer());//DDE




	int i = 0;




	int EachClient_UniqueIP[4] = {0};









	CString szUniqueClientID = m_strEditCtrl_ToRegisterClient_ClientIDPrefix;




	CString sThisClientIndex=_T("");




	CString szUniqueClientIP=_T("");




    




    if (bRegisterSameTime)




    {




        ((CStatic *)GetDlgItem(IDC_STATIC_RegisteredThreadCount))->ShowWindow(SW_SHOW);




        m_RegisterThreadCount.ShowWindow(SW_SHOW);




        g_vecAllClientObjects.clear();
        ClearSocketTable();




        g_vecAllClientObjects.reserve(iNeedToRegClientCount + 1);
        InitSocketTable(iNeedToRegClientCount);




        ((CStatic *)GetDlgItem(IDC_STATIC_UPLOADWLCount))->ShowWindow(SW_SHOW);




        ((CStatic *)GetDlgItem(IDC_UPLOADWLCOUNT))->ShowWindow(SW_SHOW);




    }




    else




    {  




        ((CStatic *)GetDlgItem(IDC_STATIC_RegisteredThreadCount))->ShowWindow(SW_HIDE);




        m_RegisterThreadCount.ShowWindow(SW_HIDE);




        ((CStatic *)GetDlgItem(IDC_STATIC_UPLOADWLCount))->ShowWindow(SW_HIDE);




        ((CStatic *)GetDlgItem(IDC_UPLOADWLCOUNT))->ShowWindow(SW_HIDE);




    }




    




	for (i=0; i<iNeedToRegClientCount; i++)




	{




		sThisClientIndex=_T("");




		sThisClientIndex.Format(_T("%04d"),iClientStartNum + i);




		szUniqueClientID = m_strEditCtrl_ToRegisterClient_ClientIDPrefix;




		szUniqueClientID.Append(sThisClientIndex);




		




		EachClient_UniqueIP[3] = (IPAddrClips_FourInt[3] + i) % 255;




		EachClient_UniqueIP[2] = (IPAddrClips_FourInt[2] + ((IPAddrClips_FourInt[3] + i) / 255)) % 255;




		EachClient_UniqueIP[1] = (IPAddrClips_FourInt[1] + (IPAddrClips_FourInt[2] + ((IPAddrClips_FourInt[3] + i) / 255)) / 255) % 255;




		EachClient_UniqueIP[0] = IPAddrClips_FourInt[0]  + (IPAddrClips_FourInt[1] + (IPAddrClips_FourInt[2] + ((IPAddrClips_FourInt[3] + i) / 255)) / 255) / 255;




		szUniqueClientIP=_T("");




		szUniqueClientIP.Format(_T("%d.%d.%d.%d"),EachClient_UniqueIP[0],EachClient_UniqueIP[1],EachClient_UniqueIP[2],EachClient_UniqueIP[3]);




							




		client clientTemp(szUniqueClientID,szUniqueClientIP);




		clientTemp.Client_SetComputerID();




		




		if (bRegisterSameTime)




		{




		    g_vecAllClientObjects.push_back(clientTemp);




		    client& clt = g_vecAllClientObjects.back();









            // R5: registration handled by fixed-size pool launched below




            // R5: removed 20ms stagger; pool replaces transient threads




		}




		else




		{




            if (RegisterClientToServer(clientTemp.Client_GetComputerID(),szUniqueClientID,szUniqueClientIP))




            {




                ::InterlockedIncrement((LONG*)&g_nTotalRegistered_ClientCount); // v5.3: 并发原子递增









                g_nHeartBeatNotSending_ClientCount++;









                g_nMsgLogNotSending_ClientCount++;




                g_nFileLogNotSending_ClientCount++;









                clientTemp.Client_SetRegistered(TRUE);




                g_vecAllClientObjects.push_back(clientTemp);




            }




            else




            {




                if (m_bRemoteInvoke)
                {
                    ++nRegFailThisRun;
                    CString sFailMsg;
					sFailMsg.Format(_T("远程注册失败：%s / %s → 平台 %s:%s（检查平台地址、端口与网络；被控端可勾选 Debug 日志）"),
						(LPCTSTR)szUniqueClientID, (LPCTSTR)szUniqueClientIP,
						(LPCTSTR)m_strServerIP, (LPCTSTR)m_strServerPort);
					AppendLogOutput(sFailMsg);
                    continue;
                }
                ToolLog(_T("注册失败"));




                if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_REG_REG)->EnableWindow(TRUE);




                if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_REG_RESET)->EnableWindow(TRUE);




                if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask)->EnableWindow(TRUE);




                



                GetDlgItem(IDC_WL_FILE_CHOOSE_BUTTON)->EnableWindow(TRUE);









                return;




            }




            




            CString strTmpRegisteredClientCount;




            strTmpRegisteredClientCount.Format(_T("已注册: %d"), g_nTotalRegistered_ClientCount);




            m_cRegisteredClientCounts.SetWindowText(strTmpRegisteredClientCount);




		}









		{




			// ???????




			MSG msg;




			while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))




			{




				TranslateMessage(&msg);




				DispatchMessage(&msg);  




			}




		}




	}




	




    if (bRegisterSameTime)




    {




        m_bRegisterSameTime_Now = TRUE;
        s_nRegPoolBase    = (LONG)g_nTotalRegistered_ClientCount;
        s_nRegPoolClients = iNeedToRegClientCount;
        s_nRegPoolWorkers = 0;
    // R5: launch fixed-size registration pool instead of 2000 transient threads
    {
        const int REG_POOL_SIZE = 32;
        int nWorkers = iNeedToRegClientCount < REG_POOL_SIZE ? iNeedToRegClientCount : REG_POOL_SIZE;
                CString sPool; sPool.Format(_T("注册任务已下发：%d 台，并发池 %d 线程（完成后输出结果）。"), iNeedToRegClientCount, nWorkers);
                AppendLogOutput(sPool);
        if (nWorkers > 0)
        {
            int nPer = (iNeedToRegClientCount + nWorkers - 1) / nWorkers;
            for (int w = 0; w < nWorkers; ++w)
            {
                REG_POOL_ARG* pRegArg = new REG_POOL_ARG;
                pRegArg->nStart = w * nPer;
                pRegArg->nEnd = (w + 1) * nPer;
                if (pRegArg->nEnd > iNeedToRegClientCount) pRegArg->nEnd = iNeedToRegClientCount;
                ::InterlockedIncrement(&s_nRegPoolWorkers);
                AfxBeginThread((AFX_THREADPROC)ThreadFunc_Register_Pool, pRegArg, THREAD_PRIORITY_NORMAL, 0, 0, NULL);
            }
        }
    }





    }









	{//??  ????????Σ????









		//1.???




		CString cstrNextRegistration_StartNum;




		cstrNextRegistration_StartNum.Format(_T("%d"),iClientStartNum + iNeedToRegClientCount);//200+10




		//GetDlgItem(IDC_EDIT_STARTNUM)->SetWindowText(cstrNextRegistration_StartNum); // v5: ????结束?????









		//2.?IP




		EachClient_UniqueIP[3] = (IPAddrClips_FourInt[3] + i) % 255;




		EachClient_UniqueIP[2] = (IPAddrClips_FourInt[2] + ((IPAddrClips_FourInt[3] + i) / 255)) % 255;




		EachClient_UniqueIP[1] = (IPAddrClips_FourInt[1] + (IPAddrClips_FourInt[2] + ((IPAddrClips_FourInt[3] + i) / 255)) / 255) % 255;




		EachClient_UniqueIP[0] = IPAddrClips_FourInt[0]  + (IPAddrClips_FourInt[1] + (IPAddrClips_FourInt[2] + ((IPAddrClips_FourInt[3] + i) / 255)) / 255) / 255;




		CString cstrNextRegistration_FirstClientIP = _T("");




		cstrNextRegistration_FirstClientIP.Format(_T("%d.%d.%d.%d"),EachClient_UniqueIP[0],EachClient_UniqueIP[1],EachClient_UniqueIP[2],EachClient_UniqueIP[3]);




		




		m_ctrlBox_ToRegisterClient_FirstClientIP.SetWindowText(cstrNextRegistration_FirstClientIP);









	}




	




	{//????Ini









		// ? ?  ---"??client"?м??????Info




		CProfileConfig::GetProfileConfigInstance()->WriteTotalClientCount_ToIni(iNeedToRegClientCount);//10









		CProfileConfig::GetProfileConfigInstance()->WriteClientIdPrefix_ToIni(m_strEditCtrl_ToRegisterClient_ClientIDPrefix);//WLClient_




		CProfileConfig::GetProfileConfigInstance()->WriteClientStartIp_ToIni(strFirstClientIPToRegister);//6.6.6.6




		CProfileConfig::GetProfileConfigInstance()->WriteClientStartNum_ToIni(m_strEditCtrl_ToRegisterClient_StartNum);//200  









		CProfileConfig::GetProfileConfigInstance()->WriteServerIP_ToIni(m_strServerIP);




		CProfileConfig::GetProfileConfigInstance()->WriteServerPort_ToIni(m_strServerPort);




		// 心跳端口固定 4575，不再写回 ini









	}




					  if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_REG_REG)->EnableWindow(TRUE);  //????




					if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_REG_RESET)->EnableWindow(TRUE);




			if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask)->EnableWindow(TRUE);




	



			   GetDlgItem(IDC_WL_FILE_CHOOSE_BUTTON)->EnableWindow(TRUE);




	if (m_bRemoteInvoke && !bRegisterSameTime)
	{
		CString sDoneReg;
		sDoneReg.Format(_T("注册完成：本次成功 %d 台，失败 %d 台（累计 %d 台）。"),
			(int)g_nTotalRegistered_ClientCount - nRegBase, nRegFailThisRun, (int)g_nTotalRegistered_ClientCount);
		AppendLogOutput(sDoneReg);
	}
}









void CWLServerTestDlg::OnBnClicked_ClientReg_Reset()




{




	if (ToolLogConfirm(_T("确定清空当前所有客户端的日志记录？\n文件日志/消息日志将停止")))




	{




		g_nTotalRegistered_ClientCount = 0;




		g_nHeartBeatNotSending_ClientCount = 0;




		g_nMsgLogNotSending_ClientCount = 0;




		g_nFileLogNotSending_ClientCount = 0;     









		CString strTmp;




		strTmp.Format(_T("已注册: %d"),g_nTotalRegistered_ClientCount);




		m_cRegisteredClientCounts.SetWindowText(strTmp);




 









		CProfileConfig::GetProfileConfigInstance()->WriteTotalClientCount_ToIni(g_nTotalRegistered_ClientCount);




		CProfileConfig::GetProfileConfigInstance()->WriteClientIdPrefix_ToIni(g_strDefaultPrefix);




		CProfileConfig::GetProfileConfigInstance()->WriteClientStartIp_ToIni(g_strDefaultStartIP);




		CProfileConfig::GetProfileConfigInstance()->WriteClientStartNum_ToIni(g_strDefaultStartNum);









		GetDlgItem(IDC_EDIT_IDPRE)->SetWindowText(g_strDefaultPrefix);




		GetDlgItem(IDC_EDIT_STARTNUM)->SetWindowText(g_strDefaultStartNum);




		m_ctrlBox_ToRegisterClient_FirstClientIP.SetWindowText(g_strDefaultStartIP);




		




		//????
		g_bStopTask = TRUE;
		{ // v16: wait for all HB threads to finish before clearing vector
			DWORD _t0 = GetTickCount();
			while (g_nActiveHbThreads > 0 && (GetTickCount() - _t0) < 10000) {
				MSG _msg;
				while (PeekMessage(&_msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&_msg); DispatchMessage(&_msg); }
				Sleep(100);
			}
		}
		g_vecAllClientObjects.clear();




	}




}  









//added by lzq:MAY19




unsigned int UseHBPort_ThreatLog_CheckBox(int iCurUsedClient)//lzq:???η?,?




{




	client  sObj = g_vecAllClientObjects[iCurUsedClient];




	CString strCount;




 




	SOCKET sockTemp;




	CSendInfoToServer* sSendInfo = {0};









	sSendInfo = new CSendInfoToServer();




	sSendInfo->CreateConnection(sockTemp,g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);









	if(!g_WLServerTestDlg->SendUsingHBPort_ThreatLog(sObj,sockTemp))




	{




		sSendInfo->CreateConnection(sockTemp,g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);




		g_WLServerTestDlg->SendUsingHBPort_ThreatLog(sObj, sockTemp);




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




}  









const DWORD HBClientCount_InEveryThread = 20;  // R2a: matches HB_CLIENTCOUNT_PER_THREAD




unsigned int ThreadFunc_HeartbeatSend_Ori(void* pArgument) //lzq:??????10Client




{




	int iThisTaskLineIndex = *(int*)pArgument;//iIndex ??????-->Task




	delete pArgument;









	




	CString csHBIntervalMilSec = g_WLServerTestDlg->m_listHeartBeat_MainWindow.GetItemText(iThisTaskLineIndex, 3); //lzq:ms




	 CString strHBTotalMinutes = g_WLServerTestDlg->m_listHeartBeat_MainWindow.GetItemText(iThisTaskLineIndex, 4); //lzq:?









	int iHBIntervalMilSec = _ttoi(csHBIntervalMilSec); //lzq:δ??




	int iHBTotalMinutes = _ttoi(strHBTotalMinutes);









	ULONGLONG ulHBTotal_MilSeconds = ULONGLONG(iHBTotalMinutes)*60*1000;	




	ULONGLONG ulTime_First = GetTickCount();//???СulHBTotalMilSec




	ULONGLONG ulTime_Second = 0; //added by lzq;









	//std::map; pair  map ;;//key=int, value=client




	




    client ThisHBTask_ToUseClientsArray[HBClientCount_InEveryThread];









	g_singleLockGManage.Lock(); //




	if((g_nTotalRegistered_ClientCount==-1)||(g_nHeartBeatNotSending_ClientCount==-1))




	{




		g_singleLockGManage.Unlock();









		return -1;




	}  









	DWORD dwThisTask_ClientIndex = 0;//(0 - 999)









	std::vector<int> vecIndex;




	for (int i=0; i<g_nTotalRegistered_ClientCount; i++)                             //????,?δ??




	{




		if (!(g_vecAllClientObjects[i].Get_IsThisClientSendingHeartBeat()))  //Ψ??ThisClient_HasSentHBж??




		{




			ThisHBTask_ToUseClientsArray[dwThisTask_ClientIndex] = g_vecAllClientObjects[i];




			vecIndex.push_back(i);









			g_vecAllClientObjects[i].Set_IsSendingHeartBeat(TRUE);//Client??




			




			g_nHeartBeatNotSending_ClientCount--;









			dwThisTask_ClientIndex++;









			if (dwThisTask_ClientIndex >= HBClientCount_InEveryThread)//?? ?ClientdwThisTask_ClientIndex == 10break




			{




				break;




			}




		}




	}//??п??10









	CString strOnlineClientCount;




	strOnlineClientCount.Format(_T("%d"), g_nTotalRegistered_ClientCount - g_nHeartBeatNotSending_ClientCount);




	g_singleLockGManage.Unlock();//




	g_WLServerTestDlg->m_OnlineClientCountRigthData.SetWindowText(strOnlineClientCount);//???Client;;??10



















					 SOCKET sock[HBClientCount_InEveryThread] = {INVALID_SOCKET};




	CSendInfoToServer* sSendInfo[HBClientCount_InEveryThread] = {0};




	




	//Client




	for(int i=0; i<dwThisTask_ClientIndex; i++)//lzq:?? ?




	{




		sSendInfo[i] = new CSendInfoToServer();




		sSendInfo[i]->CreateConnection(sock[i],g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);//?sock <------>IP:HBPort




	}




	














	do 




	{




		for(int i=0; i<dwThisTask_ClientIndex; i++)//dwThisTask_ClientIndex==10 ???




		{




			if(!g_WLServerTestDlg->SendHeartbeatToserver_TCP(ThisHBTask_ToUseClientsArray[i],sock[i]))//???client  --  TmpSock




			{// ???




				




				sSendInfo[i]->CreateConnection(sock[i],g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);




				g_WLServerTestDlg->SendHeartbeatToserver_TCP(ThisHBTask_ToUseClientsArray[i], sock[i]);




			}









	        DWORD dwRet = g_WLServerTestDlg->RecvHeartBeatBack_TCP(sock[i]);




	        if (HEARTBEAT_CMD_BACK == dwRet)




	        {




	            //todo




	        }




	        else if (HEARTBEAT_CMD_POLCY == dwRet)




	        {




	            dwRet = g_WLServerTestDlg->SendHeartbeat(ThisHBTask_ToUseClientsArray[i]);




	            if (ERROR_SUCCESS != dwRet)




	            {




	                WriteError(_T("CWLHeartBeat::instance()->sendHeartBeat() get policy change failed"));




	            }




	        }




	        else




	        {




	            //todo




	        }




		}




		




        Sleep(30 * 1000);//?30









		    ulTime_Second = GetTickCount();




		if (ulTime_Second - ulTime_First > ulHBTotal_MilSeconds)//lzq:??




		{




			break;




		}









	} while ( 1 );














	//Client?




	for(int i=0; i<dwThisTask_ClientIndex; i++)




	{




		sSendInfo[i]->CloseConnection(sock[i]);




		delete sSendInfo[i];




		sSendInfo[i]=NULL;




	}









	//  ??Total???




	




	int iNum = vecIndex.size();




	int k=0;




	g_singleLockGManage.Lock();




	




	for (k = 0;k < iNum; k++)




	{




		int iIdnex = vecIndex[k];









		g_vecAllClientObjects[iIdnex].Set_IsSendingHeartBeat(FALSE);









		g_nHeartBeatNotSending_ClientCount ++;// ?--




	}




	/*for(int i=0; i<dwThisTask_ClientIndex; i++)




	{




		g_vecAllClientObjects[i].Set_HasHeartBeatSent(FALSE);




	}




	




	g_nHeatBeatNotSent_ClientCount--;*/




	




	strOnlineClientCount.Format(_T("%d"), g_nTotalRegistered_ClientCount - g_nHeartBeatNotSending_ClientCount);




	g_WLServerTestDlg->m_OnlineClientCountRigthData.SetWindowText(strOnlineClientCount);




	g_singleLockGManage.Unlock();









	CSingleLock singleLockListCtrl(&g_WLServerTestDlg->m_csHeatbeatListCtrl);	









	//?? "???"    -1   ??




	singleLockListCtrl.Lock();




	CString strActiveClientCountCol = g_WLServerTestDlg->m_listHeartBeat_MainWindow.GetItemText(iThisTaskLineIndex, 5);




	int iActiveClient = _ttoi(strActiveClientCountCol);




	




	//iActiveClient--;//yb




	iActiveClient -= dwThisTask_ClientIndex;









	strActiveClientCountCol.Format(_T("%d"), iActiveClient);




	g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(iThisTaskLineIndex, 5, strActiveClientCountCol);




	singleLockListCtrl.Unlock();









	if (iActiveClient <= 0)
	{
		g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(iThisTaskLineIndex, 6, _T("已停止"));
	}









	_endthreadex( 0 );









	return 0;




}









std::set<int>  g_setOfflineClient;




unsigned int ThreadFunc_HeartbeatSend_New(PHB_SENDER_THREAD_ARG pHeapArgs) //lzq:??????10Client




{




	ULONGLONG ulHBTotal_MilSeconds = ULONGLONG(pHeapArgs->iHBTotalMinutes)*60*1000;	




	ULONGLONG ulTime_First = GetTickCount();//???СulHBTotalMilSec




	ULONGLONG ulTime_Second = 0; //added by lzq;




	ULONGLONG ulTime_During = 0; //added by lzq;









	SOCKET sock[HBClientCount_InEveryThread] = {INVALID_SOCKET};




	CSendInfoToServer* sSendInfo[HBClientCount_InEveryThread] = {0};









	int iThisThreadClientCount = pHeapArgs->iClientCount;




	




	//Client




	for(int i=0; i < iThisThreadClientCount; i++)//lzq:?? ?




	{




		sSendInfo[i] = new CSendInfoToServer();




		BOOL bHbConn = sSendInfo[i]->CreateConnection(sock[i],g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);
		if (!bHbConn)   // 建连失败必须留痕，否则会表现为“有任务、统计在线、平台离线”
		{
			CString sConnDbg;
			sConnDbg.Format(_T("HB connect FAIL client=%s target=%s:%s"),
				(LPCTSTR)g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].GetClientID(),
				(LPCTSTR)g_WLServerTestDlg->m_strServerIP,
				(LPCTSTR)g_WLServerTestDlg->m_strServerPortHB);
			{ USES_CONVERSION; DebugTrace(W2A(sConnDbg)); }
			static volatile LONG s_nHbConnFailLog = 0;
			if (::InterlockedIncrement(&s_nHbConnFailLog) <= 3)
				g_WLServerTestDlg->AppendLogOutput(sConnDbg);
		}




		SetSocketForClient(pHeapArgs->iArrClientIndex[i], sock[i]); // R1/R6: index by client, atomic-safe




		WriteInfo(_T("ST:HB CreateConnection success!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);




	}




	




	do 




	{  
		if (g_bStopTask) break; // v16: exit main HB loop on stop signal




		for(int i=0; i < iThisThreadClientCount; i++)//dwThisTask_ClientIndex==10 ???




		{




		    if (FALSE == g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].Client_IsRegistered())




		    {





                DWORD dwDevID = 0;                if (g_WLServerTestDlg->RegisterClientToServer(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].Client_GetComputerID(),




                    g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].GetClientID(),




                    g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].GetClientIP(), &dwDevID))




                {




                    g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].Client_SetRegistered(TRUE);
                    if (dwDevID != 0) { g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].SetDevID(dwDevID); CProfileConfig::GetProfileConfigInstance()->WriteDevID_ToIni(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].GetClientID(), dwDevID); }




                    WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP Re RegisterClientToServer Succ!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);




                }




                else




                {




                    g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].Client_SetRegistered(FALSE);




                    WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP Re RegisterClientToServer Fail!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);




                    static volatile LONG s_nHbSkipLog = 0;
                    if (::InterlockedIncrement(&s_nHbSkipLog) <= 3)
                    {
                    	CString sSkip;
                    	sSkip.Format(_T("HB skip client=%s：未注册且重注册失败，已跳过发送"),
                    		(LPCTSTR)g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].GetClientID());
                    	g_WLServerTestDlg->AppendLogOutput(sSkip);
                    }
                    continue;




                }




		    }




		    




			if(!g_WLServerTestDlg->SendHeartbeatToserver_TCP(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]],sock[i]))




			{




				WriteWarn(_T("ST:HB SendHeartbeatToserver_TCP first time fails!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);
				static volatile LONG s_nHbSendFailLog = 0;
				if (::InterlockedIncrement(&s_nHbSendFailLog) <= 3)
				{
					CString sSendFail;
					sSendFail.Format(_T("HB send FAIL client=%s target=%s:%s"),
						(LPCTSTR)g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].GetClientID(),
						(LPCTSTR)g_WLServerTestDlg->m_strServerIP,
						(LPCTSTR)g_WLServerTestDlg->m_strServerPortHB);
					g_WLServerTestDlg->AppendLogOutput(sSendFail);
				}









				sSendInfo[i]->CreateConnection(sock[i],g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);
				SetSocketForClient(pHeapArgs->iArrClientIndex[i], sock[i]); // R6: publish reconnected socket




	 			if(!g_WLServerTestDlg->SendHeartbeatToserver_TCP(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]],sock[i]))




				{




					WriteError(_T("ST:HB SendHeartbeatToserver_TCP second time fails!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);




				}




				else




				{




					WriteInfo(_T("ST:HB SendHeartbeatToserver_TCP successes but at second time!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);




				}




			}




			else




			{




				 WriteInfo(_T("ST:HB SendHeartbeatToserver_TCP successes at first time!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);




			}









	        DWORD dwRet = g_WLServerTestDlg->RecvHeartBeatBack_TCP(sock[i]);




	        if (HEARTBEAT_CMD_BACK == dwRet)




	        {




	             WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP returns HEARTBEAT_CMD_BACK!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);
	            g_WLServerTestDlg->OnClientOnlineEdgeDetected(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]]);




	        }




	        else if (HEARTBEAT_CMD_POLCY == dwRet)




	        {




				WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP returns HEARTBEAT_CMD_POLCY!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);
	            g_WLServerTestDlg->OnClientOnlineEdgeDetected(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]]);




			EnqueuePolicyFetch(pHeapArgs->iArrClientIndex[i]); dwRet = ERROR_SUCCESS; // R4: async HTTPS policy fetch off heartbeat thread




	            if (ERROR_SUCCESS != dwRet)




	            {




					WriteError(_T("ST:HB CWLHeartBeat::instance()->sendHeartBeat() get policy change failed!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);	             




	            }




	        }




            else if (HEARTBEAT_CMD_NOREGISTER == dwRet)//δ?




            {




                WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP returns HEARTBEAT_CMD_NOREGISTER!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);




                sSendInfo[i]->CloseConnection(sock[i]);





                DWORD dwDevID = 0;                if (g_WLServerTestDlg->RegisterClientToServer(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].Client_GetComputerID(),




                                        g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].GetClientID(),




                                        g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].GetClientIP(), &dwDevID))




                {




                    g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].Client_SetRegistered(TRUE);
                    if (dwDevID != 0) { g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].SetDevID(dwDevID); CProfileConfig::GetProfileConfigInstance()->WriteDevID_ToIni(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].GetClientID(), dwDevID); }




                    sSendInfo[i]->CreateConnection(sock[i],g_WLServerTestDlg->m_strServerIP,g_WLServerTestDlg->m_strServerPortHB);
                    SetSocketForClient(pHeapArgs->iArrClientIndex[i], sock[i]); // R6: publish reconnected socket




                    g_WLServerTestDlg->SendHeartbeatToserver_TCP(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]],sock[i]);




                    WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP Re RegisterClientToServer Succ!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);
	                g_WLServerTestDlg->OnClientOnlineEdgeDetected(g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]], TRUE);




                }




                else




                {




                    g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].Client_SetRegistered(FALSE);




                    WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP Re RegisterClientToServer Fail!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);




                }




            }




	        else




	        {




				WriteInfo(_T("ST:HB RecvHeartBeatBack_TCP returns neither!Client index:%d;Socket:%d"),pHeapArgs->iArrClientIndex[i],sock[i]);




	        }




		}




		




        { for (int _si=0;_si<300&&!g_bStopTask;_si++) Sleep(100); } //v13: cancellable 30s









		    ulTime_Second = GetTickCount();




			ulTime_During = ulTime_Second - ulTime_First;









		if ( ulTime_During > ulHBTotal_MilSeconds)//lzq:??




		{




			WriteInfo(_T("ST:HB Actual during time:%lld;Interval time %lld"),ulTime_During,ulHBTotal_MilSeconds);




			break;




		}









	} while ( 1 );









	//Client?




	for(int i=0; i < iThisThreadClientCount; i++)




	{




		sSendInfo[i]->CloseConnection(sock[i]);




		delete sSendInfo[i];




		sSendInfo[i]=NULL;









		




		//  ??Total???




		g_vecAllClientObjects[pHeapArgs->iArrClientIndex[i]].Set_IsSendingHeartBeat(FALSE);




		InterlockedIncrement(&g_nHeartBeatNotSending_ClientCount);




	}
	InterlockedDecrement(&g_nActiveHbThreads); // v16: all vector accesses done









	//???




	CString strOnlineClientCount;




	g_singleLockGManage.Lock();




	//strOnlineClientCount.Format(_T("%d"), g_nTotalRegistered_ClientCount - g_nHeartBeatNotSending_ClientCount);




	g_nHeartBeatSending_ClientCount -= iThisThreadClientCount;




	strOnlineClientCount.Format(_T("%d"),g_nHeartBeatSending_ClientCount);




	g_WLServerTestDlg->m_OnlineClientCountRigthData.SetWindowText(strOnlineClientCount);




	g_singleLockGManage.Unlock();














	//List?




	CSingleLock singleLockListCtrl(&g_WLServerTestDlg->m_csHeatbeatListCtrl);	




	singleLockListCtrl.Lock();




	CString strHBActiveClientCount = g_WLServerTestDlg->m_listHeartBeat_MainWindow.GetItemText(pHeapArgs->iThisTask_LineIndex, 5);




	int iHBActiveClientCount = _ttoi(strHBActiveClientCount);




	




	iHBActiveClientCount -= iThisThreadClientCount;









	strHBActiveClientCount.Format(_T("%d"), iHBActiveClientCount);




	g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 5, strHBActiveClientCount);
	
	if (iHBActiveClientCount > 0)
	{
		g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 6, _T("执行中"));
	}

	singleLockListCtrl.Unlock();




	if (iHBActiveClientCount <= 0)
	{
		g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 6, _T("已停止"));
		SYSTEMTIME tm;
		GetLocalTime(&tm);
		TCHAR szTimeNow[MAX_PATH] = {0};
		_sntprintf_s(szTimeNow, MAX_PATH, _TRUNCATE,_T("%04d-%02d-%02d %02d:%02d:%02d"),tm.wYear, tm.wMonth, tm.wDay,tm.wHour, tm.wMinute, tm.wSecond);
		g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 7, szTimeNow);
	}














	if (pHeapArgs)




	{




		delete pHeapArgs;




		pHeapArgs = NULL;




	}









	_endthreadex( 0 );









	return 0;




}














// ?????




unsigned int ThreadFunc_FileLogSend(PLOG_SENDER_THREAD_ARG pHeapArgs)




{




	TCHAR szThisThreadSelected_ClientComputerID[MAX_PATH] = {0};









	int    iThisThreadSelected_ClientIndex = pHeapArgs->iThisClient_VectorIndex;









	_tcscpy(szThisThreadSelected_ClientComputerID, g_vecAllClientObjects[iThisThreadSelected_ClientIndex].Client_GetComputerID());



















	BOOL bRet = FALSE;




	CSendInfoToServer SendInfoToServer(g_WLServerTestDlg->m_strServerIP, g_WLServerTestDlg->m_strServerPort,g_WLServerTestDlg->m_strEditCtrl_ToRegisterClient_ClientIDPrefix);














	bRet = SendInfoToServer.Send_FileLog_WL_ToServer(szThisThreadSelected_ClientComputerID, pHeapArgs->csWhiteListFilePath);




	if (bRet)




	{




		InterlockedIncrement64(&g_WLServerTestDlg->m_lFileLog_WL_SuccessCount); 




	




	    CString strWL_Success_Count;




	    




	    strWL_Success_Count.Format(_T("%d"), g_WLServerTestDlg->m_lFileLog_WL_SuccessCount);




	   




		g_singleLockApplogCount.Lock();




	    g_WLServerTestDlg->m_WL_SuccessNum_Left.SetWindowText(strWL_Success_Count);




		g_singleLockApplogCount.Unlock();//Χ?С









        // USM??滻???????????????




	}	




	// reset









	




	InterlockedIncrement(&g_nFileLogNotSending_ClientCount);









	// ???????




	g_singleLockListCtrl.Lock();




	CString strActiveClient = g_WLServerTestDlg->m_listHeartBeat_MainWindow.GetItemText(pHeapArgs->iThisTask_LineIndex, 6);




	int iActiveClient = _ttoi(strActiveClient);




	iActiveClient--;




	strActiveClient.Format(_T("%d"), iActiveClient);




	g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 6, strActiveClient);




	CString strMsgLogActNum = g_WLServerTestDlg->m_listHeartBeat_MainWindow.GetItemText(pHeapArgs->iThisTask_LineIndex, 5);




	g_singleLockListCtrl.Unlock();














	int iMsgLogActNum = _ttoi(strMsgLogActNum);




	if ( iActiveClient==0 && iMsgLogActNum==0)
	{
		g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 5, _T(""));
		g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 6, _T("已停止"));
	}









	delete pHeapArgs;









	_endthreadex( 0 );









	return 0;




}









unsigned int ThreadFunc_MsgLogSend(PLOG_SENDER_THREAD_ARG pHeapArgs)   //??? ???




{	




	TCHAR szThisThread_Selected_ComputerID[MAX_PATH] = {0};




	int nSendCount = 0;









	//??η??????




	//ULONGLONG seed = GetCurrentThreadId(); // ??ID




	//srand(seed);




	//pHeapArgs->iThisClient_VectorIndex = rand() % g_nTotalRegistered_ClientCount;




	int iThisThread_Selected_ClientIndex = pHeapArgs->iThisClient_VectorIndex;




	WriteInfo(_T("iThisClient_VectorIndex = %d"),pHeapArgs->iThisClient_VectorIndex);









	_tcscpy(szThisThread_Selected_ComputerID, g_vecAllClientObjects[iThisThread_Selected_ClientIndex].Client_GetComputerID());




	




	int iThisClient_CurrentSuccessCount = 0; //???	









	




	CSendInfoToServer SendInfoToServer_LogPort(g_WLServerTestDlg->m_strServerIP, g_WLServerTestDlg->m_strServerPort,  g_WLServerTestDlg->m_strEditCtrl_ToRegisterClient_ClientIDPrefix);
	CString strThisClient_IP = g_vecAllClientObjects[iThisThread_Selected_ClientIndex].GetClientIP();
	SendInfoToServer_LogPort.SetClientIP(strThisClient_IP);




	









	client& objForHBThreatLog = g_vecAllClientObjects[iThisThread_Selected_ClientIndex];




	CSendInfoToServer  SendInfoToServer_HBPort(g_WLServerTestDlg->m_strServerIP, g_WLServerTestDlg->m_strServerPortHB,g_WLServerTestDlg->m_strEditCtrl_ToRegisterClient_ClientIDPrefix);
	SendInfoToServer_HBPort.m_WindowsOSVersion = (g_WLServerTestDlg->m_radioOsLinux.GetCheck() == BST_CHECKED) ? _T("Linux centos7") : _T("Windows 10");
	SendInfoToServer_HBPort.SetClientIP(strThisClient_IP);



	//SOCKET stTmpSock;




	//SendInfoToServer_HBPort.CreateConnection(stTmpSock,g_WLServerTestDlg->m_strServerIP, g_WLServerTestDlg->m_strServerPortHB);














	do //??? Sleep?




	{




		if (g_bStopLogTask)




		{




			g_WLServerTestDlg->mMsgLog_ThreatOpt_SuccessCount_Left.SetWindowText(_T("0"));




			  g_WLServerTestDlg->m_StateUKey_BLine_SuccessNum_Left.SetWindowText(_T("0"));









			break;




		}




		//????




		{




			BOOL bRet = FALSE; 









			//opt threat 




			if (g_bStopLogTask) break; // r6
					// Per-category HTTPS dispatch (aligned with C# SimulatorApp)
		DWORD dwSub = pHeapArgs->dwHttpsSubTypes;
		if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_OPT)
		{
			if (dwSub & 0x00000001) SendInfoToServer_LogPort.SendClientAdminLogToServer(szThisThread_Selected_ComputerID);
			if (dwSub & 0x00000080) SendInfoToServer_LogPort.SendClientSysFileCheckLogToServer(szThisThread_Selected_ComputerID);
			if (dwSub & 0x00000100) SendInfoToServer_LogPort.SendClientUsbWarningLogToServer(szThisThread_Selected_ComputerID);
			if (dwSub & 0x00000200) SendInfoToServer_LogPort.SendClientFirewallLogToServer(szThisThread_Selected_ComputerID);
			if (dwSub & 0x00000400) SendInfoToServer_LogPort.SendClientVulDefenseLogToServer(szThisThread_Selected_ComputerID);
			if (dwSub & 0x00000002) SendInfoToServer_LogPort.SendClientOsResourceLogToServer(szThisThread_Selected_ComputerID);
			if (dwSub & 0x00000010) SendInfoToServer_LogPort.SendClientHostDefenceLogToServer(szThisThread_Selected_ComputerID, 2);
			if (dwSub & 0x00000020) SendInfoToServer_LogPort.SendClientHostDefenceLogToServer(szThisThread_Selected_ComputerID, 4);
			if (dwSub & 0x00000800) SendInfoToServer_LogPort.SendClientProcessAlertLogToServer(szThisThread_Selected_ComputerID, 2, 6);
			if (dwSub & 0x00000004) SendInfoToServer_LogPort.SendClientProcessAlertLogToServer(szThisThread_Selected_ComputerID, 1, 6);
			if ((dwSub & 0x00002000)) SendInfoToServer_LogPort.SendClientProcessAlertLogToServer(szThisThread_Selected_ComputerID, 3, 3);
			// Fallback for any remaining OPT bits (safety store, etc.)
			DWORD dwMapped = dwSub & 0x00000001 | dwSub & 0x00000080 | dwSub & 0x00000100 | dwSub & 0x00000200 | dwSub & 0x00000002 | dwSub & 0x00000010 | dwSub & 0x00000020 | dwSub & 0x00000800 | dwSub & 0x00000004 | (dwSub & 0x00002000);
			if (0 == dwMapped) SendInfoToServer_LogPort.SendClientAdminLogToServer(szThisThread_Selected_ComputerID);
		}





			




			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_NWL)




			{ 




				 SendInfoToServer_LogPort.SendClientProcessAlertLogToServer(szThisThread_Selected_ComputerID, 1, 6);




			}




		




			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_THREAT)




			{//added by lzq




				//bRet = SendInfoToServer.SendClientThtLogToServer(szComputerID);




				//UseHBPort_ThreatLog_CheckBox(iThisThread_Selected_ClientIndex);//lzq:???? ?ν









                // R6: follow socket recreation after heartbeat reconnect
                {
                    SOCKET sFresh = GetSocketForClient(pHeapArgs->iThisClient_VectorIndex);
                    if (sFresh != INVALID_SOCKET) pHeapArgs->sock = sFresh;
                }
				if (pHeapArgs->sock != INVALID_SOCKET)




				{




					// 70?  




					BOOL bHit = FALSE;




					




					if (70 <= nSendCount++)




					{




						bHit = TRUE;




						nSendCount = 0;




					}









					SendInfoToServer_HBPort.SendThreatLog_ToserverTCP(objForHBThreatLog,pHeapArgs->sock, pHeapArgs->dwHttpsSubTypes, bHit);




				}	




			}









			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_DATAPROTECT)




			{




			SendInfoToServer_LogPort.SendClientHostDefenceLogToServer(szThisThread_Selected_ComputerID, 1);




			}









			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_SYSPROTECT)




			{




				SendInfoToServer_LogPort.SendClientSysProtectLogToServer(szThisThread_Selected_ComputerID);




			}









			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_BACKUP)




			{




				SendInfoToServer_LogPort.SendClientBackupLogToServer(szThisThread_Selected_ComputerID);




			}









			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_Virus)
			{
				SendInfoToServer_LogPort.SendClientVirusLogToServer(szThisThread_Selected_ComputerID);
			}

			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_NETADAPTER)
			{
				BOOL bNetRet = SendInfoToServer_LogPort.SendClientNetAdapterLogToServer(szThisThread_Selected_ComputerID);
				if (!bNetRet) g_WLServerTestDlg->AppendLogOutput(_T("[NET] Send FAILED"));
			}

			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_EXTDEV)
			{
				BOOL bExtRet = SendInfoToServer_LogPort.SendClientExtDevLogToServer(szThisThread_Selected_ComputerID, pHeapArgs->dwExtDevSubTypeMask);
				if (!bExtRet) g_WLServerTestDlg->AppendLogOutput(_T("[EXT] Send FAILED"));
			}

			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_UDISKPLUG)
			{
				BOOL bUdiskRet = SendInfoToServer_LogPort.SendClientUDiskPlugLogToServer(szThisThread_Selected_ComputerID);
				if (!bUdiskRet) g_WLServerTestDlg->AppendLogOutput(_T("[UDISK] Send FAILED"));
			}









			if ((pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_OPT)||




				( pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_THREAT) || 




				( pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_NWL) ||




				( pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_DATAPROTECT) ||




				( pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_SYSPROTECT) ||




				( pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_BACKUP) ||
				( pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_Virus) ||
				( pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_NETADAPTER) ||
				( pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_EXTDEV))




			{




				InterlockedIncrement64(&(g_WLServerTestDlg->m_lMsgLogSuccessCount));//????









				CString strTmpMsgLogSuccessCount;




				strTmpMsgLogSuccessCount.Format(_T("%lld"), g_WLServerTestDlg->m_lMsgLogSuccessCount);




				g_WLServerTestDlg->mMsgLog_ThreatOpt_SuccessCount_Left.SetWindowText(strTmpMsgLogSuccessCount);









			}









			//baseline  ukey 




			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_BLINE)




			{




				bRet = SendInfoToServer_LogPort.SendBaseLineToServer(szThisThread_Selected_ComputerID);




			}




			if (g_bStopLogTask) break; // r6
			if (pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_UKEY)




			{




				//Ukey?




				VEC_ST_USERS_USM    vecUSMUsersSend;    /* ???б */




				ST_USER_JSON oneUser;




				time_t t = time(NULL); //??




				strcpy(oneUser.stUser.szUserName, "TestData");




				strcpy(oneUser.stUser.szGroup, "TestData");




				oneUser.stUser.iEnableStatus = 0;  




				oneUser.stUser.iUSMCreate = 0;  




				strcpy(oneUser.szDomain, "TestData");




				strcpy(oneUser.stBind.szHID, "TestData");




				strcpy(oneUser.stBind.szUkeyName, "TestData");   




				oneUser.stBind.tBindTime = t;




				vecUSMUsersSend.push_back(oneUser);









				oneUser.stUser.iUSMCreate = !(oneUser.stUser.iUSMCreate);




				bRet = SendInfoToServer_LogPort.SendUSBKeyManageToServer(szThisThread_Selected_ComputerID, vecUSMUsersSend);




			}




			if ((pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_BLINE)||(pHeapArgs->iThisTask_SelectedLogType & CLIENT_MSGLOG_UKEY))




			{




				InterlockedIncrement64(&(g_WLServerTestDlg->m_lUploadState_SuccessCount));//????




				CString strUploadState_SuccessCount;




				strUploadState_SuccessCount.Format(_T("%lld"), g_WLServerTestDlg->m_lUploadState_SuccessCount);




				g_WLServerTestDlg->m_StateUKey_BLine_SuccessNum_Left.SetWindowText(strUploadState_SuccessCount);




			}









			iThisClient_CurrentSuccessCount++;









		}  




		




		if ((iThisClient_CurrentSuccessCount == pHeapArgs->iMsgLog_EachClientTotalCount) ) //modified by lzq:>=  == 




		{




			break;




		}









		{ // r6: chunked sleep for fast stop response
			int _slpR6 = pHeapArgs->iMsgLog_SleepInterval;
			for (int _eR6 = 0; _eR6 < _slpR6; _eR6 += 50) {
				if (g_bStopLogTask) break;
				Sleep(50);
			}
		}









	}while ( 1 );









	InterlockedIncrement(&g_nMsgLogNotSending_ClientCount); 









	//?==??TotalCount??и±??




	g_singleLockListCtrl.Lock();




	CString strActiveClientCount_InMainWindowLine = g_WLServerTestDlg->m_listHeartBeat_MainWindow.GetItemText(pHeapArgs->iThisTask_LineIndex, 5);




	int iThisTaskOtherThreads_FromCtr_ActiveClientCount = _ttoi(strActiveClientCount_InMainWindowLine);




	iThisTaskOtherThreads_FromCtr_ActiveClientCount--;




	strActiveClientCount_InMainWindowLine.Format(_T("%d"), iThisTaskOtherThreads_FromCtr_ActiveClientCount);  




	g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 5, strActiveClientCount_InMainWindowLine);//???,???









	CString strFileLog_ActiveClientCount = g_WLServerTestDlg->m_listHeartBeat_MainWindow.GetItemText(pHeapArgs->iThisTask_LineIndex, 7);




	g_singleLockListCtrl.Unlock();














	




	int iFileLog_ActiveClientCount = _ttoi(strFileLog_ActiveClientCount);









	if ((iThisTaskOtherThreads_FromCtr_ActiveClientCount <= 0) && (iFileLog_ActiveClientCount == 0))////??? ?==0   //modified by lzq JUNE21:<=   == 




	{




		g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 7, _T(""));

		// r8: 日志任务自然/被动结束时，把"状态"列置为"已停止"
		g_WLServerTestDlg->m_listHeartBeat_MainWindow.SetItemText(pHeapArgs->iThisTask_LineIndex, 6, _T("已停止"));




		if (g_bStopLogTask)




		{




			g_WLServerTestDlg->m_lMsgLogSuccessCount = 0;  




			g_WLServerTestDlg->m_lUploadState_SuccessCount = 0;









			g_bStopTask = FALSE;




		} 









		  



							g_WLServerTestDlg->GetDlgItem(IDC_BUTTON_REG_REG)->EnableWindow(g_WLServerTestDlg->IsAgentModeOn() ? FALSE : TRUE);




				  g_WLServerTestDlg->GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask)->EnableWindow(g_WLServerTestDlg->IsAgentModeOn() ? FALSE : TRUE);




						  g_WLServerTestDlg->GetDlgItem(IDC_BUTTON_STOP_TASK)->EnableWindow(TRUE);




	}




	




	




	delete pHeapArgs;  









	_endthreadex( 0 );









	return 0;




}









void CWLServerTestDlg::OnBnClickedButtonHeartbeat_AddTask()




{
	UpdateData(TRUE);   // 控件→成员：用界面当前值，避免沿用 ini/上次的旧端口




	if (!CheckServer_IP_Port_HBPort_NotEmpty())




	{




		ToolLog(_T("请输入客户端信息"));




		return;




	}









	CString strNeedHB_ClientCount;




	CString strInterval;  




	CString strTotalMinutes;














	   m_comHB_Interval.GetWindowText(strInterval);




	m_comHB_ClientCount.GetWindowText(strNeedHB_ClientCount);     //?




   strTotalMinutes = _T("9999");               // override to run indefinitely //?()









	int iNeedHB_ClientCount = _ttoi(strNeedHB_ClientCount);//lzq:clientcount




	      int iTotalMinutes = _ttoi(strTotalMinutes);//?









	if (iNeedHB_ClientCount > g_nHeartBeatNotSending_ClientCount)




	{




		{
			CString sHbTip;
			sHbTip.Format(_T("心跳未启动：本次请求 %d 台，但已注册且未发心跳的客户端只有 %d 台。"),
				iNeedHB_ClientCount, (int)g_nHeartBeatNotSending_ClientCount);
			ToolLog(sHbTip);
		}




		return;




	}




	int iThisTask_ThreadCount = (iNeedHB_ClientCount + HB_CLIENTCOUNT_PER_THREAD - 1) / HB_CLIENTCOUNT_PER_THREAD; // R2a: ceil














	int iPreviousTaskItemCount = m_listHeartBeat_MainWindow.GetItemCount();//iTaskItemCount ?Ч?









	CString strNewTaskOrdial;




	strNewTaskOrdial.Format(_T("%d"), iPreviousTaskItemCount+1);









	SYSTEMTIME tm;




	TCHAR szTimeNow[MAX_PATH] = {0};









	GetLocalTime(&tm);




	_sntprintf_s(szTimeNow, MAX_PATH, _TRUNCATE,_T("%04d-%02d-%02d %02d:%02d:%02d"),tm.wYear, tm.wMonth, tm.wDay,tm.wHour, tm.wMinute, tm.wSecond);









	//?AddTask?  ??




	int iNewTaskInsertIndex = m_listHeartBeat_MainWindow.InsertItem(iPreviousTaskItemCount, strNewTaskOrdial, 0);//iPreviousTaskItemCount ?1 ?1




	




	m_listHeartBeat_MainWindow.SetItemText(iNewTaskInsertIndex, 1, szTimeNow);




	m_listHeartBeat_MainWindow.SetItemText(iNewTaskInsertIndex, 2, strNeedHB_ClientCount);//?




	m_listHeartBeat_MainWindow.SetItemText(iNewTaskInsertIndex, 3, strInterval);




	m_listHeartBeat_MainWindow.SetItemText(iNewTaskInsertIndex, 4, strTotalMinutes);




	m_listHeartBeat_MainWindow.SetItemText(iNewTaskInsertIndex, 5, strNeedHB_ClientCount);//???




	m_listHeartBeat_MainWindow.SetItemText(iNewTaskInsertIndex, 6, _T("开始中"));









	int nTmp = m_listHeartBeat_MainWindow.GetItemCount()-1;




	m_listHeartBeat_MainWindow.EnsureVisible(nTmp,FALSE);









			GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask)->EnableWindow(FALSE);




					  GetDlgItem(IDC_BUTTON_REG_REG)->EnableWindow(FALSE);




					GetDlgItem(IDC_BUTTON_REG_RESET)->EnableWindow(FALSE);




	/* removed */  
	g_bStopTask = FALSE; // v14: reset stop flag before launching HB threads




	









	int iStartIndex_FromVector = 0;




	int iThisThread_ClientIndex = 0;









	for (int i=0; i < iThisTask_ThreadCount; i++)//lzq:?/10 == ???




	{




		PHB_SENDER_THREAD_ARG pThreadArgs = new HB_SENDER_THREAD_ARG;




		if (pThreadArgs == NULL)




		{




			ToolLog(_T("Not enough heap memory!"));









			return;




		}




		else




		{




			iThisThread_ClientIndex = 0; 









			//?????? δmemset 0




			pThreadArgs ->iClientCount = 0; // R2a: actual count filled after client assignment




			pThreadArgs ->iHBIntervalMilSec = 30*1000;




			pThreadArgs ->iHBTotalMinutes = iTotalMinutes;




			pThreadArgs ->iThisTask_LineIndex = iNewTaskInsertIndex;




		}









		for(iStartIndex_FromVector;iStartIndex_FromVector<g_nTotalRegistered_ClientCount;iStartIndex_FromVector++)




		{	




			if (!(g_vecAllClientObjects[iStartIndex_FromVector].Get_IsThisClientSendingHeartBeat()))  //Ψ??ThisClient_HasSentHBж??




			{




				g_vecAllClientObjects[iStartIndex_FromVector].Set_IsSendingHeartBeat(TRUE);//Client??









				g_nHeartBeatNotSending_ClientCount--;









				pThreadArgs->iArrClientIndex[iThisThread_ClientIndex] = iStartIndex_FromVector;









				iThisThread_ClientIndex++;









				if (iThisThread_ClientIndex >= HB_CLIENTCOUNT_PER_THREAD)//?? ?ClientdwThisTask_ClientIndex == 10break




				{








					break;




				}




			}




		}




		pThreadArgs->iClientCount = iThisThread_ClientIndex; // R2a: last thread may carry fewer clients
		// 按本线程实际台数累加（原写法只在凑满10台时累加，≤9台界面统计恒为0）
		g_nHeartBeatSending_ClientCount += iThisThread_ClientIndex;
		CString strOnlineClientCount;




		//strOnlineClientCount.Format(_T("%d"), g_nTotalRegistered_ClientCount - g_nHeartBeatNotSending_ClientCount);




		strOnlineClientCount.Format(_T("%d"),g_nHeartBeatSending_ClientCount);




		g_WLServerTestDlg->m_OnlineClientCountRigthData.SetWindowText(strOnlineClientCount);//???Client;;??10




		// Fix10b: reset task clients to offline before HB thread starts,
		// so the first HB ack (online edge) triggers ONE auto config upload.
		for (int k = 0; k < iThisThread_ClientIndex; k++)
		{
			g_vecAllClientObjects[pThreadArgs->iArrClientIndex[k]].Client_SetOnline(FALSE);
		}

		{
			static volatile LONG s_nHbStartLog = 0;
			if (::InterlockedIncrement(&s_nHbStartLog) <= 5)
			{
				CString sHbStart;
				sHbStart.Format(_T("[HB] 线程启动：本线程分配 %d 台，目标 %s:%s"),
					iThisThread_ClientIndex,
					(LPCTSTR)g_WLServerTestDlg->m_strServerIP,
					(LPCTSTR)g_WLServerTestDlg->m_strServerPortHB);
				g_WLServerTestDlg->AppendLogOutput(sHbStart);
			}
		}
		InterlockedIncrement(&g_nActiveHbThreads); // v16: track thread count
		AfxBeginThread((AFX_THREADPROC)ThreadFunc_HeartbeatSend_New, (PHB_SENDER_THREAD_ARG)pThreadArgs, THREAD_PRIORITY_ABOVE_NORMAL, 0, 0, NULL); // R3




	




		Sleep(20); // R2a: 100 pooled threads no longer need 500ms stagger




		{




			MSG msg;




			while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))




			{




				TranslateMessage(&msg);




				DispatchMessage(&msg);




			}




		}




	}









	GetLocalTime(&tm);




	_sntprintf_s(szTimeNow, MAX_PATH, _TRUNCATE,_T("%04d-%02d-%02d %02d:%02d:%02d"),tm.wYear, tm.wMonth, tm.wDay,tm.wHour, tm.wMinute, tm.wSecond);




	m_listHeartBeat_MainWindow.SetItemText(iNewTaskInsertIndex, 1, szTimeNow);









	m_listHeartBeat_MainWindow.SetItemText(iNewTaskInsertIndex, 6, _T("执行中"));//每线程 执









			if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask)->EnableWindow(TRUE);




					  if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_REG_REG)->EnableWindow(TRUE);




					if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_REG_RESET)->EnableWindow(TRUE);




	



}









void CWLServerTestDlg::OnBnClickedButton_Lowest_AddTask()




{




	if (!CheckServer_IP_Port_HBPort_NotEmpty())




	{




		ToolLog(_T("请输入客户端信息"));




		return;




	}









	CString strThisTask_ClientCount = _T("");			




	CString strThisTask_EachClientTotalItems = _T("");			 




	CString strThisTask_EachClientPerSecondItems = _T("");









	CString strWhiteListFilePath = _T("");









	m_comAppLog_Task_ClientCount.GetWindowText(strThisTask_ClientCount);




	m_comAppLog_Task_EachClientTotalItems.GetWindowText(strThisTask_EachClientTotalItems); 




	m_comAppLog_Task_EachClientPerSecondItems.GetWindowText(strThisTask_EachClientPerSecondItems);









	int iThisTask_ClientCount = _ttoi(strThisTask_ClientCount);




	int iThisTask_EachClient_TotalItems = _ttoi(strThisTask_EachClientTotalItems);




	int iThisTask_EachClient_PerSecondItems = _ttoi(strThisTask_EachClientPerSecondItems);
	int iOrigPerSecond = iThisTask_EachClient_PerSecondItems; // save before forced min
	if (iThisTask_EachClient_PerSecondItems <= 0) iThisTask_EachClient_PerSecondItems = 1; // v6: 结束结束??









	int iThisTask_TotalItems = iThisTask_ClientCount * iThisTask_EachClient_TotalItems;









	int iRemainRight = iThisTask_EachClient_PerSecondItems;









	if ((iThisTask_ClientCount > g_nMsgLogNotSending_ClientCount) || (iThisTask_ClientCount > g_nFileLogNotSending_ClientCount))




	{




		ToolLog(_T("未注册客户端不能发送日志"));




		return;




	}









	// m_iThisTask_SelectedOperationType set by caller (OnBnClickedLogAdd) via CAT_* checkboxes









	if (FALSE /*removed*/)




	{




		m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_OPT;




	}









	if (FALSE /*removed*/)




	{




		m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_THREAT;




	}









	if (FALSE /*removed*/)




	{




		m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_NWL;




	}









	if (FALSE /*removed*/)




	{




		m_WLFilePathEdit.GetWindowText(strWhiteListFilePath);




		m_iThisTask_SelectedOperationType |= CLIENT_FILELOG_WLFILE;









		if(!PathFileExists(strWhiteListFilePath))




		{




			ToolLog(_T("请选择文件路径"));




			return;




		}




	}









	if (FALSE /*removed*/)




	{




		m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_BLINE;




	}









	// Ukey?




	if (FALSE /*removed*/)




	{




		m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_UKEY;




	}









	// ??




	if (FALSE /*removed*/)




	{




		m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_DATAPROTECT;




	}









	// ???




	if (FALSE /*removed*/)




	{




		m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_SYSPROTECT;




	}




	// ???




	if (FALSE /*removed*/)




	{




		m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_BACKUP;




	}









	// ?




	if (FALSE /*removed*/)




	{




		m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_Virus;




	}









	// ?hash??




	if (FALSE)




	{




		g_bSamePath = TRUE;




	}




	else




	{




		g_bSamePath = FALSE;




	}









	if( 0 == m_iThisTask_SelectedOperationType )




	{




		ToolLog(_T("请选择日志类型"));




		return;




	}









	//???????????




	



					  GetDlgItem(IDC_BUTTON_REG_REG)->EnableWindow(FALSE);




					GetDlgItem(IDC_BUTTON_REG_RESET)->EnableWindow(FALSE);




	



					GetDlgItem(IDC_BUTTON_STOP_TASK)->EnableWindow(FALSE);









	int iPreviousTaskItemCount = m_listHeartBeat_MainWindow.GetItemCount();//?Ч?




	CString strNewTaskOrdial;




	strNewTaskOrdial.Format(_T("%d"), iPreviousTaskItemCount + 1);









	SYSTEMTIME stTimeNow;




	GetLocalTime(&stTimeNow);




	TCHAR szThisTask_StartTime[MAX_PATH] = {0};




	_sntprintf_s(szThisTask_StartTime, MAX_PATH, _TRUNCATE,




		_T("%04d-%02d-%02d %02d:%02d:%02d"),




		stTimeNow.wYear, stTimeNow.wMonth, stTimeNow.wDay,




		stTimeNow.wHour, stTimeNow.wMinute, stTimeNow.wSecond);









	CString     csNew_Interval_MilSec;  









	float			fMisSec = 1000;




	float			fNew_Interval_MisSec = fMisSec / iThisTask_EachClient_PerSecondItems;









	int				iNew_Interval_MisSec   = 1000 / iThisTask_EachClient_PerSecondItems;//? ?




	char		cNew_TmpBuf[0x20] = {0};




	sprintf(cNew_TmpBuf, "%.02f", fNew_Interval_MisSec); 




	//csNew_Interval_MilSec  = cNew_TmpBuf;		//????MilSecond




	csNew_Interval_MilSec.Format(_T("%S"),cNew_TmpBuf );














	CString     csThisTask_LastingSeconds = _T("");




	float		iNew_LastingSeconds    = (float)iThisTask_EachClient_TotalItems / iThisTask_EachClient_PerSecondItems;//???




	char		cNew2_TmpBuf[0x20] = {0};




	sprintf(cNew2_TmpBuf, "%.02f", iNew_LastingSeconds); 




	//csThisTask_LastingSeconds  = cNew2_TmpBuf;  //????????




	csThisTask_LastingSeconds.Format(_T("%S"),cNew2_TmpBuf );














	




	//?AddTask?




	int iThisTask_InsertLineIndex = m_listHeartBeat_MainWindow.InsertItem(iPreviousTaskItemCount, strNewTaskOrdial, 0);////iPreviousTaskItemCount ?2 ?2




	m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 1, szThisTask_StartTime);




	m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 2, strThisTask_ClientCount);




	m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 3, csNew_Interval_MilSec);




	m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 4, csThisTask_LastingSeconds);




	m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 6, _T("开始中"));

	// Track log task rows for OnBnClickedLogStop
	if (m_iThisTask_SelectedOperationType & MSG_LOG_TYPE) m_setLogTaskRows.insert(iThisTask_InsertLineIndex);








	csNew_Interval_MilSec = _T("");









	int nTmp = m_listHeartBeat_MainWindow.GetItemCount()-1;




	m_listHeartBeat_MainWindow.EnsureVisible(nTmp,FALSE);




 




	{//Prepare args for each thread:Added by lzq:June07









		if ( (m_iThisTask_SelectedOperationType & MSG_LOG_TYPE) )




		{




			m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 5, strThisTask_ClientCount);//? == ???




			




			
    if (0 == m_iThisTask_SelectedOperationType && (iThisTask_ClientCount > 0 || iOrigPerSecond > 0))
    {
        ToolLog(_T("No log type selected"));
        return;
    }

if (m_iThisTask_SelectedOperationType & (CLIENT_MSGLOG_BLINE | CLIENT_MSGLOG_UKEY))




			{




				CString cstrTotalItems_BLine_UKey = _T("");




				m_StateUKey_BLine_AllNum_RightTotal.GetWindowText(cstrTotalItems_BLine_UKey);




				int PreviousTasks_Total_LogNumber = _ttoi(cstrTotalItems_BLine_UKey);




				PreviousTasks_Total_LogNumber += iThisTask_TotalItems;




				cstrTotalItems_BLine_UKey.Format(_T("%d"), PreviousTasks_Total_LogNumber);









				m_StateUKey_BLine_AllNum_RightTotal.SetWindowText(cstrTotalItems_BLine_UKey);




			}




			if (m_iThisTask_SelectedOperationType & (CLIENT_MSGLOG_OPT| CLIENT_MSGLOG_NWL  | CLIENT_MSGLOG_THREAT | CLIENT_MSGLOG_DATAPROTECT | CLIENT_MSGLOG_SYSPROTECT | CLIENT_MSGLOG_BACKUP | CLIENT_MSGLOG_Virus | CLIENT_MSGLOG_NETADAPTER | CLIENT_MSGLOG_EXTDEV | CLIENT_MSGLOG_UDISKPLUG))    //added by lzq: |CLIENT_THREAT_LOG




			{




				CString cstrTotalItems_Opt_Threat = _T("");




				mMsgLog_ThreatOpt_TotalCount_RightTotal.GetWindowText(cstrTotalItems_Opt_Threat);




				int PreviousTasks_Total_LogNumber = _ttoi(cstrTotalItems_Opt_Threat);




				PreviousTasks_Total_LogNumber += iThisTask_TotalItems;




				cstrTotalItems_Opt_Threat.Format(_T("%d"), PreviousTasks_Total_LogNumber);









				mMsgLog_ThreatOpt_TotalCount_RightTotal.SetWindowText(cstrTotalItems_Opt_Threat);




			}




		}




		else




		{//?MsgLog




			m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 5, _T("0"));//0  ?int ж




		}









		if ( m_iThisTask_SelectedOperationType & FILE_LOG_TYPE )




		{




			




			//?




			m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 7, strThisTask_ClientCount);//? == ???









			CString csFileLog_TotalNum = _T("");




			m_WL_TatalNum_RightTotal.GetWindowText(csFileLog_TotalNum);




			int PreviousTasks_Total_FileLogNumber = _ttoi(csFileLog_TotalNum);




			PreviousTasks_Total_FileLogNumber += iThisTask_ClientCount;




			csFileLog_TotalNum.Format(_T("%d"), PreviousTasks_Total_FileLogNumber);









			m_WL_TatalNum_RightTotal.SetWindowText(csFileLog_TotalNum);




			




		}




		else




		{//?FileLog




			m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 7, _T("0"));//0  ?int ж




		}		




	}//Prepare End









		if ( (m_iThisTask_SelectedOperationType & MSG_LOG_TYPE) )




		{




			PLOG_SENDER_THREAD_ARG  pHeapArgsForAllThread_MsgLog = NULL;




			int iClientIndex = 0;









			for (int i=0; i< iThisTask_ClientCount; i++)




			{




				pHeapArgsForAllThread_MsgLog = new LOG_SENDER_THREAD_ARG;




				pHeapArgsForAllThread_MsgLog->csWhiteListFilePath = _T("");









				if (!pHeapArgsForAllThread_MsgLog)  




				{




					ToolLog(_T("pHeapArgsForAllThread_MsgLog  null!"));




				}




				else




				{




					//memset(pHeapArgsForAllThread_MsgLog,0,sizeof(LOG_SENDER_THREAD_ARG));




					pHeapArgsForAllThread_MsgLog->iThisTask_LineIndex = iThisTask_InsertLineIndex;




					pHeapArgsForAllThread_MsgLog->iThisTask_SelectedLogType = m_iThisTask_SelectedOperationType;
		pHeapArgsForAllThread_MsgLog->dwHttpsSubTypes = m_dwHttpsSubTypes;
					pHeapArgsForAllThread_MsgLog->dwExtDevSubTypeMask = m_dwExtDevSubTypeMask;









					pHeapArgsForAllThread_MsgLog->iMsgLog_ClientCount = iThisTask_ClientCount;




					pHeapArgsForAllThread_MsgLog->iMsgLog_EachClientTotalCount = iThisTask_EachClient_TotalItems;




					pHeapArgsForAllThread_MsgLog->iMsgLog_EachClientPerSecondCount = iRemainRight;




					pHeapArgsForAllThread_MsgLog->iMsgLog_SleepInterval = fNew_Interval_MisSec; 




					pHeapArgsForAllThread_MsgLog->iMsgLog_ClientCount_X_EachClientTotalCount = iThisTask_TotalItems;









					pHeapArgsForAllThread_MsgLog->csWhiteListFilePath = _T("");




					pHeapArgsForAllThread_MsgLog->sock = GetSocketForClient(i); // R6




					pHeapArgsForAllThread_MsgLog->iThisClient_VectorIndex = i;




				}




				




				/*




				for ( iClientIndex = 0; iClientIndex < g_nTotalRegistered_ClientCount; iClientIndex ++)




				{




					if (!(g_vecAllClientObjects[iClientIndex].ThisClient_IsSendingMsgLog()))




					{




							pHeapArgsForAllThread_MsgLog->iThisClient_VectorIndex = iClientIndex;









							g_vecAllClientObjects[iClientIndex].Set_IsSendingMsgLog(TRUE);




							g_nMsgLogNotSending_ClientCount--;




							break;




					}




				}




				*/









				AfxBeginThread((AFX_THREADPROC)ThreadFunc_MsgLogSend,(PLOG_SENDER_THREAD_ARG)pHeapArgsForAllThread_MsgLog, THREAD_PRIORITY_ABOVE_NORMAL, 0, 0, NULL); // R3//?client ??




			}




		}









		if ( m_iThisTask_SelectedOperationType & FILE_LOG_TYPE ) 




		{




			PLOG_SENDER_THREAD_ARG  pHeapArgsForAllThread_FileLog = NULL;




			int iClientIndex = 0;









			for (int i =0; i< iThisTask_ClientCount; i++)




			{




				pHeapArgsForAllThread_FileLog = new LOG_SENDER_THREAD_ARG;




				 pHeapArgsForAllThread_FileLog->csWhiteListFilePath = _T("");









				if (!pHeapArgsForAllThread_FileLog)




				{




					ToolLog(_T("pHeapArgsForAllThread_FileLog  null!"));




				}




				else




				{




					//memset(pHeapArgsForAllThread_FileLog,0,sizeof(LOG_SENDER_THREAD_ARG));




				   




					pHeapArgsForAllThread_FileLog->iThisTask_LineIndex = iThisTask_InsertLineIndex;




					pHeapArgsForAllThread_FileLog->iThisTask_SelectedLogType = m_iThisTask_SelectedOperationType;
		pHeapArgsForAllThread_FileLog->dwHttpsSubTypes = m_dwHttpsSubTypes;









					pHeapArgsForAllThread_FileLog->iMsgLog_ClientCount = iThisTask_ClientCount;




					pHeapArgsForAllThread_FileLog->iMsgLog_EachClientTotalCount = iThisTask_EachClient_TotalItems;




					pHeapArgsForAllThread_FileLog->iMsgLog_EachClientPerSecondCount = iRemainRight;




					pHeapArgsForAllThread_FileLog->iMsgLog_SleepInterval = fNew_Interval_MisSec; 




					pHeapArgsForAllThread_FileLog->iMsgLog_ClientCount_X_EachClientTotalCount = iThisTask_TotalItems;









					pHeapArgsForAllThread_FileLog->csWhiteListFilePath = strWhiteListFilePath; //?




				}









				for (iClientIndex; iClientIndex < g_nTotalRegistered_ClientCount; iClientIndex ++)




				{




					if (!(g_vecAllClientObjects[iClientIndex].ThisClient_IsSendingFileLog()))




					{




						pHeapArgsForAllThread_FileLog->iThisClient_VectorIndex = iClientIndex;









						g_vecAllClientObjects[iClientIndex].Set_IsSendingFileLog(TRUE);




						g_nFileLogNotSending_ClientCount--;




						break;




					}




				}  









				AfxBeginThread((AFX_THREADPROC)ThreadFunc_FileLogSend,(PLOG_SENDER_THREAD_ARG)pHeapArgsForAllThread_FileLog, THREAD_PRIORITY_NORMAL, 0, 0, NULL);




			}			




		}   




  




	    /*




		Sleep(20);




		{




			MSG msg;




			while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))




			{




				TranslateMessage(&msg);




				DispatchMessage(&msg);




			}




		}*/




	  




	m_listHeartBeat_MainWindow.SetItemText(iThisTask_InsertLineIndex, 6, _T("执行中"));//每客户端线程 执














	///* removed */ //modified by lzq 0621:???????????




	                  if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_REG_REG)->EnableWindow(TRUE);




	                if (!m_bAgentModeOn) GetDlgItem(IDC_BUTTON_REG_RESET)->EnableWindow(TRUE);




	                GetDlgItem(IDC_BUTTON_STOP_TASK)->EnableWindow(TRUE);









}









void CWLServerTestDlg::OnBnClicked_PortsTest()




{
	UpdateData(TRUE);   // 控件→成员：用界面当前值，避免沿用 ini/上次的旧端口




	// TODO: ??????




	if (!CheckServer_IP_Port_HBPort_NotEmpty())




	{




		ToolLog(_T("请输入客户端信息"));




		return;




	}









	CString strMsg;




	CSendInfoToServer TestConn_Reg(m_strServerIP, m_strServerPort,m_strEditCtrl_ToRegisterClient_ClientIDPrefix);




	SOCKET sockTmp_Reg_HB=INVALID_SOCKET;




	if(!TestConn_Reg.CreateConnection(sockTmp_Reg_HB,m_strServerIP,m_strServerPort))




	{




		strMsg.Format(_T("IP:%s,Port:%s 连接失败！"),m_strServerIP.GetBuffer(),m_strServerPort.GetBuffer());




		ToolLog(strMsg);




		return;




	}   




	




	TestConn_Reg.CloseConnection(sockTmp_Reg_HB);




	if(!TestConn_Reg.CreateConnection(sockTmp_Reg_HB,m_strServerIP,m_strServerPortHB))




	{




		strMsg.Format(_T("IP:%s,Port:%s 连接失败！"),m_strServerIP.GetBuffer(),m_strServerPortHB.GetBuffer());




		ToolLog(strMsg);




		return;




	}




	TestConn_Reg.CloseConnection(sockTmp_Reg_HB);









	ToolLog(_T("连接可用！"));




	return;




}










void CWLServerTestDlg::OnBnClicked_Lowest_StopTask()




{




	if (!g_bStopTask)




	{




		g_bStopTask = TRUE;




		



		GetDlgItem(IDC_BUTTON_REG_REG)->EnableWindow(FALSE);




		GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask)->EnableWindow(FALSE);




		GetDlgItem(IDC_BUTTON_STOP_TASK)->EnableWindow(FALSE);




		m_StateUKey_BLine_AllNum_RightTotal.SetWindowText(_T("0"));




		m_StateUKey_BLine_SuccessNum_Left.SetWindowText(_T("0"));









		m_WL_TatalNum_RightTotal.SetWindowText(_T("0"));




		m_WL_SuccessNum_Left.SetWindowText(_T("0"));









		mMsgLog_ThreatOpt_TotalCount_RightTotal.SetWindowText(_T("0"));




		mMsgLog_ThreatOpt_SuccessCount_Left.SetWindowText(_T("0"));









		



		GetDlgItem(IDC_BUTTON_STOP_TASK)->EnableWindow(TRUE);




	}




}









void CWLServerTestDlg::OnVScroll(UINT nSBCode, UINT nPos, CScrollBar* pScrollBar)




{




	SCROLLINFO scrollinfo;




	GetScrollInfo(SB_VERT,&scrollinfo,SIF_ALL);




	int unit=3;        




	switch (nSBCode)  




	{      




	case SB_LINEUP:          //Scroll one line up




		scrollinfo.nPos -= 1;  




		if (scrollinfo.nPos<scrollinfo.nMin)




		{  




			scrollinfo.nPos = scrollinfo.nMin;  




			break;  




		}  




		SetScrollInfo(SB_VERT,&scrollinfo,SIF_ALL);  




		ScrollWindow(0,unit); 




		break;  




	case SB_LINEDOWN:           //Scroll one line down




		scrollinfo.nPos += 1;  




		if (scrollinfo.nPos+scrollinfo.nPage>scrollinfo.nMax)  //???????ж




		{  




			scrollinfo.nPos = scrollinfo.nMax;  




			break;  




		}  




		SetScrollInfo(SB_VERT,&scrollinfo,SIF_ALL);  




		ScrollWindow(0,-unit);  




		break;  




	case SB_PAGEUP:            //Scroll one page up.




		scrollinfo.nPos -= 5;  




		if (scrollinfo.nPos<=scrollinfo.nMin)




		{  




			scrollinfo.nPos = scrollinfo.nMin;  




			break;  




		}  




		SetScrollInfo(SB_VERT,&scrollinfo,SIF_ALL);  




		ScrollWindow(0,unit*5);  




		break;  




	case SB_PAGEDOWN:        //Scroll one page down        




		scrollinfo.nPos += 5;  




		if (scrollinfo.nPos+scrollinfo.nPage>=scrollinfo.nMax)  //???????ж




		{  




			scrollinfo.nPos = scrollinfo.nMax;  




			break;  




		}  




		SetScrollInfo(SB_VERT,&scrollinfo,SIF_ALL);  




		ScrollWindow(0,-unit*5);  




		break;  




	case SB_ENDSCROLL:      //End scroll     




		break;  




	case SB_THUMBPOSITION:  //Scroll to the absolute position. The current position is provided in nPos




		break;  




	case SB_THUMBTRACK:                  //Drag scroll box to specified position. The current position is provided in nPos




		ScrollWindow(0,(scrollinfo.nPos-nPos)*unit);  




		scrollinfo.nPos = nPos;  




		SetScrollInfo(SB_VERT,&scrollinfo,SIF_ALL);




		break;  




	}









	CDialog::OnVScroll(nSBCode, nPos, pScrollBar);




}













void CWLServerTestDlg::OnBnClickedOptRegisterSametime()




{




    // TODO: ??????




    BOOL bRegisterSameTime = m_bRegisterSameTime.GetCheck();




    if (bRegisterSameTime)




    {




        ((CStatic *)GetDlgItem(IDC_STATIC_RegisteredThreadCount))->ShowWindow(SW_SHOW);




        m_RegisterThreadCount.ShowWindow(SW_SHOW);




        m_EditRegFailCD.ShowWindow(SW_SHOW);




        ((CStatic *)GetDlgItem(IDC_STATIC_REGFAIL_CD))->ShowWindow(SW_SHOW);




        ((CStatic *)GetDlgItem(IDC_STATIC_UPLOADWLCount))->ShowWindow(SW_SHOW);




        ((CStatic *)GetDlgItem(IDC_UPLOADWLCOUNT))->ShowWindow(SW_SHOW);




    }




    else




    {  




        ((CStatic *)GetDlgItem(IDC_STATIC_RegisteredThreadCount))->ShowWindow(SW_HIDE);




        m_RegisterThreadCount.ShowWindow(SW_HIDE);




        m_EditRegFailCD.ShowWindow(SW_HIDE);




        ((CStatic *)GetDlgItem(IDC_STATIC_REGFAIL_CD))->ShowWindow(SW_HIDE);




        ((CStatic *)GetDlgItem(IDC_STATIC_UPLOADWLCount))->ShowWindow(SW_HIDE);




        ((CStatic *)GetDlgItem(IDC_UPLOADWLCOUNT))->ShowWindow(SW_HIDE);




    }




}












// TTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTT



#include <winhttp.h>

#pragma comment(lib, "winhttp.lib")


// =======================================================================
// Phase 4: New method implementations (WLServerTest v2)
// =======================================================================

void CWLServerTestDlg::ApplyProjectTypeSelection()
{
	// Auto-select log categories based on project type (IEG/EDR) - aligned with C# SimulatorApp
	int sel = m_comboProjectType.GetCurSel();
	CString strType;
	m_comboProjectType.GetLBText(sel, strType);

	bool bIEG = (strType == _T("IEG"));
	bool bEDR = (strType == _T("EDR"));

	if (bIEG)
	{
		// IEG exclusive
		m_catNonWhitelist.SetCheck(BST_CHECKED);
		m_catRegProtect.SetCheck(BST_CHECKED);
		m_catUsb.SetCheck(BST_CHECKED);
		m_catUsbWarning.SetCheck(BST_CHECKED);
		m_catWlTamper.SetCheck(BST_CHECKED);
		m_catVulnProtect.SetCheck(BST_CHECKED);
		m_catProcAudit.SetCheck(BST_CHECKED);
		m_catUDiskPlug.SetCheck(BST_CHECKED);
		m_catNetAdapter.SetCheck(BST_CHECKED);
		// External device control (9 types, IEG fine-grained alerts)
		m_catExtUsbPort.SetCheck(BST_CHECKED);
		m_catExtWpd.SetCheck(BST_CHECKED);
		m_catExtCdrom.SetCheck(BST_CHECKED);
		m_catExtWlan.SetCheck(BST_CHECKED);
		m_catExtUsbEth.SetCheck(BST_CHECKED);
		m_catExtFloppy.SetCheck(BST_CHECKED);
		m_catExtBt.SetCheck(BST_CHECKED);
		m_catExtSerial.SetCheck(BST_CHECKED);
		m_catExtParallel.SetCheck(BST_CHECKED);

		// Shared (both IEG & EDR)
		m_catClientOps.SetCheck(BST_CHECKED);
		m_catOs.SetCheck(BST_CHECKED);
		m_catOutbound.SetCheck(BST_CHECKED);
		m_catFileProtect.SetCheck(BST_CHECKED);
		m_catMandatoryAccess.SetCheck(BST_CHECKED);
		m_catVirusAlert.SetCheck(BST_CHECKED);

		// Threat detection: IEG has 3 types
		m_catThreatProc.SetCheck(BST_CHECKED);
		m_catThreatReg.SetCheck(BST_CHECKED);
		m_catThreatFile.SetCheck(BST_CHECKED);

		// EDR exclusive - unchecked
		m_catFirewall.SetCheck(BST_UNCHECKED);
		m_catSysGuard.SetCheck(BST_UNCHECKED);
		m_catThreatDll.SetCheck(BST_UNCHECKED);

		// Disabled for both
		m_catThreatOs.SetCheck(BST_UNCHECKED);
	}
	else if (bEDR)
	{
		// EDR exclusive
		m_catFirewall.SetCheck(BST_CHECKED);
		m_catSysGuard.SetCheck(BST_CHECKED);

		// Shared (both IEG & EDR)
		m_catClientOps.SetCheck(BST_CHECKED);
		m_catOs.SetCheck(BST_CHECKED);
		m_catOutbound.SetCheck(BST_CHECKED);
		m_catFileProtect.SetCheck(BST_CHECKED);
		m_catMandatoryAccess.SetCheck(BST_CHECKED);
		m_catVirusAlert.SetCheck(BST_CHECKED);

		// Threat detection: EDR has all 4 types
		m_catThreatProc.SetCheck(BST_CHECKED);
		m_catThreatReg.SetCheck(BST_CHECKED);
		m_catThreatFile.SetCheck(BST_CHECKED);
		m_catThreatDll.SetCheck(BST_CHECKED);

		// IEG exclusive - unchecked
		m_catNonWhitelist.SetCheck(BST_UNCHECKED);
		m_catRegProtect.SetCheck(BST_UNCHECKED);
		m_catUsb.SetCheck(BST_UNCHECKED);
		m_catUsbWarning.SetCheck(BST_UNCHECKED);
		m_catWlTamper.SetCheck(BST_UNCHECKED);
		m_catVulnProtect.SetCheck(BST_UNCHECKED);
		m_catProcAudit.SetCheck(BST_UNCHECKED);
		m_catUDiskPlug.SetCheck(BST_UNCHECKED);
		m_catNetAdapter.SetCheck(BST_UNCHECKED);
		m_catExtUsbPort.SetCheck(BST_UNCHECKED);
		m_catExtWpd.SetCheck(BST_UNCHECKED);
		m_catExtCdrom.SetCheck(BST_UNCHECKED);
		m_catExtWlan.SetCheck(BST_UNCHECKED);
		m_catExtUsbEth.SetCheck(BST_UNCHECKED);
		m_catExtFloppy.SetCheck(BST_UNCHECKED);
		m_catExtBt.SetCheck(BST_UNCHECKED);
		m_catExtSerial.SetCheck(BST_UNCHECKED);
		m_catExtParallel.SetCheck(BST_UNCHECKED);

		// Disabled for both
		m_catThreatOs.SetCheck(BST_UNCHECKED);
	}
}
void CWLServerTestDlg::OnProjectTypeSelChange()
{
    ApplyProjectTypeSelection();
}

void CWLServerTestDlg::OnBnClickedOsWindows()
{
	LoadClientVersionCombo();
	UpdateOsInfoText();
}

void CWLServerTestDlg::OnBnClickedOsLinux()
{
	LoadClientVersionCombo();
	UpdateOsInfoText();
}

void CWLServerTestDlg::UpdateOsInfoText()
{
	BOOL bLinux = (m_radioOsLinux.GetCheck() == BST_CHECKED);
	CString strVer;
	int nSel = m_comboClientVersion.GetCurSel();
	if (nSel >= 0)
		m_comboClientVersion.GetLBText(nSel, strVer);
	CString strOS = bLinux ? _T("Linux centos7") : _T("Windows 10");
	CString strInfo;
	strInfo.Format(_T("OS: %s\r\nVer: %s"), (LPCTSTR)strOS, (LPCTSTR)strVer); // r8: 2-line in narrow box
	m_staticOsInfo.SetWindowText(strInfo);
}

void CWLServerTestDlg::OnClientVersionSelChange()
{
	UpdateOsInfoText();
}

void CWLServerTestDlg::LoadClientVersionCombo()
{
	BOOL bLinux = (m_radioOsLinux.GetCheck() == BST_CHECKED);
	m_comboClientVersion.ResetContent();
	CString strList;
	if (!bLinux)
	{
		strList = CProfileConfig::GetProfileConfigInstance()->ReadWindowsVersionList_FromIni();
		if (strList.IsEmpty())
			strList = _T("V300R011C01B090|V300R006C05B270|V300R006C02B090"); // r8: remove B030
	}
	else
	{
		strList = CProfileConfig::GetProfileConfigInstance()->ReadLinuxVersionList_FromIni();
		if (strList.IsEmpty())
			strList = _T("V300R011C11B060-Redhat7.x-x64");
	}
	int nStart = 0;
	CString strToken = strList.Tokenize(_T("|"), nStart);
	while (!strToken.IsEmpty())
	{
		m_comboClientVersion.AddString(strToken);
		strToken = strList.Tokenize(_T("|"), nStart);
	}
	m_comboClientVersion.SetCurSel(0);
	UpdateOsInfoText();
}

void CWLServerTestDlg::OnBnClickedHbStart()
{
	CString strInterval;
	m_editHbInterval.GetWindowText(strInterval);
	if (strInterval.IsEmpty()) strInterval = _T("30000");
	m_comHB_Interval.ResetContent();
	m_comHB_Interval.AddString(strInterval);
	m_comHB_Interval.SetCurSel(0);

	BOOL bLinux = (m_radioOsLinux.GetCheck() == BST_CHECKED);
	if (!bLinux)
	{
		// 结束 HB ??结束?=???结束结束结束???=9999????????????
		{
			CString strCC;
			strCC.Format(_T("%d"), g_nTotalRegistered_ClientCount > 0
				? g_nTotalRegistered_ClientCount : 1);
			m_comHB_ClientCount.ResetContent();
			m_comHB_ClientCount.AddString(strCC);
			m_comHB_ClientCount.SetCurSel(0);
			m_comHB_TotalMinutes.ResetContent();
			CString strHbDur;
			m_editHbDuration.GetWindowText(strHbDur);
			int nHbDur = _ttoi(strHbDur);
			if (nHbDur <= 0) nHbDur = 7200;
			CString strHbDurOut;
			strHbDurOut.Format(_T("%d"), nHbDur);
			m_comHB_TotalMinutes.AddString(strHbDurOut);
			m_comHB_TotalMinutes.SetCurSel(0);
		}
		GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask)->SendMessage(BM_CLICK);
	}
	else
	{
		if (m_bLinuxHbRunning)
		{
			ToolLog(_T("Linux HB already running"));
			return;
		}
		if (g_vecAllClientObjects.empty())
		{
			if (!m_bRemoteInvoke)
			{
				ToolLog(_T("Please register clients first"));
				return;
			}
			AppendLogOutput(_T("开始心跳：尚无已注册客户端，跳过（远程调用不弹框）。"));
			return;
		}
		// ???????? interval?????????
		m_nLinuxHbIntervalMs = _ttoi(strInterval);
		if (m_nLinuxHbIntervalMs <= 0) m_nLinuxHbIntervalMs = 30000;
		m_bLinuxHbRunning = TRUE;
		m_hLinuxHbThread = (HANDLE)_beginthreadex(NULL, 0,
			[](void* pArg) -> unsigned int {
				CWLServerTestDlg* pDlg = (CWLServerTestDlg*)pArg;
				int nInterval = pDlg->m_nLinuxHbIntervalMs;
				CString strHost = pDlg->m_strServerIP;
				int nPort = _ttoi(pDlg->m_strServerPort);
				int nHbPort = _ttoi(pDlg->m_strServerPortHB);
				while (pDlg->m_bLinuxHbRunning && !g_bStopTask)
				{
					CSingleLock lk(&g_csVecClients, TRUE);
					for (int i = 0; i < (int)g_vecAllClientObjects.size(); ++i)
					{
						if (!pDlg->m_bLinuxHbRunning) break;
						if (pDlg->SendLinuxHeartbeat_HTTPS(g_vecAllClientObjects[i], strHost, nPort, nHbPort))
					{
						pDlg->OnClientOnlineEdgeDetected(g_vecAllClientObjects[i]);  // t4: linux hb ok -> online edge (auto upload if checked)
					}
					else
					{
						g_vecAllClientObjects[i].Client_SetOnline(FALSE);  // t4: linux hb fail -> offline
					}
					}
					lk.Unlock();
					Sleep(nInterval);
				}
				pDlg->m_bLinuxHbRunning = FALSE;
				return 0;
			}, this, 0, NULL);
		AppendLogOutput(_T("[Linux HB] Thread started"));
	}
}

void CWLServerTestDlg::OnBnClickedHbStop()
{
	m_bLinuxHbRunning = FALSE;
	BOOL bLinux = (m_radioOsLinux.GetCheck() == BST_CHECKED);
	if (!bLinux) g_bStopTask = TRUE;
	AppendLogOutput(_T("[HB] Stop signal sent"));
}

void CWLServerTestDlg::OnBnClickedLogAdd()
{
	// v31: 日志任务已在运行时不允许重复添加（与心跳 g_nActiveHbThreads 同口径）
	for (int iRow : m_setLogTaskRows)
	{
		if (m_listHeartBeat_MainWindow.GetItemText(iRow, 6) == _T("执行中"))
		{
			AppendLogOutput(_T("[LOG] 日志任务已在运行，本次不重复添加（需先「停止任务」再添加）。"));
			return;
		}
	}
	g_bStopLogTask = TRUE;  Sleep(300);  g_bStopLogTask = FALSE;
	if (m_bLogTaskRemote)
	{
		m_bLogTaskRemote = FALSE;   // 一次性：本次点击由远程日志任务触发
		// 远程下发：至少勾选一个日志分类、至少一个通道，避免被控端弹框
		BOOL bAnyCat = FALSE;
		for (CWnd* pW = GetWindow(GW_CHILD); pW; pW = pW->GetWindow(GW_HWNDNEXT))
		{
			TCHAR szCls[32] = { 0 };
			::GetClassName(pW->GetSafeHwnd(), szCls, 32);
			if (_tcsicmp(szCls, _T("Button")) != 0) continue;
			LONG lStyle = ::GetWindowLong(pW->GetSafeHwnd(), GWL_STYLE);
			int nType = lStyle & BS_TYPEMASK;
			if (nType != BS_AUTOCHECKBOX && nType != BS_CHECKBOX) continue;
			if (::SendMessage(pW->GetSafeHwnd(), BM_GETCHECK, 0, 0) == BST_CHECKED) bAnyCat = TRUE;
		}
		if (!bAnyCat)
		{
			for (CWnd* pW = GetWindow(GW_CHILD); pW; pW = pW->GetWindow(GW_HWNDNEXT))
			{
				TCHAR szCls[32] = { 0 };
				::GetClassName(pW->GetSafeHwnd(), szCls, 32);
				if (_tcsicmp(szCls, _T("Button")) != 0) continue;
				LONG lStyle = ::GetWindowLong(pW->GetSafeHwnd(), GWL_STYLE);
				int nType = lStyle & BS_TYPEMASK;
				if (nType == BS_AUTOCHECKBOX || nType == BS_CHECKBOX)
					::SendMessage(pW->GetSafeHwnd(), BM_SETCHECK, BST_CHECKED, 0);
			}
		}
		if (!m_bLogParamsProvided)   // v32: 仅旧版控制台未携带参数时才补默认值
		{
			CString sHttps; m_editHttpsCount.GetWindowText(sHttps);
			if (_ttoi(sHttps) <= 0) m_editHttpsCount.SetWindowText(_T("1"));
			CString sTcp; m_editTcpCount.GetWindowText(sTcp);
			if (_ttoi(sTcp) <= 0) m_editTcpCount.SetWindowText(_T("1"));
			CString sEpsH; m_editHttpsEps.GetWindowText(sEpsH);
			if (_ttoi(sEpsH) <= 0) m_editHttpsEps.SetWindowText(_T("1"));
			CString sEpsT; m_editTcpEps.GetWindowText(sEpsT);
			if (_ttoi(sEpsT) <= 0) m_editTcpEps.SetWindowText(_T("1"));
		}
		m_bLogParamsProvided = FALSE;   // 一次性
	}
	DWORD dwTypes = 0;
	if (m_catClientOps.GetCheck())       dwTypes |= 0x00000001;
	if (m_catOs.GetCheck())              dwTypes |= 0x00000002;
	if (m_catOutbound.GetCheck())        dwTypes |= 0x00000004;
	if (m_catFileProtect.GetCheck())     dwTypes |= 0x00000008;
	if (m_catRegProtect.GetCheck())      dwTypes |= 0x00000010;
	if (m_catMandatoryAccess.GetCheck()) dwTypes |= 0x00000020;
	if (m_catVirusAlert.GetCheck())      dwTypes |= 0x00000040;
	if (m_catUsb.GetCheck())             dwTypes |= 0x00000080;
	if (m_catUsbWarning.GetCheck())      dwTypes |= 0x00000100;
	if (m_catUsb.GetCheck())             dwTypes |= 0x00000080;
	if (m_catUsb.GetCheck())             dwTypes |= 0x00000080;
	if (m_catFirewall.GetCheck())        dwTypes |= 0x00000200;
	if (m_catVulnProtect.GetCheck())     dwTypes |= 0x00000400;
	if (m_catProcAudit.GetCheck())       dwTypes |= 0x00000800;
	if (m_catNonWhitelist.GetCheck())    dwTypes |= 0x00001000;
	if (m_catWlTamper.GetCheck())        dwTypes |= 0x00002000;
	if (m_catSysGuard.GetCheck())        dwTypes |= 0x00004000;
	if (m_catUDiskPlug.GetCheck())       dwTypes |= 0x00008000;
	if (m_catNetAdapter.GetCheck())      dwTypes |= 0x00010000;
	if (m_catExtUsbPort.GetCheck())      dwTypes |= 0x00020000;
	if (m_catExtWpd.GetCheck())          dwTypes |= 0x00040000;
	if (m_catExtCdrom.GetCheck())        dwTypes |= 0x00080000;
	if (m_catExtWlan.GetCheck())         dwTypes |= 0x00100000;
	if (m_catExtUsbEth.GetCheck())       dwTypes |= 0x00200000;
	if (m_catExtFloppy.GetCheck())       dwTypes |= 0x00400000;
	if (m_catExtBt.GetCheck())           dwTypes |= 0x00800000;
	if (m_catExtSerial.GetCheck())       dwTypes |= 0x01000000;
	if (m_catExtParallel.GetCheck())     dwTypes |= 0x02000000;
	if (m_catThreatProc.GetCheck())      dwTypes |= 0x04000000;
	if (m_catThreatReg.GetCheck())       dwTypes |= 0x08000000;
	if (m_catThreatFile.GetCheck())      dwTypes |= 0x10000000;
	if (m_catThreatDll.GetCheck())       dwTypes |= 0x20000000;
	if (m_catThreatOs.GetCheck())        dwTypes |= 0x40000000;

		m_dwHttpsSubTypes = dwTypes;
if (dwTypes == 0)
	{
		ToolLog(_T("Please select at least one log category"));
		return;
	}

	CString strTotal, strHttpsC, strHttpsEps, strTcpC, strTcpEps, strTcpHit;
	m_editLogTotal.GetWindowText(strTotal);
	m_editHttpsCount.GetWindowText(strHttpsC);
	m_editHttpsEps.GetWindowText(strHttpsEps);
	m_editTcpCount.GetWindowText(strTcpC);
	m_editTcpEps.GetWindowText(strTcpEps);
	m_editTcpHit.GetWindowText(strTcpHit);

	int nTotal    = _ttoi(strTotal);
	int nHttpsC   = _ttoi(strHttpsC);
	int nHttpsEps = _ttoi(strHttpsEps);
	int nTcpC     = _ttoi(strTcpC);
	int nTcpEps   = _ttoi(strTcpEps);

// r7: 分离双通道——HTTPS 短连接（低 26 位）与 TCP 长连接威胁检测（高 5 位 0x7C000000）
	BOOL bHttpsLog = (dwTypes & 0x03FFFFFF) != 0;
	BOOL bTcpLog   = (dwTypes & 0x7C000000) != 0;
	BOOL bHttpsRun = bHttpsLog && (nHttpsC > 0) && (nHttpsEps > 0);
	BOOL bTcpRun   = bTcpLog   && (nTcpC   > 0) && (nTcpEps   > 0);

	
	if (!bHttpsRun && !bTcpRun)
	{
		if (bHttpsLog && !bTcpLog)
			ToolLog(_T("未添加 HTTPS 日志任务：HTTPS 客户端数和每秒条数都必须大于 0（不能为 0 或空）"));
		else if (!bHttpsLog && bTcpLog)
			ToolLog(_T("未添加 TCP 日志任务：TCP 客户端数和每秒条数都必须大于 0（不能为 0 或空）"));
		else
			ToolLog(_T("未添加日志任务：两个通道的客户端数与每秒条数都未填全（HTTPS 与 TCP 各自独立，填全任一通道即可）"));
		return;
	}
	// 两个通道互相独立：某通道参数不全只跳过该通道，另一通道照常添加
	if (bHttpsLog && !bHttpsRun)
		AppendLogOutput(_T("HTTPS 通道参数不全（客户端数/每秒条数为 0 或空），本次未添加 HTTPS 任务。"));
	if (bTcpLog && !bTcpRun)
		AppendLogOutput(_T("TCP 通道参数不全（客户端数/每秒条数为 0 或空），本次未添加 TCP 任务。"));

	CString sTmp;
	sTmp.Format(_T("%d"), nTotal);
	m_comAppLog_Task_EachClientTotalItems.ResetContent();
	m_comAppLog_Task_EachClientTotalItems.AddString(sTmp);
	m_comAppLog_Task_EachClientTotalItems.SetCurSel(0);

	// ── Channel 1: HTTPS 短连接 ──
	if (bHttpsRun)
	{
		sTmp.Format(_T("%d"), nHttpsC);
		m_comAppLog_Task_ClientCount.ResetContent();
		m_comAppLog_Task_ClientCount.AddString(sTmp);
		m_comAppLog_Task_ClientCount.SetCurSel(0);

		sTmp.Format(_T("%d"), max(1, nHttpsEps));
		m_comAppLog_Task_EachClientPerSecondItems.ResetContent();
		m_comAppLog_Task_EachClientPerSecondItems.AddString(sTmp);
		m_comAppLog_Task_EachClientPerSecondItems.SetCurSel(0);

		// r8: 把新位图(dwTypes)映射到老 hidden checkbox，AddTask 据此再 OR 回 CLIENT_MSGLOG_*
		BOOL bFileProtect = (dwTypes & 0x00000008) ? TRUE : FALSE; // -> DATAPROTECT
    BOOL bRegProtect  = (dwTypes & 0x00000010) ? TRUE : FALSE;
    BOOL bVirus       = (dwTypes & 0x00000040) ? TRUE : FALSE; // -> CLIENT_MSGLOG_Virus
    BOOL bSysGuard    = (dwTypes & 0x00004000) ? TRUE : FALSE; // -> SYSPROTECT
    BOOL bVulnProtect = (dwTypes & 0x00000400) ? TRUE : FALSE; // -> THREAT
    BOOL bNonWl       = (dwTypes & 0x00001000) ? TRUE : FALSE; // -> NWL
    BOOL bOs          = (dwTypes & 0x00000002) ? TRUE : FALSE; // -> OPT (ClientOps)
    BOOL bOutbound    = (dwTypes & 0x00000004) ? TRUE : FALSE; // -> OPT
    BOOL bMandatory   = (dwTypes & 0x00000020) ? TRUE : FALSE; // -> OPT
    BOOL bUsb         = (dwTypes & 0x00000080) ? TRUE : FALSE; // -> OPT
    BOOL bUsbWarn     = (dwTypes & 0x00000100) ? TRUE : FALSE; // -> OPT
    BOOL bFirewall    = (dwTypes & 0x00000200) ? TRUE : FALSE; // -> OPT
    BOOL bProcAudit   = (dwTypes & 0x00000800) ? TRUE : FALSE; // -> OPT
    BOOL bWlTamper    = (dwTypes & 0x00002000) ? TRUE : FALSE; // -> OPT
    BOOL bUdiskPlug   = (dwTypes & 0x00008000) ? TRUE : FALSE; // -> UDISKPLUG

    // Set CLIENT_MSGLOG_* bits for HTTPS categories (old-style log sender compatibility)
    if (bFileProtect)           m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_DATAPROTECT;
    if (bSysGuard)              m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_SYSPROTECT;
    // bVulnProtect goes to OPT (not THREAT) - aligned with C# VulDefense HTTPS category
    if (bVirus)                 m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_Virus;
    if (bNonWl)                 m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_NWL;
    if (bOs || bOutbound || bMandatory || bUsb || bUsbWarn || bFirewall || bProcAudit || bWlTamper || bRegProtect || bVulnProtect)
        m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_OPT;
    if (bUdiskPlug)             m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_UDISKPLUG;

    // Warn about unimplemented categories
    DWORD dwUnsupported = (dwTypes & 0x03FFFFFF) & ~(0x00000008 | 0x00000010 | 0x00000040 | 0x00004000 | 0x00000400 | 0x00001000 | 0x00000002 | 0x00000004 | 0x00000020 | 0x00000080 | 0x00000100 | 0x00000200 | 0x00000800 | 0x00002000 | 0x00008000 | 0x00000001); // ClientOps(0x01) not in enum
    if (dwUnsupported) {
        CString s; s.Format(_T("[LOG][WARN] Unsupported HTTPS categories (bits=0x%08X)"), dwUnsupported);
        AppendLogOutput(s);
    }

    // Extension bits (NETADAPTER + EXTDEV)
    if (dwTypes & 0x00010000) m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_NETADAPTER;
    m_dwExtDevSubTypeMask = dwTypes & 0x03FE0000;
    if (dwTypes & 0x03FE0000) m_iThisTask_SelectedOperationType |= CLIENT_MSGLOG_EXTDEV;
if (bHttpsRun) OnBnClickedButton_Lowest_AddTask();
		// 还原 hidden checkbox 防止下次复选
		/*removed*/;
		/*removed*/;
		/*removed*/;
		/*removed*/;
		/*removed*/;
		AppendLogOutput(_T("[LOG] HTTPS 通道任务已添加"));
	}

// ── Channel 2: TCP 长连接威胁检测 ──
	if (bTcpRun)
	{
		sTmp.Format(_T("%d"), nTcpC);
		m_comAppLog_Task_ClientCount.ResetContent();
		m_comAppLog_Task_ClientCount.AddString(sTmp);
		m_comAppLog_Task_ClientCount.SetCurSel(0);

		sTmp.Format(_T("%d"), max(1, nTcpEps));
		m_comAppLog_Task_EachClientPerSecondItems.ResetContent();
		m_comAppLog_Task_EachClientPerSecondItems.AddString(sTmp);
		m_comAppLog_Task_EachClientPerSecondItems.SetCurSel(0);

		// Set threat detection type for TCP channel
		m_iThisTask_SelectedOperationType = (int)((dwTypes & 0x7C000000) | CLIENT_MSGLOG_THREAT);
		if (nTcpC > 0) OnBnClickedButton_Lowest_AddTask();

		AppendLogOutput(_T("[LOG] TCP 威胁通道任务已添加"));
	}
}

void CWLServerTestDlg::OnBnClickedLogStop()
{
	g_bStopLogTask = TRUE; // r3: only stop log, leave HB running
	// Only update threat log task rows, not heartbeat rows sharing the same list
	for (int iRow : m_setLogTaskRows)
	{
		CString strStatus = m_listHeartBeat_MainWindow.GetItemText(iRow, 6);
		if (strStatus == _T("执行中"))
			m_listHeartBeat_MainWindow.SetItemText(iRow, 6, _T("已停止"));
	}
	AppendLogOutput(_T("[LOG] Stop task sent"));
}


void CWLServerTestDlg::OnBnClickedWlFileChooseButton()
{
	CString cstrFile;
	CFileDialog dlgFile(TRUE, NULL, NULL, OFN_HIDEREADONLY, _T("Describe Files (*.wl)|*.wl|"), NULL);
	if (dlgFile.DoModal()) { cstrFile = dlgFile.GetPathName(); m_WLFilePathEdit.SetWindowText(cstrFile); }
}

void CWLServerTestDlg::OnBnClickedDebug()
{
	g_bEnableDebugOutput = m_chkDebug.GetCheck();
}

void CWLServerTestDlg::OnBnClickedUnselectAll()
{
	m_catClientOps.SetCheck(BST_UNCHECKED);
	m_catOs.SetCheck(BST_UNCHECKED);
	m_catOutbound.SetCheck(BST_UNCHECKED);
	m_catFileProtect.SetCheck(BST_UNCHECKED);
	m_catRegProtect.SetCheck(BST_UNCHECKED);
	m_catMandatoryAccess.SetCheck(BST_UNCHECKED);
	m_catVirusAlert.SetCheck(BST_UNCHECKED);
	m_catUsb.SetCheck(BST_UNCHECKED);
	m_catUsbWarning.SetCheck(BST_UNCHECKED);
	m_catFirewall.SetCheck(BST_UNCHECKED);
	m_catVulnProtect.SetCheck(BST_UNCHECKED);
	m_catProcAudit.SetCheck(BST_UNCHECKED);
	m_catNonWhitelist.SetCheck(BST_UNCHECKED);
	m_catWlTamper.SetCheck(BST_UNCHECKED);
	m_catSysGuard.SetCheck(BST_UNCHECKED);
	m_catUDiskPlug.SetCheck(BST_UNCHECKED);
	m_catNetAdapter.SetCheck(BST_UNCHECKED);
	m_catExtUsbPort.SetCheck(BST_UNCHECKED);
	m_catExtWpd.SetCheck(BST_UNCHECKED);
	m_catExtCdrom.SetCheck(BST_UNCHECKED);
	m_catExtWlan.SetCheck(BST_UNCHECKED);
	m_catExtUsbEth.SetCheck(BST_UNCHECKED);
	m_catExtFloppy.SetCheck(BST_UNCHECKED);
	m_catExtBt.SetCheck(BST_UNCHECKED);
	m_catExtSerial.SetCheck(BST_UNCHECKED);
	m_catExtParallel.SetCheck(BST_UNCHECKED);
	m_catThreatProc.SetCheck(BST_UNCHECKED);
	m_catThreatReg.SetCheck(BST_UNCHECKED);
	m_catThreatFile.SetCheck(BST_UNCHECKED);
	m_catThreatDll.SetCheck(BST_UNCHECKED);
	m_catThreatOs.SetCheck(BST_UNCHECKED);
}
void CWLServerTestDlg::OnBnClickedWlUpload()
{
	// v15: IDC_WHITE_LIST is hidden; check file path, force-check it, then delegate
	CString strWLPath;
	m_WLFilePathEdit.GetWindowText(strWLPath);
	if (strWLPath.IsEmpty())
	{
		ToolLog(_T("请选择白名单文件"));
		return;
	}
	if (!PathFileExists(strWLPath))
	{
		ToolLog(_T("请选择文件路径"));
		return;
	}
	// Force-check the hidden IDC_WHITE_LIST so AddTask picks up FILE_LOG_TYPE
	CButton* pWLChk = (CButton*)NULL /*removed*/;
	if (pWLChk) pWLChk->SetCheck(BST_CHECKED);
	OnBnClickedButton_Lowest_AddTask();
	if (pWLChk) pWLChk->SetCheck(BST_UNCHECKED); // restore
	AppendLogOutput(_T("[WL] Whitelist upload task added"));
}

void CWLServerTestDlg::OnBnClickedUploadCfg()
{
	DebugTrace("OnBnClickedUploadCfg entered");
	// t5: ?????????????????????????????????Σ????????????????
	// ???????????????????? -> ???????? (CSingleLock) ????????????????桩 -> ????????
	// ?? ?????????汾??????? -> GetTickCount64 ????????? -> ?ж????? -> ???????????
	DebugTrace("checking empty clients");
	if (g_vecAllClientObjects.empty())
	{
		if (!m_bRemoteInvoke)
		{
			ToolLog(_T("Please register clients first"));
			return;
		}
		AppendLogOutput(_T("上传配置：尚无已注册客户端，跳过本次上传（远程调用不弹框）。"));
		return;
	}

	std::string strCfgJson;
	CString strErrMsg;
	if (!CClientConfigUploader::LoadClientConfigTemplate(strCfgJson, strErrMsg))
	{
		WriteError(_T("[CFG-UPLOAD] load template failed: %s"), strErrMsg.GetString());
		DebugTrace("load template failed");
		ToolLog(strErrMsg.IsEmpty() ? _T("Load config template failed") : strErrMsg);
		return;
	}

	// ??????????????????????????? (ComputerID, IP) ?????? -------------------------------
	struct CfgUploadTarget
	{
		CString strComputerID;
		CString strClientIP;
	};
	std::vector<CfgUploadTarget> vecTargets;
	{
		CSingleLock lk(&g_csVecClients, TRUE);
		for (int i = 0; i < (int)g_vecAllClientObjects.size(); ++i)
		{
			if (g_vecAllClientObjects[i].Client_IsRegistered())
			{
				CfgUploadTarget tgt;
				tgt.strComputerID = g_vecAllClientObjects[i].Client_GetComputerID();
				tgt.strClientIP   = g_vecAllClientObjects[i].GetClientIP();
				vecTargets.push_back(tgt);
			}
		}
	}

	DebugTrace("no registered targets");
	if (vecTargets.empty())
	{
		if (!m_bRemoteInvoke)
		{
			ToolLog(_T("No registered clients to upload config"));
			return;
		}
		AppendLogOutput(_T("上传配置：无已注册客户端，跳过上传。"));
		return;
	}

	ULONGLONG ullBatchStart = GetTickCount64();   // t5: ????????????
	int nBatchCount = 0;
	DebugTrace("batch loop starting");
	WriteInfo(_T("[CFG-UPLOAD] manual batch start, target=%d"), (int)vecTargets.size());


	// ?????????????б?????????????????????? -------------------------------
	CString strIdPre = m_strEditCtrl_ToRegisterClient_ClientIDPrefix;
	// Fix9: launch background thread for batch upload to avoid UI freeze
	CfgManualUploadThreadArg* pArg = new CfgManualUploadThreadArg();
	pArg->vecTargets.reserve(vecTargets.size());
	for (int i = 0; i < (int)vecTargets.size(); ++i)
		pArg->vecTargets.push_back(std::make_pair(vecTargets[i].strComputerID, vecTargets[i].strClientIP));
	pArg->strCfgJson = strCfgJson;
	pArg->strServerIP = m_strServerIP;
	pArg->strServerPort = m_strServerPort;
	pArg->strIdPre = strIdPre;
	pArg->hWnd = GetSafeHwnd();
	pArg->pDlg = this;
	AppendLogOutput(_T("[CFG-UPLOAD] manual upload background thread starting..."));
	_beginthreadex(NULL, 0,
		[](void* pParam) -> unsigned int {
			CfgManualUploadThreadArg* pArg = (CfgManualUploadThreadArg*)pParam;
			CWLServerTestDlg* pDlg = pArg->pDlg;
			int nBatchCount = 0;
			for (int i = 0; i < (int)pArg->vecTargets.size(); ++i)
			{
				if (g_bStopTask) break;
				CSendInfoToServer snd(pArg->strServerIP, pArg->strServerPort, pArg->strIdPre);
				// Fix13: unified full upload (main config + all policy modules)
				BOOL bAll = pDlg->UploadAllCfgModulesToServer(snd,
				                                               pArg->vecTargets[i].first,
				                                               pArg->vecTargets[i].second,
				                                               pArg->strCfgJson);
				if (bAll)
					InterlockedIncrement64(&g_nCfgUploadOk64);
				else
					if (!pDlg->AddCfgUploadRetry(pArg->vecTargets[i].first, pArg->vecTargets[i].second))
						InterlockedIncrement64(&g_nCfgUploadFail64);
				++nBatchCount;
			}
			::PostMessage(pArg->hWnd, WM_APP + 101, 0, 0);
			delete pArg;
			return 0;
		}, pArg, 0, NULL);

	ULONGLONG ullBatchCost = GetTickCount64() - ullBatchStart;   // t5: ???????????????
	WriteInfo(_T("[CFG-UPLOAD] manual batch done, count=%d, cost=%llu ms"), nBatchCount, ullBatchCost);
	CString strDone;
	strDone.Format(_T("[CFG-UPLOAD] manual upload done, count=%d, cost=%llu ms"), nBatchCount, ullBatchCost);
	AppendLogOutput(strDone);
	PostMessage(WM_APP + 101, 0, 0);   // t7: refresh stats text immediately
}

void CWLServerTestDlg::OnBnClickedChkAutoUploadCfg()
{
	// UI ????????????????棬?????????????棨??????????? HWND??
	m_bAutoUploadCfgChecked = (m_chkAutoUploadCfg.GetCheck() == BST_CHECKED);
	// t7: persist switch to INI for next launch
	CProfileConfig* pCfg = CProfileConfig::GetProfileConfigInstance();
	if (pCfg) pCfg->WriteAutoUploadCfg_ToIni(m_bAutoUploadCfgChecked);
	AppendLogOutput(m_bAutoUploadCfgChecked ? _T("[CFG-UPLOAD] auto upload on online enabled")
	                                        : _T("[CFG-UPLOAD] auto upload on online disabled"));
}

void CWLServerTestDlg::LoadCfgUploadSettingsFromIni()
{
	CProfileConfig* pCfg = CProfileConfig::GetProfileConfigInstance();
	if (!pCfg) return;

	// auto upload switch: restore from INI, then sync checkbox
	m_bAutoUploadCfgChecked = pCfg->ReadAutoUploadCfg_FromIni();
	m_chkAutoUploadCfg.SetCheck(m_bAutoUploadCfgChecked ? BST_CHECKED : BST_UNCHECKED);

	// retry params: use INI if present, else persist defaults for exposure
	int nMax = pCfg->ReadCfgRetryMaxAttempts_FromIni();
	if (nMax <= 0) { nMax = 4; pCfg->WriteCfgRetryMaxAttempts_ToIni(nMax); }
	g_nCfgRetryMaxAttempts = nMax;

	int nDelay = pCfg->ReadCfgRetryBaseDelayMs_FromIni();
	if (nDelay <= 0) { nDelay = 1000; pCfg->WriteCfgRetryBaseDelayMs_ToIni(nDelay); }
	g_nCfgRetryBaseDelayMs = nDelay;

	WriteInfo(_T("[CFG-UPLOAD] ini loaded: auto=%d maxAttempts=%d baseDelayMs=%d"),
		(m_bAutoUploadCfgChecked ? 1 : 0), g_nCfgRetryMaxAttempts, g_nCfgRetryBaseDelayMs);
}

// Fix13: unified full client config upload (main config + all policy modules).
// Shared by auto upload, manual upload and retry thread, so every path uploads the
// same complete module set; retry can heal partial failures that happen right after
// a client comes online (auto upload), instead of only reposting CMDID 201.
BOOL CWLServerTestDlg::UploadAllCfgModulesToServer(CSendInfoToServer& snd,
                                                    const CString& strComputerID,
                                                    const CString& strClientIP,
                                                    const std::string& strCfgJson)
{
	int nRet = snd.SendClientConfigToServer((LPTSTR)(LPCTSTR)strComputerID,
	                                        (LPTSTR)(LPCTSTR)strClientIP,
	                                        strCfgJson.c_str());
	// t8: full-spec policy rule upload (aligned with IEG client)
	BOOL bFP    = snd.SendClientFileProtectToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bReg   = snd.SendClientRegProtectToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bProc  = snd.SendClientProcessAuditToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bMac   = snd.SendClientMacSubObjToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bTP    = snd.SendClientTrustProcessToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bTPath = snd.SendClientTrustPathToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bFPE   = snd.SendClientFileProtectExceptionToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bRPE   = snd.SendClientRegProtectExceptionToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bUser  = snd.SendClientOSUserToServer((LPTSTR)(LPCTSTR)strComputerID);
	// Fix11: additional policy modules
	BOOL bOSRes = snd.SendClientOSResourceToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bScan  = snd.SendClientScanExcludeToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bUSBWL = snd.SendClientUsbWhitelistToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bUDisk = snd.SendClientUDiskToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bWiFi  = snd.SendClientWiFiToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bIll   = snd.SendClientIllegalConnectToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bFW    = snd.SendClientFirewallToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bBase  = snd.SendClientBaseLineToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bUK    = snd.SendClientUSBKeyToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bMacDom= snd.SendClientMacDomainToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bThreat= snd.SendClientThreatDetectToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bWS    = snd.SendClientWorkSheetToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bWSR   = snd.SendClientWorkSheetResultToServer((LPTSTR)(LPCTSTR)strComputerID);
	// Fix11b: additional policy modules (MAC exception / trust signer / virus upgrade / surveil / data guard / backup)
	BOOL bMacExc= snd.SendClientMacExceptionToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bTrSgn = snd.SendClientTrustSignerToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bVUpg  = snd.SendClientVirusUpgradeToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bSurv  = snd.SendClientSurveilToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bDGuard= snd.SendClientDataGuardToServer((LPTSTR)(LPCTSTR)strComputerID);
	BOOL bBackup= snd.SendClientBackupToServer((LPTSTR)(LPCTSTR)strComputerID);

	WriteInfo(_T("[CFG-UPLOAD] full upload computerID=%s ip=%s ret=%d"), strComputerID.GetString(), strClientIP.GetString(), nRet);
	return (nRet == CFG_UPLOAD_RET_OK && bFP && bReg && bProc && bMac && bTP && bTPath && bFPE && bRPE && bUser && bOSRes && bScan && bUSBWL && bUDisk && bWiFi && bIll && bFW && bBase && bUK && bMacDom && bThreat && bWS && bWSR && bMacExc && bTrSgn && bVUpg && bSurv && bDGuard && bBackup);
}

void CWLServerTestDlg::UploadClientConfigForClient(client& cclient)
{
	// ??????????4???????????????3?????????????????
	std::string strCfgJson;
	CString strErrMsg;
	if (!CClientConfigUploader::LoadClientConfigTemplate(strCfgJson, strErrMsg))
	{
		WriteError(_T("[CFG-UPLOAD] load template failed: %s"), strErrMsg.GetString());
		return;
	}

	CString strComputerID = cclient.Client_GetComputerID();
	CString strClientIP   = cclient.GetClientIP();
	CString strIdPre      = m_strEditCtrl_ToRegisterClient_ClientIDPrefix;

	CSendInfoToServer snd(m_strServerIP, m_strServerPort, strIdPre);
	// Fix13: unified full upload -> auto upload uploads exactly the same complete
	// module set as manual upload; partial failures are healed by full retry
	if (UploadAllCfgModulesToServer(snd, strComputerID, strClientIP, strCfgJson))
	{
		InterlockedIncrement64(&g_nCfgUploadOk64);
	}
	else
	{
		// t6: failed -> enqueue retry, final ok/fail counted in retry thread
		if (!AddCfgUploadRetry(strComputerID, strClientIP))
		{
			InterlockedIncrement64(&g_nCfgUploadFail64);
			WriteInfo(_T("[CFG-UPLOAD] enqueue retry failed, drop computerID=%s"), strComputerID.GetString());
		}
	}
	PostMessage(WM_APP + 101, 0, 0);   // t7: refresh stats text immediately
}
BOOL CWLServerTestDlg::AddCfgUploadRetry(const CString& strComputerID, const CString& strClientIP)
{
	if (strComputerID.IsEmpty())
		return FALSE;

	// t6: queue limit + dedup by ComputerID (one pending item per terminal)
	{
		CSingleLock lk(&g_csCfgRetryQueue, TRUE);
		if ((int)g_vecCfgRetryQueue.size() >= g_nCfgRetryQueueLimit)
		{
			WriteInfo(_T("[CFG-UPLOAD] retry queue full, drop computerID=%s"), strComputerID.GetString());
			return FALSE;
		}
		for (int i = 0; i < (int)g_vecCfgRetryQueue.size(); ++i)
		{
			if (g_vecCfgRetryQueue[i].strComputerID == strComputerID)
			{
				WriteInfo(_T("[CFG-UPLOAD] retry dup skip computerID=%s"), strComputerID.GetString());
				return TRUE; // already queued, treat as ok
			}
		}
		CfgUploadRetryItem item;
		item.strComputerID    = strComputerID;
		item.strClientIP      = strClientIP;
		item.nRetryCount      = 0;
		item.ullNextRetryTick = GetTickCount64() + g_nCfgRetryBaseDelayMs; // 1st retry after 1s
		g_vecCfgRetryQueue.push_back(item);
		InterlockedIncrement64(&g_nCfgUploadRetry64);
	}
	WriteInfo(_T("[CFG-UPLOAD] enqueued retry computerID=%s"), strComputerID.GetString());

	// t6: lazy start retry thread if not running
	if (!m_bCfgRetryThreadRunning)
	{
		m_bCfgRetryThreadRunning = TRUE;
		m_hCfgRetryThread = (HANDLE)_beginthreadex(NULL, 0,
			[](void* pArg) -> unsigned int {
				CWLServerTestDlg* pDlg = (CWLServerTestDlg*)pArg;
				while (pDlg->m_bCfgRetryThreadRunning && !g_bStopTask)
				{
					CfgUploadRetryItem item;
					BOOL bGot = FALSE;
					{
						CSingleLock lk(&g_csCfgRetryQueue, TRUE);
						ULONGLONG ullNow = GetTickCount64();
						for (int i = 0; i < (int)g_vecCfgRetryQueue.size(); ++i)
						{
							if (g_vecCfgRetryQueue[i].ullNextRetryTick <= ullNow)
							{
								item = g_vecCfgRetryQueue[i];
								g_vecCfgRetryQueue.erase(g_vecCfgRetryQueue.begin() + i);
								bGot = TRUE;
								break;
							}
						}
					}
					if (!bGot) { Sleep(100); continue; }

					std::string strCfgJson;
					CString strErrMsg;
					if (!CClientConfigUploader::LoadClientConfigTemplate(strCfgJson, strErrMsg))
					{
						InterlockedIncrement64(&g_nCfgUploadFail64);
						pDlg->PostMessage(WM_APP + 101, 0, 0);   // t7: refresh stats text
						WriteError(_T("[CFG-UPLOAD] retry load template failed, drop computerID=%s: %s"),
							item.strComputerID.GetString(), strErrMsg.GetString());
						continue;
					}

					CSendInfoToServer snd(pDlg->m_strServerIP, pDlg->m_strServerPort,
						pDlg->m_strEditCtrl_ToRegisterClient_ClientIDPrefix);
					// Fix13: retry re-uploads the FULL set (main config + all policy modules)
					// so a partial failure right after client online is healed to the same
					// complete configuration as manual upload, instead of only reposting CMDID 201.
					BOOL bRet = pDlg->UploadAllCfgModulesToServer(snd,
						item.strComputerID, item.strClientIP, strCfgJson);
					WriteInfo(_T("[CFG-UPLOAD] retry computerID=%s ip=%s attempt=%d ret=%d"),
						item.strComputerID.GetString(), item.strClientIP.GetString(), item.nRetryCount + 1, bRet);

					if (bRet)
					{
						InterlockedIncrement64(&g_nCfgUploadOk64);
						pDlg->PostMessage(WM_APP + 101, 0, 0);   // t7: refresh stats text
						continue;
					}

					++item.nRetryCount;
					if (item.nRetryCount >= g_nCfgRetryMaxAttempts)
					{
						InterlockedIncrement64(&g_nCfgUploadFail64);
						pDlg->PostMessage(WM_APP + 101, 0, 0);   // t7: refresh stats text
						WriteInfo(_T("[CFG-UPLOAD] retry exhausted, drop computerID=%s"), item.strComputerID.GetString());
						continue;
					}
					// backoff: 1s->2s->4s->8s (attempt k => 2^(k-1) s)
					ULONGLONG ullDelay = (ULONGLONG)g_nCfgRetryBaseDelayMs * (1ULL << (item.nRetryCount - 1));
					item.ullNextRetryTick = GetTickCount64() + ullDelay;
					{
						CSingleLock lk(&g_csCfgRetryQueue, TRUE);
						g_vecCfgRetryQueue.push_back(item);
					}
				}
				pDlg->m_bCfgRetryThreadRunning = FALSE;
				return 0;
			}, this, 0, NULL);
		if (m_hCfgRetryThread) CloseHandle(m_hCfgRetryThread); // handle not awaited; flag-based stop
		AppendLogOutput(_T("[CFG-UPLOAD] retry thread started"));
	}
	return TRUE;
}

void CWLServerTestDlg::OnClientOnlineEdgeDetected(client& cclient, BOOL bForce)
{
	// ????ж??????????->?????????????????????
	// bForce=TRUE ???????????????????????????????????????????θ???????
	BOOL bWasOnline = cclient.Client_IsOnline();
	if (!bForce && bWasOnline)
	{
		WriteInfo(_T("[CFG-UPLOAD] still online, skip edge trigger, computerID=%s"), cclient.Client_GetComputerID().GetString());
		return;
	}
	cclient.Client_SetOnline(TRUE);
	if (!m_bAutoUploadCfgChecked)
	{
		WriteInfo(_T("[CFG-UPLOAD] online edge, auto upload disabled, computerID=%s"), cclient.Client_GetComputerID().GetString());
		return;
	}
	WriteInfo(_T("[CFG-UPLOAD] online edge detected, trigger auto upload, computerID=%s"), cclient.Client_GetComputerID().GetString());
	// Fix9: launch auto-upload in background thread to avoid blocking heartbeat thread
	client* pClientCopy = new client(cclient);
	_beginthreadex(NULL, 0,
		[](void* pParam) -> unsigned int {
			client* pClient = (client*)pParam;
			if (g_WLServerTestDlg) g_WLServerTestDlg->UploadClientConfigForClient(*pClient);
			delete pClient;
			return 0;
		}, pClientCopy, 0, NULL);
}

void CWLServerTestDlg::OnBnClickedWlStop2()
{
	GetDlgItem(IDC_BUTTON_STOP_TASK)->SendMessage(BM_CLICK);
	AppendLogOutput(_T("[WL] Stop whitelist upload"));
}

void CWLServerTestDlg::OnBnClickedWlPreview()
{
	CString strPath;
	m_WLFilePathEdit.GetWindowText(strPath);
	if (strPath.IsEmpty())
	{
		ToolLog(_T("Please select a whitelist file first"));
		return;
	}
	CWhitelistPreviewDlg dlg(strPath, this);
	dlg.DoModal();
}

void CWLServerTestDlg::OnBnClickedVerMgmt()
{
	// r7: 打开版本管理前按当前 OS 选择显示对应版本列表
	BOOL bLinux = (m_radioOsLinux.GetCheck() == BST_CHECKED);
	CVersionManagementDlg dlg(bLinux, this);
	dlg.DoModal();
	LoadClientVersionCombo();
}

void CWLServerTestDlg::OnBnClickedLogHelp()
{
	CLogCategoryHelpDlg dlg(this);
	dlg.DoModal();
}



void CWLServerTestDlg::OnTimer(UINT_PTR nIDEvent)
{
	if (nIDEvent == 100) { SampleStats(); SendStatus(); return; }
	if (nIDEvent == 103) { LocalSampleStats(); return; }
	if (nIDEvent == 303) { LockLocalButtons(m_bAgentModeOn); return; }
	if (nIDEvent == 104)
	{
		if (m_bRegisterSameTime_Now) return;   // 注册仍在进行
		KillTimer(104);
		int n = m_nSceneHbPending;
		m_nSceneHbPending = 0;
		if (n > 0) StartSceneAfterRegister(n);
		return;
	}
	if (nIDEvent == 101) { KillTimer(101); OnAgentArmed(); return; }
	if (nIDEvent == 102)
	{
		KillTimer(102);
		int nLocal = m_nLocalPendingCount;
		m_nLocalPendingCount = 0;
		if (nLocal > 0)
		{
			BOOL bOk = StartLocalScene(nLocal);
			if (m_pCtrlDlg && ::IsWindow(m_pCtrlDlg->GetSafeHwnd()))
			{
				CString s;
				if (bOk) s.Format(_T("本机已起压 %d 台（进程内）。"), nLocal);
				else     s = _T("本机起压失败：请检查主界面注册参数（前缀/起始IP/数量）。");
				m_pCtrlDlg->AppendEvent(s);
				m_pCtrlDlg->SetLocalRowState(bOk ? _T("本机打压中") : _T("本机起压失败"));
			}
		}
		return;
	}
	if (nIDEvent == 1)
	{
		UpdateStatsDisplay();
	}
	CDialog::OnTimer(nIDEvent);
}

void CWLServerTestDlg::UpdateStatsDisplay()
{
	CString s;
	s.Format(_T("%d"), g_nTotalRegistered_ClientCount);
	m_stRegTotal.SetWindowText(s);
	m_stRegSucc.SetWindowText(s);
	s.Format(_T("%d"), g_nHeartBeatSending_ClientCount);
	m_stHbOnline.SetWindowText(s);
	s.Format(_T("%d"), g_nTotalRegistered_ClientCount);
	m_stHbTotal.SetWindowText(s);
	s.Format(_T("%lld"), m_lMsgLogSuccessCount);
	m_stLogSucc2.SetWindowText(s);
	s.Format(_T("%lld"), m_lFileLog_WL_SuccessCount);
	m_stWlSucc2.SetWindowText(s);
	// t7: cfg upload stats (ok / fail / retry count)
	s.Format(_T("%lld / %lld / %lld"), (LONG64)g_nCfgUploadOk64,
		(LONG64)g_nCfgUploadFail64, (LONG64)g_nCfgUploadRetry64);
	m_stCfgUploadStat.SetWindowText(s);
}

void CWLServerTestDlg::AppendLogOutput(LPCTSTR szMsg)
{
	CString* pStr = new CString(szMsg);
	PostMessage(WM_APP + 100, (WPARAM)pStr, 0);
}

LRESULT CWLServerTestDlg::OnAppendLogOutput(WPARAM wParam, LPARAM /*lParam*/)
{
	CString* pStr = (CString*)wParam;
	if (!pStr) return 0;

	// v20: ES_READONLY edits silently ignore ReplaceSel; lift it while writing
	const BOOL bReadOnly = m_editLogOutput.SetReadOnly(FALSE);
	int nLen = m_editLogOutput.GetWindowTextLength();
	m_editLogOutput.SetSel(nLen, nLen);
		CString strTime;
	SYSTEMTIME st;
	GetLocalTime(&st);
	strTime.Format(_T("[%04d-%02d-%02d %02d:%02d:%02d.%03d] "),
		st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
	m_editLogOutput.ReplaceSel(strTime + *pStr + _T("\r\n"));
	// v9: 从顶部显示，不自动滚到底??
	m_editLogOutput.SetSel(0, 0);
	m_editLogOutput.PostMessage(EM_SCROLL, SB_TOP, 0);
	m_editLogOutput.SetReadOnly(bReadOnly);
	delete pStr;
	return 0;
}

LRESULT CWLServerTestDlg::OnCfgUploadStatUpdate(WPARAM /*wParam*/, LPARAM /*lParam*/)
{
	UpdateStatsDisplay();
	return 0;
}

BOOL CWLServerTestDlg::SendLinuxHeartbeat_HTTPS(client& curClient,
	CString strHost, int nPort, int /*nHbPort*/)
{
	HINTERNET hSession = NULL;
	HINTERNET hConn    = NULL;
	HINTERNET hReq     = NULL;
	BOOL bOK = FALSE;

	WCHAR wHost[256] = {0};
	MultiByteToWideChar(CP_ACP, 0, CT2A(strHost), -1, wHost, 256);

	hSession = WinHttpOpen(L"WLServerTest/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
		WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSession) goto cleanup;

	hConn = WinHttpConnect(hSession, wHost, (INTERNET_PORT)nPort, 0);
	if (!hConn) goto cleanup;

	hReq = WinHttpOpenRequest(hConn, L"POST", L"/USM/clientHeartbeat.do",
		NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
		WINHTTP_FLAG_SECURE);
	if (!hReq) goto cleanup;

	{
		DWORD dwSecFlags = SECURITY_FLAG_IGNORE_UNKNOWN_CA
			| SECURITY_FLAG_IGNORE_CERT_DATE_INVALID
			| SECURITY_FLAG_IGNORE_CERT_CN_INVALID
			| SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
		WinHttpSetOption(hReq, WINHTTP_OPTION_SECURITY_FLAGS, &dwSecFlags, sizeof(DWORD));

		CString strIP = curClient.GetClientIP();
		int ip[4] = {0};
		_stscanf(strIP, _T("%d.%d.%d.%d"), &ip[0], &ip[1], &ip[2], &ip[3]);
		CString strMac;
		strMac.Format(_T("02-00-%02X-%02X-%02X-%02X"), ip[0], ip[1], ip[2], ip[3]);

		CString strJson;
		strJson.Format(
			_T("[{\"ComputerID\":\"%s\",\"CMDTYPE\":200,\"CMDID\":200,")
			_T("\"Domain\":\"\",\"CMDContent\":{\"dwCPU\":1,\"dwMem\":20,")
			_T("\"WindowsVersion\":\"Linux centos7\",\"ComputerName\":\"\",")
			_T("\"ComputerIP\":\"%s\",\"ComputerMac\":\"%s\",")
			_T("\"bootTime\":0,\"bootTimeStr\":\"\",")
			_T("\"Partiton\":[{\"Drive\":\"C:\",\"TotalSize\":\"100G\",\"UsageRate\":\"30%%\"}]},")
			_T("\"clientLanguage\":\"zh\"}]"),
			(LPCTSTR)curClient.Client_GetComputerID(),
			(LPCTSTR)strIP,
			(LPCTSTR)strMac
		);

		int nUtf8Len = WideCharToMultiByte(CP_UTF8, 0, CT2W(strJson), -1, NULL, 0, NULL, NULL);
		std::string bodyUtf8(nUtf8Len, '\0');
		WideCharToMultiByte(CP_UTF8, 0, CT2W(strJson), -1, &bodyUtf8[0], nUtf8Len, NULL, NULL);
		if (!bodyUtf8.empty() && bodyUtf8.back() == '\0')
			bodyUtf8.pop_back();

		BOOL bSent = WinHttpSendRequest(hReq,
			L"Content-Type: application/json\r\nCharset: UTF-8\r\n",
			(DWORD)-1L,
			(LPVOID)bodyUtf8.c_str(),
			(DWORD)bodyUtf8.size(),
			(DWORD)bodyUtf8.size(),
			0);
		if (bSent)
		{
			bOK = WinHttpReceiveResponse(hReq, NULL);
			if (bOK) InterlockedIncrement64(&m_lMsgLogSuccessCount);
		}
	}

cleanup:
	if (hReq)     WinHttpCloseHandle(hReq);
	if (hConn)    WinHttpCloseHandle(hConn);
	if (hSession) WinHttpCloseHandle(hSession);
	return bOK;
}


BOOL CWLServerTestDlg::OnEraseBkgnd(CDC* pDC)
{
        CRect rc;
        GetClientRect(&rc);
        pDC->FillSolidRect(&rc, RGB(242, 245, 250));

        // Draw colored zone backgrounds + 1px borders using DLU->pixel via MapDialogRect
        struct { int x1,y1,x2,y2; COLORREF bg; COLORREF border; } zones[] = {
            { 8, 285, 298, 310, RGB(235,248,253), RGB(123,176,208) },  // Plug zone
            { 8, 310, 298, 356, RGB(240,244,248), RGB(176,196,222) },  // Ext  zone
            { 8, 356, 298, 392, RGB(255,253,240), RGB(200,160, 32) },  // Threat zone
        };
        for (auto& z : zones) {
            RECT dlu = { z.x1, z.y1, z.x2, z.y2 };
            MapDialogRect(&dlu);
            pDC->FillSolidRect(&dlu, z.bg);
            pDC->Draw3dRect(&dlu, z.border, z.border);
        }
        return FALSE;  // Level 2: MUST return FALSE so WM_PAINT processes button drawing
}

void CWLServerTestDlg::OnDestroy()
{
	g_bPolicyWorkerStop = TRUE; // R4: stop async policy fetch worker
	if (m_pAgentServer) { m_pAgentServer->Stop(); delete m_pAgentServer; m_pAgentServer = NULL; }
	CDialog::OnDestroy();
	if (m_hBrushDlg)    { ::DeleteObject(m_hBrushDlg);    m_hBrushDlg    = NULL; }
	if (m_hBrushWhite)  { ::DeleteObject(m_hBrushWhite);  m_hBrushWhite  = NULL; }
	if (m_hBrushPlug)   { ::DeleteObject(m_hBrushPlug);   m_hBrushPlug   = NULL; }
	if (m_hBrushExt)    { ::DeleteObject(m_hBrushExt);    m_hBrushExt    = NULL; }
	if (m_hBrushThreat) { ::DeleteObject(m_hBrushThreat); m_hBrushThreat = NULL; }
}


HBRUSH CWLServerTestDlg::OnCtlColor(CDC* pDC, CWnd* pWnd, UINT nCtlColor)
{
	if (nCtlColor == CTLCOLOR_BTN && pWnd)
	{
		UINT nID = pWnd->GetDlgCtrlID();
		static CBrush brBlue(RGB(70,130,180)), brGreen(RGB(60,179,113)),
		             brOrange(RGB(255,140,0)), brRed(RGB(220,80,80)),
		             brPurple(RGB(147,112,219));
		switch (nID)
		{
		case IDC_BUTTON_REG_REG:
		case IDC_BUTTON_REG_RESET:
			pDC->SetTextColor(RGB(255,255,255));
			pDC->SetBkColor(RGB(70,130,180));
			return (HBRUSH)brBlue;
		case IDC_BUTTON_HB_START:
			pDC->SetTextColor(RGB(255,255,255));
			pDC->SetBkColor(RGB(60,179,113));
			return (HBRUSH)brGreen;
		case IDC_BUTTON_LOG_ADD:
			pDC->SetTextColor(RGB(255,255,255));
			pDC->SetBkColor(RGB(255,140,0));
			return (HBRUSH)brOrange;
		case IDC_BUTTON_STOP_TASK:
		case IDC_BUTTON_HB_STOP:
		case IDC_BUTTON_LOG_STOP:
		case IDC_BUTTON_WL_STOP2:
			pDC->SetTextColor(RGB(255,255,255));
			pDC->SetBkColor(RGB(220,80,80));
			return (HBRUSH)brRed;
		case IDC_BUTTON_WL_UPLOAD:
		case IDC_BUTTON_WL_PREVIEW:
			pDC->SetTextColor(RGB(255,255,255));
			pDC->SetBkColor(RGB(147,112,219));
			return (HBRUSH)brPurple;
		}
	}
	return CDialog::OnCtlColor(pDC, pWnd, nCtlColor);
}

void CWLServerTestDlg::OnBnClickedRawPacket()
{
	CRawPacketDlg dlg(this);
	dlg.DoModal();
}

void CWLServerTestDlg::OnMouseMove(UINT nFlags, CPoint point)
{
	CDialog::OnMouseMove(nFlags, point);

	CWnd* pBtn = WindowFromPoint(point);
	if (pBtn && ::IsWindow(pBtn->GetSafeHwnd())) {
		UINT nID = pBtn->GetDlgCtrlID();
		switch (nID) {
		case IDC_BUTTON_REG_REG: case IDC_BUTTON_REG_RESET:
		case IDC_BUTTON_HB_START: case IDC_BUTTON_HB_STOP:
		case IDC_BUTTON_LOG_ADD: case IDC_BUTTON_LOG_STOP:
		case IDC_BUTTON_WL_UPLOAD: case IDC_BUTTON_WL_PREVIEW:
		case IDC_BUTTON_STOP_TASK: case IDC_BTN_UNSELECT_ALL:
		case IDC_BUTTON_VER_MGMT: case IDC_BUTTON_RAWPACKET:
		case IDC_Btn_TestConn:
			if (nID != m_nHoverBtnID) {
				m_nHoverBtnID = nID;
				Invalidate();
			}
			TRACKMOUSEEVENT tme = { sizeof(TRACKMOUSEEVENT), nFlags, pBtn->GetSafeHwnd(), TME_LEAVE };
			::TrackMouseEvent(&tme);
			return;
		}
	}
	if (m_nHoverBtnID) {
		m_nHoverBtnID = 0;
		Invalidate();
	}
}

void CWLServerTestDlg::OnMouseLeave()
{
	if (m_nHoverBtnID) {
		Invalidate();
		m_nHoverBtnID = 0;
	}
	CDialog::OnMouseLeave();
}

void CWLServerTestDlg::ApplyRunMode(BOOL bInit)
{
	CButton* pAgentBtn = (CButton*)GetDlgItem(IDC_RADIO_MODE_AGENT);
	BOOL bAgent = (pAgentBtn != NULL && pAgentBtn->GetCheck() == BST_CHECKED);
	m_bAgentModeOn = bAgent;

	// 「主控界面」按钮只在主控模式可用
	if (CWnd* pOpen = GetDlgItem(IDC_BTN_OPEN_CTRL))
		pOpen->EnableWindow(bAgent ? FALSE : TRUE);

	if (!bAgent)
	{
		if (m_pAgentServer)
		{
			m_pAgentServer->Stop();
			delete m_pAgentServer;
			m_pAgentServer = NULL;
		}
		KillTimer(100);
		SetWindowText(_T("WLServerTest V6.10.6"));
		return;
	}

	// 被控模式：起控制端口监听，进入待命
	if (m_pAgentServer == NULL || !m_pAgentServer->IsRunning())
	{
		if (m_pAgentServer) { m_pAgentServer->Stop(); delete m_pAgentServer; }
		m_pAgentServer = new CControlServer();
		if (!m_pAgentServer->Start(g_nCtrlPort, this))
		{
			delete m_pAgentServer;
			m_pAgentServer = NULL;
			AgentBanner(_T("启动失败"));
			if (!bInit)
			{
				CString sMsg;
				sMsg.Format(_T("被控模式启动失败：控制端口 %d 无法监听（可能已被占用）。"), g_nCtrlPort);
				ToolLog(sMsg);
			}
			return;
		}
		CString sExe, sDir, sHost;
		TCHAR szPath[MAX_PATH] = { 0 };
		::GetModuleFileName(NULL, szPath, MAX_PATH);
		sExe = szPath;
		sDir = sExe.Left(sExe.ReverseFind(_T('\\')) + 1) + _T("logs");
		TCHAR szHost[64] = { 0 };
		DWORD dwLen = sizeof(szHost) / sizeof(TCHAR);
		::GetComputerName(szHost, &dwLen);
		sHost = szHost;
		m_sAgentLogDir = sDir;
		m_sAgentHost   = sHost;
		CStatsCollector::Instance().Begin(m_sAgentLogDir, m_sAgentHost, _T("pending"));
		SetTimer(100, 60000, NULL);
	}
	AgentBanner(_T("待命"));
}

void CWLServerTestDlg::OnModeSelect()
{
	ApplyRunMode(FALSE);
}

void CWLServerTestDlg::OnBnClickedOpenCtrl()
{
	if (m_bAgentModeOn)
	{
		ToolLog(_T("当前为「被控模式」，请先切到「主控模式」再打开主控界面。"));
		return;
	}

	if (m_pCtrlDlg && !::IsWindow(m_pCtrlDlg->GetSafeHwnd()))
	{
		delete m_pCtrlDlg;
		m_pCtrlDlg = NULL;
	}
	if (m_pCtrlDlg)
	{
		m_pCtrlDlg->ShowWindow(SW_RESTORE);
		m_pCtrlDlg->SetForegroundWindow();
		return;
	}

	m_pCtrlDlg = new CMultiHostCtrlDlg(this);
	if (!m_pCtrlDlg->Create(CMultiHostCtrlDlg::IDD, this))
	{
		delete m_pCtrlDlg;
		m_pCtrlDlg = NULL;
		ToolLog(_T("主控界面创建失败。"));
		return;
	}
	m_pCtrlDlg->ShowWindow(SW_SHOW);
}

static int ParseTrailingInt(CWnd& w)
{
	CString s; w.GetWindowText(s);
	CString sNum;
	for (int i = s.GetLength() - 1; i >= 0; --i)
	{
		TCHAR ch = s[i];
		if (ch >= _T('0') && ch <= _T('9')) sNum.Insert(0, ch);
		else if (!sNum.IsEmpty()) break;
	}
	return _ttoi(sNum);
}


CString CWLServerTestDlg::GetSelectedClientVersion()
{
	CString s;
	int n = m_comboClientVersion.GetCurSel();
	if (n != CB_ERR) m_comboClientVersion.GetLBText(n, s);
	else m_comboClientVersion.GetWindowText(s);
	s.Trim();
	if (s.IsEmpty()) s = _T("V300R011C01B090");
	return s;
}
int CWLServerTestDlg::GetLocalClientCount()
{
	CString s;
	m_comRegButton_ToRegisterClient_ClientCount.GetWindowText(s);
	int n = _ttoi(s);
	return n > 0 ? n : 0;
}

void CWLServerTestDlg::ApplyLocalServerInfo(LPCTSTR pszIp, int nPort)
{
	if (pszIp != NULL && *pszIp != _T('\0'))
		m_ServerIPAddress.SetWindowText(pszIp);
	if (nPort > 0)
	{
		CString s; s.Format(_T("%d"), nPort);
		m_ServerRegPort.SetWindowText(s);
		// 心跳端口独立配置(4575)：本函数只同步注册端口
	}

}
void CWLServerTestDlg::ApplyServerForRemote(LPCTSTR pszIp, int nPort)
{
	if (pszIp != NULL && *pszIp != _T('\0'))
	{
		m_strServerIP = pszIp;
		m_ServerIPAddress.SetWindowText(pszIp);
		SetDlgItemText(IDC_EDIT_SERV_IP, pszIp);
	}
	if (nPort > 0)
	{
		CString s; s.Format(_T("%d"), nPort);
		m_strServerPort = s;
		// 心跳端口是平台独立配置（本例 4575），远程下发只同步注册端口，不动心跳端口
		m_ServerRegPort.SetWindowText(s);
		SetDlgItemText(IDC_EDIT_SERV_PORT, s);
	}
}

void CWLServerTestDlg::ScheduleLocalScene(int nClients)
{
	if (nClients <= 0) return;
	m_nLocalPendingCount = nClients;
	SetTimer(102, 5000, NULL);
}

static UINT __stdcall LocalRegProc(LPVOID p)
{
	((CWLServerTestDlg*)p)->RunLocalRegister();
	return 0;
}

static UINT __stdcall LocalHbProc(LPVOID p)
{
	((CWLServerTestDlg*)p)->RunLocalHeartbeat();
	return 0;
}

static UINT __stdcall LocalSceneProc(LPVOID p)
{
	((CWLServerTestDlg*)p)->RunLocalScene(0);
	return 0;
}

void CWLServerTestDlg::PostClickButton(UINT nId)
{
	::PostMessage(GetSafeHwnd(), WM_APP_CLICK_BTN, (WPARAM)nId, 0);
}

LRESULT CWLServerTestDlg::OnClickBtnPosted(WPARAM wParam, LPARAM)
{
	UINT nId = (UINT)wParam;
	CWnd* pBtn = GetDlgItem(nId);
	if (pBtn == NULL || !::IsWindow(pBtn->GetSafeHwnd())) return 0;
	BOOL bWasEnabled = pBtn->IsWindowEnabled();
	if (!bWasEnabled) pBtn->EnableWindow(TRUE);   // 被控模式下按钮为禁用态，远程下发仍需执行
	pBtn->SendMessage(BM_CLICK, 0, 0);
	if (!bWasEnabled && ::IsWindow(pBtn->GetSafeHwnd())) pBtn->EnableWindow(FALSE);
	return 0;
}

LRESULT CWLServerTestDlg::OnSceneRunPosted(WPARAM wParam, LPARAM)
{
	StartSceneCore((int)wParam, 0);
	return 0;
}

BOOL CWLServerTestDlg::IsAgentModeOn() const
{
	return m_bAgentModeOn;
}

void CWLServerTestDlg::StartLocalRegister()
{
	PostClickButton(IDC_BUTTON_REG_REG);
}

void CWLServerTestDlg::StartLocalHeartbeat()
{
	PostClickButton(IDC_BUTTON_HEARTBEAT_AddTask);
}

static int s_nRegBaseThisRun = 0;

void CWLServerTestDlg::RunLocalRegister()
{
	s_nRegBaseThisRun = (int)g_nTotalRegistered_ClientCount;
	PostClickButton(IDC_BUTTON_REG_REG);   // 模拟点击原「开始注册」按钮
}

void CWLServerTestDlg::RunLocalHeartbeat()
{
	PostClickButton(IDC_BUTTON_HEARTBEAT_AddTask);   // 模拟点击原「开始心跳」按钮
}

static UINT __stdcall LocalLogProc(LPVOID p)
{
	((CWLServerTestDlg*)p)->RunLocalLogTask();
	return 0;
}

void CWLServerTestDlg::StartLocalLogTask()
{
	PostClickButton(IDC_BUTTON_LOG_ADD);
}

void CWLServerTestDlg::RunLocalLogTask()
{
	m_bLogTaskRemote = TRUE;
	PostClickButton(IDC_BUTTON_LOG_ADD);   // 模拟点击原「添加任务」按钮
}

BOOL CWLServerTestDlg::StartLocalScene(int nClients)
{
	if (nClients <= 0) return FALSE;
	m_nLocalPendingCount = nClients;
	AfxBeginThread(LocalSceneProc, this);
	::InterlockedExchange((LONG*)&m_bLocalSceneOn, 1);
	SetTimer(103, 60000, NULL);
	return TRUE;
}

void CWLServerTestDlg::RunLocalScene(int)
{
	int nLocal = m_nLocalPendingCount;
	m_nLocalPendingCount = 0;
	if (nLocal <= 0) return;

	GetDlgItemText(IDC_EDIT_IDPRE, m_strEditCtrl_ToRegisterClient_ClientIDPrefix);
	GetDlgItemText(IDC_EDIT_STARTNUM, m_strEditCtrl_ToRegisterClient_StartNum);

	if (m_sAgentLogDir.IsEmpty() || m_sAgentHost.IsEmpty())
	{
		TCHAR szPath[MAX_PATH] = { 0 };
		::GetModuleFileName(NULL, szPath, MAX_PATH);
		CString sExe = szPath;
		m_sAgentLogDir = sExe.Left(sExe.ReverseFind(_T('\\')) + 1) + _T("logs");
		TCHAR szHost[64] = { 0 };
		DWORD dwLen = sizeof(szHost) / sizeof(szHost[0]);
		::GetComputerName(szHost, &dwLen);
		m_sAgentHost = szHost;
	}

	m_bLocalSceneOn = TRUE;
	// 本机台账：起压前启动采集，按分钟样本写入 logs\stats.csv
	::CreateDirectory(m_sAgentLogDir, NULL);
	CString sLocalTag = m_sAgentHost + _T("_local");   // 与被控同机时避免共用同一 stats.csv
	CString sLocalHostDir = m_sAgentLogDir + _T("\\") + sLocalTag;
	::CreateDirectory(sLocalHostDir, NULL);
	CStatsCollector::Instance().Begin(m_sAgentLogDir, sLocalTag, _T("local"));
	LocalSampleStats();   // Begin 之后立即记首行（线程安全，内部临界区）
	if (m_pCtrlDlg && ::IsWindow(m_pCtrlDlg->GetSafeHwnd()))
		m_pCtrlDlg->AppendEvent(_T("本机起压：后台开始（注册+心跳）。"));
	::PostMessage(GetSafeHwnd(), WM_APP_SCENE_RUN, (WPARAM)nLocal, 0);
	if (m_pCtrlDlg && ::IsWindow(m_pCtrlDlg->GetSafeHwnd()))
		m_pCtrlDlg->AppendEvent(_T("本机起压：已投递到界面线程（注册+心跳）。"));
}


void CWLServerTestDlg::StopLocalScene()
{
	if (!m_bLocalSceneOn) return;
	KillTimer(103);
	OnBnClickedHbStop();
	::InterlockedExchange(&m_bAgentRunning, 0);
	m_bLocalSceneOn = FALSE;
}


CString CWLServerTestDlg::GetActiveTaskText()
{
	// v34: 与任务面板活动任务一致：注册 / 心跳 / 短连接日志 / 威胁检测日志
	CString s;
	if (m_bAgentRegRunning) s += _T("注册 ");
	if (g_nActiveHbThreads > 0) s += _T("心跳 ");
	if (m_bAgentLogRunning)
	{
		CString t; BOOL bH = FALSE, bT = FALSE;
		m_editHttpsCount.GetWindowText(t); if (_ttoi(t) > 0) bH = TRUE;
		m_editTcpCount.GetWindowText(t);   if (_ttoi(t) > 0) bT = TRUE;
		if (bH && bT) s += _T("短连接+威胁检测日志 ");
		else if (bH)  s += _T("短连接日志 ");
		else if (bT)  s += _T("威胁检测日志 ");
		else          s += _T("日志任务 ");
	}
	s.Trim();
	if (s.IsEmpty()) s = _T("待命");
	return s;
}

void CWLServerTestDlg::SendStatus()
{
	if (m_pAgentServer == NULL) return;
	CCtrlMsg msg;
	msg.m_type = _T("status");
	// v30: 在线 = 工具自身在发心跳的客户端数（原先取平台回包文本，平台未回包时恒 0）
	msg.SetInt(_T("online"),   (int)g_nHeartBeatSending_ClientCount);
	msg.SetInt(_T("reg_ok"),   ParseTrailingInt(m_cRegisteredClientCounts));
	msg.SetInt(_T("reg_this"), (int)g_nTotalRegistered_ClientCount - s_nRegBaseThisRun);
	msg.SetInt(_T("hb_sent"),  m_bAgentRunning ? m_nAgentClients : 0);
	msg.SetInt(_T("hb_ack"),   0);
	msg.SetInt(_T("cfg_sent"), (int)(g_nCfgUploadOk64 + g_nCfgUploadFail64));
	msg.SetInt(_T("cfg_ok"),   (int)g_nCfgUploadOk64);
	msg.SetInt(_T("cfg_partial"),(int)g_nCfgUploadRetry64);
	msg.SetInt(_T("cfg_fail"),  (int)g_nCfgUploadFail64);
	msg.SetInt(_T("log_sent"), (int)m_lMsgLogSuccessCount);
	msg.SetInt(_T("file_sent"),(int)m_lFileLog_WL_SuccessCount);
	CString sAgentPlat; m_ServerIPAddress.GetWindowText(sAgentPlat);
	msg.Set(_T("plat"), sAgentPlat);
	msg.Set(_T("task"), GetActiveTaskText());   // v34: 上报实际运行任务
	m_pAgentServer->SendAll(msg);
}

void CWLServerTestDlg::LockLocalButtons(BOOL bLock)
{
	static const UINT kLockBtns[] = { IDC_BUTTON_REG_REG, IDC_BUTTON_REG_RESET,
		IDC_BUTTON_UPLOAD_CFG, IDC_BUTTON_LOG_ADD, IDC_BUTTON_LOG_STOP,
		IDC_BUTTON_WL_STOP2, IDC_BUTTON_WL_UPLOAD, IDC_BUTTON_HEARTBEAT_AddTask, IDC_BUTTON_STOP_TASK };
	for (int k = 0; k < (int)(sizeof(kLockBtns) / sizeof(kLockBtns[0])); ++k)
		if (CWnd* pBtn = GetDlgItem(kLockBtns[k])) pBtn->EnableWindow(bLock ? FALSE : TRUE);
}

void CWLServerTestDlg::AgentBanner(LPCTSTR pszState)
{
	m_sAgentTaskState = pszState;
	CString sScn = m_sAgentScenario.IsEmpty() ? CString(_T("-")) : m_sAgentScenario;
	CString s;
	s.Format(_T("WLServerTest V6.10.6  被控端｜端口 %d｜场景 %s｜%d 台｜%s"),
	         g_nCtrlPort, (LPCTSTR)sScn, m_nAgentClients, pszState);
	SetWindowText(s);
}

LRESULT CWLServerTestDlg::OnAgentMsg(WPARAM wParam, LPARAM lParam)
{
	CCtrlMsg* pMsg = (CCtrlMsg*)lParam;
	if (pMsg == NULL) return 0;

	CCtrlMsg reply;
	if (pMsg->m_type == _T("hello"))
	{
		reply.m_type = _T("hello_ack");
		reply.Set(_T("role"), _T("agent"));
		reply.SetInt(_T("clients"), m_nAgentClients);
		AgentBanner(_T("待命"));
		SendStatus();
	}
	else if (pMsg->m_type == _T("set_scenario"))
	{
		m_sAgentScenario = pMsg->Get(_T("name"));
		{
			int nPer = pMsg->GetInt(_T("total_clients"));
			if (nPer <= 0) nPer = pMsg->GetInt(_T("host_total"));
			m_nAgentClients = nPer;
			m_nLogEps   = pMsg->GetInt(_T("log_eps"));
			m_nCfgQps   = pMsg->GetInt(_T("cfg_qps"));
			m_nFileConc = pMsg->GetInt(_T("file_conc"));
			CString sVer = pMsg->Get(_T("client_ver"));
			if (!sVer.IsEmpty())
			{
				int nIdx = m_comboClientVersion.FindStringExact(-1, sVer);
				if (nIdx == CB_ERR) nIdx = m_comboClientVersion.AddString(sVer);
				m_comboClientVersion.SetCurSel(nIdx);
			}
			if (m_nLogEps > 0)
			{
				m_logBucket.SetRate(m_nLogEps);
				CString sEps; sEps.Format(_T("%d"), m_nLogEps);
				m_editHttpsEps.SetWindowText(sEps);
				m_editTcpEps.SetWindowText(sEps);
			}
		}
		if (!m_sAgentLogDir.IsEmpty())
			CStatsCollector::Instance().Begin(m_sAgentLogDir, m_sAgentHost, m_sAgentScenario);
		reply.m_type = _T("ack");
		reply.Set(_T("stage"), _T("scenario"));
		{
			CString sCur;
			int nCur = m_comboClientVersion.GetCurSel();
			if (nCur != CB_ERR) m_comboClientVersion.GetLBText(nCur, sCur);
			else m_comboClientVersion.GetWindowText(sCur);
			reply.Set(_T("version"), sCur);
		}
		AgentBanner(_T("场景已下发"));
	}
	else if (pMsg->m_type == _T("start"))
	{
		__int64 t0 = pMsg->GetInt64(_T("t0"), 0);
		ULONGLONG now = NowEpochMs();
		if (t0 > 0 && (ULONGLONG)t0 > now)
		{
			m_ullAgentT0 = (ULONGLONG)t0;
			ULONGLONG delay = m_ullAgentT0 - now;
			SetTimer(101, (UINT)(delay > 60000 ? 60000 : delay), NULL);
			reply.m_type = _T("ack");
			reply.Set(_T("stage"), _T("arming"));
			AgentBanner(_T("对时等待"));
		}
		else
		{
			reply.m_type = _T("ack");
			reply.Set(_T("stage"), _T("start"));
			if (m_bAgentRunning)
			{
				reply.SetInt(_T("already"), 1);
				AppendLogOutput(_T("打压已在运行：忽略重复的起压指令。"));
			}
			else
			{
				::InterlockedExchange(&m_bAgentRunning, 1);
				int nClients = m_nAgentClients > 0 ? m_nAgentClients : 1;
				PostMessage(WM_AGENT_START_REMOTE, (WPARAM)nClients, (LPARAM)0);
				AgentBanner(_T("打压中"));
			}
		}
	}
	else if (pMsg->m_type == _T("log_task"))
	{
		// 后台线程执行，先回执避免阻塞控制通道
		BOOL bLogAlready = m_bAgentLogRunning;
		reply.m_type = _T("ack");
		reply.Set(_T("stage"), _T("log_task"));
		if (bLogAlready)
		{
			reply.SetInt(_T("already"), 1);
			AppendLogOutput(_T("日志任务已在运行：忽略重复指令，未新增任务。"));
		}
		else
		{
			// v32: 应用控制台下发的日志参数。携带时以 0 为准（0 = 该通道不添加），
			// 不再像旧兜底那样把 0 补成 1，避免“配置是 0 却被加了两条任务”。
			int nHttpsC = pMsg->GetInt(_T("https_clients"), -1);
			if (nHttpsC >= 0)
			{
				m_bLogParamsProvided = TRUE;
				CString sP;
				sP.Format(_T("%d"), nHttpsC);                           m_editHttpsCount.SetWindowText(sP);
				sP.Format(_T("%d"), pMsg->GetInt(_T("https_eps"), 0));   m_editHttpsEps.SetWindowText(sP);
				sP.Format(_T("%d"), pMsg->GetInt(_T("tcp_clients"), 0)); m_editTcpCount.SetWindowText(sP);
				sP.Format(_T("%d"), pMsg->GetInt(_T("tcp_eps"), 0));     m_editTcpEps.SetWindowText(sP);
			}
			m_bAgentLogRunning = TRUE;
			AfxBeginThread(LocalLogProc, this);
			AgentBanner(_T("日志任务已启动"));
		}
	}
	else if (pMsg->m_type == _T("stop"))
	{
		// 真停止：停场景标志、停对时、停日志任务循环与心跳任务
		::InterlockedExchange(&m_bAgentRunning, 0);
		::InterlockedExchange((LONG*)&m_bLocalSceneOn, 0);
		m_bAgentRegRunning = FALSE;
		m_bAgentHbRunning = FALSE;
		m_bAgentLogRunning = FALSE;
		KillTimer(101);
		g_bStopLogTask = TRUE;
		OnBnClickedLogStop();
		reply.m_type = _T("ack");
		reply.Set(_T("stage"), _T("stop"));
		AppendLogOutput(_T("已按主控指令停止：场景/对时/日志任务已停。"));
		AgentBanner(_T("已停止"));
	}
	else if (pMsg->m_type == _T("upload_cfg"))
	{
		CWnd* pBtn = GetDlgItem(IDC_BUTTON_UPLOAD_CFG);
		if (pBtn) pBtn->PostMessage(BM_CLICK);
		reply.m_type = _T("ack");
		reply.Set(_T("stage"), _T("upload_cfg"));
	}
	else if (pMsg->m_type == _T("apply_config"))
	{
		CString s;
		CString sIp = pMsg->Get(_T("srv_ip"));
		if (!sIp.IsEmpty()) m_ServerIPAddress.SetWindowText(sIp);
		int nSrvPort = pMsg->GetInt(_T("srv_port"), 0);
		if (nSrvPort > 0)
		{
			s.Format(_T("%d"), nSrvPort);
			m_ServerRegPort.SetWindowText(s);
			// 心跳端口独立配置(4575)：apply_config 只同步注册端口
		}
		CheckDlgButton(IDC_CHECK_USE_LOG_SERVER, pMsg->GetInt(_T("use_log")) ? BST_CHECKED : BST_UNCHECKED);
		CString sLogIp = pMsg->Get(_T("log_ip"));
		if (!sLogIp.IsEmpty()) m_editLogHost.SetWindowText(sLogIp);
		int nLogPort = pMsg->GetInt(_T("log_port"), 0);
		if (nLogPort > 0) { s.Format(_T("%d"), nLogPort); m_editLogPort.SetWindowText(s); }
		CString sPrefix = pMsg->Get(_T("prefix"));
		if (!sPrefix.IsEmpty())
		{
			SetDlgItemText(IDC_EDIT_IDPRE, sPrefix);
			GetDlgItemText(IDC_EDIT_IDPRE, m_strEditCtrl_ToRegisterClient_ClientIDPrefix);
		}
		int nStartNo = pMsg->GetInt(_T("start_no"), 0);
		if (nStartNo > 0)
		{
			s.Format(_T("%d"), nStartNo);
			SetDlgItemText(IDC_EDIT_STARTNUM, s);
			GetDlgItemText(IDC_EDIT_STARTNUM, m_strEditCtrl_ToRegisterClient_StartNum);
		}
		CString sStartIp = pMsg->Get(_T("start_ip"));
		if (!sStartIp.IsEmpty())
		{
			int a = 0, bb = 0, c = 0, d = 0;
			if (_stscanf_s(sStartIp, _T("%d.%d.%d.%d"), &a, &bb, &c, &d) == 4 &&
				a >= 0 && a <= 255 && bb >= 0 && bb <= 255 && c >= 0 && c <= 255 && d >= 0 && d <= 255)
				m_ctrlBox_ToRegisterClient_FirstClientIP.SetAddress((BYTE)a, (BYTE)bb, (BYTE)c, (BYTE)d);
		}
		int nCount = pMsg->GetInt(_T("count"), 0);
		if (nCount > 0)
		{
			m_nAgentClients = nCount;
			s.Format(_T("%d"), nCount);
			m_comRegButton_ToRegisterClient_ClientCount.SetWindowText(s);
		}
		CString sVer = pMsg->Get(_T("version"));
		if (!sVer.IsEmpty())
		{
			int nIdx = m_comboClientVersion.FindStringExact(-1, sVer);
			if (nIdx == CB_ERR) nIdx = m_comboClientVersion.AddString(sVer);
			m_comboClientVersion.SetCurSel(nIdx);
		}
		CheckDlgButton(IDC_OPT_REGISTER_SAMETIME, pMsg->GetInt(_T("reg_same")) ? BST_CHECKED : BST_UNCHECKED);
		int nHbMs = pMsg->GetInt(_T("hb_ms"), 0);
		if (nHbMs > 0) { s.Format(_T("%d"), nHbMs); m_editHbInterval.SetWindowText(s); }
		int nHbMin = pMsg->GetInt(_T("hb_min"), 0);
		if (nHbMin > 0)
		{
			m_nAgentHbMinutes = nHbMin;
			s.Format(_T("%d"), nHbMin);
			m_comHB_TotalMinutes.ResetContent();
			m_comHB_TotalMinutes.AddString(s);
			m_comHB_TotalMinutes.SetCurSel(0);
		}
		s.Format(_T("%d"), pMsg->GetInt(_T("log_total"), 1000)); m_editLogTotal.SetWindowText(s);
		s.Format(_T("%d"), pMsg->GetInt(_T("https_clients"), 0)); m_editHttpsCount.SetWindowText(s);
		s.Format(_T("%d"), pMsg->GetInt(_T("https_eps"), 0)); m_editHttpsEps.SetWindowText(s);
		s.Format(_T("%d"), pMsg->GetInt(_T("tcp_clients"), 0)); m_editTcpCount.SetWindowText(s);
		s.Format(_T("%d"), pMsg->GetInt(_T("tcp_eps"), 0)); m_editTcpEps.SetWindowText(s);

		// 回读界面实际值作为 ack 摘要（控制台据此核对一致性）
		CString sCntRead; m_comRegButton_ToRegisterClient_ClientCount.GetWindowText(sCntRead);
		CString sVerRead;
		int nCur = m_comboClientVersion.GetCurSel();
		if (nCur != CB_ERR) m_comboClientVersion.GetLBText(nCur, sVerRead);
		else m_comboClientVersion.GetWindowText(sVerRead);
		CString sHbRead; m_editHbInterval.GetWindowText(sHbRead);
		reply.m_type = _T("ack");
		reply.Set(_T("stage"), _T("apply_config"));
		reply.SetInt(_T("applied"), 1);
		reply.SetInt(_T("count"), _ttoi(sCntRead));
		reply.Set(_T("version"), sVerRead);
		reply.SetInt(_T("hb_ms"), _ttoi(sHbRead));
		CString sApplyBanner;
		sApplyBanner.Format(_T("配置已应用｜%s / %d台 / %s"), (LPCTSTR)sPrefix, nCount, (LPCTSTR)sVer);
		AgentBanner(sApplyBanner);
	}
	else if (pMsg->m_type == _T("register_only"))
	{
		// v21: apply the controller-sent register parameters before starting
		CString sR;
		int nCount = pMsg->GetInt(_T("count"), 0);
		if (nCount > 0)
		{
			m_nAgentClients = nCount;
			sR.Format(_T("%d"), nCount);
			m_comRegButton_ToRegisterClient_ClientCount.SetWindowText(sR);
		}
		CString sPf = pMsg->Get(_T("prefix"));
		if (!sPf.IsEmpty())
		{
			SetDlgItemText(IDC_EDIT_IDPRE, sPf);
			GetDlgItemText(IDC_EDIT_IDPRE, m_strEditCtrl_ToRegisterClient_ClientIDPrefix);
		}
		CString sIpR = pMsg->Get(_T("start_ip"));
		if (!sIpR.IsEmpty())
		{
			int ia = 0, ib = 0, ic = 0, id = 0;
			if (_stscanf_s(sIpR, _T("%d.%d.%d.%d"), &ia, &ib, &ic, &id) == 4)
				m_ctrlBox_ToRegisterClient_FirstClientIP.SetAddress((BYTE)ia, (BYTE)ib, (BYTE)ic, (BYTE)id);
		}
		int nStartNo = pMsg->GetInt(_T("start_no"), 0);
		if (nStartNo > 0)
		{
			sR.Format(_T("%d"), nStartNo);
			SetDlgItemText(IDC_EDIT_STARTNUM, sR);
			GetDlgItemText(IDC_EDIT_STARTNUM, m_strEditCtrl_ToRegisterClient_StartNum);
		}
		CString sSrvIpR = pMsg->Get(_T("srv_ip"));
		int nSrvPortR = pMsg->GetInt(_T("srv_port"), 0);
		if (!sSrvIpR.IsEmpty() && nSrvPortR > 0)
		{
			m_strServerIP = sSrvIpR;
			m_strServerPort.Format(_T("%d"), nSrvPortR);
			// 心跳端口独立配置(4575)：register_only 只同步注册端口，不得赋给 m_strServerPortHB
			SetDlgItemText(IDC_EDIT_SERV_IP, sSrvIpR);
			SetDlgItemText(IDC_EDIT_SERV_PORT, m_strServerPort);
		}
			CWnd* pRegBtn = GetDlgItem(IDC_BUTTON_REG_REG);
			BOOL bBusy = (m_bRegisterSameTime_Now ? TRUE : FALSE);
			reply.m_type = _T("ack");
			reply.Set(_T("stage"), _T("register"));
			if (bBusy)
			{
				reply.SetInt(_T("already"), 1);
				AppendLogOutput(_T("注册任务已在运行：忽略重复指令，未新增任务。"));
			}
			else
			{
				reply.Set(_T("srv_ip"), m_strServerIP);
				reply.SetInt(_T("srv_port"), _ttoi(m_strServerPort));
				reply.SetInt(_T("count"), nCount);
				reply.Set(_T("prefix"), sPf);
				reply.Set(_T("start_ip"), sIpR);
				m_bAgentRegRunning = TRUE;
				UpdateData(TRUE);                      // 控件→成员，等同真实点击前的界面状态
				PostClickButton(IDC_BUTTON_REG_REG);   // 模拟点击原「开始注册」按钮
				AgentBanner(_T("注册已启动"));
			}
	}
	else if (pMsg->m_type == _T("hb_only"))
	{
		// v23: apply controller-sent heartbeat parameters before starting
		UpdateData(TRUE);
		// 心跳只同步平台 IP；心跳端口是平台独立配置（4575），不随注册端口下发
		{
			CString sHbSrvIp = pMsg->Get(_T("srv_ip"));
			if (!sHbSrvIp.IsEmpty())
				ApplyServerForRemote((LPCTSTR)sHbSrvIp, 0);
		}
		CString sH;
		int nHCount = pMsg->GetInt(_T("count"), 0);
		if (nHCount > 0)
		{
			m_nAgentClients = nHCount;
			sH.Format(_T("%d"), nHCount);
			m_comHB_ClientCount.ResetContent();   // 下拉列表式 combo：SetWindowText 不生效
			m_comHB_ClientCount.AddString(sH);
			m_comHB_ClientCount.SetCurSel(0);
		}
		int nHbMs = pMsg->GetInt(_T("hb_ms"), 0);
		if (nHbMs > 0)
		{
			sH.Format(_T("%d"), nHbMs);
			m_comHB_Interval.ResetContent();      // 下拉列表式 combo：SetWindowText 不生效
			m_comHB_Interval.AddString(sH);
			m_comHB_Interval.SetCurSel(0);
		}
		CWnd* pHbBtn = GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask);
		BOOL bHbBusy = (g_nActiveHbThreads > 0);
		reply.m_type = _T("ack");
		reply.Set(_T("stage"), _T("hb"));
		if (bHbBusy)
		{
			reply.SetInt(_T("already"), 1);
			AppendLogOutput(_T("心跳任务已在运行：忽略重复指令，未新增任务。"));
		}
		else
		{
			m_bAgentHbRunning = TRUE;
			UpdateData(TRUE);                              // 控件→成员，等同真实点击前的界面状态
			PostClickButton(IDC_BUTTON_HEARTBEAT_AddTask); // 模拟点击原「开始心跳」按钮
			AgentBanner(_T("心跳已启动"));
		}
	}
	else if (pMsg->m_type == _T("arm"))
	{
		m_ullAgentT0 = (ULONGLONG)pMsg->GetInt64(_T("t0"), 0);
		reply.m_type = _T("ack");
		reply.Set(_T("stage"), _T("arm"));
		reply.SetInt64(_T("t0"), (__int64)m_ullAgentT0);
		AgentBanner(_T("已对时"));
	}
	else if (pMsg->m_type == _T("collect"))
	{
		reply.m_type = _T("stats_chunk");
		reply.Set(_T("host"), m_sAgentHost);
		reply.Set(_T("scenario"), m_sAgentScenario);
		SampleStats();                       // 先补一次采样，保证有数据行
		CStringArray arr;
		int nRows = CStatsCollector::Instance().ReadLines(arr, 500);
		for (int i = 0; i < nRows; ++i)
		{
			CString sKey; sKey.Format(_T("r%d"), i);
			reply.Set(sKey, arr[i]);
		}
		reply.SetInt(_T("rows"), nRows);
		BOOL bDbg = (m_chkDebug.GetCheck() == BST_CHECKED) || (g_bEnableDebugOutput ? TRUE : FALSE);
		reply.SetInt(_T("dbg_on"), bDbg ? 1 : 0);
		int nDbg = 0;
		if (bDbg)
		{
			CStringArray dbgArr;
			nDbg = ReadDebugTail(dbgArr, 300);
			for (int i = 0; i < nDbg; ++i)
			{
				CString sKey; sKey.Format(_T("d%d"), i);
				reply.Set(sKey, dbgArr[i]);
			}
		}
		reply.SetInt(_T("dbg_rows"), nDbg);
		reply.SetInt(_T("eof"), 1);
		AgentBanner(nRows > 0 ? _T("台账已回传") : _T("台账为空"));
	}
	else
	{
		reply.m_type = _T("ack");
	}

	if (m_pAgentServer) m_pAgentServer->Send((int)wParam, reply);
	delete pMsg;
	return 0;
}

ULONGLONG CWLServerTestDlg::NowEpochMs()
{
	FILETIME ft;
	::GetSystemTimeAsFileTime(&ft);
	ULARGE_INTEGER li;
	li.LowPart  = ft.dwLowDateTime;
	li.HighPart = ft.dwHighDateTime;
	return (li.QuadPart - 116444736000000000ULL) / 10000ULL;
}

void CWLServerTestDlg::LocalSampleStats()
{
	if (!m_bLocalSceneOn) return;
	int nOnline = GetLocalClientCount();
	int nReg = (int)g_nTotalRegistered_ClientCount;
	CStatsCollector::Instance().Sample(nOnline, nReg, m_bLocalSceneOn ? 1 : 0, 0);
}

void CWLServerTestDlg::SampleStats()
{
	if (m_pAgentServer == NULL) return;

	CString sOnline, sReg;
	m_OnlineClientCountRigthData.GetWindowText(sOnline);
	m_cRegisteredClientCounts.GetWindowText(sReg);

	CString sNum;
	int nOnline = 0, nReg = 0;
	for (int i = sOnline.GetLength() - 1; i >= 0; --i)
	{
		TCHAR ch = sOnline[i];
		if (ch >= _T('0') && ch <= _T('9')) sNum.Insert(0, ch);
		else if (!sNum.IsEmpty()) break;
	}
	nOnline = _ttoi(sNum);

	sNum.Empty();
	for (int i = sReg.GetLength() - 1; i >= 0; --i)
	{
		TCHAR ch = sReg[i];
		if (ch >= _T('0') && ch <= _T('9')) sNum.Insert(0, ch);
		else if (!sNum.IsEmpty()) break;
	}
	nReg = _ttoi(sNum);

	CStatsCollector::Instance().Sample(nOnline, nReg, m_bAgentRunning ? 1 : 0, 0);
}

void CWLServerTestDlg::OnAgentArmed()
{
	ULONGLONG now = NowEpochMs();
	if (m_ullAgentT0 > now + 50)
	{
		ULONGLONG delay = m_ullAgentT0 - now;
		SetTimer(101, (UINT)(delay > 60000 ? 60000 : delay), NULL);
		return;
	}

	::InterlockedExchange(&m_bAgentRunning, 1);
	AgentBanner(_T("打压中"));
}

BOOL CWLServerTestDlg::StartSceneCore(int nClients, int nIntervalMs)
{
	if (nClients <= 0) return FALSE;

	// 把场景参数注入界面控件，再走原有启动路径（跳过输入校验弹框）
	CString s;
	s.Format(_T("%d"), nClients);
	m_comRegButton_ToRegisterClient_ClientCount.SetWindowText(s);

	if (nIntervalMs > 0)
	{
		CString si;
		si.Format(_T("%d"), nIntervalMs);
		m_editHbInterval.SetWindowText(si);
	}

	{
		CWnd* pRegBtn = GetDlgItem(IDC_BUTTON_REG_REG);
		if (pRegBtn != NULL && ::IsWindow(pRegBtn->GetSafeHwnd()))
			pRegBtn->SendMessage(BM_CLICK, 0, 0);   // 模拟点击原「开始注册」
	}

	m_nSceneHbPending = nClients;
	if (m_bRegisterSameTime_Now)
	{
		// 并发池注册是异步的：等注册结束再点「开始心跳」，否则没有可发心跳的客户端
		SetTimer(104, 500, NULL);
		return TRUE;
	}
	return StartSceneAfterRegister(nClients);
}

BOOL CWLServerTestDlg::StartSceneAfterRegister(int nClients)
{
	int nAvailable = (int)g_nHeartBeatNotSending_ClientCount;
	int nUse = (nClients < nAvailable) ? nClients : nAvailable;
	if (nUse <= 0)
	{
		AppendLogOutput(_T("起压：注册完成后没有可发心跳的客户端，已跳过心跳。"));
		return FALSE;
	}

	CString s;
	s.Format(_T("%d"), nUse);
	m_comHB_ClientCount.ResetContent();
	m_comHB_ClientCount.AddString(s);
	m_comHB_ClientCount.SetCurSel(0);

	CString sHbMin;
	sHbMin.Format(_T("%d"), m_nAgentHbMinutes > 0 ? m_nAgentHbMinutes : 7200);
	m_comHB_TotalMinutes.ResetContent();
	m_comHB_TotalMinutes.AddString(sHbMin);
	m_comHB_TotalMinutes.SetCurSel(0);

	{
		CWnd* pHbBtn = GetDlgItem(IDC_BUTTON_HEARTBEAT_AddTask);
		if (pHbBtn != NULL && ::IsWindow(pHbBtn->GetSafeHwnd()))
			pHbBtn->SendMessage(BM_CLICK, 0, 0);   // 模拟点击原「开始心跳」
	}
	return TRUE;
}

LRESULT CWLServerTestDlg::OnAgentStartRemote(WPARAM wParam, LPARAM)
{
	int nClients = (int)wParam;
	StartSceneCore(nClients, 0);
	return 0;
}


// ===================================================
// v20: unified log output (replaces all message boxes)
// ===================================================
void ToolLog(LPCTSTR szMsg)
{
	if (szMsg == NULL) return;
	if (g_WLServerTestDlg != NULL && ::IsWindow(g_WLServerTestDlg->GetSafeHwnd()))
		g_WLServerTestDlg->AppendLogOutput(szMsg);
	else
		::OutputDebugString(szMsg);
}

BOOL ToolLogConfirm(LPCTSTR szMsg)
{
	CString strMsg;
	strMsg.Format(_T("%s [已直接执行，不再弹窗确认]"), szMsg == NULL ? _T("") : szMsg);
	ToolLog(strMsg);
	return TRUE;
}

int CWLServerTestDlg::ReadDebugTail(CStringArray& arr, int nMax)
{
    arr.RemoveAll();
    TCHAR szExe[MAX_PATH] = { 0 };
    ::GetModuleFileName(NULL, szExe, MAX_PATH);
    CString sPath(szExe);
    int p = sPath.ReverseFind(_T('\\'));
    if (p > 0) sPath = sPath.Left(p);
    TCHAR szHost[64] = { 0 }; DWORD dwHost = 64;
    ::GetComputerName(szHost, &dwHost);
    sPath += _T("\\logs\\"); sPath += szHost; sPath += _T("\\debug.log");
    CStdioFile f;
    if (!f.Open(sPath, CFile::modeRead | CFile::typeText)) return 0;
    CStringArray all;
    CString sLine;
    while (f.ReadString(sLine)) all.Add(sLine);
    f.Close();
    int n = all.GetSize();
    int nStart = (n > nMax) ? n - nMax : 0;
    for (int i = nStart; i < n; ++i) arr.Add(all[i]);
    return arr.GetSize();
}
