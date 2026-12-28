/*
 * PROJECT:     LiberNT Windows Firewall service
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Windows Firewall service lifecycle and policy reload orchestration
 * COPYRIGHT:   Copyright 2026 Ostap Brehin <osbre@protonmail.com>
 */

#include <windows.h>
#include <winsvc.h>
#include <rpc.h>
#include <fwpmu.h>

#include "mpssvc_policy.h"
#include "guard.h"

#define MPS_SERVICE_NAME L"MpsSvc"
#define MPS_TERMINAL_KEY L"SYSTEM\\CurrentControlSet\\Control\\Terminal Server"
#define MPS_MAX_RULES 4096

static SERVICE_STATUS_HANDLE MpsStatusHandle;
static SERVICE_STATUS MpsStatus;
static HANDLE MpsStopEvent;

static VOID
MpsReportStatus(
    _In_ DWORD State,
    _In_ DWORD Error)
{
    MpsStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    MpsStatus.dwCurrentState = State;
    MpsStatus.dwWin32ExitCode = Error;
    MpsStatus.dwServiceSpecificExitCode = 0;
    MpsStatus.dwControlsAccepted = State == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    MpsStatus.dwCheckPoint = 0;
    MpsStatus.dwWaitHint = 0;
    SetServiceStatus(MpsStatusHandle, &MpsStatus);
}

static DWORD WINAPI
MpsControlHandler(
    _In_ DWORD Control,
    _In_ DWORD EventType,
    _In_opt_ LPVOID EventData,
    _In_opt_ LPVOID Context)
{
    UNREFERENCED_PARAMETER(EventType);
    UNREFERENCED_PARAMETER(EventData);
    UNREFERENCED_PARAMETER(Context);

    if (Control == SERVICE_CONTROL_STOP || Control == SERVICE_CONTROL_SHUTDOWN)
    {
        MpsReportStatus(SERVICE_STOP_PENDING, NO_ERROR);
        if (!SetEvent(MpsStopEvent))
            return GetLastError();
        return NO_ERROR;
    }

    if (Control == SERVICE_CONTROL_INTERROGATE)
    {
        SetServiceStatus(MpsStatusHandle, &MpsStatus);
        return NO_ERROR;
    }

    return ERROR_CALL_NOT_IMPLEMENTED;
}

static DWORD
MpsOpenEngine(
    _In_ UINT32 Flags,
    _Out_ HANDLE *Engine)
{
    FWPM_SESSION0 Session;

    ZeroMemory(&Session, sizeof(Session));
    Session.flags = Flags;
    return FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &Session, Engine);
}

static DWORD
MpsAddSubLayer(VOID)
{
    HANDLE Engine;
    DWORD Error;

    Error = MpsOpenEngine(0, &Engine);
    if (Error != ERROR_SUCCESS)
        return Error;

    Error = MpsAddFirewallSubLayer(Engine, &FWPM_SUBLAYER_MPSSVC_WF);
    FwpmEngineClose0(Engine);
    return Error;
}

static BOOL
MpsIsRemoteDesktopOn(VOID)
{
    DWORD Deny = 1, Size = sizeof(Deny);

    return RegGetValueW(HKEY_LOCAL_MACHINE, MPS_TERMINAL_KEY, L"fDenyTSConnections", RRF_RT_REG_DWORD,
                        NULL, &Deny, &Size) == ERROR_SUCCESS && Deny == 0;
}

static DWORD
MpsOpenAndLoadEngine(
    _Out_ HANDLE *Engine)
{
    HANDLE NewEngine = NULL;
    HKEY RulesKey = NULL;
    DWORD Error;

    *Engine = NULL;

    Error = MpsOpenEngine(FWPM_SESSION_FLAG_DYNAMIC, &NewEngine);
    if (Error != ERROR_SUCCESS)
        return Error;

    if (MpsPolicyIs(L"EnableFirewall", 0))
    {
        *Engine = NewEngine;
        return ERROR_SUCCESS;
    }

    Error = MpsAddLoopbackPermit(NewEngine, &FWPM_SUBLAYER_MPSSVC_WF);
    if (Error == ERROR_SUCCESS && !MpsPolicyIs(L"DefaultInboundAction", 0))
        Error = MpsAddDefaultBlock(NewEngine, &FWPM_SUBLAYER_MPSSVC_WF, MpsIsRemoteDesktopOn());
    if (Error == ERROR_SUCCESS)
        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, MPS_RULES_KEY, 0, KEY_QUERY_VALUE, &RulesKey);
    if (Error == ERROR_SUCCESS)
    {
        /* A list that cannot be read must not open the ports: the block stays without it */
        MpsLoadFirewallRulesFromKey(NewEngine, &FWPM_SUBLAYER_MPSSVC_WF, RulesKey);
        RegCloseKey(RulesKey);
    }
    else if (Error == ERROR_FILE_NOT_FOUND)
    {
        Error = ERROR_SUCCESS;
    }

    if (Error != ERROR_SUCCESS)
    {
        FwpmEngineClose0(NewEngine);
        return Error;
    }

    *Engine = NewEngine;
    return ERROR_SUCCESS;
}

