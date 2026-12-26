#include "dsu_server.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include "link.h"

namespace s2 {

using Clock = std::chrono::steady_clock;

// Defined in mswsock.h in some SDKs and missing in others.
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

struct DsuServer::Impl {
    struct Client {
        sockaddr_in address;
        Clock::time_point lastSeen;
    };

    SOCKET socket = INVALID_SOCKET;
    std::jthread thread;
    mutable std::mutex mutex;
    std::vector<Client> clients;
    DsuPadInfo info;
    uint32_t serverId = GetTickCount();
    uint32_t packetNumber = 0;

    void Send(const std::vector<uint8_t>& bytes, const sockaddr_in& to) const {
        sendto(socket, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()),
               0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    }

    void RemoveExpired() {
        // The protocol expects clients to renew their request; one that stops is considered gone.
        const auto limit = Clock::now() - std::chrono::seconds(5);
        std::erase_if(clients, [&](const Client& c) { return c.lastSeen < limit; });
    }

    void Handle(std::span<const uint8_t> packet, const sockaddr_in& from) {
        DsuRequest request;
        if (!ParseDsuRequest(packet, request)) {
            return;
        }
        std::lock_guard lock(mutex);
        if (request.type == kDsuVersion) {
            Send(BuildDsuVersion(serverId), from);
        } else if (request.type == kDsuPortInfo && request.body.size() >= 4) {
            uint32_t count;
            memcpy(&count, request.body.data(), 4);
            for (uint32_t i = 0; i < std::min(count, 4u) && 4 + i < request.body.size(); ++i) {
                const uint8_t slot = request.body[4 + i];
                if (slot < 4) {
                    Send(BuildDsuPortInfo(serverId, slot, info), from);
                }
            }
        } else if (request.type == kDsuPadData && request.body.size() >= 8) {
            // Only controller 0 exists; requests for any other number are ignored.
            if ((request.body[0] & 1) && request.body[1] != 0) {
                return;
            }
            const auto existing = std::find_if(clients.begin(), clients.end(), [&](auto& c) {
                return c.address.sin_port == from.sin_port &&
                       c.address.sin_addr.s_addr == from.sin_addr.s_addr;
            });
            if (existing != clients.end()) {
                existing->lastSeen = Clock::now();
            } else if (clients.size() < 16) {
                clients.push_back({from, Clock::now()});
            }
        }
    }

    void Run(std::stop_token stop) {
        while (!stop.stop_requested()) {
            uint8_t buffer[512];
            sockaddr_in from{};
            int fromSize = sizeof(from);
            const int size = recvfrom(socket, reinterpret_cast<char*>(buffer), sizeof(buffer), 0,
                                      reinterpret_cast<sockaddr*>(&from), &fromSize);
            if (size > 0) {
                Handle({buffer, static_cast<size_t>(size)}, from);
            } else if (size < 0 && WSAGetLastError() != WSAETIMEDOUT) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            std::lock_guard lock(mutex);
            RemoveExpired();
        }
    }
};

DsuServer::DsuServer() : impl_(std::make_unique<Impl>()) {
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
}

DsuServer::~DsuServer() {
    Stop();
    WSACleanup();
}

bool DsuServer::Start(uint16_t port, std::wstring& error) {
    Stop();
    Impl& d = *impl_;
    d.socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (d.socket == INVALID_SOCKET) {
        error = ErrorText(WSAGetLastError());
        return false;
    }
    // Without this, a client closing makes the next recvfrom fail with WSAECONNRESET.
    BOOL off = FALSE;
    DWORD ignored = 0;
    WSAIoctl(d.socket, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &ignored, nullptr,
             nullptr);
    BOOL exclusive = TRUE;
    setsockopt(d.socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char*>(&exclusive),
               sizeof(exclusive));
    DWORD timeout = 200;
    setsockopt(d.socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout),
               sizeof(timeout));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(d.socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        const int code = WSAGetLastError();
        error = code == WSAEADDRINUSE || code == WSAEACCES
                    ? L"port " + std::to_wstring(port) +
                          L" is already in use (DS4Windows, BetterJoy or another DSU server?)."
                    : ErrorText(code);
        closesocket(d.socket);
        d.socket = INVALID_SOCKET;
        return false;
    }
    d.thread = std::jthread([&d](std::stop_token stop) { d.Run(stop); });
    return true;
}

void DsuServer::Stop() {
    Impl& d = *impl_;
    if (d.thread.joinable()) {
        d.thread.request_stop();
        d.thread.join();
    }
    std::lock_guard lock(d.mutex);
    if (d.socket != INVALID_SOCKET) {
        closesocket(d.socket);
        d.socket = INVALID_SOCKET;
    }
    d.clients.clear();
}

void DsuServer::SetPad(const DsuPadInfo& info) {
    std::lock_guard lock(impl_->mutex);
    impl_->info = info;
}

void DsuServer::Publish(const Gamepad& pad) {
    Impl& d = *impl_;
    std::lock_guard lock(d.mutex);
    if (d.socket == INVALID_SOCKET || d.clients.empty()) {
        return;
    }
    const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
        Clock::now().time_since_epoch());
    const auto packet = BuildDsuPadData(d.serverId, d.packetNumber++, d.info, pad,
                                        static_cast<uint64_t>(now.count()));
    for (const Impl::Client& client : d.clients) {
        d.Send(packet, client.address);
    }
}

int DsuServer::ClientCount() const {
    std::lock_guard lock(impl_->mutex);
    return static_cast<int>(impl_->clients.size());
}

} // namespace s2
