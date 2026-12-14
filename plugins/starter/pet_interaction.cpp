#include "pet_interaction.hpp"
#ifdef Q_OS_MACOS
#include "pet_surfaces_macos.hpp"
#endif

#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QInputMethodEvent>
#include <QInputMethod>
#include <QScopedValueRollback>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPainter>
#include <QPainterPath>
#include <QStyleHints>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace bestie::starter {
namespace {
constexpr int quickInset = 6; // Transparent space for the exterior shadow.
constexpr int quickPadX = 8;
constexpr int quickPadY = 6;
constexpr int bodyToBarGap = 3; // Measure from the visible shape, excluding the shadow.
QPainterPath capsule(const QRectF& rect) {
    QPainterPath path;
    path.addRoundedRect(rect, rect.height() / 2, rect.height() / 2);
    return path;
}
QPainterPath quickShape(const QWidget& widget, int innerInset = 0) {
    const int inset = quickInset + innerInset;
    return capsule(QRectF(widget.rect()).adjusted(inset, inset, -inset, -inset));
}

class QuickSurface final : public QWidget {
public:
    explicit QuickSurface(QWidget* parent) : QWidget(parent) {}
    void prepare() {
#ifdef Q_OS_MACOS
        nativeMaterial_ = installMacFloatingMaterial(*parentWidget(), quickInset, parentWidget()->height() / 2 - quickInset,
                                                    palette().color(QPalette::Window).lightness() < 128, true);
#endif
    }
private:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto shape = quickShape(*this);
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        for (int radius = 5; radius >= 1; --radius) {
            p.setPen(QPen(QColor(0, 0, 0, 2 + (5 - radius)), radius * 2));
            p.save(); p.translate(0, 1); p.drawPath(shape); p.restore();
        }
        const auto bounds = shape.boundingRect();
        QLinearGradient tint(bounds.topLeft(), bounds.bottomLeft());
        const int alpha = nativeMaterial_ == 2 ? (dark ? 40 : 30) : nativeMaterial_ ? (dark ? 48 : 22) : 220;
        tint.setColorAt(0, dark ? QColor(62, 62, 66, alpha) : QColor(255, 255, 255, alpha));
        tint.setColorAt(1, dark ? QColor(32, 32, 36, alpha) : QColor(245, 245, 249, alpha));
        // Erase the inside half of the painted shadow before adding the surface.
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillPath(shape, tint);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        QLinearGradient rim(bounds.topLeft(), bounds.bottomLeft());
        rim.setColorAt(0, QColor(255, 255, 255, dark ? 132 : 235));
        rim.setColorAt(.48, QColor(255, 255, 255, dark ? 34 : 100));
        rim.setColorAt(1, dark ? QColor(185, 211, 255, 75) : QColor(75, 84, 103, 66));
        p.setPen(QPen(QBrush(rim), 1)); p.drawPath(shape);
    }
    int nativeMaterial_{};
};

