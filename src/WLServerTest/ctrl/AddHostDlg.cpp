#include "stdafx.h"
#include "../WLServerTest.h"
#include "AddHostDlg.h"

CAddHostDlg::CAddHostDlg(CWnd* pParent)
	: CDialog(CAddHostDlg::IDD, pParent), m_count(2000)
{
}

void CAddHostDlg::DoDataExchange(CDataExchange* pDX)
{
	CDialog::DoDataExchange(pDX);
	DDX_Text(pDX, IDC_AH_ADDR, m_addr);
	DDX_Text(pDX, IDC_AH_COUNT, m_count);
}

BEGIN_MESSAGE_MAP(CAddHostDlg, CDialog)
END_MESSAGE_MAP()

void CAddHostDlg::OnOK()
{
	if (!UpdateData(TRUE))
		return;
	m_addr.Trim();
	if (m_addr.IsEmpty())
	{
		SetDlgItemText(IDC_AH_TIP, _T("请输入被控地址（IP 或 IP:端口）"));
		if (CWnd* p = GetDlgItem(IDC_AH_ADDR)) p->SetFocus();
		return;
	}
	if (m_count <= 0)
	{
		SetDlgItemText(IDC_AH_TIP, _T("台数必须大于 0"));
		if (CWnd* p = GetDlgItem(IDC_AH_COUNT)) p->SetFocus();
		return;
	}
	CDialog::OnOK();
}
