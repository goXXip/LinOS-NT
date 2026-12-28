/*
 * PROJECT:     LinOS NT Shell
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Moving desktop background of the themes that ask for it
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 *
 * A thread of low priority draws the frames; the thread of the desktop puts the icons on them and shows them. Nothing
 * is drawn while nobody could see it: under a maximized window, on another desktop (lock screen) or during a drag.
 */

#include "shelldesktop.h"

#include <dwmapi.h>
#include <new>
#include <libernt/lnttheme.h>
#include <libernt/logonfx.h>
#include "lights.h"

#define LIGHTS_FRAME_MS     40
#define LIGHTS_BATTERY_MS   120
#define LIGHTS_MAX_MS       400
#define LIGHTS_PAUSE_MS     400
#define LIGHTS_LOOK_MS      500
#define LIGHTS_LOAD_MS      2000
#define LIGHTS_POWER_MS     10000

typedef struct _DESKTOP_LIGHTS
{
    HWND hwnd;
    HANDLE Thread;
    HANDLE Stop;
    HANDLE Shown;           /* the desktop thread is done with the last frame */
    HBITMAP Bitmaps[3];     /* the next frame, the frame on the screen, that frame with the icons */
    UINT32 *Bits[3];
    int Width, Height;
    int CenterX, CenterY;
    float Scale;
    BOOL Moving;
    BOOL Ready;             /* there is a frame on the screen */
    WCHAR Wallpaper[MAX_PATH];
    LogonFx Fx;
} DESKTOP_LIGHTS;

static DESKTOP_LIGHTS *g_Lights;

BOOL
DesktopLightsWanted()
{
    DWORD Value = 0, Size = sizeof(Value);

    return !GetSystemMetrics(SM_CLEANBOOT) &&
           RegGetValueW(HKEY_CURRENT_USER, LNT_THEME_KEY, LNT_THEME_VALUE_DESKTOPLIGHTS, RRF_RT_REG_DWORD, NULL, &Value,
                        &Size) == ERROR_SUCCESS && Value;
}

static BOOL
LightsMayMove()
{
    BOOL Animations = TRUE;

    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &Animations, 0);
    return Animations && !GetSystemMetrics(SM_REMOTESESSION);
}

static BOOL CALLBACK
FindCover(HWND hwnd, LPARAM lParam)
{
    MONITORINFO Info = { sizeof(Info) };
    DWORD Cloaked = 0, Process;
    RECT rc;

    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || hwnd == *(HWND *)lParam || hwnd == GetShellWindow())
        return TRUE;
    if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & (WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW))
        return TRUE;
    if (!GetWindowRect(hwnd, &rc) || !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &Info))
        return TRUE;
    if (!IsZoomed(hwnd) && (rc.left > Info.rcMonitor.left || rc.top > Info.rcMonitor.top ||
                            rc.right < Info.rcMonitor.right || rc.bottom < Info.rcMonitor.bottom))
        return TRUE;
    /* The windows of the shell itself lie over the whole screen without hiding it */
    GetWindowThreadProcessId(hwnd, &Process);
    if (!IsZoomed(hwnd) && Process == GetCurrentProcessId())
        return TRUE;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &Cloaked, sizeof(Cloaked))) && Cloaked)
        return TRUE;
    *(HWND *)lParam = NULL;
    return FALSE;
}

/* With several monitors a covered one leaves the others in sight */
static BOOL
IsDesktopHidden(HWND hwndDesktop)
{
    HWND hwnd = hwndDesktop;
    HDESK Input;

    Input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!Input)
        return TRUE;
    CloseDesktop(Input);
    if (GetSystemMetrics(SM_CMONITORS) > 1)
        return FALSE;
    EnumWindows(FindCover, (LPARAM)&hwnd);
    return hwnd == NULL;
}

/* A light follows the pointer over the desktop, a click sends out a wave */
static void
FollowPointer(DESKTOP_LIGHTS *Lights, unsigned Time, BOOL Click)
{
    POINT pt;
    HWND hwnd;

    if (!GetCursorPos(&pt))
        return;
    hwnd = WindowFromPoint(pt);
    if (!hwnd || GetAncestor(hwnd, GA_ROOT) != Lights->hwnd)
        return;
    MapWindowPoints(NULL, Lights->hwnd, &pt, 1);
    if (Click)
        Lights->Fx.Ripple(pt.x, pt.y, Time);
    else
        Lights->Fx.Pointer(pt.x, pt.y, Time);
}