static VOID WINAPI
MpsServiceMain(
    _In_ DWORD ArgumentCount,
    _In_reads_(ArgumentCount) LPWSTR *Arguments)
{
    HANDLE Engine = NULL, NewEngine;
    HANDLE Guard = NULL;
    HANDLE WaitHandles[3];
    HKEY WatchKeys[2] = { NULL, NULL };
    DWORD Error;
    DWORD WaitResult;
    DWORD Index;

    UNREFERENCED_PARAMETER(ArgumentCount);
    UNREFERENCED_PARAMETER(Arguments);

    MpsStatusHandle = RegisterServiceCtrlHandlerExW(MPS_SERVICE_NAME,
                                                    MpsControlHandler,
                                                    NULL);
    if (MpsStatusHandle == NULL)
        return;

    MpsReportStatus(SERVICE_START_PENDING, NO_ERROR);
    MpsStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    WaitHandles[0] = MpsStopEvent;
    WaitHandles[1] = CreateEventW(NULL, FALSE, FALSE, NULL);
    WaitHandles[2] = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (WaitHandles[0] == NULL || WaitHandles[1] == NULL || WaitHandles[2] == NULL)
    {
        MpsReportStatus(SERVICE_STOPPED, ERROR_NOT_ENOUGH_MEMORY);
        return;
    }

    /* The rules and the switches of the profiles are under the first, Remote Desktop is in the second */
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, MPS_POLICY_KEY, 0, NULL, 0, KEY_NOTIFY, NULL, &WatchKeys[0], NULL);
    if (Error == ERROR_SUCCESS)
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, MPS_TERMINAL_KEY, 0, KEY_NOTIFY, &WatchKeys[1]);

    for (Index = 0; Index < 2 && Error == ERROR_SUCCESS; Index++)
    {
        if (WatchKeys[Index] != NULL)
            RegNotifyChangeKeyValue(WatchKeys[Index], Index == 0, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET,
                                    WaitHandles[1 + Index], TRUE);
    }

    if (Error == ERROR_SUCCESS)
        Error = MpsAddSubLayer();

    if (Error == ERROR_SUCCESS)
        Error = MpsOpenAndLoadEngine(&Engine);

    if (Error == ERROR_SUCCESS)
    {
        Guard = CreateThread(NULL, 0, MpsGuardThread, MpsStopEvent, 0, NULL);
        MpsReportStatus(SERVICE_RUNNING, NO_ERROR);

        for (;;)
        {
            WaitResult = WaitForMultipleObjects(ARRAYSIZE(WaitHandles), WaitHandles, FALSE, INFINITE);
            if (WaitResult == WAIT_OBJECT_0)
                break;
            if (WaitResult != WAIT_OBJECT_0 + 1 && WaitResult != WAIT_OBJECT_0 + 2)
            {
                Error = WaitResult == WAIT_FAILED ? GetLastError() : ERROR_GEN_FAILURE;
                break;
            }

            /* Watch again before reading, so that no change is missed */
            Index = WaitResult - WAIT_OBJECT_0 - 1;
            RegNotifyChangeKeyValue(WatchKeys[Index], Index == 0, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET,
                                    WaitHandles[1 + Index], TRUE);
            if (MpsOpenAndLoadEngine(&NewEngine) == ERROR_SUCCESS)
            {
                if (Engine != NULL)
                    FwpmEngineClose0(Engine);
                Engine = NewEngine;
            }
        }
    }

    SetEvent(MpsStopEvent);
    if (Guard != NULL)
    {
        WaitForSingleObject(Guard, 5000);
        CloseHandle(Guard);
    }

    for (Index = 0; Index < 2; Index++)
    {
        if (WatchKeys[Index] != NULL)
            RegCloseKey(WatchKeys[Index]);
        CloseHandle(WaitHandles[1 + Index]);
    }

    if (Engine != NULL)
    {
        DWORD CloseError = FwpmEngineClose0(Engine);
        if (Error == ERROR_SUCCESS)
            Error = CloseError;
    }

    /* The event stays: the thread may still look at it */
    MpsReportStatus(SERVICE_STOPPED, Error);
}

int
wmain(
    int ArgumentCount,
    wchar_t *Arguments[])
{
    SERVICE_TABLE_ENTRYW DispatchTable[] =
    {
        { (LPWSTR)MPS_SERVICE_NAME, MpsServiceMain },
        { NULL, NULL }
    };

    UNREFERENCED_PARAMETER(ArgumentCount);
    UNREFERENCED_PARAMETER(Arguments);

    if (!StartServiceCtrlDispatcherW(DispatchTable))
        return (int)GetLastError();

    return 0;
}
