/*
 * PROJECT:     LinOS NT
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Dialogs on the moving lights of LinOS: background, text, buttons and progress bars
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 *
 * GlowOpen() takes over the drawing of a dialog and of the child dialogs in it. The dialog keeps its controls and its
 * procedure; the controls are only painted differently. Everything is freed with the window.
 */

#pragma once

#include <windows.h>
#include <commctrl.h>
#include <new>
#include <libernt/logonfx.h>

#define GLOW_SUBCLASS   0x474C4F57
#define GLOW_TIMER      0x474C
#define GLOW_FRAME_MS   40
#define GLOW_MAX_MS     300

struct GlowLayout
{
    int MarkX, MarkY, MarkSize;     /* the logo and the ring around it */
    int BrightEnd, DimStart;        /* the lights fade between these two, so that text can be read */
    bool Vertical;                  /* the bright part is at the top, not at the left */
};

struct GlowWindow
{
    HWND Top;
    LogonFx Fx;
    LogonFxView View;
    GlowLayout Layout;
    HBITMAP Bitmap;
    HDC Dc;
    HGDIOBJ OldBitmap;
    HBRUSH Field;
    UINT32 *Bits;
    int Width, Height, Dpi;
    ULONGLONG Start;
    bool Moving, Working;
};

#define GLOW_TEXT       RGB(244, 241, 255)
#define GLOW_FIELD      RGB(24, 19, 50)

/* A picture to draw a control in before it goes to the screen */
struct GlowCanvas
{
    HDC Dc = NULL;
    HBITMAP Bitmap = NULL;
    HGDIOBJ Old = NULL;
    UINT32 *Bits = NULL;
    int Width = 0, Height = 0;

    bool Create(HDC Target, int NewWidth, int NewHeight)
    {
        BITMAPINFO Info = {};

        if (NewWidth <= 0 || NewHeight <= 0)
            return false;
        Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
        Info.bmiHeader.biWidth = Width = NewWidth;
        Info.bmiHeader.biHeight = -(Height = NewHeight);
        Info.bmiHeader.biPlanes = 1;
        Info.bmiHeader.biBitCount = 32;
        Bitmap = CreateDIBSection(Target, &Info, DIB_RGB_COLORS, (PVOID *)&Bits, NULL, 0);
        Dc = Bitmap ? CreateCompatibleDC(Target) : NULL;
        if (!Dc)
            return false;
        Old = SelectObject(Dc, Bitmap);
        return true;
    }

    ~GlowCanvas()
    {
        if (Dc)
        {
            SelectObject(Dc, Old);
            DeleteDC(Dc);
        }
        if (Bitmap)
            DeleteObject(Bitmap);
    }

    void Blend(int x, int y, const float *Color, float Cover)
    {
        if (x < 0 || y < 0 || x >= Width || y >= Height || Cover <= 0.0f)
            return;
        if (Cover > 1.0f)
            Cover = 1.0f;
        UINT32 &Pixel = Bits[(size_t)y * Width + x];
        float r = (Pixel >> 16) & 0xFF, g = (Pixel >> 8) & 0xFF, b = Pixel & 0xFF;

        r += (Color[0] - r) * Cover;
        g += (Color[1] - g) * Cover;
        b += (Color[2] - b) * Cover;
        Pixel = 0xFF000000 | ((UINT32)r << 16) | ((UINT32)g << 8) | (UINT32)b;
    }
};

/* Distance from the edge of a box with round corners, negative inside */
static inline float
GlowEdge(float x, float y, float Left, float Top, float Right, float Bottom, float Round)
{
    float dx = fabsf(x - (Left + Right) / 2) - (Right - Left) / 2 + Round;
    float dy = fabsf(y - (Top + Bottom) / 2) - (Bottom - Top) / 2 + Round;
    float ox = dx > 0 ? dx : 0, oy = dy > 0 ? dy : 0, Inner = dx > dy ? dx : dy;

    return sqrtf(ox * ox + oy * oy) + (Inner < 0 ? Inner : 0) - Round;
}

