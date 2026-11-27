#pragma once

#include "starter.hpp"

#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

class PetWindow final : public QWidget {
public:
    PetWindow();
    void setAvailable(bool avatar, bool motion);
    void setAction(bestie::starter::AvatarAction action);
    std::function<void()> openChat;
    std::function<void(const QPoint&)> openMenu;
    std::function<void(const QPoint&)> moved;
private:
    QTimer tick_;
    QElapsedTimer clock_;
    bestie::starter::AvatarAction action_ = bestie::starter::AvatarAction::neutral;
    QPoint press_, origin_;
    bool hasAvatar_{}, hasMotion_{}, pressed_{}, dragging_{};
    void refreshTimer();
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
};
