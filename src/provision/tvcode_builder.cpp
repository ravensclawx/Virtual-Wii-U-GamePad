#include "provision/tvcode_builder.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

namespace provision {

namespace {

// Wii U GamePad TV Remote key indices (0..60, verified from LVC_ 0x5ee70..0x5f190)
enum TvKey : int {
    kKeyPower = 0x00,
    kKeyChUp  = 0x01,
    kKeyChDn  = 0x02,
    kKeyVolUp = 0x03,
    kKeyVolDn = 0x04,
    kKeyMute  = 0x05,
    kKey0     = 0x0A,
    kKey1     = 0x0B,
    kKey2     = 0x0C,
    kKey3     = 0x0D,
    kKey4     = 0x0E,
    kKey5     = 0x0F,
    kKey6     = 0x10,
    kKey7     = 0x11,
    kKey8     = 0x12,
    kKey9     = 0x13,
    kKeyInput = 0x34,
    kKeyMenu  = 0x35,
    kKeyUp    = 0x38,
    kKeyDown  = 0x39,
    kKeyLeft  = 0x3A,
    kKeyRight = 0x3B,
    kKeyOk    = 0x3C,
};

constexpr int kNumKeys = 61; // 0x3D

class BitWriter {
public:
    void Put(uint32_t val, int nbits) {
        for (int i = nbits - 1; i >= 0; i--) {
            bits_.push_back(uint8_t((val >> i) & 1u));
        }
    }

    std::vector<uint8_t> Finish() const {
        const size_t nbytes = (bits_.size() + 7) / 8;
        std::vector<uint8_t> out(nbytes, 0);
        for (size_t i = 0; i < bits_.size(); i++) {
            if (bits_[i]) out[i / 8] |= uint8_t(0x80u >> (i & 7));
        }
        return out;
    }

private:
    std::vector<uint8_t> bits_;
};

int BitLen(uint32_t maxIndex) {
    if (maxIndex <= 1) return 1;
    int bits = 0;
    while (maxIndex > 0) {
        bits++;
        maxIndex >>= 1;
    }
    return bits;
}

void AppendBe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(uint8_t((v >> 8) & 0xFFu));
    out.push_back(uint8_t(v & 0xFFu));
}

void AppendBe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t((v >> 24) & 0xFFu));
    out.push_back(uint8_t((v >> 16) & 0xFFu));
    out.push_back(uint8_t((v >> 8) & 0xFFu));
    out.push_back(uint8_t(v & 0xFFu));
}

struct DeviceBlob {
    std::vector<uint8_t> timing;
    std::vector<uint8_t> keymap;
};

struct KeyBinding {
    int key;
    uint32_t cmd;
};

