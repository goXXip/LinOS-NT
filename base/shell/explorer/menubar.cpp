/*
 * PROJECT:     LinOS NT Explorer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Menu bar at the top of the screen: the system menu, and the menus of the active program
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#include "precomp.h"
#include "menubar.h"

#include <powrprof.h>
#include <winver.h>
#include <strsafe.h>

#define MENUBAR_CLASS L"LinOSMenuBar"
#define MENUBAR_TIMER 1
#define MENUBAR_POLL_MS 200
#define MENUBAR_MAX_ITEMS 16
#define MENUBAR_BASE_ALPHA 40

enum
{
    CMD_ABOUT = 0x7000,
    CMD_SETTINGS,
    CMD_STORE,
    CMD_TASKMGR,
    CMD_SLEEP,
    CMD_RESTART,
    CMD_SHUTDOWN,
    CMD_LOCK,
    CMD_LOGOFF,
    CMD_HIDE,
    CMD_QUIT,
    CMD_CLOSE,
    CMD_MINIMIZE,
    CMD_ZOOM,
    CMD_HIDEALL,
    CMD_TASKVIEW,
    CMD_NEWFOLDERWINDOW,
    CMD_GOCOMPUTER,
    CMD_GODOCUMENTS,
    CMD_GODOWNLOADS,
    CMD_GODESKTOP,
    CMD_GOHOME
};

enum MENUBAR_KIND
{
    KindSystem,
    KindApplication,
    KindForeign,
    KindFile,
    KindGo,
    KindWindow
};

struct MENUBAR_ITEM
{
    MENUBAR_KIND Kind;
    UINT Index;
    WCHAR Text[64];
    RECT Rect;
};

static struct
{
    HWND hwnd;
    HWND Target;
    HMENU TargetMenu;
    INT TargetCount;
    BOOL Desktop;
    BOOL Folder;
    WCHAR Name[64];
    MENUBAR_ITEM Items[MENUBAR_MAX_ITEMS];
    UINT Count;
    INT Hot;
    INT Open;
    INT Next;
    BOOL Tracking;
    HHOOK Filter;
} g_Bar = { NULL };

static BOOL
Turkish(VOID)
{
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_TURKISH;
}

#define TR(TurkishText, EnglishText) (Turkish() ? TurkishText : EnglishText)

static INT
Sc(INT Value)
{
    return MulDiv(Value, GetDpiForWindow(g_Bar.hwnd), 96);
}

/*
 * Names for the programs of the system itself, whose files describe what they are
 * and not what the window is. A host without a name of its own goes by its title.
 */
static BOOL
SystemProgramName(HWND hwnd, PCWSTR File, PWSTR Name, UINT Length)
{
    static const struct { PCWSTR File, Turkish, English; } Names[] =
    {
        { L"conhost.exe", L"Terminal", L"Terminal" },
        { L"explorer.exe", L"Dosya Gezgini", L"File Explorer" },
        { L"SystemSettings.exe", L"Ayarlar", L"Settings" },
        { L"taskmgr.exe", L"Görev Yöneticisi", L"Task Manager" },
        { L"regedit.exe", L"Kayıt Defteri", L"Registry Editor" },
        { L"notepad.exe", L"Not Defteri", L"Notepad" },
        { L"calc.exe", L"Hesap Makinesi", L"Calculator" },
        { L"mspaint.exe", L"Paint", L"Paint" },
        { L"capture.exe", L"Ekran Yakalama", L"Capture" },
        { L"sudoku.exe", L"Sudoku", L"Sudoku" },
        { L"cleanmgr.exe", L"Disk Temizleme", L"Disk Cleanup" },
        { L"lntdrv.exe", L"Sürücü Yükleyici", L"Driver Installer" },
        { L"setup.exe", L"LinOS Kurulumu", L"LinOS Setup" },
        { L"libernt.exe", L"LinOS Kurulumu", L"LinOS Setup" },
        { L"oobe.exe", L"LinOS Kurulumu", L"LinOS Setup" },
        { L"lntupdate.exe", L"LinOS Update", L"LinOS Update" },
        { L"sndvol.exe", L"Ses Düzeyi", L"Volume Mixer" },
        { L"diskmgmt.exe", L"Disk Yönetimi", L"Disk Management" },
        { L"devmgmt.exe", L"Aygıt Yöneticisi", L"Device Manager" },
        { L"servman.exe", L"Hizmetler", L"Services" },
        { L"eventvwr.exe", L"Olay Görüntüleyicisi", L"Event Viewer" },
        { L"msconfig.exe", L"Sistem Yapılandırması", L"System Configuration" },
        { L"dfrgui.exe", L"Sürücüleri En İyi Duruma Getir", L"Optimize Drives" },
        { L"charmap.exe", L"Karakter Eşlem", L"Character Map" },
        { L"magnify.exe", L"Büyüteç", L"Magnifier" },
        { L"osk.exe", L"Ekran Klavyesi", L"On-Screen Keyboard" },
        { L"mstsc.exe", L"Uzak Masaüstü Bağlantısı", L"Remote Desktop Connection" },
        { L"camera.exe", L"Kamera", L"Camera" },
        { L"dxdiag.exe", L"DirectX Tanı Aracı", L"DirectX Diagnostic Tool" },
        { L"terminal.exe", L"Terminal", L"Terminal" },
        { L"rundll32.exe", NULL, NULL },
        { L"control.exe", NULL, NULL },
        { L"dllhost.exe", NULL, NULL },
        { L"mmc.exe", NULL, NULL },
        { L"ApplicationFrameHost.exe", NULL, NULL },
    };

    for (UINT i = 0; i < _countof(Names); i++)
    {
        if (_wcsicmp(File, Names[i].File))
            continue;
        if (Names[i].Turkish)
            return SUCCEEDED(StringCchCopyW(Name, Length, TR(Names[i].Turkish, Names[i].English)));
        return InternalGetWindowText(hwnd, Name, Length) > 0;
    }
    return FALSE;
}

