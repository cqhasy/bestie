#include "pet_window_hit.hpp"

#include <QGuiApplication>
#include <QWidget>
#import <AppKit/AppKit.h>

void setMacPetPassthrough(QWidget& widget, bool passthrough) {
    if (!widget.testAttribute(Qt::WA_WState_Created) || QGuiApplication::platformName() != QStringLiteral("cocoa")) return;
    auto* view = reinterpret_cast<NSView*>(widget.winId());
    NSWindow* window = view.window;
    if (window && window.ignoresMouseEvents != passthrough)
        window.ignoresMouseEvents = passthrough;
}

std::function<void()> macPreviousApplication() {
    if (QGuiApplication::platformName() != QStringLiteral("cocoa")) return {};
    NSRunningApplication* previous = NSWorkspace.sharedWorkspace.frontmostApplication;
    auto pid = previous.processIdentifier;
    if (pid <= 0 || pid == NSRunningApplication.currentApplication.processIdentifier) return {};
    return [pid] {
        if (!NSRunningApplication.currentApplication.active) return;
        [[NSRunningApplication runningApplicationWithProcessIdentifier:pid] activateWithOptions:0];
    };
}

#ifdef BESTIE_DESKTOP_SURFACE_TEST
bool macWindowUsesAllSpaces(QWidget& widget) {
    auto* view = reinterpret_cast<NSView*>(widget.winId());
    if (!view.window) return false;
    const auto behavior = view.window.collectionBehavior;
    return (behavior & NSWindowCollectionBehaviorCanJoinAllSpaces) &&
           (behavior & NSWindowCollectionBehaviorFullScreenAuxiliary) &&
           !(behavior & NSWindowCollectionBehaviorMoveToActiveSpace);
}
#endif
