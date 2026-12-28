/*
 * PROJECT:     LinOS NT Firewall service
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Asking the user about programs that open a port
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 *
 * The ports are closed from the start, so there is no hurry: a program that waits for connections is found in the
 * tables of TCP/IP, and lntguard.exe asks in the session of the user. The service writes the answer as a rule.
 */

#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <wtsapi32.h>
#include <userenv.h>
#include <stdio.h>
#include <stdlib.h>
#include <strsafe.h>

#include "mpssvc_policy.h"
#include "guard.h"

#define GUARD_INTERVAL      2000
#define GUARD_MAX_PORTS     8
#define GUARD_MAX_ASKED     256
#define DYNAMIC_PORT_FIRST  49152

typedef struct _GUARD_PORT
{
    UINT8 Protocol;
    USHORT Port;
    DWORD ProcessId;
} GUARD_PORT;

typedef struct _GUARD_LIST
{
    GUARD_PORT *Ports;
    DWORD Count, Size;
} GUARD_LIST;

/* A process whose question was closed without an answer. It is not asked about again while it runs */
typedef struct _GUARD_ASKED
{
    DWORD ProcessId;
    FILETIME Started;
} GUARD_ASKED;

static GUARD_ASKED GuardAsked[GUARD_MAX_ASKED];
static DWORD GuardNextAsked;

BOOL
MpsPolicyIs(
    _In_ PCWSTR Name,
    _In_ DWORD Value)
{
    PCWSTR Keys[] = { MPS_POLICY_KEY L"\\StandardProfile", MPS_POLICY_KEY L"\\PublicProfile" };
    DWORD Data, Size, Index;

    for (Index = 0; Index < ARRAYSIZE(Keys); Index++)
    {
        Size = sizeof(Data);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, Keys[Index], Name, RRF_RT_REG_DWORD, NULL, &Data, &Size) != ERROR_SUCCESS ||
            Data != Value)
            return FALSE;
    }
    return TRUE;
}

static VOID
GuardAddPort(
    _Inout_ GUARD_LIST *List,
    _In_ UINT8 Protocol,
    _In_ DWORD NetworkPort,
    _In_ DWORD ProcessId)
{
    const USHORT Port = ntohs((USHORT)NetworkPort);
    GUARD_PORT *New;
    DWORD Index;

    /* 0 is the idle process, 4 the system */
    if (Port == 0 || ProcessId <= 4)
        return;

    if (Protocol == IPPROTO_UDP)
    {
        /* Every program that sends has a port up there; it is no offer to strangers */
        if (Port >= DYNAMIC_PORT_FIRST)
            return;
        /* The searches for names and devices in the home network. Their answers come in anyway */
        if (Port == 137 || Port == 138 || Port == 1900 || Port == 3702 || Port == 5353 || Port == 5355)
            return;
    }

    for (Index = 0; Index < List->Count; Index++)
    {
        if (List->Ports[Index].Protocol == Protocol && List->Ports[Index].Port == Port &&
            List->Ports[Index].ProcessId == ProcessId)
            return;
    }
    if (List->Count == List->Size)
    {
        New = realloc(List->Ports, (List->Size + 64) * sizeof(*New));
        if (New == NULL)
            return;
        List->Ports = New;
        List->Size += 64;
    }
    List->Ports[List->Count].Protocol = Protocol;
    List->Ports[List->Count].Port = Port;
    List->Ports[List->Count].ProcessId = ProcessId;
    List->Count++;
}

static PVOID
GuardGetTable(
    _In_ BOOL Tcp,
    _In_ ULONG Family)
{
    DWORD Size = 0, Error, Try;
    PVOID Table = NULL;

    for (Try = 0; Try < 5; Try++)
    {
        Error = Tcp ? GetExtendedTcpTable(Table, &Size, FALSE, Family, TCP_TABLE_OWNER_PID_LISTENER, 0) :
                      GetExtendedUdpTable(Table, &Size, FALSE, Family, UDP_TABLE_OWNER_PID, 0);
        if (Error == ERROR_SUCCESS && Table != NULL)
            return Table;
        free(Table);
        Table = NULL;
        if (Error != ERROR_INSUFFICIENT_BUFFER)
            break;
        Size += 1024;
        Table = malloc(Size);
        if (Table == NULL)
            break;
    }
    free(Table);
    return NULL;
}