static VOID
ProgramName(HWND hwnd, PWSTR Name, UINT Length)
{
    WCHAR Path[MAX_PATH] = L"", Block[64];
    DWORD ProcessId = 0, Size = _countof(Path), Handle;
    struct { WORD Language, CodePage; } *Translation;
    HANDLE Process;
    PVOID Data;
    PWSTR Text;
    UINT Chars;

    Name[0] = UNICODE_NULL;
    GetWindowThreadProcessId(hwnd, &ProcessId);
    Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId);
    if (!Process)
        return;
    if (!QueryFullProcessImageNameW(Process, 0, Path, &Size))
        Path[0] = UNICODE_NULL;
    CloseHandle(Process);
    if (!Path[0] || SystemProgramName(hwnd, PathFindFileNameW(Path), Name, Length))
        return;

    Size = GetFileVersionInfoSizeW(Path, &Handle);
    Data = Size ? HeapAlloc(GetProcessHeap(), 0, Size) : NULL;
    if (Data)
    {
        if (GetFileVersionInfoW(Path, 0, Size, Data) &&
            VerQueryValueW(Data, L"\\VarFileInfo\\Translation", (PVOID *)&Translation, &Chars) &&
            Chars >= sizeof(*Translation))
        {
            StringCchPrintfW(Block, _countof(Block), L"\\StringFileInfo\\%04x%04x\\FileDescription",
                             Translation->Language, Translation->CodePage);
            /* The compiler of .NET describes a program without a description as one blank */
            if (VerQueryValueW(Data, Block, (PVOID *)&Text, &Chars) && Chars > 1)
            {
                StringCchCopyW(Name, Length, Text);
                StrTrimW(Name, L" \t");
            }
        }
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if (!Name[0])
    {
        StringCchCopyW(Name, Length, PathFindFileNameW(Path));
        PathRemoveExtensionW(Name);
    }
}

static BOOL
IsShellWindow(HWND hwnd)
{
    static const PCWSTR Classes[] = { L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                                      SHELL_TRAY_PANEL_CLASS };
    WCHAR Class[64];

    if (!hwnd || !GetClassNameW(hwnd, Class, _countof(Class)))
        return TRUE;
    for (UINT i = 0; i < _countof(Classes); i++)
    {
        if (!_wcsicmp(Class, Classes[i]))
            return TRUE;
    }
    return FALSE;
}

