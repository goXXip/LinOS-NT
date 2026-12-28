/*
 * PROJECT:     LiberNT Service Control Manager
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Boot configuration status reported through NotifyBootConfigStatus
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "services.h"
#include <ndk/cmfuncs.h>
#include <ndk/exfuncs.h>
#include <strsafe.h>
#include <sddl.h>
#include <reason.h>
#include <winnls.h>

#define NDEBUG
#include <debug.h>

#define SCM_BOOT_STATE      L"EFI\\LiberNT\\Boot\\boot.state"
#define SCM_BOOT_STATE_GOOD "Starts=0\r\n"

static LONG ScmBootAccepted;
static LONG ScmBootStartsReset;
static BOOL ScmLastKnownGoodEnabled;

/* Last Known Good is off unless enabled when the service control manager starts. */
VOID
ScmReadBootConfigPolicy(VOID)
{
    DWORD Enabled = 0;
    DWORD Size = sizeof(Enabled);
    DWORD Type;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Configuration Manager\\LastKnownGood",
                      0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
    {
        return;
    }
    if (RegQueryValueExW(Key, L"Enabled", NULL, &Type, (LPBYTE)&Enabled, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD && Enabled == 1)
    {
        ScmLastKnownGoodEnabled = TRUE;
    }
    RegCloseKey(Key);
}

/* The kernel marks a start with a new display driver in this file; see IopGuardDisplayStart. */
static
VOID
ScmClearStartMark(VOID)
{
    static const CHAR Good = '0';
    WCHAR Path[MAX_PATH];
    UINT Length = GetSystemWindowsDirectoryW(Path, ARRAYSIZE(Path));
    HANDLE File;
    DWORD Done;

    if (Length == 0 || Length >= ARRAYSIZE(Path) || FAILED(StringCchCatW(Path, ARRAYSIZE(Path), L"\\bootstart.dat")))
        return;
    File = CreateFileW(Path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    if (!WriteFile(File, &Good, sizeof(Good), &Done, NULL) || !FlushFileBuffers(File))
        DPRINT1("SERVICES: clearing the start mark failed (error %lu)\n", GetLastError());
    CloseHandle(File);
}

/* The boot manager counts the starts that did not finish in boot.state on the system partition. */
static
VOID
ScmResetBootStarts(VOID)
{
    CHAR State[sizeof(SCM_BOOT_STATE_GOOD) - 1];
    WCHAR SystemPartition[MAX_PATH];
    WCHAR Path[MAX_PATH + 64];
    DWORD Size = sizeof(SystemPartition) - sizeof(WCHAR);
    DWORD Type, Done;
    HANDLE File;
    HKEY Key;
    LONG Error;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return;
    ZeroMemory(SystemPartition, sizeof(SystemPartition));
    Error = RegQueryValueExW(Key, L"SystemPartition", NULL, &Type, (LPBYTE)SystemPartition, &Size);
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS || Type != REG_SZ || SystemPartition[0] != L'\\' ||
        FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"\\\\?\\GLOBALROOT%s\\%s", SystemPartition, SCM_BOOT_STATE)))
    {
        return;
    }

    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;

    if (!ReadFile(File, State, sizeof(State), &Done, NULL) || Done != sizeof(State) ||
        memcmp(State, SCM_BOOT_STATE_GOOD, sizeof(State)) != 0)
    {
        if (SetFilePointer(File, 0, NULL, FILE_BEGIN) != 0 ||
            !WriteFile(File, SCM_BOOT_STATE_GOOD, sizeof(State), &Done, NULL) || Done != sizeof(State) ||
            !FlushFileBuffers(File))
        {
            DPRINT1("SERVICES: resetting the boot starts failed (error %lu)\n", GetLastError());
        }
    }
    CloseHandle(File);
}

/* A box from a service does not reach the desktop of the user; the shell shows this text. The key lasts until the
 * next start. */
static
VOID
ScmPublishNotice(
    _In_ PCWSTR Text)
{
    HKEY Key;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\BootRecovery\\Notice", 0, NULL,
                        REG_OPTION_VOLATILE, KEY_SET_VALUE, NULL, &Key, NULL) != ERROR_SUCCESS)
    {
        return;
    }
    RegSetValueExW(Key, L"Text", 0, REG_SZ, (const BYTE *)Text, (DWORD)(wcslen(Text) + 1) * sizeof(WCHAR));
    RegCloseKey(Key);
}

