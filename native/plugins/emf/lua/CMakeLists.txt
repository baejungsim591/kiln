# SPDX-License-Identifier: MIT
# EMF's Lua host (Lua 1.43), built from source next to kiln-emf (kiln#142): bin/emf-lua/lua.dll and its mod.json, the
# EMF mod that runs EMF's Lua mods. From matenm/emf-enshrouded with its history (MIT, EMF contributors;
# licenses/EMF-LICENSE.txt). It is built against EMF's public header alone (../include/emf), as every EMF mod is.

# Lua 5.4.9 (third_party/lua, MIT), compiled as C++: a Lua error is then a C++ exception, so it unwinds the host's
# C++ frames (locks, strings) instead of jumping over them with longjmp. Lua itself keeps /EHsc (the project uses
# /EHa): under /EHa, Lua's catch(...) in luaD_rawrunprotected would turn an access violation into a Lua error instead
# of letting kiln-emf's guarded() SEH handler catch and switch off the fault. Lua opens files with fopen (ANSI code
# page); mod paths are UTF-8, so lua_files.h (force-included) sends them to the wide functions.
file(GLOB EMF_LUA_C CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua/*.c")
set_source_files_properties(${EMF_LUA_C} PROPERTIES LANGUAGE CXX
    COMPILE_OPTIONS "/TP;/EHsc;/W0;/FI${CMAKE_CURRENT_SOURCE_DIR}/src/lua_host/lua_files.h")
add_library(emf-lua54 STATIC ${EMF_LUA_C} src/lua_host/lua_files.cpp)
target_include_directories(emf-lua54 PUBLIC third_party/lua)

add_library(emf-lua-host STATIC
    src/lua_host/fields.cpp
    src/lua_host/host.cpp
    src/lua_host/bindings.cpp
    src/lua_host/hit_bindings.cpp
    src/lua_host/buff_bindings.cpp
    src/lua_host/marker_bindings.cpp
    src/lua_host/map_bindings.cpp
    src/lua_host/canvas_bindings.cpp
    src/lua_host/path_bindings.cpp
    src/lua_host/block_bindings.cpp
    src/lua_host/door_bindings.cpp
    src/lua_host/move_bindings.cpp
    src/lua_host/lua_json.cpp
    src/core/json.cpp
    src/core/manifest.cpp)
target_include_directories(emf-lua-host PUBLIC src "${CMAKE_CURRENT_SOURCE_DIR}/../include")
target_link_libraries(emf-lua-host PUBLIC emf-lua54 user32)
# Callback entry wrappers (host.cpp, *_bindings.cpp) use catch(...) for C++ exceptions (Lua errors) only; /EHsc lets
# hardware faults reach kiln-emf's guarded() SEH handler. bindings.cpp keeps /EHa because copy_guarded uses __try
# around std::memcpy (under /EHsc, clang-cl drops __try whose body has no throwing call).
target_compile_options(emf-lua-host PRIVATE /EHsc)
set_source_files_properties(src/lua_host/bindings.cpp PROPERTIES COMPILE_OPTIONS /EHa)

# The mod itself: lua.dll exports emf_mod_load; mod.json next to it ("id": "lua", "emf": 20).
add_library(emf-lua SHARED mod/lua_mod.cpp)
target_link_libraries(emf-lua PRIVATE emf-lua-host)
set_target_properties(emf-lua PROPERTIES OUTPUT_NAME lua RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/emf-lua")
add_custom_command(TARGET emf-lua POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/mod/mod.json" "$<TARGET_FILE_DIR:emf-lua>/mod.json"
    VERBATIM)

# The host's own tests (doctest, MIT) against a fake EmfApi (tests/lua_test_fake.h): no game, no kiln-emf. A Windows
# program (bin/emf-test/emf-lua-host-test.exe; tests/run-wine.sh runs it under Wine); the Lua guide one test reads is
# docs/kiln/emf-lua-api.md.
add_executable(emf-lua-host-test
    tests/test_main.cpp
    tests/test_lua_bindings.cpp
    tests/test_lua_blocks.cpp
    tests/test_lua_buffs.cpp
    tests/test_lua_canvas.cpp
    tests/test_lua_doors.cpp
    tests/test_lua_fields.cpp
    tests/test_lua_hits.cpp
    tests/test_lua_host.cpp
    tests/test_lua_json.cpp
    tests/test_lua_map.cpp
    tests/test_lua_markers.cpp
    tests/test_lua_net.cpp
    tests/test_lua_offers.cpp
    tests/test_lua_path.cpp
    tests/test_lua_remove.cpp
    tests/test_lua_take_back.cpp
    tests/test_lua_template.cpp
    tests/test_lua_wheel_group.cpp
    tests/test_lua_windows.cpp)
target_include_directories(emf-lua-host-test PRIVATE tests third_party/doctest)
target_link_libraries(emf-lua-host-test PRIVATE emf-lua-host)
target_compile_definitions(emf-lua-host-test PRIVATE EMF_LUA_GUIDE="${CMAKE_SOURCE_DIR}/../docs/kiln/emf-lua-api.md")
set_target_properties(emf-lua-host-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/emf-test")