static BOOL
GuardIsLoopback6(
    _In_ const UCHAR *Address)
{
    static const UCHAR Loopback[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };

    return memcmp(Address, Loopback, sizeof(Loopback)) == 0;
}

static VOID
GuardFindPorts(
    _Out_ GUARD_LIST *List)
{
    MIB_TCP6TABLE_OWNER_PID *Tcp6;
    MIB_UDP6TABLE_OWNER_PID *Udp6;
    MIB_TCPTABLE_OWNER_PID *Tcp;
    MIB_UDPTABLE_OWNER_PID *Udp;
    DWORD Index;

    ZeroMemory(List, sizeof(*List));

    /* A port on 127.0.0.1 is for this computer alone */
    Tcp = GuardGetTable(TRUE, AF_INET);
    for (Index = 0; Tcp != NULL && Index < Tcp->dwNumEntries; Index++)
    {
        if ((Tcp->table[Index].dwLocalAddr & 0xFF) != 127)
            GuardAddPort(List, IPPROTO_TCP, Tcp->table[Index].dwLocalPort, Tcp->table[Index].dwOwningPid);
    }
    free(Tcp);

    Tcp6 = GuardGetTable(TRUE, AF_INET6);
    for (Index = 0; Tcp6 != NULL && Index < Tcp6->dwNumEntries; Index++)
    {
        if (!GuardIsLoopback6(Tcp6->table[Index].ucLocalAddr))
            GuardAddPort(List, IPPROTO_TCP, Tcp6->table[Index].dwLocalPort, Tcp6->table[Index].dwOwningPid);
    }
    free(Tcp6);

    Udp = GuardGetTable(FALSE, AF_INET);
    for (Index = 0; Udp != NULL && Index < Udp->dwNumEntries; Index++)
    {
        if ((Udp->table[Index].dwLocalAddr & 0xFF) != 127)
            GuardAddPort(List, IPPROTO_UDP, Udp->table[Index].dwLocalPort, Udp->table[Index].dwOwningPid);
    }
    free(Udp);

    Udp6 = GuardGetTable(FALSE, AF_INET6);
    for (Index = 0; Udp6 != NULL && Index < Udp6->dwNumEntries; Index++)
    {
        if (!GuardIsLoopback6(Udp6->table[Index].ucLocalAddr))
            GuardAddPort(List, IPPROTO_UDP, Udp6->table[Index].dwLocalPort, Udp6->table[Index].dwOwningPid);
    }
    free(Udp6);
}

/* The parts of the system have no window to answer in, and what they offer is switched on in the settings */
static BOOL
GuardIsSystemService(
    _In_ DWORD ProcessId,
    _In_ PCWSTR Path)
{
    WCHAR Windows[MAX_PATH + 1];
    DWORD SessionId;
    UINT Length;

    if (!ProcessIdToSessionId(ProcessId, &SessionId) || SessionId != 0)
        return FALSE;
    Length = GetSystemWindowsDirectoryW(Windows, MAX_PATH);
    if (Length == 0 || Length >= MAX_PATH)
        return FALSE;
    if (Windows[Length - 1] != L'\\')
        Windows[Length++] = L'\\';
    return _wcsnicmp(Path, Windows, Length) == 0;
}

static BOOL
GuardRuleCovers(
    _In_ const MPS_FIREWALL_RULE *Rule,
    _In_ PCWSTR Path,
    _In_ const GUARD_PORT *Port)
{
    WCHAR Application[MPS_MAX_APP_PATH];
    DWORD Length, Index;

    if (!Rule->Active || !Rule->Inbound || Rule->Unsupported ||
        (Rule->Protocol != 256 && Rule->Protocol != Port->Protocol))
        return FALSE;

    if (Rule->HasApplication)
    {
        Length = ExpandEnvironmentStringsW(Rule->Application, Application, ARRAYSIZE(Application));
        if (Length == 0 || Length > ARRAYSIZE(Application) || _wcsicmp(Application, Path) != 0)
            return FALSE;
    }

    for (Index = 0; Index < Rule->LocalPortCount; Index++)
    {
        if (Port->Port >= Rule->LocalPorts[Index].First && Port->Port <= Rule->LocalPorts[Index].Last)
            return TRUE;
    }
    return Rule->LocalPortCount == 0;
}

