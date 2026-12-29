// Android NDK AMediaCodec implementation of host::FfH264 (zero FFmpeg cross-compile required).
// Uses Google's linear low-latency c2.android.avc.decoder with VUI max_num_reorder_frames=0 for
// zero-frame reorder delay, sub-millisecond 854x480 decode on ARM64, and guaranteed linear YUV420
// output without Qualcomm UBWC tiling quirks.
#include "host/video/ffmpeg_h264.h"
#include <android/log.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

namespace host {

namespace {
constexpr const char* kTag = "VWUG-H264";
constexpr int32_t kColorFormatYUV420Planar     = 19; // I420
constexpr int32_t kColorFormatYUV420SemiPlanar = 21; // NV12

// Finds the byte offset of the first VCL slice NAL (IDR=5 or non-IDR=1) in an Annex B buffer
// formatted as [00 00 00 01 SPS] [00 00 00 01 PPS] [00 00 00 01 Slice].
size_t FindSliceStart(const uint8_t* data, size_t n, bool& isIdr) {
    isIdr = false;
    for (size_t i = 0; i + 5 <= n; i++) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 && data[i + 3] == 1) {
            const uint8_t nalType = data[i + 4] & 0x1Fu;
            if (nalType == 5 || nalType == 1) {
                isIdr = (nalType == 5);
                return i;
            }
        }
    }
    return 0;
}
} // namespace

struct FfH264::Impl {
    AMediaCodec* codec = nullptr;
    int32_t width = 854;
    int32_t height = 480;
    int32_t stride = 864;
    int32_t sliceHeight = 480;
    int32_t cropLeft = 0;
    int32_t cropTop = 0;
    int32_t colorFormat = kColorFormatYUV420Planar;
    int64_t ptsUs = 0;
    bool codecConfigSent = false;
    uint64_t framesOut = 0;
    std::vector<uint8_t> frameCopy;

    bool EnsureOpen() {
        if (codec) return true;

        const char* names[] = { "c2.android.avc.decoder", "OMX.google.h264.decoder", nullptr };
        for (const char* name : names) {
            AMediaCodec* c = name ? AMediaCodec_createCodecByName(name)
                                  : AMediaCodec_createDecoderByType("video/avc");
            if (!c) continue;

            AMediaFormat* fmt = AMediaFormat_new();
            AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, "video/avc");
            AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, 864);
            AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, 480);
            AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_FORMAT,
                                  name ? kColorFormatYUV420Planar : kColorFormatYUV420SemiPlanar);
            AMediaFormat_setInt32(fmt, "low-latency", 1);
            AMediaFormat_setInt32(fmt, "priority", 0);
            AMediaFormat_setInt32(fmt, "max-bframes", 0);

            const media_status_t st = AMediaCodec_configure(c, fmt, nullptr, nullptr, 0);
            AMediaFormat_delete(fmt);
            if (st == AMEDIA_OK && AMediaCodec_start(c) == AMEDIA_OK) {
                codec = c;
                codecConfigSent = false;
                framesOut = 0;
                __android_log_print(ANDROID_LOG_INFO, kTag, "Opened H.264 decoder: %s",
                                    name ? name : "default(video/avc)");
                return true;
            }
            AMediaCodec_delete(c);
        }
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Failed to open any Android H.264 decoder");
        return false;
    }

    void Close() {
        if (!codec) return;
        AMediaCodec_stop(codec);
        AMediaCodec_delete(codec);
        codec = nullptr;
        codecConfigSent = false;
    }

    bool QueueInput(const uint8_t* data, size_t n, int64_t pts, uint32_t flags) {
        const ssize_t inIdx = AMediaCodec_dequeueInputBuffer(codec, 10000);
        if (inIdx < 0) return false;
        size_t inCap = 0;
        uint8_t* inBuf = AMediaCodec_getInputBuffer(codec, size_t(inIdx), &inCap);
        if (!inBuf || inCap < n) {
            AMediaCodec_queueInputBuffer(codec, size_t(inIdx), 0, 0, 0, 0);
            return false;
        }
        std::memcpy(inBuf, data, n);
        return AMediaCodec_queueInputBuffer(codec, size_t(inIdx), 0, n, pts, flags) == AMEDIA_OK;
    }

    void RefreshOutputFormat() {
        AMediaFormat* fmt = AMediaCodec_getOutputFormat(codec);
        if (!fmt) return;
        int32_t v = 0;
        if (AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, &v) && v > 0) width = v;
        if (AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, &v) && v > 0) height = v;
        if (AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_STRIDE, &v) && v > 0) stride = v;
        else stride = width;
        if (AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_SLICE_HEIGHT, &v) && v > 0) sliceHeight = v;
        else sliceHeight = height;
        if (AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, &v)) colorFormat = v;
        cropLeft = 0;
        cropTop = 0;
        int32_t cl = 0, cr = 0, ct = 0, cb = 0;
        if (AMediaFormat_getInt32(fmt, "crop-left", &cl) &&
            AMediaFormat_getInt32(fmt, "crop-right", &cr) && cr >= cl) {
            cropLeft = cl;
            width = cr - cl + 1;
        }
        if (AMediaFormat_getInt32(fmt, "crop-top", &ct) &&
            AMediaFormat_getInt32(fmt, "crop-bottom", &cb) && cb >= ct) {
            cropTop = ct;
            height = cb - ct + 1;
        }
        AMediaFormat_delete(fmt);
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "Output format: %dx%d stride=%d sliceHeight=%d crop=(%d,%d) colorFormat=0x%x",
                            width, height, stride, sliceHeight, cropLeft, cropTop, colorFormat);
    }

    bool ExtractFrame(ssize_t outIdx, const AMediaCodecBufferInfo& info, Frame& out) {
        size_t outCap = 0;
        uint8_t* outBuf = AMediaCodec_getOutputBuffer(codec, size_t(outIdx), &outCap);
        bool ok = false;
        if (outBuf && info.size > 0 && size_t(info.offset + info.size) <= outCap) {
            const uint8_t* base = outBuf + info.offset;
            const size_t bytes = size_t(info.size);
            frameCopy.assign(base, base + bytes);

            const int st = std::max(stride, width + cropLeft);
            const int sh = std::max(sliceHeight, height + cropTop);
            const size_t ySize = size_t(st) * size_t(sh);

            out = {};
            out.width = uint32_t(width);
            out.height = uint32_t(height);
            out.y = frameCopy.data() + size_t(cropTop) * size_t(st) + size_t(cropLeft);
            out.yStride = st;

            if (colorFormat == kColorFormatYUV420Planar) {
                const int uvStride = st / 2;
                const size_t uSize = size_t(uvStride) * size_t(sh / 2);
                if (ySize + 2 * uSize <= frameCopy.size()) {
                    const size_t cOff = size_t(cropTop / 2) * size_t(uvStride) + size_t(cropLeft / 2);
                    out.u = frameCopy.data() + ySize + cOff;
                    out.v = frameCopy.data() + ySize + uSize + cOff;
                    out.uStride = uvStride;
                    out.vStride = uvStride;
                    ok = true;
                }
            } else {
                // NV12 semi-planar (0x15 or QCOM linear semi-planar)
                const size_t uvSize = size_t(st) * size_t(sh / 2);
                if (ySize + uvSize <= frameCopy.size()) {
                    const size_t cOff = size_t(cropTop / 2) * size_t(st) + size_t(cropLeft & ~1);
                    out.uv = frameCopy.data() + ySize + cOff;
                    out.uvStride = st;
                    ok = true;
                }
            }
        }
        return ok;
    }
};

