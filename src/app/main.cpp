#include "air/air.h"
#include "app/gui/main_window.h"
#include "app/gui/setup_dialog.h"
#include "app/prefs.h"
#include "app/settings.h"
#include "debug/switches.h"
#include "gamepad/gamepad.h"
#include "host/radio/usb_sta_bridge.h"
#include <QApplication>
#include <QImage>
#include <QMessageBox>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

namespace {

volatile std::sig_atomic_t g_sigStop = 0;
void OnSignal(int) { g_sigStop = 1; }

void PrintHelp(const char* prog) {
    std::printf(
        "Virtual Wii U GamePad %s — Standalone Wii U GamePad Emulator for Real Wii U Consoles\n\n"
        "Usage: %s [options]\n"
        "  --data <dir>          Data folder (default: platform user data dir)\n"
        "  --adapter <hex-loc>   Select USB Wi-Fi adapter by locationId (0 = auto)\n"
        "  --list-adapters       List detected 5 GHz USB Wi-Fi adapters and exit\n"
        "  --scan [ssid]         Scan 5 GHz channels with the USB Wi-Fi adapter and exit\n"
        "  --wake-test [ch]      Send a WoWL wake burst from saved wake memory and scan for the Wii U\n"
        "  --udp <host:port>     Connect to a Virtual Wii U over UDP instead of USB Wi-Fi\n"
        "  --standby             Start powered off / in Standby (default in GUI)\n"
        "  --power-on            Power the GamePad on immediately at launch\n"
        "  --mode <n>            Boot UIC mode explicitly (0=normal, 5=sync, 9=tv, 14=standalone)\n"
        "  --headless [sec]      Run without GUI for [sec] seconds (default: until Ctrl+C)\n"
        "  --tap-power <sec>     In headless mode, simulate tapping Power after <sec> seconds\n"
        "  --hold-power <sec>    In headless mode, simulate holding Power (1.8 s) at <sec> seconds\n"
        "  --touch <x,y@sec>     In headless mode, tap screen (x,y) at <sec> (repeatable)\n"
        "  --shot <path.png>     In headless mode, save the final 854x480 screen frame to PNG\n"
        "  --debug <switches>    Enable debug switches (comma-separated, e.g. pad.print,pad.wifi)\n"
        "  --help                Show this help\n",
        VWUG_VERSION, prog);
}

} // namespace

