#include "starter.hpp"

#include <QDesktopServices>
#include <QBuffer>
#include <QPointer>
#include <QGuiApplication>
#include <QScreen>
#include <QPixmap>
#include <QUrl>
#include <utility>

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

#ifndef Q_OS_MACOS
QList<DisplayCapture> screenDisplays() {
    QList<DisplayCapture> displays;
    for (auto* screen : QGuiApplication::screens()) {
        displays.append({QString("%1 · %2 · %3×%4").arg(displays.size() + 1).arg(screen->name())
            .arg(screen->size().width()).arg(screen->size().height()),
            [screen = QPointer<QScreen>(screen)](auto active, auto done) {
                if (!active()) return;
                if (!screen || !QGuiApplication::screens().contains(screen.data())) {
                    done({{}, "所选显示器已断开，请重新选择"}); return;
                }
                auto image = screen->grabWindow(0).toImage();
                image.setDevicePixelRatio(1);
                if (image.isNull()) done({{}, "无法截取所选显示器"});
                else done({std::move(image), {}});
            }});
    }
    return displays;
}
#endif

QByteArray encodeScreenImage(const QImage& image) {
    if (image.isNull()) return {};
    // Keep the highest practical pixel count for UI text. Adapt JPEG quality and size to the transport cap before showing consent.
    QImage scaled = image;
    if (scaled.width() > 2560 || scaled.height() > 2560)
        scaled = scaled.scaled(2560, 2560, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    for (int pass = 0; pass < 4; ++pass) {
        for (int quality : {92, 82, 70}) {
            QByteArray jpeg;
            QBuffer buffer(&jpeg);
            if (!buffer.open(QIODevice::WriteOnly) || !scaled.save(&buffer, "JPEG", quality)) return {};
            if (!jpeg.isEmpty() && jpeg.size() <= screenImageLimit) return jpeg;
        }
        scaled = scaled.scaled(qMax(1, scaled.width() * 4 / 5), qMax(1, scaled.height() * 4 / 5),
                               Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return {};
}

} // namespace bestie::starter
