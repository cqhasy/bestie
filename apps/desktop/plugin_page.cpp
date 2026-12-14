#include "plugin_page.hpp"
#include "settings_style.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QPixmap>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace bp = bestie::plugin;
namespace {
QString id(const bestie::starter::Catalog::PluginInfo& p) { return QString::fromStdString(p.installed.package.id); }
QString state(const bestie::starter::Catalog::PluginInfo& p) {
    if (!p.registered) return "可添加";
    if (!p.builtin) return "本地 · 不可运行";
    if (p.running) return "已启用";
    return p.bindings.empty() ? "已停用" : "未就绪";
}
QString mark(const QString& group) {
    if (group == "外观") return "◉";
    if (group == "回复") return "✦";
    if (group == "语音") return "≋";
    if (group == "存储") return "▤";
    if (group == "交互") return "↗";
    return "＋";
}
QString cardText(const bestie::starter::Catalog::PluginInfo& p) {
    if (id(p).endsWith("avatar-lan")) return "一只会滚动、扇耳和眨眼的球形桌宠。";
    if (id(p).endsWith("local-llama")) return "使用本机模型回答，支持断网对话。";
    if (id(p).endsWith("voicestudio")) return "用选定的声音朗读回复，支持连续通话。";
    if (id(p).endsWith("pet-interaction")) return "在角色旁通话、打字和查看回复。";
    if (id(p).endsWith("codex-bridge")) return "可选的回复来源，连接你已有的 Codex 配置。";
    return p.description;
}
QWidget* badge(const bestie::starter::Catalog::PluginInfo& p) {
    auto* icon = desktopStyle::label(mark(p.group), "pluginMark");
    icon->setAlignment(Qt::AlignCenter); icon->setFixedSize(36, 36);
    if (p.builtin && id(p).endsWith("avatar-lan")) {
        static const auto portrait = [] {
            const auto frame = bestie::starter::renderAvatar({});
            const auto crop = qRound(frame.width() * .44);
            return QPixmap::fromImage(frame.copy((frame.width()-crop)/2, (frame.height()-crop)/2, crop, crop)
                                      .scaled(68, 68, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }();
        auto image = portrait; image.setDevicePixelRatio(2); icon->setPixmap(image);
    }
    return icon;
}
}

PluginPage::PluginPage(bestie::starter::Catalog& catalog, QWidget* parent) : QWidget(parent), catalog_(catalog) {
    setObjectName("pluginPage");
    auto* frame = new QVBoxLayout(this); frame->setContentsMargins(0, 0, 0, 0);
    pages_ = new QStackedWidget; frame->addWidget(pages_);
    catalogPage_ = new QWidget;
    auto* body = new QVBoxLayout(catalogPage_); body->setContentsMargins(25, 23, 25, 16); body->setSpacing(12);
    heading_ = desktopStyle::label("插件市场", "title"); body->addWidget(heading_);
    summary_ = desktopStyle::label("为 Bestie 选择新的角色、声音和能力。", "muted"); body->addWidget(summary_);
    auto* views = new QHBoxLayout; views->setSpacing(3);
    discover_ = new QPushButton("发现"); installed_ = new QPushButton("已安装");
    discover_->setObjectName("discoverPlugins"); installed_->setObjectName("myPlugins");
    auto* group = new QButtonGroup(this);
    for (auto* b : {discover_, installed_}) { b->setCheckable(true); desktopStyle::button(b,"marketView"); group->addButton(b); views->addWidget(b); }
    views->addStretch(1); body->addLayout(views);
    auto* tools = new QHBoxLayout; tools->setSpacing(8);
    search_ = new QLineEdit; search_->setObjectName("pluginSearch"); search_->setPlaceholderText("搜索插件");
    search_->setAccessibleName("搜索插件"); search_->setClearButtonEnabled(true);
    filter_ = desktopStyle::choice("pluginFilter", "按类别筛选", 130);
    filter_->addItems({"所有类别", "外观", "语音", "回复", "能力", "交互", "存储"});
    tools->addWidget(search_, 1); tools->addWidget(filter_); body->addLayout(tools);
    count_ = desktopStyle::label({}, "muted"); body->addWidget(count_);
    scroll_ = new QScrollArea; scroll_->setWidgetResizable(true); scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    cards_ = new QWidget; cards_->setObjectName("pluginCards");
    grid_ = new QGridLayout(cards_); grid_->setContentsMargins(0, 0, 2, 0); grid_->setSpacing(10); grid_->setAlignment(Qt::AlignTop);
    grid_->setSizeConstraint(QLayout::SetMinimumSize);
    scroll_->setWidget(cards_); body->addWidget(scroll_, 1);
    scroll_->viewport()->installEventFilter(this);
    pages_->addWidget(catalogPage_);
    connect(discover_, &QPushButton::clicked, this, [this] { setLibrary(false); });
    connect(installed_, &QPushButton::clicked, this, [this] { setLibrary(true); });
    connect(search_, &QLineEdit::textChanged, this, [this] { scroll_->verticalScrollBar()->setValue(0); renderCards(); });
    connect(filter_, &QComboBox::currentIndexChanged, this, [this] { scroll_->verticalScrollBar()->setValue(0); renderCards(); });
    setLibrary(false);
}

void PluginPage::browse(QString category) {
    setLibrary(false);
    search_->clear(); filter_->setCurrentIndex(std::max(0, filter_->findText(category)));
}
void PluginPage::openPlugin(const bp::Package& key) {
    setLibrary(false);
    showDetail(key);
}
void PluginPage::setLibrary(bool library) {
    library_ = library;
    (library ? installed_ : discover_)->setChecked(true);
    summary_->setText(library ? "查看当前使用的插件，或调整启停状态。" : "为 Bestie 选择新的角色、声音和能力。");
    pages_->setCurrentWidget(catalogPage_); detail_.reset();
    reload(); scroll_->verticalScrollBar()->setValue(0);
}
void PluginPage::reload() {
    rows_ = library_ ? catalog_.inventory() : catalog_.discover();
    if (!library_) {
        const auto rank = [](const Plugin& p) {
            const auto key = id(p);
            if (key.endsWith("avatar-lan")) return 0;
            if (key.endsWith("pet-interaction")) return 1;
            if (key.endsWith("voicestudio")) return 2;
            if (key.endsWith("local-llama")) return 3;
            return 4;
        };
        std::stable_sort(rows_.begin(), rows_.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
    }
    if (detail_) { auto key = *detail_; showDetail(key); }
    else renderCards();
}
void PluginPage::renderCards() {
    while (auto* item = grid_->takeAt(0)) { delete item->widget(); delete item; }
    columns_ = scroll_->viewport()->width() >= 500 ? 2 : 1;
    for (int c = 0; c < 2; ++c) grid_->setColumnStretch(c, c < columns_ ? 1 : 0);
    const auto term = search_->text().trimmed();
    int n = 0;
    for (const auto& p : rows_) {
        if (filter_->currentIndex() && p.group != filter_->currentText()) continue;
        if (!term.isEmpty() && !p.name.contains(term, Qt::CaseInsensitive) && !p.description.contains(term, Qt::CaseInsensitive)
            && !p.group.contains(term, Qt::CaseInsensitive) && !id(p).contains(term, Qt::CaseInsensitive)) continue;
        auto* card = new QWidget(cards_); card->setObjectName("pluginCard");
        card->setAttribute(Qt::WA_StyledBackground);
        card->setMinimumHeight(115);
        auto* cardLayout = new QVBoxLayout(card); cardLayout->setContentsMargins(12, 10, 12, 10); cardLayout->setSpacing(7);
        auto* top = new QHBoxLayout;
        top->addWidget(badge(p));
        auto* names = new QVBoxLayout; names->setSpacing(1);
        names->addWidget(desktopStyle::label(p.name, "section")); names->addWidget(desktopStyle::label(p.group, "muted"));
        top->addLayout(names, 1); cardLayout->addLayout(top);
        cardLayout->addWidget(desktopStyle::label(cardText(p), "muted"), 1);
        auto* footer = new QHBoxLayout;
        footer->addWidget(desktopStyle::label(state(p), "statusBadge"), 0, Qt::AlignVCenter); footer->addStretch(1);
        auto* view = new QPushButton("详情  ›"); desktopStyle::button(view, "quiet"); view->setAccessibleName("查看 " + p.name);
        connect(view, &QPushButton::clicked, this, [this, key = p.installed.package] { showDetail(key); });
        footer->addWidget(view); cardLayout->addLayout(footer);
        grid_->addWidget(card, n / columns_, n % columns_); ++n;
    }
    count_->setText(term.isEmpty() && !filter_->currentIndex() && !library_ ? "Bestie 官方目录" : QString("%1 个插件").arg(n));
    if (!n) grid_->addWidget(desktopStyle::label(
        library_ && rows_.empty() ? "还没有安装插件。可在「发现」中选一个添加。" : "没有匹配的插件。试试其他关键词或类别。", "muted"),
        0, 0, 1, columns_);
}

void PluginPage::showDetail(const bp::Package& key) {
    auto all = catalog_.discover();
    if (library_) all = catalog_.inventory();
    const auto match = std::ranges::find_if(all, [&](const Plugin& p) { return p.installed.package == key; });
    if (match == all.end()) { setLibrary(library_); return; }
    const auto model = *match;
    if (auto* old = pages_->widget(1)) { pages_->removeWidget(old); old->setParent(nullptr); old->deleteLater(); }
    detail_ = key;
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page); layout->setContentsMargins(25, 23, 25, 20); layout->setSpacing(16);
    auto* back = new QPushButton(library_ ? "‹  已安装" : "‹  发现"); back->setObjectName("pluginBack");
    layout->addWidget(back, 0, Qt::AlignLeft);
    connect(back, &QPushButton::clicked, this, [this] { detail_.reset(); pages_->setCurrentWidget(catalogPage_); renderCards(); search_->setFocus(); });
    auto* hero = new QHBoxLayout; hero->setSpacing(12); hero->addWidget(badge(model));
    auto* titles = new QVBoxLayout; titles->setSpacing(3); titles->addWidget(desktopStyle::label(model.name, "title"));
    titles->addWidget(desktopStyle::label((model.builtin ? QString("Bestie 官方") : QString("本地包")) + "  ·  " + model.group, "muted"));
    hero->addLayout(titles, 1);
    if (model.builtin) {
        const auto text = !model.registered ? "添加" : model.bindings.empty() ? "启用" : "停用";
        auto* action = new QPushButton(text); action->setObjectName("pluginAction");
        if (model.bindings.empty()) desktopStyle::button(action, "primary");
        connect(action, &QPushButton::clicked, this, [this, model] { change(model); });
        hero->addWidget(action, 0, Qt::AlignVCenter);
    }
    layout->addLayout(hero);
    layout->addWidget(desktopStyle::label(model.description, "body"));
    layout->addWidget(desktopStyle::label(state(model) + "  ·  v" + QString::fromStdString(key.version), "muted"));
    if (!model.registered)
        layout->addWidget(desktopStyle::label("来自随 Bestie 提供的官方目录。添加后可单独选择是否启用。", "muted"));
    if (model.running && configurePlugin && (id(model).endsWith("codex-bridge") || id(model).endsWith("local-llama"))) {
        auto* configure = new QPushButton("配置…"); layout->addWidget(configure, 0, Qt::AlignLeft);
        connect(configure, &QPushButton::clicked, this, [this, key] { configurePlugin(key); });
    }
    if (!model.builtin && model.installed.archive_bytes && model.bindings.empty()) {
        auto* remove = new QPushButton("移除本地副本…"); desktopStyle::button(remove, "danger"); layout->addWidget(remove, 0, Qt::AlignLeft);
        connect(remove, &QPushButton::clicked, this, [this, key] {
            if (QMessageBox::question(this,"移除插件","移除本地副本？用户数据和原始文件会保留。") != QMessageBox::Yes) return;
            try { catalog_.uninstallArchive(key); setLibrary(true); }
            catch (const std::exception& e) { QMessageBox::warning(this,"无法移除",QString::fromUtf8(e.what())); }
        });
    }
    layout->addStretch(); pages_->addWidget(page); pages_->setCurrentWidget(page); back->setFocus(Qt::OtherFocusReason);
}
void PluginPage::change(const Plugin& p) {
    const auto key = p.installed.package;
    try {
        if (!p.registered) catalog_.installOfficial(key);
        else {
            const bool enable = p.bindings.empty();
            if (!enable) {
                const auto affected = catalog_.stopImpact(key);
                const auto extra = affected.isEmpty() ? QString() : "\n也会停用：" + affected.join("、");
                if (QMessageBox::question(this, "停用插件", "停用「" + p.name + "」？已有数据会保留。" + extra) != QMessageBox::Yes) return;
            }
            if (enable && id(p).endsWith("codex-bridge") && QMessageBox::question(this, "启用 Codex 连接器",
                "启用可选的 Codex 回复入口？向提供商发送内容前仍需单独确认。") != QMessageBox::Yes) return;
            catalog_.setEnabled(key, enable);
            if (configurationChanged) configurationChanged();
        }
        reload();
    } catch (const std::exception& e) {
        if (configurationChanged) configurationChanged();
        reload(); QMessageBox::warning(this, "无法完成变更", QString::fromUtf8(e.what()));
    }
}
bool PluginPage::eventFilter(QObject* object, QEvent* event) {
    if (object == scroll_->viewport() && event->type() == QEvent::Resize &&
        columns_ != (scroll_->viewport()->width() >= 500 ? 2 : 1)) {
        if (pages_->currentWidget() == catalogPage_) QTimer::singleShot(0, this, [this] {
            if (pages_->currentWidget() == catalogPage_ && columns_ != (scroll_->viewport()->width() >= 500 ? 2 : 1)) renderCards();
        });
    }
    return QWidget::eventFilter(object, event);
}
