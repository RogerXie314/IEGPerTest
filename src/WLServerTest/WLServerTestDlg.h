
// WLServerTestDlg.h : ????
//

#pragma once
#include "ctrl/StatsCollector.h"   // v42: 台账真实字段结构
#include "ctrl/TokenBucket.h"

#define WM_AGENT_START_REMOTE (WM_USER + 613)
#define WM_APP_CLICK_BTN  (WM_USER + 614)
#define WM_APP_SCENE_RUN  (WM_USER + 615)
#include "afxwin.h"
#include "afxcmn.h"
#include "../common/UI/CGridListCtrlEx/CGridListCtrlEx.h"
#include "client.h"
#include <set>
#include <string>

// CWLServerTestDlg ?????
class CMultiHostCtrlDlg;

class  CWLServerTestDlg;
class CControlServer;
extern CWLServerTestDlg* g_WLServerTestDlg;
class CSendInfoToServer;

#define CLIENT_MSGLOG_OPT			0x00000001
#define CLIENT_MSGLOG_BLINE			0x00000004
#define CLIENT_MSGLOG_UKEY			0x00000008
#define CLIENT_MSGLOG_THREAT		0x00000010
#define CLIENT_MSGLOG_NWL    		0x00000020
#define CLIENT_MSGLOG_DATAPROTECT   0x00000040
#define CLIENT_MSGLOG_SYSPROTECT    0x00000080
#define CLIENT_MSGLOG_BACKUP        0x00000100
#define CLIENT_MSGLOG_Virus         0x00000200
#define CLIENT_MSGLOG_NETADAPTER   0x00000400
#define CLIENT_MSGLOG_EXTDEV       0x00000800
#define CLIENT_MSGLOG_UDISKPLUG     0x00001000

#define MSG_LOG_TYPE		(CLIENT_MSGLOG_OPT | CLIENT_MSGLOG_BLINE | CLIENT_MSGLOG_UKEY|CLIENT_MSGLOG_THREAT|CLIENT_MSGLOG_NWL | CLIENT_MSGLOG_DATAPROTECT | CLIENT_MSGLOG_SYSPROTECT | CLIENT_MSGLOG_BACKUP | CLIENT_MSGLOG_Virus | CLIENT_MSGLOG_NETADAPTER | CLIENT_MSGLOG_EXTDEV | CLIENT_MSGLOG_UDISKPLUG)

#define CLIENT_FILELOG_WLFILE		0x02

#define FILE_LOG_TYPE       (CLIENT_FILELOG_WLFILE)


// ?????????????????
typedef struct _LOG_SENDER_THREAD_ARG
{
	int				iThisTask_LineIndex;           //???????vector?е?????
	int				iThisClient_VectorIndex;       //???g_vecClinet?е?index 
	int				iThisTask_SelectedLogType;
	int				iMsgLog_ClientCount_X_EachClientTotalCount; // ?????????????
	int             iMsgLog_ClientCount;
	int             iMsgLog_EachClientTotalCount;
	int             iMsgLog_EachClientPerSecondCount;
	int             iMsgLog_SleepInterval;
	CString			csWhiteListFilePath;
	SOCKET          sock;

	DWORD           dwExtDevSubTypeMask; // bitmask for ExtDev sub-types (same encoding as dwTypes)
    DWORD           dwHttpsSubTypes;       // full dwTypes mask for per-category routing
}LOG_SENDER_THREAD_ARG,*PLOG_SENDER_THREAD_ARG;  


// ??????????????????
#define HB_CLIENTCOUNT_PER_THREAD 20 // R2a: pooled heartbeat, 20 clients per thread
typedef struct _HB_SENDER_THREAD_ARG
{
	int				iThisTask_LineIndex;           //???????vector?е?????
	int				iHBIntervalMilSec;       //???g_vecClinet?е?index 

	int				iHBTotalMinutes;

	int				iArrClientIndex[HB_CLIENTCOUNT_PER_THREAD]; // ?????????????
	int             iClientCount;

}HB_SENDER_THREAD_ARG,*PHB_SENDER_THREAD_ARG;

typedef struct _JUST_SEND_HEART
{
    PVOID pClient;
    
    BOOL bExit;

}JUST_SEND_HEART,*PJUST_SEND_HEART;

class CWLServerTestDlg : public CDialog  
{
public:
	CWLServerTestDlg(CWnd* pParent = NULL);	// ?????????

	enum { IDD = IDD_WLSERVERTEST_DIALOG };

