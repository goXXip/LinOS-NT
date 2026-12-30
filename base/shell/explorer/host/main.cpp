/*
 * PROJECT:     LiberNT Explorer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Explorer process entry: runs the shell, or opens a folder window when a shell already runs
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "precomp.h"
#include <browseui_undoc.h>

#define WINLOGON_KEY L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon"

HINSTANCE hExplorerInstance;
HANDLE hProcessHeap;
HKEY hkExplorer;

static CComModule ExplorerModule;
static CAtlWinModule ExplorerWinModule;

BEGIN_OBJECT_MAP(ExplorerObjects)
END_OBJECT_MAP()

static IShellWindows *g_pShellWindows = NULL;
static DWORD g_dwShellWindowsCookie = 0;

class CShellWindowsClassFactory : public IClassFactory
{
public:
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory))
        {
            *ppv = static_cast<IClassFactory *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    STDMETHOD_(ULONG, AddRef)() override
    {
        return 2;
    }

    STDMETHOD_(ULONG, Release)() override
    {
        return 1;
    }

    STDMETHOD(CreateInstance)(IUnknown *pUnkOuter, REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        *ppv = NULL;
        if (pUnkOuter)
            return CLASS_E_NOAGGREGATION;
        if (!g_pShellWindows)
            return E_UNEXPECTED;
        return g_pShellWindows->QueryInterface(riid, ppv);
    }

    STDMETHOD(LockServer)(BOOL fLock) override
    {
        return S_OK;
    }
};

static CShellWindowsClassFactory g_ShellWindowsClassFactory;

static VOID
RegisterShellWindows(VOID)
{
    typedef HRESULT (WINAPI *PFN_DLLGETCLASSOBJECT)(REFCLSID, REFIID, LPVOID *);
    HMODULE hShell32 = GetModuleHandleW(L"shell32.dll");
    PFN_DLLGETCLASSOBJECT pfnGetClassObject =
        hShell32 ? (PFN_DLLGETCLASSOBJECT)GetProcAddress(hShell32, "DllGetClassObject") : NULL;
    CComPtr<IClassFactory> pFactory;

    if (!pfnGetClassObject ||
        FAILED(pfnGetClassObject(CLSID_ShellWindows, IID_PPV_ARG(IClassFactory, &pFactory))) ||
        FAILED(pFactory->CreateInstance(NULL, IID_PPV_ARG(IShellWindows, &g_pShellWindows))))
    {
        return;
    }

    if (FAILED(CoRegisterClassObject(CLSID_ShellWindows, &g_ShellWindowsClassFactory, CLSCTX_LOCAL_SERVER,
                                     REGCLS_MULTIPLEUSE, &g_dwShellWindowsCookie)))
    {
        g_pShellWindows->Release();
        g_pShellWindows = NULL;
        g_dwShellWindowsCookie = 0;
    }
}

static VOID
RevokeShellWindows(VOID)
{
    if (g_dwShellWindowsCookie)
    {
        CoRevokeClassObject(g_dwShellWindowsCookie);
        g_dwShellWindowsCookie = 0;
    }
    if (g_pShellWindows)
    {
        g_pShellWindows->Release();
        g_pShellWindows = NULL;
    }
}

static BOOL
ReadShellSetting(HKEY Root, LPWSTR Shell, DWORD Size)
{
    return RegGetValueW(Root, WINLOGON_KEY, L"Shell", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, Shell, &Size) ==
           ERROR_SUCCESS;
}

static BOOL
IsConfiguredShell(VOID)
{
    WCHAR Shell[MAX_PATH], Self[MAX_PATH];
    LPWSTR ShellName, SelfName;
    DWORD Length;

    if (!ReadShellSetting(HKEY_CURRENT_USER, Shell, sizeof(Shell)) &&
        !ReadShellSetting(HKEY_LOCAL_MACHINE, Shell, sizeof(Shell)))
    {
        return TRUE;
    }
    PathRemoveArgsW(Shell);
    PathUnquoteSpacesW(Shell);
    Length = GetModuleFileNameW(NULL, Self, _countof(Self));
    if (Length == 0 || Length >= _countof(Self))
        return TRUE;
    ShellName = PathFindFileNameW(Shell);
    SelfName = PathFindFileNameW(Self);
    PathRemoveExtensionW(ShellName);
    PathRemoveExtensionW(SelfName);
    return !lstrcmpiW(ShellName, SelfName);
}

static VOID
SignalShellReady(VOID)
{
    static const LPCWSTR Names[] = { L"msgina: ShellReadyEvent", L"Global\\msgina: ShellReadyEvent" };
    HANDLE Event;
    UINT Index;

    for (Index = 0; Index < _countof(Names); Index++)
    {
        Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, Names[Index]);
        if (Event)
        {
            SetEvent(Event);
            CloseHandle(Event);
            return;
        }
    }
}

static BOOL
HideMinimizedWindows(MINIMIZEDMETRICS *Saved)
{
    MINIMIZEDMETRICS Metrics = { sizeof(Metrics) };

    if (!SystemParametersInfoW(SPI_GETMINIMIZEDMETRICS, sizeof(Metrics), &Metrics, 0))
        return FALSE;
    *Saved = Metrics;
    Metrics.iArrange |= ARW_HIDE;
    return SystemParametersInfoW(SPI_SETMINIMIZEDMETRICS, sizeof(Metrics), &Metrics, 0);
}

#define DEFAULT_THEME L"org.linos.cam"

/* A new user starts with the theme of LinOS; whatever is chosen later stays */
static VOID
ApplyDefaultTheme(VOID)
{
    typedef HRESULT (WINAPI *PFN_APPLY_GLOBAL_THEME)(PCWSTR);
    DWORD Applied = 0, Size = sizeof(Applied);
    PFN_APPLY_GLOBAL_THEME Apply;
    HMODULE Engine;

    if (RegGetValueW(HKEY_CURRENT_USER, LNT_THEME_KEY, L"LinOSThemeApplied", RRF_RT_REG_DWORD, NULL, &Applied,
                     &Size) == ERROR_SUCCESS)
        return;
    Engine = LoadLibraryW(L"lnttheme.dll");
    Apply = Engine ? (PFN_APPLY_GLOBAL_THEME)GetProcAddress(Engine, "LntThemeApplyGlobalTheme") : NULL;
    if (!Apply || FAILED(Apply(DEFAULT_THEME)))
        return;
    Applied = 1;
    RegSetKeyValueW(HKEY_CURRENT_USER, LNT_THEME_KEY, L"LinOSThemeApplied", REG_DWORD, &Applied, sizeof(Applied));
}

