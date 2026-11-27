#include <bestie/plugin/registry.hpp>

#include <archive.h>
#include <archive_entry.h>
#include <sqlite3.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <random>
#include <source_location>

namespace bp = bestie::plugin;
namespace fs = std::filesystem;

namespace {
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

template<class F> void rejects(bp::ErrorCode code, F operation, std::source_location at = std::source_location::current()) {
    try { operation(); }
    catch (const bp::Error& error) { if (error.code() == code) return; throw; }
    throw std::runtime_error("expected failure at line " + std::to_string(at.line()));
}

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("bestie-archive-test-" + std::to_string(std::random_device{}()));
    TempDir() { check(fs::create_directory(path), "cannot create fixture directory"); }
    ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
};

struct ZipClose { void operator()(archive* a) const { archive_write_free(a); } };
struct EntryClose { void operator()(archive_entry* e) const { archive_entry_free(e); } };
struct Entry { std::string_view path, bytes; bool link = false; };
std::vector<std::byte> zip(std::span<const Entry> entries, bool compressed = false) {
    std::vector<std::byte> buffer(bp::max_archive_bytes);
    std::size_t size = 0;
    std::unique_ptr<archive, ZipClose> a(archive_write_new());
    check(a && archive_write_set_format_zip(a.get()) == ARCHIVE_OK, "cannot create ZIP fixture");
    check((compressed ? archive_write_zip_set_compression_deflate(a.get()) : archive_write_zip_set_compression_store(a.get())) == ARCHIVE_OK,
          "cannot set ZIP fixture compression");
    check(archive_write_open_memory(a.get(), buffer.data(), buffer.size(), &size) == ARCHIVE_OK, "cannot open ZIP fixture");
    for (const auto& entry : entries) {
        std::unique_ptr<archive_entry, EntryClose> e(archive_entry_new());
        check(bool(e), "cannot allocate ZIP entry");
        archive_entry_set_pathname(e.get(), std::string(entry.path).c_str());
        archive_entry_set_filetype(e.get(), entry.link ? AE_IFLNK : AE_IFREG);
        archive_entry_set_perm(e.get(), 0644);
        archive_entry_set_size(e.get(), entry.link ? 0 : static_cast<la_int64_t>(entry.bytes.size()));
        if (entry.link) archive_entry_set_symlink(e.get(), "../../user-record.txt");
        check(archive_write_header(a.get(), e.get()) == ARCHIVE_OK, "cannot add fixture header");
        if (!entry.link) check(archive_write_data(a.get(), entry.bytes.data(), entry.bytes.size()) ==
                               static_cast<la_ssize_t>(entry.bytes.size()), "cannot write fixture data");
        check(archive_write_finish_entry(a.get()) == ARCHIVE_OK, "cannot finish fixture entry");
    }
    check(archive_write_close(a.get()) == ARCHIVE_OK, "cannot finish ZIP fixture");
    buffer.resize(size);
    return buffer;
}

void sql(const fs::path& path, const char* statement) {
    const auto filename = path.u8string();
    sqlite3* db{};
    const int opened = sqlite3_open(reinterpret_cast<const char*>(filename.c_str()), &db);
    const int result = opened == SQLITE_OK ? sqlite3_exec(db, statement, nullptr, nullptr, nullptr) : opened;
    sqlite3_close(db);
    check(result == SQLITE_OK, "cannot prepare SQLite fixture");
}

constexpr std::string_view manifest = R"({"schemaVersion":1,"id":"test.package","version":"1.0.0","contributions":[{"id":"appearance","interface":"avatar.v1"}]})";
constexpr std::string_view payload = "synthetic fixture payload";

void lifecycle(const fs::path& root) {
    const auto path = root / "host.db";
    const auto original = root / "user-record.txt";
    std::ofstream(original) << "synthetic user data";
    const Entry entries[]{{"manifest.json", manifest}, {"assets/example.txt", payload}};
    const auto bytes = zip(entries);
    bp::Package package;
    {
        bp::Registry host(path);
        sql(path, "CREATE TRIGGER abort_archive BEFORE INSERT ON archives BEGIN SELECT RAISE(ABORT, 'injected failure'); END");
        rejects(bp::ErrorCode::database, [&] { host.install_archive(bytes); });
        check(host.installed().empty() && host.assembly().bindings.empty(), "failed write left partial archive registration");
        sql(path, "DROP TRIGGER abort_archive");
        package = host.install_archive(bytes);
        check(host.install_archive(bytes) == package, "archive install is not idempotent");
        check(host.assembly().revision == 0 && host.assembly().bindings.empty(), "installation activated a package");
        rejects(bp::ErrorCode::conflict, [&] { host.install(manifest); });
        const Entry changed[]{{"manifest.json", manifest}, {"assets/example.txt", "different bytes"}};
        rejects(bp::ErrorCode::conflict, [&] { host.install_archive(zip(changed)); });
        check(host.configure(0, {{"appearance", package, "appearance"}}) == 1, "cannot bind archive contribution");
        rejects(bp::ErrorCode::in_use, [&] { host.uninstall(package); });
    }
    bp::Registry reopened(path);
    check(reopened.installed().size() == 1 && reopened.installed().front().archive_bytes == bytes.size(), "package did not persist");
    check(reopened.configure(1, {}) == 2 && reopened.uninstall(package), "cannot uninstall inactive archive");
    reopened.compact();
    check(reopened.installed().empty(), "removed package is still visible");
    const auto packed = zip(entries, true);
    // A different compression encoding is now allowed because the old version was explicitly removed.
    check(reopened.install_archive(packed) == package && reopened.uninstall(package), "archive data remained after uninstall");
    std::string record;
    std::getline(std::ifstream(original), record);
    check(record == "synthetic user data" && !fs::exists(root / "assets"), "touched files outside the package database");
}

