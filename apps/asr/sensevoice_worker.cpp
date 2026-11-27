// A fixed, host-built decoder. Its only input is a pinned model directory and
// length-prefixed 16 kHz mono PCM on stdin. No network, temp audio or logs.
#include "sensevoice_protocol.hpp"
#include "c-api.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <cstdio>
#include <memory>
#include <vector>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace sv = bestie::starter::sensevoice;
namespace {
bool verified(const QString& path, qint64 bytes, const char* hash) {
    QFile file(path);
    QCryptographicHash sum(QCryptographicHash::Sha256);
    return file.size() == bytes && file.open(QIODevice::ReadOnly) && sum.addData(&file) && sum.result().toHex() == hash;
}
void send(QJsonObject message) {
    const auto data = QJsonDocument(message).toJson(QJsonDocument::Compact);
    std::fwrite(data.constData(), 1, size_t(data.size()), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}
}
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
#ifdef Q_OS_WIN
    if (_setmode(_fileno(stdin), _O_BINARY) == -1 || _setmode(_fileno(stdout), _O_BINARY) == -1) return 1;
#endif
    if (app.arguments().size() != 2 || !QDir::isAbsolutePath(app.arguments().at(1))) return 1;
    const QDir dir(app.arguments().at(1));
    const auto model = dir.filePath(sv::modelFile), tokens = dir.filePath(sv::tokensFile);
    if (!verified(model, sv::modelBytes, sv::modelSha256) || !verified(tokens, sv::tokensBytes, sv::tokensSha256)) {
        send({{"type", "bad_model"}});
        return 2;
    }
    // Upstream also uses narrow std::ifstream for these paths. Pass only the
    // fixed ASCII basenames after changing this worker's private directory;
    // Windows user/profile directories can contain non-ASCII characters.
    if (!QDir::setCurrent(dir.absolutePath())) return 2;
    SherpaOnnxOfflineRecognizerConfig config{};
    config.feat_config.sample_rate = sv::sampleRate;
    config.feat_config.feature_dim = 80;
    config.model_config.sense_voice.model = sv::modelFile;
    config.model_config.sense_voice.language = "auto";
    config.model_config.sense_voice.use_itn = 1;
    config.model_config.model_type = "sense_voice";
    config.model_config.tokens = sv::tokensFile;
    config.model_config.provider = "cpu";
    config.model_config.num_threads = 2;
    config.decoding_method = "greedy_search";
    std::unique_ptr<const SherpaOnnxOfflineRecognizer, decltype(&SherpaOnnxDestroyOfflineRecognizer)> recognizer(
        SherpaOnnxCreateOfflineRecognizer(&config), SherpaOnnxDestroyOfflineRecognizer);
    if (!recognizer) return 3;
    send({{"type", "ready"}});
    for (;;) {
        unsigned char length[4];
        const auto read = std::fread(length, 1, sizeof(length), stdin);
        if (read == 0 && std::feof(stdin)) return 0;
        if (read != sizeof(length)) return 4;
        const auto size = qFromLittleEndian<quint32>(length);
        if (size == 0 || size > sv::maxBytes || size % 2 != 0) return 4;
        QByteArray pcm(size, Qt::Uninitialized);
        if (std::fread(pcm.data(), 1, size, stdin) != size) return 4;
        std::vector<float> samples(size / 2);
        for (size_t i = 0; i < samples.size(); ++i) samples[i] = qFromLittleEndian<qint16>(pcm.constData() + i * 2) / 32768.0f;
        std::unique_ptr<const SherpaOnnxOfflineStream, decltype(&SherpaOnnxDestroyOfflineStream)> stream(
            SherpaOnnxCreateOfflineStream(recognizer.get()), SherpaOnnxDestroyOfflineStream);
        if (!stream) return 5;
        SherpaOnnxAcceptWaveformOffline(stream.get(), sv::sampleRate, samples.data(), int32_t(samples.size()));
        SherpaOnnxDecodeOfflineStream(recognizer.get(), stream.get());
        std::unique_ptr<const SherpaOnnxOfflineRecognizerResult, decltype(&SherpaOnnxDestroyOfflineRecognizerResult)> result(
            SherpaOnnxGetOfflineStreamResult(stream.get()), SherpaOnnxDestroyOfflineRecognizerResult);
        if (!result) return 5;
        send({{"type", "result"}, {"text", QString::fromUtf8(result->text).trimmed().left(sv::maxText)}});
    }
}