	protected:
	virtual void DoDataExchange(CDataExchange* pDX);	// DDX/DDV ???

protected:
	HICON m_hIcon;

	// ??????????亯??
	virtual BOOL OnInitDialog();
	afx_msg void OnSysCommand(UINT nID, LPARAM lParam);
	afx_msg void OnPaint();
	afx_msg HCURSOR OnQueryDragIcon();
	afx_msg HBRUSH OnCtlColor(CDC* pDC, CWnd* pWnd, UINT nCtlColor);
	afx_msg void OnBnClickedRawPacket();
DECLARE_MESSAGE_MAP()

private:
	CEdit     m_comRegButton_ToRegisterClient_ClientCount;
	

	CComboBox m_comHB_ClientCount;
	CComboBox m_comHB_Interval;
	CComboBox m_comHB_TotalMinutes;
	CEdit     m_editHbDuration; // v5.2: 心跳时长(分钟) 输入框
	CComboBox m_comAppLog_Task_ClientCount;
	CComboBox m_comAppLog_Task_EachClientTotalItems;
	CComboBox m_comAppLog_Task_EachClientPerSecondItems;

  
	

	BOOL CheckServer_IP_Port_HBPort_NotEmpty();
	BOOL CreateGuidString(LPTSTR lpGuid);


	// ?????????????? 
	//???????????????????????? ????????????????
	//unsigned int static ThreadFunc_FileLogSend(void* pArgument);

	// ??????????????
	//unsigned int static ThreadFunc_MsgLogSend(void* pArgument);

	afx_msg void OnBnClicked_RegisterClients();
	afx_msg void OnBnClickedButtonHeartbeat_AddTask();
	afx_msg void OnBnClickedButton_Lowest_AddTask();
	afx_msg void OnBnClicked_ClientReg_Reset();
	afx_msg void OnBnClicked_PortsTest();

public:
	CGridListCtrlEx			m_listHeartBeat_MainWindow;
	std::set<int> m_setLogTaskRows;
	CGridListCtrlEx			m_listLowPart_MainWindow;
	CCriticalSection		m_csHeatbeatListCtrl;	
	

	int m_iThisTask_SelectedOperationType;
	DWORD       m_dwExtDevSubTypeMask;  // ExtDev sub-type bitmask for log sender thread
    DWORD           m_dwHttpsSubTypes;      // full dwTypes mask for per-category routing

	LONGLONG m_lMsgLogSuccessCount;
	LONGLONG m_lFileLog_WL_SuccessCount;

	LONGLONG m_lUploadState_SuccessCount;

	CStatic m_staticApplog;
	CStatic m_OnlineClientCountRigthData;
	CStatic m_cRegisteredClientCounts;


	CString m_strServerIP;    // ??????ip
	CString m_strServerPort;	
	CString m_strServerPortHB;
	
	CEdit	m_ServerIPAddress;//?????ServerIP
	CEdit	m_ServerRegPort;
	CEdit	m_ServerHBPort;


	int         m_iPreviousRegistered_ClientCount;
	CString		m_strEditCtrl_ToRegisterClient_ClientIDPrefix;
	CString     m_strPreviousRegistered_StartNum;
	CString     m_strPreviousRegistered_StartIP;

	CString		m_strEditCtrl_ToRegisterClient_StartNum;

	CIPAddressCtrl			m_ctrlBox_ToRegisterClient_FirstClientIP;


	BOOL SendHeartbeatToserver_TCP(client& pCurClient, SOCKET sock);
    DWORD RecvHeartBeatBack_TCP(SOCKET sockRecv);
	BOOL SendHeartbeat(client& curClient);

	
	BOOL SendUsingHBPort_ThreatLog(client& pCurClient, SOCKET sock);
	DWORD RecvHeartBeatBack_TCP_ThreatLog(SOCKET sockRecv);
	BOOL SendHeartbeat_ThreatLog(client& curClient);
	
	BOOL RegisterClientToServer(CString computerID, CString lpGuid,CString szIP, DWORD* pdwOutDevID = NULL);

	void PrepareVecClients_UpdateControls();
	
	afx_msg void OnIpnFieldchangedIpaddressClient(NMHDR *pNMHDR, LRESULT *pResult);
	afx_msg void OnBnClicked_Lowest_StopTask();
	afx_msg void OnVScroll(UINT nSBCode, UINT nPos, CScrollBar* pScrollBar);


	CStatic m_staticFilelog;
	
