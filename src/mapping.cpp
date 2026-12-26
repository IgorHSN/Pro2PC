#include "mapping.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace s2 {
namespace {

constexpr ExtraButtonTarget kTargets[] = {
    {L"Nada", 0},          {L"A", XbA},
    {L"B", XbB},           {L"X", XbX},
    {L"Y", XbY},           {L"LB", XbLB},
    {L"RB", XbRB},         {L"L3 (analógico esq.)", XbLStick},
    {L"R3 (analógico dir.)", XbRStick}, {L"Back", XbBack},
    {L"Start", XbStart},   {L"Guia (Xbox)", XbGuide},
    {L"Direcional cima", XbUp}, {L"Direcional baixo", XbDown},
    {L"Direcional esquerda", XbLeft}, {L"Direcional direita", XbRight},
};

uint16_t ExtraMask(int index) {
    return index >= 0 && index < static_cast<int>(std::size(kTargets)) ? kTargets[index].mask : 0;
}

int16_t ToAxis(float value) {
    return static_cast<int16_t>(std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f));
}

uint8_t ToByteAxis(float value) {
    return static_cast<uint8_t>(std::clamp(std::lround(128.0f + value * 127.0f), 0L, 255L));
}

class Writer {
public:
    void U8(uint8_t v) { bytes.push_back(v); }
    void U16(uint16_t v) { Raw(&v, sizeof(v)); }
    void U32(uint32_t v) { Raw(&v, sizeof(v)); }
    void U64(uint64_t v) { Raw(&v, sizeof(v)); }
    void F32(float v) { Raw(&v, sizeof(v)); }
    void Zeros(size_t n) { bytes.insert(bytes.end(), n, 0); }
    std::vector<uint8_t> bytes;

private:
    void Raw(const void* data, size_t size) { // Windows é sempre little-endian, como o protocolo
        const auto* p = static_cast<const uint8_t*>(data);
        bytes.insert(bytes.end(), p, p + size);
    }
};

constexpr size_t kDsuHeader = 16;

Writer BeginDsu(uint32_t serverId, uint32_t type) {
    Writer w;
    for (char c : {'D', 'S', 'U', 'S'}) {
        w.U8(static_cast<uint8_t>(c));
    }
    w.U16(1001);
    w.U16(0); // tamanho, preenchido no fim
    w.U32(0); // CRC, preenchido no fim
    w.U32(serverId);
    w.U32(type);
    return w;
}

std::vector<uint8_t> FinishDsu(Writer& w) {
    const auto length = static_cast<uint16_t>(w.bytes.size() - kDsuHeader);
    std::memcpy(&w.bytes[6], &length, sizeof(length));
    const uint32_t crc = Crc32(w.bytes);
    std::memcpy(&w.bytes[8], &crc, sizeof(crc));
    return std::move(w.bytes);
}

void WritePadHeader(Writer& w, uint8_t slot, const DsuPadInfo& info) {
    const bool on = slot == 0 && info.connected;
    w.U8(slot);
    w.U8(on ? 2 : 0);                       // estado: conectado
    w.U8(on ? 2 : 0);                       // modelo: giroscópio completo
    w.U8(on ? (info.bluetooth ? 2 : 1) : 0); // conexão
    // Endereço fictício fixo: o real do controle não precisa sair daqui.
    for (uint8_t b : std::array<uint8_t, 6>{0x02, 0x53, 0x32, 0x50, 0x43, 0x01}) {
        w.U8(on ? b : 0);
    }
    w.U8(0); // bateria: não informada
}

} // namespace

std::span<const ExtraButtonTarget> ExtraButtonTargets() {
    return kTargets;
}

Gamepad ToGamepad(const InputReport& report, const Calibration& calibration, float deadzone,
                  const Vec3& extra) {
    Gamepad pad;
    pad.buttons = report.buttons;
    pad.left = NormalizeStick(report.lx, report.ly, calibration.left, deadzone);
    pad.right = NormalizeStick(report.rx, report.ry, calibration.right, deadzone);
    pad.batteryMv = report.batteryMv;
    pad.batteryLevel = report.batteryLevel;
    pad.charging = report.charging;
    pad.hasMotion = report.hasMotion;
    if (report.hasMotion) {
        pad.accelG = report.accelG;
        const Vec3& bias = calibration.gyroBiasDps;
        pad.gyroDps = {report.gyroDps.x - bias.x - extra.x, report.gyroDps.y - bias.y - extra.y,
                       report.gyroDps.z - bias.z - extra.z};
    }
    return pad;
}

