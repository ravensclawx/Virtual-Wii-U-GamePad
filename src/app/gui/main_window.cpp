#include "app/gui/main_window.h"
#include "air/air.h"
#include "app/camera.h"
#include "app/gui/design.h"
#include "app/gui/dialogs.h"
#include "app/gui/keys.h"
#include "app/gui/setup_dialog.h"
#include "app/prefs.h"
#include "gamepad/gamepad.h"
#include "host/radio/usb_sta_bridge.h"
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>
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
      irMonitor_(std::make_shared<IrMonitorDevice>()),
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

    connStatus_ = new QLabel("Not Connected");
    hwStatus_ = new QLabel;
    statusBar()->addWidget(connStatus_, 1);
    statusBar()->addPermanentWidget(hwStatus_);

    // Comfortable 1x GamePad size + chrome
    const int barH = menuBar()->isNativeMenuBar() ? 0 : menuBar()->sizeHint().height();
    resize(gamepad::kScreenWidth + 24, gamepad::kScreenHeight + barH + 48);
    ApplyDarkTitleBar(this);

    controls_.SetConfig(inputCfg_);
    gamepad::SetIrDevice(irMonitor_);
    if (!settings_.irLink.empty()) {
        std::string err;
        irMonitor_->ConnectUdp(settings_.irLink, err);
    }

    audio_.Init(48000);
    audio_.SetPadPull(&gamepad::Speaker);
    ApplySettings();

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
    gamepad::SetIrDevice(nullptr);
    gamepad::Stop();
    host::radio::UsbStaBridge::Instance().Stop();
    air_disconnect_udp();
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

    // File
    QMenu* file = bar->addMenu("&File");
    auto* openData = file->addAction("Open Data Folder");
    connect(openData, &QAction::triggered, this, [this] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(Str(dataFolder_)));
    });
    auto* redownload = file->addAction("Download GamePad Firmware…");
    connect(redownload, &QAction::triggered, this, [this] {
        uint32_t loc = settings_.usbWifiLocation;
        if (RunSetupAssistant(dataFolder_, false, loc, this)) {
            settings_.usbWifiLocation = loc;
            settings_.Save();
            gamepad::Stop();
            std::string err;
            if (!StartGamepad(err)) {
                QMessageBox::warning(this, "GamePad Restart Failed", Str(err));
            }
            ApplyConnection();
        }
    });
    file->addSeparator();
    auto* quitAct = file->addAction("E&xit");
    quitAct->setShortcut(QKeySequence::Quit);
    connect(quitAct, &QAction::triggered, this, [this] { close(); });

    // View
    QMenu* view = bar->addMenu("&View");
    fullScreenAct_ = view->addAction("Enter Full Screen");
    fullScreenAct_->setShortcuts({QKeySequence(Qt::Key_F11), QKeySequence(Qt::ALT | Qt::Key_Return)});
    fullScreenAct_->setShortcutContext(Qt::ApplicationShortcut);
    addAction(fullScreenAct_);
    connect(fullScreenAct_, &QAction::triggered, this, [this] { SetFullScreen(!isFullScreen()); });

    auto* scale1 = view->addAction("1× Native Size (854×480)");
    connect(scale1, &QAction::triggered, this, [this] {
        if (isFullScreen()) SetFullScreen(false);
        const int barH = menuBar()->isNativeMenuBar() ? 0 : menuBar()->sizeHint().height();
        resize(gamepad::kScreenWidth + 20, gamepad::kScreenHeight + barH + statusBar()->sizeHint().height() + 20);
    });
    auto* scale15 = view->addAction("1.5× Size (1281×720)");
    connect(scale15, &QAction::triggered, this, [this] {
        if (isFullScreen()) SetFullScreen(false);
        const int barH = menuBar()->isNativeMenuBar() ? 0 : menuBar()->sizeHint().height();
        resize(int(gamepad::kScreenWidth * 1.5) + 20, int(gamepad::kScreenHeight * 1.5) + barH + statusBar()->sizeHint().height() + 20);
    });

    // GamePad
    QMenu* pad = bar->addMenu("&GamePad");
    auto* pwr = pad->addAction("Tap Power (Wake / Quick Start)");
    pwr->setShortcut(ctrl(Qt::Key_P));
    pwr->setShortcutContext(Qt::ApplicationShortcut);
    addAction(pwr);
    connect(pwr, &QAction::triggered, this, [this] { padPowerUntil_ = HostSeconds() + 0.25; });

    auto* pwrHold = pad->addAction("Hold Power (Shut Down Wii U / Standby)");
    pwrHold->setShortcut(ctrlShift(Qt::Key_P));
    pwrHold->setShortcutContext(Qt::ApplicationShortcut);
    addAction(pwrHold);
    connect(pwrHold, &QAction::triggered, this, [this] { padPowerUntil_ = HostSeconds() + 1.6; });

    auto* qsm = pad->addAction("Open Quick Start Menu");
    qsm->setShortcut(ctrlShift(Qt::Key_Q));
    qsm->setShortcutContext(Qt::ApplicationShortcut);
    addAction(qsm);
    connect(qsm, &QAction::triggered, this, [this] {
        gamepad::PressQuickStart();
        UpdateStatusBar();
    });

    auto* standby = pad->addAction("Enter Standby (WoWL Listen)");
    connect(standby, &QAction::triggered, this, [this] {
        gamepad::EnterStandby();
        UpdateStatusBar();
    });

    pad->addSeparator();
    auto* sync = pad->addAction("Press Sync (Pair with Wii U)");
    sync->setShortcut(ctrl(Qt::Key_Y));
    sync->setShortcutContext(Qt::ApplicationShortcut);
    addAction(sync);
    connect(sync, &QAction::triggered, this, [] { gamepad::PressSync(); });

    auto* tv = pad->addAction("Press TV (IR Remote)");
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
    addAction(removeAmiiboAct_);
    connect(removeAmiiboAct_, &QAction::triggered, this, [this] {
        gamepad::Tag(nullptr);
        UpdateStatusBar();
    });

    pad->addSeparator();
    auto* irAct = pad->addAction("Infrared && Sensor Bar…");
    connect(irAct, &QAction::triggered, this, [this, makeCbs] {
        ShowInfraredDialog(settings_, irMonitor_, makeCbs(), this);
    });
    auto* resetMotion = pad->addAction("Reset Motion Orientation");
    connect(resetMotion, &QAction::triggered, this, [this] { controls_.ResetMotion(); });

    pad->addSeparator();
    headphonesAct_ = pad->addAction("Headphones Plugged In");
    headphonesAct_->setCheckable(true);
    connect(headphonesAct_, &QAction::triggered, this, [this](bool on) {
        settings_.headphones = on;
        settings_.Save();
        ApplySettings();
    });
    chargerAct_ = pad->addAction("AC Charger Connected");
    chargerAct_->setCheckable(true);
    connect(chargerAct_, &QAction::triggered, this, [this](bool on) {
        settings_.charger = on;
        settings_.Save();
        ApplySettings();
    });

    QMenu* batMenu = pad->addMenu("Battery Level");
    auto* batGrp = new QActionGroup(this);
    static const struct { const char* name; int level; } kBat[] = {
        {"Full (100%)", 6}, {"High (75%)", 5}, {"Medium (50%)", 4}, {"Low (25%)", 3}, {"Critical", 2},
    };
    for (const auto& b : kBat) {
        auto* a = batMenu->addAction(b.name);
        a->setCheckable(true);
        a->setChecked(settings_.battery == b.level);
        batGrp->addAction(a);
        const int lvl = b.level;
        connect(a, &QAction::triggered, this, [this, lvl] {
            settings_.battery = lvl;
            settings_.Save();
            ApplySettings();
        });
    }

    // Settings
    QMenu* settings = bar->addMenu("&Settings");
    adapterMenu_ = settings->addMenu("USB Wi-Fi Adapter");
    connect(adapterMenu_, &QMenu::aboutToShow, this, [this] { RebuildAdapterQuickMenu(); });
    RebuildAdapterQuickMenu();

    auto* connAct = settings->addAction("Connection…");
    connAct->setShortcut(ctrlShift(Qt::Key_N));
    connect(connAct, &QAction::triggered, this, [this, makeCbs] {
        ShowConnectionDialog(settings_, makeCbs(), this);
    });
    auto* inputAct = settings->addAction("Input…");
    inputAct->setShortcut(ctrl(Qt::Key_I));
    connect(inputAct, &QAction::triggered, this, [this, makeCbs] {
        ShowInputDialog(inputCfg_, makeCbs(), this);
    });
    auto* audioAct = settings->addAction("Audio…");
    audioAct->setShortcut(ctrlShift(Qt::Key_A));
    connect(audioAct, &QAction::triggered, this, [this, makeCbs] {
        ShowAudioDialog(settings_, makeCbs(), this);
    });
    auto* devAct = settings->addAction("Camera && Mic…");
    connect(devAct, &QAction::triggered, this, [this, makeCbs] {
        ShowDevicesDialog(settings_, makeCbs(), this);
    });

    // Help
    QMenu* help = bar->addMenu("&Help");
    auto* aboutAct = help->addAction("About Virtual Wii U GamePad");
    connect(aboutAct, &QAction::triggered, this, [this] { ShowAboutDialog(this); });
}

