// The USB host transport for the userspace Wi-Fi driver: libusb, synchronous transfers.
// Linux: the adapter's kernel driver (rtw88_8822bu) is detached from the interface while it is open here and
// given back on Close; the user needs write access to the device node (a udev rule). Windows: the adapter must
// be bound to WinUSB (GamePadAdapter.exe) for libusb to open it.
//
// The location id is made the way macOS made its (the program began there): the bus number in the top byte, then one nibble per port on
// the path from the root (so a saved UsbWifiLocation keeps meaning one socket on this host).
#include "host/radio/usb_transport.h"
#include <libusb.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace host::radio {

namespace {

#ifdef __ANDROID__
struct AndroidUsbSlot {
    std::mutex mu;
    int fd = -1;
    uint16_t vid = 0;
    uint16_t pid = 0;
    std::string product;
};
AndroidUsbSlot& AndroidSlot() {
    static AndroidUsbSlot s;
    return s;
}
#endif

libusb_context* Context() {
    static libusb_context* ctx = [] {
#ifdef __ANDROID__
        // Android unprivileged apps cannot enumerate /dev/bus/usb directly; UsbManager supplies an open fd.
        libusb_set_option(nullptr, LIBUSB_OPTION_NO_DEVICE_DISCOVERY);
#endif
        libusb_context* c = nullptr;
        if (libusb_init(&c) != 0) { std::fprintf(stderr, "[USB] libusb could not start\n"); return (libusb_context*)nullptr; }
        return c;
    }();
    return ctx;
}

UsbSpeed MapSpeed(int s) {
    switch (s) {
        case LIBUSB_SPEED_LOW:  return UsbSpeed::Low;
        case LIBUSB_SPEED_FULL: return UsbSpeed::Full;
        case LIBUSB_SPEED_HIGH: return UsbSpeed::High;
        case LIBUSB_SPEED_SUPER: case LIBUSB_SPEED_SUPER_PLUS: return UsbSpeed::Super;
        default: return UsbSpeed::Unknown;
    }
}

#ifndef __ANDROID__
uint32_t LocationOf(libusb_device* d) {
    uint8_t ports[8];
    const int n = libusb_get_port_numbers(d, ports, sizeof ports);
    uint32_t loc = uint32_t(libusb_get_bus_number(d)) << 24;
    for (int i = 0; i < n && i < 6; i++) loc |= uint32_t(ports[i] & 0xF) << (20 - 4 * i);
    return loc;
}

std::string StringOf(libusb_device_handle* h, uint8_t index) {
    if (!h || !index) return {};
    unsigned char buf[256];
    const int n = libusb_get_string_descriptor_ascii(h, index, buf, sizeof buf);
    return n > 0 ? std::string(reinterpret_cast<char*>(buf), size_t(n)) : std::string();
}
#endif

} // namespace

#ifdef __ANDROID__
void SetAndroidUsbDevice(int fd, uint16_t vid, uint16_t pid, const std::string& product) {
    auto& s = AndroidSlot();
    std::lock_guard<std::mutex> lk(s.mu);
    s.fd = fd;
    s.vid = vid;
    s.pid = pid;
    s.product = product;
}

void ClearAndroidUsbDevice() {
    auto& s = AndroidSlot();
    std::lock_guard<std::mutex> lk(s.mu);
    s.fd = -1;
    s.vid = 0;
    s.pid = 0;
    s.product.clear();
}
#endif

std::vector<UsbDeviceInfo> EnumerateUsbDevices() {
    std::vector<UsbDeviceInfo> out;
#ifdef __ANDROID__
    {
        auto& s = AndroidSlot();
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.fd >= 0 && s.vid != 0) {
            UsbDeviceInfo info;
            info.vid = s.vid;
            info.pid = s.pid;
            info.locationId = 0x01000001u;
            info.speed = UsbSpeed::High;
            info.product = s.product;
            out.push_back(std::move(info));
        }
    }
    return out;
