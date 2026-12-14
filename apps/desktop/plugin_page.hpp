#pragma once

#include "starter.hpp"
#include <QWidget>

class QComboBox;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QStackedWidget;

class PluginPage final : public QWidget {
public:
    explicit PluginPage(bestie::starter::Catalog&, QWidget* parent = nullptr);
    void reload();
    void browse(QString category = {});
    void openPlugin(const bestie::plugin::Package&);
    std::function<void()> configurationChanged;
    std::function<void(const bestie::plugin::Package&)> configurePlugin;
private:
    using Plugin = bestie::starter::Catalog::PluginInfo;
    bestie::starter::Catalog& catalog_;
    std::vector<Plugin> rows_;
    QStackedWidget* pages_{};
    QScrollArea* scroll_{};
    QWidget *cards_{}, *catalogPage_{};
    QGridLayout* grid_{};
    QLineEdit* search_{};
    QComboBox* filter_{};
    QPushButton *discover_{}, *installed_{};
    QLabel *heading_{}, *summary_{}, *count_{};
    std::optional<bestie::plugin::Package> detail_;
    bool library_{};
    int columns_{};
    void setLibrary(bool);
    void renderCards();
    void showDetail(const bestie::plugin::Package&);
    void change(const Plugin&);
    bool eventFilter(QObject*, QEvent*) override;
};
