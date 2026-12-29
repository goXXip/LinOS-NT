/*
 * PROJECT:     LiberNT Settings
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Gaming, accessibility, privacy and updates pages
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "settings.h"
#include "contraststyle.h"
#include <mmsystem.h>
#include <setupapi.h>
#include <devguid.h>
#include <tlhelp32.h>
#include <dxgi1_6.h>
#include <uxtheme.h>
#include <uxundoc.h>

#define WINDOWS_NT_KEY L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"
#define ADVANCED_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced"
#define UPDATE_KEY L"SOFTWARE\\LiberNT\\Update"
#define UPDATE_REQUEST L"\\$LiberNT.~BT\\upgrade.ini"
#define UPDATE_INVENTORY L"\\servicing\\LiberNT.files"

static std::wstring
DriverValue(HKEY key, LPCWSTR name)
{
    WCHAR text[128] = L"";
    DWORD size = sizeof(text);

    if (RegGetValueW(key, NULL, name, RRF_RT_REG_SZ, NULL, text, &size) != ERROR_SUCCESS)
        text[0] = UNICODE_NULL;
    return text;
}

static void
AddDisplayAdapters(PageBuilder &page)
{
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, NULL, NULL, DIGCF_PRESENT);
    SP_DEVINFO_DATA data = { sizeof(data) };

    if (set == INVALID_HANDLE_VALUE)
        return;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &data); i++, data.cbSize = sizeof(data))
    {
        WCHAR name[256] = L"";
        HKEY key;

        if (!SetupDiGetDeviceRegistryPropertyW(set, &data, SPDRP_FRIENDLYNAME, NULL, (PBYTE)name, sizeof(name), NULL) &&
            !SetupDiGetDeviceRegistryPropertyW(set, &data, SPDRP_DEVICEDESC, NULL, (PBYTE)name, sizeof(name), NULL))
            continue;
        page.Info(Str(IDS_DISPLAY_ADAPTER), name, L"desktop_pulse_20_regular");
        key = SetupDiOpenDevRegKey(set, &data, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE)
            continue;
        page.Info(Str(IDS_DRIVER_PROVIDER), DriverValue(key, L"ProviderName"));
        page.Info(Str(IDS_DRIVER_VERSION), DriverValue(key, L"DriverVersion"));
        page.Info(Str(IDS_DRIVER_DATE), DriverValue(key, L"DriverDate"));
        RegCloseKey(key);
    }
    SetupDiDestroyDeviceInfoList(set);
}

void
BuildGaming(PageBuilder &page)
{
    UINT count = page.Indexing ? 0 : joyGetNumDevs();
    bool found = false;

    page.Group(Str(IDS_CONTROLLERS));
    for (UINT i = 0; i < count; i++)
    {
        JOYCAPSW caps;
        JOYINFOEX info = { sizeof(info), JOY_RETURNALL };
        if (joyGetDevCapsW(i, &caps, sizeof(caps)) != JOYERR_NOERROR || joyGetPosEx(i, &info) != JOYERR_NOERROR)
            continue;
        page.Navigate(caps.szPname, Format(IDS_CONTROLLER_FORMAT, caps.wNumButtons, caps.wNumAxes), L"games_20_regular",
                      PageId::Controller, Printf(L"%u", i)).Keywords = Str(IDS_CONTROLLER_KEYWORDS);
        found = true;
    }
    if (!found && !page.Indexing)
        page.Text(Str(IDS_NO_CONTROLLERS));

    page.Group(Str(IDS_GRAPHICS));
    if (!page.Indexing)
        AddDisplayAdapters(page);
    page.Navigate(Str(IDS_PAGE_PROGRAM_GRAPHICS), Str(IDS_PROGRAM_GRAPHICS_DESC), L"desktop_pulse_20_regular",
                  PageId::ProgramGraphics).Keywords = Str(IDS_GRAPHICS_KEYWORDS);
}

#define GRAPHICS_KEY L"Software\\Microsoft\\DirectX\\UserGpuPreferences"
#define GRAPHICS_FIELD L"GpuPreference="

/* The name of the adapter DXGI puts first for a preference */
static std::wstring
PreferredAdapter(DXGI_GPU_PREFERENCE preference)
{
    static const GUID factoryId = { 0xc1b6694f, 0xff09, 0x44a9, { 0xb0, 0x3c, 0x77, 0x90, 0x0a, 0x0a, 0x1d, 0x17 } };
    static const GUID adapterId = { 0x29038f61, 0x3839, 0x4626, { 0x91, 0xfd, 0x08, 0x68, 0x79, 0x01, 0x1a, 0x05 } };
    typedef HRESULT (WINAPI *CREATE_FACTORY)(REFIID, void **);
    static const CREATE_FACTORY create =
        reinterpret_cast<CREATE_FACTORY>(GetProcAddress(LoadLibraryW(L"dxgi.dll"), "CreateDXGIFactory1"));
    IDXGIFactory6 *factory = NULL;
    IDXGIAdapter1 *adapter = NULL;
    DXGI_ADAPTER_DESC1 description;
    std::wstring name;

    if (!create || FAILED(create(factoryId, reinterpret_cast<void **>(&factory))))
        return name;
    if (SUCCEEDED(factory->EnumAdapterByGpuPreference(0, preference, adapterId, reinterpret_cast<void **>(&adapter))))
    {
        if (SUCCEEDED(adapter->GetDesc1(&description)))
            name = description.Description;
        adapter->Release();
    }
    factory->Release();
    return name;
}

static int
GraphicsPreference(const std::wstring &setting)
{
    size_t start = setting.find(GRAPHICS_FIELD);
    WCHAR digit;

    if (start == std::wstring::npos || start + _countof(GRAPHICS_FIELD) - 1 >= setting.size())
        return 0;
    digit = setting[start + _countof(GRAPHICS_FIELD) - 1];
    return digit == L'1' ? 1 : digit == L'2' ? 2 : 0;
}

/* Other fields of the setting belong to Windows features and stay as they are */
static void
SetGraphicsPreference(HWND owner, const std::wstring &program, int preference)
{
    std::wstring setting = ReadString(HKEY_CURRENT_USER, GRAPHICS_KEY, program.c_str());
    size_t start = setting.find(GRAPHICS_FIELD);

    if (start != std::wstring::npos)
    {
        size_t end = setting.find(L';', start);
        setting.erase(start, end == std::wstring::npos ? end : end - start + 1);
    }
    if (!setting.empty() && setting[setting.size() - 1] != L';')
        setting += L';';
    setting += Printf(GRAPHICS_FIELD L"%d;", preference);
    if (!WriteString(HKEY_CURRENT_USER, GRAPHICS_KEY, program.c_str(), setting))
        ShowError(owner, ERROR_CANTWRITE);
}

static BOOL CALLBACK
CollectProgram(HWND window, LPARAM parameter)
{
    std::vector<std::wstring> &programs = *reinterpret_cast<std::vector<std::wstring> *>(parameter);
    WCHAR path[MAX_PATH], windows[MAX_PATH];
    DWORD process = 0, size = _countof(path);
    HANDLE handle;
    BOOL found;

    if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER) || !GetWindowTextLengthW(window))
        return TRUE;
    GetWindowThreadProcessId(window, &process);
    if (process == GetCurrentProcessId() ||
        !(handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process)))
        return TRUE;
    found = QueryFullProcessImageNameW(handle, 0, path, &size);
    CloseHandle(handle);
    if (!found)
        return TRUE;
    size = GetWindowsDirectoryW(windows, _countof(windows));
    if (size && !_wcsnicmp(path, windows, size) && path[size] == L'\\')
        return TRUE;
    for (size_t i = 0; i < programs.size(); i++)
    {
        if (!_wcsicmp(programs[i].c_str(), path))
            return TRUE;
    }
    programs.push_back(path);
    return TRUE;
}