/* The kernel disabled a driver that stopped the previous start; whoever signs in is told once. */
static
VOID
ScmReportDisabledDriver(VOID)
{
    static const PCWSTR Values[] = { L"DisabledService", L"DisabledDriver", L"PreviousStart", L"BugCheckCode" };
    WCHAR Service[64], Driver[64];
    DWORD PreviousStart = 0, BugCheckCode = 0;
    DWORD Size, Type, i;
    PWSTR Text;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\BootRecovery", 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
    {
        return;
    }

    ZeroMemory(Service, sizeof(Service));
    ZeroMemory(Driver, sizeof(Driver));
    Size = sizeof(Service) - sizeof(WCHAR);
    if (RegQueryValueExW(Key, L"DisabledService", NULL, &Type, (LPBYTE)Service, &Size) != ERROR_SUCCESS ||
        Type != REG_SZ || Service[0] == UNICODE_NULL)
    {
        RegCloseKey(Key);
        return;
    }
    Size = sizeof(Driver) - sizeof(WCHAR);
    if (RegQueryValueExW(Key, L"DisabledDriver", NULL, &Type, (LPBYTE)Driver, &Size) != ERROR_SUCCESS || Type != REG_SZ)
        StringCchCopyW(Driver, ARRAYSIZE(Driver), Service);
    Size = sizeof(PreviousStart);
    RegQueryValueExW(Key, L"PreviousStart", NULL, &Type, (LPBYTE)&PreviousStart, &Size);
    Size = sizeof(BugCheckCode);
    RegQueryValueExW(Key, L"BugCheckCode", NULL, &Type, (LPBYTE)&BugCheckCode, &Size);
    for (i = 0; i < ARRAYSIZE(Values); i++)
        RegDeleteValueW(Key, Values[i]);
    RegCloseKey(Key);

    DPRINT1("SERVICES: driver %S (service %S) was disabled after stop 0x%08lx\n", Driver, Service, BugCheckCode);

    Text = HeapAlloc(GetProcessHeap(), 0, 1024 * sizeof(WCHAR));
    if (Text == NULL)
        return;
    if (BugCheckCode == 0)
    {
        if (FAILED(StringCchPrintfW(Text, 1024,
                                    PRIMARYLANGID(GetSystemDefaultUILanguage()) == LANG_TURKISH ?
                                    L"Yeni ekran s\x00FCr\x00FC" L"c\x00FCs\x00FC (%s) g\x00F6r\x00FCnt\x00FC vermedi ya da sistemin "
                                    L"a\x00E7\x0131lmas\x0131n\x0131 engelledi.\n\n"
                                    L"LinOS bu s\x00FCr\x00FC" L"c\x00FCy\x00FC kapatt\x0131 ve temel ekran s\x00FCr\x00FC" L"c\x00FCs\x00FCyle "
                                    L"a\x00E7\x0131ld\x0131. Ba\x015Fka bir s\x00FCr\x00FCm deneyebilirsiniz.\n\n"
                                    L"Ayn\x0131 s\x00FCr\x00FC" L"c\x00FCy\x00FC yeniden denemek i\x00E7in %s hizmetinin Start "
                                    L"de\x011F" L"erini %lu yap\x0131n." :
                                    L"The new display driver (%s) showed no picture or kept the system from starting.\n\n"
                                    L"LinOS disabled it and started with the basic display driver. You can try another "
                                    L"version.\n\nTo try the same driver again, set the Start value of the service %s back "
                                    L"to %lu.",
                                    Driver, Service, PreviousStart)))
        {
            HeapFree(GetProcessHeap(), 0, Text);
            return;
        }
    }
    else if (FAILED(StringCchPrintfW(Text, 1024,
                                L"LinOS could not start last time because the driver %s stopped it "
                                L"(stop code 0x%08lX).\n\n"
                                L"LinOS disabled the %s service so it could start. The devices that use "
                                L"this driver do not work until it is updated or removed.\n\n"
                                L"To try the driver again, set the Start value of the service back to %lu.",
                                Driver, BugCheckCode, Service, PreviousStart)))
    {
        HeapFree(GetProcessHeap(), 0, Text);
        return;
    }

    ScmPublishNotice(Text);
    HeapFree(GetProcessHeap(), 0, Text);
}

#define SCM_DISPLAY_PROVEN      L"DisplayProven"
#define SCM_DISPLAY_CONFIRM     L"ConfirmDisplay"
#define SCM_DISPLAY_START_WAY   L"DisplayStartWay"
#define SCM_DISPLAY_START_WAYS  3   /* as in ioinit.c */
#define SCM_MAX_NEW_DISPLAYS    4
#define SCM_SHELL_TIMEOUT       180000
#define SCM_ANSWER_TIMEOUT      90000

