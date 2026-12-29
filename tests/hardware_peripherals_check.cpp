// Unit tests for physical hardware peripheral boundaries:
//   1. BCM20791 NCI 1.0 NFC-A Type 2 (amiibo / NTAG215) activation, transceive, and removal
//   2. BCM20791 NCI 1.0 NFC-F FeliCa (Japanese Suica / PASMO IC card) activation & transceive
//   3. Irdroid / USB Infrared Toy 38 kHz UART2 bitstream -> 21.333 us pulse encoding
//   4. macOS/host enumeration smoke checks (CoreAudio headphones, USB NFC, USB IR)
#include "gamepad/nfc.h"
#include "gamepad/nfc_device.h"
#include "gamepad/services.h"
#include "host/audio_jack.h"
#include "host/ir/usb_ir.h"
#include "host/nfc/usb_nfc.h"
#include "provision/tvcode_builder.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <cstring>
#include <memory>
#include <vector>

namespace {

int gFailures = 0;

void Check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        gFailures++;
    }
}

class StubServices final : public gamepad::Services {
public:
    uint64_t cycles = 0;
    void Map(uint32_t, uint32_t, const char*, ReadFn, WriteFn) override {}
    void Raise(int) override {}
    uint64_t Now() const override { return cycles; }
    uint32_t Microseconds() const override { return uint32_t(cycles / 108); }
    uint8_t* Memory(uint32_t) override { return nullptr; }
    void ReadMemory(uint32_t, uint8_t* out, uint32_t len) override { std::memset(out, 0, len); }
    void WriteMemory(uint32_t, const uint8_t*, uint32_t) override {}
    uint32_t Pc() const override { return 0; }
    uint32_t Lr() const override { return 0; }
    uint32_t Sp() const override { return 0; }
    uint32_t Peek32(uint32_t) override { return 0; }
};

void SpiWrite(gamepad::Nfc& nfc, const std::vector<uint8_t>& msg) {
    nfc.Select(true);
    nfc.Send(0x01);
    nfc.Send(0x00);
    nfc.Send(uint8_t((msg.size() >> 8) & 0xff));
    nfc.Send(uint8_t(msg.size() & 0xff));
    for (uint8_t b : msg) nfc.Send(b);
    nfc.Select(false);
}

std::vector<uint8_t> SpiRead(gamepad::Nfc& nfc) {
    if (!nfc.InterruptLow()) return {};
    nfc.Select(true);
    nfc.Send(0x02);
    nfc.Send(0x00);
    const uint8_t hi = nfc.Receive();
    const uint8_t lo = nfc.Receive();
    const size_t len = (size_t(hi) << 8) | size_t(lo);
    std::vector<uint8_t> out(len);
    for (size_t i = 0; i < len; i++) out[i] = nfc.Receive();
    nfc.Select(false);
    return out;
}

class MockNfcDevice final : public gamepad::NfcDevice {
public:
    bool discovering = false;
    bool tagPresent = false;
    gamepad::NfcTagInfo tag{};
    std::vector<uint8_t> lastTx;
    std::vector<uint8_t> nextRx;

    void SetDiscovery(bool active) override { discovering = active; }

    bool PollTag(gamepad::NfcTagInfo& out) override {
        if (!tagPresent) return false;
        out = tag;
        return true;
    }

    int Transceive(const uint8_t* tx, size_t txLen, uint8_t* rx, size_t rxMax) override {
        lastTx.assign(tx, tx + txLen);
        if (!tagPresent) return -1;
        if (nextRx.size() > rxMax) return -1;
        std::memcpy(rx, nextRx.data(), nextRx.size());
        return int(nextRx.size());
    }
};

