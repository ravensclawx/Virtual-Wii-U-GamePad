// Android NDK AMediaCodec implementation of host::FfH264 (zero FFmpeg cross-compile required).
// Prefers Google's linear low-latency c2.android.avc.decoder (decodes 864x480 in <0.5 ms on ARM64
// with standard linear YUV420 output and zero Qualcomm UBWC tiling quirks), falling back to the
// platform default video/avc decoder if unavailable.
#include "host/video/ffmpeg_h264.h"
#include <android/log.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace host {

namespace {
constexpr const char* kTag = "VWUG-H264";
constexpr int32_t kColorFormatYUV420Planar     = 19; // I420
constexpr int32_t kColorFormatYUV420SemiPlanar = 21; // NV12
} // namespace

struct FfH264::Impl {
    AMediaCodec* codec = nullptr;
    int32_t width = 864;
    int32_t height = 480;
    int32_t stride = 864;
    int32_t sliceHeight = 480;
    int32_t colorFormat = kColorFormatYUV420Planar;
    int64_t ptsUs = 0;
    std::vector<uint8_t> frameCopy;

    bool EnsureOpen() {
        if (codec) return true;

        // Try linear software AVC first (instant 0-frame latency, guaranteed linear I420/NV12),
        // then platform hardware video/avc decoder.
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

            const media_status_t st = AMediaCodec_configure(c, fmt, nullptr, nullptr, 0);
            AMediaFormat_delete(fmt);
            if (st == AMEDIA_OK && AMediaCodec_start(c) == AMEDIA_OK) {
                codec = c;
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
        int32_t cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0;
        if (AMediaFormat_getInt32(fmt, "crop-left", &cropLeft) &&
            AMediaFormat_getInt32(fmt, "crop-right", &cropRight) && cropRight >= cropLeft) {
            width = cropRight - cropLeft + 1;
        }
        if (AMediaFormat_getInt32(fmt, "crop-top", &cropTop) &&
            AMediaFormat_getInt32(fmt, "crop-bottom", &cropBottom) && cropBottom >= cropTop) {
            height = cropBottom - cropTop + 1;
        }
        AMediaFormat_delete(fmt);
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "Output format: %dx%d stride=%d sliceHeight=%d colorFormat=0x%x",
                            width, height, stride, sliceHeight, colorFormat);
    }
};

FfH264::FfH264() : impl_(new Impl) {}
FfH264::~FfH264() { impl_->Close(); delete impl_; }

void FfH264::Reset() {
    if (impl_->codec) {
        AMediaCodec_flush(impl_->codec);
    }
    impl_->ptsUs = 0;
}

void FfH264::Append(std::vector<uint8_t>& out, const uint8_t* nal, size_t n) {
    static const uint8_t sc[4] = { 0, 0, 0, 1 };
    out.insert(out.end(), sc, sc + 4);
    out.insert(out.end(), nal, nal + n);
}

bool FfH264::Decode(const uint8_t* annexB, size_t n, Frame& out) {
    if (!annexB || n == 0 || !impl_->EnsureOpen()) return false;

    const ssize_t inIdx = AMediaCodec_dequeueInputBuffer(impl_->codec, 20000);
    if (inIdx < 0) return false;

    size_t inCap = 0;
    uint8_t* inBuf = AMediaCodec_getInputBuffer(impl_->codec, size_t(inIdx), &inCap);
    if (!inBuf || inCap < n) {
        AMediaCodec_queueInputBuffer(impl_->codec, size_t(inIdx), 0, 0, 0, 0);
        return false;
    }
    std::memcpy(inBuf, annexB, n);
    if (AMediaCodec_queueInputBuffer(impl_->codec, size_t(inIdx), 0, n, impl_->ptsUs, 0) != AMEDIA_OK) {
        return false;
    }
    impl_->ptsUs += 16667;

    AMediaCodecBufferInfo info{};
    for (int attempt = 0; attempt < 6; attempt++) {
        const ssize_t outIdx = AMediaCodec_dequeueOutputBuffer(impl_->codec, &info, attempt == 0 ? 15000 : 2000);
        if (outIdx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            impl_->RefreshOutputFormat();
            continue;
        }
        if (outIdx == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
        if (outIdx < 0) return false;

        size_t outCap = 0;
        uint8_t* outBuf = AMediaCodec_getOutputBuffer(impl_->codec, size_t(outIdx), &outCap);
        bool ok = false;
        if (outBuf && info.size > 0 && size_t(info.offset + info.size) <= outCap) {
            const uint8_t* base = outBuf + info.offset;
            const size_t bytes = size_t(info.size);
            impl_->frameCopy.assign(base, base + bytes);

            const int st = std::max(impl_->stride, impl_->width);
            const int sh = std::max(impl_->sliceHeight, impl_->height);
            const size_t ySize = size_t(st) * size_t(sh);

            out = {};
            out.width = uint32_t(impl_->width);
            out.height = uint32_t(impl_->height);
            out.y = impl_->frameCopy.data();
            out.yStride = st;

            if (impl_->colorFormat == kColorFormatYUV420Planar) {
                const int uvStride = st / 2;
                const size_t uSize = size_t(uvStride) * size_t(sh / 2);
                if (ySize + 2 * uSize <= impl_->frameCopy.size()) {
                    out.u = impl_->frameCopy.data() + ySize;
                    out.v = out.u + uSize;
                    out.uStride = uvStride;
                    out.vStride = uvStride;
                    ok = true;
                }
            } else {
                // NV12 semi-planar (0x15 or QCOM linear semi-planar)
                const size_t uvSize = size_t(st) * size_t(sh / 2);
                if (ySize + uvSize <= impl_->frameCopy.size()) {
                    out.uv = impl_->frameCopy.data() + ySize;
                    out.uvStride = st;
                    ok = true;
                }
            }
        }
        AMediaCodec_releaseOutputBuffer(impl_->codec, size_t(outIdx), false);
        return ok;
    }
    return false;
}

} // namespace host
