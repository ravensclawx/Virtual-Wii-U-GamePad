#include "app/gui/dialogs.h"
#include "app/audio.h"
#include "app/camera.h"
#include "app/gui/design.h"
#include "gamepad/gamepad.h"
#include "host/ir/usb_ir.h"
#include "host/nfc/usb_nfc.h"
#include "host/radio/usb_sta_bridge.h"
#include <QAbstractItemView>
#include <QAction>
#include <QActionGroup>
#include <QComboBox>
#include <QDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMainWindow>
#include <QSlider>
#include <QStackedWidget>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>
#include <cmath>

namespace app::gui {

namespace {

QString Str(const std::string& s) { return QString::fromStdString(s); }

QComboBox* MakePopup(int width = 240) {
    auto* c = new QComboBox;
    c->setFixedWidth(width);
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    return c;
}

// Native macOS-style Settings window: unified titlebar + centered icon toolbar (General | Devices | Controls).
class SettingsWindow final : public QMainWindow {
public:
    SettingsWindow(Settings& settings, GamePadInputConfig& input, DialogCallbacks cbs, QWidget* parent)
        : QMainWindow(nullptr, Qt::Window | Qt::WindowTitleHint | Qt::WindowCloseButtonHint),
          settings_(settings), cbs_(std::move(cbs)) {
        setObjectName("settingsWindow");
        setAttribute(Qt::WA_DeleteOnClose, false);
        setUnifiedTitleAndToolBarOnMac(true);

        toolbar_ = new QToolBar(this);
        toolbar_->setMovable(false);
        toolbar_->setFloatable(false);
        toolbar_->setContextMenuPolicy(Qt::PreventContextMenu);
        toolbar_->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        toolbar_->setIconSize(QSize(24, 24));
        addToolBar(Qt::TopToolBarArea, toolbar_);

        auto* leftSpacer = new QWidget;
        leftSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        toolbar_->addWidget(leftSpacer);

        auto* grp = new QActionGroup(this);
        grp->setExclusive(true);

        generalAct_ = toolbar_->addAction("General");
        generalAct_->setCheckable(true);
        generalAct_->setChecked(true);
        grp->addAction(generalAct_);

        devicesAct_ = toolbar_->addAction("Devices");
        devicesAct_->setCheckable(true);
        grp->addAction(devicesAct_);

        controlsAct_ = toolbar_->addAction("Controls");
        controlsAct_->setCheckable(true);
        grp->addAction(controlsAct_);

        auto* rightSpacer = new QWidget;
        rightSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        toolbar_->addWidget(rightSpacer);

        UpdateToolbarIcons();

        stack_ = new QStackedWidget(this);
        setCentralWidget(stack_);

        // ---- Pane 0: General (Wireless + Audio)
        auto* genForm = new Form(500);

        genForm->Section("Wireless");
        adapter_ = MakePopup(240);
        genForm->Row("Adapter", adapter_);

        wifiStatus_ = new QLabel("Idle");
        wifiStatus_->setWordWrap(true);
        wifiStatus_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        genForm->Row("Status", wifiStatus_);

        genForm->Section("Audio");
        speakerOn_ = new Switch;
        genForm->Row("Speaker", speakerOn_);

        volSlider_ = new QSlider(Qt::Horizontal);
        volSlider_->setRange(0, 255);
        volSlider_->setFixedWidth(186);
        volLabel_ = new QLabel("100%");
        volLabel_->setMinimumWidth(volLabel_->fontMetrics().horizontalAdvance("100%") + 6);
        volLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        QFont mono = volLabel_->font();
        mono.setStyleHint(QFont::Monospace);
        volLabel_->setFont(mono);
        genForm->Row("Volume", {volSlider_, volLabel_});

        connect(adapter_, &QComboBox::activated, this, [this] {
            if (refreshing_) return;
            settings_.usbWifiLocation = adapter_->currentData().toUInt();
            settings_.Save();
            if (cbs_.onConnectionChanged) cbs_.onConnectionChanged();
            RefreshWifiStatus();
        });
        connect(speakerOn_, &QAbstractButton::toggled, this, [this] { AudioChanged(); });
        connect(volSlider_, &QSlider::valueChanged, this, [this] { AudioChanged(); });

        generalPane_ = genForm;
        stack_->addWidget(generalPane_);

        // ---- Pane 1: Devices (Camera, Microphone, NFC Reader, Infrared)
        auto* devForm = new Form(500);
        devForm->Section("Peripherals");
        camera_ = MakePopup(240);
        devForm->Row("Camera", camera_);
        mic_ = MakePopup(240);
        devForm->Row("Microphone", mic_);
        nfc_ = MakePopup(240);
        devForm->Row("NFC Reader", nfc_);
        ir_ = MakePopup(240);
        devForm->Row("Infrared", ir_);

        connect(camera_, &QComboBox::activated, this, [this] {
            if (refreshing_) return;
            const QVariant v = camera_->currentData();
            settings_.padCamera = !v.isNull();
            settings_.cameraDevice = v.isNull() ? std::string() : v.toString().toStdString();
            settings_.Save();
            if (cbs_.onSettingsChanged) cbs_.onSettingsChanged();
        });
        connect(mic_, &QComboBox::activated, this, [this] {
            if (refreshing_) return;
            const QVariant v = mic_->currentData();
            settings_.padMicrophone = !v.isNull();
            settings_.micDevice = v.isNull() ? std::string() : v.toString().toStdString();
            settings_.Save();
            if (cbs_.onSettingsChanged) cbs_.onSettingsChanged();
        });
        connect(nfc_, &QComboBox::activated, this, [this] {
            if (refreshing_) return;
            const QVariant v = nfc_->currentData();
            settings_.padNfc = !v.isNull();
            settings_.nfcDevice = v.isNull() ? std::string() : v.toString().toStdString();
            settings_.Save();
            if (cbs_.onSettingsChanged) cbs_.onSettingsChanged();
        });
        connect(ir_, &QComboBox::activated, this, [this] {
            if (refreshing_) return;
            const QVariant v = ir_->currentData();
            settings_.padIr = !v.isNull();
            settings_.irDevice = v.isNull() ? std::string() : v.toString().toStdString();
            settings_.Save();
            if (cbs_.onSettingsChanged) cbs_.onSettingsChanged();
        });

        devicesPane_ = devForm;
        stack_->addWidget(devicesPane_);

        // ---- Pane 2: Controls
        controlsPane_ = CreateControlsTab(input, cbs_, stack_);
        stack_->addWidget(controlsPane_);

        connect(generalAct_, &QAction::triggered, this, [this] { SelectPane(0); });
        connect(devicesAct_, &QAction::triggered, this, [this] { SelectPane(1); });
        connect(controlsAct_, &QAction::triggered, this, [this] { SelectPane(2); });

        SelectPane(0);
        if (parent) move(parent->frameGeometry().center() - rect().center());
        ApplyDarkTitleBar(this);

        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] {
            if (!isVisible()) return;
            if (stack_->currentIndex() == 0 && !adapter_->view()->isVisible()) {
                RefreshAdapters();
                RefreshWifiStatus();
            } else if (stack_->currentIndex() == 1 &&
                       !camera_->view()->isVisible() && !mic_->view()->isVisible() &&
                       !nfc_->view()->isVisible() && !ir_->view()->isVisible()) {
                RefreshPeripherals();
            }
        });
        timer->start(2000);
    }

