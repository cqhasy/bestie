#include "archive.hpp"

#include <bestie/plugin/registry.hpp>

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <memory>
#include <set>
#include <string_view>

namespace bestie::plugin::detail {
namespace {
constexpr std::size_t max_expanded_bytes = 32 * 1024 * 1024;
constexpr std::size_t max_entries = 256;
constexpr std::size_t max_path_bytes = 240;
constexpr std::size_t max_segment_bytes = 64;

[[noreturn]] void invalid() { throw Error(ErrorCode::invalid, "invalid, unsupported or corrupt ZIP package"); }
[[noreturn]] void limit() { throw Error(ErrorCode::limit, "ZIP package exceeds resource limits"); }

struct Close {
    void operator()(archive* reader) const noexcept { archive_read_free(reader); }
};

bool portable_segment(std::string_view name) {
    if (name.empty() || name.size() > max_segment_bytes || name.front() == '.' || name.back() == '.') return false;
    if (!std::ranges::all_of(name, [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.';
    })) return false;
    const auto base = name.substr(0, name.find('.'));
    if (base == "con" || base == "prn" || base == "aux" || base == "nul") return false;
    return !(base.size() == 4 && (base.starts_with("com") || base.starts_with("lpt")) &&
             base.back() >= '0' && base.back() <= '9');
}

void record_path(std::string_view path, std::set<std::string>& files, std::set<std::string>& directories) {
    if (path.size() > max_path_bytes || (path != "manifest.json" && !path.starts_with("assets/"))) invalid();
    std::size_t start = 0;
    for (;;) {
        const auto slash = path.find('/', start);
        if (!portable_segment(path.substr(start, slash == path.npos ? path.npos : slash - start))) invalid();
        if (slash == path.npos) break;
        const std::string parent(path.substr(0, slash));
        if (files.contains(parent)) invalid();
        directories.insert(parent);
        start = slash + 1;
    }
    const std::string key(path);
    if (directories.contains(key) || !files.insert(key).second) invalid();
}
} // namespace

std::string validate_archive(std::span<const std::byte> bytes) {
    if (bytes.size() > max_archive_bytes) limit();
    constexpr std::array magic{std::byte{0x50}, std::byte{0x4b}, std::byte{0x03}, std::byte{0x04}};
    if (bytes.size() < magic.size() || !std::ranges::equal(bytes.first(magic.size()), magic)) invalid();
    std::unique_ptr<archive, Close> reader(archive_read_new());
    if (!reader || archive_read_support_format_zip_seekable(reader.get()) != ARCHIVE_OK ||
        archive_read_open_memory(reader.get(), bytes.data(), bytes.size()) != ARCHIVE_OK) invalid();

    std::set<std::string> files;
    std::set<std::string> directories;
    std::string descriptor;
    std::size_t expanded = 0;
    std::array<char, 16384> buffer{};
    for (;;) {
        archive_entry* entry{};
        const int status = archive_read_next_header(reader.get(), &entry);
        if (status == ARCHIVE_EOF) break;
        if (status != ARCHIVE_OK || !entry || archive_entry_filetype(entry) != AE_IFREG ||
            archive_entry_symlink(entry) || archive_entry_hardlink(entry) ||
            archive_entry_is_encrypted(entry) != 0 || !archive_entry_size_is_set(entry)) invalid();
        if (files.size() >= max_entries) limit();
        const char* path = archive_entry_pathname_utf8(entry);
        if (!path) invalid();
        record_path(path, files, directories);
        const bool manifest = std::string_view(path) == "manifest.json";
        const auto declared = archive_entry_size(entry);
        if (declared < 0) invalid();
        const auto budget = manifest ? std::min(max_manifest_bytes, max_expanded_bytes - expanded)
                                     : max_expanded_bytes - expanded;
        if (static_cast<std::uint64_t>(declared) > budget) limit();
        std::size_t count = 0;
        for (;;) {
            const auto n = archive_read_data(reader.get(), buffer.data(), buffer.size());
            if (n < 0) invalid(); // Includes ZIP decompression and CRC errors.
            if (n == 0) break;
            const auto got = static_cast<std::size_t>(n);
            if (got > budget - count) limit();
            count += got;
            if (manifest) descriptor.append(buffer.data(), got);
        }
        if (count != static_cast<std::uint64_t>(declared)) invalid();
        expanded += count;
    }
    if (descriptor.empty() || archive_read_close(reader.get()) != ARCHIVE_OK) invalid();
    return descriptor;
}
} // namespace bestie::plugin::detail
