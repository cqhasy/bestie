#include <bestie/plugin/runtime.hpp>

#include <algorithm>
#include <limits>
#include <mutex>
#include <utility>

namespace bestie::plugin {
namespace {
constexpr std::size_t max_effects_per_scope = 128;
}

struct Runtime::Scope {
    explicit Scope(RuntimeBinding binding) : spec(std::move(binding)) {}
    RuntimeBinding spec;
    bool open = true; // Only read/written under gate.
    struct Entry { std::uint64_t id; std::function<bool()> undo; };
    std::vector<Entry> undo;
    std::uint64_t sequence{};
};

struct Runtime::Impl {
    explicit Impl(Registry& registry) : registry(registry) {}
    Registry& registry;
    // Lifecycle changes are serialized separately from the gate, so a slow
    // release does not block admission/publication for unaffected scopes.
    std::mutex transition;
    mutable std::mutex gate;
    // Old provider-first order is kept until every affected scope is released.
    std::vector<std::shared_ptr<Scope>> scopes;
    bool stopped = false;
    Revision desired_revision{};

    auto find(std::string_view slot) const {
        return std::ranges::find_if(scopes, [&](const auto& scope) { return scope->spec.lease.slot == slot; });
    }

    void close_consumers() {
        for (const auto& scope : scopes) {
            for (const auto& provider : scope->spec.providers) {
                const auto found = find(provider);
                if (found == scopes.end() || !(*found)->open) { scope->open = false; break; }
            }
        }
    }