static BOOL
GuardIsDecided(
    _In_ PCWSTR Path,
    _In_ const GUARD_PORT *Port)
{
    WCHAR Name[256], *Text;
    MPS_FIREWALL_RULE *Rule;
    DWORD Index, NameLength, Size, Type, Error;
    BOOL Decided = FALSE;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, MPS_RULES_KEY, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;

    Text = malloc((MPS_MAX_RULE_CHARS + 1) * sizeof(WCHAR));
    Rule = malloc(sizeof(*Rule));
    for (Index = 0; Text != NULL && Rule != NULL && !Decided; Index++)
    {
        NameLength = ARRAYSIZE(Name);
        Size = MPS_MAX_RULE_CHARS * sizeof(WCHAR);
        Error = RegEnumValueW(Key, Index, Name, &NameLength, NULL, &Type, (LPBYTE)Text, &Size);
        if (Error == ERROR_MORE_DATA)
            continue;
        if (Error != ERROR_SUCCESS)
            break;
        if (Type != REG_SZ)
            continue;
        Text[Size / sizeof(WCHAR)] = UNICODE_NULL;
        if (MpsParseFirewallRule(Text, wcslen(Text), Rule) == ERROR_SUCCESS)
            Decided = GuardRuleCovers(Rule, Path, Port);
    }
    free(Rule);
    free(Text);
    RegCloseKey(Key);
    return Decided;
}

static DWORD
GuardWriteRule(
    _In_ PCWSTR Path,
    _In_ BOOL Allow)
{
    WCHAR Name[64], Text[MPS_MAX_APP_PATH + 256];
    ULONGLONG Hash = 14695981039346656037ULL;
    PCWSTR File, Char;
    DWORD Error;
    HKEY Key;

    for (Char = Path; *Char != UNICODE_NULL; Char++)
        Hash = (Hash ^ towlower(*Char)) * 1099511628211ULL;
    File = wcsrchr(Path, L'\\');
    File = File != NULL ? File + 1 : Path;

    /* One rule for each program: a new answer takes the place of the old one */
    StringCchPrintfW(Name, ARRAYSIZE(Name), L"LinOS-Ask-%016I64X", Hash);
    if (FAILED(StringCchPrintfW(Text, ARRAYSIZE(Text), L"v2.31|Action=%s|Active=TRUE|Dir=In|App=%s|Name=%s|",
                                Allow ? L"Allow" : L"Block", Path, File)))
        return ERROR_BUFFER_OVERFLOW;

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, MPS_RULES_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegSetValueExW(Key, Name, 0, REG_SZ, (const BYTE *)Text, (DWORD)(wcslen(Text) + 1) * sizeof(WCHAR));
    RegCloseKey(Key);
    return Error;
}

static BOOL
GuardWasAsked(
    _In_ DWORD ProcessId,
    _In_ const FILETIME *Started)
{
    DWORD Index;

    for (Index = 0; Index < GUARD_MAX_ASKED; Index++)
    {
        if (GuardAsked[Index].ProcessId == ProcessId && CompareFileTime(&GuardAsked[Index].Started, Started) == 0)
            return TRUE;
    }
    return FALSE;
}

static HANDLE
GuardStartQuestion(
    _In_ PCWSTR Path,
    _In_ PCWSTR Ports)
{
    WCHAR Program[MAX_PATH], CommandLine[MPS_MAX_APP_PATH + MAX_PATH + 256];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    PVOID Environment = NULL;
    HANDLE Token;
    DWORD SessionId;
    BOOL Started;

    if (GetSystemDirectoryW(Program, ARRAYSIZE(Program)) == 0 ||
        FAILED(StringCchCatW(Program, ARRAYSIZE(Program), L"\\lntguard.exe")) ||
        FAILED(StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"lntguard.exe /ask \"%s\" \"%s\"", Path, Ports)))
        return NULL;

    SessionId = WTSGetActiveConsoleSessionId();
    if (SessionId == 0xFFFFFFFF || !WTSQueryUserToken(SessionId, &Token))
        return NULL;
    if (!CreateEnvironmentBlock(&Environment, Token, FALSE))
        Environment = NULL;
    Startup.lpDesktop = (PWSTR)L"winsta0\\default";
    Started = CreateProcessAsUserW(Token, Program, CommandLine, NULL, NULL, FALSE,
                                   Environment != NULL ? CREATE_UNICODE_ENVIRONMENT : 0, Environment, NULL,
                                   &Startup, &Process);
    if (Environment != NULL)
        DestroyEnvironmentBlock(Environment);
    CloseHandle(Token);
    if (!Started)
        return NULL;
    CloseHandle(Process.hThread);
    return Process.hProcess;
}

