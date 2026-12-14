#pragma once

class QWidget;

namespace bestie::starter {
// Keep pet-owned floating surfaces on the active Space without activating Bestie.
void joinMacDesktopSpaces(QWidget&);
int installMacFloatingMaterial(QWidget&, int inset, int radius, bool dark, bool clearGlass);
void setMacQuickPassthrough(QWidget&, bool passthrough);
}