static inline float
GlowCover(float Distance)
{
    return Distance <= -0.5f ? 1.0f : Distance >= 0.5f ? 0.0f : 0.5f - Distance;
}

/* The colors of the boot screen: cyan, blue, violet, pink */
static inline void
GlowGradient(float At, float *Color)
{
    static const float Stops[4][3] = { { 45, 212, 255 }, { 92, 108, 255 }, { 168, 85, 247 }, { 255, 110, 190 } };
    int i, c;

    At = At < 0 ? 0 : At > 1 ? 3 : At * 3;
    i = At >= 3 ? 2 : (int)At;
    for (c = 0; c < 3; c++)
        Color[c] = Stops[i][c] + (Stops[i + 1][c] - Stops[i][c]) * (At - i);
}

static inline bool
GlowIsClass(HWND hwnd, PCWSTR Class)
{
    WCHAR Name[32];

    return GetClassNameW(hwnd, Name, ARRAYSIZE(Name)) && !lstrcmpiW(Name, Class);
}

static inline bool
GlowIsPushButton(HWND hwnd)
{
    LONG Type = GetWindowLongW(hwnd, GWL_STYLE) & BS_TYPEMASK;

    return GlowIsClass(hwnd, WC_BUTTONW) && (Type == BS_PUSHBUTTON || Type == BS_DEFPUSHBUTTON);
}

static inline bool
GlowIsText(HWND hwnd)
{
    LONG Type = GetWindowLongW(hwnd, GWL_STYLE) & SS_TYPEMASK;

    return GlowIsClass(hwnd, WC_STATICW) &&
           (Type == SS_LEFT || Type == SS_CENTER || Type == SS_RIGHT || Type == SS_LEFTNOWORDWRAP ||
            Type == SS_ETCHEDHORZ || Type == SS_ICON);
}

static inline void
GlowPaintBack(GlowWindow *Glow, HWND hwnd, HDC hdc)
{
    POINT Origin = {};
    RECT rc;

    GetClientRect(hwnd, &rc);
    MapWindowPoints(hwnd, Glow->Top, &Origin, 1);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, Glow->Dc, Origin.x, Origin.y, SRCCOPY);
}

static inline void
GlowRender(GlowWindow *Glow)
{
    const GlowLayout &L = Glow->Layout;
    const int Dim = 74;         /* of 256; what is left of the lights under text */
    int x, y, Factor = 256;

    GdiFlush();
    Glow->View.Time = (unsigned)(GetTickCount64() - Glow->Start);
    Glow->View.Power += ((Glow->Working ? 1.0f : 0.0f) - Glow->View.Power) * 0.06f;
    Glow->Fx.Render(Glow->View, Glow->Bits);
    if (L.MarkSize)
        Glow->Fx.RenderMark(Glow->View, L.MarkSize, Glow->Bits);
    for (y = 0; y < Glow->Height; y++)
    {
        UINT32 *Row = Glow->Bits + (size_t)y * Glow->Width;

        for (x = 0; x < Glow->Width; x++)
        {
            if (!L.Vertical || !x)
            {
                const int At = L.Vertical ? y : x;

                Factor = At <= L.BrightEnd ? 256 : At >= L.DimStart ? Dim :
                         256 - (256 - Dim) * (At - L.BrightEnd) / (L.DimStart - L.BrightEnd);
            }
            /* What the lights lose, a night blue gets */
            const UINT32 Pixel = Row[x], Rest = 256 - Factor;
            const UINT32 Even = (((Pixel & 0x00FF00FF) * Factor + 0x0015002E * Rest) >> 8) & 0x00FF00FF;
            const UINT32 Odd = (((Pixel & 0x0000FF00) * Factor + 0x00001000 * Rest) >> 8) & 0x0000FF00;

            Row[x] = 0xFF000000 | Even | Odd;
        }
    }
}

