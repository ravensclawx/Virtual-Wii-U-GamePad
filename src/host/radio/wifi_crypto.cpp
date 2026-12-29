#include "host/radio/wifi_crypto.h"
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <cstring>

namespace host::radio::crypto {

// Exact Nintendo Wii U RSN IE verified from Wii U GamePad Wi-Fi firmware (OUI A4:C0:E1)
const uint8_t kNintendoRsnIe[22] = {
    0x30, 0x14,
    0x01, 0x00,                   // RSN version 1
    0xA4, 0xC0, 0xE1, 0x04,       // Group cipher: Nintendo CCMP
    0x01, 0x00,                   // Pairwise count: 1
    0xA4, 0xC0, 0xE1, 0x04,       // Pairwise cipher: Nintendo CCMP
    0x01, 0x00,                   // AKM count: 1
    0xA4, 0xC0, 0xE1, 0x02,       // AKM: Nintendo PSK
    0x00, 0x00                    // RSN capabilities
};

const uint8_t kNintendoOui[3] = { 0xA4, 0xC0, 0xE1 };

namespace {

int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

void BuildCcmpAadAndNonce(const uint8_t* hdr, size_t hdrLen, uint64_t pn,
                          uint8_t aad[24], size_t& aadLen, uint8_t nonce[13]) {
    const bool isQos = ((hdr[0] & 0x8C) == 0x88) && hdrLen >= 26;

    // IEEE 802.11-2012 11.4.3.3.3 AAD
    aad[0] = uint8_t(hdr[0] & 0x8Fu);               // mask subtype bits 4..6 (keep QoS bit 7)
    // Mask Retry/PwrMgt/MoreData (and Order bit 7 for QoS Data frames per 802.11n), force Protected=1
    aad[1] = uint8_t((hdr[1] & (isQos ? 0x47u : 0xC7u)) | 0x40u);
    std::memcpy(aad + 2, hdr + 4, 18);              // A1 (6), A2 (6), A3 (6)
    aad[20] = uint8_t(hdr[22] & 0x0Fu);             // Sequence Control: fragment only
    aad[21] = 0x00;
    if (isQos) {
        aad[22] = uint8_t(hdr[24] & 0x0Fu);         // QoS TID only
        aad[23] = 0x00;
        aadLen = 24;
    } else {
        aadLen = 22;
    }

    // IEEE 802.11i 8.3.3.3.2 Nonce: priority(1) | A2(6) | PN5..PN0(6)
    nonce[0] = isQos ? uint8_t(hdr[24] & 0x0Fu) : 0x00;
    std::memcpy(nonce + 1, hdr + 10, 6);            // A2
    nonce[7]  = uint8_t((pn >> 40) & 0xFFu);
    nonce[8]  = uint8_t((pn >> 32) & 0xFFu);
    nonce[9]  = uint8_t((pn >> 24) & 0xFFu);
    nonce[10] = uint8_t((pn >> 16) & 0xFFu);
    nonce[11] = uint8_t((pn >> 8)  & 0xFFu);
    nonce[12] = uint8_t(pn & 0xFFu);
}

struct ThreadLocalCipherCtx {
    EVP_CIPHER_CTX* ctx = nullptr;
    ThreadLocalCipherCtx() : ctx(EVP_CIPHER_CTX_new()) {}
    ~ThreadLocalCipherCtx() { if (ctx) EVP_CIPHER_CTX_free(ctx); }
};

EVP_CIPHER_CTX* BorrowCcmCtx() {
    thread_local ThreadLocalCipherCtx holder;
    if (holder.ctx) EVP_CIPHER_CTX_reset(holder.ctx);
    return holder.ctx;
}

} // namespace

bool ParsePmk(const std::string& key, const std::string& ssid, uint8_t outPmk[32]) {
    if (key.empty()) return false;
    // 64 hex chars -> 32-byte raw PMK
    if (key.size() == 64) {
        bool allHex = true;
        for (char c : key) if (HexVal(c) < 0) { allHex = false; break; }
        if (allHex) {
            for (int i = 0; i < 32; i++) {
                outPmk[i] = uint8_t((HexVal(key[i * 2]) << 4) | HexVal(key[i * 2 + 1]));
            }
            return true;
        }
    }
    // 32-byte raw binary PMK if non-printable
    if (key.size() == 32) {
        bool anyNonPrint = false;
        for (unsigned char c : key) if (c < 0x20 || c > 0x7E) { anyNonPrint = true; break; }
        if (anyNonPrint) {
            std::memcpy(outPmk, key.data(), 32);
            return true;
        }
    }
    // Fallback: IEEE 802.11i PBKDF2-HMAC-SHA1 (4096 iterations)
    return PKCS5_PBKDF2_HMAC_SHA1(key.data(), int(key.size()),
                                  reinterpret_cast<const unsigned char*>(ssid.data()), int(ssid.size()),
                                  4096, 32, outPmk) == 1;
}

void DeriveNintendoPtk(const uint8_t pmk[32],
                       const uint8_t aa[6], const uint8_t spa[6],
                       const uint8_t anonce[32], const uint8_t snonce[32],
                       uint8_t outPtk[48]) {
    // IEEE 802.11i PRF-384(PMK, "Pairwise key expansion", min(AA,SPA)||max(AA,SPA)||min(AN,SN)||max(AN,SN))
    static const char kLabel[] = "Pairwise key expansion";
    constexpr size_t kLabelLen = sizeof(kLabel) - 1; // 22 bytes

    uint8_t msg[kLabelLen + 1 + 76 + 1];
    size_t pos = 0;
    std::memcpy(msg + pos, kLabel, kLabelLen); pos += kLabelLen;
    msg[pos++] = 0x00;

    if (std::memcmp(aa, spa, 6) < 0) {
        std::memcpy(msg + pos, aa, 6);  pos += 6;
        std::memcpy(msg + pos, spa, 6); pos += 6;
    } else {
        std::memcpy(msg + pos, spa, 6); pos += 6;
        std::memcpy(msg + pos, aa, 6);  pos += 6;
    }

    if (std::memcmp(anonce, snonce, 32) < 0) {
        std::memcpy(msg + pos, anonce, 32); pos += 32;
        std::memcpy(msg + pos, snonce, 32); pos += 32;
    } else {
        std::memcpy(msg + pos, snonce, 32); pos += 32;
        std::memcpy(msg + pos, anonce, 32); pos += 32;
    }

    uint8_t raw[60];
    for (uint8_t ctr = 0; ctr < 3; ctr++) {
        msg[pos] = ctr;
        unsigned int mdLen = 20;
        HMAC(EVP_sha1(), pmk, 32, msg, pos + 1, raw + ctr * 20, &mdLen);
    }

    // Nintendo Wii U GamePad Wi-Fi PTK quirk (verified from gp_wifi.bin 0x24b78..0x24c38):
    // 48-byte PTK is rotated LEFT by 3 bytes: dst[0..44] = raw[3..47], dst[45..47] = raw[0..2].
    std::memcpy(outPtk, raw + 3, 45);
    std::memcpy(outPtk + 45, raw, 3);
}

bool ComputeEapolMic(const uint8_t kck[16], const uint8_t* eapol, size_t len, uint8_t outMic[16]) {
    if (len < 99) return false;
    std::vector<uint8_t> tmp(eapol, eapol + len);
    std::memset(tmp.data() + 81, 0, 16);
    uint8_t full[20];
    unsigned int mdLen = 20;
    if (!HMAC(EVP_sha1(), kck, 16, tmp.data(), tmp.size(), full, &mdLen)) return false;
    std::memcpy(outMic, full, 16);
    return true;
}

bool AesKeyWrap(const uint8_t kek[16], const uint8_t* plain, size_t plainLen, std::vector<uint8_t>& outWrapped) {
    if (plainLen < 16 || (plainLen % 8) != 0) return false;
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    EVP_CIPHER_CTX_set_flags(ctx, EVP_CIPHER_CTX_FLAG_WRAP_ALLOW);
    bool ok = false;
    outWrapped.resize(plainLen + 8);
    int outl = 0, finl = 0;
    if (EVP_EncryptInit_ex(ctx, EVP_aes_128_wrap(), nullptr, kek, nullptr) == 1 &&
        EVP_EncryptUpdate(ctx, outWrapped.data(), &outl, plain, int(plainLen)) == 1 &&
        EVP_EncryptFinal_ex(ctx, outWrapped.data() + outl, &finl) == 1) {
        outWrapped.resize(size_t(outl + finl));
        ok = (outWrapped.size() == plainLen + 8);
    }
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

bool AesKeyUnwrap(const uint8_t kek[16], const uint8_t* wrapped, size_t wrappedLen, std::vector<uint8_t>& outPlain) {
    if (wrappedLen < 24 || (wrappedLen % 8) != 0) return false;
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    EVP_CIPHER_CTX_set_flags(ctx, EVP_CIPHER_CTX_FLAG_WRAP_ALLOW);
    bool ok = false;
    outPlain.resize(wrappedLen);
    int outl = 0, finl = 0;
    if (EVP_DecryptInit_ex(ctx, EVP_aes_128_wrap(), nullptr, kek, nullptr) == 1 &&
        EVP_DecryptUpdate(ctx, outPlain.data(), &outl, wrapped, int(wrappedLen)) == 1 &&
        EVP_DecryptFinal_ex(ctx, outPlain.data() + outl, &finl) == 1) {
        outPlain.resize(size_t(outl + finl));
        ok = (outPlain.size() == wrappedLen - 8);
    }
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

bool CcmpEncrypt(const uint8_t key[16], uint8_t keyId, uint64_t pn,
                 const uint8_t* dot11Hdr, size_t hdrLen,
                 const uint8_t* plain, size_t plainLen,
                 std::vector<uint8_t>& outFrame) {
    if (hdrLen < 24) return false;
    uint8_t aad[24];
    size_t aadLen = 0;
    uint8_t nonce[13];
    BuildCcmpAadAndNonce(dot11Hdr, hdrLen, pn, aad, aadLen, nonce);

    outFrame.resize(hdrLen + 8 + plainLen + 8);
    std::memcpy(outFrame.data(), dot11Hdr, hdrLen);
    outFrame[1] |= 0x40u; // Protected Frame = 1

    uint8_t* ccmp = outFrame.data() + hdrLen;
    ccmp[0] = uint8_t(pn & 0xFFu);
    ccmp[1] = uint8_t((pn >> 8) & 0xFFu);
    ccmp[2] = 0x00;
    ccmp[3] = uint8_t(0x20u | ((keyId & 0x03u) << 6)); // ExtIV = 1 | KeyID
    ccmp[4] = uint8_t((pn >> 16) & 0xFFu);
    ccmp[5] = uint8_t((pn >> 24) & 0xFFu);
    ccmp[6] = uint8_t((pn >> 32) & 0xFFu);
    ccmp[7] = uint8_t((pn >> 40) & 0xFFu);

    EVP_CIPHER_CTX* ctx = BorrowCcmCtx();
    if (!ctx) return false;
    int outl = 0, finl = 0;
    return EVP_EncryptInit_ex(ctx, EVP_aes_128_ccm(), nullptr, nullptr, nullptr) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_CCM_SET_IVLEN, 13, nullptr) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_CCM_SET_TAG, 8, nullptr) == 1 &&
           EVP_EncryptInit_ex(ctx, nullptr, nullptr, key, nonce) == 1 &&
           EVP_EncryptUpdate(ctx, nullptr, &outl, nullptr, int(plainLen)) == 1 &&
           EVP_EncryptUpdate(ctx, nullptr, &outl, aad, int(aadLen)) == 1 &&
           EVP_EncryptUpdate(ctx, ccmp + 8, &outl, plain, int(plainLen)) == 1 &&
           EVP_EncryptFinal_ex(ctx, ccmp + 8 + outl, &finl) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_CCM_GET_TAG, 8, ccmp + 8 + plainLen) == 1;
}