void MainWindow::RebuildAdapterQuickMenu() {
    if (!adapterMenu_) return;
    adapterMenu_->clear();
    auto* grp = new QActionGroup(adapterMenu_);
    const auto list = host::radio::UsbStaBridge::ListAdapters();
    const bool usbMode = (settings_.connection == ConnectionMode::UsbWifi);

    auto* autoAct = adapterMenu_->addAction("Auto-select First Supported Adapter");
    autoAct->setCheckable(true);
    autoAct->setChecked(usbMode && settings_.usbWifiLocation == 0);
    grp->addAction(autoAct);
    connect(autoAct, &QAction::triggered, this, [this] {
        settings_.connection = ConnectionMode::UsbWifi;
        settings_.usbWifiLocation = 0;
        settings_.Save();
        ApplyConnection();
    });

    adapterMenu_->addSeparator();
    if (list.empty()) {
        auto* none = adapterMenu_->addAction("No supported RTL8822BU adapters detected");
        none->setEnabled(false);
    } else {
        for (const auto& a : list) {
            const QString label = QString("%1 (%2:%3)")
                .arg(Str(a.displayName))
                .arg(a.vid, 4, 16, QChar('0'))
                .arg(a.pid, 4, 16, QChar('0'));
            auto* act = adapterMenu_->addAction(label);
            act->setCheckable(true);
            act->setChecked(usbMode && settings_.usbWifiLocation == a.locationId);
            grp->addAction(act);
            const uint32_t loc = a.locationId;
            connect(act, &QAction::triggered, this, [this, loc] {
                settings_.connection = ConnectionMode::UsbWifi;
                settings_.usbWifiLocation = loc;
                settings_.Save();
                ApplyConnection();
            });
        }
    }
}

