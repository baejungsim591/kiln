// SPDX-License-Identifier: MIT
#pragma once
#include <chrono>
#include <filesystem>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace kemf::ini_io {
// Shared with EmfIni.Write: a persistent <ini>.lock sidecar, never deleted (deleting it would split the lock).
// Hold it across the complete read/edit/rename, not just the rename. Disk threads only; bounded contention wait.
class Lock {
#ifdef _WIN32
    HANDLE file_ = INVALID_HANDLE_VALUE;
#else
    int file_ = -1;
#endif
public:
    explicit Lock(std::filesystem::path ini) {
        std::error_code ec;
        std::filesystem::create_directories(ini.parent_path(), ec);
        if (ec) return;
        ini += ".lock";
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        for (;;) {
#ifdef _WIN32
            file_ = CreateFileW(ini.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file_ != INVALID_HANDLE_VALUE) return;
            const auto error = GetLastError();
            if (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION) return;
#else
            file_ = open(ini.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (file_ < 0) return;
            if (flock(file_, LOCK_EX | LOCK_NB) == 0) return;
            const int error = errno;
            close(file_);
            file_ = -1;
            if (error != EWOULDBLOCK && error != EAGAIN && error != EINTR) return;
#endif
            if (std::chrono::steady_clock::now() >= until) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    explicit operator bool() const {
#ifdef _WIN32
        return file_ != INVALID_HANDLE_VALUE;
#else
        return file_ >= 0;
#endif
    }
    ~Lock() {
#ifdef _WIN32
        if (*this) CloseHandle(file_);
#else
        if (*this) close(file_);
#endif
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};
}  // namespace kemf::ini_io