// Generic helper that packs a carrier frequency, timing table, burst dictionary, sequences,
// and key->(onceSeq, repeatSeq) map into LVC_'s exact TVcode v3 format.
DeviceBlob PackTvCodeDevice(uint32_t carrierHz,
                            int repeatDelayTens,
                            const std::vector<uint32_t>& longTimingsUs,
                            const std::vector<uint32_t>& shortTimingsUs,
                            const std::vector<std::vector<uint32_t>>& bursts,
                            const std::vector<std::vector<uint32_t>>& seqs,
                            const std::map<int, std::pair<int, int>>& keySeqs) {
    const uint32_t N = uint32_t(longTimingsUs.size() + shortTimingsUs.size());
    const uint32_t L = uint32_t(longTimingsUs.size());
    const int tBits = BitLen(N - 1);

    const uint32_t B = uint32_t(bursts.size());
    const int bBits = BitLen(B - 1);
    uint32_t maxBurstLen = 1;
    for (const auto& b : bursts) maxBurstLen = std::max(maxBurstLen, uint32_t(b.size()));
    const int bLenBits = std::clamp(BitLen(maxBurstLen - 1), 3, 6);

    const uint32_t S = uint32_t(seqs.size());
    const int sBits = BitLen(S - 1);
    uint32_t maxSeqLen = 1;
    for (const auto& s : seqs) maxSeqLen = std::max(maxSeqLen, uint32_t(s.size()));
    const int sLenBits = std::clamp(BitLen(maxSeqLen - 1), 3, 10);

    // Carrier period parameter in 10 ns units: freqHz = 100,000,000 / carrierParam
    const uint32_t carrierParam = std::clamp<uint32_t>(uint32_t(std::lround(100000000.0 / double(carrierHz))), 1000, 4095);

    BitWriter tb;
    tb.Put(0, 4);                                       // version = 0
    tb.Put(0, 4);                                       // mode = 0 (standard timing)
    tb.Put(carrierParam, 12);
    tb.Put(uint32_t(std::clamp(repeatDelayTens, 1, 15)), 4);
    tb.Put(N - 1, 6);
    tb.Put(L, 4);
    for (uint32_t us : longTimingsUs)  tb.Put(std::min<uint32_t>(0xFFFFu, uint32_t(std::lround(us / 8.0))), 16);
    for (uint32_t us : shortTimingsUs) tb.Put(std::min<uint32_t>(0x0FFFu, uint32_t(std::lround(us / 4.0))), 12);

    tb.Put(B - 1, 6);
    tb.Put(uint32_t(bLenBits - 3), 2);
    for (const auto& b : bursts) tb.Put(uint32_t(b.size() - 1), bLenBits);
    for (const auto& b : bursts) {
        for (uint32_t ti : b) tb.Put(ti, tBits);
    }

    tb.Put(S - 1, 10);
    tb.Put(uint32_t(sLenBits - 3), 3);
    for (const auto& s : seqs) tb.Put(uint32_t(s.size() - 1), sLenBits);
    for (const auto& s : seqs) {
        for (uint32_t bi : s) tb.Put(bi, bBits);
    }

    BitWriter kb;
    kb.Put(uint32_t(sBits), 4);
    kb.Put(0, 4); // 1 toggle state
    for (int k = 0; k < kNumKeys; k++) {
        auto it = keySeqs.find(k);
        if (it == keySeqs.end()) {
            kb.Put(0, 3);
        } else if (it->second.second >= 0) {
            kb.Put(0b110, 3); // once + repeat
            kb.Put(uint32_t(it->second.first), sBits);
            kb.Put(uint32_t(it->second.second), sBits);
        } else {
            kb.Put(0b100, 3); // once only
            kb.Put(uint32_t(it->second.first), sBits);
        }
    }

    return { tb.Finish(), kb.Finish() };
}

// Standard 38 kHz NEC (8-bit address + inverted address, or 16-bit extended address)
DeviceBlob BuildNecDevice(uint16_t addr, bool extendedAddr, const std::vector<KeyBinding>& keys) {
    // Long timings (16-bit, *8 us): [0]=40000, [1]=96000
    // Short timings (12-bit, *4 us): [2]=9000, [3]=4500, [4]=560, [5]=1690, [6]=2250
    const std::vector<uint32_t> longUs  = { 40000, 96000 };
    const std::vector<uint32_t> shortUs = { 9000, 4500, 560, 1690, 2250 };
    const std::vector<std::vector<uint32_t>> bursts = {
        { 2, 3 },          // 0: Leader (9000 mark, 4500 space)
        { 4, 4 },          // 1: Bit 0  (560, 560)
        { 4, 5 },          // 2: Bit 1  (560, 1690)
        { 4, 0 },          // 3: Stop + 40 ms gap
        { 2, 6, 4, 1 },    // 4: NEC repeat frame (9000, 2250, 560, 96000)
    };

    std::vector<std::vector<uint32_t>> seqs;
    seqs.push_back({ 4 }); // seq 0 = repeat
    std::map<uint32_t, int> cmdSeq;
    std::map<int, std::pair<int, int>> keySeqs;

    const uint32_t loAddr = extendedAddr ? (addr & 0xFFFFu) : ((addr & 0xFFu) | (((~addr) & 0xFFu) << 8));
    for (const auto& kb : keys) {
        auto it = cmdSeq.find(kb.cmd);
        int idx = 0;
        if (it != cmdSeq.end()) {
            idx = it->second;
        } else {
            const uint32_t cmd8 = kb.cmd & 0xFFu;
            const uint32_t word = loAddr | (cmd8 << 16) | (((~cmd8) & 0xFFu) << 24);
            std::vector<uint32_t> sq;
            sq.reserve(34);
            sq.push_back(0);
            for (int b = 0; b < 32; b++) sq.push_back(((word >> b) & 1u) ? 2u : 1u);
            sq.push_back(3);
            idx = int(seqs.size());
            seqs.push_back(std::move(sq));
            cmdSeq[kb.cmd] = idx;
        }
        keySeqs[kb.key] = { idx, 0 };
    }
    return PackTvCodeDevice(38000, 10, longUs, shortUs, bursts, seqs, keySeqs);
}

