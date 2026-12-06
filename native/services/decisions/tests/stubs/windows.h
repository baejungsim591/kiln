// SPDX-License-Identifier: MIT
// Host stand-in for the Win32 names decisions.cpp and death.cpp use (retire_test.cpp runs on Linux).
#pragma once
#include <cstdint>
typedef unsigned long DWORD;
inline DWORD GetCurrentThreadId() { return 1; }
