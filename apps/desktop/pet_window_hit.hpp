#pragma once

#include <QtGlobal>
#include <functional>

class QWidget;

#ifdef Q_OS_MACOS
void setMacPetPassthrough(QWidget& widget, bool passthrough);
std::function<void()> macPreviousApplication();
#ifdef BESTIE_DESKTOP_SURFACE_TEST
bool macWindowUsesAllSpaces(QWidget&);
#endif
#endif
