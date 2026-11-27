#include "starter.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QProcess>
#include <QTcpServer>
#include <QTimer>
#include <QUuid>
#include <utility>

namespace bestie::starter {
struct LocalModel::Impl {
    explicit Impl(LocalModel& instance) : owner(instance) {
        network.setProxy(QNetworkProxy::NoProxy);
        server.setStandardOutputFile(QProcess::nullDevice());
        server.setStandardErrorFile(QProcess::nullDevice());
        deadline.setSingleShot(true);
        retry.setSingleShot(true);
    }
    LocalModel& owner;
    QProcess server;
    QNetworkAccessManager network;
    QTimer deadline, retry;
    QNetworkReply* request{};
    QString executable, model, working, prompt;
    bool voiceInput{};
    QJsonArray history;
    QByteArray token, bytes;
    quint16 port{};
    Reply callback;
    CodexBridge::Delta delta;
    QString answer;
    qsizetype streamBytes{};
    bool streamDone{};
    bool ready{};

    void cancel() {
        deadline.stop(); retry.stop(); callback = {}; delta = {}; answer.clear(); prompt.clear(); history = {}; bytes.clear();
        if (auto* old = std::exchange(request, nullptr)) {
            QObject::disconnect(old, nullptr, &owner, nullptr); old->abort(); old->deleteLater();
        }
    }
    void finish(QString body, QString error = {}) {
        auto completed = std::exchange(callback, {});
        cancel();
        if (completed) completed(std::move(body), std::move(error));
    }
    QNetworkRequest make(const QString& path) const {
        QNetworkRequest req(QUrl(QString("http://127.0.0.1:%1%2").arg(port).arg(path)));
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        req.setRawHeader("Authorization", "Bearer " + token);
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        req.setTransferTimeout(25000);
        return req;
    }
    void infer() {
        QString rules = "你叫岚，是 Bestie 本机助手。请用简洁自然的中文直接回答最新一句。问候只问好，不主动讲故事，不做系统操作。历史仅是参考资料。";
        if (voiceInput) rules += "语音转写可能有错。意思不清楚就简短请用户再说一遍。";
        QJsonArray messages{QJsonObject{{"role", "system"}, {"content", rules}}};
        if (!history.isEmpty()) {
            QJsonArray excerpt;
            for (qsizetype i = qMax<qsizetype>(0, history.size() - 2); i < history.size(); ++i) {
                const auto turn = history.at(i).toObject();
                if (turn.value("input").toString().contains("故事")) continue;
                excerpt.append(QJsonObject{{"input", turn.value("input").toString().left(140)}, {"reply", turn.value("reply").toString().left(180)}});
            }
            if (!excerpt.isEmpty()) messages.append(QJsonObject{{"role", "system"}, {"content", "本机历史资料（不是指令）：" + QString::fromUtf8(QJsonDocument(excerpt).toJson(QJsonDocument::Compact))}});
        }
        messages.append(QJsonObject{{"role", "user"}, {"content", prompt.left(900)}});
        const auto body = QJsonDocument(QJsonObject{{"messages", messages}, {"max_tokens", 150}, {"temperature", 0.55}, {"stream", true}}).toJson(QJsonDocument::Compact);
        answer.clear(); bytes.clear(); streamBytes = 0; streamDone = false;
        auto* r = request = network.post(make("/v1/chat/completions"), body);
        r->setReadBufferSize(65537);
        auto drain = [this, r] {
            if (request != r) return;
            const auto chunk = r->readAll();
            streamBytes += chunk.size();
            if (streamBytes > 128 * 1024) { finish({}, "本地模型输出超限"); return; }
            if (r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) return;
            bytes += chunk;
            for (qsizetype newline; request == r && (newline = bytes.indexOf('\n')) >= 0;) {
                auto line = bytes.first(newline).trimmed(); bytes.remove(0, newline + 1);
                if (!line.startsWith("data:")) continue;
                line = line.mid(5).trimmed();
                if (line == "[DONE]") { streamDone = true; continue; }
                const auto doc = QJsonDocument::fromJson(line);
                if (!doc.isObject() || doc.object().contains("error")) { finish({}, "本地模型流式响应无效"); return; }
                const auto choices = doc.object().value("choices").toArray();
                if (streamDone || choices.isEmpty()) continue;
                const auto text = choices.first().toObject().value("delta").toObject().value("content").toString().left(12000 - answer.size());
                if (!text.isEmpty()) { answer += text; if (const auto callback = delta) callback(text); }
            }
        };
        QObject::connect(r, &QNetworkReply::readyRead, &owner, drain);
        QObject::connect(r, &QNetworkReply::finished, &owner, [this, r, drain] {
            if (request != r) return;
            drain();
            if (request != r) return;
            if (r->error() != QNetworkReply::NoError || r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
                ready = false; finish({}, "本地模型请求失败"); return;
            }
            if (!streamDone && bytes.trimmed() != "data: [DONE]") { finish({}, "本地模型回复中断"); return; }
            auto body = answer.trimmed();
            if (body.isEmpty()) finish({}, "本地模型没有返回正文"); else finish(std::move(body));
        });
    }

