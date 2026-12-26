// Contrato comum entre as conexões (USB, Bluetooth, simulada) e o motor.
#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <stop_token>
#include <string>

#include "protocol.h"

namespace s2 {

// Canal de saída de uma sessão ativa. Válido entre connected() e disconnected().
class Link {
public:
    virtual ~Link() = default;
    virtual Bus GetBus() const = 0;
    virtual bool WriteRumble(std::span<const uint8_t> report) = 0;
    // Limitação da sessão que o usuário precisa conhecer; vazio quando não há.
    virtual std::wstring Note() const { return {}; }
};

struct SessionEvents {
    std::function<void(const std::wstring&)> status;
    std::function<void(Link&, const Calibration&)> connected;
    std::function<void(const InputReport&)> report;
    std::function<void()> disconnected; // sempre chamado antes de o Link ser destruído
};

enum class SessionEnd { NotFound, Failed, Disconnected };

bool IsUsbControllerPresent();
SessionEnd RunUsbSession(std::stop_token stop, const SessionEvents& events);

struct BluetoothOptions {
    bool registerHost = false; // grava este PC no controle (substitui um vínculo existente)
    std::function<bool()> keepScanning; // falso interrompe a busca
};
SessionEnd RunBluetoothSession(std::stop_token stop, const SessionEvents& events,
                               const BluetoothOptions& options);

// Gera relatórios sintéticos pelo mesmo caminho dos reais; serve para testar sem o controle.
SessionEnd RunSimulatedSession(std::stop_token stop, const SessionEvents& events);

// Diagnóstico em texto do que o Windows enxerga. Não altera nada.
std::wstring DescribeUsb();
std::wstring DescribeBluetooth();

void Log(const std::wstring& line);
void SetLogFile(const std::wstring& path);
std::wstring ErrorText(unsigned long code);

} // namespace s2
