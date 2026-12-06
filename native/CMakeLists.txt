# SPDX-License-Identifier: MIT
# Kiln native: the dinput8 proxy, kiln-core.dll, samples and spikes. Windows x64 only; on Linux configure with
#   cmake -S native -B native/build/cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=native/cmake/clang-cl-xwin.cmake
# (native/build.sh does that). This project contains no GPL code: it must not link anything from kfc-parser.
cmake_minimum_required(VERSION 3.24)
project(kiln-native LANGUAGES C CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Kiln native targets Windows x64; use cmake/clang-cl-xwin.cmake to cross-build on Linux")
endif()

# Kiln's version: one line in the repository's VERSION file -> generated/kiln_version.h (KILN_VERSION, ...).
set(KILN_VERSION_FILE "${CMAKE_SOURCE_DIR}/../VERSION")
file(STRINGS "${KILN_VERSION_FILE}" KILN_VERSION LIMIT_COUNT 1)
string(STRIP "${KILN_VERSION}" KILN_VERSION)
if(NOT KILN_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(-([0-9A-Za-z.-]+))?(\\+[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "VERSION must hold a semantic version, found '${KILN_VERSION}'")
endif()
set(KILN_VERSION_MAJOR ${CMAKE_MATCH_1})
set(KILN_VERSION_MINOR ${CMAKE_MATCH_2})
set(KILN_VERSION_PATCH ${CMAKE_MATCH_3})
set(KILN_VERSION_PRERELEASE "${CMAKE_MATCH_5}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${KILN_VERSION_FILE}")
set(KILN_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
configure_file(cmake/kiln_version.h.in "${KILN_GENERATED_DIR}/kiln_version.h" @ONLY)

# This build's metadata, generated/kiln_build.h (cmake/kiln_build_stamp.sh: "+<yyyymmdd>.<git>", or "+nogit.<nonce>"
# without git). Written now, so the first build has it, and refreshed before every build of a target that includes it
# (kiln-core, every kiln_service/kiln_plugin DLL): written only when it changes, so an unchanged stamp rebuilds nothing.
# The core grants Kiln-internal access only to DLLs of its own build, and none without this metadata.
find_program(KILN_BASH NAMES bash REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(KILN_STAMP_COMMAND "${KILN_BASH}" "${CMAKE_SOURCE_DIR}/cmake/kiln_build_stamp.sh" "${CMAKE_SOURCE_DIR}/.."
                       "${KILN_GENERATED_DIR}")
execute_process(COMMAND ${KILN_STAMP_COMMAND} RESULT_VARIABLE KILN_STAMP_RESULT)
if(NOT KILN_STAMP_RESULT EQUAL 0)
    message(FATAL_ERROR "cmake/kiln_build_stamp.sh failed (${KILN_STAMP_RESULT})")
endif()
add_custom_target(kiln-build-stamp COMMAND ${KILN_STAMP_COMMAND} BYPRODUCTS "${KILN_GENERATED_DIR}/kiln_build.h"
                  COMMENT "Kiln build stamp" VERBATIM)

# The client gate's list: core/gates/*.json -> generated/kiln_gates.g.h (core/gates/README.md), compiled into the
# core so an install cannot lose it. A bad file stops the build.
find_program(KILN_PYTHON NAMES python3 python REQUIRED NO_CMAKE_FIND_ROOT_PATH)
file(GLOB KILN_GATE_FILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/core/gates/*.json")
# A removed input must also rebuild the header; the remaining files may all be older than it.
file(GENERATE OUTPUT "${KILN_GENERATED_DIR}/kiln_gates.inputs" CONTENT "${KILN_GATE_FILES}\n")
add_custom_command(
    OUTPUT "${KILN_GENERATED_DIR}/kiln_gates.g.h"
    COMMAND "${KILN_PYTHON}" -I "${CMAKE_SOURCE_DIR}/core/gates/gen.py" "${CMAKE_SOURCE_DIR}/core/gates"
            "${KILN_GENERATED_DIR}/kiln_gates.g.h"
    DEPENDS ${KILN_GATE_FILES} "${CMAKE_SOURCE_DIR}/core/gates/gen.py" "${KILN_GENERATED_DIR}/kiln_gates.inputs"
    COMMENT "client gate list -> kiln_gates.g.h"
    VERBATIM)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
# /EHa (clang: -fasync-exceptions), not /EHsc: with /EHsc clang drops a __try whose body has no call that can throw,
# so a fault inlined in it (a memcpy, a dereference) crashes the process (native/spikes/sehprobe). /EHa also makes
# catch(...) catch hardware faults. It must come after CMake's default /EHsc in CMAKE_CXX_FLAGS: the last /EH wins.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/EHa>" /Zi)
add_link_options(/DEBUG /OPT:REF /OPT:ICF /IGNORE:4099)

add_library(kiln-safetyhook STATIC third_party/safetyhook/safetyhook.cpp third_party/safetyhook/Zydis.c)
target_include_directories(kiln-safetyhook PUBLIC third_party/safetyhook)
target_compile_definitions(kiln-safetyhook PUBLIC ZYDIS_STATIC_BUILD ZYCORE_STATIC_BUILD)
target_compile_options(kiln-safetyhook PRIVATE -w)

# The proxy applies a staged Kiln update before it loads kiln-core.dll (core/src/staged.h; the core builds the same file
# for staged mod updates).
add_library(kiln-proxy SHARED proxy/dinput8.cpp core/src/staged.cpp)
set_target_properties(kiln-proxy PROPERTIES OUTPUT_NAME dinput8)
target_include_directories(kiln-proxy PRIVATE "${KILN_GENERATED_DIR}" core/abi core/src third_party)
target_link_libraries(kiln-proxy PRIVATE user32)

# Production proxy chain regression host (no game): proxy/tests/test-chain.sh.
add_executable(proxy-chain-test proxy/tests/chain_test.cpp core/src/staged.cpp)
target_include_directories(proxy-chain-test PRIVATE "${KILN_GENERATED_DIR}" core/abi core/src third_party)
target_link_libraries(proxy-chain-test PRIVATE user32)
add_library(proxy-test-addon SHARED proxy/tests/addon.cpp)
add_library(proxy-test-plain SHARED proxy/tests/addon.cpp)
target_compile_definitions(proxy-test-plain PRIVATE TEST_PLAIN_PROXY)
add_dependencies(proxy-chain-test proxy-test-addon proxy-test-plain)

add_library(kiln-core SHARED
    core/src/api.cpp
    core/src/boot.cpp
    core/src/clr.cpp
    core/src/common.cpp
    core/src/config.cpp
    core/src/crash.cpp
    core/src/foreign_scan.cpp
    core/src/gates.cpp
    "${KILN_GENERATED_DIR}/kiln_gates.g.h"
    core/src/guard.cpp
    core/src/image.cpp
    core/src/log.cpp
    core/src/packs.cpp
    core/src/registry.cpp
    core/src/save_backup.cpp
    core/src/sigdb.cpp
    core/src/staged.cpp
    core/src/tick.cpp
    core/src/worldinfo.cpp)
# Services: every core/src/services/*.cpp is part of the core (one file or prefix per service; see service.h).
file(GLOB KILN_SERVICE_SOURCES CONFIGURE_DEPENDS core/src/services/*.cpp)
target_sources(kiln-core PRIVATE ${KILN_SERVICE_SOURCES})
# Native mod loader and profiles.
target_sources(kiln-core PRIVATE core/src/native_mods.cpp core/src/profile.cpp)
target_sources(kiln-core PRIVATE core/src/early_plugins.cpp)  # plugins exporting kiln_plugin_early
target_sources(kiln-core PRIVATE core/src/launch.cpp core/src/launch_boot.cpp)  # kiln.launch: the ShroudForge backend, frozen at boot
# the release hold of Kiln's interpreter for ShroudForge mods (core/src/sfi_release_policy.h)
target_sources(kiln-core PRIVATE core/src/sfi_release_policy.cpp)
target_sources(kiln-core PRIVATE core/src/tasks_model.cpp core/src/tasks.cpp core/src/tasks_stats.cpp core/src/tasks_win.cpp core/src/tasks_seh.cpp)  # kiln.tasks' pool
target_sources(kiln-core PRIVATE core/src/compat.cpp core/src/compat_overlaps.cpp core/src/compat_rules.cpp)  # closed-DLL report and rules
target_sources(kiln-core PRIVATE core/src/debug_descriptor.cpp)  # developer debugging: descriptor + control pipe (12a)
target_include_directories(kiln-core PRIVATE core/abi core/src third_party "${KILN_GENERATED_DIR}")
target_link_libraries(kiln-core PRIVATE kiln-safetyhook bcrypt user32 shell32 ole32 advapi32)
add_dependencies(kiln-core kiln-build-stamp)

# Windows check of a staged runtime (core/tests/sfi_stamp_win.cpp, core/tests/test-sfi-stamp.sh): the core's real
# build-stamp test (core/src/api.cpp's "service lookup" and "service stamp" blocks, extracted here at configure time)
# against the stage's kiln-sfi.dll and services. Built explicitly into bin/tests/ (never staged), with the core it checks.
set(KILN_CORE_BLOCKS_DIR "${CMAKE_BINARY_DIR}/core_blocks")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/core/src/api.cpp")
file(READ "${CMAKE_SOURCE_DIR}/core/src/api.cpp" KILN_CORE_API_TEXT)
foreach(block lookup stamp)
    string(FIND "${KILN_CORE_API_TEXT}" "// ---- service ${block} (begin)" begin)
    string(FIND "${KILN_CORE_API_TEXT}" "// ---- service ${block} (end)" end)
    if(begin EQUAL -1 OR end EQUAL -1)
        message(FATAL_ERROR "core/src/api.cpp has no 'service ${block}' markers")
    endif()
    math(EXPR length "${end} - ${begin}")
    string(SUBSTRING "${KILN_CORE_API_TEXT}" ${begin} ${length} body)
    file(WRITE "${KILN_CORE_BLOCKS_DIR}/service_${block}.inc" "${body}")
endforeach()
add_executable(sfi-stamp-check EXCLUDE_FROM_ALL core/tests/sfi_stamp_win.cpp)
target_include_directories(sfi-stamp-check PRIVATE core/abi "${KILN_GENERATED_DIR}" "${KILN_CORE_BLOCKS_DIR}")
set_target_properties(sfi-stamp-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/tests")
add_dependencies(sfi-stamp-check kiln-build-stamp)

# Service modules: native/services/<name>/CMakeLists.txt, each calling kiln_service(<name> <sources...>) to build
# bin/services/kiln-<name>.dll. One directory per service, so services build and fail independently.
function(kiln_service name)
    add_library(kiln-${name} SHARED ${ARGN} "${CMAKE_SOURCE_DIR}/cmake/kiln_build_stamp.cpp")
    target_include_directories(kiln-${name} PRIVATE "${CMAKE_SOURCE_DIR}/core/abi" "${CMAKE_SOURCE_DIR}/third_party"
                                                    "${KILN_GENERATED_DIR}")
    target_link_libraries(kiln-${name} PRIVATE kiln-safetyhook)
    set_target_properties(kiln-${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/services")
    add_dependencies(kiln-${name} kiln-build-stamp)
endfunction()
file(GLOB KILN_SERVICE_DIRS LIST_DIRECTORIES true CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/services/*")
foreach(dir ${KILN_SERVICE_DIRS})
    if(EXISTS "${dir}/CMakeLists.txt")
        add_subdirectory("${dir}")
    endif()
endforeach()

# Plugin modules shipped with Kiln: native/plugins/<name>/CMakeLists.txt, each calling kiln_plugin(<name> <sources...>)
# to build bin/plugins/kiln-<name>.dll (deployed to <game>/kiln/plugins/; they export kiln_plugin_main).
function(kiln_plugin name)
    add_library(kiln-${name} SHARED ${ARGN} "${CMAKE_SOURCE_DIR}/cmake/kiln_build_stamp.cpp")
    target_include_directories(kiln-${name} PRIVATE "${CMAKE_SOURCE_DIR}/core/abi" "${CMAKE_SOURCE_DIR}/third_party"
                                                    "${KILN_GENERATED_DIR}")
    target_link_libraries(kiln-${name} PRIVATE kiln-safetyhook)
    set_target_properties(kiln-${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins")
    add_dependencies(kiln-${name} kiln-build-stamp)
endfunction()
file(GLOB KILN_PLUGIN_DIRS LIST_DIRECTORIES true CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/plugins/*")
foreach(dir ${KILN_PLUGIN_DIRS})
    if(EXISTS "${dir}/CMakeLists.txt")
        add_subdirectory("${dir}")
    endif()
endforeach()

# Compile-only: kiln_world.h and kiln_abilities.h in one translation unit, both orders (core/tests/test-abi-headers.sh).
# Also kiln_items_storage.h's layout asserts (core/tests/abi_headers/items_storage.c) and kiln.map v4's with the native-image
# seam (core/tests/abi_headers/map_layers.c), so MSVC checks them on Windows.
add_library(kiln-abi-headers OBJECT core/tests/abi_headers/world_first.c core/tests/abi_headers/abilities_first.c
            core/tests/abi_headers/both.cpp core/tests/abi_headers/items_storage.c
            core/tests/abi_headers/map_layers.c)
target_include_directories(kiln-abi-headers PRIVATE core/abi)

add_library(kiln-native-hello SHARED samples/native-hello/plugin.cpp)
target_include_directories(kiln-native-hello PRIVATE core/abi)

add_library(kiln-tickprobe SHARED spikes/tickprobe/tickprobe.cpp)
target_link_libraries(kiln-tickprobe PRIVATE kiln-safetyhook)

# Samples and spikes with their own CMakeLists.txt (native/samples/<name>/, native/spikes/<name>/): test harnesses,
# test DLLs and sample native mods. native-hello and tickprobe have none and stay listed above.
if(EXISTS "${CMAKE_SOURCE_DIR}/../mods/tests/station-native-test/CMakeLists.txt")
    add_subdirectory("${CMAKE_SOURCE_DIR}/../mods/tests/station-native-test" "${CMAKE_BINARY_DIR}/station-native-test")
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/../mods/tests/gate-priority-test/CMakeLists.txt")
    add_subdirectory("${CMAKE_SOURCE_DIR}/../mods/tests/gate-priority-test" "${CMAKE_BINARY_DIR}/gate-priority-test")
endif()

file(GLOB KILN_EXTRA_DIRS LIST_DIRECTORIES true CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/samples/*" "${CMAKE_SOURCE_DIR}/spikes/*")
foreach(dir ${KILN_EXTRA_DIRS})
    if(EXISTS "${dir}/CMakeLists.txt")
        add_subdirectory("${dir}")
    endif()
endforeach()