static void
AddRunningProgram(SettingsHost *host)
{
    std::vector<std::wstring> programs, names;
    int choice;

    EnumWindows(CollectProgram, reinterpret_cast<LPARAM>(&programs));
    if (programs.empty())
    {
        MessageBoxW(host->Window(), Str(IDS_GRAPHICS_NO_RUNNING).c_str(), Str(IDS_PAGE_PROGRAM_GRAPHICS).c_str(),
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    for (size_t i = 0; i < programs.size(); i++)
        names.push_back(PathFindFileNameW(programs[i].c_str()));
    choice = PickFromMenu(host->Window(), names, -1);
    if (choice < 0 || choice >= (int)programs.size())
        return;
    SetGraphicsPreference(host->Window(), programs[choice], 2);
    host->Refresh();
}

static void
AddProgramFile(SettingsHost *host)
{
    WCHAR file[MAX_PATH] = L"";
    std::wstring filter = Str(IDS_GRAPHICS_FILTER);
    OPENFILENAMEW ofn = { sizeof(ofn) };

    std::replace(filter.begin(), filter.end(), L'|', L'\0');
    filter.push_back(L'\0');
    ofn.hwndOwner = host->Window();
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = _countof(file);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn))
        return;
    SetGraphicsPreference(host->Window(), file, 2);
    host->Refresh();
}

void
BuildProgramGraphics(PageBuilder &page)
{
    SettingsHost *host = page.Host;
    std::vector<std::wstring> programs, options;
    std::wstring saving, fast;
    HKEY key;

    page.Group();
    page.Button(Str(IDS_GRAPHICS_ADD_RUNNING), Str(IDS_GRAPHICS_ADD_RUNNING_DESC), L"apps_list_20_regular",
                Str(IDS_GRAPHICS_CHOOSE), [host](int) { AddRunningProgram(host); });
    page.Button(Str(IDS_GRAPHICS_ADD_FILE), Str(IDS_GRAPHICS_ADD_FILE_DESC), L"apps_add_in_20_regular",
                Str(IDS_GRAPHICS_CHOOSE), [host](int) { AddProgramFile(host); });
    page.Text(Str(IDS_GRAPHICS_NOTE));
    if (page.Indexing)
        return;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, GRAPHICS_KEY, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
    {
        WCHAR name[MAX_PATH];

        for (DWORD i = 0; ; i++)
        {
            DWORD length = _countof(name), type;
            LSTATUS result = RegEnumValueW(key, i, name, &length, NULL, &type, NULL, NULL);

            if (result == ERROR_MORE_DATA)
                continue;
            if (result != ERROR_SUCCESS)
                break;
            /* DirectXUserGlobalSettings is not a program */
            if (type == REG_SZ && wcschr(name, L'\\'))
                programs.push_back(name);
        }
        RegCloseKey(key);
    }
    if (programs.empty())
    {
        page.Text(Str(IDS_GRAPHICS_NONE));
        return;
    }

    saving = PreferredAdapter(DXGI_GPU_PREFERENCE_MINIMUM_POWER);
    fast = PreferredAdapter(DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE);
    options.push_back(Str(IDS_GRAPHICS_AUTOMATIC));
    options.push_back(Str(IDS_GRAPHICS_SAVING) + (saving.empty() ? saving : L": " + saving));
    options.push_back(Str(IDS_GRAPHICS_FAST) + (fast.empty() ? fast : L": " + fast));
    for (size_t i = 0; i < programs.size(); i++)
    {
        const std::wstring program = programs[i];

        page.Group(PathFindFileNameW(program.c_str()));
        page.Choice(Str(IDS_DISPLAY_ADAPTER), program, L"desktop_pulse_20_regular", options,
                    GraphicsPreference(ReadString(HKEY_CURRENT_USER, GRAPHICS_KEY, program.c_str())),
                    [host, program](int choice) { SetGraphicsPreference(host->Window(), program, choice); });
        page.Link(Str(IDS_GRAPHICS_REMOVE), std::wstring(), L"delete_20_regular",
                  [host, program](int)
                  {
                      RegDeleteKeyValueW(HKEY_CURRENT_USER, GRAPHICS_KEY, program.c_str());
                      host->Refresh();
                  });
    }
}

static void
AddAxis(PageBuilder &page, UINT title, DWORD value, UINT minimum, UINT maximum)
{
    SettingRow &row = page.Info(Str(title), std::wstring());

    row.Detail = Printf(L"%lu", value);
    row.Bar = true;
    row.Max = (int)max(1u, maximum - minimum);
    row.Position = (int)(value - minimum);
}

void
BuildController(PageBuilder &page)
{
    UINT index = (UINT)_wtoi(page.Param.c_str());
    JOYCAPSW caps;
    JOYINFOEX info = { sizeof(info), JOY_RETURNALL };
    std::wstring pressed;

    if (page.Indexing)
        return;
    if (joyGetDevCapsW(index, &caps, sizeof(caps)) != JOYERR_NOERROR || joyGetPosEx(index, &info) != JOYERR_NOERROR)
    {
        page.Group();
        page.Text(Str(IDS_CONTROLLER_GONE));
        return;
    }
    page.Title = caps.szPname;
    page.Group(Str(IDS_CONTROLLER_TEST));
    page.Text(Str(IDS_CONTROLLER_TEST_DESC));
    AddAxis(page, IDS_AXIS_X, info.dwXpos, caps.wXmin, caps.wXmax);
    AddAxis(page, IDS_AXIS_Y, info.dwYpos, caps.wYmin, caps.wYmax);
    if (caps.wNumAxes > 2)
        AddAxis(page, IDS_AXIS_Z, info.dwZpos, caps.wZmin, caps.wZmax);
    if (caps.wNumAxes > 3)
        AddAxis(page, IDS_AXIS_R, info.dwRpos, caps.wRmin, caps.wRmax);
    if (caps.wNumAxes > 4)
        AddAxis(page, IDS_AXIS_U, info.dwUpos, caps.wUmin, caps.wUmax);
    if (caps.wNumAxes > 5)
        AddAxis(page, IDS_AXIS_V, info.dwVpos, caps.wVmin, caps.wVmax);
    for (UINT i = 0; i < caps.wNumButtons && i < 32; i++)
    {
        if (info.dwButtons & (1u << i))
            pressed += (pressed.empty() ? L"" : L", ") + Printf(L"%u", i + 1);
    }
    page.Info(Str(IDS_BUTTONS_PRESSED), pressed.empty() ? Str(IDS_NONE) : pressed);
    if (caps.wCaps & JOYCAPS_HASPOV)
        page.Info(Str(IDS_POV), info.dwPOV == JOY_POVCENTERED ? Str(IDS_CENTERED) : Printf(L"%lu\x00B0", info.dwPOV / 100));
    page.Host->SetTimerRefresh(100);
}

