#pragma once
#include "sha256.hpp"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <sys/clonefile.h>
#elif defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif

#if !defined(_WIN32)
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace gdpm {

namespace fs = std::filesystem;

class ScopedFileLock {
#if defined(__EMSCRIPTEN__)
    std::string path_;
#elif !defined(_WIN32)
    int fd_ = -1;
    std::string path_;
#else
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    std::string path_;
#endif
public:
    ScopedFileLock() = default;
    ~ScopedFileLock() { unlock(); }
    ScopedFileLock(const ScopedFileLock&) = delete;
    ScopedFileLock& operator=(const ScopedFileLock&) = delete;

    bool lock(const fs::path& lock_path, std::string& err_out) {
        std::error_code ec;
        fs::create_directories(lock_path.parent_path(), ec);
        path_ = lock_path.string();
#if defined(__EMSCRIPTEN__)
        (void)err_out;
        return true;
#elif !defined(_WIN32)
        fd_ = ::open(path_.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd_ < 0) { err_out = "Cannot open lock file: " + path_; return false; }
        int rc = 0;
        do {
            rc = ::flock(fd_, LOCK_EX);
        } while (rc != 0 && errno == EINTR);
        if (rc != 0) {
            ::close(fd_); fd_ = -1;
            err_out = "flock failed on: " + path_;
            return false;
        }
        return true;
#else
        handle_ = ::CreateFileW(
            lock_path.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        );
        if (handle_ == INVALID_HANDLE_VALUE) {
            err_out = "Cannot open lock file: " + path_;
            return false;
        }
        OVERLAPPED overlapped{};
        if (!::LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &overlapped)) {
            ::CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
            err_out = "LockFileEx failed on: " + path_;
            return false;
        }
        return true;
#endif
    }
    void unlock() {
#if defined(__EMSCRIPTEN__)
        return;
#elif !defined(_WIN32)
        if (fd_ >= 0) {
            ::flock(fd_, LOCK_UN);
            ::close(fd_);
            fd_ = -1;
        }
#else
        if (handle_ != INVALID_HANDLE_VALUE) {
            OVERLAPPED overlapped{};
            ::UnlockFileEx(handle_, 0, 1, 0, &overlapped);
            ::CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
#endif
    }
};

inline unsigned long current_process_id() {
#if !defined(_WIN32)
    return static_cast<unsigned long>(::getpid());
#else
    return static_cast<unsigned long>(::GetCurrentProcessId());
#endif
}

inline bool safe_remove_path(const fs::path& target, std::string& err_out) {
    std::error_code ec;
    auto st = fs::symlink_status(target, ec);
    if (ec) {
        if (ec == std::errc::no_such_file_or_directory) return true;
        err_out = "Failed inspecting path: " + target.string() + " (" + ec.message() + ")";
        return false;
    }
    if (!fs::exists(st)) return true;

    if (fs::is_symlink(st)) {
        fs::remove(target, ec);
        if (ec) { err_out = "Failed to unlink symlink: " + target.string(); return false; }
        return true;
    }

    if (fs::is_directory(st)) {
#if !defined(_WIN32)
        ::chmod(target.c_str(), 0700);
#endif
        fs::directory_iterator it(target, ec);
        if (ec) { err_out = "Directory open failed: " + target.string(); return false; }
        fs::directory_iterator end;
        while (it != end) {
            fs::path child = it->path();
            it.increment(ec);
            if (ec) { err_out = "Directory iteration failed: " + target.string(); return false; }
            if (!safe_remove_path(child, err_out)) return false;
        }
    }
#if defined(_WIN32)
    std::error_code perm_ec;
    fs::permissions(target, fs::perms::owner_write, fs::perm_options::add, perm_ec);
#endif
    fs::remove(target, ec);
    if (ec) { err_out = "Failed to remove path: " + target.string(); return false; }
    return true;
}

inline uint64_t next_tmp_seq() {
    static std::atomic<uint64_t> seq{0};
    return seq.fetch_add(1, std::memory_order_relaxed);
}

inline bool write_bytes_exclusive_sync(
    const fs::path& tmp,
    const uint8_t* data,
    size_t size,
    uint32_t posix_mode,
    std::string& err_out
) {
#if !defined(_WIN32)
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, posix_mode);
    if (fd < 0) {
        err_out = "Cannot create exclusive temp file: " + tmp.string();
        return false;
    }
    size_t written = 0;
    while (written < size) {
        ssize_t n = ::write(fd, data + written, size - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            std::error_code rm_ec;
            fs::remove(tmp, rm_ec);
            err_out = "Write failed: " + tmp.string();
            return false;
        }
        written += static_cast<size_t>(n);
    }
    bool sync_ok = true;
#if !defined(__EMSCRIPTEN__)
    sync_ok = (::fsync(fd) == 0);
#endif
    int close_rc = ::close(fd);
    if (!sync_ok || close_rc != 0) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        err_out = "Sync/close failed: " + tmp.string();
        return false;
    }
    return true;
