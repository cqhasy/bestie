#include "starter.hpp"

#include <QDesktopServices>
#include <QDir>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QSysInfo>

namespace bestie::starter {
bool validDesktopAppQuery(const QString& query) {
    // A human-readable name or bundle ID; never a path, URL, or shell fragment.
    static const QRegularExpression name(QStringLiteral(R"(\A[\p{L}\p{M}\p{N}][\p{L}\p{M}\p{N} ._+()'-]{0,119}\z)"));
    return name.match(query).hasMatch() && !query.contains("..");
}

std::optional<QUrl> browserNavigationUrl(const QString& input) {
    if (input.isEmpty() || input.size() > 2048) return {};
    for (const auto c : input) {
        if (c.isSpace() || c.category() == QChar::Other_Control || c.category() == QChar::Other_Format || c == u'\\') return {};
    }
    const QUrl url(input, QUrl::StrictMode);
    if (!url.isValid() || (url.scheme() != "https" && url.scheme() != "http") || url.host().isEmpty() ||
        url.authority(QUrl::FullyEncoded).contains('@')) return {};
    return url;
}
bool openDesktopWebPage(const QUrl& url) {
    const auto checked = browserNavigationUrl(url.toString(QUrl::FullyEncoded));
    return checked && QDesktopServices::openUrl(*checked);
}

#ifndef Q_OS_MACOS
bool nativeAppLaunchAvailable() { return false; }
std::optional<DesktopApp> resolveDesktopApp(const QString&, QString& error) { error = "此平台尚不支持查找应用"; return {}; }
void launchDesktopApp(const DesktopApp&, std::function<void(bool)> completed) { completed(false); }
#endif

std::optional<Diagnostic> desktopDiagnostic(const QString& id) {
    if (id == "system") return Diagnostic::system;
    if (id == "disk") return Diagnostic::disk;
    return {};
}
QString desktopDiagnosticName(Diagnostic kind) {
    return kind == Diagnostic::system ? "系统版本与架构" : "数据盘剩余空间";
}
QString runDesktopDiagnostic(Diagnostic kind) {
    if (kind == Diagnostic::system)
        return QString("系统：%1；架构：%2").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture());
    const QStorageInfo volume(QDir::homePath());
    if (!volume.isReady() || !volume.isValid() || volume.bytesAvailable() < 0 || volume.bytesTotal() <= 0) return {};
    constexpr double gib = 1024.0 * 1024.0 * 1024.0;
    return QString("数据盘剩余 %1 GiB，总计 %2 GiB").arg(double(volume.bytesAvailable()) / gib, 0, 'f', 1)
        .arg(double(volume.bytesTotal()) / gib, 0, 'f', 1);
}
} // namespace bestie::starter
