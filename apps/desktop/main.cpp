#include "starter.hpp"
#include "pet_window.hpp"
#include "pet_window_hit.hpp"
#include "pet_interaction.hpp"
#include "plugin_page.hpp"
#include "settings_style.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QCloseEvent>
#ifdef BESTIE_DESKTOP_SURFACE_TEST
#include <QMouseEvent>
#include <QAbstractButton>
#include <QTemporaryDir>
#include <QAbstractItemView>
#include <QProcess>
#include <iostream>
#endif
#include <QMenu>
#include <QSystemTrayIcon>
#include <QStackedWidget>
#include <QStyleHints>
#include <QListWidget>
#include <QPixmap>
#include <QPointer>
#include <QWidget>
#include <QApplication>
#include <QScrollArea>
#include <QComboBox>
#include <QFileInfo>
#include <QSettings>
#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QAbstractButton>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <set>
#include <utility>

namespace st = bestie::starter;
namespace bp = bestie::plugin;
using Call = st::PetInteraction::Call;

namespace {
class Desktop : public QWidget {
public:
    Desktop(bp::Runtime& runtime, st::Catalog& catalog, const QString& base)
        : runtime_(runtime), catalog_(catalog), base_(base), store_(base + "/records.json"),
          senseVoice_(base + "/models/sensevoice-small-int8") {
        setObjectName("chatWindow");
        setWindowTitle("对话历史 · Bestie"); resize(550, 400);
        auto* chat = new QVBoxLayout(this);
        chat->setContentsMargins(18, 16, 18, 16);
        auto* heading = new QHBoxLayout;
        auto* title = new QLabel("对话历史");
        auto font = title->font(); font.setPointSize(17); font.setBold(true); title->setFont(font);
        heading->addWidget(title); heading->addStretch();
        auto* settingsButton = new QPushButton("设置…"); settingsButton->setObjectName("chatSettings"); heading->addWidget(settingsButton);
        connect(settingsButton, &QPushButton::clicked, this, [this] { openSettings(0); });
        chat->addLayout(heading);

        preferences_.setObjectName("settingsWindow");
        preferences_.setWindowTitle("设置 · Bestie");
        preferences_.setMinimumSize(680, 460); preferences_.resize(870, 610);
        auto* preferenceLayout = new QHBoxLayout(&preferences_);
        preferenceLayout->setContentsMargins(0, 0, 0, 0); preferenceLayout->setSpacing(0);
        auto* rail = new QWidget; rail->setObjectName("settingsRail"); rail->setAttribute(Qt::WA_StyledBackground);
        rail->setFixedWidth(152);
        auto* navigation = new QVBoxLayout(rail); navigation->setContentsMargins(12, 23, 12, 16); navigation->setSpacing(9);
        navigation->addWidget(desktopStyle::label("设置", "brand"));
        navigation->addSpacing(6);
        settingsNav_ = new QListWidget; settingsNav_->setObjectName("settingsNavigation");
        settingsNav_->setAccessibleName("设置分类");
        settingsNav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        settingsNav_->addItems({"通用", "插件市场", "语音", "隐私"});
        navigation->addWidget(settingsNav_, 1);
        preferenceLayout->addWidget(rail);
        tabs_ = new QStackedWidget; tabs_->setObjectName("settingsPages"); preferenceLayout->addWidget(tabs_, 1);
        connect(settingsNav_, &QListWidget::currentRowChanged, this, [this](int index) {
            if (index < 0) return;
            tabs_->setCurrentIndex(index);
            if (index == 1) plugins_->reload();
        });
        QVBoxLayout *generalLayout{}, *voiceLayout{}, *privacyLayout{};
        auto* general = desktopStyle::page("generalSettings", "通用", "管理桌面上的 Bestie 和它的回复来源。", generalLayout);
        auto* generalRows = desktopStyle::group(*generalLayout);
        auto* showRole = new QPushButton("显示角色"); showRole->setObjectName("showDesktopRole");
        connect(showRole, &QPushButton::clicked, this, [this] { showPet(); });
        desktopStyle::row(*generalRows, "桌面角色", desktopStyle::label("拖动移动，按住 Shift 拖动可旋转视角。", "muted"), showRole);
        auto* browse = new QPushButton("浏览回复插件");
        connect(browse, &QPushButton::clicked, this, [this] { openSettings(1); plugins_->browse("回复"); });
        auto* local = new QPushButton("切回本机"); local->setObjectName("useLocalReply");
        connect(local, &QPushButton::clicked, this, [this] { setReplySource(false); });
        auto* replyControls = new QWidget;
        auto* replyActions = new QHBoxLayout(replyControls); replyActions->setContentsMargins(0, 0, 0, 0); replyActions->setSpacing(6);
        replyActions->addWidget(local); replyActions->addWidget(browse);
        generalState_ = desktopStyle::label({}, "muted");
        desktopStyle::row(*generalRows, "回复来源", generalState_, replyControls);
        generalLayout->addStretch(); tabs_->addWidget(general);
        plugins_ = new PluginPage(catalog_); tabs_->addWidget(plugins_);
        plugins_->configurationChanged = [this] { updateBindings(); };
        plugins_->configurePlugin = [this](const auto& key) { configureReplyPlugin(key); };
        tabs_->addWidget(desktopStyle::page("voiceSettings", "语音", "调整通话使用的声音、听写和麦克风。", voiceLayout));
        auto* audioRows = desktopStyle::group(*voiceLayout);
        voiceLayout->addStretch();
        tabs_->addWidget(desktopStyle::page("privacySettings", "隐私", "决定 Bestie 可以使用哪些上下文，以及数据发送到哪里。", privacyLayout));
        auto* privacyRows = desktopStyle::group(*privacyLayout);
        settingsNav_->setCurrentRow(0);
        desktopStyle::apply(preferences_);
        connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, &preferences_, [this] {
            QTimer::singleShot(0, &preferences_, [this] { desktopStyle::apply(preferences_); desktopStyle::apply(*this); });
        });
        auto detectedCli = QStandardPaths::findExecutable("codex");
#ifdef Q_OS_MACOS
        if (detectedCli.isEmpty()) {
            for (const auto& root : {QString("/Applications"), QDir::homePath() + "/Applications"}) {
                const auto path = root + "/ChatGPT.app/Contents/Resources/codex-cli/CodexCLI.app/Contents/MacOS/codex";
                if (QFileInfo(path).isExecutable()) { detectedCli = path; break; }
            }
        }
#endif
        cliExecutable_ = settings_.value("codexExecutable", detectedCli).toString();
        externalReply_ = settings_.value("replySource").toString() == "codex" && catalog_.bound("codex").has_value();
        auto* voiceControls = new QWidget;
        auto* voiceRow = new QHBoxLayout(voiceControls); voiceRow->setContentsMargins(0, 0, 0, 0); voiceRow->setSpacing(6);
        profile_ = desktopStyle::choice("voiceProfile", "朗读音色", 154);
        profile_->addItem("不朗读", QString()); profile_->setFixedWidth(154); voiceRow->addWidget(profile_);
        auto* refresh = new QPushButton("刷新"); voiceRow->addWidget(refresh);
        auto* preview = new QPushButton("试听"); voiceRow->addWidget(preview);
        voiceState_ = desktopStyle::label("等待连接本机 VoiceStudio", "muted");
        desktopStyle::row(*audioRows, "朗读音色", voiceState_, voiceControls);
        asrModel_ = desktopStyle::choice("dictationModel", "听写模型", 202);
        asrModel_->setFixedWidth(202); asrModel_->addItem("自动选择", QString());
        asrState_ = desktopStyle::label("正在查询本机听写模型…", "muted");
        desktopStyle::row(*audioRows, "听写模型", asrState_, asrModel_);
        connect(asrModel_, &QComboBox::currentIndexChanged, this, [this] {
            if (voiceSession_) stopTurn();
            settings_.setValue("dictationModel", asrModel_->currentData().toString());
            updateAsrStatus();
        });
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        auto* microphoneSettings = new QPushButton("系统设置…");
        microphoneSettings->setAccessibleName("打开麦克风隐私设置");
        desktopStyle::row(*audioRows, "麦克风", desktopStyle::label("原始录音留在本机。", "muted"), microphoneSettings);
        connect(microphoneSettings, &QPushButton::clicked, this, [this] {
            openPermissionSettings(st::SystemPermission::microphone, &preferences_);
        });
#endif
        connect(refresh, &QPushButton::clicked, this, [this] { refreshVoices(); refreshDictation(); });
        connect(profile_, &QComboBox::currentIndexChanged, this, [this] {
            if (voiceSession_) stopTurn();
            settings_.setValue("voiceId", profileId());
        });
        connect(preview, &QPushButton::clicked, this, [this] {
            if (!busy_ && !recording_) playText("你好，我是岚。很高兴见到你。", serial_);
        });
        history_ = desktopStyle::toggle("允许外部回复使用对话片段");
        desktopStyle::row(*privacyRows, "外部回复可引用历史", desktopStyle::label("历史保存在本机；开启后，外部回复插件可使用最多 3 轮对话片段。", "muted"), history_);
        localFallback_ = desktopStyle::toggle("允许回退到本机");
        localFallback_->setObjectName("allowLocalFallback");
        localFallback_->setChecked(settings_.value("allowLocalFallback", false).toBool());
        desktopStyle::row(*privacyRows, "允许回退到本机", desktopStyle::label("仅在外部回复尚未产生内容、也未执行操作时回退。", "muted"), localFallback_);
        connect(localFallback_, &QCheckBox::toggled, this, [this](bool enabled) { settings_.setValue("allowLocalFallback", enabled); });
#if defined(Q_OS_MACOS) || defined(BESTIE_DESKTOP_SURFACE_TEST)
        automaticScreen_ = desktopStyle::toggle("允许请求时直接看屏");
        automaticScreen_->setObjectName("automaticScreenObservation");
        automaticScreen_->setChecked(settings_.value("automaticScreenObservation", false).toBool());
        desktopStyle::row(*privacyRows, "请求时直接看屏", desktopStyle::label(
            "仅在你明确要求时抓取一帧交给模型，不保存。关闭后，先预览并逐次确认。", "muted"), automaticScreen_);
        connect(automaticScreen_, &QCheckBox::toggled, this, [this](bool enabled) {
            settings_.setValue("automaticScreenObservation", enabled);
            if (!enabled && pendingCapability_ == "screen") declineCapability();
        });
#endif
        privacyLayout->addStretch();
        desktopStyle::apply(*this);
        transcript_ = new QPlainTextEdit; transcript_->setReadOnly(true); transcript_->setMaximumBlockCount(300); chat->addWidget(transcript_, 1);
        auto* actions = new QHBoxLayout; chat->addLayout(actions);
        auto* more = new QPushButton("更多…"); actions->addWidget(more); actions->addStretch();
        auto* tools = desktopStyle::actionMenu(more);
        tools->addAction("朗读上条", this, [this] { if (!busy_) speakLast(serial_); });
        tools->addAction("看屏幕 · 本机预览", this, [this] { previewScreen(); });
#ifdef Q_OS_MACOS
        tools->addAction("打开屏幕录制设置…", this, [this] { openPermissionSettings(st::SystemPermission::screen, this); });
#endif
        tools->addSeparator();
        tools->addAction("退出 Bestie", qApp, &QCoreApplication::quit);
        more->setMenu(tools);
        source_ = new QLabel("回复来源：—"); chat->addWidget(source_);
        status_ = new QLabel("就绪 · 本机记录"); status_->setObjectName("chatStatus"); status_->setWordWrap(true); chat->addWidget(status_);
        if (catalog_.bound("store")) {
            try {
                for (const auto& item : store_.read()) {
                    const auto pair = item.toObject();
                    transcript_->appendPlainText("你：" + pair.value("input").toString());
                    last_ = pair.value("reply").toString();
                    transcript_->appendPlainText("Bestie：" + last_);
                }
            } catch (const std::exception& e) { status_->setText(QString::fromUtf8(e.what())); }
        } else status_->setText("未绑定受支持的本地存储插件");
        interaction_ = std::make_unique<st::PetInteraction>(st::PetInteraction::Intents{
            [this] { startCall(); }, [this] { cancelTurn(true); resumeVoiceWhenReady(serial_); },
            [this](QString text) { return sendTurn({}, {}, {}, std::move(text)); },
            [this](QRect anchor) { auto* menu = makeMenu(false); desktopStyle::popupMenu(*menu, anchor); },
            [this](bool on) { setFlutter(on); },
            [this](st::PetInteraction::Recovery recovery) {
                if (recovery != st::PetInteraction::Recovery::replySource) return;
                openSettings(1);
                if (onlyLocal() && catalog_.bound("offline")) plugins_->openPlugin({"bestie.builtin-local-llama", "1.0.0"});
                else plugins_->browse("回复");
            },
#ifdef Q_OS_MACOS
            macPreviousApplication
#else
            {}
#endif
        });
        pet_.touched = [this] { if (!busy_ && !playing_ && !voiceSession_) animate(st::AvatarAction::touch); };
        pet_.anchorChanged = [this](QRect shape, qreal centerX, bool hit) {
            interaction_->setAnchor(shape, centerX, hit);
            pet_.setRoamPaused(interaction_->presenting());
        };
        pet_.hidden = [this] {
            interaction_->closeSurfaces();
            if (voiceSession_ || capabilityDecline_) stopTurn();
        };
        pet_.openMenu = [this](const QPoint& at) { makeMenu(false)->popup(at); };
        pet_.moved = [this](const QPoint& point) { settings_.setValue("petPosition", point); };
        if (QSystemTrayIcon::isSystemTrayAvailable()) {
            tray_ = new QSystemTrayIcon(makeTrayIcon(), this);
            tray_->setToolTip("Bestie · 岚");
            tray_->setContextMenu(makeMenu(true));
            connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    if (!pet_.isVisible() && catalog_.bound("avatar")) showPet();
                    else if (catalog_.bound("interaction")) interaction_->showComposer();
                    else openSettings(1);
                }
            });
            tray_->show();
        }
        connect(&preferences_, &QDialog::finished, this, [this] {
            if (!tray_ && !pet_.isVisible() && !isVisible() && catalog_.bound("interaction")) interaction_->showComposer();
        });
        updateBindings();
    }
    void startDesktop() {
        started_ = true;
        if (catalog_.bound("avatar") && (!settings_.value("petHidden").toBool() || !tray_)) showPet(false);
        else if (!tray_) openSettings(1);
    }
