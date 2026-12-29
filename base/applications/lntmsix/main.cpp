/*
 * PROJECT:     LinOS NT App Package Installer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Windows of the installer and its command line
 * COPYRIGHT:   Copyright 2026 LinOS NT contributors
 *
 * lntmsix [/quiet] <package>, lntmsix /uninstall <name> [/quiet]
 */

#include "package.hpp"
#include "resource.h"

#include <commctrl.h>
#include <objidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <gdiplus.h>

#include <stdarg.h>
#include <stdio.h>

using namespace lntmsix;

namespace
{

HINSTANCE Instance;

std::wstring Text(UINT id, ...)
{
    wchar_t format[1024]{};
    LoadStringW(Instance, id, format, ARRAYSIZE(format));
    wchar_t *text = nullptr;
    va_list arguments;
    va_start(arguments, id);
    FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ALLOCATE_BUFFER, format, 0, 0,
                   reinterpret_cast<wchar_t *>(&text), 0, &arguments);
    va_end(arguments);
    std::wstring result = text ? text : format;
    LocalFree(text);
    return result;
}

std::wstring ErrorText(HRESULT hr)
{
    switch (hr)
    {
        case E_NOT_A_PACKAGE:           return Text(IDS_ERROR_PACKAGE);
        case E_STORE_APP:               return Text(IDS_ERROR_STORE);
        case E_WRONG_MACHINE:           return Text(IDS_ERROR_MACHINE);
        case E_PUBLISHER_MISMATCH:      return Text(IDS_ERROR_PUBLISHER);
        case E_NO_APPLICATION:          return Text(IDS_ERROR_NO_APP);
        case E_ENCRYPTED:               return Text(IDS_ERROR_ENCRYPTED);
        case TRUST_E_NOSIGNATURE:
        case TRUST_E_SUBJECT_FORM_UNKNOWN:
        case TRUST_E_PROVIDER_UNKNOWN:  return Text(IDS_ERROR_UNSIGNED);
        case TRUST_E_BAD_DIGEST:        return Text(IDS_ERROR_CHANGED);
        case CERT_E_UNTRUSTEDROOT:
        case CERT_E_CHAINING:
        case TRUST_E_SUBJECT_NOT_TRUSTED:
        case TRUST_E_EXPLICIT_DISTRUST: return Text(IDS_ERROR_UNTRUSTED);
        case CERT_E_EXPIRED:            return Text(IDS_ERROR_EXPIRED);
        case HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION):
        case HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED): return Text(IDS_ERROR_IN_USE);
        case HRESULT_FROM_WIN32(ERROR_DISK_FULL):
        case HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL): return Text(IDS_ERROR_SPACE);
    }
    wchar_t *system = nullptr;
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, hr, 0,
                   reinterpret_cast<wchar_t *>(&system), 0, nullptr);
    wchar_t code[16];
    wsprintfW(code, L"0x%08lX", hr);
    const std::wstring result = Text(IDS_ERROR_OTHER, code, system ? system : L"");
    LocalFree(system);
    return result;
}

HICON LogoIcon(const std::vector<BYTE> &image)
{
    HICON icon = nullptr;
    IStream *stream = image.empty() ? nullptr : SHCreateMemStream(image.data(), static_cast<UINT>(image.size()));
    if (stream)
    {
        Gdiplus::Bitmap bitmap(stream, FALSE);
        const int size = GetSystemMetrics(SM_CXICON);
        Gdiplus::Bitmap scaled(size, size, PixelFormat32bppARGB);
        if (bitmap.GetLastStatus() == Gdiplus::Ok)
        {
            Gdiplus::Graphics graphics(&scaled);
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            graphics.DrawImage(&bitmap, 0, 0, size, size);
            scaled.GetHICON(&icon);
        }
        stream->Release();
    }
    return icon ? icon : LoadIconW(Instance, MAKEINTRESOURCEW(IDI_LNTMSIX));
}

/* A task that runs beside its window */
struct Work
{
    HRESULT (*Run)(Work &work);
    std::wstring File;
    Package App;
    Progress State;
    std::wstring Launch;
    std::wstring Parameters;
    HRESULT Result = E_FAIL;
    HANDLE Thread = nullptr;
    bool Marquee = false;
};

HRESULT RunOpen(Work &work) { return OpenPackage(work.File, work.App); }
HRESULT RunInstall(Work &work) { return InstallPackage(work.App, work.State, work.Launch, work.Parameters); }

