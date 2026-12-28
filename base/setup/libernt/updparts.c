/*
 * PROJECT:     LinOS NT Setup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Builds an update image out of the installed files and the blocks that changed
 */

#include "libernt.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <zlib.h>

#include "update.h"

#define NDEBUG
#include <debug.h>

/*
 * <base>.liste, little endian, packed:
 *   PARTS_HEADER
 *   Segments times: ULONGLONG Length, USHORT PathChars, WCHAR Path[PathChars]
 *   Blocks times:   BYTE Hash[16], ULONG Stored
 * The segments follow each other in the image and each is cut into blocks of its own. Path names the installed
 * file with the same contents. <base>.parca holds the blocks one after the other: Stored is 0 for a block of
 * zeros, the block's own length when it is not compressed, and the length of its zlib stream otherwise.
 */
#define PARTS_MAGIC             "LNTPARCA"
#define PARTS_VERSION           1
#define PARTS_HASH              16
#define PARTS_BLOCK_RECORD      (PARTS_HASH + sizeof(ULONG))
#define PARTS_LIST_MAX          (32 * 1024 * 1024)
#define PARTS_BLOCK_MAX         (1024 * 1024)
#define PARTS_JOIN_GAP          (128 * 1024)
#define PARTS_TRIES             4
#define PARTS_RETRY_DELAY       3000
#define PARTS_READ              (64 * 1024)

typedef struct _PARTS_HEADER
{
    CHAR Magic[8];
    ULONG Version;
    ULONG BlockSize;
    ULONGLONG ImageSize;
    ULONG Segments;
    ULONG Blocks;
} PARTS_HEADER, *PPARTS_HEADER;

C_ASSERT(sizeof(PARTS_HEADER) == 32);

typedef struct _PARTS_BLOCK
{
    ULONGLONG Target;
    ULONGLONG Source;
    ULONG Length;
    ULONG Stored;
    const BYTE* Hash;
    BOOL Missing;
} PARTS_BLOCK, *PPARTS_BLOCK;

typedef struct _PARTS_STATE
{
    HINTERNET Session;
    HINTERNET Connection;
    BOOL Secure;
    WCHAR UrlPath[1024];
    BCRYPT_ALG_HANDLE Algorithm;
    HANDLE Image;
    PBYTE List;
    DWORD ListSize;
    PPARTS_BLOCK Blocks;
    ULONG BlockCount;
    PBYTE Plain;
    PBYTE Packed;
    PUPDATE_PROGRESS Progress;
    PVOID Context;
    ULONGLONG Done;
    ULONGLONG Total;
} PARTS_STATE, *PPARTS_STATE;

static BOOL
BlockMatches(
    _In_ PPARTS_STATE State,
    _In_ const PARTS_BLOCK* Block,
    _In_ PBYTE Data)
{
    BCRYPT_HASH_HANDLE hHash;
    BYTE Hash[32];
    BOOL Matches;

    if (!BCRYPT_SUCCESS(BCryptCreateHash(State->Algorithm, &hHash, NULL, 0, NULL, 0, 0)))
        return FALSE;
    Matches = BCRYPT_SUCCESS(BCryptHashData(hHash, Data, Block->Length, 0)) &&
              BCRYPT_SUCCESS(BCryptFinishHash(hHash, Hash, sizeof(Hash), 0)) &&
              memcmp(Hash, Block->Hash, PARTS_HASH) == 0;
    BCryptDestroyHash(hHash);
    return Matches;
}

static DWORD
WriteBlock(
    _In_ PPARTS_STATE State,
    _In_ const PARTS_BLOCK* Block,
    _In_ const BYTE* Data)
{
    LARGE_INTEGER Position;
    DWORD Written;

    Position.QuadPart = Block->Target;
    if (!SetFilePointerEx(State->Image, Position, NULL, FILE_BEGIN) ||
        !WriteFile(State->Image, Data, Block->Length, &Written, NULL))
    {
        return GetLastError();
    }
    return Written == Block->Length ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
}