/* Every user finds the programs of LinOS in the dock, once; what is unpinned later stays away */
static VOID
PinDefaultPrograms(VOID)
{
    static const PCWSTR Programs[] =
    {
        L"%ProgramFiles%\\LinIRC\\linirc.exe", L"%ProgramFiles%\\LinSSH\\linssh.exe",
        L"%ProgramFiles%\\LinDisk\\lindisk.exe", L"%ProgramFiles%\\LinSurf\\linsurf.exe"
    };
    CAtlArray<TASKBAR_PIN_ORDER> Order, Saved;
    DWORD Done = 0, Size = sizeof(Done);
    TASKBAR_PIN_ORDER Entry;
    WCHAR Path[MAX_PATH];
    CStringW Target;

    if (RegGetValueW(HKEY_CURRENT_USER, LNT_THEME_KEY, L"LinOSDockPinned", RRF_RT_REG_DWORD, NULL, &Done,
                     &Size) == ERROR_SUCCESS)
        return;
    for (UINT i = 0; i < _countof(Programs); i++)
    {
        if (ExpandEnvironmentStringsW(Programs[i], Path, _countof(Path)) && TaskbarPin_IsPinnable(Path, &Target) &&
            SUCCEEDED(TaskbarPin_Create(Path)) &&
            SUCCEEDED(StringCchCopyW(Entry.szTarget, _countof(Entry.szTarget), Target)))
        {
            Order.Add(Entry);
        }
    }
    /* What the user pinned before follows */
    TaskbarPin_LoadOrder(Saved);
    for (SIZE_T i = 0; i < Saved.GetCount(); i++)
    {
        SIZE_T j = 0;

        while (j < Order.GetCount() && lstrcmpiW(Order[j].szTarget, Saved[i].szTarget))
            j++;
        if (j == Order.GetCount())
            Order.Add(Saved[i]);
    }
    if (Order.GetCount())
        TaskbarPin_SaveOrder(Order);
    Done = 1;
    RegSetKeyValueW(HKEY_CURRENT_USER, LNT_THEME_KEY, L"LinOSDockPinned", REG_DWORD, &Done, sizeof(Done));
}

/* What services.exe has to tell about a driver that it or the kernel turned off, once per start and session */
static VOID
ShowDriverNotice(VOID)
{
    WCHAR Text[1024];
    DWORD Size = sizeof(Text);
    HANDLE Shown;

    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\BootRecovery\\Notice", L"Text",
                     RRF_RT_REG_SZ, NULL, Text, &Size) != ERROR_SUCCESS)
    {
        return;
    }
    /* Never closed: a second shell process in the session finds it */
    Shown = CreateEventW(NULL, TRUE, FALSE, L"Local\\LinOSDriverNotice");
    if (Shown && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(Shown);
        return;
    }
    MessageBoxW(NULL, Text, L"LinOS", MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
}

/* Looks for missing drivers and a graphics driver; ends at once when this PC lacks none */
static VOID
StartDriverSetup(VOID)
{
    WCHAR Command[MAX_PATH + 16];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    UINT Length = GetSystemDirectoryW(Command, MAX_PATH);

    if (!Length || Length >= MAX_PATH || FAILED(StringCchCatW(Command, _countof(Command), L"\\lntdrv.exe /auto")))
        return;
    if (CreateProcessW(NULL, Command, NULL, NULL, FALSE, BELOW_NORMAL_PRIORITY_CLASS, NULL, NULL, &Startup, &Info))
    {
        CloseHandle(Info.hThread);
        CloseHandle(Info.hProcess);
    }
}