#ifdef BESTIE_DESKTOP_SURFACE_TEST
    void testPermissionOffer(st::SystemPermission permission) { offerPermissionSettings(permission); }
    void testScreenConsent(st::CodexBridge::ScreenResult reply) {
        externalReply_ = true;
        approved_ = busy_ = true;
        requestScreen(serial_, *catalog_.bound("screen"), *catalog_.bound("codex"), std::move(reply));
    }
    void testCancel() { stopTurn(); }
    void testManualLocalPreview() { externalReply_ = false; previewScreen(); }
    void testRefreshBindings() { updateBindings(); }
    void testStartCall() { startCall(); }
    bool testApproveCallReplySource() { return approveTextProvider(true); }
    void testSetLocalFiles(const QString& exe, const QString& weights) { setLocalFiles(exe, weights); }
    void testHover(QRect anchor, qreal centerX) { interaction_->setAnchor(anchor, centerX, true); }
    void testVoiceChoices() {
        const QSignalBlocker voice(profile_), listen(asrModel_);
        profile_->clear(); profile_->addItems({"不朗读", "示例音色 A", "示例音色 B", "示例音色 C"});
        profile_->setCurrentIndex(1); voiceState_->setText("使用本机 VoiceStudio 播放");
        asrModel_->clear(); asrModel_->addItems({"自动选择", "SenseVoiceSmall", "Whisper Tiny"});
        asrModel_->setEnabled(true); asrState_->setText("当前使用 SenseVoiceSmall");
    }
    void testCallState() { voiceSession_ = true; interaction_->setCall(Call::listening, false); }
    void testReply() { interaction_->showReply(QString(140, QChar(0x597D)), "回复来源：测试"); }
    void testLateReply() { interaction_->deliverReply("合成回复", "回复来源：测试"); }
    void testAppConsent(st::CodexBridge::AppResult reply, QString app = "Calculator") {
        externalReply_ = true;
        approved_ = busy_ = true;
        requestAppLaunch(serial_, *catalog_.bound("computer"), *catalog_.bound("codex"), app, std::move(reply));
    }
    void testDiagnosticConsent(std::function<void(QString)> reply) {
        externalReply_ = true;
        approved_ = busy_ = true;
        requestDiagnostic(serial_, *catalog_.bound("diagnostic"), *catalog_.bound("codex"), st::Diagnostic::disk, std::move(reply));
    }
    void testBrowserNavigation(const bp::Runtime::Ticket& capability, QUrl url, st::CodexBridge::AppResult reply) {
        externalReply_ = true;
        approved_ = busy_ = true;
        requestBrowserNavigation(serial_, capability, *catalog_.bound("codex"), std::move(url), std::move(reply));
    }
    void testMarkdownConsent(const bp::Runtime::Ticket& capability, QString name, std::function<void(QString)> reply) {
        externalReply_ = true;
        approved_ = busy_ = true;
        requestDesktopMarkdown(serial_, capability, *catalog_.bound("codex"), std::move(name), "# 合成标题\n合成故事。\n", std::move(reply));
    }
    QUrl syntheticOpenedUrl;
    int syntheticAppLaunches{};
    bool delaySyntheticLaunch{};
    std::function<void()> pendingSyntheticLaunch;
    int syntheticCaptures{};
    bool delaySyntheticCapture{};
    QString syntheticCaptureError;
    std::function<void()> pendingSyntheticCapture;
#endif
    ~Desktop() override {
        stopTurn();
        static_cast<void>(runtime_.shutdown());
    }
private:
    void closeEvent(QCloseEvent* event) override {
        if (!tray_ && !pet_.isVisible() && !preferences_.isVisible() && !catalog_.bound("interaction")) openSettings(1);
        QWidget::closeEvent(event);
    }
    static QIcon makeTrayIcon() {
        QPixmap icon(36, 36); icon.setDevicePixelRatio(2); icon.fill(Qt::transparent);
        QPainter painter(&icon); painter.setRenderHint(QPainter::Antialiasing);
#ifdef Q_OS_MACOS
        const QColor ink(Qt::black);
#else
        const QColor ink = QGuiApplication::palette().color(QPalette::WindowText);
#endif
        painter.setPen(QPen(ink, 1.35, Qt::SolidLine, Qt::RoundCap)); painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QRectF(2.5, 2.5, 13, 13));
        painter.drawLine(QPointF(7, 7.5), QPointF(7, 8.2)); painter.drawLine(QPointF(11, 7.5), QPointF(11, 8.2));
        QPainterPath seam; seam.moveTo(3, 10.1); seam.quadTo(9, 8.8, 15, 10.1); painter.drawPath(seam);
        QIcon result(icon);
#ifdef Q_OS_MACOS
        result.setIsMask(true);
