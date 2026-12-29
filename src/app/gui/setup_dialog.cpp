#include "app/gui/setup_dialog.h"
#include "app/gui/design.h"
#include "app/prefs.h"
#include "host/radio/usb_sta_bridge.h"
#include "provision/gamepad_provisioner.h"
#include "provision/keys.h"
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <thread>

namespace app::gui {

namespace {

QString Str(const std::string& s) { return QString::fromStdString(s); }

class SetupDialog final : public QDialog {
public:
    SetupDialog(const std::string& dataFolder, bool firstRun, uint32_t initialUsbLoc, QWidget* parent)
        : QDialog(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint),
          dataFolder_(dataFolder), usbLoc_(initialUsbLoc) {
        setObjectName("setupWindow");
        setWindowTitle(firstRun ? "Set Up Virtual Wii U GamePad" : "Download GamePad Firmware");

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);

        auto* content = new QWidget;
        auto* body = new QVBoxLayout(content);
        body->setContentsMargins(0, 0, 0, 0);
        body->setSpacing(0);
        body->setAlignment(Qt::AlignTop);
        scroll_ = ScrollBody(content);
        root->addWidget(scroll_, 1);

        if (firstRun) {
            auto* head = new QVBoxLayout;
            head->setContentsMargins(20, 20, 20, 2);
            head->setSpacing(4);
            auto* title = new QLabel("Welcome to Virtual Wii U GamePad");
            QFont f = ScaledFont(title->font(), 1.45);
            f.setBold(true);
            title->setFont(f);
            head->addWidget(title);
            head->addWidget(Hint("Downloads only the Wii U GamePad firmware (~15 MB) and connects to a real Wii U over 5 GHz USB Wi-Fi."));
            body->addLayout(head);
        }

        auto* form = new Form(520);

        form->Section("GamePad Firmware");
        region_ = new QComboBox;
        region_->addItems({"North America (USA)", "Europe (EUR)", "Japan (JPN)"});
        region_->setMinimumWidth(220);
        connect(region_, &QComboBox::activated, this, [this] { SaveFields(); });
        form->Row("Region", region_);

        importExisting_ = new QPushButton("Import Existing Files…");
        connect(importExisting_, &QPushButton::clicked, this, [this] { ImportExisting(); });
        form->Row("Already have flash.bin?", importExisting_);

        form->Section("Encryption Key");
        importKeys_ = new QPushButton("Import keys.txt / otp.bin…");
        connect(importKeys_, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getOpenFileName(
                this, "Choose keys.txt or otp.bin", {}, "Keys (*.txt *.bin);;All files (*)");
            if (!path.isEmpty()) ImportKeys(path.toStdString());
        });
        form->Row("Import from file", importKeys_);

        commonKey_ = new QLineEdit;
        commonKey_->setEchoMode(QLineEdit::Password);
        commonKey_->setPlaceholderText("32 hexadecimal digits");
        commonKey_->setMinimumWidth(280);
        QFont mono = commonKey_->font();
        mono.setStyleHint(QFont::Monospace);
        mono.setFamily("monospace");
        commonKey_->setFont(mono);
        connect(commonKey_, &QLineEdit::textChanged, this, [this] { SaveFields(); });
        form->Row("Wii U Common Key", commonKey_);
        form->Footer("Only the Wii U Common Key is needed to decrypt the official GamePad firmware from Nintendo's servers.");

        form->Section("5 GHz USB Wi-Fi Adapter");
        adapterCombo_ = new QComboBox;
        adapterCombo_->setMinimumWidth(230);
        refreshBtn_ = new QPushButton("Refresh");
        connect(refreshBtn_, &QPushButton::clicked, this, [this] { RefreshAdapters(); });
        form->Row("Adapter", {adapterCombo_, refreshBtn_});
        form->Footer("Choose the dedicated 5 GHz USB Wi-Fi adapter (RTL8822BU, e.g. NETGEAR A6150) used to pair with your real Wii U.");

        body->addWidget(form);

        auto* progressRow = new QHBoxLayout;
        progressRow->setContentsMargins(24, 6, 24, 0);
        progress_ = new QProgressBar;
        progress_->setRange(0, 1000);
        progress_->setTextVisible(false);
        progress_->setFixedHeight(10);
        percent_ = new QLabel;
        percent_->setMinimumWidth(44);
        percent_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        progressRow->addWidget(progress_, 1);
        progressRow->addWidget(percent_);
        progressBox_ = new QWidget;
        progressBox_->setLayout(progressRow);
        progressBox_->setVisible(false);
        root->addWidget(progressBox_);

