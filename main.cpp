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
#include <fstream>
#include <algorithm>
#include "vendor/nlohmann/json.hpp"
#include <stdexcept>
#include <utility>
#include <objbase.h>

static_assert(sizeof(void*) == 8, "Build as x64: device changes fail under WOW64.");

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT ID_EXIT = 1;
constexpr UINT ID_TOGGLE = 2;
constexpr UINT ID_ADVANCED = 3;
constexpr UINT ID_APPLY_PROFILE_BASE = 5000;
constexpr UINT MAX_PROFILE_MENU_ITEMS = 1000;

// Profile Manager controls
constexpr UINT ID_PROFILE_MANAGER = 4;

constexpr UINT IDC_PROFILE_LIST   = 2001;
constexpr UINT IDC_PROFILE_NAME   = 2002;
constexpr UINT IDC_PROFILE_NEW    = 2003;
constexpr UINT IDC_PROFILE_SAVE   = 2004;
constexpr UINT IDC_PROFILE_RENAME = 2005;
constexpr UINT IDC_PROFILE_DELETE = 2006;
constexpr UINT IDC_PROFILE_CLOSE  = 2007;

constexpr UINT IDC_GPU_CHECK_BASE = 3000;

static HWND g_profileWindow = nullptr;
static HWND g_profileOwner = nullptr;
static HWND g_profileList = nullptr;
static HWND g_profileName = nullptr;


static std::vector<HWND> g_gpuChecks;

static int g_selectedProfile = -1;

struct Gpu {
    std::wstring name, id;
    bool enabled;
};
static std::vector<Gpu> g_profileGpus;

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

using json = nlohmann::json;

struct ProfileGpu {
    std::wstring id;
    bool enabled;
};

struct GpuProfile {
    std::wstring id;
    std::wstring name;
    std::vector<ProfileGpu> gpus;
};

static std::vector<GpuProfile> g_profiles;

// Forward declaration: ApplyProfile uses this before its definition.
static void UpdateTip();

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


static int FindActiveProfile(const std::vector<Gpu>& gpus)
{
    for (size_t p = 0; p < g_profiles.size(); ++p)
    {
        const GpuProfile& profile = g_profiles[p];
        bool matches = true;
        int matchedCount = 0;

        for (const auto& gpu : gpus)
        {
            if (!IsPhysicalGpu(gpu))
                continue;

            bool found = false;

            for (const auto& saved : profile.gpus)
            {
                if (saved.id == gpu.id)
                {
                    found = true;
                    matchedCount++;

                    if (saved.enabled != gpu.enabled)
                        matches = false;

                    break;
                }
            }

            // A newly detected physical GPU must also be represented.
            if (!found)
                matches = false;
        }

        // Ignore profiles that have no devices matching this computer.
        if (matches && matchedCount > 0)
            return static_cast<int>(p);
    }

    return -1;
}


