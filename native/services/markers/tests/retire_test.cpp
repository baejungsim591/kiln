// SPDX-License-Identifier: MIT
// bugs-1206 (owner-retire-p1): kiln.markers' owner-retiring observer and release_owner (markers.cpp, cut out by run.sh into
// marker_retire_under_test.h) over the real subscription list and store; the link and the anchors are stand-ins. The
// observer runs on the revoking thread and must not wait (kiln_hooks.h): a callback of the retiring owner may itself be
// waiting for that thread. Yet no callback of the owner starts after it returned, its later subscribe and bind_owner
// answer KILN_ERR_REVOKED (checked under the list's and the store's locks), and release_owner, before or after it,
// still waits for a callback that is running.
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

#include "../../owner_retire.h"
#include "check.h"
#include "events.h"
#include "store.h"

namespace kmk {
void link_release_owner(KilnOwner) {}
void anchors_release_owner(KilnOwner) {}
}  // namespace kmk

namespace {
kmk::Subscribers g_subs;
kmk::Arena g_arena;
kmk::Switches g_switches;
kmk::Store g_store(g_arena, g_switches);
}  // namespace

#include "marker_retire_under_test.h"

namespace {
using namespace std::chrono_literals;

std::vector<kmk::Note> one_change() {
    kmk::Note n;
    n.kind = kmk::Note::Change;
    return {n};
}
void KILN_CALL counted(const KilnMarkerChange*, void* user) { ++*static_cast<int*>(user); }
int seven = 0, eight = 0, eleven = 0;  // static: a subscription a broken build kept must not outlive its counter

// A callback that is inside until `open` (or the test's escape): the owner's code waiting for the revoking thread.
struct Held {
    std::mutex mu;
    std::condition_variable cv;
    bool inside = false, open = false;
    void wait_inside() {
        std::unique_lock lock(mu);
        cv.wait(lock, [&] { return inside; });
    }
    void release() {
        std::lock_guard lock(mu);
        open = true;
        cv.notify_all();
    }
};
void KILN_CALL held(const KilnMarkerChange*, void* user) {
    Held& h = *static_cast<Held*>(user);
    std::unique_lock lock(h.mu);
    h.inside = true;
    h.cv.notify_all();
    h.cv.wait(lock, [&] { return h.open; });
}
KilnStr ks(const char* s) { return KilnStr{s, std::strlen(s)}; }
}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // every line out before a sanitizer report ends the process
    kmk_test::begin();
    {
        // The reviewer's cycle: the owner's callback runs on a delivering thread and waits for work of the revoking
        // thread, which revokes the owner. The observer must return (the callback is let go only after it did).
        Held h;
        KilnHandle sub = 0;
        CHECK_EQ(g_subs.subscribe(5, &held, nullptr, nullptr, &h, &sub), KILN_OK);
        std::thread delivering([] { g_subs.dispatch(&one_change); });
        h.wait_inside();
        auto observer = std::async(std::launch::async, [] { owner_retiring(5, nullptr); });
        const bool returned = observer.wait_for(2s) == std::future_status::ready;
        h.release();  // the callback goes on once the observer returned (or, when it did not, to end the test)
        delivering.join();
        observer.get();
        CHECK(returned);
        if (!returned) std::printf("  the observer waited for the retiring owner's running callback\n");
    }
    kmk_test::end("the owner-retiring observer returns while the owner's callback waits for the revoking thread");

    kmk_test::begin();
    {
        KilnHandle a = 0, b = 0, again = 0;
        CHECK_EQ(g_store.bind(7, ks("mod.seven")), KILN_OK);
        CHECK_EQ(g_subs.subscribe(7, &counted, nullptr, nullptr, &seven, &a), KILN_OK);
        CHECK_EQ(g_subs.subscribe(8, &counted, nullptr, nullptr, &eight, &b), KILN_OK);
        owner_retiring(7, nullptr);
        g_subs.dispatch(&one_change);
        CHECK_EQ(seven, 0);
        CHECK_EQ(eight, 1);
        // the final revoked checks are the list's and the store's own, under their locks
        CHECK_EQ(g_subs.subscribe(7, &counted, nullptr, nullptr, &seven, &again), KILN_ERR_REVOKED);
        CHECK_EQ(g_store.bind(7, ks("mod.seven")), KILN_ERR_REVOKED);
        CHECK_EQ(g_subs.subscribe(5, &counted, nullptr, nullptr, &seven, &again), KILN_ERR_REVOKED);
        CHECK_EQ(g_subs.unsubscribe(a), KILN_ERR_NOT_FOUND);
        CHECK_EQ(g_store.bind(8, ks("mod.seven")), KILN_OK);  // its namespace is free again
        CHECK_EQ(g_subs.unsubscribe(b), KILN_OK);
    }
    kmk_test::end("a retired owner's callbacks start no more; its subscribe and bind_owner are refused under their locks");

    kmk_test::begin();
    {
        // observer, then Kiln.Markers' release_owner: the observer does not wait; release_owner still does
        Held h;
        KilnHandle sub = 0;
        CHECK_EQ(g_subs.subscribe(10, &held, nullptr, nullptr, &h, &sub), KILN_OK);
        std::thread delivering([] { g_subs.dispatch(&one_change); });
        h.wait_inside();
        auto observer = std::async(std::launch::async, [] { owner_retiring(10, nullptr); });
        const bool returned = observer.wait_for(2s) == std::future_status::ready;
        CHECK(returned);
        auto release = std::async(std::launch::async, [] { return t_release_owner(10); });
        const bool waited = release.wait_for(50ms) == std::future_status::timeout;
        h.release();
        delivering.join();
        observer.get();
        CHECK(waited);
        CHECK_EQ(release.get(), KILN_OK);
        CHECK_EQ(t_release_owner(10), KILN_OK);  // again: nothing left, nothing waits
        // release_owner, then the observer: the same end
        KilnHandle c = 0, again = 0;
        CHECK_EQ(g_subs.subscribe(11, &counted, nullptr, nullptr, &eleven, &c), KILN_OK);
        CHECK_EQ(t_release_owner(11), KILN_OK);
        owner_retiring(11, nullptr);
        g_subs.dispatch(&one_change);
        CHECK_EQ(eleven, 0);
        CHECK_EQ(g_subs.subscribe(11, &counted, nullptr, nullptr, &eleven, &again), KILN_ERR_REVOKED);
        CHECK_EQ(g_subs.count(), 0u);
    }
    kmk_test::end("release_owner after the observer still waits for a running callback; either order is idempotent");
    kmk_test::begin();
    {
        int late = 0;
        for (int trial = 0; trial < 200; ++trial) {
            kmk::Subscribers subs;
            Held h;
            KilnHandle sub = 0;
            CHECK_EQ(subs.subscribe(20, &held, nullptr, nullptr, &h, &sub), KILN_OK);
            for (int i = 0; i < 128; ++i)
                CHECK_EQ(subs.subscribe(20, &counted, nullptr, nullptr, &late, &sub), KILN_OK);
            std::thread delivering([&] { subs.dispatch(&one_change); });
            h.wait_inside();
            std::thread releasing([&] { subs.remove_owner(20); });
            // The explicit release has detached the list and is draining the first callback.
            while (subs.count() != 0) std::this_thread::yield();
            subs.close_owner(20);
            h.release();
            delivering.join();
            releasing.join();
        }
        CHECK_EQ(late, 0);
        std::printf("  overlapping release/revoke: %d late callback starts (expected 0)\n", late);
    }
    kmk_test::end("a revoke closes every callback while explicit release_owner is already draining");
    return kmk_test::finish("retire_test");
}