void MainWindow::ApplySettings() {
    audio_.SetSpeakerEnabled(settings_.speakerEnabled);
    gamepad::SetVolume(settings_.padVolume);
    gamepad::Headphones(settings_.headphones);
    gamepad::Charger(settings_.charger);
    gamepad::Battery(settings_.battery);
    if (headphonesAct_) headphonesAct_->setChecked(settings_.headphones);
    if (chargerAct_) chargerAct_->setChecked(settings_.charger);
    RefreshOpenDialogs();
    UpdateStatusBar();
}

void MainWindow::ApplyConnection() {
    host::radio::UsbStaBridge::Instance().Stop();
    air_disconnect_udp();

    if (settings_.connection == ConnectionMode::UsbWifi) {
        std::string err;
        if (!host::radio::UsbStaBridge::Instance().Start(settings_.usbWifiLocation, err)) {
            std::fprintf(stderr, "[APP] USB Wi-Fi start note: %s\n", err.c_str());
        }
    } else if (settings_.connection == ConnectionMode::UdpAir) {
        air_connect_udp(settings_.udpHost.c_str(), settings_.udpPort);
    }
    RefreshOpenDialogs();
    UpdateStatusBar();
}

bool MainWindow::StartGamepad(std::string& error, int mode, bool startOff, uint8_t subParam0) {
    startMode_ = mode;
    startOff_ = startOff;
    startSubParam0_ = subParam0;
    const std::string padDir = (std::filesystem::path(dataFolder_) / "system" / "gamepad").string();
    ApplyConnection();
    const bool ok = gamepad::Start(padDir, /*realtime=*/true, /*onAfter=*/0.0, error, mode, startOff, subParam0);
    UpdateStatusBar();
    return ok;
}

