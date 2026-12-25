#include "Util.h"

void Warn(HWND owner, const std::wstring& text) {
    MessageBoxW(owner, text.c_str(), L"GPU Toggle", MB_ICONWARNING);
}

std::wstring Trim(const std::wstring& text) {
    const wchar_t* whitespace = L" \t\r\n";

    size_t first = text.find_first_not_of(whitespace);
    if (first == std::wstring::npos)
        return L"";  // Empty, or nothing but whitespace.

    size_t last = text.find_last_not_of(whitespace);
    return text.substr(first, last - first + 1);
}

std::wstring GetControlText(HWND control) {
    int length = GetWindowTextLengthW(control);

    // One extra character for the terminating null that Windows writes.
    std::wstring value(length + 1, L'\0');
    GetWindowTextW(control, value.data(), length + 1);
    value.resize(length);

    return value;
}
