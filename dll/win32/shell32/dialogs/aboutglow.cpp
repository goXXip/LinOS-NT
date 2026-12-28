/*
 * PROJECT:     LinOS NT Shell
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The About window on the moving lights of LinOS
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#include <windows.h>
#include <libernt/glowui.h>
#include "../shresdef.h"

struct ABOUT_PARTS
{
    HWND Copyright, Line, MemoryLabel;
};

static BOOL CALLBACK
FindUnnamed(HWND hwnd, LPARAM lParam)
{
    ABOUT_PARTS *Parts = (ABOUT_PARTS *)lParam;

    /* The children of the authors list come here too */
    if (GetDlgCtrlID(hwnd) != (int)(SHORT)IDC_STATIC || !GlowIsClass(GetAncestor(hwnd, GA_PARENT), L"#32770") ||
        (GetWindowLongW(GetAncestor(hwnd, GA_PARENT), GWL_STYLE) & WS_CHILD))
        return TRUE;
    if ((GetWindowLongW(hwnd, GWL_STYLE) & SS_TYPEMASK) == SS_ETCHEDHORZ)
        Parts->Line = hwnd;
    else if (GetWindowTextLengthW(hwnd) && !Parts->Copyright)
        Parts->Copyright = hwnd;
    else if (GetWindowTextLengthW(hwnd))
        Parts->MemoryLabel = hwnd;
    return TRUE;
}