#else
    (void)posix_mode;
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) { err_out = "Cannot write temp file: " + tmp.string(); return false; }
    if (size > 0) {
        f.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    }
    f.flush();
    if (!f) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        err_out = "Write failed: " + tmp.string();
        return false;
    }
    f.close();
    if (f.fail()) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        err_out = "Close failed: " + tmp.string();
        return false;
    }
    return true;
#endif
}

inline bool write_file_atomic(const fs::path& target, const std::string& content, std::string& err_out) {
    std::error_code ec;
    if (!target.parent_path().empty()) {
        fs::create_directories(target.parent_path(), ec);
    }
    fs::path tmp = target;
    tmp += ".tmp." + std::to_string(current_process_id()) + "." + std::to_string(next_tmp_seq());
    if (!write_bytes_exclusive_sync(tmp, reinterpret_cast<const uint8_t*>(content.data()), content.size(), 0644, err_out)) {
        return false;
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        err_out = "Atomic rename failed: " + target.string();
        return false;
    }
    return true;
}

inline bool read_file_text(const fs::path& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

inline void ensure_gdignore(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::path p = dir / ".gdignore";
    if (!fs::exists(p, ec)) {
        std::ofstream f(p, std::ios::binary);
    }
}

inline bool is_safe_backup_pkg_name(const std::string& pkg) {
    if (pkg.empty() || pkg.size() > 64) return false;
    if (!((pkg[0] >= 'a' && pkg[0] <= 'z') || (pkg[0] >= '0' && pkg[0] <= '9'))) return false;
    for (char ch : pkg) {
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) return false;
    }
    return true;
}

inline void run_startup_crash_recovery(const fs::path& project_root, const fs::path& install_root, std::vector<std::string>& warnings) {
    std::error_code ec;
    fs::path backup_dir = project_root / ".godot_pm" / "backup";
    fs::path staging_dir = project_root / ".godot_pm" / "staging";

    if (fs::exists(backup_dir, ec) && fs::is_directory(backup_dir, ec)) {
        for (const auto& entry : fs::directory_iterator(backup_dir, ec)) {
            std::string fname = entry.path().filename().string();
            std::string pkg = fname;
            auto sep = fname.rfind("_nonce_");
            if (sep != std::string::npos) {
                pkg = fname.substr(0, sep);
            } else if (fname.size() > 13 && fname.compare(fname.size() - 13, 13, "_eject_backup") == 0) {
                pkg = fname.substr(0, fname.size() - 13);
            } else if (fname.size() > 13 && fname.compare(fname.size() - 13, 13, "_deref_backup") == 0) {
                pkg = fname.substr(0, fname.size() - 13);
            }
            if (!is_safe_backup_pkg_name(pkg)) {
                warnings.push_back("Crash recovery: skipped unsafe backup entry '" + fname + "'.");
                continue;
            }
            fs::path dest = install_root / pkg;
            if (!fs::exists(fs::symlink_status(dest, ec))) {
                fs::rename(entry.path(), dest, ec);
                if (!ec) {
                    warnings.push_back("Crash recovery: restored interrupted package '" + pkg + "' from backup.");
                }
            } else {
                std::string rerr;
                safe_remove_path(entry.path(), rerr);
            }
        }
    }
    if (fs::exists(staging_dir, ec) && fs::is_directory(staging_dir, ec)) {
        for (const auto& entry : fs::directory_iterator(staging_dir, ec)) {
            std::string rerr;
            safe_remove_path(entry.path(), rerr);
        }
    }
}