enum class QuickGlyph { phone, keyboard, flutter, more };
class QuickButton final : public QPushButton {
public:
    QuickButton(QString text, QuickGlyph glyph) : QPushButton(std::move(text)), glyph_(glyph) {
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(28);
    }
    QSize sizeHint() const override {
        return {text().isEmpty() ? 28 : 27 + fontMetrics().horizontalAdvance(text()), 28};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }
private:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        const auto ink = palette().color(QPalette::WindowText);
        const auto accent = palette().color(QPalette::Active, QPalette::Highlight);
        if (isChecked() || underMouse() || isDown()) {
            const auto& surface = *parentWidget();
            const auto origin = mapTo(&surface, QPoint{});
            p.save();
            p.setClipPath(quickShape(surface, 2).translated(-origin.x(), -origin.y()));
            const auto highlight = capsule(QRectF(rect()).adjusted(3, 3, -3, -3));
            if (isChecked()) {
                auto fill = accent; fill.setAlpha(52);
                p.fillPath(highlight, fill);
            }
            if (underMouse() || isDown()) {
                const int shade = dark ? 255 : 0;
                p.fillPath(highlight, QColor(shade, shade, shade, isDown() ? 35 : 18));
            }
            p.restore();
        }
        p.setPen(QPen(ink, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const bool iconOnly = text().isEmpty();
        constexpr qreal icon = 14;
        p.save();
        p.translate(iconOnly ? (width() - icon) / 2 : (width() - icon - 5 - fontMetrics().horizontalAdvance(text())) / 2,
                    (height() - icon) / 2. - 1);
        p.setBrush(Qt::NoBrush);
        switch (glyph_) {
        case QuickGlyph::phone: {
            QPainterPath handset;
            handset.moveTo(2.2, 2.3); handset.cubicTo(.7, 4.3, 2.7, 7.7, 4.8, 9.7);
            handset.cubicTo(7.0, 11.8, 10.3, 13.1, 11.8, 11.9);
            handset.lineTo(12.7, 10.8); handset.quadTo(13.0, 10.3, 12.4, 9.9);
            handset.lineTo(9.8, 8.2); handset.quadTo(9.3, 7.9, 8.9, 8.4);
            handset.lineTo(8.2, 9.1); handset.quadTo(5.8, 8.0, 4.8, 5.8);
            handset.lineTo(5.6, 5.0); handset.quadTo(6.0, 4.6, 5.7, 4.0);
            handset.lineTo(4.0, 1.7); handset.quadTo(3.7, 1.2, 3.2, 1.5); handset.closeSubpath();
            p.drawPath(handset);
            break;
        }
        case QuickGlyph::keyboard:
            p.drawRoundedRect(QRectF(0.8, 2.8, 12.4, 8.4), 2, 2);
            for (qreal x : {3.4, 5.8, 8.2, 10.6}) p.drawPoint(QPointF(x, 5.8));
            p.drawLine(QPointF(4.6, 8.3), QPointF(9.4, 8.3));
            break;
        case QuickGlyph::flutter:
            for (int side : {-1, 1}) {
                p.save(); p.translate(7, 0); p.scale(side, 1);
                QPainterPath ear;
                ear.moveTo(.9, 10.8); ear.cubicTo(.8, 7.4, 2.6, 3.2, 5.6, 2.2);
                ear.cubicTo(6.9, 4.6, 5.5, 9.4, .9, 10.8);
                p.drawPath(ear); p.restore();
            }
            break;
        case QuickGlyph::more:
            p.setPen(Qt::NoPen); p.setBrush(ink);
            for (qreal x : {2.5, 7.0, 11.5}) p.drawEllipse(QPointF(x, 7), 1, 1);
            break;
        }
        p.restore();
        if (!iconOnly) {
            p.setPen(ink);
            const int x = qRound((width() + icon + 5 - fontMetrics().horizontalAdvance(text())) / 2);
            p.drawText(QRect(x, -1, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
        }
    }
    QuickGlyph glyph_;
};
constexpr auto floating = Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint;
void configure(QWidget& widget, const char* name, bool passive) {
    widget.setWindowFlags(passive ? floating | Qt::WindowDoesNotAcceptFocus : floating);
    widget.setObjectName(QLatin1StringView(name));
    widget.setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
    widget.setAttribute(Qt::WA_MacAlwaysShowToolWindow);
    widget.setWindowFlag(Qt::CustomizeWindowHint);
#endif
    widget.setAutoFillBackground(true);
}
void display(QWidget& widget) {
    if (widget.isVisible()) return;
#ifdef Q_OS_MACOS
    joinMacDesktopSpaces(widget);
#endif
    widget.show();
    widget.raise();
}
}

PetInteraction::PetInteraction(Intents intents) : intents_(std::move(intents)) {
    configure(quick_, "petQuickActions", true);
    configure(indicator_, "petCallIndicator", true);
    configure(panel_, "petConversation", false);
    quick_.setAccessibleName("桌宠快捷操作");
    panel_.setAccessibleName("桌宠对话");
    panel_.setWindowTitle("Bestie");
    panel_.setAttribute(Qt::WA_TranslucentBackground);
    panel_.setAutoFillBackground(false);
    panel_.setStyleSheet(QStringLiteral(
        "#petPanelSurface { background: palette(window); border: 1px solid palette(midlight); border-radius: 16px; }"
        "QLabel { color: palette(window-text); }"
        "QPlainTextEdit { background: palette(base); color: palette(text); border: 1px solid palette(midlight); border-radius: 8px; padding: 4px; }"
        "#petDraft, #petDraft:focus { background: transparent; border: 0; padding: 2px 3px; }"
        "#petFeedback { color: palette(window-text); font-size: 12px; }"
        "QPushButton { background: palette(alternate-base); border: 1px solid transparent; border-radius: 8px; min-height: 26px; padding: 0 9px; }"
        "QPushButton:hover { background: palette(midlight); }"
        "QPushButton:focus { border-color: palette(highlight); }"
        "#petSend { background: palette(window-text); color: palette(window); border-radius: 13px; font-weight: 600; padding: 0; }"
        "#petSend:hover { background: palette(text); }"
        "#petSend:disabled { background: palette(midlight); color: palette(window-text); }"
        "#petClose { background: transparent; padding: 0; } #petClose:hover { background: palette(midlight); }"));
    quick_.installEventFilter(this);
    panel_.installEventFilter(this);
    hoverExit_ = new QTimer(this);
    hoverExit_->setSingleShot(true);
    hoverExit_->setInterval(240);
    connect(hoverExit_, &QTimer::timeout, this, [this] { quick_.hide(); });
    replyTimeout_ = new QTimer(this);
    replyTimeout_->setSingleShot(true);
    replyTimeout_->setInterval(8500);
    connect(replyTimeout_, &QTimer::timeout, this, [this] {
        if (page_ != Page::preview) return;
        if (panel_.underMouse() || panel_.isActiveWindow() || preview_->hasSelectedText()) replyTimeout_->start();
        else show(Page::none);
    });
    quick_.setWindowFlag(Qt::NoDropShadowWindowHint);
    quick_.setAttribute(Qt::WA_TranslucentBackground);
    quick_.setAutoFillBackground(false);
    auto* frame = new QHBoxLayout(&quick_);
    frame->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QuickSurface(&quick_);
    frame->addWidget(bar);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(quickInset + quickPadX, quickInset + quickPadY, quickInset + quickPadX, quickInset + quickPadY);
    row->setSpacing(2);
    callButton_ = new QuickButton("通话", QuickGlyph::phone); callButton_->setObjectName("petStartCall");
    auto* type = new QuickButton("打字", QuickGlyph::keyboard); type->setObjectName("petStartTyping");
    flutter_ = new QuickButton("", QuickGlyph::flutter); flutter_->setObjectName("petFlutter");
    flutter_->setCheckable(true); flutter_->hide();
    auto* menu = new QuickButton("", QuickGlyph::more); menu->setObjectName("petMore"); menu->setAccessibleName("更多操作");
    row->addWidget(callButton_); row->addWidget(type); row->addWidget(flutter_); row->addWidget(menu);
    setFlutter(false, false);
    connect(flutter_, &QPushButton::clicked, this, [this](bool on) { if (intents_.flutter) intents_.flutter(on); });
    connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, bar, [bar] {
        QTimer::singleShot(0, bar, [bar] { if (bar->isVisible()) bar->prepare(); bar->update(); });
    });
    connect(callButton_, &QPushButton::clicked, this, [this] {
        if (call_ == Call::disconnected) { quick_.hide(); if (intents_.connect) intents_.connect(); }
        else if (intents_.menu) intents_.menu(quick_.geometry().adjusted(quickInset, quickInset, -quickInset, -quickInset));
    });
    connect(type, &QPushButton::clicked, this, [this] { showComposer(); });
    connect(menu, &QPushButton::clicked, this, [this] {
        if (intents_.menu) intents_.menu(quick_.geometry().adjusted(quickInset, quickInset, -quickInset, -quickInset));
    });
    auto* dotRow = new QHBoxLayout(&indicator_); dotRow->setContentsMargins(0, 0, 0, 0);
    dot_ = new QPushButton("●"); dot_->setFixedSize(26, 24); dot_->setFocusPolicy(Qt::NoFocus); dotRow->addWidget(dot_);
    dot_->setFlat(true); indicator_.setAutoFillBackground(false); indicator_.setAttribute(Qt::WA_TranslucentBackground);
    connect(dot_, &QPushButton::clicked, this, [this] {
        if (intents_.menu) intents_.menu(indicator_.geometry());
    });
    auto* panelLayout = new QVBoxLayout(&panel_); panelLayout->setContentsMargins(0, 0, 0, 0);
    auto* sheet = new QWidget; sheet->setObjectName("petPanelSurface"); sheet->setAttribute(Qt::WA_StyledBackground);
    panelLayout->addWidget(sheet);
    auto* stack = new QVBoxLayout(sheet); stack->setContentsMargins(10, 7, 8, 7); stack->setSpacing(7);
    auto* top = new QHBoxLayout; top->setSpacing(4);
    description_ = new QLabel; description_->setTextFormat(Qt::PlainText); description_->setWordWrap(true); top->addWidget(description_, 1);
    auto* composer = new QWidget; composer->setObjectName("petComposer");
    auto* edit = new QHBoxLayout(composer); edit->setContentsMargins(0, 0, 0, 0); edit->setSpacing(4);
    input_ = new QPlainTextEdit; input_->setObjectName("petDraft"); input_->setAccessibleName("消息"); input_->setPlaceholderText("和岚说点什么…");
    input_->setFixedHeight(29); input_->setTabChangesFocus(true);
    input_->installEventFilter(this); edit->addWidget(input_, 1);
    auto* sendButton = new QPushButton("↑"); sendButton->setObjectName("petSend"); sendButton->setAccessibleName("发送");
    sendButton->setToolTip("发送（Enter）"); sendButton->setFixedSize(27, 27); sendButton->setEnabled(false);
    edit->addWidget(sendButton, 0, Qt::AlignVCenter); top->addWidget(composer, 1);
    connect(input_, &QPlainTextEdit::textChanged, this, [this, sendButton] {
        sendButton->setEnabled(!input_->toPlainText().trimmed().isEmpty());
        const int height = qBound(29, 8 + input_->fontMetrics().lineSpacing() * qMin(4, input_->blockCount()), 80);
        if (input_->height() != height) { input_->setFixedHeight(height); if (page_ == Page::composer) place(panel_); }
    });
    connect(sendButton, &QPushButton::clicked, this, [this] {
        if (composing_) QGuiApplication::inputMethod()->commit();
        send();
    });
    auto* close = new QPushButton("×"); close->setObjectName("petClose"); close->setAccessibleName("收起"); close->setFixedSize(25, 27); top->addWidget(close, 0, Qt::AlignVCenter);
    connect(close, &QPushButton::clicked, this, [this] { show(Page::none); }); stack->addLayout(top);
    auto* feedbackRow = new QHBoxLayout; feedbackRow->setSpacing(5);
    feedback_ = new QLabel; feedback_->setObjectName("petFeedback"); feedback_->setTextFormat(Qt::PlainText); feedback_->setWordWrap(true);
    feedbackRow->addWidget(feedback_, 1);
    recover_ = new QPushButton("去配置"); recover_->setAccessibleName("配置回复来源"); feedbackRow->addWidget(recover_);
    connect(recover_, &QPushButton::clicked, this, [this] { if (intents_.configure) intents_.configure(recovery_); });
    stack->addLayout(feedbackRow);
    preview_ = new QLabel; preview_->setTextFormat(Qt::PlainText); preview_->setWordWrap(true);
    preview_->setTextInteractionFlags(Qt::TextSelectableByMouse); stack->addWidget(preview_);
    full_ = new QPlainTextEdit; full_->setReadOnly(true); full_->setFixedHeight(166); full_->installEventFilter(this); stack->addWidget(full_);
    source_ = new QLabel; source_->setStyleSheet("font-size: 11px; color: palette(placeholder-text);"); source_->setTextFormat(Qt::PlainText); stack->addWidget(source_);
    auto* actionBar = new QWidget;
    auto* actions = new QHBoxLayout(actionBar); actions->setContentsMargins(0, 0, 0, 0); actions->addStretch();
    expand_ = new QPushButton("展开"); copy_ = new QPushButton("复制全文"); type_ = new QPushButton("打字追问"); stop_ = new QPushButton("停止");
    for (auto* b : {expand_, copy_, type_, stop_}) actions->addWidget(b);
    stack->addWidget(actionBar);
    connect(expand_, &QPushButton::clicked, this, [this] { show(Page::full, true); });
    connect(copy_, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(reply_); });
    connect(type_, &QPushButton::clicked, this, [this] { showComposer(); });
    connect(stop_, &QPushButton::clicked, this, [this] { if (intents_.stop) intents_.stop(); show(Page::none); });
    panel_.setFixedWidth(302);
}