static inline void
GlowPaintProgress(GlowWindow *Glow, HWND hwnd, GlowCanvas &Canvas)
{
    const float Scale = Glow->Dpi / 96.0f, Seconds = Glow->View.Time / 1000.0f;
    const float Tall = Canvas.Height < 9.0f * Scale ? (float)Canvas.Height : 9.0f * Scale, Top = (Canvas.Height - Tall) / 2, Bottom = Top + Tall;
    const float Wide = (float)Canvas.Width, Round = Tall / 2;
    const bool Marquee = (GetWindowLongW(hwnd, GWL_STYLE) & PBS_MARQUEE) != 0;
    static const float White[3] = { 255, 255, 255 };
    PBRANGE Range = {};
    float Left = 0, Right;
    int x, y;

    if (Marquee)
    {
        const float Turn = Seconds / 1.7f - floorf(Seconds / 1.7f), Part = Wide * 0.34f;

        Left = -Part + (Wide + Part) * Turn;
        Right = Left + Part;
    }
    else
    {
        const int Position = (int)SendMessageW(hwnd, PBM_GETPOS, 0, 0);

        SendMessageW(hwnd, PBM_GETRANGE, TRUE, (LPARAM)&Range);
        Right = Range.iHigh > Range.iLow ? Wide * (Position - Range.iLow) / (Range.iHigh - Range.iLow) : 0;
        if (Right > 0 && Right < Tall)
            Right = Tall;
    }
    /* The highlight runs over the filled part and beyond, so it comes back after a pause */
    const float Shine = -40 * Scale + (Wide + 220 * Scale) * (Seconds / 2.4f - floorf(Seconds / 2.4f));

    for (y = 0; y < Canvas.Height; y++)
    {
        for (x = 0; x < Canvas.Width; x++)
        {
            const float px = x + 0.5f, py = y + 0.5f;
            const float Track = GlowCover(GlowEdge(px, py, 0, Top, Wide, Bottom, Round));
            float Color[3], Fill, Light;
            int c;

            Canvas.Blend(x, y, White, Track * 0.13f);
            if (Right <= Left)
                continue;
            GlowGradient(Marquee ? (px - Left) / (Right - Left) : px / Wide, Color);
            Fill = GlowCover(GlowEdge(px, py, Left, Top, Right, Bottom, Round)) * (Marquee ? Track : 1.0f);
            Light = (px - Shine) / (26 * Scale);
            Light = 0.55f * expf(-Light * Light) + 0.22f * (1.0f - (py - Top) / Tall);
            for (c = 0; c < 3; c++)
                Color[c] += (255 - Color[c]) * (Light < 0 ? 0 : Light);
            Canvas.Blend(x, y, Color, Fill);
            if (!Marquee)
            {
                /* The end of the bar glows */
                const float dx = (px - (Right - Round)) / (13 * Scale), dy = (py - (Top + Bottom) / 2) / (7 * Scale);

                Canvas.Blend(x, y, White, (0.62f + 0.2f * sinf(Seconds * 4)) * expf(-(dx * dx + dy * dy)));
            }
        }
    }
}

