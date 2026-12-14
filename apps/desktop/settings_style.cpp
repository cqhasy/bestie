#include "settings_style.hpp"

#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QCheckBox>
#include <QListView>
#include <QMenu>
#include <QScreen>
#include <QShowEvent>
#include <QPaintEvent>
#include <algorithm>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QProxyStyle>
#include <QStyleOption>
#include <QFormLayout>
#include <QLabel>
#include <QPalette>
#include <QScrollArea>
#include <QVBoxLayout>

#ifdef Q_OS_MACOS
#include "pet_surfaces_macos.hpp"
#endif
namespace desktopStyle {
namespace {
void checkmark(QPainter& painter, QPointF at) {
    painter.drawLine(at + QPointF(-4, 0), at + QPointF(-1, 3));
    painter.drawLine(at + QPointF(-1, 3), at + QPointF(5, -4));
}
constexpr int menuRadius = 15;
class ActionMenuStyle final : public QProxyStyle {
public:
    ActionMenuStyle() : QProxyStyle(QStringLiteral("Fusion")) {}
    int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* owner) const override {
        if (metric == PM_MenuPanelWidth) return 1;
        if (metric == PM_MenuHMargin || metric == PM_MenuVMargin) return 5;
        return QProxyStyle::pixelMetric(metric, option, owner);
    }
    QSize sizeFromContents(ContentsType kind, const QStyleOption* option, const QSize& size, const QWidget* owner) const override {
        if (kind == CT_MenuItem) {
            auto* item = qstyleoption_cast<const QStyleOptionMenuItem*>(option);
            if (item && item->menuItemType == QStyleOptionMenuItem::Separator) return {162, 7};
            if (item) return {qMax(162, item->fontMetrics.horizontalAdvance(item->text) + 62), qMax(24, item->fontMetrics.height() + 6)};
        }
        return QProxyStyle::sizeFromContents(kind, option, size, owner);
    }
    void drawControl(ControlElement element, const QStyleOption* option, QPainter* p, const QWidget* owner) const override {
        const auto* item = qstyleoption_cast<const QStyleOptionMenuItem*>(option);
        if (element != CE_MenuItem || !item) { QProxyStyle::drawControl(element, option, p, owner); return; }
        p->save(); p->setRenderHint(QPainter::Antialiasing);
        const auto rect = item->rect;
        const bool dark = item->palette.color(QPalette::Window).lightness() < 128;
        const bool enabled = item->state.testFlag(State_Enabled);
        const int mid = rect.center().y();
        if (item->menuItemType == QStyleOptionMenuItem::Separator) {
            p->setPen(dark ? QColor(255, 255, 255, 29) : QColor(0, 0, 0, 28));
            p->drawLine(rect.left() + 10, mid, rect.right() - 10, mid);
        } else {
            if (enabled && item->state.testFlag(State_Selected)) {
                auto accent = item->palette.color(QPalette::Active, QPalette::Highlight);
                accent.setAlpha(dark ? 78 : 42);
                p->setBrush(accent); p->setPen(Qt::NoPen); p->drawRoundedRect(rect.adjusted(1, 0, -1, 0), 7, 7);
            }
            auto ink = item->palette.color(enabled ? QPalette::Active : QPalette::Disabled, QPalette::WindowText);
            p->setFont(item->font); p->setPen(ink);
            p->drawText(rect.adjusted(31, 0, -26, 0), Qt::AlignLeft | Qt::AlignVCenter, item->text);
            p->setPen(QPen(ink, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (item->checked) checkmark(*p, QPointF(rect.left() + 15, mid));
            else if (!item->icon.isNull()) item->icon.paint(p, QRect(rect.left() + 7, mid - 8, 16, 16));
            if (item->menuItemType == QStyleOptionMenuItem::SubMenu) {
                const QPointF at(rect.right() - 13, mid);
                p->drawPolyline(QPolygonF{at + QPointF(-2, -3.5), at + QPointF(2, 0), at + QPointF(-2, 3.5)});
            }
        }
        p->restore();
    }
};
class ActionMenu final : public QMenu {
public:
    explicit ActionMenu(QWidget* parent) : QMenu(parent) {
        setAttribute(Qt::WA_TranslucentBackground); setAutoFillBackground(false);
        setSeparatorsCollapsible(true);
        auto* menuStyle = new ActionMenuStyle; menuStyle->setParent(this); setStyle(menuStyle);
    }
private:
    void showEvent(QShowEvent* event) override {
#ifdef Q_OS_MACOS
        hasMaterial_ = bestie::starter::installMacFloatingMaterial(*this, 0, menuRadius, dark(), false) != 0;
#endif
        QMenu::showEvent(event);
    }
    bool dark() const { return palette().color(QPalette::Window).lightness() < 128; }
    void paintEvent(QPaintEvent* event) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        const int alpha = hasMaterial_ ? (dark() ? 58 : 83) : 248;
        p.setBrush(dark() ? QColor(37, 38, 43, alpha) : QColor(255, 255, 255, alpha));
        p.setPen(dark() ? QColor(255, 255, 255, 56) : QColor(110, 117, 129, 52));
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), menuRadius, menuRadius);
        for (auto* action : actions()) {
            const auto row = actionGeometry(action);
            if (!action->isVisible() || row.isEmpty() || !event->rect().intersects(row)) continue;
            QStyleOptionMenuItem item; initStyleOption(&item, action); item.rect = row;
            style()->drawControl(QStyle::CE_MenuItem, &item, &p, this);
        }
    }
    bool hasMaterial_{};
};
class SettingToggle final : public QCheckBox {
public:
    SettingToggle() { setFixedSize(39, 25); setAttribute(Qt::WA_Hover); }
private:
    bool hitButton(const QPoint& at) const override { return rect().contains(at); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        const auto accent = palette().color(QPalette::Active, QPalette::Highlight);
        const QRectF track(2, 3, 35, 19);
        QColor fill = isChecked() ? accent : QColor(dark ? "#505158" : "#dcdde2");
        if (!isEnabled()) fill.setAlpha(130);
        else if (isDown()) fill = fill.darker(112);
        p.setBrush(fill); p.setPen(Qt::NoPen); p.drawRoundedRect(track, 9.5, 9.5);
        p.setBrush(QColor(isEnabled() ? "#ffffff" : "#e2e2e2"));
        p.drawEllipse(QRectF(isChecked() ? 20 : 4, 5, 15, 15));
        if (hasFocus()) {
            p.setBrush(Qt::NoBrush); p.setPen(QPen(accent, 1));
            p.drawRoundedRect(track.adjusted(-1.5, -1.5, 1.5, 1.5), 11, 11);
        }
    }
};
class ChoiceRows final : public QStyledItemDelegate {
public:
    explicit ChoiceRows(QComboBox* box) : QStyledItemDelegate(box), box_(box) {}
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        auto size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(qMax(size.height() + 10, 30));
        size.rwidth() += 34;
        return size;
    }
    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        p->save(); p->setRenderHint(QPainter::Antialiasing);
        const auto rect = option.rect.adjusted(4, 1, -4, -1);
        const bool dark = box_->palette().color(QPalette::Window).lightness() < 128;
        const bool focused = option.state.testFlag(QStyle::State_Selected) || option.state.testFlag(QStyle::State_MouseOver);
        const bool enabled = option.state.testFlag(QStyle::State_Enabled);
        const bool checked = box_->currentIndex() == index.row();
        if (focused && enabled) {
            const auto accent = box_->palette().color(QPalette::Active, QPalette::Highlight);
            auto fill = accent; fill.setAlpha(dark ? 64 : 33);
            p->setPen(Qt::NoPen); p->setBrush(fill); p->drawRoundedRect(rect, 7, 7);
        }
        const auto ink = box_->palette().color(enabled ? QPalette::Active : QPalette::Disabled, QPalette::Text);
        p->setFont(option.font); p->setPen(ink);
        const auto text = rect.adjusted(9, 0, -29, 0);
        p->drawText(text, Qt::AlignVCenter | Qt::AlignLeft,
                    option.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight, text.width()));
        if (checked) {
            p->setPen(QPen(ink, 1.55, Qt::SolidLine, Qt::RoundCap));
            checkmark(*p, QPointF(rect.right() - 13, rect.center().y()));
        }
        p->restore();
    }
