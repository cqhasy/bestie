#include "starter.hpp"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryFile>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <QFile>
#include <unistd.h>
#endif

namespace bestie::starter {
bool validDesktopMarkdown(const QString& name, const QString& content) {
    // A single portable, visible Markdown filename, never a path or device name.
    static const QRegularExpression leaf(QStringLiteral(R"(\A[\p{L}\p{N}][\p{L}\p{M}\p{N} _-]{0,70}\.md\z)"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression device(QStringLiteral(R"(\A(?:CON|PRN|AUX|NUL|COM[0-9¹²³]|LPT[0-9¹²³])\.md\z)"), QRegularExpression::CaseInsensitiveOption);
    return leaf.match(name).hasMatch() && !device.match(name).hasMatch() && !content.isEmpty() &&
           content.size() <= desktopMarkdownLimit && !content.contains(QChar(u'\0')) &&
           content.toUtf8().size() <= desktopMarkdownLimit && !content.trimmed().isEmpty();
}

QString desktopMarkdownDirectory() {
    return QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
}

QString writeDesktopMarkdown(const QString& directory, const QString& name, const QString& content) {
    if (!validDesktopMarkdown(name, content)) return "文件名或正文不符合桌面 Markdown 的限制";
    const QFileInfo root(directory);
    if (!root.isAbsolute() || !root.isDir()) return "系统桌面目录不可用";
    const auto resolved = root.canonicalFilePath();
    if (resolved.isEmpty()) return "系统桌面目录不可用";
    const auto target = QDir(resolved).filePath(name);
    QTemporaryFile staging(QDir(resolved).filePath(".bestie-markdown-XXXXXX"));
    if (!staging.open()) return "无法写入桌面目录，请检查系统权限";
    const auto bytes = content.toUtf8();
    if (staging.write(bytes) != bytes.size() || !staging.flush()) return "写入正文失败，未提交文件";
    const auto stagedPath = staging.fileName();
    staging.close();
    if (staging.error() != QFileDevice::NoError) return "关闭写入文件失败，未提交文件";
    if (QFileInfo(directory).canonicalFilePath() != resolved) return "桌面目录已变化，未提交文件";
    // Publish the complete file in one operation. Neither primitive replaces an
    // existing file (including a symlink). No check-then-overwrite window.
#ifdef Q_OS_WIN
    if (MoveFileExW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(stagedPath).utf16()),
                    reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(target).utf16()), 0)) return {};
#else
    if (::link(QFile::encodeName(stagedPath).constData(), QFile::encodeName(target).constData()) == 0) return {};
#endif
    const QFileInfo existing(target);
    return existing.exists() || existing.isSymLink() ? "同名文件已存在，未覆盖" : "系统未能提交文件，未覆盖任何现有文件";
}
} // namespace bestie::starter