#endif
        return result;
    }
    void openHistory() { showNormal(); raise(); activateWindow(); transcript_->setFocus(); }
    void openSettings(int tab) {
        if (tab == 1) plugins_->reload();
        if (tab == 2) refreshDictation();
        desktopStyle::apply(preferences_);
        settingsNav_->setCurrentRow(tab);
        preferences_.showNormal(); preferences_.raise(); preferences_.activateWindow();
    }
    void syncFlutter() {
        const bool supported = catalog_.bound("avatar").has_value() && catalog_.bound("motion").has_value();
        interaction_->setFlutter(supported, supported && pet_.earsOpen());
    }
    void setFlutter(bool on) {
        if (const auto ticket = catalog_.bound("motion")) runtime_.publish(*ticket, [this, on] {
            if (on && pet_.roaming()) pet_.setRoaming(false);
            pet_.setEarsOpen(on);
        });
        syncFlutter();
    }
    QMenu* makeMenu(bool persistent) {
        auto* menu = persistent ? new QMenu(this) : desktopStyle::actionMenu(this);
        menu->setObjectName("bestieActionMenu");
        if (!persistent) menu->setAttribute(Qt::WA_DeleteOnClose);
        auto* call = menu->addAction("通话", this, [this] { startCall(); });
        auto* type = menu->addAction("打字", this, [this] { interaction_->showComposer(); });
        auto* mute = menu->addAction("静音", this, [this] { toggleCallMute(); });
        auto* interrupt = menu->addAction("打断并继续听", this, [this] { interruptCall(); });
        auto* hangUp = menu->addAction("挂断", this, [this] { stopTurn(); });
        auto* stop = menu->addAction("停止回复", this, [this] { cancelTurn(true); interaction_->showFeedback("已停止"); });
        auto* recent = menu->addAction("最近回复", this, [this] { interaction_->showReply(last_, lastSource_); });
        auto* history = menu->addAction("对话历史…", this, [this] { openHistory(); });
        const auto conversationState = [this, call, type, mute, interrupt, hangUp, stop, recent, history] {
            const bool available = catalog_.bound("interaction").has_value();
            call->setVisible(available && !voiceSession_); type->setVisible(available);
            mute->setVisible(available && voiceSession_); mute->setText(voiceMuted_ ? "取消静音" : "静音");
            interrupt->setVisible(available && voiceSession_ && !voiceMuted_ && (busy_ || voice_.hasPendingAudio()));
            hangUp->setVisible(available && voiceSession_);
            recent->setVisible(available && !last_.isEmpty()); history->setVisible(available);
            stop->setVisible(available && !voiceSession_ && (busy_ || playing_));
        };
        conversationState();
        connect(menu, &QMenu::aboutToShow, this, conversationState);
        menu->addSeparator();
        auto* ears = menu->addAction("扇动耳片");
        ears->setCheckable(true);
        connect(ears, &QAction::triggered, this, &Desktop::setFlutter);
        auto* roaming = menu->addAction("屏幕漫游");
        roaming->setCheckable(true);
        connect(roaming, &QAction::triggered, this, [this](bool on) {
            if (const auto ticket = catalog_.bound("motion")) runtime_.publish(*ticket, [this, on] {
                if (on) pet_.setEarsOpen(false);
                pet_.setRoaming(on);
            });
            syncFlutter();
        });
        auto* resetView = menu->addAction("回到正面", &pet_, &PetWindow::resetView);
        auto* recoverMotion = menu->addAction("管理角色动作…", this, [this] {
            openSettings(1);
            plugins_->openPlugin({"bestie.builtin-avatar-motion", "1.0.0"});
        });
        const auto roleState = [this, ears, roaming, resetView, recoverMotion] {
            const bool visible = pet_.isVisible() && catalog_.bound("avatar").has_value();
            const bool animated = visible && catalog_.bound("motion").has_value();
            ears->setVisible(animated);
            ears->setChecked(pet_.earsOpen());
            roaming->setVisible(animated);
            roaming->setChecked(pet_.roaming());
            resetView->setVisible(visible);
            recoverMotion->setVisible(visible && !animated);
        };
        roleState();
        connect(menu, &QMenu::aboutToShow, this, roleState);
        menu->addSeparator();
        menu->addAction("设置…", this, [this] { openSettings(0); });
        menu->addAction("插件…", this, [this] { openSettings(1); });
        auto* visibility = menu->addAction("隐藏角色", this, [this] {
            if (!catalog_.bound("avatar")) { openSettings(1); return; }
            if (pet_.isVisible() && tray_) { pet_.hide(); settings_.setValue("petHidden", true); }
            else showPet();
        });
        const auto visibilityState = [this, visibility] {
            const bool available = catalog_.bound("avatar").has_value();
            visibility->setText(!available ? "管理外观插件…" : pet_.isVisible() ? "隐藏角色" : "显示角色");
            visibility->setEnabled(!available || !pet_.isVisible() || tray_);
        };
        visibilityState();
        connect(menu, &QMenu::aboutToShow, this, visibilityState);
        menu->addAction("退出 Bestie", qApp, &QCoreApplication::quit);
        return menu;
    }
    void showPet(bool persist = true) {
        if (!catalog_.bound("avatar")) { openSettings(1); return; }
        const auto saved = settings_.value("petPosition").toPoint();
        bool valid = settings_.contains("petPosition") && std::ranges::any_of(QGuiApplication::screens(), [this, saved](QScreen* screen) {
            return screen->availableGeometry().contains(QRect(saved, pet_.size()));
        });
        if (valid) pet_.move(saved);
        else if (const auto* screen = QGuiApplication::primaryScreen()) {
            const auto area = screen->availableGeometry();
            pet_.move(area.right() - pet_.width() - 24, area.bottom() - pet_.height() - 18);
        }
        pet_.show(); pet_.raise();
        if (persist) settings_.setValue("petHidden", false);
    }
    void updateBindings() {
        const bool avatar = catalog_.bound("avatar").has_value();
        const bool ui = catalog_.bound("interaction").has_value();
        if (externalReply_ && !catalog_.bound("codex")) setReplySource(false);
        updateReplySettings();
        interaction_->setEnabled(ui);
        armCleanup("interaction", [this] {
            interaction_->setEnabled(false);
            if (voiceSession_ || busy_ || capabilityDecline_) cancelTurn(false, false);
            hide();
        });
        pet_.setAvailable(avatar, catalog_.bound("motion").has_value());
        syncFlutter();
        armCleanup("motion", [this] {
            pet_.stopMotion();
            interaction_->setFlutter(false, false);
            for (auto* popup : findChildren<QMenu*>("bestieActionMenu")) if (popup->isVisible()) popup->hide();
        });
        if (!avatar) pet_.hide();
        else if (started_ && !pet_.isVisible() && !settings_.value("petHidden").toBool()) showPet(false);
        const bool voice = catalog_.bound("voice").has_value();
        if (!voice) voiceState_->setText("VoiceStudio 插件已停用");
        armCleanup("codex", [this] { codex_.stop(); shell_.stop(); cancelUi("codex"); approved_ = false; });
        armCleanup("voice", [this] {
            voice_.stop(); playing_ = false;
            if (voiceSession_) cancelTurn(false, false);
            if (!busy_ && !voiceSession_) {
                // Cleanup runs while the registry is retiring a binding. Do not reacquire it.
                pet_.setAction(st::AvatarAction::neutral); status_->setText("VoiceStudio 插件已停用");
            }
        });
        armCleanup("sensevoice", [this] {
            if (usingSenseVoice_ && voiceSession_) cancelTurn(false, false);
            else senseVoice_.stop();
        });
        armCleanup("offline", [this] { localModel_.shutdown(); cancelUi("offline"); });
        armCleanup("screen", [this] {
            if (pendingCapability_ == "screen") declineCapability();
        });
        armCleanup("computer", [this] {
            if (pendingCapability_ == "computer") declineCapability();
        });
        armCleanup("shell", [this] {
            shell_.stop();
            if (pendingCapability_ == "shell") declineCapability();
        });
        armCleanup("markdown", [this] {
            if (pendingCapability_ == "markdown") declineCapability();
        });
        armCleanup("diagnostic", [this] {
            if (pendingCapability_ == "diagnostic") declineCapability();
        });
        if (!voice) asrModels_ = {};
        updateAsrChoices();
        if (voice) { refreshVoices(); refreshDictation(); }
    }
    void cancelUi(std::string_view source) {
        if (turnSlot_ != source) return;
        ++serial_; busy_ = false; turnSlot_ = {}; dismissCapability(); voice_.stop(); playing_ = false; pet_.setAction(st::AvatarAction::neutral);
        endVoiceSession(); status_->setText("回复插件已停用");
    }
    void requestAppLaunch(quint64 id, bp::Runtime::Ticket computer, bp::Runtime::Ticket codex,
                          QString query, st::CodexBridge::AppResult reply) {
        const auto allowed = [this, id, computer, codex] {
            return id == serial_ && busy_ && !onlyLocal() && approved_ &&
                   runtime_.publish(computer, [] {}) && runtime_.publish(codex, [] {});
        };
        if (!allowed() || capabilityDecline_ || !st::validDesktopAppQuery(query)) { reply(false); return; }
        QString error;
#ifdef BESTIE_DESKTOP_SURFACE_TEST
        const std::optional<st::DesktopApp> app = st::DesktopApp{query, "/Applications/Synthetic.app", "test.synthetic"};
#else
        const auto app = st::resolveDesktopApp(query, error);
#endif
        if (!app) { status_->setText(error); reply(false); return; }
        pendingCapability_ = "computer";
        capabilityDecline_ = [reply] { reply(false); };
        const auto operation = ++capabilityOperation_;
        const auto name = app->label;
        status_->setText("正在打开" + name + "…");
        QTimer::singleShot(8000, this, [this, operation] {
            if (operation != capabilityOperation_) return;
            status_->setText("系统未及时返回打开结果"); declineCapability();
        });
        const auto completed = [self = QPointer<Desktop>(this), allowed, operation, reply, name](bool launched) {
            if (!self || self->capabilityOperation_ != operation || !allowed()) return;
            self->dismissCapability();
            self->status_->setText(launched ? "已打开" + name : "系统未能打开" + name);
            reply(launched);
        };
#ifdef BESTIE_DESKTOP_SURFACE_TEST
        ++syntheticAppLaunches;
        if (delaySyntheticLaunch) pendingSyntheticLaunch = [completed] { completed(true); };
        else completed(true);
#else
        st::launchDesktopApp(*app, completed);
#endif
    }
    void requestBrowserNavigation(quint64 id, bp::Runtime::Ticket capability, bp::Runtime::Ticket codex,
                                  QUrl target, st::CodexBridge::AppResult reply) {
        if (id != serial_ || !busy_ || onlyLocal() || !approved_ || capabilityDecline_ ||
            !runtime_.publish(codex, [] {})) { reply(false); return; }
        bool opened = false;
        if (!runtime_.publish(capability, [&] {
#ifdef BESTIE_DESKTOP_SURFACE_TEST
            if (st::browserNavigationUrl(target.toString(QUrl::FullyEncoded))) {
                syntheticOpenedUrl = target;
                opened = true;
            }
#else
            opened = st::openDesktopWebPage(target);
#endif
        })) { reply(false); return; }
        status_->setText(opened ? "系统已接收打开网页请求" : "系统未能打开网页");
        reply(opened);
    }
    void requestShell(quint64 id, bp::Runtime::Ticket capability, bp::Runtime::Ticket codex,
                      QString command, st::CodexShell::Result reply) {
        const auto active = [this, id, capability, codex] {
            return id == serial_ && busy_ && !onlyLocal() && approved_ &&
                   runtime_.publish(capability, [] {}) && runtime_.publish(codex, [] {});
        };
        if (!active() || capabilityDecline_ || !st::validShellCommand(command)) { reply(false, "终端能力未授权"); return; }
        pendingCapability_ = "shell";
        capabilityDecline_ = [reply] { reply(false, "终端能力已撤销"); };
        const auto op = ++capabilityOperation_;
        status_->setText("正在临时工作区运行 Bash…");
        shell_.run(cliExecutable_, command, [this, active, op, reply](bool success, QString text) {
            if (capabilityOperation_ != op || !active()) return;
            dismissCapability();
            status_->setText(success ? "终端命令已完成" : "终端命令未成功");
            reply(success, std::move(text));
        });
    }
    void requestDesktopMarkdown(quint64 id, bp::Runtime::Ticket capability, bp::Runtime::Ticket codex,
                                QString name, QString content, std::function<void(QString)> reply) {
        const auto active = [this, id, codex] {
            return id == serial_ && busy_ && !onlyLocal() && approved_ && runtime_.publish(codex, [] {});
        };
        if (!active() || !runtime_.publish(capability, [] {}) || capabilityDecline_ || !st::validDesktopMarkdown(name, content)) {
            reply("未获准创建桌面文件"); return;
        }
#ifdef BESTIE_DESKTOP_SURFACE_TEST
        const QString directory = base_;
#else
        const auto directory = st::desktopMarkdownDirectory();
#endif
        if (directory.isEmpty() || !QFileInfo(directory).isDir()) { reply("系统桌面目录不可用"); return; }
        pendingCapability_ = "markdown";
        capabilityDecline_ = [reply] { reply("已取消新建文件或权限已撤销"); };
        const auto op = ++capabilityOperation_;
        auto* dialog = new QDialog(this);
        dialog->setObjectName("desktopMarkdownConsent");
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle("确认新建桌面文件");
        dialog->resize(520, 350);
        auto* layout = new QVBoxLayout(dialog);
        auto* label = new QLabel("将新建以下文件，不覆盖同名文件：\n" + QDir(directory).filePath(name), dialog);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        layout->addWidget(label);
        auto* preview = new QPlainTextEdit(dialog);
        preview->setReadOnly(true);
        preview->setPlainText(content);
        layout->addWidget(preview);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, dialog);
        auto* create = buttons->addButton("创建文件", QDialogButtonBox::AcceptRole);
        create->setObjectName("confirmDesktopMarkdown");
        create->setAutoDefault(false);
        buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
        connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        layout->addWidget(buttons);
        capabilityDialog_ = dialog;
        connect(dialog, &QDialog::finished, this, [this, dialog, op, active, capability, directory, name, content, reply](int result) {
            if (capabilityOperation_ != op || capabilityDialog_ != dialog) return;
            capabilityDialog_.clear();
            if (result != QDialog::Accepted || !active()) { declineCapability(); return; }
            QString error;
            if (!runtime_.publish(capability, [&] { error = st::writeDesktopMarkdown(directory, name, content); })) {
                declineCapability(); return;
            }
            dismissCapability();
            status_->setText(error.isEmpty() ? "已创建桌面文件 · " + name : error);
            reply(std::move(error));
        });
        QTimer::singleShot(55000, this, [this, op] { if (capabilityOperation_ == op) declineCapability(); });
        status_->setText("等待确认新建桌面文件…");
        dialog->open();
    }
    void requestDiagnostic(quint64 id, bp::Runtime::Ticket diagnostic, bp::Runtime::Ticket codex,
                           st::Diagnostic kind, std::function<void(QString)> reply) {
        const auto allowed = [this, id, diagnostic, codex] {
            return id == serial_ && busy_ && !onlyLocal() && approved_ &&
                   runtime_.publish(diagnostic, [] {}) && runtime_.publish(codex, [] {});
        };
        if (!allowed() || capabilityDecline_) { reply({}); return; }
        pendingCapability_ = "diagnostic";
        capabilityDecline_ = [reply] { reply({}); };
        const auto op = ++capabilityOperation_;
        auto* confirm = new QMessageBox(QMessageBox::Question, "确认本机诊断",
            "读取「" + st::desktopDiagnosticName(kind) + "」并把这项结果交给本轮 Codex 提供商？不运行终端命令。",
            QMessageBox::Yes | QMessageBox::No, this);
        confirm->setObjectName("diagnosticConsent");
        confirm->setAttribute(Qt::WA_DeleteOnClose);
        confirm->setDefaultButton(QMessageBox::No);
        capabilityDialog_ = confirm;
        connect(confirm, &QDialog::finished, this, [this, confirm, allowed, reply, kind, op](int code) {
            if (capabilityDialog_ != confirm || capabilityOperation_ != op) return;
            capabilityDialog_.clear();
            if (code != QMessageBox::Yes || !allowed()) { declineCapability(); return; }
#ifdef BESTIE_DESKTOP_SURFACE_TEST
            QString result = "合成诊断结果";
#else
            auto result = st::runDesktopDiagnostic(kind);
#endif
            dismissCapability();
            reply(std::move(result));
        });
        confirm->open(); confirm->raise(); confirm->activateWindow();
    }
    bool onlyLocal() const { return !externalReply_; }
    void updateReplySettings() {
        generalState_->setText(externalReply_ ? "正在使用外部回复插件，提供商可能在远端。"
                              : localReady() ? "使用本机模型，回复在设备上完成。" : "尚未配置回复模型。可从插件详情打开配置。");
        if (auto* b = preferences_.findChild<QPushButton*>("useLocalReply")) b->setVisible(externalReply_);
    }
    void setReplySource(bool external) {
        if (external && !catalog_.bound("codex")) return;
        stopTurn(); approved_ = false;
        externalReply_ = external;
        settings_.setValue("replySource", external ? "codex" : "local");
        updateReplySettings();
    }
    void configureReplyPlugin(const bp::Package& package) {
        if (package.id == "bestie.builtin-local-llama" && catalog_.bound("offline")) {
            QMenu choices;
            auto* pick = choices.addAction("选取本机模型文件…");
#ifdef Q_OS_MACOS
            auto* reuse = choices.addAction("使用已有阿角语音模型…");
#endif
            const auto chosen = choices.exec(QCursor::pos());
#ifdef Q_OS_MACOS
            if (chosen == reuse) {
                const auto bundle = QFileDialog::getExistingDirectory(&preferences_, "选择已有的阿角语音应用", "/Applications",
                    QFileDialog::ShowDirsOnly | QFileDialog::DontUseNativeDialog);
                if (!bundle.isEmpty()) setLocalFiles(bundle + "/Contents/Helpers/llama-server", bundle + "/Contents/Resources/runtime/Qwen3-0.6B-Q8_0.gguf");
                return;
            }
#endif
            if (chosen != pick) return;
            const auto executable = QFileDialog::getOpenFileName(&preferences_, "选择本机推理程序（llama-server）", localExe());
            if (executable.isEmpty()) return;
            const auto weights = QFileDialog::getOpenFileName(&preferences_, "选择模型文件", localWeights(), "GGUF (*.gguf)");
            if (!weights.isEmpty()) setLocalFiles(executable, weights);
            return;
        }
        if (package.id != "bestie.builtin-codex-bridge" || !catalog_.bound("codex")) return;
        QDialog dialog(&preferences_);
        dialog.setWindowTitle("Codex 连接器"); dialog.setMinimumWidth(440);
        auto* layout = new QVBoxLayout(&dialog);
        layout->addWidget(desktopStyle::label("选择本机 CLI。把它设为回复来源后，首次发送内容前仍会询问数据去向。", "muted"));
        auto* row = new QHBoxLayout;
        auto* cli = new QLineEdit(cliExecutable_); cli->setAccessibleName("Codex CLI 路径");
        auto* choose = new QPushButton("浏览…"); row->addWidget(cli, 1); row->addWidget(choose); layout->addLayout(row);
        connect(choose, &QPushButton::clicked, &dialog, [&] {
            const auto path = QFileDialog::getOpenFileName(&dialog, "选择可信的 Codex CLI", cli->text());
            if (!path.isEmpty()) cli->setText(path);
        });
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
        auto* use = buttons->addButton("设为回复来源", QDialogButtonBox::AcceptRole);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(use, &QPushButton::clicked, &dialog, [&] {
            const QFileInfo executable(cli->text().trimmed());
            if (!executable.isFile() || !executable.isExecutable()) { QMessageBox::warning(&dialog, "无法使用该文件", "请选择可执行的 Codex CLI。"); return; }
            dialog.accept();
        });
        layout->addWidget(buttons);
        if (dialog.exec() == QDialog::Accepted && catalog_.bound("codex")) {
            cliExecutable_ = cli->text().trimmed(); settings_.setValue("codexExecutable", cliExecutable_);
            setReplySource(true);
        }
    }
    QString localExe() const { return settings_.value("localExecutable", QStandardPaths::findExecutable("llama-server")).toString(); }
    QString localWeights() const { return settings_.value("localWeights").toString(); }
    void setLocalFiles(const QString& exe, const QString& weights) {
        if (!QFileInfo(exe).isFile() || !QFileInfo(exe).isExecutable() || !QFileInfo(weights).isFile()) {
            QMessageBox::warning(&preferences_, "无法使用本机模型", "找不到可执行的 llama-server 或 GGUF 模型文件。"); return;
        }
        stopTurn(); localModel_.shutdown(); settings_.setValue("localExecutable", exe); settings_.setValue("localWeights", weights);
        setReplySource(false);
    }
    QString profileId() const { return profile_->currentData().toString(); }
    void refreshVoices() {
        const auto ticket = catalog_.bound("voice");
        if (!ticket) return;
        voice_.list([this, t = *ticket](QJsonArray items, QString error) {
            if (!runtime_.publish(t, [] {})) return;
            if (!error.isEmpty()) { voiceState_->setText(error); return; }
            const auto saved = settings_.value("voiceId").toString();
            const QSignalBlocker blocker(profile_);
            profile_->clear(); profile_->addItem("不朗读", QString());
            for (const auto& entry : items) {
                const auto voice = entry.toObject();
                const auto id = voice.value("id").toString(voice.value("voice_id").toString());
                const auto name = voice.value("name").toString();
                if (voice.value("type") != "profile" || id.isEmpty() || name.isEmpty()) continue;
                profile_->addItem(name.left(120), id);
            }
            const auto found = profile_->findData(saved);
            profile_->setCurrentIndex(found >= 0 ? found : (!settings_.contains("voiceId") && profile_->count() > 1 ? 1 : 0));
            voiceState_->setText(profile_->count() > 1 ? "已连接 VoiceStudio · 可试听音色" : "VoiceStudio 没有已保存音色");
        });
    }
    static constexpr auto senseId = "sensevoice-small-int8";
    bool senseReady() const {
        return catalog_.bound("sensevoice").has_value() && senseVoice_.workerAvailable() && senseVoice_.modelPresent();
    }
    QString asrBlockedReason() const {
        if (!st::Dictation::speechDetectionAvailable())
            return "当前版本缺少本机人声检测，无法开启语音对话。请退出后打开包含人声检测的 Bestie。";
        if (senseReady() || catalog_.bound("voice")) return {};
        if (catalog_.bound("sensevoice")) return senseVoice_.workerAvailable()
            ? QString("SenseVoiceSmall 模型未就绪，请在语音设置检查安装说明。")
            : QString("SenseVoiceSmall 解码器未就绪，请检查此构建是否包含解码器。");
        return "没有启用听写插件，请在插件设置启用 SenseVoiceSmall 或 VoiceStudio。";
    }
    QString dictationModel() const {
        const auto pinned = asrModel_->currentData().toString();
        if (!pinned.isEmpty()) return pinned;
        if (senseReady()) return senseId;
        return catalog_.bound("voice") ? st::Dictation::preferredModel(asrModels_) : QString{};
    }
    QString dictationLabel(const QString& id) const {
        if (id == senseId) return "SenseVoiceSmall · 独立本机插件";
        for (const auto& entry : asrModels_) {
            const auto model = entry.toObject();
            if (model.value("id") == id) return model.value("label").toString(id).left(80);
        }
        return id == "sherpa-whisper-tiny" ? QString("Whisper Tiny") : id;
    }
    void updateAsrStatus() {
        const auto active = dictationModel();
        QString text = active.isEmpty() ? QString("当前没有可用的听写插件。") : "当前使用 " + (active == senseId ? QString("SenseVoiceSmall") : dictationLabel(active));
        const auto blocked = asrBlockedReason();
        if (!blocked.isEmpty()) text = blocked;
        else if (catalog_.bound("sensevoice") && !senseReady()) {
            text += senseVoice_.workerAvailable() ? "。SenseVoiceSmall 模型尚未安装。见项目的本机听写安装说明。" : "。此构建未包含 SenseVoice 解码器。";
        }
        asrState_->setText(text);
    }
    void updateAsrChoices() {
        const QSignalBlocker blocker(asrModel_);
        const auto saved = settings_.value("dictationModel").toString();
        while (asrModel_->count() > 1) asrModel_->removeItem(1);
        if (senseReady()) asrModel_->addItem("SenseVoiceSmall", senseId);
        if (catalog_.bound("voice")) {
            for (const auto& entry : asrModels_) {
                const auto model = entry.toObject();
                const auto id = model.value("id").toString();
                if (model.value("installed").toBool()) asrModel_->addItem(dictationLabel(id), id);
            }
        }
        asrModel_->setCurrentIndex(qMax(0, asrModel_->findData(saved)));
        asrModel_->setEnabled(asrBlockedReason().isEmpty());
        updateAsrStatus();
    }
    void refreshDictation() {
        updateAsrChoices();
        const auto ticket = catalog_.bound("voice");
        if (!ticket) return;
        dictation_.listModels([this, ticket = *ticket](QJsonArray models, QString error) {
            if (!runtime_.publish(ticket, [] {})) return;
            if (error.isEmpty()) asrModels_ = std::move(models);
            updateAsrChoices();
        });
    }
    void armCleanup(std::string_view slot, std::function<void()> undo) {
        if (const auto ticket = catalog_.bound(slot); ticket && !armed_.contains(std::string(slot))) {
            const std::string key(slot);
            if (runtime_.acquire(*ticket, [] {}, [this, key, undo = std::move(undo)] {
                undo(); armed_.erase(key); return true;
            })) armed_.insert(key);
        }
    }
    void animate(st::AvatarAction action) {
        if (const auto t = catalog_.bound("motion")) runtime_.publish(*t, [&] { pet_.setAction(action); });
    }
    void endVoiceSession() {
        voiceSession_ = false; recording_ = false; retryVoice_ = 0; dictation_.stop();
        if (usingSenseVoice_) senseVoice_.stop();
        usingSenseVoice_ = false;
        voiceAsr_.clear();
        voiceMuted_ = false; ++listenEpoch_;
        interaction_->setCall(Call::disconnected, false);
    }
    bool localReady() const {
        return catalog_.bound("offline") && QFileInfo(localExe()).isExecutable() && QFileInfo(localWeights()).isFile();
    }
    bool approveTextProvider(bool callStart = false) {
        using Recovery = st::PetInteraction::Recovery;
        const auto report = [this, callStart](const QString& message, Recovery recovery = Recovery::none) {
            status_->setText(message);
            if (callStart) interaction_->showCallError(message, recovery);
            else interaction_->showFeedback(message, recovery);
            return false;
        };
        if (onlyLocal()) {
            if (localReady()) return true;
            return report(catalog_.bound("offline") ? "还没配置本机回复模型。" : "本机回复插件未启用。", Recovery::replySource);
        }
        if (!catalog_.bound("codex")) {
            if (localFallback_->isChecked() && localReady()) return true;
            return report("当前回复插件未启用。", Recovery::replySource);
        }
        if (!approved_) {
            QString notice = "本轮文字（包括语音转成的文字）和你勾选的本地历史会交给 CLI 配置的提供商，可能是远程服务。麦克风原始音频仅由选中的本机听写插件处理，不交给 Codex。";
            if (st::codexShellAvailable() && catalog_.bound("shell")) notice += "\n已启用沙箱 Bash：命令在本轮临时工作区运行，不能联网或访问真实桌面，输出交给 Codex。";
            if (catalog_.bound("computer")) notice += "\nCodex 可按你的明确要求打开应用或网址；这不授权它读取网页或操作账户。";
            if (automaticScreenAllowed()) notice += "\n已启用自动看屏：你明确要求时，当前窗口的一张画面也会交给该提供商，不再逐次确认。";
            if (QMessageBox::question(this, "连接 Codex", notice + "\n继续？") != QMessageBox::Yes)
                return report("已取消连接回复服务。");
            approved_ = true; settings_.setValue("codexExecutable", cliExecutable_);
        }
        return true;
    }
    void startCall() {
        if (voiceSession_ || !catalog_.bound("interaction")) return;
        const auto blocked = asrBlockedReason();
        if (!blocked.isEmpty()) {
            status_->setText(blocked); asrState_->setText(blocked);
            openSettings(st::Dictation::speechDetectionAvailable() && !catalog_.bound("sensevoice") ? 1 : 2);
            return;
        }
        if (!catalog_.bound("voice") || profileId().isEmpty()) {
            const QString message = "通话需要 VoiceStudio 和已选音色；也可以先打字。";
            status_->setText(message);
            openSettings(2); voiceState_->setText(message);
            return;
        }
        const auto ticket = catalog_.bound("interaction");
        const bool hadVisiblePet = pet_.isVisible();
        const auto before = serial_;
        if (!approveTextProvider(true) || before != serial_ || (hadVisiblePet && !pet_.isVisible()) || !ticket || !runtime_.publish(*ticket, [] {})) return;
        cancelTurn(false);
        voiceSession_ = true;
        voiceAsr_ = dictationModel(); usingSenseVoice_ = voiceAsr_ == senseId;
        interaction_->setCall(Call::connecting, false);
        listenForTurn(serial_);
    }
    void pauseCapture() {
        ++listenEpoch_; recording_ = false; dictation_.stop();
        if (usingSenseVoice_) senseVoice_.stop();
    }
    void toggleCallMute() {
        if (!voiceSession_) return;
        voiceMuted_ = !voiceMuted_;
        if (voiceMuted_) pauseCapture();
        interaction_->setCall(playing_ ? Call::speaking : busy_ || voice_.hasPendingAudio() ? Call::replying : Call::connecting, voiceMuted_);
        resumeVoiceWhenReady(serial_);
    }
    void interruptCall() {
        if (!voiceSession_ || voiceMuted_) return;
        cancelTurn(true);
        resumeVoiceWhenReady(serial_);
    }
    void resumeVoiceWhenReady(quint64 id, int delay = 0) {
        if (!voiceSession_ || voiceMuted_ || id != serial_ || busy_ || voice_.hasPendingAudio() || recording_) return;
        QTimer::singleShot(delay, this, [this, id] {
            if (id == serial_ && voiceSession_ && !voiceMuted_ && !busy_ && !voice_.hasPendingAudio() && !recording_) listenForTurn(id);
        });
    }
    void listenForTurn(quint64 id) {
        if (id != serial_ || !voiceSession_ || voiceMuted_ || recording_) return;
        const auto ticket = catalog_.bound(usingSenseVoice_ ? "sensevoice" : "voice");
        if (!ticket || voiceAsr_.isEmpty()) {
            endVoiceSession();
            const QString message = "没有可用的本机听写模型，请检查语音设置。";
            status_->setText(message); interaction_->showCallError(message);
            return;
        }
        recording_ = true;
        const auto epoch = ++listenEpoch_;
        interaction_->setCall(Call::connecting, false);
        status_->setText("正在准备麦克风…");
        const auto model = voiceAsr_;
        st::Dictation::LocalDecode local;
        if (usingSenseVoice_) local = [this, ticket = *ticket](QByteArray audio, st::Dictation::Result done) {
            if (!runtime_.publish(ticket, [] {})) return;
            senseVoice_.decode(std::move(audio), std::move(done));
        };
        dictation_.listen([this, id, epoch, ticket = *ticket](QString text, QString error, bool recoverable) {
            if (id != serial_ || epoch != listenEpoch_ || !voiceSession_ || voiceMuted_ || !runtime_.publish(ticket, [] {})) return;
            recording_ = false;
            if (!error.isEmpty()) {
                if (recoverable && retryVoice_++ < 2) {
                    status_->setText(error + " · 正在恢复监听");
                    resumeVoiceWhenReady(id, retryVoice_ == 1 ? 200 : 500);
                } else {
                    endVoiceSession(); status_->setText(error);
                    interaction_->showCallError(error);
                }
                return;
            }
            retryVoice_ = 0;
            if (text.trimmed().isEmpty()) resumeVoiceWhenReady(id);
            else sendTurn({}, {}, std::move(text));
        }, [this, id] {
            if (id == serial_) offerPermissionSettings(st::SystemPermission::microphone);
        }, [this, id, epoch, label = dictationLabel(model)](st::Dictation::Phase phase) {
            if (id != serial_ || epoch != listenEpoch_ || !voiceSession_ || voiceMuted_) return;
            using enum st::Dictation::Phase;
            interaction_->setCall(phase == listening ? Call::listening : phase == speech ? Call::hearing : Call::transcribing, false);
            if (phase == listening) status_->setText("正在听 · " + label + " · 说完自动发送");
            else if (phase == speech) status_->setText("正在听你说话…");
            else status_->setText("正在识别 · " + label + "…");
        }, model, std::move(local));
    }
    void cancelTurn(bool keepCall, bool resetPose = true) {
        ++serial_; busy_ = false; playing_ = false; turnSlot_ = {}; codex_.stop(); shell_.stop(); dismissCapability(); localModel_.stop(); voice_.stop();
        if (keepCall && voiceSession_) pauseCapture(); else endVoiceSession();
        if (resetPose) animate(st::AvatarAction::neutral);
        status_->setText("已停止");
    }
    void stopTurn() { cancelTurn(false); }
    bool sendTurn(QByteArray approvedImage = {}, QString visualQuestion = {}, QString spoken = {}, QString typed = {}) {
        const bool visual = !approvedImage.isEmpty();
        const bool fromVoice = !spoken.isEmpty();
        const auto text = visual ? visualQuestion.trimmed() : fromVoice ? spoken.trimmed() : typed.trimmed();
        if (text.isEmpty()) return false;
        if (!visual && !fromVoice && !catalog_.bound("interaction")) return false;
        if (!visual && !fromVoice && (text == "/打招呼" || text == "/挥手") && catalog_.bound("motion")) {
            if (const auto action = st::parseAvatarAction({{"action", "greet"}})) animate(*action);
            status_->setText("动作来源：本机角色动作插件"); interaction_->showFeedback(status_->text()); return true;
        }
        if (visual && onlyLocal()) { status_->setText("仅本机模式不会发送截图"); return false; }
        const auto codex = catalog_.bound("codex");
        const auto offline = catalog_.bound("offline");
        const bool canUseLocal = localReady();
        if (visual && !codex) { status_->setText("未绑定 Codex"); return false; }
        const auto beforeApproval = serial_;
        const auto uiTicket = !visual && !fromVoice ? catalog_.bound("interaction") : std::nullopt;
        if (!visual && (!approveTextProvider() || beforeApproval != serial_ ||
                        (!fromVoice && (!uiTicket || !runtime_.publish(*uiTicket, [] {}))))) {
            if (fromVoice && serial_ == beforeApproval) endVoiceSession();
            return false;
        }
        if (!fromVoice) cancelTurn(true);
        else { ++serial_; voice_.stop(); playing_ = false; }
        const auto id = serial_;
        busy_ = true;
        if (voiceSession_) interaction_->setCall(Call::replying, voiceMuted_);
        transcript_->appendPlainText((visual ? QString("你（一次性屏幕观察）：") : QString("你：")) + text);
        animate(st::AvatarAction::think);
        QJsonArray memory;
        if (!visual && catalog_.bound("store")) {
            try { memory = store_.read(); } catch (const std::exception&) { /* damaged data left intact */ }
        }
        auto speech = std::make_shared<st::SpeechTurn>();
        auto capabilityRequested = std::make_shared<bool>(false);
        const auto voiceTicket = catalog_.bound("voice");
        const auto profile = profileId();
        if (voiceTicket && !profile.isEmpty())
            voice_.begin(profile, voiceStatus(id, *voiceTicket));
        const auto submit = [this, id, voiceTicket](QString clause) {
            return id == serial_ && voiceTicket && runtime_.publish(*voiceTicket, [] {}) && voice_.enqueue(std::move(clause));
        };
        const auto feed = [this, id, speech, submit](const bp::Runtime::Ticket& ticket, const QString& delta, const QString& source) {
            if (id != serial_ || !runtime_.publish(ticket, [] {})) return;
            source_->setText("回复来源：" + source);
            speech->append(delta, submit);
        };
        auto finish = [this, id, text, visual, fromVoice, capabilityRequested, speech, submit](QString answer, QString error, QString source) {
            if (id != serial_) return;
            busy_ = false; turnSlot_ = {}; shell_.stop(); dismissCapability();
            const auto resume = qScopeGuard([this, id] { resumeVoiceWhenReady(id); });
            if (!playing_) animate(st::AvatarAction::neutral);
            if (!error.isEmpty()) {
                // Drain already accepted sentences; never synthesize an unfinished tail.
                voice_.end();
                if (speech->committed()) {
                    transcript_->appendPlainText("Bestie（回复中断）：" + speech->spokenPrefix().trimmed());
                    source_->setText("回复来源：" + source + "（中断）");
                    status_->setText(source + " 回复中断，未从头重播 · " + error);
                } else status_->setText(error);
                if (!fromVoice) interaction_->showFeedback(status_->text());
                return;
            }
            speech->finish(submit); voice_.end();
            if (const auto cue = st::takeAvatarCue(answer); cue && !playing_) animate(*cue);
            if (answer.isEmpty()) { status_->setText("没有收到可显示的正文"); if (!fromVoice) interaction_->showFeedback(status_->text()); return; }
            last_ = answer; transcript_->appendPlainText("Bestie：" + answer);
            lastSource_ = "回复来源：" + source; source_->setText(lastSource_);
            if (!fromVoice) interaction_->deliverReply(answer, source_->text());
            if (!speech->committed() && profileId().isEmpty()) status_->setText("回复完成");
            if (!visual && !*capabilityRequested) {
                if (const auto store = catalog_.bound("store")) {
                    try { runtime_.publish(*store, [&] { store_.append(text, answer); }); }
                    catch (const std::exception& e) { status_->setText(QString::fromUtf8(e.what())); }
                }
            }
        };
        const auto useLocal = [this, id, text, memory, offline, feed, finish, fromVoice](QString source) {
            if (id != serial_ || !offline || !runtime_.publish(*offline, [] {})) return;
            turnSlot_ = "offline";
            status_->setText("正在等待" + source + "回复…");
            localModel_.start(localExe(), localWeights(), base_ + "/local-model", text, memory,
                [this, id, t = *offline, source, finish](QString body, QString error) {
                    if (id == serial_ && runtime_.publish(t, [] {})) finish(body, error, source);
                }, [t = *offline, source, feed](const QString& delta) { feed(t, delta, source); }, fromVoice);
        };
        if (onlyLocal()) { useLocal("仅本机"); return true; }
        if (!codex) { useLocal("本地备用"); return true; } // Provider approval already checked opt-in and availability.
        turnSlot_ = "codex";
        const QString codexSource = "Codex · CLI 配置提供商";
        status_->setText("等待 " + codexSource + "…");
        st::CodexBridge::ObserveScreen observe;
        if (!visual) if (const auto screen = catalog_.bound("screen")) {
            observe = [this, id, t = *screen, c = *codex, capabilityRequested](st::CodexBridge::ScreenResult reply) {
                *capabilityRequested = true;
                requestScreen(id, t, c, std::move(reply));
            };
        }
        st::CodexBridge::OpenApp openApp;
        if (!visual && st::nativeAppLaunchAvailable()) if (const auto computer = catalog_.bound("computer")) {
            openApp = [this, id, t = *computer, c = *codex, capabilityRequested](QString query, st::CodexBridge::AppResult reply) {
                *capabilityRequested = true;
                requestAppLaunch(id, t, c, std::move(query), std::move(reply));
            };
        }
        st::CodexBridge::OpenUrl openUrl;
        if (!visual) if (const auto computer = catalog_.bound("computer")) {
            openUrl = [this, id, t = *computer, c = *codex, capabilityRequested](QUrl url, st::CodexBridge::AppResult reply) {
                *capabilityRequested = true;
                requestBrowserNavigation(id, t, c, std::move(url), std::move(reply));
            };
        }
        st::CodexBridge::Diagnose diagnose;
        if (!visual) if (const auto diagnostic = catalog_.bound("diagnostic")) {
            diagnose = [this, id, t = *diagnostic, c = *codex, capabilityRequested](st::Diagnostic kind, std::function<void(QString)> reply) {
                *capabilityRequested = true;
                requestDiagnostic(id, t, c, kind, std::move(reply));
            };
        }
        st::CodexBridge::CreateMarkdown createMarkdown;
        if (!visual) if (const auto markdown = catalog_.bound("markdown")) {
            createMarkdown = [this, id, t = *markdown, c = *codex, capabilityRequested]
                (QString name, QString content, std::function<void(QString)> reply) {
                *capabilityRequested = true;
                requestDesktopMarkdown(id, t, c, std::move(name), std::move(content), std::move(reply));
            };
        }
        st::CodexBridge::RunShell runShell;
        if (!visual && st::codexShellAvailable()) if (const auto shell = catalog_.bound("shell")) {
            runShell = [this, id, t = *shell, c = *codex, capabilityRequested](QString command, st::CodexShell::Result reply) {
                *capabilityRequested = true;
                requestShell(id, t, c, std::move(command), std::move(reply));
            };
        }
        codex_.start(cliExecutable_, base_ + "/codex-scratch", text, history_->isChecked() ? memory : QJsonArray{},
            [this, id, t = *codex, visual, canUseLocal, useLocal, finish, speech, codexSource, capabilityRequested](QString answer, QString error) {
                if (id != serial_ || !runtime_.publish(t, [] {})) return;
                if (!error.isEmpty() && speech->mayFallback(canUseLocal && localFallback_->isChecked(), visual || *capabilityRequested)) {
                    *speech = {}; // Discard the unsent Codex tail before the first local delta.
                    useLocal("本地备用"); return;
                }
                finish(answer, error, codexSource);
            }, std::move(approvedImage), [t = *codex, codexSource, feed](const QString& delta) { feed(t, delta, codexSource); },
            std::move(observe), fromVoice, std::move(openApp), std::move(diagnose), std::move(openUrl), std::move(createMarkdown), std::move(runShell));
        return true;
    }
    st::VoiceStudio::Status voiceStatus(quint64 id, bp::Runtime::Ticket ticket) {
        return [this, id, t = std::move(ticket)](QString status, bool audible) {
            if (id != serial_ || !runtime_.publish(t, [] {})) return;
            playing_ = audible;
            if (voiceSession_)
                interaction_->setCall(audible ? Call::speaking : busy_ || voice_.hasPendingAudio() ? Call::replying : Call::connecting, voiceMuted_);
            status_->setText(status); voiceState_->setText(status);
            animate(audible ? st::AvatarAction::speaking : busy_ ? st::AvatarAction::think : st::AvatarAction::neutral);
            if (!audible && !voice_.hasPendingAudio()) resumeVoiceWhenReady(id, 80);
        };
    }

    void speakLast(quint64 id) { playText(last_, id); }
    void playText(const QString& text, quint64 id) {
        if (voiceSession_) return;
        const auto ticket = catalog_.bound("voice");
        if (!ticket || text.isEmpty() || profileId().isEmpty()) { status_->setText("请选择 VoiceStudio 音色，或先获得一条回复"); return; }
        voice_.speak(text, profileId(), voiceStatus(id, *ticket));
    }
    static QString permissionPath(st::SystemPermission permission) {
        using enum st::SystemPermission;
#ifdef Q_OS_MACOS
        return permission == microphone ? "系统设置 → 隐私与安全性 → 麦克风"
                                        : "系统设置 → 隐私与安全性 → 屏幕与系统音频录制";
#elif defined(Q_OS_WIN)
        if (permission == microphone) return "设置 → 隐私和安全性 → 麦克风";
#endif
        (void)permission;
        return "系统的应用权限设置";
    }
    void openPermissionSettings(st::SystemPermission permission, QWidget* parent) {
        if (!st::openPrivacySettings(permission))
            QMessageBox::information(parent, "请手动打开系统设置", "请前往「" + permissionPath(permission) + "」允许 Bestie。");
    }
    void offerPermissionSettings(st::SystemPermission permission) {
        using enum st::SystemPermission;
        const QString feature = permission == microphone ? "麦克风" : "屏幕录制";
        const QString retry = permission == microphone ? "授权后再点一次「通话」。仍可用文字对话。"
            : "看屏时请在 macOS 选择具体窗口或显示器。只有你确认发送，截图才会交给模型。";
        QMessageBox box(QMessageBox::Information, feature + "权限",
                        "权限入口：" + permissionPath(permission) + "。\n" + retry,
                        QMessageBox::Cancel, this);
        auto* open = box.addButton("打开系统设置", QMessageBox::ActionRole);
        box.exec();
        if (box.clickedButton() == open) openPermissionSettings(permission, this);
    }

    void dismissCapability() {
        ++capabilityOperation_;
        capabilityDecline_ = {};
        pendingCapability_ = {};
        if (auto cancel = std::exchange(cancelScreenSelection_, {})) cancel();
        if (auto dialog = std::exchange(capabilityDialog_, {})) dialog->reject();
    }
    void declineCapability() {
        auto denied = std::exchange(capabilityDecline_, {});
        dismissCapability();
        if (denied) denied();
    }
    using ScreenSend = std::function<void(QByteArray, QString)>;
    void screenPicker(bool modelRequested, const std::function<bool()>& allowed,
                      const std::function<bool()>& canSend, ScreenSend sent, std::function<void()> denied) {
        if (!allowed() || capabilityDecline_) { denied(); return; }
        pendingCapability_ = "screen";
        capabilityDecline_ = std::move(denied);
        const auto op = ++capabilityOperation_;
        const auto active = [self = QPointer<Desktop>(this), op, allowed] {
            return self && self->capabilityOperation_ == op && allowed();
        };
        const auto completed = [self = QPointer<Desktop>(this), active, modelRequested, sent, canSend](st::ScreenCapture result) {
            if (!active()) return;
            if (auto cancel = std::exchange(self->cancelScreenSelection_, {})) cancel();
            if (result.image.isNull()) {
                self->status_->setText(result.error);
                self->declineCapability();
                return;
            }
            self->showScreenPreview(std::move(result.image), modelRequested, active, canSend, sent);
        };
#if defined(Q_OS_MACOS) && !defined(BESTIE_DESKTOP_SURFACE_TEST)
        status_->setText("请在 macOS 选择要截图的窗口或显示器…");
        raise(); activateWindow();
        cancelScreenSelection_ = st::selectMacScreen(active, completed);
        QTimer::singleShot(55000, this, [this, op] {
            if (capabilityOperation_ != op || !cancelScreenSelection_) return;
            status_->setText("系统选择已超时，请重试"); declineCapability();
        });
#else
#ifdef BESTIE_DESKTOP_SURFACE_TEST
        const QList<st::DisplayCapture> displays{{"测试显示器", [this](auto active, auto done) {
            if (!active()) return;
            ++syntheticCaptures;
            if (!syntheticCaptureError.isEmpty()) { done({{}, syntheticCaptureError}); return; }
            QImage image(80, 50, QImage::Format_RGB32);
            image.fill(Qt::blue);
            if (delaySyntheticCapture) pendingSyntheticCapture = [done, image] { done({image, {}}); };
            else done({image, {}});
        }}};
#else
        const auto displays = st::screenDisplays();
#endif
        if (displays.isEmpty()) { status_->setText("没有可截取的显示器"); declineCapability(); return; }
        QStringList choices;
        for (const auto& display : displays) choices.append(display.label);
        auto* pick = new QInputDialog(this);
        pick->setAttribute(Qt::WA_DeleteOnClose);
        pick->setObjectName("screenPicker");
        pick->setWindowTitle(modelRequested ? "Bestie 请求查看屏幕" : "一次性本机截图");
        pick->setLabelText(displays.size() == 1 ? "截取当前显示器并在本机预览，不会自动发送。"
                                                 : "请选择一个显示器。继续后只在本机预览，不会自动发送。");
        pick->setComboBoxItems(choices);
        pick->setOkButtonText("截取并预览"); pick->setCancelButtonText(modelRequested ? "不授权" : "取消");
        capabilityDialog_ = pick;
        status_->setText("请选择要截图的显示器…");
        connect(pick, &QInputDialog::finished, this, [this, pick, choices, displays, active, op, completed](int code) {
            if (capabilityDialog_ != pick || capabilityOperation_ != op) return;
            capabilityDialog_.clear();
            const auto selected = choices.indexOf(pick->textValue());
            if (code != QDialog::Accepted || !active() || selected < 0) { declineCapability(); return; }
            QTimer::singleShot(0, this, [this, capture = displays.at(selected).capture, active, op, completed] {
                if (!active()) return;
                status_->setText("正在截取所选显示器…");
                QTimer::singleShot(12000, this, [this, op] {
                    if (capabilityOperation_ != op || capabilityDialog_) return;
                    status_->setText("截图超时，请重试"); declineCapability();
                });
                capture(active, completed);
            });
        });
        pick->open(); pick->raise(); pick->activateWindow();
#endif
    }
    void showScreenPreview(QImage image, bool modelRequested, const std::function<bool()>& active,
                           const std::function<bool()>& canSend, const ScreenSend& sent) {
        // Display the exact encoded image the provider will receive, not a sharper stand-in.
        auto jpeg = canSend() ? st::encodeScreenImage(image) : QByteArray{};
        if (!jpeg.isEmpty()) image = QImage::fromData(jpeg, "JPEG");
        auto* preview = new QDialog(this);
        preview->setAttribute(Qt::WA_DeleteOnClose);
        preview->setObjectName("screenPreview");
        preview->setWindowTitle("本机预览 · 未发送给模型");
        auto* layout = new QVBoxLayout(preview);
        auto* viewport = new QScrollArea;
        auto* picture = new QLabel;
        viewport->setWidget(picture);
        viewport->setAlignment(Qt::AlignCenter);
        const auto available = preview->screen()->availableGeometry().size();
        const auto bounds = QSize(qBound(160, available.width() - 96, 760), qBound(120, available.height() - 275, 480));
        const auto small = image.width() <= bounds.width() && image.height() <= bounds.height();
        const auto fitPixmap = QPixmap::fromImage(small ? image : image.scaled(bounds, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        const auto setPixmap = [picture](const QPixmap& pixmap) { picture->setPixmap(pixmap); picture->resize(pixmap.size()); };
        setPixmap(fitPixmap);
        viewport->setMinimumSize(fitPixmap.width() + 4, fitPixmap.height() + 4);
        layout->addWidget(viewport, 1);
        auto* zoom = new QCheckBox(QString("原尺寸（%1 × %2 像素）").arg(image.width()).arg(image.height()));
        connect(zoom, &QCheckBox::toggled, preview, [image, setPixmap, fitPixmap](bool actual) {
            setPixmap(actual ? QPixmap::fromImage(image) : fitPixmap);
        });
        layout->addWidget(zoom);
        auto* detail = new QLabel(!jpeg.isEmpty()
            ? "发送后，这张图会交给 Codex CLI 配置的提供商（可能在远程）。Bestie 不保存截图或本轮问答。"
            : canSend() ? "截图无法压缩到发送上限。可以本机查看，但不会发送。"
                        : "当前回复模式不可发送截图，只在本机预览。");
        detail->setWordWrap(true); layout->addWidget(detail);
        QLineEdit* question = nullptr;
        if (!modelRequested && !jpeg.isEmpty()) {
            question = new QLineEdit("请简要描述这张截图中显示的内容。");
            question->setMaxLength(1500);
            layout->addWidget(question);
        }
        auto* buttons = new QHBoxLayout;
        buttons->addStretch();
        auto* decline = new QPushButton(jpeg.isEmpty() ? "关闭" : "不发送");
        decline->setDefault(true);
        buttons->addWidget(decline);
        connect(decline, &QPushButton::clicked, preview, &QDialog::reject);
        if (!jpeg.isEmpty()) {
            auto* send = new QPushButton("发送这张截图");
            send->setObjectName("sendApprovedScreenshot");
            send->setAutoDefault(false);
            buttons->addWidget(send);
            if (question) connect(question, &QLineEdit::textChanged, send, [send](const QString& text) { send->setEnabled(!text.trimmed().isEmpty()); });
            connect(send, &QPushButton::clicked, preview, [question, preview] {
                if (!question || !question->text().trimmed().isEmpty()) preview->accept();
            });
        }
        layout->addLayout(buttons);
        capabilityDialog_ = preview;
        status_->setText("截图已就绪 · 尚未发送");
        connect(preview, &QDialog::finished, this, [this, preview, question, active, canSend, jpeg = std::move(jpeg), sent](int code) {
            if (capabilityDialog_ != preview) return;
            capabilityDialog_.clear();
            if (code != QDialog::Accepted || jpeg.isEmpty() || !active() || !canSend()) { declineCapability(); return; }
            auto text = question ? question->text().trimmed() : QString{};
            if (question && text.isEmpty()) { declineCapability(); return; }
            dismissCapability();
            sent(jpeg, std::move(text));
        });
        preview->open(); preview->raise(); preview->activateWindow();
    }
    bool automaticScreenAllowed() const { return automaticScreen_ && automaticScreen_->isChecked(); }
    void observeForeground(const std::function<bool()>& allowed, st::CodexBridge::ScreenResult reply) {
        if (!allowed() || capabilityDecline_ || !automaticScreenAllowed()) { reply({}); return; }
        pendingCapability_ = "screen";
        capabilityDecline_ = [reply] { reply({}); };
        const auto op = ++capabilityOperation_;
        const auto active = [self = QPointer<Desktop>(this), op, allowed] {
            return self && self->capabilityOperation_ == op && self->automaticScreenAllowed() && allowed();
        };
        const auto complete = [self = QPointer<Desktop>(this), active, reply](st::ScreenCapture result) {
            if (!active()) return;
            if (result.image.isNull()) {
                self->status_->setText(result.error);
                self->declineCapability();
                return;
            }
            auto jpeg = st::encodeScreenImage(result.image);
            self->dismissCapability();
            self->status_->setText(jpeg.isEmpty() ? "当前窗口画面无法提交" : "已读取当前窗口 · 未保存截图");
            reply(std::move(jpeg));
        };
        status_->setText("正在读取当前窗口…");
#if defined(BESTIE_DESKTOP_SURFACE_TEST)
        QTimer::singleShot(0, this, [this, active, complete] {
            if (!active()) return;
            ++syntheticCaptures;
            if (!syntheticCaptureError.isEmpty()) { complete({{}, syntheticCaptureError}); return; }
            QImage image(80, 50, QImage::Format_RGB32);
            image.fill(Qt::blue);
            if (delaySyntheticCapture) pendingSyntheticCapture = [complete, image] { complete({image, {}}); };
            else complete({image, {}});
        });
#elif defined(Q_OS_MACOS)
        cancelScreenSelection_ = st::captureMacForeground(active, complete);
#endif
        QTimer::singleShot(9000, this, [this, op] {
            if (capabilityOperation_ != op) return;
            status_->setText("读取当前窗口超时，已停止"); declineCapability();
        });
    }
    void requestScreen(quint64 id, bp::Runtime::Ticket screen, bp::Runtime::Ticket codex, st::CodexBridge::ScreenResult reply) {
        const auto active = [this, id, screen, codex] {
            return id == serial_ && busy_ && !onlyLocal() && approved_ &&
                   runtime_.publish(screen, [] {}) && runtime_.publish(codex, [] {});
        };
        if (automaticScreenAllowed()) { observeForeground(active, std::move(reply)); return; }
        screenPicker(true, active, active, [reply](QByteArray jpeg, QString) { reply(std::move(jpeg)); }, [reply] { reply({}); });
    }
    void previewScreen() {
        const auto screen = catalog_.bound("screen");
        if (!screen) { status_->setText("请在插件设置中启用屏幕观察"); return; }
        if (voiceSession_ || busy_ || capabilityDecline_) stopTurn();
        const auto active = [this, id = serial_, screen = *screen] { return id == serial_ && runtime_.publish(screen, [] {}); };
        const auto codex = catalog_.bound("codex");
        const auto canSend = [this, codex] { return !onlyLocal() && codex && runtime_.publish(*codex, [] {}); };
        screenPicker(false, active, canSend, [this](QByteArray jpeg, QString text) { sendTurn(std::move(jpeg), std::move(text)); }, [] {});
    }

    bp::Runtime& runtime_;
    st::Catalog& catalog_;
    QString base_;
    st::JsonStore store_;
    QSettings settings_;
    st::CodexBridge codex_;
    st::CodexShell shell_;
    st::LocalModel localModel_;
    st::VoiceStudio voice_;
    st::Dictation dictation_;
    st::SenseVoice senseVoice_;
    std::unique_ptr<st::PetInteraction> interaction_;
    PetWindow pet_;
    QDialog preferences_;
    QStackedWidget* tabs_{};
    QListWidget* settingsNav_{};
    PluginPage* plugins_{};
    QSystemTrayIcon* tray_{};
    std::set<std::string> armed_;
    QString cliExecutable_;
    bool externalReply_{};
    QPointer<QDialog> capabilityDialog_;
    std::function<void()> capabilityDecline_;
    st::CancelScreenSelection cancelScreenSelection_;
    std::string_view pendingCapability_;
    quint64 capabilityOperation_{};
    QComboBox *profile_{}, *asrModel_{};
    QJsonArray asrModels_;
    QCheckBox *history_{}, *automaticScreen_{}, *localFallback_{};
    QPlainTextEdit* transcript_{};
    QLabel *status_{}, *source_{}, *voiceState_{}, *generalState_{}, *asrState_{};
    QString last_, lastSource_, voiceAsr_;
    bool usingSenseVoice_{};
    quint64 serial_{}, listenEpoch_{};
    std::string_view turnSlot_;
    bool approved_{}, busy_{}, recording_{}, started_{}, playing_{}, voiceSession_{}, voiceMuted_{};
    int retryVoice_{};
};
}

