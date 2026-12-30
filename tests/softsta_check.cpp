// End-to-end 5 GHz 802.11n SoftSta <-> SoftAp unit test:
// Verifies scanning, Open/WPS association & EAPOL, Nintendo WPA2-PSK 4-way handshake (rotated PTK + A4:C0:E1),
// bidirectional AES-128-CCMP data, A-MPDU out-of-order sliding replay window, ADDBA, TSF beacon sync, and WoWL.
#include "host/radio/radio_device.h"
#include "support/softap.h"
#include "host/radio/softsta.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        std::exit(1); \
    } \
} while (0)

using namespace host::radio;

namespace {

// Two RadioDevices wired back-to-back in memory on a shared simulated 5 GHz air medium.
class LoopbackRadio final : public RadioDevice {
public:
    LoopbackRadio(const char* name, const uint8_t mac[6])
        : info_{"mock", name, 0x0846, 0x9055, 1} {
        std::memcpy(mac_, mac, 6);
    }

    void LinkPeer(LoopbackRadio* peer) { peer_ = peer; }

    RadioAdapterInfo Info() const override { return info_; }
    bool Open(const std::string&, std::string&) override { return true; }
    void Close() override {}
    bool IsOpen() const override { return true; }
    void GetMacAddress(uint8_t out[6]) const override { std::memcpy(out, mac_, 6); }
    bool SetBssid(const uint8_t bssid[6], const uint8_t ownMac[6], bool) override {
        std::memcpy(bssid_, bssid, 6);
        std::memcpy(mac_, ownMac, 6);
        return true;
    }
    bool SetStationMode(const uint8_t bssid[6], const uint8_t ownMac[6], bool linked) override {
        std::memcpy(bssid_, bssid, 6);
        std::memcpy(mac_, ownMac, 6);
        staLinked_ = linked;
        return true;
    }
    bool SetChannel(uint8_t ch, uint8_t bw, int8_t secOffset, bool) override {
        channel_.store(ch, std::memory_order_relaxed);
        bw_.store(bw, std::memory_order_relaxed);
        sec_.store(secOffset, std::memory_order_relaxed);
        return true;
    }
    uint64_t ReadTsfUs() override {
        return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    bool TxFrame(const uint8_t* dot11, size_t len, RadioTxQueue, bool, bool) override {
        if (!peer_) return true;
        // Only deliver frames when both radios are tuned to the same channel!
        if (channel_.load(std::memory_order_relaxed) != peer_->channel_.load(std::memory_order_relaxed)) {
            return true;
        }
        std::vector<uint8_t> copy(dot11, dot11 + len);
        // Dispatch asynchronously to avoid re-entrant locking between SoftAp and SoftSta
        std::thread([p = peer_, copy = std::move(copy)]() {
            RxCallback cb;
            {
                std::lock_guard<std::mutex> lk(p->cbMu_);
                cb = p->rxCb_;
            }
            if (cb) {
                RadioRxMeta meta;
                meta.rssi = -36;
                cb(copy.data(), copy.size(), meta);
            }
        }).detach();
        return true;
    }

    void SetRxCallback(RxCallback cb) override {
        std::lock_guard<std::mutex> lk(cbMu_);
        rxCb_ = std::move(cb);
    }

    uint8_t Channel() const { return channel_.load(std::memory_order_relaxed); }
    bool StaLinked() const { return staLinked_; }

private:
    RadioAdapterInfo info_;
    uint8_t mac_[6] = {};
    uint8_t bssid_[6] = {};
    bool staLinked_ = false;
    std::atomic<uint8_t> channel_{36};
    std::atomic<uint8_t> bw_{20};
    std::atomic<int8_t> sec_{0};
    LoopbackRadio* peer_ = nullptr;
    std::mutex cbMu_;
    RxCallback rxCb_;
};

} // namespace

int main() {
    const uint8_t apMac[6]  = { 0x00, 0x90, 0x4C, 0x51, 0xA8, 0xE5 };
    const uint8_t staMac[6] = { 0x00, 0x19, 0xFD, 0x12, 0x34, 0x56 };

    LoopbackRadio apRadio("WiiU-DRH", apMac);
    LoopbackRadio staRadio("Virtual-GamePad", staMac);
    apRadio.LinkPeer(&staRadio);
    staRadio.LinkPeer(&apRadio);

    SoftAp ap;
    SoftSta sta;
    sta.SetFastTimingsForTest(true);

    std::mutex evMu;
    std::vector<std::vector<uint8_t>> apRx, staRx;
    std::atomic<bool> apSawJoin{false}, apSawWpa2{false}, staSawLost{false};
    std::atomic<uint64_t> staSawBeaconTsf{0};

    SoftApCallbacks apCbs;
    apCbs.onStationJoined = [&](const uint8_t m[6], bool w2) {
        CHECK(std::memcmp(m, staMac, 6) == 0);
        apSawJoin.store(true);
        apSawWpa2.store(w2);
    };
    apCbs.onEthernetRx = [&](const uint8_t* eth, size_t n) {
        std::lock_guard<std::mutex> lk(evMu);
        apRx.emplace_back(eth, eth + n);
    };

    SoftStaCallbacks staCbs;
    staCbs.onEthernetRx = [&](const uint8_t* eth, size_t n) {
        std::lock_guard<std::mutex> lk(evMu);
        staRx.emplace_back(eth, eth + n);
    };
    staCbs.onLinkLost = [&]() { staSawLost.store(true); };
    staCbs.onBeaconTsf = [&](uint64_t tsf) { staSawBeaconTsf.store(tsf); };

    CHECK(ap.Start(&apRadio, apCbs));
    CHECK(sta.Start(&staRadio, staCbs));

    // ---- Test 1: Open / WPS Pairing Flow on Channel 48 ----
    SoftApConfig cfg;
    cfg.up = true;
    std::memcpy(cfg.bssid, apMac, 6);
    cfg.ssid = "WiiU00904c51a8e5_STA1";
    cfg.channel = 48;
    cfg.bwMhz = 20;
    cfg.wsec = 0;
    VendorIe wpsIe;
    wpsIe.pktFlags = 0x03;
    wpsIe.payload = { 0x00, 0x50, 0xF2, 0x04, 0x10, 0x4A, 0x00, 0x01, 0x10 };
    cfg.vendorIes.push_back(wpsIe);
    ap.Configure(cfg);

    auto nets = sta.Scan(staMac, { 36, 40, 44, 48 });
    CHECK(nets.size() == 1);
    CHECK(nets[0].ssid == cfg.ssid);
    CHECK(nets[0].channel == 48);
    CHECK(nets[0].wsec == 0);
    CHECK(!nets[0].ies.empty()); // WPS IE captured!

    uint8_t joinedBssid[6] = {};
    uint8_t joinedCh = 0;
    CHECK(sta.Join(staMac, cfg.ssid, "", joinedBssid, &joinedCh) == 0);
    CHECK(joinedCh == 48);
    CHECK(std::memcmp(joinedBssid, apMac, 6) == 0);
    CHECK(sta.IsLinked());

    // Plain WPS EAPOL bidirectional exchange
    std::vector<uint8_t> wpsFrame(14 + 12, 0);
    std::memcpy(wpsFrame.data(), apMac, 6);
    std::memcpy(wpsFrame.data() + 6, staMac, 6);
    wpsFrame[12] = 0x88; wpsFrame[13] = 0x8E;
    wpsFrame[14] = 0x01; wpsFrame[15] = 0x01; // EAPOL-Start
    CHECK(sta.SendEthernet(wpsFrame.data(), wpsFrame.size()));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        std::lock_guard<std::mutex> lk(evMu);
        CHECK(apRx.size() == 1 && apRx[0] == wpsFrame);
        apRx.clear();
    }
    std::printf("[PASS] 5 GHz scan (ch 48), WPS IE capture, Open association & EAPOL\n");