/* Opens a GET request for the list, or for a part of the blocks when Length is not 0 */
static DWORD
OpenPart(
    _In_ PPARTS_STATE State,
    _In_ PCWSTR Extension,
    _In_ ULONGLONG Offset,
    _In_ ULONGLONG Length,
    _Out_ HINTERNET* Request)
{
    WCHAR Path[1024 + 16], Range[96];
    DWORD Status = 0, Size = sizeof(Status), Error = ERROR_SUCCESS;
    HINTERNET hRequest;

    *Request = NULL;
    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s%s", State->UrlPath, Extension);
    hRequest = WinHttpOpenRequest(State->Connection, L"GET", Path, NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, State->Secure ? WINHTTP_FLAG_SECURE : 0);
    if (!hRequest)
        return GetLastError();

    Range[0] = UNICODE_NULL;
    if (Length)
        StringCchPrintfW(Range, ARRAYSIZE(Range), L"Range: bytes=%I64u-%I64u\r\n", Offset, Offset + Length - 1);

    if (!WinHttpSendRequest(hRequest, Length ? Range : WINHTTP_NO_ADDITIONAL_HEADERS, Length ? (DWORD)-1 : 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, NULL) ||
        !WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &Status, &Size, WINHTTP_NO_HEADER_INDEX))
    {
        Error = GetLastError();
        if (Error == ERROR_SUCCESS)
            Error = ERROR_WINHTTP_CONNECTION_ERROR;
    }
    else if (Status != (Length ? HTTP_STATUS_PARTIAL_CONTENT : HTTP_STATUS_OK))
    {
        DPRINT1("The update server answered %lu for %S\n", Status, Path);
        Error = Status >= 500 ? ERROR_WINHTTP_CONNECTION_ERROR : ERROR_NOT_SUPPORTED;
    }

    if (Error != ERROR_SUCCESS)
        WinHttpCloseHandle(hRequest);
    else
        *Request = hRequest;
    return Error;
}

static DWORD
ReadPart(
    _In_ HINTERNET Request,
    _Out_writes_bytes_(Length) PBYTE Data,
    _In_ DWORD Length)
{
    DWORD Read;

    while (Length)
    {
        if (!WinHttpReadData(Request, Data, min(Length, PARTS_READ), &Read))
            return GetLastError() ? GetLastError() : ERROR_WINHTTP_CONNECTION_ERROR;
        if (Read == 0)
            return ERROR_WINHTTP_CONNECTION_ERROR;
        Data += Read;
        Length -= Read;
    }
    return ERROR_SUCCESS;
}

static DWORD
ConnectParts(
    _In_ PPARTS_STATE State,
    _In_ PCWSTR Url)
{
    URL_COMPONENTS Components = { sizeof(Components) };
    WCHAR Host[256];

    Components.lpszHostName = Host;
    Components.dwHostNameLength = ARRAYSIZE(Host);
    Components.lpszUrlPath = State->UrlPath;
    Components.dwUrlPathLength = ARRAYSIZE(State->UrlPath);
    if (!WinHttpCrackUrl(Url, 0, 0, &Components))
        return GetLastError();
    State->Secure = Components.nScheme == INTERNET_SCHEME_HTTPS;

    State->Session = WinHttpOpen(L"LinOS Update", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                 WINHTTP_NO_PROXY_BYPASS, 0);
    if (!State->Session)
        return GetLastError();
    State->Connection = WinHttpConnect(State->Session, Host, Components.nPort, 0);
    return State->Connection ? ERROR_SUCCESS : GetLastError();
}

static DWORD
DownloadList(
    _In_ PPARTS_STATE State)
{
    HINTERNET Request;
    DWORD Length = 0, Size = sizeof(Length), Error;

    Error = OpenPart(State, L".liste", 0, 0, &Request);
    if (Error != ERROR_SUCCESS)
        return Error;

    if (!WinHttpQueryHeaders(Request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &Length, &Size, WINHTTP_NO_HEADER_INDEX) ||
        Length < sizeof(PARTS_HEADER) || Length > PARTS_LIST_MAX)
    {
        Error = ERROR_INVALID_DATA;
    }
    else
    {
        State->List = HeapAlloc(ProcessHeap, 0, Length);
        State->ListSize = Length;
        Error = State->List ? ReadPart(Request, State->List, Length) : ERROR_NOT_ENOUGH_MEMORY;
    }
    WinHttpCloseHandle(Request);
    return Error;
}

