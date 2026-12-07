# SPDX-License-Identifier: MIT
# kiln-greeneye.dll: loads unmodified Greeneye Loader mods (GreeneyeHost API 2) on Kiln. Deployed to <game>/kiln/plugins/.
# include/greeneye/*.h are Greeneye Loader's own headers and src/hot.cpp is ported from it (MIT, Greeneye0;
# licenses/GreeneyeLoader-LICENSE.txt).
kiln_plugin(greeneye
    src/plugin.cpp
    src/hot.cpp)
target_include_directories(kiln-greeneye PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")

# Production safe points and leases under Wine; the portable bridge/queue sanitizer tests are tests/run.sh.
add_executable(greeneye-retire-test EXCLUDE_FROM_ALL tests/retire_test.cpp)
target_include_directories(greeneye-retire-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/core/abi" "${CMAKE_SOURCE_DIR}/third_party")

# Greeneye's hooks in kiln.hooks' chain: hot.cpp (the production hook owner) against the real registry engine under Wine, no
# game: tests/chain.sh. Output: bin/greeneye-tests/.
add_executable(greeneye-chain-test EXCLUDE_FROM_ALL tests/chain_test.cpp
    ../../core/src/services/hooks_chain.cpp
    ../../core/src/services/hooks_chain_asm.cpp
    ../../core/src/services/hooks_seh.cpp)
target_include_directories(greeneye-chain-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/core/abi" "${CMAKE_SOURCE_DIR}/core/src" "${CMAKE_SOURCE_DIR}/third_party" "${KILN_GENERATED_DIR}")
target_link_libraries(greeneye-chain-test PRIVATE kiln-safetyhook)
set_target_properties(greeneye-chain-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/greeneye-tests")