void rejection(const fs::path& root) {
    bp::Registry host(root / "reject.db");
    for (auto path : {"../outside", "/tmp/outside", "assets/../outside", "assets\\..\\outside", "assets/CON.txt",
                      "assets/com0.txt", "assets/a:b", "assets//other.txt", "assets/example.", "assets/Upper.txt"}) {
        const Entry entries[]{{"manifest.json", manifest}, {path, payload}};
        try { rejects(bp::ErrorCode::invalid, [&] { host.install_archive(zip(entries)); }); }
        catch (...) { std::cerr << "archive path fixture: " << path << '\n'; throw; }
    }
    const Entry dup[]{{"manifest.json", manifest}, {"manifest.json", manifest}};
    rejects(bp::ErrorCode::invalid, [&] { host.install_archive(zip(dup)); });
    const Entry collision[]{{"manifest.json", manifest}, {"assets/a/b", payload}, {"assets/a", payload}};
    rejects(bp::ErrorCode::invalid, [&] { host.install_archive(zip(collision)); });
    const Entry symlink[]{{"manifest.json", manifest}, {"assets/sample", {}, true}};
    rejects(bp::ErrorCode::invalid, [&] { host.install_archive(zip(symlink)); });
    const Entry no_manifest[]{{"assets/only.txt", payload}};
    rejects(bp::ErrorCode::invalid, [&] { host.install_archive(zip(no_manifest)); });
    const Entry entries[]{{"manifest.json", manifest}, {"assets/example.txt", payload}};
    auto corrupt = zip(entries);
    const auto payload_bytes = std::as_bytes(std::span(payload.data(), payload.size()));
    const auto match = std::ranges::search(corrupt, payload_bytes);
    check(!match.empty(), "stored fixture payload was not found");
    *match.begin() ^= std::byte{1};
    rejects(bp::ErrorCode::invalid, [&] { host.install_archive(corrupt); });
    auto truncated = zip(entries);
    truncated.resize(truncated.size() / 2);
    rejects(bp::ErrorCode::invalid, [&] { host.install_archive(truncated); });
    const std::string large(33 * 1024 * 1024, 'a');
    const Entry compressed[]{{"manifest.json", manifest}, {"assets/large.txt", large}};
    rejects(bp::ErrorCode::limit, [&] { host.install_archive(zip(compressed, true)); });
    const std::vector<std::byte> oversized(bp::max_archive_bytes + 1);
    rejects(bp::ErrorCode::limit, [&] { host.install_archive(oversized); });
    check(host.installed().empty() && host.assembly().revision == 0, "invalid archives altered host state");
}

void quota_and_reuse(const fs::path& root) {
    const auto path = root / "quota.db";
    bp::Registry host(path);
    // Uncompressed archives near the per-package limit should hit the shared
    // live-byte quota even when none of their contributions are bound.
    const std::string large(bp::max_archive_bytes - 4096, 'a');
    const auto make = [&](int number) {
        auto header = std::string(manifest);
        header.replace(header.find("test.package"), 12, "test.quota-" + std::to_string(number));
        const Entry entries[]{{"manifest.json", header}, {"assets/large.txt", large}};
        return zip(entries);
    };
    for (int i = 0; i < 8; ++i) host.install_archive(make(i));
    const auto ninth = make(8);
    rejects(bp::ErrorCode::limit, [&] { host.install_archive(ninth); });
    check(host.installed().size() == 8, "quota rejection changed registry");
    check(host.uninstall({"test.quota-0", "1.0.0"}), "cannot return quota by uninstalling");
    check(host.install_archive(ninth).id == "test.quota-8", "uninstall did not return logical quota");
    const auto before = fs::file_size(path);
    for (int i = 1; i < 9; ++i) host.uninstall({"test.quota-" + std::to_string(i), "1.0.0"});
    host.compact();
    check(fs::file_size(path) < before && host.installed().empty(), "compaction did not release database pages");
}

void migration(const fs::path& root) {
    const auto path = root / "legacy.db";
    {
        bp::Registry host(path);
        const auto p = host.install(manifest);
        host.configure(0, {{"appearance", p, "appearance"}});
    }
    sql(path, "DROP TABLE archives; PRAGMA user_version=1");
    bp::Registry migrated(path);
    check(migrated.assembly().revision == 1 && migrated.assembly().bindings.size() == 1 &&
          !migrated.installed().front().archive_bytes, "migration changed legacy state");
}
} // namespace

int main() {
    try {
        const TempDir fixture;
        lifecycle(fixture.path);
        rejection(fixture.path);
        migration(fixture.path);
        quota_and_reuse(fixture.path);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
