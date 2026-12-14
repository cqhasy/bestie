#include "pet_surfaces_macos.hpp"

#include <QGuiApplication>
#include <QWidget>
#import <AppKit/AppKit.h>

namespace {
void configureSpaceBehavior(NSWindow* window) {
    auto behavior = window.collectionBehavior;
    // Qt's default MoveToActiveSpace is mutually exclusive with CanJoinAllSpaces.
    behavior &= ~(NSWindowCollectionBehaviorMoveToActiveSpace |
                  NSWindowCollectionBehaviorFullScreenPrimary | NSWindowCollectionBehaviorFullScreenNone);
    behavior |= NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    if (@available(macOS 13.0, *)) {
        behavior &= ~(NSWindowCollectionBehaviorPrimary | NSWindowCollectionBehaviorAuxiliary);
        behavior |= NSWindowCollectionBehaviorCanJoinAllApplications;
    }
    if (window.collectionBehavior != behavior) window.collectionBehavior = behavior;
}
}

namespace bestie::starter {
void joinMacDesktopSpaces(QWidget& widget) {
    if (QGuiApplication::platformName() != QStringLiteral("cocoa")) return;
    auto* view = (__bridge NSView*)reinterpret_cast<void*>(widget.winId());
    NSWindow* window = view.window;
    if (!window) return;
    if ([window isKindOfClass:NSPanel.class]) {
        // A regular Qt tool panel can be marked as belonging to all Spaces
        // yet disappear in a different app’s full-screen Space.
        window.styleMask |= NSWindowStyleMaskNonactivatingPanel;
        ((NSPanel*)window).hidesOnDeactivate = NO;
    }
    configureSpaceBehavior(window);
}

// 0: Qt fallback; 1: visual effect; 2: native Liquid Glass.
int installMacFloatingMaterial(QWidget& widget, int inset, int cornerRadius, bool dark, bool clearGlass) {
    if (QGuiApplication::platformName() != QStringLiteral("cocoa")) return 0;
    auto* qtView = (__bridge NSView*)reinterpret_cast<void*>(widget.winId());
    auto* frame = qtView.superview;
    if (!frame || !qtView.window) return 0;

    const auto appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    NSRect bounds = NSInsetRect(qtView.frame, inset, inset);
    if (NSIsEmptyRect(bounds)) return 0;
    for (NSView* sibling in frame.subviews) {
        if (![sibling.identifier isEqualToString:@"BestieFloatingMaterial"]) continue;
        sibling.appearance = appearance;
        sibling.frame = bounds;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *)) {
            if ([sibling isKindOfClass:NSGlassEffectView.class]) return 2;
        }
#endif
        return 1;
    }
    // Install below Qt's own content view, retaining its event handling.
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (clearGlass && !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency) {
        if (@available(macOS 26.0, *)) {
            auto* glass = [[NSGlassEffectView alloc] initWithFrame:bounds];
            glass.identifier = @"BestieFloatingMaterial";
            glass.appearance = appearance;
            glass.style = NSGlassEffectViewStyleClear;
            glass.cornerRadius = cornerRadius;
            glass.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
            [frame addSubview:glass positioned:NSWindowBelow relativeTo:qtView];
            return 2;
        }
    }
#endif
    auto* material = [[NSVisualEffectView alloc] initWithFrame:bounds];
    material.identifier = @"BestieFloatingMaterial";
    material.appearance = appearance;
    material.material = NSVisualEffectMaterialPopover;
    material.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    material.state = NSVisualEffectStateActive;
    const CGFloat radius = cornerRadius;
    const NSSize size = NSMakeSize(radius * 2 + 1, radius * 2 + 1);
    auto* mask = [NSImage imageWithSize:size flipped:NO drawingHandler:^BOOL(NSRect rect) {
        [NSColor.whiteColor setFill];
        [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:radius yRadius:radius] fill];
        return YES;
    }];
    mask.capInsets = NSEdgeInsetsMake(radius, radius, radius, radius);
    material.maskImage = mask;
    material.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [frame addSubview:material positioned:NSWindowBelow relativeTo:qtView];
    return 1;
}

void setMacQuickPassthrough(QWidget& widget, bool passthrough) {
    if (QGuiApplication::platformName() != QStringLiteral("cocoa") || !widget.testAttribute(Qt::WA_WState_Created)) return;
    auto* view = (__bridge NSView*)reinterpret_cast<void*>(widget.winId());
    if (view.window.ignoresMouseEvents != passthrough) view.window.ignoresMouseEvents = passthrough;
}
} // namespace bestie::starter
