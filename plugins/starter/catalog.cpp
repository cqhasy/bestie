#include "starter.hpp"

#include <QJsonDocument>
#include <array>
#include <ranges>
#include <set>

namespace bestie::starter {
namespace {
struct Entry {
    std::string_view slot;
    const char *suffix, *contract, *need, *needContract, *name, *group, *description;
};
constexpr std::array entries{
    Entry{"store", "json-store", "store.v1", nullptr, nullptr, "本地 JSON", "存储", "保存最近的文字对话。停用不会删除已有记录。"},
    Entry{"codex", "codex-bridge", "harness.v1", nullptr, nullptr, "Codex 连接器", "回复", "可选回复来源。启用并确认数据去向后，使用本机 Codex CLI 已配置的服务。"},
    Entry{"offline", "local-llama", "harness.v1", nullptr, nullptr, "本地模型", "回复", "仅本机回复与 Codex 失败回退，需配置 llama-server 和 GGUF。"},
    Entry{"voice", "voicestudio", "tts.v1", nullptr, nullptr, "VoiceStudio", "语音", "连接本机 VoiceStudio：音色、试听和朗读，可作兼容听写来源。"},
    Entry{"screen", "screen-preview", "screen.v1", nullptr, nullptr, "屏幕观察", "能力", "手动预览，或在 macOS 预授权后自动查看当前窗口一次。Bestie 不保存截图。"},
    Entry{"computer", "computer-handoff", "computer-handoff.v1", nullptr, nullptr, "打开应用与网页", "能力", "由当前助手调用：用默认浏览器打开网址；macOS 也可按名称打开应用，不接管应用界面。"},
    Entry{"diagnostic", "system-diagnostic", "diagnostic.v1", nullptr, nullptr, "本机诊断", "能力", "确认后查询系统版本、架构或剩余磁盘空间，不执行 shell。默认停用。"},
    Entry{"markdown", "desktop-markdown", "desktop-markdown.v1", nullptr, nullptr, "桌面 Markdown", "能力", "确认文件名和正文后只在系统桌面新建 Markdown 文件，不覆盖或修改已有文件。"},
    Entry{"shell", "codex-shell", "shell.v1", nullptr, nullptr, "Codex 沙箱终端", "能力", "默认停用；macOS 在临时工作区运行 Bash，不联网、不访问任意桌面文件。"},
    Entry{"avatar", "avatar-lan", "avatar.v1", nullptr, nullptr, "岚", "外观", "青绿色球形桌宠，使用可动的 3D 网格；停用会同时关闭依赖它的动作。"},
    Entry{"sensevoice", "sensevoice-asr", "asr.v1", nullptr, nullptr, "SenseVoiceSmall 本机听写", "语音", "独立的中英多语听写，不依赖 VoiceStudio，不发送原始音频。"},
    Entry{"interaction", "pet-interaction", "pet-interaction.v1", nullptr, nullptr, "桌宠交互", "交互", "角色旁的通话、打字、回复气泡和回看入口。"},
    Entry{"motion", "avatar-motion", "avatar-motion.v1", "avatar", "avatar.v1", "角色动作", "外观", "岚的眨眼、耳片扇动和屏幕漫游，依赖已启用的角色。"},
};
plugin::Package identity(const Entry& e) { return {std::string("bestie.builtin-") + e.suffix, "1.0.0"}; }
bool optional(const Entry& e) { return e.slot == "codex" || e.slot == "shell" || e.slot == "diagnostic"; }
std::string descriptor(const Entry& e) {
    QJsonObject contribution{{"id", "main"}, {"interface", e.contract}};
    if (e.need) contribution["requires"] = QJsonArray{QJsonObject{{"slot", e.need}, {"interface", e.needContract}}};
    return QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"id", QString::fromStdString(identity(e).id)},
        {"version", "1.0.0"}, {"contributions", QJsonArray{contribution}}}).toJson(QJsonDocument::Compact).toStdString();
}
}