/* Turns a path of the image into the path of the installed file */
static HANDLE
OpenInstalledFile(
    _In_reads_(Chars) const WCHAR* Name,
    _In_ USHORT Chars)
{
    static const WCHAR WindowsPrefix[] = L"Windows\\";
    const USHORT PrefixChars = ARRAYSIZE(WindowsPrefix) - 1;
    WCHAR Path[2 * MAX_PATH];
    UINT Length;

    Length = GetWindowsDirectoryW(Path, MAX_PATH);
    if (Chars == 0 || Chars >= MAX_PATH || Length < 3 || Length >= MAX_PATH)
        return INVALID_HANDLE_VALUE;

    if (Chars > PrefixChars && _wcsnicmp(Name, WindowsPrefix, PrefixChars) == 0)
    {
        if (Path[Length - 1] != L'\\')
            Path[Length++] = L'\\';
        Name += PrefixChars;
        Chars -= PrefixChars;
    }
    else
    {
        Length = 3;
    }
    memcpy(&Path[Length], Name, Chars * sizeof(WCHAR));
    Path[Length + Chars] = UNICODE_NULL;
    return CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
}

/* Fills in every block the installed system already has and marks the others */
static DWORD
CopyInstalledBlocks(
    _In_ PPARTS_STATE State,
    _In_ ULONGLONG ImageSize)
{
    const PARTS_HEADER* Header = (const PARTS_HEADER*)State->List;
    const BYTE* Segment;
    const BYTE* Record;
    ULONGLONG Target = 0, Source = 0, SegmentLength, Remaining = State->ListSize - sizeof(*Header);
    ULONG Index, Block = 0;
    DWORD Error, Read;

    if (memcmp(Header->Magic, PARTS_MAGIC, sizeof(Header->Magic)) != 0 || Header->Version != PARTS_VERSION ||
        Header->BlockSize == 0 || Header->BlockSize > PARTS_BLOCK_MAX || Header->ImageSize != ImageSize ||
        (ULONGLONG)Header->Blocks * PARTS_BLOCK_RECORD > Remaining)
    {
        return ERROR_INVALID_DATA;
    }
    Remaining -= (ULONGLONG)Header->Blocks * PARTS_BLOCK_RECORD;
    Segment = State->List + sizeof(*Header);
    Record = Segment + Remaining;

    State->BlockCount = Header->Blocks;
    State->Blocks = HeapAlloc(ProcessHeap, HEAP_ZERO_MEMORY, (SIZE_T)Header->Blocks * sizeof(PARTS_BLOCK));
    State->Plain = HeapAlloc(ProcessHeap, 0, Header->BlockSize);
    State->Packed = HeapAlloc(ProcessHeap, 0, Header->BlockSize);
    if (!State->Blocks || !State->Plain || !State->Packed)
        return ERROR_NOT_ENOUGH_MEMORY;

    for (Index = 0; Index < Header->Segments; Index++)
    {
        WCHAR Name[MAX_PATH];
        USHORT Chars;
        HANDLE File;

        if (Remaining < sizeof(ULONGLONG) + sizeof(USHORT))
            return ERROR_INVALID_DATA;
        memcpy(&SegmentLength, Segment, sizeof(SegmentLength));
        memcpy(&Chars, Segment + sizeof(SegmentLength), sizeof(Chars));
        Segment += sizeof(SegmentLength) + sizeof(Chars);
        Remaining -= sizeof(SegmentLength) + sizeof(Chars);
        if (Chars >= ARRAYSIZE(Name) || Remaining < Chars * sizeof(WCHAR) || SegmentLength > ImageSize - Target)
            return ERROR_INVALID_DATA;
        memcpy(Name, Segment, Chars * sizeof(WCHAR));
        Segment += Chars * sizeof(WCHAR);
        Remaining -= Chars * sizeof(WCHAR);

        File = OpenInstalledFile(Name, Chars);
        while (SegmentLength)
        {
            PPARTS_BLOCK Entry = &State->Blocks[Block];

            if (Block >= State->BlockCount)
            {
                Error = ERROR_INVALID_DATA;
                break;
            }
            Entry->Target = Target;
            Entry->Source = Source;
            Entry->Length = (ULONG)min(SegmentLength, Header->BlockSize);
            Entry->Hash = Record;
            memcpy(&Entry->Stored, Record + PARTS_HASH, sizeof(Entry->Stored));
            Record += PARTS_BLOCK_RECORD;
            Error = Entry->Stored > Entry->Length ? ERROR_INVALID_DATA : ERROR_SUCCESS;
            if (Error != ERROR_SUCCESS)
                break;

            Read = 0;
            if (File != INVALID_HANDLE_VALUE && !ReadFile(File, State->Plain, Entry->Length, &Read, NULL))
                Read = 0;
            if (Entry->Stored == 0)
            {
                ZeroMemory(State->Plain, Entry->Length);
                Error = WriteBlock(State, Entry, State->Plain);
            }
            else if (Read == Entry->Length && BlockMatches(State, Entry, State->Plain))
            {
                Error = WriteBlock(State, Entry, State->Plain);
            }
            else
            {
                Entry->Missing = TRUE;
                State->Total += Entry->Stored;
            }
            if (Error == ERROR_SUCCESS && (Block & 15) == 0 && !State->Progress(State->Context, Target, ImageSize))
                Error = ERROR_CANCELLED;
            if (Error != ERROR_SUCCESS)
                break;

            Source += Entry->Stored;
            Target += Entry->Length;
            SegmentLength -= Entry->Length;
            Block++;
        }
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);
        if (SegmentLength)
            return Error;
    }
    return Target == ImageSize && Block == State->BlockCount ? ERROR_SUCCESS : ERROR_INVALID_DATA;
}

