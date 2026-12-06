// SPDX-License-Identifier: MIT
#pragma once
#include "../stubs/windows.h"
using DWORD = uint32_t;
using HMODULE = void*;
using LPCWSTR = const wchar_t*;
using ULONG_PTR = uintptr_t;
inline constexpr int CP_UTF8 = 65001;
inline constexpr int GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS = 4, GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT = 2;
inline bool GetModuleHandleExW(int, LPCWSTR, HMODULE*) { return false; }
inline DWORD GetModuleFileNameW(HMODULE, wchar_t*, DWORD) { return 0; }
inline int WideCharToMultiByte(int, int, LPCWSTR, int, char*, int, void*, void*) { return 0; }
inline DWORD GetCurrentThreadId() { return 1; }
inline void GetCurrentThreadStackLimits(ULONG_PTR* lo, ULONG_PTR* hi) { *lo = *hi = 0; }
// game_install is not exercised: no game image exists in this host test.
inline HMODULE GetModuleHandleW(LPCWSTR) { return nullptr; }
struct IMAGE_DOS_HEADER { uint16_t e_magic; int32_t e_lfanew; };
struct IMAGE_NT_HEADERS64 { uint32_t Signature; struct { uint32_t SizeOfImage; } OptionalHeader; };
inline constexpr uint16_t IMAGE_DOS_SIGNATURE = 0x5a4d;
inline constexpr uint32_t IMAGE_NT_SIGNATURE = 0x4550;