void PetInteraction::setEnabled(bool enabled) {
    enabled_ = enabled;
    if (!enabled) closeSurfaces();
}
void PetInteraction::setFlutter(bool available, bool checked) {
    const auto title = checked ? QString("收起耳片") : QString("扇动耳片");
    flutter_->setChecked(checked);
    flutter_->setToolTip(title); flutter_->setAccessibleName(title);
    const bool changed = flutter_->isHidden() == available;
    flutter_->setVisible(available);
    if (changed && quick_.isVisible()) place(quick_);
}
void PetInteraction::setAnchor(QRect silhouette, qreal bodyCenterX, bool inside) {
    const bool changed = anchor_ != silhouette || !qFuzzyCompare(centerX_, bodyCenterX);
    anchor_ = silhouette; centerX_ = bodyCenterX;
    if (!enabled_) return;
    if (changed) {
        place(indicator_, true);
        if (page_ != Page::none) place(panel_);
    }
    if (anchor_.isEmpty()) { hoverExit_->stop(); quick_.hide(); return; }
    if (call_ != Call::disconnected) display(indicator_);
    if (QApplication::activePopupWidget()) { hoverExit_->stop(); return; } // Preserve its visible anchor.
    const bool overBar = quick_.isVisible() && quickShape(quick_).contains(quick_.mapFromGlobal(QCursor::pos()));
#ifdef Q_OS_MACOS
    if (quick_.isVisible()) setMacQuickPassthrough(quick_, !overBar);
#endif
    if (page_ == Page::none && (inside || overBar)) {
        if (changed && quick_.isVisible()) place(quick_);
        hoverExit_->stop();
        if (!quick_.isVisible()) {
            place(quick_);
            static_cast<QuickSurface*>(quick_.layout()->itemAt(0)->widget())->prepare();
            display(quick_);
        }
    } else if (quick_.isVisible() && !hoverExit_->isActive()) hoverExit_->start();
}
void PetInteraction::setCall(Call call, bool muted) {
    call_ = call;
    if (call != Call::disconnected && page_ == Page::notice) show(Page::none);
    callButton_->setText(call == Call::disconnected ? "通话" : "通话中");
    if (quick_.isVisible()) place(quick_);
    dot_->setText(muted ? "○" : "●");
    QString state;
    switch (call) {
    case Call::disconnected: break;
    case Call::connecting: state = "正在准备麦克风"; break;
    case Call::listening: state = "正在听"; break;
    case Call::hearing: state = "正在听你说"; break;
    case Call::transcribing: state = "正在识别"; break;
    case Call::replying: state = "正在回应"; break;
    case Call::speaking: state = "正在播放"; break;
    }
    if (muted) state = call == Call::connecting ? QString("麦克风已静音") : "麦克风已静音 · " + state;
    dot_->setAccessibleName("通话控件 · " + state);
    dot_->setToolTip(state);
    if (call == Call::disconnected || !enabled_) indicator_.hide();
    else { place(indicator_, true); display(indicator_); }
}
void PetInteraction::showComposer() { if (enabled_) show(Page::composer, true); }
void PetInteraction::showReply(QString text, QString source) {
    if (!enabled_ || text.isEmpty()) return;
    reply_ = std::move(text); replySource_ = std::move(source); show(Page::preview);
}
void PetInteraction::deliverReply(QString text, QString source) {
    if (page_ == Page::waiting) showReply(std::move(text), std::move(source));
}
void PetInteraction::refreshFeedback() {
    feedback_->setText(message_);
    feedback_->setVisible(!message_.isEmpty());
    recover_->setVisible(!message_.isEmpty() && recovery_ != Recovery::none);
    if (panel_.isVisible()) place(panel_);
}
void PetInteraction::showFeedback(QString message, Recovery recovery) {
    if (!enabled_ || (page_ != Page::waiting && !(submitting_ && page_ == Page::composer))) return;
    message_ = std::move(message); recovery_ = recovery;
    if (page_ == Page::waiting) { description_->hide(); stop_->hide(); stop_->parentWidget()->hide(); }
    if (!submitting_) refreshFeedback();
}
void PetInteraction::showCallError(QString message, Recovery recovery) {
    if (!enabled_) return;
    const bool keepDraftOpen = page_ == Page::composer;
    if (!keepDraftOpen) show(Page::notice);
    message_ = std::move(message); recovery_ = recovery;
    refreshFeedback();
}
void PetInteraction::closeSurfaces() {
    hoverExit_->stop(); quick_.hide(); indicator_.hide(); show(Page::none);
}
bool PetInteraction::presenting() const { return page_ != Page::none || call_ != Call::disconnected; }

