#include <windows.h>

#include <cmath>
#include <cstring>
#include <thread>

#include "link.h"

namespace s2 {
namespace {

class SimulatedLink : public Link {
public:
    Bus GetBus() const override { return Bus::Usb; }

    bool WriteRumble(std::span<const uint8_t> report) override {
        // Bytes 3..6 carregam as amplitudes; tudo zerado significa motores parados.
        const bool active = (report[3] & 0xFC) || (report[4] & 0x0F) || report[6];
        if (active != active_) {
            active_ = active;
            Log(active ? L"Simulação: vibração LIGADA" : L"Simulação: vibração DESLIGADA");
        }
        return true;
    }

private:
    bool active_ = false;
};

void Pack12(uint8_t* out, uint16_t first, uint16_t second) {
    out[0] = static_cast<uint8_t>(first);
    out[1] = static_cast<uint8_t>((first >> 8) | (second << 4));
    out[2] = static_cast<uint8_t>(second >> 4);
}

void PutI16(uint8_t* out, float value) {
    const auto v = static_cast<int16_t>(std::lround(value));
    std::memcpy(out, &v, sizeof(v));
}

} // namespace

SessionEnd RunSimulatedSession(std::stop_token stop, const SessionEvents& events) {
    SimulatedLink link;
    events.connected(link, Calibration{});
    // Um botão por vez, na ordem dos bits do relatório.
    constexpr uint32_t buttons[] = {BtnB, BtnA, BtnY, BtnX, BtnL, BtnR, BtnZL, BtnZR, BtnMinus,
                                    BtnPlus, BtnLStick, BtnRStick, BtnUp, BtnDown, BtnLeft,
                                    BtnRight, BtnGL, BtnGR, BtnC, BtnCapture};
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t n = 0; !stop.stop_requested(); ++n) {
        const std::chrono::duration<float> elapsed = std::chrono::steady_clock::now() - start;
        const float t = elapsed.count() * 2.0f;
        uint8_t report[63] = {};
        std::memcpy(report, &n, 4);
        const uint32_t pressed = buttons[(n / 20) % std::size(buttons)];
        std::memcpy(report + 4, &pressed, 4);
        // Esquerdo gira; direito fica fixo à direita.
        Pack12(report + 10, static_cast<uint16_t>(2048 + 1600 * std::cos(t)),
               static_cast<uint16_t>(2048 + 1600 * std::sin(t)));
        Pack12(report + 13, 2048 + 1600, 2048);
        const uint32_t micros = (n + 1) * 4000;
        std::memcpy(report + 0x2A, &micros, 4);
        // Parado sobre a mesa, girando 90 graus/s para a esquerda (+Z do controle).
        PutI16(report + 0x34, 32767.0f / 8.0f);
        PutI16(report + 0x3A, 90.0f * 32767.0f / 2000.0f);
        events.report(*ParseInput05(report));
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    events.disconnected();
    return SessionEnd::Disconnected;
}

} // namespace s2
