#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <shellapi.h>
#include <initguid.h>
#include <devguid.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <string>
#include <vector>

static_assert(sizeof(void*) == 8, "Build as x64: device changes fail under WOW64.");

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT ID_EXIT = 1;
constexpr UINT ID_TOGGLE = 2;
constexpr UINT ID_ADVANCED = 3;

struct Gpu {
    std::wstring name, id;
    bool enabled;
};

static UINT g_taskbarCreated;
static NOTIFYICONDATAW g_nid{};

static std::vector<Gpu> ListGpus() {
    std::vector<Gpu> gpus;
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return gpus;

    SP_DEVINFO_DATA dev{sizeof(dev)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); ++i) {
        wchar_t name[256]{}, id[MAX_DEVICE_ID_LEN]{};
        if (!SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_FRIENDLYNAME, nullptr,
                reinterpret_cast<BYTE*>(name), sizeof(name) - sizeof(wchar_t), nullptr))
            SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_DEVICEDESC, nullptr,
                reinterpret_cast<BYTE*>(name), sizeof(name) - sizeof(wchar_t), nullptr);
        if (!SetupDiGetDeviceInstanceIdW(set, &dev, id, MAX_DEVICE_ID_LEN, nullptr)) continue;

        ULONG status = 0, problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, dev.DevInst, 0) != CR_SUCCESS) continue;
        bool disabled = (status & DN_HAS_PROBLEM) && problem == CM_PROB_DISABLED;
        gpus.push_back({name, id, !disabled});
    }
    SetupDiDestroyDeviceInfoList(set);
    return gpus;
}

static bool ChangeState(HDEVINFO set, SP_DEVINFO_DATA& dev, DWORD state, DWORD scope) {
    SP_PROPCHANGE_PARAMS p{};
    p.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    p.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
    p.StateChange = state;
    p.Scope = scope;
    return SetupDiSetClassInstallParamsW(set, &dev, &p.ClassInstallHeader, sizeof(p)) &&
           SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, set, &dev);
}

// Returns a Win32 error code, or ERROR_SUCCESS.
static DWORD SetGpu(const std::wstring& id, bool enable, bool& reboot) {
    HDEVINFO set = SetupDiCreateDeviceInfoList(&GUID_DEVCLASS_DISPLAY, nullptr);
    if (set == INVALID_HANDLE_VALUE) return GetLastError();

    DWORD error = ERROR_SUCCESS;
    SP_DEVINFO_DATA dev{sizeof(dev)};
    if (!SetupDiOpenDeviceInfoW(set, id.c_str(), nullptr, 0, &dev)) {
        error = GetLastError();
    } else {
        DWORD state = enable ? DICS_ENABLE : DICS_DISABLE;
        if (!ChangeState(set, dev, state, DICS_FLAG_GLOBAL)) error = GetLastError();
        // Also clear a per-hardware-profile disable, if there is one.
        if (enable && error == ERROR_SUCCESS)
            ChangeState(set, dev, state, DICS_FLAG_CONFIGSPECIFIC);

        SP_DEVINSTALL_PARAMS_W ip{sizeof(ip)};
        if (SetupDiGetDeviceInstallParamsW(set, &dev, &ip))
            reboot = (ip.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART)) != 0;
    }
    SetupDiDestroyDeviceInfoList(set);
    return error;
}

static bool IsPhysicalGpu(const Gpu& g) {
    return g.id.rfind(L"PCI\\", 0) == 0;
}

static std::wstring GetGpuManufacturer(const Gpu& g) {
    if (g.id.find(L"VEN_10DE") != std::wstring::npos)
        return L"NVIDIA";

    if (g.id.find(L"VEN_1002") != std::wstring::npos)
        return L"AMD";

    if (g.id.find(L"VEN_8086") != std::wstring::npos)
        return L"Intel";

    return L"Other";
}

static int CountEnabledGpus(const std::vector<Gpu>& gpus) {
    int count = 0;

    for (const auto& g : gpus) {
        if (IsPhysicalGpu(g) && g.enabled)
            ++count;
    }

    return count;
}

static bool ValidateGpuConfiguration(
    const std::vector<Gpu>& gpus,
    const std::vector<bool>& desiredStates
) {
    if (gpus.size() != desiredStates.size())
        return false;

    int enabledCount = 0;

    for (size_t i = 0; i < gpus.size(); ++i) {
        if (IsPhysicalGpu(gpus[i]) && desiredStates[i])
            ++enabledCount;
    }

    return enabledCount >= 1;
}

