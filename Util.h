// Util.h - Small helpers used in several places.
#pragma once
#include "Platform.h"
#include <string>

// Shows a warning message box.
void Warn(HWND owner, const std::wstring& text);

// Returns a copy of the text without leading or trailing whitespace.
std::wstring Trim(const std::wstring& text);

// Reads the text of a window or control.
std::wstring GetControlText(HWND control);
