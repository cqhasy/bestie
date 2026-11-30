#include "starter.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <utility>

#ifdef Q_OS_MACOS
#include <cerrno>
#include <signal.h>
#include <sys/resource.h>
#endif

namespace bestie::starter {
namespace {
constexpr qsizetype outputLimit = 8192;
#ifdef Q_OS_MACOS
// CreateNewSession puts the launched executor in a separate process group.
void killShell(QProcess* process, qint64 group) {
    const auto pid = group > 0 ? group : process->processId();
    if (pid > 0) ::kill(-static_cast<pid_t>(pid), SIGKILL);
    process->kill();
}
QString tomlString(const QString& value) {
    const auto json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(json.mid(1, json.size() - 2));
}
#endif
}

bool validShellCommand(const QString& command) {
    return command.size() <= 4096 && !command.contains(QChar(u'\0')) && !command.trimmed().isEmpty();
}

bool codexShellAvailable() {
#ifdef Q_OS_MACOS
    return QFileInfo("/bin/bash").isExecutable();
#else
    return false;
#endif
}

struct CodexShell::Impl {
    QProcess* current{};
    qint64 group{};
    std::shared_ptr<QTemporaryDir> directory;
    QByteArray output;
    Result result;
#ifdef Q_OS_MACOS
    void finish(bool success, QString note) {
        if (auto* process = std::exchange(current, nullptr)) {
            killShell(process, std::exchange(group, 0));
            process->deleteLater();
        }
        auto reply = std::exchange(result, {});
        auto text = QString::fromUtf8(std::exchange(output, {}));
        if (!note.isEmpty()) text = note + (text.isEmpty() ? QString{} : "\n" + text);
        if (reply) reply(success, std::move(text));
    }
#endif
};
CodexShell::CodexShell(QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>()) {}
CodexShell::~CodexShell() {
    stop();
    for (auto* process : findChildren<QProcess*>(QString(), Qt::FindDirectChildrenOnly)) {
        QObject::disconnect(process, nullptr, this, nullptr);
        if (process->state() != QProcess::NotRunning) process->waitForFinished(500);
        delete process;
    }
}
void CodexShell::stop() {
    impl_->result = {};
#ifdef Q_OS_MACOS
    impl_->finish(false, {});
#endif
    impl_->directory.reset();
}
void CodexShell::run(const QString& executable, const QString& command, Result result) {
#ifndef Q_OS_MACOS
    Q_UNUSED(executable); Q_UNUSED(command);
    result(false, "此平台尚未通过 Codex 终端沙箱验证");
#else
    auto& s = *impl_;
    if (s.current || !codexShellAvailable() || !QFileInfo(executable).isAbsolute() ||
        !QFileInfo(executable).isExecutable() || !validShellCommand(command)) {
        result(false, "终端未就绪或命令无效"); return;
    }
    if (!s.directory) {
        auto dir = std::make_shared<QTemporaryDir>();
        if (!dir->isValid() || !QDir(dir->path()).mkdir("work") || !QDir(dir->path()).mkdir("codex-home")) {
            result(false, "无法准备临时终端工作区"); return;
        }
        s.directory = std::move(dir);
    }
    const auto root = QFileInfo(s.directory->path()).canonicalFilePath();
    if (root.isEmpty()) { result(false, "临时终端工作区不可用"); return; }
    const auto work = root + "/work";
    // Separate from the conversation CLI's CODEX_HOME and environment. No user
    // rules, credentials, plug-ins, inherited shell startup files or login shell.
    QProcessEnvironment environment;
    environment.insert("CODEX_HOME", root + "/codex-home");
    environment.insert("HOME", root + "/codex-home");
    environment.insert("PATH", "/usr/bin:/bin");
    environment.insert("LANG", "en_US.UTF-8");
    const auto profile = "permissions.bestie-shell={filesystem={\":minimal\"=\"read\"," + tomlString(work) +
                         "=\"write\"},network={enabled=false}}";
    auto* process = s.current = new QProcess(this);
    s.result = std::move(result);
    process->setWorkingDirectory(work);
    process->setProcessEnvironment(environment);
    process->setStandardInputFile(QProcess::nullDevice());
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession | QProcess::UnixProcessFlag::CloseFileDescriptors);
    process->setChildProcessModifier([process] {
        const struct rlimit limit{1024 * 1024, 1024 * 1024};
        if (::setrlimit(RLIMIT_FSIZE, &limit) != 0) process->failChildProcessModifier("setrlimit", errno);
    });
    // Retain the workspace until the stopped child is reaped, even after a turn is canceled.
    connect(process, &QObject::destroyed, [directory = s.directory] { (void)directory; });
    const auto read = [this, process] {
        auto& state = *impl_;
        if (state.current != process) return;
        const auto available = process->readAll();
        const auto remaining = outputLimit - state.output.size();
        state.output += available.first(std::min(remaining, available.size()));
        if (available.size() > remaining) state.finish(false, "终端输出超出上限，已停止");
    };
    connect(process, &QProcess::started, this, [this, process] {
        if (impl_->current == process) impl_->group = process->processId();
    });
    connect(process, &QProcess::readyRead, this, read);
    connect(process, &QProcess::finished, this, [this, process, read](int code, QProcess::ExitStatus status) {
        read();
        if (impl_->current == process) impl_->finish(code == 0 && status == QProcess::NormalExit,
            status == QProcess::NormalExit ? QString("退出码：%1").arg(code) : QString("终端进程异常退出"));
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError e) {
        if (impl_->current == process && e == QProcess::FailedToStart) impl_->finish(false, "无法启动 Codex 沙箱执行器");
    });
    QTimer::singleShot(12000, process, [this, process] {
        if (impl_->current == process) impl_->finish(false, "终端命令超时，已停止");
    });
    process->start(executable, {"sandbox", "-c", "default_permissions=\"bestie-shell\"", "-c", profile,
                                "-P", "bestie-shell", "-C", work, "--", "/bin/bash", "--noprofile", "--norc", "-c", command});
#endif
}
} // namespace bestie::starter
