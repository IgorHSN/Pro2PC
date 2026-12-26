// Servidor DSU (protocolo Cemuhook): entrega giroscópio e acelerômetro a emuladores.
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

    // Escuta somente em 127.0.0.1.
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
