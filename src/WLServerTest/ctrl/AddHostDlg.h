#pragma once

class CAddHostDlg : public CDialog
{
public:
	CAddHostDlg(CWnd* pParent = NULL);
	enum { IDD = IDD_ADD_HOST };

	CString m_addr;
	int     m_count;

protected:
	virtual void DoDataExchange(CDataExchange* pDX);
	virtual void OnOK();
	DECLARE_MESSAGE_MAP()
};