XboxReport ToXbox(const Gamepad& pad, const MappingOptions& options) {
    const auto when = [&](uint32_t button, uint16_t mask) {
        return static_cast<uint16_t>((pad.buttons & button) ? mask : 0);
    };
    const bool letters = options.matchLetters;
    XboxReport out;
    out.buttons = when(BtnB, letters ? XbB : XbA) | when(BtnA, letters ? XbA : XbB) |
                  when(BtnY, letters ? XbY : XbX) | when(BtnX, letters ? XbX : XbY) |
                  when(BtnL, XbLB) | when(BtnR, XbRB) | when(BtnMinus, XbBack) |
                  when(BtnPlus, XbStart) | when(BtnHome, XbGuide) | when(BtnLStick, XbLStick) |
                  when(BtnRStick, XbRStick) | when(BtnUp, XbUp) | when(BtnDown, XbDown) |
                  when(BtnLeft, XbLeft) | when(BtnRight, XbRight) |
                  when(BtnGL, ExtraMask(options.gl)) | when(BtnGR, ExtraMask(options.gr)) |
                  when(BtnC, ExtraMask(options.c)) | when(BtnCapture, ExtraMask(options.capture));
    out.leftTrigger = (pad.buttons & BtnZL) ? 255 : 0; // ZL/ZR são digitais neste controle
    out.rightTrigger = (pad.buttons & BtnZR) ? 255 : 0;
    out.lx = ToAxis(pad.left.x);
    out.ly = ToAxis(pad.left.y);
    out.rx = ToAxis(pad.right.x);
    out.ry = ToAxis(pad.right.y);
    return out;
}

DsuMotion ToDsuMotion(const Gamepad& pad) {
    // Controle: +X direita, +Y frente, +Z cima, regra da mão direita.
    // DSU: x cresce para a esquerda, y para baixo, z para a frente; pitch + sobe a frente,
    // yaw + gira para a direita, roll + inclina para a direita.
    return {{-pad.accelG.x, -pad.accelG.z, pad.accelG.y},
            pad.gyroDps.x,
            -pad.gyroDps.z,
            pad.gyroDps.y};
}

uint32_t Crc32(std::span<const uint8_t> data) {
    uint32_t crc = 0xFFFFFFFF;
    for (uint8_t byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
        }
    }
    return ~crc;
}

bool ParseDsuRequest(std::span<const uint8_t> packet, DsuRequest& request) {
    if (packet.size() < kDsuHeader + 4 || std::memcmp(packet.data(), "DSUC", 4) != 0) {
        return false;
    }
    uint16_t version, length;
    uint32_t crc;
    std::memcpy(&version, &packet[4], 2);
    std::memcpy(&length, &packet[6], 2);
    std::memcpy(&crc, &packet[8], 4);
    if (version > 1001 || length < 4 || kDsuHeader + length > packet.size()) {
        return false;
    }
    std::vector<uint8_t> copy(packet.begin(), packet.begin() + kDsuHeader + length);
    std::fill_n(copy.begin() + 8, 4, uint8_t{0});
    if (Crc32(copy) != crc) {
        return false;
    }
    std::memcpy(&request.type, &copy[kDsuHeader], 4);
    request.body.assign(copy.begin() + kDsuHeader + 4, copy.end());
    return true;
}

std::vector<uint8_t> BuildDsuVersion(uint32_t serverId) {
    Writer w = BeginDsu(serverId, kDsuVersion);
    w.U16(1001);
    return FinishDsu(w);
}

std::vector<uint8_t> BuildDsuPortInfo(uint32_t serverId, uint8_t slot, const DsuPadInfo& info) {
    Writer w = BeginDsu(serverId, kDsuPortInfo);
    WritePadHeader(w, slot, info);
    w.U8(0);
    return FinishDsu(w);
}

std::vector<uint8_t> BuildDsuPadData(uint32_t serverId, uint32_t packetNumber,
                                     const DsuPadInfo& info, const Gamepad& pad,
                                     uint64_t timestampUs) {
    const auto on = [&](uint32_t button) { return (pad.buttons & button) != 0; };
    // Os botões seguem a posição no DualShock (Cruz embaixo = B).
    const std::array<bool, 16> digital{
        on(BtnMinus), on(BtnLStick), on(BtnRStick), on(BtnPlus), // Share, L3, R3, Options
        on(BtnUp),    on(BtnRight),  on(BtnDown),   on(BtnLeft),
        on(BtnZL),    on(BtnZR),     on(BtnL),      on(BtnR), // L2, R2, L1, R1
        on(BtnX),     on(BtnA),      on(BtnB),      on(BtnY), // Triângulo, Círculo, Cruz, Quadrado
    };
    uint16_t bits = 0;
    for (size_t i = 0; i < digital.size(); ++i) {
        bits |= static_cast<uint16_t>(digital[i] ? 1u << i : 0u);
    }

    Writer w = BeginDsu(serverId, kDsuPadData);
    WritePadHeader(w, 0, info);
    w.U8(info.connected ? 1 : 0);
    w.U32(packetNumber);
    w.U16(bits);
    w.U8(on(BtnHome) ? 1 : 0);
    w.U8(0); // clique do touchpad
    w.U8(ToByteAxis(pad.left.x));
    w.U8(ToByteAxis(pad.left.y));
    w.U8(ToByteAxis(pad.right.x));
    w.U8(ToByteAxis(pad.right.y));
    // Versão analógica: esquerda, baixo, direita, cima, quadrado, cruz, círculo, triângulo,
    // R1, L1, R2, L2.
    for (int i : {7, 6, 5, 4, 15, 14, 13, 12, 11, 10, 9, 8}) {
        w.U8(digital[i] ? 255 : 0);
    }
    w.Zeros(12); // dois toques do touchpad
    w.U64(timestampUs);
    const DsuMotion motion = ToDsuMotion(pad);
    for (float v : {motion.accel.x, motion.accel.y, motion.accel.z, motion.pitch, motion.yaw,
                    motion.roll}) {
        w.F32(v);
    }
    return FinishDsu(w);
}

} // namespace s2