/* FALSE when the service has to stop */
static BOOL
GuardAsk(
    _In_ HANDLE StopEvent,
    _In_ HANDLE Target,
    _In_ DWORD ProcessId,
    _In_ const FILETIME *Started,
    _In_ PCWSTR Path,
    _In_ PCWSTR Ports)
{
    HANDLE Handles[3];
    DWORD Wait, ExitCode = 0;

    Handles[0] = StopEvent;
    Handles[1] = GuardStartQuestion(Path, Ports);
    Handles[2] = Target;
    /* Nobody is logged on yet; the next round tries again */
    if (Handles[1] == NULL)
        return TRUE;

    Wait = WaitForMultipleObjects(ARRAYSIZE(Handles), Handles, FALSE, INFINITE);
    if (Wait != WAIT_OBJECT_0 + 1)
        TerminateProcess(Handles[1], 0);
    else if (!GetExitCodeProcess(Handles[1], &ExitCode))
        ExitCode = 0;
    CloseHandle(Handles[1]);

    if (Wait == WAIT_OBJECT_0)
        return FALSE;
    if (Wait != WAIT_OBJECT_0 + 1)
        return TRUE;

    if ((ExitCode != GUARD_EXIT_ALLOW && ExitCode != GUARD_EXIT_BLOCK) ||
        GuardWriteRule(Path, ExitCode == GUARD_EXIT_ALLOW) != ERROR_SUCCESS)
    {
        GuardAsked[GuardNextAsked].ProcessId = ProcessId;
        GuardAsked[GuardNextAsked].Started = *Started;
        GuardNextAsked = (GuardNextAsked + 1) % GUARD_MAX_ASKED;
    }
    return TRUE;
}

/* Asks about the first program that needs it. FALSE when the service has to stop */
static BOOL
GuardLook(
    _In_ HANDLE StopEvent)
{
    WCHAR Path[MPS_MAX_APP_PATH], Ports[128], One[24];
    FILETIME Started, Exited, Kernel, User;
    DWORD Index, Other, Count, Length;
    BOOL Continue = TRUE, Asked = FALSE;
    GUARD_LIST List;
    HANDLE Process;

    GuardFindPorts(&List);
    for (Index = 0; Index < List.Count && !Asked; Index++)
    {
        Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, List.Ports[Index].ProcessId);
        if (Process == NULL)
            continue;
        Length = ARRAYSIZE(Path);
        if (QueryFullProcessImageNameW(Process, 0, Path, &Length) &&
            GetProcessTimes(Process, &Started, &Exited, &Kernel, &User) &&
            !GuardWasAsked(List.Ports[Index].ProcessId, &Started) &&
            !GuardIsSystemService(List.Ports[Index].ProcessId, Path) &&
            !GuardIsDecided(Path, &List.Ports[Index]))
        {
            Ports[0] = UNICODE_NULL;
            for (Other = Index, Count = 0; Other < List.Count && Count < GUARD_MAX_PORTS; Other++)
            {
                if (List.Ports[Other].ProcessId != List.Ports[Index].ProcessId)
                    continue;
                StringCchPrintfW(One, ARRAYSIZE(One), L"%s%s %u", Count ? L", " : L"",
                                 List.Ports[Other].Protocol == IPPROTO_TCP ? L"TCP" : L"UDP", List.Ports[Other].Port);
                StringCchCatW(Ports, ARRAYSIZE(Ports), One);
                Count++;
            }
            Continue = GuardAsk(StopEvent, Process, List.Ports[Index].ProcessId, &Started, Path, Ports);
            Asked = TRUE;
        }
        CloseHandle(Process);
    }
    free(List.Ports);
    return Continue;
}

DWORD WINAPI
MpsGuardThread(
    _In_ PVOID StopEvent)
{
    while (WaitForSingleObject(StopEvent, GUARD_INTERVAL) == WAIT_TIMEOUT)
    {
        if (MpsPolicyIs(L"EnableFirewall", 0) || MpsPolicyIs(L"DefaultInboundAction", 0) ||
            MpsPolicyIs(L"DisableNotifications", 1))
            continue;
        if (!GuardLook(StopEvent))
            break;
    }
    return 0;
}
