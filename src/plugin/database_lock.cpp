#include "database_lock.hpp"

#include <bestie/plugin/registry.hpp>

#include <algorithm>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace bestie::plugin::detail {
namespace fs = std::filesystem;
namespace {
constexpr std::string_view lock_suffix = ".bestie-lock";

[[noreturn]] void busy() {
    throw Error(ErrorCode::busy, "package database is in use by another Bestie session");
}

[[noreturn]] void lock_error(std::error_code code) {
    throw Error(ErrorCode::database, "cannot acquire package database lock: " + code.message());
}
} // namespace

fs::path canonical_database_path(const fs::path& path) {
    const auto raw = path.u8string();
    if (raw.empty() || raw == u8":memory:" || raw.find(u8'\0') != raw.npos || path.filename().empty())
        throw Error(ErrorCode::invalid, "expected a metadata file path");
    std::error_code ec;
    // Do not lexically remove '..' before resolving symlinks.
    const auto absolute = fs::absolute(path, ec);
    if (ec) throw Error(ErrorCode::database, "cannot resolve package database path: " + ec.message());
    const auto target = fs::weakly_canonical(absolute, ec);
    if (ec) throw Error(ErrorCode::database, "cannot resolve package database path: " + ec.message());
    auto filename = target.filename().u8string();
    std::ranges::transform(filename, filename.begin(), [](char8_t ch) {
        return ch >= u8'A' && ch <= u8'Z' ? static_cast<char8_t>(ch - u8'A' + u8'a') : ch;
    });
    if (filename.empty() || filename.ends_with(u8".bestie-lock"))
        throw Error(ErrorCode::invalid, "invalid or reserved database filename");
#ifdef _WIN32
    // Named streams and trailing dot/space aliases must not identify a database.
    if (filename.find(u8':') != filename.npos || filename.back() == u8'.' || filename.back() == u8' ')
        throw Error(ErrorCode::invalid, "database path aliases are not supported");
#endif
    const auto status = fs::symlink_status(target, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        throw Error(ErrorCode::database, "cannot inspect package database: " + ec.message());
    if (fs::exists(status)) {
        if (!fs::is_regular_file(status)) throw Error(ErrorCode::invalid, "expected a regular metadata file");
        const auto links = fs::hard_link_count(target, ec);
        if (ec) throw Error(ErrorCode::database, "cannot inspect package database link count: " + ec.message());
        if (links != 1) throw Error(ErrorCode::invalid, "hard-linked databases are not supported");
    }
    return target;
}

struct DatabaseLock::Impl {
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~Impl() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
#else
    int fd = -1;
    ~Impl() { if (fd != -1) close(fd); }
#endif
};

DatabaseLock::DatabaseLock(const fs::path& canonical_database) : impl_(std::make_unique<Impl>()) {
    auto sidecar = canonical_database;
    sidecar += lock_suffix;
#ifdef _WIN32
    // The handle is non-inheritable; allow subsequent contenders to open it
    // but do not allow renaming/deletion while any participant has it open.
    impl_->handle = CreateFileW(sidecar.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (impl_->handle == INVALID_HANDLE_VALUE)
        lock_error({static_cast<int>(GetLastError()), std::system_category()});
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(impl_->handle, &info))
        lock_error({static_cast<int>(GetLastError()), std::system_category()});
    if (info.nNumberOfLinks != 1 || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
        throw Error(ErrorCode::invalid, "expected a regular package database lock file with no aliases");
    if (GetFileType(impl_->handle) != FILE_TYPE_DISK)
        throw Error(ErrorCode::invalid, "expected a disk file for the package database lock");
    OVERLAPPED region{};
    if (!LockFileEx(impl_->handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &region)) {
        const auto error = GetLastError();
        if (error == ERROR_LOCK_VIOLATION) busy();
        lock_error({static_cast<int>(error), std::system_category()});
    }
#else
    impl_->fd = open(sidecar.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (impl_->fd == -1) lock_error({errno, std::generic_category()});
    struct stat info{};
    if (fstat(impl_->fd, &info) == -1) lock_error({errno, std::generic_category()});
    if (!S_ISREG(info.st_mode) || info.st_nlink != 1)
        throw Error(ErrorCode::invalid, "expected a regular package database lock file with no aliases");
    int result;
    do { result = flock(impl_->fd, LOCK_EX | LOCK_NB); } while (result == -1 && errno == EINTR);
    if (result == -1) {
        const int error = errno;
        if (error == EWOULDBLOCK || error == EAGAIN) busy();
        lock_error({error, std::generic_category()});
    }
#endif
}

DatabaseLock::~DatabaseLock() = default;
} // namespace bestie::plugin::detail