#else
    libusb_context* ctx = Context();
    if (!ctx) return out;
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < n; i++) {
        libusb_device_descriptor dd{};
        if (libusb_get_device_descriptor(list[i], &dd) != 0) continue;
        UsbDeviceInfo info;
        info.vid = dd.idVendor;
        info.pid = dd.idProduct;
        info.locationId = LocationOf(list[i]);
        info.speed = MapSpeed(libusb_get_device_speed(list[i]));
        // Names need the device opened; a device this user may not open is listed without them.
        libusb_device_handle* h = nullptr;
        if (libusb_open(list[i], &h) == 0) {
            info.product = StringOf(h, dd.iProduct);
            info.vendor = StringOf(h, dd.iManufacturer);
            libusb_close(h);
        }
        out.push_back(std::move(info));
    }
    if (list) libusb_free_device_list(list, 1);
    return out;
#endif
}

struct UsbTransport::Impl {
    libusb_device_handle* handle = nullptr;
    int iface = 0;
    bool detached = false;
    bool open = false;
    UsbSpeed speed = UsbSpeed::Unknown;
    std::vector<UsbPipeInfo> pipes;
    std::mutex ctrlMutex;
    std::mutex txMutex[16];

    const UsbPipeInfo* Pipe(uint8_t ref) const {
        for (const auto& p : pipes) if (p.pipeRef == ref) return &p;
        return nullptr;
    }
};

UsbTransport::UsbTransport() : impl_(std::make_unique<Impl>()) {}
UsbTransport::~UsbTransport() { Close(); }

bool UsbTransport::Open(uint16_t vid, uint16_t pid, uint32_t locationId, std::string& error) {
    Close();
    libusb_context* ctx = Context();
    if (!ctx) { error = "libusb is not available"; return false; }

    libusb_device* found = nullptr;
    libusb_device_handle* h = nullptr;
#ifdef __ANDROID__
    (void)locationId;
    int sysFd = -1;
    {
        auto& s = AndroidSlot();
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.fd >= 0 && (vid == 0 || (s.vid == vid && s.pid == pid))) sysFd = s.fd;
    }
    if (sysFd < 0) { error = "No Android USB Wi-Fi adapter granted"; return false; }
    const int rc = libusb_wrap_sys_device(ctx, static_cast<intptr_t>(sysFd), &h);
    if (rc != 0 || !h) {
        error = std::string("libusb_wrap_sys_device failed: ") + libusb_strerror(rc);
        return false;
    }
    found = libusb_ref_device(libusb_get_device(h));
    impl_->speed = MapSpeed(libusb_get_device_speed(found));
#else
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < n && !found; i++) {
        libusb_device_descriptor dd{};
        if (libusb_get_device_descriptor(list[i], &dd) != 0 || dd.idVendor != vid || dd.idProduct != pid) continue;
        if (locationId == 0 || LocationOf(list[i]) == locationId) found = libusb_ref_device(list[i]);
    }
    if (list) libusb_free_device_list(list, 1);
    if (!found) { error = "USB Wi-Fi adapter not found"; return false; }

    const int rc = libusb_open(found, &h);
    impl_->speed = MapSpeed(libusb_get_device_speed(found));
    if (rc != 0) {
        libusb_unref_device(found);
#if defined(__APPLE__)
        const char* hint = (rc == LIBUSB_ERROR_ACCESS) ? " (permission denied or another app has claimed the USB adapter)" : "";
#elif defined(_WIN32)
        const char* hint = (rc == LIBUSB_ERROR_ACCESS) ? " (ensure the adapter is bound to WinUSB)" : "";
#else
        const char* hint = (rc == LIBUSB_ERROR_ACCESS) ? " (no permission for the device: a udev rule is needed)" : "";
#endif
        error = std::string("Could not open the USB Wi-Fi adapter: ") + libusb_strerror(rc) + hint;
        return false;
    }
