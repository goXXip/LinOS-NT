/*
 * PROJECT:     LinOS NT wintrust
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Signature digests of MSIX and APPX packages
 *
 * AppxSignature.p7x is "PKCX" followed by a PKCS #7 message. Its indirect data holds "APPX" and then one
 * tagged SHA-256 for each signed part of the package:
 *   AXPC  every byte in front of the signature's own ZIP entry
 *   AXCD  the central directory as it was before the signature was added
 *   AXCT  [Content_Types].xml, AXBM  AppxBlockMap.xml, AXCI  AppxMetadata\CodeIntegrity.cat
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#ifdef MSIX_HOST_TEST
#include "msix_host.h"
#else
#include "windef.h"
#include "winbase.h"
#include "wincrypt.h"
#include "wintrust.h"
#include "mssip.h"
#endif
#include "zlib.h"
#include "msix.h"

#define MSIX_MAX_PART (64 * 1024 * 1024)

static ULONGLONG get_le(const BYTE *p, int bytes)
{
    ULONGLONG v = 0;

    while (bytes--) v = v << 8 | p[bytes];
    return v;
}

static void put_le(BYTE *p, int bytes, ULONGLONG v)
{
    int i;

    for (i = 0; i < bytes; i++, v >>= 8) p[i] = (BYTE)v;
}

struct msix_entry
{
    const BYTE *header;     /* in the central directory */
    ULONGLONG header_size;
    ULONGLONG offset, packed, size;
    WORD method, flags;
};

struct msix_layout
{
    const BYTE *view;
    ULONGLONG size;
    ULONGLONG dir, dir_size, count;
    const BYTE *end, *end64, *locator;
};

static BOOL msix_open(const BYTE *view, ULONGLONG size, struct msix_layout *zip)
{
    const BYTE *end;
    ULONGLONG after;

    memset(zip, 0, sizeof(*zip));
    if (size < 22 + 30) return FALSE;
    /* A package has no archive comment, so the end record is the end of the file */
    end = view + size - 22;
    if (memcmp(end, "PK\5\6", 4) || get_le(end + 20, 2)) return FALSE;
    zip->view = view;
    zip->size = size;
    zip->end = end;
    zip->count = get_le(end + 10, 2);
    zip->dir_size = get_le(end + 12, 4);
    zip->dir = get_le(end + 16, 4);
    after = size - 22;
    if (size >= 22 + 20 + 56 && !memcmp(end - 20, "PK\6\7", 4))
    {
        ULONGLONG at = get_le(end - 20 + 8, 8);

        if (at != size - 22 - 20 - 56 || memcmp(view + at, "PK\6\6", 4) || get_le(view + at + 4, 8) != 44) return FALSE;
        zip->locator = end - 20;
        zip->end64 = view + at;
        zip->count = get_le(view + at + 32, 8);
        zip->dir_size = get_le(view + at + 40, 8);
        zip->dir = get_le(view + at + 48, 8);
        after = at;
    }
    return zip->dir <= after && zip->dir_size == after - zip->dir && zip->count <= zip->dir_size / 46;
}

static BOOL msix_entry_at(const struct msix_layout *zip, ULONGLONG at, struct msix_entry *entry)
{
    const BYTE *p = zip->view + at, *extra, *extra_end;
    ULONGLONG left = zip->dir + zip->dir_size - at;
    DWORD name_len;

    if (left < 46 || memcmp(p, "PK\1\2", 4)) return FALSE;
    name_len = (DWORD)get_le(p + 28, 2);
    entry->header = p;
    entry->header_size = 46 + name_len + get_le(p + 30, 2) + get_le(p + 32, 2);
    if (entry->header_size > left) return FALSE;
    entry->flags = (WORD)get_le(p + 8, 2);
    entry->method = (WORD)get_le(p + 10, 2);
    entry->packed = get_le(p + 20, 4);
    entry->size = get_le(p + 24, 4);
    entry->offset = get_le(p + 42, 4);
    extra = p + 46 + name_len;
    extra_end = extra + get_le(p + 30, 2);
    while (extra_end - extra >= 4)
    {
        DWORD id = (DWORD)get_le(extra, 2), len = (DWORD)get_le(extra + 2, 2);

        extra += 4;
        if (len > extra_end - extra) return FALSE;
        if (id == 1)
        {
            const BYTE *q = extra, *q_end = extra + len;
            ULONGLONG *fields[3], v;
            int i;

            fields[0] = &entry->size;
            fields[1] = &entry->packed;
            fields[2] = &entry->offset;
            for (i = 0; i < 3; i++)
            {
                if (*fields[i] != 0xFFFFFFFF) continue;
                if (q_end - q < 8) return FALSE;
                v = get_le(q, 8);
                *fields[i] = v;
                q += 8;
            }
        }
        extra += len;
    }
    return TRUE;
}