static volatile LONG g_OnBattery, g_AskingPower;

/* The answer comes from the battery itself and can take longer than many frames */
static DWORD WINAPI
AskPower(LPVOID)
{
    SYSTEM_POWER_STATUS Power;

    if (GetSystemPowerStatus(&Power))
        InterlockedExchange(&g_OnBattery, Power.ACLineStatus == 0);
    InterlockedExchange(&g_AskingPower, 0);
    return 0;
}

static DWORD WINAPI
LightsThread(LPVOID Parameter)
{
    DESKTOP_LIGHTS *Lights = (DESKTOP_LIGHTS *)Parameter;
    HANDLE Events[] = { Lights->Stop, Lights->Shown };
    ULONGLONG Now, Began, Looked = 0, Loaded = 0, Powered = 0, Idle = 0, Total = 0;
    BOOL Hidden = FALSE, Down = FALSE;
    unsigned Time = 20000;
    UINT Pause, Load = 1;
    LogonFxView View = {};

    View.CenterX = Lights->CenterX;
    View.CenterY = Lights->CenterY;
    View.Radius = (int)(98 * Lights->Scale);
    View.Power = 0.1f;
    for (;;)
    {
        Began = GetTickCount64();
        if (Began - Looked >= LIGHTS_LOOK_MS)
        {
            Looked = Began;
            Hidden = Lights->Ready && IsDesktopHidden(Lights->hwnd);
        }
        /* The picture of a drag or of a selection frame lies on the desktop while a button is down */
        if (Lights->Ready && ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000))
        {
            if (!Down)
                FollowPointer(Lights, Time, TRUE);
            Down = TRUE;
            if (WaitForSingleObject(Lights->Stop, LIGHTS_FRAME_MS) != WAIT_TIMEOUT)
                break;
            continue;
        }
        Down = FALSE;
        if (Hidden)
        {
            if (WaitForSingleObject(Lights->Stop, LIGHTS_PAUSE_MS) != WAIT_TIMEOUT)
                break;
            continue;
        }

        FollowPointer(Lights, Time, FALSE);
        View.Time = Time;
        Lights->Fx.Render(View, Lights->Bits[0]);
        Lights->Fx.RenderMark(View, (int)(94 * Lights->Scale), Lights->Bits[0]);
        if (!PostMessageW(Lights->hwnd, WM_DESKTOPLIGHTS_FRAME, 0, (LPARAM)Lights) ||
            WaitForMultipleObjects(_countof(Events), Events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
            break;
        if (!Lights->Moving)
        {
            WaitForSingleObject(Lights->Stop, INFINITE);
            break;
        }

        /* At most a third of one processor, and less when the whole system is busy */
        Now = GetTickCount64();
        Pause = (UINT)max((Now - Began) * 2, (ULONGLONG)LIGHTS_FRAME_MS - min(Now - Began, (ULONGLONG)LIGHTS_FRAME_MS - 10));
        if (Now - Loaded >= LIGHTS_LOAD_MS)
        {
            ULARGE_INTEGER i, k, u;

            if (GetSystemTimes((FILETIME *)&i, (FILETIME *)&k, (FILETIME *)&u))
            {
                ULONGLONG All = k.QuadPart + u.QuadPart - Total, Free = i.QuadPart - Idle;

                if (Loaded && All)
                {
                    if (Free * 100 / All < 30)
                        Load = min(Load + 1, 6u);
                    else if (Free * 100 / All > 50 && Load > 1)
                        Load--;
                }
                Total = k.QuadPart + u.QuadPart;
                Idle = i.QuadPart;
            }
            Loaded = Now;
            if ((!Powered || Now - Powered >= LIGHTS_POWER_MS) && !InterlockedExchange(&g_AskingPower, 1))
            {
                Powered = Now;
                if (!QueueUserWorkItem(AskPower, NULL, WT_EXECUTELONGFUNCTION))
                    InterlockedExchange(&g_AskingPower, 0);
            }
            if (g_OnBattery)
                Load = max(Load, (UINT)(LIGHTS_BATTERY_MS / LIGHTS_FRAME_MS));
        }
        Pause = min(Pause * Load, (UINT)LIGHTS_MAX_MS);
        if (WaitForSingleObject(Lights->Stop, Pause) != WAIT_TIMEOUT)
            break;
        /* The clock of the lights stands still during a pause, so they go on where they stopped */
        Time += (unsigned)min(GetTickCount64() - Began, (ULONGLONG)LIGHTS_MAX_MS * 2);
    }
    return 0;
}

static void
FreeLights(DESKTOP_LIGHTS *Lights)
{
    for (UINT i = 0; i < _countof(Lights->Bitmaps); i++)
    {
        if (Lights->Bitmaps[i])
            DeleteObject(Lights->Bitmaps[i]);
    }
    if (Lights->Stop)
        CloseHandle(Lights->Stop);
    if (Lights->Shown)
        CloseHandle(Lights->Shown);
    delete Lights;
}

void
DesktopLightsStop()
{
    DESKTOP_LIGHTS *Lights = g_Lights;
    MSG msg;

    if (!Lights)
        return;
    g_Lights = NULL;
    SetEvent(Lights->Stop);
    WaitForSingleObject(Lights->Thread, INFINITE);
    CloseHandle(Lights->Thread);
    /* A frame of the ended thread must not be taken for one of the next */
    while (PeekMessageW(&msg, Lights->hwnd, WM_DESKTOPLIGHTS_FRAME, WM_DESKTOPLIGHTS_FRAME, PM_REMOVE))
        ;
    FreeLights(Lights);
}

static void
DesktopLightsStart(HWND hwndDesktop)
{
    MONITORINFO Info = { sizeof(Info) };
    BITMAPINFO Bitmap = {};
    DESKTOP_LIGHTS *Lights;
    BOOL Good;
    RECT rc;

    if (!GetClientRect(hwndDesktop, &rc) || rc.right < 320 || rc.bottom < 200)
        return;
    Lights = new(std::nothrow) DESKTOP_LIGHTS();
    if (!Lights)
        return;
    Lights->hwnd = hwndDesktop;
    Lights->Width = rc.right;
    Lights->Height = rc.bottom;
    Lights->Moving = LightsMayMove();
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, _countof(Lights->Wallpaper), Lights->Wallpaper, 0);

    GetMonitorInfoW(MonitorFromPoint(POINT(), MONITOR_DEFAULTTOPRIMARY), &Info);
    MapWindowPoints(NULL, hwndDesktop, (LPPOINT)&Info.rcMonitor, 2);
    Lights->CenterX = (Info.rcMonitor.left + Info.rcMonitor.right) / 2;
    Lights->CenterY = Info.rcMonitor.top + (Info.rcMonitor.bottom - Info.rcMonitor.top) * 46 / 100;
    Lights->Scale = max((Info.rcMonitor.bottom - Info.rcMonitor.top) / 1080.0f, 0.6f);

    Bitmap.bmiHeader.biSize = sizeof(Bitmap.bmiHeader);
    Bitmap.bmiHeader.biWidth = Lights->Width;
    Bitmap.bmiHeader.biHeight = -Lights->Height;
    Bitmap.bmiHeader.biPlanes = 1;
    Bitmap.bmiHeader.biBitCount = 32;
    Bitmap.bmiHeader.biCompression = BI_RGB;
    Good = Lights->Fx.Create(Lights->Width, Lights->Height, Lights->Scale);
    for (UINT i = 0; i < _countof(Lights->Bitmaps) && Good; i++)
    {
        Lights->Bitmaps[i] = CreateDIBSection(NULL, &Bitmap, DIB_RGB_COLORS, (PVOID *)&Lights->Bits[i], NULL, 0);
        Good = Lights->Bitmaps[i] != NULL;
    }
    Lights->Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    Lights->Shown = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (Good && Lights->Stop && Lights->Shown)
        Lights->Thread = CreateThread(NULL, 0, LightsThread, Lights, CREATE_SUSPENDED, NULL);
    if (!Lights->Thread)
    {
        FreeLights(Lights);
        return;
    }
    g_Lights = Lights;
    SetThreadPriority(Lights->Thread, THREAD_PRIORITY_BELOW_NORMAL);
    ResumeThread(Lights->Thread);
}

