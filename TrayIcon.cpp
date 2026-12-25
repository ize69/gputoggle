#include "TrayIcon.h"
#include "Gpu.h"
#include "GpuActions.h"
#include "Profile.h"
#include "ProfileManager.h"
#include <shellapi.h>
#include <algorithm>
#include <cwchar>

// Menu command IDs.
static constexpr UINT ID_EXIT = 1;
static constexpr UINT ID_TOGGLE = 2;
static constexpr UINT ID_ADVANCED = 3;
static constexpr UINT ID_PROFILE_MANAGER = 4;

// Profile N in the submenu has the ID ID_APPLY_PROFILE_BASE + N.
static constexpr UINT ID_APPLY_PROFILE_BASE = 5000;
static constexpr UINT MAX_PROFILE_MENU_ITEMS = 1000;

static constexpr int IDI_TRAY = 101;  // Icon ID in the resource file.

static NOTIFYICONDATAW g_nid{};

void AddTrayIcon(HWND hwnd, HINSTANCE instance) {
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = (HICON)LoadImageW(
        instance, MAKEINTRESOURCEW(IDI_TRAY), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);

    Shell_NotifyIconW(NIM_ADD, &g_nid);
    UpdateTip();
}

void RestoreTrayIcon() {
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void RemoveTrayIcon() {
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
}

void UpdateTip() {
    int total = 0;
    int enabled = 0;

    for (const auto& gpu : ListGpus()) {
        if (!IsPhysicalGpu(gpu))
            continue;
        ++total;
        if (gpu.enabled)
            ++enabled;
    }

    wchar_t tip[128]{};
    if (total == 0)
        wcscpy_s(tip, L"GPU Toggle: No GPUs found");
    else
        swprintf_s(tip, L"GPU Toggle: %d/%d GPUs enabled", enabled, total);

    wcscpy_s(g_nid.szTip, tip);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void ShowAdvancedSettings(HWND hwnd) {
    // Placeholder until there are settings to show.
    MessageBoxW(hwnd,
        L"Advanced Settings\n\nAdditional GPU configuration options will be available here.",
        L"GPU Toggle - Advanced Settings",
        MB_OK | MB_ICONINFORMATION);
}

// Builds the "Apply Profile" submenu, ticking the active profile.
static HMENU BuildProfileMenu(const std::vector<Gpu>& gpus) {
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return nullptr;

    if (g_profiles.empty()) {
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"No saved profiles");
        return menu;
    }

    int active = FindActiveProfile(gpus);
    size_t count = (std::min)(g_profiles.size(), (size_t)MAX_PROFILE_MENU_ITEMS);

    for (size_t i = 0; i < count; ++i) {
        UINT flags = MF_STRING;
        if (static_cast<int>(i) == active)
            flags |= MF_CHECKED;

        AppendMenuW(menu, flags, ID_APPLY_PROFILE_BASE + static_cast<UINT>(i),
                    g_profiles[i].name.c_str());
    }
    return menu;
}

static HMENU BuildTrayMenu() {
    std::vector<Gpu> gpus = ListGpus();

    bool nvidiaEnabled = false;
    for (const auto& gpu : gpus) {
        if (IsPhysicalGpu(gpu) && IsNvidiaGpu(gpu) && gpu.enabled)
            nvidiaEnabled = true;
    }

    HMENU menu = CreatePopupMenu();
    if (!menu)
        return nullptr;

    AppendMenuW(menu, MF_STRING, ID_TOGGLE,
                nvidiaEnabled ? L"Disable NVIDIA GPU" : L"Enable NVIDIA GPU");

    // The submenu is destroyed automatically along with its parent.
    if (HMENU profiles = BuildProfileMenu(gpus)) {
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(profiles),
                    L"Apply Profile");
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_PROFILE_MANAGER, L"Manage Profiles...");
    AppendMenuW(menu, MF_STRING, ID_ADVANCED, L"Advanced Settings...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_EXIT, L"Exit");

    return menu;
}

static void RunCommand(HWND hwnd, UINT command) {
    switch (command) {
    case ID_TOGGLE:          ToggleNvidia(hwnd);         break;
    case ID_ADVANCED:        ShowAdvancedSettings(hwnd); break;
    case ID_PROFILE_MANAGER: ShowProfileManager(hwnd);   break;
    case ID_EXIT:            DestroyWindow(hwnd);        break;

    default:
        // ApplyProfile ignores out-of-range indexes.
        if (command >= ID_APPLY_PROFILE_BASE &&
            command < ID_APPLY_PROFILE_BASE + MAX_PROFILE_MENU_ITEMS)
            ApplyProfile(hwnd, command - ID_APPLY_PROFILE_BASE);
        break;
    }
}

void ShowTrayMenu(HWND hwnd) {
    // Prevents a second menu while a command or message box is still open.
    static bool busy = false;
    if (busy)
        return;
    busy = true;

    if (HMENU menu = BuildTrayMenu()) {
        POINT point{};
        GetCursorPos(&point);

        // SetForegroundWindow and WM_NULL make the menu close correctly
        // when the user clicks somewhere else.
        SetForegroundWindow(hwnd);
        UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                      point.x, point.y, 0, hwnd, nullptr);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);

        RunCommand(hwnd, command);
    }

    busy = false;
}