// Samsung32 (38 kHz, 4500/4500 leader, addr, addr, cmd, ~cmd)
DeviceBlob BuildSamsung32Device(uint8_t addr, const std::vector<KeyBinding>& keys) {
    const std::vector<uint32_t> longUs  = { 46000 };
    const std::vector<uint32_t> shortUs = { 4500, 560, 1690 };
    const std::vector<std::vector<uint32_t>> bursts = {
        { 1, 1 }, // 0: Leader (4500, 4500)
        { 2, 2 }, // 1: Bit 0  (560, 560)
        { 2, 3 }, // 2: Bit 1  (560, 1690)
        { 2, 0 }, // 3: Stop + 46 ms gap
    };
    std::vector<std::vector<uint32_t>> seqs;
    std::map<uint32_t, int> cmdSeq;
    std::map<int, std::pair<int, int>> keySeqs;

    for (const auto& kb : keys) {
        auto it = cmdSeq.find(kb.cmd);
        int idx = 0;
        if (it != cmdSeq.end()) {
            idx = it->second;
        } else {
            const uint32_t cmd8 = kb.cmd & 0xFFu;
            const uint32_t word = uint32_t(addr) | (uint32_t(addr) << 8) | (cmd8 << 16) | (((~cmd8) & 0xFFu) << 24);
            std::vector<uint32_t> sq;
            sq.reserve(34);
            sq.push_back(0);
            for (int b = 0; b < 32; b++) sq.push_back(((word >> b) & 1u) ? 2u : 1u);
            sq.push_back(3);
            idx = int(seqs.size());
            seqs.push_back(std::move(sq));
            cmdSeq[kb.cmd] = idx;
        }
        keySeqs[kb.key] = { idx, idx };
    }
    return PackTvCodeDevice(38000, 10, longUs, shortUs, bursts, seqs, keySeqs);
}

// Sony SIRC-12 (40 kHz, 2400/600 leader, 7-bit cmd + 5-bit addr LSB-first)
DeviceBlob BuildSonySirc12Device(uint8_t addr5, const std::vector<KeyBinding>& keys) {
    const std::vector<uint32_t> longUs  = { 25000 };
    const std::vector<uint32_t> shortUs = { 2400, 1200, 600 };
    const std::vector<std::vector<uint32_t>> bursts = {
        { 1, 3 }, // 0: Leader (2400, 600)
        { 3, 3 }, // 1: Bit 0  (600, 600)
        { 2, 3 }, // 2: Bit 1  (1200, 600)
        { 3, 0 }, // 3: Last bit 0 + 25 ms gap
        { 2, 0 }, // 4: Last bit 1 + 25 ms gap
    };
    std::vector<std::vector<uint32_t>> seqs;
    std::map<uint32_t, int> cmdSeq;
    std::map<int, std::pair<int, int>> keySeqs;

    for (const auto& kb : keys) {
        auto it = cmdSeq.find(kb.cmd);
        int idx = 0;
        if (it != cmdSeq.end()) {
            idx = it->second;
        } else {
            const uint32_t word = (kb.cmd & 0x7Fu) | ((uint32_t(addr5) & 0x1Fu) << 7);
            std::vector<uint32_t> sq;
            sq.reserve(13);
            sq.push_back(0);
            for (int b = 0; b < 11; b++) sq.push_back(((word >> b) & 1u) ? 2u : 1u);
            sq.push_back(((word >> 11) & 1u) ? 4u : 3u);
            idx = int(seqs.size());
            seqs.push_back(std::move(sq));
            cmdSeq[kb.cmd] = idx;
        }
        keySeqs[kb.key] = { idx, idx };
    }
    return PackTvCodeDevice(40000, 5, longUs, shortUs, bursts, seqs, keySeqs);
}

