// SPDX-License-Identifier: MIT
// The fog shader patcher as a command, for the tests that run it over files (fog_patch_game_test.py: every module of the
// installed game; fog_patch_gpu.py: the module and a fixture, patched, on a GPU). Not part of Kiln.
//   fog_patch_cli [--out DIR] [--list FILE] MODULE.spv...
// One line per module on stdout: <path> TAB <verdict> TAB <sites> TAB <set> TAB <binding> TAB <why>. With --out, a patched
// module is written to DIR/<its file name>. --list reads more module paths, one per line. Exit 0 when every file could be
// read, 2 on a usage or read error.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../fog_patch.h"

int main(int argc, char** argv) {
    std::string out_dir;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--out") && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (!std::strcmp(argv[i], "--list") && i + 1 < argc) {
            std::ifstream list(argv[++i]);
            if (!list) {
                std::fprintf(stderr, "cannot read list %s\n", argv[i]);
                return 2;
            }
            for (std::string line; std::getline(list, line);)
                if (!line.empty()) files.push_back(line);
        } else {
            files.push_back(argv[i]);
        }
    }
    if (files.empty()) {
        std::fprintf(stderr, "usage: fog_patch_cli [--out DIR] [--list FILE] MODULE.spv...\n");
        return 2;
    }
    int status = 0;
    for (const std::string& path : files) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            std::fprintf(stderr, "cannot read %s\n", path.c_str());
            status = 2;
            continue;
        }
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<uint32_t> words(bytes.size() / 4);
        if (!words.empty()) std::memcpy(words.data(), bytes.data(), words.size() * 4);
        kui::fog::Info info;
        std::vector<uint32_t> patched;
        const bool whole = bytes.size() % 4 == 0;
        const auto verdict = whole ? kui::fog::patch(words.data(), words.size(), &patched, &info) : kui::fog::Verdict::not_candidate;
        const auto id = [](uint32_t v) { return v == UINT32_MAX ? std::string("-") : std::to_string(v); };
        std::printf("%s\t%s\t%u\t%s\t%s\t%s\n", path.c_str(), kui::fog::verdict_name(verdict), info.sites, id(info.set).c_str(),
                    id(info.binding).c_str(), info.why);
        if (verdict == kui::fog::Verdict::patched && !out_dir.empty()) {
            const size_t slash = path.find_last_of('/');
            std::ofstream out(out_dir + "/" + (slash == std::string::npos ? path : path.substr(slash + 1)), std::ios::binary);
            out.write(reinterpret_cast<const char*>(patched.data()), std::streamsize(patched.size() * 4));
            if (!out) {
                std::fprintf(stderr, "cannot write the patched %s\n", path.c_str());
                status = 2;
            }
        }
    }
    return status;
}
