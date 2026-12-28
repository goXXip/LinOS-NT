/*
 * PROJECT:     LiberNT Explorer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Quick Link menu of the Start button
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "precomp.h"
#include "quicklinks.h"

struct QUICK_LINK_ITEM
{
    QUICK_LINK Link;
    UINT Text;
};

static const QUICK_LINK_ITEM QuickLinkTools[] =
{
    { QuickLinkInstalledApps, IDS_QL_INSTALLED_APPS },
    { QuickLinkPowerOptions, IDS_QL_POWER_OPTIONS },
    { QuickLinkEventViewer, IDS_QL_EVENT_VIEWER },
    { QuickLinkSystem, IDS_QL_SYSTEM },
    { QuickLinkDeviceManager, IDS_QL_DEVICE_MANAGER },
    { QuickLinkNetworkConnections, IDS_QL_NETWORK_CONNECTIONS },
    { QuickLinkDiskManagement, IDS_QL_DISK_MANAGEMENT },
    { QuickLinkComputerManagement, IDS_QL_COMPUTER_MANAGEMENT },
    { QuickLinkTerminal, IDS_QL_TERMINAL },
    { QuickLinkTerminalAdmin, IDS_QL_TERMINAL_ADMIN },
};

static const QUICK_LINK_ITEM QuickLinkShell[] =
{
    { QuickLinkTaskManager, IDS_QL_TASK_MANAGER },
    { QuickLinkSettings, IDS_QL_SETTINGS },
    { QuickLinkFileExplorer, IDS_QL_FILE_EXPLORER },
    { QuickLinkSearch, IDS_QL_SEARCH },
    { QuickLinkRun, IDS_QL_RUN },
};

static BOOL
QuickLinkAppend(HMENU hMenu, UINT uFlags, UINT_PTR Id, UINT Text)
{
    WCHAR szText[128];

    if (!LoadStringW(hExplorerInstance, Text, szText, _countof(szText)))
        return FALSE;
    return AppendMenuW(hMenu, uFlags, Id, szText);
}

static BOOL
QuickLinkAppendItems(HMENU hMenu, const QUICK_LINK_ITEM *Items, SIZE_T Count)
{
    for (SIZE_T i = 0; i < Count; ++i)
    {
        if (!QuickLinkAppend(hMenu, MF_STRING, Items[i].Link, Items[i].Text))
            return FALSE;
    }
    return TRUE;
}

static HMENU
QuickLinkPowerMenu(VOID)
{
    HMENU hMenu = CreatePopupMenu();
    BOOL bOk;

    if (!hMenu)
        return NULL;

    bOk = QuickLinkAppend(hMenu, MF_STRING, QuickLinkSignOut, IDS_QL_SIGN_OUT);
    if (bOk && StartMenu2_IsPowerCommandAllowed(SM2F_SLEEP))
        bOk = QuickLinkAppend(hMenu, MF_STRING, QuickLinkSleep, IDS_QL_SLEEP);
    if (bOk && StartMenu2_IsPowerCommandAllowed(SM2F_HIBERNATE))
        bOk = QuickLinkAppend(hMenu, MF_STRING, QuickLinkHibernate, IDS_QL_HIBERNATE);
    if (bOk)
        bOk = QuickLinkAppend(hMenu, MF_STRING, QuickLinkShutDown, IDS_QL_SHUT_DOWN);
    if (bOk)
        bOk = QuickLinkAppend(hMenu, MF_STRING, QuickLinkRestart, IDS_QL_RESTART);
    if (!bOk)
    {
        DestroyMenu(hMenu);
        return NULL;
    }
    return hMenu;
}

/* Heights of the dock; its icons and with them its width follow. 0 is the size of the theme */
static const struct
{
    ULONG Height;
    PCWSTR Turkish;
    PCWSTR English;
} DockSizes[] =
{
    { 34, L"\x00C7ok k\x00FC\x00E7\x00FCk", L"Very small" },
    { 42, L"K\x00FC\x00E7\x00FCk", L"Small" },
    { 50, L"Orta", L"Medium" },
    { 60, L"B\x00FCy\x00FCk", L"Large" },
    { 76, L"\x00C7ok b\x00FCy\x00FCk", L"Very large" },
    { 0, L"Teman\x0131n boyutu", L"Size of the theme" },
};

