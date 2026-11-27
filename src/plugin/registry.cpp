#include <bestie/plugin/registry.hpp>

#include "archive.hpp"
#include "database_lock.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <utility>

namespace bestie::plugin {
namespace {
constexpr std::size_t max_bindings = 128;
constexpr int max_packages = 256;
constexpr std::size_t max_contributions = 64;
constexpr std::size_t max_requirements = 32;
constexpr int application_id = 0x42535445; // BSTE

[[noreturn]] void fail(ErrorCode code, std::string message) {
    throw Error(code, std::move(message));
}

[[noreturn]] void sql_error(sqlite3* db) { fail(ErrorCode::database, sqlite3_errmsg(db)); }

class Statement {
public:
    Statement(sqlite3* db, const char* sql) : db_(db) {
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt_, nullptr) != SQLITE_OK) sql_error(db_);
    }
    ~Statement() { sqlite3_finalize(stmt_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    void bind(int i, std::string_view value) {
        const auto* data = value.empty() ? "" : value.data();
        if (sqlite3_bind_text64(stmt_, i, data, value.size(), SQLITE_TRANSIENT, SQLITE_UTF8) != SQLITE_OK)
            sql_error(db_);
    }
    void bind(int i, Revision value) {
        if (sqlite3_bind_int64(stmt_, i, value) != SQLITE_OK) sql_error(db_);
    }
    void bind_blob(int i, std::span<const std::byte> value) {
        if (sqlite3_bind_blob64(stmt_, i, value.data(), value.size(), SQLITE_STATIC) != SQLITE_OK)
            sql_error(db_);
    }
    [[nodiscard]] bool null(int i) const { return sqlite3_column_type(stmt_, i) == SQLITE_NULL; }
    bool row() {
        const int result = sqlite3_step(stmt_);
        if (result == SQLITE_ROW) return true;
        if (result != SQLITE_DONE) sql_error(db_);
        return false;
    }
    void run() { if (row()) fail(ErrorCode::database, "unexpected SQL result"); }
    [[nodiscard]] std::string text(int i) const {
        const auto* text = sqlite3_column_text(stmt_, i);
        if (!text) return {};
        return {reinterpret_cast<const char*>(text), static_cast<std::size_t>(sqlite3_column_bytes(stmt_, i))};
    }
    [[nodiscard]] Revision number(int i) const { return sqlite3_column_int64(stmt_, i); }
private:
    sqlite3* db_;
    sqlite3_stmt* stmt_{};
};

void exec(sqlite3* db, const char* sql) {
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK) sql_error(db);
}

Revision scalar(sqlite3* db, const char* sql) {
    Statement stmt(db, sql);
    if (!stmt.row()) fail(ErrorCode::database, "missing host metadata");
    return stmt.number(0);
}

class Transaction {
public:
    explicit Transaction(sqlite3* db, bool write = true) : db_(db) {
        exec(db_, write ? "BEGIN IMMEDIATE" : "BEGIN");
    }
    ~Transaction() { if (!committed_) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr); }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    void commit() { exec(db_, "COMMIT"); committed_ = true; }
private:
    sqlite3* db_;
    bool committed_{};
};

bool identifier(std::string_view s) {
    if (s.empty() || s.size() > 96 || s.front() < 'a' || s.front() > 'z') return false;
    bool separator = false;
    for (const char c : s) {
        const bool word = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (word) { separator = false; continue; }
        if (separator || (c != '.' && c != '-')) return false;
        separator = true;
    }
    return !separator;
}

bool release_version(std::string_view s) {
    for (int part = 0; part < 3; ++part) {
        const auto dot = s.find('.');
        if ((dot == s.npos) != (part == 2)) return false;
        const auto value = s.substr(0, dot);
        if (value.empty() || value.size() > 9 || (value.size() > 1 && value.front() == '0') ||
            !std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; })) return false;
        if (part != 2) s.remove_prefix(dot + 1);
    }
    return true;
}

void validate_package(const Package& p) {
    if (!identifier(p.id) || p.id.find('.') == std::string::npos || !release_version(p.version))
        fail(ErrorCode::invalid, "expected a namespaced package ID and a release version (x.y.z)");
}

using Requirements = std::map<std::string, std::string>;
struct Contribution { std::string contract; Requirements needs; };
struct Manifest { Package package; std::map<std::string, Contribution> contributes; };

