// ProfileStorage.h - Reading and writing %APPDATA%\GpuToggle\profiles.json.
#pragma once
#include "Profile.h"

// Writes g_profiles to disk. On failure, returns false and sets error.
bool SaveProfiles(std::wstring& error);

// Replaces g_profiles with the file's contents. A missing file is not an
// error. On failure, g_profiles is left unchanged and error is set.
bool LoadProfiles(std::wstring& error);