static void
ApplySpi(UINT action, UINT uiParam, PVOID pvParam)
{
    SystemParametersInfoW(action, uiParam, pvParam, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
}

static void
AddBoolToggle(PageBuilder &page, UINT title, UINT detail, LPCWSTR icon, UINT get, UINT set)
{
    BOOL value = FALSE;
    bool supported = page.Indexing || SystemParametersInfoW(get, 0, &value, 0);

    page.Toggle(Str(title), detail ? Str(detail) : std::wstring(), icon, value != FALSE,
                [set](int on) { ApplySpi(set, 0, (PVOID)(INT_PTR)(on != 0)); }).Enabled = supported;
}

static DWORD
FindProcess(LPCWSTR image)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry = { sizeof(entry) };
    DWORD id = 0;

    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !id; more = Process32NextW(snapshot, &entry))
    {
        if (!lstrcmpiW(entry.szExeFile, image))
            id = entry.th32ProcessID;
    }
    CloseHandle(snapshot);
    return id;
}

static BOOL CALLBACK
CloseProcessWindow(HWND window, LPARAM parameter)
{
    DWORD id = 0;

    GetWindowThreadProcessId(window, &id);
    if (id == (DWORD)parameter && !GetWindow(window, GW_OWNER))
        PostMessageW(window, WM_CLOSE, 0, 0);
    return TRUE;
}

static void
AddToolToggle(PageBuilder &page, UINT title, UINT detail, LPCWSTR icon, LPCWSTR image)
{
    SettingsHost *host = page.Host;
    std::wstring name = image;

    page.Toggle(Str(title), Str(detail), icon, !page.Indexing && FindProcess(image) != 0,
                [host, name](int on)
                {
                    DWORD id = FindProcess(name.c_str());
                    if (on && !id)
                        Launch(name.c_str());
                    else if (!on && id)
                        EnumWindows(CloseProcessWindow, (LPARAM)id);
                    host->SetTimerRefresh(1200);
                });
}

template <typename T>
static T
GetAccess(UINT action)
{
    T value;

    ZeroMemory(&value, sizeof(value));
    value.cbSize = sizeof(value);
    SystemParametersInfoW(action, sizeof(value), &value, 0);
    return value;
}