static VOID
AddItem(MENUBAR_KIND Kind, UINT Index, PCWSTR Text)
{
    MENUBAR_ITEM *Item;
    PWSTR Out;

    if (g_Bar.Count >= MENUBAR_MAX_ITEMS)
        return;
    Item = &g_Bar.Items[g_Bar.Count++];
    ZeroMemory(Item, sizeof(*Item));
    Item->Kind = Kind;
    Item->Index = Index;

    /* Without the mark of the access key and what follows a tab */
    for (Out = Item->Text; *Text && *Text != L'\t' && Out < Item->Text + _countof(Item->Text) - 1; Text++)
    {
        if (*Text == L'&' && Text[1] != L'&')
            continue;
        if (*Text == L'&')
            Text++;
        *Out++ = *Text;
    }
    *Out = UNICODE_NULL;
}

static VOID
BuildItems(VOID)
{
    WCHAR Text[64];

    g_Bar.Count = 0;
    AddItem(KindSystem, 0, L"");
    AddItem(KindApplication, 0, g_Bar.Name);

    if (g_Bar.TargetMenu)
    {
        for (INT i = 0; i < g_Bar.TargetCount && g_Bar.Count < 11; i++)
        {
            MENUITEMINFOW Info = { sizeof(Info) };

            Info.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_STATE;
            Info.dwTypeData = Text;
            Info.cch = _countof(Text);
            Text[0] = UNICODE_NULL;
            if (GetMenuItemInfoW(g_Bar.TargetMenu, i, TRUE, &Info) && !(Info.fType & (MFT_OWNERDRAW | MFT_BITMAP)) &&
                Text[0] > L' ')
                AddItem(KindForeign, i, Text);
        }
    }
    else
    {
        AddItem(KindFile, 0, TR(L"Dosya", L"File"));
    }
    if (g_Bar.Desktop || g_Bar.Folder)
        AddItem(KindGo, 0, TR(L"Git", L"Go"));
    if (!g_Bar.Desktop)
        AddItem(KindWindow, 0, TR(L"Pencere", L"Window"));
}

static float
LogoCoverage(float X, float Y)
{
    /* The mark of LinOS: an L of two bars and a dot */
    if (X >= 0.20f && X <= 0.38f && Y >= 0.12f && Y <= 0.88f)
        return 1.0f;
    if (X >= 0.20f && X <= 0.74f && Y >= 0.70f && Y <= 0.88f)
        return 1.0f;
    X -= 0.72f;
    Y -= 0.28f;
    return X * X + Y * Y <= 0.13f * 0.13f ? 1.0f : 0.0f;
}

static HFONT
BarFont(BOOL Bold)
{
    NONCLIENTMETRICSW Metrics = { sizeof(Metrics) };

    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0))
        return NULL;
    Metrics.lfMenuFont.lfHeight = -Sc(13);
    Metrics.lfMenuFont.lfWeight = Bold ? FW_BOLD : FW_NORMAL;
    Metrics.lfMenuFont.lfQuality = ANTIALIASED_QUALITY;
    return CreateFontIndirectW(&Metrics.lfMenuFont);
}

