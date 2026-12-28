/*
 * PROJECT:     LinOS NT Shell
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Moving desktop background of the themes that ask for it
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#pragma once

/* A frame waits to be shown; answered with DesktopLightsPresent */
#define WM_DESKTOPLIGHTS_FRAME (WM_APP + 0x4C4)

/* All of these belong to the thread of the desktop window */
BOOL DesktopLightsWanted();
void DesktopLightsUpdate(HWND hwndDesktop, BOOL Restart);
void DesktopLightsStop();
void DesktopLightsWallpaperChanged(HWND hwndDesktop);
BOOL DesktopLightsPaint(HWND hwndDesktop, HDC hdc);
void DesktopLightsPresent(HWND hwndView);
