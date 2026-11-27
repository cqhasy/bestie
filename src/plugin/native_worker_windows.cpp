#include "native_worker.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <utility>

namespace bestie::plugin::detail {
namespace {
struct Handle {
    HANDLE handle{};
    ~Handle() { if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};

std::wstring wide(const std::string& text) {
    if (text.empty()) return {};
    const int length = static_cast<int>(text.size());
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
    if (count == 0) throw Error(ErrorCode::invalid, "trusted worker argument is not UTF-8");
    std::wstring converted(count, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, converted.data(), count))
        throw Error(ErrorCode::invalid, "cannot convert trusted worker argument");
    return converted;
}

std::wstring quote(std::wstring_view argument) {
    std::wstring result(1, L'"');
    std::size_t slashes = 0;
    for (const auto ch : argument) {
        if (ch == L'\\') { ++slashes; continue; }
        result.append(ch == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        result += ch;
    }
    result.append(slashes * 2, L'\\');
    result += L'"';
    return result;
}

struct Attributes {
    LPPROC_THREAD_ATTRIBUTE_LIST list{};
    void* memory{};
    bool initialize() {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
        if (!size) return false;
        memory = HeapAlloc(GetProcessHeap(), 0, size);
        if (!memory) return false;
        auto* data = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory);
        if (!InitializeProcThreadAttributeList(data, 2, 0, &size)) return false;
        list = data;
        return true;
    }
    ~Attributes() {
        if (list) DeleteProcThreadAttributeList(list);
        if (memory) HeapFree(GetProcessHeap(), 0, memory);
    }
};
} // namespace

struct NativeWorker::Impl {
    Handle output, process, job; // Job closes first (kill-on-close).
    Exit status = Exit::unknown;
};

NativeWorker::NativeWorker() : impl_(std::make_unique<Impl>()) {}
NativeWorker::~NativeWorker() = default;

bool NativeWorker::start(const TrustedProgram& program) {
    const auto& executable = program.executable.native();
    auto command = quote(executable);
    for (const auto& arg : program.arguments) { command += L' '; command += quote(wide(arg)); }
    if (command.size() >= 32767) return false;
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 1; // This interface is for one direct worker.
    if (!job.handle || !SetInformationJobObject(job.handle, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return false;
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    Handle input, output;
    if (!CreatePipe(&input.handle, &output.handle, &security, 0) ||
        !SetHandleInformation(input.handle, HANDLE_FLAG_INHERIT, 0)) return false;
    Handle null_in{CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr)};
    Handle null_out{CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr)};
    if (null_in.handle == INVALID_HANDLE_VALUE || null_out.handle == INVALID_HANDLE_VALUE) return false;
    std::array handles{null_in.handle, output.handle, null_out.handle};
    Attributes attrs;
    if (!attrs.initialize()) return false;
    if (!UpdateProcThreadAttribute(attrs.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(),
                                   handles.size() * sizeof(HANDLE), nullptr, nullptr) ||
        !UpdateProcThreadAttribute(attrs.list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job.handle,
                                   sizeof(HANDLE), nullptr, nullptr)) return false;
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = null_in.handle;
    start.StartupInfo.hStdOutput = output.handle;
    start.StartupInfo.hStdError = null_out.handle;
    start.lpAttributeList = attrs.list;
    PROCESS_INFORMATION process{};
    wchar_t environment[]{0, 0};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
                        environment, nullptr, &start.StartupInfo, &process)) return false;
    CloseHandle(process.hThread);
    impl_->process.handle = process.hProcess;
    impl_->job.handle = std::exchange(job.handle, nullptr);
    impl_->output.handle = std::exchange(input.handle, nullptr);
    impl_->status = Exit::running;
    return true;
}

NativeWorker::Read NativeWorker::read(std::span<char> buffer) noexcept {
    DWORD available{};
    if (!PeekNamedPipe(impl_->output.handle, nullptr, 0, nullptr, &available, nullptr))
        return {0, GetLastError() == ERROR_BROKEN_PIPE};
    if (available == 0) return {};
    DWORD count{};
    if (!ReadFile(impl_->output.handle, buffer.data(), std::min(available, static_cast<DWORD>(buffer.size())), &count, nullptr))
        return {0, GetLastError() == ERROR_BROKEN_PIPE};
    return {count, true};
}

NativeWorker::Exit NativeWorker::poll() noexcept {
    if (impl_->status != Exit::running) return impl_->status;
    const auto wait = WaitForSingleObject(impl_->process.handle, 0);
    if (wait == WAIT_TIMEOUT) return Exit::running;
    if (wait != WAIT_OBJECT_0) return Exit::unknown;
    DWORD code{};
    impl_->status = GetExitCodeProcess(impl_->process.handle, &code) && code == 0 ? Exit::success : Exit::failure;
    return impl_->status;
}

void NativeWorker::terminate() noexcept {
    if (!impl_->job.handle) return;
    static_cast<void>(TerminateJobObject(impl_->job.handle, 1));
}
} // namespace bestie::plugin::detail
