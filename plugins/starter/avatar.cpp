#include "starter.hpp"

#include <QPainter>
#include <QPainterPath>
#include <cmath>

namespace bestie::starter {
Pose motion(AvatarAction action, qreal t) {
    Pose p;
    p.head = std::sin(t * 1.9) * 2;
    p.blink = std::fmod(t, 4.3) > 4.11 ? 1 : 0;
    if (action == AvatarAction::greet) {
        p.shoulder = -69; p.elbow = -61 + 23 * std::sin(t * 12); p.eyes = 2;
    } else if (action == AvatarAction::think) {
        p.head += 9; p.eyes = -3; p.shoulder = -11;
    } else if (action == AvatarAction::speaking) {
        p.mouth = 0.22 + 0.7 * std::abs(std::sin(t * 13)); // Timing animation, not phoneme alignment.
        p.shoulder = -12; p.elbow = -18;
    }
    return p;
}

std::optional<AvatarAction> parseAvatarAction(const QJsonObject& command) {
    if (command.size() != 1) return std::nullopt;
    const auto name = command.value("action").toString();
    if (name == "wave") return AvatarAction::greet;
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

void drawAvatar(QPainter& p, const Pose& pose) {
    p.setRenderHint(QPainter::Antialiasing);
    p.save();
    p.translate(14.4, 18); p.scale(0.88, 0.88); // Room for a fully extended hand.
    auto ellipse = [&](QRectF r, QColor color) { p.setPen(Qt::NoPen); p.setBrush(color); p.drawEllipse(r); };
    auto path = [&](const QPainterPath& shape, const QBrush& brush) { p.setPen(Qt::NoPen); p.setBrush(brush); p.drawPath(shape); };
    auto stroke = [&](QPainterPath shape, QColor color, qreal width) {
        p.setBrush(Qt::NoBrush); p.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.drawPath(shape);
    };
    ellipse({42, 268, 156, 17}, QColor(25, 53, 56, 45));
    // Back hair, torso and articulated right arm occupy different depth planes.
    ellipse({62, 29, 115, 173}, QColor("#203337"));
    QPainterPath jacket; jacket.moveTo(81, 157); jacket.quadTo(120, 139, 158, 157); jacket.quadTo(187, 163, 184, 266);
    jacket.quadTo(121, 281, 54, 265); jacket.quadTo(49, 176, 81, 157); jacket.closeSubpath();
    QLinearGradient fabric(58, 150, 178, 274); fabric.setColorAt(0, QColor("#8ac9ac")); fabric.setColorAt(1, QColor("#32685e"));
    path(jacket, fabric);
    QPainterPath collar; collar.moveTo(95, 153); collar.lineTo(120, 169); collar.lineTo(142, 151); collar.lineTo(121, 211); collar.closeSubpath();
    path(collar, QColor("#fcf5d7"));
    QPainterPath seam; seam.moveTo(120, 215); seam.lineTo(119, 272); stroke(seam, QColor("#b0d6b2"), 2);
    for (int y : {218, 243, 265}) ellipse({124, qreal(y), 5, 5}, QColor("#f5d58d"));
    p.save(); p.translate(162, 176); p.rotate(pose.shoulder);
    QPainterPath upper; upper.moveTo(0, 0); upper.quadTo(14, 27, 7, 48); stroke(upper, QColor("#397f70"), 25);
    p.translate(7, 48); p.rotate(pose.elbow);
    QPainterPath fore; fore.moveTo(0, 0); fore.quadTo(2, 18, -2, 35); stroke(fore, QColor("#64a88c"), 21);
    ellipse({-12, 32, 18, 25}, QColor("#f1b29b"));
    p.restore();
    ellipse({105, 133, 29, 31}, QColor("#e7a590"));
    p.save(); p.translate(120, 142); p.rotate(pose.head); p.translate(-120, -142);
    ellipse({72, 50, 96, 102}, QColor("#efae99"));
    QLinearGradient skin(86, 64, 156, 147); skin.setColorAt(0, QColor("#ffe0c5")); skin.setColorAt(1, QColor("#efaa92"));
    path([&] { QPainterPath f; f.addEllipse(QRectF(76, 45, 88, 104)); return f; }(), skin);
    QPainterPath fringe; fringe.moveTo(67, 102); fringe.cubicTo(49, 56, 76, 23, 116, 25);
    fringe.cubicTo(174, 17, 190, 70, 162, 106); fringe.quadTo(157, 74, 144, 66);
    fringe.quadTo(122, 86, 87, 85); fringe.quadTo(80, 96, 76, 124); fringe.closeSubpath();
    QLinearGradient hair(68, 40, 160, 104); hair.setColorAt(0, QColor("#487774")); hair.setColorAt(1, QColor("#203337")); path(fringe, hair);
    for (int x : {96, 139}) {
        if (pose.blink > 0.5) { QPainterPath lid; lid.moveTo(x - 8, 103); lid.quadTo(x, 105, x + 8, 101); stroke(lid, QColor("#38433f"), 2); continue; }
        ellipse({qreal(x - 10), 96, 20, 16}, QColor("#fff8e5"));
        ellipse({x - 4.0 + pose.eyes, 98, 9, 12}, QColor("#315952"));
        ellipse({x - 1.0 + pose.eyes, 99, 3, 3}, QColor("#fff8e5"));
    }
    ellipse({82, 116, 16, 6}, QColor(225, 106, 105, 85)); ellipse({144, 116, 15, 6}, QColor(225, 106, 105, 85));
    if (pose.mouth > 0.12) ellipse({112, 126, 15, 3 + 12 * pose.mouth}, QColor("#a24f53"));
    else { QPainterPath smile; smile.moveTo(111, 127); smile.quadTo(119, 134, 129, 126); stroke(smile, QColor("#a45c5e"), 2); }
    ellipse({71, 117, 7, 13}, QColor("#ead282"));
    QPainterPath pin; pin.moveTo(142, 55); pin.lineTo(158, 46); stroke(pin, QColor("#f5d58d"), 3);
    ellipse({151, 46, 8, 8}, QColor("#dce6a8"));
    p.restore();
    p.restore();
}
} // namespace bestie::starter