static inline void
GlowPaintButton(GlowWindow *Glow, HWND hwnd, GlowCanvas &Canvas)
{
    const float Scale = Glow->Dpi / 96.0f, Seconds = Glow->View.Time / 1000.0f;
    const LRESULT State = SendMessageW(hwnd, BM_GETSTATE, 0, 0);
    const bool Enabled = IsWindowEnabled(hwnd) != FALSE, Pressed = (State & BST_PUSHED) != 0;
    const bool Default = (GetWindowLongW(hwnd, GWL_STYLE) & BS_TYPEMASK) == BS_DEFPUSHBUTTON && Enabled;
    const bool Hot = GetPropW(hwnd, L"LinOS.GlowHot") != NULL && Enabled, Focus = GetFocus() == hwnd;
    const float Wide = (float)Canvas.Width, Tall = (float)Canvas.Height;
    const float Round = Tall / 2 < 12 * Scale ? Tall / 2 : 12 * Scale;
    const float Line = Focus ? 1.6f * Scale : 1.0f * Scale;
    static const float White[3] = { 255, 255, 255 };
    WCHAR Text[128];
    RECT rc = { 0, 0, Canvas.Width, Canvas.Height };
    HGDIOBJ OldFont;
    int x, y, c;

    for (y = 0; y < Canvas.Height; y++)
    {
        for (x = 0; x < Canvas.Width; x++)
        {
            const float Edge = GlowEdge(x + 0.5f, y + 0.5f, 0.5f, 0.5f, Wide - 0.5f, Tall - 0.5f, Round);
            const float Fill = GlowCover(Edge), Border = Fill - GlowCover(Edge + Line);
            float Color[3];

            if (Fill <= 0)
                continue;
            /* The colors drift slowly along the edge */
            GlowGradient(0.5f + 0.5f * sinf((x / Wide) * 2.6f - 1.3f + 0.35f * sinf(Seconds * 0.9f)), Color);
            if (Default)
            {
                for (c = 0; c < 3; c++)
                {
                    Color[c] *= 0.84f;
                    Color[c] += (255 - Color[c]) * (Hot ? 0.16f : 0.0f);
                    if (Pressed)
                        Color[c] *= 0.78f;
                }
                Canvas.Blend(x, y, Color, Fill);
                Canvas.Blend(x, y, White, Fill * 0.16f * (1.0f - y / Tall));
                Canvas.Blend(x, y, White, Border * (Focus ? 0.75f : 0.35f));
            }
            else
            {
                Canvas.Blend(x, y, White, Fill * (!Enabled ? 0.04f : Pressed ? 0.06f : Hot ? 0.20f : 0.10f));
                Canvas.Blend(x, y, Hot || Focus ? Color : White, Border * (!Enabled ? 0.10f : Hot || Focus ? 1.0f : 0.26f));
            }
        }
    }
    GetWindowTextW(hwnd, Text, ARRAYSIZE(Text));
    OldFont = SelectObject(Canvas.Dc, (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0));
    SetBkMode(Canvas.Dc, TRANSPARENT);
    SetTextColor(Canvas.Dc, Enabled ? RGB(255, 255, 255) : RGB(128, 122, 156));
    DrawTextW(Canvas.Dc, Text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE |
              ((SendMessageW(hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEACCEL) ? DT_HIDEPREFIX : 0));
    SelectObject(Canvas.Dc, OldFont);
}

static inline void
GlowPaintText(GlowWindow *Glow, HWND hwnd, GlowCanvas &Canvas)
{
    const LONG Style = GetWindowLongW(hwnd, GWL_STYLE);
    const LONG Type = Style & SS_TYPEMASK;
    const int Length = GetWindowTextLengthW(hwnd);
    RECT rc = { 0, 0, Canvas.Width, Canvas.Height };
    UINT Format = DT_EXPANDTABS;
    HGDIOBJ OldFont;
    PWSTR Text;
    int x;

    if (Type == SS_ETCHEDHORZ)
    {
        for (x = 0; x < Canvas.Width; x++)
        {
            const float At = (x + 0.5f) / Canvas.Width;
            float Color[3];

            GlowGradient(At, Color);
            Canvas.Blend(x, 0, Color, 0.75f * sinf(At * 3.14159f));
        }
        return;
    }
    if (Type == SS_ICON)
    {
        HICON Icon = (HICON)SendMessageW(hwnd, STM_GETICON, 0, 0);

        if (Icon)
            DrawIconEx(Canvas.Dc, 0, 0, Icon, 0, 0, 0, NULL, DI_NORMAL | DI_DEFAULTSIZE);
        return;
    }
    if (Length <= 0 || !(Text = new(std::nothrow) WCHAR[Length + 1]))
        return;
    GetWindowTextW(hwnd, Text, Length + 1);
    Format |= Type == SS_CENTER ? DT_CENTER : Type == SS_RIGHT ? DT_RIGHT : DT_LEFT;
    if (Style & SS_NOPREFIX)
        Format |= DT_NOPREFIX;
    if (Style & SS_CENTERIMAGE)
        Format |= DT_VCENTER | DT_SINGLELINE;
    else if ((Style & SS_ELLIPSISMASK) || Type == SS_LEFTNOWORDWRAP)
        Format |= DT_SINGLELINE | ((Style & SS_ELLIPSISMASK) ? DT_END_ELLIPSIS : 0);
    else
        Format |= DT_WORDBREAK;
    if (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_RTLREADING)
        Format |= DT_RTLREADING;
    OldFont = SelectObject(Canvas.Dc, (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0));
    SetBkMode(Canvas.Dc, TRANSPARENT);
    SetTextColor(Canvas.Dc, IsWindowEnabled(hwnd) ? GLOW_TEXT : RGB(140, 134, 168));
    DrawTextW(Canvas.Dc, Text, Length, &rc, Format);
    SelectObject(Canvas.Dc, OldFont);
    delete[] Text;
}

static inline void
GlowPaintControl(GlowWindow *Glow, HWND hwnd, HDC hdc)
{
    GlowCanvas Canvas;
    RECT rc;

    GetClientRect(hwnd, &rc);
    if (!Canvas.Create(hdc, rc.right, rc.bottom))
        return;
    GlowPaintBack(Glow, hwnd, Canvas.Dc);
    GdiFlush();
    if (GlowIsClass(hwnd, PROGRESS_CLASSW))
        GlowPaintProgress(Glow, hwnd, Canvas);
    else if (GlowIsClass(hwnd, WC_BUTTONW))
        GlowPaintButton(Glow, hwnd, Canvas);
    else
        GlowPaintText(Glow, hwnd, Canvas);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, Canvas.Dc, 0, 0, SRCCOPY);
}

