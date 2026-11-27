#include <bestie/plugin/runtime.hpp>

#include <chrono>
#include <future>
#include <iostream>
#include <random>

namespace bp = bestie::plugin;
namespace fs = std::filesystem;

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class F> void rejects(bp::ErrorCode code, F operation) {
    try { operation(); }
    catch (const bp::Error& error) { if (error.code() == code) return; throw; }
    throw std::runtime_error("expected rejection");
}

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("bestie-runtime-test-" + std::to_string(std::random_device{}()));
    TempDir() { check(fs::create_directory(path), "cannot create fixture directory"); }
    ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
};

struct Fixture {
    bp::Registry registry;
    bp::Package v1, v2, consumer, other;
    std::unique_ptr<bp::Runtime> owner;

    explicit Fixture(const fs::path& path)
        : registry(path),
          v1(registry.install(R"({"schemaVersion":1,"id":"test.provider","version":"1.0.0","contributions":[{"id":"provide","interface":"fixture.v1"}]})")),
          v2(registry.install(R"({"schemaVersion":1,"id":"test.provider","version":"2.0.0","contributions":[{"id":"provide","interface":"fixture.v1"}]})")),
          consumer(registry.install(R"({"schemaVersion":1,"id":"test.consumer","version":"1.0.0","contributions":[{"id":"consume","interface":"consumer.v1","requires":[{"slot":"z-provider","interface":"fixture.v1"}]}]})")),
          other(registry.install(R"({"schemaVersion":1,"id":"test.other","version":"1.0.0","contributions":[{"id":"independent","interface":"fixture.v1"}]})")),
          owner(std::make_unique<bp::Runtime>(registry)) {}

    std::vector<bp::Binding> bindings(const bp::Package& provider) const {
        // Lexical order does not match the dependency order.
        return {{"a-consumer", consumer, "consume"}, {"z-provider", provider, "provide"},
                {"middle", other, "independent"}};
    }
};

void dependency_order(const fs::path& dir) {
    std::vector<int> released;
    Fixture f(dir / "order.db");
    auto& rt = *f.owner;
    check(rt.refresh().desired_revision == 0, "empty runtime did not start");
    rejects(bp::ErrorCode::busy, [&] { bp::Runtime duplicate(f.registry); });
    rejects(bp::ErrorCode::busy, [&] { f.registry.configure(0, {}); });
    rejects(bp::ErrorCode::busy, [&] { f.registry.uninstall(f.v1); });
    check(!rt.ticket("z-provider"), "ticket issued for unbound provider");
    check(rt.configure(0, f.bindings(f.v1)).pending_cleanup.empty(), "could not open initial scopes");
    const auto provider = rt.ticket("z-provider").value();
    const auto consumer = rt.ticket("a-consumer").value();
    const auto other = rt.ticket("middle").value();
    for (int id : {1, 2, 3}) {
        check(rt.acquire(id == 1 ? provider : consumer, [] {}, [&, id] { released.push_back(id); return true; }),
              "could not register bounded effect");
    }
    check(rt.acquire(other, [] {}, [&] { released.push_back(4); return true; }), "independent effect rejected");
    rejects(bp::ErrorCode::dependency, [&] {
        static_cast<void>(rt.configure(1, {{"a-consumer", f.consumer, "consume"}}));
    });
    check(rt.publish(consumer, [] {}) && released.empty(), "invalid configuration changed live scopes");
    const auto status = rt.configure(1, f.bindings(f.v2));
    check(status.desired_revision == 2 && status.pending_cleanup.empty(), "replacement failed");
    check(released == std::vector<int>{3, 2, 1}, "cleanup did not reverse effects and dependencies");
    check(!rt.publish(provider, [] {}) && !rt.publish(consumer, [] {}), "stale results accepted");
    check(!rt.acquire({}, [] {}, [] { return true; }), "unissued ticket accepted");
    check(rt.publish(other, [] {}) && rt.publish(rt.ticket("a-consumer").value(), [] {}), "new or unaffected scope unavailable");
    check(rt.uninstall(f.v1), "could not remove retired version");
    check(rt.shutdown().pending_cleanup.empty(), "shutdown failed");
    check(released == std::vector<int>{3, 2, 1, 4}, "shutdown did not release independent effect once");
    check(rt.refresh().pending_cleanup.empty() && !rt.ticket("middle"), "refresh reopened stopped runtime");
    rejects(bp::ErrorCode::conflict, [&] { static_cast<void>(rt.configure(2, {})); });
}