void MainWindow::SetFullScreen(bool on) {
    if (on == isFullScreen()) return;
    if (on) {
        wasMaximized_ = isMaximized();
        if (!menuBar()->isNativeMenuBar()) menuBar()->hide();
        statusBar()->hide();
        screen_->SetFullScreenMode(true);
        showFullScreen();
    } else {
        screen_->SetFullScreenMode(false);
        if (!menuBar()->isNativeMenuBar()) menuBar()->show();
        statusBar()->show();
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
    UpdateStatusBar();
}

void MainWindow::Tick() {
    const bool pwrOverride = (HostSeconds() < padPowerUntil_);
    controls_.SetHostPadsEnabled(isActiveWindow() || true);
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

    // Pump screen if new frame arrived
    const uint64_t gen = gamepad::ScreenGeneration();
    if (gen != lastScreenGen_) {
        lastScreenGen_ = gen;
        const bool powered = gamepad::Screen(rgbaBuf_.data());
        screen_->UpdateFrame(rgbaBuf_.data(), powered);
    }

    // Pump host camera & microphone when requested by GamePad firmware
    HostCamera(settings_.padCamera && gamepad::CameraOn(), &gamepad::Camera, settings_.cameraDevice);
    audio_.UpdateMicrophone(settings_.padMicrophone && gamepad::MicrophoneOn(), &gamepad::Microphone, settings_.micDevice);

    if (++statusTick_ >= 30) {
        statusTick_ = 0;
        UpdateStatusBar();
    }
}

void MainWindow::UpdateStatusBar() {
    if (removeAmiiboAct_) removeAmiiboAct_->setEnabled(gamepad::TagPresent());

#ifdef __APPLE__
    constexpr const char* kMod = "Cmd";
#else
    constexpr const char* kMod = "Ctrl";
#endif

    const gamepad::Status padSt = gamepad::GetStatus();
    const auto wifiSt = host::radio::UsbStaBridge::Instance().Status();

    if (padSt.power == gamepad::PowerState::Standby) {
        if (wifiSt.active && (wifiSt.wakeListening || padSt.wakeListening)) {
            const uint8_t ch = wifiSt.wakeListening ? wifiSt.wakeChannel : padSt.wakeChannel;
            connStatus_->setText(QString("Standby · WoWL Wake Listening (Ch %1) · Tap Power (%2+P) for Quick Start Menu")
                .arg(ch).arg(kMod));
            screen_->SetPowerOverlay(
                "GamePad Standby (Quick Start Ready)",
                QString("Listening for Wii U wake on Ch %1  ·  Press %2+P for Quick Start Menu")
                    .arg(ch).arg(kMod));
        } else {
            connStatus_->setText(QString("Standby (Quick Start Ready) · Tap Power (%1+P) for Quick Start Menu").arg(kMod));
            screen_->SetPowerOverlay(
                "GamePad Standby (Quick Start Ready)",
                QString("Press %1+P to open Quick Start Menu").arg(kMod));
        }
    } else if (padSt.power == gamepad::PowerState::Off) {
        connStatus_->setText(QString("GamePad Off · Tap Power (%1+P) to Power On").arg(kMod));
        screen_->SetPowerOverlay(
            "GamePad Powered Off",
            QString("Press %1+P to power on  ·  %1+Shift+Q for Quick Start Menu").arg(kMod));
    } else {
        screen_->SetPowerOverlay({}, {});
        QString modePrefix;
        if (padSt.bootMode == 14 && padSt.subParam0 == 1) modePrefix = "Quick Start Menu · ";
        else if (padSt.bootMode == 14) modePrefix = "Waking · ";
        else if (padSt.bootMode == 5) modePrefix = "Pairing (SYNC) · ";
        else if (padSt.bootMode == 9) modePrefix = "TV Remote · ";

        if (settings_.connection == ConnectionMode::UsbWifi) {
            if (wifiSt.active && wifiSt.linked) {
                connStatus_->setText(QString("%1Wi-Fi: %2 · %3 · Ch %4 · %5 dBm")
                    .arg(modePrefix).arg(Str(wifiSt.adapterName)).arg(Str(wifiSt.ssid))
                    .arg(wifiSt.channel).arg(int(wifiSt.rssi)));
            } else if (wifiSt.active) {
                connStatus_->setText(QString("%1Wi-Fi: %2 · Searching (%3+Y to Pair)")
                    .arg(modePrefix).arg(Str(wifiSt.adapterName)).arg(kMod));
            } else if (!wifiSt.lastError.empty()) {
                connStatus_->setText(QString("%1Wi-Fi Error: %2").arg(modePrefix).arg(Str(wifiSt.lastError)));
            } else {
                connStatus_->setText(QString("%1Wi-Fi: No adapter active (Settings → Connection)").arg(modePrefix));
            }
        } else if (settings_.connection == ConnectionMode::UdpAir) {
            connStatus_->setText(QString("%1UDP: %2:%3").arg(modePrefix).arg(Str(settings_.udpHost)).arg(settings_.udpPort));
        } else {
            connStatus_->setText(QString("%1Standalone (Offline)").arg(modePrefix));
        }
    }

    QStringList tags;
    if (gamepad::TagPresent()) tags << "amiibo";
    if (gamepad::SensorBarOn()) tags << "IR Bar";
    if (gamepad::CameraOn()) tags << "Cam";
    if (gamepad::MicrophoneOn()) tags << "Mic";
    if (controls_.UsingHostMotion()) tags << "IMU";
    hwStatus_->setText(tags.join(" · "));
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
        statusBar()->setVisible(!fs);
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
