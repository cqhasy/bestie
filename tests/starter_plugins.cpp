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
        if (argc >= 3 && argc <= 5 && std::string_view(argv[1]) == "--render-avatar") {
            QImage image(st::avatarCanvasSize * 2, st::avatarCanvasSize * 2, QImage::Format_ARGB32_Premultiplied);
            image.fill(QColor("#ebf3e9"));
            const auto name = argc >= 4 ? QString::fromLocal8Bit(argv[3]) : QStringLiteral("idle");
            auto pose = st::Pose{};
            st::AvatarView view;
            if (name == "greet") pose = st::motion(st::AvatarAction::greet, .3);
            else if (name == "open" || name == "side") pose.earLeft = pose.earRight = 1;
            else if (name == "speaking") pose = st::motion(st::AvatarAction::speaking, .12);
            else if (name == "flutter" && argc == 5) {
                bool valid;
                const auto seconds = QString::fromLocal8Bit(argv[4]).toDouble(&valid);
                if (!valid) return 1;
                st::flutterEars(pose, seconds, 1);
                view.yaw = -36;
            } else if (name == "closed-side") view.yaw = -36;
            else if (name != "idle") return 1;
            if (name == "side") view.yaw = -36;
            { QPainter painter(&image); painter.scale(2, 2); st::drawAvatar(painter, pose, view); }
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
        if (argc == 3 && std::string_view(argv[1]) == "--live-codex-url") {
            QTemporaryDir scratch;
            check(scratch.isValid(), "cannot create CLI smoke scratch");
            st::CodexBridge bridge;
            QEventLoop loop;
            int toolCalls = 0;
            bool matched = false, okay = false;
            bridge.start(QString::fromLocal8Bit(argv[2]), scratch.path(), "打开浏览器里的哔哩哔哩", {},
                [&](QString body, QString error) {
                    okay = toolCalls == 1 && matched && error.isEmpty() && !body.isEmpty() && !body.contains("https://");
                    std::cout << (okay ? "live Codex chose the correct website and returned speech text (simulated dispatch)" :
                        error.isEmpty() ? "live model did not navigate or returned a raw URL" : error.toStdString()) << '\n';
                    QTimer::singleShot(0, &loop, &QEventLoop::quit);
                }, {}, {}, {}, false, {}, {}, [&](QUrl url, st::CodexBridge::AppResult reply) {
                    ++toolCalls;
                    matched = url.scheme() == "https" && (url.host() == "www.bilibili.com" || url.host() == "bilibili.com");
                    reply(matched); // Do not launch a real browser during a model smoke test.
                });
            loop.exec();
            return okay ? 0 : 1;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--live-codex-markdown") {
            QTemporaryDir scratch, desktop;
            check(scratch.isValid() && desktop.isValid(), "cannot create temporary test directories");
            st::CodexBridge bridge;
            QEventLoop loop;
            bool written = false, okay = false;
            int calls = 0;
            bridge.start(QString::fromLocal8Bit(argv[2]), scratch.path(), "在桌面创建一个md，写一段小故事", {},
                [&](QString body, QString error) {
                    okay = calls == 1 && written && error.isEmpty() && !body.isEmpty();
                    std::cout << (okay ? "live Codex generated a story, wrote it to a synthetic desktop, and returned speech text" :
                        error.isEmpty() ? "live Codex did not complete the synthetic file creation" : error.toStdString()) << '\n';
                    QTimer::singleShot(0, &loop, &QEventLoop::quit);
                }, {}, {}, {}, false, {}, {}, {}, [&](QString name, QString content, std::function<void(QString)> reply) {
                    ++calls;
                    const auto error = st::writeDesktopMarkdown(desktop.path(), name, content);
                    QFile saved(desktop.filePath(name));
                    written = error.isEmpty() && saved.open(QIODevice::ReadOnly) && saved.readAll() == content.toUtf8();
                    reply(error);
                });
            loop.exec();
            return okay ? 0 : 1;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--live-codex-sandbox") {
            QTemporaryDir outside;
            check(outside.isValid(), "failed to set up synthetic outside directory");
            QFile sentinel(outside.filePath("sentinel"));
            check(sentinel.open(QIODevice::WriteOnly) && sentinel.write("synthetic", 9) == 9, "failed to prepare sentinel");
            sentinel.close();
            st::CodexShell shell;
            auto runCommand = [&](QString command) {
                QEventLoop loop;
                std::pair<bool, QString> result;
                bool finished = false;
                shell.run(QString::fromLocal8Bit(argv[2]), command, [&](bool ok, QString output) {
                    finished = true; result = {ok, std::move(output)}; loop.quit();
                });
                if (!finished) loop.exec();
                return result;
            };
            const auto [first, firstOutput] = runCommand("printf shell-test > test.md");
            const auto [second, secondOutput] = runCommand("cat test.md && test -z \"$OPENAI_API_KEY\" && ! cat '" + sentinel.fileName() +
                "' && ! printf blocked > '" + outside.filePath("blocked") + "'");
            check(first && second && secondOutput.contains("shell-test") && !QFile::exists(outside.filePath("blocked")),
                "installed Codex sandbox failed workspace, credential, or filesystem checks");
            std::cout << "installed Codex sandbox executed Bash, shared only the temporary workspace, and denied outside access\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--live-codex-shell") {
            QTemporaryDir scratch;
            check(scratch.isValid(), "cannot create synthetic Codex scratch");
            const auto cli = QString::fromLocal8Bit(argv[2]);
            st::CodexBridge bridge;
            st::CodexShell shell;
            QEventLoop loop;
            bool executed = false, okay = false;
            bridge.start(cli, scratch.path(), "请实际用 Bash 算 37 乘 29，告诉我终端输出。不要心算。", {},
                [&](QString body, QString error) {
                    okay = error.isEmpty() && executed && body.contains("1073");
                    std::cout << (okay ? "live Codex chose and used the sandboxed Bash executor" :
                        error.isEmpty() ? "live Codex did not use the expected sandbox result" : error.toStdString()) << '\n';
                    QTimer::singleShot(0, &loop, &QEventLoop::quit);
                }, {}, {}, {}, false, {}, {}, {}, {}, [&](QString command, st::CodexShell::Result reply) {
                    shell.run(cli, command, [&, reply](bool success, QString output) {
                        executed |= success && output.contains("1073");
                        reply(success, std::move(output));
                    });
                });
            loop.exec();
            return okay ? 0 : 1;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--live-codex-app") {
            QTemporaryDir scratch;
            check(scratch.isValid(), "cannot create CLI smoke scratch");
            st::CodexBridge bridge;
            QEventLoop loop;
            int toolCalls = 0;
            bool okay = false;
            bridge.start(QString::fromLocal8Bit(argv[2]), scratch.path(), "请帮我打开文本编辑 TextEdit。", {},
                [&](QString body, QString error) {
                    okay = toolCalls == 1 && error.isEmpty() && !body.isEmpty();
                    std::cout << (okay ? "live Codex chose the app launch capability (simulated; no app launched)" :
                        error.isEmpty() ? "live model did not choose the app launch capability" : error.toStdString()) << '\n';
                    QTimer::singleShot(0, &loop, &QEventLoop::quit);
                }, {}, {}, {}, false, [&](QString app, st::CodexBridge::AppResult reply) {
                    if (app.compare("TextEdit", Qt::CaseInsensitive) == 0) ++toolCalls;
                    reply(false); // Exercise tool selection without launching any real app.
                });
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
        for (auto slot : {"store", "offline", "voice", "sensevoice", "screen", "computer", "markdown", "avatar", "motion"}) check(catalog.bound(slot).has_value(), "starter slot unavailable");
        const bp::Package codexPackage{"bestie.builtin-codex-bridge", "1.0.0"};
        check(!catalog.bound("codex") && catalog.inventory().size() == 10 && catalog.discover().size() == 13,
              "fresh setup installed optional connectors or did not offer them for discovery");
        catalog.installOfficial(codexPackage);
        check(!catalog.bound("codex"), "marketplace install unexpectedly activated a connector");
        catalog.setEnabled(codexPackage, true);
        const bp::Package shellPackage{"bestie.builtin-codex-shell", "1.0.0"};
        check(!catalog.bound("shell"), "the shell capability should start disabled");
        catalog.installOfficial(shellPackage);
        catalog.setEnabled(shellPackage, true);
        const auto shellTicket = catalog.bound("shell");
        check(shellTicket.has_value(), "the shell capability did not bind");
        catalog.setEnabled(shellPackage, false);
        catalog.bootstrap();
        check(!catalog.bound("shell") && !runtime.publish(*shellTicket, [] {}), "shell opt-out or revocation did not persist");
        const bp::Package diagPackage{"bestie.builtin-system-diagnostic", "1.0.0"};
        check(!catalog.bound("diagnostic"), "new diagnostic permission should be opt-in");
        catalog.installOfficial(diagPackage);
        catalog.setEnabled(diagPackage, true);
        const auto diagnosticTicket = catalog.bound("diagnostic");
        check(diagnosticTicket.has_value(), "could not enable diagnostics");
        catalog.setEnabled(diagPackage, false);
        catalog.bootstrap();
        check(!catalog.bound("diagnostic") && !runtime.publish(*diagnosticTicket, [] {}), "diagnostics were not revoked");
        const bp::Package avatarPackage{"bestie.builtin-avatar-lan", "1.0.0"};
        const bp::Package motionPackage{"bestie.builtin-avatar-motion", "1.0.0"};
        const auto oldAvatar = catalog.bound("avatar").value();
        const auto oldCodex = catalog.bound("codex").value();
        check(catalog.inventory().size() == 13 && catalog.stopImpact(avatarPackage) == QStringList{"角色动作"},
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
        check(action && !st::parseAvatarAction({{"action", "click"}}) && st::motion(*action, .1).lift != st::motion(*action, .2).lift, "typed rig motion mismatch");
        QString cue = "BESTIE_ACTION: wave\nhello";
        check(st::takeAvatarCue(cue) == st::AvatarAction::greet && cue == "hello", "model action cue was not separated from speech");
        cue = "BESTIE_ACTION: open terminal\nhello";
        check(!st::takeAvatarCue(cue) && cue == "hello", "model cue granted an action outside the allowlist");
        check(st::encodeScreenImage({}).isEmpty(), "null screen must not produce an attachment");
        QImage dense(2560, 1440, QImage::Format_RGB32);
        quint32 seed = 0x03857496;
        for (int y = 0; y < dense.height(); ++y) {
            auto* row = reinterpret_cast<QRgb*>(dense.scanLine(y));
            for (int x = 0; x < dense.width(); ++x) {
                seed = seed * 1664525u + 1013904223u;
                row[x] = 0xff000000u | (seed >> 8);
            }
        }
        const auto jpeg = st::encodeScreenImage(dense);
        const auto decoded = QImage::fromData(jpeg, "JPEG");
        check(!decoded.isNull() && jpeg.size() <= st::screenImageLimit && decoded.width() < dense.width(),
              "a detailed screen should degrade resolution instead of exceeding the cap");
        dense.fill(Qt::white);
        check(QImage::fromData(st::encodeScreenImage(dense), "JPEG").size() == dense.size(),
              "an ordinary screen within the budget lost resolution needlessly");
        const auto rest = st::renderAvatar({});
        check(!rest.isNull() && rest.pixelColor(rest.rect().center()).alpha() > 0 && rest.pixelColor(0, 0).alpha() == 0,
              "3D avatar lost body or transparency");
        const int mid = rest.width() / 2;
        st::Pose opened; opened.earLeft = 1;
        const auto left = st::renderAvatar(opened);
        opened.earLeft = 0; opened.earRight = 1;
        const auto right = st::renderAvatar(opened);
        const QRect leftHalf(0, 0, mid, mid), rightHalf(mid, 0, mid, mid), lower(0, mid, mid * 2, mid);
        check(rest.copy(leftHalf) != left.copy(leftHalf) && rest.copy(rightHalf) == left.copy(rightHalf) &&
              rest.copy(leftHalf) == right.copy(leftHalf) && rest.copy(rightHalf) != right.copy(rightHalf),
              "upper caps must move on independent mirrored hinges");
        check(rest.copy(lower) == left.copy(lower) && rest.copy(lower) == right.copy(lower),
              "opening an ear moved a lower cover");
        st::Pose upstroke, recovery;
        st::flutterEars(upstroke, .18, 1);
        st::flutterEars(recovery, .48, 1);
        check(upstroke.earLeft > recovery.earLeft + .30 && upstroke.earLeft == upstroke.earRight &&
              recovery.earLeft == recovery.earRight && st::renderAvatar(upstroke) != st::renderAvatar(recovery),
              "flutter locked upright or lost synchronization");
        const auto clearBorder = [](const QImage& frame) {
            constexpr int padding = 4;
            if (frame.isNull()) return false;
            for (int y = 0; y < frame.height(); ++y) {
                const auto* pixels = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
                for (int x = 0; x < frame.width(); ++x) {
                    if (x == padding && y >= padding && y < frame.height() - padding) x = frame.width() - padding;
                    if (qAlpha(pixels[x])) return false;
                }
            }
            return true;
        };
        for (const qreal pitch : {-85., -42., 0., 42., 85.}) {
            for (int yaw = -180; yaw < 180; yaw += 30) {
                st::AvatarView view; view.yaw = yaw; view.pitch = pitch;
                st::Pose flap;
                flap.earLeft = flap.earRight = yaw % 60 ? .53 : 1.;
                flap.lift = .16;
                flap.squash = yaw % 60 ? -.16 : .10;
                check(clearBorder(st::renderAvatar(flap, view)), "an ear or its outline reached the raster boundary during orbit");
            }
        }
        const auto folded = st::motion(st::AvatarAction::greet, 1.85);
        check(folded.earLeft == 0 && folded.earRight == 0, "greeting did not fold both ears back");
        st::Pose dim; dim.eyeGlow = 0;
        st::AvatarView rear; rear.yaw = 180;
        check(rest != st::renderAvatar(dim) && st::renderAvatar(dim, rear) == st::renderAvatar({}, rear) && rest != st::renderAvatar({}, rear),
              "emissive eyes ignored activity or leaked through the rotated shell");
        st::AvatarRoam roam;
        roam.position = QPointF(1, 40);
        roam.advance(QRectF(0, 0, 100, 100), 1, .1);
        check(roam.position.x() == 0 && roam.velocity.x() > 0 && !roam.rolling.isIdentity(), "roaming did not roll or rebound at an edge");
        roam.advance(QRectF(0, 0, 100, 100), 1, .1);
        check(roam.position.x() > 0 && roam.position.y() < 40, "roaming did not continue across both axes");

        st::CodexBridge codex;
        auto run = [&](QString prompt, QByteArray approvedImage = {}, st::CodexBridge::ObserveScreen observe = {}, st::CodexBridge::OpenApp open = {}, st::CodexBridge::Diagnose diagnose = {}, st::CodexBridge::Delta delta = {}, st::CodexBridge::OpenUrl openPage = {}, st::CodexBridge::CreateMarkdown markdown = {}, st::CodexBridge::RunShell shell = {}) {
            QEventLoop loop;
            QTimer deadline;
            deadline.setSingleShot(true);
            QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
            bool finished = false;
            QString body, error;
            codex.start(QString::fromLocal8Bit(argv[1]), dir.filePath("codex"), prompt, records,
                [&](QString reply, QString failure) { finished = true; body = reply; error = failure; loop.quit(); }, approvedImage, std::move(delta), std::move(observe), false, std::move(open), std::move(diagnose), std::move(openPage), std::move(markdown), std::move(shell));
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
        int appCalls = 0;
        const st::CodexBridge::OpenApp launch = [&](QString app, st::CodexBridge::AppResult respond) {
            check(app == "TextEdit", "literal name must pass through without a fixed app enum");
            ++appCalls; respond(true);
        };
        const auto [appBody, appError] = run("fixture-app-ok", {}, allow, launch);
        check(appBody == "app opened" && appError.isEmpty() && appCalls == 1 && requests == 1,
              "model-selected app tool did not dispatch separately from screen capture");
        const auto [appDenied, appDenyError] = run("fixture-app-deny", {}, {},
            [](QString, st::CodexBridge::AppResult respond) { respond(false); });
        check(appDenied == "app denied" && appDenyError.isEmpty(), "app denial did not reach model");
        for (const auto* invalid : {"fixture-app-path", "fixture-app-extra", "fixture-app-disabled"}) {
            const auto [result, failure] = run(invalid, {}, {}, QString(invalid).endsWith("disabled") ? st::CodexBridge::OpenApp{} : launch);
            check(result.isEmpty() && failure.contains("未授权") && appCalls == 1, "invalid app request reached the native broker");
        }
        {
            QStringList order;
            QString narrated;
            st::CodexBridge::AppResult stale;
            const st::CodexBridge::OpenApp sequenceLaunch = [&](QString, st::CodexBridge::AppResult reply) {
                order << "open";
                stale = reply;
                reply(true);
            };
            const st::CodexBridge::ObserveScreen sequenceObserve = [&](st::CodexBridge::ScreenResult reply) {
                order << "observe";
                stale(false); // An old completion must not answer the now-active screenshot request.
                reply("synthetic");
            };
            const auto [answer, failure] = run("fixture-sequence-flow", {}, sequenceObserve, sequenceLaunch, {},
                [&](const QString& text) { narrated += text; });
            check(answer == "sequence complete" && failure.isEmpty() && narrated == answer &&
                  order == QStringList{"open", "observe"}, "same-turn tool chain or final-only streaming failed");
            for (const auto* name : {"replay", "rpc-replay", "screen-limit", "quota"}) {
                order.clear();
                const QString mode(name);
                const auto [rejected, reason] = run("fixture-sequence-" + mode, {}, sequenceObserve, sequenceLaunch);
                const bool exhausted = mode == "screen-limit" || mode == "quota";
                const QStringList expected = mode == "quota" ? QStringList{"open", "open", "open", "open"} :
                    mode == "screen-limit" ? QStringList{"open", "observe"} : QStringList{"open"};
                check(rejected.isEmpty() && reason.contains(exhausted ? "上限" : "重复") && order == expected,
                    "tool replay or quota reached the executor");
            }
        }
        for (const auto* invalid : {"file:///tmp/private", "javascript:alert(1)", "data:text/html,hi", "https:///missing-host",
                                    "https://user:password@example.com/", "https://@example.com/", "//example.com/",
                                    "https://example.com/ bad", "https://example.com/\\foo", "https://example.com/%ZZ"}) {
            check(!st::browserNavigationUrl(invalid), "invalid URL reached the browser adapter");
        }
        check(st::browserNavigationUrl("https://example.com/a%20b?k=1#section") && st::browserNavigationUrl("http://localhost:8080/"),
              "legitimate HTTP(S) addresses were rejected");
        int browserCalls = 0;
        QString browserSpoken;
        const st::CodexBridge::OpenUrl openSite = [&](QUrl url, st::CodexBridge::AppResult reply) {
            check(url == QUrl("https://www.bilibili.com/"), "the selected URL did not reach navigation intact");
            ++browserCalls; reply(true);
        };
        const auto [browserBody, browserError] = run("打开浏览器里的哔哩哔哩", {}, {}, {}, {},
            [&](const QString& text) { browserSpoken += text; }, openSite);
        check(browserCalls == 1 && browserError.isEmpty() && browserBody == "好的，这就帮你打开哔哩哔哩。" && browserSpoken == browserBody,
              "a navigation request must dispatch and speak only the Codex response");
        const auto [browserDenied, denyBrowserError] = run("fixture-url-deny", {}, {}, {}, {}, {},
            [](QUrl, st::CodexBridge::AppResult reply) { reply(false); });
        check(denyBrowserError.isEmpty() && browserDenied == "系统没能打开网页。", "system failure was not communicated to Codex");
        for (const auto* invalid : {"fixture-url-bad-scheme", "fixture-url-extra", "fixture-url-disabled", "fixture-url fixture-image"}) {
            const QString request(invalid);
            const auto [answer, failure] = run(request, request.contains("fixture-image") ? QByteArray("synthetic") : QByteArray{}, {}, {}, {}, {},
                request.contains("disabled") ? st::CodexBridge::OpenUrl{} : openSite);
            check(answer.isEmpty() && failure.contains("未授权") && browserCalls == 1, "invalid or disabled browser navigation escaped the broker");
        }
        {
            QTemporaryDir desktop;
            check(desktop.isValid(), "cannot create synthetic desktop");
            for (const auto* name : {"../other.md", "subdir/file.md", "subdir\\file.md", "CON.md", "COM¹.md", "a.md:stream", ".hidden.md", "text.txt"})
                check(!st::validDesktopMarkdown(name, "story"), "unsafe desktop filename accepted");
            check(!st::validDesktopMarkdown("小故事.md", QString(16000, QChar(0x9636))), "UTF-8 quota not enforced");
            int writes = 0;
            const st::CodexBridge::CreateMarkdown create = [&](QString name, QString content, std::function<void(QString)> reply) {
                ++writes;
                reply(st::writeDesktopMarkdown(desktop.path(), name, content));
            };
            QString spoken;
            const auto [created, error] = run("在桌面创建一个md，写一段小故事", {}, {}, {}, {},
                [&](const QString& delta) { spoken += delta; }, {}, create);
            check(writes == 1 && error.isEmpty() && spoken == created && created == "已经在桌面创建小故事.md。", "markdown result not returned to Codex");
            const auto file = desktop.filePath("小故事.md");
            QFile saved(file);
            check(saved.open(QIODevice::ReadOnly) && saved.readAll() == QString("# 小故事\n一颗种子醒了。\n").toUtf8(), "story bytes did not reach file");
            saved.close();
            check(!st::writeDesktopMarkdown(desktop.path(), "小故事.md", "different content").isEmpty(), "existing file was overwritten");
#ifndef Q_OS_WIN
            check(QFile::link(file, desktop.filePath("符号链接.md")), "failed to prepare a synthetic symlink");
            check(!st::writeDesktopMarkdown(desktop.path(), "符号链接.md", "different content").isEmpty(), "existing symlink was overwritten");
            check(QFile::link(desktop.filePath("absent"), desktop.filePath("断链.md")), "failed to prepare a dangling link");
            check(!st::writeDesktopMarkdown(desktop.path(), "断链.md", "different content").isEmpty(), "dangling symlink was overwritten");
#endif
            check(saved.open(QIODevice::ReadOnly) && saved.readAll() == QString("# 小故事\n一颗种子醒了。\n").toUtf8(), "existing story changed");
            check(QDir(desktop.path()).entryList({".bestie-markdown-*"}, QDir::Files | QDir::Hidden).isEmpty(), "temporary file leaked");
            const auto [denied, denyError] = run("fixture-markdown-deny", {}, {}, {}, {}, {}, {},
                [](QString, QString, std::function<void(QString)> reply) { reply("用户取消"); });
            check(denied == "没有创建文件。" && denyError.isEmpty(), "file denial not returned to Codex");
            for (const auto* invalid : {"fixture-markdown-bad-name", "fixture-markdown-disabled", "fixture-markdown fixture-image"}) {
                const QString text(invalid);
                const auto [answer, failure] = run(text, text.contains("fixture-image") ? QByteArray("synthetic") : QByteArray{}, {}, {}, {}, {}, {},
                    text.contains("disabled") ? st::CodexBridge::CreateMarkdown{} : create);
                check(answer.isEmpty() && failure.contains("未授权") && writes == 1, "invalid markdown request reached the file writer");
            }
        }
        {
            int commands = 0;
            const st::CodexBridge::RunShell execute = [&](QString command, st::CodexShell::Result reply) {
                check(command == "printf synthetic-output", "shell command modified at the bridge");
                ++commands; reply(true, "synthetic-output");
            };
            const auto [body, error] = run("fixture-shell", {}, {}, {}, {}, {}, {}, {}, execute);
            check(body == "终端任务已完成。" && error.isEmpty() && commands == 1, "shell result did not reach Codex");
            for (const auto* mode : {"fixture-shell-disabled", "fixture-shell-extra"}) {
                const auto [rejected, failure] = run(mode, {}, {}, {}, {}, {}, {}, {},
                    QString(mode).endsWith("disabled") ? st::CodexBridge::RunShell{} : execute);
                check(rejected.isEmpty() && failure.contains("未授权") && commands == 1, "invalid shell call reached executor");
            }
        }
        int diagnostics = 0;
        const st::CodexBridge::Diagnose diagnose = [&](st::Diagnostic kind, std::function<void(QString)> respond) {
            check(kind == st::Diagnostic::disk, "unknown diagnostic reached the broker");
            ++diagnostics; respond("synthetic disk result");
        };
        const auto [diagBody, diagError] = run("fixture-diag", {}, {}, {}, diagnose);
        check(diagBody == "diag ok" && diagError.isEmpty() && diagnostics == 1, "typed diagnostic did not return a bounded result");
        for (const auto* invalid : {"fixture-diag-disabled", "fixture-diag-invalid", "fixture-diag-extra"}) {
            const auto [result, failure] = run(invalid, {}, {}, {}, QString(invalid).endsWith("disabled") ? st::CodexBridge::Diagnose{} : diagnose);
            check(result.isEmpty() && failure.contains("未授权") && diagnostics == 1, "disallowed diagnostic reached the broker");
        }
        check(!st::validDesktopAppQuery("https://example.invalid") && !st::validDesktopAppQuery("TextEdit; other") &&
              !st::validDesktopAppQuery("../TextEdit") && st::validDesktopAppQuery("Sublime Text") && st::validDesktopAppQuery("com.apple.TextEdit"),
              "app query accepted non-name input or rejected ordinary names");
#ifdef Q_OS_MACOS
        QString appLookupError;
        const auto textEdit = st::resolveDesktopApp("com.apple.TextEdit", appLookupError);
        check(textEdit && textEdit->bundleId == "com.apple.TextEdit" && appLookupError.isEmpty(), "native installed-app lookup did not find TextEdit by ID");
        const auto byName = st::resolveDesktopApp("TextEdit", appLookupError);
        check(byName && byName->bundlePath == textEdit->bundlePath, "native installed-app lookup did not find TextEdit by name");
        check(!st::resolveDesktopApp("/System/Applications/TextEdit.app", appLookupError) && !appLookupError.isEmpty(), "path bypassed resolver");
#endif
        st::CodexBridge::ScreenResult late;
        const auto [repeatBody, repeatError] = run("fixture-screen-repeat", {}, [&](st::CodexBridge::ScreenResult respond) { late = std::move(respond); });
        check(repeatBody.isEmpty() && repeatError.contains("未授权") && bool(late), "an overlapping screen call escaped the serial gate");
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
