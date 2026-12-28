/*
 * PROJECT:     LinOS NT storage
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Recognising a disk that belongs to an Intel RAID volume
 * COPYRIGHT:   Copyright 2026 LinOS NT contributors
 */

#pragma once

/*
 * Intel's firmware RAID keeps its metadata at the end of every member; the
 * block before the last one starts with this text and holds the number of
 * volumes. Such a disk carries only part of the data, so it must not be
 * offered as a disk of its own: writing to it would destroy the volume.
 */
#define INTEL_RAID_SIGNATURE        "Intel Raid ISM Cfg Sig. "
#define INTEL_RAID_VOLUME_COUNT     0x39
#define INTEL_RAID_BLOCKS_FROM_END  2

FORCEINLINE
BOOLEAN
IntelRaidIsMember(_In_reads_bytes_(512) const UCHAR *Block)
{
    return RtlCompareMemory(Block, INTEL_RAID_SIGNATURE, sizeof(INTEL_RAID_SIGNATURE) - 1) ==
               sizeof(INTEL_RAID_SIGNATURE) - 1 &&
           Block[INTEL_RAID_VOLUME_COUNT] != 0;
}
