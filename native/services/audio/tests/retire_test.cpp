// SPDX-License-Identifier: MIT
// kiln.audio's owner-retiring observer (bugs-1206, review-owner-retire-p2), on the real audio.cpp with the game layer
// (game.cpp) stubbed. The drains hold g_mu while they call the game (SoundStart, VoiceoverRequest, ...), so the observer,
// which runs on the revoking thread, must not take it: it returns while a drain is inside a game call, the next drain
// stops the revoked owner's sounds with the 50 ms unload fade, and the owner's later plays are refused.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

#include "../audio.cpp"

namespace kau {
VoLayout VL;
Have H;
std::atomic<uintptr_t> g_sys{0};
std::atomic<uint32_t> g_scenes[KILN_AUDIO_SCENES];
std::atomic<uint32_t> g_listeners[KILN_AUDIO_SCENES];
std::atomic<bool> g_scenes_ok{false};
std::atomic<uint32_t> g_main_thread{0};
ProbeThread g_probe_threads[kProbeThreads];
std::atomic<uint64_t> g_probe_calls{0}, g_probe_off_main{0};
std::atomic<uint64_t> g_probe_first_ms{0};
void alog(int, const char*, ...) {}
int64_t m_to_fixed(double m) { return static_cast<int64_t>(m * 4294967296.0); }
double fixed_to_m(int64_t v) { return static_cast<double>(v) / 4294967296.0; }
uint64_t now_ms() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch()).count());
}
bool game_init() { return true; }

// The game: SoundStart hands out instances; a test can make it block (a game call that takes a while, g_mu held).
std::mutex t_mu;
std::condition_variable t_cv;
bool t_block = false, t_inside = false, t_release = false;
uint32_t t_next_instance = 1;
std::vector<std::pair<uint32_t, int64_t>> t_stops;  // instance, fade
std::vector<uint32_t> t_vo_requests;
uint32_t t_instance_of[256];  // cue[0] -> its instance
bool g_sound_start(uint32_t, const uint8_t guid[16], const PlayParams*, uint32_t* out) {
    std::unique_lock lk(t_mu);
    if (t_block) {
        t_inside = true;
        t_cv.notify_all();
        t_cv.wait_for(lk, std::chrono::seconds(2), [] { return t_release; });
        t_block = false;
    }
    *out = t_instance_of[guid[0]] = t_next_instance++;
    return true;
}
bool g_sound_stop(uint32_t instance, int64_t fade_ns) {
    std::lock_guard lk(t_mu);
    t_stops.emplace_back(instance, fade_ns);
    return true;
}
bool g_sound_set_volume(uint32_t, float, int64_t) { return true; }
bool g_sound_set_position(uint32_t, const int64_t[3]) { return true; }
bool g_sound_is_playing(uint32_t, bool* out) { return *out = true, true; }
bool g_entity_position(uintptr_t, KilnEntity, KilnVec3*) { return false; }
bool g_vo_request(uintptr_t, const uint8_t guid[16], KilnEntity) {
    t_vo_requests.push_back(guid[0]);
    return true;
}
bool g_vo_set_position(uintptr_t, const int64_t[3]) { return true; }
bool g_lore_push(uintptr_t, const uint8_t[16], uint32_t, uint32_t) { return true; }
bool g_read(uintptr_t, void*, size_t) { return false; }
}  // namespace kau

namespace {
int g_pass = 0, g_fail = 0;
void check(bool ok, const char* what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("FAIL %s\n", what);
    }
}
KilnSound play(KilnOwner owner, uint8_t cue) {
    KilnAudioPlay p{};
    p.size = sizeof p;
    p.cue[0] = cue;
    p.scene = KILN_AUDIO_SCENE_UI;
    p.volume = 1.f;
    return kau::api_play(owner, &p);
}
bool stopped_with(uint32_t instance, int64_t fade) {
    std::lock_guard lk(kau::t_mu);
    for (const auto& [i, f] : kau::t_stops)
        if (i == instance && f == fade) return true;
    return false;
}
}  // namespace

int main() {
    using namespace kau;
    constexpr KilnOwner kGone = 7, kOther = 8;
    g_scenes_ok = true;
    g_sys = 0x1000;
    for (int i = 0; i < KILN_AUDIO_SCENES; ++i) g_scenes[i] = static_cast<uint32_t>(i + 1);
    H.voiceover = true;

    const KilnSound a = play(kGone, 1), b = play(kOther, 2);
    on_ui_frame(0, nullptr);  // a drain: both start
    check(api_state(a) == KILN_SOUND_PLAYING && api_state(b) == KILN_SOUND_PLAYING, "both sounds play");
    const uint8_t line[16] = {9};
    const KilnSound vo = api_voiceover_play(kGone, line, 0, nullptr);  // waits for the voice-over manager's update
    check(vo != 0, "the voice-over line is queued");

    // The next drain is inside SoundStart (g_mu held) when the core revokes kGone on another thread.
    const KilnSound c = play(kOther, 3);
    {
        std::lock_guard lk(t_mu);
        t_block = true;
    }
    std::thread main_thread([] { on_ui_frame(0, nullptr); });
    {
        std::unique_lock lk(t_mu);
        t_cv.wait(lk, [] { return t_inside; });
    }
    auto observer = std::async(std::launch::async, [] { owner_retiring(kGone, nullptr); });
    const bool returned = observer.wait_for(std::chrono::milliseconds(200)) == std::future_status::ready;
    check(returned, "the observer returns while a drain is inside a game call (it never waits for g_mu)");
    {
        std::lock_guard lk(t_mu);
        t_release = true;
    }
    t_cv.notify_all();
    main_thread.join();
    observer.wait();

    check(play(kGone, 4) == 0, "the revoked owner's later play is refused");
    check(api_voiceover_play(kGone, line, 0, nullptr) == 0, "the revoked owner's later voice-over line is refused");
    on_ui_frame(0, nullptr);  // the next drain applies the stop
    check(api_state(a) == KILN_SOUND_STOPPED, "the revoked owner's sound is stopped");
    check(stopped_with(t_instance_of[1], 50'000'000), "with the 50 ms unload fade");
    check(api_state(b) == KILN_SOUND_PLAYING && api_state(c) == KILN_SOUND_PLAYING, "the other owner's sounds play on");
    on_vo_update_pre(0x5000);  // the manager's update
    check(api_state(vo) == KILN_SOUND_STOPPED && t_vo_requests.empty(), "its queued voice-over line ends unrequested");
    check(play(kOther, 5) != 0, "the other owner still plays");

    std::printf("audio retire_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