	CEdit	m_WLFilePathEdit;
	CStatic m_StateUKey_BLine_AllNum_RightTotal;
	CStatic m_StateUKey_BLine_SuccessNum_Left;
	CStatic m_WL_TatalNum_RightTotal;
	CStatic m_WL_SuccessNum_Left;
	
	CStatic mMsgLog_ThreatOpt_SuccessCount_Left;
	CStatic mMsgLog_ThreatOpt_TotalCount_RightTotal;
	

    CButton m_bRegisterSameTime;
    CStatic m_RegisterThreadCount;
    
    volatile BOOL m_bRegisterSameTime_Now;
    CEdit m_EditRegFailCD;
    afx_msg void OnBnClickedOptRegisterSametime();
    CStatic m_StaticUploadWLCount;
    
    ULONG m_ulSametimeRegister_UploadWLCount;

    // ===================================================
    // Phase 3: New UI members (WLServerTest v2 redesign)
    // ===================================================

    // --- ??????/????????? ---
    CEdit       m_editLogHost;
    CEdit       m_editLogPort;
    CButton     m_chkUseLogServer;
    CButton     m_chkDebug;

    // --- OS ???? ---
    CButton     m_radioOsWin;
    CButton     m_radioOsLinux;

    // --- ????汾/??????? ---
    CComboBox   m_comboClientVersion;
    CComboBox   m_comboProjectType;

    // --- 31 ????????? CheckBox ---
    // HTTPS ?????? (15??)
    CButton     m_catClientOps;
    CButton     m_catOs;
    CButton     m_catOutbound;
    CButton     m_catFileProtect;
    CButton     m_catRegProtect;
    CButton     m_catMandatoryAccess;
    CButton     m_catVirusAlert;
    CButton     m_catUsb;
    CButton     m_catUsbWarning;
    CButton     m_catFirewall;
    CButton     m_catVulnProtect;
    CButton     m_catProcAudit;
    CButton     m_catNonWhitelist;
    CButton     m_catWlTamper;
    CButton     m_catSysGuard;
    // ???? & ???? (2??)
    CButton     m_catUDiskPlug;
    CButton     m_catNetAdapter;
    // ???????? (9??)
    CButton     m_catExtUsbPort;
    CButton     m_catExtWpd;
    CButton     m_catExtCdrom;
    CButton     m_catExtWlan;
    CButton     m_catExtUsbEth;
    CButton     m_catExtFloppy;
    CButton     m_catExtBt;
    CButton     m_catExtSerial;
    CButton     m_catExtParallel;
    // ??в???? TCP (5??)
    CButton     m_catThreatProc;
    CButton     m_catThreatReg;
    CButton     m_catThreatFile;
    CButton     m_catThreatDll;
    CButton     m_catThreatOs;

    // --- ???????? ---
    CEdit       m_editHbInterval;
    CButton     m_chkPolicyRecv;

    // --- ????????? ---
    CEdit       m_editWlConcurrent;
    CButton     m_chkAutoWl;

    // --- ???????????? ---
    CButton     m_chkAutoUploadCfg;   // ???????????????
    CStatic     m_stCfgUploadStat;    // ?????????????
    volatile BOOL m_bAutoUploadCfgChecked;  // ???????????濪??????UI ????????
	volatile BOOL m_bOnlineNicReport;   // online NIC UP (CMDVER=4) report per online edge, default TRUE
	volatile BOOL m_bWhiteListCountReport;   // clientScanStatus whiteListCountBody gate, default TRUE

    // --- cfg upload retry thread (t6) ---
    volatile BOOL m_bCfgRetryThreadRunning;
    HANDLE        m_hCfgRetryThread;


    // --- ??????????? ---
    CEdit       m_editLogTotal;
    CEdit       m_editHttpsCount;
    CEdit       m_editHttpsEps;
    CEdit       m_editTcpCount;
    CEdit       m_editTcpEps;
    CEdit       m_editTcpHit;

    // --- ??? Static (14??) ---
    CStatic     m_stRegTotal;
    CStatic     m_stRegSucc;
    CStatic     m_stRegFail;
    CStatic     m_stHbOnline;
    CStatic     m_stHbTotal;
    CStatic     m_stHbPolicy;
    CStatic     m_stLogTotal2;
    CStatic     m_stLogSucc2;
    CStatic     m_stLogFail;
    CStatic     m_stWlTotal2;
    CStatic     m_stWlSucc2;
    CStatic     m_stWlFail2;
    CStatic     m_stRegRound;

    // --- ????????? ---
    CEdit       m_editLogOutput;

    // --- OS???/?汾 ?????? ---
    CStatic     m_staticOsInfo;

