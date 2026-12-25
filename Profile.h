// Profile.h - Saved GPU configurations held in memory.
#pragma once
#include "Gpu.h"

// The wanted state of one GPU.
struct ProfileGpu {
    std::wstring id;
    bool enabled;
};

// A named set of GPU states.
struct GpuProfile {
    std::wstring id;    // Unique GUID string; stays the same on rename.
    std::wstring name;
    std::vector<ProfileGpu> gpus;
};

// All profiles, shared by the tray menu and the Profile Manager.
extern std::vector<GpuProfile> g_profiles;

// Returns the profile's entry for a GPU, or nullptr if it has none.
const ProfileGpu* FindProfileGpu(const GpuProfile& profile, const std::wstring& gpuId);

// Index of the first profile matching the current GPU states, or -1.
int FindActiveProfile(const std::vector<Gpu>& gpus);

// Case-insensitive name check. exceptIndex skips the profile being edited.
bool ProfileNameExists(const std::wstring& name, int exceptIndex = -1);

// Returns a new GUID string, or an empty string on failure.
std::wstring CreateProfileId();
