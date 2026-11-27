#pragma once

#include "starter.hpp"
#include <QWidget>

class QLabel;
class QPushButton;
class QTreeWidget;

class PluginPage final : public QWidget {
public:
    explicit PluginPage(bestie::starter::Catalog& catalog, QWidget* parent = nullptr);
    void reload();
    std::function<void()> configurationChanged;
private:
    using Plugin = bestie::starter::Catalog::PluginInfo;
    bestie::starter::Catalog& catalog_;
    std::vector<Plugin> rows_;
    QTreeWidget* list_{};
    QLabel *summary_{}, *detail_{}, *note_{};
    QPushButton *toggle_{}, *remove_{};
    const Plugin* selected() const;
    void updateSelection();
    void importPackage();
    void togglePackage();
    void removePackage();
};
