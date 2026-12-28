/*
 * PROJECT:     LinOS NT Setup
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Moving picture beside the pages of Setup and behind its window
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define SETUP_LIGHTS_TIMER 0x4C49

/* Column: width of the picture; the panel to its right begins with a corner of the given radius */
VOID SetupLightsSetPanel(COLORREF Panel);
BOOL SetupLightsOpen(HWND hwndFrame, INT Column, INT Corner, INT Height, COLORREF Panel, BOOL Backdrop);
VOID SetupLightsClose(VOID);
/* The whole window lies on the lights, with its text, buttons and progress bars */
BOOL SetupGlowOpen(HWND hwndFrame, INT Column, INT Height);
/* Draws the next picture; returns the milliseconds until the one after it */
UINT SetupLightsStep(HWND hwndPage);
BOOL SetupLightsPaint(HDC hdc);
VOID SetupLightsFollow(HWND hwndFrame);

#ifdef __cplusplus
}
#endif
