#include "pet_window.hpp"
#include "pet_window_hit.hpp"
#ifdef Q_OS_MACOS
#include "pet_surfaces_macos.hpp"
#endif

#include <QApplication>
#include <QCursor>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QSpan>
#include <algorithm>
#include <cmath>

namespace st = bestie::starter;

PetWindow::PetWindow()
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus) {
    setObjectName("desktopPet");
    setWindowTitle("Bestie · 岚");
    setAccessibleName("岚：轻碰互动，拖动移动，Shift 加拖动旋转视角，右键打开菜单");
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
    // Keep Qt from marking this floating panel as a primary full-screen window.
    setWindowFlag(Qt::CustomizeWindowHint);
#endif
    const int side = qRound(st::avatarCanvasSize * (164. / 240));
    setFixedSize(side, side);
    bodyCenterX_ = side / 2.;
    setCursor(Qt::PointingHandCursor);
    connect(&tick_, &QTimer::timeout, this, [this] {
        const auto dt = std::min(stepClock_.restart() / 1000.0, .10);
        if (roaming_ && !roamPaused_ && !pressed_ && !QApplication::activePopupWidget()) {
            if (const auto* current = QGuiApplication::screenAt(frameGeometry().center())) {
                const auto area = current->availableGeometry();
                const QRectF limits(area.x(), area.y(), qMax(0, area.width() - width()), qMax(0, area.height() - height()));
                roam_.advance(limits, displayScale(), dt);
                view_.rolling = roam_.rolling;
                move(roam_.position.toPoint());
            }
        }
        const auto target = earsOpen_ ? 1. : 0.;
        earBlend_ += std::clamp(target - earBlend_, -dt * 4, dt * 4);
        if ((action_ == st::AvatarAction::greet && clock_.elapsed() > 1850) ||
            (action_ == st::AvatarAction::touch && clock_.elapsed() > 365)) setAction(st::AvatarAction::neutral);
        else { refreshTimer(); update(); }
    });
    connect(&pointerTick_, &QTimer::timeout, this, [this] { updatePointerPassthrough(); });
    stepClock_.start();
    earClock_.start();
    clock_.start();
}
void PetWindow::setAvailable(bool avatar, bool motion) {
    hasAvatar_ = avatar; hasMotion_ = motion;
    if (!motion || !avatar) {
        action_ = st::AvatarAction::neutral;
        roaming_ = earsOpen_ = false;
        earBlend_ = 0;
    }
    if (!avatar) { setHitShape({}); resetView(); }
    refreshTimer(); update();
}
void PetWindow::stopMotion() { setAvailable(hasAvatar_, false); }
void PetWindow::setAction(st::AvatarAction action) {
    if (!hasMotion_) return;
    action_ = action; clock_.restart(); refreshTimer(); update();
}
qreal PetWindow::displayScale() const { return width() / qreal(st::avatarCanvasSize); }
void PetWindow::resetView() { view_ = {}; roam_.rolling = {}; update(); }
void PetWindow::setRoaming(bool enabled) {
    if (enabled && (!hasAvatar_ || !hasMotion_)) return;
    if (roaming_ == enabled) return;
    roaming_ = enabled;
    roam_.position = pos();
    if (!enabled && moved) moved(pos());
    refreshTimer();
}
void PetWindow::setEarsOpen(bool enabled) {
    if (enabled && (!hasAvatar_ || !hasMotion_)) return;
    if (enabled && earBlend_ == 0) earClock_.restart();
    earsOpen_ = enabled;
    refreshTimer();
}
void PetWindow::refreshTimer() {
    if (!isVisible() || !hasAvatar_ || !hasMotion_) { tick_.stop(); return; }
    const int interval = roaming_ || earsOpen_ || action_ != st::AvatarAction::neutral || earBlend_ != (earsOpen_ ? 1 : 0) ? 33 : 90;
    if (!tick_.isActive() || tick_.interval() != interval) { stepClock_.restart(); tick_.start(interval); }
}
void PetWindow::showEvent(QShowEvent*) {
#ifdef Q_OS_MACOS
    st::joinMacDesktopSpaces(*this);
#endif
    roam_.position = pos();
    refreshTimer();
    pointerTick_.start(30);
    updatePointerPassthrough();
}
void PetWindow::hideEvent(QHideEvent*) {
    tick_.stop(); pointerTick_.stop();
    pressed_ = rightPressed_ = dragging_ = orbiting_ = false;
    setRoaming(false);
    setCursor(Qt::PointingHandCursor);
    if (anchorChanged) anchorChanged({}, 0, false);
    if (hidden) hidden();
}
void PetWindow::moveEvent(QMoveEvent*) { updatePointerPassthrough(); }
void PetWindow::setHitShape(const QImage& silhouette) {
    // Rasterize in window coordinates, so the input follows ears, cutouts and view rotation.
    const auto image = silhouette.scaled(size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    std::vector<QRect> runs;
    for (int y = 0; y < image.height(); ++y) {
        const auto* pixels = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width();) {
            if (!qAlpha(pixels[x])) { ++x; continue; }
            const auto start = x++;
            while (x < image.width() && qAlpha(pixels[x])) ++x;
            runs.emplace_back(start, y, x - start, 1);
        }
    }
    QRegion region;
    region.setRects(QSpan<const QRect>(runs));
    if (region == hitShape_) return;
    hitShape_ = std::move(region);
    // Win32's per-pixel layered window already passes zero-alpha pixels through.
    updatePointerPassthrough();
}
void PetWindow::updatePointerPassthrough() {
    if (!isVisible()) return;
    const bool hit = hasAvatar_ && hitShape_.contains(mapFromGlobal(QCursor::pos()));
#ifdef Q_OS_MACOS
    setMacPetPassthrough(*this, !hit && !pressed_ && !rightPressed_);
#endif
    if (anchorChanged) {
        const auto shape = hitShape_.boundingRect();
        const auto origin = mapToGlobal(QPoint{});
        anchorChanged(shape.isEmpty() ? QRect{} : shape.translated(origin), origin.x() + bodyCenterX_, hit && !pressed_);
    }
}
void PetWindow::paintEvent(QPaintEvent*) {
    if (!hasAvatar_) { setHitShape({}); return; }
    auto pose = hasMotion_ ? st::motion(action_, clock_.elapsed() / 1000.0) : st::Pose{};
    // Keep a ball silhouette in motion, even if fluttering is enabled.
    if (roaming_) pose.earLeft = pose.earRight = 0;
    else if (earBlend_ > 0) {
        const auto spread = earBlend_ * earBlend_ * (3 - 2 * earBlend_);
        st::flutterEars(pose, earClock_.elapsed() / 1000., spread);
    }
    QPointF bodyCenter;
    const auto image = st::renderAvatar(pose, view_, &bodyCenter);
    bodyCenterX_ = bodyCenter.x() * displayScale();
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.drawImage(rect(), image);
    }
    setHitShape(image);
}
void PetWindow::mousePressEvent(QMouseEvent* event) {
    if (!hitShape_.contains(event->position().toPoint())) { event->ignore(); return; }
    if (event->button() == Qt::RightButton) { rightPressed_ = true; return; }
    if (event->button() != Qt::LeftButton) return;
    pressed_ = true; dragging_ = false;
    orbiting_ = event->modifiers().testFlag(Qt::ShiftModifier);
    startView_ = view_;
    press_ = event->globalPosition().toPoint(); origin_ = pos();
}
void PetWindow::mouseMoveEvent(QMouseEvent* event) {
    if (!pressed_ || !(event->buttons() & Qt::LeftButton)) return;
    const auto delta = event->globalPosition().toPoint() - press_;
    if (dragging_ || delta.manhattanLength() >= QApplication::startDragDistance()) {
        dragging_ = true;
        if (orbiting_) {
            setCursor(Qt::ClosedHandCursor);
            view_.yaw = std::remainder(startView_.yaw + delta.x() * 1.6, 360.);
            view_.pitch = std::clamp(startView_.pitch + delta.y() * 1.15, -85., 85.);
            update();
        } else {
            move(origin_ + delta);
            roam_.position = pos();
        }
    }
}
void PetWindow::mouseReleaseEvent(QMouseEvent* event) {
    const bool hit = hitShape_.contains(event->position().toPoint());
    if (event->button() == Qt::RightButton) rightPressed_ = false;
    if ((event->button() == Qt::RightButton && hit) || (event->button() == Qt::LeftButton && pressed_ && hit && !dragging_ &&
#ifdef Q_OS_MACOS
        event->modifiers().testFlag(Qt::MetaModifier) // Qt maps the Mac Control key to Meta.
#else
        false
#endif
        )) {
        pressed_ = dragging_ = orbiting_ = false;
        setCursor(Qt::PointingHandCursor);
        if (openMenu) openMenu(event->globalPosition().toPoint());
        updatePointerPassthrough();
        return;
    }
    if (event->button() != Qt::LeftButton || !pressed_) { updatePointerPassthrough(); return; }
    pressed_ = false;
    setCursor(Qt::PointingHandCursor);
    if (dragging_ && !orbiting_ && moved) moved(pos());
    else if (!dragging_ && !orbiting_ && hit && touched) touched();
    dragging_ = orbiting_ = false;
    updatePointerPassthrough();
}
