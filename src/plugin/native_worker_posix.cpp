#include "native_worker.hpp"

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace bestie::plugin::detail {
namespace {
struct Fd {
    int fd = -1;
    ~Fd() { if (fd >= 0) close(fd); }
};
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
struct Actions {
    posix_spawn_file_actions_t actions;
    const bool initialized = posix_spawn_file_actions_init(&actions) == 0;
    ~Actions() { if (initialized) posix_spawn_file_actions_destroy(&actions); }
};
struct Attributes {
    posix_spawnattr_t attributes;
    const bool initialized = posix_spawnattr_init(&attributes) == 0;
    ~Attributes() { if (initialized) posix_spawnattr_destroy(&attributes); }
};

bool normalize(Fd& fd) {
    const auto duplicate = fcntl(fd.fd, F_DUPFD_CLOEXEC, 3);
    if (duplicate < 0) return false;
    close(fd.fd);
    fd.fd = duplicate;
    return true;
}
#endif
} // namespace

struct NativeWorker::Impl {
    Fd output;
    pid_t pid = -1;
    Exit status = Exit::unknown;
};

NativeWorker::NativeWorker() : impl_(std::make_unique<Impl>()) {}
NativeWorker::~NativeWorker() { terminate(); static_cast<void>(poll()); }

bool NativeWorker::start(const TrustedProgram& program) {
    // The production Unix target is macOS. Fail closed on POSIX platforms
    // where spawn cannot exclude all other host file descriptors atomically.
#ifndef POSIX_SPAWN_CLOEXEC_DEFAULT
    static_cast<void>(program);
    return false;
#else
    auto executable = program.executable.native();
    auto args = program.arguments;
    std::vector<char*> argv{executable.data()};
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    char* env[] = {nullptr}; // Do not pass host secrets or shell settings.

    int endpoints[2];
    if (pipe(endpoints) != 0) return false;
    Fd input{endpoints[0]}, output{endpoints[1]};
    if (!normalize(input) || !normalize(output) || fcntl(input.fd, F_SETFL, O_NONBLOCK) == -1) return false;
    Actions actions;
    Attributes attr;
    if (!actions.initialized || !attr.initialized) return false;
    sigset_t mask;
    sigemptyset(&mask);
    if (posix_spawnattr_setsigmask(&attr.attributes, &mask) != 0 ||
        posix_spawnattr_setflags(&attr.attributes, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK) != 0 ||
        posix_spawn_file_actions_addopen(&actions.actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) != 0 ||
        posix_spawn_file_actions_addopen(&actions.actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) != 0 ||
        posix_spawn_file_actions_adddup2(&actions.actions, output.fd, STDOUT_FILENO) != 0) return false;
    pid_t pid{};
    if (posix_spawn(&pid, executable.c_str(), &actions.actions, &attr.attributes, argv.data(), env) != 0) return false;
    impl_->pid = pid;
    impl_->status = Exit::running;
    impl_->output.fd = input.fd;
    input.fd = -1;
    return true;
#endif
}

NativeWorker::Read NativeWorker::read(std::span<char> buffer) noexcept {
    const auto count = ::read(impl_->output.fd, buffer.data(), buffer.size());
    if (count >= 0) return {static_cast<std::size_t>(count), true};
    return {0, errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR};
}

NativeWorker::Exit NativeWorker::poll() noexcept {
    if (impl_->pid <= 0) return impl_->status;
    int status{};
    const auto pid = waitpid(impl_->pid, &status, WNOHANG);
    if (pid == 0 || (pid == -1 && errno == EINTR)) return Exit::running;
    if (pid == -1 && errno != ECHILD) return Exit::unknown;
    // Once waitpid reaps the direct child, never signal that numeric PID again.
    impl_->pid = -1;
    impl_->status = pid != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? Exit::success : Exit::failure;
    return impl_->status;
}

void NativeWorker::terminate() noexcept {
    if (poll() == Exit::running) static_cast<void>(kill(impl_->pid, SIGKILL));
}
} // namespace bestie::plugin::detail
