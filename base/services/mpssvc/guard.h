/*
 * PROJECT:     LinOS NT Firewall service
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Asking the user about programs that open a port
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#pragma once

#include <windows.h>

#define MPS_POLICY_KEY  L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy"
#define MPS_RULES_KEY   MPS_POLICY_KEY L"\\FirewallRules"

/* What lntguard.exe ends with; everything else is no answer */
#define GUARD_EXIT_ALLOW    0x4C01
#define GUARD_EXIT_BLOCK    0x4C02

/* TRUE when Name is set to Value in both of the profiles that a computer at home can be in */
BOOL
MpsPolicyIs(
    _In_ PCWSTR Name,
    _In_ DWORD Value);

DWORD WINAPI
MpsGuardThread(
    _In_ PVOID StopEvent);
