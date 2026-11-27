#include "starter.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

namespace bestie::starter {
namespace {
constexpr qsizetype maxBytes = 256 * 1024;
constexpr qsizetype maxTurns = 40;
}
JsonStore::JsonStore(QString file) : file_(std::move(file)) {}
QJsonArray JsonStore::read() const {
    QFile f(file_);
    if (!f.exists()) return {};
    if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error("无法读取本地记录");
    auto bytes = f.read(maxBytes + 1);
    if (f.error() != QFile::NoError || bytes.size() > maxBytes) throw std::runtime_error("本地记录不可读或超过上限");
    const auto doc = QJsonDocument::fromJson(bytes);
    const auto root = doc.object();
    if (root.value("version").toInt() != 1 || !root.value("turns").isArray())
        throw std::runtime_error("本地 JSON 格式不正确；未覆盖原文件");
    const auto turns = root.value("turns").toArray();
    if (turns.size() > maxTurns) throw std::runtime_error("本地记录条数超过上限");
    for (const auto& item : turns) {
        const auto turn = item.toObject();
        if (!turn.value("input").isString() || !turn.value("reply").isString())
            throw std::runtime_error("本地记录格式不正确；未覆盖原文件");
    }
    return turns;
}
void JsonStore::append(const QString& input, const QString& reply) const {
    auto turns = read();
    turns.append(QJsonObject{{"input", input.left(1500)}, {"reply", reply.left(3000)}});
    while (turns.size() > maxTurns) turns.removeFirst();
    auto encode = [&] { return QJsonDocument(QJsonObject{{"version", 1}, {"turns", turns}}).toJson(QJsonDocument::Compact); };
    auto bytes = encode();
    while (bytes.size() > maxBytes && turns.size() > 1) { turns.removeFirst(); bytes = encode(); }
    if (!QDir().mkpath(QFileInfo(file_).absolutePath())) throw std::runtime_error("无法创建本地数据目录");
    QSaveFile out(file_);
    out.setDirectWriteFallback(false);
    if (bytes.size() > maxBytes || !out.open(QIODevice::WriteOnly) ||
        !out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
        out.write(bytes) != bytes.size() || !out.commit()) throw std::runtime_error("无法原子保存本地记录");
}
} // namespace bestie::starter
