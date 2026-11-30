#include "starter.hpp"

#import <AppKit/AppKit.h>
#import <dispatch/dispatch.h>

#include <QDir>
#include <QFileInfo>
#include <QSet>

namespace bestie::starter {
namespace {
QStringList appRoots() { return {"/Applications", "/System/Applications", QDir::homePath() + "/Applications"}; }

std::optional<DesktopApp> inspectBundle(const QString& path) {
    const auto real = QFileInfo(path).canonicalFilePath();
    if (!real.endsWith(".app", Qt::CaseInsensitive)) return {};
    bool withinRoot = false;
    for (const auto& root : appRoots()) {
        const auto canonical = QFileInfo(root).canonicalFilePath();
        if (!canonical.isEmpty() && real.startsWith(canonical + '/')) { withinRoot = true; break; }
    }
    if (!withinRoot) return {};
    auto* bundle = [NSBundle bundleWithPath:real.toNSString()];
    const QFileInfo executable(bundle.executablePath.length ? QString::fromNSString(bundle.executablePath) : QString{});
    if (!bundle || !bundle.bundleIdentifier.length || ![bundle.infoDictionary[@"CFBundlePackageType"] isEqual:@"APPL"] ||
        !executable.isFile() || !executable.isExecutable() || !executable.canonicalFilePath().startsWith(real + '/')) return {};
    const auto label = QString::fromNSString([NSFileManager.defaultManager displayNameAtPath:real.toNSString()]);
    return DesktopApp{label.isEmpty() ? QFileInfo(real).completeBaseName() : label, real, QString::fromNSString(bundle.bundleIdentifier)};
}

bool matches(const QString& query, const DesktopApp& candidate) {
    const auto matchesName = [&](QString name) {
        if (name.endsWith(".app", Qt::CaseInsensitive)) name.chop(4);
        return name.normalized(QString::NormalizationForm_C).compare(query, Qt::CaseInsensitive) == 0;
    };
    if (matchesName(candidate.label) || matchesName(candidate.bundleId) || matchesName(QFileInfo(candidate.bundlePath).completeBaseName())) return true;
    auto* bundle = [NSBundle bundleWithPath:candidate.bundlePath.toNSString()];
    for (NSString* key in @[@"CFBundleDisplayName", @"CFBundleName"]) {
        for (NSDictionary* info in @[bundle.localizedInfoDictionary ?: @{}, bundle.infoDictionary ?: @{}]) {
            if ([info[key] isKindOfClass:NSString.class] && matchesName(QString::fromNSString(info[key]))) return true;
        }
    }
    return false;
}
}

bool nativeAppLaunchAvailable() { return true; }
std::optional<DesktopApp> resolveDesktopApp(const QString& input, QString& error) {
    error.clear();
    if (!validDesktopAppQuery(input)) { error = "应用目标必须是名称或 Bundle ID"; return {}; }
    QString query = input.normalized(QString::NormalizationForm_C);
    if (query.endsWith(".app", Qt::CaseInsensitive)) query.chop(4);
    QList<DesktopApp> hits;
    QSet<QString> seen;
    // Top-level bundles and one level of category directories (e.g. Utilities).
    // No recursion inside another app, symlink traversal, or search in Downloads.
    for (const auto& root : appRoots()) {
        const auto scan = [&](const QString& path) {
            if (const auto item = inspectBundle(path); item && !seen.contains(item->bundlePath)) {
                seen.insert(item->bundlePath);
                if (matches(query, *item)) hits.append(*item);
            }
        };
        const auto flags = QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks;
        for (const auto& child : QDir(root).entryInfoList(flags)) {
            if (child.fileName().endsWith(".app", Qt::CaseInsensitive)) { scan(child.absoluteFilePath()); continue; }
            if (!child.suffix().isEmpty()) continue;
            for (const auto& app : QDir(child.absoluteFilePath()).entryInfoList({"*.app"}, flags)) scan(app.absoluteFilePath());
        }
    }
    if (hits.size() == 1) return hits.first();
    error = hits.isEmpty() ? "在应用程序目录中找不到「" + input + "」" : "找到多个同名应用，请指定 Bundle ID 或手动选择，不会猜测启动";
    return {};
}

void launchDesktopApp(const DesktopApp& target, std::function<void(bool)> completed) {
    const auto current = inspectBundle(target.bundlePath);
    if (!current || current->bundlePath != target.bundlePath || current->bundleId != target.bundleId) { completed(false); return; }
    auto* url = [NSURL fileURLWithPath:target.bundlePath.toNSString() isDirectory:YES];
    auto* config = NSWorkspaceOpenConfiguration.configuration;
    config.activates = YES;
    const auto expectedId = target.bundleId;
    const auto expectedPath = target.bundlePath;
    [NSWorkspace.sharedWorkspace openApplicationAtURL:url configuration:config completionHandler:^(NSRunningApplication* running, NSError* error) {
        const bool opened = !error && running && !running.terminated &&
            QString::fromNSString(running.bundleIdentifier) == expectedId &&
            QFileInfo(QString::fromNSString(running.bundleURL.path)).canonicalFilePath() == expectedPath;
        dispatch_async(dispatch_get_main_queue(), ^{ completed(opened); });
    }];
}
} // namespace bestie::starter