        auto* actions = new QHBoxLayout;
        actions->setContentsMargins(24, 12, 20, 16);
        actions->setSpacing(8);
        stage_ = new QLabel;
        stage_->setWordWrap(true);
        actions->addWidget(stage_, 1);
        cancel_ = new QPushButton("Cancel");
        cancel_->setMinimumWidth(96);
        start_ = new QPushButton("Download && Install");
        start_->setMinimumWidth(140);
        start_->setDefault(true);
        connect(cancel_, &QPushButton::clicked, this, [this] { CancelOrClose(); });
        connect(start_, &QPushButton::clicked, this, [this] { StartDownload(); });
        actions->addWidget(cancel_);
        actions->addWidget(start_);
        root->addLayout(actions);

        LoadFields();
        RefreshAdapters();
        FitDialog(this);
        ApplyDarkTitleBar(this);
    }

    ~SetupDialog() override {
        cancelFlag_->store(true);
        if (worker_.joinable()) worker_.join();
    }

    bool Completed() const { return completed_; }
    uint32_t SelectedUsbLocation() const { return usbLoc_; }

protected:
    void closeEvent(QCloseEvent* e) override {
        if (running_->load()) { CancelOrClose(); e->ignore(); return; }
        SaveFields();
        QDialog::closeEvent(e);
    }

private:
    void LoadFields() {
        loading_ = true;
        region_->setCurrentIndex(std::clamp(prefs::GetInt("Provision.Region", 0), 0, 2));
        if (auto k = prefs::Get("Provision.KeyCommon"); k && !k->empty()) commonKey_->setText(Str(*k));
        loading_ = false;
    }

    void SaveFields() {
        if (loading_) return;
        prefs::Set("Provision.Region", std::to_string(region_->currentIndex()));
        if (commonKey_->text().isEmpty()) prefs::Remove("Provision.KeyCommon");
        else prefs::Set("Provision.KeyCommon", commonKey_->text().toStdString());
        if (adapterCombo_->currentIndex() >= 0) {
            usbLoc_ = adapterCombo_->currentData().toUInt();
        }
    }

    void RefreshAdapters() {
        const auto adapters = host::radio::UsbStaBridge::ListAdapters();
        adapterCombo_->clear();
        adapterCombo_->addItem("Auto-select First Supported Adapter", 0u);
        int selectIdx = 0;
        for (const auto& a : adapters) {
            const QString label = QString("%1 (%2:%3)")
                .arg(Str(a.displayName))
                .arg(a.vid, 4, 16, QChar('0'))
                .arg(a.pid, 4, 16, QChar('0'));
            adapterCombo_->addItem(label, a.locationId);
            if (usbLoc_ != 0 && a.locationId == usbLoc_) selectIdx = adapterCombo_->count() - 1;
            else if (usbLoc_ == 0 && adapters.size() == 1) selectIdx = adapterCombo_->count() - 1;
        }
        adapterCombo_->setCurrentIndex(selectIdx);
        if (adapters.empty()) {
            stage_->setText("No supported RTL8822BU USB Wi-Fi adapter detected yet — you can plug one in anytime.");
        } else {
            stage_->clear();
        }
    }

