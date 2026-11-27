#include "starter.hpp"
#include "voice_endpoint.hpp"

#include <QAudioSource>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QMediaDevices>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QUrlQuery>
#include <QPermissions>
#include <QPointer>
#include <QTimer>
#include <QWebSocket>
#include <utility>

namespace bestie::starter {
#ifdef Q_OS_MACOS
namespace detail { void requestMacMicrophone(std::function<void(bool)> completed); }
#endif
namespace {
constexpr qsizetype maxPcm = 32000 * 16;
constexpr auto defaultModel = "sherpa-whisper-tiny";
bool isLocalDictationModel(const QString& id) {
    return id == defaultModel || id == "sherpa-paraformer-bilingual-zh-en" ||
           id == "sherpa-zipformer-bilingual-zh-en" || id == "sherpa-zipformer-zh-14m";
}
constexpr qsizetype blockBytes = 3200; // 100 ms of input, including pre-roll
}
struct Dictation::Impl {
    explicit Impl(Dictation& instance) : owner(instance) {
        net.setProxy(QNetworkProxy::NoProxy);
        idle.setSingleShot(true); timeout.setSingleShot(true); simulation.setInterval(32);
    }
    Dictation& owner;
    QTimer idle, timeout, simulation;
    QNetworkAccessManager net;
    QNetworkReply* listing{};
    QAudioSource* audio{};
    QIODevice* input{};
    QWebSocket* socket{};
    VoiceEndpoint endpoint;
    QByteArray frames, queued, simulated;
    qsizetype simulatedAt{};
    QString segments, model;
    bool ready{}, ended{}, sentEnd{};
    Capture result;
    LocalDecode local;
    std::function<void(Phase)> phase;
    quint64 serial{};

