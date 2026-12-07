#include <initializer_list>
#include "../overlay_mode.h"
#include "../overlay_setting.h"
#include "../chat_setting.h"
#include <cassert>
#include <cstdio>
using namespace kui;
int main() {
    unsigned count = 0;
    for (bool disabled : {false, true}) for (bool guard : {false, true})
    for (bool sl : {false, true}) for (int env : {-1, 0, 1}) for (int setting : {-1, 0, 1}) {
        const int override = env == -1 ? setting : env;
        const auto expected = disabled ? OverlayMode::disabled : override == 1 ? OverlayMode::on :
            override == 0 || guard || sl ? OverlayMode::drawing_off : OverlayMode::on;
        ++count;
        assert(choose_overlay_mode(disabled, guard, sl, env, setting) == expected);
    }
    // kiln.json "ui": {"overlay": "off"} (overlay_setting.h): the setting choose_overlay_mode gets
    unsigned settings = 0;
    auto setting = [&](const char* text, int want) { ++settings; assert(overlay_setting(text) == want); };
    setting(R"({"ui": {"overlay": "off"}})", 0);
    setting("// the player's kiln.json\n{\"policy\": \"verified-only\", /* Kiln's look */ \"ui\": {\"look\": \"game\", \"overlay\": \"off\"}}", 0);
    setting(R"({"ui": {"overlay": "auto"}})", -1);
    // (0.2.0-dev.31.25, Soligna) "on": the same as KILN_UI_OVERLAY=1, for Windows players (Steam's launch options cannot
    // set the variable there): the drawing on next to NVIDIA Streamline, OptiScaler and a guarded or locked crash guard
    setting(R"({"ui": {"overlay": "on"}})", 1);
    setting("// the player's kiln.json\n{\"ui\": {/* frame generation */ \"overlay\": \"on\", \"look\": \"game\"}}", 1);
    setting(R"({"ui": {"overlay": "ON"}})", -1);  // the values are exact, as "off" is
    setting(R"({"ui": {"overlay": true}})", -1);
    setting(R"({"ui": {"overlay": 1}})", -1);
    setting(R"({"overlay": "on"})", -1);  // top level: not the ui section
    setting(R"({"ui": {"overlay": "OFF"}})", -1);
    setting(R"({"ui": {"overlay": false}})", -1);
    setting(R"({"ui": {"chatHistory": true}})", -1);
    setting(R"({"overlay": "off"})", -1);  // top level: not the ui section
    setting(R"({"ui": "off"})", -1);
    setting(R"({"ui": {"overlay": "off"})", -1);  // broken file: Kiln decides
    setting("", -1);
    setting("[]", -1);
    // the setting off, KILN_UI_OVERLAY unset: drawing off; KILN_UI_OVERLAY wins either way
    assert(choose_overlay_mode(false, false, false, -1, overlay_setting(R"({"ui": {"overlay": "off"}})")) == OverlayMode::drawing_off);
    assert(choose_overlay_mode(false, false, false, 1, 0) == OverlayMode::on);
    assert(choose_overlay_mode(false, false, false, -1, overlay_setting(R"({"ui": {"overlay": "auto"}})")) == OverlayMode::on);
    // the setting "on", KILN_UI_OVERLAY unset: drawing on next to Streamline (or OptiScaler) and a guarded start, as with
    // KILN_UI_OVERLAY=1; KILN_UI_OVERLAY=0 still wins over it, and KILN_UI_DISABLE=1 over both
    const int on = overlay_setting(R"({"ui": {"overlay": "on"}})");
    for (bool guard : {false, true}) for (bool sl : {false, true}) {
        assert(choose_overlay_mode(false, guard, sl, -1, on) == choose_overlay_mode(false, guard, sl, 1, -1));
        assert(choose_overlay_mode(false, guard, sl, -1, on) == OverlayMode::on);
        assert(choose_overlay_mode(false, guard, sl, 0, on) == OverlayMode::drawing_off);
        assert(choose_overlay_mode(true, guard, sl, -1, on) == OverlayMode::disabled);
    }
    // kiln.json "ui": {"chatHistory": ..., "chatCompletion": ...} (chat_setting.h): history off and completion on by
    // default (0.2.0-dev.29.22), each only switched by its own boolean
    unsigned chats = 0;
    auto chat = [&](const char* text, bool history, bool completion) {
        ++chats;
        assert(chat_setting(text, "chatHistory", false) == history);
        assert(chat_setting(text, "chatCompletion", true) == completion);
    };
    chat("", false, true);  // no kiln.json
    chat("{}", false, true);
    chat(R"({"ui": {"look": "game"}})", false, true);
    chat(R"({"ui": {"chatHistory": true}})", true, true);
    chat(R"({"ui": {"chatCompletion": false}})", false, false);
    chat("// the player's kiln.json\n{\"ui\": {/* off */ \"chatCompletion\": false, \"chatHistory\": true}}", true, false);
    chat(R"({"ui": {"chatCompletion": true, "chatHistory": false}})", false, true);
    chat(R"({"ui": {"chatCompletion": "off", "chatHistory": 1}})", false, true);  // not booleans: the defaults
    chat(R"({"chatCompletion": false})", false, true);  // top level: not the ui section
    chat(R"({"ui": {"chatCompletion": false})", false, true);  // broken file: the defaults
    // "ui": {"chatLogLines": N} (chat_log.cpp): an integer, else the default (the store clamps it to 200-10000)
    assert(chat_setting_number(R"({"ui": {"chatLogLines": 5000}})", "chatLogLines", 2000) == 5000);
    assert(chat_setting_number(R"({"ui": {"chatLogLines": 50}})", "chatLogLines", 2000) == 50);
    assert(chat_setting_number(R"({"ui": {"chatLogLines": "5000"}})", "chatLogLines", 2000) == 2000);
    assert(chat_setting_number(R"({"ui": {"chatLogLines": 2.5}})", "chatLogLines", 2000) == 2000);
    assert(chat_setting_number(R"({"chatLogLines": 5000})", "chatLogLines", 2000) == 2000);
    assert(chat_setting_number("", "chatLogLines", 2000) == 2000);
    assert(chat_setting_number(R"({"ui": {"chatLogLines": 5000})", "chatLogLines", 2000) == 2000);
    // "ui": {"chatClicks": false} / {"chatLog": false} (chat_click.cpp, chat_log.cpp): on by default
    assert(chat_setting(R"({"ui": {"chatClicks": false}})", "chatClicks", true) == false);
    assert(chat_setting(R"({"ui": {}})", "chatLog", true) == true);
    // "ui": {"overlayMemoryCheck": false} (vk.cpp overlay_budget): the graphics-memory check on by default; KILN_UI_MEMORY_CHECK
    // (0 or 1, chat_env_switch's answer: -1 unset) wins over kiln.json either way (setting_with_env, as fogPatch)
    unsigned memory = 0;
    auto check_on = [&](int env, const char* text) {
        ++memory;
        return setting_with_env(env, chat_setting(text, "overlayMemoryCheck", true));
    };
    assert(check_on(-1, "") && check_on(-1, "{}") && check_on(-1, R"({"ui": {}})"));  // no file, section or key: on
    assert(!check_on(-1, R"({"ui": {"overlayMemoryCheck": false}})"));
    assert(!check_on(-1, "// the player's kiln.json\n{\"ui\": {/* 4 GB card */ \"overlayMemoryCheck\": false}}"));
    assert(check_on(-1, R"({"ui": {"overlayMemoryCheck": true}})"));
    assert(check_on(-1, R"({"ui": {"overlayMemoryCheck": "false"}})"));  // not a boolean: the default
    assert(check_on(-1, R"({"ui": {"overlayMemoryCheck": 0}})"));
    assert(check_on(-1, R"({"overlayMemoryCheck": false})"));  // top level: not the ui section
    assert(check_on(-1, R"({"ui": {"overlayMemoryCheck": false})"));  // broken file: the default
    assert(!check_on(0, "") && !check_on(0, R"({"ui": {"overlayMemoryCheck": true}})") && !check_on(0, R"({"ui": {"overlayMemoryCheck": false}})"));
    assert(check_on(1, R"({"ui": {"overlayMemoryCheck": false}})") && check_on(1, "") && check_on(1, R"({"ui": {"overlayMemoryCheck": true}})"));
    std::printf("overlay_mode: %u combinations passed, %u kiln.json settings, %u chat settings, %u memory-check settings\n", count, settings, chats, memory);
}
