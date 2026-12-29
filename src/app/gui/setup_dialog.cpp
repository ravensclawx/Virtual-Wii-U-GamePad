#include "app/gui/setup_dialog.h"
#include "app/gui/design.h"
#include "app/prefs.h"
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
    SetupDialog(const std::string& dataFolder, bool firstRun, QWidget* parent)
        : QDialog(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint),
          dataFolder_(dataFolder) {
        setObjectName("setupWindow");
        setWindowTitle(firstRun ? "Set Up Virtual Wii U GamePad" : "Download Firmware");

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
            head->addWidget(Hint("Downloads the official Wii U GamePad firmware (~15 MB)."));
            body->addLayout(head);
        }

        auto* form = new Form(500);

        form->Section("Firmware");
        region_ = new QComboBox;
        region_->addItems({"North America (USA)", "Europe (EUR)", "Japan (JPN)"});
        region_->setFixedWidth(240);
        connect(region_, &QComboBox::activated, this, [this] { SaveFields(); });
        form->Row("Region", region_);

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
        commonKey_->setFixedWidth(240);
        QFont mono = commonKey_->font();
        mono.setStyleHint(QFont::Monospace);
        mono.setFamily("monospace");
        commonKey_->setFont(mono);
        connect(commonKey_, &QLineEdit::textChanged, this, [this] { SaveFields(); });
        form->Row("Wii U Common Key", commonKey_);
        form->Footer("Required to decrypt the official GamePad firmware from Nintendo's servers.");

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
        FitDialog(this);
        ApplyDarkTitleBar(this);
    }

    ~SetupDialog() override {
        cancelFlag_->store(true);
        if (worker_.joinable()) worker_.join();
    }

    bool Completed() const { return completed_; }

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

    void SetInputsEnabled(bool en) {
        region_->setEnabled(en);
        commonKey_->setEnabled(en);
        importKeys_->setEnabled(en);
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

    std::shared_ptr<std::atomic<bool>> running_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<bool>> cancelFlag_ = std::make_shared<std::atomic<bool>>(false);
    std::thread worker_;

    QScrollArea* scroll_ = nullptr;
    QComboBox* region_ = nullptr;
    QLineEdit* commonKey_ = nullptr;
    QPushButton* importKeys_ = nullptr;
    QPushButton *cancel_ = nullptr, *start_ = nullptr;
    QLabel *stage_ = nullptr, *percent_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QWidget* progressBox_ = nullptr;
};

} // namespace

bool RunSetupAssistant(const std::string& dataFolder, bool firstRun, QWidget* parent) {
    SetupDialog dlg(dataFolder, firstRun, parent);
    return dlg.exec() == QDialog::Accepted && dlg.Completed();
}

} // namespace app::gui
