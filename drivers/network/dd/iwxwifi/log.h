/*
 * PROJECT:     LinOS NT Intel Wi-Fi 6 Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Keeping the messages of the driver in a file
 * COPYRIGHT:   Copyright 2026 LinOS Team
 */

#pragma once

/* Messages also go to iwxwifi.log in the system directory, real machines rarely have a debugger attached */
void iwx_log(const char *Format, ...);
void iwx_log_save(void);
#define DbgPrint iwx_log
