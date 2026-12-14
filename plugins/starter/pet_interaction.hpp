#pragma once

#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QWidget>
#include <functional>

class QLabel;
class QPushButton;
class QPlainTextEdit;
class QTimer;

namespace bestie::starter {
// The presentation plugin does not talk to a model, audio device, or role rig.
// It consumes current call state and issues explicit user intents to its host adapter.
class PetInteraction final : public QObject {
public:
    enum class Call { disconnected, connecting, listening, hearing, transcribing, replying, speaking };
    enum class Recovery { none, replySource };
    struct Intents {
        std::function<void()> connect, stop;
        std::function<bool(QString)> send;
        std::function<void(QRect)> menu;
        std::function<void(bool)> flutter;
        std::function<void(Recovery)> configure;
        std::function<std::function<void()>()> restoreExternalFocus;
    };
    explicit PetInteraction(Intents);
    void setEnabled(bool);
    void setAnchor(QRect silhouette, qreal bodyCenterX, bool inside);
    void setFlutter(bool available, bool checked);
    void setCall(Call, bool muted);
    void showComposer();
    void showReply(QString text, QString source);
    void deliverReply(QString text, QString source);
    void showFeedback(QString message, Recovery = Recovery::none);
    void showCallError(QString message, Recovery = Recovery::none);
    void closeSurfaces();
    [[nodiscard]] bool presenting() const;

private:
    enum class Page { none, composer, waiting, preview, full, notice };
    Intents intents_;
    QWidget quick_, indicator_, panel_;
    QPushButton *callButton_{}, *flutter_{}, *dot_{}, *expand_{}, *copy_{}, *type_{}, *stop_{}, *recover_{};
    QLabel *description_{}, *preview_{}, *source_{}, *feedback_{};
    QPlainTextEdit* input_{};
    bool composing_{}, submitting_{};
    QString message_;
    Recovery recovery_{Recovery::none};
    QPlainTextEdit* full_{};
    QTimer *hoverExit_{}, *replyTimeout_{};
    std::function<void()> restoreExternal_;
    QPointer<QWidget> priorWindow_, priorFocus_;
    QRect anchor_;
    qreal centerX_{};
    Page page_{Page::none};
    Call call_{Call::disconnected};
    bool enabled_{};
    QString reply_, replySource_;
    void place(QWidget&, bool callDot = false);
    void show(Page, bool focus = false);
    void send();
    void refreshFeedback();
    bool eventFilter(QObject*, QEvent*) override;
};
} // namespace bestie::starter
