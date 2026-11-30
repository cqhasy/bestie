#include "starter.hpp"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <dispatch/dispatch.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

using bestie::starter::ScreenCapture;

API_AVAILABLE(macos(14.0))
@interface BestieScreenSelection : NSObject <SCContentSharingPickerObserver, SCStreamOutput, SCStreamDelegate> {
@public
    std::function<bool()> active;
    std::function<void(ScreenCapture)> completed;
    SCContentSharingPickerConfiguration* previousConfig;
    NSNumber* previousLimit;
    BOOL previousActive;
    BOOL observing;
@private
    // All session state is main-queue confined except this gate on the sample queue.
    std::atomic_bool acceptingFrame;
    SCStream* captureStream;
    BOOL streamStarted;
    QImage firstFrame;
}
- (void)stop;
- (void)finish:(ScreenCapture)result;
- (void)captureFilter:(SCContentFilter*)filter;
@end

namespace {
constexpr int maxCaptureSide = 4096;
constexpr int64_t captureTimeoutSeconds = 6;

QImage copyFrame(CMSampleBufferRef sample) {
    if (!CMSampleBufferIsValid(sample) || !CMSampleBufferDataIsReady(sample)) return {};
    NSArray* attachments = (__bridge NSArray*)CMSampleBufferGetSampleAttachmentsArray(sample, false);
    NSDictionary* info = attachments.firstObject;
    NSNumber* status = info[SCStreamFrameInfoStatus];
    if (![status isKindOfClass:NSNumber.class]) return {};
    // .started can carry the initial image of a static window. Never copy blank, idle or stopped samples.
    const auto frameStatus = status.integerValue;
    if (frameStatus != SCFrameStatusComplete && frameStatus != SCFrameStatusStarted) return {};
    auto pixels = CMSampleBufferGetImageBuffer(sample);
    if (!pixels || CVPixelBufferGetPixelFormatType(pixels) != kCVPixelFormatType_32BGRA ||
        CVPixelBufferIsPlanar(pixels)) return {};
    const auto width = CVPixelBufferGetWidth(pixels), height = CVPixelBufferGetHeight(pixels);
    const auto stride = CVPixelBufferGetBytesPerRow(pixels);
    if (!width || !height || width > maxCaptureSide || height > maxCaptureSide || stride < width * 4) return {};
    if (CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return {};
    QImage result;
    if (auto* bytes = static_cast<const uchar*>(CVPixelBufferGetBaseAddress(pixels))) {
        // macOS is little-endian. Force opaque RGB and own the bytes before returning the system buffer.
        result = QImage(bytes, int(width), int(height), qsizetype(stride), QImage::Format_ARGB32)
            .convertToFormat(QImage::Format_RGB32);
    }
    CVPixelBufferUnlockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
    return result;
}

QString captureError(NSString* stage, NSError* error) {
    return QString::fromNSString(stage) + (error ? QString("（%1 %2）").arg(QString::fromNSString(error.domain)).arg(error.code) : QString{});
}
}

@implementation BestieScreenSelection
- (void)stop {
    acceptingFrame.store(false);
    if (auto* running = std::exchange(captureStream, nil)) {
        [running removeStreamOutput:self type:SCStreamOutputTypeScreen error:nullptr];
        // If start is still pending, its completion stops the stream if it starts late.
        if (streamStarted) [running stopCaptureWithCompletionHandler:nil];
    }
    streamStarted = NO;
    firstFrame = {};
    if (observing) {
        observing = NO;
        auto* picker = SCContentSharingPicker.sharedPicker;
        [picker removeObserver:self];
        picker.active = previousActive;
        picker.defaultConfiguration = previousConfig;
        picker.maximumStreamCount = previousLimit;
    }
    active = {};
    completed = {};
}
- (void)finish:(ScreenCapture)result {
    const bool deliver = active && completed && active();
    auto callback = std::move(completed);
    [self stop];
    if (deliver) callback(std::move(result));
}
- (void)captureFilter:(SCContentFilter*)filter {
    if (filter.style != SCShareableContentStyleWindow && filter.style != SCShareableContentStyleDisplay) {
        [self finish:ScreenCapture{{}, "系统未返回所选窗口或显示器"}]; return;
    }
    const auto rect = filter.contentRect;
    const double width = rect.size.width * filter.pointPixelScale, height = rect.size.height * filter.pointPixelScale;
    if (!std::isfinite(width) || !std::isfinite(height) || width < 1 || height < 1) {
        [self finish:ScreenCapture{{}, "所选内容分辨率不可用"}]; return;
    }
    const double scale = std::min(1.0, maxCaptureSide / std::max(width, height));
    SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
    config.width = std::max(1L, std::lround(width * scale));
    config.height = std::max(1L, std::lround(height * scale));
    config.pixelFormat = kCVPixelFormatType_32BGRA;
    config.colorSpaceName = kCGColorSpaceSRGB;
    config.captureResolution = SCCaptureResolutionBest;
    config.showsCursor = NO;
    config.capturesAudio = NO;
    if (@available(macOS 15.0, *)) config.captureMicrophone = NO;
    config.ignoreShadowsSingleWindow = YES;
    config.queueDepth = 3;
    config.minimumFrameInterval = CMTimeMake(1, 10);

    // Use the actual picker-issued filter. No source enumeration, global permission request or fallback.
    auto* stream = [[SCStream alloc] initWithFilter:filter configuration:config delegate:self];
    NSError* outputError = nil;
    auto queue = dispatch_queue_create("bestie.screen.frame", DISPATCH_QUEUE_SERIAL);
    if (![stream addStreamOutput:self type:SCStreamOutputTypeScreen sampleHandlerQueue:queue error:&outputError]) {
        [self finish:ScreenCapture{{}, captureError(@"macOS 无法连接截图输出", outputError)}]; return;
    }
    captureStream = stream;
    acceptingFrame.store(true);
    __weak BestieScreenSelection* weakSelf = self;
    [stream startCaptureWithCompletionHandler:^(NSError* error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            auto* selection = weakSelf;
            if (!selection || selection->captureStream != stream) {
                if (!error) [stream stopCaptureWithCompletionHandler:nil];
                return;
            }
            if (error) {
                const auto text = captureError(@"macOS 无法开始截取所选内容", error);
                [selection finish:ScreenCapture{{}, text}];
                return;
            }
            selection->streamStarted = YES;
            if (!selection->firstFrame.isNull())
                [selection finish:ScreenCapture{std::move(selection->firstFrame), {}}];
        });
    }];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, captureTimeoutSeconds * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        auto* selection = weakSelf;
        if (!selection || !selection->captureStream) return;
        [selection finish:ScreenCapture{{}, selection->streamStarted
            ? "系统未返回有效画面，已停止截取" : "启动系统截图超时，已取消截取"}];
    });
}
- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    if (type != SCStreamOutputTypeScreen || !acceptingFrame.load()) return;
    const auto frame = copyFrame(sample);
    if (frame.isNull() || !acceptingFrame.exchange(false)) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self->captureStream != stream) return;
        if (!self->active || !self->active()) { [self stop]; return; }
        if (self->streamStarted) [self finish:ScreenCapture{frame, {}}];
        else self->firstFrame = frame;
    });
}
- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self->captureStream != stream) return;
        [self finish:ScreenCapture{{}, captureError(@"macOS 停止了所选内容的截图", error)}];
    });
}
- (void)contentSharingPicker:(SCContentSharingPicker*)picker didCancelForStream:(SCStream*)stream {
    if (stream) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!self->observing || self->captureStream) return;
        [self finish:ScreenCapture{{}, "已取消选择屏幕内容"}];
    });
}
- (void)contentSharingPicker:(SCContentSharingPicker*)picker didUpdateWithFilter:(SCContentFilter*)filter forStream:(SCStream*)stream {
    if (stream) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!self->observing || self->captureStream) return;
        if (!self->active || !self->active()) { [self stop]; return; }
        [self captureFilter:filter];
    });
}
- (void)contentSharingPickerStartDidFailWithError:(NSError*)error {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!self->observing || self->captureStream) return;
        [self finish:ScreenCapture{{}, captureError(@"macOS 无法打开屏幕选择器", error)}];
    });
}
@end

