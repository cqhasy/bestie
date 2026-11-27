#include "starter.hpp"
#include "voice_endpoint.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>
#include <QtEndian>
#include <iostream>

namespace st = bestie::starter;
namespace bp = bestie::plugin;
void check(bool ok, const char* failure) { if (!ok) throw std::runtime_error(failure); }
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--render-avatar") {
            QImage image(480, 600, QImage::Format_ARGB32_Premultiplied);
            image.fill(QColor("#ebf3e9"));
            { QPainter painter(&image); painter.scale(2, 2); st::drawAvatar(painter, st::motion(st::AvatarAction::greet, .3)); }
            return image.save(QString::fromLocal8Bit(argv[2])) ? 0 : 1;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--live-local") {
            QTemporaryDir scratch;
            check(scratch.isValid(), "cannot create local smoke scratch");
            st::LocalModel model;
            QEventLoop loop;
            bool okay = false;
            QString streamed;
            model.start(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]), scratch.path(), "你好，简单打个招呼。", {},
                [&](QString body, QString error) {
                    okay = error.isEmpty() && !body.isEmpty() && streamed.trimmed() == body;
                    std::cout << (okay ? "offline model streamed a synthetic turn" : error.isEmpty() ? "offline delta mismatch" : error.toStdString()) << '\n';
                    QTimer::singleShot(0, &loop, &QEventLoop::quit);
                }, [&](const QString& delta) { streamed += delta; });
            loop.exec();
            return okay ? 0 : 1;
        }
        if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "--live-dictation") {
            QFile file(QString::fromLocal8Bit(argv[2]));
            check(file.open(QIODevice::ReadOnly), "cannot read synthetic test PCM");
            st::Dictation dictation;
            QEventLoop loop;
            bool okay = false;
            dictation.recognizePcm(file.read(480001), [&](QString body, QString error) {
                okay = error.isEmpty() && !body.isEmpty();
                std::cout << (okay ? body.toStdString() : error.toStdString()) << '\n';
                QTimer::singleShot(0, &loop, &QEventLoop::quit);
            }, argc == 4 ? QString::fromLocal8Bit(argv[3]) : QString());
            loop.exec();
            return okay ? 0 : 1;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--check-vad") {
            const std::string_view mode = argv[2];
            QFile file(QString::fromLocal8Bit(argv[3]));
            check(file.open(QIODevice::ReadOnly), "cannot read synthetic VAD test PCM");
            const auto pcm = file.read(16 * 32000 + 1);
            st::Dictation dictation;
            QEventLoop loop;
            bool called = false, published = false, finished = false;
            int starts = 0, ends = 0;
            QString error;
            st::Dictation::Result pending;
            dictation.simulateTurn(pcm, [&](QString text, QString failure, bool) {
                error = failure; published = !text.isEmpty(); finished = true; loop.quit();
            }, [&](st::Dictation::Phase phase) {
                if (phase == st::Dictation::Phase::speech) ++starts;
                if (phase == st::Dictation::Phase::transcribing) ++ends;
            }, [&](QByteArray audio, st::Dictation::Result done) {
                check(audio.size() <= 16 * 32000 && !audio.isEmpty(), "VAD returned unbounded or empty speech");
                called = true;
                if (mode == "cancel") { pending = std::move(done); loop.quit(); }
                else done("测试转写", {});
            });
            if (!finished) { QTimer::singleShot(19000, &loop, &QEventLoop::quit); loop.exec(); }
            if (mode == "noise")
                check(finished && error.isEmpty() && !called && !published && starts == 0 && ends == 0, "non-speech advanced to recognition");
            else if (mode == "cancel") {
                check(called && bool(pending) && !published, "missing pending recognition before cancel");
                dictation.stop(); pending("不可发布的转写", {});
                check(!finished && !published, "canceled local ASR escaped the round token");
            } else {
                check(finished && error.isEmpty() && called && published && starts == 1 && ends == 1, "speech was not submitted exactly once");
            }
            return 0;
        }
        if ((argc == 3 && std::string_view(argv[1]) == "--live-voice-turns") ||
            (argc == 4 && std::string_view(argv[1]) == "--live-sensevoice-turns")) {
            QFile file(QString::fromLocal8Bit(argv[2]));
            check(file.open(QIODevice::ReadOnly), "cannot read synthetic test PCM");
            const auto pcm = file.read(480001);
            st::Dictation dictation;
            st::SenseVoice sense(argc == 4 ? QString::fromLocal8Bit(argv[3]) : QString());
            st::Dictation::LocalDecode decode;
            if (argc == 4) decode = [&](QByteArray audio, st::Dictation::Result reply) { sense.decode(std::move(audio), std::move(reply)); };
            QEventLoop loop;
            QElapsedTimer tail;
            QString fail;
            int completed = 0, onsets = 0, endpoints = 0;
            st::Dictation::Capture result;
            auto phase = [&](st::Dictation::Phase stage) {
                using enum st::Dictation::Phase;
                if (stage == speech) ++onsets;
                if (stage == transcribing) { ++endpoints; tail.restart(); }
            };
            result = [&](QString text, QString error, bool) {
                if (text.trimmed().isEmpty() || !error.isEmpty()) { fail = error; loop.quit(); return; }
                if (argc == 4) std::cout << tail.elapsed() << " ms after endpoint: " << text.toStdString() << '\n';
                if (++completed == 2) loop.quit();
                else QTimer::singleShot(0, &loop, [&] { dictation.simulateTurn(pcm, result, phase, decode); });
            };
            QTimer::singleShot(24000, &loop, &QEventLoop::quit);
            dictation.simulateTurn(pcm, result, phase, decode);
            loop.exec();
            if (!fail.isEmpty()) std::cerr << fail.toStdString() << '\n';
            check(completed == 2 && onsets == 2 && endpoints == 2, "continuous voice fixture did not end and resume twice");
            std::cout << "two clocked synthetic voice turns ended and transcribed automatically\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--live-voices") {
            st::VoiceStudio studio;
            QEventLoop loop;
            bool okay = false;
            QTimer::singleShot(5000, &loop, &QEventLoop::quit);
            studio.list([&](QJsonArray items, QString error) {
                for (const auto& item : items) if (item.toObject().value("type") == "profile") okay = true;
                std::cout << (okay && error.isEmpty() ? "VoiceStudio returned saved profiles" : error.toStdString()) << '\n';
                loop.quit();
            });
            loop.exec();
            return okay ? 0 : 1;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--live-codex") {
            QTemporaryDir scratch;
            check(scratch.isValid(), "cannot create CLI smoke scratch");
            st::CodexBridge bridge;
            QEventLoop loop;
            bool okay = false;
            QString streamed;
            bridge.start(QString::fromLocal8Bit(argv[2]), scratch.path(), "这是合成连通性测试。请只回复：测试成功。", {},
                [&](QString body, QString error) {
                    okay = error.isEmpty() && !body.isEmpty() && streamed.trimmed() == body;
                    std::cout << (okay ? "live Codex streamed a synthetic turn" : error.isEmpty() ? "Codex delta mismatch" : error.toStdString()) << '\n';
                    QTimer::singleShot(0, &loop, &QEventLoop::quit);
                }, {}, [&](const QString& delta) { streamed += delta; });
            loop.exec();
            return okay ? 0 : 1;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--live-codex-screen") {
            QTemporaryDir scratch;
            check(scratch.isValid(), "cannot create CLI smoke scratch");
            QImage image(250, 150, QImage::Format_RGB32);
            image.fill(Qt::blue);
            QByteArray jpeg;
            QBuffer buffer(&jpeg);
            check(buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "JPEG"), "could not encode synthetic JPEG");
            st::CodexBridge bridge;
            QEventLoop loop;
            int toolCalls = 0;
            bool okay = false;
            bridge.start(QString::fromLocal8Bit(argv[2]), scratch.path(), "请看看我当前屏幕，告诉我是什么颜色。", {},
                [&](QString body, QString error) {
                    okay = toolCalls == 1 && error.isEmpty() && (body.contains("蓝") || body.contains("blue", Qt::CaseInsensitive));
                    std::cout << (okay ? "live Codex chose the screen capability and answered from a synthetic image" :
                        error.isEmpty() ? "live model did not report the expected synthetic image color" : error.toStdString()) << '\n';
                    QTimer::singleShot(0, &loop, &QEventLoop::quit);
                }, {}, {}, [&](st::CodexBridge::ScreenResult reply) { ++toolCalls; reply(jpeg); });
            loop.exec();
            return okay ? 0 : 1;
        }
        check(argc == 2, "missing protocol fixture");
        check(st::Dictation::preferredModel({QJsonObject{{"id", "sherpa-paraformer-bilingual-zh-en"}, {"installed", false}},
                  QJsonObject{{"id", "sherpa-parakeet-tdt-v3"}, {"installed", true}}}) == "sherpa-whisper-tiny",
              "automatic Chinese model picked an unavailable or incompatible engine");
        check(st::Dictation::preferredModel({QJsonObject{{"id", "sherpa-zipformer-bilingual-zh-en"}, {"installed", true}}}) ==
                  "sherpa-zipformer-bilingual-zh-en", "automatic Chinese model ignored installed bilingual engine");
        QTemporaryDir dir;
        check(dir.isValid(), "cannot create test directory");
        const auto path = dir.filePath("records.json");
        st::JsonStore store(path);
        check(store.read().isEmpty(), "missing store is not empty");
        for (int i = 0; i < 43; ++i) store.append(QString::number(i), "合成回复");
        const auto records = st::JsonStore(path).read();
        check(records.size() == 40 && records.first().toObject().value("input") == "3", "store did not persist bounded history");
        QFile corrupt(path);
        check(corrupt.open(QIODevice::WriteOnly) && corrupt.write("broken") == 6, "cannot set up corrupt store");
        corrupt.close();
        bool rejected = false;
        try { store.append("not written", "not written"); } catch (const std::runtime_error&) { rejected = true; }
        check(rejected && corrupt.open(QIODevice::ReadOnly) && corrupt.readAll() == "broken", "invalid JSON was overwritten");
        corrupt.close();
        bp::Registry registry(dir.filePath("host.db").toStdU16String());
        bp::Runtime runtime(registry);
        st::Catalog catalog(registry, runtime);
        catalog.bootstrap();
        for (auto slot : {"store", "codex", "offline", "voice", "sensevoice", "screen", "computer", "avatar", "motion"}) check(catalog.bound(slot).has_value(), "starter slot unavailable");
        const bp::Package avatarPackage{"bestie.builtin-avatar-lan", "1.0.0"};
        const bp::Package motionPackage{"bestie.builtin-avatar-motion", "1.0.0"};
        const auto oldAvatar = catalog.bound("avatar").value();
        const auto oldCodex = catalog.bound("codex").value();
        check(catalog.inventory().size() == 9 && catalog.stopImpact(avatarPackage) == QStringList{"角色动作"},
              "inventory or dependency impact not derived from registry");
        catalog.setEnabled(avatarPackage, false);
        check(!catalog.bound("avatar") && !catalog.bound("motion") && !runtime.publish(oldAvatar, [] {}) && runtime.publish(oldCodex, [] {}),
              "disabling the avatar must revoke dependent actions without touching Codex");
        try {
            catalog.setEnabled(motionPackage, true);
            throw std::runtime_error("enabled motion without its provider");
        } catch (const bp::Error& error) { check(error.code() == bp::ErrorCode::dependency, "unexpected plugin state error"); }
        catalog.setEnabled(avatarPackage, true);
        check(catalog.bound("avatar").has_value() && !catalog.bound("motion"), "enabling the avatar should not enable another plugin");
        catalog.setEnabled(motionPackage, true);
        const auto asr = catalog.bound("sensevoice").value();
        const bp::Package asrPackage{"bestie.builtin-sensevoice-asr", "1.0.0"};
        const bp::Package voicePackage{"bestie.builtin-voicestudio", "1.0.0"};
        catalog.setEnabled(voicePackage, false);
        check(!catalog.bound("voice") && runtime.publish(asr, [] {}), "local ASR should not depend on VoiceStudio");
        catalog.setEnabled(asrPackage, false); catalog.bootstrap();
        check(!catalog.bound("sensevoice") && !runtime.publish(asr, [] {}), "disabled SenseVoice returned on restart");
        check(!catalog.uninstallArchive({"not.present", "1.0.0"}), "missing package cannot be removed");
        try {
            catalog.uninstallArchive(avatarPackage);
            throw std::runtime_error("removed bundled code as though it were a local archive");
        } catch (const bp::Error& error) { check(error.code() == bp::ErrorCode::invalid, "unexpected builtin uninstall error"); }
        auto config = registry.assembly();
        static_cast<void>(runtime.configure(config.revision, {}));
        catalog.bootstrap();
        check(!catalog.bound("codex") && QFile::exists(path), "bootstrap restored explicitly disabled plugins or erased data");
        check(st::speechClauses("**你好，朋友！**」 再见。 尾句") == QStringList{"你好，朋友！」", "再见。", "尾句"},
              "speech was split at a comma or before a closing quote");
        const auto action = st::parseAvatarAction({{"action", "wave"}});
        check(action && !st::parseAvatarAction({{"action", "click"}}) && st::motion(*action, .1).elbow != st::motion(*action, .2).elbow, "typed rig motion mismatch");
        QString cue = "BESTIE_ACTION: wave\nhello";
        check(st::takeAvatarCue(cue) == st::AvatarAction::greet && cue == "hello", "model action cue was not separated from speech");
        cue = "BESTIE_ACTION: open terminal\nhello";
        check(!st::takeAvatarCue(cue) && cue == "hello", "model cue granted an action outside the allowlist");
        QImage image(240, 300, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        { QPainter paint(&image); st::drawAvatar(paint, st::motion(*action, .2)); }
        check(image.pixelColor(120, 69).alpha() > 0 && image.pixelColor(0, 0).alpha() == 0, "avatar layers did not render");

        st::CodexBridge codex;
        auto run = [&](QString prompt, QByteArray approvedImage = {}, st::CodexBridge::ObserveScreen observe = {}) {
            QEventLoop loop;
            QTimer deadline;
            deadline.setSingleShot(true);
            QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
            bool finished = false;
            QString body, error;
            codex.start(QString::fromLocal8Bit(argv[1]), dir.filePath("codex"), prompt, records,
                [&](QString reply, QString failure) { finished = true; body = reply; error = failure; loop.quit(); }, approvedImage, {}, std::move(observe));
            if (!finished) { deadline.start(3000); loop.exec(); }
            if (!finished) codex.stop();
            check(finished, "protocol fixture timeout");
            return std::pair{body, error};
        };
        const auto [body, error] = run("合成文字");
        check(body == "synthetic final" && error.isEmpty(), "wrong reply, tool filtering or deduplication");
        const auto [toolBody, toolError] = run("fixture-tool");
        check(toolBody.isEmpty() && !toolError.isEmpty(), "unapproved tool packet was accepted");
        const auto [visualBody, visualError] = run("fixture-image", QByteArray("synthetic"));
        check(visualBody == "synthetic final" && visualError.isEmpty(), "approved image not attached as bounded image input");
        int requests = 0;
        const st::CodexBridge::ObserveScreen allow = [&](st::CodexBridge::ScreenResult respond) {
            ++requests; respond("synthetic"); respond("second response is ignored");
        };
        const auto [screenBody, screenError] = run("fixture-screen-ok", {}, allow);
        check(screenBody == "screen result" && screenError.isEmpty() && requests == 1, "allowed model screen call did not complete");
        const auto [denialBody, denialError] = run("fixture-screen-deny", {}, [&](st::CodexBridge::ScreenResult respond) { respond({}); });
        check(denialBody == "screen denied" && denialError.isEmpty(), "screen denial did not continue the same turn safely");
        for (auto invalid : {"fixture-screen-unknown", "fixture-screen-malformed", "fixture-screen-stale", "fixture-screen-disabled"}) {
            const auto [result, failure] = run(invalid, {}, QString(invalid).endsWith("disabled") ? st::CodexBridge::ObserveScreen{} : allow);
            check(result.isEmpty() && failure.contains("未授权") && requests == 1, "invalid screen call reached the broker");
        }
        st::CodexBridge::ScreenResult late;
        const auto [repeatBody, repeatError] = run("fixture-screen-repeat", {}, [&](st::CodexBridge::ScreenResult respond) { late = std::move(respond); });
        check(repeatBody.isEmpty() && repeatError.contains("未授权") && bool(late), "second screen call escaped the single-use gate");
        late("synthetic"); // No output may be sent to the retired process.
        {
            QEventLoop loop;
            bool called = false, finished = false;
            codex.start(QString::fromLocal8Bit(argv[1]), dir.filePath("codex"), "fixture-screen-ok", {},
                [&](QString, QString) { finished = true; loop.quit(); }, {}, {}, [&](st::CodexBridge::ScreenResult respond) {
                    called = true; codex.stop(); respond("synthetic"); loop.quit();
                });
            QTimer::singleShot(3000, &loop, &QEventLoop::quit);
            loop.exec();
            check(called && !finished, "canceled tool call published a result");
        }
        const auto stream = [&](QString prompt, bool shouldFail, bool timedCancel = false) {
            bool finished = false, submittedBeforeFinish = false;
            QString aggregate, final, error;
            QStringList spoken;
            QEventLoop loop;
            st::SpeechTurn turn;
            const auto submit = [&](QString clause) {
                submittedBeforeFinish |= !finished;
                spoken << std::move(clause);
                if (timedCancel && spoken.size() == 1) codex.stop();
                return true;
            };
            QTimer::singleShot(timedCancel ? 625 : 2500, &loop, &QEventLoop::quit);
            codex.start(QString::fromLocal8Bit(argv[1]), dir.filePath("codex"), prompt, {},
                [&](QString reply, QString failure) {
                    finished = true; final = std::move(reply); error = std::move(failure);
                    if (error.isEmpty()) turn.finish(submit);
                    loop.quit();
                }, {}, [&](const QString& text) {
                    check(!finished, "delta after completed callback");
                    aggregate += text; turn.append(text, submit);
                });
            if (!finished) loop.exec();
            if (timedCancel) {
                check(!finished && spoken == QStringList{"你好，朋友！」"}, "cancelled reply leaked late clauses or completion");
                return;
            }
            if (!finished) codex.stop();
            check(finished && shouldFail == !error.isEmpty(), "wrong streaming terminal state");
            if (prompt.contains("before-queue")) {
                check(spoken.isEmpty() && turn.mayFallback(true, false), "unsent tail must allow local fallback");
            } else if (prompt.contains("after-queue")) {
                check(spoken == QStringList{"你好，朋友！」"} && !turn.mayFallback(true, false), "accepted sentence must block replay and drop the unfinished tail");
            } else if (prompt.contains("legacy")) {
                check(aggregate == "旧提供商正文。" && final == aggregate, "phase-less deltas leaked");
            } else {
                check(submittedBeforeFinish && aggregate == "BESTIE_ACTION: wave\n你好，朋友！」再见。尾句" && aggregate == final &&
                      spoken == QStringList{"你好，朋友！」", "再见。", "尾句"}, "unsafe, missing or duplicate streaming clause");
            }
        };
        stream("fixture-stream", false);
        stream("fixture-stream before-queue", true);
        stream("fixture-stream after-queue", true);
        stream("fixture-stream cancel", false, true);
        stream("fixture-legacy", false);
        st::SpeechTurn rejectedTurn;
        rejectedTurn.append("没进入语音队列。下一句", [](QString) { return false; });
        check(rejectedTurn.mayFallback(true, false) && !rejectedTurn.mayFallback(true, true), "text without a TTS queue should not commit; screen turns cannot fall back");
        bool stale = false;
        codex.start(QString::fromLocal8Bit(argv[1]), dir.filePath("codex"), "fixture-wait", {}, [&](QString, QString) { stale = true; });
        codex.stop();
        const auto [after, afterError] = run("after-cancel");
        check(!stale && after == "synthetic final" && afterError.isEmpty(), "cancelled result polluted next turn");
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
