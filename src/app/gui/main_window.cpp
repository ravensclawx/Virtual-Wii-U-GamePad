#include "app/gui/main_window.h"
#include "app/camera.h"
#include "app/gui/design.h"
#include "app/gui/dialogs.h"
#include "app/gui/keys.h"
#include "app/gui/setup_dialog.h"
#include "app/prefs.h"
#include "gamepad/gamepad.h"
#include "host/radio/usb_sta_bridge.h"
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMenuBar>
#include <QMessageBox>
#include <QTimer>
#include <QUrl>
#include <SDL3/SDL_power.h>
#include <chrono>
#include <cstdio>
#include <filesystem>

namespace app::gui {

namespace {

QString Str(const std::string& s) { return QString::fromStdString(s); }

double HostSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

} // namespace

MainWindow::MainWindow(std::string dataFolder, Settings settings)
    : dataFolder_(std::move(dataFolder)),
      settings_(std::move(settings)),
      inputCfg_(GamePadInputConfig::Load()),
      rgbaBuf_(size_t(gamepad::kScreenWidth) * gamepad::kScreenHeight * 4, 0) {
    setWindowTitle("Virtual Wii U GamePad");
    setContextMenuPolicy(Qt::NoContextMenu);

    BuildMenus();

    screen_ = new ScreenWidget(this);
    setCentralWidget(screen_);
    screen_->onMouseMotion = [this](float dp, float dy, float dt) {
        controls_.AddMouseMotion(dp, dy, dt);
    };
    screen_->onMouseMotionEnd = [this] { controls_.EndMouseMotion(); };
    screen_->onAmiiboDropped = [this](const std::string& path) { ScanAmiiboPath(path); };

    const int barH = menuBar()->isNativeMenuBar() ? 0 : menuBar()->sizeHint().height();
    resize(gamepad::kScreenWidth + 20, gamepad::kScreenHeight + barH + 20);
    ApplyDarkTitleBar(this);

    controls_.SetConfig(inputCfg_);

    audio_.Init(48000);
    audio_.SetPadPull(&gamepad::Speaker);
    ApplySettings();
    SyncHostPower();

    qApp->installEventFilter(this);
    tickTimer_ = new QTimer(this);
    connect(tickTimer_, &QTimer::timeout, this, [this] { Tick(); });
    tickTimer_->start(16);
}

MainWindow::~MainWindow() {
    if (tickTimer_) tickTimer_->stop();
    qApp->removeEventFilter(this);
    CloseAllDialogs();
    HostCamera(false, &gamepad::Camera);
    audio_.UpdateMicrophone(false, &gamepad::Microphone);
    audio_.Shutdown();
    gamepad::Stop();
    host::radio::UsbStaBridge::Instance().Stop();
}

void MainWindow::BuildMenus() {
    QMenuBar* bar = menuBar();
    const auto ctrl = [](int k) { return QKeySequence(Qt::CTRL | k); };
    const auto ctrlShift = [](int k) { return QKeySequence(Qt::CTRL | Qt::SHIFT | k); };

    auto makeCbs = [this]() -> DialogCallbacks {
        DialogCallbacks cbs;
        cbs.onSettingsChanged = [this] { ApplySettings(); };
        cbs.onConnectionChanged = [this] { ApplyConnection(); };
        cbs.onInputChanged = [this] { controls_.SetConfig(inputCfg_); };
        return cbs;
    };

    // File (Settings, About, Quit auto-merge into the native App menu on macOS)
    QMenu* file = bar->addMenu("&File");
    auto* openData = file->addAction("Open Data Folder");
    connect(openData, &QAction::triggered, this, [this] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(Str(dataFolder_)));
    });
    auto* redownload = file->addAction("Download Firmware…");
    connect(redownload, &QAction::triggered, this, [this] {
        uint32_t loc = settings_.usbWifiLocation;
        if (RunSetupAssistant(dataFolder_, false, loc, this)) {
            settings_.usbWifiLocation = loc;
            settings_.Save();
            gamepad::Stop();
            std::string err;
            if (!StartGamepad(err, 0, true)) {
                QMessageBox::warning(this, "GamePad Restart Failed", Str(err));
            }
        }
    });

    auto* settingsAct = file->addAction("Settings…");
    settingsAct->setMenuRole(QAction::PreferencesRole);
    settingsAct->setShortcut(QKeySequence::Preferences);
    settingsAct->setShortcutContext(Qt::ApplicationShortcut);
    addAction(settingsAct);
    connect(settingsAct, &QAction::triggered, this, [this, makeCbs] {
        ShowSettingsDialog(settings_, inputCfg_, makeCbs(), this);
    });

    auto* aboutAct = file->addAction("About Virtual Wii U GamePad");
    aboutAct->setMenuRole(QAction::AboutRole);
    connect(aboutAct, &QAction::triggered, this, [this] { ShowAboutDialog(this); });

    file->addSeparator();
    auto* quitAct = file->addAction("Quit");
    quitAct->setMenuRole(QAction::QuitRole);
    quitAct->setShortcut(QKeySequence::Quit);
    connect(quitAct, &QAction::triggered, this, [this] { close(); });