typedef struct _SCM_NEW_DISPLAY
{
    WCHAR Service[64];
    WCHAR Image[MAX_PATH * 2];
    DWORD Start;
} SCM_NEW_DISPLAY;

static
BOOL
ScmReadKeyText(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_writes_(Length) PWSTR Text,
    _In_ DWORD Length)
{
    DWORD Type, Size = (Length - 1) * sizeof(WCHAR);

    ZeroMemory(Text, Length * sizeof(WCHAR));
    return RegQueryValueExW(Key, Name, NULL, &Type, (LPBYTE)Text, &Size) == ERROR_SUCCESS &&
           (Type == REG_SZ || Type == REG_EXPAND_SZ);
}

/* Display drivers from outside the system that run a device and that nobody has seen working. ioinit.c in the
 * kernel turns the same drivers off after a start that did not finish. */
static
DWORD
ScmFindNewDisplayDrivers(
    _Out_writes_(SCM_MAX_NEW_DISPLAYS) SCM_NEW_DISPLAY *Drivers)
{
    static const PCWSTR BuiltIn[] =
    {
        L"BasicDisplay", L"BasicRender", L"qemuvga", L"rdpvdd", L"hypervvid", L"hdgfx"
    };
    WCHAR Name[256], Group[64], Proven[MAX_PATH * 2];
    DWORD Index, i, Length, Size, Type, Devices, Count = 0;
    HKEY Services, Key, Enum;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services", 0, KEY_ENUMERATE_SUB_KEYS,
                      &Services) != ERROR_SUCCESS)
    {
        return 0;
    }

    for (Index = 0; Count < SCM_MAX_NEW_DISPLAYS; Index++)
    {
        SCM_NEW_DISPLAY *Driver = &Drivers[Count];
        LONG Error;

        Length = ARRAYSIZE(Name);
        Error = RegEnumKeyExW(Services, Index, Name, &Length, NULL, NULL, NULL, NULL);
        if (Error == ERROR_NO_MORE_ITEMS)
            break;
        if (Error != ERROR_SUCCESS || Length >= ARRAYSIZE(Driver->Service))
            continue;
        for (i = 0; i < ARRAYSIZE(BuiltIn); i++)
        {
            if (_wcsicmp(Name, BuiltIn[i]) == 0)
                break;
        }
        if (i < ARRAYSIZE(BuiltIn) ||
            RegOpenKeyExW(Services, Name, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        {
            continue;
        }

        Devices = 0;
        if (RegOpenKeyExW(Key, L"Enum", 0, KEY_QUERY_VALUE, &Enum) == ERROR_SUCCESS)
        {
            Size = sizeof(Devices);
            if (RegQueryValueExW(Enum, L"Count", NULL, &Type, (LPBYTE)&Devices, &Size) != ERROR_SUCCESS ||
                Type != REG_DWORD)
            {
                Devices = 0;
            }
            RegCloseKey(Enum);
        }

        Size = sizeof(Driver->Start);
        if (Devices != 0 &&
            ScmReadKeyText(Key, L"Group", Group, ARRAYSIZE(Group)) && _wcsicmp(Group, L"Video") == 0 &&
            RegQueryValueExW(Key, L"Start", NULL, &Type, (LPBYTE)&Driver->Start, &Size) == ERROR_SUCCESS &&
            Type == REG_DWORD && Driver->Start != SERVICE_DISABLED && Driver->Start != SERVICE_BOOT_START &&
            ScmReadKeyText(Key, L"ImagePath", Driver->Image, ARRAYSIZE(Driver->Image)) &&
            !(ScmReadKeyText(Key, SCM_DISPLAY_PROVEN, Proven, ARRAYSIZE(Proven)) &&
              _wcsicmp(Proven, Driver->Image) == 0))
        {
            StringCchCopyW(Driver->Service, ARRAYSIZE(Driver->Service), Name);
            Count++;
        }
        RegCloseKey(Key);
    }
    RegCloseKey(Services);
    return Count;
}

static
HANDLE
ScmCreateDisplayEvent(
    _In_ PCWSTR Name)
{
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes), NULL, FALSE };
    HANDLE Event;

    /* The shell of whoever signed in may signal it */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x100002;;;IU)",
                                                              SDDL_REVISION_1, &Attributes.lpSecurityDescriptor, NULL))
    {
        return NULL;
    }
    Event = CreateEventW(&Attributes, TRUE, FALSE, Name);
    LocalFree(Attributes.lpSecurityDescriptor);
    return Event;
}

