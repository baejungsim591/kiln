// SPDX-License-Identifier: MIT
// Host test: chat history's file format and its writer thread (chat_store.h).
#include "../chat_store.h"

#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using kui::chat_store::parse;
using kui::chat_store::Saver;
using kui::chat_store::serialize;

static kui::chat_sensitive::Names names_of(const std::string& prefix, const std::vector<std::string>& names) {
    std::vector<uint8_t> w{static_cast<uint8_t>(prefix.size())};
    w.insert(w.end(), prefix.begin(), prefix.end());
    w.push_back(static_cast<uint8_t>(names.size()));
    w.push_back(0);
    for (const auto& n : names) {
        w.push_back(static_cast<uint8_t>(n.size()));
        w.insert(w.end(), n.begin(), n.end());
    }
    kui::chat_sensitive::Names out;
    const bool ok = out.replace(w.data(), w.size());
    assert(ok);
    (void)ok;
    return out;
}

// Review 12-06 (chat-extras-fix): a history write in flight when op 9 names a command never commits a line of it. The
// writer commits (the rename) under the lock op 9 publishes under (Gate), with the lines filtered by the names current
// then; a text filtered under older names is written again, never committed.
static void sensitive_gate() {
    using kui::chat_store::Gate;
    Gate gate;
    std::mutex mu;
    std::condition_variable cv;
    bool writing = false, release = false;
    std::vector<std::string> temps, committed;
    auto* saver = new Saver([&](const std::vector<std::string>& lines) {
        gate.write(lines, [&](const std::string& text) {
            std::unique_lock lock(mu);
            writing = true;
            cv.notify_all();
            cv.wait(lock, [&] { return release; });
            temps.push_back(text);
            return true;
        }, [&] {
            committed.push_back(temps.back());
            return true;
        });
    });
    saver->request({"/home", "/setpin 1234"});
    {
        std::unique_lock lock(mu);
        cv.wait(lock, [&] { return writing; });  // the snapshot with /setpin is being written
    }
    gate.publish(names_of("/", {"setpin"}));    // op 9 names it and returns, the write still in flight
    {
        std::lock_guard lock(mu);
        release = true;
    }
    cv.notify_all();
    saver->stop();
    assert(committed.size() == 1);
    assert(parse(committed[0]) == std::vector<std::string>{"/home"});
    assert(temps.size() == 2 && temps[0].find("setpin") != std::string::npos);  // written to the temp file, never committed
    assert(gate.names().line("/setpin 1") && !gate.names().line("/home"));
    delete saver;

    // names published before the write: filtered at once, one write
    temps.clear();
    committed.clear();
    assert(gate.write({"/home", "/SetPin 9", "/\"setpin\" 1"}, [&](const std::string& text) { temps.push_back(text); return true; },
                      [&] { committed.push_back(temps.back()); return true; }));
    assert(temps.size() == 1 && committed.size() == 1 && parse(committed[0]) == std::vector<std::string>{"/home"});
    // a temp file that could not be written commits nothing
    assert(!gate.write({"/home"}, [](const std::string&) { return false; }, [] { assert(false); return true; }));
}

int main() {
    // Round trip, oldest first, UTF-8 kept.
    const std::vector<std::string> lines{"/help", "/say café", "/tp 1 2 3"};
    assert(parse(serialize(lines)) == lines);
    assert(serialize({}) == R"({"entries":[],"version":1})");
    assert(serialize({"/a"}) == R"({"entries":[{"server":null,"text":"/a"}],"version":1})");

    // Anything unexpected reads as what it holds that is usable, never throws.
    assert(parse("").empty());
    assert(parse("not json").empty());
    assert(parse("[1,2]").empty());
    assert(parse(R"({"version":2,"entries":[{"text":"/a"}]})").empty());
    assert(parse(R"({"version":"1","entries":[{"text":"/a"}]})").empty());
    assert(parse(R"({"version":1,"entries":{}})").empty());
    assert(parse(R"({"version":1,"entries":[{"text":5},"x",{"text":"/ok"},{}]})") == std::vector<std::string>{"/ok"});
    std::string big = R"({"version":1,"entries":[{"text":")" + std::string(kui::chat_store::kMaxFileBytes, 'a') + R"("}]})";
    assert(parse(big).empty());
    std::string many = R"({"version":1,"entries":[)";
    for (size_t i = 0; i < kui::chat_store::kMaxLines + 10; ++i) many += std::string(i ? "," : "") + R"({"text":"/x"})";
    many += "]}";
    assert(parse(many).size() == kui::chat_store::kMaxLines);

    // The writer: the caller never waits for a write; lists that arrive meanwhile collapse into the newest.
    std::mutex mu;
    std::condition_variable cv;
    bool release = false, writing = false;
    std::vector<std::string> written;
    auto* saver = new Saver([&](const std::string& text) {
        std::unique_lock lock(mu);
        writing = true;
        cv.notify_all();
        cv.wait(lock, [&] { return release; });
        written.push_back(text);
    });
    saver->request({"/one"});
    {
        std::unique_lock lock(mu);
        cv.wait(lock, [&] { return writing; });  // the first write is in progress and blocked
    }
    const auto t0 = std::chrono::steady_clock::now();
    saver->request({"/one", "/two"});
    saver->request({"/one", "/two", "/three"});
    assert(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(500));  // did not wait for the disk
    {
        std::lock_guard lock(mu);
        release = true;
    }
    cv.notify_all();
    saver->stop();  // writes what is pending, then joins
    assert(written.size() == 2);
    assert(parse(written[0]) == std::vector<std::string>{"/one"});
    assert(parse(written[1]) == (std::vector<std::string>{"/one", "/two", "/three"}));
    assert(saver->writes() == 2);
    saver->request({"/late"});  // after stop: ignored, no new thread
    saver->stop();
    assert(written.size() == 2);
    delete saver;

    // stop() with nothing ever requested starts no thread and returns.
    Saver idle([](const std::string&) { assert(false); });
    idle.stop();
    sensitive_gate();
    std::puts("chat_store: all checks passed");
}
