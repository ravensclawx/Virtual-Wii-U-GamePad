// JNI bridge between the Android Kotlin frontend and Virtual Wii U GamePad's shared C++ core.
// Wires native OnePlus / Android hardware directly to the GamePad hardware boundaries:
//   - USB-C OTG Wi-Fi (NETGEAR A6150 / RTL8822BU) via UsbManager fd -> libusb_wrap_sys_device
//   - Built-in NFC (NfcA Type 2 amiibo + NfcF FeliCa) -> gamepad::NfcDevice
//   - Built-in IR Blaster (ConsumerIrManager) -> gamepad::IrDevice
//   - 6-axis IMU (SensorManager) -> gamepad::MotionSensed
//   - Low-latency 48 kHz Stereo Speaker & Mono Mic -> AAudio
//   - 854x480 Display -> ANativeWindow (GPU-scaled RGBA_8888)
//   - Built-in Front Camera -> gamepad::Camera
//   - Battery, Charger, Headphones -> gamepad::Battery / Charger / Headphones
#include "gamepad/gamepad.h"
#include "gamepad/ir_device.h"
#include "gamepad/nfc_device.h"
#include "host/platform.h"
#include "host/radio/usb_sta_bridge.h"
#include "host/radio/usb_transport.h"
#include "provision/gamepad_provisioner.h"
#include "provision/http_android.h"
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char* kLogTag = "VWUG";

JavaVM* gVm = nullptr;
jobject gBridgeObj = nullptr;
jmethodID gMidHttpGet = nullptr;
jmethodID gMidIrTransmit = nullptr;
jmethodID gMidNfcSetDiscovery = nullptr;
jmethodID gMidNfcTransceive = nullptr;
jmethodID gMidProvisionProgress = nullptr;

// Helper to attach current native thread to JVM when invoking Kotlin callbacks.
struct JniEnvGuard {
    JNIEnv* env = nullptr;
    bool attached = false;
    JniEnvGuard() {
        if (!gVm) return;
        const jint r = gVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (r == JNI_EDETACHED) {
            if (gVm->AttachCurrentThread(&env, nullptr) == JNI_OK) attached = true;
        }
    }
    ~JniEnvGuard() {
        if (attached && gVm) gVm->DetachCurrentThread();
    }
};

std::string JStringToStd(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    if (!c) return {};
    std::string out(c);
    env->ReleaseStringUTFChars(s, c);
    return out;
}

