#pragma once

#include "starter.hpp"

#include <QElapsedTimer>
#include <QRegion>
#include <QTimer>
#include <QWidget>

class PetWindow final : public QWidget {
public:
    PetWindow();
    void setAvailable(bool avatar, bool motion);
    void stopMotion();
    void setAction(bestie::starter::AvatarAction action);
    void resetView();
    void setRoaming(bool enabled);
    void setEarsOpen(bool enabled);
    [[nodiscard]] bool roaming() const { return roaming_; }
    [[nodiscard]] bool earsOpen() const { return earsOpen_; }
    void setRoamPaused(bool paused) { roamPaused_ = paused; }
    std::function<void()> touched, hidden;
    std::function<void(QRect, qreal, bool)> anchorChanged;
    std::function<void(const QPoint&)> openMenu;
    std::function<void(const QPoint&)> moved;
private:
    QTimer tick_, pointerTick_;
    QRegion hitShape_;
    qreal bodyCenterX_{};
    bool rightPressed_{};
    QElapsedTimer clock_, stepClock_, earClock_;
    bestie::starter::AvatarView view_, startView_;
    bestie::starter::AvatarRoam roam_;
    qreal earBlend_{};
    bool roaming_{}, earsOpen_{}, orbiting_{}, roamPaused_{};
    qreal displayScale() const;
    bestie::starter::AvatarAction action_ = bestie::starter::AvatarAction::neutral;
    QPoint press_, origin_;
    bool hasAvatar_{}, hasMotion_{}, pressed_{}, dragging_{};
    void refreshTimer();
    void setHitShape(const QImage& silhouette);
    void updatePointerPassthrough();
    void moveEvent(QMoveEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
};