static
VOID
ScmSettleDisplayDriver(
    _In_ const SCM_NEW_DISPLAY *Driver,
    _In_ BOOL Good,
    _In_ BOOL TryNextWay)
{
    DWORD Disabled = SERVICE_DISABLED, Zero = 0, Way = 0, Type, Size = sizeof(Way);
    WCHAR Path[128];
    HKEY Key;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"SYSTEM\\CurrentControlSet\\Services\\%s", Driver->Service);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
        return;
    if (Good)
    {
        RegSetValueExW(Key, SCM_DISPLAY_PROVEN, 0, REG_SZ, (const BYTE *)Driver->Image,
                       (DWORD)(wcslen(Driver->Image) + 1) * sizeof(WCHAR));
        RegCloseKey(Key);
        return;
    }
    if (RegQueryValueExW(Key, SCM_DISPLAY_START_WAY, NULL, &Type, (LPBYTE)&Way, &Size) != ERROR_SUCCESS || Type != REG_DWORD)
        Way = 0;
    if (TryNextWay && Way + 1 < SCM_DISPLAY_START_WAYS)
    {
        Way++;
        RegSetValueExW(Key, SCM_DISPLAY_START_WAY, 0, REG_DWORD, (const BYTE *)&Way, sizeof(Way));
        RegFlushKey(Key);
        RegCloseKey(Key);
        return;
    }
    RegSetValueExW(Key, SCM_DISPLAY_START_WAY, 0, REG_DWORD, (const BYTE *)&Zero, sizeof(Zero));
    RegSetValueExW(Key, L"Start", 0, REG_DWORD, (const BYTE *)&Disabled, sizeof(Disabled));
    RegCloseKey(Key);

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\BootRecovery", 0, NULL, 0,
                        KEY_SET_VALUE, NULL, &Key, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(Key, L"DisabledService", 0, REG_SZ, (const BYTE *)Driver->Service,
                       (DWORD)(wcslen(Driver->Service) + 1) * sizeof(WCHAR));
        RegSetValueExW(Key, L"DisabledDriver", 0, REG_SZ, (const BYTE *)Driver->Service,
                       (DWORD)(wcslen(Driver->Service) + 1) * sizeof(WCHAR));
        RegSetValueExW(Key, L"PreviousStart", 0, REG_DWORD, (const BYTE *)&Driver->Start, sizeof(Driver->Start));
        RegSetValueExW(Key, L"BugCheckCode", 0, REG_DWORD, (const BYTE *)&Zero, sizeof(Zero));
        RegCloseKey(Key);
    }
}

/* dxgkrnl says so when the link to the screen never comes up */
static
BOOL
ScmDisplayHasNoPicture(
    _In_reads_(Count) const SCM_NEW_DISPLAY *Drivers,
    _In_ DWORD Count)
{
    WCHAR Path[128];
    DWORD i, Value, Size;

    for (i = 0; i < Count; i++)
    {
        Size = sizeof(Value);
        if (SUCCEEDED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"SYSTEM\\CurrentControlSet\\Services\\%s", Drivers[i].Service)) &&
            RegGetValueW(HKEY_LOCAL_MACHINE, Path, L"DisplayNoPicture", RRF_RT_REG_DWORD, NULL, &Value, &Size) == ERROR_SUCCESS &&
            Value != 0)
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* A new display driver that starts but shows nothing never fails a start. The shell asks whether the picture is
 * there; without an answer the system starts again with the next way to show the first frame, and without the
 * driver when no way is left. */