static void
Place(HWND hwnd, int x, int y, int cx, int cy, DWORD Align)
{
    if (!hwnd)
        return;
    SetWindowLongW(hwnd, GWL_STYLE, (GetWindowLongW(hwnd, GWL_STYLE) & ~SS_TYPEMASK) | Align);
    SetWindowPos(hwnd, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

extern "C" VOID
AboutGlowOpen(HWND hwnd, HWND hwndAuthors, BOOL OwnIcon)
{
    static HFONT TitleFont;
    ABOUT_PARTS Parts = {};
    GlowLayout Layout = {};
    RECT rc, rcWindow, rcButton, rcWork;
    HDC hdc = GetDC(hwnd);
    const int Dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    HWND Ok = GetDlgItem(hwnd, IDOK), Authors = GetDlgItem(hwnd, IDC_ABOUT_AUTHORS), Item;
    int Wide, Row, Tall, Edge, x, y;
    MONITORINFO Info = { sizeof(Info) };

#define S(v) MulDiv(v, Dpi, 96)
    if (hdc)
        ReleaseDC(hwnd, hdc);
    EnumChildWindows(hwnd, FindUnnamed, (LPARAM)&Parts);
    GetClientRect(hwnd, &rc);
    GetWindowRect(hwnd, &rcWindow);
    GetWindowRect(Ok, &rcButton);
    Wide = rc.right;
    Edge = S(40);

    if (!TitleFont)
        TitleFont = CreateFontW(-S(25), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    SendDlgItemMessageW(hwnd, IDC_ABOUT_APPNAME, WM_SETFONT, (WPARAM)TitleFont, FALSE);
    Place(GetDlgItem(hwnd, IDC_ABOUT_APPNAME), S(8), S(146), Wide - S(16), S(36), SS_CENTER);
    Place(GetDlgItem(hwnd, IDC_ABOUT_VERSION), S(8), S(184), Wide - S(16), S(18), SS_CENTER);
    Place(Parts.Copyright, S(8), S(203), Wide - S(16), S(18), SS_CENTER);
    Row = S(226);
    Item = GetDlgItem(hwnd, IDC_ABOUT_OTHERSTUFF);
    Place(Item, S(16), Row, Wide - S(32), S(34), SS_CENTER);
    Row += GetWindowTextLengthW(Item) > 60 ? S(40) : GetWindowTextLengthW(Item) ? S(24) : 0;
    /* Only a program that brings its own icon shows it; the logo is there anyway */
    if (OwnIcon)
        SetWindowPos(GetDlgItem(hwnd, IDC_ABOUT_ICON), NULL, S(14), S(14), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    else
        ShowWindow(GetDlgItem(hwnd, IDC_ABOUT_ICON), SW_HIDE);
    if (Parts.Line)
        SetWindowPos(Parts.Line, NULL, Edge, Row, Wide - 2 * Edge, S(2) < 1 ? 1 : S(2), SWP_NOZORDER | SWP_NOACTIVATE);
    Row += S(14);
    Item = GetDlgItem(hwnd, IDC_ABOUT_REG_TO);
    if (GetWindowLongW(Item, GWL_STYLE) & WS_VISIBLE)
    {
        Place(Item, Edge, Row, Wide - 2 * Edge, S(18), SS_LEFT);
        Row += S(19);
    }
    static const UINT Names[] = { IDC_ABOUT_REG_USERNAME, IDC_ABOUT_REG_ORGNAME };
    for (UINT Id : Names)
    {
        Item = GetDlgItem(hwnd, Id);
        Place(Item, Edge + S(14), Row, Wide - 2 * Edge - S(14), S(18), SS_LEFT);
        if (GetWindowTextLengthW(Item))
            Row += S(19);
        else
            ShowWindow(Item, SW_HIDE);
    }
    Row += S(6);
    Place(Parts.MemoryLabel, Edge, Row, (Wide - 2 * Edge) * 2 / 3, S(18), SS_LEFT);
    Place(GetDlgItem(hwnd, IDC_ABOUT_PHYSMEM), Edge + (Wide - 2 * Edge) * 2 / 3, Row, (Wide - 2 * Edge) / 3, S(18), SS_RIGHT);
    Row += S(36);
    Tall = rcButton.bottom - rcButton.top + S(4);
    SetWindowPos(Ok, NULL, Wide - S(16) - S(92), Row, S(92), Tall, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(Authors, NULL, S(16), Row, S(112), Tall, SWP_NOZORDER | SWP_NOACTIVATE);

    /* The authors take the place of everything below the version */
    if (hwndAuthors)
    {
        SetWindowPos(hwndAuthors, HWND_TOP, Edge, S(226), Wide - 2 * Edge, Row - S(12) - S(226), SWP_NOACTIVATE);
        SetWindowPos(GetDlgItem(hwndAuthors, IDC_ABOUT_AUTHORS_LISTBOX), NULL, 0, S(20), Wide - 2 * Edge,
                     Row - S(12) - S(226) - S(20), SWP_NOZORDER | SWP_NOACTIVATE);
    }

    y = rcWindow.bottom - rcWindow.top - rc.bottom + Row + Tall + S(16);
    x = rcWindow.left;
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &Info))
    {
        rcWork = Info.rcWork;
        if (!GetWindow(hwnd, GW_OWNER))
        {
            x = (rcWork.left + rcWork.right - (rcWindow.right - rcWindow.left)) / 2;
            rcWindow.top = (rcWork.top + rcWork.bottom - y) / 2;
        }
        if (rcWindow.top + y > rcWork.bottom)
            rcWindow.top = rcWork.bottom - y;
        if (rcWindow.top < rcWork.top)
            rcWindow.top = rcWork.top;
    }
    SetWindowPos(hwnd, NULL, x, rcWindow.top, rcWindow.right - rcWindow.left, y, SWP_NOZORDER | SWP_NOACTIVATE);

    Layout.Vertical = true;
    Layout.MarkX = Wide / 2;
    Layout.MarkY = S(76);
    Layout.MarkSize = S(46);
    Layout.BrightEnd = S(118);
    Layout.DimStart = S(178);
#undef S
    GlowOpen(hwnd, Layout);
}

/* The rows under the list of authors would be drawn over it */
extern "C" VOID
AboutGlowAuthors(HWND hwnd, HWND hwndAuthors, BOOL Show)
{
    RECT rcAuthors, rcItem, rcBoth;
    HWND Item;

    GetWindowRect(hwndAuthors, &rcAuthors);
    for (Item = GetWindow(hwnd, GW_CHILD); Item; Item = GetWindow(Item, GW_HWNDNEXT))
    {
        GetWindowRect(Item, &rcItem);
        if (Item == hwndAuthors || !IntersectRect(&rcBoth, &rcAuthors, &rcItem))
            continue;
        if (Show && IsWindowVisible(Item))
        {
            SetPropW(Item, L"LinOS.AboutRow", (HANDLE)1);
            ShowWindow(Item, SW_HIDE);
        }
        else if (!Show && RemovePropW(Item, L"LinOS.AboutRow"))
        {
            ShowWindow(Item, SW_SHOWNA);
        }
    }
    ShowWindow(hwndAuthors, Show ? SW_SHOW : SW_HIDE);
}
