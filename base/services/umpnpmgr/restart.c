/*
 * PROJECT:     LinOS NT Plug and Play Manager
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Starts a display adapter again that failed while the system was starting
 * COPYRIGHT:   Copyright 2026 LinOS NT contributors
 */

#include "precomp.h"
#include <dpfilter.h>

#define NDEBUG
#include <debug.h>

/* Display adapters start with the first session, before the services; some drivers only succeed later */
static const DWORD RestartDelays[] = { 12000, 25000 };

static const WCHAR DisplayClassGuid[] = L"{4D36E968-E325-11CE-BFC1-08002BE10318}";

static
BOOL
IsHardwareDisplayAdapter(
    _In_ PCWSTR DeviceId)
{
    WCHAR ClassGuid[MAX_GUID_STRING_LEN];
    DWORD Size = sizeof(ClassGuid);

    /* The basic display fallback is a root device */
    if (_wcsnicmp(DeviceId, L"ROOT\\", 5) == 0)
        return FALSE;

    return RegGetValueW(hEnumKey, DeviceId, L"ClassGUID", RRF_RT_REG_SZ, NULL, ClassGuid, &Size) == ERROR_SUCCESS &&
           _wcsicmp(ClassGuid, DisplayClassGuid) == 0;
}

static
PWSTR
GetAllDevices(VOID)
{
    PNP_RPC_STRING_LEN Length;
    PWSTR List;
    DWORD Result;

    do
    {
        if (PNP_GetDeviceListSize(NULL, NULL, &Length, 0) != CR_SUCCESS)
            return NULL;

        List = HeapAlloc(GetProcessHeap(), 0, Length * sizeof(WCHAR));
        if (List == NULL)
            return NULL;

        Result = PNP_GetDeviceList(NULL, NULL, List, &Length, 0);
        if (Result != CR_SUCCESS)
            HeapFree(GetProcessHeap(), 0, List);
    } while (Result == CR_BUFFER_SMALL);

    return Result == CR_SUCCESS ? List : NULL;
}

static
VOID
RestartDisplayAdapter(
    _In_ PWSTR DeviceId)
{
    PLUGPLAY_CONTROL_DEVICE_CONTROL_DATA ControlData;
    DWORD DeviceStatus = 0, Problem = 0;
    NTSTATUS Status;

    if (ClearDeviceStatus(DeviceId, DN_HAS_PROBLEM, CM_PROB_FAILED_POST_START) != CR_SUCCESS)
        return;

    RtlInitUnicodeString(&ControlData.DeviceInstance, DeviceId);
    Status = NtPlugPlayControl(PlugPlayControlStartDevice, &ControlData, sizeof(ControlData));
    GetDeviceStatus(DeviceId, &DeviceStatus, &Problem);
    DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL,
               "Display adapter %S failed at startup, started again: 0x%08lx, status 0x%08lx, problem %lu\n",
               DeviceId, Status, DeviceStatus, Problem);
}

DWORD
WINAPI
DisplayRestartThread(
    LPVOID lpParameter)
{
    UNREFERENCED_PARAMETER(lpParameter);

    if (SetupIsActive())
        return 0;

    WaitForSingleObject(hBootInstallComplete, INFINITE);

    for (ULONG i = 0; i < ARRAYSIZE(RestartDelays) && !g_ShuttingDown; i++)
    {
        BOOL OtherRuns = FALSE, AnyFailed = FALSE;
        PWSTR List;

        Sleep(RestartDelays[i]);

        List = GetAllDevices();
        if (List == NULL)
            continue;

        for (ULONG Pass = 0; Pass < 2 && !g_ShuttingDown; Pass++)
        {
            for (PWSTR Device = List; *Device != UNICODE_NULL; Device += lstrlenW(Device) + 1)
            {
                DWORD DeviceStatus, Problem;

                if (!IsHardwareDisplayAdapter(Device) ||
                    GetDeviceStatus(Device, &DeviceStatus, &Problem) != CR_SUCCESS)
                {
                    continue;
                }

                if ((DeviceStatus & DN_HAS_PROBLEM) && Problem == CM_PROB_FAILED_POST_START)
                {
                    AnyFailed = TRUE;
                    if (Pass == 1)
                        RestartDisplayAdapter(Device);
                }
                else if ((DeviceStatus & DN_STARTED) && !(DeviceStatus & DN_HAS_PROBLEM))
                {
                    OtherRuns = TRUE;
                }
            }

            /* The adapter that shows the desktop is never touched: without a second one that runs, nothing is retried */
            if (!AnyFailed || !OtherRuns)
                break;
        }

        HeapFree(GetProcessHeap(), 0, List);
        if (!AnyFailed)
            break;
    }

    return 0;
}

/* EOF */
