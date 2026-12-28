/*
 * PROJECT:     LiberNT Explorer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Quick Link menu of the Start button
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

enum QUICK_LINK
{
    QuickLinkNone = 0,
    QuickLinkInstalledApps,
    QuickLinkPowerOptions,
    QuickLinkEventViewer,
    QuickLinkSystem,
    QuickLinkDeviceManager,
    QuickLinkNetworkConnections,
    QuickLinkDiskManagement,
    QuickLinkComputerManagement,
    QuickLinkTerminal,
    QuickLinkTerminalAdmin,
    QuickLinkTaskManager,
    QuickLinkSettings,
    QuickLinkFileExplorer,
    QuickLinkSearch,
    QuickLinkRun,
    QuickLinkSignOut,
    QuickLinkSleep,
    QuickLinkHibernate,
    QuickLinkShutDown,
    QuickLinkRestart,
    QuickLinkDesktop,
    QuickLinkDockSize       /* DOCK_SIZE_COUNT ids */
};

#define DOCK_SIZE_COUNT 6

BOOL DockSize_AppendMenu(IN HMENU hMenu, IN UINT uFirst);
VOID DockSize_Apply(IN UINT uIndex);

QUICK_LINK QuickLinks_Track(IN HWND hwndOwner, IN const RECT *prcStart, IN const POINT *ppt OPTIONAL, IN UINT uEdge);
BOOL QuickLinks_Run(IN HWND hwndOwner, IN QUICK_LINK Link);