void PetInteraction::place(QWidget& widget, bool callDot) {
    const auto* screen = anchor_.isEmpty() ? QGuiApplication::screenAt(QCursor::pos()) : QGuiApplication::screenAt(anchor_.center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const auto area = screen->availableGeometry();
    if (&widget == &quick_) {
        widget.layout()->invalidate();
        widget.layout()->activate();
        widget.resize(widget.layout()->sizeHint());
        widget.layout()->activate();
    } else if (&widget == &panel_) {
        auto* layout = widget.layout();
        layout->activate();
        const int measured = layout->totalHeightForWidth(widget.width());
        widget.resize(widget.width(), measured >= 0 ? measured : layout->sizeHint().height());
        layout->activate();
    } else widget.adjustSize();
    QPoint at;
    if (anchor_.isEmpty() && callDot) at = area.bottomRight() - QPoint(widget.width() + 16, widget.height() + 16);
    else if (anchor_.isEmpty()) at = area.center() - QPoint(widget.width()/2, widget.height()/2);
    else if (callDot) at = QPoint(anchor_.right() + 4, anchor_.top() + 6);
    else if (&widget == &quick_) at = QPoint(qRound(centerX_ - widget.width() / 2.), anchor_.bottom() + 1 + bodyToBarGap - quickInset);
    else at = QPoint(anchor_.left() - widget.width() - 10, anchor_.top());
    if (&widget == &quick_ && !anchor_.isEmpty() && at.y() + widget.height() - quickInset > area.bottom() + 1)
        at.setY(anchor_.top() - (widget.height() - quickInset) - bodyToBarGap);
    if (&widget == &panel_ && !anchor_.isEmpty() && at.x() < area.left()) {
        at.setX(anchor_.right() + 10);
        if (at.x() + widget.width() > area.right()) at = QPoint(qRound(centerX_ - widget.width() / 2.), anchor_.top() - widget.height() - 40);
    }
    at.setX(std::clamp(at.x(), area.left(), std::max(area.left(), area.right() - widget.width() + 1)));
    at.setY(std::clamp(at.y(), area.top(), std::max(area.top(), area.bottom() - widget.height() + 1)));
    if (widget.pos() != at) widget.move(at);
}
void PetInteraction::show(Page page, bool focus) {
    page_ = page;
    message_.clear(); recovery_ = Recovery::none;
    replyTimeout_->stop();
    if (page == Page::none) {
        const bool restore = panel_.isActiveWindow();
        if (restore && restoreExternal_) restoreExternal_();
        panel_.hide();
        restoreExternal_ = {};
        if (restore && priorWindow_ && priorWindow_->isVisible()) {
            priorWindow_->activateWindow(); if (priorFocus_) priorFocus_->setFocus();
        }
        priorWindow_.clear(); priorFocus_.clear(); return;
    }
    quick_.hide();
    const bool preview = page == Page::preview, full = page == Page::full, reply = preview || full;
    description_->setText(page == Page::notice ? "通话未接通" : page == Page::waiting ? "正在等待回复…" : full ? "完整回复" : "回复");
    description_->setVisible(page != Page::composer);
    input_->parentWidget()->setVisible(page == Page::composer);
    preview_->setVisible(preview); full_->setVisible(full); source_->setVisible(reply);
    const auto first = reply_.section('\n', 0, 2).simplified();
    const bool clipped = first != reply_.simplified() || first.size() > 76;
    preview_->setText(clipped ? first.left(76) + "…" : first); preview_->setMaximumWidth(326);
    if (full) full_->setPlainText(reply_);
    source_->setText(replySource_);
    expand_->setVisible(preview && clipped); copy_->setVisible(full); type_->setVisible(reply); stop_->setVisible(page == Page::waiting);
    stop_->parentWidget()->setVisible(reply || page == Page::waiting);
    refreshFeedback();
    if (focus && QApplication::activeWindow() != &panel_) {
        priorWindow_ = QApplication::activeWindow(); priorFocus_ = QApplication::focusWidget();
        if (intents_.restoreExternalFocus) restoreExternal_ = intents_.restoreExternalFocus();
    }
    place(panel_); display(panel_);
    if (preview) replyTimeout_->start();
    if (focus) {
        panel_.raise(); panel_.activateWindow();
        (page == Page::composer ? static_cast<QWidget*>(input_) : full_)->setFocus(Qt::OtherFocusReason);
    }
}
void PetInteraction::send() {
    const auto text = input_->toPlainText().trimmed();
    if (!enabled_ || composing_ || submitting_ || text.isEmpty() || !intents_.send) return;
    if (text.size() > 1500) {
        message_ = "最多可发送 1500 字，请缩短后再试。"; recovery_ = Recovery::none; refreshFeedback(); return;
    }
    show(Page::waiting);
    const QScopedValueRollback submitting(submitting_, true);
    if (intents_.send(text)) { input_->clear(); if (page_ == Page::waiting) refreshFeedback(); }
    else if (enabled_ && page_ == Page::waiting) {
        const auto message = message_.isEmpty() ? QString("消息未发送，草稿已保留。") : message_;
        const auto recovery = recovery_;
        show(Page::composer, true);
        message_ = message; recovery_ = recovery; refreshFeedback();
    }
}
bool PetInteraction::eventFilter(QObject* object, QEvent* event) {
    if (object == &quick_ && event->type() == QEvent::Enter) hoverExit_->stop();
    if (object == input_ && event->type() == QEvent::InputMethod)
        composing_ = !static_cast<QInputMethodEvent*>(event)->preeditString().isEmpty();
    if (object == input_ && event->type() == QEvent::FocusOut) composing_ = false;
    if (object != &quick_ && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (composing_) return false;
        if (key->key() == Qt::Key_Escape) { show(Page::none); return true; }
        if (object == input_ && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !key->modifiers().testFlag(Qt::ShiftModifier)) {
            send(); return true;
        }
    }
    return QObject::eventFilter(object, event);
}
} // namespace bestie::starter
