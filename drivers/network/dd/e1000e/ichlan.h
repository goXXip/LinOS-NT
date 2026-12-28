/*
 * PROJECT:     LinOS NT Intel Gigabit Ethernet Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ICH8 to ICH10 chipset LAN and 82571 to 82583 adapters
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#pragma once

BOOLEAN
E1000ClassicRecognize(
    _Inout_ PE1000_ADAPTER Adapter);

NDIS_STATUS
E1000ClassicResetHardware(
    _Inout_ PE1000_ADAPTER Adapter);

VOID
E1000ClassicHalt(
    _Inout_ PE1000_ADAPTER Adapter);
