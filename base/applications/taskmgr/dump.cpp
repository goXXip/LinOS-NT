/*
 * PROJECT:     LinOS Task Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Dump file of a process, with a readable list of where its threads are
 */

#include "app.h"
#include <tlhelp32.h>
#include <dbghelp.h>
#include <stdarg.h>
#include <stdio.h>

#define DUMP_MAX_THREADS 512
#define DUMP_MAX_FRAMES  48

struct DumpJob
{
    ULONG pid;
    WCHAR image[MAX_PATH];
    WCHAR dump[MAX_PATH];
    WCHAR text[MAX_PATH];
    DWORD error;
};

struct DumpThread
{
    DWORD id;
    HANDLE handle;
    ULONGLONG before;
    ULONGLONG used;
};

static void Line(HANDLE file, const char* format, ...)
{
    char text[1024];
    DWORD written;
    va_list args;

    va_start(args, format);
    if (FAILED(StringCchVPrintfA(text, _countof(text), format, args)))
        text[_countof(text) - 1] = 0;
    va_end(args);
    WriteFile(file, text, (DWORD)strlen(text), &written, NULL);
}

static ULONGLONG ThreadTime(HANDLE thread)
{
    FILETIME created, exited, kernel, user;

    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user))
        return 0;
    return (((ULONGLONG)kernel.dwHighDateTime << 32) | kernel.dwLowDateTime) +
           (((ULONGLONG)user.dwHighDateTime << 32) | user.dwLowDateTime);
}

#ifdef _M_AMD64
static void WriteStack(HANDLE file, HANDLE process, HANDLE thread)
{
    DECLSPEC_ALIGN(16) CONTEXT context;
    STACKFRAME64 frame;

    ZeroMemory(&context, sizeof(context));
    context.ContextFlags = CONTEXT_FULL;
    if (SuspendThread(thread) == (DWORD)-1)
    {
        DWORD error = GetLastError();
        DWORD code;

        /* A thread that ended keeps its entry as long as somebody holds a handle to it */
        if (GetExitCodeThread(thread, &code) && code != STILL_ACTIVE)
            Line(file, "    (ended, exit code 0x%lx)\r\n", code);
        else
            Line(file, "    (cannot be stopped, error %lu)\r\n", error);
        return;
    }
    if (GetThreadContext(thread, &context))
    {
        ZeroMemory(&frame, sizeof(frame));
        frame.AddrPC.Offset = context.Rip;
        frame.AddrPC.Mode = AddrModeFlat;
        frame.AddrFrame.Offset = context.Rbp;
        frame.AddrFrame.Mode = AddrModeFlat;
        frame.AddrStack.Offset = context.Rsp;
        frame.AddrStack.Mode = AddrModeFlat;
        for (int i = 0; i < DUMP_MAX_FRAMES; i++)
        {
            union
            {
                SYMBOL_INFO info;
                BYTE space[sizeof(SYMBOL_INFO) + 256];
            } symbol;
            IMAGEHLP_MODULE64 module;
            DWORD64 offset = 0, pc;

            if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, NULL,
                             SymFunctionTableAccess64, SymGetModuleBase64, NULL) || !frame.AddrPC.Offset)
                break;
            pc = frame.AddrPC.Offset;
            ZeroMemory(&module, sizeof(module));
            module.SizeOfStruct = sizeof(module);
            if (!SymGetModuleInfo64(process, pc, &module))
            {
                Line(file, "    %016I64x\r\n", pc);
                continue;
            }
            ZeroMemory(&symbol, sizeof(symbol));
            symbol.info.SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol.info.MaxNameLen = 256;
            if (SymFromAddr(process, pc, &offset, &symbol.info))
                Line(file, "    %s+0x%I64x  %s+0x%I64x\r\n", module.ModuleName, pc - module.BaseOfImage,
                     symbol.info.Name, offset);
            else
                Line(file, "    %s+0x%I64x\r\n", module.ModuleName, pc - module.BaseOfImage);
        }
    }
    else
    {
        Line(file, "    (state cannot be read, error %lu)\r\n", GetLastError());
    }
    ResumeThread(thread);
}
#endif

