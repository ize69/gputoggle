// TrayIcon.h - The notification-area icon and its menu.
#pragma once
#include "Platform.h"

// Message Windows sends to our hidden window for tray icon events.
constexpr UINT WM_TRAY = WM_APP + 1;

void AddTrayIcon(HWND hwnd, HINSTANCE instance);
void RestoreTrayIcon();  // Re-adds the icon after Explorer restarts.
void RemoveTrayIcon();

// Refreshes the tooltip with the number of enabled GPUs.
void UpdateTip();

// Shows the popup menu and runs the chosen command.
void ShowTrayMenu(HWND hwnd);