void TestNfcType2Amiibo() {
    StubServices soc;
    gamepad::Nfc nfc(soc);
    auto mock = std::make_shared<MockNfcDevice>();
    nfc.SetDevice(mock);

    // 1. CORE_RESET_CMD & CORE_INIT_CMD
    SpiWrite(nfc, { 0x10, 0x20, 0x00, 0x01, 0x01 });
    auto rsp = SpiRead(nfc);
    Check(rsp.size() == 7 && rsp[0] == 0x10 && rsp[1] == 0x40 && rsp[2] == 0x00 && rsp[4] == 0x00,
          "NCI CORE_RESET_RSP OK");

    SpiWrite(nfc, { 0x10, 0x20, 0x01, 0x00 });
    rsp = SpiRead(nfc);
    Check(rsp.size() > 10 && rsp[1] == 0x40 && rsp[2] == 0x01 && rsp[4] == 0x00,
          "NCI CORE_INIT_RSP OK");

    // 2. RF_DISCOVER_CMD with no tag yet
    SpiWrite(nfc, { 0x10, 0x21, 0x03, 0x03, 0x01, 0x00, 0x01 });
    rsp = SpiRead(nfc);
    Check(rsp.size() == 5 && rsp[1] == 0x41 && rsp[2] == 0x03 && rsp[4] == 0x00,
          "NCI RF_DISCOVER_RSP OK");
    Check(mock->discovering, "NfcDevice notified of discovery start");
    Check(!nfc.InterruptLow(), "No activation notification while no tag present");

    // 3. Place an amiibo (7-byte UID NFC-A Type 2) on the reader and advance clock
    mock->tag = {};
    mock->tag.tech = gamepad::NfcTech::NfcA_Type2;
    mock->tag.sensRes[0] = 0x44;
    mock->tag.sensRes[1] = 0x00;
    const uint8_t uid[7] = { 0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    std::memcpy(mock->tag.uid, uid, 7);
    mock->tag.uidLen = 7;
    mock->tag.selRes = 0x00;
    mock->tagPresent = true;

    soc.cycles += 3000000ull; // > 25 ms at 108 MHz
    nfc.Tick();
    Check(nfc.InterruptLow(), "NFC-A tag triggers RF_INTF_ACTIVATED_NTF");

    auto ntf = SpiRead(nfc);
    // Expected: [0x10, 0x61, 0x05, len, discId=1, intf=1, proto=2(T2T), tech=0(NFC-A), maxPl=0xff, cred=1,
    //            techLen=12, sensRes=44 00, uidLen=7, uid[7], selResLen=1, selRes=00, exTech=0, txBr=0, rxBr=0, actLen=0]
    Check(ntf.size() == 27, "NFC-A RF_INTF_ACTIVATED_NTF size is 27");
    if (ntf.size() == 27) {
        Check(ntf[1] == 0x61 && ntf[2] == 0x05, "RF_INTF_ACTIVATED_NTF header");
        Check(ntf[6] == 0x02 && ntf[7] == 0x00, "NFC-A Type 2 protocol/tech");
        Check(ntf[13] == 7 && std::memcmp(&ntf[14], uid, 7) == 0, "NFC-A 7-byte UID matches");
    }

    // 4. Send NTAG215 READ page 0 (0x30 0x00) as NCI data packet
    mock->nextRx = { 0x04, 0x11, 0x22, 0x99, 0x33, 0x44, 0x55, 0x66,
                     0x77, 0x48, 0x00, 0x00, 0xf1, 0x10, 0xff, 0xee };
    SpiWrite(nfc, { 0x10, 0x00, 0x00, 0x02, 0x30, 0x00 });
    auto cred = SpiRead(nfc);
    Check(cred.size() == 7 && cred[1] == 0x60 && cred[2] == 0x06, "CORE_CONN_CREDITS_NTF emitted");
    auto data = SpiRead(nfc);
    Check(mock->lastTx == std::vector<uint8_t>({ 0x30, 0x00 }), "Transceive received exact Type 2 READ frame");
    Check(data.size() == 4 + 16 + 1 && data[1] == 0x00 && data.back() == 0x00,
          "NCI Data response contains 16-byte page read + trailing 0x00 status");

    // 5. Remove physical tag -> transceive yields NCI RF timeout error (0x60 0x08 -> 0xb2 0x00)
    mock->tagPresent = false;
    SpiWrite(nfc, { 0x10, 0x00, 0x00, 0x02, 0x30, 0x04 });
    (void)SpiRead(nfc); // credit
    auto err = SpiRead(nfc);
    Check(err.size() == 6 && err[1] == 0x60 && err[2] == 0x08 && err[4] == 0xb2,
          "Tag removal reports NCI RF timeout (0xB2)");

    // 6. RF_DEACTIVATE_CMD (idle)
    SpiWrite(nfc, { 0x10, 0x21, 0x06, 0x01, 0x00 });
    (void)SpiRead(nfc); // RSP
    auto deact = SpiRead(nfc);
    Check(deact.size() == 6 && deact[1] == 0x61 && deact[2] == 0x06, "RF_DEACTIVATE_NTF emitted");
    Check(!mock->discovering, "NfcDevice notified of discovery stop");
}

void TestNfcFeliCa() {
    StubServices soc;
    gamepad::Nfc nfc(soc);
    auto mock = std::make_shared<MockNfcDevice>();

    // Configure a Japanese FeliCa IC card (Suica: System Code 0x0003)
    mock->tag = {};
    mock->tag.tech = gamepad::NfcTech::NfcF_FeliCa;
    const uint8_t idm[8] = { 0x01, 0x10, 0x03, 0x10, 0x15, 0x16, 0x17, 0x18 };
    const uint8_t pmm[8] = { 0x03, 0x01, 0x4b, 0x02, 0x4f, 0x49, 0x93, 0xff };
    std::memcpy(mock->tag.idm, idm, 8);
    std::memcpy(mock->tag.pmm, pmm, 8);
    mock->tag.systemCode = 0x0003;
    mock->tag.bitRate = 0x01; // 212 kbps
    mock->tagPresent = true;

    nfc.SetDevice(mock);
    SpiWrite(nfc, { 0x10, 0x21, 0x03, 0x03, 0x01, 0x02, 0x01 });
    (void)SpiRead(nfc); // RF_DISCOVER_RSP
    auto ntf = SpiRead(nfc);

    // Expected payload: 6 header + 1 techLen(20) + bitRate(1) + sensfLen(18) + idm(8) + pmm(8) + sys(2) + 4 tail = 31 bytes (+4 NCI header = 35)
    Check(ntf.size() == 35, "NFC-F FeliCa RF_INTF_ACTIVATED_NTF size is 35");
    if (ntf.size() == 35) {
        Check(ntf[1] == 0x61 && ntf[2] == 0x05, "FeliCa RF_INTF_ACTIVATED_NTF header");
        Check(ntf[6] == 0x03 && ntf[7] == 0x02, "FeliCa T3T protocol (0x03) and NFC-F tech (0x02)");
        Check(ntf[11] == 0x01 && ntf[12] == 18, "FeliCa 212 kbps & 18-byte SENSF_RES");
        Check(std::memcmp(&ntf[13], idm, 8) == 0, "FeliCa IDm matches");
        Check(std::memcmp(&ntf[21], pmm, 8) == 0, "FeliCa PMm matches");
        Check(ntf[29] == 0x00 && ntf[30] == 0x03, "FeliCa System Code 0x0003 (Suica) matches");
    }

    // Raw FeliCa Read Without Encryption (0x06) passthrough
    const std::vector<uint8_t> felicaReq = {
        0x10, 0x06, 0x01, 0x10, 0x03, 0x10, 0x15, 0x16, 0x17, 0x18,
        0x01, 0x0f, 0x09, 0x01, 0x80, 0x00
    };
    mock->nextRx = {
        0x1d, 0x07, 0x01, 0x10, 0x03, 0x10, 0x15, 0x16, 0x17, 0x18,
        0x00, 0x00, 0x01,
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f
    };
    std::vector<uint8_t> nciCmd = { 0x10, 0x00, 0x00, uint8_t(felicaReq.size()) };
    nciCmd.insert(nciCmd.end(), felicaReq.begin(), felicaReq.end());
    SpiWrite(nfc, nciCmd);
    (void)SpiRead(nfc); // credit
    auto resp = SpiRead(nfc);
    Check(mock->lastTx == felicaReq, "Transceive received exact FeliCa Read Without Encryption frame");
    Check(resp.size() == 4 + mock->nextRx.size() + 1 && resp[5] == 0x07 && resp.back() == 0x00,
          "NCI Data response preserves raw FeliCa 0x07 reply + trailing 0x00 status");
}

void TestIrToyPulseEncoding() {
    // Construct a synthetic 38 kHz UART2 TV-Remote bitstream:
    //   1 byte leading 0s (ignored), 342 bits of 1 (9.0 ms NEC leader mark),
    //   171 bits of 0 (4.5 ms NEC leader space), 21 bits of 1 (~553 us mark),
    //   and trailing zeros.
    std::vector<uint8_t> bits;
    auto pushBits = [&](int count, bool value) {
        for (int i = 0; i < count; i++) bits.push_back(value ? 1 : 0);
    };
    pushBits(8, false);
    pushBits(342, true);
    pushBits(171, false);
    pushBits(21, true);
    pushBits(16, false);

    // Pack MSB-first into bytes
    std::vector<uint8_t> bytes((bits.size() + 7) / 8, 0);
    for (size_t i = 0; i < bits.size(); i++) {
        if (bits[i]) bytes[i / 8] |= uint8_t(0x80u >> (i & 7));
    }

    const auto pulses = host::ir::EncodeIrToyPulses(bytes.data(), uint32_t(bytes.size()), 38000);
    // Expected: 3 pulse pairs (mark, space, mark) + 0xFF 0xFF terminator = 8 bytes
    Check(pulses.size() == 8, "EncodeIrToyPulses produces 3 durations + 0xFFFF terminator");
    if (pulses.size() == 8) {
        const uint16_t t0 = uint16_t((pulses[0] << 8) | pulses[1]);
        const uint16_t t1 = uint16_t((pulses[2] << 8) | pulses[3]);
        const uint16_t t2 = uint16_t((pulses[4] << 8) | pulses[5]);
        // 342 / 38000 s = 9000 us -> 9000 / 21.3333 = 421.875 -> 422 ticks
        // 171 / 38000 s = 4500 us -> 4500 / 21.3333 = 210.938 -> 211 ticks
        //  21 / 38000 s = 552.6 us -> 552.6 / 21.3333 = 25.9 -> 26 ticks
        Check(std::abs(int(t0) - 422) <= 2, "NEC 9.0 ms leader mark ~422 IRToy ticks");
        Check(std::abs(int(t1) - 211) <= 2, "NEC 4.5 ms leader space ~211 IRToy ticks");
        Check(std::abs(int(t2) - 26) <= 2, "NEC 553 us mark ~26 IRToy ticks");
        Check(pulses[6] == 0xff && pulses[7] == 0xff, "IRToy terminator 0xFF 0xFF present");
    }

    // All-zero buffer should yield empty vector (nothing to blast)
    const uint8_t zeros[8] = {};
    Check(host::ir::EncodeIrToyPulses(zeros, sizeof zeros, 38000).empty(),
          "All-zero IR stream produces empty IRToy payload");
}

void TestTvCodePartition() {
    const auto tv = provision::BuildOpenTvCodePartition();
    Check(tv.size() > 64 * 1024 && tv.size() <= provision::kTvCodeMaxSize, "TVcode partition size within bounds");
    if (tv.size() > 64) {
        Check(tv[0] == 3, "TVcode format version == 3");
        const uint32_t buildId = (uint32_t(tv[1]) << 24) | (uint32_t(tv[2]) << 16) |
                                 (uint32_t(tv[3]) << 8)  | uint32_t(tv[4]);
        Check(buildId == provision::kOpenTvCodeBuildId, "TVcode buildId matches kOpenTvCodeBuildId");
        const uint8_t numCats = tv[9];
        Check(numCats == 5, "TVcode has all 5 Wii U categories (C, N, S, T, Y)");

        const size_t totalSlotOff = 0x0A + size_t(numCats) * 5;
        const uint16_t totalSlots = uint16_t((tv[totalSlotOff] << 8) | tv[totalSlotOff + 1]);
        Check(totalSlots == 2411 + 1, "TVcode contains exact 2,411 Wii U codes + 1 sentinel");

        const size_t dirBase = totalSlotOff + 2;
        bool boundsOk = true;
        bool sortedOk = true;
        std::map<char, std::map<uint16_t, bool>> byCat;
        for (uint8_t ci = 0; ci < numCats; ci++) {
            const size_t co = 0x0A + size_t(ci) * 5;
            const char ch = char(tv[co]);
            const uint16_t count = uint16_t((tv[co + 1] << 8) | tv[co + 2]);
            const uint16_t first = uint16_t((tv[co + 3] << 8) | tv[co + 4]);
            uint16_t prev = 0;
            for (uint16_t i = 0; i < count; i++) {
                const size_t e = dirBase + size_t(first + i) * 8;
                const size_t en = dirBase + size_t(first + i + 1) * 8;
                const uint16_t code = uint16_t((tv[e] << 8) | tv[e + 1]);
                const uint32_t off = (uint32_t(tv[e + 2]) << 24) | (uint32_t(tv[e + 3]) << 16) |
                                     (uint32_t(tv[e + 4]) << 8)  | uint32_t(tv[e + 5]);
                const uint32_t nextOff = (uint32_t(tv[en + 2]) << 24) | (uint32_t(tv[en + 3]) << 16) |
                                         (uint32_t(tv[en + 4]) << 8)  | uint32_t(tv[en + 5]);
                const uint16_t tLen = uint16_t((tv[e + 6] << 8) | tv[e + 7]);
                const uint32_t kLen = (nextOff > off + tLen) ? (nextOff - off - tLen) : 0;
                if (i > 0 && code <= prev) sortedOk = false;
                if (tLen == 0 || tLen > 3072 || kLen == 0 || kLen > 1024) boundsOk = false;
                prev = code;
                byCat[ch][code] = true;
            }
        }
        Check(sortedOk, "All 2,411 TVcode entries strictly sorted within category");
        Check(boundsOk, "All 2,411 TVcode timing (<=3072B) and keymap (<=1024B) blobs fit LVC_ limits");
        Check(byCat['T'].size() == 1189 && byCat['C'].size() == 242 && byCat['N'].size() == 47 &&
              byCat['S'].size() == 868 && byCat['Y'].size() == 65,
              "Exact per-category counts match Wii U System Settings (T:1189 C:242 N:47 S:868 Y:65)");
        Check(byCat['T'].count(1758) && byCat['T'].count(2051) && byCat['T'].count(1423) &&
              byCat['T'].count(0) && byCat['T'].count(1480) && byCat['T'].count(1867) &&
              byCat['T'].count(54) && byCat['T'].count(93) && byCat['T'].count(53) &&
              byCat['T'].count(47) && byCat['C'].count(1376) && byCat['C'].count(1877) &&
              byCat['N'].count(1272) && byCat['S'].count(1377) && byCat['S'].count(775) &&
              byCat['S'].count(1175) && byCat['Y'].count(1633) && byCat['Y'].count(490),
              "Representative Wii U codes present across all 5 categories");
        Check(!byCat['T'].count(3761) && !byCat['T'].count(3919) && !byCat['T'].count(4398) &&
              !byCat['C'].count(476),
              "Non-Wii-U codes excluded");
        std::printf("[TVcode] partition=%zu bytes (%.1f%% of 1.875 MiB), %u codes across %u categories\n",
                    tv.size(), 100.0 * double(tv.size()) / double(provision::kTvCodeMaxSize),
                    unsigned(totalSlots - 1), unsigned(numCats));
    }
}

void TestHostDiscoverySmoke() {
    // Smoke-test real host hardware queries (must not crash when no dongles are attached)
    const bool hp = host::HostHeadphonesConnected();
    const auto nfcReaders = host::nfc::ListReaders();
    const auto irAdapters = host::ir::ListAdapters();
    std::printf("[host] headphones=%s nfc_readers=%zu ir_adapters=%zu\n",
                hp ? "yes" : "no", nfcReaders.size(), irAdapters.size());
}

} // namespace

int main() {
    TestNfcType2Amiibo();
    TestNfcFeliCa();
    TestIrToyPulseEncoding();
    TestTvCodePartition();
    TestHostDiscoverySmoke();
    if (gFailures == 0) {
        std::printf("hardware_peripherals_check: all checks passed\n");
        return 0;
    }
    std::fprintf(stderr, "hardware_peripherals_check: %d failure(s)\n", gFailures);
    return 1;
}
