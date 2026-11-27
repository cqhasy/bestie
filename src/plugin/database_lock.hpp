#pragma once

#include <filesystem>
#include <memory>

namespace bestie::plugin::detail {

// Cooperative lease on a stable sidecar. Never unlink it on release: a second
// process may already have the old file open, and a new inode would split locks.
class DatabaseLock {
public:
    explicit DatabaseLock(const std::filesystem::path& canonical_database);
    ~DatabaseLock();
    DatabaseLock(const DatabaseLock&) = delete;
    DatabaseLock& operator=(const DatabaseLock&) = delete;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

std::filesystem::path canonical_database_path(const std::filesystem::path& path);

} // namespace bestie::plugin::detail
