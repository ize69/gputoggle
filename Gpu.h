// Gpu.h - Detecting GPUs and enabling or disabling them.
#pragma once
#include "Platform.h"
#include <string>
#include <vector>

// A display adapter that is currently present.
struct Gpu {
    std::wstring name;  // Friendly name, for display.
    std::wstring id;    // Device instance ID, e.g. PCI\VEN_10DE&...
    bool enabled;
};

// Returns every present display adapter, including virtual ones.
std::vector<Gpu> ListGpus();

// True for real PCI hardware (excludes virtual and remote adapters).
bool IsPhysicalGpu(const Gpu& gpu);

// True if the hardware ID carries NVIDIA's PCI vendor code.
bool IsNvidiaGpu(const Gpu& gpu);

// Safety check: desiredStates[i] is the wanted state of gpus[i].
// Returns false if no physical GPU would stay enabled.
bool ValidateGpuConfiguration(const std::vector<Gpu>& gpus,
                              const std::vector<bool>& desiredStates);

// Enables or disables one device. Requires administrator rights.
// Sets reboot to true if Windows needs a restart to finish.
// Returns ERROR_SUCCESS or a Win32 error code.
DWORD SetGpu(const std::wstring& id, bool enable, bool& reboot);