/* Downloads the missing blocks from First on in one request and returns the block after the last one written */
static DWORD
DownloadRun(
    _In_ PPARTS_STATE State,
    _Inout_ PULONG First)
{
    PPARTS_BLOCK Blocks = State->Blocks;
    ULONG Index, Last = *First;
    ULONGLONG End;
    HINTERNET Request;
    DWORD Error;

    End = Blocks[Last].Source + Blocks[Last].Stored;
    for (Index = Last + 1; Index < State->BlockCount && Blocks[Index].Source - End <= PARTS_JOIN_GAP; Index++)
    {
        if (Blocks[Index].Missing)
        {
            Last = Index;
            End = Blocks[Index].Source + Blocks[Index].Stored;
        }
    }

    Error = OpenPart(State, L".parca", Blocks[*First].Source, End - Blocks[*First].Source, &Request);
    if (Error != ERROR_SUCCESS)
        return Error;

    for (Index = *First; Index <= Last; Index++)
    {
        PPARTS_BLOCK Block = &Blocks[Index];
        PBYTE Data = State->Packed;
        uLongf Length = Block->Length;

        if (Block->Stored == 0)
            continue;
        Error = ReadPart(Request, State->Packed, Block->Stored);
        if (Error != ERROR_SUCCESS)
            break;
        if (!Block->Missing)
            continue;

        if (Block->Stored != Block->Length)
        {
            Data = State->Plain;
            if (uncompress(Data, &Length, State->Packed, Block->Stored) != Z_OK || Length != Block->Length)
                Error = ERROR_CRC;
        }
        if (Error == ERROR_SUCCESS && !BlockMatches(State, Block, Data))
            Error = ERROR_CRC;
        if (Error == ERROR_SUCCESS)
            Error = WriteBlock(State, Block, Data);
        if (Error != ERROR_SUCCESS)
            break;

        Block->Missing = FALSE;
        State->Done += Block->Stored;
        *First = Index + 1;
        if (!State->Progress(State->Context, State->Done, State->Total))
        {
            Error = ERROR_CANCELLED;
            break;
        }
    }
    WinHttpCloseHandle(Request);
    return Error;
}