static void ApplyProfile(HWND hwnd, size_t profileIndex)
{
    if (profileIndex >= g_profiles.size())
        return;

    const GpuProfile& profile = g_profiles[profileIndex];

    std::vector<Gpu> gpus = ListGpus();

    if (gpus.empty())
    {
        MessageBoxW(
            hwnd,
            L"No GPUs were detected.",
            L"GPU Toggle",
            MB_OK | MB_ICONWARNING
        );
        return;
    }

    // Start with the current state of every detected GPU.
    std::vector<bool> desiredStates;

    for (const auto& gpu : gpus)
        desiredStates.push_back(gpu.enabled);

    int matchedCount = 0;
    int missingCount = 0;

    // Apply saved states to matching physical GPUs.
    for (size_t i = 0; i < gpus.size(); ++i)
    {
        if (!IsPhysicalGpu(gpus[i]))
            continue;

        bool found = false;

        for (const auto& saved : profile.gpus)
        {
            if (saved.id == gpus[i].id)
            {
                desiredStates[i] = saved.enabled;
                found = true;
                matchedCount++;
                break;
            }
        }

        if (!found)
            missingCount++;
    }

    if (matchedCount == 0)
    {
        MessageBoxW(
            hwnd,
            L"None of the GPUs saved in this profile were detected.\n\n"
            L"No changes have been made.",
            L"Profile Not Compatible",
            MB_OK | MB_ICONWARNING
        );
        return;
    }

    // Make sure the requested configuration is safe before changing anything.
    if (!ValidateGpuConfiguration(gpus, desiredStates))
    {
        MessageBoxW(
            hwnd,
            L"This profile would leave the computer without an enabled "
            L"physical GPU.\n\nNo changes have been made.",
            L"Invalid GPU Configuration",
            MB_OK | MB_ICONERROR
        );
        return;
    }

    bool rebootRequired = false;
    bool enableFailed = false;
    bool disableFailed = false;

    std::wstring errors;

    // ---------------------------------------------------------
    // PASS 1: Enable every GPU that the profile wants enabled.
    // Do not disable anything until all required enables succeed.
    // ---------------------------------------------------------

    for (size_t i = 0; i < gpus.size(); ++i)
    {
        if (!IsPhysicalGpu(gpus[i]))
            continue;

        if (!desiredStates[i] || gpus[i].enabled)
            continue;

        bool reboot = false;
        DWORD result = SetGpu(gpus[i].id, true, reboot);

        if (result != ERROR_SUCCESS)
        {
            enableFailed = true;

            errors += L"\nFailed to enable: ";
            errors += gpus[i].name;
            errors += L" (Error ";
            errors += std::to_wstring(result);
            errors += L")\n";
        }
        else if (reboot)
        {
            rebootRequired = true;
        }
    }

    // If an enable failed, do not proceed to disabling GPUs.
    if (enableFailed)
    {
        UpdateTip();

        std::wstring message =
            L"One or more GPUs could not be enabled.\n\n"
            L"No GPUs were intentionally disabled by this operation.\n\n"
            L"Some successful enable operations may already have taken effect.\n\n"
            L"Errors:\n" + errors;

        if (rebootRequired)
            message += L"\nA Windows restart may be required.";

        MessageBoxW(
            hwnd,
            message.c_str(),
            L"Profile Partially Applied",
            MB_OK | MB_ICONWARNING
        );

        return;
    }

    // ---------------------------------------------------------
    // PASS 2: Disable GPUs that the profile wants disabled.
    // At least one desired-enabled physical GPU has now been
    // enabled or was already enabled before this operation.
    // ---------------------------------------------------------

    for (size_t i = 0; i < gpus.size(); ++i)
    {
        if (!IsPhysicalGpu(gpus[i]))
            continue;

        if (desiredStates[i] || !gpus[i].enabled)
            continue;

        bool reboot = false;
        DWORD result = SetGpu(gpus[i].id, false, reboot);

        if (result != ERROR_SUCCESS)
        {
            disableFailed = true;

            errors += L"\nFailed to disable: ";
            errors += gpus[i].name;
            errors += L" (Error ";
            errors += std::to_wstring(result);
            errors += L")\n";
        }
        else if (reboot)
        {
            rebootRequired = true;
        }
    }

    UpdateTip();

    std::wstring message;

    if (enableFailed || disableFailed)
    {
        message =
            L"The profile was only partially applied.\n\n"
            L"Some GPU changes may have succeeded.\n\n"
            L"Errors:\n" + errors;
    }
    else
    {
        message =
            L"The profile \"" + profile.name +
            L"\" was applied successfully.";
    }

    if (missingCount > 0)
    {
        message += L"\n\n";
        message += std::to_wstring(missingCount);
        message += L" physical GPU(s) in the profile were not detected "
                   L"and were left unchanged.";
    }

    if (rebootRequired)
    {
        message += L"\n\nWindows requires a restart for some changes "
                   L"to take effect.";
    }

    MessageBoxW(
        hwnd,
        message.c_str(),
        enableFailed || disableFailed
            ? L"Profile Partially Applied"
            : L"Profile Applied",
        MB_OK | (enableFailed || disableFailed
            ? MB_ICONWARNING
            : MB_ICONINFORMATION)
    );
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

    std::vector<bool> desiredStates;
    desiredStates.reserve(gpus.size());

    bool hasNvidia = false;
    bool nvidiaEnabled = false;

    for (const auto& g : gpus) {
        desiredStates.push_back(g.enabled);

        if (IsPhysicalGpu(g) &&
            GetGpuManufacturer(g) == L"NVIDIA") {
            hasNvidia = true;

            if (g.enabled)
                nvidiaEnabled = true;
        }
    }

    if (!hasNvidia)
        return Warn(hwnd, L"No NVIDIA GPUs were found.");

    bool enable = !nvidiaEnabled;

    for (size_t i = 0; i < gpus.size(); ++i) {
        if (!IsPhysicalGpu(gpus[i]) ||
            GetGpuManufacturer(gpus[i]) != L"NVIDIA")
            continue;

        desiredStates[i] = enable;
    }

    if (!ValidateGpuConfiguration(gpus, desiredStates))
        return Warn(
            hwnd,
            L"This operation would disable every physical GPU."
        );

    bool rebootRequired = false;
    bool failed = false;

    for (size_t i = 0; i < gpus.size(); ++i) {
        if (!IsPhysicalGpu(gpus[i]) ||
            GetGpuManufacturer(gpus[i]) != L"NVIDIA" ||
            gpus[i].enabled == desiredStates[i])
            continue;

        bool reboot = false;

        DWORD error = SetGpu(
            gpus[i].id,
            desiredStates[i],
            reboot
        );

        if (error != ERROR_SUCCESS) {
            failed = true;

            Warn(
                hwnd,
                L"Could not change " + gpus[i].name +
                L". Error " + std::to_wstring(error)
            );
        }

        rebootRequired |= reboot;
    }

    UpdateTip();

    if (rebootRequired) {
        Warn(
            hwnd,
            L"Some GPU changes require a restart to take effect."
        );
    }
}

