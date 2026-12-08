# EMF's Lua host in Kiln (native/plugins/emf/lua)

EMF's Lua host is the EMF mod `lua` (Lua 1.43): it runs EMF's Lua mods, a folder with `mod.json` and `main.lua`, on
the EMF C API. Kiln has carried it as a pinned binary from EMF's release zip ([emf.md](emf.md)); since kiln#142 its
source is here, next to kiln-emf, so it is built and changed in Kiln. The Lua API itself is documented in EMF's guide,
[emf-lua-api.md](emf-lua-api.md); what each Lua function does on Kiln is in [emf-parity.md](emf-parity.md#lua-api-emf-run-by-emfs-lua-mod-on-the-c-api).

## Where it came from

The files were moved from [matenm/emf-enshrouded](https://github.com/matenm/emf-enshrouded) at EMF 0.6.23 (commit
`32f0ac9`), with their history: the history was filtered to these paths, so `git log` and `git blame` show EMF's own
commits. EMF's issue numbers in those messages name matenm/emf-enshrouded. Only MIT parts came over:

| Here | From EMF | What it is |
|---|---|---|
| `native/plugins/emf/lua/src/lua_host/` | `src/lua_host/` | the host: script loading, reloads, the `emf.*` and `world:*` bindings |
| `native/plugins/emf/lua/src/core/`, `src/common/` | `src/core/json.*`, `manifest.*`, `src/common/perf_book.h` | the only EMF core files the host uses (mod.json and JSON parsing, the per-script time book) |
| `native/plugins/emf/lua/mod/` | `mods/lua/` | `lua_mod.cpp` (the DLL's `emf_mod_load`) and `mod.json` |
| `native/plugins/emf/lua/third_party/lua/` | `third_party/lua/` | Lua 5.4.9, MIT, with its licence |
| `native/plugins/emf/lua/third_party/doctest/` | `third_party/doctest/` | doctest 2.4.11, MIT, tests only |
| `native/plugins/emf/lua/tests/` | `tests/test_lua_*.cpp`, `lua_test_fake.h`, `test_scratch.h`, `test_main.cpp` | the host's own tests against a fake `EmfApi` |
| `native/plugins/emf/include/emf/` | `sdk/include/emf/` | `emf_api.h` (the one copy; kiln-emf builds against it too), `emf.hpp`, `keys.hpp`, `storage.hpp`, `generated/reflection.hpp`, `generated/components.hpp` |
| `docs/kiln/emf-lua-api.md` | `docs/modding/lua.md` | EMF's Lua guide |

Not moved: EMF's GPL content builder (`src/content`, `third_party/eml`), EMF.exe, EMF's loader and core, its installer,
and EMF's mods (Beastmaster, Bounty Board and the others stay in matenm/emf-enshrouded as separate mods). Tests that
need EMF's core or one of its mods stayed too.

Licence: MIT, EMF contributors ([licenses/EMF-LICENSE.txt](../../licenses/EMF-LICENSE.txt)); Lua is MIT, Lua.org,
PUC-Rio (`third_party/lua/LICENSE.txt`).

## Build

`native/plugins/emf/lua/CMakeLists.txt`, added from kiln-emf's CMakeLists:

- `emf-lua54`: Lua compiled as C++ (a Lua error is a C++ exception, so it unwinds the host's frames), with
  `src/lua_host/lua_files.h` force-included so Lua's file functions take UTF-8 paths through the wide Windows calls.
- `emf-lua-host`: the host library.
- `emf-lua`: `bin/emf-lua/lua.dll` and its `mod.json`, EMF's `lua` mod.
- `emf-lua-host-test`: `bin/emf-test/emf-lua-host-test.exe`, the doctest suite (one case reads
  [emf-lua-api.md](emf-lua-api.md) and runs its settings example as written).

The package still stages the pinned EMF 0.6.23 build (`tools/package/stage-emf-lua.py`); switching it to
`bin/emf-lua/` is a release-tooling change that has not been made.

## Checked / not checked

- **Checked:** the moved tree is exactly the intended 120 files, blob for blob, against EMF 0.6.23. `emf_api.h`:
  EMF 0.6.23's header has the same v49 declarations as Kiln's 0.6.22 copy; the one copy keeps Kiln's two
  `world_setting_set` comments (no range for mods since 0.2.0-dev.32) under a short MIT preface.
- **Checked with another toolchain:** every host source, `lua_mod.cpp` and the tests compile with clang 14 for
  x86_64-w64-mingw32 (MinGW-w64 headers and libstdc++, Kiln's defines `UNICODE`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`),
  with no warnings in the host's own sources. `lua.dll` links and exports `emf_mod_load`. The doctest suite ran under
  Wine 8 with a UTF-8 locale: 219 cases, 1488 assertions, all passed. Two libstdc++ differences needed changes in the
  check's copy only (MSVC's STL has neither problem): `std::ifstream` from a `std::wstring` went through
  `std::filesystem::path`, and `json.cpp` / `manifest.cpp` were compiled as C++17 (clang 14 with libstdc++ 12 rejects
  `json::Value`'s recursive member in C++20; gcc 12 accepts it).
- **Checked with Kiln's toolchain:** built `emf-lua`, `emf-lua-host-test`, `kiln-emf`, `emf-bundled-lua-test` and the
  `emf-*-probe` / `emf-*-test` targets with clang-cl, lld-link and xwin (C++23, `/MT`) with 0 warnings and 0 errors;
  `bin/emf-lua/lua.dll` exports `emf_mod_load`. `native/plugins/emf/lua/tests/run-wine.sh` passed under Wine (219
  cases, 1488 assertions). `native/plugins/emf/tests/run-bundled-lua.sh` with `KILN_EMF_LUA_DIR=$KILN_OUT/cmake/bin/emf-lua`
  booted the source-built `bin/emf-lua/lua.dll` inside `kiln-emf.dll` across all 14 fixtures under Wine.
- **Not checked:** any game, lab or client run of the built host.