static DWORD
DownloadMissingBlocks(
    _In_ PPARTS_STATE State)
{
    ULONG Index = 0, Before, Tries = 0, Wait;
    DWORD Error;

    if (!State->Progress(State->Context, 0, State->Total))
        return ERROR_CANCELLED;
    for (;;)
    {
        while (Index < State->BlockCount && !State->Blocks[Index].Missing)
            Index++;
        if (Index == State->BlockCount)
            return ERROR_SUCCESS;

        Before = Index;
        Error = DownloadRun(State, &Index);
        if (Error == ERROR_SUCCESS)
        {
            Tries = 0;
            continue;
        }
        if (Index != Before)
            Tries = 0;
        if (Error == ERROR_CANCELLED || Error == ERROR_NOT_SUPPORTED || Error == ERROR_DISK_FULL ||
            ++Tries == PARTS_TRIES)
        {
            return Error;
        }
        DPRINT1("Update block %lu failed with %lu, trying again\n", Index, Error);
        for (Wait = 0; Wait < PARTS_RETRY_DELAY; Wait += 250)
        {
            Sleep(250);
            if (!State->Progress(State->Context, State->Done, State->Total))
                return ERROR_CANCELLED;
        }
    }
}

DWORD
BuildImageFromParts(
    _In_ PCWSTR Url,
    _In_ ULONGLONG ImageSize,
    _In_ PCWSTR OutPath,
    _In_ PUPDATE_PROGRESS Compare,
    _In_ PUPDATE_PROGRESS Download,
    _In_ PVOID Context)
{
    PARTS_STATE State = { 0 };
    LARGE_INTEGER Size;
    DWORD Error;

    State.Image = INVALID_HANDLE_VALUE;
    State.Progress = Compare;
    State.Context = Context;

    Error = Compare(Context, 0, ImageSize) ? ConnectParts(&State, Url) : ERROR_CANCELLED;
    if (Error == ERROR_SUCCESS)
        Error = DownloadList(&State);
    if (Error == ERROR_SUCCESS &&
        !BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&State.Algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
    {
        State.Algorithm = NULL;
        Error = ERROR_NOT_SUPPORTED;
    }
    if (Error == ERROR_SUCCESS)
    {
        State.Image = CreateFileW(OutPath, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        Size.QuadPart = ImageSize;
        if (State.Image == INVALID_HANDLE_VALUE ||
            !SetFilePointerEx(State.Image, Size, NULL, FILE_BEGIN) || !SetEndOfFile(State.Image))
        {
            Error = GetLastError();
        }
    }
    if (Error == ERROR_SUCCESS)
        Error = CopyInstalledBlocks(&State, ImageSize);
    if (Error == ERROR_SUCCESS)
    {
        DPRINT1("The update needs %I64u bytes of blocks for an image of %I64u\n", State.Total, ImageSize);
        State.Progress = Download;
        Error = DownloadMissingBlocks(&State);
    }

    if (State.Image != INVALID_HANDLE_VALUE)
    {
        CloseHandle(State.Image);
        if (Error != ERROR_SUCCESS)
            DeleteFileW(OutPath);
    }
    if (State.Algorithm)
        BCryptCloseAlgorithmProvider(State.Algorithm, 0);
    if (State.Connection)
        WinHttpCloseHandle(State.Connection);
    if (State.Session)
        WinHttpCloseHandle(State.Session);
    if (State.List)
        HeapFree(ProcessHeap, 0, State.List);
    if (State.Blocks)
        HeapFree(ProcessHeap, 0, State.Blocks);
    if (State.Plain)
        HeapFree(ProcessHeap, 0, State.Plain);
    if (State.Packed)
        HeapFree(ProcessHeap, 0, State.Packed);
    return Error;
}