static std::wstring GetProfileFilePath() {
    DWORD length = GetEnvironmentVariableW(L"APPDATA", nullptr, 0);

    if (length == 0)
        return L"";

    std::wstring directory(length, L'\0');

    DWORD written = GetEnvironmentVariableW(
        L"APPDATA",
        directory.data(),
        length
    );

    if (written == 0 || written >= length)
        return L"";

    directory.resize(written);
    directory += L"\\GpuToggle";

    if (!CreateDirectoryW(directory.c_str(), nullptr)) {
        if (GetLastError() != ERROR_ALREADY_EXISTS)
            return L"";
    }

    return directory + L"\\profiles.json";
}

static std::string WideToUtf8(const std::wstring& value) {
    if (value.empty())
        return "";

    int length = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS,
        value.data(), (int)value.size(),
        nullptr, 0, nullptr, nullptr
    );

    if (length <= 0)
        return "";

    std::string result(length, '\0');

    WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS,
        value.data(), (int)value.size(),
        result.data(), length, nullptr, nullptr
    );

    return result;
}

static std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty())
        return L"";

    int length = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        value.data(), (int)value.size(),
        nullptr, 0
    );

    if (length <= 0)
        return L"";

    std::wstring result(length, L'\0');

    MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        value.data(), (int)value.size(),
        result.data(), length
    );

    return result;
}

