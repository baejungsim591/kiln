#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the production history writer's cleanup, with fault-injected Windows file calls."""
import os
from pathlib import Path
import subprocess

here = Path(__file__).resolve().parent
out = Path(os.environ['KILN_OUT']) / 'chat-history-write'
out.mkdir(parents=True, exist_ok=True)
source = (here.parent / 'chat_input_probe.cpp').read_text()
start = source.index('void write_history_file(')
writer = source[start:source.index('\n}', start) + 2]
code = r'''
#include <atomic>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <new>
#include "chat_store.h"
using namespace kui;
std::filesystem::path g_history_file;
chat_store::Gate g_history_gate;
constexpr int MOVEFILE_REPLACE_EXISTING = 1, MOVEFILE_WRITE_THROUGH = 2, KILN_LOG_WARN = 1;
int mode = 0;
void logf(int, const char*) {}
int MoveFileExW(const char* from, const char* to, int) {
    if (mode == 1) return 0;
    if (mode == 2) throw std::bad_alloc(); // a failure after temp creation must take the cleanup path too
    std::filesystem::rename(from, to);
    return 1;
}
void DeleteFileW(const char* path) { std::filesystem::remove(path); }
'''
code += writer + r'''
int main(int argc, char** argv) {
    assert(argc == 2);
    g_history_file = std::filesystem::path(argv[1]) / "history.json";
    const auto temp = std::filesystem::path(g_history_file.wstring() + L".tmp");
    for (mode = 0; mode < 3; ++mode) {
        { std::ofstream old(g_history_file); old << "previous"; }
        write_history_file({"/setpin 1234", "/home"});
        assert(!std::filesystem::exists(temp));
        std::ifstream saved(g_history_file);
        const std::string text((std::istreambuf_iterator<char>(saved)), {});
        if (mode) assert(text == "previous");
        else assert(chat_store::parse(text) == (std::vector<std::string>{"/setpin 1234", "/home"}));
    }
    std::filesystem::remove(g_history_file);
    std::puts("chat_history_write: 3 cleanup scenarios passed");
}
'''
cpp, exe = out / 'test.cpp', out / 'test'
cpp.write_text(code)
subprocess.run(['g++', '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-pthread',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                '-I' + str(here.parent), '-I' + str(here.parents[2] / 'third_party'),
                str(cpp), '-o', str(exe)], check=True)
subprocess.run([str(exe), str(out)], check=True)