static VOID
Render(VOID)
{
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER) } };
    RECT rc;
    INT Width, Height, X, Radius = Sc(6);
    ULONG *Bits = NULL, *Out;
    HFONT Fonts[2], OldFont;
    HGDIOBJ OldBitmap;
    HBITMAP Bitmap;
    HDC Dc;

    if (!g_Bar.hwnd || !GetClientRect(g_Bar.hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0)
        return;
    Width = rc.right;
    Height = rc.bottom;
    Dc = CreateCompatibleDC(NULL);
    Info.bmiHeader.biWidth = Width;
    Info.bmiHeader.biHeight = -Height;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    Bitmap = Dc ? CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, (PVOID *)&Bits, NULL, 0) : NULL;
    Out = (ULONG *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)Width * Height * sizeof(ULONG));
    if (!Bitmap || !Bits || !Out)
        goto Exit;

    ZeroMemory(Bits, (SIZE_T)Width * Height * sizeof(ULONG));
    OldBitmap = SelectObject(Dc, Bitmap);
    Fonts[0] = BarFont(FALSE);
    Fonts[1] = BarFont(TRUE);
    OldFont = (HFONT)GetCurrentObject(Dc, OBJ_FONT);
    SetBkMode(Dc, TRANSPARENT);
    SetTextColor(Dc, RGB(255, 255, 255));

    X = Sc(10);
    for (UINT i = 0; i < g_Bar.Count; i++)
    {
        MENUBAR_ITEM &Item = g_Bar.Items[i];
        SIZE Size = { Sc(16), 0 };

        if (Item.Kind != KindSystem)
        {
            if (Fonts[Item.Kind == KindApplication])
                SelectObject(Dc, Fonts[Item.Kind == KindApplication]);
            GetTextExtentPoint32W(Dc, Item.Text, lstrlenW(Item.Text), &Size);
        }
        SetRect(&Item.Rect, X, 0, X + Size.cx + 2 * Sc(10), Height);
        if (Item.Kind != KindSystem)
            DrawTextW(Dc, Item.Text, -1, &Item.Rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        X = Item.Rect.right;
    }
    GdiFlush();
    SelectObject(Dc, OldFont);

    for (INT y = 0; y < Height; y++)
    {
        for (INT x = 0; x < Width; x++)
        {
            ULONG Pixel = Bits[y * Width + x], Text = max(max(Pixel & 0xFF, (Pixel >> 8) & 0xFF), (Pixel >> 16) & 0xFF);
            ULONG Above = y ? Bits[(y - 1) * Width + x] & 0xFF : 0;
            /* Darker towards the edge of the screen, and under the text */
            ULONG Shade = MENUBAR_BASE_ALPHA + (Height - y) * 24 / Height + Above * 90 / 255;
            ULONG Fill = 0, Alpha;

            for (UINT i = 0; i < g_Bar.Count; i++)
            {
                const RECT &Rect = g_Bar.Items[i].Rect;

                if (g_Bar.Items[i].Kind == KindSystem)
                {
                    INT Size = Sc(16), Left = Rect.left + (Rect.right - Rect.left - Size) / 2, Top = (Height - Size) / 2;

                    if (x >= Left && x < Left + Size && y >= Top && y < Top + Size)
                    {
                        float Sum = 0;

                        for (INT s = 0; s < 16; s++)
                            Sum += LogoCoverage((x - Left + (s % 4 + 0.5f) / 4) / Size, (y - Top + (s / 4 + 0.5f) / 4) / Size);
                        Text = max(Text, (ULONG)(Sum * 255 / 16));
                    }
                }
                if ((INT)i == (g_Bar.Open >= 0 ? g_Bar.Open : g_Bar.Hot) && x >= Rect.left && x < Rect.right &&
                    y >= Sc(3) && y < Height - Sc(3))
                {
                    INT dx = max(0, max(Rect.left + Radius - x, x - (Rect.right - 1 - Radius)));
                    INT dy = max(0, max(Sc(3) + Radius - y, y - (Height - 1 - Sc(3) - Radius)));

                    if (dx * dx + dy * dy <= Radius * Radius)
                        Fill = g_Bar.Open >= 0 ? 70 : 45;
                }
            }

            /* White over a white film over the shade, premultiplied */
            Shade = min(Shade, 255UL);
            Alpha = Fill + Shade * (255 - Fill) / 255;
            Alpha = Text + Alpha * (255 - Text) / 255;
            Fill = Text + Fill * (255 - Text) / 255;
            Out[y * Width + x] = (Alpha << 24) | (Fill << 16) | (Fill << 8) | Fill;
        }
    }
    CopyMemory(Bits, Out, (SIZE_T)Width * Height * sizeof(ULONG));
    SelectObject(Dc, OldBitmap);
    for (HFONT Font : Fonts)
    {
        if (Font)
            DeleteObject(Font);
    }
    ShellPresentLayered(g_Bar.hwnd, Bitmap, Width, Height);

Exit:
    if (Out)
        HeapFree(GetProcessHeap(), 0, Out);
    if (Bitmap)
        DeleteObject(Bitmap);
    if (Dc)
        DeleteDC(Dc);
}

