// SPDX-License-Identifier: MIT
// Host-only stand-ins for the Windows calls of fog_shader.cpp (fog_shader_test.cpp): guard_host's, plus structured exception
// handling as try/catch (a __try body runs; nothing here ever faults). Build with -D'__declspec(x)='.
#pragma once
#include "../guard_host/windows.h"
#define EXCEPTION_EXECUTE_HANDLER 1
#define __try try
#define __except(x) catch (...)