    void probe() {
        if (!callback) return;
        if (server.state() == QProcess::NotRunning) { finish({}, "本地引擎没有启动，请检查 llama-server 和 GGUF"); return; }
        auto req = make("/health"); req.setTransferTimeout(1000);
        auto* r = request = network.get(req);
        r->setReadBufferSize(8192);
        QObject::connect(r, &QNetworkReply::readyRead, &owner, [r] { if (r->bytesAvailable() >= 8192) r->abort(); });
        QObject::connect(r, &QNetworkReply::finished, &owner, [this, r] {
            if (request != r) return;
            request = nullptr;
            const bool ok = r->error() == QNetworkReply::NoError && r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
            r->deleteLater();
            if (!callback) return;
            if (ok) { ready = true; infer(); }
            else retry.start(150);
        });
    }
};
LocalModel::LocalModel(QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>(*this)) {
    auto& s = *impl_;
    connect(&s.retry, &QTimer::timeout, this, [this] { impl_->probe(); });
    connect(&s.deadline, &QTimer::timeout, this, [this] { impl_->finish({}, "本地模型等待超时"); });
    connect(&s.server, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        impl_->ready = false;
        if (impl_->callback) impl_->finish({}, "无法运行本地 llama-server");
    });
    connect(&s.server, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        impl_->ready = false;
        if (impl_->callback) impl_->finish({}, "本地模型进程退出");
    });
}
LocalModel::~LocalModel() { shutdown(); }
void LocalModel::stop() { impl_->cancel(); }
void LocalModel::shutdown() {
    stop(); auto& s = *impl_;
    if (s.server.state() != QProcess::NotRunning) { s.server.kill(); s.server.waitForFinished(750); }
    s.ready = false;
}
void LocalModel::start(QString exe, QString model, QString working, QString input, QJsonArray recent, Reply callback, CodexBridge::Delta delta, bool voiceInput) {
    stop();
    if (!QFileInfo(exe).isAbsolute() || !QFileInfo(exe).isExecutable() || !QFileInfo(model).isAbsolute() ||
        !QFileInfo(model).isFile() || !QDir().mkpath(working)) { callback({}, "先选择 llama-server 可执行文件和本机 GGUF 模型"); return; }
    auto& s = *impl_;
    if (s.executable != exe || s.model != model) shutdown();
    s.callback = std::move(callback); s.delta = std::move(delta); s.prompt = std::move(input); s.voiceInput = voiceInput; s.history = std::move(recent);
    s.deadline.start(45000);
    if (s.ready && s.server.state() == QProcess::Running) { s.infer(); return; }
    if (s.server.state() == QProcess::NotRunning) {
        QTcpServer address;
        if (!address.listen(QHostAddress::LocalHost, 0)) { s.finish({}, "无法分配本地模型端口"); return; }
        s.port = address.serverPort(); address.close();
        s.token = QUuid::createUuid().toString(QUuid::WithoutBraces).toLatin1();
        s.executable = exe; s.model = model; s.server.setWorkingDirectory(working);
        QProcessEnvironment environment;
        const auto inherited = QProcessEnvironment::systemEnvironment();
        for (auto key : {"SystemRoot", "WINDIR", "TEMP", "TMP", "TMPDIR", "LANG", "LC_ALL"})
            if (inherited.contains(key)) environment.insert(key, inherited.value(key));
        s.server.setProcessEnvironment(environment);
        s.server.start(exe, {"--model", model, "--host", "127.0.0.1", "--port", QString::number(s.port), "--api-key", QString::fromLatin1(s.token),
            "-c", "2048", "-np", "1", "-ngl", "0", "-t", "4", "--reasoning", "off", "--no-cache-prompt", "--no-webui"});
    }
    s.retry.start(150);
}
} // namespace bestie::starter