static VOID
FollowForeground(VOID)
{
    HWND hwnd = GetForegroundWindow(), Root;
    HMENU Menu = NULL;
    WCHAR Class[64], Name[64];
    BOOL Desktop, Folder = FALSE;
    INT Count = 0;
    RECT rc;

    if (g_Bar.Open >= 0 || hwnd == g_Bar.hwnd)
        return;
    /* A silent installer in the foreground without anything to see is not a program in use */
    if (hwnd && (!IsWindowVisible(hwnd) || !GetWindowRect(hwnd, &rc) || IsRectEmpty(&rc)))
        hwnd = NULL;
    Root = hwnd ? GetAncestor(hwnd, GA_ROOTOWNER) : NULL;
    if (Root)
        hwnd = Root;
    Desktop = IsShellWindow(hwnd);
    if (Desktop)
        hwnd = NULL;
    if (hwnd)
    {
        Menu = GetMenu(hwnd);
        Count = Menu ? GetMenuItemCount(Menu) : 0;
        if (Count <= 0)
            Menu = NULL;
    }
    if (g_Bar.Count && hwnd == g_Bar.Target && Menu == g_Bar.TargetMenu && Count == g_Bar.TargetCount &&
        Desktop == g_Bar.Desktop)
        return;

    if (Desktop)
    {
        StringCchCopyW(Name, _countof(Name), L"LinOS");
    }
    else if (GetClassNameW(hwnd, Class, _countof(Class)) &&
             (!_wcsicmp(Class, L"CabinetWClass") || !_wcsicmp(Class, L"ExploreWClass")))
    {
        Folder = TRUE;
        StringCchCopyW(Name, _countof(Name), TR(L"Dosya Gezgini", L"File Explorer"));
    }
    else
    {
        ProgramName(hwnd, Name, _countof(Name));
        if (!Name[0])
            GetWindowTextW(hwnd, Name, _countof(Name));
        if (lstrlenW(Name) > 34)
            StringCchCopyW(Name + 33, _countof(Name) - 33, L"\x2026");
    }

    g_Bar.Target = hwnd;
    g_Bar.TargetMenu = Menu;
    g_Bar.TargetCount = Count;
    g_Bar.Desktop = Desktop;
    g_Bar.Folder = Folder;
    StringCchCopyW(g_Bar.Name, _countof(g_Bar.Name), Name);
    BuildItems();
    Render();
}

static VOID
Start(PCWSTR File, PCWSTR Parameters = NULL)
{
    ShellExecuteW(NULL, NULL, File, Parameters, NULL, SW_SHOWNORMAL);
}

static VOID
OpenKnownFolder(REFKNOWNFOLDERID Id)
{
    PWSTR Path = NULL;

    if (SUCCEEDED(SHGetKnownFolderPath(Id, 0, NULL, &Path)))
        Start(Path);
    CoTaskMemFree(Path);
}