#ifndef __APPLE__
    QMenu* view = bar->addMenu("&View");
    fullScreenAct_ = view->addAction("Enter Full Screen");
    fullScreenAct_->setShortcuts({QKeySequence(Qt::Key_F11), QKeySequence(Qt::ALT | Qt::Key_Return)});
    fullScreenAct_->setShortcutContext(Qt::ApplicationShortcut);
    addAction(fullScreenAct_);
    connect(fullScreenAct_, &QAction::triggered, this, [this] { SetFullScreen(!isFullScreen()); });
#endif

    // GamePad (only real physical buttons + NFC)
    QMenu* pad = bar->addMenu("&GamePad");
    auto* pwr = pad->addAction("Press Power");
    pwr->setShortcut(ctrl(Qt::Key_P));
    pwr->setShortcutContext(Qt::ApplicationShortcut);
    addAction(pwr);
    connect(pwr, &QAction::triggered, this, [this] {
        const bool running = (gamepad::GetStatus().power == gamepad::PowerState::Running);
        padPowerUntil_ = HostSeconds() + (running ? 1.6 : 0.25);
    });

    auto* sync = pad->addAction("Press Sync");
    sync->setShortcut(ctrl(Qt::Key_Y));
    sync->setShortcutContext(Qt::ApplicationShortcut);
    addAction(sync);
    connect(sync, &QAction::triggered, this, [] { gamepad::PressSync(); });

    auto* tv = pad->addAction("Press TV");
    tv->setShortcut(ctrl(Qt::Key_T));
    tv->setShortcutContext(Qt::ApplicationShortcut);
    addAction(tv);
    connect(tv, &QAction::triggered, this, [] { gamepad::PressTv(); });

    pad->addSeparator();
    auto* scanAmiibo = pad->addAction("Scan amiibo…");
    scanAmiibo->setShortcut(ctrl(Qt::Key_B));
    scanAmiibo->setShortcutContext(Qt::ApplicationShortcut);
    addAction(scanAmiibo);
    connect(scanAmiibo, &QAction::triggered, this, [this] {
        const QString start = Str(prefs::Get("LastFolder.Amiibo").value_or(QDir::homePath().toStdString()));
        const QString path = QFileDialog::getOpenFileName(this, "Choose an amiibo dump (.bin)", start, "amiibo dumps (*.bin);;All files (*)");
        if (!path.isEmpty()) {
            prefs::Set("LastFolder.Amiibo", QFileInfo(path).absolutePath().toStdString());
            ScanAmiiboPath(path.toStdString());
        }
    });
    removeAmiiboAct_ = pad->addAction("Remove amiibo");
    removeAmiiboAct_->setShortcut(ctrlShift(Qt::Key_B));
    removeAmiiboAct_->setShortcutContext(Qt::ApplicationShortcut);
    removeAmiiboAct_->setEnabled(false);
    addAction(removeAmiiboAct_);
    connect(removeAmiiboAct_, &QAction::triggered, this, [this] {
        gamepad::Tag(nullptr);
        if (removeAmiiboAct_) removeAmiiboAct_->setEnabled(false);
    });
}

void MainWindow::ApplySettings() {
    audio_.SetSpeakerEnabled(settings_.speakerEnabled);
    gamepad::SetVolume(settings_.padVolume);
    gamepad::Headphones(false);
    RefreshOpenDialogs();
}

void MainWindow::SyncHostPower() {
    int secs = 0, pct = -1;
    const SDL_PowerState ps = SDL_GetPowerInfo(&secs, &pct);
    const bool onAc = (ps != SDL_POWERSTATE_ON_BATTERY);
    gamepad::Charger(onAc);
    int level = 6;
    if (!onAc && pct >= 0) {
        if (pct >= 80) level = 6;
        else if (pct >= 60) level = 5;
        else if (pct >= 40) level = 4;
        else if (pct >= 20) level = 3;
        else level = 2;
    }
    gamepad::Battery(level);
}

