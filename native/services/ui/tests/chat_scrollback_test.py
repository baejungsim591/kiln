#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the production scrollback IO/edit/key bodies and draw predicate without Windows or a game.

Like chat_pad_dispatch_test.py, only platform calls are stand-ins. Outputs stay in KILN_OUT.
"""
import os
from pathlib import Path
import subprocess

here = Path(__file__).resolve().parent
out = Path(os.environ['KILN_OUT']) / 'ui-chat-scrollback-test'
out.mkdir(parents=True, exist_ok=True)
source = (here.parent / 'chat_input_probe.cpp').read_text()


def function(signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]


def record(name):
    start = source.index('struct ' + name + ' {')
    return source[start:source.index('\n};', start) + 3]


code = r'''
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include "services/kiln_ui.h"
#include "chat_keys.h"
#include "chat_completion_text.h"
using namespace kui;
constexpr uint32_t VK_TAB = 9, VK_UP = 0x26, VK_DOWN = 0x28, VK_CONTROL = 0x11, VK_SHIFT = 0x10, VK_MENU = 0x12;
int GetKeyState(uint32_t) { return 0; }
void logf(int, const char*, ...) {}
void completion_edit_log(const char*, uint32_t, uint32_t = 0, uint32_t = 0) {}
void completion_action(chat_keys::Action) {}
std::atomic<bool> g_completion_on{true}, g_history_on{true}, g_search_on{true}, g_diagnose_on{false}, g_pad_on{true};
std::atomic<bool> g_manual_text_edit{false}, g_ime_composing{false}, g_window_blurred{false}, g_trace_on{false};
std::atomic<unsigned> g_key_log_count{0};
chat_keys::Router g_keys;
struct { void edited() {} } g_history;
std::string g_last_applied;
bool g_set_text_pending = false;
struct { uintptr_t edit = 0, cursor = 0; } L;
uint32_t native_cursor = 0;
bool native_editing = true;
void* game_state(void* p) { return p; }
bool editing(void*) { return native_editing; }
bool game_read(const void*, uint32_t* cursor) { *cursor = native_cursor; return true; }
std::string applied;
bool game_set_text(void*, const char* p, size_t n) { applied.assign(p, n); return true; }
'''
code += record('CompletionSnapshot') + '\n' + record('PendingEdit') + '\n'
code += r'''
std::mutex g_completion_mu;
CompletionSnapshot g_completion_snapshot;
std::deque<chat_keys::Action> g_completion_actions;
PendingEdit g_pending_edit;
bool g_pending_valid = false;
'''
for signature in ('uint32_t codepoints(', 'bool safe_line(', 'void completion_before(',
                  'KilnResult chat_completion_io(', 'bool on_text(', 'bool on_key(', 'void on_ime('):
    code += function(signature) + '\n'
code += function('void invalidate_completion_snapshot(') + '\n'
if 'void chat_input_log_reset() {' in source:
    code += function('void chat_input_log_reset(') + '\n'
log_source = (here.parent / 'chat_log.cpp').read_text()
start = log_source.index('void chat_log_session(')
code += 'std::atomic<bool> g_on{true}; std::mutex g_mu; struct { uint32_t at = 0; uint32_t link() const { return at; } void session(uint32_t n) { at = n; } } g_store;\n'
code += log_source[start:log_source.index('\n}', start) + 2] + '\n'
start = source.index('const bool visible = active && snap.focused')
code += 'bool wants_chat_frame(bool active, const CompletionSnapshot& snap) {\n'
code += source[start:source.index(';', start) + 1] + '\nreturn visible;\n}\n'
code += r'''
void reset(uint32_t cursor = 5) {
    g_keys.focus(false);
    g_keys.focus(true);
    g_keys.log_key(0x21, 0);
    g_completion_snapshot = CompletionSnapshot{true, 1, 7, cursor, "draft", {}, {}, true};
    native_cursor = cursor;
    g_manual_text_edit = g_ime_composing = g_window_blurred = false;
    g_pending_valid = false;
    applied.clear();
}
KilnResult put(std::string expected = "draft", std::string replacement = "chosen", uint32_t field = 1, uint32_t revision = 7) {
    KilnUiChatCompletion io{};
    io.size = sizeof io; io.operation = 9; io.field = field; io.revision = revision;
    io.text_len = static_cast<uint32_t>(expected.size()); io.replacement_len = static_cast<uint32_t>(replacement.size());
    assert(expected.size() <= sizeof io.text && replacement.size() <= sizeof io.replacement);
    std::memcpy(io.text, expected.data(), expected.size());
    std::memcpy(io.replacement, replacement.data(), replacement.size());
    return chat_completion_io(&io);
}
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string test = argv[1];
    reset();
    if (test == "demand") {
        assert(wants_chat_frame(true, g_completion_snapshot)); // ordinary draft, panel's binding enabled
        g_completion_snapshot.text.clear();
        assert(wants_chat_frame(true, g_completion_snapshot)); // empty draft too
        g_keys.log_key(0, 0);
        assert(!wants_chat_frame(true, g_completion_snapshot));
        g_keys.log_key(0x21, 0);
        assert(!wants_chat_frame(false, g_completion_snapshot));
        g_completion_snapshot.has_rect = false;
        assert(!wants_chat_frame(true, g_completion_snapshot));
    } else if (test == "cursor") {
        reset(2);
        assert(put() == KILN_OK);
        completion_before(&native_cursor, true);
        assert(applied == "chosen"); // op 9 replaces the whole draft, not just an end-of-command completion
    } else if (test == "swallowed-edit") {
        assert(on_key(0x21, 0, true, false, 0));
        assert(on_key(0x08, 0, true, false, 0)); // Backspace edits the panel search, not the field
        assert(!g_manual_text_edit.load());
        assert(put() == KILN_OK);
        completion_before(&native_cursor, true);
        assert(applied == "chosen");
    } else if (test == "lost-snapshot") {
        assert(on_key(0x21, 0, true, false, 0));
        g_completion_snapshot.has_rect = false; // the field still has focus, but the panel cannot be placed or edited
        KilnUiChatCompletion io{};
        io.size = sizeof io; io.operation = 7;
        assert(chat_completion_io(&io) == KILN_OK);
        assert(io.focused == 0 && io.list_open == 0 && io.action == 0);
        assert(!g_keys.log_open());
        assert(!on_key('A', 0, true, false, 0));
    } else if (test == "ime-release") {
        assert(on_key(0x21, 0, true, false, 0));
        on_ime(true);
        assert(!g_keys.log_open());
        assert(!on_key(0x21, 0, false, false, 0)); // release during composition must clear the binding latch
        on_ime(false);
        assert(on_key(0x21, 0, true, false, 0));
        assert(g_keys.log_open());
        g_keys.focus(false);
        assert(!on_key(0x21, 0, true, false, 0)); // binding enabled, but the game keeps PageUp outside chat
    } else if (test == "ime-character") {
        g_keys.log_key('L', 0);
        assert(on_key('L', 0, true, false, 0));
        on_ime(true);
        assert(!on_text(0x4f60)); // the IME's committed text is the field's, not the old binding's WM_CHAR
    } else if (test == "session") {
        assert(on_key(0x21, 0, true, false, 0));
        assert(put() == KILN_OK);
        chat_log_session(2);
        assert(!g_keys.log_open());
        chat_keys::Action action{};
        assert(!g_keys.take_log(action));
        assert(!g_pending_valid);
        assert(!g_completion_snapshot.focused);
        completion_before(&native_cursor, true);
        assert(applied.empty());
    } else if (test == "safety") {
        assert(put("other") == KILN_ERR_UNAVAILABLE);
        assert(put("draft", "chosen", 2) == KILN_ERR_UNAVAILABLE);
        assert(put("draft", "chosen", 1, 6) == KILN_ERR_UNAVAILABLE);
        for (const std::string& s : {std::string(""), std::string("bad\nline"), std::string("bad\rline"),
                                   std::string("bad\tline"), std::string("\xc0\x80", 2), std::string(257, 'x')})
            assert(put("draft", s) == KILN_ERR_INVALID_ARGUMENT);
        for (int reason = 0; reason < 6; ++reason) {
            reset();
            assert(put() == KILN_OK);
            if (reason == 0) ++g_completion_snapshot.revision;
            if (reason == 1) g_manual_text_edit = true;
            if (reason == 2) g_ime_composing = true;
            if (reason == 3) g_window_blurred = true;
            if (reason == 4) native_cursor = 2;
            if (reason == 5) g_completion_snapshot.focused = false;
            completion_before(&native_cursor, true);
            assert(applied.empty());
        }
        reset();
        assert(put() == KILN_OK);
        completion_before(&native_cursor, true);
        assert(applied == "chosen");
    } else assert(false);
    std::printf("chat_scrollback: %s passed\n", test.c_str());
}
'''
cpp = out / 'chat_scrollback_test.cpp'
cpp.write_text(code)
exe = out / 'chat_scrollback_test'
subprocess.run(['g++', '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-pthread',
                '-I' + str(here.parent), '-I' + str(here.parents[2] / 'core' / 'abi'),
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all', str(cpp), '-o', str(exe)], check=True)
failed = []
for case in ('demand', 'cursor', 'swallowed-edit', 'safety', 'session', 'ime-release', 'ime-character', 'lost-snapshot'):
    if subprocess.run([str(exe), case]).returncode:
        failed.append(case)
assert not failed, f'failed: {failed}'