static bool SaveProfiles(std::wstring& error) {
    std::wstring path = GetProfileFilePath();

    if (path.empty()) {
        error = L"Could not locate the application data directory.";
        return false;
    }

    json root;
    root["version"] = 1;
    root["profiles"] = json::array();

    for (const auto& profile : g_profiles) {
        json item;
        item["id"] = WideToUtf8(profile.id);
        item["name"] = WideToUtf8(profile.name);
        item["gpus"] = json::array();

        for (const auto& gpu : profile.gpus) {
            item["gpus"].push_back({
                {"id", WideToUtf8(gpu.id)},
                {"enabled", gpu.enabled}
            });
        }

        root["profiles"].push_back(item);
    }

    std::string contents;

    try {
        contents = root.dump(2);
    }
    catch (...) {
        error = L"Could not serialize GPU profiles.";
        return false;
    }

    std::wstring tempPath = path + L".tmp";

    HANDLE file = CreateFileW(
        tempPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );

    if (file == INVALID_HANDLE_VALUE) {
        error = L"Could not create the profile file.";
        return false;
    }

    DWORD written = 0;

    bool success = contents.size() <= MAXDWORD &&
        WriteFile(
            file,
            contents.data(),
            (DWORD)contents.size(),
            &written,
            nullptr
        ) &&
        written == contents.size() &&
        FlushFileBuffers(file);

    CloseHandle(file);

    if (!success) {
        DeleteFileW(tempPath.c_str());
        error = L"Could not write the profile file.";
        return false;
    }

    if (!MoveFileExW(
        tempPath.c_str(),
        path.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH
    )) {
        DeleteFileW(tempPath.c_str());
        error = L"Could not replace the existing profile file.";
        return false;
    }

    return true;
}

static bool LoadProfiles(std::wstring& error) {
    std::wstring path = GetProfileFilePath();

    if (path.empty()) {
        error = L"Could not locate the application data directory.";
        return false;
    }

    HANDLE file = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );

    if (file == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();

        if (code == ERROR_FILE_NOT_FOUND ||
            code == ERROR_PATH_NOT_FOUND) {
            g_profiles.clear();
            return true;
        }

        error = L"Could not open the profile file.";
        return false;
    }

    LARGE_INTEGER size{};

    if (!GetFileSizeEx(file, &size) ||
        size.QuadPart < 0 ||
        size.QuadPart > 4 * 1024 * 1024) {
        CloseHandle(file);
        error = L"The profile file has an invalid size.";
        return false;
    }

    std::string contents((size_t)size.QuadPart, '\0');

    DWORD bytesRead = 0;

    bool success = contents.empty() ||
        (ReadFile(
            file,
            contents.data(),
            (DWORD)contents.size(),
            &bytesRead,
            nullptr
        ) && bytesRead == contents.size());

    CloseHandle(file);

    if (!success) {
        error = L"Could not read the profile file.";
        return false;
    }

    try {
        json root = json::parse(contents);

        if (!root.is_object() ||
            !root.contains("version") ||
            !root["version"].is_number_integer() ||
            root["version"] != 1 ||
            !root.contains("profiles") ||
            !root["profiles"].is_array()) {
            error = L"Unsupported or invalid profile file format.";
            return false;
        }

        std::vector<GpuProfile> loaded;

        for (const auto& item : root["profiles"]) {
            if (!item.is_object() ||
                !item.contains("id") ||
                !item["id"].is_string() ||
                !item.contains("name") ||
                !item["name"].is_string() ||
                !item.contains("gpus") ||
                !item["gpus"].is_array()) {
                throw std::runtime_error("Invalid profile");
            }

            GpuProfile profile;

            profile.id = Utf8ToWide(item["id"].get<std::string>());
            profile.name = Utf8ToWide(item["name"].get<std::string>());

            if (profile.id.empty() || profile.name.empty())
                throw std::runtime_error("Empty profile identity");

            for (const auto& entry : item["gpus"]) {
                if (!entry.is_object() ||
                    !entry.contains("id") ||
                    !entry["id"].is_string() ||
                    !entry.contains("enabled") ||
                    !entry["enabled"].is_boolean()) {
                    throw std::runtime_error("Invalid GPU entry");
                }

                ProfileGpu gpu;

                gpu.id = Utf8ToWide(entry["id"].get<std::string>());
                gpu.enabled = entry["enabled"].get<bool>();

                if (gpu.id.empty())
                    throw std::runtime_error("Empty GPU ID");

                profile.gpus.push_back(gpu);
            }

            loaded.push_back(std::move(profile));
        }

        g_profiles = std::move(loaded);
        return true;
    }
    catch (...) {
        error = L"The profile file contains invalid JSON or profile data.";
        return false;
    }
}


