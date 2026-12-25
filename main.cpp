// GPU Toggle - a tray app that enables and disables GPUs.
// This file only starts the program and runs the message loop.
#include "Platform.h"
#include "ProfileStorage.h"
#include "TrayIcon.h"
#include "Util.h"

// Sent by Explorer when the taskbar is (re)created.
static UINT g_taskbarCreated;

// Window procedure of the hidden window that owns the tray icon.
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // A registered message has no constant value, so it can't be a case label.
    if (msg == g_taskbarCreated) {
        RestoreTrayIcon();
        return 0;
    }

    switch (msg) {
    case WM_TRAY:
        if (lp == WM_LBUTTONUP || lp == WM_RBUTTONUP)
            ShowTrayMenu(hwnd);
        return 0;

    case WM_DESTROY:
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    // Allow only one running copy per user session.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\GpuToggleTray");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.lpszClassName = L"GpuToggleWindow";
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowW(wc.lpszClassName, L"GPU Toggle", 0, 0, 0, 0, 0,
                              nullptr, nullptr, instance, nullptr);
    if (!hwnd)
        return 1;

    std::wstring error;
    if (!LoadProfiles(error))
        Warn(hwnd, error);

    // We run elevated, so allow this message from the non-elevated Explorer.
    ChangeWindowMessageFilterEx(hwnd, g_taskbarCreated, MSGFLT_ALLOW, nullptr);

    AddTrayIcon(hwnd, instance);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    CloseHandle(mutex);
    return 0;
}
