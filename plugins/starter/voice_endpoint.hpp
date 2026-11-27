#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <memory>

namespace bestie::starter {

// Local acoustic VAD; never uses volume alone to declare speech. Input units
// match Silero's 32 ms stride. Does not identify the speaker or cancel echoes.
class VoiceEndpoint {
public:
    static constexpr int frameSamples = 512;
    static constexpr int frameBytes = frameSamples * 2;
    static constexpr int preRollFrames = 10; // 320 ms, including onset confirmation
    static constexpr int maxFrames = 468; // just under 15 s after confirmed onset
    VoiceEndpoint();
    ~VoiceEndpoint();
    static bool available();
    bool reset();  // lazy load a verified local model, then reset recurrent state
    void clear();  // release per-turn state but keep the small model warm
    struct Frame {
        QByteArray pcm; // Empty until confirmed speech; first emission includes pre-roll.
        bool started{};
        bool ended{};
        int trimTailBytes{}; // non-speech suffix to omit when decoding locally
    };
    Frame pushFrame(QByteArrayView pcm);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace bestie::starter