static inline LRESULT CALLBACK
GlowControlProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR Id, DWORD_PTR Context)
{
    GlowWindow *Glow = (GlowWindow *)Context;
    LRESULT Result;
    PAINTSTRUCT ps;
    HDC hdc;

    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        case WM_PRINTCLIENT:
            hdc = wParam ? (HDC)wParam : BeginPaint(hwnd, &ps);
            GlowPaintControl(Glow, hwnd, hdc);
            if (!wParam)
                EndPaint(hwnd, &ps);
            return 0;

        case WM_NCPAINT:
            /* No frame around a progress bar */
            if (GlowIsClass(hwnd, PROGRESS_CLASSW))
                return 0;
            break;

        case WM_SETTEXT:
            /* The class would draw the text at once in its own way */
            Result = DefWindowProcW(hwnd, uMsg, wParam, lParam);
            InvalidateRect(hwnd, NULL, FALSE);
            return Result;

        case WM_MOUSEMOVE:
            if (GlowIsClass(hwnd, WC_BUTTONW) && !GetPropW(hwnd, L"LinOS.GlowHot"))
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hwnd, 0 };

                SetPropW(hwnd, L"LinOS.GlowHot", (HANDLE)1);
                TrackMouseEvent(&Track);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            break;

        case WM_MOUSELEAVE:
            RemovePropW(hwnd, L"LinOS.GlowHot");
            InvalidateRect(hwnd, NULL, FALSE);
            break;

        case WM_ENABLE:
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_UPDATEUISTATE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case BM_SETSTATE:
        case BM_SETSTYLE:
            Result = DefSubclassProc(hwnd, uMsg, wParam, lParam);
            if (IsWindow(hwnd))
                RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
            return Result;

        case WM_NCDESTROY:
            RemovePropW(hwnd, L"LinOS.GlowHot");
            RemoveWindowSubclass(hwnd, GlowControlProc, Id);
            break;
    }
    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

static inline LRESULT CALLBACK
GlowDialogProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR Id, DWORD_PTR Context);

