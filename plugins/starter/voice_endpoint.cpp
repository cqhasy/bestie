#include "voice_endpoint.hpp"

#include <QCoreApplication>
#include <QFileInfo>
#ifdef BESTIE_HAS_SENSEVOICE_WORKER
#include "c-api.h"
#include <QCryptographicHash>
#include <QFile>
#include <QtEndian>
#include <array>
#include <utility>
#endif

namespace bestie::starter {
namespace {
#ifdef BESTIE_HAS_SENSEVOICE_WORKER
constexpr auto name = "bestie-silero-vad.onnx";
constexpr int modelBytes = 643854;
constexpr auto sha256 = "9e2449e1087496d8d4caba907f23e0bd3f78d91fa552479bb9c23ac09cbb1fd6";
QString modelPath() {
    const auto path = QCoreApplication::applicationDirPath();
#ifdef Q_OS_MACOS
    if (path.endsWith(".app/Contents/MacOS")) return path + "/../Resources/" + name;
#endif
    return path + '/' + name;
}
#endif
}
struct VoiceEndpoint::Impl {
#ifdef BESTIE_HAS_SENSEVOICE_WORKER
    std::unique_ptr<const SherpaOnnxVoiceActivityDetector, decltype(&SherpaOnnxDestroyVoiceActivityDetector)> detector{
        nullptr, SherpaOnnxDestroyVoiceActivityDetector};
    QByteArray preRoll;
    int count{};
    bool speaking{}, ended{};
#endif
};
VoiceEndpoint::VoiceEndpoint() : impl_(std::make_unique<Impl>()) {}
VoiceEndpoint::~VoiceEndpoint() = default;
bool VoiceEndpoint::available() {
#ifdef BESTIE_HAS_SENSEVOICE_WORKER
    const QFileInfo file(modelPath());
    return file.isFile() && file.size() == modelBytes;
#else
    return false;
#endif
}
void VoiceEndpoint::clear() {
#ifdef BESTIE_HAS_SENSEVOICE_WORKER
    auto& s = *impl_;
    if (s.detector) SherpaOnnxVoiceActivityDetectorReset(s.detector.get());
    s.preRoll.clear(); s.count = 0; s.speaking = s.ended = false;
#endif
}
bool VoiceEndpoint::reset() {
#ifdef BESTIE_HAS_SENSEVOICE_WORKER
    if (!impl_->detector) {
        QFile file(modelPath());
        QCryptographicHash sum(QCryptographicHash::Sha256);
        if (!available() || !file.open(QIODevice::ReadOnly) || !sum.addData(&file) || sum.result().toHex() != sha256) return false;
        SherpaOnnxVadModelConfig config{};
        const auto path = QFile::encodeName(file.fileName());
        config.silero_vad.model = path.constData();
        config.silero_vad.threshold = 0.60f;
        config.silero_vad.min_speech_duration = 0.128f;
        config.silero_vad.min_silence_duration = 0.60f;
        config.silero_vad.max_speech_duration = 16.0f;
        config.silero_vad.window_size = frameSamples;
        config.sample_rate = 16000;
        config.num_threads = 1;
        config.provider = "cpu";
        impl_->detector.reset(SherpaOnnxCreateVoiceActivityDetector(&config, 18.0f));
    }
    clear();
    return bool(impl_->detector);
#else
    return false;
#endif
}
VoiceEndpoint::Frame VoiceEndpoint::pushFrame(QByteArrayView pcm) {
#ifdef BESTIE_HAS_SENSEVOICE_WORKER
    auto& s = *impl_;
    if (!s.detector || s.ended || pcm.size() != frameBytes) return {};
    std::array<float, frameSamples> samples;
    for (int i = 0; i < frameSamples; ++i) samples[i] = qFromLittleEndian<qint16>(pcm.data() + 2 * i) / 32768.0f;
    SherpaOnnxVoiceActivityDetectorAcceptWaveform(s.detector.get(), samples.data(), frameSamples);
    const bool active = SherpaOnnxVoiceActivityDetectorDetected(s.detector.get());
    if (!s.speaking) {
        s.preRoll.append(pcm.data(), pcm.size());
        if (s.preRoll.size() > preRollFrames * frameBytes) s.preRoll.remove(0, frameBytes);
        if (!active) return {};
        s.speaking = true;
        return {std::exchange(s.preRoll, {}), true, false};
    }
    s.ended = !active || ++s.count >= maxFrames;
    // Keep ~160 ms after speech so the last syllable isn't cut at a VAD boundary.
    constexpr int tailBytes = 13 * frameBytes;
    return {QByteArray(pcm.data(), pcm.size()), false, s.ended, !active ? tailBytes : 0};
#else
    Q_UNUSED(pcm);
    return {};
#endif
}
} // namespace bestie::starter