static VOID
RunCommand(UINT Command)
{
    HWND Target = IsWindow(g_Bar.Target) ? g_Bar.Target : NULL;

    switch (Command)
    {
        case CMD_ABOUT: Start(L"winver.exe"); break;
        case CMD_SETTINGS: Start(L"ms-settings:"); break;
        case CMD_STORE: Start(L"lntget.exe", L"gui"); break;
        case CMD_TASKMGR: Start(L"taskmgr.exe"); break;
        case CMD_SLEEP: SetSuspendState(FALSE, FALSE, FALSE); break;
        case CMD_LOCK: LockWorkStation(); break;
        case CMD_RESTART:
        case CMD_SHUTDOWN:
        case CMD_LOGOFF:
        {
            /* The dialog begins with the action that was used last: 1 signs out, 2 shuts down, 4 restarts */
            DWORD Action = Command == CMD_RESTART ? 4 : Command == CMD_SHUTDOWN ? 2 : 1;

            SHSetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer",
                        L"Shutdown Setting", REG_DWORD, &Action, sizeof(Action));
            ExitWindowsDialog(FindWindowW(L"Shell_TrayWnd", NULL));
            break;
        }
        case CMD_HIDE:
        case CMD_MINIMIZE:
            if (Target)
                PostMessageW(Target, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            break;
        case CMD_ZOOM:
            if (Target)
                PostMessageW(Target, WM_SYSCOMMAND, IsZoomed(Target) ? SC_RESTORE : SC_MAXIMIZE, 0);
            break;
        case CMD_CLOSE:
        case CMD_QUIT:
            if (Target)
                PostMessageW(Target, WM_SYSCOMMAND, SC_CLOSE, 0);
            break;
        case CMD_HIDEALL:
            PostMessageW(FindWindowW(L"Shell_TrayWnd", NULL), WM_COMMAND, 419, 0);
            break;
        case CMD_NEWFOLDERWINDOW: Start(L"explorer.exe"); break;
        case CMD_GOCOMPUTER: Start(L"explorer.exe", L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"); break;
        case CMD_GODOCUMENTS: OpenKnownFolder(FOLDERID_Documents); break;
        case CMD_GODOWNLOADS: OpenKnownFolder(FOLDERID_Downloads); break;
        case CMD_GODESKTOP: OpenKnownFolder(FOLDERID_Desktop); break;
        case CMD_GOHOME: OpenKnownFolder(FOLDERID_Profile); break;
    }
}

static VOID
Add(HMENU Menu, UINT Command, PCWSTR Text, BOOL Enabled = TRUE)
{
    AppendMenuW(Menu, MF_STRING | (Enabled ? 0 : MF_GRAYED), Command, Text);
}

static HMENU
BuildMenu(const MENUBAR_ITEM &Item)
{
    HMENU Menu = CreatePopupMenu();
    WCHAR Text[128];
    LONG Style = g_Bar.Target ? GetWindowLongW(g_Bar.Target, GWL_STYLE) : 0;

    if (!Menu)
        return NULL;
    switch (Item.Kind)
    {
        case KindSystem:
            Add(Menu, CMD_ABOUT, TR(L"LinOS Hakk\x0131nda", L"About LinOS"));
            AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
            Add(Menu, CMD_SETTINGS, TR(L"Sistem Ayarlar\x0131\x2026", L"System Settings\x2026"));
            Add(Menu, CMD_STORE, TR(L"Uygulama Ma\x011F" L"azas\x0131\x2026", L"App Store\x2026"));
            AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
            Add(Menu, CMD_TASKMGR, TR(L"G\x00F6rev Y\x00F6neticisi\x2026", L"Task Manager\x2026"));
            AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
            Add(Menu, CMD_SLEEP, TR(L"Uyku", L"Sleep"), IsPwrSuspendAllowed());
            Add(Menu, CMD_RESTART, TR(L"Yeniden Ba\x015Flat\x2026", L"Restart\x2026"));
            Add(Menu, CMD_SHUTDOWN, TR(L"Kapat\x2026", L"Shut Down\x2026"));
            AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
            Add(Menu, CMD_LOCK, TR(L"Ekran\x0131 Kilitle", L"Lock Screen"));
            Add(Menu, CMD_LOGOFF, TR(L"Oturumu Kapat\x2026", L"Log Out\x2026"));
            break;
        case KindApplication:
            if (g_Bar.Desktop)
            {
                Add(Menu, CMD_ABOUT, TR(L"LinOS Hakk\x0131nda", L"About LinOS"));
                Add(Menu, CMD_HIDEALL, TR(L"T\x00FCm Pencereleri Gizle", L"Hide All Windows"));
                break;
            }
            StringCchPrintfW(Text, _countof(Text), TR(L"%s \x00F6\x011F" L"esini Gizle", L"Hide %s"), g_Bar.Name);
            if (Turkish())
                StringCchCopyW(Text, _countof(Text), L"Gizle");
            Add(Menu, CMD_HIDE, Text, (Style & WS_MINIMIZEBOX) != 0);
            Add(Menu, CMD_HIDEALL, TR(L"T\x00FCm\x00FCn\x00FC Gizle", L"Hide All"));
            AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
            StringCchPrintfW(Text, _countof(Text), TR(L"\x00C7\x0131k: %s\tAlt+F4", L"Quit %s\tAlt+F4"), g_Bar.Name);
            Add(Menu, CMD_QUIT, Text);
            break;
        case KindFile:
            Add(Menu, CMD_NEWFOLDERWINDOW, TR(L"Yeni Gezgin Penceresi\tWin+E", L"New Explorer Window\tWin+E"));
            if (!g_Bar.Desktop)
            {
                AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
                Add(Menu, CMD_CLOSE, TR(L"Pencereyi Kapat\tAlt+F4", L"Close Window\tAlt+F4"));
            }
            break;
        case KindGo:
            Add(Menu, CMD_GOCOMPUTER, TR(L"Bilgisayar\x0131m", L"Computer"));
            Add(Menu, CMD_GOHOME, TR(L"Ki\x015Fisel Klas\x00F6r", L"Home"));
            AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
            Add(Menu, CMD_GODESKTOP, TR(L"Masa\x00FCst\x00FC", L"Desktop"));
            Add(Menu, CMD_GODOCUMENTS, TR(L"Belgeler", L"Documents"));
            Add(Menu, CMD_GODOWNLOADS, TR(L"\x0130ndirilenler", L"Downloads"));
            break;
        case KindWindow:
            Add(Menu, CMD_MINIMIZE, TR(L"K\x00FC\x00E7\x00FClt", L"Minimize"), (Style & WS_MINIMIZEBOX) != 0);
            Add(Menu, CMD_ZOOM, g_Bar.Target && IsZoomed(g_Bar.Target) ? TR(L"Eski Boyut", L"Restore") : TR(L"B\x00FCy\x00FCt", L"Zoom"),
                (Style & WS_MAXIMIZEBOX) != 0);
            AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
            Add(Menu, CMD_CLOSE, TR(L"Pencereyi Kapat\tAlt+F4", L"Close Window\tAlt+F4"));
            break;
        default:
            break;
    }
    return Menu;
}

static INT
ItemAt(POINT Screen)
{
    ScreenToClient(g_Bar.hwnd, &Screen);
    for (UINT i = 0; i < g_Bar.Count; i++)
    {
        if (PtInRect(&g_Bar.Items[i].Rect, Screen))
            return (INT)i;
    }
    return -1;
}

/* An open menu follows the pointer to the next title */
static LRESULT CALLBACK
MenuFilter(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == MSGF_MENU && ((MSG *)lParam)->message == WM_MOUSEMOVE)
    {
        POINT Point;
        INT Item;

        GetCursorPos(&Point);
        Item = ItemAt(Point);
        if (Item >= 0 && Item != g_Bar.Open)
        {
            g_Bar.Next = Item;
            EndMenu();
        }
    }
    return CallNextHookEx(g_Bar.Filter, Code, wParam, lParam);
}