static
DWORD
WINAPI
ScmConfirmDisplayDrivers(
    _In_ LPVOID Parameter)
{
    SCM_NEW_DISPLAY Drivers[SCM_MAX_NEW_DISPLAYS];
    HANDLE Asked, Answers[2];
    DWORD Count, i, Wait, Began;
    BOOL Shown, Good, NoPicture = FALSE;
    HKEY Key;

    UNREFERENCED_PARAMETER(Parameter);

    Count = ScmFindNewDisplayDrivers(Drivers);
    if (Count == 0)
        return 0;

    Asked = ScmCreateDisplayEvent(L"Global\\LinOSDisplayAsked");
    Answers[0] = ScmCreateDisplayEvent(L"Global\\LinOSDisplayGood");
    Answers[1] = ScmCreateDisplayEvent(L"Global\\LinOSDisplayBad");
    if (Asked == NULL || Answers[0] == NULL || Answers[1] == NULL ||
        RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\BootRecovery", 0, NULL, 0,
                        KEY_SET_VALUE, NULL, &Key, NULL) != ERROR_SUCCESS)
    {
        goto Exit;
    }

    RegSetValueExW(Key, SCM_DISPLAY_CONFIRM, 0, REG_SZ, (const BYTE *)Drivers[0].Service,
                   (DWORD)(wcslen(Drivers[0].Service) + 1) * sizeof(WCHAR));
    Began = GetTickCount();
    do
    {
        NoPicture = ScmDisplayHasNoPicture(Drivers, Count);
        Shown = NoPicture || WaitForSingleObject(Asked, 1000) == WAIT_OBJECT_0;
    } while (!Shown && GetTickCount() - Began < SCM_SHELL_TIMEOUT);
    if (Shown)
    {
        Began = GetTickCount();
        do
        {
            /* Nobody can answer what nobody sees, and no other way to show the first frame mends a link */
            NoPicture = NoPicture || ScmDisplayHasNoPicture(Drivers, Count);
            Wait = NoPicture ? WAIT_FAILED : WaitForMultipleObjects(ARRAYSIZE(Answers), Answers, FALSE, 1000);
        } while (Wait == WAIT_TIMEOUT && GetTickCount() - Began < SCM_ANSWER_TIMEOUT);
        Good = Wait == WAIT_OBJECT_0;
        DPRINT1("SERVICES: new display driver %S: %s\n", Drivers[0].Service, Good ? "confirmed" : "not confirmed");
        for (i = 0; i < Count; i++)
            ScmSettleDisplayDriver(&Drivers[i], Good, Wait == WAIT_TIMEOUT);
        if (!Good)
        {
            RegFlushKey(Key);
            /* Logging off draws and can wait for ever on a display without a picture */
            if (NoPicture)
            {
                BOOLEAN Old;

                RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, TRUE, FALSE, &Old);
                NtShutdownSystem(ShutdownReboot);
            }
            InitiateSystemShutdownExW(NULL, NULL, 0, TRUE, TRUE, SHTDN_REASON_MAJOR_HARDWARE | SHTDN_REASON_MINOR_HARDWARE_DRIVER);
        }
    }
    /* Without a shell nobody could answer; the driver stays unproven and the next start decides */
    RegDeleteValueW(Key, SCM_DISPLAY_CONFIRM);
    RegCloseKey(Key);

Exit:
    if (Asked != NULL)
        CloseHandle(Asked);
    if (Answers[0] != NULL)
        CloseHandle(Answers[0]);
    if (Answers[1] != NULL)
        CloseHandle(Answers[1]);
    return 0;
}

/* The kernel keeps the Last Known Good control set; without the feature there is nothing to save. */
DWORD
ScmAcceptBoot(VOID)
{
    NTSTATUS Status;

    if (InterlockedCompareExchange(&ScmBootStartsReset, 1, 0) == 0)
    {
        HANDLE Thread;

        ScmClearStartMark();
        ScmResetBootStarts();

        ScmReportDisabledDriver();
        Thread = CreateThread(NULL, 0, ScmConfirmDisplayDrivers, NULL, 0, NULL);
        if (Thread != NULL)
            CloseHandle(Thread);
    }

    if (!ScmLastKnownGoodEnabled)
        return ERROR_SUCCESS;

    /* TODO: wait for the auto-start services to finish before accepting the boot */
    if (InterlockedCompareExchange(&ScmBootAccepted, 1, 0) != 0)
        return ERROR_BOOT_ALREADY_ACCEPTED;

    Status = NtInitializeRegistry(CM_BOOT_FLAG_ACCEPTED);
    if (Status == STATUS_ACCESS_DENIED)
        return ERROR_BOOT_ALREADY_ACCEPTED;
    if (!NT_SUCCESS(Status))
        DPRINT1("SERVICES: accepting the boot failed (Status 0x%08lx)\n", Status);
    return RtlNtStatusToDosError(Status);
}

DWORD
ScmRunLastKnownGood(VOID)
{
    if (InterlockedCompareExchange(&ScmBootAccepted, 0, 0) != 0)
        return ERROR_BOOT_ALREADY_ACCEPTED;

    /* TODO: restart the system on the Last Known Good control set */
    return ERROR_SUCCESS;
}