DWORD WINAPI WorkThread(void *parameter)
{
    Work &work = *static_cast<Work *>(parameter);
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    work.Result = work.Run(work);
    if (SUCCEEDED(hr))
        CoUninitialize();
    return 0;
}

HRESULT CALLBACK WorkCallback(HWND window, UINT message, WPARAM wParam, LPARAM, LONG_PTR data)
{
    Work &work = *reinterpret_cast<Work *>(data);
    switch (message)
    {
        case TDN_CREATED:
            if (work.Marquee)
            {
                SendMessageW(window, TDM_SET_MARQUEE_PROGRESS_BAR, TRUE, 0);
                SendMessageW(window, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 40);
            }
            break;
        case TDN_TIMER:
            if (WaitForSingleObject(work.Thread, 0) == WAIT_OBJECT_0)
                SendMessageW(window, TDM_CLICK_BUTTON, IDCANCEL, 0);
            else if (!work.Marquee)
                SendMessageW(window, TDM_SET_PROGRESS_BAR_POS, work.State.Percent, 0);
            break;
        case TDN_BUTTON_CLICKED:
            /* The window stays until the thread has cleaned up */
            if (wParam == IDCANCEL && WaitForSingleObject(work.Thread, 0) != WAIT_OBJECT_0)
            {
                InterlockedExchange(&work.State.Cancelled, 1);
                return S_FALSE;
            }
            break;
    }
    return S_OK;
}

HRESULT RunWork(Work &work, bool quiet, HICON icon, const std::wstring &heading, const std::wstring &text)
{
    work.State.Percent = work.State.Cancelled = 0;
    work.Thread = CreateThread(nullptr, 0, WorkThread, &work, 0, nullptr);
    if (!work.Thread)
        return HRESULT_FROM_WIN32(GetLastError());
    if (!quiet)
    {
        const std::wstring title = Text(IDS_TITLE);
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hInstance = Instance;
        config.dwFlags = TDF_USE_HICON_MAIN | TDF_CALLBACK_TIMER | TDF_CAN_BE_MINIMIZED |
                         (work.Marquee ? TDF_SHOW_MARQUEE_PROGRESS_BAR : TDF_SHOW_PROGRESS_BAR);
        config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        config.hMainIcon = icon;
        config.pszWindowTitle = title.c_str();
        config.pszMainInstruction = heading.c_str();
        config.pszContent = text.c_str();
        config.pfCallback = WorkCallback;
        config.lpCallbackData = reinterpret_cast<LONG_PTR>(&work);
        TaskDialogIndirect(&config, nullptr, nullptr, nullptr);
    }
    WaitForSingleObject(work.Thread, INFINITE);
    CloseHandle(work.Thread);
    return work.Result;
}

/* Shows a message with one button of its own; TRUE when it was chosen */
bool Ask(HICON icon, PCWSTR systemIcon, const std::wstring &heading, const std::wstring &text, UINT button, const std::wstring &note)
{
    const std::wstring title = Text(IDS_TITLE), caption = button ? Text(button) : std::wstring();
    const TASKDIALOG_BUTTON buttons[] = { { IDYES, caption.c_str() } };
    TASKDIALOGCONFIG config{};
    int pressed = 0;
    config.cbSize = sizeof(config);
    config.hInstance = Instance;
    config.dwFlags = (icon ? TDF_USE_HICON_MAIN : 0) | TDF_ALLOW_DIALOG_CANCELLATION;
    config.dwCommonButtons = button && button != IDS_BUTTON_OPEN ? TDCBF_CANCEL_BUTTON : TDCBF_CLOSE_BUTTON;
    if (icon)
        config.hMainIcon = icon;
    else
        config.pszMainIcon = systemIcon;
    config.pszWindowTitle = title.c_str();
    config.pszMainInstruction = heading.c_str();
    config.pszContent = text.c_str();
    config.pszFooter = note.empty() ? nullptr : note.c_str();
    if (button)
    {
        config.pButtons = buttons;
        config.cButtons = ARRAYSIZE(buttons);
        config.nDefaultButton = IDYES;
    }
    return SUCCEEDED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr)) && pressed == IDYES;
}