static VOID
OpenItem(INT Index)
{
    HWND Target = g_Bar.Target;

    if (g_Bar.Open >= 0)
        return;
    SetForegroundWindow(g_Bar.hwnd);
    g_Bar.Filter = SetWindowsHookExW(WH_MSGFILTER, MenuFilter, NULL, GetCurrentThreadId());
    while (Index >= 0 && Index < (INT)g_Bar.Count)
    {
        const MENUBAR_ITEM Item = g_Bar.Items[Index];
        POINT Point = { Item.Rect.left, Item.Rect.bottom };
        HMENU Menu = NULL, Own = NULL;
        UINT Command = 0;

        g_Bar.Open = Index;
        g_Bar.Next = -1;
        Render();
        ClientToScreen(g_Bar.hwnd, &Point);
        if (Item.Kind == KindForeign)
        {
            Menu = IsWindow(Target) ? GetSubMenu(g_Bar.TargetMenu, Item.Index) : NULL;
            if (!Menu)
                Command = GetMenuItemID(g_Bar.TargetMenu, Item.Index);
        }
        else
        {
            Menu = Own = BuildMenu(Item);
        }
        if (Menu)
        {
            Command = TrackPopupMenuEx(Menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, Point.x, Point.y + Sc(2),
                                       g_Bar.hwnd, NULL);
        }
        g_Bar.Open = -1;
        if (Command && Command != (UINT)-1 && g_Bar.Next < 0)
        {
            if (Target && IsWindow(Target))
                SetForegroundWindow(Target);
            if (Item.Kind == KindForeign)
                PostMessageW(Target, WM_COMMAND, Command, 0);
            else
                RunCommand(Command);
            Target = NULL;
        }
        if (Own)
            DestroyMenu(Own);
        Index = g_Bar.Next;
    }
    if (g_Bar.Filter)
        UnhookWindowsHookEx(g_Bar.Filter);
    g_Bar.Filter = NULL;
    if (Target && IsWindow(Target) && GetForegroundWindow() == g_Bar.hwnd)
        SetForegroundWindow(Target);
    g_Bar.Hot = -1;
    Render();
}