    bool admits(const std::shared_ptr<Scope>& scope) const {
        if (!scope || stopped || !scope->open) return false;
        const auto found = find(scope->spec.lease.slot);
        return found != scopes.end() && *found == scope;
    }
};

Runtime::Runtime(Registry& registry) : impl_(std::make_unique<Impl>(registry)) { registry.claim_runtime(); }
Runtime::~Runtime() {
    try {
        if (shutdown().pending_cleanup.empty()) impl_->registry.release_runtime();
        // A failed destructor cleanup keeps this Registry fail-closed; the caller
        // should use explicit shutdown/retry before disposing of a Runtime.
    } catch (...) {}
}

Runtime::Status Runtime::refresh() {
    std::lock_guard lifecycle(impl_->transition);
    // Once stopped this becomes a cleanup retry, never reopening scopes.
    if (impl_->stopped) return reconcile({impl_->desired_revision, {}}, true);
    return reconcile(impl_->registry.runtime_plan(), false);
}

Runtime::Status Runtime::configure(Revision expected, std::vector<Binding> candidate) {
    std::lock_guard lifecycle(impl_->transition);
    if (impl_->stopped) throw Error(ErrorCode::conflict, "runtime is stopped");
    RuntimePlan plan;
    {
        std::lock_guard admission(impl_->gate);
        // No host call can commit a result during the DB write and gate close.
        const auto revision = impl_->registry.configure_owned(expected, std::move(candidate));
        try {
            plan = impl_->registry.runtime_plan();
        } catch (...) {
            impl_->desired_revision = revision;
            for (const auto& scope : impl_->scopes) scope->open = false;
            throw;
        }
        for (const auto& scope : impl_->scopes) {
            const auto next = std::ranges::find_if(plan.bindings, [&](const auto& node) {
                return node.lease.slot == scope->spec.lease.slot;
            });
            if (next == plan.bindings.end() || next->lease.epoch != scope->spec.lease.epoch) scope->open = false;
        }
        impl_->close_consumers();
    }
    return reconcile(std::move(plan), false);
}

Runtime::Status Runtime::shutdown() {
    std::lock_guard lifecycle(impl_->transition);
    return reconcile({impl_->desired_revision, {}}, true);
}

bool Runtime::uninstall(const Package& package) {
    std::lock_guard lifecycle(impl_->transition);
    std::lock_guard admission(impl_->gate);
    if (std::ranges::any_of(impl_->scopes, [&](const auto& scope) { return scope->spec.package == package; }))
        throw Error(ErrorCode::in_use, "version still has an active or retiring scope");
    return impl_->registry.uninstall_owned(package);
}

Runtime::Status Runtime::reconcile(RuntimePlan plan, bool closing) {
    std::vector<std::shared_ptr<Scope>> retiring;
    {
        std::lock_guard admission(impl_->gate);
        impl_->stopped = impl_->stopped || closing;
        impl_->desired_revision = plan.revision;
        for (const auto& scope : impl_->scopes) {
            const auto next = std::ranges::find_if(plan.bindings, [&](const auto& node) {
                return node.lease.slot == scope->spec.lease.slot;
            });
            if (next == plan.bindings.end() || next->lease.epoch != scope->spec.lease.epoch) scope->open = false;
        }
        impl_->close_consumers();
        for (auto it = impl_->scopes.rbegin(); it != impl_->scopes.rend(); ++it)
            if (!(*it)->open) retiring.push_back(*it);
    }

    for (const auto& scope : retiring) {
        // Only this transition can touch the inverses now that admission is closed.
        while (!scope->undo.empty()) {
            bool released = false;
            try { released = scope->undo.back().undo(); } catch (...) {}
            if (!released) {
                Status pending{plan.revision, {}};
                std::lock_guard admission(impl_->gate);
                for (const auto& remaining : impl_->scopes)
                    if (!remaining->open) pending.pending_cleanup.push_back(remaining->spec.lease.slot);
                return pending;
            }
            scope->undo.pop_back();
        }
        std::lock_guard admission(impl_->gate);
        std::erase(impl_->scopes, scope);
    }

    std::lock_guard admission(impl_->gate);
    // A previously unrelated scope can fault while inverses run. Do not reopen
    // that scope or admit a provider/consumer replacement until a retry cleans it.
    Status pending{plan.revision, {}};
    for (const auto& scope : impl_->scopes)
        if (!scope->open) pending.pending_cleanup.push_back(scope->spec.lease.slot);
    if (!pending.pending_cleanup.empty()) return pending;
    std::vector<std::shared_ptr<Scope>> next;
    next.reserve(plan.bindings.size());
    for (auto& node : plan.bindings) {
        const auto prior = impl_->find(node.lease.slot);
        next.push_back(prior == impl_->scopes.end() ? std::make_shared<Scope>(std::move(node)) : *prior);
    }
    impl_->scopes = std::move(next);
    return {plan.revision, {}};
}

std::optional<Runtime::Ticket> Runtime::ticket(std::string_view slot) const {
    std::lock_guard admission(impl_->gate);
    const auto found = impl_->find(slot);
    if (found == impl_->scopes.end() || !impl_->admits(*found)) return std::nullopt;
    return Ticket(*found);
}

bool Runtime::acquire(const Ticket& ticket, std::function<void()> apply, std::function<bool()> undo) {
    return track(ticket, std::move(apply), std::move(undo)).has_value();
}

std::optional<Runtime::Effect> Runtime::track(const Ticket& ticket, std::function<void()> apply,
                                              std::function<bool()> undo) {
    std::lock_guard admission(impl_->gate);
    const auto scope = ticket.scope_.lock();
    if (!impl_->admits(scope)) return std::nullopt;
    if (!apply || !undo) throw Error(ErrorCode::invalid, "an effect requires both apply and inverse");
    if (scope->undo.size() >= max_effects_per_scope || scope->sequence == std::numeric_limits<std::uint64_t>::max())
        throw Error(ErrorCode::limit, "scope effect limit reached");
    const auto id = ++scope->sequence;
    scope->undo.push_back({id, std::move(undo)});
    try {
        apply();
    } catch (...) {
        scope->open = false;
        impl_->close_consumers();
        throw;
    }
    return Effect(scope, id);
}

void Runtime::forget_released(const Effect& effect) {
    std::lock_guard admission(impl_->gate);
    const auto scope = effect.scope_.lock();
    if (impl_->admits(scope)) std::erase_if(scope->undo, [&](const auto& entry) { return entry.id == effect.id_; });
}

bool Runtime::publish(const Ticket& ticket, const std::function<void()>& sink) {
    std::lock_guard admission(impl_->gate);
    if (!impl_->admits(ticket.scope_.lock())) return false;
    sink();
    return true;
}

} // namespace bestie::plugin