using Fields = std::map<std::string, std::pair<std::string, std::string>>;
Fields fields(sqlite3* db, std::string_view json, std::span<const std::string_view> allowed) {
    Statement each(db, "SELECT key, type, value FROM json_each(?1)");
    each.bind(1, json);
    Fields result;
    while (each.row()) {
        auto key = each.text(0);
        if (std::ranges::find(allowed, key) == allowed.end() ||
            !result.emplace(std::move(key), std::pair{each.text(1), each.text(2)}).second)
            fail(ErrorCode::invalid, "unknown or duplicate descriptor field");
    }
    return result;
}

std::string field(const Fields& f, const std::string& name, std::string_view type) {
    const auto it = f.find(name);
    if (it == f.end() || it->second.first != type)
        fail(ErrorCode::invalid, "missing or invalid field: " + name);
    return it->second.second;
}

Manifest parse(sqlite3* db, std::string_view descriptor) {
    if (descriptor.empty() || descriptor.size() > max_manifest_bytes)
        fail(ErrorCode::limit, "invalid descriptor size");
    if (descriptor.find('\0') != descriptor.npos || descriptor.find("\\u0000") != descriptor.npos)
        fail(ErrorCode::invalid, "NUL is not allowed in descriptors");
    {
        Statement stmt(db, "SELECT CASE WHEN json_valid(?1) THEN json_type(?1) END");
        stmt.bind(1, descriptor);
        if (!stmt.row() || stmt.text(0) != "object") fail(ErrorCode::invalid, "expected a JSON object");
    }
    constexpr std::string_view package_keys[]{"schemaVersion", "id", "version", "contributions"};
    const auto root = fields(db, descriptor, package_keys);
    if (field(root, "schemaVersion", "integer") != "1") fail(ErrorCode::invalid, "unsupported schemaVersion");
    Manifest result{{field(root, "id", "text"), field(root, "version", "text")}, {}};
    validate_package(result.package);
    Statement each(db, "SELECT type, value FROM json_each(?1)");
    each.bind(1, field(root, "contributions", "array"));
    while (each.row()) {
        if (result.contributes.size() >= max_contributions) fail(ErrorCode::limit, "too many contributions");
        if (each.text(0) != "object") fail(ErrorCode::invalid, "expected a contribution object");
        constexpr std::string_view contribution_keys[]{"id", "interface", "requires"};
        const auto spec = fields(db, each.text(1), contribution_keys);
        auto id = field(spec, "id", "text");
        Contribution contribution{field(spec, "interface", "text"), {}};
        if (!identifier(id) || !identifier(contribution.contract))
            fail(ErrorCode::invalid, "invalid contribution or interface ID");
        if (spec.contains("requires")) {
            Statement deps(db, "SELECT type, value FROM json_each(?1)");
            deps.bind(1, field(spec, "requires", "array"));
            while (deps.row()) {
                if (contribution.needs.size() >= max_requirements) fail(ErrorCode::limit, "too many requirements");
                if (deps.text(0) != "object") fail(ErrorCode::invalid, "expected a requirement object");
                constexpr std::string_view dep_keys[]{"slot", "interface"};
                const auto dep = fields(db, deps.text(1), dep_keys);
                auto slot = field(dep, "slot", "text");
                auto contract = field(dep, "interface", "text");
                if (!identifier(slot) || !identifier(contract) ||
                    !contribution.needs.emplace(std::move(slot), std::move(contract)).second)
                    fail(ErrorCode::invalid, "invalid or duplicate requirement");
            }
        }
        if (!result.contributes.emplace(std::move(id), std::move(contribution)).second)
            fail(ErrorCode::invalid, "duplicate contribution");
    }
    if (result.contributes.empty()) fail(ErrorCode::invalid, "at least one contribution is required");
    return result;
}

void bind_package(Statement& stmt, const Package& package, int first = 1) {
    stmt.bind(first, package.id);
    stmt.bind(first + 1, package.version);
}

std::optional<std::string> manifest_for(sqlite3* db, const Package& package) {
    Statement stmt(db, "SELECT descriptor FROM packages WHERE id=?1 AND version=?2");
    bind_package(stmt, package);
    if (!stmt.row()) return std::nullopt;
    return stmt.text(0);
}

struct Active { Binding binding; Revision epoch; };
std::map<std::string, Active> active(sqlite3* db) {
    Statement stmt(db, "SELECT slot, id, version, contribution, epoch FROM bindings ORDER BY slot");
    std::map<std::string, Active> out;
    while (stmt.row()) {
        auto slot = stmt.text(0);
        out.emplace(slot, Active{{slot, {stmt.text(1), stmt.text(2)}, stmt.text(3)}, stmt.number(4)});
    }
    return out;
}