bool CcmpDecrypt(const uint8_t key[16],
                 const uint8_t* dot11Frame, size_t frameLen, size_t hdrLen,
                 uint64_t& outPn, std::vector<uint8_t>& outPlain) {
    if (hdrLen < 24 || frameLen < hdrLen + 16) return false;
    const uint8_t* ccmp = dot11Frame + hdrLen;
    if ((ccmp[3] & 0x20u) == 0) return false; // ExtIV must be 1 for CCMP

    outPn = uint64_t(ccmp[0])
          | (uint64_t(ccmp[1]) << 8)
          | (uint64_t(ccmp[4]) << 16)
          | (uint64_t(ccmp[5]) << 24)
          | (uint64_t(ccmp[6]) << 32)
          | (uint64_t(ccmp[7]) << 40);

    const size_t cipherLen = frameLen - hdrLen - 16;
    const uint8_t* cipher = ccmp + 8;
    const uint8_t* tag = cipher + cipherLen;

    uint8_t aad[24];
    size_t aadLen = 0;
    uint8_t nonce[13];
    BuildCcmpAadAndNonce(dot11Frame, hdrLen, outPn, aad, aadLen, nonce);

    outPlain.resize(cipherLen);
    EVP_CIPHER_CTX* ctx = BorrowCcmCtx();
    if (!ctx) return false;
    int outl = 0;
    return EVP_DecryptInit_ex(ctx, EVP_aes_128_ccm(), nullptr, nullptr, nullptr) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_CCM_SET_IVLEN, 13, nullptr) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_CCM_SET_TAG, 8, const_cast<uint8_t*>(tag)) == 1 &&
           EVP_DecryptInit_ex(ctx, nullptr, nullptr, key, nonce) == 1 &&
           EVP_DecryptUpdate(ctx, nullptr, &outl, nullptr, int(cipherLen)) == 1 &&
           EVP_DecryptUpdate(ctx, nullptr, &outl, aad, int(aadLen)) == 1 &&
           EVP_DecryptUpdate(ctx, outPlain.data(), &outl, cipher, int(cipherLen)) > 0;
}

} // namespace host::radio::crypto
