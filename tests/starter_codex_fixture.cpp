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
    bool toolAvailable = false, experimental = false, waitingForScreen = false, denyScreen = false;
    const auto afterScreen = [&](const char* text) {
        event("item/completed", {{"turnId", "turn"}, {"item", QJsonObject{{"type", "agentMessage"}, {"id", "answer"},
            {"phase", "final_answer"}, {"text", text}}}});
        event("turn/completed", {{"turn", QJsonObject{{"id", "turn"}, {"status", "completed"}}}});
    };
    for (std::string line; std::getline(std::cin, line);) {
        const auto packet = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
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
        const auto id = packet.value("id").toInt();
        const auto params = packet.value("params").toObject();
        auto result = [&](QJsonObject value) { send({{"id", id}, {"result", value}}); };
        switch (id) {
        case 1: experimental = params.value("capabilities").toObject().value("experimentalApi").toBool(); result({}); break;
        case 2: result({{"config", QJsonObject{{"plugins", QJsonObject{{"inherited", QJsonObject{{"enabled", true}}}}}}}}); break;
        case 3: {
            if (params.value("config").toObject().value("plugins").toObject().value("inherited").toObject().value("enabled").toBool(true)) return 2;
            const auto tools = params.value("dynamicTools").toArray();
            toolAvailable = !tools.isEmpty();
            if (experimental != toolAvailable || (toolAvailable && (tools.size() != 1 ||
                tools.first().toObject().value("name") != "bestie_observe_screen" || tools.first().toObject().value("type") != "function"))) return 6;
            result({{"thread", QJsonObject{{"id", "thread"}}}});
            break;
        }
        case 4: {
            const auto input = params.value("input").toArray();
            const auto prompt = input.first().toObject().value("text").toString();
            if (prompt.contains("fixture-image") && (input.size() != 2 || !input.last().toObject().value("url").toString().startsWith("data:image/jpeg;base64,"))) return 3;
            result({{"turn", QJsonObject{{"id", "turn"}}}});
            if (prompt.contains("fixture-wait")) break;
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
