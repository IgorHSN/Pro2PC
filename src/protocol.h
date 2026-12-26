// Protocolo do Switch 2 Pro Controller (057E:2069).
//
// Este módulo não fala com hardware: só converte bytes. Por isso é inteiramente coberto por
// tests/tests.cpp. As fontes dos formatos estão no README.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace s2 {

constexpr uint16_t kVendorId = 0x057E;
constexpr uint16_t kProductId = 0x2069;

enum class Bus : uint8_t { Usb = 0x00, Bluetooth = 0x01 };

// Bits do campo de botões do relatório 0x05.
enum Button : uint32_t {
    BtnY = 1u << 0,
    BtnX = 1u << 1,
    BtnB = 1u << 2,
    BtnA = 1u << 3,
    BtnR = 1u << 6,
    BtnZR = 1u << 7,
    BtnMinus = 1u << 8,
    BtnPlus = 1u << 9,
    BtnRStick = 1u << 10,
    BtnLStick = 1u << 11,
    BtnHome = 1u << 12,
    BtnCapture = 1u << 13,
    BtnC = 1u << 14,
    BtnDown = 1u << 16,
    BtnUp = 1u << 17,
    BtnRight = 1u << 18,
    BtnLeft = 1u << 19,
    BtnL = 1u << 22,
    BtnZL = 1u << 23,
    BtnGR = 1u << 24,
    BtnGL = 1u << 25,
};

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

// Valores crus de um relatório 0x05.
struct InputReport {
    uint32_t counter = 0;
    uint32_t buttons = 0;
    uint16_t lx = 2048, ly = 2048, rx = 2048, ry = 2048;
    uint16_t batteryMv = 0;
    int batteryLevel = -1; // 0..9; só o relatório 0x09 informa
    bool charging = false;
    bool hasMotion = false;
    // Eixos do controle: +X direita do jogador, +Y para a porta USB-C, +Z para fora da frente.
    Vec3 accelG;
    Vec3 gyroDps;
};

// Interpreta o relatório 0x05 SEM o byte de ID (no USB, passe os dados a partir do byte 1).
std::optional<InputReport> ParseInput05(std::span<const uint8_t> payload);
// Relatório 0x09, também sem o ID. É o formato que a Steam usa; o movimento vem compactado em um
// formato que não interpretamos, por isso hasMotion fica falso.
std::optional<InputReport> ParseInput09(std::span<const uint8_t> payload);

struct AxisCalibration {
    uint16_t neutral = 2048, max = 1600, min = 1600; // max/min são distâncias a partir do centro
};

struct StickCalibration {
    AxisCalibration x, y;
};

struct Calibration {
    StickCalibration left, right;
    Vec3 gyroBiasDps;
    bool sticksFromDevice = false;
};

// Retorna nullopt quando a memória está vazia (FF) ou os valores não fazem sentido.
std::optional<StickCalibration> ParseStickCalibration(std::span<const uint8_t> nineBytes);

// Endereços na memória do controle. O aplicativo somente lê; nunca escreve nem apaga.
constexpr uint32_t kFlashGyro = 0x13040;
constexpr uint32_t kFlashLeftStick = 0x13080;
constexpr uint32_t kFlashRightStick = 0x130C0;
constexpr uint32_t kFlashUserLeftStick = 0x1FC040;
constexpr uint32_t kFlashUserRightStick = 0x1FC080;

// Incorpora um bloco de 0x40 bytes lido de um dos endereços acima.
void ApplyCalibrationBlock(Calibration& calibration, uint32_t address,
                           std::span<const uint8_t> block);

struct StickValue {
    float x = 0, y = 0; // -1..1; +y é para cima
};

// Sem calibração do controle, usa a primeira posição como centro, desde que pareça repouso.
void CenterSticks(Calibration& calibration, const InputReport& atRest);

StickValue NormalizeStick(uint16_t rawX, uint16_t rawY, const StickCalibration& calibration,
                          float deadzone);

// Comandos: [cmd, 0x91, bus, sub, 0, len, 0, 0] + dados.
std::vector<uint8_t> BuildCommand(Bus bus, uint8_t command, uint8_t subcommand,
                                  std::span<const uint8_t> data = {});
bool IsReplyTo(std::span<const uint8_t> reply, uint8_t command, uint8_t subcommand);

std::vector<uint8_t> BuildFlashRead(Bus bus, uint32_t address);
// Extrai os 0x40 bytes da resposta, conferindo se o endereço é o pedido.
std::optional<std::array<uint8_t, 0x40>> ParseFlashReply(std::span<const uint8_t> reply,
                                                         uint32_t address);

struct Command {
    uint8_t command;
    uint8_t subcommand;
    std::vector<uint8_t> data;
};
// Sequência que liga botões, analógicos, sensores e vibração.
std::vector<Command> InitSequence(Bus bus);

// Vibração: 33 bytes = ID (0x02 no USB, 0x00 no Bluetooth) + bloco esquerdo + bloco direito.
std::array<uint8_t, 33> BuildRumble(Bus bus, uint8_t sequence, uint8_t largeMotor,
                                    uint8_t smallMotor, float intensity);

// Anúncio Bluetooth LE (dados do fabricante 0x0553, sem o ID da empresa).
constexpr uint16_t kNintendoCompanyId = 0x0553;
struct Advertisement {
    uint16_t vendor = 0, product = 0;
    uint64_t host = 0; // 0 = modo de pareamento (SYNC)
};
std::optional<Advertisement> ParseAdvertisement(std::span<const uint8_t> data);

// Registro deste PC no controle (comando 0x15). Chaves na ordem em que trafegam.
using Key = std::array<uint8_t, 16>;
std::vector<uint8_t> PairingAddresses(uint64_t hostAddress);
// Resposta esperada ao desafio: AES-128-ECB com LTK = A1 xor B1. Chave e desafio entram com os
// bytes invertidos; a resposta sai na ordem em que trafega.
std::optional<Key> PairingResponse(const Key& hostKey, const Key& deviceKey, const Key& challenge);

} // namespace s2
