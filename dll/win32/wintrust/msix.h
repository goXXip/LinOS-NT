/*
 * PROJECT:     LinOS NT wintrust
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Signature digests of MSIX and APPX packages
 */

#pragma once

struct msix_chunk
{
    const BYTE *data;
    ULONGLONG size;
};

/* SHA-256 over the chunks, one after the other */
typedef BOOL (*MSIX_HASH)(void *context, const struct msix_chunk *chunks, DWORD count, BYTE digest[32]);

BOOL msix_signature(const BYTE *view, ULONGLONG size, const BYTE **message, DWORD *message_size);
BOOL msix_verify(const BYTE *view, ULONGLONG size, const BYTE *digest, DWORD digest_size, MSIX_HASH hash, void *context);

#ifndef MSIX_HOST_TEST
BOOL msix_get_signed_message(SIP_SUBJECTINFO *info, DWORD *encoding, DWORD index, DWORD *size, BYTE *data);
BOOL msix_verify_indirect_data(SIP_SUBJECTINFO *info, SIP_INDIRECT_DATA *indirect);
#endif
