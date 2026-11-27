#include <bestie/plugin/registry.hpp>

#include <sqlite3.h>

#include <fstream>
#include <iostream>
#include <random>

namespace bp = bestie::plugin;
namespace fs = std::filesystem;

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class F> void rejects(bp::ErrorCode code, F effect) {
    try { effect(); }
    catch (const bp::Error& error) { if (error.code() == code) return; throw; }
    throw std::runtime_error("expected operation to be rejected");
}

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("bestie-registry-test-" + std::to_string(std::random_device{}()));
    TempDir() { check(fs::create_directory(path), "cannot create isolated fixture directory"); }
    ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
};

void inject(const fs::path& path, const char* sql) {
    const auto filename = path.u8string();
    sqlite3* db{};
    const int opened = sqlite3_open(reinterpret_cast<const char*>(filename.c_str()), &db);
    const int result = opened == SQLITE_OK ? sqlite3_exec(db, sql, nullptr, nullptr, nullptr) : opened;
    sqlite3_close(db);
    check(result == SQLITE_OK, "could not inject test fault");
}

constexpr auto disk1 = R"({"schemaVersion":1,"id":"test.disk","version":"1.0.0","contributions":[{"id":"store","interface":"store.v1"}]})";
constexpr auto disk2 = R"({"schemaVersion":1,"id":"test.disk","version":"2.0.0","contributions":[{"id":"store","interface":"store.v1"}]})";
constexpr auto runner = R"({"schemaVersion":1,"id":"test.runner","version":"1.0.0","contributions":[{"id":"harness","interface":"harness.v1","requires":[{"slot":"memory","interface":"memory.v1"}]},{"id":"memory","interface":"memory.v1","requires":[{"slot":"store","interface":"store.v1"}]}]})";
constexpr auto avatar = R"({"schemaVersion":1,"id":"test.avatar","version":"1.0.0","contributions":[{"id":"fox","interface":"avatar.v1"}]})";
constexpr auto cycle = R"({"schemaVersion":1,"id":"test.cycle","version":"1.0.0","contributions":[{"id":"a","interface":"a.v1","requires":[{"slot":"b","interface":"b.v1"}]},{"id":"b","interface":"b.v1","requires":[{"slot":"a","interface":"a.v1"}]}]})";

void test_lifecycle(const fs::path& home) {
    const auto path = home / "host.db";
    const auto user = home / "user-record.txt";
    std::ofstream(user) << "synthetic memory";
    bp::Lease changed_lease;
    {
        bp::Registry host(path);
        check(host.assembly().bindings.empty() && host.assembly().revision == 0, "host is not empty");
        const auto v1 = host.install(disk1);
        const auto v2 = host.install(disk2);
        const auto harness = host.install(runner);
        const auto fox = host.install(avatar);
        const auto cyclic = host.install(cycle);
        check(host.install(disk1) == v1 && host.installed().size() == 5, "install is not idempotent");
        rejects(bp::ErrorCode::conflict, [&] { host.install(std::string(disk1) + ' '); });
        rejects(bp::ErrorCode::invalid, [&] { host.install("{\"id\":\"wrong\"}"); });
        rejects(bp::ErrorCode::invalid, [&] {
            host.install(R"({"schemaVersion":1,"id":"test.duplicate","\u0069d":"test.other","version":"1.0.0","contributions":[{"id":"store","interface":"store.v1"}]})");
        });
        rejects(bp::ErrorCode::invalid, [&] { host.install(std::string(disk1) + '\0'); });
        rejects(bp::ErrorCode::limit, [&] { host.install(std::string(bp::max_manifest_bytes + 1, ' ')); });
        check(host.assembly().bindings.empty(), "install activated a contribution");
        rejects(bp::ErrorCode::dependency, [&] { host.configure(0, {{"a", cyclic, "a"}, {"b", cyclic, "b"}}); });
        rejects(bp::ErrorCode::dependency, [&] { host.configure(0, {{"harness", harness, "harness"}}); });
        rejects(bp::ErrorCode::dependency, [&] {
            host.configure(0, {{"harness", harness, "harness"}, {"memory", fox, "fox"}});
        });
        std::vector<bp::Binding> state{{"harness", harness, "harness"}, {"memory", harness, "memory"},
                                       {"store", v1, "store"}, {"appearance", fox, "fox"}};
        check(host.configure(0, state) == 1, "first activation failed");
        check(host.configure(1, state) == 1, "equivalent activation changed revision");
        rejects(bp::ErrorCode::in_use, [&] { host.uninstall(v1); });
        const auto prior = host.assembly();
        const auto old_harness = host.lease("harness").value();
        const auto old_memory = host.lease("memory").value();
        const auto old_store = host.lease("store").value();
        const auto old_appearance = host.lease("appearance").value();
        state[2].package = v2;
        inject(path, "CREATE TRIGGER test_abort BEFORE INSERT ON bindings WHEN NEW.slot='store' BEGIN SELECT RAISE(ABORT, 'test failure'); END");
        rejects(bp::ErrorCode::database, [&] { host.configure(1, state); });
        check(host.assembly().revision == 1 && host.assembly().bindings == prior.bindings && host.is_current(old_store),
              "failed write left a partial config");
        inject(path, "DROP TRIGGER test_abort");
        rejects(bp::ErrorCode::busy, [&] { bp::Registry second(path); });
        check(host.configure(1, state) == 2, "switch failed");
        rejects(bp::ErrorCode::conflict, [&] { host.configure(1, prior.bindings); });
        check(!host.is_current(old_store) && !host.is_current(old_memory) && !host.is_current(old_harness),
              "provider changes did not revoke transitive leases");
        check(host.is_current(old_appearance), "unrelated appearance lost its lease");
        check(host.uninstall(v1) && !host.uninstall(v1), "metadata uninstall is not idempotent");
        check(host.configure(2, {}) == 3, "empty assembly failed");
        check(!host.is_current(old_appearance), "lease survived removal");
        check(host.configure(3, state) == 4 && !host.is_current(old_appearance), "old lease revived after reactivation");
        changed_lease = host.lease("store").value();
    }
    bp::Registry recovered(path);
    check(recovered.assembly().revision == 4 && recovered.is_current(changed_lease), "assembly did not persist");
    check(recovered.configure(4, {}) == 5, "cannot return to empty host");
    check(recovered.uninstall({"test.disk", "2.0.0"}), "cannot uninstall unbound storage");
    std::string data;
    std::getline(std::ifstream(user), data);
    check(data == "synthetic memory", "uninstall touched product data");
}
} // namespace

int main() {
    try {
        const TempDir temp;
        test_lifecycle(temp.path);
        const auto foreign = temp.path / "foreign.db";
        inject(foreign, "CREATE TABLE product_data (content TEXT)");
        rejects(bp::ErrorCode::database, [&] { bp::Registry incorrect(foreign); });
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
