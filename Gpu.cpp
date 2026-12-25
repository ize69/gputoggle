#include "Gpu.h"

// <initguid.h> must come before <devguid.h> so that GUID_DEVCLASS_DISPLAY
// is actually defined here. Do this in one source file only.
#include <initguid.h>
#include <devguid.h>
#include <setupapi.h>
#include <cfgmgr32.h>

std::vector<Gpu> ListGpus() {
    std::vector<Gpu> gpus;

    HDEVINFO set = SetupDiGetClassDevsW(
        &GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE)
        return gpus;

    SP_DEVINFO_DATA dev{sizeof(dev)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); ++i) {
        wchar_t name[256]{};
        wchar_t id[MAX_DEVICE_ID_LEN]{};

        // Prefer the friendly name; fall back to the device description.
        if (!SetupDiGetDeviceRegistryPropertyW(
                set, &dev, SPDRP_FRIENDLYNAME, nullptr,
                reinterpret_cast<BYTE*>(name), sizeof(name) - sizeof(wchar_t), nullptr)) {
            SetupDiGetDeviceRegistryPropertyW(
                set, &dev, SPDRP_DEVICEDESC, nullptr,
                reinterpret_cast<BYTE*>(name), sizeof(name) - sizeof(wchar_t), nullptr);
        }

        if (!SetupDiGetDeviceInstanceIdW(set, &dev, id, MAX_DEVICE_ID_LEN, nullptr))
            continue;

        ULONG status = 0, problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, dev.DevInst, 0) != CR_SUCCESS)
            continue;

        // A disabled device is reported as having the "disabled" problem.
        bool disabled = (status & DN_HAS_PROBLEM) && problem == CM_PROB_DISABLED;

        gpus.push_back({name, id, !disabled});
    }

    SetupDiDestroyDeviceInfoList(set);
    return gpus;
}

bool IsPhysicalGpu(const Gpu& gpu) {
    return gpu.id.rfind(L"PCI\\", 0) == 0;  // ID starts with "PCI\"
}

bool IsNvidiaGpu(const Gpu& gpu) {
    return gpu.id.find(L"VEN_10DE") != std::wstring::npos;
}

bool ValidateGpuConfiguration(const std::vector<Gpu>& gpus,
                              const std::vector<bool>& desiredStates) {
    if (gpus.size() != desiredStates.size())
        return false;

    for (size_t i = 0; i < gpus.size(); ++i) {
        if (IsPhysicalGpu(gpus[i]) && desiredStates[i])
            return true;
    }

    return false;
}

// Sends one enable/disable request to the device's class installer.
static bool ChangeState(HDEVINFO set, SP_DEVINFO_DATA& dev, DWORD state, DWORD scope) {
    SP_PROPCHANGE_PARAMS params{};
    params.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    params.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
    params.StateChange = state;
    params.Scope = scope;

    return SetupDiSetClassInstallParamsW(
               set, &dev, &params.ClassInstallHeader, sizeof(params)) &&
           SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, set, &dev);
}

DWORD SetGpu(const std::wstring& id, bool enable, bool& reboot) {
    HDEVINFO set = SetupDiCreateDeviceInfoList(&GUID_DEVCLASS_DISPLAY, nullptr);
    if (set == INVALID_HANDLE_VALUE)
        return GetLastError();

    DWORD error = ERROR_SUCCESS;
    SP_DEVINFO_DATA dev{sizeof(dev)};

    if (!SetupDiOpenDeviceInfoW(set, id.c_str(), nullptr, 0, &dev)) {
        error = GetLastError();
    }
    else {
        DWORD state = enable ? DICS_ENABLE : DICS_DISABLE;

        if (!ChangeState(set, dev, state, DICS_FLAG_GLOBAL))
            error = GetLastError();

        // Also clear a per-hardware-profile disable, if there is one.
        if (enable && error == ERROR_SUCCESS)
            ChangeState(set, dev, state, DICS_FLAG_CONFIGSPECIFIC);

        SP_DEVINSTALL_PARAMS_W install{sizeof(install)};
        if (SetupDiGetDeviceInstallParamsW(set, &dev, &install))
            reboot = (install.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART)) != 0;
    }

    SetupDiDestroyDeviceInfoList(set);
    return error;
}
