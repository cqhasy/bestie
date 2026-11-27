#include <bestie/plugin/worker.hpp>

#include <fstream>
#include <future>
#include <iostream>
#include <random>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <sys/wait.h>
#endif

namespace bp = bestie::plugin;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("bestie worker " + std::to_string(std::random_device{}()));
    TempDir() { check(fs::create_directory(path), "cannot create worker fixture directory"); }
    ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
};

std::string utf8(const fs::path& path) {
    const auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}

struct WorkerProbe {
    explicit WorkerProbe(int pid) {
        if (pid <= 0) return;
#ifdef _WIN32
        handle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
#else
        child = pid;
#endif
    }
    ~WorkerProbe() {
#ifdef _WIN32
        if (handle) CloseHandle(handle);
#endif
    }
    WorkerProbe(const WorkerProbe&) = delete;
    WorkerProbe& operator=(const WorkerProbe&) = delete;
    bool released() const {
#ifdef _WIN32
        return handle && WaitForSingleObject(handle, 0) == WAIT_OBJECT_0;
#else
        if (child <= 0) return false;
        int unused{};
        return waitpid(child, &unused, WNOHANG) == -1 && errno == ECHILD;
#endif
    }
private:
#ifdef _WIN32
    HANDLE handle{};
#else
    int child{};
#endif
};

int await_pid(const fs::path& marker) {
    const auto deadline = std::chrono::steady_clock::now() + 4s;
    do {
        int pid{};
        if (std::ifstream(marker) >> pid && pid > 0) return pid;
        std::this_thread::sleep_for(5ms);
    } while (std::chrono::steady_clock::now() < deadline);
    return 0;
}

void test(const fs::path& root, const fs::path& worker) {
    bp::Registry registry(root / "host.db");
    const auto package = registry.install(R"({"schemaVersion":1,"id":"test.worker","version":"1.0.0","contributions":[{"id":"worker","interface":"worker.v1"}]})");
    bp::Runtime runtime(registry);
    const std::vector<bp::Binding> bindings{{"worker", package, "worker"}};
    check(runtime.configure(0, bindings).pending_cleanup.empty(), "could not configure worker scope");
    const auto first = runtime.ticket("worker").value();
    std::string output;
    int deliveries = 0;
    const auto sink = [&](std::string_view value) { output = value; ++deliveries; };
    const std::string expected = "literal \"quotes\" and backslash \\";
    check(bp::run_trusted_worker(runtime, first, {worker, {"output", expected}}, 2s, sink) == bp::WorkerOutcome::delivered &&
          output == expected && deliveries == 1, "successful worker could not deliver exact output");
    check(bp::run_trusted_worker(runtime, first, {worker, {"crash"}}, 2s, sink) == bp::WorkerOutcome::failed &&
          deliveries == 1, "abnormal exit leaked partial output");
    check(bp::run_trusted_worker(runtime, first, {worker, {"large"}}, 2s, sink) == bp::WorkerOutcome::output_limit &&
          deliveries == 1, "output quota did not fail closed");
    check(bp::run_trusted_worker(runtime, first, {root / "missing-worker", {}}, 2s, sink) == bp::WorkerOutcome::start_failed &&
          deliveries == 1, "missing worker did not report launch failure");
    // Launch failures must return their effect slots, not exhaust the scope quota.
    for (int i = 0; i < 130; ++i) {
        check(bp::run_trusted_worker(runtime, first, {root / "missing-worker", {}}, 2s, sink) == bp::WorkerOutcome::start_failed,
              "exhausted effect budget from failed launches");
    }

    const auto timed_marker = root / "timed child.txt";
    const auto started = std::chrono::steady_clock::now();
    auto timed = std::async(std::launch::async, [&] {
        return bp::run_trusted_worker(runtime, first, {worker, {"wait", utf8(timed_marker)}}, 2s, sink);
    });
    const int timed_pid = await_pid(timed_marker);
    const WorkerProbe timed_probe(timed_pid);
    check(timed.get() == bp::WorkerOutcome::timed_out && timed_probe.released() && deliveries == 1 &&
          std::chrono::steady_clock::now() - started < 5s, "deadline did not terminate/reap child or leaked output");

    const auto revoked_marker = root / "revoked child.txt";
    auto old = std::async(std::launch::async, [&] {
        return bp::run_trusted_worker(runtime, first, {worker, {"wait", utf8(revoked_marker)}}, 9s, sink);
    });
    const int old_pid = await_pid(revoked_marker);
    const WorkerProbe old_probe(old_pid);
    check(runtime.configure(1, {}).pending_cleanup.empty(), "revocation failed to stop worker");
    check(runtime.configure(2, bindings).pending_cleanup.empty(), "could not reopen replaced worker scope");
    check(old.get() == bp::WorkerOutcome::revoked && old_probe.released() && deliveries == 1,
          "old child not reaped or late output was delivered");
    check(bp::run_trusted_worker(runtime, first, {worker, {"output", "stale"}}, 2s, sink) == bp::WorkerOutcome::revoked &&
          deliveries == 1, "revoked ticket launched a second worker");
    check(bp::run_trusted_worker(runtime, runtime.ticket("worker").value(), {worker, {"output", "new"}}, 2s, sink) ==
          bp::WorkerOutcome::delivered && output == "new" && deliveries == 2, "replacement scope could not deliver");
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        const TempDir temp;
        test(temp.path, fs::absolute(argv[1]));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
