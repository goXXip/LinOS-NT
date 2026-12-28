/*
 * PROJECT:     LinOS NT Firewall
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Asks whether a program may open a port
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 *
 * The firewall service starts this in the session of the user and reads the answer from the exit code:
 *   lntguard.exe /ask "C:\\path\\program.exe" "TCP 8080, UDP 9000"
 */

#include <windows.h>
#include <shellapi.h>
#include <strsafe.h>
#include <libernt/glowui.h>
#include "guard.h"
#include "resource.h"

static PCWSTR g_Path, g_Ports;
static HFONT g_TitleFont;
static UINT g_Answer;

static INT_PTR CALLBACK
AskProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    switch (Message)
    {
        case WM_INITDIALOG:
        {
            WCHAR Format[256], Text[512];
            PCWSTR File = wcsrchr(g_Path, L'\\');
            GlowLayout Layout = {};
            MONITORINFO Info = { sizeof(Info) };
            LOGFONTW Font;
            RECT rc, rcText;

            /* The name of the file, not the one the program gives itself: that could be any */
            LoadStringW(GetModuleHandleW(NULL), IDS_QUESTION, Format, ARRAYSIZE(Format));
            StringCchPrintfW(Text, ARRAYSIZE(Text), Format, File ? File + 1 : g_Path);
            SetDlgItemTextW(hwnd, IDC_QUESTION, Text);
            SetDlgItemTextW(hwnd, IDC_PORTS, g_Ports);
            SetDlgItemTextW(hwnd, IDC_PATH, g_Path);

            if (GetObjectW((HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0), sizeof(Font), &Font))
            {
                Font.lfHeight = Font.lfHeight * 14 / 10;
                Font.lfWeight = FW_SEMIBOLD;
                g_TitleFont = CreateFontIndirectW(&Font);
                SendDlgItemMessageW(hwnd, IDC_TITLE, WM_SETFONT, (WPARAM)g_TitleFont, FALSE);
            }

            GetClientRect(hwnd, &rc);
            GetWindowRect(GetDlgItem(hwnd, IDC_TITLE), &rcText);
            MapWindowPoints(NULL, hwnd, (POINT *)&rcText, 2);
            Layout.MarkX = rcText.left * 46 / 100;
            Layout.MarkY = rc.bottom * 44 / 100;
            Layout.MarkSize = rcText.left * 27 / 100;
            Layout.BrightEnd = rcText.left * 70 / 100;
            Layout.DimStart = rcText.left * 98 / 100;
            GlowOpen(hwnd, Layout);

            /* In the corner and without the focus: a key meant for another window must not answer */
            GetWindowRect(hwnd, &rc);
            if (GetMonitorInfoW(MonitorFromPoint(POINT(), MONITOR_DEFAULTTOPRIMARY), &Info))
                SetWindowPos(hwnd, HWND_TOPMOST, Info.rcWork.right - (rc.right - rc.left) - 16, Info.rcWork.top + 16,
                             0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            return FALSE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_ALLOW)
                g_Answer = GUARD_EXIT_ALLOW;
            else if (LOWORD(wParam) == IDC_BLOCK)
                g_Answer = GUARD_EXIT_BLOCK;
            else if (LOWORD(wParam) != IDCANCEL)
                break;
            DestroyWindow(hwnd);
            return TRUE;

        case WM_DESTROY:
            PostQuitMessage(0);
            break;
    }
    return FALSE;
}

int WINAPI
wWinMain(HINSTANCE Instance, HINSTANCE, PWSTR, int)
{
    INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_STANDARD_CLASSES };
    int Count = 0;
    PWSTR *Arguments = CommandLineToArgvW(GetCommandLineW(), &Count);
    HWND hwnd;
    MSG Msg;

    if (!Arguments || Count != 4 || lstrcmpiW(Arguments[1], L"/ask"))
        return 0;
    g_Path = Arguments[2];
    g_Ports = Arguments[3];

    InitCommonControlsEx(&Controls);
    hwnd = CreateDialogParamW(Instance, MAKEINTRESOURCEW(IDD_ASK), NULL, AskProc, 0);
    if (!hwnd)
        return 0;
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    MessageBeep(MB_ICONEXCLAMATION);

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (!IsDialogMessageW(hwnd, &Msg))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    if (g_TitleFont)
        DeleteObject(g_TitleFont);
    LocalFree(Arguments);
    return g_Answer;
}