/* The menu takes the ids from uFirst on, DOCK_SIZE_COUNT of them; it is added at the end of hMenu */
BOOL
DockSize_AppendMenu(IN HMENU hMenu, IN UINT uFirst)
{
    BOOL bTurkish = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_TURKISH;
    LNT_PANEL_LAYOUT Layout;
    ULONG Current;
    HMENU hSizes;

    C_ASSERT(_countof(DockSizes) == DOCK_SIZE_COUNT);

    if (!ShellActiveDock(&Layout))
        return FALSE;
    hSizes = CreatePopupMenu();
    if (!hSizes)
        return FALSE;
    Current = (ULONG)ShellThemeOption(LntOptionPanelHeight, 0);
    for (UINT i = 0; i < _countof(DockSizes); i++)
    {
        AppendMenuW(hSizes, MF_STRING | (DockSizes[i].Height == Current ? MF_CHECKED : 0), uFirst + i,
                    bTurkish ? DockSizes[i].Turkish : DockSizes[i].English);
    }
    if (!AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hSizes, bTurkish ? L"Dock boyutu" : L"Dock size"))
    {
        DestroyMenu(hSizes);
        return FALSE;
    }
    return TRUE;
}

VOID
DockSize_Apply(IN UINT uIndex)
{
    typedef HRESULT (WINAPI *PFN_SET_OPTION)(LNT_THEME_OPTION, ULONG);
    typedef HRESULT (WINAPI *PFN_CLEAR_OPTION)(LNT_THEME_OPTION);
    HMODULE Engine = GetModuleHandleW(L"lnttheme.dll");
    PFN_CLEAR_OPTION Clear;
    PFN_SET_OPTION Set;

    if (!Engine || uIndex >= _countof(DockSizes))
        return;
    Set = (PFN_SET_OPTION)GetProcAddress(Engine, "LntThemeSetOption");
    Clear = (PFN_CLEAR_OPTION)GetProcAddress(Engine, "LntThemeClearOption");
    if (DockSizes[uIndex].Height && Set)
        Set(LntOptionPanelHeight, DockSizes[uIndex].Height);
    else if (!DockSizes[uIndex].Height && Clear)
        Clear(LntOptionPanelHeight);
}

static HMENU
QuickLinkMenu(VOID)
{
    HMENU hMenu = CreatePopupMenu();
    HMENU hPower;

    if (!hMenu)
        return NULL;

    if (!QuickLinkAppendItems(hMenu, QuickLinkTools, _countof(QuickLinkTools)) ||
        !AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL) ||
        !QuickLinkAppendItems(hMenu, QuickLinkShell, _countof(QuickLinkShell)) ||
        !AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL))
    {
        DestroyMenu(hMenu);
        return NULL;
    }

    hPower = QuickLinkPowerMenu();
    if (!hPower)
    {
        DestroyMenu(hMenu);
        return NULL;
    }
    if (!QuickLinkAppend(hMenu, MF_POPUP, (UINT_PTR)hPower, IDS_QL_POWER))
    {
        DestroyMenu(hPower);
        DestroyMenu(hMenu);
        return NULL;
    }
    DockSize_AppendMenu(hMenu, QuickLinkDockSize);
    if (!QuickLinkAppend(hMenu, MF_STRING, QuickLinkDesktop, IDS_QL_DESKTOP))
    {
        DestroyMenu(hMenu);
        return NULL;
    }
    return hMenu;
}

