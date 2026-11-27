#pragma once

#include <bestie/plugin/registry.hpp>

#include <functional>

namespace bestie::plugin {

// A host-only, in-process broker for bounded native adapters. Not a sandbox or
// third-party plugin interface. All host callbacks must be bounded and must not
// call this broker. Admission and synchronous publication run under one gate.
class Runtime {
    struct Scope;
    struct Impl;
public:
    class Ticket {
    public:
        Ticket() = default;
    private:
        friend class Runtime;
        explicit Ticket(const std::shared_ptr<Scope>& scope) : scope_(scope) {}
        std::weak_ptr<Scope> scope_;
    };

    class Effect {
    public:
        Effect() = default;
    private:
        friend class Runtime;
        Effect(const std::shared_ptr<Scope>& scope, std::uint64_t id) : scope_(scope), id_(id) {}
        std::weak_ptr<Scope> scope_;
        std::uint64_t id_{};
    };

    struct Status {
        Revision desired_revision{};
        std::vector<std::string> pending_cleanup;
    };

    explicit Runtime(Registry& registry);
    ~Runtime(); // Best effort only; explicitly shutdown() to observe failures.
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Registry must outlive Runtime. A second Runtime is refused. Change the
    // assembly or uninstall only through this broker; serialize any other
    // direct Registry calls against the broker's lifecycle calls.
    // Call refresh() after construction to materialize a persisted assembly.
    [[nodiscard]] Status refresh();
    // A successful desired-state commit is not rolled back if cleanup blocks
    // reconciliation. Read pending_cleanup, and retry via refresh().
    [[nodiscard]] Status configure(Revision expected, std::vector<Binding> candidate);
    // Retries pending cleanup; permanently stops admission after the first call.
    [[nodiscard]] Status shutdown();
    // Refuses to remove a version while any scope, including a retiring one,
    // still references it. Registry also rejects versions in the desired assembly.
    bool uninstall(const Package& package);

    [[nodiscard]] std::optional<Ticket> ticket(std::string_view slot) const;
    // Commits a host-owned effect and records its inverse *before* applying it.
    // False means admission was rejected. On an apply exception, close this
    // scope and its consumers; refresh/shutdown then undo even a partial apply.
    // Undo must be idempotent and return false to request a retry.
    bool acquire(const Ticket&, std::function<void()> apply, std::function<bool()> undo);
    // Only for supervised host resources that can finish before revocation.
    [[nodiscard]] std::optional<Effect> track(const Ticket&, std::function<void()> apply,
                                              std::function<bool()> undo);
    // Forget the inverse after the host has independently confirmed release.
    // No change if retirement now owns the inverse.
    void forget_released(const Effect&);
    // Synchronously commits a result to a bounded host sink. Queuing unguarded
    // work for later delivery in that sink is not a valid publication.
    bool publish(const Ticket&, const std::function<void()>& sink);

private:
    Status reconcile(RuntimePlan plan, bool closing);
    std::unique_ptr<Impl> impl_;
};

} // namespace bestie::plugin