void MainWindow::ApplyConnection() {
    host::radio::UsbStaBridge::Instance().Stop();
    std::string err;
    if (!host::radio::UsbStaBridge::Instance().Start(settings_.usbWifiLocation, err)) {
        std::fprintf(stderr, "[APP] USB Wi-Fi start note: %s\n", err.c_str());
    }
    RefreshOpenDialogs();
}

bool MainWindow::StartGamepad(std::string& error, int mode, bool startOff) {
    const std::string padDir = (std::filesystem::path(dataFolder_) / "system" / "gamepad").string();
    ApplyConnection();
    return gamepad::Start(padDir, /*realtime=*/true, /*onAfter=*/0.0, error, mode, startOff);
}

void MainWindow::SetFullScreen(bool on) {
    if (on == isFullScreen()) return;
    if (on) {
        wasMaximized_ = isMaximized();
        if (!menuBar()->isNativeMenuBar()) menuBar()->hide();
        screen_->SetFullScreenMode(true);
        showFullScreen();
    } else {
        screen_->SetFullScreenMode(false);
        if (!menuBar()->isNativeMenuBar()) menuBar()->show();
        if (wasMaximized_) showMaximized();
        else showNormal();
    }
    if (fullScreenAct_) fullScreenAct_->setText(on ? "Exit Full Screen" : "Enter Full Screen");
}

void MainWindow::ScanAmiiboPath(const std::string& path) {
    std::string err;
    if (!gamepad::Tag(path.c_str(), &err)) {
        QMessageBox::warning(this, "Unable to scan amiibo", Str(err));
    }
    if (removeAmiiboAct_) removeAmiiboAct_->setEnabled(gamepad::TagPresent());
}

void MainWindow::Tick() {
    const bool pwrOverride = (HostSeconds() < padPowerUntil_);
    controls_.SetHostPadsEnabled(true);
    controls_.Update(keys_.data(), screen_->TouchDown(), screen_->TouchX(), screen_->TouchY(), pwrOverride);
    gamepad::SetInput(controls_.PadInput());

    if (controls_.TakePadSync()) gamepad::PressSync();
    if (controls_.TakePadTv()) gamepad::PressTv();
    if (const int steps = controls_.TakeVolumeSteps(); steps != 0) {
        gamepad::Volume(steps);
        settings_.padVolume = gamepad::VolumeSlider();
        settings_.Save();
        RefreshOpenDialogs();
    }

    const uint64_t gen = gamepad::ScreenGeneration();
    if (gen != lastScreenGen_) {
        lastScreenGen_ = gen;
        const bool powered = gamepad::Screen(rgbaBuf_.data());
        screen_->UpdateFrame(rgbaBuf_.data(), powered);
    }

    HostCamera(settings_.padCamera && gamepad::CameraOn(), &gamepad::Camera, settings_.cameraDevice);
    audio_.UpdateMicrophone(settings_.padMicrophone && gamepad::MicrophoneOn(), &gamepad::Microphone, settings_.micDevice);

    if (removeAmiiboAct_) removeAmiiboAct_->setEnabled(gamepad::TagPresent());
    if (++powerTick_ >= 120) {
        powerTick_ = 0;
        SyncHostPower();
    }
}

void MainWindow::closeEvent(QCloseEvent* e) {
    QMainWindow::closeEvent(e);
}

void MainWindow::changeEvent(QEvent* e) {
    if (e->type() == QEvent::PaletteChange || e->type() == QEvent::ApplicationPaletteChange) {
        ApplyDarkTitleBar(this);
    } else if (e->type() == QEvent::WindowStateChange) {
        const bool fs = isFullScreen();
        if (!menuBar()->isNativeMenuBar()) menuBar()->setVisible(!fs);
        screen_->SetFullScreenMode(fs);
        if (fullScreenAct_) fullScreenAct_->setText(fs ? "Exit Full Screen" : "Enter Full Screen");
    }
    QMainWindow::changeEvent(e);
}

bool MainWindow::eventFilter(QObject* o, QEvent* e) {
    const QEvent::Type t = e->type();
    if ((t == QEvent::KeyPress || t == QEvent::KeyRelease) && isActiveWindow()) {
        auto* w = qobject_cast<QWidget*>(o);
        if (w && (w == this || w == screen_)) {
            auto* k = static_cast<QKeyEvent*>(e);
            if (!k->isAutoRepeat()) {
                const int sc = ScancodeOf(*k);
                if (sc > 0 && sc < SDL_SCANCODE_COUNT) {
                    keys_[size_t(sc)] = (t == QEvent::KeyPress);
                }
            }
            return true;
        }
    }
    return QMainWindow::eventFilter(o, e);
}

} // namespace app::gui