template <typename T>
static void
SetAccess(UINT action, T value)
{
    value.cbSize = sizeof(value);
    SystemParametersInfoW(action, sizeof(value), &value, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
}

template <typename T>
static SettingRow &
AddAccessFlag(PageBuilder &page, UINT title, UINT detail, LPCWSTR icon, UINT get, UINT set, DWORD flag)
{
    T value = page.Indexing ? T() : GetAccess<T>(get);

    return page.Toggle(Str(title), detail ? Str(detail) : std::wstring(), icon, (value.dwFlags & flag) != 0,
                       [get, set, flag](int on)
                       {
                           T current = GetAccess<T>(get);
                           current.dwFlags = on ? (current.dwFlags | flag) : (current.dwFlags & ~flag);
                           SetAccess<T>(set, current);
                       });
}

static void
AddAccessTimeout(PageBuilder &page)
{
    ACCESSTIMEOUT timeout = { sizeof(timeout) };
    bool supported = page.Indexing || SystemParametersInfoW(SPI_GETACCESSTIMEOUT, sizeof(timeout), &timeout, 0);
    std::vector<DWORD> periods;
    std::vector<std::wstring> options;
    int selected = 0;

    periods.push_back(0);
    options.push_back(Str(IDS_OFF));
    for (DWORD minutes = 5; minutes <= 30; minutes += 5)
    {
        periods.push_back(minutes * 60000);
        options.push_back(Format(IDS_MINUTES, minutes));
        if ((timeout.dwFlags & ATF_TIMEOUTON) && timeout.iTimeOutMSec == periods.back())
            selected = (int)periods.size() - 1;
    }
    if ((timeout.dwFlags & ATF_TIMEOUTON) && !selected)
    {
        selected = (int)periods.size();
        periods.push_back(timeout.iTimeOutMSec);
        options.push_back(Format(IDS_ACCESS_TIMEOUT_MS, timeout.iTimeOutMSec));
    }

    page.Choice(Str(IDS_ACCESS_TIMEOUT), std::wstring(), NULL, options, selected,
                [periods](int index)
                {
                    ACCESSTIMEOUT current = { sizeof(current) };

                    if (index < 0 || (size_t)index >= periods.size() ||
                        !SystemParametersInfoW(SPI_GETACCESSTIMEOUT, sizeof(current), &current, 0))
                        return;
                    if (index == 0)
                        current.dwFlags &= ~ATF_TIMEOUTON;
                    else
                    {
                        current.dwFlags |= ATF_TIMEOUTON;
                        current.iTimeOutMSec = periods[index];
                    }
                    SetAccess(SPI_SETACCESSTIMEOUT, current);
                }).Enabled = supported;
}

static void
AddStickyKeys(PageBuilder &page)
{
    STICKYKEYS sticky = page.Indexing ? STICKYKEYS() : GetAccess<STICKYKEYS>(SPI_GETSTICKYKEYS);

    AddAccessFlag<STICKYKEYS>(page, IDS_STICKY_KEYS, IDS_STICKY_KEYS_DESC, L"keyboard_shift_20_regular",
                              SPI_GETSTICKYKEYS, SPI_SETSTICKYKEYS, SKF_STICKYKEYSON).Keywords = Str(IDS_STICKY_KEYWORDS);
    if (!(sticky.dwFlags & SKF_STICKYKEYSON))
        return;
    AddAccessFlag<STICKYKEYS>(page, IDS_STICKY_LOCK, 0, NULL, SPI_GETSTICKYKEYS, SPI_SETSTICKYKEYS, SKF_TRISTATE);
    AddAccessFlag<STICKYKEYS>(page, IDS_STICKY_TWOKEYS, 0, NULL, SPI_GETSTICKYKEYS, SPI_SETSTICKYKEYS, SKF_TWOKEYSOFF);
    AddAccessFlag<STICKYKEYS>(page, IDS_STICKY_SOUND, 0, NULL, SPI_GETSTICKYKEYS, SPI_SETSTICKYKEYS,
                              SKF_AUDIBLEFEEDBACK);
}

static const DWORD FilterTimes[] = { 300, 500, 1000, 1500, 2000 };

static void
AddFilterKeys(PageBuilder &page)
{
    FILTERKEYS filter = page.Indexing ? FILTERKEYS() : GetAccess<FILTERKEYS>(SPI_GETFILTERKEYS);
    std::vector<std::wstring> modes, times;
    DWORD current;
    int time = 0;

    AddAccessFlag<FILTERKEYS>(page, IDS_FILTER_KEYS, IDS_FILTER_KEYS_DESC, L"filter_20_regular", SPI_GETFILTERKEYS,
                              SPI_SETFILTERKEYS, FKF_FILTERKEYSON).Keywords = Str(IDS_FILTER_KEYWORDS);
    if (!(filter.dwFlags & FKF_FILTERKEYSON))
        return;
    modes.push_back(Str(IDS_FILTER_SLOW));
    modes.push_back(Str(IDS_FILTER_BOUNCE));
    current = filter.iBounceMSec ? filter.iBounceMSec : filter.iWaitMSec;
    for (UINT i = 0; i < _countof(FilterTimes); i++)
    {
        times.push_back(Printf(L"%u.%u s", FilterTimes[i] / 1000, (FilterTimes[i] % 1000) / 100));
        if (FilterTimes[i] <= current)
            time = (int)i;
    }
    page.Choice(Str(IDS_FILTER_MODE), std::wstring(), NULL, modes, filter.iBounceMSec ? 1 : 0,
                [](int index)
                {
                    FILTERKEYS value = GetAccess<FILTERKEYS>(SPI_GETFILTERKEYS);
                    DWORD time = value.iBounceMSec ? value.iBounceMSec : value.iWaitMSec;

                    if (!time)
                        time = 1000;
                    value.iBounceMSec = index == 1 ? time : 0;
                    value.iWaitMSec = index == 1 ? 0 : time;
                    value.iDelayMSec = index == 1 ? 0 : 1000;
                    value.iRepeatMSec = index == 1 ? 0 : 500;
                    SetAccess(SPI_SETFILTERKEYS, value);
                });
    page.Choice(Str(IDS_FILTER_TIME), Str(filter.iBounceMSec ? IDS_FILTER_TIME_BOUNCE : IDS_FILTER_TIME_SLOW), NULL,
                times, time,
                [](int index)
                {
                    FILTERKEYS value = GetAccess<FILTERKEYS>(SPI_GETFILTERKEYS);

                    if (value.iBounceMSec)
                        value.iBounceMSec = FilterTimes[index];
                    else
                        value.iWaitMSec = FilterTimes[index];
                    SetAccess(SPI_SETFILTERKEYS, value);
                });
}

static void
AddMouseKeys(PageBuilder &page)
{
    MOUSEKEYS mouse = page.Indexing ? MOUSEKEYS() : GetAccess<MOUSEKEYS>(SPI_GETMOUSEKEYS);

    AddAccessFlag<MOUSEKEYS>(page, IDS_MOUSE_KEYS, IDS_MOUSE_KEYS_DESC, L"cursor_20_regular", SPI_GETMOUSEKEYS,
                             SPI_SETMOUSEKEYS, MKF_MOUSEKEYSON).Keywords = Str(IDS_MOUSE_KEYWORDS);
    if (!(mouse.dwFlags & MKF_MOUSEKEYSON))
        return;
    AddAccessFlag<MOUSEKEYS>(page, IDS_MOUSE_KEYS_NUMLOCK, 0, NULL, SPI_GETMOUSEKEYS, SPI_SETMOUSEKEYS,
                             MKF_REPLACENUMBERS);
    AddAccessFlag<MOUSEKEYS>(page, IDS_MOUSE_KEYS_MODIFIERS, 0, NULL, SPI_GETMOUSEKEYS, SPI_SETMOUSEKEYS,
                             MKF_MODIFIERS);
    {
        SettingRow &row = page.Slider(Str(IDS_MOUSE_KEYS_SPEED), std::wstring(), NULL, 10, 360,
                                      (int)max(10, min(360, (int)mouse.iMaxSpeed)),
                                      [](int value)
                                      {
                                          MOUSEKEYS current = GetAccess<MOUSEKEYS>(SPI_GETMOUSEKEYS);
                                          current.iMaxSpeed = (DWORD)value;
                                          SetAccess(SPI_SETMOUSEKEYS, current);
                                      });
        row.Label = [](int value) { return Printf(L"%d", value); };
    }
}

#define APPEARANCE_SCHEMES_KEY L"Control Panel\\Appearance\\New Schemes"
#define SYSTEM_COLORS_KEY L"Control Panel\\Colors"
#define LIBERNT_SETTINGS_KEY L"Software\\LiberNT\\Settings"
#define CONTRAST_PALETTE_KEY LIBERNT_SETTINGS_KEY L"\\ContrastPalette"
#define THEME_MANAGER_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager"

static const UINT ContrastSchemes[] = { 4, 5, 6, 7 };

static const LPCWSTR SystemColorNames[] =
{
    L"Scrollbar", L"Background", L"ActiveTitle", L"InactiveTitle", L"Menu", L"Window", L"WindowFrame",
    L"MenuText", L"WindowText", L"TitleText", L"ActiveBorder", L"InactiveBorder", L"AppWorkSpace", L"Hilight",
    L"HilightText", L"ButtonFace", L"ButtonShadow", L"GrayText", L"ButtonText", L"InactiveTitleText",
    L"ButtonHilight", L"ButtonDkShadow", L"ButtonLight", L"InfoText", L"InfoWindow", L"ButtonAlternateFace",
    L"HotTrackingColor", L"GradientActiveTitle", L"GradientInactiveTitle", L"MenuHilight", L"MenuBar",
};

static std::wstring
ContrastSchemeName(UINT scheme)
{
    return ReadString(HKEY_CURRENT_USER, Printf(APPEARANCE_SCHEMES_KEY L"\\%u", scheme).c_str(), L"LegacyName");
}

static BOOL
SetHighContrast(DWORD flags, LPCWSTR scheme)
{
    HIGHCONTRASTW contrast = { sizeof(contrast) };

    contrast.dwFlags = flags;
    contrast.lpszDefaultScheme = (LPWSTR)scheme;
    return SystemParametersInfoW(SPI_SETHIGHCONTRAST, sizeof(contrast), &contrast, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
}

static bool
MissingRegistryEntry(LONG status)
{
    return status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND;
}

static bool
CopyRegistryValue(HKEY source, HKEY destination, LPCWSTR name)
{
    DWORD type, size = 0;
    LONG status = source ? RegQueryValueExW(source, name, NULL, &type, NULL, &size) : ERROR_FILE_NOT_FOUND;

    if (MissingRegistryEntry(status))
    {
        status = RegDeleteValueW(destination, name);
        return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
    }
    if (status != ERROR_SUCCESS)
        return false;

    BYTE *data = (BYTE *)HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
    if (!data)
        return false;
    status = RegQueryValueExW(source, name, NULL, &type, data, &size);
    if (status == ERROR_SUCCESS)
        status = RegSetValueExW(destination, name, 0, type, data, size);
    HeapFree(GetProcessHeap(), 0, data);
    return status == ERROR_SUCCESS;
}

static bool
SaveContrastPalette(BOOL themed)
{
    HKEY colorsKey = NULL, paletteKey;
    COLORREF live[_countof(SystemColorNames)];
    LONG status = RegDeleteKeyW(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY);

    if (status != ERROR_SUCCESS && !MissingRegistryEntry(status))
        return false;
    status = RegOpenKeyExW(HKEY_CURRENT_USER, SYSTEM_COLORS_KEY, 0, KEY_QUERY_VALUE, &colorsKey);
    if (status != ERROR_SUCCESS && !MissingRegistryEntry(status))
        return false;
    status = RegCreateKeyExW(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL,
                             &paletteKey, NULL);
    if (status == ERROR_SUCCESS)
    {
        if (themed)
        {
            HKEY themeKey;
            status = RegOpenKeyExW(HKEY_CURRENT_USER, THEME_MANAGER_KEY, 0, KEY_QUERY_VALUE, &themeKey);
            if (status == ERROR_SUCCESS)
            {
                const LPCWSTR names[] = { L"DllName", L"ColorName", L"SizeName" };
                for (LPCWSTR name : names)
                {
                    if (!CopyRegistryValue(themeKey, paletteKey, name))
                        status = ERROR_WRITE_FAULT;
                }
                RegCloseKey(themeKey);
            }
        }
        for (UINT i = 0; i < _countof(SystemColorNames); i++)
        {
            live[i] = GetSysColor(i);
            if (status != ERROR_SUCCESS || !CopyRegistryValue(colorsKey, paletteKey, SystemColorNames[i]))
            {
                status = ERROR_WRITE_FAULT;
                break;
            }
        }
        DWORD active = themed;
        if (status == ERROR_SUCCESS)
            status = RegSetValueExW(paletteKey, L"Themed", 0, REG_DWORD, (const BYTE *)&active, sizeof(active));
        if (status == ERROR_SUCCESS)
            status = RegSetValueExW(paletteKey, L"LiveColors", 0, REG_BINARY, (const BYTE *)live, sizeof(live));
        RegCloseKey(paletteKey);
    }
    if (colorsKey)
        RegCloseKey(colorsKey);
    return status == ERROR_SUCCESS;
}

static int
ExpandContrastStylePath(const wchar_t *input, wchar_t *output, size_t output_cap, void *ctx)
{
    DWORD count;

    UNREFERENCED_PARAMETER(ctx);
    count = ExpandEnvironmentStringsW(input, output, (DWORD)output_cap);
    return count > 0 && count <= output_cap;
}

static int
ApplyContrastVisualStyle(const wchar_t *style, const wchar_t *color, const wchar_t *size, void *ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    return SUCCEEDED(SetSystemVisualStyle(style, color, size, 0));
}

static bool
RestoreContrastVisualStyle(const std::wstring &style, const std::wstring &color, const std::wstring &size)
{
    WCHAR windows[MAX_PATH];
    std::wstring fallback;

    if (GetWindowsDirectoryW(windows, _countof(windows)))
        fallback = std::wstring(windows) + L"\\Resources\\Themes\\Aero\\aero.msstyles";
    return ContrastRestoreVisualStyleCore(style.c_str(), color.c_str(), size.c_str(),
                                          fallback.empty() ? NULL : fallback.c_str(),
                                          ExpandContrastStylePath, ApplyContrastVisualStyle, NULL) != 0;
}

static bool
SetContrastRestorePending(bool pending)
{
    HKEY key;
    DWORD value = 1;
    LONG status = RegOpenKeyExW(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, 0, KEY_SET_VALUE, &key);

    if (status != ERROR_SUCCESS)
        return MissingRegistryEntry(status);
    if (pending)
        status = RegSetValueExW(key, L"RestorePending", 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
    else
        status = RegDeleteValueW(key, L"RestorePending");
    RegCloseKey(key);
    return status == ERROR_SUCCESS || (!pending && status == ERROR_FILE_NOT_FOUND);
}

static bool
SaveClassicPalette()
{
    HKEY key;
    COLORREF live[_countof(SystemColorNames)];
    LONG status = RegOpenKeyExW(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, 0, KEY_SET_VALUE, &key);

    if (status != ERROR_SUCCESS)
        return false;
    for (UINT i = 0; i < _countof(live); i++)
        live[i] = GetSysColor(i);
    status = RegSetValueExW(key, L"ClassicColors", 0, REG_BINARY, (const BYTE *)live, sizeof(live));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

static bool
RestoreContrastPalette()
{
    HKEY paletteKey, colorsKey;
    COLORREF live[_countof(SystemColorNames)], classic[_countof(SystemColorNames)];
    INT elements[_countof(SystemColorNames)];
    DWORD size = sizeof(live);
    LONG status = RegOpenKeyExW(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, 0, KEY_QUERY_VALUE, &paletteKey);

    if (MissingRegistryEntry(status))
    {
        return RestoreContrastVisualStyle(
            ReadString(HKEY_CURRENT_USER, LIBERNT_SETTINGS_KEY, L"VisualStyle"),
            ReadString(HKEY_CURRENT_USER, LIBERNT_SETTINGS_KEY, L"VisualStyleColor"),
            ReadString(HKEY_CURRENT_USER, LIBERNT_SETTINGS_KEY, L"VisualStyleSize"));
    }
    if (status != ERROR_SUCCESS)
        return false;

    status = RegGetValueW(paletteKey, NULL, L"LiveColors", RRF_RT_REG_BINARY, NULL, live, &size);
    if (status != ERROR_SUCCESS || size != sizeof(live))
    {
        RegCloseKey(paletteKey);
        return false;
    }
    for (UINT i = 0; i < _countof(elements); i++)
        elements[i] = (INT)i;

    size = sizeof(classic);
    status = RegGetValueW(paletteKey, NULL, L"ClassicColors", RRF_RT_REG_BINARY, NULL, classic, &size);
    if (!MissingRegistryEntry(status) &&
        (status != ERROR_SUCCESS || size != sizeof(classic) || !SetSysColors(_countof(elements), elements, classic)))
    {
        RegCloseKey(paletteKey);
        return false;
    }

    if (ReadDword(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, L"Themed", TRUE))
    {
        if (!RestoreContrastVisualStyle(
                ReadString(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, L"DllName"),
                ReadString(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, L"ColorName"),
                ReadString(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, L"SizeName")))
        {
            RegCloseKey(paletteKey);
            return false;
        }
    }
    else if (ReadString(HKEY_CURRENT_USER, THEME_MANAGER_KEY, L"ThemeActive") == L"1")
    {
        if (FAILED(SetSystemVisualStyle(NULL, NULL, NULL, 0)))
        {
            RegCloseKey(paletteKey);
            return false;
        }
    }
    status = RegCreateKeyExW(HKEY_CURRENT_USER, SYSTEM_COLORS_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &colorsKey, NULL);
    if (status == ERROR_SUCCESS)
    {
        for (UINT i = 0; i < _countof(elements); i++)
        {
            if (!CopyRegistryValue(paletteKey, colorsKey, SystemColorNames[i]))
                status = ERROR_WRITE_FAULT;
        }
        RegCloseKey(colorsKey);
    }
    RegCloseKey(paletteKey);
    if (!SetSysColors(_countof(elements), elements, live) || status != ERROR_SUCCESS)
        return false;
    SetContrastRestorePending(false);
    return RegDeleteKeyW(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY) == ERROR_SUCCESS;
}

static void
ApplyContrastScheme(int index)
{
    HIGHCONTRASTW contrast = { sizeof(contrast) };
    INT elements[_countof(SystemColorNames)];
    COLORREF colors[_countof(SystemColorNames)];
    std::wstring key, name;
    BOOL on;

    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0))
        return;
    if (contrast.lpszDefaultScheme)
        LocalFree(contrast.lpszDefaultScheme);
    on = (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;

    if (index < 0)
    {
        if (on && (!SetContrastRestorePending(true) ||
                   !SetHighContrast(contrast.dwFlags & ~HCF_HIGHCONTRASTON, NULL)))
            return;
        if (on || ReadDword(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, L"RestorePending", 0))
            RestoreContrastPalette();
        return;
    }

    if (!on)
    {
        if (ReadDword(HKEY_CURRENT_USER, CONTRAST_PALETTE_KEY, L"RestorePending", 0) && !RestoreContrastPalette())
            return;
        BOOL themed = ReadString(HKEY_CURRENT_USER, THEME_MANAGER_KEY, L"ThemeActive") == L"1";
        if (!SaveContrastPalette(themed) || !SetContrastRestorePending(true))
            return;

        if (themed && SUCCEEDED(SetSystemVisualStyle(NULL, NULL, NULL, 0)) && !SaveClassicPalette())
        {
            RestoreContrastPalette();
            return;
        }
    }

    key = Printf(APPEARANCE_SCHEMES_KEY L"\\%u\\Sizes\\0", ContrastSchemes[index]);
    for (UINT i = 0; i < _countof(SystemColorNames); i++)
    {
        DWORD value = ReadDword(HKEY_CURRENT_USER, key.c_str(), Printf(L"Color #%u", i).c_str(), GetSysColor(i));

        elements[i] = (INT)i;
        colors[i] = value & 0x00FFFFFF;
        WriteString(HKEY_CURRENT_USER, SYSTEM_COLORS_KEY, SystemColorNames[i],
                    Printf(L"%u %u %u", GetRValue(colors[i]), GetGValue(colors[i]), GetBValue(colors[i])));
    }
    SetSysColors(_countof(SystemColorNames), elements, colors);
    name = ContrastSchemeName(ContrastSchemes[index]);
    if (SetHighContrast(contrast.dwFlags | HCF_HIGHCONTRASTON, name.c_str()))
        SetContrastRestorePending(false);
    else if (!on)
        RestoreContrastPalette();
}

static void
AddContrastThemes(PageBuilder &page)
{
    HIGHCONTRASTW contrast = { sizeof(contrast) };
    std::vector<std::wstring> names;
    std::wstring current;
    int selected = 0;

    if (!page.Indexing && SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0))
    {
        if ((contrast.dwFlags & HCF_HIGHCONTRASTON) && contrast.lpszDefaultScheme)
            current = contrast.lpszDefaultScheme;
        if (contrast.lpszDefaultScheme)
            LocalFree(contrast.lpszDefaultScheme);
    }
    names.push_back(Str(IDS_NONE));
    for (UINT i = 0; i < _countof(ContrastSchemes); i++)
    {
        std::wstring name = page.Indexing ? std::wstring() : ContrastSchemeName(ContrastSchemes[i]);

        names.push_back(name);
        if (!current.empty() && !lstrcmpiW(name.c_str(), current.c_str()))
            selected = (int)i + 1;
    }
    page.Choice(Str(IDS_CONTRAST_THEMES), Str(IDS_CONTRAST_THEMES_DESC), L"dark_theme_20_regular", names, selected,
                [](int index) { ApplyContrastScheme(index - 1); }).Keywords = Str(IDS_CONTRAST_KEYWORDS);
}

static const COLORREF PointerColors[] =
{
    RGB(0xBF, 0x00, 0xFF), RGB(0xBF, 0xFF, 0x00), RGB(0xFA, 0xFA, 0x00), RGB(0xFF, 0xBF, 0x00),
    RGB(0xFF, 0x00, 0xBF), RGB(0x00, 0xBF, 0xFF), RGB(0x00, 0xFF, 0xBF),
};

static const UINT PointerColorNames[] =
{
    IDS_POINTER_PURPLE, IDS_POINTER_LIME, IDS_POINTER_YELLOW, IDS_POINTER_GOLD,
    IDS_POINTER_PINK, IDS_POINTER_BLUE, IDS_POINTER_MINT,
};

static void
AddMousePointer(PageBuilder &page)
{
    COLORREF color = RGB(0xBF, 0xFF, 0x00);
    PointerStyle style = page.Indexing ? PointerStyle::White : CurrentPointerStyle(&color);
    std::vector<std::wstring> styles;

    styles.push_back(Str(IDS_POINTER_WHITE));
    styles.push_back(Str(IDS_POINTER_BLACK));
    styles.push_back(Str(IDS_POINTER_INVERTED));
    styles.push_back(Str(IDS_POINTER_CUSTOM));
    page.Choice(Str(IDS_POINTER_STYLE), Str(IDS_POINTER_STYLE_DESC), L"color_20_regular", styles, (int)style,
                [](int index)
                {
                    COLORREF current;

                    CurrentPointerStyle(&current);
                    ApplyPointer((PointerStyle)index, current, CurrentPointerSize());
                }).Keywords = Str(IDS_POINTER_KEYWORDS);
    if (style == PointerStyle::Custom)
    {
        std::vector<std::wstring> colors;
        int selected = -1;

        for (UINT i = 0; i < _countof(PointerColors); i++)
        {
            colors.push_back(Str(PointerColorNames[i]));
            if (PointerColors[i] == (color & 0x00FFFFFF))
                selected = (int)i;
        }
        if (selected < 0)
        {
            colors.push_back(Str(IDS_ACCENT_CUSTOM));
            selected = (int)colors.size() - 1;
        }
        page.Choice(Str(IDS_POINTER_COLOR), std::wstring(), L"paint_brush_20_regular", colors, selected,
                    [](int index)
                    {
                        if (index < (int)_countof(PointerColors))
                            ApplyPointer(PointerStyle::Custom, PointerColors[index], CurrentPointerSize());
                    });
    }
    {
        SettingRow &row = page.Slider(Str(IDS_POINTER_SIZE), Str(IDS_POINTER_SIZE_DESC), L"cursor_20_regular", 1, 15,
                                      page.Indexing ? 1 : CurrentPointerSize(),
                                      [](int value)
                                      {
                                          COLORREF current;
                                          PointerStyle style = CurrentPointerStyle(&current);

                                          ApplyPointer(style, current, value);
                                      });
        row.Label = [](int value) { return Printf(L"%d", value); };
    }
}

void
BuildAccessibility(PageBuilder &page)
{
    DWORD caret = 1;
    BOOL showSounds = FALSE;
    bool soundsSupported = page.Indexing || SystemParametersInfoW(SPI_GETSHOWSOUNDS, 0, &showSounds, 0);
    bool caretSupported;

    caretSupported = page.Indexing || SystemParametersInfoW(SPI_GETCARETWIDTH, 0, &caret, 0);

    page.Group(Str(IDS_VISION));
    AddMousePointer(page);
    {
        SettingRow &row = page.Slider(Str(IDS_CARET_WIDTH), Str(IDS_CARET_WIDTH_DESC), L"keyboard_20_regular", 1, 20,
                                      (int)caret, [](int value) { ApplySpi(SPI_SETCARETWIDTH, 0, (PVOID)(INT_PTR)value); });
        row.Enabled = caretSupported;
        row.Label = [](int value) { return Printf(L"%d", value); };
    }
    AddToolToggle(page, IDS_MAGNIFIER, IDS_MAGNIFIER_DESC, L"zoom_in_20_regular", L"magnify.exe");
    AddContrastThemes(page);

    page.Group(Str(IDS_VISUAL_EFFECTS));
    AddBoolToggle(page, IDS_CLIENT_ANIMATIONS, IDS_CLIENT_ANIMATIONS_DESC, L"slide_text_20_regular",
                  SPI_GETCLIENTAREAANIMATION, SPI_SETCLIENTAREAANIMATION);

    page.Toggle(Str(IDS_SHOW_SOUNDS), Str(IDS_SHOW_SOUNDS_DESC), NULL, showSounds != FALSE,
                [](int on) { ApplySpi(SPI_SETSHOWSOUNDS, on != 0, NULL); }).Enabled = soundsSupported;

    page.Group(Str(IDS_INTERACTION_KEYBOARD));
    AddBoolToggle(page, IDS_KEYBOARD_CUES, IDS_KEYBOARD_CUES_DESC, L"keyboard_20_regular", SPI_GETKEYBOARDCUES,
                  SPI_SETKEYBOARDCUES);
    AddToolToggle(page, IDS_OSK, IDS_OSK_DESC, L"keyboard_20_regular", L"osk.exe");
    AddStickyKeys(page);
    AddFilterKeys(page);
    AddAccessFlag<TOGGLEKEYS>(page, IDS_TOGGLE_KEYS, IDS_TOGGLE_KEYS_DESC, L"speaker_2_20_regular", SPI_GETTOGGLEKEYS,
                              SPI_SETTOGGLEKEYS, TKF_TOGGLEKEYSON);

    page.Group(Str(IDS_INTERACTION_MOUSE));
    AddMouseKeys(page);
    AddAccessTimeout(page);
}

#define FIREWALL_KEY L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy"
#define FIREWALL_RULES_KEY FIREWALL_KEY L"\\FirewallRules"

/* The firewall service watches the key, so a change works at once */
static void
SetFirewallSwitch(HWND owner, LPCWSTR name, DWORD value)
{
    static const LPCWSTR Profiles[] =
    {
        FIREWALL_KEY L"\\DomainProfile", FIREWALL_KEY L"\\StandardProfile", FIREWALL_KEY L"\\PublicProfile"
    };

    for (UINT i = 0; i < _countof(Profiles); i++)
    {
        LSTATUS result = RegSetKeyValueW(HKEY_LOCAL_MACHINE, Profiles[i], name, REG_DWORD, &value, sizeof(value));
        if (result != ERROR_SUCCESS)
        {
            ShowError(owner, (DWORD)result);
            return;
        }
    }
}

static std::wstring
RuleField(const std::wstring &rule, LPCWSTR name)
{
    const std::wstring start = std::wstring(L"|") + name + L"=";
    size_t at = rule.find(start), end;

    if (at == std::wstring::npos)
        return std::wstring();
    at += start.length();
    end = rule.find(L'|', at);
    return rule.substr(at, end == std::wstring::npos ? end : end - at);
}

static void
SetRuleAction(HWND owner, const std::wstring &value, bool allow)
{
    std::wstring rule = ReadString(HKEY_LOCAL_MACHINE, FIREWALL_RULES_KEY, value.c_str());
    const std::wstring action = L"|Action=" + RuleField(rule, L"Action") + L"|";
    size_t at = rule.find(action);
    LSTATUS result;

    if (at == std::wstring::npos)
        return;
    rule.replace(at, action.length(), allow ? L"|Action=Allow|" : L"|Action=Block|");
    result = RegSetKeyValueW(HKEY_LOCAL_MACHINE, FIREWALL_RULES_KEY, value.c_str(), REG_SZ, rule.c_str(),
                             (DWORD)((rule.length() + 1) * sizeof(WCHAR)));
    if (result != ERROR_SUCCESS)
        ShowError(owner, (DWORD)result);
}

void
BuildFirewall(PageBuilder &page)
{
    SettingsHost *host = page.Host;
    const bool admin = IsAdmin();
    const bool on = ReadDword(HKEY_LOCAL_MACHINE, FIREWALL_KEY L"\\PublicProfile", L"EnableFirewall", 1) != 0;
    UINT count = 0;
    HKEY key;

    page.Group();
    page.Toggle(Str(IDS_FIREWALL_ON), Str(IDS_FIREWALL_ON_DESC), L"shield_20_regular", on,
                [host](int value)
                {
                    SetFirewallSwitch(host->Window(), L"EnableFirewall", value != 0);
                    host->Refresh();
                }).Enabled = admin;
    page.Toggle(Str(IDS_FIREWALL_ASK), Str(IDS_FIREWALL_ASK_DESC), L"info_20_regular",
                ReadDword(HKEY_LOCAL_MACHINE, FIREWALL_KEY L"\\PublicProfile", L"DisableNotifications", 0) == 0,
                [host](int value) { SetFirewallSwitch(host->Window(), L"DisableNotifications", value == 0); })
        .Enabled = admin && on;

    page.Group(Str(IDS_FIREWALL_PROGRAMS));
    page.Text(Str(IDS_FIREWALL_PROGRAMS_DESC));
    if (page.Indexing)
        return;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, FIREWALL_RULES_KEY, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
    {
        WCHAR name[256];

        for (DWORD i = 0; ; i++)
        {
            DWORD length = _countof(name);
            LSTATUS result = RegEnumValueW(key, i, name, &length, NULL, NULL, NULL, NULL);

            if (result != ERROR_SUCCESS)
                break;
            /* The answers to the questions of the firewall; the others belong to programs */
            if (wcsncmp(name, L"LinOS-Ask-", 10) != 0)
                continue;
            const std::wstring value = name, rule = ReadString(HKEY_LOCAL_MACHINE, FIREWALL_RULES_KEY, name);
            if (RuleField(rule, L"App").empty())
                continue;
            page.Toggle(RuleField(rule, L"Name"), RuleField(rule, L"App"), L"apps_20_regular",
                        RuleField(rule, L"Action") == L"Allow",
                        [host, value](int allow) { SetRuleAction(host->Window(), value, allow != 0); })
                .Enabled = admin && on;
            count++;
        }
        RegCloseKey(key);
    }
    if (count == 0)
        page.Text(Str(IDS_FIREWALL_NONE));
}

void
BuildPrivacy(PageBuilder &page)
{
    page.Group();
    page.Navigate(Str(IDS_PAGE_FIREWALL), Str(IDS_FIREWALL_DESC), L"shield_20_regular", PageId::Firewall);
    page.Group(Str(IDS_ACTIVITY));
    page.Toggle(Str(IDS_TRACK_DOCS), Str(IDS_TRACK_DOCS_DESC), L"history_20_regular",
                ReadDword(HKEY_CURRENT_USER, ADVANCED_KEY, L"Start_TrackDocs", 1) != 0,
                [](int on)
                {
                    WriteDword(HKEY_CURRENT_USER, ADVANCED_KEY, L"Start_TrackDocs", on != 0);
                    if (!on)
                        SHAddToRecentDocs(SHARD_PIDL, NULL);
                    BroadcastSetting(L"TraySettings");
                });
    page.Toggle(Str(IDS_TRACK_PROGS), Str(IDS_TRACK_PROGS_DESC), L"apps_list_20_regular",
                ReadDword(HKEY_CURRENT_USER, ADVANCED_KEY, L"Start_TrackProgs", 1) != 0,
                [](int on)
                {
                    WriteDword(HKEY_CURRENT_USER, ADVANCED_KEY, L"Start_TrackProgs", on != 0);
                    if (!on)
                        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\ReactOS\\StartMenu2\\RecentApps");
                    BroadcastSetting(L"TraySettings");
                });
    page.Button(Str(IDS_CLEAR_RECENT), Str(IDS_CLEAR_RECENT_DESC), L"delete_20_regular", Str(IDS_CLEAR),
                [](int) { SHAddToRecentDocs(SHARD_PIDL, NULL); });
}

static std::wstring
UpdateCheckTime()
{
    ULONGLONG value = 0;
    DWORD size = sizeof(value);
    FILETIME utc, local;
    SYSTEMTIME system;
    WCHAR date[64], time[64];

    if (RegGetValueW(HKEY_LOCAL_MACHINE, UPDATE_KEY, L"LastCheck", RRF_RT_REG_QWORD, NULL, &value, &size) !=
            ERROR_SUCCESS ||
        value == 0)
    {
        return Str(IDS_UPDATE_NEVER);
    }

    utc.dwLowDateTime = (DWORD)value;
    utc.dwHighDateTime = (DWORD)(value >> 32);
    if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &system) ||
        !GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &system, NULL, date, _countof(date), NULL) ||
        !GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &system, NULL, time, _countof(time)))
    {
        return Str(IDS_UPDATE_NEVER);
    }
    return Printf(L"%s %s", date, time);
}

