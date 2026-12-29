#include "app/gui/dialogs.h"
#include "app/audio.h"
#include "app/camera.h"
#include "app/gui/design.h"
#include "gamepad/gamepad.h"
#include "host/radio/usb_sta_bridge.h"
#include <QAbstractItemView>
#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace app::gui {

namespace {

QString Str(const std::string& s) { return QString::fromStdString(s); }

QDialog* MakeDialog(const char* name, const QString& title, QWidget* content, QWidget* parent) {
    auto* w = new QDialog(parent, Qt::Window | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
    w->setObjectName(name);
    w->setWindowTitle(title);
    w->setAttribute(Qt::WA_DeleteOnClose, false);
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(ScrollBody(content));
    FitDialog(w);
    if (parent) w->move(parent->frameGeometry().center() - w->rect().center());
    ApplyDarkTitleBar(w);
    return w;
}

QComboBox* MakeCombo(int width = 260) {
    auto* c = new QComboBox;
    c->setFixedWidth(width);
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    return c;
}

// ---- Connection (USB Wi-Fi Adapter Selector + Real Wii U / UDP / Offline)
class ConnectionDialog {
public:
    ConnectionDialog(Settings& settings, DialogCallbacks cbs, QWidget* parent)
        : settings_(settings), cbs_(std::move(cbs)) {
        auto* form = new Form(510);

        form->Section("Console Link");
        mode_ = MakeCombo(270);
        mode_->addItem("Real Wii U (5 GHz USB Wi-Fi)", int(ConnectionMode::UsbWifi));
        mode_->addItem("Virtual Wii U (UDP Network)", int(ConnectionMode::UdpAir));
        mode_->addItem("Standalone (Offline)", int(ConnectionMode::Offline));
        form->Row("Mode", mode_);

        form->Section("5 GHz USB Wi-Fi Adapter");
        adapter_ = MakeCombo(240);
        refreshBtn_ = new QPushButton("Refresh");
        form->Row("USB Adapter", {adapter_, refreshBtn_});

        reconnectBtn_ = new QPushButton("Apply && Reconnect");
        form->Row("Radio", reconnectBtn_);

        statusLabel_ = new QLabel("Idle");
        statusLabel_->setWordWrap(true);
        statusLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->Row("Status", statusLabel_);

        form->Footer("Select the 5 GHz USB Wi-Fi adapter (RTL8822BU, e.g. NETGEAR A6150) attached to your PC/hub. "
                     "On Linux, install resources/99-virtual-wii-u-gamepad.rules to allow non-root USB access.");

        form->Section("Virtual Wii U (UDP Network)");
        udpHost_ = new QLineEdit;
        udpHost_->setFixedWidth(180);
        udpHost_->setPlaceholderText("127.0.0.1");
        udpPort_ = new QSpinBox;
        udpPort_->setRange(1, 65535);
        udpPort_->setFixedWidth(84);
        form->Row("Host && Port", {udpHost_, udpPort_});
        form->Footer("Used only when Mode is set to Virtual Wii U (UDP Network).");

        QObject::connect(refreshBtn_, &QPushButton::clicked, adapter_, [this] { RefreshAdapters(); });
        QObject::connect(mode_, &QComboBox::activated, mode_, [this] { ApplyAndNotify(); });
        QObject::connect(adapter_, &QComboBox::activated, adapter_, [this] { ApplyAndNotify(); });
        QObject::connect(reconnectBtn_, &QPushButton::clicked, reconnectBtn_, [this] { ApplyAndNotify(); });

        window_ = MakeDialog("connectionWindow", "Connection", form, parent);
        auto* timer = new QTimer(window_);
        QObject::connect(timer, &QTimer::timeout, window_, [this] {
            if (window_->isVisible() && !adapter_->view()->isVisible()) RefreshStatus();
        });
        timer->start(1500);
    }

    void Refresh() {
        refreshing_ = true;
        const int idx = mode_->findData(int(settings_.connection));
        mode_->setCurrentIndex(idx >= 0 ? idx : 0);
        udpHost_->setText(Str(settings_.udpHost));
        udpPort_->setValue(settings_.udpPort);
        RefreshAdapters();
        RefreshStatus();
        refreshing_ = false;
    }

    QDialog* window_ = nullptr;

private:
    void RefreshAdapters() {
        const bool wasRef = refreshing_;
        refreshing_ = true;
        const auto list = host::radio::UsbStaBridge::ListAdapters();
        adapter_->clear();
        adapter_->addItem("Auto-select First Supported Adapter", 0u);
        int select = 0;
        for (const auto& a : list) {
            const QString label = QString("%1 (%2:%3 · 0x%4)")
                .arg(Str(a.displayName))
                .arg(a.vid, 4, 16, QChar('0'))
                .arg(a.pid, 4, 16, QChar('0'))
                .arg(a.locationId, 0, 16);
            adapter_->addItem(label, a.locationId);
            if (settings_.usbWifiLocation != 0 && a.locationId == settings_.usbWifiLocation) {
                select = adapter_->count() - 1;
            }
        }
        if (settings_.usbWifiLocation != 0 && select == 0) {
            adapter_->addItem(QString("Saved Adapter 0x%1 (Not Plugged In)").arg(settings_.usbWifiLocation, 0, 16),
                              settings_.usbWifiLocation);
            select = adapter_->count() - 1;
        }
        adapter_->setCurrentIndex(select);
        refreshing_ = wasRef;
    }

    void RefreshStatus() {
        const bool usbMode = (settings_.connection == ConnectionMode::UsbWifi);
        const bool udpMode = (settings_.connection == ConnectionMode::UdpAir);
        adapter_->setEnabled(usbMode);
        refreshBtn_->setEnabled(usbMode);
        udpHost_->setEnabled(udpMode);
        udpPort_->setEnabled(udpMode);

        if (usbMode) {
            const auto st = host::radio::UsbStaBridge::Instance().Status();
            if (st.active && st.linked) {
                statusLabel_->setText(QString("Connected to %1 (Ch %2, %3 dBm)")
                                      .arg(Str(st.ssid)).arg(st.channel).arg(int(st.rssi)));
            } else if (st.active) {
                statusLabel_->setText(QString("Ready on %1 — Press SYNC to pair or power on Wii U")
                                      .arg(Str(st.adapterName)));
            } else if (!st.lastError.empty()) {
                statusLabel_->setText(Str(st.lastError));
            } else {
                statusLabel_->setText("Radio not started");
            }
        } else if (udpMode) {
            statusLabel_->setText(QString("UDP %1:%2").arg(Str(settings_.udpHost)).arg(settings_.udpPort));
        } else {
            statusLabel_->setText("Offline / Standalone");
        }
    }

    void ApplyAndNotify() {
        if (refreshing_) return;
        settings_.connection = ConnectionMode(mode_->currentData().toInt());
        settings_.usbWifiLocation = adapter_->currentData().toUInt();
        settings_.udpHost = udpHost_->text().trimmed().toStdString();
        if (settings_.udpHost.empty()) settings_.udpHost = "127.0.0.1";
        settings_.udpPort = udpPort_->value();
        settings_.Save();
        if (cbs_.onConnectionChanged) cbs_.onConnectionChanged();
        RefreshStatus();
    }

    Settings& settings_;
    DialogCallbacks cbs_;
    QComboBox *mode_ = nullptr, *adapter_ = nullptr;
    QPushButton *refreshBtn_ = nullptr, *reconnectBtn_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QLineEdit* udpHost_ = nullptr;
    QSpinBox* udpPort_ = nullptr;
    bool refreshing_ = false;
};

// ---- Audio
class AudioDialog {
public:
    AudioDialog(Settings& settings, DialogCallbacks cbs, QWidget* parent)
        : settings_(settings), cbs_(std::move(cbs)) {
        auto* form = new Form(460);
        form->Section("GamePad Speaker");
        speakerOn_ = new Switch;
        form->Row("Speaker Output", speakerOn_);

        volSlider_ = new QSlider(Qt::Horizontal);
        volSlider_->setRange(0, 255);
        volSlider_->setFixedWidth(180);
        volLabel_ = new QLabel("100%");
        volLabel_->setMinimumWidth(44);
        volLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->Row("Volume Slider", {volSlider_, volLabel_});

        headphones_ = new Switch;
        form->Row("Headphones Plugged In", headphones_);
        form->Footer("Adjusts the GamePad's hardware volume slider and headphone jack switch.");

        QObject::connect(speakerOn_, &QAbstractButton::toggled, speakerOn_, [this] { Changed(); });
        QObject::connect(volSlider_, &QSlider::valueChanged, volSlider_, [this] { Changed(); });
        QObject::connect(headphones_, &QAbstractButton::toggled, headphones_, [this] { Changed(); });

        window_ = MakeDialog("audioWindow", "Audio", form, parent);
    }

    void Refresh() {
        refreshing_ = true;
        speakerOn_->setChecked(settings_.speakerEnabled);
        volSlider_->setValue(settings_.padVolume);
        volLabel_->setText(QString("%1%").arg(int(std::lround(settings_.padVolume / 255.0 * 100.0))));
        volSlider_->setEnabled(settings_.speakerEnabled);
        headphones_->setChecked(settings_.headphones);
        refreshing_ = false;
    }

    QDialog* window_ = nullptr;

private:
    void Changed() {
        if (refreshing_) return;
        settings_.speakerEnabled = speakerOn_->isChecked();
        settings_.padVolume = volSlider_->value();
        settings_.headphones = headphones_->isChecked();
        volLabel_->setText(QString("%1%").arg(int(std::lround(settings_.padVolume / 255.0 * 100.0))));
        volSlider_->setEnabled(settings_.speakerEnabled);
        settings_.Save();
        if (cbs_.onSettingsChanged) cbs_.onSettingsChanged();
    }

    Settings& settings_;
    DialogCallbacks cbs_;
    Switch *speakerOn_ = nullptr, *headphones_ = nullptr;
    QSlider* volSlider_ = nullptr;
    QLabel* volLabel_ = nullptr;
    bool refreshing_ = false;
};

// ---- Camera & Microphone
class DevicesDialog {
public:
    DevicesDialog(Settings& settings, DialogCallbacks cbs, QWidget* parent)
        : settings_(settings), cbs_(std::move(cbs)) {
        auto* form = new Form(480);
        form->Section("GamePad Camera & Microphone");
        camera_ = MakeCombo(250);
        form->Row("Camera", camera_);
        mic_ = MakeCombo(250);
        form->Row("Microphone", mic_);
        form->Footer("Choose which host webcam and microphone feed the emulated GamePad when a Wii U title activates them.");

        QObject::connect(camera_, &QComboBox::activated, camera_, [this] {
            if (refreshing_) return;
            const QVariant v = camera_->currentData();
            settings_.padCamera = !v.isNull();
            settings_.cameraDevice = v.isNull() ? std::string() : v.toString().toStdString();
            settings_.Save();
            if (cbs_.onSettingsChanged) cbs_.onSettingsChanged();
        });
        QObject::connect(mic_, &QComboBox::activated, mic_, [this] {
            if (refreshing_) return;
            const QVariant v = mic_->currentData();
            settings_.padMicrophone = !v.isNull();
            settings_.micDevice = v.isNull() ? std::string() : v.toString().toStdString();
            settings_.Save();
            if (cbs_.onSettingsChanged) cbs_.onSettingsChanged();
        });

        window_ = MakeDialog("devicesWindow", "Camera & Mic", form, parent);
    }

    void Refresh() {
        refreshing_ = true;
        camera_->clear();
        camera_->addItem("Disabled", QVariant());
        camera_->addItem("Default", QString());
        int camIdx = settings_.padCamera ? 1 : 0;
        for (const auto& name : ListCameras()) {
            const QString qn = Str(name);
            camera_->addItem(qn, qn);
            if (settings_.padCamera && !settings_.cameraDevice.empty() && settings_.cameraDevice == name) {
                camIdx = camera_->count() - 1;
            }
        }
        camera_->setCurrentIndex(camIdx);

        mic_->clear();
        mic_->addItem("Disabled", QVariant());
        mic_->addItem("Default", QString());
        int micIdx = settings_.padMicrophone ? 1 : 0;
        for (const auto& name : Audio::ListMicrophones()) {
            const QString qn = Str(name);
            mic_->addItem(qn, qn);
            if (settings_.padMicrophone && !settings_.micDevice.empty() && settings_.micDevice == name) {
                micIdx = mic_->count() - 1;
            }
        }
        mic_->setCurrentIndex(micIdx);
        refreshing_ = false;
    }

    QDialog* window_ = nullptr;

private:
    Settings& settings_;
    DialogCallbacks cbs_;
    QComboBox *camera_ = nullptr, *mic_ = nullptr;
    bool refreshing_ = false;
};

// ---- Infrared Monitor & UDP Bridge
class InfraredDialog {
public:
    InfraredDialog(Settings& settings, std::shared_ptr<IrMonitorDevice> ir, DialogCallbacks cbs, QWidget* parent)
        : settings_(settings), ir_(std::move(ir)), cbs_(std::move(cbs)) {
        auto* root = new QWidget;
        auto* vl = new QVBoxLayout(root);
        vl->setContentsMargins(0, 0, 0, 12);
        vl->setSpacing(8);

        auto* form = new Form(500);
        form->Section("Infrared Port & Sensor Bar");
        sensorBarLabel_ = new QLabel("Off");
        form->Row("Sensor Bar LEDs", sensorBarLabel_);

        irSpec_ = new QLineEdit;
        irSpec_->setFixedWidth(210);
        irSpec_->setPlaceholderText("52001:127.0.0.1:52002");
        connectBtn_ = new QPushButton("Connect");
        form->Row("UDP IrDA Bridge", {irSpec_, connectBtn_});
        form->Footer("Press TV (Ctrl+T) to use the built-in TV Remote IR transmitter, or bridge IrDA bytes over UDP to another device.");
        vl->addWidget(form);

        auto* logWrap = new QHBoxLayout;
        logWrap->setContentsMargins(20, 0, 20, 0);
        log_ = new QPlainTextEdit;
        log_->setReadOnly(true);
        log_->setMinimumHeight(140);
        log_->setPlaceholderText("IR transmitter & IrDA activity will appear here…");
        logWrap->addWidget(log_);
        vl->addLayout(logWrap);

        QObject::connect(connectBtn_, &QPushButton::clicked, connectBtn_, [this] {
            if (!ir_) return;
            if (ir_->UdpConnected()) {
                ir_->DisconnectUdp();
                settings_.irLink.clear();
            } else {
                const std::string spec = irSpec_->text().trimmed().toStdString();
                std::string err;
                if (!ir_->ConnectUdp(spec, err)) {
                    QMessageBox::warning(window_, "UDP IR Bridge", Str(err));
                    return;
                }
                settings_.irLink = spec;
            }
            settings_.Save();
            if (cbs_.onSettingsChanged) cbs_.onSettingsChanged();
            Refresh();
        });

        window_ = MakeDialog("irWindow", "Infrared & Sensor Bar", root, parent);
        auto* timer = new QTimer(window_);
        QObject::connect(timer, &QTimer::timeout, window_, [this] {
            if (window_->isVisible()) Poll();
        });
        timer->start(250);
    }

    void Refresh() {
        irSpec_->setText(Str(settings_.irLink));
        const bool up = ir_ && ir_->UdpConnected();
        connectBtn_->setText(up ? "Disconnect" : "Connect");
        irSpec_->setEnabled(!up);
        Poll();
    }

    void Poll() {
        sensorBarLabel_->setText(gamepad::SensorBarOn() ? "Lit (Active)" : "Off");
        if (!ir_) return;
        for (const auto& line : ir_->TakeLogs()) {
            log_->appendPlainText(Str(line));
        }
    }

    QDialog* window_ = nullptr;

private:
    Settings& settings_;
    std::shared_ptr<IrMonitorDevice> ir_;
    DialogCallbacks cbs_;
    QLabel* sensorBarLabel_ = nullptr;
    QLineEdit* irSpec_ = nullptr;
    QPushButton* connectBtn_ = nullptr;
    QPlainTextEdit* log_ = nullptr;
};

ConnectionDialog* g_conn = nullptr;
AudioDialog* g_audio = nullptr;
DevicesDialog* g_devices = nullptr;
InfraredDialog* g_ir = nullptr;

} // namespace

void ShowConnectionDialog(Settings& settings, const DialogCallbacks& cbs, QWidget* parent) {
    if (!g_conn) g_conn = new ConnectionDialog(settings, cbs, parent);
    g_conn->Refresh();
    g_conn->window_->show();
    g_conn->window_->raise();
    g_conn->window_->activateWindow();
}

void ShowAudioDialog(Settings& settings, const DialogCallbacks& cbs, QWidget* parent) {
    if (!g_audio) g_audio = new AudioDialog(settings, cbs, parent);
    g_audio->Refresh();
    g_audio->window_->show();
    g_audio->window_->raise();
    g_audio->window_->activateWindow();
}

void ShowDevicesDialog(Settings& settings, const DialogCallbacks& cbs, QWidget* parent) {
    if (!g_devices) g_devices = new DevicesDialog(settings, cbs, parent);
    g_devices->Refresh();
    g_devices->window_->show();
    g_devices->window_->raise();
    g_devices->window_->activateWindow();
}

void ShowInfraredDialog(Settings& settings, std::shared_ptr<IrMonitorDevice> ir, const DialogCallbacks& cbs, QWidget* parent) {
    if (!g_ir) g_ir = new InfraredDialog(settings, std::move(ir), cbs, parent);
    g_ir->Refresh();
    g_ir->window_->show();
    g_ir->window_->raise();
    g_ir->window_->activateWindow();
}

void ShowAboutDialog(QWidget* parent) {
    QMessageBox box(parent);
    box.setWindowTitle("About Virtual Wii U GamePad");
    box.setText("<h3>Virtual Wii U GamePad " VWUG_VERSION "</h3>");
    box.setInformativeText(
        "Hardware-emulated Wii U GamePad running Nintendo's official GamePad firmware on ARM926EJ-S, "
        "connecting directly to a real Wii U console over a 5 GHz USB Wi-Fi adapter (RTL8822BU).\n\n"
        "Spun off from Virtual Wii U · Licensed under GPL-3.0-or-later.");
    box.exec();
}

void RefreshOpenDialogs() {
    if (g_conn && g_conn->window_->isVisible()) g_conn->Refresh();
    if (g_audio && g_audio->window_->isVisible()) g_audio->Refresh();
    if (g_devices && g_devices->window_->isVisible()) g_devices->Refresh();
    if (g_ir && g_ir->window_->isVisible()) g_ir->Refresh();
}

void CloseAllDialogs() {
    auto drop = [](auto*& p) { if (p) { delete p->window_; delete p; p = nullptr; } };
    drop(g_conn);
    drop(g_audio);
    drop(g_devices);
    drop(g_ir);
}

} // namespace app::gui
