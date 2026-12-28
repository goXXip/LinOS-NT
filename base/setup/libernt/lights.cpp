/*
 * PROJECT:     LinOS NT Setup
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Moving picture beside the pages of Setup and behind its window
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#include <windows.h>
#include <commctrl.h>
#include <new>
#include <libernt/glowui.h>
#include "lights.h"

#define LIGHTS_FRAME_MS 40
#define LIGHTS_MAX_MS   300
#define BACKDROP_CLASS  L"LinOSSetupBackdrop"

struct Picture
{
    LogonFx Fx;
    LogonFxView View;
    HBITMAP Bitmap;
    UINT32 *Bits;
    int Width, Height, Mark;
};

static Picture *g_Column, *g_Backdrop;
static HWND g_BackdropWindow, g_Frame;
static int g_ColumnWidth, g_Corner;
static COLORREF g_Panel;
static BOOL g_Moving;
static ULONGLONG g_Start;
static float g_Power;

static void
FreePicture(Picture *&P)
{
    if (P && P->Bitmap)
        DeleteObject(P->Bitmap);
    delete P;
    P = NULL;
}

static Picture *
NewPicture(int Width, int Height, float Scale)
{
    BITMAPINFO Info = {};
    Picture *P = new(std::nothrow) Picture();

    if (!P)
        return NULL;
    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = Width;
    Info.bmiHeader.biHeight = -Height;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    Info.bmiHeader.biCompression = BI_RGB;
    P->Width = Width;
    P->Height = Height;
    P->Bitmap = CreateDIBSection(NULL, &Info, DIB_RGB_COLORS, (PVOID *)&P->Bits, NULL, 0);
    if (!P->Bitmap || !P->Fx.Create(Width, Height, Scale))
        FreePicture(P);
    return P;
}

/* The column lies on glass, so every pixel needs its alpha; the panel begins in it with a round corner */
static void
FinishColumn(Picture *P)
{
    const UINT32 Panel = (GetRValue(g_Panel) << 16) | (GetGValue(g_Panel) << 8) | GetBValue(g_Panel);
    const int Limit = g_Corner * 8 * g_Corner * 8;
    int x, y, i, c;

    for (y = 0; y < P->Height; y++)
    {
        UINT32 *Row = P->Bits + (size_t)y * P->Width;

        for (x = g_ColumnWidth; x < P->Width; x++)
        {
            int Inside = 0;
            UINT32 Value = 0;

            for (i = 0; i < 16 && y < g_Corner; i++)
            {
                const int dx = g_Corner * 8 - ((x - g_ColumnWidth) * 8 + i % 4 * 2 + 1);
                const int dy = g_Corner * 8 - (y * 8 + i / 4 * 2 + 1);

                Inside += dx * dx + dy * dy <= Limit;
            }
            if (y >= g_Corner)
                Inside = 16;
            for (c = 16; c >= 0; c -= 8)
                Value |= ((((Row[x] >> c) & 0xFF) * (16 - Inside) + ((Panel >> c) & 0xFF) * Inside) / 16) << c;
            Row[x] = Value;
        }
        for (x = 0; x < P->Width; x++)
            Row[x] |= 0xFF000000;
    }
}

static void
Draw(Picture *P, unsigned Time)
{
    GdiFlush();
    P->View.Time = Time;
    P->View.Power = g_Power;
    P->Fx.Render(P->View, P->Bits);
    P->Fx.RenderMark(P->View, P->Mark, P->Bits);
}

static void
Show(Picture *P, HDC hdc)
{
    HDC hdcMem = CreateCompatibleDC(hdc);

    if (hdcMem)
    {
        HGDIOBJ Old = SelectObject(hdcMem, P->Bitmap);

        BitBlt(hdc, 0, 0, P->Width, P->Height, hdcMem, 0, 0, SRCCOPY);
        SelectObject(hdcMem, Old);
        DeleteDC(hdcMem);
    }
}