inline bool is_store_permission_safe(const fs::path& store_root, std::string& err_out) {
#if !defined(_WIN32)
    struct stat st{};
    if (::lstat(store_root.c_str(), &st) == 0) {
        if (S_ISLNK(st.st_mode)) {
            err_out = "Store directory must not be a symlink: " + store_root.string();
            return false;
        }
        if (st.st_uid != ::geteuid()) {
            err_out = "Store directory is not owned by the current user: " + store_root.string();
            return false;
        }
        if ((st.st_mode & 0022) != 0) {
            err_out = "Store directory is group- or world-writable (unsafe permissions): " + store_root.string();
            return false;
        }
    }
#else
    (void)store_root; (void)err_out;
#endif
    return true;
}

inline fs::path cas_blob_path(const fs::path& store_root, const std::string& sha256_hex) {
    if (sha256_hex.size() < 3) return {};
    return store_root / "files" / sha256_hex.substr(0, 2) / sha256_hex.substr(2);
}

inline bool cas_ingest_bytes(
    const fs::path& store_root,
    const std::vector<uint8_t>& data,
    std::string& out_sha256,
    std::string& err_out
) {
    out_sha256 = sha256_bytes(data.data(), data.size());
    fs::path dst = cas_blob_path(store_root, out_sha256);
    if (dst.empty()) { err_out = "Invalid CAS hash"; return false; }
    std::error_code ec;
    if (fs::exists(dst, ec)) {
        fs::last_write_time(dst, fs::file_time_type::clock::now(), ec);
        return true;
    }

    fs::create_directories(store_root / "tmp", ec);
    fs::create_directories(dst.parent_path(), ec);
    ensure_gdignore(store_root);
#if !defined(_WIN32)
    ::chmod(store_root.c_str(), 0700);
#endif
    fs::path tmp = store_root / "tmp" / (out_sha256 + ".tmp." + std::to_string(current_process_id()) + "." + std::to_string(next_tmp_seq()));
    if (!write_bytes_exclusive_sync(tmp, data.data(), data.size(), 0444, err_out)) {
        return false;
    }
#if defined(_WIN32)
    std::error_code perm_ec;
    fs::permissions(tmp, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove, perm_ec);
#endif
    fs::rename(tmp, dst, ec);
    if (ec) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        if (fs::exists(dst, ec)) return true;
        err_out = "CAS atomic rename failed";
        return false;
    }
    return true;
}

