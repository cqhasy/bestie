#pragma once

#include <QWidget>
#include <QString>

class QFormLayout;
class QVBoxLayout;
class QLabel;
class QComboBox;
class QCheckBox;
class QMenu;

namespace desktopStyle {
void apply(QWidget& window);
QLabel* label(const QString& text, const char* role, QWidget* parent = nullptr);
void button(QWidget* widget, const char* role);
QMenu* actionMenu(QWidget* parent);
void popupMenu(QMenu&, QRect anchor);
QCheckBox* toggle(const QString& label);
QComboBox* choice(const char* name, const QString& label, int width);
QVBoxLayout* group(QVBoxLayout& page);
void row(QVBoxLayout& section, const QString& title, QLabel* hint, QWidget* control);
QFormLayout* section(QVBoxLayout* page, const QString& title, const QString& description = {});
QWidget* page(const char* name, const QString& title, const QString& description, QVBoxLayout*& content);
}
