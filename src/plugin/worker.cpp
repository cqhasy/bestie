#include <bestie/plugin/worker.hpp>

#include "native_worker.hpp"

#include <array>
#include <mutex>
#include <thread>

namespace bestie::plugin {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Exit = detail::NativeWorker::Exit;
constexpr auto polling = 4ms;
constexpr auto stop_budget = 1s;
constexpr std::size_t max_output = 64 * 1024;

bool reaped(Exit state) { return state == Exit::success || state == Exit::failure; }

struct Job {
    std::mutex lock;
    detail::NativeWorker child;
    bool launched = false;
    bool revoked = false;

    bool stop() {
        const auto until = Clock::now() + stop_budget;
        do {
            {
                std::lock_guard guard(lock);
                revoked = true;
                if (!launched || reaped(child.poll())) return true;
                child.terminate();
            }
            std::this_thread::sleep_for(polling);
        } while (Clock::now() < until);
        return false;
    }
};
} // namespace

WorkerOutcome run_trusted_worker(Runtime& runtime, const Runtime::Ticket& ticket,
                                 const TrustedProgram& program, std::chrono::milliseconds timeout,
                                 const std::function<void(std::string_view)>& sink) {
    if (timeout <= 0ms || timeout > 5min || !program.executable.is_absolute() || !sink ||
        program.executable.native().find(std::filesystem::path::value_type{}) != std::filesystem::path::string_type::npos ||
        program.arguments.size() > 32)
        throw Error(ErrorCode::invalid, "invalid trusted worker launch configuration");
    for (const auto& arg : program.arguments)
        if (arg.size() > 1024 || arg.find('\0') != std::string::npos)
            throw Error(ErrorCode::invalid, "invalid trusted worker argument");

    std::string output;
    output.reserve(max_output); // Avoid allocation failure after a process has started.
    const auto job = std::make_shared<Job>();
    const auto deadline = Clock::now() + timeout;
    bool expired_before_launch = false;
    const auto effect = runtime.track(ticket, [&] {
        expired_before_launch = Clock::now() >= deadline;
        if (!expired_before_launch) job->launched = job->child.start(program);
    }, [job] { return job->stop(); });
    if (!effect) return WorkerOutcome::revoked;
    if (!job->launched) {
        runtime.forget_released(*effect);
        return expired_before_launch ? WorkerOutcome::timed_out : WorkerOutcome::start_failed;
    }

    std::array<char, 4096> buffer{};
    auto outcome = WorkerOutcome::failed;
    for (;;) {
        bool more_data = false;
        {
            std::lock_guard guard(job->lock);
            if (job->revoked) return WorkerOutcome::revoked; // The retiring scope owns cleanup.
            if (Clock::now() >= deadline) { outcome = WorkerOutcome::timed_out; break; }
            const auto state = job->child.poll();
            if (state == Exit::failure || state == Exit::unknown) break;
            const auto next = job->child.read(buffer);
            if (!next.ok) break;
            if (next.size > max_output - output.size()) { outcome = WorkerOutcome::output_limit; break; }
            output.append(buffer.data(), next.size);
            more_data = next.size != 0;
            if (!more_data && state == Exit::success) { outcome = WorkerOutcome::delivered; break; }
        }
        if (!more_data) std::this_thread::sleep_for(polling);
    }

    // Never hold the job mutex while entering the runtime gate.
    if (!job->stop()) return WorkerOutcome::cleanup_pending; // Keep inverse for retry on retirement.
    runtime.forget_released(*effect);
    if (outcome == WorkerOutcome::delivered) {
        if (!runtime.publish(ticket, [&] {
            if (Clock::now() >= deadline) outcome = WorkerOutcome::timed_out;
            else sink(output);
        })) return WorkerOutcome::revoked;
    }
    return outcome;
}
} // namespace bestie::plugin
