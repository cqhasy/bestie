#pragma once

#include <bestie/plugin/runtime.hpp>

#include <chrono>

namespace bestie::plugin {

// Host-only launch description. Must come from trusted application wiring, not
// a plugin descriptor, archive, model, UI input, PATH lookup, or shell command.
struct TrustedProgram {
    std::filesystem::path executable;
    std::vector<std::string> arguments; // UTF-8, host supplied.
};

enum class WorkerOutcome { delivered, revoked, timed_out, failed, output_limit, start_failed, cleanup_pending };

// Runs one short, direct trusted worker to completion. Call off the UI thread.
// Exit zero and bounded stdout are delivered synchronously via Runtime::publish;
// a stale ticket or any other outcome never delivers (even partial) stdout.
// The Runtime must outlive this method and sink. The trusted worker must not
// spawn descendants; the host must not reap its child from another handler.
// This is not a sandbox or a guarantee of cleanup after abrupt host death.
[[nodiscard]] WorkerOutcome run_trusted_worker(Runtime& runtime, const Runtime::Ticket& ticket,
                                               const TrustedProgram& program,
                                               std::chrono::milliseconds timeout,
                                               const std::function<void(std::string_view)>& sink);

} // namespace bestie::plugin