// Panasonic Kaseikyo-48 (36.7 kHz, 3500/1750 leader, 6 bytes LSB-first)
DeviceBlob BuildPanasonicDevice(const std::vector<KeyBinding>& keys) {
    const std::vector<uint32_t> longUs  = { 74000 };
    const std::vector<uint32_t> shortUs = { 3500, 1750, 432, 1300 };
    const std::vector<std::vector<uint32_t>> bursts = {
        { 1, 2 }, // 0: Leader (3500, 1750)
        { 3, 3 }, // 1: Bit 0  (432, 432)
        { 3, 4 }, // 2: Bit 1  (432, 1300)
        { 3, 0 }, // 3: Stop + 74 ms gap
    };
    std::vector<std::vector<uint32_t>> seqs;
    std::map<uint32_t, int> cmdSeq;
    std::map<int, std::pair<int, int>> keySeqs;

    for (const auto& kb : keys) {
        auto it = cmdSeq.find(kb.cmd);
        int idx = 0;
        if (it != cmdSeq.end()) {
            idx = it->second;
        } else {
            const uint8_t b0 = 0x02, b1 = 0x20, b2 = 0x80, b3 = 0x00, b4 = uint8_t(kb.cmd & 0xFFu);
            const uint8_t b5 = uint8_t(b2 ^ b3 ^ b4);
            const uint8_t bytes[6] = { b0, b1, b2, b3, b4, b5 };
            std::vector<uint32_t> sq;
            sq.reserve(50);
            sq.push_back(0);
            for (int bi = 0; bi < 6; bi++) {
                for (int bit = 0; bit < 8; bit++) {
                    sq.push_back(((bytes[bi] >> bit) & 1u) ? 2u : 1u);
                }
            }
            sq.push_back(3);
            idx = int(seqs.size());
            seqs.push_back(std::move(sq));
            cmdSeq[kb.cmd] = idx;
        }
        keySeqs[kb.key] = { idx, idx };
    }
    return PackTvCodeDevice(36700, 13, longUs, shortUs, bursts, seqs, keySeqs);
}

} // namespace