/* services.exe turns a new display driver off again unless somebody says that its picture is fine */
static DWORD WINAPI
ConfirmDisplayThread(LPVOID Parameter)
{
    BOOL Turkish = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_TURKISH;
    WCHAR Service[64], Text[512];
    DWORD Size = sizeof(Service);
    HANDLE Event;
    int Answer;

    UNREFERENCED_PARAMETER(Parameter);

    /* Let the desktop draw itself first */
    Sleep(5000);
    ShowDriverNotice();
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\BootRecovery", L"ConfirmDisplay",
                     RRF_RT_REG_SZ, NULL, Service, &Size) != ERROR_SUCCESS)
    {
        StartDriverSetup();
        return 0;
    }
    Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"Global\\LinOSDisplayAsked");
    if (!Event)
        return 0;
    SetEvent(Event);
    CloseHandle(Event);

    StringCchPrintfW(Text, _countof(Text),
                     Turkish ? L"Yeni ekran s\x00FCr\x00FC" L"c\x00FCs\x00FC ilk kez \x00E7" L"al\x0131\x015F\x0131yor: %s\n\n"
                               L"G\x00F6r\x00FCnt\x00FC d\x00FCzg\x00FCn m\x00FC?\n\n"
                               L"90 saniye i\x00E7inde yan\x0131t vermezseniz LinOS s\x00FCr\x00FC" L"c\x00FCy\x00FC kapat\x0131p yeniden "
                               L"ba\x015Flar." :
                               L"A new display driver runs for the first time: %s\n\nDoes the picture look right?\n\n"
                               L"Without an answer within 90 seconds LinOS turns the driver off and starts again.",
                     Service);
    Answer = MessageBoxW(NULL, Text, L"LinOS", MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND);
    Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, Answer == IDYES ? L"Global\\LinOSDisplayGood" : L"Global\\LinOSDisplayBad");
    if (Event)
    {
        SetEvent(Event);
        CloseHandle(Event);
    }
    return 0;
}

static INT
RunShell(VOID)
{
    MINIMIZEDMETRICS Minimized = { sizeof(Minimized) };
    ITrayWindow *Tray = NULL;
    HANDLE Desktop;
    BOOL Hidden;
    HRESULT hr;

    hr = OleInitialize(NULL);
    if (FAILED(hr))
        return 1;
    Hidden = HideMinimizedWindows(&Minimized);
    g_TaskbarSettings.Load();
    Autostart_RunMachineOnce();
    ApplyDefaultTheme();
    PinDefaultPrograms();

    if (FAILED(CreateTrayWindow(&Tray)) || !Tray)
    {
        OleUninitialize();
        return 1;
    }
    Tray->AddRef();
    RegisterShellWindows();
    Desktop = DesktopCreateWindow(Tray);
    ShellDDEInit(TRUE);
    SignalShellReady();
    Autostart_Begin();
    CloseHandle(CreateThread(NULL, 0, ConfirmDisplayThread, NULL, 0, NULL));

    TrayMessageLoop(Tray);

    RevokeShellWindows();
    ShellDDEInit(FALSE);
    DesktopDestroyShellWindow(Desktop);
    Tray->Release();
    if (Hidden)
        SystemParametersInfoW(SPI_SETMINIMIZEDMETRICS, sizeof(Minimized), &Minimized, 0);
    OleUninitialize();
    return 0;
}

static INT
OpenFolderWindow(VOID)
{
    EXPLORER_CMDLINE_PARSE_RESULTS Results;
    BOOL Opened = FALSE;
    HRESULT hr;

    hr = OleInitialize(NULL);
    ZeroMemory(&Results, sizeof(Results));
    if (SHExplorerParseCmdLine(&Results))
        Opened = SHCreateFromDesktop(&Results);
    ILFree(Results.pidlPath);
    ILFree(Results.pidlRoot);
    if (SUCCEEDED(hr))
        OleUninitialize();
    return Opened ? 0 : 1;
}

INT WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, INT nCmdShow)
{
    INT Result;

    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    UNREFERENCED_PARAMETER(nCmdShow);

    /* The shell consumes physical system metrics and must opt out of DPI virtualization before it creates windows */
    if (!IsProcessDPIAware())
        SetProcessDPIAware();
    hExplorerInstance = hInstance;
    hProcessHeap = GetProcessHeap();
    ExplorerModule.Init(ExplorerObjects, hInstance, NULL);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer", 0, NULL, 0,
                        KEY_READ | KEY_WRITE, NULL, &hkExplorer, NULL) != ERROR_SUCCESS)
    {
        hkExplorer = NULL;
    }

    if (!GetShellWindow() && IsConfiguredShell())
        Result = RunShell();
    else
        Result = OpenFolderWindow();

    if (hkExplorer)
        RegCloseKey(hkExplorer);
    ExplorerModule.Term();
    return Result;
}