static void WriteThreads(DumpJob* job, HANDLE process)
{
    static DumpThread threads[DUMP_MAX_THREADS];
    THREADENTRY32 entry = { sizeof(entry) };
    BOOL wow64 = FALSE, symbols = FALSE;
    HANDLE file, snapshot;
    int count = 0;

    file = CreateFileW(job->text, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    IsWow64Process(process, &wow64);
    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot != INVALID_HANDLE_VALUE)
    {
        for (BOOL more = Thread32First(snapshot, &entry); more && count < DUMP_MAX_THREADS;
             more = Thread32Next(snapshot, &entry))
        {
            if (entry.th32OwnerProcessID != job->pid)
                continue;
            threads[count].id = entry.th32ThreadID;
            threads[count].handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                                               FALSE, entry.th32ThreadID);
            threads[count].before = threads[count].handle ? ThreadTime(threads[count].handle) : 0;
            count++;
        }
        CloseHandle(snapshot);
    }

    /* A thread that waits uses no time in this second, one that goes round uses all of it */
    Sleep(1000);
    for (int i = 0; i < count; i++)
        threads[i].used = threads[i].handle ? ThreadTime(threads[i].handle) - threads[i].before : 0;
    for (int i = 1; i < count; i++)
    {
        DumpThread current = threads[i];
        int j = i;

        for (; j > 0 && threads[j - 1].used < current.used; j--)
            threads[j] = threads[j - 1];
        threads[j] = current;
    }

    Line(file, "%ls  PID %lu  threads %d\r\n", job->image, job->pid, count);
#ifdef _M_AMD64
    if (!wow64)
    {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS);
        symbols = SymInitialize(process, NULL, TRUE);
    }
#endif
    for (int i = 0; i < count; i++)
    {
        Line(file, "\r\nThread %lu  CPU %lu ms of the last second\r\n", threads[i].id,
             (ULONG)(threads[i].used / 10000));
        if (!threads[i].handle)
        {
            Line(file, "    (cannot be opened)\r\n");
            continue;
        }
#ifdef _M_AMD64
        if (symbols)
            WriteStack(file, process, threads[i].handle);
#endif
        CloseHandle(threads[i].handle);
    }
    if (symbols)
        SymCleanup(process);
    CloseHandle(file);
}

static DWORD WINAPI DumpProc(LPVOID parameter)
{
    DumpJob* job = (DumpJob*)parameter;
    HANDLE process, file;

    process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE, FALSE, job->pid);
    if (!process)
    {
        job->error = GetLastError();
        return 0;
    }
    WriteThreads(job, process);
    file = CreateFileW(job->dump, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
    {
        job->error = GetLastError();
    }
    else
    {
        BOOL ok = MiniDumpWriteDump(process, job->pid, file, MiniDumpWithIndirectlyReferencedMemory, NULL, NULL, NULL);

        if (!ok)
            job->error = GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
        CloseHandle(file);
        if (!ok)
            DeleteFileW(job->dump);
    }
    CloseHandle(process);
    return 0;
}

void Action_CreateDump(HWND owner, ProcRow* p)
{
    static DumpJob job;
    static BOOL busy;
    WCHAR folder[MAX_PATH], name[MAX_PATH], body[MAX_PATH * 2 + 128];
    HANDLE thread;
    SYSTEMTIME now;

    if (!p || p->pid <= 4 || p->pid == GetCurrentProcessId() || busy)
        return;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, SHGFP_TYPE_CURRENT, folder)))
        return;
    ZeroMemory(&job, sizeof(job));
    job.pid = p->pid;
    StringCchCopyW(job.image, _countof(job.image), p->image);
    StringCchCopyW(name, _countof(name), p->image);
    PathRemoveExtensionW(name);
    GetLocalTime(&now);
    StringCchPrintfW(job.dump, _countof(job.dump), L"%s\\%s-%02u%02u%02u.dmp", folder, name, now.wHour, now.wMinute,
                     now.wSecond);
    StringCchPrintfW(job.text, _countof(job.text), L"%s\\%s-%02u%02u%02u.txt", folder, name, now.wHour, now.wMinute,
                     now.wSecond);
    thread = CreateThread(NULL, 0, DumpProc, &job, 0, NULL);
    if (!thread)
        return;
    busy = TRUE;
    while (MsgWaitForMultipleObjects(1, &thread, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    {
        MSG msg;

        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                PostQuitMessage((int)msg.wParam);
                CloseHandle(thread);
                return;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    CloseHandle(thread);
    busy = FALSE;
    if (!IsWindow(owner))
        return;
    if (job.error)
        StringCchPrintfW(body, _countof(body), Tm(L"The dump file could not be written (error %lu)."), job.error);
    else
        StringCchPrintfW(body, _countof(body), Tm(L"The dump file and the list of its threads are on the desktop:\n\n%s"),
                         PathFindFileNameW(job.dump));
    ConfirmOpts o = { L"Create dump file", body, L"OK", NULL, NULL, NULL, FALSE };
    Dlg_Confirm(owner, o);
}
