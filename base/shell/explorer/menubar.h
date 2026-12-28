/*
 * PROJECT:     LinOS NT Explorer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Menu bar at the top of the screen
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#pragma once

/* Creates the bar when needed, and moves it to Bounds */
HWND
ShellMenuBarShow(HWND hwndTray, const RECT *Bounds);

VOID
ShellMenuBarHide(VOID);

/* Whether the active layout puts the tray on a menu bar at the top */
BOOL
ShellMenuBarHoldsTray(VOID);

/* Paints the wallpaper under a window on the bar, shaded like the bar; for when nothing composes the desktop */
VOID
ShellMenuBarPaintWallpaper(HDC hdc, const RECT *prc);

/* The text in the language of the user; texts without a translation stay as they are */
PCWSTR
ShellText(PCWSTR English);
