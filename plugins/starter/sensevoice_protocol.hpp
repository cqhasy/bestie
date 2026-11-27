#pragma once

#include <QtTypes>

namespace bestie::starter::sensevoice {
inline constexpr auto modelName = "SenseVoiceSmall";
inline constexpr auto modelFile = "model.int8.onnx";
inline constexpr auto tokensFile = "tokens.txt";
inline constexpr auto modelSha256 = "c71f0ce00bec95b07744e116345e33d8cbbe08cef896382cf907bf4b51a2cd51";
inline constexpr auto tokensSha256 = "f449eb28dc567533d7fa59be34e2abca8784f771850c78a47fb731a31429a1dc";
inline constexpr qint64 modelBytes = 239233841;
inline constexpr qint64 tokensBytes = 315894;
inline constexpr int sampleRate = 16000;
inline constexpr quint32 maxBytes = sampleRate * 2 * 16;
inline constexpr int maxText = 1500;
inline constexpr int maxMessage = 16384;
}
