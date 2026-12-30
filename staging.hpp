#pragma once
// A staging directory owns only files created in this operation. Selecting a
// winner swaps ownership; it never copies/moves a file over another file.
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace rngstage {
namespace fs = std::filesystem;

inline bool occupied(const fs::path& dest) {
    std::error_code ec;
    const auto st = fs::symlink_status(dest, ec);
    if (ec == std::errc::no_such_file_or_directory) return false;
    if (ec) throw fs::filesystem_error("Cannot check final output", dest, ec);
    return fs::exists(st);
}
inline void require_new_output(const fs::path& dest) {
    if (occupied(dest))
        throw std::runtime_error("Final output already exists (not a temporary file): " +
                                 dest.u8string() + ". Choose another output filename.");
}
struct Stage {
    fs::path dir, path;

    explicit Stage(fs::path parent) {
        if (parent.empty()) parent = ".";
        parent = fs::absolute(parent);
        static std::atomic<unsigned long long> serial{0};
        std::random_device random;
        for (unsigned j = 0; j < 128; ++j) {
            auto candidate = parent / (".rngseed-tmp-" + std::to_string(random()) +
                 "-" + std::to_string(random()) + "-" + std::to_string(serial++));
            std::error_code ec;
            if (fs::create_directory(candidate, ec)) {
                dir = std::move(candidate);
                path = dir / "data";
                return;
            }
            if (ec && ec != std::errc::file_exists)
                throw fs::filesystem_error("Cannot create private temporary directory", candidate, ec);
        }
        throw std::runtime_error("Cannot allocate a unique temporary directory");
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;
    ~Stage() noexcept {
        if (dir.empty()) return;
        // Antivirus/indexers may briefly retain a closed handle on Windows.
        // Retry cleanup of only the directory we own; never touch old runs.
        for (unsigned attempt = 0; attempt < 6; ++attempt) {
            std::error_code ec;
            fs::remove_all(dir, ec);
            if (!ec) return;
            if (attempt < 5) std::this_thread::sleep_for(std::chrono::milliseconds(40u << attempt));
        }
        try { std::cerr << "Warning: could not clean private temporary directory: "
                        << dir.u8string() << '\n'; } catch (...) {}
    }
    fs::path parent() const { return dir.parent_path(); }
    void select(Stage& candidate) noexcept {
        // The candidate now owns the old stage and will clean it on scope exit.
        dir.swap(candidate.dir);
        path.swap(candidate.path);
    }
    void publish(const fs::path& dest) {
        require_new_output(dest);
#ifdef _WIN32
        for (unsigned attempt = 0;; ++attempt) {
            // No MOVEFILE_REPLACE_EXISTING: never overwrite a user file.
            if (MoveFileExW(path.c_str(), dest.c_str(), 0)) return;
            const DWORD err = GetLastError();
            if (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)
                require_new_output(dest);
            if (attempt < 5 && (err == ERROR_SHARING_VIOLATION ||
                                err == ERROR_LOCK_VIOLATION || err == ERROR_ACCESS_DENIED)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(40u << attempt));
                continue;
            }
            throw fs::filesystem_error("Cannot publish final output", path, dest,
                                      std::error_code(err, std::system_category()));
        }
#else
        // Atomic, no-clobber publication even if another process races us.
        std::error_code ec;
        fs::create_hard_link(path, dest, ec);
        if (ec == std::errc::file_exists) require_new_output(dest);
        if (ec) throw fs::filesystem_error("Cannot publish final output", path, dest, ec);
#endif
    }
};
} // namespace rngstage
