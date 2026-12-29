#pragma once
// IR device wrapper that records TV Remote 38 kHz pulses & IrDA traffic for the UI monitor,
// and optionally bridges IrDA bytes over UDP (LOCAL:[HOST:]PEER).
#include "gamepad/ir_device.h"
#include "host/net.h"
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace app {

class IrMonitorDevice final : public gamepad::IrDevice {
public:
    IrMonitorDevice() = default;
    ~IrMonitorDevice() override { DisconnectUdp(); }

    bool ConnectUdp(const std::string& spec, std::string& error) {
        DisconnectUdp();
        if (spec.empty()) return true;
        std::string host = "127.0.0.1";
        const size_t c1 = spec.find(':');
        if (c1 == std::string::npos) {
            error = "Expected LOCAL_PORT:[HOST:]PEER_PORT (e.g. 52001:127.0.0.1:52002)";
            return false;
        }
        const int localPort = std::atoi(spec.substr(0, c1).c_str());
        int peerPort = 0;
        const size_t c2 = spec.find(':', c1 + 1);
        if (c2 == std::string::npos) {
            peerPort = std::atoi(spec.substr(c1 + 1).c_str());
        } else {
            host = spec.substr(c1 + 1, c2 - c1 - 1);
            peerPort = std::atoi(spec.substr(c2 + 1).c_str());
        }
        if (localPort <= 0 || localPort > 65535 || peerPort <= 0 || peerPort > 65535) {
            error = "Invalid UDP port numbers.";
            return false;
        }
        host::net::Init();
        int fd = host::net::OpenSocket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) { error = "Could not open UDP socket."; return false; }
        int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof yes);
        sockaddr_in bindAddr{};
        bindAddr.sin_family = AF_INET;
        bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
        bindAddr.sin_port = htons(uint16_t(localPort));
        if (bind(fd, reinterpret_cast<const sockaddr*>(&bindAddr), sizeof bindAddr) != 0) {
            error = "Could not bind UDP port " + std::to_string(localPort);
            host::net::CloseSocket(fd);
            return false;
        }
        host::net::SetNonBlocking(fd);
        sockaddr_in peer{};
        peer.sin_family = AF_INET;
        peer.sin_port = htons(uint16_t(peerPort));
        if (inet_pton(AF_INET, host.c_str(), &peer.sin_addr) != 1) {
            error = "Invalid peer IP address: " + host;
            host::net::CloseSocket(fd);
            return false;
        }
        std::lock_guard<std::mutex> lk(mu_);
        sock_ = fd;
        peer_ = peer;
        spec_ = spec;
        AddLogLocked("UDP IR bridge active (" + spec + ")");
        return true;
    }

    void DisconnectUdp() {
        std::lock_guard<std::mutex> lk(mu_);
        if (sock_ >= 0) {
            host::net::CloseSocket(sock_);
            sock_ = -1;
            AddLogLocked("UDP IR bridge disconnected");
        }
        spec_.clear();
    }

    bool UdpConnected() const {
        std::lock_guard<std::mutex> lk(mu_);
        return sock_ >= 0;
    }

    std::string UdpSpec() const {
        std::lock_guard<std::mutex> lk(mu_);
        return spec_;
    }

    std::vector<std::string> TakeLogs() {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<std::string> out(logs_.begin(), logs_.end());
        logs_.clear();
        return out;
    }

    void Send(const uint8_t* data, uint32_t length, uint32_t baudRate, uint32_t mode) override {
        if (!data || length == 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        if ((mode & 3u) == 3u) {
            // TV Remote 38 kHz pulse train
            char buf[160];
            std::snprintf(buf, sizeof buf, "TV Remote IR TX: %u bytes @ ~%u Hz", length, baudRate);
            AddLogLocked(buf);
            return;
        }
        char buf[160];
        std::snprintf(buf, sizeof buf, "IrDA TX: %u bytes @ %u baud", length, baudRate);
        AddLogLocked(buf);
        if (sock_ >= 0) {
            host::net::SendTo(sock_, data, length, reinterpret_cast<const sockaddr*>(&peer_), sizeof peer_);
        }
    }

    uint32_t Receive(uint8_t* dst, uint32_t maxLen) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (sock_ < 0 || !dst || maxLen == 0) return 0;
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        const long n = host::net::RecvFrom(sock_, dst, maxLen, reinterpret_cast<sockaddr*>(&from), &fl);
        if (n <= 0) return 0;
        char buf[96];
        std::snprintf(buf, sizeof buf, "IrDA RX: %ld bytes", n);
        AddLogLocked(buf);
        return uint32_t(n);
    }

    void ClearReceive() override {
        std::lock_guard<std::mutex> lk(mu_);
        if (sock_ < 0) return;
        uint8_t tmp[2048];
        while (host::net::RecvFrom(sock_, tmp, sizeof tmp, nullptr, nullptr) > 0) {}
    }

private:
    void AddLogLocked(const std::string& line) {
        if (logs_.size() >= 200) logs_.pop_front();
        logs_.push_back(line);
    }

    mutable std::mutex mu_;
    int sock_ = -1;
    sockaddr_in peer_{};
    std::string spec_;
    std::deque<std::string> logs_;
};

} // namespace app