static std::wstring CreateProfileId() {
    GUID guid{};

    if (CoCreateGuid(&guid) != S_OK)
        return L"";

    wchar_t buffer[40]{};

    if (!StringFromGUID2(guid, buffer, 40))
        return L"";

    return buffer;
}

static bool ProfileNameExists(
    const std::wstring& name,
    int exceptIndex = -1
) {
    for (size_t i = 0; i < g_profiles.size(); ++i) {
        if ((int)i == exceptIndex)
            continue;

        if (CompareStringOrdinal(
            name.c_str(), -1,
            g_profiles[i].name.c_str(), -1,
            TRUE
        ) == CSTR_EQUAL)
            return true;
    }

    return false;
}

static std::wstring GetControlText(HWND control) {
    int length = GetWindowTextLengthW(control);

    std::wstring value(length + 1, L'\0');

    GetWindowTextW(
        control,
        value.data(),
        length + 1
    );

    value.resize(length);
    return value;
}

static void RefreshProfileList() {
    SendMessageW(g_profileList, LB_RESETCONTENT, 0, 0);

    for (const auto& profile : g_profiles) {
        SendMessageW(
            g_profileList,
            LB_ADDSTRING,
            0,
            (LPARAM)profile.name.c_str()
        );
    }
}

static void LoadProfileIntoEditor(int index) {
    if (index < 0 || index >= (int)g_profiles.size())
        return;

    g_selectedProfile = index;

    const GpuProfile& profile = g_profiles[index];

    SetWindowTextW(g_profileName, profile.name.c_str());

    for (size_t i = 0; i < g_profileGpus.size(); ++i) {
        bool enabled = g_profileGpus[i].enabled;

        for (const auto& saved : profile.gpus) {
            if (saved.id == g_profileGpus[i].id) {
                enabled = saved.enabled;
                break;
            }
        }

        SendMessageW(
            g_gpuChecks[i],
            BM_SETCHECK,
            enabled ? BST_CHECKED : BST_UNCHECKED,
            0
        );
    }
}

static void StartNewProfile() {
    g_selectedProfile = -1;

    SetWindowTextW(g_profileName, L"");

    for (size_t i = 0; i < g_profileGpus.size(); ++i) {
        SendMessageW(
            g_gpuChecks[i],
            BM_SETCHECK,
            g_profileGpus[i].enabled ? BST_CHECKED : BST_UNCHECKED,
            0
        );
    }

    SendMessageW(g_profileList, LB_SETCURSEL, (WPARAM)-1, 0);

    SetFocus(g_profileName);
}

static void SaveCurrentProfile(HWND hwnd) {
    std::wstring name = GetControlText(g_profileName);

    if (name.empty()) {
        Warn(hwnd, L"Enter a profile name.");
        return;
    }

    if (name.find_first_not_of(L" \t\r\n") == std::wstring::npos) {
        Warn(hwnd, L"Profile names cannot contain only spaces.");
        return;
    }

    if (name.find_first_of(L" \t\r\n") == 0 ||
        name.find_last_of(L" \t\r\n") == name.size() - 1) {
        size_t first = name.find_first_not_of(L" \t\r\n");
        size_t last = name.find_last_not_of(L" \t\r\n");
        name = name.substr(first, last - first + 1);
    }

    if (ProfileNameExists(name, g_selectedProfile)) {
        Warn(hwnd, L"A profile with that name already exists.");
        return;
    }

    std::vector<bool> desiredStates;

    for (HWND checkbox : g_gpuChecks) {
        desiredStates.push_back(
            SendMessageW(
                checkbox,
                BM_GETCHECK,
                0,
                0
            ) == BST_CHECKED
        );
    }

    if (!ValidateGpuConfiguration(g_profileGpus, desiredStates)) {
        Warn(
            hwnd,
            L"At least one physical GPU must remain enabled.\n\n"
            L"This profile cannot disable every physical GPU."
        );
        return;
    }

    std::vector<GpuProfile> previousProfiles = g_profiles;

    GpuProfile profile;

    if (g_selectedProfile >= 0 &&
        g_selectedProfile < (int)g_profiles.size()) {
        profile = g_profiles[g_selectedProfile];
    }
    else {
        profile.id = CreateProfileId();

        if (profile.id.empty()) {
            Warn(hwnd, L"Could not generate a unique profile ID.");
            return;
        }
    }

    profile.name = name;

    // Update currently detected physical GPUs.
    // Keep entries for GPUs that are not currently connected.
    for (size_t i = 0; i < g_profileGpus.size(); ++i) {
        bool found = false;

        for (auto& saved : profile.gpus) {
            if (saved.id == g_profileGpus[i].id) {
                saved.enabled = desiredStates[i];
                found = true;
                break;
            }
        }

        if (!found) {
            profile.gpus.push_back({
                g_profileGpus[i].id,
                desiredStates[i]
            });
        }
    }

    if (g_selectedProfile >= 0 &&
        g_selectedProfile < (int)g_profiles.size()) {
        g_profiles[g_selectedProfile] = profile;
    }
    else {
        g_profiles.push_back(profile);
        g_selectedProfile = (int)g_profiles.size() - 1;
    }

    std::wstring error;

    if (!SaveProfiles(error)) {
        g_profiles = std::move(previousProfiles);
        Warn(hwnd, error);
        return;
    }

    RefreshProfileList();

    SendMessageW(
        g_profileList,
        LB_SETCURSEL,
        g_selectedProfile,
        0
    );

    LoadProfileIntoEditor(g_selectedProfile);

    MessageBoxW(
        hwnd,
        L"Profile saved successfully.",
        L"GPU Toggle",
        MB_OK | MB_ICONINFORMATION
    );
}