std::vector<uint8_t> BuildOpenTvCodePartition() {
    // Standard public IR code tables per TV brand
    const DeviceBlob vizio = BuildNecDevice(0x04, false, {
        { kKeyPower, 0x08 }, { kKeyInput, 0x2F }, { kKeyMute, 0x09 },
        { kKeyVolUp, 0x02 }, { kKeyVolDn, 0x03 },
        { kKeyChUp,  0x00 }, { kKeyChDn,  0x01 },
        { kKey0, 0x10 }, { kKey1, 0x11 }, { kKey2, 0x12 }, { kKey3, 0x13 }, { kKey4, 0x14 },
        { kKey5, 0x15 }, { kKey6, 0x16 }, { kKey7, 0x17 }, { kKey8, 0x18 }, { kKey9, 0x19 },
        { kKeyUp, 0x40 }, { kKeyDown, 0x41 }, { kKeyLeft, 0x07 }, { kKeyRight, 0x06 },
        { kKeyOk, 0x44 }, { kKeyMenu, 0x43 },
    });

    const DeviceBlob lg = BuildNecDevice(0x04, false, {
        { kKeyPower, 0x08 }, { kKeyInput, 0x0B }, { kKeyMute, 0x09 },
        { kKeyVolUp, 0x02 }, { kKeyVolDn, 0x03 },
        { kKeyChUp,  0x00 }, { kKeyChDn,  0x01 },
        { kKey0, 0x10 }, { kKey1, 0x11 }, { kKey2, 0x12 }, { kKey3, 0x13 }, { kKey4, 0x14 },
        { kKey5, 0x15 }, { kKey6, 0x16 }, { kKey7, 0x17 }, { kKey8, 0x18 }, { kKey9, 0x19 },
        { kKeyUp, 0x40 }, { kKeyDown, 0x41 }, { kKeyLeft, 0x07 }, { kKeyRight, 0x06 },
        { kKeyOk, 0x44 }, { kKeyMenu, 0x43 },
    });

    const DeviceBlob samsung = BuildSamsung32Device(0x07, {
        { kKeyPower, 0x02 }, { kKeyInput, 0x01 }, { kKeyMute, 0x0F },
        { kKeyVolUp, 0x07 }, { kKeyVolDn, 0x0B },
        { kKeyChUp,  0x12 }, { kKeyChDn,  0x10 },
        { kKey1, 0x04 }, { kKey2, 0x05 }, { kKey3, 0x06 },
        { kKey4, 0x08 }, { kKey5, 0x09 }, { kKey6, 0x0A },
        { kKey7, 0x0C }, { kKey8, 0x0D }, { kKey9, 0x0E }, { kKey0, 0x11 },
        { kKeyUp, 0x60 }, { kKeyDown, 0x61 }, { kKeyLeft, 0x65 }, { kKeyRight, 0x62 },
        { kKeyOk, 0x68 }, { kKeyMenu, 0x1A },
    });

    const DeviceBlob sony = BuildSonySirc12Device(0x01, {
        { kKeyPower, 0x15 }, { kKeyInput, 0x25 }, { kKeyMute, 0x14 },
        { kKeyVolUp, 0x12 }, { kKeyVolDn, 0x13 },
        { kKeyChUp,  0x10 }, { kKeyChDn,  0x11 },
        { kKey1, 0x00 }, { kKey2, 0x01 }, { kKey3, 0x02 }, { kKey4, 0x03 }, { kKey5, 0x04 },
        { kKey6, 0x05 }, { kKey7, 0x06 }, { kKey8, 0x07 }, { kKey9, 0x08 }, { kKey0, 0x09 },
        { kKeyUp, 0x74 }, { kKeyDown, 0x75 }, { kKeyLeft, 0x34 }, { kKeyRight, 0x33 },
        { kKeyOk, 0x65 }, { kKeyMenu, 0x60 },
    });

    const DeviceBlob panasonic = BuildPanasonicDevice({
        { kKeyPower, 0x3D }, { kKeyInput, 0x05 }, { kKeyMute, 0x32 },
        { kKeyVolUp, 0x20 }, { kKeyVolDn, 0x21 },
        { kKeyChUp,  0x34 }, { kKeyChDn,  0x35 },
        { kKey1, 0x10 }, { kKey2, 0x11 }, { kKey3, 0x12 }, { kKey4, 0x13 }, { kKey5, 0x14 },
        { kKey6, 0x15 }, { kKey7, 0x16 }, { kKey8, 0x17 }, { kKey9, 0x18 }, { kKey0, 0x19 },
        { kKeyUp, 0x4A }, { kKeyDown, 0x4B }, { kKeyLeft, 0x4E }, { kKeyRight, 0x4F },
        { kKeyOk, 0x49 }, { kKeyMenu, 0x4C },
    });

    const DeviceBlob toshiba = BuildNecDevice(0x40, false, {
        { kKeyPower, 0x12 }, { kKeyInput, 0x0F }, { kKeyMute, 0x10 },
        { kKeyVolUp, 0x1A }, { kKeyVolDn, 0x1E },
        { kKeyChUp,  0x1B }, { kKeyChDn,  0x1F },
        { kKey0, 0x00 }, { kKey1, 0x01 }, { kKey2, 0x02 }, { kKey3, 0x03 }, { kKey4, 0x04 },
        { kKey5, 0x05 }, { kKey6, 0x06 }, { kKey7, 0x07 }, { kKey8, 0x08 }, { kKey9, 0x09 },
        { kKeyUp, 0x19 }, { kKeyDown, 0x1D }, { kKeyLeft, 0x42 }, { kKeyRight, 0x40 },
        { kKeyOk, 0x21 }, { kKeyMenu, 0x5B },
    });

    const DeviceBlob insignia = BuildNecDevice(0x05, false, {
        { kKeyPower, 0x0F }, { kKeyInput, 0x0B }, { kKeyMute, 0x0E },
        { kKeyVolUp, 0x10 }, { kKeyVolDn, 0x11 },
        { kKeyChUp,  0x12 }, { kKeyChDn,  0x13 },
        { kKey0, 0x00 }, { kKey1, 0x01 }, { kKey2, 0x02 }, { kKey3, 0x03 }, { kKey4, 0x04 },
        { kKey5, 0x05 }, { kKey6, 0x06 }, { kKey7, 0x07 }, { kKey8, 0x08 }, { kKey9, 0x09 },
        { kKeyUp, 0x40 }, { kKeyDown, 0x41 }, { kKeyLeft, 0x42 }, { kKeyRight, 0x43 },
        { kKeyOk, 0x44 }, { kKeyMenu, 0x16 },
    });

    const DeviceBlob hisense = BuildNecDevice(0x04, false, {
        { kKeyPower, 0x0D }, { kKeyInput, 0x12 }, { kKeyMute, 0x0E },
        { kKeyVolUp, 0x44 }, { kKeyVolDn, 0x43 },
        { kKeyChUp,  0x48 }, { kKeyChDn,  0x49 },
        { kKey0, 0x00 }, { kKey1, 0x01 }, { kKey2, 0x02 }, { kKey3, 0x03 }, { kKey4, 0x04 },
        { kKey5, 0x05 }, { kKey6, 0x06 }, { kKey7, 0x07 }, { kKey8, 0x08 }, { kKey9, 0x09 },
    });

    const DeviceBlob rokuTv = BuildNecDevice(0xC7EA, true, {
        { kKeyPower, 0x17 }, { kKeyInput, 0x03 }, { kKeyMute, 0x20 },
        { kKeyVolUp, 0x0F }, { kKeyVolDn, 0x10 },
        { kKeyUp, 0x19 }, { kKeyDown, 0x33 }, { kKeyLeft, 0x1E }, { kKeyRight, 0x2D },
        { kKeyOk, 0x2A }, { kKeyMenu, 0x03 },
    });

    const DeviceBlob sanyo = BuildNecDevice(0x38, false, {
        { kKeyPower, 0x12 }, { kKeyInput, 0x13 }, { kKeyMute, 0x17 },
        { kKeyVolUp, 0x0E }, { kKeyVolDn, 0x0F },
        { kKeyChUp,  0x0A }, { kKeyChDn,  0x0B },
        { kKey0, 0x00 }, { kKey1, 0x01 }, { kKey2, 0x02 }, { kKey3, 0x03 }, { kKey4, 0x04 },
        { kKey5, 0x05 }, { kKey6, 0x06 }, { kKey7, 0x07 }, { kKey8, 0x08 }, { kKey9, 0x09 },
    });

    // Map Wii U System Settings UEI TV codes (Txxxx) to brand profiles
    std::map<uint16_t, const DeviceBlob*> tvCodes;
    auto addCodes = [&](const DeviceBlob& blob, std::initializer_list<uint16_t> codes) {
        for (uint16_t c : codes) tvCodes[c] = &blob;
    };

    // Vizio
    addCodes(vizio, { 1758, 1756, 864, 885, 2707, 3761 });
    // LG
    addCodes(lg, { 1423, 178, 1265, 1178, 17, 2358, 2731, 1840 });
    // Samsung
    addCodes(samsung, { 2051, 812, 60, 702, 814, 1060, 1959, 1575 });
    // Sony
    addCodes(sony, { 0, 810, 834, 1317, 1685, 1751, 1100 });
    // Panasonic
    addCodes(panasonic, { 1480, 250, 51, 650, 1291, 1941, 1636 });
    // Toshiba
    addCodes(toshiba, { 1524, 156, 1256, 1656, 1935, 1156, 2006 });
    // Insignia / Dynex
    addCodes(insignia, { 2049, 1204, 1564, 1641, 2417, 1463 });
    // Hisense
    addCodes(hisense, { 748, 1314, 2183, 3519, 2098 });
    // TCL / Roku TV
    addCodes(rokuTv, { 2434, 3183, 3919, 4398 });
    // Sanyo
    addCodes(sanyo, { 1142, 154, 88, 799 });

    // Assemble TVcode v3 partition:
    //   [0x00] version = 3
    //   [0x01..0x04] build id BE32
    //   [0x05..0x08] reserved
    //   [0x09] numCategories = 1 ('T')
    //   [0x0A..0x0E] category 'T', deviceCount BE16, firstIndex BE16 (0)
    //   [0x0F..0x10] totalDirectorySlots BE16 (deviceCount + 1 sentinel)
    //   [0x11..] directory entries (8 bytes each: devCode BE16, offset BE32, timingLen BE16)
    //   [dataBase..] concatenated (timingBlob + keymapBlob) payloads
    std::vector<uint8_t> out;
    out.push_back(3);
    AppendBe32(out, 0x00000001u);
    AppendBe32(out, 0x00000000u);
    out.push_back(1); // 1 category: 'T'
    out.push_back(uint8_t('T'));
    AppendBe16(out, uint16_t(tvCodes.size()));
    AppendBe16(out, 0);

    AppendBe16(out, uint16_t(tvCodes.size() + 1)); // +1 trailing sentinel
    uint32_t payloadOff = 0;
    std::vector<uint8_t> payloads;
    for (const auto& [code, blob] : tvCodes) {
        AppendBe16(out, code);
        AppendBe32(out, payloadOff);
        AppendBe16(out, uint16_t(blob->timing.size()));
        payloads.insert(payloads.end(), blob->timing.begin(), blob->timing.end());
        payloads.insert(payloads.end(), blob->keymap.begin(), blob->keymap.end());
        payloadOff += uint32_t(blob->timing.size() + blob->keymap.size());
    }
    // Sentinel entry giving end-of-payload offset for last device's keymap length
    AppendBe16(out, 0);
    AppendBe32(out, payloadOff);
    AppendBe16(out, 0);

    out.insert(out.end(), payloads.begin(), payloads.end());
    return out;
}

