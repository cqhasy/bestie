#pragma once

#include <bestie/plugin/worker.hpp>

#include <span>

namespace bestie::plugin::detail {

// Single child; a caller-provided mutex serializes all access. No callbacks.
class NativeWorker {
public:
    struct Read { std::size_t size{}; bool ok = true; };
    enum class Exit { running, success, failure, unknown };

    NativeWorker();
    ~NativeWorker();
    NativeWorker(const NativeWorker&) = delete;
    NativeWorker& operator=(const NativeWorker&) = delete;

    bool start(const TrustedProgram& program); // False leaves no live child.
    Read read(std::span<char> buffer) noexcept; // Nonblocking; zero can mean no data yet.
    Exit poll() noexcept; // Retains the outcome after reaping.
    void terminate() noexcept; // Poll to confirm release.
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace bestie::plugin::detail
