/*
 * PROJECT:     LinOS NT Intel Wi-Fi 6 Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Keeping the messages of the driver in a file
 * COPYRIGHT:   Copyright 2026 LinOS Team
 */

#include "bsd.h"
#include "log.h"
#include <ntstrsafe.h>
#undef DbgPrint

#define LOG_SIZE 16384

/* Never wraps, how it began is what matters */
static char LogText[LOG_SIZE];
static volatile LONG LogUsed;
static LONG LogSaved;

void
iwx_log(const char *Format, ...)
{
    char Line[200];
    size_t Length = 0;
    va_list Args;
    LONG Start;

    va_start(Args, Format);
    (void)RtlStringCbVPrintfA(Line, sizeof(Line), Format, Args);
    va_end(Args);
    DbgPrint("%s", Line);

    if (!NT_SUCCESS(RtlStringCbLengthA(Line, sizeof(Line), &Length)))
        return;
    do
    {
        Start = LogUsed;
        if (Start + (LONG)Length > LOG_SIZE)
            return;
    } while (InterlockedCompareExchange(&LogUsed, Start + (LONG)Length, Start) != Start);
    memcpy(LogText + Start, Line, Length);
}

/* Needs the caller to be able to wait; the lock is given up meanwhile */
void
iwx_log_save(void)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\SystemRoot\\iwxwifi.log");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER Offset;
    ULONG Depth;
    HANDLE File;
    LONG Used;

    Depth = IwmDropLock();
    Used = LogUsed;
    if (Used != LogSaved && KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (NT_SUCCESS(ZwCreateFile(&File, FILE_WRITE_DATA | SYNCHRONIZE, &Attributes, &Io, NULL,
                                    FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF,
                                    FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0)))
        {
            Offset.QuadPart = 0;
            if (NT_SUCCESS(ZwWriteFile(File, NULL, NULL, NULL, &Io, LogText, (ULONG)Used, &Offset, NULL)))
                LogSaved = Used;
            ZwClose(File);
        }
    }
    IwmRetakeLock(Depth);
}
