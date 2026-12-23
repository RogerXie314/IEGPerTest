#pragma once

// 统一字体与 DPI 缩放：避免高 DPI 下控件错位、字号跳变

class CUiTheme

{

public:

    static int   Dpi(HWND hWnd);

    static int   Scale(HWND hWnd, int v);

    static HFONT FontFor(HWND hWnd, int pt, BOOL bBold);

    static void  ApplyToWindow(CWnd* pWnd, int pt = 9);

    static void  ApplyToChildren(CWnd* pParent, int pt = 9);

    static void  CenterOnParent(CWnd* pDlg);

};

