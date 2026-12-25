#include "GpuActions.h"
#include "Gpu.h"
#include "Profile.h"
#include "TrayIcon.h"
#include "Util.h"

// Outcome of one batch of device changes.
struct ChangeResult {
    std::wstring errors;          // One entry per failed device.
    bool rebootRequired = false;
};

// Changes every physical GPU that needs to move to the given state.
static void ChangeGpus(const std::vector<Gpu>& gpus,
                       const std::vector<bool>& desiredStates,
                       bool enable, ChangeResult& result) {
    for (size_t i = 0; i < gpus.size(); ++i) {
        // Skip virtual adapters, other targets, and GPUs already correct.
        if (!IsPhysicalGpu(gpus[i]) ||
            desiredStates[i] != enable ||
            gpus[i].enabled == enable)
            continue;

        bool reboot = false;
        DWORD error = SetGpu(gpus[i].id, enable, reboot);

        if (error != ERROR_SUCCESS) {
            result.errors += enable ? L"\nFailed to enable: " : L"\nFailed to disable: ";
            result.errors += gpus[i].name + L" (Error " + std::to_wstring(error) + L")\n";
        }
        else if (reboot) {
            result.rebootRequired = true;
        }
    }
}

void ApplyProfile(HWND hwnd, size_t profileIndex) {
    if (profileIndex >= g_profiles.size())
        return;

    const GpuProfile& profile = g_profiles[profileIndex];
    std::vector<Gpu> gpus = ListGpus();

    if (gpus.empty()) {
        Warn(hwnd, L"No GPUs were detected.");
        return;
    }

    // Start from the current states, then overlay the profile's choices.
    std::vector<bool> desiredStates;
    int matchedCount = 0;
    int missingCount = 0;  // Present GPUs that the profile does not list.

    for (const auto& gpu : gpus) {
        bool desired = gpu.enabled;

        if (IsPhysicalGpu(gpu)) {
            if (const ProfileGpu* saved = FindProfileGpu(profile, gpu.id)) {
                desired = saved->enabled;
                ++matchedCount;
            }
            else {
                ++missingCount;
            }
        }
        desiredStates.push_back(desired);
    }

    if (matchedCount == 0) {
        MessageBoxW(hwnd,
            L"None of the GPUs saved in this profile were detected.\n\n"
            L"No changes have been made.",
            L"Profile Not Compatible", MB_OK | MB_ICONWARNING);
        return;
    }

    // Check safety before changing anything.
    if (!ValidateGpuConfiguration(gpus, desiredStates)) {
        MessageBoxW(hwnd,
            L"This profile would leave the computer without an enabled "
            L"physical GPU.\n\nNo changes have been made.",
            L"Invalid GPU Configuration", MB_OK | MB_ICONERROR);
        return;
    }

    ChangeResult result;

    // Pass 1: enable first, so there is always a working GPU.
    ChangeGpus(gpus, desiredStates, true, result);

    // If any enable failed, stop before disabling anything.
    if (!result.errors.empty()) {
        UpdateTip();

        std::wstring message =
            L"One or more GPUs could not be enabled.\n\n"
            L"No GPUs were intentionally disabled by this operation.\n\n"
            L"Some successful enable operations may already have taken effect.\n\n"
            L"Errors:\n" + result.errors;

        if (result.rebootRequired)
            message += L"\nA Windows restart may be required.";

        MessageBoxW(hwnd, message.c_str(), L"Profile Partially Applied",
                    MB_OK | MB_ICONWARNING);
        return;
    }

    // Pass 2: now it is safe to disable.
    ChangeGpus(gpus, desiredStates, false, result);
    UpdateTip();

    bool failed = !result.errors.empty();

    std::wstring message = failed
        ? L"The profile was only partially applied.\n\n"
          L"Some GPU changes may have succeeded.\n\n"
          L"Errors:\n" + result.errors
        : L"The profile \"" + profile.name + L"\" was applied successfully.";

    if (missingCount > 0) {
        // Wording corrected: these are present but not listed in the profile.
        message += L"\n\n" + std::to_wstring(missingCount) +
                   L" physical GPU(s) are not in this profile "
                   L"and were left unchanged.";
    }

    if (result.rebootRequired)
        message += L"\n\nWindows requires a restart for some changes to take effect.";

    MessageBoxW(hwnd, message.c_str(),
                failed ? L"Profile Partially Applied" : L"Profile Applied",
                MB_OK | (failed ? MB_ICONWARNING : MB_ICONINFORMATION));
}

void ToggleNvidia(HWND hwnd) {
    std::vector<Gpu> gpus = ListGpus();

    bool hasNvidia = false;
    bool anyEnabled = false;

    for (const auto& gpu : gpus) {
        if (IsPhysicalGpu(gpu) && IsNvidiaGpu(gpu)) {
            hasNvidia = true;
            anyEnabled = anyEnabled || gpu.enabled;
        }
    }

    if (!hasNvidia)
        return Warn(hwnd, L"No NVIDIA GPUs were found.");

    bool enable = !anyEnabled;

    // Only NVIDIA GPUs change; everything else keeps its current state.
    std::vector<bool> desiredStates;
    for (const auto& gpu : gpus) {
        bool isTarget = IsPhysicalGpu(gpu) && IsNvidiaGpu(gpu);
        desiredStates.push_back(isTarget ? enable : gpu.enabled);
    }

    if (!ValidateGpuConfiguration(gpus, desiredStates))
        return Warn(hwnd, L"This operation would disable every physical GPU.");

    ChangeResult result;
    ChangeGpus(gpus, desiredStates, enable, result);
    UpdateTip();

    if (!result.errors.empty())
        Warn(hwnd, L"Some GPUs could not be changed.\n" + result.errors);

    if (result.rebootRequired)
        Warn(hwnd, L"Some GPU changes require a restart to take effect.");
}
