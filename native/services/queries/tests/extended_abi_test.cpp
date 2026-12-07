// SPDX-License-Identifier: MIT
#include <cstdio>
#include "services/kiln_queries.h"
int main() {
    int failed = 0;
    if (sizeof(KilnQueriesApi) < offsetof(KilnQueriesApi, path_poll_ex) + sizeof(KilnQueriesApi::path_poll_ex)) {
        std::puts("FAIL: native path submit_ex / poll_ex slots are absent"); ++failed;
    }
    if (offsetof(KilnQueriesApi,path_submit_ex)!=104 || offsetof(KilnQueriesApi,path_poll_ex)!=112) {
        std::puts("FAIL: extended path slots were not appended after the old table"); ++failed;
    }
    if (offsetof(KilnQueriesApi, door_bind) != 120 || offsetof(KilnQueriesApi, door_state) != 128 ||
        offsetof(KilnQueriesApi, door_set) != 136 || offsetof(KilnQueriesApi, door_lock) != 144 ||
        offsetof(KilnQueriesApi, door_release_owner) != 152) {
        std::puts("FAIL: door slots were not appended after extended paths"); ++failed;
    }
    if (offsetof(KilnQueriesApi, playable_bounds) != 160 || offsetof(KilnQueriesApi, shroud_sample) != 168 ||
        sizeof(KilnQueriesApi) != 176) {
        std::puts("FAIL: the G2 slots (playable_bounds, shroud_sample) were not appended after the doors"); ++failed;
    }
    std::printf("extended_abi_test: 4 checks, %d failures\n", failed);
    return failed ? 1 : 0;
}