static LRESULT CALLBACK
BarProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_TIMER:
            FollowForeground();
            return 0;

        case WM_MOUSEMOVE:
        {
            POINT Point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            INT Item;

            if (!g_Bar.Tracking)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hwnd, 0 };

                g_Bar.Tracking = TrackMouseEvent(&Track);
            }
            ClientToScreen(hwnd, &Point);
            Item = ItemAt(Point);
            if (Item != g_Bar.Hot)
            {
                g_Bar.Hot = Item;
                Render();
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g_Bar.Tracking = FALSE;
            g_Bar.Hot = -1;
            Render();
            return 0;

        case WM_LBUTTONDOWN:
        {
            POINT Point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            INT Item;

            ClientToScreen(hwnd, &Point);
            Item = ItemAt(Point);
            if (Item >= 0)
                OpenItem(Item);
            return 0;
        }

        /* The program fills in its own menus */
        case WM_INITMENUPOPUP:
        case WM_UNINITMENUPOPUP:
            if (g_Bar.Open >= 0 && g_Bar.Items[g_Bar.Open].Kind == KindForeign && IsWindow(g_Bar.Target))
            {
                DWORD_PTR Result;

                SendMessageTimeoutW(g_Bar.Target, uMsg, wParam, lParam, SMTO_ABORTIFHUNG, 500, &Result);
                return 0;
            }
            break;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_CLOSE:
            return 0;

        case WM_SIZE:
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case WM_DWMCOMPOSITIONCHANGED:
        case WM_DPICHANGED:
            if (g_Bar.Count)
            {
                BuildItems();
                Render();
            }
            break;

        case WM_DESTROY:
            KillTimer(hwnd, MENUBAR_TIMER);
            break;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

HWND
ShellMenuBarShow(HWND hwndTray, const RECT *Bounds)
{
    static ATOM Class;

    if (!Class)
    {
        WNDCLASSEXW wc = { sizeof(wc) };

        wc.lpfnWndProc = BarProc;
        wc.hInstance = hExplorerInstance;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = MENUBAR_CLASS;
        Class = RegisterClassExW(&wc);
    }
    if (!g_Bar.hwnd)
    {
        g_Bar.Hot = g_Bar.Open = g_Bar.Next = -1;
        g_Bar.Count = 0;
        g_Bar.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE, MENUBAR_CLASS,
                                     L"", WS_POPUP, Bounds->left, Bounds->top, Bounds->right - Bounds->left,
                                     Bounds->bottom - Bounds->top, hwndTray, NULL, hExplorerInstance, NULL);
        if (!g_Bar.hwnd)
            return NULL;
        SetTimer(g_Bar.hwnd, MENUBAR_TIMER, MENUBAR_POLL_MS, NULL);
        FollowForeground();
    }
    SetWindowPos(g_Bar.hwnd, NULL, Bounds->left, Bounds->top, Bounds->right - Bounds->left, Bounds->bottom - Bounds->top,
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
    Render();
    return g_Bar.hwnd;
}

VOID
ShellMenuBarHide(VOID)
{
    if (g_Bar.hwnd)
        DestroyWindow(g_Bar.hwnd);
    g_Bar.hwnd = NULL;
    g_Bar.Count = 0;
}

BOOL
ShellMenuBarHoldsTray(VOID)
{
    const SHELL_THEME_ENGINE *Engine = ShellThemeEngine();
    LNT_PANEL_LAYOUT Tray;
    UINT Panel;

    return Engine && ShellTrayPanelSplit() &&
           Engine->ActiveWidgetPanel(L"org.kde.plasma.systemtray", &Tray, &Panel) == S_OK && Tray.Location == LntPanelTop;
}

VOID
ShellMenuBarPaintWallpaper(HDC hdc, const RECT *prc)
{
    INT Width = prc->right - prc->left, Height = prc->bottom - prc->top;
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER) } };
    BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    ULONG *Bits = NULL;
    HBITMAP Bitmap;
    HGDIOBJ OldBitmap;
    HDC Dc;

    if (Width <= 0 || Height <= 0 || !PaintDesktop(hdc))
        return;
    Dc = CreateCompatibleDC(hdc);
    Info.bmiHeader.biWidth = 1;
    Info.bmiHeader.biHeight = -Height;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    Bitmap = Dc ? CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, (PVOID *)&Bits, NULL, 0) : NULL;
    if (Bitmap && Bits)
    {
        for (INT y = 0; y < Height; y++)
            Bits[y] = (ULONG)(MENUBAR_BASE_ALPHA + (Height - y) * 24 / Height) << 24;
        OldBitmap = SelectObject(Dc, Bitmap);
        GdiAlphaBlend(hdc, prc->left, prc->top, Width, Height, Dc, 0, 0, 1, Height, Blend);
        SelectObject(Dc, OldBitmap);
    }
    if (Bitmap)
        DeleteObject(Bitmap);
    if (Dc)
        DeleteDC(Dc);
}