#endif

    // Configuration 1 if the device has none (some hubs leave vendor devices unconfigured).
    int cfg = 0;
    if (libusb_get_configuration(h, &cfg) == 0 && cfg == 0) {
        libusb_config_descriptor* cd = nullptr;
        if (libusb_get_config_descriptor(found, 0, &cd) == 0) {
            libusb_set_configuration(h, cd->bConfigurationValue);
            libusb_free_config_descriptor(cd);
        }
    }

    libusb_config_descriptor* cd = nullptr;
    if (libusb_get_active_config_descriptor(found, &cd) != 0 || !cd || cd->bNumInterfaces == 0) {
        if (cd) libusb_free_config_descriptor(cd);
        libusb_close(h); libusb_unref_device(found);
        error = "USB Wi-Fi adapter exposes no interface";
        return false;
    }
    const libusb_interface_descriptor& id = cd->interface[0].altsetting[0];
    impl_->iface = id.bInterfaceNumber;
    impl_->detached = false;
    if (libusb_kernel_driver_active(h, impl_->iface) == 1) {
        if (libusb_detach_kernel_driver(h, impl_->iface) == 0) impl_->detached = true;
    }
    if (const int c = libusb_claim_interface(h, impl_->iface); c != 0) {
        libusb_free_config_descriptor(cd);
        if (impl_->detached) libusb_attach_kernel_driver(h, impl_->iface);
        libusb_close(h); libusb_unref_device(found);
        error = std::string("Could not claim USB Wi-Fi interface: ") + libusb_strerror(c);
        return false;
    }
    impl_->pipes.clear();
    for (uint8_t e = 0; e < id.bNumEndpoints; e++) {
        const libusb_endpoint_descriptor& ep = id.endpoint[e];
        UsbPipeInfo pi;
        pi.pipeRef = uint8_t(e + 1);   // endpoints in descriptor order, from 1
        pi.epAddr = ep.bEndpointAddress;
        pi.isIn = (ep.bEndpointAddress & 0x80) != 0;
        pi.xferType = ep.bmAttributes & 3;
        pi.maxPacket = ep.wMaxPacketSize & 0x7FF;
        pi.interval = ep.bInterval;
        impl_->pipes.push_back(pi);
    }
    libusb_free_config_descriptor(cd);
    libusb_unref_device(found);
    impl_->handle = h;
    impl_->open = true;
    return true;
}

void UsbTransport::Close() {
    if (!impl_ || !impl_->handle) return;
    impl_->open = false;
    std::lock_guard<std::mutex> lk(impl_->ctrlMutex);
    libusb_release_interface(impl_->handle, impl_->iface);
    if (impl_->detached) libusb_attach_kernel_driver(impl_->handle, impl_->iface);
    libusb_close(impl_->handle);
    impl_->handle = nullptr;
    impl_->detached = false;
    impl_->pipes.clear();
}

bool UsbTransport::IsOpen() const { return impl_ && impl_->open; }
UsbSpeed UsbTransport::Speed() const { return impl_ ? impl_->speed : UsbSpeed::Unknown; }
const std::vector<UsbPipeInfo>& UsbTransport::Pipes() const { return impl_->pipes; }

uint8_t UsbTransport::FindBulkPipe(bool isIn, uint8_t epNum) const {
    for (const auto& p : impl_->pipes) {
        if (p.xferType != LIBUSB_TRANSFER_TYPE_BULK || p.isIn != isIn) continue;
        if (epNum == 0 || (p.epAddr & 0x0Fu) == (epNum & 0x0Fu)) return p.pipeRef;
    }
    return 0;
}

bool UsbTransport::ControlRead(uint8_t reqType, uint8_t req, uint16_t value, uint16_t index,
                               void* out, uint16_t len, uint32_t timeoutMs) {
    if (!IsOpen()) return false;
    std::lock_guard<std::mutex> lk(impl_->ctrlMutex);
    if (!impl_->open) return false;
    return libusb_control_transfer(impl_->handle, reqType, req, value, index, static_cast<unsigned char*>(out), len, timeoutMs) >= 0;
}

bool UsbTransport::ControlWrite(uint8_t reqType, uint8_t req, uint16_t value, uint16_t index,
                                const void* in, uint16_t len, uint32_t timeoutMs) {
    if (!IsOpen()) return false;
    std::lock_guard<std::mutex> lk(impl_->ctrlMutex);
    if (!impl_->open) return false;
    return libusb_control_transfer(impl_->handle, reqType, req, value, index,
                                   static_cast<unsigned char*>(const_cast<void*>(in)), len, timeoutMs) >= 0;
}

