#include "stdafx.h"

#include "UiTheme.h"



namespace

{

    typedef UINT(WINAPI* PFN_GetDpiForWindow)(HWND);



    int QueryDpi(HWND hWnd)

    {

        static PFN_GetDpiForWindow pFn = NULL;

        static BOOL bInit = FALSE;

        if (!bInit)

        {

            HMODULE hUser = ::GetModuleHandle(_T("user32.dll"));

            if (hUser) pFn = (PFN_GetDpiForWindow)::GetProcAddress(hUser, "GetDpiForWindow");

            bInit = TRUE;

        }

        if (pFn != NULL && hWnd != NULL)

        {

            UINT d = pFn(hWnd);

            if (d >= 96 && d <= 480) return (int)d;

        }



        HDC hdc = ::GetDC(NULL);

        int dpi = 96;

        if (hdc) { dpi = ::GetDeviceCaps(hdc, LOGPIXELSX); ::ReleaseDC(NULL, hdc); }

        return dpi > 0 ? dpi : 96;

    }



    const TCHAR* PickFace()

    {

        // Win7 及以上均自带雅黑；缺失时由 GDI 自动替换，不会出现方块

        return _T("Microsoft YaHei UI");

    }

}



int CUiTheme::Dpi(HWND hWnd) { return QueryDpi(hWnd); }



int CUiTheme::Scale(HWND hWnd, int v) { return MulDiv(v, QueryDpi(hWnd), 96); }



HFONT CUiTheme::FontFor(HWND hWnd, int pt, BOOL bBold)

{

    LOGFONT lf = { 0 };

    lf.lfHeight = -MulDiv(pt, QueryDpi(hWnd), 72);

    lf.lfWeight = bBold ? FW_BOLD : FW_NORMAL;

    lf.lfCharSet = DEFAULT_CHARSET;

    lf.lfQuality = CLEARTYPE_QUALITY;

    _tcscpy_s(lf.lfFaceName, PickFace());

    return CreateFontIndirect(&lf);

}



void CUiTheme::ApplyToWindow(CWnd* pWnd, int pt)

{

    if (!pWnd || !pWnd->GetSafeHwnd()) return;

    HFONT hFont = FontFor(pWnd->GetSafeHwnd(), pt, FALSE);

    if (hFont) pWnd->SendMessage(WM_SETFONT, (WPARAM)hFont, MAKELPARAM(TRUE, 0));

}



void CUiTheme::ApplyToChildren(CWnd* pParent, int pt)

{

    if (!pParent || !pParent->GetSafeHwnd()) return;

    HWND hParent = pParent->GetSafeHwnd();

    HFONT hFont = FontFor(hParent, pt, FALSE);

    if (!hFont) return;



    for (HWND h = ::GetWindow(hParent, GW_CHILD); h != NULL; h = ::GetWindow(h, GW_HWNDNEXT))

        ::SendMessage(h, WM_SETFONT, (WPARAM)hFont, MAKELPARAM(TRUE, 0));

}



void CUiTheme::CenterOnParent(CWnd* pDlg)

{

    if (!pDlg || !pDlg->GetSafeHwnd()) return;

    CWnd* pParent = pDlg->GetParent();

    if (!pParent || !pParent->GetSafeHwnd()) return;



    CRect rcDlg, rcParent;

    pDlg->GetWindowRect(&rcDlg);

    pParent->GetWindowRect(&rcParent);

    int x = rcParent.left + (rcParent.Width() - rcDlg.Width()) / 2;

    int y = rcParent.top + (rcParent.Height() - rcDlg.Height()) / 2;

    pDlg->SetWindowPos(NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);

}

