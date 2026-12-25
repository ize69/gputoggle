// GpuActions.h - User commands that change GPU states.
#pragma once
#include "Platform.h"

// Applies g_profiles[profileIndex] and reports the result to the user.
void ApplyProfile(HWND hwnd, size_t profileIndex);

// Disables all NVIDIA GPUs if any is enabled; otherwise enables them all.
void ToggleNvidia(HWND hwnd);