void close_and_retry(const fs::path& dir) {
    std::promise<void> cleanup_entered, cleanup_may_finish;
    auto arrived = cleanup_entered.get_future();
    auto may_finish = cleanup_may_finish.get_future();
    int tries = 0;
    int independent_delivery = 0;
    int prior_release_count = 0;
    Fixture f(dir / "retry.db");
    auto& rt = *f.owner;
    static_cast<void>(rt.configure(0, f.bindings(f.v1)));
    const auto stale = rt.ticket("z-provider").value();
    const auto stale_consumer = rt.ticket("a-consumer").value();
    const auto unaffected = rt.ticket("middle").value();
    check(rt.acquire(stale_consumer, [] {}, [&] {
        if (++tries != 1) return true;
        cleanup_entered.set_value();
        may_finish.wait();
        return false;
    }), "could not install failing cleanup");
    check(rt.acquire(stale_consumer, [] {}, [&] { ++prior_release_count; return true; }), "could not install newer cleanup");
    auto replacing = std::async(std::launch::async, [&] { return rt.configure(1, f.bindings(f.v2)); });
    const bool started = arrived.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    bool old_result = true, old_effect = true, other_result = false, replacement_open = true;
    if (started) {
        old_result = rt.publish(stale_consumer, [] {});
        old_effect = rt.acquire(stale, [] {}, [] { return true; });
        other_result = rt.publish(unaffected, [&] { ++independent_delivery; });
        replacement_open = rt.ticket("z-provider").has_value();
    }
    cleanup_may_finish.set_value();
    const auto blocked = replacing.get();
    check(started && !old_result && !old_effect && other_result && independent_delivery == 1 && !replacement_open,
          "admission was not closed before cleanup or an unrelated scope was unavailable");
    check(blocked.desired_revision == 2 && blocked.pending_cleanup.size() == 2 && !rt.ticket("a-consumer"),
          "failed release was not reported or was replaced prematurely");
    rejects(bp::ErrorCode::in_use, [&] { rt.uninstall(f.v1); });
    check(rt.refresh().pending_cleanup.empty() && tries == 2 && prior_release_count == 1,
          "cleanup retry failed or repeated a successful inverse");
    check(rt.uninstall(f.v1) && !rt.publish(stale, [] {}) && rt.ticket("z-provider"), "old ticket revived or package still held");
}

void destructor_failure_stays_closed(const fs::path& dir) {
    Fixture f(dir / "fail-closed.db");
    static_cast<void>(f.owner->configure(0, f.bindings(f.v1)));
    const auto ticket = f.owner->ticket("z-provider").value();
    check(f.owner->acquire(ticket, [] {}, [] { return false; }), "could not add failing effect");
    check(!f.owner->shutdown().pending_cleanup.empty(), "failed shutdown looked successful");
    f.owner.reset();
    rejects(bp::ErrorCode::busy, [&] { f.registry.configure(1, {}); });
    rejects(bp::ErrorCode::busy, [&] { bp::Runtime duplicate(f.registry); });
}

void partial_apply_and_session(const fs::path& dir) {
    int state = 0;
    Fixture f(dir / "partial.db");
    auto& rt = *f.owner;
    static_cast<void>(rt.configure(0, f.bindings(f.v1)));
    const auto provider = rt.ticket("z-provider").value();
    rejects(bp::ErrorCode::conflict, [&] {
        rt.acquire(provider, [&] { ++state; throw bp::Error(bp::ErrorCode::conflict, "partial apply"); },
                   [&] { --state; return true; });
    });
    check(state == 1 && !rt.ticket("a-consumer") && !rt.publish(provider, [] {}), "partial apply did not fail closed");
    check(rt.refresh().pending_cleanup.empty() && state == 0 && !rt.publish(provider, [] {}), "partial apply was not undone");
    const auto prior = rt.ticket("z-provider").value();
    check(rt.shutdown().pending_cleanup.empty(), "cannot shut down before a new session");
    f.owner.reset();
    bp::Runtime fresh_session(f.registry);
    static_cast<void>(fresh_session.refresh());
    check(!fresh_session.publish(prior, [] {}) && fresh_session.ticket("z-provider"), "ticket carried over between runtimes");
}
} // namespace

int main() {
    try {
        const TempDir temp;
        dependency_order(temp.path);
        close_and_retry(temp.path);
        partial_apply_and_session(temp.path);
        destructor_failure_stays_closed(temp.path);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