private:
    QComboBox* box_;
};
class ChoiceList final : public QListView {
public:
    explicit ChoiceList(QComboBox* box) : box_(box) {}
private:
    void paintEvent(QPaintEvent* event) override {
        {
            QPainter p(viewport()); p.setRenderHint(QPainter::Antialiasing);
            const bool dark = box_->palette().color(QPalette::Window).lightness() < 128;
            p.setBrush(dark ? QColor("#29292c") : QColor("#fdfdfe"));
            p.setPen(QColor(dark ? "#49494d" : "#dcdce1"));
            p.drawRoundedRect(QRectF(viewport()->rect()).adjusted(.5, .5, -.5, -.5), 10, 10);
        }
        QListView::paintEvent(event);
    }
    QComboBox* box_;
};
class ChoiceStyle final : public QProxyStyle {
public:
    ChoiceStyle() : QProxyStyle(QStringLiteral("Fusion")) {}
    QRect subControlRect(ComplexControl control, const QStyleOptionComplex* option, SubControl part,
                         const QWidget* owner) const override {
        if (control == CC_ComboBox && part == SC_ComboBoxListBoxPopup) return option->rect.adjusted(0, -4, 0, 4);
        return QProxyStyle::subControlRect(control, option, part, owner);
    }
};
class Choice final : public QComboBox {
public:
    using QComboBox::QComboBox;
private:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        const auto bounds = QRectF(rect()).adjusted(.5, .5, -.5, -.5);
        const bool active = view()->isVisible() || underMouse();
        const bool enabled = isEnabled();
        p.setBrush(dark ? QColor(active ? "#353538" : "#2e2e31") : QColor(active ? "#ebebef" : "#f3f3f5"));
        p.setPen(QPen(hasFocus() && enabled ? palette().color(QPalette::Active, QPalette::Highlight)
                                            : QColor(dark ? "#464649" : "#dedee3"), 1));
        p.drawRoundedRect(bounds, 8, 8);
        const auto ink = palette().color(enabled ? QPalette::Active : QPalette::Disabled, QPalette::Text);
        p.setPen(ink);
        const auto text = rect().adjusted(10, 0, -28, 0);
        p.drawText(text, Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(currentText(), Qt::ElideRight, text.width()));
        p.setPen(QPen(ink, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const auto center = QPointF(width() - 14, height() / 2.);
        p.drawPolyline(QPolygonF{center + QPointF(-3.5, -1.5), center + QPointF(0, 2), center + QPointF(3.5, -1.5)});
    }
};
QColor mix(QColor a, QColor b, qreal t) {
    return QColor::fromRgbF(a.redF() * (1-t) + b.redF() * t,
                            a.greenF() * (1-t) + b.greenF() * t,
                            a.blueF() * (1-t) + b.blueF() * t);
}
QString sheet(const QPalette& palette) {
    const bool dark = palette.color(QPalette::Window).lightness() < 128;
    const QColor accent = palette.color(QPalette::Active, QPalette::Highlight);
    auto css = QString::fromLatin1(R"(
#settingsWindow { background: @base; color: @ink; }
#settingsRail { background: @rail; border-right: 1px solid @edge; }
#settingsRail QListWidget { background: transparent; border: 0; outline: 0; color: @ink; }
#settingsRail QListWidget::item { border: 1px solid transparent; border-radius: 8px; padding: 7px 10px; margin: 2px 0; }
#settingsRail QListWidget::item:hover { background: @hover; }
#settingsRail QListWidget::item:selected { background: @selected; color: @ink; font-weight: 600; }
#settingsRail QListWidget::item:focus { border-color: @accent; }
QLabel[uiRole="brand"] { font-size: 17px; font-weight: 700; color: @ink; }
QLabel[uiRole="title"] { font-size: 23px; font-weight: 700; color: @ink; }
QLabel[uiRole="section"] { font-size: 14px; font-weight: 600; color: @ink; }
QLabel[uiRole="muted"] { font-size: 12px; color: @muted; }
QLabel[uiRole="state"] { color: @muted; }
QLabel[uiRole="statusBadge"] { background: @rail; color: @muted; padding: 3px 7px; border-radius: 8px; font-size: 11px; }
#settingsWindow QPushButton[uiRole="quiet"] { background: transparent; border-color: transparent; }
#settingsWindow QPushButton[uiRole="quiet"]:hover { background: @hover; }
#settingsWindow QPushButton[uiRole="quiet"]:focus { border-color: @accent; }
#chatWindow { background: @base; }
#chatWindow QPlainTextEdit { color: @ink; background: @surface; border: 1px solid @edge; border-radius: 12px; padding: 10px; }
#chatWindow QPushButton { background: @surface; border: 1px solid @edge; border-radius: 8px; padding: 6px 10px; }
#chatWindow QPushButton:hover { background: @hover; }
#chatWindow QPushButton:focus { border-color: @accent; }
QWidget[uiRole="insetGroup"] { background: @surface; border: 1px solid @edge; border-radius: 12px; }
QWidget[uiRole="rowRule"] { background: @edge; }
QComboBox[uiRole="choice"] { combobox-popup: 0; combobox-list-mousetracking: 1; border: 0; }
QComboBox[uiRole="choice"]::drop-down { border: 0; width: 26px; }
QComboBox[uiRole="choice"] QAbstractItemView { background: transparent; color: @ink; border: 0; outline: 0; }
QWidget[uiRole="card"] { background: @surface; border: 1px solid @edge; border-radius: 12px; }
#settingsWindow QScrollArea { background: transparent; border: 0; }
#settingsWindow QScrollArea > QWidget > QWidget { background: @base; }
#pluginCard { background: @surface; border: 1px solid @edge; border-radius: 13px; }
QLabel[uiRole="pluginMark"] { background: @rail; color: @ink; font-size: 17px; border-radius: 7px; }
#settingsWindow QPushButton[uiRole="marketView"] { background: transparent; border-color: transparent; padding: 3px 14px; }
#settingsWindow QPushButton[uiRole="marketView"]:checked { background: @selected; font-weight: 600; }
#settingsWindow QPushButton[uiRole="marketView"]:focus { border-color: @accent; }
#settingsWindow QPushButton, #settingsWindow QLineEdit { background: @surface; border: 1px solid @edge; border-radius: 6px; min-height: 24px; padding: 3px 9px; color: @ink; }
#settingsWindow QPushButton:hover { background: @hover; }
#settingsWindow QPushButton:focus, #settingsWindow QLineEdit:focus, #settingsWindow QTreeWidget:focus { border-color: @accent; }
#settingsWindow QPushButton[uiRole="primary"] { background: @action; border-color: @action; color: @onAction; font-weight: 600; }
#settingsWindow QPushButton[uiRole="primary"]:hover { background: @actionHover; }
#settingsWindow QPushButton[uiRole="primary"]:focus { border-color: @accent; }
#settingsWindow QPushButton[uiRole="danger"] { color: @danger; }
#settingsWindow QPushButton:disabled { color: @muted; background: @rail; border-color: @edge; }
)");
    const auto token = [&](const char* name, const char* light, const char* night) { css.replace(name, dark ? night : light); };
    token("@actionHover", "#404040", "#d4d4d4"); token("@action", "#242424", "#ededed");
    token("@onAction", "#ffffff", "#181818"); token("@danger", "#a23836", "#ffb1ad");
    token("@base", "#fafafa", "#1d1d1d"); token("@rail", "#f1f1f1", "#232323");
    token("@surface", "#ffffff", "#252525"); token("@hover", "#eeeeee", "#303030");
    token("@ink", "#222222", "#eeeeee"); token("@muted", "#585858", "#b5b5b5"); token("@edge", "#dddddd", "#454545");
    css.replace("@selected", mix(QColor(dark ? "#282828" : "#f4f4f4"), accent, dark ? .27 : .13).name());
    css.replace("@accent", accent.name());
    return css;
}
}
QMenu* actionMenu(QWidget* parent) { return new ActionMenu(parent); }
void popupMenu(QMenu& menu, QRect anchor) {
    const auto* screen = QGuiApplication::screenAt(anchor.center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const auto area = screen->availableGeometry().adjusted(5, 5, -5, -5);
    const auto size = menu.sizeHint();
    constexpr int gap = 3;
    const auto below = anchor.bottom() + 1 + gap;
    const auto above = anchor.top() - size.height() - gap;
    const int x = qRound(anchor.x() + (anchor.width() - size.width()) / 2.);
    int y = below;
    if (below + size.height() > area.bottom() + 1 && (above >= area.top() || anchor.top() - area.top() > area.bottom() - anchor.bottom())) y = above;
    menu.popup({std::clamp(x, area.left(), qMax(area.left(), area.right() - size.width() + 1)),
                std::clamp(y, area.top(), qMax(area.top(), area.bottom() - size.height() + 1))});
}
void apply(QWidget& window) {
    window.setStyleSheet(sheet(QApplication::palette()));
}
QLabel* label(const QString& text, const char* role, QWidget* parent) {
    auto* out = new QLabel(text, parent);
    out->setTextFormat(Qt::PlainText);
    out->setWordWrap(true);
    out->setProperty("uiRole", QLatin1StringView(role));
    return out;
}
void button(QWidget* widget, const char* role) { widget->setProperty("uiRole", QLatin1StringView(role)); }
QCheckBox* toggle(const QString& label) {
    auto* control = new SettingToggle;
    control->setAccessibleName(label);
    return control;
}
QComboBox* choice(const char* name, const QString& accessibleLabel, int width) {
    auto* box = new Choice;
    // Use list geometry rather than the macOS menu style, which aligns the
    // selected row over the trigger even with a custom item view.
    auto* style = new ChoiceStyle;
    style->setParent(box); box->setStyle(style);
    box->setObjectName(QLatin1StringView(name));
    box->setAccessibleName(accessibleLabel);
    box->setProperty("uiRole", "choice");
    box->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    box->setMinimumWidth(qMin(126, width)); box->setMaximumWidth(width); box->setFixedHeight(32);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->setMinimumContentsLength(10);
    box->setAttribute(Qt::WA_Hover);
    box->setMaxVisibleItems(7);
    auto* list = new ChoiceList(box);
    list->setMouseTracking(true); list->setUniformItemSizes(true);
    box->setView(list);
    box->setItemDelegate(new ChoiceRows(box));
    auto* popup = list->window();
    popup->setAttribute(Qt::WA_TranslucentBackground);
    popup->setAutoFillBackground(false);
    QObject::connect(box, &QComboBox::currentTextChanged, box, [box](const QString& text) { box->setToolTip(text); });
    return box;
}
QVBoxLayout* group(QVBoxLayout& page) {
    auto* inset = new QWidget;
    inset->setProperty("uiRole", "insetGroup"); inset->setAttribute(Qt::WA_StyledBackground);
    auto* rows = new QVBoxLayout(inset); rows->setContentsMargins(15, 2, 15, 2); rows->setSpacing(0);
    page.addWidget(inset);
    return rows;
}
void row(QVBoxLayout& group, const QString& title, QLabel* hint, QWidget* control) {
    if (group.count()) {
        auto* line = new QWidget;
        line->setAttribute(Qt::WA_StyledBackground); line->setProperty("uiRole", "rowRule");
        line->setFixedHeight(1); group.addWidget(line);
    }
    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 10, 0, 10); row->setSpacing(16);
    auto* copy = new QVBoxLayout; copy->setSpacing(3);
    copy->addWidget(label(title, "section"));
    if (hint) copy->addWidget(hint);
    row->addLayout(copy, 1); row->addWidget(control, 0, Qt::AlignVCenter);
    group.addLayout(row);
}
QFormLayout* section(QVBoxLayout* page, const QString& title, const QString& description) {
    auto* card = new QWidget;
    card->setProperty("uiRole", "card"); card->setAttribute(Qt::WA_StyledBackground);
    auto* box = new QVBoxLayout(card); box->setContentsMargins(15, 12, 15, 14); box->setSpacing(8);
    box->addWidget(label(title, "section"));
    if (!description.isEmpty()) box->addWidget(label(description, "muted"));
    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setHorizontalSpacing(16); form->setVerticalSpacing(10);
    box->addLayout(form); page->addWidget(card);
    return form;
}
QWidget* page(const char* name, const QString& title, const QString& description, QVBoxLayout*& content) {
    auto* scroll = new QScrollArea;
    scroll->setObjectName(QLatin1StringView(name)); scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    content = new QVBoxLayout(body); content->setContentsMargins(26, 24, 26, 22); content->setSpacing(14);
    auto* heading = new QVBoxLayout; heading->setSpacing(4);
    heading->addWidget(label(title, "title")); heading->addWidget(label(description, "muted"));
    content->addLayout(heading); scroll->setWidget(body);
    return scroll;
}
}