Revision revision(sqlite3* db) { return scalar(db, "SELECT revision FROM assembly WHERE singleton=1"); }
} // namespace

struct Registry::Impl {
    struct Close { void operator()(sqlite3* handle) const { sqlite3_close(handle); } };
    detail::DatabaseLock lock; // Declared first, released after the SQLite handle closes.
    std::unique_ptr<sqlite3, Close> handle;
    bool runtime_claimed = false;

    explicit Impl(const std::filesystem::path& path) : lock(path) {
        const auto utf8 = path.u8string();
        const std::string filename(utf8.begin(), utf8.end());
        if (filename.empty() || filename == ":memory:" || filename.find('\0') != filename.npos)
            fail(ErrorCode::invalid, "expected a metadata file path");
        sqlite3* db{};
        const int result = sqlite3_open_v2(filename.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        handle.reset(db);
        if (result != SQLITE_OK) {
            if (!db) fail(ErrorCode::database, "could not open host metadata");
            sql_error(db);
        }
        if (sqlite3_busy_timeout(db, 3000) != SQLITE_OK) sql_error(db);
        exec(db, "PRAGMA foreign_keys=ON; PRAGMA synchronous=FULL;");
        if (scalar(db, "SELECT json_valid('{}')") != 1) fail(ErrorCode::database, "SQLite JSON support is required");
        Transaction tx(db);
        const auto app = scalar(db, "PRAGMA application_id");
        const auto schema = scalar(db, "PRAGMA user_version");
        if (app == application_id && schema == 2) { tx.commit(); return; }
        if (app == application_id && schema == 1) {
            create_archives(db);
            tx.commit();
            return;
        }
        if (app != 0 || schema != 0 || scalar(db, "SELECT count(*) FROM sqlite_schema") != 0)
            fail(ErrorCode::database, "not a supported Bestie metadata database");
        exec(db, R"sql(
            CREATE TABLE packages (id TEXT, version TEXT, descriptor TEXT NOT NULL, PRIMARY KEY(id, version)) WITHOUT ROWID;
            CREATE TABLE assembly (singleton INTEGER PRIMARY KEY CHECK(singleton=1), revision INTEGER NOT NULL);
            INSERT INTO assembly VALUES (1, 0);
            CREATE TABLE bindings (
                slot TEXT PRIMARY KEY, id TEXT NOT NULL, version TEXT NOT NULL, contribution TEXT NOT NULL,
                epoch INTEGER NOT NULL, FOREIGN KEY(id, version) REFERENCES packages(id, version)
            ) WITHOUT ROWID;
            PRAGMA application_id=0x42535445;
        )sql");
        create_archives(db);
        tx.commit();
    }

    static void create_archives(sqlite3* db) {
        exec(db, R"sql(
            CREATE TABLE archives (
                id TEXT, version TEXT, payload BLOB NOT NULL, PRIMARY KEY(id, version),
                FOREIGN KEY(id, version) REFERENCES packages(id, version) ON DELETE CASCADE
            ) WITHOUT ROWID;
            PRAGMA user_version=2;
        )sql");
    }
};

Error::Error(ErrorCode code, std::string message) : std::runtime_error(std::move(message)), code_(code) {}
Registry::Registry(const std::filesystem::path& db) : impl_(std::make_unique<Impl>(detail::canonical_database_path(db))) {}
Registry::~Registry() = default;

void Registry::claim_runtime() {
    if (impl_->runtime_claimed) fail(ErrorCode::busy, "database already has a runtime");
    impl_->runtime_claimed = true;
}

void Registry::release_runtime() noexcept { impl_->runtime_claimed = false; }

Package Registry::install(std::string_view descriptor) {
    return write_package(descriptor, {});
}

Package Registry::install_archive(std::span<const std::byte> bytes) {
    if (bytes.size() > max_archive_bytes) fail(ErrorCode::limit, "ZIP package exceeds resource limits");
    // Keep validation and registration on the same privately owned byte snapshot.
    const std::vector<std::byte> snapshot(bytes.begin(), bytes.end());
    const auto descriptor = detail::validate_archive(snapshot);
    return write_package(descriptor, snapshot);
}

Package Registry::write_package(std::string_view descriptor, std::span<const std::byte> archive) {
    auto* db = impl_->handle.get();
    const auto parsed = parse(db, descriptor);
    Transaction tx(db);
    if (const auto existing = manifest_for(db, parsed.package)) {
        if (*existing != descriptor) fail(ErrorCode::conflict, "different descriptor already uses that ID and version");
        Statement matching(db, "SELECT payload=?3 FROM archives WHERE id=?1 AND version=?2");
        bind_package(matching, parsed.package);
        matching.bind_blob(3, archive);
        const bool has_archive = matching.row();
        if (has_archive != !archive.empty() || (has_archive && matching.number(0) != 1))
            fail(ErrorCode::conflict, "installed package content does not match");
    } else {
        if (scalar(db, "SELECT count(*) FROM packages") >= max_packages) fail(ErrorCode::limit, "too many installed versions");
        if (!archive.empty() && scalar(db, "SELECT coalesce(sum(length(payload)),0) FROM archives") >
                                    static_cast<Revision>(max_archive_storage_bytes - archive.size()))
            fail(ErrorCode::limit, "archive storage quota exceeded");
        Statement insert(db, "INSERT INTO packages VALUES(?1,?2,?3)");
        bind_package(insert, parsed.package);
        insert.bind(3, descriptor);
        insert.run();
        if (!archive.empty()) {
            Statement store(db, "INSERT INTO archives VALUES(?1,?2,?3)");
            bind_package(store, parsed.package);
            store.bind_blob(3, archive);
            store.run();
        }
    }
    tx.commit();
    return parsed.package;
}

std::vector<InstalledPackage> Registry::installed() const {
    Statement stmt(impl_->handle.get(), R"sql(
        SELECT packages.id, packages.version, length(archives.payload)
        FROM packages LEFT JOIN archives USING(id, version) ORDER BY packages.id, packages.version
    )sql");
    std::vector<InstalledPackage> out;
    while (stmt.row()) {
        std::optional<std::size_t> bytes;
        if (!stmt.null(2)) bytes = static_cast<std::size_t>(stmt.number(2));
        out.push_back({{stmt.text(0), stmt.text(1)}, bytes});
    }
    return out;
}

Assembly Registry::assembly() const {
    auto* db = impl_->handle.get();
    Transaction tx(db, false);
    Assembly out{revision(db), {}};
    for (const auto& [slot, entry] : active(db)) out.bindings.push_back(entry.binding);
    tx.commit();
    return out;
}

RuntimePlan Registry::runtime_plan() const {
    auto* db = impl_->handle.get();
    Transaction tx(db, false);
    RuntimePlan plan{revision(db), {}};
    const auto bindings = active(db);
    std::map<std::pair<std::string, std::string>, Manifest> manifests;
    std::set<std::string> visiting, emitted;
    const auto visit = [&](const auto& self, const std::string& slot) -> void {
        if (emitted.contains(slot)) return;
        if (!visiting.insert(slot).second) fail(ErrorCode::dependency, "dependency cycle in stored assembly");
        const auto item = bindings.find(slot);
        if (item == bindings.end()) fail(ErrorCode::dependency, "provider missing from stored assembly");
        const auto& binding = item->second.binding;
        const auto key = std::pair{binding.package.id, binding.package.version};
        auto manifest = manifests.find(key);
        if (manifest == manifests.end()) {
            const auto descriptor = manifest_for(db, binding.package);
            if (!descriptor) fail(ErrorCode::dependency, "package missing from stored assembly");
            manifest = manifests.emplace(key, parse(db, *descriptor)).first;
        }
        const auto contribution = manifest->second.contributes.find(binding.contribution);
        if (contribution == manifest->second.contributes.end())
            fail(ErrorCode::dependency, "contribution missing from stored assembly");
        RuntimeBinding node{{slot, item->second.epoch}, binding.package, {}};
        for (const auto& requirement : contribution->second.needs) {
            self(self, requirement.first);
            node.providers.push_back(requirement.first);
        }
        plan.bindings.push_back(std::move(node));
        visiting.erase(slot);
        emitted.insert(slot);
    };
    for (const auto& item : bindings) visit(visit, item.first);
    tx.commit();
    return plan;
}

Revision Registry::configure(Revision expected, std::vector<Binding> candidate) {
    if (impl_->runtime_claimed) fail(ErrorCode::busy, "change the assembly through its runtime");
    return configure_owned(expected, std::move(candidate));
}

Revision Registry::configure_owned(Revision expected, std::vector<Binding> candidate) {
    if (candidate.size() > max_bindings) fail(ErrorCode::limit, "too many bindings");
    auto* db = impl_->handle.get();
    Transaction tx(db);
    const Revision current = revision(db);
    if (current != expected) fail(ErrorCode::conflict, "stale assembly revision");
    const auto old = active(db);
    std::map<std::string, std::pair<Binding, Contribution>> entries;
    std::map<std::pair<std::string, std::string>, Manifest> manifests;
    for (auto& binding : candidate) {
        validate_package(binding.package);
        if (!identifier(binding.slot) || !identifier(binding.contribution) || entries.contains(binding.slot))
            fail(ErrorCode::invalid, "invalid or duplicate binding");
        const auto key = std::pair{binding.package.id, binding.package.version};
        auto item = manifests.find(key);
        if (item == manifests.end()) {
            const auto descriptor = manifest_for(db, binding.package);
            if (!descriptor) fail(ErrorCode::dependency, "package not installed: " + binding.package.id);
            item = manifests.emplace(key, parse(db, *descriptor)).first;
        }
        const auto contribution = item->second.contributes.find(binding.contribution);
        if (contribution == item->second.contributes.end()) fail(ErrorCode::dependency, "unknown contribution: " + binding.contribution);
        const auto slot = binding.slot;
        entries.emplace(slot, std::pair{std::move(binding), contribution->second});
    }

    // Provider-first DFS, propagating changes only through the declared graph.
    std::set<std::string> visiting;
    std::map<std::string, bool> changed;
    const auto visit = [&](const auto& self, const std::string& slot) -> bool {
        if (const auto done = changed.find(slot); done != changed.end()) return done->second;
        if (!visiting.insert(slot).second) fail(ErrorCode::dependency, "dependency cycle at slot: " + slot);
        const auto& [binding, contribution] = entries.at(slot);
        const auto previous = old.find(slot);
        bool different = previous == old.end() || previous->second.binding != binding;
        for (const auto& [need, contract] : contribution.needs) {
            const auto provider = entries.find(need);
            if (provider == entries.end() || provider->second.second.contract != contract)
                fail(ErrorCode::dependency, slot + " requires " + need + " (" + contract + ")");
            different = self(self, need) || different;
        }
        visiting.erase(slot);
        changed.emplace(slot, different);
        return different;
    };
    bool any = old.size() != entries.size();
    for (const auto& entry : entries) any = visit(visit, entry.first) || any;
    if (!any) { tx.commit(); return current; }
    if (current == std::numeric_limits<Revision>::max()) fail(ErrorCode::limit, "assembly revision exhausted");
    const Revision next = current + 1;
    exec(db, "DELETE FROM bindings");
    for (const auto& [slot, entry] : entries) {
        Statement insert(db, "INSERT INTO bindings VALUES(?1,?2,?3,?4,?5)");
        insert.bind(1, slot);
        bind_package(insert, entry.first.package, 2);
        insert.bind(4, entry.first.contribution);
        insert.bind(5, changed.at(slot) ? next : old.at(slot).epoch);
        insert.run();
    }
    Statement update(db, "UPDATE assembly SET revision=?1 WHERE singleton=1");
    update.bind(1, next);
    update.run();
    tx.commit();
    return next;
}

bool Registry::uninstall(const Package& package) {
    if (impl_->runtime_claimed) fail(ErrorCode::busy, "uninstall through the runtime");
    return uninstall_owned(package);
}

bool Registry::uninstall_owned(const Package& package) {
    validate_package(package);
    auto* db = impl_->handle.get();
    Transaction tx(db);
    {
        Statement stmt(db, "SELECT slot FROM bindings WHERE id=?1 AND version=?2 ORDER BY slot LIMIT 1");
        bind_package(stmt, package);
        if (stmt.row()) fail(ErrorCode::in_use, "version is bound to slot: " + stmt.text(0));
    }
    Statement stmt(db, "DELETE FROM packages WHERE id=?1 AND version=?2");
    bind_package(stmt, package);
    stmt.run();
    const bool removed = sqlite3_changes(db) != 0;
    tx.commit();
    return removed;
}

void Registry::compact() { exec(impl_->handle.get(), "VACUUM"); }

std::optional<Lease> Registry::lease(std::string_view slot) const {
    if (!identifier(slot)) fail(ErrorCode::invalid, "invalid slot ID");
    Statement stmt(impl_->handle.get(), "SELECT epoch FROM bindings WHERE slot=?1");
    stmt.bind(1, slot);
    if (!stmt.row()) return std::nullopt;
    return Lease{std::string(slot), stmt.number(0)};
}

bool Registry::is_current(const Lease& lease_value) const {
    const auto found = lease(lease_value.slot);
    return found && found->epoch == lease_value.epoch;
}

} // namespace bestie::plugin