QUICK_LINK
QuickLinks_Track(IN HWND hwndOwner, IN const RECT *prcStart, IN const POINT *ppt OPTIONAL, IN UINT uEdge)
{
    TPMPARAMS Params = { sizeof(Params) };
    UINT uFlags = TPM_RETURNCMD | TPM_RIGHTBUTTON;
    HMENU hMenu;
    POINT pt;
    UINT Id;

    ASSERT(IsWindow(hwndOwner));
    ASSERT(prcStart != NULL);

    hMenu = QuickLinkMenu();
    if (!hMenu)
        return QuickLinkNone;

    Params.rcExclude = *prcStart;
    if (ppt)
    {
        pt = *ppt;
        uFlags |= TPM_LEFTALIGN | TPM_BOTTOMALIGN;
    }
    else
    {
        switch (uEdge)
        {
        case ABE_TOP:
            pt.x = (prcStart->left + prcStart->right) / 2;
            pt.y = prcStart->bottom;
            uFlags |= TPM_CENTERALIGN | TPM_TOPALIGN | TPM_VERTICAL;
            break;
        case ABE_LEFT:
            pt.x = prcStart->right;
            pt.y = prcStart->top;
            uFlags |= TPM_LEFTALIGN | TPM_TOPALIGN;
            break;
        case ABE_RIGHT:
            pt.x = prcStart->left;
            pt.y = prcStart->top;
            uFlags |= TPM_RIGHTALIGN | TPM_TOPALIGN;
            break;
        default:
            pt.x = (prcStart->left + prcStart->right) / 2;
            pt.y = prcStart->top;
            uFlags |= TPM_CENTERALIGN | TPM_BOTTOMALIGN | TPM_VERTICAL;
            break;
        }
    }

    SetForegroundWindow(hwndOwner);
    if (!ppt)
        PostMessageW(hwndOwner, WM_KEYDOWN, VK_DOWN, 0);
    Id = (UINT)TrackPopupMenuEx(hMenu, uFlags, pt.x, pt.y, hwndOwner, ppt ? NULL : &Params);
    PostMessageW(hwndOwner, WM_NULL, 0, 0);
    DestroyMenu(hMenu);

    ASSERT(Id < QuickLinkDockSize + DOCK_SIZE_COUNT);
    if (Id >= QuickLinkDockSize)
    {
        DockSize_Apply(Id - QuickLinkDockSize);
        return QuickLinkNone;
    }
    return (QUICK_LINK)Id;
}

static VOID
QuickLinkOpen(HWND hwndOwner, PCWSTR pszVerb, PCWSTR pszFile)
{
    ShellExecuteW(hwndOwner, pszVerb, pszFile, NULL, NULL, SW_SHOWNORMAL);
}

static VOID
QuickLinkOpenSystem(HWND hwndOwner, PCWSTR pszVerb, PCWSTR pszFile)
{
    WCHAR szPath[MAX_PATH];

    if (!GetSystemDirectoryW(szPath, _countof(szPath)) || !PathAppendW(szPath, pszFile))
        return;
    QuickLinkOpen(hwndOwner, pszVerb, szPath);
}

BOOL
QuickLinks_Run(IN HWND hwndOwner, IN QUICK_LINK Link)
{
    switch (Link)
    {
    case QuickLinkInstalledApps:
        QuickLinkOpen(hwndOwner, NULL, L"ms-settings:appsfeatures");
        return TRUE;
    case QuickLinkPowerOptions:
        QuickLinkOpen(hwndOwner, NULL, L"ms-settings:powersleep");
        return TRUE;
    case QuickLinkEventViewer:
        QuickLinkOpenSystem(hwndOwner, NULL, L"eventvwr.msc");
        return TRUE;
    case QuickLinkSystem:
        QuickLinkOpen(hwndOwner, NULL, L"ms-settings:about");
        return TRUE;
    case QuickLinkDeviceManager:
        QuickLinkOpenSystem(hwndOwner, NULL, L"devmgmt.msc");
        return TRUE;
    case QuickLinkNetworkConnections:
        QuickLinkOpen(hwndOwner, NULL, L"ms-settings:network");
        return TRUE;
    case QuickLinkDiskManagement:
        QuickLinkOpenSystem(hwndOwner, NULL, L"diskmgmt.msc");
        return TRUE;
    case QuickLinkComputerManagement:
        QuickLinkOpenSystem(hwndOwner, NULL, L"compmgmt.msc");
        return TRUE;
    case QuickLinkTerminal:
        QuickLinkOpenSystem(hwndOwner, NULL, L"terminal.exe");
        return TRUE;
    case QuickLinkTerminalAdmin:
        QuickLinkOpenSystem(hwndOwner, L"runas", L"terminal.exe");
        return TRUE;
    case QuickLinkSettings:
        QuickLinkOpen(hwndOwner, NULL, L"ms-settings:");
        return TRUE;
    case QuickLinkSignOut:
        StartMenu2_DoPowerCommand(hwndOwner, SM2F_LOGOFF);
        return TRUE;
    case QuickLinkSleep:
        StartMenu2_DoPowerCommand(hwndOwner, SM2F_SLEEP);
        return TRUE;
    case QuickLinkHibernate:
        StartMenu2_DoPowerCommand(hwndOwner, SM2F_HIBERNATE);
        return TRUE;
    case QuickLinkShutDown:
        StartMenu2_DoPowerCommand(hwndOwner, SM2F_SHUTDOWN);
        return TRUE;
    case QuickLinkRestart:
        StartMenu2_DoPowerCommand(hwndOwner, SM2F_RESTART);
        return TRUE;
    default:
        return FALSE;
    }
}