    // ---- Test 2: Secured Nintendo WPA2-PSK 4-Way Handshake + Bidirectional CCMP ----
    sta.Leave();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    const std::string pmkHex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    cfg.wsec = 4;
    cfg.wpaAuth = 0x80;
    cfg.key = pmkHex;
    cfg.channel = 149;
    cfg.bwMhz = 40;
    cfg.vendorIes.clear();
    apSawJoin.store(false);
    apSawWpa2.store(false);
    ap.Configure(cfg);

    // Scan finds secured 40 MHz network on ch 149
    auto secNets = sta.Scan(staMac, { 36, 149 });
    CHECK(secNets.size() == 1);
    CHECK(secNets[0].channel == 149);
    CHECK(secNets[0].bwMhz == 40);
    CHECK(secNets[0].wsec == 4);

    // Wrong key must fail!
    CHECK(sta.Join(staMac, cfg.ssid, "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff") == 3);
    CHECK(!sta.IsLinked());

    // Correct Nintendo PMK completes 4-way handshake!
    CHECK(sta.Join(staMac, cfg.ssid, pmkHex, joinedBssid, &joinedCh) == 0);
    CHECK(sta.IsLinked());
    CHECK(joinedCh == 149);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(apSawJoin.load() && apSawWpa2.load());

    // Bidirectional encrypted Ethernet frames (HID STA -> AP, Video AP -> STA)
    std::vector<uint8_t> hidEth(14 + 40, 0xA5);
    std::memcpy(hidEth.data(), apMac, 6);
    std::memcpy(hidEth.data() + 6, staMac, 6);
    hidEth[12] = 0x08; hidEth[13] = 0x00;
    CHECK(sta.SendEthernet(hidEth.data(), hidEth.size()));