static void UpdateTip() {
    std::vector<Gpu> gpus = ListGpus();

    int total = 0;
    int enabled = 0;

    for (const auto& g : gpus) {
        if (!IsPhysicalGpu(g)) continue;

        total++;
        if (g.enabled) enabled++;
    }

    wchar_t tip[128]{};

    if (total == 0) {
        wcscpy_s(tip, L"GPU Toggle: No GPUs found");
    }
    else {
        swprintf_s(
            tip,
            L"GPU Toggle: %d/%d GPUs enabled",
            enabled,
            total
        );
    }

    wcscpy_s(g_nid.szTip, tip);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void Warn(HWND hwnd, const std::wstring& text) {
    MessageBoxW(hwnd, text.c_str(), L"GPU Toggle", MB_ICONWARNING);
}

static void ToggleNvidia(HWND hwnd) {
    std::vector<Gpu> gpus = ListGpus();

    int enabled = CountEnabledGpus(gpus);
    int total = 0;

    for (const auto& g : gpus)
        if (IsPhysicalGpu(g)) total++;

    if (total == 0)
        return Warn(hwnd, L"No physical GPUs were found.");

    bool enable = enabled == 0;

    if (!enable && enabled <= 1)
        return Warn(hwnd, L"At least one physical GPU must remain enabled.");

    for (const auto& g : gpus) {
        if (!IsPhysicalGpu(g) || g.enabled == enable)
            continue;

        bool reboot = false;
        DWORD error = SetGpu(g.id, enable, reboot);

        if (error != ERROR_SUCCESS) {
            Warn(
                hwnd,
                L"Could not change " + g.name +
                L". Error " + std::to_wstring(error)
            );
        }
    }

    UpdateTip();
}

static void ShowAdvancedSettings(HWND hwnd) {
    MessageBoxW(
        hwnd,
        L"Advanced Settings\n\nAdditional GPU configuration options will be available here.",
        L"GPU Toggle - Advanced Settings",
        MB_OK | MB_ICONINFORMATION
    );
}

static void OnTray(HWND hwnd, bool leftClick) {
    static bool busy = false;
    if (busy) return;
    busy = true;

    std::vector<Gpu> gpus = ListGpus();
    bool on = CountEnabledGpus(gpus) > 0;

    HMENU menu = CreatePopupMenu();

    if (menu) {
        AppendMenuW(
            menu,
            MF_STRING,
            ID_TOGGLE,
            on ? L"Disable NVIDIA GPU" : L"Enable NVIDIA GPU"
        );

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

        AppendMenuW(
            menu,
            MF_STRING,
            ID_ADVANCED,
            L"Advanced Settings..."
        );

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

        AppendMenuW(
            menu,
            MF_STRING,
            ID_EXIT,
            L"Exit"
        );

        POINT pt;
        GetCursorPos(&pt);

        SetForegroundWindow(hwnd);

        UINT cmd = TrackPopupMenu(
            menu,
            TPM_RETURNCMD | TPM_RIGHTBUTTON,
            pt.x,
            pt.y,
            0,
            hwnd,
            nullptr
        );

        PostMessageW(hwnd, WM_NULL, 0, 0);

        DestroyMenu(menu);

        switch (cmd) {
        case ID_TOGGLE:
            ToggleNvidia(hwnd);
            UpdateTip();
            break;

        case ID_ADVANCED:
            ShowAdvancedSettings(hwnd);
            break;

        case ID_EXIT:
            DestroyWindow(hwnd);
            break;
        }
    }

    busy = false;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated) {  // Explorer restarted: add the icon again
        Shell_NotifyIconW(NIM_ADD, &g_nid);
        return 0;
    }
    switch (msg) {
    case WM_TRAY:
    if (lp == WM_LBUTTONUP || lp == WM_RBUTTONUP)
        OnTray(hwnd, true);
    return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\GpuToggleTray");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"GpuToggleWindow";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"GPU Toggle", 0, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    // We run elevated, so allow this message from the non-elevated Explorer.
    ChangeWindowMessageFilterEx(hwnd, g_taskbarCreated, MSGFLT_ALLOW, nullptr);

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = (HICON)LoadImageW(
    inst,
    MAKEINTRESOURCEW(101),
    IMAGE_ICON,
    0, 0,
    LR_DEFAULTSIZE
);
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    UpdateTip();

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    CloseHandle(mutex);
    return 0;
}