int Install(const std::wstring &file, bool quiet)
{
    Work work;
    work.Run = RunOpen;
    work.File = file;
    work.Marquee = true;
    HRESULT hr = RunWork(work, quiet, LoadIconW(Instance, MAKEINTRESOURCEW(IDI_LNTMSIX)), Text(IDS_CHECKING),
                         Text(IDS_CHECKING_TEXT, PathFindFileNameW(file.c_str())));
    if (work.State.Cancelled)
    {
        ClosePackage(work.App);
        return ERROR_CANCELLED;
    }
    if (FAILED(hr))
    {
        if (!quiet)
            Ask(nullptr, TD_ERROR_ICON, Text(IDS_FAILED), ErrorText(hr), 0, std::wstring());
        return hr;
    }

    const HICON icon = LogoIcon(work.App.LogoImage);
    const std::wstring name = work.App.DisplayName;
    std::wstring installed;
    const bool update = InstalledPackageName(work.App.Name, installed);
    if (!quiet)
    {
        std::wstring note;
        for (const std::wstring &dependency : work.App.Dependencies)
        {
            /* The Visual C++ libraries are part of the system */
            if (_wcsnicmp(dependency.c_str(), L"Microsoft.VCLibs", 16) != 0)
                note = Text(IDS_FRAMEWORK_NOTE, dependency.c_str());
        }
        wchar_t size[64]{};
        StrFormatByteSizeW(work.App.Size, size, ARRAYSIZE(size));
        if (!Ask(icon, nullptr, Text(update ? IDS_ASK_UPDATE : IDS_ASK, name.c_str()),
                 Text(IDS_ASK_TEXT, work.App.Signer.c_str(), work.App.Version.c_str(), size),
                 update ? IDS_BUTTON_UPDATE : IDS_BUTTON_INSTALL, note.empty() ? Text(IDS_ASK_NOTE) : note))
        {
            ClosePackage(work.App);
            return ERROR_CANCELLED;
        }
    }

    work.Run = RunInstall;
    work.Marquee = false;
    hr = RunWork(work, quiet, icon, Text(IDS_INSTALLING, name.c_str()), Text(IDS_INSTALLING_TEXT));
    ClosePackage(work.App);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return ERROR_CANCELLED;
    if (quiet)
        return FAILED(hr) ? hr : 0;
    if (FAILED(hr))
    {
        Ask(nullptr, TD_ERROR_ICON, Text(IDS_FAILED), ErrorText(hr), 0, std::wstring());
        return hr;
    }
    const bool open = !work.Launch.empty();
    if (Ask(icon, nullptr, Text(IDS_DONE, name.c_str()), Text(IDS_DONE_TEXT), open ? IDS_BUTTON_OPEN : 0, std::wstring()) && open)
    {
        const std::wstring directory = work.Launch.substr(0, work.Launch.rfind(L'\\'));
        ShellExecuteW(nullptr, nullptr, work.Launch.c_str(), work.Parameters.c_str(), directory.c_str(), SW_SHOWNORMAL);
    }
    return 0;
}

int Uninstall(const std::wstring &package, bool quiet)
{
    std::wstring name;
    if (InstalledPackageName(package, name) && !quiet &&
        !Ask(nullptr, TD_WARNING_ICON, Text(IDS_ASK_REMOVE, name.c_str()), Text(IDS_ASK_REMOVE_TEXT), IDS_BUTTON_REMOVE, std::wstring()))
        return ERROR_CANCELLED;
    const HRESULT hr = RemovePackage(package);
    if (!quiet)
    {
        if (FAILED(hr))
            Ask(nullptr, TD_ERROR_ICON, Text(IDS_FAILED), ErrorText(hr), 0, std::wstring());
        else
            Ask(nullptr, TD_INFORMATION_ICON, Text(IDS_REMOVED, name.c_str()), std::wstring(), 0, std::wstring());
    }
    return FAILED(hr) ? hr : 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    Instance = instance;
    int count = 0;
    PWSTR *arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    std::wstring file;
    bool quiet = false, remove = false;
    for (int index = 1; arguments && index < count; ++index)
    {
        if (!_wcsicmp(arguments[index], L"/quiet"))
            quiet = true;
        else if (!_wcsicmp(arguments[index], L"/uninstall"))
            remove = true;
        else
            file = arguments[index];
    }
    LocalFree(arguments);

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput startup;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &startup, nullptr);
    int result = ERROR_INVALID_PARAMETER;
    if (!file.empty())
        result = remove ? Uninstall(file, quiet) : Install(file, quiet);
    else if (!quiet)
        Ask(nullptr, TD_INFORMATION_ICON, Text(IDS_TITLE), Text(IDS_USAGE), 0, std::wstring());
    if (token)
        Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    return result;
}
