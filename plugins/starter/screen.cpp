#include "starter.hpp"

#include <QDesktopServices>
#include <QGuiApplication>
#include <QScreen>
#include <QPixmap>
#include <QProcess>
#include <QUrl>
#ifdef Q_OS_MACOS
#include <CoreGraphics/CoreGraphics.h>
#endif

namespace bestie::starter {
bool openPrivacySettings(SystemPermission permission) {
#ifdef Q_OS_MACOS
    const QString pane = QStringLiteral("x-apple.systempreferences:com.apple.preference.security");
    const auto tab = permission == SystemPermission::microphone ? QStringLiteral("Privacy_Microphone") : QStringLiteral("Privacy_ScreenCapture");
    return QDesktopServices::openUrl(QUrl(pane + '?' + tab)) || QDesktopServices::openUrl(QUrl(pane));
#elif defined(Q_OS_WIN)
    if (permission == SystemPermission::microphone)
        return QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:privacy-microphone")));
#endif
    (void)permission;
    return false;
}

QImage captureScreenAt(int index, QString& error, bool& permissionDenied) {
    permissionDenied = false;
    const auto screens = QGuiApplication::screens();
    if (index < 0 || index >= screens.size()) { error = "所选屏幕已断开"; return {}; }
#ifdef Q_OS_MACOS
    if (!CGPreflightScreenCaptureAccess() && !CGRequestScreenCaptureAccess()) {
        permissionDenied = true;
        error = "没有屏幕录制权限";
        return {};
    }
#endif
    const auto capture = screens.at(index)->grabWindow(0);
    if (capture.isNull()) { error = "无法捕获所选屏幕"; return {}; }
    return capture.scaled(1280, 960, Qt::KeepAspectRatio, Qt::SmoothTransformation).toImage();
}

bool openComputerUseHandoff() {
#ifdef Q_OS_MACOS
    QProcess app;
    app.setStandardOutputFile(QProcess::nullDevice());
    app.setStandardErrorFile(QProcess::nullDevice());
    app.start("/usr/bin/open", {"-b", "com.openai.codex"});
    if (app.waitForFinished(1200) && app.exitStatus() == QProcess::NormalExit && app.exitCode() == 0) return true;
#endif
    return QDesktopServices::openUrl(QUrl("https://learn.chatgpt.com/docs/computer-use"));
}
} // namespace bestie::starter