static void RenameCurrentProfile(HWND hwnd) {
    if (g_selectedProfile < 0 ||
        g_selectedProfile >= (int)g_profiles.size()) {
        Warn(hwnd, L"Select a profile to rename.");
        return;
    }

    std::wstring name = GetControlText(g_profileName);

    size_t first = name.find_first_not_of(L" \t\r\n");

    if (first == std::wstring::npos) {
        Warn(hwnd, L"Enter a valid profile name.");
        return;
    }

    size_t last = name.find_last_not_of(L" \t\r\n");
    name = name.substr(first, last - first + 1);

    if (ProfileNameExists(name, g_selectedProfile)) {
        Warn(hwnd, L"A profile with that name already exists.");
        return;
    }

    std::vector<GpuProfile> previousProfiles = g_profiles;

    g_profiles[g_selectedProfile].name = name;

    std::wstring error;

    if (!SaveProfiles(error)) {
        g_profiles = std::move(previousProfiles);
        Warn(hwnd, error);
        return;
    }

    RefreshProfileList();

    SendMessageW(
        g_profileList,
        LB_SETCURSEL,
        g_selectedProfile,
        0
    );

    SetWindowTextW(g_profileName, name.c_str());
}

static void DeleteCurrentProfile(HWND hwnd) {
    if (g_selectedProfile < 0 ||
        g_selectedProfile >= (int)g_profiles.size()) {
        Warn(hwnd, L"Select a profile to delete.");
        return;
    }

    std::wstring message =
        L"Are you sure you want to delete the profile \"" +
        g_profiles[g_selectedProfile].name +
        L"\"?";

    if (MessageBoxW(
        hwnd,
        message.c_str(),
        L"Delete GPU Profile",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2
    ) != IDYES)
        return;

    std::vector<GpuProfile> previousProfiles = g_profiles;

    g_profiles.erase(g_profiles.begin() + g_selectedProfile);

    std::wstring error;

    if (!SaveProfiles(error)) {
        g_profiles = std::move(previousProfiles);
        Warn(hwnd, error);
        return;
    }

    g_selectedProfile = -1;

    RefreshProfileList();
    StartNewProfile();
}