static void
ReadInstalledRelease(std::wstring &version, ULONG &build)
{
    WCHAR path[MAX_PATH];
    CHAR text[512];
    DWORD read = 0;
    HANDLE file;
    PCSTR line, end, number;

    build = 0;
    version.clear();
    if (!GetWindowsDirectoryW(path, _countof(path)) || wcscat_s(path, _countof(path), UPDATE_INVENTORY) != 0)
        return;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    if (!ReadFile(file, text, sizeof(text) - 1, &read, NULL))
        read = 0;
    CloseHandle(file);
    text[read] = '\0';

    if (strncmp(text, "; LiberNT ", 10) == 0)
    {
        line = text + 10;
        end = strpbrk(line, "\r\n");
        version.assign(line, end ? end : line + strlen(line));
    }
    number = strstr(text, "\n; Build ");
    if (number)
        build = strtoul(number + 9, NULL, 10);
    /* LinOS releases are numbered 0.<build / 100>.<build % 100> */
    if (build >= 100)
        version = Printf(L"0.%lu.%lu", build / 100, build % 100);
}

static std::wstring
StagedUpdate()
{
    WCHAR path[MAX_PATH], name[128] = L"";

    if (!GetEnvironmentVariableW(L"SystemDrive", path, MAX_PATH - _countof(UPDATE_REQUEST)) ||
        wcscat_s(path, _countof(path), UPDATE_REQUEST) != 0 ||
        GetPrivateProfileIntW(L"Upgrade", L"TagId", 0, path) == 0)
    {
        return std::wstring();
    }
    GetPrivateProfileStringW(L"Upgrade", L"TagName", L"", name, _countof(name), path);
    return name;
}

