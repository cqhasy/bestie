#include "starter.hpp"

#include <QAudioSink>
#include <QElapsedTimer>
#include <utility>
#include <QJsonDocument>
#include <QMediaDevices>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QTimer>
#include <QRegularExpression>

namespace bestie::starter {
struct VoiceStudio::Impl {
    explicit Impl(VoiceStudio& instance) : owner(instance) { net.setProxy(QNetworkProxy::NoProxy); }
    VoiceStudio& owner;
    QNetworkAccessManager net;
    QNetworkReply* reply{};
    QNetworkReply* listing{};
    QAudioSink* audio{};
    QIODevice* output{};
    QByteArray pcm;
    QTimer tick;
    QElapsedTimer elapsed;
    QStringList sentences;
    QString profile;
    Status status;
    bool received{}, audible{};
    qsizetype responseBytes{}, responseLimit{};
    bool buffering = true, accepting = false;
    qsizetype queuedChars{};
    qsizetype bytes{};

    void reset() {
        tick.stop();
        if (auto* old = std::exchange(reply, nullptr)) { old->disconnect(&owner); old->abort(); old->deleteLater(); }
        if (auto* old = std::exchange(audio, nullptr)) { old->reset(); old->deleteLater(); }
        output = nullptr; pcm.clear(); sentences.clear(); status = {}; accepting = false; queuedChars = 0;
    }
    void fail(const QString& text) {
        const auto cb = status;
        reset();
        if (cb) cb(text, false);
    }
    bool openAudio() {
        QAudioFormat format;
        format.setSampleRate(24000); format.setChannelCount(1); format.setSampleFormat(QAudioFormat::Int16);
        const auto device = QMediaDevices::defaultAudioOutput();
        if (device.isNull() || !device.isFormatSupported(format)) { fail("输出设备不支持 24 kHz 单声道 PCM"); return false; }
        audio = new QAudioSink(device, format, &owner);
        audio->setBufferSize(9600);
        output = audio->start();
        if (!output) { fail("无法启动音频输出"); return false; }
        bytes = 0; audible = false; buffering = true; elapsed.start(); tick.start(12);
        return true;
    }
    void next() {
        if (sentences.isEmpty()) return;
        const auto text = sentences.takeFirst();
        QNetworkRequest request(QUrl("http://127.0.0.1:3900/v1/audio/speech"));
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setTransferTimeout(25000);
        auto* r = reply = net.post(request, QJsonDocument(QJsonObject{{"model", "tts-1"}, {"input", text}, {"voice", profile},
            {"response_format", "pcm"}, {"stream_format", "audio"}}).toJson(QJsonDocument::Compact));
        r->setReadBufferSize(96 * 1024);
        received = false; responseBytes = 0;
        responseLimit = qBound(qsizetype(240000), 120000 + 24000 * text.size(), qsizetype(48000 * 60));
    }
    void pump() {
        if (elapsed.elapsed() > 70000) { fail("VoiceStudio 超时，已停止"); return; }
        if (!audio || audio->error() != QAudio::NoError || !output) { fail("音频输出不可用"); return; }
        if (reply) {
            const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if ((code && (code != 200 || !reply->header(QNetworkRequest::ContentTypeHeader).toString().startsWith("audio/pcm"))) ||
                reply->error() != QNetworkReply::NoError) { fail("VoiceStudio 未返回 PCM；请检查本机服务、音色和合成引擎"); return; }
            if (code == 200 && pcm.size() < 96000) {
                const auto data = reply->read(96000 - pcm.size());
                if (!data.isEmpty()) { bytes += data.size(); responseBytes += data.size(); received = true; pcm += data; }
                if (bytes > 48000 * 60 || responseBytes > responseLimit) { fail("VoiceStudio 音频超过上限，已停止"); return; }
            }
            if (reply->isFinished() && reply->bytesAvailable() == 0) {
                if (!received || responseBytes % 2 != 0) { fail("VoiceStudio 返回空音频或截断的 PCM"); return; }
                reply->deleteLater(); reply = nullptr;
            }
        }
        if (audio->state() == QAudio::IdleState && pcm.isEmpty()) {
            buffering = true;
            if (audible && accepting && !reply && sentences.isEmpty()) {
                audible = false; if (status) status("等待下一句…", false);
            }
        }
        if (!pcm.isEmpty() && (!buffering || pcm.size() >= 4096 || !reply)) {
            buffering = false;
            const auto available = qMin<qint64>(audio->bytesFree(), pcm.size());
            const auto n = output->write(pcm.constData(), available - available % 2);
            if (n < 0) { fail("PCM 播放失败"); return; }
            if (n % 2 != 0) { fail("音频输出拒绝完整 PCM 帧"); return; }
            pcm.remove(0, n);
            if (n > 0 && !audible) { audible = true; if (status) status("正在播放 · VoiceStudio", true); }
        }
        if (!reply && !sentences.isEmpty() && pcm.size() < 48000) next();
        else if (!accepting && !reply && sentences.isEmpty() && pcm.isEmpty() && audio->state() == QAudio::IdleState)
            fail("VoiceStudio 播放结束");
    }
};

VoiceStudio::VoiceStudio(QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>(*this)) {
    connect(&impl_->tick, &QTimer::timeout, this, [this] { impl_->pump(); });
}
VoiceStudio::~VoiceStudio() {
    stop();
    if (auto* r = std::exchange(impl_->listing, nullptr)) { QObject::disconnect(r, nullptr, this, nullptr); r->abort(); }
}
namespace {
const QString terminals = QStringLiteral("。！？!?");
const QString closing = QStringLiteral("。！？!?\"’”」』）)]】》");
QString cleanClause(QString part) {
    part.remove(QRegularExpression(QStringLiteral("[*_`#]")));
    part.replace(QRegularExpression(QStringLiteral("[～~]+")), QStringLiteral("。"));
    part = part.simplified();
    for (const auto ch : part) if (ch.isLetterOrNumber()) return part;
    return {};
}
}
void SpeechTurn::append(const QString& delta, const Submit& submit) {
    const auto text = delta.left(12000 - acceptedLength_);
    acceptedLength_ += text.size(); pending_ += text;
    drain(false, submit);
}
void SpeechTurn::finish(const Submit& submit) { drain(true, submit); }
void SpeechTurn::drain(bool final, const Submit& submit) {
    if (firstLine_) {
        const QString marker = QStringLiteral("BESTIE_ACTION: ");
        // Do not speak model-supplied action metadata, even when its prefix is split across deltas.
        if (pending_.startsWith(marker)) {
            const auto line = pending_.indexOf('\n');
            if (line < 0 && !final) return;
            if (line < 0) pending_.clear(); else pending_.remove(0, line + 1);
        } else if (!final && marker.startsWith(pending_)) return;
        firstLine_ = false;
    }
    auto submitPart = [&](QString raw) {
        auto part = cleanClause(raw);
        if (!part.isEmpty() && submit(std::move(part))) { committed_ = true; spokenPrefix_ += raw; }
    };
    qsizetype start = 0;
    for (qsizetype i = 0; i < pending_.size(); ++i) {
        if (!terminals.contains(pending_.at(i)) && !QStringLiteral("～~").contains(pending_.at(i))) continue;
        auto end = i + 1;
        while (end < pending_.size() && (closing.contains(pending_.at(end)) || QStringLiteral("～~*_`#").contains(pending_.at(end)))) ++end;
        // Look ahead one character so quotes in the next delta stay with this sentence.
        if (end == pending_.size() && !final) break;
        submitPart(pending_.mid(start, end - start)); start = end; i = end - 1;
    }
    pending_.remove(0, start);
    if (final) submitPart(std::exchange(pending_, {}));
}
QStringList speechClauses(QString text) {
    SpeechTurn turn;
    QStringList result;
    const auto collect = [&](QString clause) { result << std::move(clause); return true; };
    turn.append(text, collect); turn.finish(collect);
    return result;
}
void VoiceStudio::list(Voices callback) {
    auto& s = *impl_;
    if (auto* old = std::exchange(s.listing, nullptr)) { QObject::disconnect(old, nullptr, this, nullptr); old->abort(); old->deleteLater(); }
    QNetworkRequest r(QUrl("http://127.0.0.1:3900/v1/audio/voices"));
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    r.setTransferTimeout(3500);
    auto* request = s.listing = s.net.get(r);
    request->setReadBufferSize(128 * 1024 + 1);
    connect(request, &QNetworkReply::readyRead, this, [request] { if (request->bytesAvailable() > 128 * 1024) request->abort(); });
    connect(request, &QNetworkReply::finished, this, [this, request, callback = std::move(callback)] {
        if (impl_->listing != request) return;
        impl_->listing = nullptr; request->deleteLater();
        if (request->error() != QNetworkReply::NoError || request->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            callback({}, "未连接 VoiceStudio：请确认本机服务可用后点刷新"); return;
        }
        const auto doc = QJsonDocument::fromJson(request->readAll()).object();
        if (!doc.value("voices").isArray()) { callback({}, "VoiceStudio 音色列表格式不正确"); return; }
        callback(doc.value("voices").toArray(), {});
    });
}
bool VoiceStudio::hasPendingAudio() const { return impl_->audio != nullptr; }
void VoiceStudio::stop() { impl_->reset(); }
void VoiceStudio::begin(QString profile, Status status) {
    stop();
    auto& s = *impl_;
    s.profile = profile.trimmed(); s.status = std::move(status); s.accepting = !s.profile.isEmpty();
}
bool VoiceStudio::enqueue(QString clause) {
    auto& s = *impl_;
    if (!s.accepting || clause.isEmpty()) return false;
    if (clause.size() > 1000 - s.queuedChars || s.sentences.size() >= 80) return false;
    if (!s.audio && !s.openAudio()) return false;
    s.queuedChars += clause.size(); s.sentences << std::move(clause);
    if (!s.reply && s.pcm.size() < 48000) {
        s.next();
        if (!s.audible && s.status) s.status("等待 VoiceStudio PCM…", false);
    }
    return true;
}
void VoiceStudio::end() {
    impl_->accepting = false;
    if (!impl_->audio) stop();
}
void VoiceStudio::speak(const QString& body, const QString& profile, Status status) {
    begin(profile, std::move(status));
    const auto clauses = speechClauses(body.left(1000));
    if (clauses.isEmpty()) { impl_->fail("没有可朗读的正文"); return; }
    for (auto clause : clauses) if (!enqueue(std::move(clause))) break;
    end();
}
} // namespace bestie::starter