static void BuildProfileControls(HWND hwnd) {
    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    auto control = [&](DWORD exStyle, LPCWSTR className,
        LPCWSTR text, DWORD style,
        int x, int y, int width, int height, int id) {

        HWND result = CreateWindowExW(
            exStyle,
            className,
            text,
            WS_CHILD | WS_VISIBLE | style,
            x, y, width, height,
            hwnd,
            (HMENU)(INT_PTR)id,
            GetModuleHandleW(nullptr),
            nullptr
        );

        if (result)
            SendMessageW(result, WM_SETFONT, (WPARAM)font, TRUE);

        return result;
    };

    control(
        0, L"STATIC", L"Saved Profiles",
        SS_LEFT,
        15, 15, 200, 22, 0
    );

    g_profileList = control(
        WS_EX_CLIENTEDGE,
        L"LISTBOX", L"",
        LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL,
        15, 40, 215, 300,
        IDC_PROFILE_LIST
    );

    control(
        0, L"STATIC", L"Profile Name",
        SS_LEFT,
        250, 15, 200, 22, 0
    );

    g_profileName = control(
        WS_EX_CLIENTEDGE,
        L"EDIT", L"",
        ES_AUTOHSCROLL | WS_TABSTOP,
        250, 40, 450, 26,
        IDC_PROFILE_NAME
    );

    control(
        0, L"STATIC", L"Physical GPUs",
        SS_LEFT,
        250, 85, 300, 22, 0
    );

    g_profileGpus.clear();
    g_gpuChecks.clear();

    std::vector<Gpu> detected = ListGpus();

    for (const auto& gpu : detected) {
        if (IsPhysicalGpu(gpu))
            g_profileGpus.push_back(gpu);
    }

    if (g_profileGpus.empty()) {
        control(
            0, L"STATIC",
            L"No physical GPUs were detected.",
            SS_LEFT,
            250, 115, 400, 24, 0
        );
    }

    int y = 115;

    for (size_t i = 0; i < g_profileGpus.size(); ++i) {
        const auto& gpu = g_profileGpus[i];

        std::wstring label = gpu.name.empty()
            ? gpu.id
            : gpu.name;

        HWND checkbox = control(
            0,
            L"BUTTON",
            label.c_str(),
            BS_AUTOCHECKBOX | WS_TABSTOP,
            250,
            y,
            450,
            26,
            IDC_GPU_CHECK_BASE + (int)i
        );

        g_gpuChecks.push_back(checkbox);

        SendMessageW(
            checkbox,
            BM_SETCHECK,
            gpu.enabled ? BST_CHECKED : BST_UNCHECKED,
            0
        );

        y += 34;
    }

    control(
        0, L"BUTTON", L"New",
        BS_PUSHBUTTON | WS_TABSTOP,
        15, 355, 100, 30,
        IDC_PROFILE_NEW
    );

    control(
        0, L"BUTTON", L"Save",
        BS_DEFPUSHBUTTON | WS_TABSTOP,
        250, 400, 100, 32,
        IDC_PROFILE_SAVE
    );

    control(
        0, L"BUTTON", L"Rename",
        BS_PUSHBUTTON | WS_TABSTOP,
        125, 355, 100, 30,
        IDC_PROFILE_RENAME
    );

    control(
        0, L"BUTTON", L"Delete",
        BS_PUSHBUTTON | WS_TABSTOP,
        15, 400, 100, 32,
        IDC_PROFILE_DELETE
    );

    control(
        0, L"BUTTON", L"Close",
        BS_PUSHBUTTON | WS_TABSTOP,
        600, 450, 100, 32,
        IDC_PROFILE_CLOSE
    );

    RefreshProfileList();
    StartNewProfile();
}

