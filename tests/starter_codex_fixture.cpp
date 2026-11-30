#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>
#include <chrono>
#include <thread>

int main() {
    auto send = [](QJsonObject packet) { std::cout << QJsonDocument(packet).toJson(QJsonDocument::Compact).constData() << std::endl; };
    auto event = [&](const char* method, QJsonObject params) {
        params["threadId"] = "thread";
        send({{"method", method}, {"params", params}});
    };
    bool diagAvailable = false, waitingForDiag = false;
    bool shellAvailable = false, waitingForShell = false;
    bool markdownAvailable = false, waitingForMarkdown = false, denyMarkdown = false;
    bool urlAvailable = false, waitingForUrl = false, denyUrl = false;
    bool appAvailable = false, waitingForApp = false, denyApp = false;
    bool toolAvailable = false, experimental = false, waitingForScreen = false, denyScreen = false;
    QString sequence;
    int step = 0;
    const auto callTool = [&](QString rpc, QString id, QString tool, QJsonObject args) {
        const QJsonObject item{{"type", "dynamicToolCall"}, {"id", id}, {"tool", tool}, {"arguments", args}};
        event("item/started", {{"turnId", "turn"}, {"item", item}});
        send({{"id", rpc}, {"method", "item/tool/call"}, {"params", QJsonObject{{"threadId", "thread"}, {"turnId", "turn"},
            {"tool", tool}, {"arguments", args}, {"callId", id}}}});
    };
    const auto afterScreen = [&](const char* text) {
        event("item/completed", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "agentMessage"}, {"id", "answer"},
            {"phase", "final_answer"}, {"text", text}}}});
        event("turn/completed", {{"turn", QJsonObject{{"id", "turn"}, {"status", "completed"}}}});
    };
    for (std::string line; std::getline(std::cin, line);) {
        const auto packet = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        const auto rpc = packet.value("id").toString();
        if (!sequence.isEmpty() && rpc.startsWith("sequence-")) {
            const bool screen = step == 1 && (sequence == "flow" || sequence == "screen-limit");
            const auto tool = screen ? "bestie_observe_screen" : "bestie_open_app";
            const auto call = QString::number(step);
            const auto args = screen ? QJsonObject{} : QJsonObject{{"app", "TextEdit"}};
            const auto result = packet.value("result").toObject();
            const auto content = result.value("contentItems").toArray();
            if (rpc != "sequence-" + call || !result.value("success").toBool() || content.size() != 1 ||
                content.first().toObject().value("type") != (screen ? "inputImage" : "inputText")) return 12;
            event("item/completed", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "dynamicToolCall"}, {"id", call},
                {"tool", tool}, {"arguments", args}}}});
            if (sequence == "flow" && screen) { afterScreen("sequence complete"); continue; }
            ++step;
            const auto next = QString::number(step);
            if (sequence == "replay") callTool("sequence-" + next, call, tool, args);
            else if (sequence == "rpc-replay") callTool(rpc, next, tool, args);
            else if (sequence != "quota") callTool("sequence-" + next, next, "bestie_observe_screen", {});
            else callTool("sequence-" + next, next, "bestie_open_app", {{"app", "TextEdit"}});
            continue;
        }
        if (packet.value("id").toString() == "screen-rpc" && waitingForScreen) {
            const auto reply = packet.value("result").toObject();
            const auto content = reply.value("contentItems").toArray();
            if (content.size() != 1 || reply.value("success").toBool() == denyScreen) return 4;
            const auto first = content.first().toObject();
            if (denyScreen ? first.value("type") != "inputText" : (first.value("type") != "inputImage" ||
                first.value("imageUrl") != "data:image/jpeg;base64,c3ludGhldGlj")) return 5;
            event("item/completed", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "dynamicToolCall"}, {"id", "screen"},
                {"tool", "bestie_observe_screen"}, {"arguments", QJsonObject{}}}}});
            waitingForScreen = false;
            afterScreen(denyScreen ? "screen denied" : "screen result");
            continue;
        }
        if (rpc == "shell-rpc" && waitingForShell) {
            const auto result = packet.value("result").toObject();
            const auto payload = result.value("contentItems").toArray();
            if (!result.value("success").toBool() || payload.size() != 1 ||
                !payload.first().toObject().value("text").toString().contains("synthetic-output")) return 18;
            afterScreen("终端任务已完成。");
            waitingForShell = false;
            continue;
        }
        if (rpc == "markdown-rpc" && waitingForMarkdown) {
            const auto result = packet.value("result").toObject();
            const auto payload = result.value("contentItems").toArray();
            if (result.value("success").toBool() == denyMarkdown || payload.size() != 1 ||
                payload.first().toObject().value("type") != "inputText" ||
                !payload.first().toObject().value("text").toString().contains(denyMarkdown ? "没有创建" : "小故事.md")) return 16;
            event("item/completed", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "dynamicToolCall"}, {"id", "markdown"},
                {"tool", "bestie_create_desktop_markdown"}, {"arguments", QJsonObject{{"filename", "小故事.md"}, {"content", "# 小故事\n一颗种子醒了。\n"}}}}}});
            waitingForMarkdown = false;
            afterScreen(denyMarkdown ? "没有创建文件。" : "已经在桌面创建小故事.md。");
            continue;
        }
        if (rpc == "url-rpc" && waitingForUrl) {
            const auto result = packet.value("result").toObject();
            const auto payload = result.value("contentItems").toArray();
            if (result.value("success").toBool() == denyUrl || payload.size() != 1 ||
                payload.first().toObject().value("type") != "inputText") return 14;
            event("item/completed", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "dynamicToolCall"}, {"id", "url"},
                {"tool", "bestie_open_url"}, {"arguments", QJsonObject{{"url", "https://www.bilibili.com/"}}}}}});
            afterScreen(denyUrl ? "系统没能打开网页。" : "好的，这就帮你打开哔哩哔哩。");
            waitingForUrl = false;
            continue;
        }
        if (packet.value("id").toString() == "app-rpc" && waitingForApp) {
            const auto reply = packet.value("result").toObject();
            const auto content = reply.value("contentItems").toArray();
            if (content.size() != 1 || reply.value("success").toBool() == denyApp || content.first().toObject().value("type") != "inputText") return 8;
            event("item/completed", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "dynamicToolCall"}, {"id", "open"},
                {"tool", "bestie_open_app"}, {"arguments", QJsonObject{{"app", "TextEdit"}}}}}});
            afterScreen(denyApp ? "app denied" : "app opened");
            waitingForApp = false;
            continue;
        }
        if (packet.value("id").toString() == "diag-rpc" && waitingForDiag) {
            const auto reply = packet.value("result").toObject();
            const auto content = reply.value("contentItems").toArray();
            if (content.size() != 1 || !reply.value("success").toBool() || content.first().toObject().value("text") != "synthetic disk result") return 10;
            event("item/completed", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "dynamicToolCall"}, {"id", "diag"},
                {"tool", "bestie_system_diagnostic"}, {"arguments", QJsonObject{{"kind", "disk"}}}}}});
            afterScreen("diag ok"); waitingForDiag = false; continue;
        }
        const auto id = packet.value("id").toInt();
        const auto params = packet.value("params").toObject();
        auto result = [&](QJsonObject value) { send({{"id", id}, {"result", value}}); };
        switch (id) {
        case 1: experimental = params.value("capabilities").toObject().value("experimentalApi").toBool(); result({}); break;
        case 2: result({{"config", QJsonObject{{"plugins", QJsonObject{{"inherited", QJsonObject{{"enabled", true}}}}}}}}); break;
        case 3: {
            if (params.value("config").toObject().value("plugins").toObject().value("inherited").toObject().value("enabled").toBool(true)) return 2;
            const auto tools = params.value("dynamicTools").toArray();
            for (const auto& tool : tools) {
                const auto obj = tool.toObject();
                if (obj.value("type") != "function") return 6;
                if (obj.value("name") == "bestie_observe_screen" && !toolAvailable) toolAvailable = true;
                else if (obj.value("name") == "bestie_run_shell" && !shellAvailable) shellAvailable = true;
                else if (obj.value("name") == "bestie_create_desktop_markdown" && !markdownAvailable) markdownAvailable = true;
                else if (obj.value("name") == "bestie_open_url" && !urlAvailable) urlAvailable = true;
                else if (obj.value("name") == "bestie_open_app" && !appAvailable) appAvailable = true;
                else if (obj.value("name") == "bestie_system_diagnostic" && !diagAvailable) diagAvailable = true;
                else return 6;
            }
            if (experimental != (toolAvailable || appAvailable || urlAvailable || diagAvailable || markdownAvailable || shellAvailable)) return 6;
            result({{"thread", QJsonObject{{"id", "thread"}}}});
            break;
        }
        case 4: {
            const auto input = params.value("input").toArray();
            const auto prompt = input.first().toObject().value("text").toString();
            if (prompt.contains("fixture-image") && (input.size() != 2 || !input.last().toObject().value("url").toString().startsWith("data:image/jpeg;base64,"))) return 3;
            result({{"turn", QJsonObject{{"id", "turn"}}}});
            if (prompt.contains("fixture-wait")) break;
            if (prompt.contains("\nfixture-sequence-")) {
                if (!appAvailable || !toolAvailable) return 13;
                sequence = prompt.section("fixture-sequence-", -1);
                event("item/started", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "agentMessage"}, {"id", "progress"}, {"phase", "commentary"}}}});
                event("item/agentMessage/delta", {{"turnId", "turn"}, {"itemId", "progress"}, {"delta", "do not narrate"}});
                callTool("sequence-0", "0", "bestie_open_app", {{"app", "TextEdit"}});
                break;
            }
            if (prompt.contains("fixture-diag")) {
                const bool disabled = prompt.contains("disabled");
                if (diagAvailable == disabled) return 11;
                QJsonObject args{{"kind", prompt.contains("invalid") ? "invalid" : "disk"}};
                if (prompt.contains("extra")) args["command"] = "not accepted";
                waitingForDiag = true;
                send({{"id", "diag-rpc"}, {"method", "item/tool/call"}, {"params", QJsonObject{{"threadId", "thread"}, {"turnId", "turn"},
                    {"tool", "bestie_system_diagnostic"}, {"arguments", args}, {"callId", "diag"}}}});
                break;
            }
            if (prompt.contains("fixture-shell")) {
                const bool disabled = prompt.contains("disabled");
                if (shellAvailable == disabled) return 19;
                waitingForShell = true;
                auto args = QJsonObject{{"command", "printf synthetic-output"}};
                if (prompt.contains("extra")) args["cwd"] = "not accepted";
                callTool("shell-rpc", "shell", "bestie_run_shell", args);
                break;
            }
            if (prompt.contains("fixture-markdown") || prompt.contains("在桌面创建一个md，写一段小故事")) {
                const bool disabled = prompt.contains("disabled") || prompt.contains("fixture-image");
                if (markdownAvailable == disabled) return 17;
                const bool badName = prompt.contains("bad-name");
                const QJsonObject args{{"filename", badName ? "../逃逸.md" : "小故事.md"}, {"content", "# 小故事\n一颗种子醒了。\n"}};
                waitingForMarkdown = true; denyMarkdown = prompt.contains("deny");
                if (!disabled && !badName) callTool("markdown-rpc", "markdown", "bestie_create_desktop_markdown", args);
                else send({{"id", "markdown-rpc"}, {"method", "item/tool/call"}, {"params", QJsonObject{{"threadId", "thread"}, {"turnId", "turn"},
                    {"tool", "bestie_create_desktop_markdown"}, {"arguments", args}, {"callId", "markdown"}}}});
                break;
            }
            if (prompt.contains("fixture-url") || prompt.contains("打开浏览器里的哔哩哔哩")) {
                const bool disabled = prompt.contains("disabled") || prompt.contains("fixture-image");
                if (urlAvailable == disabled) return 15;
                QJsonObject args{{"url", prompt.contains("bad-scheme") ? "file:///tmp/private" : "https://www.bilibili.com/"}};
                if (prompt.contains("extra")) args["command"] = "unsupported";
                waitingForUrl = true; denyUrl = prompt.contains("deny");
                if (!disabled && args.size() == 1 && !prompt.contains("bad-scheme")) callTool("url-rpc", "url", "bestie_open_url", args);
                else send({{"id", "url-rpc"}, {"method", "item/tool/call"}, {"params", QJsonObject{{"threadId", "thread"}, {"turnId", "turn"},
                    {"tool", "bestie_open_url"}, {"arguments", args}, {"callId", "url"}}}});
                break;
            }
            if (prompt.contains("fixture-app")) {
                const bool disabled = prompt.contains("disabled");
                if (appAvailable == disabled) return 9;
                QJsonObject args{{"app", prompt.contains("path") ? "/Applications/Untrusted.app" : "TextEdit"}};
                if (prompt.contains("extra")) args["args"] = "unsupported";
                if (!disabled && !prompt.contains("path") && !prompt.contains("extra"))
                    event("item/started", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "dynamicToolCall"}, {"id", "open"},
                        {"tool", "bestie_open_app"}, {"arguments", args}}}});
                waitingForApp = true; denyApp = prompt.contains("deny");
                send({{"id", "app-rpc"}, {"method", "item/tool/call"}, {"params", QJsonObject{{"threadId", "thread"}, {"turnId", "turn"},
                    {"tool", "bestie_open_app"}, {"arguments", args}, {"callId", "open"}}}});
                break;
            }
            if (prompt.contains("fixture-screen")) {
                const bool disabled = prompt.contains("disabled");
                if (toolAvailable == disabled) return 7;
                const auto tool = prompt.contains("unknown") ? "other_tool" : "bestie_observe_screen";
                const auto arguments = prompt.contains("malformed") ? QJsonObject{{"screen", 1}} : QJsonObject{};
                const auto turn = prompt.contains("stale") ? "stale-turn" : "turn";
                waitingForScreen = true; denyScreen = prompt.contains("deny");
                if (!disabled && tool == std::string_view("bestie_observe_screen") && arguments.isEmpty() && turn == std::string_view("turn"))
                    event("item/started", {{"turnId", turn}, {"item", QJsonObject{{"type", "dynamicToolCall"}, {"id", "screen"},
                        {"tool", tool}, {"arguments", arguments}}}});
                send({{"id", "screen-rpc"}, {"method", "item/tool/call"}, {"params", QJsonObject{{"threadId", "thread"}, {"turnId", turn},
                    {"tool", tool}, {"arguments", arguments}, {"callId", "screen"}}}});
                if (prompt.contains("repeat")) send({{"id", "second-rpc"}, {"method", "item/tool/call"}, {"params", QJsonObject{{"threadId", "thread"},
                    {"turnId", "turn"}, {"tool", tool}, {"arguments", arguments}, {"callId", "repeat"}}}});
                break;
            }
            if (prompt.contains("fixture-tool")) {
                event("item/started", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "commandExecution"}}}});
                break;
            }
            auto completed = [&](const char* turn, const char* name, const char* phase, const char* text) {
                event("item/completed", {{"turnId", turn}, {"item", QJsonObject{{"type", "agentMessage"}, {"id", name}, {"phase", phase}, {"text", text}}}});
            };
            const auto start = [&](const char* id, const char* phase) {
                event("item/started", {{"turnId", "turn"}, {"item", QJsonObject{{"id", id}, {"type", "agentMessage"}, {"phase", phase}}}});
            };
            const auto delta = [&](const char* turn, const char* id, const char* text) {
                event("item/agentMessage/delta", {{"turnId", turn}, {"itemId", id}, {"delta", text}});
            };
            const auto end = [&](const char* status) {
                event("turn/completed", {{"turn", QJsonObject{{"id", "turn"}, {"status", status}}}});
            };
            if (prompt.contains("fixture-legacy")) {
                start("legacy", ""); delta("turn", "legacy", "未知的增量。不要念。");
                completed("turn", "legacy", "", "旧提供商正文。"); end("completed"); break;
            }
            if (prompt.contains("fixture-stream")) {
                start("comment", "commentary"); delta("turn", "comment", "过程。禁止朗读。");
                delta("turn", "unknown", "未知。禁止朗读。");
                start("answer", "final_answer"); delta("other", "answer", "别的回合。禁止朗读。");
                delta("turn", "answer", "BESTIE_AC"); delta("turn", "answer", "TION: wave\n你好，朋友！");
                if (prompt.contains("before-queue")) { end("failed"); break; }
                delta("turn", "answer", "」再见");
                if (prompt.contains("cancel")) std::this_thread::sleep_for(std::chrono::milliseconds(300));
                if (prompt.contains("after-queue")) { end("failed"); break; }
                delta("turn", "answer", "。");
                completed("turn", "answer", "final_answer", "BESTIE_ACTION: wave\n你好，朋友！」再见。尾句");
                completed("turn", "answer", "final_answer", "BESTIE_ACTION: wave\n你好，朋友！」再见。尾句");
                delta("turn", "answer", "晚到的增量。"); end("completed"); break;
            }
            completed("turn", "comment", "commentary", "do not show");
            completed("other", "stale", "final_answer", "ignore other turn");
            completed("turn", "answer", "final_answer", "synthetic final");
            completed("turn", "answer", "final_answer", "synthetic final");
            event("turn/completed", {{"turn", QJsonObject{{"id", "turn"}, {"status", "completed"}}}});
            break;
        }
        default: break;
        }
    }
}