// Redirects C stdout/stderr to Android logcat so [RTW8822BU], [SoftSTA], [nfc], etc. appear in adb logcat.
void StartStdioToLogcat() {
    static std::once_flag once;
    std::call_once(once, [] {
        int fds[2];
        if (pipe(fds) != 0) return;
        setvbuf(stdout, nullptr, _IOLBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        std::thread([rfd = fds[0]] {
            char buf[1024];
            std::string line;
            for (;;) {
                const ssize_t n = read(rfd, buf, sizeof buf);
                if (n <= 0) break;
                for (ssize_t i = 0; i < n; i++) {
                    if (buf[i] == '\n') {
                        if (!line.empty()) {
                            __android_log_print(ANDROID_LOG_INFO, "VWUG-Core", "%s", line.c_str());
                            line.clear();
                        }
                    } else if (buf[i] != '\r') {
                        line.push_back(buf[i]);
                    }
                }
            }
            close(rfd);
        }).detach();
    });
}

// ---- Android Built-In Consumer IR Blaster -> gamepad::IrDevice
class AndroidIrDevice final : public gamepad::IrDevice {
public:
    void Send(const uint8_t* data, uint32_t length, uint32_t baudRate, uint32_t mode) override {
        __android_log_print(ANDROID_LOG_INFO, "VWUG-IR",
                            "RawSend len=%u baud=%u mode=0x%x b0..3=%02x %02x %02x %02x",
                            length, baudRate, mode,
                            (data && length > 0) ? data[0] : 0,
                            (data && length > 1) ? data[1] : 0,
                            (data && length > 2) ? data[2] : 0,
                            (data && length > 3) ? data[3] : 0);
        // Only handle TV Remote modulated carrier mode (UART2 mode bits 1..0 == 3)
        if (!data || length == 0 || (mode & 3u) != 3u) return;

        const uint32_t carrierHz = (baudRate >= 20000u && baudRate <= 80000u) ? baudRate : 38000u;
        const double bitUs = 1e6 / double(carrierHz);
        const size_t totalBits = size_t(length) * 8u;

        // Skip leading 0 bits so pattern begins with a mark (ON) pulse as ConsumerIrManager expects.
        size_t bitIdx = 0;
        while (bitIdx < totalBits) {
            if (((data[bitIdx / 8] >> (7 - (bitIdx % 8))) & 1u) != 0) break;
            bitIdx++;
        }
        if (bitIdx >= totalBits) return;

        std::vector<jint> pattern;
        pattern.reserve(128);
        bool cur = true;
        uint32_t run = 0;
        auto pushRun = [&](uint32_t bits) {
            if (bits == 0) return;
            const int us = std::max(1, int(std::lround(double(bits) * bitUs)));
            pattern.push_back(us);
        };
        for (; bitIdx < totalBits; bitIdx++) {
            const bool b = ((data[bitIdx / 8] >> (7 - (bitIdx % 8))) & 1u) != 0;
            if (b == cur) {
                run++;
            } else {
                pushRun(run);
                cur = b;
                run = 1;
            }
        }
        if (cur && run > 0) pushRun(run);
        if (pattern.empty()) return;
        // Many Android ConsumerIr HALs (including Oplus/Qualcomm) require an even mark/space pair count.
        if ((pattern.size() & 1u) != 0u) {
            const int trailUs = (!cur && run > 0) ? std::max(500, int(std::lround(double(run) * bitUs))) : 1000;
            pattern.push_back(trailUs);
        }

        __android_log_print(ANDROID_LOG_INFO, "VWUG-IR",
                            "Send len=%u baud=%u mode=0x%x carrier=%u pulses=%zu first=[%d,%d,%d,%d]",
                            length, baudRate, mode, carrierHz, pattern.size(),
                            pattern.size() > 0 ? pattern[0] : 0,
                            pattern.size() > 1 ? pattern[1] : 0,
                            pattern.size() > 2 ? pattern[2] : 0,
                            pattern.size() > 3 ? pattern[3] : 0);

        JniEnvGuard jg;
        if (!jg.env || !gBridgeObj || !gMidIrTransmit) return;
        jintArray arr = jg.env->NewIntArray(jsize(pattern.size()));
        if (!arr) return;
        jg.env->SetIntArrayRegion(arr, 0, jsize(pattern.size()), pattern.data());
        jg.env->CallVoidMethod(gBridgeObj, gMidIrTransmit, jint(carrierHz), arr);
        if (jg.env->ExceptionCheck()) jg.env->ExceptionClear();
        jg.env->DeleteLocalRef(arr);
    }

    uint32_t Receive(uint8_t*, uint32_t) override { return 0; }
};

// ---- Android Built-In NFC Reader (NfcA Type 2 + NfcF FeliCa) -> gamepad::NfcDevice
class AndroidNfcDevice final : public gamepad::NfcDevice {
public:
    void SetDiscovery(bool active) override {
        const bool prev = discovering_.exchange(active, std::memory_order_acq_rel);
        if (prev == active) return;
        __android_log_print(ANDROID_LOG_INFO, "VWUG-NFC", "SetDiscovery(%s)", active ? "true" : "false");
        JniEnvGuard jg;
        if (!jg.env || !gBridgeObj || !gMidNfcSetDiscovery) return;
        jg.env->CallVoidMethod(gBridgeObj, gMidNfcSetDiscovery, active ? JNI_TRUE : JNI_FALSE);
        if (jg.env->ExceptionCheck()) jg.env->ExceptionClear();
    }

    bool PollTag(gamepad::NfcTagInfo& out) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (!present_ || tag_.tech == gamepad::NfcTech::None) return false;
        out = tag_;
        return true;
    }

    int Transceive(const uint8_t* tx, size_t txLen, uint8_t* rx, size_t rxMax) override {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!present_) return -1;
        }
        JniEnvGuard jg;
        if (!jg.env || !gBridgeObj || !gMidNfcTransceive) return -1;

        jbyteArray jtx = jg.env->NewByteArray(jsize(txLen));
        if (!jtx) return -1;
        jg.env->SetByteArrayRegion(jtx, 0, jsize(txLen), reinterpret_cast<const jbyte*>(tx));

        auto jrx = static_cast<jbyteArray>(jg.env->CallObjectMethod(gBridgeObj, gMidNfcTransceive, jtx));
        jg.env->DeleteLocalRef(jtx);
        if (jg.env->ExceptionCheck()) {
            jg.env->ExceptionClear();
            return -1;
        }
        if (!jrx) {
            std::lock_guard<std::mutex> lk(mu_);
            present_ = false;
            return -1;
        }
        const jsize n = jg.env->GetArrayLength(jrx);
        const size_t copyLen = std::min(size_t(n), rxMax);
        if (copyLen > 0) {
            jg.env->GetByteArrayRegion(jrx, 0, jsize(copyLen), reinterpret_cast<jbyte*>(rx));
        }
        jg.env->DeleteLocalRef(jrx);
        return int(copyLen);
    }

    void OnTagDetected(const gamepad::NfcTagInfo& info) {
        std::lock_guard<std::mutex> lk(mu_);
        tag_ = info;
        present_ = (info.tech != gamepad::NfcTech::None);
    }

    void OnTagRemoved() {
        std::lock_guard<std::mutex> lk(mu_);
        present_ = false;
        tag_ = {};
    }

    bool IsDiscovering() const { return discovering_.load(std::memory_order_acquire); }