static LRESULT CALLBACK ProfileWndProc(
    HWND hwnd,
    UINT msg,
    WPARAM wp,
    LPARAM lp
) {
    switch (msg) {

    case WM_CREATE:
        BuildProfileControls(hwnd);
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wp)) {

        case IDC_PROFILE_LIST:
            if (HIWORD(wp) == LBN_SELCHANGE) {
                int index = (int)SendMessageW(
                    g_profileList,
                    LB_GETCURSEL,
                    0,
                    0
                );

                LoadProfileIntoEditor(index);
            }
            return 0;

        case IDC_PROFILE_NEW:
            StartNewProfile();
            return 0;

        case IDC_PROFILE_SAVE:
            SaveCurrentProfile(hwnd);
            return 0;

        case IDC_PROFILE_RENAME:
            RenameCurrentProfile(hwnd);
            return 0;

        case IDC_PROFILE_DELETE:
            DeleteCurrentProfile(hwnd);
            return 0;

        case IDC_PROFILE_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g_profileWindow = nullptr;

        if (g_profileOwner) {
            EnableWindow(g_profileOwner, TRUE);
            SetForegroundWindow(g_profileOwner);
            g_profileOwner = nullptr;
        }

        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void ShowProfileManager(HWND owner) {
    if (g_profileWindow) {
        ShowWindow(g_profileWindow, SW_SHOW);
        SetForegroundWindow(g_profileWindow);
        return;
    }

    WNDCLASSW wc{};

    wc.lpfnWndProc = ProfileWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"GpuToggleProfileManager";

    RegisterClassW(&wc);

    HWND window = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        wc.lpszClassName,
        L"GPU Toggle - Profile Manager",
        WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        750,
        535,
        owner,
        nullptr,
        wc.hInstance,
        nullptr
    );

    if (!window) {
        Warn(owner, L"Could not open the Profile Manager.");
        return;
    }

    g_profileWindow = window;
    g_profileOwner = owner;

    EnableWindow(owner, FALSE);
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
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
    (void)leftClick;

    static bool busy = false;
    if (busy)
        return;

    busy = true;

    std::vector<Gpu> gpus = ListGpus();
    bool nvidiaEnabled = false;

    for (const auto& gpu : gpus) {
        if (IsPhysicalGpu(gpu) &&
            GetGpuManufacturer(gpu) == L"NVIDIA" &&
            gpu.enabled) {
            nvidiaEnabled = true;
            break;
        }
    }

    HMENU menu = CreatePopupMenu();

    if (menu) {
        AppendMenuW(
            menu,
            MF_STRING,
            ID_TOGGLE,
            nvidiaEnabled ? L"Disable NVIDIA GPU" : L"Enable NVIDIA GPU"
        );

        // Build the Apply Profile submenu.
        HMENU profileMenu = CreatePopupMenu();

        if (profileMenu) {
            if (g_profiles.empty()) {
                AppendMenuW(
                    profileMenu,
                    MF_STRING | MF_GRAYED,
                    0,
                    L"No saved profiles"
                );
            }
            else {
                int activeProfile = FindActiveProfile(gpus);

                size_t count = (std::min)(
                    g_profiles.size(),
                    static_cast<size_t>(MAX_PROFILE_MENU_ITEMS)
                );

                for (size_t i = 0; i < count; ++i) {
                    UINT flags = MF_STRING;

                    if (static_cast<int>(i) == activeProfile)
                        flags |= MF_CHECKED;

                    AppendMenuW(
                        profileMenu,
                        flags,
                        ID_APPLY_PROFILE_BASE + static_cast<UINT>(i),
                        g_profiles[i].name.c_str()
                    );
                }
            }

            AppendMenuW(
                menu,
                MF_POPUP,
                reinterpret_cast<UINT_PTR>(profileMenu),
                L"Apply Profile"
            );
        }

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

        AppendMenuW(
            menu,
            MF_STRING,
            ID_PROFILE_MANAGER,
            L"Manage Profiles..."
        );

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

        POINT pt{};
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

        case ID_PROFILE_MANAGER:
            ShowProfileManager(hwnd);
            break;

        case ID_EXIT:
            DestroyWindow(hwnd);
            break;

        default:
            if (cmd >= ID_APPLY_PROFILE_BASE &&
                cmd < ID_APPLY_PROFILE_BASE + MAX_PROFILE_MENU_ITEMS) {
                size_t profileIndex =
                    static_cast<size_t>(cmd - ID_APPLY_PROFILE_BASE);

                if (profileIndex < g_profiles.size())
                    ApplyProfile(hwnd, profileIndex);
            }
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
    // Load saved GPU profiles.
    std::wstring profileError;

    if (!LoadProfiles(profileError)) {
    Warn(hwnd, profileError);
    }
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