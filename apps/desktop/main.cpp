#include "starter.hpp"
#include "pet_window.hpp"
#include "plugin_page.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QCloseEvent>
#ifdef BESTIE_DESKTOP_SURFACE_TEST
#include <QMouseEvent>
#include <QAbstractButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <iostream>
#endif
#include <QMenu>
#include <QSystemTrayIcon>
#include <QTabWidget>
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

namespace {
class Desktop : public QWidget {
public:
    Desktop(bp::Runtime& runtime, st::Catalog& catalog, const QString& base)
        : runtime_(runtime), catalog_(catalog), base_(base), store_(base + "/records.json"),
          senseVoice_(base + "/models/sensevoice-small-int8") {
        setObjectName("chatWindow");
        setWindowTitle("与岚对话 · Bestie"); resize(550, 400);
        auto* chat = new QVBoxLayout(this);
        chat->setContentsMargins(18, 16, 18, 16);
        auto* heading = new QHBoxLayout;
        auto* title = new QLabel("与岚对话");
        auto font = title->font(); font.setPointSize(17); font.setBold(true); title->setFont(font);
        heading->addWidget(title); heading->addStretch();
        auto* settingsButton = new QPushButton("设置…"); settingsButton->setObjectName("chatSettings"); heading->addWidget(settingsButton);
        connect(settingsButton, &QPushButton::clicked, this, [this] { openSettings(0); });
        chat->addLayout(heading);

        preferences_.setObjectName("settingsWindow");
        preferences_.setWindowTitle("Bestie 设置"); preferences_.resize(630, 480);
        auto* preferenceLayout = new QVBoxLayout(&preferences_);
        tabs_ = new QTabWidget; preferenceLayout->addWidget(tabs_);
        auto* general = new QWidget; general->setObjectName("generalSettings");
        auto* generalLayout = new QVBoxLayout(general);
        auto* description = new QLabel("Codex 使用本机 CLI 配置，可能请求远程模型。\n本机模式不会启动 Codex；图像发送可在下方单独设置。");
        description->setWordWrap(true); generalLayout->addWidget(description);
        auto* config = new QFormLayout;
        config->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        generalLayout->addLayout(config);
        generalState_ = new QLabel; generalState_->setWordWrap(true);
        generalLayout->addWidget(generalState_);
        generalLayout->addStretch(); tabs_->addTab(general, "通用");
        plugins_ = new PluginPage(catalog_);
        tabs_->addTab(plugins_, "插件");
        plugins_->configurationChanged = [this] { updateBindings(); };
        auto* voiceSettings = new QWidget; voiceSettings->setObjectName("voiceSettings");
        auto* voiceLayout = new QVBoxLayout(voiceSettings);
        auto* voiceForm = new QFormLayout;
        voiceLayout->addLayout(voiceForm); voiceLayout->addStretch();
        tabs_->addTab(voiceSettings, "语音");
        auto* cliRow = new QHBoxLayout;
        auto detectedCli = QStandardPaths::findExecutable("codex");
#ifdef Q_OS_MACOS
        if (detectedCli.isEmpty()) {
            for (const auto& root : {QString("/Applications"), QDir::homePath() + "/Applications"}) {
                const auto path = root + "/ChatGPT.app/Contents/Resources/codex-cli/CodexCLI.app/Contents/MacOS/codex";
                if (QFileInfo(path).isExecutable()) { detectedCli = path; break; }
            }
        }
#endif
        cli_ = new QLineEdit(settings_.value("codexExecutable", detectedCli).toString());
        auto* choose = new QPushButton("选文件"); cliRow->addWidget(cli_); cliRow->addWidget(choose); config->addRow("Codex CLI", cliRow);
        connect(choose, &QPushButton::clicked, this, [this] {
            const auto path = QFileDialog::getOpenFileName(this, "选择可信的 Codex CLI 可执行文件", cli_->text());
            if (!path.isEmpty()) cli_->setText(path);
        });
        connect(cli_, &QLineEdit::textChanged, this, [this] { approved_ = false; if (busy_ || capabilityDecline_) stopTurn(); });
        connect(cli_, &QLineEdit::editingFinished, this, [this] { settings_.setValue("codexExecutable", cli_->text().trimmed()); });
        auto* voiceRow = new QHBoxLayout;
        profile_ = new QComboBox; profile_->addItem("不朗读", QString()); voiceRow->addWidget(profile_, 1);
        auto* refresh = new QPushButton("刷新"); voiceRow->addWidget(refresh);
        auto* preview = new QPushButton("试听"); voiceRow->addWidget(preview);
        voiceForm->addRow("VoiceStudio 音色", voiceRow);
        asrModel_ = new QComboBox; asrModel_->setObjectName("dictationModel");
        asrModel_->addItem("自动 · 优先 SenseVoiceSmall", QString());
        voiceForm->addRow("听写模型", asrModel_);
        asrState_ = new QLabel("正在查询本机听写模型…"); asrState_->setWordWrap(true);
        voiceForm->addRow(asrState_);
        connect(asrModel_, &QComboBox::currentIndexChanged, this, [this] {
            if (voiceSession_) stopTurn();
            settings_.setValue("dictationModel", asrModel_->currentData().toString());
            updateAsrStatus();
        });
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        auto* microphoneSettings = new QPushButton("打开麦克风隐私设置…");
        voiceForm->addRow(microphoneSettings);
        connect(microphoneSettings, &QPushButton::clicked, this, [this] {
            openPermissionSettings(st::SystemPermission::microphone, &preferences_);
        });
#endif
        voiceState_ = new QLabel("等待连接本机 VoiceStudio"); voiceState_->setWordWrap(true); voiceForm->addRow(voiceState_);
        connect(refresh, &QPushButton::clicked, this, [this] { refreshVoices(); refreshDictation(); });
        connect(profile_, &QComboBox::currentIndexChanged, this, [this] { settings_.setValue("voiceId", profileId()); });
        connect(preview, &QPushButton::clicked, this, [this] {
            if (!busy_ && !recording_) playText("你好，我是岚。很高兴见到你。", serial_);
        });
        config->addRow("", history_ = new QCheckBox("把最多 3 轮本地对话片段交给 Codex"));
        mode_ = new QComboBox; mode_->addItems({"Codex · 统一对话与任务", "仅本机 · llama.cpp"});
        mode_->setCurrentIndex(settings_.value("localMode", !QFileInfo(cli_->text()).isExecutable()).toBool() ? 1 : 0);
        config->addRow("回复模式", mode_);
        localFallback_ = new QCheckBox("Codex 在回复或执行前失败时，允许用本机模型答复");
        localFallback_->setObjectName("allowLocalFallback");
        localFallback_->setChecked(settings_.value("allowLocalFallback", false).toBool());
        config->addRow("可选回退", localFallback_);
        connect(localFallback_, &QCheckBox::toggled, this, [this](bool enabled) {
            settings_.setValue("allowLocalFallback", enabled);
        });
#if defined(Q_OS_MACOS) || defined(BESTIE_DESKTOP_SURFACE_TEST)
        automaticScreen_ = new QCheckBox("允许 Codex 按本轮请求自动查看当前窗口一次");
        automaticScreen_->setObjectName("automaticScreenObservation");
        automaticScreen_->setChecked(settings_.value("automaticScreenObservation", false).toBool());
        config->addRow("屏幕观察", automaticScreen_);
        auto* screenHint = new QLabel("只在你明确要求看屏时使用，图像会交给 CLI 配置的模型（可能是远程）；不保存截图。Bestie 在最前面时看它后面的首个普通窗口。关闭后恢复预览和逐次确认。");
        screenHint->setWordWrap(true);
        config->addRow(screenHint);
        connect(automaticScreen_, &QCheckBox::toggled, this, [this](bool enabled) {
            settings_.setValue("automaticScreenObservation", enabled);
            if (!enabled && pendingCapability_ == "screen") declineCapability();
        });
#endif
        connect(mode_, &QComboBox::currentIndexChanged, this, [this] { settings_.setValue("localMode", onlyLocal()); stopTurn(); });
        auto* offlineRow = new QHBoxLayout;
        auto* offline = new QPushButton("选择本地模型…"); offlineRow->addWidget(offline);
#ifdef Q_OS_MACOS
        auto* reuse = new QPushButton("使用阿角的离线模型…"); offlineRow->addWidget(reuse);
        connect(reuse, &QPushButton::clicked, this, [this] {
            const auto bundle = QFileDialog::getExistingDirectory(this, "选择你信任的阿角语音.app（只引用模型，不复制数据）",
                "/Applications", QFileDialog::ShowDirsOnly | QFileDialog::DontUseNativeDialog);
            if (bundle.isEmpty()) return;
            setLocalFiles(bundle + "/Contents/Helpers/llama-server", bundle + "/Contents/Resources/runtime/Qwen3-0.6B-Q8_0.gguf");
        });
#endif
        config->addRow("离线", offlineRow);
        connect(offline, &QPushButton::clicked, this, [this] {
            const auto selected = QFileDialog::getOpenFileName(this, "选择已验证的 llama-server 可执行文件", localExe());
            if (selected.isEmpty()) return;
            const auto model = QFileDialog::getOpenFileName(this, "选择本机 GGUF 模型", localWeights(), "GGUF (*.gguf)");
            if (!model.isEmpty()) setLocalFiles(selected, model);
        });
        transcript_ = new QPlainTextEdit; transcript_->setReadOnly(true); transcript_->setMaximumBlockCount(300); chat->addWidget(transcript_, 1);
        auto* inputRow = new QHBoxLayout; chat->addLayout(inputRow);
        input_ = new QLineEdit; input_->setMaxLength(1500); input_->setPlaceholderText("输入一句话，或 /挥手…"); inputRow->addWidget(input_);
        auto* send = new QPushButton("发送"); inputRow->addWidget(send);
        auto* stop = new QPushButton("停止"); inputRow->addWidget(stop);
        connect(send, &QPushButton::clicked, this, [this] { sendTurn(); });
        connect(input_, &QLineEdit::returnPressed, this, [this] { sendTurn(); });
        connect(stop, &QPushButton::clicked, this, [this] { stopTurn(); });
        auto* actions = new QHBoxLayout; chat->addLayout(actions);
        mic_ = new QPushButton("语音对话"); mic_->setObjectName("voiceConversation"); actions->addWidget(mic_);
        connect(mic_, &QPushButton::clicked, this, [this] {
            if (voiceSession_) { stopTurn(); return; }
            const auto blocked = asrBlockedReason();
            if (!blocked.isEmpty()) {
                openSettings(st::Dictation::speechDetectionAvailable() && !catalog_.bound("sensevoice") ? 1 : 2);
                status_->setText(blocked);
                return;
            }
            if (!approveTextProvider()) return;
            stopTurn(); voiceSession_ = true; mic_->setText("结束语音");
            voiceAsr_ = dictationModel(); usingSenseVoice_ = voiceAsr_ == senseId;
            listenForTurn(serial_);
        });
        auto* more = new QPushButton("更多…"); actions->addWidget(more); actions->addStretch();
        auto* tools = new QMenu(more);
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
        pet_.openChat = [this] { openChat(); };
        pet_.openMenu = [this](const QPoint& at) { makeMenu(false)->popup(at); };
        pet_.moved = [this](const QPoint& point) { settings_.setValue("petPosition", point); };
        if (QSystemTrayIcon::isSystemTrayAvailable()) {
            tray_ = new QSystemTrayIcon(makeTrayIcon(), this);
            tray_->setToolTip("Bestie · 岚");
            tray_->setContextMenu(makeMenu(true));
            connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    if (!pet_.isVisible()) showPet(); else openChat();
                }
            });
            tray_->show();
        }
        connect(&preferences_, &QDialog::finished, this, [this] {
            if (!tray_ && !pet_.isVisible() && !isVisible()) openChat();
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
        mode_->setCurrentIndex(0);
        approved_ = busy_ = true;
        requestScreen(serial_, *catalog_.bound("screen"), *catalog_.bound("codex"), std::move(reply));
    }
    void testCancel() { stopTurn(); }
    void testManualLocalPreview() { mode_->setCurrentIndex(1); previewScreen(); }
    void testRefreshBindings() { updateBindings(); }
    void testAppConsent(st::CodexBridge::AppResult reply, QString app = "Calculator") {
        mode_->setCurrentIndex(0);
        approved_ = busy_ = true;
        requestAppLaunch(serial_, *catalog_.bound("computer"), *catalog_.bound("codex"), app, std::move(reply));
    }
    void testDiagnosticConsent(std::function<void(QString)> reply) {
        mode_->setCurrentIndex(0);
        approved_ = busy_ = true;
        requestDiagnostic(serial_, *catalog_.bound("diagnostic"), *catalog_.bound("codex"), st::Diagnostic::disk, std::move(reply));
    }
    void testBrowserNavigation(const bp::Runtime::Ticket& capability, QUrl url, st::CodexBridge::AppResult reply) {
        mode_->setCurrentIndex(0);
        approved_ = busy_ = true;
        requestBrowserNavigation(serial_, capability, *catalog_.bound("codex"), std::move(url), std::move(reply));
    }
    void testMarkdownConsent(const bp::Runtime::Ticket& capability, QString name, std::function<void(QString)> reply) {
        mode_->setCurrentIndex(0);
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
        if (voiceSession_ || busy_ || capabilityDecline_) stopTurn();
        if (!tray_ && !pet_.isVisible() && !preferences_.isVisible()) openSettings(1);
        QWidget::closeEvent(event);
    }
    static QIcon makeTrayIcon() {
        QPixmap icon(36, 36); icon.fill(Qt::transparent);
        QPainter painter(&icon); painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen); painter.setBrush(QColor("#3f7368")); painter.drawRoundedRect(QRectF(3,5,30,26), 10,10);
        painter.setBrush(QColor("#e4f4e8")); painter.drawEllipse(QRectF(12,15,4,4)); painter.drawEllipse(QRectF(21,15,4,4));
        return QIcon(icon);
    }
    void openChat() { showNormal(); raise(); activateWindow(); input_->setFocus(); }
    void openSettings(int tab) {
        if (tab == 1) plugins_->reload();
        if (tab == 2) refreshDictation();
        tabs_->setCurrentIndex(tab);
        preferences_.showNormal(); preferences_.raise(); preferences_.activateWindow();
    }
    QMenu* makeMenu(bool persistent) {
        auto* menu = new QMenu(this);
        if (!persistent) menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->addAction("对话…", this, [this] { openChat(); });
        menu->addSeparator();
        menu->addAction("设置…", this, [this] { openSettings(0); });
        menu->addAction("插件…", this, [this] { openSettings(1); });
        auto* visibility = menu->addAction("隐藏角色", this, [this] {
            if (!catalog_.bound("avatar")) { openSettings(1); return; }
            if (pet_.isVisible() && tray_) { pet_.hide(); settings_.setValue("petHidden", true); }
            else showPet();
        });
        connect(menu, &QMenu::aboutToShow, this, [this, visibility] {
            const bool available = catalog_.bound("avatar").has_value();
            visibility->setText(!available ? "管理外观插件…" : pet_.isVisible() ? "隐藏角色" : "显示角色");
            visibility->setEnabled(!available || !pet_.isVisible() || tray_);
        });
        menu->addSeparator();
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
        pet_.setAvailable(avatar, catalog_.bound("motion").has_value());
        if (!avatar) pet_.hide();
        else if (started_ && !pet_.isVisible() && !settings_.value("petHidden").toBool()) showPet(false);
        const bool voice = catalog_.bound("voice").has_value();
        if (!voice) voiceState_->setText("VoiceStudio 插件已停用");
        armCleanup("codex", [this] { codex_.stop(); shell_.stop(); cancelUi("codex"); approved_ = false; });
        armCleanup("voice", [this] {
            voice_.stop(); playing_ = false;
            if (!usingSenseVoice_) endVoiceSession();
            else resumeVoiceWhenReady(serial_);
            if (!busy_ && !voiceSession_) { pet_.setAction(st::AvatarAction::neutral); status_->setText("VoiceStudio 插件已停用"); }
        });
        armCleanup("sensevoice", [this] {
            if (usingSenseVoice_) endVoiceSession();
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
        shell_.run(cli_->text().trimmed(), command, [this, active, op, reply](bool success, QString text) {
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
    bool onlyLocal() const { return mode_->currentIndex() == 1; }
    QString localExe() const { return settings_.value("localExecutable", QStandardPaths::findExecutable("llama-server")).toString(); }
    QString localWeights() const { return settings_.value("localWeights").toString(); }
    void setLocalFiles(const QString& exe, const QString& weights) {
        if (!QFileInfo(exe).isFile() || !QFileInfo(exe).isExecutable() || !QFileInfo(weights).isFile()) {
            generalState_->setText("所选位置没有找到 llama-server 和 GGUF；如复用阿角，请选择完整的 .app"); return;
        }
        stopTurn(); localModel_.shutdown(); settings_.setValue("localExecutable", exe); settings_.setValue("localWeights", weights);
        generalState_->setText("已配置本地模型；下次发送时加载");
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
        QString text = active.isEmpty() ? QString("当前没有可用的听写插件。") : "听写选择：" + dictationLabel(active);
        const auto blocked = asrBlockedReason();
        mic_->setToolTip(blocked);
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
        if (senseReady()) asrModel_->addItem(dictationLabel(senseId), senseId);
        if (catalog_.bound("voice")) {
            for (const auto& entry : asrModels_) {
                const auto model = entry.toObject();
                const auto id = model.value("id").toString();
                if (model.value("installed").toBool()) asrModel_->addItem("VoiceStudio · " + dictationLabel(id), id);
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
        mic_->setText("语音对话");
    }
    bool localReady() const {
        return catalog_.bound("offline") && QFileInfo(localExe()).isExecutable() && QFileInfo(localWeights()).isFile();
    }
    bool approveTextProvider() {
        if (onlyLocal()) {
            if (localReady()) return true;
            status_->setText("请先在设置中配置 llama-server 和 GGUF"); return false;
        }
        if (!catalog_.bound("codex")) {
            if (localFallback_->isChecked() && localReady()) return true;
            status_->setText("Codex 未启用，请检查插件设置，或显式切换到仅本机模式"); return false;
        }
        if (!approved_) {
            QString notice = "本轮文字（包括语音转成的文字）和你勾选的本地历史会交给 CLI 配置的提供商，可能是远程服务。麦克风原始音频仅由选中的本机听写插件处理，不交给 Codex。";
            if (st::codexShellAvailable() && catalog_.bound("shell")) notice += "\n已启用沙箱 Bash：命令在本轮临时工作区运行，不能联网或访问真实桌面，输出交给 Codex。";
            if (catalog_.bound("computer")) notice += "\nCodex 可按你的明确要求打开应用或网址；这不授权它读取网页或操作账户。";
            if (automaticScreenAllowed()) notice += "\n已启用自动看屏：你明确要求时，当前窗口的一张画面也会交给该提供商，不再逐次确认。";
            if (QMessageBox::question(this, "连接 Codex", notice + "\n继续？") != QMessageBox::Yes) return false;
            approved_ = true; settings_.setValue("codexExecutable", cli_->text().trimmed());
        }
        return true;
    }
    void resumeVoiceWhenReady(quint64 id, int delay = 0) {
        if (!voiceSession_ || id != serial_ || busy_ || voice_.hasPendingAudio() || recording_) return;
        QTimer::singleShot(delay, this, [this, id] {
            if (id == serial_ && voiceSession_ && !busy_ && !voice_.hasPendingAudio() && !recording_) listenForTurn(id);
        });
    }
    void listenForTurn(quint64 id) {
        if (id != serial_ || !voiceSession_ || recording_) return;
        const auto ticket = catalog_.bound(usingSenseVoice_ ? "sensevoice" : "voice");
        if (!ticket || voiceAsr_.isEmpty()) { endVoiceSession(); return; }
        recording_ = true;
        status_->setText("正在准备麦克风…");
        const auto model = voiceAsr_;
        st::Dictation::LocalDecode local;
        if (usingSenseVoice_) local = [this, ticket = *ticket](QByteArray audio, st::Dictation::Result done) {
            if (!runtime_.publish(ticket, [] {})) return;
            senseVoice_.decode(std::move(audio), std::move(done));
        };
        dictation_.listen([this, id, ticket = *ticket](QString text, QString error, bool recoverable) {
            if (id != serial_ || !voiceSession_ || !runtime_.publish(ticket, [] {})) return;
            recording_ = false;
            if (!error.isEmpty()) {
                if (recoverable && retryVoice_++ < 2) {
                    status_->setText(error + " · 正在恢复监听");
                    resumeVoiceWhenReady(id, retryVoice_ == 1 ? 200 : 500);
                } else { endVoiceSession(); status_->setText(error); }
                return;
            }
            retryVoice_ = 0;
            sendTurn({}, {}, std::move(text));
        }, [this, id] {
            if (id == serial_) offerPermissionSettings(st::SystemPermission::microphone);
        }, [this, id, label = dictationLabel(model)](st::Dictation::Phase phase) {
            if (id != serial_ || !voiceSession_) return;
            using enum st::Dictation::Phase;
            if (phase == listening) status_->setText("正在听 · " + label + " · 说完自动发送");
            else if (phase == speech) status_->setText("正在听你说话…");
            else status_->setText("正在识别 · " + label + "…");
        }, model, std::move(local));
    }
    void stopTurn() {
        ++serial_; busy_ = false; playing_ = false; turnSlot_ = {}; codex_.stop(); shell_.stop(); dismissCapability(); localModel_.stop(); voice_.stop(); endVoiceSession();
        animate(st::AvatarAction::neutral);
        status_->setText("已停止");
    }
    void sendTurn(QByteArray approvedImage = {}, QString visualQuestion = {}, QString spoken = {}) {
        const bool visual = !approvedImage.isEmpty();
        const bool fromVoice = !spoken.isEmpty();
        const auto text = visual ? visualQuestion.trimmed() : fromVoice ? spoken.trimmed() : input_->text().trimmed();
        if (text.isEmpty()) return;
        if (!visual && !fromVoice && text == "/挥手" && catalog_.bound("motion")) {
            if (const auto action = st::parseAvatarAction({{"action", "wave"}})) animate(*action);
            input_->clear(); status_->setText("动作来源：本机角色动作插件"); return;
        }
        if (visual && onlyLocal()) { status_->setText("仅本机模式不会发送截图"); return; }
        const auto codex = catalog_.bound("codex");
        const auto offline = catalog_.bound("offline");
        const bool canUseLocal = localReady();
        if (visual && !codex) { status_->setText("未绑定 Codex"); return; }
        if (!visual && !approveTextProvider()) { if (fromVoice) endVoiceSession(); return; }
        if (!fromVoice) stopTurn();
        else { ++serial_; voice_.stop(); playing_ = false; }
        const auto id = serial_;
        busy_ = true;
        if (!visual && !fromVoice) input_->clear();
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
        auto finish = [this, id, text, visual, capabilityRequested, speech, submit](QString answer, QString error, QString source) {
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
                return;
            }
            speech->finish(submit); voice_.end();
            if (const auto cue = st::takeAvatarCue(answer); cue && !playing_) animate(*cue);
            if (answer.isEmpty()) { status_->setText("没有收到可显示的正文"); return; }
            last_ = answer; transcript_->appendPlainText("Bestie：" + answer);
            source_->setText("回复来源：" + source);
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
        if (onlyLocal()) { useLocal("仅本机"); return; }
        if (!codex) { useLocal("本地备用"); return; } // Provider approval already checked opt-in and availability.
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
        codex_.start(cli_->text().trimmed(), base_ + "/codex-scratch", text, history_->isChecked() ? memory : QJsonArray{},
            [this, id, t = *codex, visual, canUseLocal, useLocal, finish, speech, codexSource, capabilityRequested](QString answer, QString error) {
                if (id != serial_ || !runtime_.publish(t, [] {})) return;
                if (!error.isEmpty() && speech->mayFallback(canUseLocal && localFallback_->isChecked(), visual || *capabilityRequested)) {
                    *speech = {}; // Discard the unsent Codex tail before the first local delta.
                    useLocal("本地备用"); return;
                }
                finish(answer, error, codexSource);
            }, std::move(approvedImage), [t = *codex, codexSource, feed](const QString& delta) { feed(t, delta, codexSource); },
            std::move(observe), fromVoice, std::move(openApp), std::move(diagnose), std::move(openUrl), std::move(createMarkdown), std::move(runShell));
    }
    st::VoiceStudio::Status voiceStatus(quint64 id, bp::Runtime::Ticket ticket) {
        return [this, id, t = std::move(ticket)](QString status, bool audible) {
            if (id != serial_ || !runtime_.publish(t, [] {})) return;
            playing_ = audible;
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
        const QString retry = permission == microphone ? "授权后再点一次「语音对话」。仍可用文字对话。"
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
    QPushButton* mic_{};
    PetWindow pet_;
    QDialog preferences_;
    QTabWidget* tabs_{};
    PluginPage* plugins_{};
    QSystemTrayIcon* tray_{};
    std::set<std::string> armed_;
    QLineEdit *cli_{}, *input_{};
    QPointer<QDialog> capabilityDialog_;
    std::function<void()> capabilityDecline_;
    st::CancelScreenSelection cancelScreenSelection_;
    std::string_view pendingCapability_;
    quint64 capabilityOperation_{};
    QComboBox *profile_{}, *mode_{}, *asrModel_{};
    QJsonArray asrModels_;
    QCheckBox *history_{}, *automaticScreen_{}, *localFallback_{};
    QPlainTextEdit* transcript_{};
    QLabel *status_{}, *source_{}, *voiceState_{}, *generalState_{}, *asrState_{};
    QString last_, voiceAsr_;
    bool usingSenseVoice_{};
    quint64 serial_{};
    std::string_view turnSlot_;
    bool approved_{}, busy_{}, recording_{}, started_{}, playing_{}, voiceSession_{};
    int retryVoice_{};
};
}

#ifdef BESTIE_DESKTOP_SURFACE_TEST
int main(int argc, char** argv) {
    QApplication app(argc, argv);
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
        auto* pet = visible("desktopPet");
        check(pet && !visible("settingsWindow") && !visible("chatWindow"), "startup should show only the pet");
        check(pet->testAttribute(Qt::WA_TranslucentBackground) && pet->windowFlags().testFlag(Qt::FramelessWindowHint), "pet is not transparent/frameless");
        const QPointF local(80, 85);
        const auto global = pet->mapToGlobal(local.toPoint());
        QMouseEvent right(QEvent::MouseButtonRelease, local, global, Qt::RightButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(pet, &right);
        app.processEvents();
        QMenu* menu = nullptr;
        for (auto* widget : app.topLevelWidgets()) if (auto* m = qobject_cast<QMenu*>(widget); m && m->isVisible()) menu = m;
        check(menu != nullptr, "right-click did not expose the pet menu");
        for (auto* action : menu->actions()) if (action->text() == "插件…") { action->trigger(); break; }
        menu->close(); app.processEvents();
        auto* settings = visible("settingsWindow");
        check(settings && !visible("chatWindow"), "plugins must open settings, not chat");
        auto* tab = settings->findChild<QTabWidget*>();
        auto* list = settings->findChild<QTreeWidget*>("installedPlugins");
        check(tab && tab->currentWidget()->objectName() == "pluginPage" && list && list->topLevelItemCount() == 12, "inventory missing or wrong page");
        if (argc == 2) settings->grab().save(QString::fromLocal8Bit(argv[1]));
        settings->close();
        QMouseEvent leftDown(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent leftUp(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(pet, &leftDown); QApplication::sendEvent(pet, &leftUp); app.processEvents();
        check(visible("chatWindow") && !visible("settingsWindow") && !desktop.findChild<QComboBox*>(), "chat should not contain settings");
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
        auto* mic = desktop.findChild<QPushButton*>("voiceConversation");
        auto* chatStatus = desktop.findChild<QLabel*>("chatStatus");
        check(mic && chatStatus && mic->isEnabled(), "missing ASR diagnostics entry point");
        mic->click(); app.processEvents();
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
