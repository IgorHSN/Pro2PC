// DSU server (Cemuhook protocol): feeds gyro and accelerometer data to emulators.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "mapping.h"

namespace s2 {

class DsuServer {
public:
    DsuServer();
    ~DsuServer();
    DsuServer(const DsuServer&) = delete;
    DsuServer& operator=(const DsuServer&) = delete;

    // Listens on 127.0.0.1 only.
    bool Start(uint16_t port, std::wstring& error);
    void Stop();
    void SetPad(const DsuPadInfo& info);
    void Publish(const Gamepad& pad);
    int ClientCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace s2