enum class UpdateCheck
{
    None,
    Running,
    Finished,
    Failed
};

static UpdateCheck CheckState = UpdateCheck::None;
static bool CheckAnswered;

/* The newer release that the last check found, by this page or by the agent */
static std::wstring
OfferedUpdate(ULONG build)
{
    ULONG latest = ReadDword(HKEY_LOCAL_MACHINE, UPDATE_KEY, L"LatestBuild", 0);

    if (build == 0 || latest <= build)
        return std::wstring();
    return ReadString(HKEY_LOCAL_MACHINE, UPDATE_KEY, L"LatestName");
}

/* Has the update program look without showing its window. The results are in the registry */
static void
RunUpdateCheck()
{
    SHELLEXECUTEINFOW info = { sizeof(info) };
    ULONGLONG start = GetTickCount64(), taken;
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    DWORD code = ERROR_TIMEOUT;

    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    info.lpFile = L"lntupdate.exe";
    info.lpParameters = L"/check";
    info.nShow = SW_HIDE;
    if (ShellExecuteExW(&info) && info.hProcess)
    {
        if (WaitForSingleObject(info.hProcess, 150 * 1000) != WAIT_OBJECT_0 || !GetExitCodeProcess(info.hProcess, &code))
            code = ERROR_TIMEOUT;
        CloseHandle(info.hProcess);
    }
    if (SUCCEEDED(com))
        CoUninitialize();
    /* An answer that comes at once would only make the page flicker */
    taken = GetTickCount64() - start;
    if (taken < 1500)
        Sleep((DWORD)(1500 - taken));
    CheckAnswered = code == ERROR_SUCCESS;
}