static inline void
GlowFree(GlowWindow *Glow)
{
    if (Glow->Dc)
    {
        SelectObject(Glow->Dc, Glow->OldBitmap);
        DeleteDC(Glow->Dc);
    }
    if (Glow->Bitmap)
        DeleteObject(Glow->Bitmap);
    if (Glow->Field)
        DeleteObject(Glow->Field);
    delete Glow;
}

static inline BOOL CALLBACK
GlowFindProgress(HWND hwnd, LPARAM lParam)
{
    if (IsWindowVisible(hwnd) && GlowIsClass(hwnd, PROGRESS_CLASSW))
        *(bool *)lParam = true;
    return TRUE;
}

static inline void
GlowShow(GlowWindow *Glow, HWND hwnd)
{
    HDC hdc = GetDC(hwnd);
    HWND Child;

    if (hdc)
    {
        GlowPaintBack(Glow, hwnd, hdc);
        ReleaseDC(hwnd, hdc);
    }
    for (Child = GetWindow(hwnd, GW_CHILD); Child; Child = GetWindow(Child, GW_HWNDNEXT))
    {
        DWORD_PTR Context;

        if (!IsWindowVisible(Child))
            continue;
        if (GetWindowSubclass(Child, GlowDialogProc, GLOW_SUBCLASS, &Context))
        {
            GlowShow(Glow, Child);
        }
        else if (GetWindowSubclass(Child, GlowControlProc, GLOW_SUBCLASS, &Context) && (hdc = GetDC(Child)) != NULL)
        {
            GlowPaintControl(Glow, Child, hdc);
            ReleaseDC(Child, hdc);
        }
    }
}

/* Draws the next picture; returns the milliseconds until the one after it */
static inline UINT
GlowStep(GlowWindow *Glow)
{
    ULONGLONG Began = GetTickCount64(), Took;
    bool Working = false;

    if (IsIconic(Glow->Top) || !IsWindowVisible(Glow->Top))
        return GLOW_MAX_MS;
    EnumChildWindows(Glow->Top, GlowFindProgress, (LPARAM)&Working);
    Glow->Working = Working;
    GlowRender(Glow);
    GlowShow(Glow, Glow->Top);
    GdiFlush();
    /* The work goes first: at most a quarter of one processor */
    Took = (GetTickCount64() - Began) * 3;
    return Took < GLOW_FRAME_MS ? GLOW_FRAME_MS : Took > GLOW_MAX_MS ? GLOW_MAX_MS : (UINT)Took;
}

static inline LRESULT CALLBACK
GlowDialogProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR Id, DWORD_PTR Context)
{
    GlowWindow *Glow = (GlowWindow *)Context;
    PAINTSTRUCT ps;
    LRESULT Result;

    switch (uMsg)
    {
        case WM_ERASEBKGND:
            GlowPaintBack(Glow, hwnd, (HDC)wParam);
            return TRUE;

        case WM_PAINT:
            BeginPaint(hwnd, &ps);
            GlowPaintBack(Glow, hwnd, ps.hdc);
            EndPaint(hwnd, &ps);
            return 0;

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORDLG:
            SetTextColor((HDC)wParam, GLOW_TEXT);
            SetBkColor((HDC)wParam, GLOW_FIELD);
            return (LRESULT)Glow->Field;

        case WM_TIMER:
            if (hwnd == Glow->Top && wParam == GLOW_TIMER)
            {
                SetTimer(hwnd, GLOW_TIMER, GlowStep(Glow), NULL);
                return 0;
            }
            break;

        case WM_LBUTTONDOWN:
            if (Glow->Moving)
            {
                POINT Point = { (SHORT)LOWORD(lParam), (SHORT)HIWORD(lParam) };

                MapWindowPoints(hwnd, Glow->Top, &Point, 1);
                Glow->Fx.Ripple(Point.x, Point.y, (unsigned)(GetTickCount64() - Glow->Start));
            }
            break;

        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, GlowDialogProc, Id);
            Result = DefSubclassProc(hwnd, uMsg, wParam, lParam);
            if (hwnd == Glow->Top)
                GlowFree(Glow);
            return Result;
    }
    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

