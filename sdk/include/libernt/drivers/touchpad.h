/*
 * PROJECT:     LinOS NT
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Switches the touchpads on and off: win32k asks, the touchpad driver answers in the same call
 */

#pragma once

#define TOUCHPAD_CALLBACK_NAME L"\\Callback\\LinOSTouchpad"

/* First argument of the callback; the second one is a TOUCHPAD_SWITCH */
#define TOUCHPAD_SWITCH_QUERY   ((PVOID)(ULONG_PTR)1)
#define TOUCHPAD_SWITCH_SET     ((PVOID)(ULONG_PTR)2)

typedef struct _TOUCHPAD_SWITCH
{
    /* In for a set, out for a query */
    BOOLEAN Enabled;
    /* Out: the touchpads that run */
    ULONG Count;
} TOUCHPAD_SWITCH, *PTOUCHPAD_SWITCH;
