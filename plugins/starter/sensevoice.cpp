#include "starter.hpp"
#include "sensevoice_protocol.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QTimer>
#include <QtEndian>
#include <utility>

namespace bestie::starter {
namespace sv = sensevoice;
struct SenseVoice::Impl {
    SenseVoice& owner;
    QString folder;
    QProcess worker;
    QTimer deadline, idle;
    QByteArray input, output;
    Dictation::Result callback;
    bool ready{};
    bool stopping{};

    explicit Impl(SenseVoice& self, QString modelDir) : owner(self), folder(std::move(modelDir)) {
        deadline.setSingleShot(true); idle.setSingleShot(true);
        worker.setProgram(QCoreApplication::applicationDirPath() + "/bestie-asr-worker"
#ifdef Q_OS_WIN
            + ".exe"
#endif
        );
        worker.setWorkingDirectory(QCoreApplication::applicationDirPath());
        worker.setArguments({folder});
        worker.setStandardErrorFile(QProcess::nullDevice());
        QObject::connect(&deadline, &QTimer::timeout, &owner, [this] { fail("SenseVoice 响应超时，请重试"); });
        QObject::connect(&idle, &QTimer::timeout, &owner, [this] { stop(); });
        QObject::connect(&worker, &QProcess::readyReadStandardOutput, &owner, [this] { drain(); });
        QObject::connect(&worker, &QProcess::errorOccurred, &owner, [this](QProcess::ProcessError) {
            if (!stopping) fail("SenseVoice 本机解码器启动或通信失败");
        });
        QObject::connect(&worker, &QProcess::finished, &owner, [this](int, QProcess::ExitStatus) {
            const bool wasStopping = std::exchange(stopping, false);
            if (!wasStopping) fail("SenseVoice 本机解码器已退出");
        });
    }
    void stop() {
        deadline.stop(); idle.stop(); callback = {}; input.clear(); output.clear(); ready = false;
        if (worker.state() != QProcess::NotRunning) { stopping = true; worker.kill(); }
        worker.readAllStandardOutput();
    }
    void fail(QString message) {
        auto cb = std::exchange(callback, {});
        stop();
        if (cb) cb({}, std::move(message));
    }
    void send() {
        if (!ready || input.isEmpty()) return;
        deadline.start(10000);
        const auto frame = std::exchange(input, {});
        if (worker.write(frame) != frame.size()) fail("无法将语音送到本机解码器");
    }
    void drain() {
        auto data = worker.readAllStandardOutput();
        if (stopping) return;
        if (output.size() + data.size() > sv::maxMessage) { fail("SenseVoice 响应超出上限"); return; }
        output += data;
        while (const auto newline = output.indexOf('\n') + 1) {
            const auto payload = QJsonDocument::fromJson(output.first(newline - 1)).object();
            output.remove(0, newline);
            if (payload.value("type") == "bad_model" && !ready) { fail("SenseVoice 模型校验失败，请重新安装模型"); return; }
            if (payload.value("type") == "ready" && !ready && callback) { ready = true; send(); continue; }
            if (payload.value("type") != "result" || !ready || !callback || !input.isEmpty() || !payload.value("text").isString()) {
                fail("SenseVoice 返回了无效的识别结果"); return;
            }
            deadline.stop(); idle.start(120000);
            const auto text = payload.value("text").toString().trimmed().left(sv::maxText);
            auto cb = std::exchange(callback, {});
            cb(text, {});
            return;
        }
    }
};

SenseVoice::SenseVoice(QString modelDir, QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>(*this, std::move(modelDir))) {}
SenseVoice::~SenseVoice() {
    stop();
    if (impl_->worker.state() != QProcess::NotRunning) impl_->worker.waitForFinished(1000);
}
bool SenseVoice::workerAvailable() const {
#ifdef BESTIE_HAS_SENSEVOICE_WORKER
    const QFileInfo file(impl_->worker.program());
    return file.isFile() && file.isExecutable();
#else
    return false;
#endif
}
bool SenseVoice::modelPresent() const {
    const QDir dir(impl_->folder);
    const QFileInfo model(dir.filePath(sv::modelFile)), tokens(dir.filePath(sv::tokensFile));
    return model.isFile() && model.size() == sv::modelBytes && tokens.isFile() && tokens.size() == sv::tokensBytes;
}
void SenseVoice::stop() { impl_->stop(); }
void SenseVoice::decode(QByteArray pcm, Dictation::Result callback) {
    auto& s = *impl_;
    if (s.callback || s.stopping) { callback({}, "旧 SenseVoice 请求尚未退出，请再试一次"); return; }
    if (pcm.isEmpty() || pcm.size() > sv::maxBytes || pcm.size() % 2 != 0) { callback({}, "无效的听写音频"); return; }
    if (!workerAvailable() || !modelPresent()) { callback({}, "SenseVoice 解码器或模型未安装"); return; }
    s.idle.stop(); s.deadline.start(15000);
    s.callback = std::move(callback);
    s.input.resize(4);
    qToLittleEndian(quint32(pcm.size()), s.input.data());
    s.input += pcm;
    if (s.ready) s.send(); else s.worker.start();
}
} // namespace bestie::starter