namespace bestie::starter {
// macOS uses only the source explicitly selected by the user in the system picker.
QList<DisplayCapture> screenDisplays() { return {}; }

CancelScreenSelection selectMacScreen(std::function<bool()> active, std::function<void(ScreenCapture)> completed) {
    if (@available(macOS 14.0, *)) {
        auto* observer = [[BestieScreenSelection alloc] init];
        auto* picker = SCContentSharingPicker.sharedPicker;
        observer->active = std::move(active);
        observer->completed = std::move(completed);
        observer->previousActive = picker.active;
        observer->previousConfig = picker.defaultConfiguration;
        observer->previousLimit = picker.maximumStreamCount;
        observer->observing = YES;
        auto* config = [[SCContentSharingPickerConfiguration alloc] init];
        config.allowedPickerModes = SCContentSharingPickerModeSingleWindow | SCContentSharingPickerModeSingleDisplay;
        config.allowsChangingSelectedContent = NO;
        if (auto* bundle = NSBundle.mainBundle.bundleIdentifier) config.excludedBundleIDs = @[bundle];
        picker.defaultConfiguration = config;
        picker.maximumStreamCount = @1;
        [picker addObserver:observer];
        picker.active = YES;
        [picker present];
        return [observer] { [observer stop]; };
    }
    completed({{}, "系统窗口选择器需要 macOS 14 或更新版本"});
    return {};
}

CancelScreenSelection captureMacForeground(std::function<bool()> active, std::function<void(ScreenCapture)> completed) {
    if (@available(macOS 14.0, *)) {
        auto* observer = [[BestieScreenSelection alloc] init];
        observer->active = std::move(active);
        observer->completed = std::move(completed);
        __weak BestieScreenSelection* weakObserver = observer;
        dispatch_async(dispatch_get_main_queue(), ^{
            auto* selection = weakObserver;
            if (!selection || !selection->active || !selection->active()) return;
            if (!CGPreflightScreenCaptureAccess()) {
                [selection finish:ScreenCapture{{}, "macOS 尚未授予录屏权限；请在设置里授权后再试"}]; return;
            }
            auto* workspace = NSWorkspace.sharedWorkspace;
            const auto ownPid = NSRunningApplication.currentApplication.processIdentifier;
            const auto frontPid = workspace.frontmostApplication.processIdentifier;
            if (!frontPid) {
                [selection finish:ScreenCapture{{}, "没有可读取的前台窗口"}]; return;
            }
            CGWindowID targetId = kCGNullWindowID;
            pid_t targetPid = 0;
            // CoreGraphics provides front-to-back order. When the Bestie chat
            // has focus, choose the foremost regular app window behind it.
            NSArray<NSDictionary*>* windows = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
            for (NSDictionary* window in windows) {
                const auto pid = [window[(__bridge NSString*)kCGWindowOwnerPID] intValue];
                if (!pid || pid == ownPid || (frontPid != ownPid && pid != frontPid) ||
                    ![window[(__bridge NSString*)kCGWindowLayer] isEqual:@0]) continue;
                id boundsInfo = window[(__bridge NSString*)kCGWindowBounds];
                CGRect bounds{};
                if (![boundsInfo isKindOfClass:NSDictionary.class] ||
                    !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)boundsInfo, &bounds) ||
                    bounds.size.width < 80 || bounds.size.height < 60) continue;
                auto* app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
                if (!app || app.activationPolicy != NSApplicationActivationPolicyRegular) continue;
                targetId = [window[(__bridge NSString*)kCGWindowNumber] unsignedIntValue];
                targetPid = pid;
                break;
            }
            if (targetId == kCGNullWindowID) {
                [selection finish:ScreenCapture{{}, "没有可读取的前台窗口"}]; return;
            }
            // Freeze the window at dispatch, then resolve only that ID. Never
            // retry with another app, a newly focused window, or a display.
            [SCShareableContent getShareableContentExcludingDesktopWindows:YES onScreenWindowsOnly:YES
                completionHandler:^(SCShareableContent* content, NSError* error) {
                    dispatch_async(dispatch_get_main_queue(), ^{
                        auto* current = weakObserver;
                        if (!current || !current->active || !current->active()) return;
                        if (error) {
                            [current finish:ScreenCapture{{}, captureError(@"macOS 无法访问前台窗口", error)}]; return;
                        }
                        const auto now = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
                        if (now != frontPid && now != targetPid) {
                            [current finish:ScreenCapture{{}, "前台应用已切换，未读取窗口"}]; return;
                        }
                        for (SCWindow* candidate in content.windows) {
                            if (candidate.windowID != targetId || candidate.owningApplication.processID != targetPid ||
                                !candidate.onScreen || candidate.windowLayer != 0) continue;
                            auto* filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:candidate];
                            [current captureFilter:filter];
                            return;
                        }
                        [current finish:ScreenCapture{{}, "前台窗口已关闭、不可共享或不再可见"}];
                    });
                }];
        });
        return [observer] { [observer stop]; };
    }
    completed({{}, "免确认的前台窗口观察需要 macOS 14 或更新版本"});
    return {};
}
} // namespace bestie::starter
