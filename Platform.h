// Platform.h - Windows setup shared by every source file.
// Include this first, so UNICODE is defined before <windows.h> is seen.
#pragma once

#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif

#include <windows.h>

static_assert(sizeof(void*) == 8, "Build as x64: device changes fail under WOW64.");