    // --- Linux HTTPS ?????????? ---
    volatile BOOL   m_bLinuxHbRunning;
    HANDLE          m_hLinuxHbThread;
    int             m_nLinuxHbIntervalMs;

    // --- UI theming ---
    HBRUSH          m_hBrushDlg;
    HBRUSH          m_hBrushWhite;
    HBRUSH          m_hBrushPlug;
    HBRUSH          m_hBrushExt;
    HBRUSH          m_hBrushThreat;
    CFont           m_fontBold;
    CFont           m_fontNormal;
    afx_msg BOOL    OnEraseBkgnd(CDC* pDC);
    afx_msg void    OnDestroy();

    // ===================================================
    // Level 2: Hover effect & round button
    // ===================================================
    int             m_nHoverBtnID;       // button ID currently hovered (0=none)
    bool            m_bMouseInDlg;       // mouse inside dialog
    BOOL            IsHovering(UINT nID) const { return (m_nHoverBtnID == nID && m_bMouseInDlg); }
    afx_msg void    OnMouseMove(UINT nFlags, CPoint point);
    afx_msg void    OnMouseLeave();
    void            DrawHoverRect(CDC* pDC, CRect rc, COLORREF clr, bool bHover);
    void            DrawRoundButton(CDC* pDC, CRect rc, COLORREF clr, CString text, bool bHover);
    void            DrawStatsCard(CDC* pDC, CRect rc, CString title, COLORREF bgColor);

    // ===================================================
    // Phase 3: New methods
    // ===================================================

    // ???????????β??????????????????? PostMessage??
    void AppendLogOutput(LPCTSTR szMsg);
    int  ReadDebugTail(CStringArray& arr, int nMax);   // v28: 本机 debug.log 尾部（供日志汇总）

    // ??????? Static ???
    void UpdateStatsDisplay();

    // ???? OS ???????汾 ComboBox???? ProfileConfig ???汾?б???
    void LoadClientVersionCombo();

    // ???? OsInfo ????? HB Badge
    void UpdateOsInfoText();

    // Linux HTTPS ?????????η?????????????????
    BOOL SendLinuxHeartbeat_HTTPS(client& curClient,
                                   CString strHost, int nPort, int nHbPort);
    // ????????????????????? -> ??? -> SendClientConfigToServer?????/????????????
    void UploadClientConfigForClient(client& cclient);
    // Fix13: unified full upload (main config + all policy modules) for one client
    // shared by auto upload / manual upload / retry thread -> identical complete set
    BOOL UploadAllCfgModulesToServer(CSendInfoToServer& snd,
                                     const CString& strComputerID,
                                     const CString& strClientIP,
                                     const std::string& strCfgJson);
    // ????????->?????????????????? + ????????????????????
    // bForce=TRUE ????????????????????????????????ж????????????????????
    void OnClientOnlineEdgeDetected(client& cclient, BOOL bForce = FALSE);
    BOOL AddCfgUploadRetry(const CString& strComputerID, const CString& strClientIP);
    // t7: load cfg-upload settings (switch + retry params) from INI
    void LoadCfgUploadSettingsFromIni();
    // t7: refresh cfg-upload stats text on main thread (PostMessage target)
    afx_msg LRESULT OnCfgUploadStatUpdate(WPARAM wParam, LPARAM lParam);

    // --- ?°????????? ---
    afx_msg void OnBnClickedOsWindows();
    afx_msg void OnProjectTypeSelChange();
    void ApplyProjectTypeSelection();
    afx_msg void OnBnClickedOsLinux();
    afx_msg void OnBnClickedHbStart();
    afx_msg void OnBnClickedHbStop();
    afx_msg void OnBnClickedLogAdd();
    afx_msg void OnBnClickedLogStop();
    afx_msg void OnBnClickedWlUpload();
    afx_msg void OnBnClickedUploadCfg();   // ??????????
    afx_msg void OnBnClickedChkAutoUploadCfg(); // ??????????
    afx_msg void OnBnClickedWlStop2();
    afx_msg void OnBnClickedWlPreview();
    afx_msg void OnBnClickedVerMgmt();
    afx_msg void OnClientVersionSelChange();
    afx_msg void OnBnClickedLogHelp();
        afx_msg void OnTimer(UINT_PTR nIDEvent);

    // --- ??????????????????????????---
    afx_msg LRESULT OnAppendLogOutput(WPARAM wParam, LPARAM lParam);
    afx_msg void OnBnClickedWlFileChooseButton();
	afx_msg void OnBnClickedUnselectAll();
	afx_msg void OnBnClickedDebug();