    void ImportKeys(const std::string& path) {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) { QMessageBox::warning(this, "Import Keys", "Could not read " + Str(path)); return; }
        const auto sz = f.tellg();
        f.seekg(0);
        if (sz == 0x400) {
            uint8_t otp[0x400]{};
            f.read(reinterpret_cast<char*>(otp), 0x400);
            std::array<uint8_t, 16> k{};
            std::memcpy(k.data(), &otp[0x0E0], 16);
            commonKey_->setText(Str(provision::ToHex16(k)));
            SaveFields();
            return;
        }
        std::ostringstream ss;
        ss << f.rdbuf();
        provision::SystemKeys keys;
        provision::ParseKeysText(ss.str(), keys);
        if (keys.hasCommon) {
            commonKey_->setText(Str(provision::ToHex16(keys.commonKey)));
            SaveFields();
        } else {
            QMessageBox::warning(this, "Import Keys", "No Wii U Common Key was found in that file.");
        }
    }

    void ImportExisting() {
        const QString dir = QFileDialog::getExistingDirectory(
            this, "Choose folder containing flash.bin and uic_eeprom.bin");
        if (dir.isEmpty()) return;
        SaveFields();
        const std::string dst = (std::filesystem::path(dataFolder_) / "system" / "gamepad").string();
        std::string err;
        if (!provision::ImportExistingGamepadFiles(dir.toStdString(), dst, err)) {
            QMessageBox::warning(this, "Import Failed", Str(err));
            return;
        }
        completed_ = true;
        accept();
    }

    void SetInputsEnabled(bool en) {
        region_->setEnabled(en);
        commonKey_->setEnabled(en);
        importKeys_->setEnabled(en);
        importExisting_->setEnabled(en);
        adapterCombo_->setEnabled(en);
        refreshBtn_->setEnabled(en);
        start_->setEnabled(en);
        start_->setVisible(en);
        progressBox_->setVisible(!en);
    }

    void StartDownload() {
        if (running_->load()) return;
        SaveFields();

        provision::GamepadProvisionOptions opts;
        opts.region = provision::Region(region_->currentIndex());
        opts.outputRoot = dataFolder_;
        opts.systemSubdir = "system.staging";
        opts.keys.hasCommon = provision::ParseHex16(commonKey_->text().toStdString(), opts.keys.commonKey);
        if (!opts.keys.hasCommon) {
            stage_->setText("Wii U Common Key needs 32 hexadecimal digits.");
            commonKey_->setFocus();
            commonKey_->selectAll();
            return;
        }

        std::error_code ec;
        std::filesystem::create_directories(opts.outputRoot, ec);
        std::filesystem::remove_all(std::filesystem::path(opts.outputRoot) / opts.systemSubdir, ec);

        if (worker_.joinable()) worker_.join();
        cancelFlag_->store(false);
        running_->store(true);
        SetInputsEnabled(false);
        progress_->setValue(0);
        percent_->setText("0%");
        stage_->setText("Preparing download…");

        QPointer<SetupDialog> self(this);
        auto cancel = cancelFlag_;
        auto running = running_;
        worker_ = std::thread([self, opts, cancel, running] {
            std::string err;
            const bool ok = provision::ProvisionGamepadFromNus(opts, err, cancel.get(),
                [self](const provision::GamepadProvisionProgress& p) {
                    const double frac = p.fraction;
                    const QString st = Str(p.stage);
                    QMetaObject::invokeMethod(qApp, [self, frac, st] {
                        if (!self) return;
                        self->progress_->setValue(int(frac * 1000));
                        self->percent_->setText(QString("%1%").arg(int(frac * 100 + 0.5)));
                        self->stage_->setText(st);
                    }, Qt::QueuedConnection);
                });
            QMetaObject::invokeMethod(qApp, [self, ok, err, cancel, running] {
                running->store(false);
                if (self) self->Finished(ok && !cancel->load(), cancel->load(), err);
            }, Qt::QueuedConnection);
        });
    }

    void Finished(bool ok, bool cancelled, const std::string& err) {
        namespace fs = std::filesystem;
        const fs::path staged = fs::path(dataFolder_) / "system.staging" / "gamepad";
        const fs::path live = fs::path(dataFolder_) / "system" / "gamepad";
        std::error_code ec;
        if (ok) {
            fs::create_directories(live.parent_path(), ec);
            fs::remove_all(live, ec);
            fs::rename(staged, live, ec);
            fs::remove_all(fs::path(dataFolder_) / "system.staging", ec);
            if (ec) {
                SetInputsEnabled(true);
                QMessageBox::warning(this, "Install Failed", Str(ec.message()));
                return;
            }
            completed_ = true;
            accept();
            return;
        }
        fs::remove_all(fs::path(dataFolder_) / "system.staging", ec);
        SetInputsEnabled(true);
        stage_->setText(cancelled ? "Cancelled" : "Download failed");
        if (!cancelled) QMessageBox::warning(this, "Download Failed", Str(err));
    }

    void CancelOrClose() {
        if (running_->load()) {
            cancelFlag_->store(true);
            stage_->setText("Cancelling…");
            cancel_->setEnabled(false);
            return;
        }
        reject();
    }

    std::string dataFolder_;
    bool loading_ = false;
    bool completed_ = false;
    uint32_t usbLoc_ = 0;

    std::shared_ptr<std::atomic<bool>> running_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<bool>> cancelFlag_ = std::make_shared<std::atomic<bool>>(false);
    std::thread worker_;

    QScrollArea* scroll_ = nullptr;
    QComboBox *region_ = nullptr, *adapterCombo_ = nullptr;
    QLineEdit* commonKey_ = nullptr;
    QPushButton *importKeys_ = nullptr, *importExisting_ = nullptr, *refreshBtn_ = nullptr;
    QPushButton *cancel_ = nullptr, *start_ = nullptr;
    QLabel *stage_ = nullptr, *percent_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QWidget* progressBox_ = nullptr;
};

} // namespace

bool RunSetupAssistant(const std::string& dataFolder, bool firstRun,
                       uint32_t& selectedUsbLocation, QWidget* parent) {
    SetupDialog dlg(dataFolder, firstRun, selectedUsbLocation, parent);
    if (dlg.exec() == QDialog::Accepted && dlg.Completed()) {
        selectedUsbLocation = dlg.SelectedUsbLocation();
        return true;
    }
    return false;
}

} // namespace app::gui
