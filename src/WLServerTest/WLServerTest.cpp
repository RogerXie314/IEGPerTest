
// WLServerTest.cpp : 定义应用程序的类行为。
//

#include "stdafx.h"
#include "WLServerTest.h"
#include "WLServerTestDlg.h"
#include "ctrl/CtrlProtocol.h"
#include "ctrl/ControlServer.h"
#include "ctrl/MultiHostCtrlDlg.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#endif


// CWLServerTestApp

BEGIN_MESSAGE_MAP(CWLServerTestApp, CWinAppEx)
	ON_COMMAND(ID_HELP, &CWinApp::OnHelp)
END_MESSAGE_MAP()


// CWLServerTestApp 构造

CWLServerTestApp::CWLServerTestApp()
{
	// TODO: 在此处添加构造代码，
	// 将所有重要的初始化放置在 InitInstance 中
}


// 唯一的一个 CWLServerTestApp 对象
CWLServerTestApp theApp;   


// CWLServerTestApp 初始化

BOOL CWLServerTestApp::InitInstance()
{
	// 如果一个运行在 Windows XP 上的应用程序清单指定要
	// 使用 ComCtl32.dll 版本 6 或更高版本来启用可视化方式，
	//则需要 InitCommonControlsEx()。否则，将无法创建窗口。
	INITCOMMONCONTROLSEX InitCtrls;
	InitCtrls.dwSize = sizeof(InitCtrls);
	// 将它设置为包括所有要在应用程序中使用的
	// 公共控件类。
	InitCtrls.dwICC = ICC_WIN95_CLASSES;
	InitCommonControlsEx(&InitCtrls);

	CWinAppEx::InitInstance();

	AfxEnableControlContainer();

	// 标准初始化
	// 如果未使用这些功能并希望减小
	// 最终可执行文件的大小，则应移除下列
	// 不需要的特定初始化例程
	// 更改用于存储设置的注册表项
	// TODO: 应适当修改该字符串，
	// 例如修改为公司或组织名
	SetRegistryKey(_T("应用程序向导生成的本地应用程序"));

	// M1：角色与端口解析；不带参数时与 V6.9.2 行为完全一致
	g_eAppRole  = ROLE_STANDALONE;
	g_nCtrlPort = CTRL_DEFAULT_PORT;
	for (int i = 1; i < __argc; ++i)
	{
		CString sArg = __targv[i];
		if (sArg.CompareNoCase(_T("/role=ctrl")) == 0)          g_eAppRole = ROLE_CTRL;
		else if (sArg.CompareNoCase(_T("/role=agent")) == 0)    g_eAppRole = ROLE_AGENT;
		else if (sArg.Left(6).CompareNoCase(_T("/port=")) == 0) g_nCtrlPort = _ttoi(sArg.Mid(6));
	}

	CControlServer agentSrv;
	if (g_eAppRole == ROLE_AGENT) agentSrv.Start(g_nCtrlPort, NULL);

	if (g_eAppRole == ROLE_CTRL)
	{
		CMultiHostCtrlDlg dlgCtrl;
		m_pMainWnd = &dlgCtrl;
		dlgCtrl.DoModal();
		return FALSE;
	}

	CWLServerTestDlg dlg;
	m_pMainWnd = &dlg;
	INT_PTR nResponse = dlg.DoModal();
	if (nResponse == IDOK)
	{
		// TODO: 在此放置处理何时用
		//  “确定”来关闭对话框的代码
	}
	else if (nResponse == IDCANCEL)
	{
		// TODO: 在此放置处理何时用
		//  “取消”来关闭对话框的代码
	}

	if (g_eAppRole == ROLE_AGENT) agentSrv.Stop();

	// 由于对话框已关闭，所以将返回 FALSE 以便退出应用程序，
	//  而不是启动应用程序的消息泵。
	return FALSE;
}
