// SPDX-License-Identifier: MIT
// Host stand-in for the two Win32 names audio.cpp uses (the tests run on Linux).
#pragma once
#include <cstdint>
typedef unsigned long DWORD;
inline DWORD GetCurrentThreadId() { return 1; }