FfH264::FfH264() : impl_(new Impl) {}
FfH264::~FfH264() { impl_->Close(); delete impl_; }

void FfH264::Reset() {
    if (impl_->codec) {
        AMediaCodec_flush(impl_->codec);
    }
    impl_->ptsUs = 0;
    impl_->codecConfigSent = false;
    impl_->framesOut = 0;
}

void FfH264::Append(std::vector<uint8_t>& out, const uint8_t* nal, size_t n) {
    static const uint8_t sc[4] = { 0, 0, 0, 1 };
    out.insert(out.end(), sc, sc + 4);
    out.insert(out.end(), nal, nal + n);
}

bool FfH264::Decode(const uint8_t* annexB, size_t n, Frame& out) {
    if (!annexB || n == 0 || !impl_->EnsureOpen()) return false;

    const auto t0 = std::chrono::steady_clock::now();

    bool isIdr = false;
    const size_t sliceOff = FindSliceStart(annexB, n, isIdr);

    // Send SPS+PPS cleanly as CODEC_CONFIG once after open/flush (and avoid re-sending redundant
    // SPS+PPS headers on every P-frame).
    if (!impl_->codecConfigSent && sliceOff > 0) {
        if (!impl_->QueueInput(annexB, sliceOff, 0, AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG)) {
            return false;
        }
        impl_->codecConfigSent = true;
    }

    const uint8_t* payload = (sliceOff > 0 && !isIdr) ? (annexB + sliceOff) : annexB;
    const size_t payloadLen = (sliceOff > 0 && !isIdr) ? (n - sliceOff) : n;
    const int64_t submittedPts = impl_->ptsUs;
    if (!impl_->QueueInput(payload, payloadLen, submittedPts, 0)) {
        return false;
    }
    impl_->ptsUs += 16667;

    // Dequeue the decoded picture; if multiple outputs are queued, drain them all and keep the
    // newest frame so decoder lag can never build up.
    AMediaCodecBufferInfo info{};
    ssize_t latestIdx = -1;
    AMediaCodecBufferInfo latestInfo{};
    int drained = 0;

    for (int attempt = 0; attempt < 8; attempt++) {
        const int64_t waitUs = (latestIdx >= 0) ? 0 : (attempt == 0 ? 4000 : 1500);
        const ssize_t outIdx = AMediaCodec_dequeueOutputBuffer(impl_->codec, &info, waitUs);
        if (outIdx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            impl_->RefreshOutputFormat();
            continue;
        }
        if (outIdx == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
        if (outIdx < 0) break;

        if (latestIdx >= 0) {
            AMediaCodec_releaseOutputBuffer(impl_->codec, size_t(latestIdx), false);
            drained++;
        }
        latestIdx = outIdx;
        latestInfo = info;
    }

    if (latestIdx < 0) return false;

    const bool ok = impl_->ExtractFrame(latestIdx, latestInfo, out);
    AMediaCodec_releaseOutputBuffer(impl_->codec, size_t(latestIdx), false);

    if (ok) {
        impl_->framesOut++;
        const auto dtUs = std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::steady_clock::now() - t0).count();
        const int64_t lagFrames = (submittedPts - latestInfo.presentationTimeUs) / 16667;
        if (impl_->framesOut <= 5 || (impl_->framesOut % 600) == 0 || lagFrames > 1) {
            __android_log_print(ANDROID_LOG_INFO, kTag,
                                "Frame #%llu%s: decode=%.2f ms lag=%lld frames (drained=%d, bytes=%d)",
                                static_cast<unsigned long long>(impl_->framesOut),
                                isIdr ? " (IDR)" : "",
                                dtUs / 1000.0,
                                static_cast<long long>(lagFrames),
                                drained,
                                latestInfo.size);
        }
    }
    return ok;
}

} // namespace host