    void closeAudio() {
        idle.stop(); simulation.stop(); simulated.clear();
        if (auto* source = std::exchange(input, nullptr)) source->disconnect(&owner);
        if (auto* a = std::exchange(audio, nullptr)) { a->disconnect(&owner); a->stop(); a->deleteLater(); }
        frames.clear();
    }
    void stop() {
        ++serial;
        closeAudio(); timeout.stop();
        if (auto* ws = std::exchange(socket, nullptr)) { ws->disconnect(&owner); ws->abort(); ws->deleteLater(); }
        endpoint.clear(); queued.clear(); segments.clear(); ready = ended = sentEnd = false; result = {}; phase = {}; local = {};
    }
    void done(QString value, QString error = {}, bool recoverable = false) {
        auto cb = std::exchange(result, {});
        stop();
        if (cb) cb(std::move(value), std::move(error), recoverable);
    }
    void announce(Phase stage) { if (const auto cb = phase) cb(stage); }
    void push() {
        if (!socket || !ready) return;
        while (queued.size() >= blockBytes || (ended && !queued.isEmpty())) {
            const auto size = qMin(queued.size(), blockBytes);
            if (socket->bytesToWrite() > 128 * 1024 || socket->sendBinaryMessage(queued.first(size)) < 0) {
                done({}, "本机听写发送中断", true); return;
            }
            queued.remove(0, size);
        }
        if (ended && !sentEnd) {
            sentEnd = true;
            if (socket->sendTextMessage(QStringLiteral(R"({"type":"input_audio.end"})")) < 0) {
                done({}, "本机听写连接中断", true); return;
            }
            timeout.start(12000);
        }
    }
    void take() {
        if (!input) return;
        // Drain coalesced readyRead signals without losing quiet tails after UI stalls.
        while (input && input->bytesAvailable() > 0) {
            auto chunk = input->read(32000);
            if (chunk.isEmpty()) return;
            receive(chunk);
        }
    }
    void receive(const QByteArray& pcm) {
        if (ended || !result) return;
        frames += pcm;
        while (result && !ended && frames.size() >= VoiceEndpoint::frameBytes) {
            auto event = endpoint.pushFrame(QByteArrayView(frames).first(VoiceEndpoint::frameBytes));
            frames.remove(0, VoiceEndpoint::frameBytes);
            if (event.pcm.isEmpty()) continue;
            queued += event.pcm;
            if (queued.size() > maxPcm) { done({}, "听写缓冲超过上限", true); return; }
            if (event.started) {
                idle.stop();
                if (!local) openSocket();
                if (!result) return;
                announce(Phase::speech);
            }
            if (event.ended) {
                ended = true;
                closeAudio();
                announce(Phase::transcribing);
                if (const auto decode = local) {
                    if (event.trimTailBytes && queued.size() > event.trimTailBytes)
                        queued.chop(event.trimTailBytes);
                    const auto id = serial;
                    decode(std::exchange(queued, {}), [self = QPointer<Dictation>(&owner), id](QString text, QString error) {
                        if (!self || self->impl_->serial != id) return;
                        if (error.isEmpty() && text.isEmpty()) self->impl_->done({}, "没听清，请再说一次", true);
                        else self->impl_->done(std::move(text), std::move(error));
                    });
                    return;
                }
            }
            push();
        }
    }
    void startAudio() {
        if (!endpoint.reset()) { done({}, "本机人声检测器不可用，已关闭自动听写"); return; }
        QAudioFormat format;
        format.setSampleRate(16000); format.setChannelCount(1); format.setSampleFormat(QAudioFormat::Int16);
        const auto device = QMediaDevices::defaultAudioInput();
        if (device.isNull() || !device.isFormatSupported(format)) { done({}, "麦克风不支持 16 kHz 单声道录音"); return; }
        auto* a = audio = new QAudioSource(device, format, &owner);
        a->setBufferSize(6400);
        input = a->start();
        if (!input || a->error() != QAudio::NoError) { done({}, "无法开启麦克风"); return; }
        QObject::connect(input, &QIODevice::readyRead, &owner, [this] { take(); });
        QObject::connect(a, &QAudioSource::stateChanged, &owner, [this, a](QAudio::State state) {
            if (audio == a && state == QAudio::StoppedState) done({}, "麦克风连接中断", true);
        }, Qt::QueuedConnection);
        idle.start(120000);
        announce(Phase::listening);
    }
    void openSocket() {
        auto* ws = socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, &owner);
        ws->setProxy(QNetworkProxy::NoProxy);
        ws->setMaxAllowedIncomingMessageSize(32768);
        ws->setMaxAllowedIncomingFrameSize(32768);
        QObject::connect(ws, &QWebSocket::textMessageReceived, &owner, [this, ws](const QString& line) {
            if (socket != ws) return;
            const auto event = QJsonDocument::fromJson(line.toUtf8()).object();
            const auto kind = event.value("type").toString();
            const auto word = event.value("text").toString().trimmed();
            if (kind == "status" && event.value("stage").toString() == "ready" && !ready) {
                ready = true; timeout.start(18000); push();
            } else if (kind == "final" && ready) {
                const auto type = event.value("final_kind").toString();
                // An utterance final can arrive even after we've already sent end. Only
                // the session summary (or a legacy untyped final after end) submits a turn.
                if (type == "utterance" && !word.isEmpty()) {
                    if (!segments.isEmpty() && segments.back().isLetterOrNumber() && segments.back().unicode() < 128 &&
                        word.front().isLetterOrNumber() && word.front().unicode() < 128) segments += ' ';
                    segments = (segments + word).left(1500);
                }
                if (!sentEnd || (!type.isEmpty() && type != "summary")) return;
                const auto transcript = word.isEmpty() ? segments : word.left(1500);
                if (transcript.isEmpty()) done({}, "没听清，请再说一次", true); else done(transcript);
            } else if (kind == "error") {
                if (event.value("kind").toString() == "model_licence_required")
                    done({}, "请先在 VoiceStudio 同意听写模型的许可（" + model + "）。仍可输入文字。");
                else if (event.value("kind").toString() == "asr_model_missing")
                    done({}, "听写模型未安装（" + model + "）。请在 VoiceStudio 安装，再到 Bestie 刷新。");
                else done({}, "VoiceStudio 听写失败：" + event.value("message").toString().left(240));
            }
        });
        QObject::connect(ws, &QWebSocket::disconnected, &owner, [this, ws] {
            if (socket == ws) done({}, "VoiceStudio 听写连接中断，请再说一次", true);
        });
        QObject::connect(ws, &QWebSocket::errorOccurred, &owner, [this, ws](QAbstractSocket::SocketError) {
            if (socket == ws) done({}, "无法连接本机 VoiceStudio 听写", true);
        });
        timeout.start(9000);
        QUrl url("ws://127.0.0.1:3900/v1/audio/transcriptions/stream");
        QUrlQuery query;
        query.addQueryItem("pcm", "1"); query.addQueryItem("sr", "16000");
        query.addQueryItem("model", model.isEmpty() ? QString(defaultModel) : model);
        url.setQuery(query); ws->open(url);
    }
};
Dictation::Dictation(QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>(*this)) {
    connect(&impl_->simulation, &QTimer::timeout, this, [this] {
        auto& state = *impl_;
        if (state.simulatedAt >= state.simulated.size()) {
            state.done({}, {}); // No speech was detected in the finite test input.
            return;
        }
        auto frame = state.simulated.mid(state.simulatedAt, VoiceEndpoint::frameBytes);
        frame.resize(VoiceEndpoint::frameBytes, '\0');
        state.simulatedAt += VoiceEndpoint::frameBytes;
        state.receive(frame);
    });
    connect(&impl_->idle, &QTimer::timeout, this, [this] { impl_->done({}, "两分钟未检测到讲话，已关闭麦克风"); });
    connect(&impl_->timeout, &QTimer::timeout, this, [this] { impl_->done({}, "等待本机听写超时，请再说一次", true); });
}
Dictation::~Dictation() { stop(); }
bool Dictation::speechDetectionAvailable() { return VoiceEndpoint::available(); }
void Dictation::stop() { impl_->stop(); }
QString Dictation::preferredModel(const QJsonArray& models) {
    for (const auto* id : {"sherpa-paraformer-bilingual-zh-en", "sherpa-zipformer-bilingual-zh-en", "sherpa-zipformer-zh-14m"}) {
        for (const auto& entry : models) {
            const auto model = entry.toObject();
            if (model.value("id") == id && model.value("installed").toBool()) return id;
        }
    }
    return defaultModel;
}
void Dictation::listModels(Models callback) {
    auto& s = *impl_;
    if (auto* old = std::exchange(s.listing, nullptr)) { old->disconnect(this); old->abort(); old->deleteLater(); }
    QNetworkRequest request(QUrl("http://127.0.0.1:3900/dictation/models"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(3500);
    auto* reply = s.listing = s.net.get(request);
    constexpr qsizetype limit = 65536;
    reply->setReadBufferSize(limit + 1);
    connect(reply, &QNetworkReply::readyRead, this, [reply] { if (reply->bytesAvailable() > limit) reply->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, callback = std::move(callback)] {
        if (impl_->listing != reply) return;
        impl_->listing = nullptr; reply->deleteLater();
        const auto root = QJsonDocument::fromJson(reply->readAll()).object();
        const auto models = root.value("models");
        if (reply->error() != QNetworkReply::NoError || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 || !models.isArray()) {
            callback({}, "无法读取 VoiceStudio 听写模型目录"); return;
        }
        QJsonArray supported;
        for (const auto& entry : models.toArray()) {
            auto model = entry.toObject();
            if (!isLocalDictationModel(model.value("id").toString())) continue;
            if (!root.value("engine_available").toBool(true)) model["installed"] = false;
            supported.append(model);
        }
        callback(supported, {});
    });
}
void Dictation::recognizePcm(QByteArray pcm, Result result, QString model) {
    stop();
    if (!model.isEmpty() && !isLocalDictationModel(model)) { result({}, "不支持的本机听写模型"); return; }
    impl_->model = std::move(model);
    if (pcm.size() < 3200 || pcm.size() > 15 * 32000 || pcm.size() % 2 != 0) { result({}, "无效的测试 PCM"); return; }
    impl_->result = [cb = std::move(result)](QString value, QString error, bool) { cb(std::move(value), std::move(error)); };
    impl_->queued = std::move(pcm); impl_->ended = true; impl_->openSocket();
}
void Dictation::simulateTurn(QByteArray pcm, Capture result, std::function<void(Phase)> phase, LocalDecode local) {
    stop();
    if (pcm.isEmpty() || pcm.size() > maxPcm || pcm.size() % 2 != 0) { result({}, "无效的测试 PCM", false); return; }
    if (!impl_->endpoint.reset()) { result({}, "本机人声检测器不可用", false); return; }
    impl_->model = defaultModel;
    impl_->result = std::move(result); impl_->phase = std::move(phase); impl_->local = std::move(local);
    impl_->simulated = QByteArray(VoiceEndpoint::preRollFrames * VoiceEndpoint::frameBytes, 0) + pcm + QByteArray(32 * VoiceEndpoint::frameBytes, 0);
    impl_->simulatedAt = 0;
    impl_->simulation.start(); impl_->announce(Phase::listening);
}
void Dictation::listen(Capture result, std::function<void()> permissionDenied, std::function<void(Phase)> phase, QString model, LocalDecode local) {
    stop();
    if (!local && !isLocalDictationModel(model)) { result({}, "不支持的本机听写模型", false); return; }
    impl_->model = std::move(model);
    auto& s = *impl_; s.result = std::move(result); s.phase = std::move(phase); s.local = std::move(local);
    const auto id = s.serial;
    const auto completed = [self = QPointer<Dictation>(this), id, permissionDenied = std::move(permissionDenied)](bool granted) {
        if (!self || id != self->impl_->serial) return;
        if (granted) { self->impl_->startAudio(); return; }
        self->impl_->done({}, "未授予麦克风权限");
        if (self && self->impl_->serial == id + 1 && permissionDenied) permissionDenied();
    };
#ifdef Q_OS_MACOS
    detail::requestMacMicrophone(completed);
#else
    const QMicrophonePermission permission;
    const auto current = qApp->checkPermission(permission);
    if (current != Qt::PermissionStatus::Undetermined) completed(current == Qt::PermissionStatus::Granted);
    else qApp->requestPermission(permission, this, [completed](const QPermission& response) {
        completed(response.status() == Qt::PermissionStatus::Granted);
    });
#endif
}
} // namespace bestie::starter