std::wstring
UpdateStatus()
{
    std::wstring staged = StagedUpdate();
    std::wstring version, offered;
    ULONG build = 0;

    if (staged.empty())
    {
        ReadInstalledRelease(version, build);
        offered = OfferedUpdate(build);
        if (!offered.empty())
            return Format(IDS_UPDATE_AVAILABLE_NAME, offered.c_str());
    }
    return staged.empty() ? Format(IDS_UPDATE_LAST_CHECK, UpdateCheckTime().c_str()) : Str(IDS_UPDATE_RESTART);
}

void
BuildUpdate(PageBuilder &page)
{
    SettingsHost *host = page.Host;
    std::wstring staged = page.Indexing ? std::wstring() : StagedUpdate();
    std::wstring version, offered, title, detail;
    ULONG build = 0;
    bool admin = IsAdmin(), busy = !page.Indexing && CheckState == UpdateCheck::Running;

    if (!page.Indexing)
    {
        ReadInstalledRelease(version, build);
        offered = OfferedUpdate(build);
    }

    title = Str(IDS_UPDATE_TITLE);
    detail = Format(IDS_UPDATE_LAST_CHECK, page.Indexing ? L"" : UpdateCheckTime().c_str());
    if (busy)
    {
        title = Str(IDS_UPDATE_CHECKING);
        detail = Str(IDS_UPDATE_CHECKING_DESC);
    }
    else if (!staged.empty())
    {
        title = Str(IDS_UPDATE_RESTART);
        detail = Format(IDS_UPDATE_STAGED, staged.c_str());
    }
    else if (!page.Indexing && CheckState == UpdateCheck::Failed)
    {
        title = Str(IDS_UPDATE_CHECK_FAILED);
        detail = Str(IDS_UPDATE_CHECK_FAILED_DESC);
    }
    else if (!offered.empty())
    {
        title = Format(IDS_UPDATE_AVAILABLE_NAME, offered.c_str());
        detail = Str(IDS_UPDATE_AVAILABLE_DESC);
    }
    else if (!page.Indexing && CheckState == UpdateCheck::Finished)
    {
        title = Str(IDS_UPDATE_CURRENT);
    }
    page.Hero(title, detail, L"arrow_sync_circle_20_regular").Busy = busy;

    if (!busy && (!staged.empty() || !offered.empty()))
    {
        page.Button(Str(staged.empty() ? IDS_UPDATE_INSTALL : IDS_UPDATE_RESTART), Str(IDS_UPDATE_INSTALL_DESC),
                    L"arrow_download_20_regular", Str(staged.empty() ? IDS_UPDATE_INSTALL_BUTTON : IDS_UPDATE_OPEN_BUTTON),
                    [](int) { Launch(L"lntupdate.exe"); }).Enabled = admin;
    }
    page.Button(Str(IDS_UPDATE_CHECK), Str(IDS_UPDATE_CHECK_DESC), L"arrow_sync_20_regular",
                Str(busy ? IDS_UPDATE_CHECKING_BUTTON : IDS_UPDATE_CHECK_BUTTON),
                [host](int)
                {
                    if (CheckState == UpdateCheck::Running)
                        return;
                    CheckState = UpdateCheck::Running;
                    host->Refresh();
                    host->RunJob([]() { RunUpdateCheck(); },
                                 [host]()
                                 {
                                     CheckState = CheckAnswered ? UpdateCheck::Finished : UpdateCheck::Failed;
                                     host->Refresh();
                                 });
                }).Enabled = admin && !busy;

    page.Group(Str(IDS_UPDATE_INSTALLED));
    page.Info(Str(IDS_UPDATE_VERSION), version.empty() ? Str(IDS_UPDATE_EARLIER) : version, L"info_20_regular");
    page.Info(Str(IDS_UPDATE_BUILD), build ? Printf(L"%lu", build) : Str(IDS_UPDATE_LOCAL_BUILD));

    page.Group(Str(IDS_UPDATE_OPTIONS));
    page.Toggle(Str(IDS_UPDATE_AUTOMATIC), Str(IDS_UPDATE_AUTOMATIC_DESC), L"arrow_sync_20_regular",
                ReadDword(HKEY_LOCAL_MACHINE, UPDATE_KEY, L"Enabled", 1) != 0,
                [host](int on)
                {
                    if (!WriteDword(HKEY_LOCAL_MACHINE, UPDATE_KEY, L"Enabled", on != 0))
                        ShowError(host->Window(), ERROR_ACCESS_DENIED);
                }).Enabled = admin;
}
