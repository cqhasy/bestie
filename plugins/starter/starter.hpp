#pragma once

#include <QJsonObject>
#include <bestie/plugin/runtime.hpp>
#include <QImage>
#include <QJsonArray>
#include <QObject>
#include <QString>
#include <QList>
#include <QPointF>
#include <QQuaternion>
#include <QRectF>
#include <QUrl>

class QPainter;

namespace bestie::starter {

// Exact bindings are checked before a runtime ticket is issued. Imported
// archives never provide native code to this compiled-in catalog.
class Catalog {
public:
    Catalog(plugin::Registry&, plugin::Runtime&);
    struct PluginInfo {
        plugin::InstalledPackage installed;
        QString name, group, description;
        std::vector<plugin::Binding> bindings;
        bool builtin{}, running{}, registered{true};
    };
    void bootstrap();
    [[nodiscard]] std::vector<PluginInfo> inventory() const;
    [[nodiscard]] std::vector<PluginInfo> discover() const;
    void installOfficial(const plugin::Package&);
    [[nodiscard]] QStringList stopImpact(const plugin::Package&) const;
    void setEnabled(const plugin::Package&, bool enabled);
    plugin::Package importArchive(std::span<const std::byte>);
    bool uninstallArchive(const plugin::Package&);
    [[nodiscard]] std::optional<plugin::Runtime::Ticket> bound(std::string_view slot) const;
private:
    plugin::Registry& registry_;
    plugin::Runtime& runtime_;
};

class JsonStore {
public:
    explicit JsonStore(QString file);
    [[nodiscard]] QJsonArray read() const;
    void append(const QString& input, const QString& reply) const;
private:
    QString file_;
};

struct DesktopApp { QString label, bundlePath, bundleId; };
bool validDesktopAppQuery(const QString& query);
std::optional<DesktopApp> resolveDesktopApp(const QString& query, QString& error);
bool nativeAppLaunchAvailable();
void launchDesktopApp(const DesktopApp& app, std::function<void(bool)> completed);
std::optional<QUrl> browserNavigationUrl(const QString& input);
// True means the system accepted the dispatch, not that the page loaded.
bool openDesktopWebPage(const QUrl& url);

inline constexpr qsizetype desktopMarkdownLimit = 16 * 1024;
bool validDesktopMarkdown(const QString& name, const QString& content);
QString desktopMarkdownDirectory();
// Empty on success, otherwise a user-facing reason. The directory is chosen by the host, not the model.
QString writeDesktopMarkdown(const QString& directory, const QString& name, const QString& content);

enum class Diagnostic { system, disk };
std::optional<Diagnostic> desktopDiagnostic(const QString& id);
QString desktopDiagnosticName(Diagnostic kind);
QString runDesktopDiagnostic(Diagnostic kind);

bool validShellCommand(const QString& command);
bool codexShellAvailable();
class CodexShell : public QObject {
public:
    using Result = std::function<void(bool, QString)>;
    explicit CodexShell(QObject* parent = nullptr);
    ~CodexShell() override;
    void run(const QString& executable, const QString& command, Result result);
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class CodexBridge : public QObject {
public:
    using Reply = std::function<void(QString, QString)>; // body, error
    using Delta = std::function<void(const QString&)>; // confirmed reply text, in order
    using ScreenResult = std::function<void(QByteArray)>; // approved JPEG, or empty for denial/unavailable
    using ObserveScreen = std::function<void(ScreenResult)>;
    using AppResult = std::function<void(bool)>;
    using OpenApp = std::function<void(QString, AppResult)>;
    using OpenUrl = std::function<void(QUrl, AppResult)>;
    using CreateMarkdown = std::function<void(QString, QString, std::function<void(QString)>)>; // filename, content, result error
    using RunShell = std::function<void(QString, CodexShell::Result)>;
    using Diagnose = std::function<void(Diagnostic, std::function<void(QString)>)>;
    explicit CodexBridge(QObject* parent = nullptr);
    ~CodexBridge() override;
    void start(QString executable, QString scratch, QString input, QJsonArray recent, Reply finish, QByteArray approvedImage = {}, Delta delta = {},
               ObserveScreen observeScreen = {}, bool voiceInput = false, OpenApp openApp = {}, Diagnose diagnose = {}, OpenUrl openUrl = {}, CreateMarkdown createMarkdown = {}, RunShell runShell = {});
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class LocalModel : public QObject {
public:
    using Reply = CodexBridge::Reply;
    explicit LocalModel(QObject* parent = nullptr);
    ~LocalModel() override;
    void start(QString executable, QString model, QString scratch, QString input, QJsonArray recent, Reply reply, CodexBridge::Delta delta = {}, bool voiceInput = false);
    void stop();
    void shutdown();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class VoiceStudio : public QObject {
public:
    using Status = std::function<void(QString, bool)>; // status, audible
    explicit VoiceStudio(QObject* parent = nullptr);
    ~VoiceStudio() override;
    using Voices = std::function<void(QJsonArray, QString)>;
    void list(Voices);
    void begin(QString profile, Status status);
    bool enqueue(QString clause); // true once accepted into the TTS queue
    void end(); // No more clauses; drain the remaining PCM.
    [[nodiscard]] bool hasPendingAudio() const;
    void speak(const QString& body, const QString& profile, Status status);
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class Dictation : public QObject {
public:
    using Result = std::function<void(QString text, QString error)>;
    explicit Dictation(QObject* parent = nullptr);
    ~Dictation() override;
    enum class Phase { listening, speech, transcribing };
    using Capture = std::function<void(QString text, QString error, bool recoverable)>;
    using Models = std::function<void(QJsonArray, QString)>;
    void listModels(Models);
    static bool speechDetectionAvailable();
    static QString preferredModel(const QJsonArray& models);
    using LocalDecode = std::function<void(QByteArray pcm, Result)>;
    void listen(Capture result, std::function<void()> permissionDenied, std::function<void(Phase)> phase,
                QString model, LocalDecode local = {});
    void recognizePcm(QByteArray pcm16kMono, Result result, QString model = {});
    // Diagnostic: inject synthesized PCM on the same endpoint and socket path, without mic access.
    void simulateTurn(QByteArray pcm16kMono, Capture result, std::function<void(Phase)> phase, LocalDecode local = {});
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Independent ASR adapter, backed only by the fixed executable beside Bestie.
// The caller keeps the worker warm between turns and stops it on scope teardown.
class SenseVoice : public QObject {
public:
    explicit SenseVoice(QString modelDir, QObject* parent = nullptr);
    ~SenseVoice() override;
    [[nodiscard]] bool workerAvailable() const;
    [[nodiscard]] bool modelPresent() const;
    void decode(QByteArray pcm, Dictation::Result);
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class SpeechTurn {
public:
    using Submit = std::function<bool(QString)>;
    void append(const QString& delta, const Submit& submit);
    void finish(const Submit& submit);
    [[nodiscard]] bool committed() const { return committed_; }
    [[nodiscard]] bool mayFallback(bool hasLocalModel, bool hasScreenAttachment) const {
        return hasLocalModel && !hasScreenAttachment && !committed_;
    }
    [[nodiscard]] const QString& spokenPrefix() const { return spokenPrefix_; }
private:
    QString pending_, spokenPrefix_;
    qsizetype acceptedLength_{};
    bool firstLine_ = true, committed_ = false;
    void drain(bool final, const Submit& submit);
};
QStringList speechClauses(QString text);

struct Pose {
    qreal yaw{}, pitch{}, roll{}, lift{}, squash{};
    qreal lookX{}, lookY{}, blinkLeft{}, blinkRight{}, earLeft{}, earRight{};
    qreal eyeGlow{.72};
};
enum class AvatarAction { neutral, touch, greet, think, speaking };
Pose motion(AvatarAction action, qreal seconds);
void flutterEars(Pose& pose, qreal seconds, qreal spread);
std::optional<AvatarAction> parseAvatarAction(const QJsonObject& command);
std::optional<AvatarAction> takeAvatarCue(QString& body);
struct AvatarView {
    qreal yaw{}, pitch{};
    QQuaternion rolling;
};
inline constexpr qreal avatarBallRadius = 80;
inline constexpr int avatarCanvasSize = 384;
QImage renderAvatar(const Pose& pose, const AvatarView& view = {}, QPointF* bodyCenter = nullptr);
void drawAvatar(QPainter& painter, const Pose& pose, const AvatarView& view = {});
struct AvatarRoam {
    QPointF position;
    QPointF velocity{-66, -37};
    QQuaternion rolling;
    void advance(const QRectF& limits, qreal scale, qreal seconds);
};
enum class SystemPermission { microphone, screen };
bool openPrivacySettings(SystemPermission permission);
struct ScreenCapture {
    QImage image;
    QString error;
};
using CancelScreenSelection = std::function<void()>;
CancelScreenSelection captureMacForeground(std::function<bool()> active, std::function<void(ScreenCapture)> completed);
CancelScreenSelection selectMacScreen(std::function<bool()> active, std::function<void(ScreenCapture)> completed);
struct DisplayCapture {
    QString label;
    // Start only after the user selects this display. A false guard cancels
    // work between asynchronous platform steps; completion is on the UI thread.
    std::function<void(std::function<bool()>, std::function<void(ScreenCapture)>)> capture;
};
QList<DisplayCapture> screenDisplays();
inline constexpr qsizetype screenImageLimit = 512 * 1024;
QByteArray encodeScreenImage(const QImage&);

} // namespace bestie::starter