int UsbTransport::BulkRead(uint8_t pipeRef, void* buf, uint32_t len, uint32_t timeoutMs) {
    if (!IsOpen() || pipeRef == 0) return -1;
    const UsbPipeInfo* p = impl_->Pipe(pipeRef);
    if (!p) return -1;
    int got = 0;
    const int rc = libusb_bulk_transfer(impl_->handle, p->epAddr, static_cast<unsigned char*>(buf), int(len), &got, timeoutMs);
    if (rc == 0) return got;
    if (rc == LIBUSB_ERROR_TIMEOUT) return got;   // what arrived before the time ran out (0 if nothing)
    if (rc == LIBUSB_ERROR_PIPE) { libusb_clear_halt(impl_->handle, p->epAddr); return 0; }
    return -1;
}

int UsbTransport::BulkWrite(uint8_t pipeRef, const void* buf, uint32_t len, uint32_t timeoutMs) {
    if (!IsOpen() || pipeRef == 0) return -1;
    const UsbPipeInfo* p = impl_->Pipe(pipeRef);
    if (!p) return -1;
    std::lock_guard<std::mutex> lk(impl_->txMutex[pipeRef & 15u]);
    if (!impl_->open) return -1;
    int sent = 0;
    const int rc = libusb_bulk_transfer(impl_->handle, p->epAddr, static_cast<unsigned char*>(const_cast<void*>(buf)), int(len), &sent, timeoutMs);
    if (rc == 0) {
        // A zero-length packet when the transfer is a whole number of packets.
        const uint16_t mps = p->maxPacket ? p->maxPacket : 512;
        if (len > 0 && (len % mps) == 0) {
            int z = 0;
            libusb_bulk_transfer(impl_->handle, p->epAddr, nullptr, 0, &z, timeoutMs);
        }
        return int(len);
    }
    std::fprintf(stderr, "[USB] bulk write (pipe=%u, len=%u) failed: %s\n", pipeRef, len, libusb_strerror(rc));
    if (rc == LIBUSB_ERROR_TIMEOUT) return 0;
    if (rc == LIBUSB_ERROR_PIPE) { libusb_clear_halt(impl_->handle, p->epAddr); return 0; }
    return -1;
}

bool UsbTransport::ClearPipeStall(uint8_t pipeRef) {
    if (!IsOpen() || pipeRef == 0) return false;
    const UsbPipeInfo* p = impl_->Pipe(pipeRef);
    return p && libusb_clear_halt(impl_->handle, p->epAddr) == 0;
}

