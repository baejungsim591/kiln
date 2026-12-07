# SPDX-License-Identifier: MIT
# hooks_v2_test.exe: the kiln.hooks v2 registry (core/src/services/hooks*.cpp) built with a few host stubs and run under
# Wine, no game needed: native/core/tests/test-hooks-v2.sh. Output: bin/hooksv2/hooks_v2_test.exe.
add_executable(hooks_v2_test
    ../../core/tests/hooks_v2_test.cpp
    ../../core/src/services/hooks.cpp
    ../../core/src/services/hooks_protect.cpp
    ../../core/src/services/hooks_chain.cpp
    ../../core/src/services/hooks_chain_asm.cpp
    ../../core/src/services/hooks_fingerprint.cpp
    ../../core/src/services/hooks_seh.cpp)
target_include_directories(hooks_v2_test PRIVATE ../../core/abi ../../core/src ../../third_party "${KILN_GENERATED_DIR}")
target_link_libraries(hooks_v2_test PRIVATE kiln-safetyhook)
# the test sees a thread reach kiln.hooks' code lock (services/hooks_code.h); kiln-core never defines it
target_compile_definitions(hooks_v2_test PRIVATE KILN_HOOKS_TEST_LOCK_PROBE)
set_target_properties(hooks_v2_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")

# hooks-v2-module.dll: "another module" (a mod's or a loader's DLL) that hooks_v2_test opens and hooks inside
# (open_module, test_foreign_module). Not deployed.
add_library(hooks_v2_module SHARED ../../core/tests/hooks_module_dll.cpp)
set_target_properties(hooks_v2_module PROPERTIES OUTPUT_NAME hooks-v2-module RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")
add_dependencies(hooks_v2_test hooks_v2_module)

# foreign-stub.dll: a stand-in for another engine's hooks in lab tests (see foreign_stub.cpp). Not deployed.
add_library(foreign_stub SHARED foreign_stub.cpp)
target_link_libraries(foreign_stub PRIVATE kiln-safetyhook)
set_target_properties(foreign_stub PROPERTIES OUTPUT_NAME foreign-stub RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")

# hooks_typed_test.exe: the typed link kind of kiln.hooks (dev.28), the same way: native/core/tests/test-hooks-typed.sh.
add_executable(hooks_typed_test
    ../../core/tests/hooks_typed_test.cpp
    ../../core/src/services/hooks.cpp
    ../../core/src/services/hooks_chain.cpp
    ../../core/src/services/hooks_chain_asm.cpp
    ../../core/src/services/hooks_fingerprint.cpp
    ../../core/src/services/hooks_seh.cpp)
target_include_directories(hooks_typed_test PRIVATE ../../core/abi ../../core/src ../../third_party "${KILN_GENERATED_DIR}")
target_link_libraries(hooks_typed_test PRIVATE kiln-safetyhook)
set_target_properties(hooks_typed_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")

# hooks_gate_test.exe (dev.32 round 3, G5a): kiln.hooks' Native tier through the Gate (core/src/services/hooks_gate.cpp)
# with the real Gate (gate_core.cpp, gate_service.cpp), the same way: native/core/tests/test-hooks-gate.sh.
# gate-native-mod.dll plays an old native mod calling kiln.hooks, kiln-gate-own.dll one of Kiln's own modules (the same
# code under a kiln-*.dll name). Not deployed.
add_executable(hooks_gate_test
    ../../core/tests/hooks_gate_test.cpp
    ../../core/src/services/hooks.cpp
    ../../core/src/services/hooks_gate.cpp
    ../../core/src/services/hooks_protect.cpp
    ../../core/src/services/hooks_chain.cpp
    ../../core/src/services/hooks_chain_asm.cpp
    ../../core/src/services/hooks_fingerprint.cpp
    ../../core/src/services/hooks_seh.cpp
    ../../core/src/services/gate_core.cpp
    ../../core/src/services/gate_service.cpp)
target_include_directories(hooks_gate_test PRIVATE ../../core/abi ../../core/src ../../third_party "${KILN_GENERATED_DIR}")
target_link_libraries(hooks_gate_test PRIVATE kiln-safetyhook)
set_target_properties(hooks_gate_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")
add_library(hooks_gate_mod SHARED ../../core/tests/hooks_gate_mod_dll.cpp)
target_include_directories(hooks_gate_mod PRIVATE ../../core/abi)
set_target_properties(hooks_gate_mod PROPERTIES OUTPUT_NAME gate-native-mod RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")
add_library(hooks_gate_own SHARED ../../core/tests/hooks_gate_mod_dll.cpp)
target_include_directories(hooks_gate_own PRIVATE ../../core/abi)
set_target_properties(hooks_gate_own PROPERTIES OUTPUT_NAME kiln-gate-own RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")
add_dependencies(hooks_gate_test hooks_gate_mod hooks_gate_own)
add_library(hooks_gate_plugin SHARED ../../core/tests/hooks_gate_mod_dll.cpp)
target_include_directories(hooks_gate_plugin PRIVATE ../../core/abi)
set_target_properties(hooks_gate_plugin PROPERTIES OUTPUT_NAME kiln-gate-plugin RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")
add_dependencies(hooks_gate_test hooks_gate_plugin)
# gate-unload-mod.dll: the same code, loaded and freed by the test (module-unload: reads in its old range)
add_library(hooks_gate_unload SHARED ../../core/tests/hooks_gate_mod_dll.cpp)
target_include_directories(hooks_gate_unload PRIVATE ../../core/abi)
set_target_properties(hooks_gate_unload PROPERTIES OUTPUT_NAME gate-unload-mod RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")
add_dependencies(hooks_gate_test hooks_gate_unload)
# outline_read_bench.exe (fix-outline-read, kiln#202): kiln.ui's through-walls shape reads (services/ui/outline_mem.h) over the
# real read_owned, against the VirtualQuery per read of 0.2.0-dev.32.13..27, N outlines for many steps. It includes
# hooks_gate_test.cpp's harness, so it takes that test's sources and no DLL. Windows timings only on Windows. Not deployed.
add_executable(outline_read_bench EXCLUDE_FROM_ALL
    ../../services/ui/tests/outline_read_bench.cpp
    ../../core/src/services/hooks.cpp
    ../../core/src/services/hooks_gate.cpp
    ../../core/src/services/hooks_protect.cpp
    ../../core/src/services/hooks_chain.cpp
    ../../core/src/services/hooks_chain_asm.cpp
    ../../core/src/services/hooks_fingerprint.cpp
    ../../core/src/services/hooks_seh.cpp
    ../../core/src/services/gate_core.cpp
    ../../core/src/services/gate_service.cpp)
target_include_directories(outline_read_bench PRIVATE ../../core/abi ../../core/src ../../third_party "${KILN_GENERATED_DIR}")
target_link_libraries(outline_read_bench PRIVATE kiln-safetyhook)
set_target_properties(outline_read_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/hooksv2")