private:
    std::mutex mu_;
    std::atomic<bool> discovering_{false};
    bool present_ = false;
    gamepad::NfcTagInfo tag_{};
};

// ---- Low-latency AAudio Speaker (48 kHz stereo) & Mic (48 kHz mono)
struct AndroidAudio {
    std::mutex mu;
    AAudioStream* outStream = nullptr;
    AAudioStream* inStream = nullptr;
    std::atomic<bool> micPermitted{false};

    static aaudio_data_callback_result_t SpeakerCb(AAudioStream*, void*, void* audioData, int32_t numFrames) {
        auto* out = static_cast<int16_t*>(audioData);
        const int got = gamepad::Speaker(out, numFrames);
        if (got < numFrames) {
            std::memset(out + size_t(got) * 2, 0, size_t(numFrames - got) * 2 * sizeof(int16_t));
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    static aaudio_data_callback_result_t MicCb(AAudioStream*, void*, void* audioData, int32_t numFrames) {
        if (gamepad::MicrophoneOn()) {
            gamepad::Microphone(static_cast<const int16_t*>(audioData), numFrames);
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    void StartSpeaker() {
        std::lock_guard<std::mutex> lk(mu);
        if (outStream) return;
        AAudioStreamBuilder* b = nullptr;
        if (AAudio_createStreamBuilder(&b) != AAUDIO_OK || !b) return;
        AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setSampleRate(b, 48000);
        AAudioStreamBuilder_setChannelCount(b, 2);
        AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
        AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setDataCallback(b, SpeakerCb, nullptr);
        AAudioStream* s = nullptr;
        if (AAudioStreamBuilder_openStream(b, &s) == AAUDIO_OK && s) {
            if (AAudioStream_requestStart(s) == AAUDIO_OK) {
                outStream = s;
                __android_log_print(ANDROID_LOG_INFO, kLogTag, "AAudio speaker started (48 kHz stereo)");
            } else {
                AAudioStream_close(s);
            }
        }
        AAudioStreamBuilder_delete(b);
    }

    void SyncMic(bool wantMic) {
        std::lock_guard<std::mutex> lk(mu);
        const bool shouldRun = wantMic && micPermitted.load(std::memory_order_acquire);
        if (shouldRun && !inStream) {
            AAudioStreamBuilder* b = nullptr;
            if (AAudio_createStreamBuilder(&b) != AAUDIO_OK || !b) return;
            AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_INPUT);
            AAudioStreamBuilder_setSampleRate(b, 48000);
            AAudioStreamBuilder_setChannelCount(b, 1);
            AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
            AAudioStreamBuilder_setInputPreset(b, AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION);
            AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
            AAudioStreamBuilder_setDataCallback(b, MicCb, nullptr);
            AAudioStream* s = nullptr;
            if (AAudioStreamBuilder_openStream(b, &s) == AAUDIO_OK && s) {
                if (AAudioStream_requestStart(s) == AAUDIO_OK) {
                    inStream = s;
                    __android_log_print(ANDROID_LOG_INFO, kLogTag, "AAudio mic started (48 kHz mono)");
                } else {
                    AAudioStream_close(s);
                }
            }
            AAudioStreamBuilder_delete(b);
        } else if (!shouldRun && inStream) {
            AAudioStream_requestStop(inStream);
            AAudioStream_close(inStream);
            inStream = nullptr;
            __android_log_print(ANDROID_LOG_INFO, kLogTag, "AAudio mic stopped");
        }
    }

    void StopAll() {
        std::lock_guard<std::mutex> lk(mu);
        if (outStream) {
            AAudioStream_requestStop(outStream);
            AAudioStream_close(outStream);
            outStream = nullptr;
        }
        if (inStream) {
            AAudioStream_requestStop(inStream);
            AAudioStream_close(inStream);
            inStream = nullptr;
        }
    }
};

// ---- Event-driven Surface renderer (ANativeWindow 854x480 RGBA_8888)
// Runs on its own high-priority native thread woken directly by gamepad::WaitForScreen(),
// eliminating both 16 ms UI-thread polling jitter and main-thread stalls during touch input.
struct AndroidDisplay {
    std::mutex mu;
    ANativeWindow* window = nullptr;
    uint64_t lastGen = UINT64_MAX;
    bool lastPowered = false;
    std::vector<uint8_t> rgba = std::vector<uint8_t>(size_t(gamepad::kScreenWidth) * gamepad::kScreenHeight * 4);
    std::atomic<bool> stopThread{false};
    std::thread renderThread;

    void StartThreadLocked() {
        if (renderThread.joinable()) return;
        stopThread.store(false, std::memory_order_release);
        renderThread = std::thread([this] {
            host::SetThreadName("VWUG-Display");
            host::SetThreadInteractive();
            while (!stopThread.load(std::memory_order_acquire)) {
                uint64_t gen;
                {
                    std::lock_guard<std::mutex> lk(mu);
                    gen = lastGen;
                }
                if (gamepad::WaitForScreen(gen, 50)) {
                    Blit(false);
                }
            }
        });
    }

    void StopThread() {
        stopThread.store(true, std::memory_order_release);
        if (renderThread.joinable()) renderThread.join();
    }

    void SetWindow(ANativeWindow* win) {
        if (!win) StopThread();
        {
            std::lock_guard<std::mutex> lk(mu);
            if (window) ANativeWindow_release(window);
            window = win;
            lastGen = UINT64_MAX;
            if (window) {
                ANativeWindow_setBuffersGeometry(window, gamepad::kScreenWidth, gamepad::kScreenHeight,
                                                 WINDOW_FORMAT_RGBA_8888);
            }
        }
        if (win) {
            Blit(true);
            std::lock_guard<std::mutex> lk(mu);
            if (window) StartThreadLocked();
        }
    }

    void Blit(bool force = false) {
        std::lock_guard<std::mutex> lk(mu);
        if (!window) return;
        const uint64_t gen = gamepad::ScreenGeneration();
        const bool powered = gamepad::Screen(rgba.data());
        if (!force && gen == lastGen && powered == lastPowered) return;
        lastGen = gen;
        lastPowered = powered;

        ANativeWindow_Buffer buf{};
        if (ANativeWindow_lock(window, &buf, nullptr) != 0) return;
        auto* dst = static_cast<uint8_t*>(buf.bits);
        const int rowBytes = std::min(buf.width, gamepad::kScreenWidth) * 4;
        const int rows = std::min(buf.height, gamepad::kScreenHeight);
        if (!powered) {
            for (int y = 0; y < buf.height; y++) {
                std::memset(dst + size_t(y) * size_t(buf.stride) * 4, 0, size_t(buf.width) * 4);
            }
        } else {
            for (int y = 0; y < rows; y++) {
                std::memcpy(dst + size_t(y) * size_t(buf.stride) * 4,
                            rgba.data() + size_t(y) * size_t(gamepad::kScreenWidth) * 4,
                            size_t(rowBytes));
            }
        }
        ANativeWindow_unlockAndPost(window);
    }
};

AndroidAudio gAudio;
AndroidDisplay gDisplay;
std::shared_ptr<AndroidNfcDevice> gNfc;
std::shared_ptr<AndroidIrDevice> gIr;
std::atomic<bool> gProvisionCancel{false};
std::atomic<bool> gPowerPulse{false};

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (unsigned(c) >= 0x20) out.push_back(c);
    }
    return out;
}

} // namespace

