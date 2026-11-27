#include "pet_window.hpp"

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>

namespace st = bestie::starter;

PetWindow::PetWindow()
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus) {
    setObjectName("desktopPet");
    setWindowTitle("Bestie · 岚");
    setAccessibleName("岚：单击对话，拖动移动，右键打开菜单");
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setFixedSize(164, 205);
    setCursor(Qt::PointingHandCursor);
    connect(&tick_, &QTimer::timeout, this, [this] {
        if (action_ == st::AvatarAction::greet && clock_.elapsed() > 2100) setAction(st::AvatarAction::neutral);
        else update();
    });
    clock_.start();
}
void PetWindow::setAvailable(bool avatar, bool motion) {
    hasAvatar_ = avatar; hasMotion_ = motion;
    if (!motion) action_ = st::AvatarAction::neutral;
    refreshTimer(); update();
}
void PetWindow::setAction(st::AvatarAction action) {
    if (!hasMotion_) return;
    action_ = action; clock_.restart(); refreshTimer(); update();
}
void PetWindow::refreshTimer() {
    if (isVisible() && hasAvatar_ && hasMotion_) tick_.start(action_ == st::AvatarAction::neutral ? 140 : 33);
    else tick_.stop();
}
void PetWindow::showEvent(QShowEvent*) { refreshTimer(); }
void PetWindow::hideEvent(QHideEvent*) { tick_.stop(); pressed_ = dragging_ = false; }
void PetWindow::paintEvent(QPaintEvent*) {
    if (!hasAvatar_) return;
    QPainter p(this);
    const auto scale = qMin(width() / 240.0, height() / 300.0);
    p.translate((width() - 240 * scale) / 2, (height() - 300 * scale) / 2);
    p.scale(scale, scale);
    st::drawAvatar(p, hasMotion_ ? st::motion(action_, clock_.elapsed() / 1000.0) : st::Pose{});
}
void PetWindow::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    pressed_ = true; dragging_ = false;
    press_ = event->globalPosition().toPoint(); origin_ = pos();
}
void PetWindow::mouseMoveEvent(QMouseEvent* event) {
    if (!pressed_ || !(event->buttons() & Qt::LeftButton)) return;
    const auto delta = event->globalPosition().toPoint() - press_;
    if (dragging_ || delta.manhattanLength() >= QApplication::startDragDistance()) {
        dragging_ = true; move(origin_ + delta);
    }
}
void PetWindow::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton || (event->button() == Qt::LeftButton && !dragging_ &&
#ifdef Q_OS_MACOS
        event->modifiers().testFlag(Qt::MetaModifier)
#else
        false
#endif
        )) {
        pressed_ = dragging_ = false;
        if (openMenu) openMenu(event->globalPosition().toPoint());
        return;
    }
    if (event->button() != Qt::LeftButton || !pressed_) return;
    pressed_ = false;
    if (dragging_) { dragging_ = false; if (moved) moved(pos()); }
    else if (rect().contains(event->position().toPoint()) && openChat) openChat();
}