Catalog::Catalog(plugin::Registry& registry, plugin::Runtime& runtime) : registry_(registry), runtime_(runtime) {}

void Catalog::bootstrap() {
    auto config = registry_.assembly();
    const bool fresh = config.revision == 0 && config.bindings.empty();
    // Migrate the previous shipped assembly only when it still has its Codex
    // adapter. An explicitly empty or otherwise customized assembly stays so.
    const auto installed = registry_.installed();
    const auto missing = [&](const Entry& e) {
        return std::ranges::none_of(installed, [&](const auto& row) { return row.package == identity(e); });
    };
    const auto has = [&](const Entry& e) {
        return std::ranges::find(config.bindings, plugin::Binding{std::string(e.slot), identity(e), "main"}) != config.bindings.end();
    };
    const bool addOffline = missing(entries[2]) && std::ranges::all_of(entries, [&](const Entry& e) {
        return e.slot == "offline" || e.slot == "sensevoice" || e.slot == "diagnostic" || e.slot == "markdown" || e.slot == "shell" || e.slot == "interaction" || has(e);
    });
    const bool voiceWasEnabled = has(entries[3]);
    const bool avatarWasEnabled = std::ranges::any_of(entries, [&](const auto& e) { return e.slot == "avatar" && has(e); });
    const bool desktopWasEnabled = has(entries[1]) && has(entries[5]);
    bool bind = false;
    for (const auto& e : entries) {
        if (optional(e)) continue;
        if (!fresh && !(addOffline && e.slot == "offline") && !((e.slot == "sensevoice" || e.slot == "markdown" || e.slot == "interaction") && missing(e))) continue;
        const auto package = identity(e);
        registry_.install(descriptor(e));
        const bool enableOnUpgrade = e.slot == "interaction" ? avatarWasEnabled : e.slot == "markdown" ? desktopWasEnabled : voiceWasEnabled;
        if ((fresh || e.slot == "offline" || enableOnUpgrade) &&
            std::ranges::none_of(config.bindings, [&](const auto& b) { return b.slot == e.slot; })) {
            config.bindings.push_back({std::string(e.slot), package, "main"});
            bind = true;
        }
    }
    if (bind) static_cast<void>(runtime_.configure(config.revision, std::move(config.bindings)));
    else static_cast<void>(runtime_.refresh());
}

namespace {
const Entry* compiled(const plugin::InstalledPackage& item) {
    if (item.archive_bytes) return nullptr; // A user package cannot masquerade as native code.
    for (const auto& entry : entries) if (identity(entry) == item.package) return &entry;
    return nullptr;
}
std::set<std::string> affectedSlots(const plugin::RuntimePlan& plan, const plugin::Package& package) {
    std::set<std::string> affected;
    for (const auto& node : plan.bindings) {
        if (node.package == package || std::ranges::any_of(node.providers, [&](const auto& name) { return affected.contains(name); }))
            affected.insert(node.lease.slot);
    }
    return affected;
}
}

std::vector<Catalog::PluginInfo> Catalog::inventory() const {
    const auto config = registry_.assembly();
    std::vector<PluginInfo> result;
    for (auto item : registry_.installed()) {
        const auto* entry = compiled(item);
        const auto& package = item.package;
        PluginInfo info{item, entry ? QString::fromUtf8(entry->name) : QString::fromStdString(package.id),
                        entry ? QString::fromUtf8(entry->group) : QString("本地包"),
                        entry ? QString::fromUtf8(entry->description) : QString("当前版本不加载此包的代码或外观资源。"), {}, entry != nullptr, false};
        for (const auto& binding : config.bindings) {
            if (binding.package != package) continue;
            info.bindings.push_back(binding);
            if (entry && binding.slot == entry->slot && binding.contribution == "main" && runtime_.ticket(binding.slot)) info.running = true;
        }
        result.push_back(std::move(info));
    }
    return result;
}