bool EnsureTvCodePartition(const std::string& flashPath) {
    FILE* f = std::fopen(flashPath.c_str(), "r+b");
    if (!f) return false;
    if (std::fseek(f, long(kTvCodeFlashOffset), SEEK_SET) != 0) {
        std::fclose(f);
        return false;
    }
    uint8_t magic = 0;
    if (std::fread(&magic, 1, 1, f) != 1) {
        std::fclose(f);
        return false;
    }
    // Preserve any real factory TVcode partition (or already populated open TVcode)
    if (magic != 0xFFu) {
        std::fclose(f);
        return true;
    }
    const auto tvcode = BuildOpenTvCodePartition();
    if (tvcode.empty() || tvcode.size() > kTvCodeMaxSize) {
        std::fclose(f);
        return false;
    }
    bool ok = (std::fseek(f, long(kTvCodeFlashOffset), SEEK_SET) == 0 &&
               std::fwrite(tvcode.data(), 1, tvcode.size(), f) == tvcode.size() &&
               std::fflush(f) == 0);
    std::fclose(f);
    if (ok) {
        std::printf("[TVcode] Installed open-source IR code database (%zu bytes) at 0x%07x\n",
                    tvcode.size(), kTvCodeFlashOffset);
    }
    return ok;
}

} // namespace provision