static inline void
GlowAdopt(GlowWindow *Glow, HWND hwnd)
{
    HWND Child;

    SetWindowLongPtrW(hwnd, GWL_STYLE, GetWindowLongPtrW(hwnd, GWL_STYLE) | WS_CLIPCHILDREN);
    SetWindowSubclass(hwnd, GlowDialogProc, GLOW_SUBCLASS, (DWORD_PTR)Glow);
    for (Child = GetWindow(hwnd, GW_CHILD); Child; Child = GetWindow(Child, GW_HWNDNEXT))
    {
        if (GlowIsClass(Child, L"#32770"))
        {
            GlowAdopt(Glow, Child);
        }
        else if (GlowIsPushButton(Child) || GlowIsText(Child) || GlowIsClass(Child, PROGRESS_CLASSW))
        {
            SetWindowSubclass(Child, GlowControlProc, GLOW_SUBCLASS, (DWORD_PTR)Glow);
            if (GlowIsClass(Child, PROGRESS_CLASSW))
                SetWindowPos(Child, NULL, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            if (GlowIsText(Child) && (GetWindowLongW(Child, GWL_STYLE) & SS_TYPEMASK) == SS_ETCHEDHORZ)
            {
                RECT rc;

                /* The class makes such a line of its frame alone; without it there is room to paint */
                GetWindowRect(Child, &rc);
                SetWindowLongW(Child, GWL_EXSTYLE, GetWindowLongW(Child, GWL_EXSTYLE) & ~WS_EX_STATICEDGE);
                SetWindowPos(Child, NULL, 0, 0, rc.right - rc.left, 1,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            }
        }
    }
}

/* Call it at the end of WM_INITDIALOG, when every control is there. The dialog keeps its look when this fails */
static inline BOOL
GlowOpen(HWND hwnd, const GlowLayout &Layout)
{
    GlowWindow *Glow = new(std::nothrow) GlowWindow();
    BOOL Animations = TRUE;
    BITMAPINFO Info = {};
    float Scale;
    HDC hdc;
    RECT rc;

    if (!Glow)
        return FALSE;
    GetClientRect(hwnd, &rc);
    Glow->Top = hwnd;
    Glow->Layout = Layout;
    Glow->Width = rc.right;
    Glow->Height = rc.bottom;
    hdc = GetDC(hwnd);
    Glow->Dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc)
        ReleaseDC(hwnd, hdc);
    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = rc.right;
    Info.bmiHeader.biHeight = -rc.bottom;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    Glow->Bitmap = CreateDIBSection(NULL, &Info, DIB_RGB_COLORS, (PVOID *)&Glow->Bits, NULL, 0);
    if (Glow->Bitmap && (Glow->Dc = CreateCompatibleDC(NULL)) != NULL)
        Glow->OldBitmap = SelectObject(Glow->Dc, Glow->Bitmap);
    Glow->Field = CreateSolidBrush(GLOW_FIELD);
    Scale = rc.bottom / 720.0f;
    if (!Glow->Dc || !Glow->Field || !Glow->Fx.Create(rc.right, rc.bottom, Scale < 0.55f ? 0.55f : Scale))
    {
        GlowFree(Glow);
        return FALSE;
    }
    Glow->View.CenterX = Layout.MarkX;
    Glow->View.CenterY = Layout.MarkY;
    Glow->View.Radius = Layout.MarkSize;
    Glow->Start = GetTickCount64() - 20000;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &Animations, 0);
    Glow->Moving = Animations && !GetSystemMetrics(SM_REMOTESESSION);
    GlowRender(Glow);
    GlowAdopt(Glow, hwnd);
    if (Glow->Moving)
        SetTimer(hwnd, GLOW_TIMER, GLOW_FRAME_MS, NULL);
    return TRUE;
}
