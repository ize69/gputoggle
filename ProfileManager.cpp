#include "ProfileManager.h"
#include "Gpu.h"
#include "Profile.h"
#include "ProfileStorage.h"
#include "Util.h"
#include <utility>

// Control IDs.
static constexpr UINT IDC_PROFILE_LIST   = 2001;
static constexpr UINT IDC_PROFILE_NAME   = 2002;
static constexpr UINT IDC_PROFILE_NEW    = 2003;
static constexpr UINT IDC_PROFILE_SAVE   = 2004;
static constexpr UINT IDC_PROFILE_RENAME = 2005;
static constexpr UINT IDC_PROFILE_DELETE = 2006;
static constexpr UINT IDC_PROFILE_CLOSE  = 2007;
static constexpr UINT IDC_GPU_CHECK_BASE = 3000;

// Window state. Only one Profile Manager can be open at a time.
static HWND g_window = nullptr;
static HWND g_owner = nullptr;
static HWND g_list = nullptr;
static HWND g_nameEdit = nullptr;
static std::vector<HWND> g_checks;  // g_checks[i] belongs to g_gpus[i].
static std::vector<Gpu> g_gpus;     // Physical GPUs shown in the window.
static int g_selected = -1;         // -1 means a new, unsaved profile.

// ---- Editor helpers -----------------------------------------------------

static bool HasSelection() {
    return g_selected >= 0 && g_selected < (int)g_profiles.size();
}