#ifdef BESTIE_DESKTOP_SURFACE_TEST
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (app.arguments().contains("--dark-preview")) {
        auto palette = app.palette();
        palette.setColor(QPalette::Window, QColor("#1d1d1d"));
        palette.setColor(QPalette::WindowText, QColor("#eeeeee"));
        palette.setColor(QPalette::Text, QColor("#eeeeee"));
        palette.setColor(QPalette::Base, QColor("#242424"));
        palette.setColor(QPalette::Button, QColor("#303030"));
        palette.setColor(QPalette::ButtonText, QColor("#eeeeee"));
        app.setPalette(palette);
    }
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QCoreApplication::setOrganizationName("BestieTests"); QCoreApplication::setApplicationName("DesktopSurfaces");
    app.setQuitOnLastWindowClosed(false);
    const auto check = [](bool ok, const char* message) { if (!ok) throw std::runtime_error(message); };
    try {
        bp::Registry registry(dir.filePath("host.db").toStdU16String());
        bp::Runtime runtime(registry);
        st::Catalog catalog(registry, runtime);
        catalog.bootstrap();
        Desktop desktop(runtime, catalog, dir.path());
        desktop.startDesktop();
        app.processEvents();
        auto visible = [&](QString name) -> QWidget* {
            for (auto* widget : app.topLevelWidgets()) if (widget->isVisible() && widget->objectName() == name) return widget;
            return nullptr;
        };
        // Inspect the actual native window after Qt orders it onscreen.
        const auto checkSpaces = [&](QWidget* window) {
#ifdef Q_OS_MACOS
            if (QGuiApplication::platformName() == QStringLiteral("cocoa"))
                check(window && macWindowUsesAllSpaces(*window), "native pet surface was not registered in all Spaces");
#else
            (void)window;
#endif
        };
        auto* pet = visible("desktopPet");
        check(pet && !visible("settingsWindow") && !visible("chatWindow"), "startup should show only the pet");
        check(pet->testAttribute(Qt::WA_TranslucentBackground) && pet->windowFlags().testFlag(Qt::FramelessWindowHint), "pet is not transparent/frameless");
        checkSpaces(pet);
        const QPointF local = pet->rect().center();
        const auto sendDrag = [&](QPoint delta, Qt::KeyboardModifiers modifiers) {
            const auto at = pet->mapToGlobal(local.toPoint());
            QMouseEvent down(QEvent::MouseButtonPress, local, at, Qt::LeftButton, Qt::LeftButton, modifiers);
            QMouseEvent drag(QEvent::MouseMove, local + delta, at + delta, Qt::NoButton, Qt::LeftButton, modifiers);
            QMouseEvent up(QEvent::MouseButtonRelease, local + delta, at + delta, Qt::LeftButton, Qt::NoButton, modifiers);
            QApplication::sendEvent(pet, &down); QApplication::sendEvent(pet, &drag); QApplication::sendEvent(pet, &up);
        };
        auto* actor = static_cast<PetWindow*>(pet);
        const QPointF empty(3, 3);
        const auto outside = pet->mapToGlobal(empty.toPoint());
        QMouseEvent emptyDown(QEvent::MouseButtonPress, empty, outside, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent emptyUp(QEvent::MouseButtonRelease, empty, outside, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(pet, &emptyDown); QApplication::sendEvent(pet, &emptyUp);
        check(!visible("chatWindow"), "transparent window corner accepted a click");
        if (const auto capture = app.arguments().indexOf("--capture-quick"); capture >= 0) {
            QWidget backdrop;
            backdrop.setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
            const bool dark = app.arguments().contains("--dark-preview");
            backdrop.setStyleSheet(dark
                ? "background: qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #131f3c,stop:.46 #30294e,stop:.47 #19213d,stop:1 #513c62);"
                : "background: qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #f3e8fb,stop:.46 #ddd9ef,stop:.47 #d5e6fa,stop:1 #f9f2e9);");
            const bool menuPreview = app.arguments().contains("--quick-menu");
            backdrop.resize(420, menuPreview ? 525 : 235); backdrop.move(pet->screen()->availableGeometry().center() - backdrop.rect().center());
            backdrop.show(); backdrop.raise(); backdrop.activateWindow();
            // Simulate hover only; keep the real silhouette from the renderer.
            const auto originalAnchor = actor->anchorChanged;
            actor->anchorChanged = [originalAnchor](QRect bounds, qreal centerX, bool) { originalAnchor(bounds, centerX, true); };
            pet->move(QPoint(backdrop.geometry().center().x() - pet->width() / 2, backdrop.y() - 22));
            pet->raise();
            QEventLoop settle; QTimer::singleShot(400, &settle, &QEventLoop::quit); settle.exec();
            auto* quick = visible("petQuickActions");
            check(quick, "pet hover did not show quick controls");
            if (app.arguments().contains("--flutter-preview")) quick->findChild<QPushButton*>("petFlutter")->click();
            if (app.arguments().contains("--hover-more-preview")) {
                auto* more = quick->findChild<QPushButton*>("petMore");
                more->setAttribute(Qt::WA_UnderMouse);
                more->update();
            }
            if (menuPreview) {
                quick->findChild<QPushButton*>("petMore")->click();
                auto* popup = visible("bestieActionMenu");
                check(popup && qAbs(popup->geometry().center().x() - quick->geometry().center().x()) <= 2,
                      "overflow menu was not centered under the quick actions");
            }
            if (app.arguments().contains("--composer-preview")) {
                quick->findChild<QPushButton*>("petStartTyping")->click(); app.processEvents();
                auto* panel = visible("petConversation");
                check(panel && panel->grab().save(app.arguments().at(capture + 1)), "composer capture failed");
                return 0;
            }
            QTimer::singleShot(220, &settle, &QEventLoop::quit); settle.exec();
            const auto area = backdrop.geometry().adjusted(2, 2, -2, -2);
            const auto region = QString("-R%1,%2,%3,%4").arg(area.x()).arg(area.y()).arg(area.width()).arg(area.height());
            const int result = QProcess::execute("/usr/sbin/screencapture", {"-x", region, app.arguments().at(capture + 1)});
            return result;
        }
        if (const auto at = app.arguments().indexOf("--live-local-composer"); at >= 0 && at + 2 < app.arguments().size()) {
            catalog.setEnabled({"bestie.builtin-voicestudio", "1.0.0"}, false);
            desktop.testRefreshBindings();
            desktop.testSetLocalFiles(app.arguments().at(at + 1), app.arguments().at(at + 2));
            desktop.testHover(pet->geometry(), pet->x() + pet->width() / 2.);
            visible("petQuickActions")->findChild<QPushButton*>("petStartTyping")->click();
            auto* panel = visible("petConversation");
            check(panel, "live composer missing");
            panel->findChild<QPlainTextEdit*>("petDraft")->setPlainText("你好，简单打个招呼。");
            panel->findChild<QPushButton*>("petSend")->click();
            QEventLoop loop;
            QTimer probe;
            bool replied = false;
            QObject::connect(&probe, &QTimer::timeout, &loop, [&] {
                for (auto* label : panel->findChildren<QLabel*>()) {
                    if (label->isVisible() && label->text() == "回复来源：仅本机") { replied = true; loop.quit(); return; }
                    if (label->objectName() == "petFeedback" && label->isVisible()) { loop.quit(); return; }
                }
            });
            probe.start(25);
            QTimer::singleShot(46000, &loop, &QEventLoop::quit); loop.exec();
            check(replied, "the synthetic message did not receive a local reply in the composer");
            return 0;
        }
        desktop.testHover(pet->geometry().adjusted(36, 16, -16, -16), pet->x() + pet->width() / 2.);
        auto* quick = visible("petQuickActions");
        check(quick && quick->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus) &&
              quick->testAttribute(Qt::WA_TranslucentBackground), "quick actions are missing or steal focus");
        checkSpaces(quick);
        check(qAbs(quick->x() + quick->width() / 2. - pet->x() - pet->width() / 2.) <= 1.,
              "quick actions followed the asymmetric silhouette instead of the body");
        auto* quickFlutter = quick->findChild<QPushButton*>("petFlutter");
        const QRect edge = pet->screen()->availableGeometry();
        desktop.testHover(QRect(edge.center().x() - 40, edge.bottom() - 79, 80, 80), edge.center().x());
        check(edge.contains(quick->geometry()) && quick->geometry().center().y() < edge.bottom() - 79, "quick bar did not flip at the bottom edge");
        desktop.testHover(pet->geometry().adjusted(16, 16, -16, -16), pet->x() + pet->width() / 2.);
        check(quickFlutter && quickFlutter->isVisible(), "flutter unavailable in quick actions");
        quickFlutter->click();
        check(actor->earsOpen() && quickFlutter->isChecked(), "quick action did not start flutter");
        const auto flutterFrame = pet->grab().toImage();
        QEventLoop flutterLoop;
        QTimer::singleShot(340, &flutterLoop, &QEventLoop::quit); flutterLoop.exec();
        check(pet->grab().toImage() != flutterFrame, "flutter did not update the pet frame");
        quickFlutter->click();
        check(!actor->earsOpen(), "quick action did not stop flutter");
        auto* quickType = quick->findChild<QPushButton*>("petStartTyping");
        check(quickType, "quick actions are missing typing");
        quickType->click(); app.processEvents();
        check(visible("petConversation") && !visible("chatWindow"), "quick typing did not open an anchored composer");
        checkSpaces(visible("petConversation"));
        visible("petConversation")->findChild<QPushButton*>("petClose")->click();
        const auto initialPosition = pet->pos();
        const auto front = pet->grab().toImage();
        sendDrag(QPoint(110, 2), Qt::ShiftModifier);
        check(pet->pos() == initialPosition && pet->grab().toImage() != front && !visible("chatWindow"),
              "orbit did not turn the model in place");
        actor->resetView();
        sendDrag(QPoint(-24, -18), Qt::NoModifier);
        check(pet->pos() == initialPosition + QPoint(-24, -18) && !visible("chatWindow"), "drag did not move the pet");
        actor->setRoaming(true);
        const auto beforeRoam = pet->pos();
        QEventLoop roamLoop;
        QTimer::singleShot(170, &roamLoop, &QEventLoop::quit);
        roamLoop.exec();
        check(actor->roaming() && pet->pos() != beforeRoam, "screen roaming did not move the displayed window");
        actor->setRoaming(false);
        actor->resetView();
        const auto global = pet->mapToGlobal(local.toPoint());
        QMouseEvent right(QEvent::MouseButtonRelease, local, global, Qt::RightButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(pet, &right);
        app.processEvents();
        QMenu* menu = nullptr;
        for (auto* widget : app.topLevelWidgets()) if (auto* m = qobject_cast<QMenu*>(widget); m && m->isVisible()) menu = m;
        check(menu != nullptr, "right-click did not expose the pet menu");
        const auto menuActions = menu->actions();
        const auto findAction = [&](const QString& text) {
            return std::find_if(menuActions.begin(), menuActions.end(), [&](const auto* action) { return action->text() == text; });
        };
        const auto callAction = findAction("通话"), typingAction = findAction("打字"), ears = findAction("扇动耳片");
        check(ears != menuActions.end() && callAction < typingAction && typingAction < ears && (*ears)->isCheckable(),
              "menu buried conversation or the supported flutter action");
        for (auto* action : menu->actions()) if (action->text() == "插件…") { action->trigger(); break; }
        menu->close(); app.processEvents();
        auto* settings = visible("settingsWindow");
        check(settings && !visible("chatWindow"), "plugins must open settings, not chat");
        auto* tab = settings->findChild<QStackedWidget*>("settingsPages");
        auto* cards = settings->findChild<QWidget*>("pluginCards");
        auto* filter = settings->findChild<QComboBox*>("pluginFilter");
        auto* search = settings->findChild<QLineEdit*>("pluginSearch");
        auto* nav = settings->findChild<QListWidget*>("settingsNavigation");
        auto* market = settings->findChild<QPushButton*>("discoverPlugins");
        auto* library = settings->findChild<QPushButton*>("myPlugins");
        check(tab && tab->currentWidget()->objectName() == "pluginPage" && cards && filter && search && nav && market && library,
              "missing market views or filters");
        const auto countCards = [&] { return cards->findChildren<QWidget*>("pluginCard", Qt::FindDirectChildrenOnly).size(); };
        check(countCards() == 13 && !catalog.bound("codex"), "discovery should include optional plugins without activating them");
        filter->showPopup(); app.processEvents();
        auto* choiceList = filter->view();
        check(choiceList->isVisible() && choiceList->window()->geometry().top() >= filter->mapToGlobal(filter->rect().bottomLeft()).y() - 1,
              "choice popup overlapped its trigger despite room below");
        QKeyEvent dismissChoice(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(choiceList, &dismissChoice); app.processEvents();
        check(!choiceList->isVisible() && filter->currentIndex() == 0, "Escape changed or failed to close the choice");
        library->click();
        check(countCards() == 10, "library included plugins that had not been added");
        market->click(); filter->setCurrentIndex(filter->findText("外观"));
        check(countCards() == 2, "category filter mixed plugin types");
        filter->setCurrentIndex(0); search->setText("Codex 连接器");
        check(countCards() == 1, "search did not filter to the connector");
        auto* details = cards->findChild<QPushButton*>();
        check(details && details->accessibleName() == "查看 Codex 连接器", "search returned the wrong plugin");
        details->click();
        auto* add = settings->findChild<QPushButton*>("pluginAction");
        check(add && add->text() == "添加", "optional connector missing add action");
        if (!app.arguments().contains("--capture-settings")) {
            add->click(); app.processEvents();
            auto* enable = settings->findChild<QPushButton*>("pluginAction");
            check(enable && enable->text() == "启用" && !catalog.bound("codex"), "adding the connector also enabled it");
        }
        auto* back = settings->findChild<QPushButton*>("pluginBack");
        check(back, "detail missing return path"); back->click();
        search->setText("无匹配插件abc"); check(countCards() == 0, "invalid search left plugin cards");
        search->clear();
        nav->setCurrentRow(3);
        check(tab->currentWidget()->objectName() == "privacySettings", "sidebar failed to open privacy");
        nav->setCurrentRow(1);
        const auto args = app.arguments();
        if (const auto capture = args.indexOf("--capture-voice-choice"); capture >= 0) {
            nav->setCurrentRow(2);
            actor->hide();
            settings->move(tab->screen()->availableGeometry().topLeft() + QPoint(35, 50));
            settings->raise(); settings->activateWindow();
            desktop.testVoiceChoices();
            auto* box = settings->findChild<QComboBox*>(args.contains("--dictation-choice") ? "dictationModel" : "voiceProfile");
            app.processEvents(); box->showPopup();
            QEventLoop settle; QTimer::singleShot(400, &settle, &QEventLoop::quit); settle.exec();
            auto target = tab->currentWidget()->mapToGlobal(QPoint(13, 8));
            const auto region = QString("-R%1,%2,%3,%4").arg(target.x()).arg(target.y()).arg(tab->width() - 22).arg(295);
            return QProcess::execute("/usr/sbin/screencapture", {"-x", region, args.at(capture + 1)});
        }
        if (const auto capture = args.indexOf("--capture-settings"); capture >= 0 && capture + 1 < args.size()) {
            const QDir destination(args.at(capture + 1));
            const QStringList pages{"general", "plugins", "voice", "privacy"};
            for (int i = 0; i < pages.size(); ++i) {
                nav->setCurrentRow(i); app.processEvents();
                const auto variant = args.contains("--dark-preview") ? "-dark" : "";
                check(settings->grab().save(destination.filePath("bestie-settings-" + pages[i] + variant + ".png")), "capture failed");
            }
            return 0;
        }
        settings->close();
        QMouseEvent leftDown(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent leftUp(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(pet, &leftDown); QApplication::sendEvent(pet, &leftUp); app.processEvents();
        check(!visible("chatWindow") && !visible("petConversation") && !visible("settingsWindow"), "touch opened an input window");
        const auto menuAction = [&](QString label) {
            QApplication::sendEvent(pet, &right); app.processEvents();
            for (auto* widget : app.topLevelWidgets()) {
                auto* popup = qobject_cast<QMenu*>(widget);
                if (!popup || !popup->isVisible()) continue;
                for (auto* action : popup->actions()) {
                    if (action->isVisible() && action->text() == label) { popup->close(); action->trigger(); app.processEvents(); return true; }
                }
                popup->close(); break;
            }
            return false;
        };
        check(menuAction("扇动耳片") && actor->earsOpen(), "menu could not start flutter");
        const bp::Package motionPackage{"bestie.builtin-avatar-motion", "1.0.0"};
        catalog.setEnabled(motionPackage, false); app.processEvents();
        check(!actor->earsOpen() && quickFlutter->isHidden() && !menuAction("扇动耳片"), "motion revocation left flutter active");
        check(menuAction("管理角色动作…") && visible("settingsWindow"), "disabled motion had no recovery entry");
        QPushButton* enableMotion = nullptr;
        for (auto* button : settings->findChildren<QPushButton*>("pluginAction")) if (button->isVisible()) enableMotion = button;
        check(enableMotion && enableMotion->isVisible() && enableMotion->text() == "启用", "motion recovery opened the wrong page");
        check(!catalog.bound("motion"), "visiting recovery enabled motion without a user action");
        enableMotion->click(); app.processEvents(); settings->close();
        check(catalog.bound("motion").has_value() && menuAction("扇动耳片") && actor->earsOpen() && menuAction("扇动耳片") && !actor->earsOpen(), "menu could not toggle restored flutter");
        check(menuAction("打字"), "typing unavailable from the pet menu");
        auto* composer = visible("petConversation");
        auto* draft = composer ? composer->findChild<QPlainTextEdit*>("petDraft") : nullptr;
        check(draft && !visible("chatWindow"), "typing did not open the anchored composer");
        draft->setPlainText("合成草稿");
        composer->findChild<QPushButton*>("petSend")->click(); app.processEvents();
        auto* feedback = composer->findChild<QLabel*>("petFeedback");
        check(draft->isVisible() && draft->toPlainText() == "合成草稿" && feedback->isVisible() && feedback->text().contains("本机回复模型"),
              "missing model erased the draft or hid the reason for rejection");
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(draft, &escape);
        check(!composer->isVisible() && menuAction("打字") && draft->toPlainText() == "合成草稿", "closing the composer discarded the draft");
        QApplication::sendEvent(draft, &escape);
        desktop.testLateReply(); app.processEvents();
        check(!visible("petConversation"), "a late reply reopened the dismissed surface");
        check(!desktop.testApproveCallReplySource() && visible("petConversation") && feedback->isVisible() &&
              feedback->text().contains("本机回复模型") && !visible("petCallIndicator"), "blocked call did not explain the missing reply model");
        composer->findChild<QPushButton*>("petClose")->click();
        desktop.testCallState(); app.processEvents();
        check(visible("petCallIndicator") && !visible("petConversation") && !visible("chatWindow"), "call opened a conversation panel");
        checkSpaces(visible("petCallIndicator"));
        check(menuAction("静音") && menuAction("挂断") && !visible("petCallIndicator"), "mute or hang-up missing from the call menu");
        desktop.testCallState(); pet->hide(); app.processEvents();
        check(!visible("petCallIndicator"), "hiding the pet left the call active");
        pet->show(); app.processEvents();
        check(!visible("petCallIndicator"), "showing the pet revived the old call");
        checkSpaces(pet);
        desktop.testReply(); app.processEvents();
        check(visible("petConversation") && menuAction("对话历史…") && visible("chatWindow"), "reply or explicit history entry missing");
        desktop.close();
        const bp::Package interactionPackage{"bestie.builtin-pet-interaction", "1.0.0"};
        desktop.testCallState();
        catalog.setEnabled(interactionPackage, false); app.processEvents();
        check(!visible("petConversation") && !visible("petCallIndicator") && !menuAction("打字"), "interaction revocation left an active surface");
        catalog.setEnabled(interactionPackage, true);
        desktop.testRefreshBindings();
        if (app.arguments().contains("--pet-only")) return 0;
        const bp::Package codexPackage{"bestie.builtin-codex-bridge", "1.0.0"};
        catalog.setEnabled(codexPackage, true); desktop.testRefreshBindings();
        for (auto permission : {st::SystemPermission::microphone, st::SystemPermission::screen}) {
            bool hasSettings = false;
            QTimer::singleShot(0, &desktop, [&] {
                for (auto* widget : app.topLevelWidgets()) {
                    auto* box = qobject_cast<QMessageBox*>(widget);
                    if (!box || !box->isVisible()) continue;
                    for (auto* button : box->buttons()) if (button->text() == "打开系统设置") hasSettings = true;
                    box->reject(); // Never invoke the real privacy prompt in tests.
                    break;
                }
            });
            desktop.testPermissionOffer(permission);
            check(hasSettings, "permission denial lacks a System Settings action");
        }
        auto* modelChoice = settings->findChild<QComboBox*>("dictationModel");
        check(modelChoice && modelChoice->itemData(0).toString().isEmpty(), "local ASR choice missing");
        const bp::Package sensePackage{"bestie.builtin-sensevoice-asr", "1.0.0"};
        const bp::Package voicePackage{"bestie.builtin-voicestudio", "1.0.0"};
        catalog.setEnabled(sensePackage, false);
        catalog.setEnabled(voicePackage, false);
        desktop.testRefreshBindings();
        auto* chatStatus = desktop.findChild<QLabel*>("chatStatus");
        check(chatStatus, "missing ASR diagnostics status");
        desktop.testStartCall(); app.processEvents();
        const bool hasVad = st::Dictation::speechDetectionAvailable();
        check(visible("settingsWindow") && tab->currentIndex() == (hasVad ? 1 : 2) &&
              chatStatus->text().contains(hasVad ? "听写插件" : "人声检测"), "unavailable ASR did not explain how to recover");
        settings->close();
        catalog.setEnabled(sensePackage, true);
        catalog.setEnabled(voicePackage, true);
        desktop.testRefreshBindings();
        int returns = 0;
        QByteArray returned;
        const auto screenReply = [&](QByteArray value) { ++returns; returned = std::move(value); };
        desktop.testScreenConsent(screenReply);
        auto* picker = qobject_cast<QDialog*>(visible("screenPicker"));
        check(picker && desktop.syntheticCaptures == 0 && returns == 0, "tool selection unexpectedly captured the screen");
        picker->reject();
        check(returns == 1 && returned.isEmpty() && desktop.syntheticCaptures == 0, "picker denial captured or returned media");
        desktop.testScreenConsent(screenReply);
        picker = qobject_cast<QDialog*>(visible("screenPicker"));
        check(picker, "screen picker missing");
        picker->accept(); desktop.testCancel(); app.processEvents();
        check(!visible("screenPreview") && desktop.syntheticCaptures == 0 && returned.isEmpty(), "cancel allowed a queued capture");
        desktop.testScreenConsent(screenReply);
        picker = qobject_cast<QDialog*>(visible("screenPicker"));
        check(picker, "screen picker missing after cancellation");
        picker->accept(); app.processEvents();
        auto* preview = qobject_cast<QDialog*>(visible("screenPreview"));
        check(preview && desktop.syntheticCaptures == 1 && returned.isEmpty(), "capture bypassed the local-only preview");
        auto* sendScreenshot = preview->findChild<QPushButton*>("sendApprovedScreenshot");
        check(sendScreenshot && sendScreenshot->isEnabled(), "approved screenshot action is not available");
        sendScreenshot->click();
        check(!returned.isEmpty() && QImage::fromData(returned, "JPEG").pixelColor(40, 25).blue() > 240,
              "approved preview did not return the selected synthetic screen");
        returned.clear();
        desktop.testScreenConsent(screenReply);
        picker = qobject_cast<QDialog*>(visible("screenPicker"));
        check(picker, "screen picker missing after submission");
        picker->accept(); app.processEvents();
        check(visible("screenPreview") && desktop.syntheticCaptures == 2, "second synthetic screen preview missing");
        const bp::Package screenPackage{"bestie.builtin-screen-preview", "1.0.0"};
        catalog.setEnabled(screenPackage, false);
        app.processEvents();
        check(!visible("screenPreview") && returned.isEmpty(), "disabled screen capability could still send media");
        catalog.setEnabled(screenPackage, true);
        desktop.testRefreshBindings();
        desktop.delaySyntheticCapture = true;
        desktop.testScreenConsent(screenReply);
        picker = qobject_cast<QDialog*>(visible("screenPicker"));
        check(picker, "screen picker missing before async capture");
        picker->accept(); app.processEvents();
        check(bool(desktop.pendingSyntheticCapture) && !visible("screenPreview"), "fake capture did not wait asynchronously");
        const auto beforeRevocation = returns;
        catalog.setEnabled(screenPackage, false);
        check(returns == beforeRevocation + 1 && returned.isEmpty(), "revocation did not deny the in-flight capture");
        desktop.pendingSyntheticCapture(); app.processEvents();
        check(!visible("screenPreview") && returns == beforeRevocation + 1, "late capture reopened preview or published a second result");
        catalog.setEnabled(screenPackage, true);
        desktop.testRefreshBindings();
        desktop.delaySyntheticCapture = false;
        desktop.syntheticCaptureError = "macOS 无法开始截取所选内容（测试 -3801）";
        const auto beforeCaptureError = returns;
        desktop.testScreenConsent(screenReply);
        picker = qobject_cast<QDialog*>(visible("screenPicker"));
        check(picker, "screen picker missing before capture failure");
        picker->accept(); app.processEvents();
        check(!visible("screenPreview") && returns == beforeCaptureError + 1 && returned.isEmpty() &&
              chatStatus->text() == desktop.syntheticCaptureError,
              "capture failure did not show its stage and release consent without sending media");
        desktop.syntheticCaptureError.clear();
        desktop.testManualLocalPreview();
        picker = qobject_cast<QDialog*>(visible("screenPicker"));
        check(picker, "manual capture should share the display picker");
        picker->accept(); app.processEvents();
        preview = qobject_cast<QDialog*>(visible("screenPreview"));
        check(preview && !preview->findChild<QPushButton*>("sendApprovedScreenshot"), "local-only mode exposed screenshot transmission");
        preview->reject();
        const auto localFallback = settings->findChild<QCheckBox*>("allowLocalFallback");
        check(localFallback && !localFallback->isChecked(), "Codex mode must not switch providers by default");
        const auto automatic = settings->findChild<QCheckBox*>("automaticScreenObservation");
        check(automatic && !automatic->isChecked(), "automatic screen sharing must be opt-in");
        automatic->setChecked(true);
        returned.clear();
        const auto beforeAutomatic = returns;
        const auto capturesBeforeAutomatic = desktop.syntheticCaptures;
        desktop.testScreenConsent(screenReply);
        app.processEvents();
        check(!visible("screenPicker") && !visible("screenPreview") && desktop.syntheticCaptures == capturesBeforeAutomatic + 1 &&
              returns == beforeAutomatic + 1 && !returned.isEmpty(), "opted-in observation did not return one frame inline");
        desktop.delaySyntheticCapture = true;
        desktop.testScreenConsent(screenReply);
        app.processEvents();
        automatic->setChecked(false);
        desktop.pendingSyntheticCapture(); app.processEvents();
        check(returns == beforeAutomatic + 2 && returned.isEmpty() && !visible("screenPreview"),
              "revoking automatic screen sharing leaked a late frame or opened a preview");
        desktop.delaySyntheticCapture = false;
        const bp::Package computerPackage{"bestie.builtin-computer-handoff", "1.0.0"};
        std::optional<bool> launchResult;
        const auto appReply = [&](bool result) { launchResult = result; };
        const auto browserTicket = *catalog.bound("computer");
        const QUrl syntheticTarget("https://example.com/");
        desktop.testBrowserNavigation(browserTicket, syntheticTarget, appReply);
        check(launchResult == true && desktop.syntheticOpenedUrl == syntheticTarget, "browser request did not dispatch inline");
        launchResult.reset();
        desktop.testAppConsent(appReply);
        check(launchResult == true && desktop.syntheticAppLaunches == 1 && !visible("appLaunchConsent"),
              "native launch did not return its result inline");
        launchResult.reset();
        desktop.testAppConsent(appReply, "/tmp/untrusted.app");
        check(launchResult == false && desktop.syntheticAppLaunches == 1, "launch accepted a path");
        launchResult.reset();
        desktop.delaySyntheticLaunch = true;
        desktop.testAppConsent(appReply);
        check(desktop.pendingSyntheticLaunch && !launchResult, "native launch should wait for the platform result");
        catalog.setEnabled(computerPackage, false);
        desktop.pendingSyntheticLaunch();
        check(launchResult == false && desktop.syntheticAppLaunches == 2, "revoked launch published a late success");
        launchResult.reset();
        desktop.testBrowserNavigation(browserTicket, QUrl("https://example.com/too-late"), appReply);
        check(launchResult == false && desktop.syntheticOpenedUrl == syntheticTarget, "revoked capability dispatched a browser request");
        catalog.setEnabled(computerPackage, true);
        desktop.testRefreshBindings();
        const bp::Package markdownPackage{"bestie.builtin-desktop-markdown", "1.0.0"};
        const auto markdown = *catalog.bound("markdown");
        std::optional<QString> markdownResult;
        const auto markdownReply = [&](QString error) { markdownResult = std::move(error); };
        const QString approvedFile = dir.filePath("已确认.md");
        desktop.testMarkdownConsent(markdown, "已确认.md", markdownReply);
        auto* markdownDialog = qobject_cast<QDialog*>(visible("desktopMarkdownConsent"));
        check(markdownDialog && !markdownResult && !QFileInfo::exists(approvedFile), "file was written before review");
        const auto* previewText = markdownDialog->findChild<QPlainTextEdit*>();
        auto* createFile = markdownDialog->findChild<QPushButton*>("confirmDesktopMarkdown");
        check(previewText && previewText->toPlainText() == "# 合成标题\n合成故事。\n" && createFile, "file preview does not show the exact content");
        createFile->click();
        check(markdownResult && markdownResult->isEmpty() && QFileInfo::exists(approvedFile), "approved Markdown was not created");
        markdownResult.reset();
        desktop.testMarkdownConsent(markdown, "未确认.md", markdownReply);
        check(visible("desktopMarkdownConsent"), "missing review dialog before revocation");
        catalog.setEnabled(markdownPackage, false);
        check(!visible("desktopMarkdownConsent") && markdownResult && !markdownResult->isEmpty() &&
              !QFileInfo::exists(dir.filePath("未确认.md")), "revoked Markdown capability wrote a file");
        const bp::Package diagPackage{"bestie.builtin-system-diagnostic", "1.0.0"};
        catalog.installOfficial(diagPackage);
        catalog.setEnabled(diagPackage, true);
        desktop.testRefreshBindings();
        std::optional<QString> diagResult;
        const auto diagReply = [&](QString result) { diagResult = std::move(result); };
        desktop.testDiagnosticConsent(diagReply);
        auto* diag = qobject_cast<QMessageBox*>(visible("diagnosticConsent"));
        check(diag && !diagResult, "diagnostic ran without confirmation");
        diag->button(QMessageBox::Yes)->click();
        check(diagResult && *diagResult == "合成诊断结果", "confirmed diagnostics did not report result");
        diagResult.reset();
        desktop.testDiagnosticConsent(diagReply);
        catalog.setEnabled(diagPackage, false);
        check(!visible("diagnosticConsent") && diagResult && diagResult->isEmpty(), "revoked diagnostic still eligible to run");
        desktop.close(); check(pet->isVisible(), "closing chat should keep the pet visible");
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
#else
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("Bestie"); QCoreApplication::setApplicationName("Bestie");
    try {
        auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (base.isEmpty() || !QDir().mkpath(base)) throw std::runtime_error("无法创建 Bestie 私有数据目录");
        bp::Registry registry((base + "/host.db").toStdU16String());
        bp::Runtime runtime(registry);
        st::Catalog catalog(registry, runtime);
        catalog.bootstrap();
        // Earlier builds enabled the connector on first launch. Retire that
        // default unless this profile explicitly chose it in the marketplace.
        QSettings settings;
        if (!settings.value("optInReplyPluginsV1", false).toBool()) {
            if (settings.value("replySource").toString() != "codex" && catalog.bound("codex"))
                catalog.setEnabled({"bestie.builtin-codex-bridge", "1.0.0"}, false);
            settings.setValue("optInReplyPluginsV1", true);
        }
        Desktop desktop(runtime, catalog, base);
        app.setQuitOnLastWindowClosed(false);
        desktop.startDesktop();
        return app.exec();
    } catch (const std::exception& e) {
        QMessageBox::critical(nullptr, "Bestie 无法启动", QString::fromUtf8(e.what()));
        return 1;
    }
}
#endif