int main(int argc, char** argv) {
    std::string dataDir;
    bool listAdapters = false;
    bool doScan = false;
    bool doWakeTest = false;
    uint8_t wakeTestCh = 0;
    std::string scanTarget;
    bool headless = false;
    int headlessSec = 0;
    int startMode = 0;
    int startOffOverride = -1; // -1 = default (GUI: standby/off, headless: power-on), 0 = power-on, 1 = standby
    double tapPowerAtSec = -1.0;
    double holdPowerAtSec = -1.0;
    struct ScheduledTouch { int x = 0, y = 0; double atSec = 0.0; bool logged = false; };
    std::vector<ScheduledTouch> touches;
    std::string shotPath;
    bool overrideUsbLoc = false;
    uint32_t cliUsbLoc = 0;
    std::string cliUdp;

    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            PrintHelp(argv[0]);
            return 0;
        } else if (arg == "--list-adapters") {
            listAdapters = true;
        } else if (arg == "--scan") {
            doScan = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') scanTarget = argv[++i];
        } else if (arg == "--wake-test") {
            doWakeTest = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') wakeTestCh = uint8_t(std::atoi(argv[++i]));
        } else if (arg == "--data" && i + 1 < argc) {
            dataDir = argv[++i];
        } else if (arg == "--adapter" && i + 1 < argc) {
            cliUsbLoc = uint32_t(std::strtoul(argv[++i], nullptr, 0));
            overrideUsbLoc = true;
        } else if (arg == "--udp" && i + 1 < argc) {
            cliUdp = argv[++i];
        } else if (arg == "--mode" && i + 1 < argc) {
            startMode = std::atoi(argv[++i]);
            startOffOverride = 0;
        } else if (arg == "--standby") {
            startOffOverride = 1;
        } else if (arg == "--power-on") {
            startOffOverride = 0;
        } else if (arg == "--tap-power" && i + 1 < argc) {
            tapPowerAtSec = std::atof(argv[++i]);
        } else if (arg == "--hold-power" && i + 1 < argc) {
            holdPowerAtSec = std::atof(argv[++i]);
        } else if (arg == "--touch" && i + 1 < argc) {
            ScheduledTouch t;
            if (std::sscanf(argv[++i], "%d,%d@%lf", &t.x, &t.y, &t.atSec) == 3) {
                touches.push_back(t);
            }
        } else if (arg == "--shot" && i + 1 < argc) {
            shotPath = argv[++i];
        } else if (arg == "--headless") {
            headless = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                headlessSec = std::atoi(argv[++i]);
            }
        } else if (arg == "--debug" && i + 1 < argc) {
            std::string list = argv[++i];
            size_t pos = 0;
            while (pos < list.size()) {
                size_t comma = list.find(',', pos);
                if (comma == std::string::npos) comma = list.size();
                std::string tok = list.substr(pos, comma - pos);
                if (!tok.empty()) debug::Set(tok.c_str());
                pos = comma + 1;
            }
        }
    }

    if (listAdapters) {
        const auto adapters = host::radio::UsbStaBridge::ListAdapters();
        std::printf("Detected %zu supported 5 GHz USB Wi-Fi adapter(s):\n", adapters.size());
        for (const auto& a : adapters) {
            std::printf("  - %s  VID:PID=%04x:%04x  driver=%s  location=0x%08x\n",
                        a.displayName.c_str(), a.vid, a.pid, a.driverName.c_str(), a.locationId);
        }
        return 0;
    }

    if (doScan) {
        std::string rerr;
        if (!host::radio::UsbStaBridge::Instance().Start(cliUsbLoc, rerr)) {
            std::fprintf(stderr, "Failed to open adapter: %s\n", rerr.c_str());
            return 1;
        }
        const uint8_t mac[6] = { 0x00, 0x19, 0xFD, 0x12, 0x34, 0x56 };
        auto nets = host::radio::UsbStaBridge::Instance().Scan(mac, {}, scanTarget);
        std::printf("Scan complete: %zu Wii U network(s) found.\n", nets.size());
        for (const auto& n : nets) {
            std::printf("  SSID=\"%s\" BSSID=%02x:%02x:%02x:%02x:%02x:%02x ch=%u (%u MHz sec=%d) rssi=%d wsec=%u ies=%zu\n",
                        n.ssid.c_str(), n.bssid[0], n.bssid[1], n.bssid[2], n.bssid[3], n.bssid[4], n.bssid[5],
                        n.channel, n.bwMhz, int(n.secOffset), int(n.rssi), n.wsec, n.ies.size());
        }
        host::radio::UsbStaBridge::Instance().Stop();
        return 0;
    }

    if (dataDir.empty()) dataDir = app::prefs::DataFolder();
    app::Settings settings = app::Settings::Load();
    if (overrideUsbLoc) {
        settings.connection = app::ConnectionMode::UsbWifi;
        settings.usbWifiLocation = cliUsbLoc;
    }
    if (!cliUdp.empty()) {
        const size_t colon = cliUdp.rfind(':');
        if (colon != std::string::npos) {
            settings.connection = app::ConnectionMode::UdpAir;
            settings.udpHost = cliUdp.substr(0, colon);
            settings.udpPort = std::atoi(cliUdp.substr(colon + 1).c_str());
        }
    }

    const std::filesystem::path padDir = std::filesystem::path(dataDir) / "system" / "gamepad";

    if (doWakeTest) {
        const std::string memPath = (padDir / "gamepad_wifi_memory.bin").string();
        FILE* f = std::fopen(memPath.c_str(), "rb");
        uint8_t b[25] = {};
        if (!f || std::fread(b, 1, sizeof b, f) < 25 || !b[7]) {
            if (f) std::fclose(f);
            std::fprintf(stderr, "No saved wake key in %s\n", memPath.c_str());
            return 1;
        }
        std::fclose(f);
        const uint8_t own[6] = { 0x00, 0x19, 0xFD, 0x12, 0x34, 0x56 };
        const uint8_t* consoleMac = b + 1;
        const uint8_t* wakeKey = b + 8;
        const uint8_t ch = wakeTestCh ? wakeTestCh : (b[24] >= 36 ? b[24] : 36);
        std::string rerr;
        if (!host::radio::UsbStaBridge::Instance().Start(settings.usbWifiLocation, rerr)) {
            std::fprintf(stderr, "Failed to open adapter: %s\n", rerr.c_str());
            return 1;
        }
        // Build the exact 39-byte 802.3 Ethernet wake frame produced by LVC_ 0x01c85e (len=25, pattern=consoleMac at offset 15)
        uint8_t eth[39] = {};
        std::memcpy(eth + 0, consoleMac, 6);
        std::memcpy(eth + 6, own, 6);
        eth[12] = 0x00; eth[13] = 0x19;
        std::memcpy(eth + 15, consoleMac, 6);
        std::printf("[WAKE-TEST] Sending LVC-format wake burst on ch=%u to %02x:%02x:%02x:%02x:%02x:%02x\n",
                    ch, consoleMac[0], consoleMac[1], consoleMac[2], consoleMac[3], consoleMac[4], consoleMac[5]);
        host::radio::UsbStaBridge::Instance().SendWakePacket(eth, sizeof eth, wakeKey, ch);
        std::this_thread::sleep_for(std::chrono::milliseconds(1700));
        // Scan ch 36 & ch for 4 seconds to see if the Wii U AP wakes up
        char ssid[32];
        std::snprintf(ssid, sizeof ssid, "WiiU%02x%02x%02x%02x%02x%02x",
                      consoleMac[0], consoleMac[1], consoleMac[2], consoleMac[3], consoleMac[4], consoleMac[5]);
        auto nets = host::radio::UsbStaBridge::Instance().Scan(own, {36, ch}, ssid);
        std::printf("[WAKE-TEST] Post-wake scan found %zu Wii U network(s)\n", nets.size());
        for (const auto& n : nets) {
            std::printf("  SSID=\"%s\" ch=%u rssi=%d\n", n.ssid.c_str(), n.channel, int(n.rssi));
        }
        host::radio::UsbStaBridge::Instance().Stop();
        return 0;
    }

    if (headless) {
        std::signal(SIGINT, OnSignal);
        std::signal(SIGTERM, OnSignal);
        if (settings.connection == app::ConnectionMode::UsbWifi) {
            std::string rerr;
            if (!host::radio::UsbStaBridge::Instance().Start(settings.usbWifiLocation, rerr)) {
                std::fprintf(stderr, "[HEADLESS] USB Wi-Fi note: %s\n", rerr.c_str());
            }
        } else if (settings.connection == app::ConnectionMode::UdpAir) {
            air_connect_udp(settings.udpHost.c_str(), settings.udpPort);
        }
        std::string err;
        const bool startOff = (startOffOverride == 1);
        if (!gamepad::Start(padDir.string(), /*realtime=*/true, /*onAfter=*/0.0, err,
                            startMode, startOff)) {
            std::fprintf(stderr, "[HEADLESS] Failed to start GamePad: %s\n", err.c_str());
            return 1;
        }
        const auto start = std::chrono::steady_clock::now();
        bool powerTapLogged = false;
        bool powerHoldLogged = false;
        while (!g_sigStop) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            gamepad::Input in{};
            if (tapPowerAtSec >= 0.0 && elapsed >= tapPowerAtSec && elapsed < tapPowerAtSec + 0.25) {
                in.power = true;
                if (!powerTapLogged) {
                    powerTapLogged = true;
                    std::printf("[HEADLESS] Tapped Power at %.2f s\n", elapsed);
                }
            }
            if (holdPowerAtSec >= 0.0 && elapsed >= holdPowerAtSec && elapsed < holdPowerAtSec + 1.8) {
                in.power = true;
                if (!powerHoldLogged) {
                    powerHoldLogged = true;
                    std::printf("[HEADLESS] Holding Power at %.2f s\n", elapsed);
                }
            }
            for (auto& t : touches) {
                if (elapsed >= t.atSec && elapsed < t.atSec + 0.20) {
                    in.touch = true;
                    in.tx = t.x;
                    in.ty = t.y;
                    if (!t.logged) {
                        t.logged = true;
                        std::printf("[HEADLESS] Touch (%d,%d) at %.2f s\n", t.x, t.y, elapsed);
                    }
                    break;
                }
            }
            gamepad::SetInput(in);
            if (headlessSec > 0 && elapsed >= double(headlessSec)) {
                break;
            }
        }
        if (!shotPath.empty()) {
            std::vector<uint8_t> rgba(size_t(gamepad::kScreenWidth) * gamepad::kScreenHeight * 4, 0);
            const bool powered = gamepad::Screen(rgba.data());
            QImage img(rgba.data(), gamepad::kScreenWidth, gamepad::kScreenHeight,
                       gamepad::kScreenWidth * 4, QImage::Format_RGBA8888);
            const bool saved = img.save(QString::fromStdString(shotPath));
            std::printf("[HEADLESS] Saved screenshot %s (%s, powered=%d)\n",
                        shotPath.c_str(), saved ? "ok" : "FAILED", powered ? 1 : 0);
        }
        const auto st = gamepad::GetStatus();
        std::printf("[HEADLESS] Ran %llu GamePad cycles, screen gen=%llu, power=%s, mode=%d, subParam0=%u, wakeListen=%d (ch=%u)\n",
                    static_cast<unsigned long long>(gamepad::Cycles()),
                    static_cast<unsigned long long>(gamepad::ScreenGeneration()),
                    st.power == gamepad::PowerState::Running ? "running" :
                        (st.power == gamepad::PowerState::Standby ? "standby" : "off"),
                    st.bootMode, unsigned(st.subParam0), st.wakeListening ? 1 : 0, unsigned(st.wakeChannel));
        gamepad::Stop();
        host::radio::UsbStaBridge::Instance().Stop();
        air_disconnect_udp();
        return 0;
    }

    QApplication qtApp(argc, argv);
    qtApp.setApplicationName("Virtual Wii U GamePad");
    qtApp.setApplicationVersion(VWUG_VERSION);

    std::error_code ec;
    if (!std::filesystem::is_regular_file(padDir / "flash.bin", ec)) {
        uint32_t loc = settings.usbWifiLocation;
        if (!app::gui::RunSetupAssistant(dataDir, /*firstRun=*/true, loc)) {
            return 0;
        }
        settings.usbWifiLocation = loc;
        settings.Save();
    }

    app::gui::MainWindow win(dataDir, settings);
    std::string err;
    const bool startOff = (startOffOverride != 0);
    if (!win.StartGamepad(err, startMode, startOff)) {
        QMessageBox::critical(&win, "Virtual Wii U GamePad",
                              QString("Could not start GamePad firmware:\n%1").arg(QString::fromStdString(err)));
        return 1;
    }
    win.show();
    return qtApp.exec();
}
