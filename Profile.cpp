#include "Profile.h"
#include <objbase.h>

std::vector<GpuProfile> g_profiles;

const ProfileGpu* FindProfileGpu(const GpuProfile& profile, const std::wstring& gpuId) {
    for (const auto& saved : profile.gpus) {
        if (saved.id == gpuId)
            return &saved;
    }
    return nullptr;
}

// A profile is "active" if every physical GPU present is listed in it
// with the same state. Entries for absent GPUs are ignored.
static bool MatchesCurrentState(const GpuProfile& profile, const std::vector<Gpu>& gpus) {
    int matched = 0;

    for (const auto& gpu : gpus) {
        if (!IsPhysicalGpu(gpu))
            continue;

        const ProfileGpu* saved = FindProfileGpu(profile, gpu.id);
        if (!saved || saved->enabled != gpu.enabled)
            return false;

        ++matched;
    }

    // A profile that matches no device on this computer does not count.
    return matched > 0;
}

int FindActiveProfile(const std::vector<Gpu>& gpus) {
    for (size_t i = 0; i < g_profiles.size(); ++i) {
        if (MatchesCurrentState(g_profiles[i], gpus))
            return static_cast<int>(i);
    }
    return -1;
}

bool ProfileNameExists(const std::wstring& name, int exceptIndex) {
    for (size_t i = 0; i < g_profiles.size(); ++i) {
        if (static_cast<int>(i) == exceptIndex)
            continue;

        if (CompareStringOrdinal(name.c_str(), -1,
                                 g_profiles[i].name.c_str(), -1,
                                 TRUE) == CSTR_EQUAL)
            return true;
    }
    return false;
}

std::wstring CreateProfileId() {
    GUID guid{};
    if (CoCreateGuid(&guid) != S_OK)
        return L"";

    wchar_t buffer[40]{};
    if (!StringFromGUID2(guid, buffer, 40))
        return L"";

    return buffer;
}