/* The theme, the size of the desktop or the animation setting may have changed */
void
DesktopLightsUpdate(HWND hwndDesktop, BOOL Restart)
{
    BOOL Wanted = DesktopLightsWanted(), Had = g_Lights != NULL;
    RECT rc;

    if (g_Lights && GetClientRect(hwndDesktop, &rc) &&
        (rc.right != g_Lights->Width || rc.bottom != g_Lights->Height || g_Lights->Moving != LightsMayMove()))
        Restart = TRUE;
    if (g_Lights && (Restart || !Wanted))
        DesktopLightsStop();
    if (!g_Lights && Wanted)
        DesktopLightsStart(hwndDesktop);
    if (Had && !g_Lights)
        RedrawWindow(hwndDesktop, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

/* Who chooses a picture wants to see it: the lights go out until a theme with lights is chosen again */
void
DesktopLightsWallpaperChanged(HWND hwndDesktop)
{
    WCHAR Path[MAX_PATH] = L"";
    DWORD Off = 0;

    if (!g_Lights)
        return;
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, _countof(Path), Path, 0);
    if (!lstrcmpiW(Path, g_Lights->Wallpaper))
        return;
    RegSetKeyValueW(HKEY_CURRENT_USER, LNT_THEME_KEY, LNT_THEME_VALUE_DESKTOPLIGHTS, REG_DWORD, &Off, sizeof(Off));
    DesktopLightsUpdate(hwndDesktop, FALSE);
}

/* Background for the windows of the desktop, FALSE when the wallpaper belongs there */
BOOL
DesktopLightsPaint(HWND hwndDesktop, HDC hdc)
{
    HWND hwnd = WindowFromDC(hdc);
    POINT pt = { 0, 0 };
    HGDIOBJ Old;
    HDC hdcMem;
    RECT rc;

    if (!g_Lights || !g_Lights->Ready || GetClipBox(hdc, &rc) == ERROR)
        return FALSE;
    if (hwnd && hwnd != hwndDesktop)
        MapWindowPoints(hwnd, hwndDesktop, &pt, 1);
    hdcMem = CreateCompatibleDC(hdc);
    if (!hdcMem)
        return FALSE;
    Old = SelectObject(hdcMem, g_Lights->Bitmaps[1]);
    BitBlt(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, hdcMem, rc.left + pt.x, rc.top + pt.y, SRCCOPY);
    SelectObject(hdcMem, Old);
    DeleteDC(hdcMem);
    return TRUE;
}

void
DesktopLightsPresent(HWND hwndView)
{
    DESKTOP_LIGHTS *Lights = g_Lights;
    HWND hwndList, hwndTarget;
    POINT pt = { 0, 0 };
    HGDIOBJ OldFrame, OldPicture;
    HDC hdc, hdcFrame, hdcPicture;
    HBITMAP Bitmap;
    UINT32 *Bits;
    RECT rc;

    /* Left over from before a restart */
    if (!Lights)
        return;
    Bitmap = Lights->Bitmaps[0];
    Bits = Lights->Bits[0];
    Lights->Bitmaps[0] = Lights->Bitmaps[1];
    Lights->Bits[0] = Lights->Bits[1];
    Lights->Bitmaps[1] = Bitmap;
    Lights->Bits[1] = Bits;
    Lights->Ready = TRUE;

    hwndList = hwndView ? FindWindowExW(hwndView, NULL, WC_LISTVIEWW, NULL) : NULL;
    if (hwndList && !IsWindowVisible(hwndList))
        hwndList = NULL;
    hwndTarget = hwndList ? hwndList : hwndView ? hwndView : Lights->hwnd;
    GetClientRect(hwndTarget, &rc);
    MapWindowPoints(hwndTarget, Lights->hwnd, &pt, 1);

    hdc = GetDC(hwndTarget);
    hdcFrame = CreateCompatibleDC(hdc);
    hdcPicture = CreateCompatibleDC(hdc);
    if (hdc && hdcFrame && hdcPicture)
    {
        OldFrame = SelectObject(hdcFrame, Lights->Bitmaps[1]);
        OldPicture = SelectObject(hdcPicture, Lights->Bitmaps[2]);
        if (hwndList)
        {
            BitBlt(hdcPicture, 0, 0, rc.right, rc.bottom, hdcFrame, pt.x, pt.y, SRCCOPY);
            SendMessageW(hwndList, WM_PRINTCLIENT, (WPARAM)hdcPicture, PRF_CLIENT);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcPicture, 0, 0, SRCCOPY);
        }
        else
        {
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcFrame, pt.x, pt.y, SRCCOPY);
        }
        GdiFlush();
        SelectObject(hdcFrame, OldFrame);
        SelectObject(hdcPicture, OldPicture);
    }
    if (hdcFrame)
        DeleteDC(hdcFrame);
    if (hdcPicture)
        DeleteDC(hdcPicture);
    if (hdc)
        ReleaseDC(hwndTarget, hdc);
    SetEvent(Lights->Shown);
}