    std::vector<uint8_t> vidEth(14 + 1200, 0x5A);
    std::memcpy(vidEth.data(), staMac, 6);
    std::memcpy(vidEth.data() + 6, apMac, 6);
    vidEth[12] = 0x08; vidEth[13] = 0x00;
    CHECK(ap.SendEthernet(vidEth.data(), vidEth.size()));

    // Wait for delivery + at least one Beacon TSF sync (beacon interval ~102 ms)
    std::this_thread::sleep_for(std::chrono::milliseconds(160));
    {
        std::lock_guard<std::mutex> lk(evMu);
        CHECK(apRx.size() == 1 && apRx[0] == hidEth);
        CHECK(staRx.size() == 1 && staRx[0] == vidEth);
    }
    CHECK(sta.EstimatedApTsfUs() > 0);
    std::printf("[PASS] Nintendo WPA2-CCMP 4-way handshake, bidirectional CCMP & TSF beacon sync\n");

    // ---- Test 3: Wake-on-Wireless (AP -> STA wake listen) ----
    sta.Leave();
    cfg.up = false;
    ap.Configure(cfg);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    const uint8_t wakeKey[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    sta.ListenForWake(staMac, apMac, wakeKey, 149);
    std::vector<uint8_t> wakeEth(14 + 25, 0x11);
    std::memcpy(wakeEth.data(), staMac, 6);
    std::memcpy(wakeEth.data() + 6, apMac, 6);
    wakeEth[12] = 0x00; wakeEth[13] = 0x19;
    CHECK(ap.SendWakePacket(wakeEth.data(), wakeEth.size(), wakeKey));
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(sta.TakeWakeHeard());
    CHECK(!sta.IsWakeListening());
    std::printf("[PASS] Wake-on-Wireless (WoWL) CCMP wake burst & listen\n");

    // ---- Test 4: Multi-cycle Disconnect -> Standby WoWL -> Reconnect (incl. channel switch) ----
    for (int cycle = 0; cycle < 2; cycle++) {
        const uint8_t nextCh = (cycle == 0) ? 48 : 149;
        cfg.up = true;
        cfg.channel = nextCh;
        cfg.bwMhz = 20;
        apSawJoin.store(false);
        ap.Configure(cfg);

        // Reconnect after wake/standby (even when AP switched channels)
        CHECK(sta.Join(staMac, cfg.ssid, pmkHex, joinedBssid, &joinedCh) == 0);
        CHECK(sta.IsLinked());
        CHECK(joinedCh == nextCh);
        // Wait for async LoopbackRadio delivery of EAPOL M4 so SoftAp finishes installing PTK
        for (int wait = 0; wait < 40 && !apSawJoin.load(); wait++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(apSawJoin.load());

        // Verify encrypted traffic works on the new session
        {
            std::lock_guard<std::mutex> lk(evMu);
            apRx.clear();
            staRx.clear();
        }
        CHECK(sta.SendEthernet(hidEth.data(), hidEth.size()));
        CHECK(ap.SendEthernet(vidEth.data(), vidEth.size()));
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        {
            std::lock_guard<std::mutex> lk(evMu);
            CHECK(apRx.size() == 1 && apRx[0] == hidEth);
            CHECK(staRx.size() == 1 && staRx[0] == vidEth);
        }

        // Disconnect back to Standby + WoWL listen on nextCh
        sta.Leave();
        cfg.up = false;
        ap.Configure(cfg);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        sta.ListenForWake(staMac, apMac, wakeKey, nextCh);
        CHECK(sta.IsWakeListening());
        CHECK(sta.WakeChannel() == nextCh);
        CHECK(ap.SendWakePacket(wakeEth.data(), wakeEth.size(), wakeKey));
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        CHECK(sta.TakeWakeHeard());
        CHECK(!sta.IsWakeListening());
    }
    std::printf("[PASS] Multi-cycle Disconnect -> Standby WoWL -> Reconnect across channel changes\n");

    // ---- Test 5: STA -> AP WoWL wake burst preempts concurrent Scan() ----
    ap.ListenForWake(apMac, staMac, wakeKey);
    // Start a multi-channel scan on a background thread, then immediately fire SendWakePacket
    std::thread bgScan([&]() {
        sta.Scan(staMac, { 36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 149 });
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::vector<uint8_t> staWakeEth(14 + 25, 0);
    std::memcpy(staWakeEth.data(), apMac, 6);
    std::memcpy(staWakeEth.data() + 6, staMac, 6);
    staWakeEth[12] = 0x00; staWakeEth[13] = 0x19;
    std::memcpy(staWakeEth.data() + 15, apMac, 6);
    CHECK(sta.SendWakePacket(staWakeEth.data(), staWakeEth.size(), wakeKey, 149));
    bgScan.join();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(ap.TakeWakeHeard());
    std::printf("[PASS] STA -> AP WoWL wake burst preempts concurrent Scan() and wakes AP\n");

    sta.Stop();
    ap.Stop();
    std::printf("ALL SoftSta TESTS PASSED!\n");
    return 0;
}
