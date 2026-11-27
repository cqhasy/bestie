#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace bestie::plugin {

using Revision = std::int64_t;
inline constexpr std::size_t max_manifest_bytes = 64 * 1024;
inline constexpr std::size_t max_archive_bytes = 8 * 1024 * 1024;
inline constexpr std::size_t max_archive_storage_bytes = 64 * 1024 * 1024;

struct Package {
    std::string id;
    std::string version;
    bool operator==(const Package&) const = default;
};

struct InstalledPackage {
    Package package;
    std::optional<std::size_t> archive_bytes; // Empty for descriptor-only fixtures.
};

struct Binding {
    std::string slot;
    Package package;
    std::string contribution;
    bool operator==(const Binding&) const = default;
};

struct Assembly {
    Revision revision{};
    std::vector<Binding> bindings; // Sorted by slot.
};

struct Lease {
    std::string slot;
    Revision epoch{};
};

struct RuntimeBinding {
    Lease lease;
    Package package;
    std::vector<std::string> providers;
};

struct RuntimePlan {
    Revision revision{};
    std::vector<RuntimeBinding> bindings; // Providers before consumers.
};

enum class ErrorCode { invalid, conflict, dependency, in_use, limit, database, busy };

class Error : public std::runtime_error {
public:
    Error(ErrorCode code, std::string message);
    [[nodiscard]] ErrorCode code() const noexcept { return code_; }
private:
    ErrorCode code_;
};

// Single-profile registry with a process-lifetime cooperative database lease.
// Calls within the owning process are serialized by the caller. Use a private
// host-owned local directory, separate from user data; do not rename or unlink
// the database/sidecar while in use.
class Registry {
public:
    explicit Registry(const std::filesystem::path& metadata_db);
    ~Registry();
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;

    // Validates and registers an in-memory v1 descriptor; never activates code or binds
    // a slot. Exact byte reinstallation is a no-op, different bytes conflict.
    Package install(std::string_view descriptor);
    // Validates a local ZIP and commits its immutable bytes and descriptor together.
    // Does not extract, run, authorize, or activate package content.
    Package install_archive(std::span<const std::byte> bytes);
    [[nodiscard]] std::vector<InstalledPackage> installed() const;
    [[nodiscard]] Assembly assembly() const;
    [[nodiscard]] RuntimePlan runtime_plan() const;

    // Replace the full assembly, or leave it entirely unchanged on failure.
    // Missing dependencies, contract mismatch and cycles are rejected before commit.
    Revision configure(Revision expected, std::vector<Binding> candidate);

    // Removes an unbound version and its archive bytes, not other packages or data.
    // Returns false if absent; unused database pages remain available for reuse.
    bool uninstall(const Package& package);

    // Explicitly rebuilds the host database to release reusable pages to the OS.
    void compact();

    // Local metadata freshness checks, NOT credentials or execution authorization.
    // A future broker must combine checking and accepting a call at one seam.
    [[nodiscard]] std::optional<Lease> lease(std::string_view slot) const;
    [[nodiscard]] bool is_current(const Lease& lease) const;

private:
    friend class Runtime;
    void claim_runtime();
    void release_runtime() noexcept;
    Revision configure_owned(Revision expected, std::vector<Binding> candidate);
    bool uninstall_owned(const Package& package);
    Package write_package(std::string_view descriptor, std::span<const std::byte> archive);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace bestie::plugin