inline bool materialize_blob(
    const fs::path& src_blob,
    const fs::path& dst_file,
    const std::string& method,
    bool executable,
    std::string& used_method,
    std::string& err_out
) {
    std::error_code ec;
    if (!dst_file.parent_path().empty()) {
        fs::create_directories(dst_file.parent_path(), ec);
        if (ec) {
            err_out = "Failed creating destination directory: " + ec.message();
            return false;
        }
    }
    if (fs::exists(fs::symlink_status(dst_file, ec))) {
#if defined(_WIN32)
        std::error_code perm_ec;
        fs::permissions(dst_file, fs::perms::owner_write, fs::perm_options::add, perm_ec);
#endif
        fs::remove(dst_file, ec);
    }

    auto try_clone = [&]() -> bool {
#if defined(__APPLE__)
        if (::clonefile(src_blob.c_str(), dst_file.c_str(), 0) == 0) {
            used_method = "clone";
            return true;
        }
#elif defined(__linux__) && defined(FICLONE)
        int src_fd = ::open(src_blob.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (src_fd >= 0) {
            int dst_fd = ::open(dst_file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0444);
            if (dst_fd >= 0) {
                int rc = ::ioctl(dst_fd, FICLONE, src_fd);
                ::close(dst_fd);
                ::close(src_fd);
                if (rc == 0) {
                    used_method = "clone";
                    return true;
                }
                std::error_code rm_ec;
                fs::remove(dst_file, rm_ec);
            } else {
                ::close(src_fd);
            }
        }
#endif
        return false;
    };
    auto try_hardlink = [&]() -> bool {
        std::error_code hec;
        fs::create_hard_link(src_blob, dst_file, hec);
        if (!hec) {
            used_method = "hardlink";
            return true;
        }
        return false;
    };
    auto do_copy = [&]() -> bool {
        std::error_code cec;
        fs::copy_file(src_blob, dst_file, fs::copy_options::overwrite_existing, cec);
        if (!cec) {
            used_method = "copy";
            return true;
        }
        err_out = "Copy failed: " + cec.message();
        return false;
    };

    bool ok = false;
    if (method == "clone") {
        ok = try_clone();
        if (!ok) { err_out = "Reflink clone unsupported on this volume"; return false; }
    } else if (method == "hardlink") {
        ok = executable ? (try_clone() || do_copy()) : try_hardlink();
        if (!ok) { err_out = "Hardlink unsupported on this volume"; return false; }
    } else if (method == "copy") {
        ok = do_copy();
    } else {
        ok = executable ? (try_clone() || do_copy()) : (try_clone() || try_hardlink() || do_copy());
    }

#if !defined(_WIN32)
    if (ok && executable && used_method != "hardlink") {
        ::chmod(dst_file.c_str(), 0755);
    }
#endif
    return ok;
}

inline bool materialize_tree_clone(
    const fs::path& store_root,
    const std::string& tree_sha256,
    const std::map<std::string, std::string>& rel_to_blob_sha,
    const fs::path& staging_dir,
    std::string& err_out,
    const std::set<std::string>& exec_rels = {}
) {
#if defined(__APPLE__)
    std::error_code ec;
    fs::path tree_dir = store_root / "trees" / tree_sha256;
    if (!fs::exists(tree_dir, ec)) {
        fs::create_directories(store_root / "tmp", ec);
        fs::create_directories(store_root / "trees", ec);
        fs::path tmp_tree = store_root / "tmp" / ("tree_" + tree_sha256 + "_" + std::to_string(::getpid()) + "_" + std::to_string(next_tmp_seq()));
        std::string rerr;
        safe_remove_path(tmp_tree, rerr);
        fs::create_directories(tmp_tree, ec);
        for (const auto& [rel, bsha] : rel_to_blob_sha) {
            std::string used;
            bool is_exec = exec_rels.count(rel) > 0;
            if (!materialize_blob(cas_blob_path(store_root, bsha), tmp_tree / rel, "clone", is_exec, used, err_out)) {
                safe_remove_path(tmp_tree, rerr);
                return false;
            }
        }
        fs::rename(tmp_tree, tree_dir, ec);
        if (ec) {
            safe_remove_path(tmp_tree, rerr);
            if (!fs::exists(tree_dir, ec)) {
                err_out = "Failed to commit CAS tree: " + ec.message();
                return false;
            }
        }
    }
    std::string rerr;
    safe_remove_path(staging_dir, rerr);
    fs::create_directories(staging_dir.parent_path(), ec);
    if (::clonefile(tree_dir.c_str(), staging_dir.c_str(), 0) == 0) {
        return true;
    }
#else
    (void)store_root; (void)tree_sha256; (void)rel_to_blob_sha; (void)staging_dir; (void)err_out; (void)exec_rels;
#endif
    return false;
}

inline uint64_t get_link_count(const fs::path& p) {
#if !defined(_WIN32)
    struct stat st{};
    if (::stat(p.c_str(), &st) == 0) return static_cast<uint64_t>(st.st_nlink);
#else
    std::error_code ec;
    auto count = fs::hard_link_count(p, ec);
    if (!ec) return static_cast<uint64_t>(count);
#endif
    return 1;
}

inline int64_t file_age_seconds(const fs::path& p) {
#if !defined(_WIN32)
    struct stat st{};
    if (::stat(p.c_str(), &st) == 0) {
        auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        return static_cast<int64_t>(now) - static_cast<int64_t>(st.st_mtime);
    }
#else
    std::error_code ec;
    auto mtime = fs::last_write_time(p, ec);
    if (!ec) {
        auto now_fs = fs::file_time_type::clock::now();
        auto diff = std::chrono::duration_cast<std::chrono::seconds>(now_fs - mtime).count();
        return static_cast<int64_t>(diff);
    }
#endif
    return 0;
}

}