/* Setup works while a progress bar is in sight */
static BOOL CALLBACK
FindProgress(HWND hwnd, LPARAM lParam)
{
    WCHAR Class[32];

    if (IsWindowVisible(hwnd) && GetClassNameW(hwnd, Class, ARRAYSIZE(Class)) && !lstrcmpiW(Class, PROGRESS_CLASSW))
    {
        *(BOOL *)lParam = TRUE;
        return FALSE;
    }
    return TRUE;
}

static LRESULT CALLBACK
BackdropProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;

    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
            BeginPaint(hwnd, &ps);
            if (g_Backdrop)
                Show(g_Backdrop, ps.hdc);
            EndPaint(hwnd, &ps);
            return 0;

        case WM_WINDOWPOSCHANGING:
            /* Whoever moves this window, it stays right below the one of Setup */
            if (g_Frame && !(((WINDOWPOS *)lParam)->flags & SWP_NOZORDER))
                ((WINDOWPOS *)lParam)->hwndInsertAfter = g_Frame;
            return 0;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_LBUTTONDOWN:
            if (g_Backdrop)
                g_Backdrop->Fx.Ripple((SHORT)LOWORD(lParam), (SHORT)HIWORD(lParam), (unsigned)(GetTickCount64() - g_Start));
            return 0;

        case WM_MOUSEMOVE:
            if (g_Backdrop)
                g_Backdrop->Fx.Pointer((SHORT)LOWORD(lParam), (SHORT)HIWORD(lParam), (unsigned)(GetTickCount64() - g_Start));
            return 0;

        case WM_CLOSE:
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void
OpenBackdrop(HWND hwndFrame)
{
    HINSTANCE hInstance = GetModuleHandleW(NULL);
    WNDCLASSW Class = {};
    MONITORINFO Info = { sizeof(Info) };
    int Width, Height;
    float Scale;

    if (!GetMonitorInfoW(MonitorFromWindow(hwndFrame, MONITOR_DEFAULTTOPRIMARY), &Info))
        return;
    Width = Info.rcMonitor.right - Info.rcMonitor.left;
    Height = Info.rcMonitor.bottom - Info.rcMonitor.top;
    Scale = Height / 1080.0f;
    if (Scale < 0.6f)
        Scale = 0.6f;
    g_Backdrop = NewPicture(Width, Height, Scale);
    if (!g_Backdrop)
        return;
    /* The window of Setup hides the middle, so the sparks fly around it */
    g_Backdrop->View.CenterX = Width / 2;
    g_Backdrop->View.CenterY = Height / 2;

    Class.lpfnWndProc = BackdropProc;
    Class.hInstance = hInstance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.lpszClassName = BACKDROP_CLASS;
    RegisterClassW(&Class);
    Draw(g_Backdrop, 20000);
    g_BackdropWindow = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, BACKDROP_CLASS, L"", WS_POPUP,
                                       Info.rcMonitor.left, Info.rcMonitor.top, Width, Height, NULL, NULL, hInstance, NULL);
    if (!g_BackdropWindow)
    {
        FreePicture(g_Backdrop);
        return;
    }
    SetWindowPos(g_BackdropWindow, hwndFrame, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

/* The backdrop stays right below the window of Setup and goes away with it when that is minimized */
VOID
SetupLightsFollow(HWND hwndFrame)
{
    BOOL Show;

    if (!g_BackdropWindow)
        return;
    Show = !IsIconic(hwndFrame);
    if (Show != IsWindowVisible(g_BackdropWindow) || (Show && GetWindow(hwndFrame, GW_HWNDNEXT) != g_BackdropWindow))
    {
        SetWindowPos(g_BackdropWindow, hwndFrame, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | (Show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    }
}

/* Another theme brings another colour for the page beside the column */
VOID
SetupLightsSetPanel(COLORREF Panel)
{
    g_Panel = Panel;
    if (!g_Column)
        return;
    Draw(g_Column, (unsigned)(GetTickCount64() - g_Start));
    FinishColumn(g_Column);
}

BOOL
SetupLightsOpen(HWND hwndFrame, INT Column, INT Corner, INT Height, COLORREF Panel, BOOL Backdrop)
{
    BOOL Animations = TRUE;
    float Scale;

    SetupLightsClose();
    g_Frame = hwndFrame;
    g_ColumnWidth = Column;
    g_Corner = Corner;
    g_Panel = Panel;
    g_Power = 0.0f;
    g_Start = GetTickCount64() - 20000;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &Animations, 0);
    g_Moving = Animations && !GetSystemMetrics(SM_REMOTESESSION);

    Scale = Height / 720.0f;
    if (Scale < 0.55f)
        Scale = 0.55f;
    g_Column = NewPicture(Column + Corner, Height, Scale);
    if (!g_Column)
        return FALSE;
    g_Column->View.CenterX = Column / 2;
    g_Column->View.CenterY = Height * 32 / 100;
    g_Column->View.Radius = Column * 27 / 100;
    g_Column->Mark = Column * 27 / 100;
    Draw(g_Column, 20000);
    FinishColumn(g_Column);
    if (Backdrop && g_Moving)
        OpenBackdrop(hwndFrame);
    if (g_Moving)
        SetTimer(hwndFrame, SETUP_LIGHTS_TIMER, LIGHTS_FRAME_MS, NULL);
    return TRUE;
}

VOID
SetupLightsClose(VOID)
{
    if (g_Frame)
        KillTimer(g_Frame, SETUP_LIGHTS_TIMER);
    g_Frame = NULL;
    if (g_BackdropWindow)
        DestroyWindow(g_BackdropWindow);
    g_BackdropWindow = NULL;
    FreePicture(g_Column);
    FreePicture(g_Backdrop);
}

UINT
SetupLightsStep(HWND hwndPage)
{
    ULONGLONG Began = GetTickCount64(), Took;
    unsigned Time = (unsigned)(Began - g_Start);
    BOOL Working = FALSE;
    HDC hdc;

    if (!g_Column || IsIconic(g_Frame))
        return LIGHTS_MAX_MS;
    if (hwndPage)
        EnumChildWindows(hwndPage, FindProgress, (LPARAM)&Working);
    g_Power += ((Working ? 1.0f : 0.0f) - g_Power) * 0.06f;

    Draw(g_Column, Time);
    FinishColumn(g_Column);
    hdc = GetDC(g_Frame);
    if (hdc)
    {
        Show(g_Column, hdc);
        ReleaseDC(g_Frame, hdc);
    }
    if (g_Backdrop && g_BackdropWindow && IsWindowVisible(g_BackdropWindow))
    {
        Draw(g_Backdrop, Time);
        hdc = GetDC(g_BackdropWindow);
        if (hdc)
        {
            Show(g_Backdrop, hdc);
            ReleaseDC(g_BackdropWindow, hdc);
        }
    }
    /* The installation goes first: at most a quarter of one processor */
    Took = (GetTickCount64() - Began) * 3;
    return Took < LIGHTS_FRAME_MS ? LIGHTS_FRAME_MS : Took > LIGHTS_MAX_MS ? LIGHTS_MAX_MS : (UINT)Took;
}

BOOL
SetupLightsPaint(HDC hdc)
{
    if (!g_Column)
        return FALSE;
    Show(g_Column, hdc);
    return TRUE;
}

BOOL
SetupGlowOpen(HWND hwndFrame, INT Column, INT Height)
{
    GlowLayout Layout = {};

    Layout.MarkX = Column / 2;
    Layout.MarkY = Height * 34 / 100;
    Layout.MarkSize = Column * 27 / 100;
    Layout.BrightEnd = Column * 70 / 100;
    Layout.DimStart = Column * 108 / 100;
    return GlowOpen(hwndFrame, Layout);
}
