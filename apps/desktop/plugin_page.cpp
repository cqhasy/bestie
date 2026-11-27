#include "plugin_page.hpp"

#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace bp = bestie::plugin;
namespace st = bestie::starter;
namespace {
QString state(const st::Catalog::PluginInfo& p) {
    if (!p.builtin) return p.bindings.empty() ? "仅导入 · 不可运行" : "已绑定 · 不可运行";
    if (p.running) return "已启用";
    return p.bindings.empty() ? "已停用" : "已绑定 · 未就绪";
}
QString packageId(const st::Catalog::PluginInfo& p) { return QString::fromStdString(p.installed.package.id); }
}

PluginPage::PluginPage(st::Catalog& catalog, QWidget* parent) : QWidget(parent), catalog_(catalog) {
    setObjectName("pluginPage");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 14, 12, 12);
    auto* top = new QHBoxLayout;
    summary_ = new QLabel;
    auto* import = new QPushButton("导入插件…");
    top->addWidget(summary_); top->addStretch(); top->addWidget(import); layout->addLayout(top);
    list_ = new QTreeWidget;
    list_->setObjectName("installedPlugins");
    list_->setHeaderLabels({"插件", "类别", "状态", "版本"});
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int i = 1; i < 4; ++i) list_->header()->setSectionResizeMode(i, QHeaderView::ResizeToContents);
    layout->addWidget(list_, 1);
    detail_ = new QLabel; detail_->setWordWrap(true); detail_->setTextFormat(Qt::PlainText); detail_->setMinimumHeight(52);
    layout->addWidget(detail_);
    auto* controls = new QHBoxLayout;
    note_ = new QLabel; note_->setWordWrap(true); note_->setTextFormat(Qt::PlainText);
    controls->addWidget(note_, 1);
    toggle_ = new QPushButton("启用"); remove_ = new QPushButton("移除本地包");
    controls->addWidget(toggle_); controls->addWidget(remove_); layout->addLayout(controls);
    connect(list_, &QTreeWidget::currentItemChanged, this, [this] { updateSelection(); });
    connect(import, &QPushButton::clicked, this, [this] { importPackage(); });
    connect(toggle_, &QPushButton::clicked, this, [this] { togglePackage(); });
    connect(remove_, &QPushButton::clicked, this, [this] { removePackage(); });
    reload();
}

const PluginPage::Plugin* PluginPage::selected() const {
    const auto* item = list_->currentItem();
    if (!item) return nullptr;
    const auto index = item->data(0, Qt::UserRole).toULongLong();
    return index < rows_.size() ? &rows_[index] : nullptr;
}
void PluginPage::reload() {
    const auto* current = selected();
    const auto prior = current ? std::optional(current->installed.package) : std::nullopt;
    list_->clear(); rows_ = catalog_.inventory();
    QTreeWidgetItem* match = nullptr;
    int active = 0;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const auto& p = rows_[i];
        auto* item = new QTreeWidgetItem(list_, {p.name, p.group, state(p), QString::fromStdString(p.installed.package.version)});
        item->setData(0, Qt::UserRole, qulonglong(i));
        if (p.running) ++active;
        if (prior && p.installed.package == *prior) match = item;
    }
    summary_->setText(QString("%1 个已安装 · %2 个已启用").arg(rows_.size()).arg(active));
    if (match || list_->topLevelItemCount()) list_->setCurrentItem(match ? match : list_->topLevelItem(0));
    updateSelection();
}
void PluginPage::updateSelection() {
    const auto* p = selected();
    note_->clear();
    toggle_->setEnabled(p && p->builtin);
    remove_->setEnabled(p && p->installed.archive_bytes && p->bindings.empty());
    if (!p) {
        detail_->setText("这里显示当前 Bestie 已安装的所有插件。导入不会自动启用。"); return;
    }
    toggle_->setText(p->bindings.empty() ? "启用" : "停用");
    detail_->setText(p->description + "\n" + packageId(*p) + (p->builtin ? "  ·  随 Bestie 提供" : "  ·  本地未验证"));
}
void PluginPage::importPackage() {
    const auto path = QFileDialog::getOpenFileName(this, "导入本地插件", {}, "Bestie 插件 (*.bestie-plugin)");
    if (path.isEmpty()) return;
    try {
        QFile file(path);
        if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) throw std::runtime_error("无法打开插件包");
        auto bytes = file.read(bp::max_archive_bytes + 1);
        if (file.error() != QFileDevice::NoError || bytes.size() > bp::max_archive_bytes) throw std::runtime_error("插件包读取失败或超过 8 MiB");
        if (QMessageBox::question(this, "导入插件", "只保存包，不启用、不执行，也不会改动当前角色或聊天。继续？") != QMessageBox::Yes) return;
        static_cast<void>(catalog_.importArchive(std::as_bytes(std::span(bytes.constData(), std::size_t(bytes.size())))));
        reload(); note_->setText("已导入；当前版本不会运行此包");
    } catch (const std::exception& e) { QMessageBox::warning(this, "无法导入", QString::fromUtf8(e.what())); }
}
void PluginPage::togglePackage() {
    const auto* p = selected();
    if (!p || !p->builtin) return;
    const auto package = p->installed.package;
    const auto name = p->name;
    const bool enable = p->bindings.empty();
    try {
        if (!enable) {
            const auto affected = catalog_.stopImpact(package);
            const auto extra = affected.isEmpty() ? QString() : "\n也会停用依赖：" + affected.join("、");
            if (QMessageBox::question(this, "停用插件", "停用「" + name + "」？已有本地数据不会被删除。" + extra) != QMessageBox::Yes) return;
        }
        catalog_.setEnabled(package, enable);
        if (configurationChanged) configurationChanged();
        reload(); note_->setText(enable ? "已启用" : "已停用 · 保留用户数据");
    } catch (const std::exception& e) {
        if (configurationChanged) configurationChanged();
        reload(); QMessageBox::warning(this, "无法完成变更", QString::fromUtf8(e.what()));
    }
}
void PluginPage::removePackage() {
    const auto* p = selected();
    if (!p || !p->installed.archive_bytes || !p->bindings.empty()) return;
    const auto package = p->installed.package;
    if (QMessageBox::question(this, "移除插件包", "移除此副本？原始文件和用户数据会保留。") != QMessageBox::Yes) return;
    try {
        catalog_.uninstallArchive(package); reload(); note_->setText("已移除本地副本");
    } catch (const std::exception& e) { QMessageBox::warning(this, "无法移除", QString::fromUtf8(e.what())); }
}