    void Refresh() {
        refreshing_ = true;
        RefreshAdapters();
        RefreshWifiStatus();

        speakerOn_->setChecked(settings_.speakerEnabled);
        volSlider_->setValue(settings_.padVolume);
        volLabel_->setText(QString("%1%").arg(int(std::lround(settings_.padVolume / 255.0 * 100.0))));
        volSlider_->setEnabled(settings_.speakerEnabled);

        RefreshPeripherals();
        RefreshControlsTab(controlsPane_);
        refreshing_ = false;
    }

protected:
    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Escape) {
            close();
            return;
        }
        QMainWindow::keyPressEvent(e);
    }

    void changeEvent(QEvent* e) override {
        if (e->type() == QEvent::PaletteChange || e->type() == QEvent::ApplicationPaletteChange) {
            UpdateToolbarIcons();
            ApplyDarkTitleBar(this);
        }
        QMainWindow::changeEvent(e);
    }

private:
    void UpdateToolbarIcons() {
        const QColor ink = palette().color(QPalette::WindowText);
        if (generalAct_) generalAct_->setIcon(GlyphIcon(Glyph::GamePad, ink, 22));
        if (devicesAct_) devicesAct_->setIcon(GlyphIcon(Glyph::Antenna, ink, 22));
        if (controlsAct_) controlsAct_->setIcon(GlyphIcon(Glyph::Controller, ink, 22));
    }

    void SelectPane(int idx) {
        stack_->setCurrentIndex(idx);
        const char* titles[] = { "General", "Devices", "Controls" };
        setWindowTitle(titles[idx]);
        const int tbH = toolbar_ ? toolbar_->sizeHint().height() : 52;
        if (idx == 0) {
            const int h = generalPane_->sizeHint().height() + tbH;
            setFixedSize(500, h);
        } else if (idx == 1) {
            const int h = devicesPane_->sizeHint().height() + tbH;
            setFixedSize(500, h);
        } else {
            setFixedWidth(540);
            setMinimumHeight(520);
            setMaximumHeight(900);
            resize(540, 620);
        }
    }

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

    void RefreshPeripherals() {
        const bool wasRef = refreshing_;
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

        nfc_->clear();
        nfc_->addItem("Disabled", QVariant());
        nfc_->addItem("Auto-select", QString());
        int nfcIdx = settings_.padNfc ? 1 : 0;
        bool nfcFound = false;
        for (const auto& r : host::nfc::ListReaders()) {
            nfc_->addItem(Str(r.displayName), Str(r.id));
            if (settings_.padNfc && !settings_.nfcDevice.empty() && settings_.nfcDevice == r.id) {
                nfcIdx = nfc_->count() - 1;
                nfcFound = true;
            }
        }
        if (settings_.padNfc && !settings_.nfcDevice.empty() && !nfcFound) {
            nfc_->addItem(Str(settings_.nfcDevice) + " (Unplugged)", Str(settings_.nfcDevice));
            nfcIdx = nfc_->count() - 1;
        }
        nfc_->setCurrentIndex(nfcIdx);

        ir_->clear();
        ir_->addItem("Disabled", QVariant());
        ir_->addItem("Auto-select", QString());
        int irIdx = settings_.padIr ? 1 : 0;
        bool irFound = false;
        for (const auto& a : host::ir::ListAdapters()) {
            ir_->addItem(Str(a.displayName), Str(a.id));
            if (settings_.padIr && !settings_.irDevice.empty() && settings_.irDevice == a.id) {
                irIdx = ir_->count() - 1;
                irFound = true;
            }
        }
        if (settings_.padIr && !settings_.irDevice.empty() && !irFound) {
            ir_->addItem(Str(settings_.irDevice) + " (Unplugged)", Str(settings_.irDevice));
            irIdx = ir_->count() - 1;
        }
        ir_->setCurrentIndex(irIdx);

        refreshing_ = wasRef;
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
    QToolBar* toolbar_ = nullptr;
    QAction *generalAct_ = nullptr, *devicesAct_ = nullptr, *controlsAct_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QWidget *generalPane_ = nullptr, *devicesPane_ = nullptr, *controlsPane_ = nullptr;
    QComboBox *adapter_ = nullptr, *camera_ = nullptr, *mic_ = nullptr, *nfc_ = nullptr, *ir_ = nullptr;
    QLabel *wifiStatus_ = nullptr, *volLabel_ = nullptr;
    Switch* speakerOn_ = nullptr;
    QSlider* volSlider_ = nullptr;
    bool refreshing_ = false;
};

