#include "starter.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bestie::starter {
namespace {
qreal smoothStep(qreal value) {
    const auto x = std::clamp(value, 0., 1.);
    return x * x * (3 - 2 * x);
}
}

void flutterEars(Pose& pose, qreal seconds, qreal spread) {
    // Both ears share one stroke: a quick sweep and a softer return.
    const auto t = std::max(0., seconds);
    const auto phase = t * 1.65 + .11 * std::sin(t * 2.2);
    const auto flap = [](qreal phase) {
        const auto x = phase - std::floor(phase);
        const auto stroke = x < .32 ? smoothStep(x / .32) : 1 - smoothStep((x - .32) / .68);
        return .43 + .56 * stroke;
    };
    const auto eager = std::clamp(spread, 0., 1.);
    const auto opening = eager * flap(phase);
    pose.earLeft = std::max(pose.earLeft, opening);
    pose.earRight = std::max(pose.earRight, opening);
}
Pose motion(AvatarAction action, qreal t) {
    Pose p;
    p.pitch = 1.4 * std::sin(t * 1.9);
    const auto blink = std::max(0.0, 1.0 - std::abs(std::fmod(t, 4.3) - 4.13) / .135);
    p.blinkLeft = p.blinkRight = blink;
    if (action == AvatarAction::touch) {
        const auto bounce = std::sin(std::clamp(t / .36, 0., 1.) * std::numbers::pi);
        p.lift = .055 * bounce;
        p.roll = -5 * bounce;
        p.eyeGlow += .27 * bounce;
    } else if (action == AvatarAction::greet) {
        const auto hop = std::sin(std::clamp(t / .64, 0.0, 1.0) * std::acos(-1.0));
        p.lift = .10 * hop;
        p.squash = -0.10 * std::max(0.0, 1.0 - std::abs(t - .67) / .12);
        p.roll = 6.0 * hop;
        p.pitch += 7.0 * std::sin(t * 13.0) * std::max(0.0, 1.0 - t / 1.2);
        const auto spread = smoothStep(t / .28) * smoothStep((1.8 - t) / .40);
        flutterEars(p, t, spread);
        p.eyeGlow = .79 + .21 * hop;
    } else if (action == AvatarAction::think) {
        const auto ease = std::min(t / .28, 1.0);
        p.yaw = 12 * ease;
        p.roll = -10 * ease;
        p.pitch -= 5 * ease;
        p.lookX = -.72 * ease;
        p.lookY = .54 * ease;
    } else if (action == AvatarAction::speaking) {
        p.eyeGlow = .58 + .42 * std::abs(std::sin(t * 10)); // Playback activity, not phoneme alignment.
        p.pitch += 2.6 * std::sin(t * 5);
    }
    return p;
}

void AvatarRoam::advance(const QRectF& limits, qreal scale, qreal seconds) {
    if (scale <= 0 || seconds <= 0) return;
    const auto dt = std::min(seconds, .10);
    auto next = position + velocity * dt;
    next.setX(std::clamp(next.x(), limits.left(), limits.right()));
    next.setY(std::clamp(next.y(), limits.top(), limits.bottom()));
    if (next.x() == limits.right()) velocity.setX(-std::abs(velocity.x()));
    else if (next.x() == limits.left()) velocity.setX(std::abs(velocity.x()));
    if (next.y() == limits.bottom()) velocity.setY(-std::abs(velocity.y()));
    else if (next.y() == limits.top()) velocity.setY(std::abs(velocity.y()));
    const auto delta = next - position;
    const auto distance = std::hypot(delta.x(), delta.y());
    if (distance > 0) {
        const auto spin = QQuaternion::fromAxisAndAngle(float(delta.y()), 0, float(delta.x()),
            float(distance / (avatarBallRadius * scale) * 180 / std::numbers::pi));
        rolling = (spin * rolling).normalized();
    }
    position = next;
}

std::optional<AvatarAction> parseAvatarAction(const QJsonObject& command) {
    if (command.size() != 1) return std::nullopt;
    const auto name = command.value("action").toString();
    if (name == "greet" || name == "wave") return AvatarAction::greet;
    if (name == "think") return AvatarAction::think;
    if (name == "neutral") return AvatarAction::neutral;
    return std::nullopt;
}

std::optional<AvatarAction> takeAvatarCue(QString& body) {
    const auto first = body.indexOf('\n');
    if (first < 0 || !body.startsWith("BESTIE_ACTION: ")) return std::nullopt;
    const auto tag = body.left(first).trimmed().mid(15);
    body = body.mid(first + 1).trimmed();
    return parseAvatarAction({{"action", tag}});
}

} // namespace bestie::starter