static void SetChecked(HWND checkbox, bool checked) {
    SendMessageW(checkbox, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

// Reloads the list box and highlights the selected profile, if any.
static void RefreshProfileList() {
    SendMessageW(g_list, LB_RESETCONTENT, 0, 0);
    for (const auto& profile : g_profiles)
        SendMessageW(g_list, LB_ADDSTRING, 0, (LPARAM)profile.name.c_str());

    SendMessageW(g_list, LB_SETCURSEL, (WPARAM)g_selected, 0);
}

static void LoadProfileIntoEditor(int index) {
    if (index < 0 || index >= (int)g_profiles.size())
        return;

    g_selected = index;
    const GpuProfile& profile = g_profiles[index];
    SetWindowTextW(g_nameEdit, profile.name.c_str());

    // GPUs the profile does not mention show their current state.
    for (size_t i = 0; i < g_gpus.size(); ++i) {
        const ProfileGpu* saved = FindProfileGpu(profile, g_gpus[i].id);
        SetChecked(g_checks[i], saved ? saved->enabled : g_gpus[i].enabled);
    }
}

// Clears the editor, ready for a new profile.
static void StartNewProfile() {
    g_selected = -1;
    SetWindowTextW(g_nameEdit, L"");

    for (size_t i = 0; i < g_gpus.size(); ++i)
        SetChecked(g_checks[i], g_gpus[i].enabled);

    SendMessageW(g_list, LB_SETCURSEL, (WPARAM)-1, 0);
    SetFocus(g_nameEdit);
}

// Saves to disk. If that fails, restores the previous list and warns.
static bool SaveOrRollBack(HWND hwnd, std::vector<GpuProfile>& previous) {
    std::wstring error;
    if (SaveProfiles(error))
        return true;

    g_profiles = std::move(previous);
    Warn(hwnd, error);
    return false;
}

// ---- Button actions -----------------------------------------------------

static void SaveCurrentProfile(HWND hwnd) {
    std::wstring rawName = GetControlText(g_nameEdit);
    if (rawName.empty())
        return Warn(hwnd, L"Enter a profile name.");

    std::wstring name = Trim(rawName);
    if (name.empty())
        return Warn(hwnd, L"Profile names cannot contain only spaces.");

    if (ProfileNameExists(name, g_selected))
        return Warn(hwnd, L"A profile with that name already exists.");

    std::vector<bool> desiredStates;
    for (HWND checkbox : g_checks)
        desiredStates.push_back(SendMessageW(checkbox, BM_GETCHECK, 0, 0) == BST_CHECKED);

    if (!ValidateGpuConfiguration(g_gpus, desiredStates)) {
        return Warn(hwnd,
            L"At least one physical GPU must remain enabled.\n\n"
            L"This profile cannot disable every physical GPU.");
    }

    // Edit a copy of the selected profile, or start a new one.
    GpuProfile profile;
    if (HasSelection()) {
        profile = g_profiles[g_selected];
    }
    else {
        profile.id = CreateProfileId();
        if (profile.id.empty())
            return Warn(hwnd, L"Could not generate a unique profile ID.");
    }
    profile.name = name;

    // Update the GPUs shown here. Entries for absent GPUs are kept.
    for (size_t i = 0; i < g_gpus.size(); ++i) {
        bool found = false;

        for (auto& saved : profile.gpus) {
            if (saved.id == g_gpus[i].id) {
                saved.enabled = desiredStates[i];
                found = true;
                break;
            }
        }

        if (!found)
            profile.gpus.push_back({g_gpus[i].id, desiredStates[i]});
    }

    std::vector<GpuProfile> previous = g_profiles;
    int previousSelection = g_selected;

    if (HasSelection()) {
        g_profiles[g_selected] = profile;
    }
    else {
        g_profiles.push_back(profile);
        g_selected = (int)g_profiles.size() - 1;
    }

    if (!SaveOrRollBack(hwnd, previous)) {
        g_selected = previousSelection;
        return;
    }

    RefreshProfileList();
    LoadProfileIntoEditor(g_selected);
    MessageBoxW(hwnd, L"Profile saved successfully.", L"GPU Toggle",
                MB_OK | MB_ICONINFORMATION);
}

static void RenameCurrentProfile(HWND hwnd) {
    if (!HasSelection())
        return Warn(hwnd, L"Select a profile to rename.");

    std::wstring name = Trim(GetControlText(g_nameEdit));
    if (name.empty())
        return Warn(hwnd, L"Enter a valid profile name.");

    if (ProfileNameExists(name, g_selected))
        return Warn(hwnd, L"A profile with that name already exists.");

    std::vector<GpuProfile> previous = g_profiles;
    g_profiles[g_selected].name = name;

    if (!SaveOrRollBack(hwnd, previous))
        return;

    RefreshProfileList();
    SetWindowTextW(g_nameEdit, name.c_str());
}

static void DeleteCurrentProfile(HWND hwnd) {
    if (!HasSelection())
        return Warn(hwnd, L"Select a profile to delete.");

    std::wstring question = L"Are you sure you want to delete the profile \"" +
                            g_profiles[g_selected].name + L"\"?";

    if (MessageBoxW(hwnd, question.c_str(), L"Delete GPU Profile",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;

    std::vector<GpuProfile> previous = g_profiles;
    g_profiles.erase(g_profiles.begin() + g_selected);

    if (!SaveOrRollBack(hwnd, previous))
        return;

    g_selected = -1;
    RefreshProfileList();
    StartNewProfile();
}

// ---- Window construction ------------------------------------------------

// Position and size of a control, in pixels.
struct Bounds { int x, y, width, height; };

// Creates a child control with the standard dialog font.
static HWND AddControl(HWND parent, LPCWSTR className, LPCWSTR text,
                       DWORD style, Bounds b, UINT id = 0, DWORD exStyle = 0) {
    HWND control = CreateWindowExW(
        exStyle, className, text, WS_CHILD | WS_VISIBLE | style,
        b.x, b.y, b.width, b.height, parent,
        (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);

    if (control)
        SendMessageW(control, WM_SETFONT,
                     (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return control;
}

// One checkbox per physical GPU, stacked vertically.
static void BuildGpuCheckboxes(HWND hwnd) {
    g_gpus.clear();
    g_checks.clear();

    for (const auto& gpu : ListGpus()) {
        if (IsPhysicalGpu(gpu))
            g_gpus.push_back(gpu);
    }

    if (g_gpus.empty())
        AddControl(hwnd, L"STATIC", L"No physical GPUs were detected.",
                   SS_LEFT, {250, 115, 400, 24});

    for (size_t i = 0; i < g_gpus.size(); ++i) {
        const Gpu& gpu = g_gpus[i];
        const std::wstring& label = gpu.name.empty() ? gpu.id : gpu.name;

        HWND checkbox = AddControl(
            hwnd, L"BUTTON", label.c_str(), BS_AUTOCHECKBOX | WS_TABSTOP,
            {250, 115 + 34 * (int)i, 450, 26}, IDC_GPU_CHECK_BASE + (UINT)i);

        g_checks.push_back(checkbox);
        SetChecked(checkbox, gpu.enabled);
    }
}

static void BuildProfileControls(HWND hwnd) {
    const DWORD button = BS_PUSHBUTTON | WS_TABSTOP;

    // Left column: saved profiles.
    AddControl(hwnd, L"STATIC", L"Saved Profiles", SS_LEFT, {15, 15, 200, 22});
    g_list = AddControl(hwnd, L"LISTBOX", L"",
                        LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL,
                        {15, 40, 215, 300}, IDC_PROFILE_LIST, WS_EX_CLIENTEDGE);

    // Right column: the editor.
    AddControl(hwnd, L"STATIC", L"Profile Name", SS_LEFT, {250, 15, 200, 22});
    g_nameEdit = AddControl(hwnd, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP,
                            {250, 40, 450, 26}, IDC_PROFILE_NAME, WS_EX_CLIENTEDGE);

    AddControl(hwnd, L"STATIC", L"Physical GPUs", SS_LEFT, {250, 85, 300, 22});
    BuildGpuCheckboxes(hwnd);

    // Buttons.
    AddControl(hwnd, L"BUTTON", L"New", button, {15, 355, 100, 30}, IDC_PROFILE_NEW);
    AddControl(hwnd, L"BUTTON", L"Save", BS_DEFPUSHBUTTON | WS_TABSTOP,
               {250, 400, 100, 32}, IDC_PROFILE_SAVE);
    AddControl(hwnd, L"BUTTON", L"Rename", button, {125, 355, 100, 30}, IDC_PROFILE_RENAME);
    AddControl(hwnd, L"BUTTON", L"Delete", button, {15, 400, 100, 32}, IDC_PROFILE_DELETE);
    AddControl(hwnd, L"BUTTON", L"Close", button, {600, 450, 100, 32}, IDC_PROFILE_CLOSE);

    RefreshProfileList();
    StartNewProfile();
}

// Handles clicks and list selection changes.
static bool OnCommand(HWND hwnd, UINT id, UINT notification) {
    switch (id) {
    case IDC_PROFILE_LIST:
        if (notification == LBN_SELCHANGE)
            LoadProfileIntoEditor((int)SendMessageW(g_list, LB_GETCURSEL, 0, 0));
        return true;

    case IDC_PROFILE_NEW:    StartNewProfile();          return true;
    case IDC_PROFILE_SAVE:   SaveCurrentProfile(hwnd);   return true;
    case IDC_PROFILE_RENAME: RenameCurrentProfile(hwnd); return true;
    case IDC_PROFILE_DELETE: DeleteCurrentProfile(hwnd); return true;
    case IDC_PROFILE_CLOSE:  DestroyWindow(hwnd);        return true;
    }
    return false;
}

static LRESULT CALLBACK ProfileWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        BuildProfileControls(hwnd);
        return 0;

    case WM_COMMAND:
        if (OnCommand(hwnd, LOWORD(wp), HIWORD(wp)))
            return 0;
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g_window = nullptr;
        if (g_owner) {
            EnableWindow(g_owner, TRUE);
            SetForegroundWindow(g_owner);
            g_owner = nullptr;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ShowProfileManager(HWND owner) {
    if (g_window) {
        ShowWindow(g_window, SW_SHOW);
        SetForegroundWindow(g_window);
        return;
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = ProfileWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"GpuToggleProfileManager";
    RegisterClassW(&wc);  // Fails harmlessly if already registered.

    HWND window = CreateWindowExW(
        WS_EX_DLGMODALFRAME, wc.lpszClassName, L"GPU Toggle - Profile Manager",
        WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 750, 535,
        owner, nullptr, wc.hInstance, nullptr);

    if (!window)
        return Warn(owner, L"Could not open the Profile Manager.");

    g_window = window;
    g_owner = owner;

    EnableWindow(owner, FALSE);
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
}