extern "C" {

JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
    gVm = vm;
    StartStdioToLogcat();
    return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeInit(JNIEnv* env, jobject thiz) {
    if (gBridgeObj) {
        env->DeleteGlobalRef(gBridgeObj);
        gBridgeObj = nullptr;
    }
    gBridgeObj = env->NewGlobalRef(thiz);
    jclass cls = env->GetObjectClass(thiz);
    gMidHttpGet = env->GetMethodID(cls, "httpGetFromNative", "(Ljava/lang/String;)[B");
    gMidIrTransmit = env->GetMethodID(cls, "irTransmitFromNative", "(I[I)V");
    gMidNfcSetDiscovery = env->GetMethodID(cls, "nfcSetDiscoveryFromNative", "(Z)V");
    gMidNfcTransceive = env->GetMethodID(cls, "nfcTransceiveFromNative", "([B)[B");
    gMidProvisionProgress = env->GetMethodID(cls, "onProvisionProgress", "(FLjava/lang/String;Ljava/lang/String;)V");
    env->DeleteLocalRef(cls);

    // Wire Android HTTP GET hook for NUS firmware provisioning
    provision::SetAndroidHttpGetHook([](const std::string& url, std::vector<uint8_t>& out,
                                        std::string& error, const std::atomic<bool>* cancel) -> bool {
        if (cancel && cancel->load()) { error = "Cancelled"; return false; }
        JniEnvGuard jg;
        if (!jg.env || !gBridgeObj || !gMidHttpGet) {
            error = "JNI bridge unavailable";
            return false;
        }
        jstring jurl = jg.env->NewStringUTF(url.c_str());
        auto arr = static_cast<jbyteArray>(jg.env->CallObjectMethod(gBridgeObj, gMidHttpGet, jurl));
        jg.env->DeleteLocalRef(jurl);
        if (jg.env->ExceptionCheck()) {
            jg.env->ExceptionClear();
            error = "HTTP exception for " + url;
            return false;
        }
        if (!arr) {
            error = "HTTP request failed for " + url;
            return false;
        }
        const jsize n = jg.env->GetArrayLength(arr);
        out.resize(size_t(n));
        if (n > 0) {
            jg.env->GetByteArrayRegion(arr, 0, n, reinterpret_cast<jbyte*>(out.data()));
        }
        jg.env->DeleteLocalRef(arr);
        return true;
    });

    // Wire built-in Android IR blaster and NFC reader to the GamePad hardware boundaries
    if (!gIr) gIr = std::make_shared<AndroidIrDevice>();
    if (!gNfc) gNfc = std::make_shared<AndroidNfcDevice>();
    gamepad::SetIrDevice(gIr);
    gamepad::SetNfcDevice(gNfc);
    host::radio::UsbStaBridge::RegisterAllDrivers();
}

JNIEXPORT jboolean JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeHasFirmware(JNIEnv* env, jobject, jstring dataDir) {
    namespace fs = std::filesystem;
    const fs::path gp = fs::path(JStringToStd(env, dataDir)) / "system" / "gamepad";
    std::error_code ec;
    return (fs::is_regular_file(gp / "flash.bin", ec) &&
            fs::is_regular_file(gp / "uic_eeprom.bin", ec)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeDownloadFirmware(JNIEnv* env, jobject,
                                                                 jstring dataDir, jint regionIdx,
                                                                 jstring commonKeyHex) {
    gProvisionCancel.store(false, std::memory_order_release);
    provision::GamepadProvisionOptions opts;
    opts.region = static_cast<provision::Region>(std::clamp<int>(regionIdx, 0, 2));
    opts.outputRoot = JStringToStd(env, dataDir);
    opts.systemSubdir = "system";

    const std::string keyText = JStringToStd(env, commonKeyHex);
    if (!provision::ParseHex16(keyText, opts.keys.commonKey)) {
        return env->NewStringUTF("Wii U Common Key must be 32 hex characters.");
    }
    opts.keys.hasCommon = true;

    std::string error;
    const bool ok = provision::ProvisionGamepadFromNus(
        opts, error, &gProvisionCancel,
        [](const provision::GamepadProvisionProgress& p) {
            JniEnvGuard jg;
            if (!jg.env || !gBridgeObj || !gMidProvisionProgress) return;
            jstring st = jg.env->NewStringUTF(p.stage.c_str());
            jstring dt = jg.env->NewStringUTF(p.detail.c_str());
            jg.env->CallVoidMethod(gBridgeObj, gMidProvisionProgress, jfloat(p.fraction), st, dt);
            if (jg.env->ExceptionCheck()) jg.env->ExceptionClear();
            jg.env->DeleteLocalRef(st);
            jg.env->DeleteLocalRef(dt);
        });

    return ok ? nullptr : env->NewStringUTF(error.empty() ? "Firmware download failed" : error.c_str());
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeCancelDownload(JNIEnv*, jobject) {
    gProvisionCancel.store(true, std::memory_order_release);
}

JNIEXPORT jstring JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeAttachUsbWifi(JNIEnv* env, jobject,
                                                              jint fd, jint vid, jint pid,
                                                              jstring productName, jstring firmwareDir) {
    const std::string prod = JStringToStd(env, productName);
    const std::string fwDir = JStringToStd(env, firmwareDir);
    host::radio::SetAndroidUsbDevice(fd, uint16_t(vid), uint16_t(pid), prod);
    std::string error;
    if (!host::radio::UsbStaBridge::Instance().Start(0, error, fwDir)) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "USB Wi-Fi start failed: %s", error.c_str());
        return env->NewStringUTF(error.c_str());
    }
    return nullptr;
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeDetachUsbWifi(JNIEnv*, jobject) {
    host::radio::UsbStaBridge::Instance().Stop();
    host::radio::ClearAndroidUsbDevice();
}

JNIEXPORT jstring JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeStart(JNIEnv* env, jobject,
                                                      jstring dataDir, jboolean startOff) {
    const std::string gpDir = (std::filesystem::path(JStringToStd(env, dataDir)) / "system" / "gamepad").string();
    std::string error;
    if (!gamepad::Start(gpDir, true, 0.0, error, 0, startOff == JNI_TRUE)) {
        return env->NewStringUTF(error.c_str());
    }
    gAudio.StartSpeaker();
    return nullptr;
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeStop(JNIEnv*, jobject) {
    gAudio.StopAll();
    gamepad::Stop();
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeSetSurface(JNIEnv* env, jobject, jobject surface) {
    ANativeWindow* win = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    gDisplay.SetWindow(win);
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeTickDisplay(JNIEnv*, jobject) {
    gDisplay.Blit(false);
    gAudio.SyncMic(gamepad::MicrophoneOn());
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeSetInput(JNIEnv*, jobject,
                                                         jint buttons, jboolean l3, jboolean r3,
                                                         jboolean power,
                                                         jfloat lx, jfloat ly, jfloat rx, jfloat ry,
                                                         jboolean touch, jint tx, jint ty) {
    gamepad::Input in{};
    in.buttons = uint16_t(buttons & 0xFFFF);
    in.l3 = (l3 == JNI_TRUE);
    in.r3 = (r3 == JNI_TRUE);
    in.power = (power == JNI_TRUE) || gPowerPulse.load(std::memory_order_relaxed);
    in.lx = lx;
    in.ly = ly;
    in.rx = rx;
    in.ry = ry;
    in.touch = (touch == JNI_TRUE);
    in.tx = std::clamp<int>(tx, 0, gamepad::kScreenWidth - 1);
    in.ty = std::clamp<int>(ty, 0, gamepad::kScreenHeight - 1);
    gamepad::SetInput(in);
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativePressPower(JNIEnv*, jobject) {
    std::thread([] {
        gPowerPulse.store(true, std::memory_order_relaxed);
        gamepad::Input in{};
        in.power = true;
        gamepad::SetInput(in);
        std::this_thread::sleep_for(std::chrono::milliseconds(160));
        gPowerPulse.store(false, std::memory_order_relaxed);
        in.power = false;
        gamepad::SetInput(in);
    }).detach();
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativePressSync(JNIEnv*, jobject) {
    gamepad::PressSync();
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativePressTv(JNIEnv*, jobject) {
    gamepad::PressTv();
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeSetVolume(JNIEnv*, jobject, jint slider0to255) {
    gamepad::SetVolume(std::clamp<int>(slider0to255, 0, 255));
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeSetMotion(JNIEnv*, jobject,
                                                          jfloat ax, jfloat ay, jfloat az,
                                                          jfloat gx, jfloat gy, jfloat gz) {
    const float acc[3] = { ax, ay, az };
    const float rate[3] = { gx, gy, gz };
    gamepad::MotionSensed(acc, rate);
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeSetHostState(JNIEnv*, jobject,
                                                             jint battery1to6,
                                                             jboolean chargerIn,
                                                             jboolean headphonesIn) {
    gamepad::Battery(std::clamp<int>(battery1to6, 1, 6));
    gamepad::Charger(chargerIn == JNI_TRUE);
    gamepad::Headphones(headphonesIn == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeSetMicPermitted(JNIEnv*, jobject, jboolean permitted) {
    gAudio.micPermitted.store(permitted == JNI_TRUE, std::memory_order_release);
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeSubmitCameraFrame(JNIEnv* env, jobject, jbyteArray rgbx640x480) {
    if (!rgbx640x480 || !gamepad::CameraOn()) return;
    const jsize n = env->GetArrayLength(rgbx640x480);
    if (n < gamepad::kCameraWidth * gamepad::kCameraHeight * 4) return;
    jbyte* ptr = env->GetByteArrayElements(rgbx640x480, nullptr);
    if (ptr) {
        gamepad::Camera(reinterpret_cast<const uint8_t*>(ptr));
        env->ReleaseByteArrayElements(rgbx640x480, ptr, JNI_ABORT);
    }
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeSubmitCameraYuv420(
    JNIEnv* env, jobject,
    jobject yBufObj, jobject uBufObj, jobject vBufObj,
    jint srcW, jint srcH,
    jint yRow, jint uRow, jint vRow,
    jint uPix, jint vPix, jboolean flip180) {
    if (!yBufObj || !uBufObj || !vBufObj || !gamepad::CameraOn()) return;
    if (srcW <= 0 || srcH <= 0 || yRow <= 0 || uRow <= 0 || vRow <= 0 || uPix <= 0 || vPix <= 0) return;

    const auto* yBase = static_cast<const uint8_t*>(env->GetDirectBufferAddress(yBufObj));
    const auto* uBase = static_cast<const uint8_t*>(env->GetDirectBufferAddress(uBufObj));
    const auto* vBase = static_cast<const uint8_t*>(env->GetDirectBufferAddress(vBufObj));
    if (!yBase || !uBase || !vBase) return;

    static thread_local std::vector<uint8_t> rgbx(size_t(gamepad::kCameraWidth) * gamepad::kCameraHeight * 4);
    uint8_t* dst = rgbx.data();
    const bool flip = (flip180 == JNI_TRUE);
    constexpr int kDstW = gamepad::kCameraWidth;
    constexpr int kDstH = gamepad::kCameraHeight;

    auto clamp8 = [](int v) -> uint8_t { return uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v)); };

    // Fast path: exact 640x480 non-flipped (normal landscape on OnePlus 15) with ARM64 NEON
    if (srcW == kDstW && srcH == kDstH && !flip && (uPix == 1 || uPix == 2) && uPix == vPix) {
        const bool semiInterleaved = (uPix == 2);
        for (int y = 0; y < kDstH; y++) {
            const uint8_t* yr = yBase + size_t(y) * size_t(yRow);
            const uint8_t* ur = uBase + size_t(y >> 1) * size_t(uRow);
            const uint8_t* vr = vBase + size_t(y >> 1) * size_t(vRow);
            uint8_t* out = dst + size_t(y) * size_t(kDstW) * 4;
            int x = 0;
#if defined(__aarch64__)
            const int16x8_t v16 = vdupq_n_s16(16);
            const int16x8_t v128s16 = vdupq_n_s16(128);
            const int32x4_t v128s32 = vdupq_n_s32(128);
            const uint8x8_t v255 = vdup_n_u8(255);
            for (; x + 8 <= kDstW; x += 8) {
                const uint8x8_t y8 = vld1_u8(yr + x);
                uint8x8_t cb8, cr8;
                if (semiInterleaved) {
                    const uint8x8_t uRaw = vld1_u8(ur + x);
                    const uint8x8_t vRaw = vld1_u8(vr + x);
                    const uint8x8_t u4 = vuzp_u8(uRaw, uRaw).val[0];
                    const uint8x8_t v4 = vuzp_u8(vRaw, vRaw).val[0];
                    cb8 = vzip_u8(u4, u4).val[0];
                    cr8 = vzip_u8(v4, v4).val[0];
                } else {
                    uint32_t u4, v4;
                    std::memcpy(&u4, ur + (x >> 1), 4);
                    std::memcpy(&v4, vr + (x >> 1), 4);
                    const uint8x8_t u8 = vreinterpret_u8_u32(vdup_n_u32(u4));
                    const uint8x8_t v8 = vreinterpret_u8_u32(vdup_n_u32(v4));
                    cb8 = vzip_u8(u8, u8).val[0];
                    cr8 = vzip_u8(v8, v8).val[0];
                }
                const int16x8_t ys = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(y8)), v16);
                const int16x8_t ds = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(cb8)), v128s16);
                const int16x8_t es = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(cr8)), v128s16);
                const int16x4_t yLo = vget_low_s16(ys), yHi = vget_high_s16(ys);
                const int16x4_t dLo = vget_low_s16(ds), dHi = vget_high_s16(ds);
                const int16x4_t eLo = vget_low_s16(es), eHi = vget_high_s16(es);
                const int32x4_t cLo = vaddq_s32(vmull_n_s16(yLo, 298), v128s32);
                const int32x4_t cHi = vaddq_s32(vmull_n_s16(yHi, 298), v128s32);
                const int32x4_t rLo = vshrq_n_s32(vmlal_n_s16(cLo, eLo, 409), 8);
                const int32x4_t rHi = vshrq_n_s32(vmlal_n_s16(cHi, eHi, 409), 8);
                const int32x4_t gLo = vshrq_n_s32(vmlal_n_s16(vmlal_n_s16(cLo, dLo, -100), eLo, -208), 8);
                const int32x4_t gHi = vshrq_n_s32(vmlal_n_s16(vmlal_n_s16(cHi, dHi, -100), eHi, -208), 8);
                const int32x4_t bLo = vshrq_n_s32(vmlal_n_s16(cLo, dLo, 516), 8);
                const int32x4_t bHi = vshrq_n_s32(vmlal_n_s16(cHi, dHi, 516), 8);
                uint8x8x4_t rgba;
                rgba.val[0] = vqmovun_s16(vcombine_s16(vqmovn_s32(rLo), vqmovn_s32(rHi)));
                rgba.val[1] = vqmovun_s16(vcombine_s16(vqmovn_s32(gLo), vqmovn_s32(gHi)));
                rgba.val[2] = vqmovun_s16(vcombine_s16(vqmovn_s32(bLo), vqmovn_s32(bHi)));
                rgba.val[3] = v255;
                vst4_u8(out + x * 4, rgba);
            }
#endif
            for (; x < kDstW; x++) {
                const int yv = int(yr[x]) - 16;
                const int u = int(ur[(x >> 1) * uPix]) - 128;
                const int v = int(vr[(x >> 1) * vPix]) - 128;
                const int c = 298 * yv;
                out[x * 4 + 0] = clamp8((c + 409 * v + 128) >> 8);
                out[x * 4 + 1] = clamp8((c - 100 * u - 208 * v + 128) >> 8);
                out[x * 4 + 2] = clamp8((c + 516 * u + 128) >> 8);
                out[x * 4 + 3] = 255;
            }
        }
    } else {
        for (int dy = 0; dy < kDstH; dy++) {
            const int sy0 = (dy * srcH) / kDstH;
            const int sy = flip ? (srcH - 1 - sy0) : sy0;
            const uint8_t* yr = yBase + size_t(sy) * size_t(yRow);
            const uint8_t* ur = uBase + size_t(sy >> 1) * size_t(uRow);
            const uint8_t* vr = vBase + size_t(sy >> 1) * size_t(vRow);
            uint8_t* out = dst + size_t(dy) * size_t(kDstW) * 4;
            for (int dx = 0; dx < kDstW; dx++) {
                const int sx0 = (dx * srcW) / kDstW;
                const int sx = flip ? (srcW - 1 - sx0) : sx0;
                const int yv = int(yr[sx]) - 16;
                const int uvx = sx >> 1;
                const int u = int(ur[uvx * uPix]) - 128;
                const int v = int(vr[uvx * vPix]) - 128;
                const int c = 298 * yv;
                out[dx * 4 + 0] = clamp8((c + 409 * v + 128) >> 8);
                out[dx * 4 + 1] = clamp8((c - 100 * u - 208 * v + 128) >> 8);
                out[dx * 4 + 2] = clamp8((c + 516 * u + 128) >> 8);
                out[dx * 4 + 3] = 255;
            }
        }
    }

    gamepad::Camera(dst);
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeOnNfcTagA(JNIEnv* env, jobject,
                                                          jbyteArray uidArr, jbyteArray atqaArr, jbyte sak) {
    if (!gNfc || !uidArr) return;
    gamepad::NfcTagInfo info{};
    info.tech = gamepad::NfcTech::NfcA_Type2;
    const jsize ulen = std::min<jsize>(env->GetArrayLength(uidArr), 10);
    env->GetByteArrayRegion(uidArr, 0, ulen, reinterpret_cast<jbyte*>(info.uid));
    info.uidLen = uint8_t(ulen);
    if (atqaArr && env->GetArrayLength(atqaArr) >= 2) {
        env->GetByteArrayRegion(atqaArr, 0, 2, reinterpret_cast<jbyte*>(info.sensRes));
    } else {
        info.sensRes[0] = 0x44;
        info.sensRes[1] = 0x00;
    }
    info.selRes = uint8_t(sak);
    gNfc->OnTagDetected(info);
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeOnNfcTagF(JNIEnv* env, jobject,
                                                          jbyteArray idmArr, jbyteArray pmmArr, jint systemCode) {
    if (!gNfc || !idmArr || !pmmArr) return;
    if (env->GetArrayLength(idmArr) < 8 || env->GetArrayLength(pmmArr) < 8) return;
    gamepad::NfcTagInfo info{};
    info.tech = gamepad::NfcTech::NfcF_FeliCa;
    env->GetByteArrayRegion(idmArr, 0, 8, reinterpret_cast<jbyte*>(info.idm));
    env->GetByteArrayRegion(pmmArr, 0, 8, reinterpret_cast<jbyte*>(info.pmm));
    info.systemCode = uint16_t(systemCode & 0xFFFF);
    info.bitRate = 0x01; // 212 kbps
    gNfc->OnTagDetected(info);
}

JNIEXPORT void JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeOnNfcTagRemoved(JNIEnv*, jobject) {
    if (gNfc) gNfc->OnTagRemoved();
}

JNIEXPORT jstring JNICALL
Java_com_virtualwiiu_gamepad_NativeBridge_nativeGetStatusJson(JNIEnv* env, jobject) {
    const auto gs = gamepad::GetStatus();
    const auto ws = host::radio::UsbStaBridge::Instance().Status();
    std::ostringstream os;
    os << "{"
       << "\"power\":" << int(gs.power)
       << ",\"bootMode\":" << gs.bootMode
       << ",\"wakeListening\":" << (gs.wakeListening ? "true" : "false")
       << ",\"wakeChannel\":" << int(gs.wakeChannel)
       << ",\"wifiActive\":" << (ws.active ? "true" : "false")
       << ",\"wifiLinked\":" << (ws.linked ? "true" : "false")
       << ",\"wifiChannel\":" << int(ws.channel)
       << ",\"wifiRssi\":" << int(ws.rssi)
       << ",\"wifiAdapter\":\"" << JsonEscape(ws.adapterName) << "\""
       << ",\"wifiSsid\":\"" << JsonEscape(ws.ssid) << "\""
       << ",\"wifiError\":\"" << JsonEscape(ws.lastError) << "\""
       << ",\"rumbling\":" << (gamepad::Rumbling() ? "true" : "false")
       << ",\"cameraOn\":" << (gamepad::CameraOn() ? "true" : "false")
       << ",\"micOn\":" << (gamepad::MicrophoneOn() ? "true" : "false")
       << ",\"nfcDiscovering\":" << ((gNfc && gNfc->IsDiscovering()) ? "true" : "false")
       << "}";
    return env->NewStringUTF(os.str().c_str());
}

} // extern "C"
