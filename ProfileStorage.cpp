#include "ProfileStorage.h"
#include "vendor/nlohmann/json.hpp"
#include <stdexcept>
#include <utility>

using json = nlohmann::json;

// Larger files are rejected as invalid.
static constexpr LONGLONG MAX_PROFILE_FILE_SIZE = 4 * 1024 * 1024;

// ---- Paths and text encoding --------------------------------------------

// Returns the profile file path, creating its folder if needed.
static std::wstring GetProfileFilePath() {
    DWORD length = GetEnvironmentVariableW(L"APPDATA", nullptr, 0);
    if (length == 0)
        return L"";

    std::wstring directory(length, L'\0');
    DWORD written = GetEnvironmentVariableW(L"APPDATA", directory.data(), length);
    if (written == 0 || written >= length)
        return L"";

    directory.resize(written);
    directory += L"\\GpuToggle";

    if (!CreateDirectoryW(directory.c_str(), nullptr) &&
        GetLastError() != ERROR_ALREADY_EXISTS)
        return L"";

    return directory + L"\\profiles.json";
}

// JSON is stored as UTF-8, while Windows uses UTF-16.
static std::string WideToUtf8(const std::wstring& value) {
    if (value.empty())
        return "";

    int length = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), (int)value.size(),
        nullptr, 0, nullptr, nullptr);
    if (length <= 0)
        return "";

    std::string result(length, '\0');
    WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), (int)value.size(),
        result.data(), length, nullptr, nullptr);
    return result;
}

static std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty())
        return L"";

    int length = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), (int)value.size(), nullptr, 0);
    if (length <= 0)
        return L"";

    std::wstring result(length, L'\0');
    MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), (int)value.size(),
        result.data(), length);
    return result;
}

// ---- JSON conversion ----------------------------------------------------

static json ProfileToJson(const GpuProfile& profile) {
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
    return item;
}

// Throws if the entry is missing a field or has the wrong type.
static GpuProfile ProfileFromJson(const json& item) {
    if (!item.is_object() ||
        !item.contains("id") || !item["id"].is_string() ||
        !item.contains("name") || !item["name"].is_string() ||
        !item.contains("gpus") || !item["gpus"].is_array())
        throw std::runtime_error("Invalid profile");

    GpuProfile profile;
    profile.id = Utf8ToWide(item["id"].get<std::string>());
    profile.name = Utf8ToWide(item["name"].get<std::string>());

    if (profile.id.empty() || profile.name.empty())
        throw std::runtime_error("Empty profile identity");

    for (const auto& entry : item["gpus"]) {
        if (!entry.is_object() ||
            !entry.contains("id") || !entry["id"].is_string() ||
            !entry.contains("enabled") || !entry["enabled"].is_boolean())
            throw std::runtime_error("Invalid GPU entry");

        ProfileGpu gpu;
        gpu.id = Utf8ToWide(entry["id"].get<std::string>());
        gpu.enabled = entry["enabled"].get<bool>();

        if (gpu.id.empty())
            throw std::runtime_error("Empty GPU ID");

        profile.gpus.push_back(gpu);
    }
    return profile;
}

// ---- File access --------------------------------------------------------

// Writes to a temporary file, then swaps it into place, so a crash
// part-way through cannot corrupt the existing file.
static bool WriteFileSafely(const std::wstring& path, const std::string& contents,
                            std::wstring& error) {
    std::wstring tempPath = path + L".tmp";

    HANDLE file = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = L"Could not create the profile file.";
        return false;
    }

    DWORD written = 0;
    bool success =
        contents.size() <= MAXDWORD &&
        WriteFile(file, contents.data(), (DWORD)contents.size(), &written, nullptr) &&
        written == contents.size() &&
        FlushFileBuffers(file);
    CloseHandle(file);

    if (!success) {
        DeleteFileW(tempPath.c_str());
        error = L"Could not write the profile file.";
        return false;
    }

    if (!MoveFileExW(tempPath.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tempPath.c_str());
        error = L"Could not replace the existing profile file.";
        return false;
    }
    return true;
}

bool SaveProfiles(std::wstring& error) {
    std::wstring path = GetProfileFilePath();
    if (path.empty()) {
        error = L"Could not locate the application data directory.";
        return false;
    }

    json root;
    root["version"] = 1;
    root["profiles"] = json::array();
    for (const auto& profile : g_profiles)
        root["profiles"].push_back(ProfileToJson(profile));

    std::string contents;
    try {
        contents = root.dump(2);
    }
    catch (...) {
        error = L"Could not serialize GPU profiles.";
        return false;
    }

    return WriteFileSafely(path, contents, error);
}

bool LoadProfiles(std::wstring& error) {
    std::wstring path = GetProfileFilePath();
    if (path.empty()) {
        error = L"Could not locate the application data directory.";
        return false;
    }

    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();

        // First run: there is simply nothing to load yet.
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            g_profiles.clear();
            return true;
        }
        error = L"Could not open the profile file.";
        return false;
    }

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) ||
        size.QuadPart < 0 || size.QuadPart > MAX_PROFILE_FILE_SIZE) {
        CloseHandle(file);
        error = L"The profile file has an invalid size.";
        return false;
    }

    std::string contents((size_t)size.QuadPart, '\0');
    DWORD bytesRead = 0;
    bool success = contents.empty() ||
        (ReadFile(file, contents.data(), (DWORD)contents.size(), &bytesRead, nullptr) &&
         bytesRead == contents.size());
    CloseHandle(file);

    if (!success) {
        error = L"Could not read the profile file.";
        return false;
    }

    try {
        json root = json::parse(contents);

        if (!root.is_object() ||
            !root.contains("version") || !root["version"].is_number_integer() ||
            root["version"] != 1 ||
            !root.contains("profiles") || !root["profiles"].is_array()) {
            error = L"Unsupported or invalid profile file format.";
            return false;
        }

        // Build a separate list so a bad entry leaves g_profiles untouched.
        std::vector<GpuProfile> loaded;
        for (const auto& item : root["profiles"])
            loaded.push_back(ProfileFromJson(item));

        g_profiles = std::move(loaded);
        return true;
    }
    catch (...) {
        error = L"The profile file contains invalid JSON or profile data.";
        return false;
    }
}
