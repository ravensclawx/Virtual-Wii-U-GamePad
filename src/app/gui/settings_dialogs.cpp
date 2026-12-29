#include "app/gui/dialogs.h"
#include "app/audio.h"
#include "app/camera.h"
#include "app/gui/design.h"
#include "gamepad/gamepad.h"
#include "host/radio/usb_sta_bridge.h"
#include <QAbstractItemView>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace app::gui {

namespace {

QString Str(const std::string& s) { return QString::fromStdString(s); }

QComboBox* MakeCombo(int width = 250) {
    auto* c = new QComboBox;
    c->setFixedWidth(width);
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    return c;
}

class SettingsDialog {
public:
    SettingsDialog(Settings& settings, GamePadInputConfig& input, DialogCallbacks cbs, QWidget* parent)
        : settings_(settings), cbs_(std::move(cbs)) {
        window_ = new QDialog(parent, Qt::Window | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
        window_->setObjectName("settingsWindow");
        window_->setWindowTitle("Settings");
        window_->setAttribute(Qt::WA_DeleteOnClose, false);

        auto* root = new QVBoxLayout(window_);
        root->setContentsMargins(12, 12, 12, 12);

        tabs_ = new QTabWidget(window_);

        // ---- General Tab (USB Wi-Fi, Audio, Camera & Mic)
        auto* genForm = new Form(500);

        genForm->Section("5 GHz USB Wi-Fi");
        adapter_ = MakeCombo(220);
        auto* refreshBtn = new QPushButton("Refresh");
        genForm->Row("Adapter", {adapter_, refreshBtn});

        wifiStatus_ = new QLabel("Idle");
        wifiStatus_->setWordWrap(true);
        wifiStatus_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        genForm->Row("Status", wifiStatus_);

        genForm->Section("Audio");
        speakerOn_ = new Switch;
        genForm->Row("Speaker Output", speakerOn_);

        volSlider_ = new QSlider(Qt::Horizontal);
        volSlider_->setRange(0, 255);
        volSlider_->setFixedWidth(180);
        volLabel_ = new QLabel("100%");
        volLabel_->setMinimumWidth(44);
        volLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        genForm->Row("Volume", {volSlider_, volLabel_});

        genForm->Section("Camera & Microphone");
        camera_ = MakeCombo(250);
        genForm->Row("Camera", camera_);
        mic_ = MakeCombo(250);
        genForm->Row("Microphone", mic_);
        genForm->Footer("Host battery and AC power state are forwarded to the GamePad automatically.");

        QObject::connect(refreshBtn, &QPushButton::clicked, adapter_, [this] { RefreshAdapters(); });
        QObject::connect(adapter_, &QComboBox::activated, adapter_, [this] {
            if (refreshing_) return;
            settings_.usbWifiLocation = adapter_->currentData().toUInt();
            settings_.Save();
            if (cbs_.onConnectionChanged) cbs_.onConnectionChanged();
            RefreshWifiStatus();
        });
        QObject::connect(speakerOn_, &QAbstractButton::toggled, speakerOn_, [this] { AudioChanged(); });
        QObject::connect(volSlider_, &QSlider::valueChanged, volSlider_, [this] { AudioChanged(); });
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

        tabs_->addTab(ScrollBody(genForm), "General");

        // ---- Controls Tab
        controlsTab_ = CreateControlsTab(input, cbs_, tabs_);
        tabs_->addTab(controlsTab_, "Controls");

        root->addWidget(tabs_);
        window_->resize(560, 540);
        if (parent) window_->move(parent->frameGeometry().center() - window_->rect().center());
        ApplyDarkTitleBar(window_);

        auto* timer = new QTimer(window_);
        QObject::connect(timer, &QTimer::timeout, window_, [this] {
            if (window_->isVisible() && !adapter_->view()->isVisible()) RefreshWifiStatus();
        });
        timer->start(1500);
    }

    void Refresh() {
        refreshing_ = true;
        RefreshAdapters();
        RefreshWifiStatus();

        speakerOn_->setChecked(settings_.speakerEnabled);
        volSlider_->setValue(settings_.padVolume);
        volLabel_->setText(QString("%1%").arg(int(std::lround(settings_.padVolume / 255.0 * 100.0))));
        volSlider_->setEnabled(settings_.speakerEnabled);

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

        RefreshControlsTab(controlsTab_);
        refreshing_ = false;
    }

    QDialog* window_ = nullptr;

private:
    void RefreshAdapters() {
        const bool wasRef = refreshing_;
        refreshing_ = true;
        const auto list = host::radio::UsbStaBridge::ListAdapters();
        adapter_->clear();
        adapter_->addItem("Auto-select", 0u);
        int select = 0;
        for (const auto& a : list) {
            const QString label = QString("%1 (%2:%3)")
                .arg(Str(a.displayName))
                .arg(a.vid, 4, 16, QChar('0'))
                .arg(a.pid, 4, 16, QChar('0'));
            adapter_->addItem(label, a.locationId);
            if (settings_.usbWifiLocation != 0 && a.locationId == settings_.usbWifiLocation) {
                select = adapter_->count() - 1;
            }
        }
        if (settings_.usbWifiLocation != 0 && select == 0) {
            adapter_->addItem(QString("Saved Adapter 0x%1 (Unplugged)").arg(settings_.usbWifiLocation, 0, 16),
                              settings_.usbWifiLocation);
            select = adapter_->count() - 1;
        }
        adapter_->setCurrentIndex(select);
        refreshing_ = wasRef;
    }

    void RefreshWifiStatus() {
        const auto st = host::radio::UsbStaBridge::Instance().Status();
        const auto pad = gamepad::GetStatus();
        if (!st.active) {
            wifiStatus_->setText(st.lastError.empty() ? "No adapter detected" : Str(st.lastError));
        } else if (pad.power == gamepad::PowerState::Standby) {
            const uint8_t ch = st.wakeListening ? st.wakeChannel : pad.wakeChannel;
            wifiStatus_->setText(QString("Standby · Ch %1").arg(ch));
        } else if (pad.power == gamepad::PowerState::Off) {
            wifiStatus_->setText("Off");
        } else if (st.linked) {
            wifiStatus_->setText(QString("Connected · %1 · Ch %2 · %3 dBm")
                                 .arg(Str(st.ssid)).arg(st.channel).arg(int(st.rssi)));
        } else {
            wifiStatus_->setText(QString("Ready on %1").arg(Str(st.adapterName)));
        }
    }

    void AudioChanged() {
        if (refreshing_) return;
        settings_.speakerEnabled = speakerOn_->isChecked();
        settings_.padVolume = volSlider_->value();
        volLabel_->setText(QString("%1%").arg(int(std::lround(settings_.padVolume / 255.0 * 100.0))));
        volSlider_->setEnabled(settings_.speakerEnabled);
        settings_.Save();
        if (cbs_.onSettingsChanged) cbs_.onSettingsChanged();
    }

    Settings& settings_;
    DialogCallbacks cbs_;
    QTabWidget* tabs_ = nullptr;
    QComboBox *adapter_ = nullptr, *camera_ = nullptr, *mic_ = nullptr;
    QLabel *wifiStatus_ = nullptr, *volLabel_ = nullptr;
    Switch* speakerOn_ = nullptr;
    QSlider* volSlider_ = nullptr;
    QWidget* controlsTab_ = nullptr;
    bool refreshing_ = false;
};

SettingsDialog* g_settings = nullptr;

} // namespace

void ShowSettingsDialog(Settings& settings, GamePadInputConfig& input,
                        const DialogCallbacks& cbs, QWidget* parent) {
    if (!g_settings) g_settings = new SettingsDialog(settings, input, cbs, parent);
    g_settings->Refresh();
    g_settings->window_->show();
    g_settings->window_->raise();
    g_settings->window_->activateWindow();
}

void ShowAboutDialog(QWidget* parent) {
    QMessageBox box(parent);
    box.setWindowTitle("About Virtual Wii U GamePad");
    box.setText("<h3>Virtual Wii U GamePad " VWUG_VERSION "</h3>");
    box.setInformativeText(
        "Hardware-emulated Wii U GamePad running Nintendo's official firmware on ARM926EJ-S "
        "over a 5 GHz USB Wi-Fi adapter (RTL8822BU).\n\n"
        "Licensed under GPL-3.0-or-later.");
    box.exec();
}

void RefreshOpenDialogs() {
    if (g_settings && g_settings->window_->isVisible()) g_settings->Refresh();
}

void CloseAllDialogs() {
    if (g_settings) {
        delete g_settings->window_;
        delete g_settings;
        g_settings = nullptr;
    }
}

} // namespace app::gui
