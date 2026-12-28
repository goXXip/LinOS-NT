/*
 * PROJECT:     LinOS NT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A cache that is in use does not stop the system when its file becomes smaller
 */

#include <stdint.h>
#include <stdio.h>

typedef void VOID;
typedef uint32_t ULONG;
typedef int32_t NTSTATUS;
typedef struct { const char *FileName; } FILE_OBJECT, *PFILE_OBJECT;
typedef struct { long long FileSize; } CC_FILE_SIZES, *PCC_FILE_SIZES;
typedef union { long long QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
#define _In_
#define FALSE 0
#define KernelMode 0
#define STATUS_SUCCESS ((NTSTATUS)0)
#define STATUS_PURGE_FAILED ((NTSTATUS)0xC0000435)
#define DPRINT1(...) (Messages++)

static int Busy, Calls, Delays, Messages, Failures;

static NTSTATUS CcSetFileSizesEx(PFILE_OBJECT FileObject, PCC_FILE_SIZES Sizes)
{
    Calls++;
    if (Busy == 0)
        return STATUS_SUCCESS;
    if (Busy > 0)
        Busy--;
    return STATUS_PURGE_FAILED;
}

static void KeDelayExecutionThread(int Mode, int Alertable, PLARGE_INTEGER Interval)
{
    Delays++;
    if (Interval->QuadPart >= 0)
        Failures++;
}

#include "cache_size.h"

static void Check(int BusyFor, int ExpectedCalls, int ExpectedMessages)
{
    FILE_OBJECT File = { "f" };
    CC_FILE_SIZES Sizes = { 0 };

    Busy = BusyFor;
    Calls = Delays = Messages = 0;
    NtfsSetCacheFileSizes(&File, &Sizes);
    if (Calls != ExpectedCalls || Delays != ExpectedCalls - 1 || Messages != ExpectedMessages)
    {
        printf("busy %d: %d calls, %d delays, %d messages\n", BusyFor, Calls, Delays, Messages);
        Failures++;
    }
}

int main(void)
{
    Check(0, 1, 0);
    Check(3, 4, 0);
    Check(-1, NTFS_CACHE_SIZE_TRIES + 1, 1);
    return Failures != 0;
}