/* Finds the one entry of that name; two entries of one name are an error */
static BOOL msix_find(const struct msix_layout *zip, const char *name, struct msix_entry *found, BOOL *present)
{
    ULONGLONG at = zip->dir, i;
    size_t len = strlen(name);
    struct msix_entry entry;

    *present = FALSE;
    for (i = 0; i < zip->count; i++, at += entry.header_size)
    {
        if (!msix_entry_at(zip, at, &entry)) return FALSE;
        if (get_le(entry.header + 28, 2) != len || _strnicmp((const char *)entry.header + 46, name, len)) continue;
        if (*present) return FALSE;
        *found = entry;
        *present = TRUE;
    }
    return at == zip->dir + zip->dir_size;
}

static const BYTE *msix_data(const struct msix_layout *zip, const struct msix_entry *entry)
{
    ULONGLONG start;

    if (entry->offset > zip->dir || zip->dir - entry->offset < 30) return NULL;
    if (memcmp(zip->view + entry->offset, "PK\3\4", 4)) return NULL;
    start = entry->offset + 30 + get_le(zip->view + entry->offset + 26, 2) + get_le(zip->view + entry->offset + 28, 2);
    if (start > zip->dir || entry->packed > zip->dir - start) return NULL;
    return zip->view + start;
}

/* The unpacked bytes of an entry, for the caller to free */
static BYTE *msix_unpack(const struct msix_layout *zip, const struct msix_entry *entry)
{
    const BYTE *data = msix_data(zip, entry);
    BYTE *out;
    z_stream stream;
    int ret;

    if (!data || entry->size > MSIX_MAX_PART || entry->packed > MSIX_MAX_PART || (entry->flags & 1)) return NULL;
    if (!(out = malloc(entry->size ? (size_t)entry->size : 1))) return NULL;
    if (entry->method == 0 && entry->packed == entry->size)
    {
        memcpy(out, data, (size_t)entry->size);
        return out;
    }
    memset(&stream, 0, sizeof(stream));
    if (entry->method == 8 && inflateInit2(&stream, -MAX_WBITS) == Z_OK)
    {
        stream.next_in = (Bytef *)data;
        stream.avail_in = (uInt)entry->packed;
        stream.next_out = out;
        stream.avail_out = (uInt)entry->size;
        ret = inflate(&stream, Z_FINISH);
        inflateEnd(&stream);
        if (ret == Z_STREAM_END && stream.total_out == entry->size) return out;
    }
    free(out);
    return NULL;
}

/* The PKCS #7 message, for the caller to free; a bundle may hold its signature compressed */
BYTE *msix_signature(const BYTE *view, ULONGLONG size, DWORD *message_size)
{
    struct msix_layout zip;
    struct msix_entry entry;
    BYTE *data;
    BOOL present;

    if (!msix_open(view, size, &zip) || !msix_find(&zip, "AppxSignature.p7x", &entry, &present) || !present) return NULL;
    if (entry.size <= 4 || !(data = msix_unpack(&zip, &entry))) return NULL;
    if (memcmp(data, "PKCX", 4))
    {
        free(data);
        return NULL;
    }
    *message_size = (DWORD)entry.size - 4;
    memmove(data, data + 4, *message_size);
    return data;
}

static BOOL msix_check_part(const struct msix_layout *zip, const char *name, const BYTE *expected, MSIX_HASH hash, void *context)
{
    struct msix_entry entry;
    struct msix_chunk chunk;
    BYTE digest[32], *data;
    BOOL present, ret;

    if (!msix_find(zip, name, &entry, &present)) return FALSE;
    if (!expected || !present) return !expected && !present;
    if (!(data = msix_unpack(zip, &entry))) return FALSE;
    chunk.data = data;
    chunk.size = entry.size;
    ret = hash(context, &chunk, 1, digest) && !memcmp(digest, expected, sizeof(digest));
    free(data);
    return ret;
}