void Catalog::installOfficial(const plugin::Package& package) {
    const auto entry = std::ranges::find_if(entries, [&](const auto& e) { return identity(e) == package; });
    if (entry == entries.end()) throw plugin::Error(plugin::ErrorCode::invalid, "官方目录中没有这个版本");
    registry_.install(descriptor(*entry));
}

std::vector<Catalog::PluginInfo> Catalog::discover() const {
    const auto installed = inventory();
    std::vector<PluginInfo> result;
    for (const auto& entry : entries) {
        const auto package = identity(entry);
        const auto it = std::ranges::find_if(installed, [&](const auto& item) { return item.builtin && item.installed.package == package; });
        if (it != installed.end()) result.push_back(*it);
        else result.push_back({{package, std::nullopt}, QString::fromUtf8(entry.name), QString::fromUtf8(entry.group),
            QString::fromUtf8(entry.description), {}, true, false, false});
    }
    return result;
}

QStringList Catalog::stopImpact(const plugin::Package& package) const {
    const auto affected = affectedSlots(registry_.runtime_plan(), package);
    QStringList names;
    for (const auto& row : inventory()) {
        if (row.installed.package == package) continue;
        if (std::ranges::any_of(row.bindings, [&](const auto& b) {
            return affected.contains(b.slot) || (package == identity(entries[1]) && b.slot == "shell");
        })) names << row.name;
    }
    return names;
}

void Catalog::setEnabled(const plugin::Package& package, bool enabled) {
    const auto installed = registry_.installed();
    const auto match = std::ranges::find_if(installed, [&](const auto& item) { return item.package == package; });
    if (match == installed.end()) throw plugin::Error(plugin::ErrorCode::invalid, "找不到已安装的插件");
    const auto* e = compiled(*match);
    if (!e) throw plugin::Error(plugin::ErrorCode::invalid, "本版本不能启用此本地包");
    auto config = registry_.assembly();
    if (enabled) {
        if (e->slot == "shell" && !bound("codex")) throw plugin::Error(plugin::ErrorCode::dependency, "请先启用 Codex 连接器");
        if (e->need && !bound(e->need)) throw plugin::Error(plugin::ErrorCode::dependency, "请先启用依赖的角色插件");
        const auto position = std::ranges::find_if(config.bindings, [&](const auto& b) { return b.slot == e->slot; });
        const plugin::Binding binding{std::string(e->slot), package, "main"};
        if (position == config.bindings.end()) config.bindings.push_back(binding);
        else if (*position != binding) throw plugin::Error(plugin::ErrorCode::conflict, "当前槽位由另一个插件占用");
    } else {
        const auto affected = affectedSlots(registry_.runtime_plan(), package);
        std::erase_if(config.bindings, [&](const auto& b) { return affected.contains(b.slot) || (e->slot == "codex" && b.slot == "shell"); });
    }
    const auto status = runtime_.configure(config.revision, std::move(config.bindings));
    if (!status.pending_cleanup.empty()) throw plugin::Error(plugin::ErrorCode::in_use, "配置已保存，但有资源尚未回收");
}

plugin::Package Catalog::importArchive(std::span<const std::byte> bytes) { return registry_.install_archive(bytes); }
bool Catalog::uninstallArchive(const plugin::Package& package) {
    for (const auto& item : registry_.installed()) {
        if (item.package != package) continue;
        if (!item.archive_bytes) throw plugin::Error(plugin::ErrorCode::invalid, "此插件由宿主内置，不能在此移除");
        return runtime_.uninstall(package);
    }
    return false;
}

std::optional<plugin::Runtime::Ticket> Catalog::bound(std::string_view slot) const {
    for (const auto& e : entries) {
        if (slot != e.slot) continue;
        const auto expected = plugin::Binding{std::string(e.slot), identity(e), "main"};
        const auto config = registry_.assembly();
        if (std::ranges::find(config.bindings, expected) == config.bindings.end()) return std::nullopt;
        for (const auto& item : registry_.installed()) {
            if (item.package == expected.package && compiled(item)) return runtime_.ticket(slot);
        }
    }
    return std::nullopt;
}
} // namespace bestie::starter