SettingsWindow* g_settings = nullptr;
QDialog* g_about = nullptr;

} // namespace

void ShowSettingsDialog(Settings& settings, GamePadInputConfig& input,
                        const DialogCallbacks& cbs, QWidget* parent) {
    if (!g_settings) g_settings = new SettingsWindow(settings, input, cbs, parent);
    g_settings->Refresh();
    g_settings->show();
    g_settings->raise();
    g_settings->activateWindow();
}

void ShowAboutDialog(QWidget* parent) {
    if (!g_about) {
        g_about = new QDialog(nullptr, Qt::Window | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
        g_about->setObjectName("aboutWindow");
        g_about->setWindowTitle("About Virtual Wii U GamePad");
        auto* l = new QVBoxLayout(g_about);
        l->setContentsMargins(28, 24, 28, 28);
        l->setSpacing(6);
        l->setSizeConstraint(QLayout::SetFixedSize);

        auto* name = new QLabel("Virtual Wii U GamePad");
        QFont f = ScaledFont(name->font(), 1.6);
        f.setWeight(QFont::DemiBold);
        name->setFont(f);
        name->setAlignment(Qt::AlignCenter);
        l->addWidget(name);

        auto* ver = Hint(QString("Version %1").arg(VWUG_VERSION));
        ver->setAlignment(Qt::AlignCenter);
        l->addWidget(ver);

        l->addSpacing(10);
        auto* note = Hint("A hardware-emulated Wii U GamePad. Unaffiliated with Nintendo.");
        note->setAlignment(Qt::AlignCenter);
        l->addWidget(note);

        g_about->setMinimumWidth(360);
        g_about->adjustSize();
        if (parent) g_about->move(parent->frameGeometry().center() - g_about->rect().center());
    }
    g_about->show();
    ApplyDarkTitleBar(g_about);
    g_about->raise();
    g_about->activateWindow();
}

void RefreshOpenDialogs() {
    if (g_settings && g_settings->isVisible()) g_settings->Refresh();
}

void CloseAllDialogs() {
    delete g_settings;
    g_settings = nullptr;
    delete g_about;
    g_about = nullptr;
}

} // namespace app::gui