BOOL msix_verify(const BYTE *view, ULONGLONG size, const BYTE *digest, DWORD digest_size, MSIX_HASH hash, void *context)
{
    static const char tags[5][5] = { "AXPC", "AXCD", "AXCT", "AXBM", "AXCI" };
    const BYTE *expected[5] = { NULL };
    struct msix_layout zip;
    struct msix_entry sig;
    struct msix_chunk chunk[5];
    BYTE end64[56], locator[20], end[22], computed[32];
    ULONGLONG sig_end, dir_size;
    BOOL present;
    DWORD i, n;

    if (digest_size < 4 || (digest_size - 4) % 36 || memcmp(digest, "APPX", 4)) return FALSE;
    for (i = 4; i < digest_size; i += 36)
    {
        for (n = 0; n < 5 && memcmp(digest + i, tags[n], 4); n++) ;
        if (n == 5 || expected[n]) return FALSE;
        expected[n] = digest + i + 4;
    }
    if (!expected[0] || !expected[1] || !expected[2] || !expected[3]) return FALSE;

    if (!msix_open(view, size, &zip) || !msix_find(&zip, "AppxSignature.p7x", &sig, &present) || !present) return FALSE;
    /* Nothing unsigned may hide behind the signature: it is the last file and the last directory entry */
    if (!msix_data(&zip, &sig)) return FALSE;
    sig_end = msix_data(&zip, &sig) - view + sig.packed;
    if (sig_end != zip.dir || sig.header + sig.header_size != view + zip.dir + zip.dir_size) return FALSE;

    chunk[0].data = view;
    chunk[0].size = sig.offset;
    if (!hash(context, chunk, 1, computed) || memcmp(computed, expected[0], 32)) return FALSE;

    dir_size = zip.dir_size - sig.header_size;
    n = 0;
    chunk[n].data = view + zip.dir;
    chunk[n++].size = dir_size;
    if (zip.end64)
    {
        memcpy(end64, zip.end64, sizeof(end64));
        put_le(end64 + 24, 8, zip.count - 1);
        put_le(end64 + 32, 8, zip.count - 1);
        put_le(end64 + 40, 8, dir_size);
        put_le(end64 + 48, 8, sig.offset);
        chunk[n].data = end64;
        chunk[n++].size = sizeof(end64);
        memcpy(locator, zip.locator, sizeof(locator));
        put_le(locator + 8, 8, sig.offset + dir_size);
        chunk[n].data = locator;
        chunk[n++].size = sizeof(locator);
    }
    memcpy(end, zip.end, sizeof(end));
    if (get_le(end + 8, 2) != 0xFFFF) put_le(end + 8, 2, zip.count - 1);
    if (get_le(end + 10, 2) != 0xFFFF) put_le(end + 10, 2, zip.count - 1);
    if (get_le(end + 12, 4) != 0xFFFFFFFF) put_le(end + 12, 4, dir_size);
    if (get_le(end + 16, 4) != 0xFFFFFFFF) put_le(end + 16, 4, sig.offset);
    chunk[n].data = end;
    chunk[n++].size = sizeof(end);
    if (!hash(context, chunk, n, computed) || memcmp(computed, expected[1], 32)) return FALSE;

    return msix_check_part(&zip, "[Content_Types].xml", expected[2], hash, context) &&
           msix_check_part(&zip, "AppxBlockMap.xml", expected[3], hash, context) &&
           msix_check_part(&zip, "AppxMetadata/CodeIntegrity.cat", expected[4], hash, context);
}

#ifndef MSIX_HOST_TEST

static BOOL msix_crypt_hash(void *context, const struct msix_chunk *chunks, DWORD count, BYTE digest[32])
{
    HCRYPTPROV prov = *(HCRYPTPROV *)context;
    HCRYPTHASH hash;
    DWORD i, len = 32;
    BOOL ret;

    if (!CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) return FALSE;
    for (i = 0, ret = TRUE; ret && i < count; i++)
    {
        const BYTE *data = chunks[i].data;
        ULONGLONG left = chunks[i].size;

        while (ret && left)
        {
            DWORD part = (DWORD)min(left, 16 * 1024 * 1024);

            ret = CryptHashData(hash, data, part, 0);
            data += part;
            left -= part;
        }
    }
    if (ret) ret = CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0) && len == 32;
    CryptDestroyHash(hash);
    return ret;
}

static const BYTE *msix_map(SIP_SUBJECTINFO *info, ULONGLONG *size)
{
    HANDLE file = info->hFile, mapping;
    const BYTE *view = NULL;
    LARGE_INTEGER length;
    BOOL opened = FALSE;

    if (!file || file == INVALID_HANDLE_VALUE)
    {
        file = CreateFileW(info->pwsFileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE) return NULL;
        opened = TRUE;
    }
    if (GetFileSizeEx(file, &length) && (mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL)))
    {
        *size = length.QuadPart;
        view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        CloseHandle(mapping);
    }
    if (opened) CloseHandle(file);
    return view;
}

BOOL msix_get_signed_message(SIP_SUBJECTINFO *info, DWORD *encoding, DWORD index, DWORD *size, BYTE *data)
{
    const BYTE *view;
    BYTE *message;
    ULONGLONG view_size;
    DWORD message_size;
    BOOL ret = FALSE;

    if (index || !size)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(view = msix_map(info, &view_size))) return FALSE;
    if (!(message = msix_signature(view, view_size, &message_size)))
        SetLastError(TRUST_E_NOSIGNATURE);
    else if (data && *size < message_size)
    {
        *size = message_size;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
    }
    else
    {
        if (data) memcpy(data, message, message_size);
        *size = message_size;
        if (encoding) *encoding = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;
        ret = TRUE;
    }
    free(message);
    UnmapViewOfFile(view);
    return ret;
}

BOOL msix_verify_indirect_data(SIP_SUBJECTINFO *info, SIP_INDIRECT_DATA *indirect)
{
    const BYTE *view;
    ULONGLONG size;
    HCRYPTPROV prov;
    BOOL ret;

    if (strcmp(indirect->DigestAlgorithm.pszObjId, szOID_NIST_sha256))
    {
        SetLastError(TRUST_E_BAD_DIGEST);
        return FALSE;
    }
    if (!(view = msix_map(info, &size))) return FALSE;
    if ((ret = CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)))
    {
        ret = msix_verify(view, size, indirect->Digest.pbData, indirect->Digest.cbData, msix_crypt_hash, &prov);
        CryptReleaseContext(prov, 0);
        if (!ret) SetLastError(TRUST_E_BAD_DIGEST);
    }
    UnmapViewOfFile(view);
    return ret;
}

#endif