void UsbTransport::RunBulkInLoop(uint8_t pipeRef, int numTransfers, uint32_t bufSize,
                                 const std::atomic<bool>& stopFlag,
                                 const std::function<void(const uint8_t* data, size_t len)>& onPacket) {
    if (!IsOpen() || pipeRef == 0 || numTransfers <= 0 || bufSize == 0) return;
    libusb_context* ctx = Context();
    const UsbPipeInfo* p = impl_->Pipe(pipeRef);
    if (!ctx || !p) return;

    struct AsyncLoopState {
        std::atomic<bool> stopping{false};
        std::atomic<bool> fatal{false};
        std::atomic<bool> stalled{false};
        std::atomic<int> inFlight{0};
        std::mutex pktMu;
        std::vector<std::vector<uint8_t>> readyPkts;
    };
    struct Slot {
        AsyncLoopState* state = nullptr;
        libusb_transfer* xfer = nullptr;
        std::vector<uint8_t> buf;
        bool active = false;
    };

    AsyncLoopState state;
    std::vector<Slot> slots(static_cast<size_t>(numTransfers));
    const uint8_t epAddr = p->epAddr;

    auto cb = [](libusb_transfer* xfer) LIBUSB_CALL {
        auto* slot = static_cast<Slot*>(xfer->user_data);
        AsyncLoopState* st = slot->state;
        slot->active = false;

        if ((xfer->status == LIBUSB_TRANSFER_COMPLETED || xfer->status == LIBUSB_TRANSFER_TIMED_OUT) &&
            xfer->actual_length > 0) {
            std::vector<uint8_t> copy(xfer->buffer, xfer->buffer + xfer->actual_length);
            std::lock_guard<std::mutex> lk(st->pktMu);
            if (st->readyPkts.size() < 256) st->readyPkts.push_back(std::move(copy));
        }

        if (xfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
            st->fatal.store(true, std::memory_order_release);
            st->inFlight.fetch_sub(1, std::memory_order_acq_rel);
            return;
        }
        if (xfer->status == LIBUSB_TRANSFER_STALL) {
            st->stalled.store(true, std::memory_order_release);
            st->inFlight.fetch_sub(1, std::memory_order_acq_rel);
            return;
        }
        if (st->stopping.load(std::memory_order_acquire) ||
            xfer->status == LIBUSB_TRANSFER_CANCELLED) {
            st->inFlight.fetch_sub(1, std::memory_order_acq_rel);
            return;
        }

        // Immediately resubmit so the USB host controller stays continuously fed with zero gaps.
        if (libusb_submit_transfer(xfer) == 0) {
            slot->active = true;
        } else {
            st->inFlight.fetch_sub(1, std::memory_order_acq_rel);
        }
    };

    for (auto& s : slots) {
        s.state = &state;
        s.buf.resize(bufSize);
        s.xfer = libusb_alloc_transfer(0);
        if (!s.xfer) continue;
        libusb_fill_bulk_transfer(s.xfer, impl_->handle, epAddr,
                                  s.buf.data(), int(bufSize), cb, &s, 50);
        if (libusb_submit_transfer(s.xfer) == 0) {
            s.active = true;
            state.inFlight.fetch_add(1, std::memory_order_acq_rel);
        } else {
            libusb_free_transfer(s.xfer);
            s.xfer = nullptr;
        }
    }

    std::vector<std::vector<uint8_t>> batch;
    batch.reserve(16);

    while (!stopFlag.load(std::memory_order_acquire) && impl_->open &&
           !state.fatal.load(std::memory_order_acquire) &&
           state.inFlight.load(std::memory_order_acquire) > 0) {
        timeval tv{0, 20000};
        const int rc = libusb_handle_events_timeout_completed(ctx, &tv, nullptr);
        if (rc < 0 && rc != LIBUSB_ERROR_INTERRUPTED) break;

        if (state.stalled.exchange(false, std::memory_order_acq_rel)) {
            libusb_clear_halt(impl_->handle, epAddr);
            for (auto& s : slots) {
                if (s.xfer && !s.active && !stopFlag.load(std::memory_order_acquire)) {
                    if (libusb_submit_transfer(s.xfer) == 0) {
                        s.active = true;
                        state.inFlight.fetch_add(1, std::memory_order_acq_rel);
                    }
                }
            }
        }

        batch.clear();
        {
            std::lock_guard<std::mutex> lk(state.pktMu);
            if (!state.readyPkts.empty()) batch.swap(state.readyPkts);
        }
        for (const auto& pkt : batch) {
            if (stopFlag.load(std::memory_order_acquire)) break;
            onPacket(pkt.data(), pkt.size());
        }
    }

    // Cancel and reap all remaining transfers before freeing buffers.
    state.stopping.store(true, std::memory_order_release);
    for (auto& s : slots) {
        if (s.xfer && s.active) libusb_cancel_transfer(s.xfer);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
    while (state.inFlight.load(std::memory_order_acquire) > 0 &&
           std::chrono::steady_clock::now() < deadline) {
        timeval tv{0, 10000};
        libusb_handle_events_timeout_completed(ctx, &tv, nullptr);
    }
    for (auto& s : slots) {
        if (s.xfer) {
            libusb_free_transfer(s.xfer);
            s.xfer = nullptr;
        }
    }
}

// libusb's synchronous transfers cannot be cancelled from another thread; a waiting transfer ends at its time
// limit (100 ms by default), which is what the callers of AbortPipe wait for anyway.
void UsbTransport::AbortPipe(uint8_t) {}

} // namespace host::radio