	// --- M2 被控端 ---
	CControlServer* m_pAgentServer;
	CString         m_sAgentScenario;
	int             m_nAgentClients;
int             m_nAgentHbMinutes;   // 下发的心跳时长(min)，起压时使用
BOOL            m_bLocalSceneOn;      // 本机（进程内）起压标志
	BOOL            m_bAgentRegRunning;   // v24: one register task at a time
	BOOL            m_bAgentHbRunning;    // v24: one heartbeat task at a time
	BOOL            m_bAgentLogRunning;   // v24: one log task at a time
BOOL            m_bLocalLogRunning;   // v35: 本机日志任务运行中
	BOOL            m_bLogTaskRemote;   // 本次「添加任务」点击是否由远程日志任务触发（一次性）
	BOOL            m_bLogParamsProvided;   // v32: 本次远程日志指令是否已携带完整参数（携带则 0 不兜底）
	volatile LONG   m_bAgentRunning;
	ULONGLONG       m_ullAgentT0;
	CString         m_sAgentLogDir;
	CString         m_sAgentHost;
	CString m_sAgentTaskState;   // 当前任务状态（横幅同源，随状态上报）
	BOOL            m_bRemoteInvoke;   // 远程调用时跳过输入校验弹框
	void PostClickButton(UINT nId);                    // 投递一次真实按钮点击到界面线程
	afx_msg LRESULT OnClickBtnPosted(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnSceneRunPosted(WPARAM wParam, LPARAM lParam);
	afx_msg void OnModeSelect();
	afx_msg void OnBnClickedOpenCtrl();
	void ApplyRunMode(BOOL bInit);
	BOOL m_bAgentModeOn;
	CTokenBucket m_logBucket;   // 日志发送限速
	int m_nLogEps;
	int m_nCfgQps;
	int m_nFileConc;
	CMultiHostCtrlDlg* m_pCtrlDlg;   // 非模态主控界面
int             m_nLocalPendingCount;   // 本机行待起压台数（定时器 102）
	int  m_nSceneHbPending;
	int  m_nSceneWaitTicks;
	int  m_nSceneStallTicks;
	int  m_nSceneLastAvail;
	BOOL StartSceneCore(int nClients, int nIntervalMs);
	BOOL StartSceneAfterRegister(int nClients);
	afx_msg LRESULT OnAgentStartRemote(WPARAM wParam, LPARAM lParam);
	void SampleStats();
	void OnAgentArmed();
	static ULONGLONG NowEpochMs();
	void AgentBanner(LPCTSTR pszState);
	void SendStatus();
	CString GetActiveTaskText();   // v34: 当前运行任务文本（任务列/状态上报共用）
	CString GetLocalRegText();      // v35: 本机行「已注册 本次/累计」
public:
	CString GetSelectedClientVersion();   // 供主控控制台读取当前版本
int  GetLocalClientCount();               // 本机台数（主界面注册数量框）
BOOL StartLocalScene(int nClients);       // 进程内本机起压
void StopLocalScene();
void RestoreClientsFromIni();   // v38: 版本切换沿用 ini 恢复已注册客户端
	StatsSample BuildStatsSample(int nOnline, int nRegOk);
	void LocalSampleStats();   // 本机台账采样（定时器 103）                    // 进程内本机停止
void ScheduleLocalScene(int nClients);    // 本机行：5 秒后进程内起压（定时器 102）
void ApplyLocalServerInfo(LPCTSTR pszIp, int nPort);   // 本机起压前补齐服务器信息
	void ApplyServerForRemote(LPCTSTR pszIp, int nPort);   // 远程下发时把平台地址/端口写进界面（含心跳端口）
void StartLocalRegister();
	BOOL IsAgentModeOn() const;   // 供类外回调判断被控模式（按钮置灰恢复）
	void LockLocalButtons(BOOL bLock);   // 被控模式本地按钮置灰/恢复    // 本机进程内只注册
void StartLocalHeartbeat();   // 本机进程内只心跳
void RunLocalRegister();      // 工作线程：只注册
void RunLocalHeartbeat();     // 工作线程：只心跳
void RunLocalScene(int nClients);   // 工作线程：起压（注册+心跳）
void StartLocalLogTask();             // 本机进程内：日志任务（后台线程）
void RunLocalLogTask();               // 工作线程：日志任务
	afx_msg LRESULT OnAgentMsg(WPARAM wParam, LPARAM lParam);

};
