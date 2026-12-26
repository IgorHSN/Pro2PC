// Switch 2 Pro Controller protocol (057E:2069).
//
// This module never talks to hardware: it only converts bytes, so tests/tests.cpp covers all of it.
// The sources for the formats are listed in the README.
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

// Bits of the button field in report 0x05.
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

// Raw values from a 0x05 report.
struct InputReport {
    uint32_t counter = 0;
    uint32_t buttons = 0;
    uint16_t lx = 2048, ly = 2048, rx = 2048, ry = 2048;
    // Battery gauge in the controller's own scale. It is NOT the cell voltage and moves with load
    // and with every replug, so it cannot be turned into a percentage.
    uint16_t batteryGauge = 0;
    int batteryLevel = -1; // 0..9, computed by the controller; only report 0x09 carries it
    bool charging = false; // same
    bool hasMotion = false;
    // Controller axes: +X player's right, +Y towards the USB-C port, +Z out of the front.
    Vec3 accelG;
    Vec3 gyroDps;
};

// Parses report 0x05 WITHOUT the ID byte (over USB, pass the data from byte 1 on).
std::optional<InputReport> ParseInput05(std::span<const uint8_t> payload);
// Report 0x09, also without the ID. This is the format Steam uses; its motion data is packed in a
// format we do not decode, so hasMotion stays false.
std::optional<InputReport> ParseInput09(std::span<const uint8_t> payload);

// The controller only tells the battery in ten steps: level 0 is up to 10%, level 9 is up to 100%.
// Returns -1 for an unknown level.
int BatteryPercent(int level);

struct AxisCalibration {
    uint16_t neutral = 2048, max = 1600, min = 1600; // max/min are distances from the center
};

struct StickCalibration {
    AxisCalibration x, y;
};

struct Calibration {
    StickCalibration left, right;
    Vec3 gyroBiasDps;
    bool sticksFromDevice = false;
};

// Returns nullopt when the flash is empty (FF) or the values make no sense.
std::optional<StickCalibration> ParseStickCalibration(std::span<const uint8_t> nineBytes);

// Addresses in the controller flash. The app only reads; it never writes or erases.
constexpr uint32_t kFlashGyro = 0x13040;
constexpr uint32_t kFlashLeftStick = 0x13080;
constexpr uint32_t kFlashRightStick = 0x130C0;
constexpr uint32_t kFlashUserLeftStick = 0x1FC040;
constexpr uint32_t kFlashUserRightStick = 0x1FC080;

// Merges a 0x40-byte block read from one of the addresses above.
void ApplyCalibrationBlock(Calibration& calibration, uint32_t address,
                           std::span<const uint8_t> block);

struct StickValue {
    float x = 0, y = 0; // -1..1; +y is up
};

// Without controller calibration, uses the first position as center, as long as it looks at rest.
void CenterSticks(Calibration& calibration, const InputReport& atRest);

StickValue NormalizeStick(uint16_t rawX, uint16_t rawY, const StickCalibration& calibration,
                          float deadzone);

// Commands: [cmd, 0x91, bus, sub, 0, len, 0, 0] + data.
std::vector<uint8_t> BuildCommand(Bus bus, uint8_t command, uint8_t subcommand,
                                  std::span<const uint8_t> data = {});
bool IsReplyTo(std::span<const uint8_t> reply, uint8_t command, uint8_t subcommand);

std::vector<uint8_t> BuildFlashRead(Bus bus, uint32_t address);
// Extracts the 0x40 bytes from the reply, checking that the address is the requested one.
std::optional<std::array<uint8_t, 0x40>> ParseFlashReply(std::span<const uint8_t> reply,
                                                         uint32_t address);

struct Command {
    uint8_t command;
    uint8_t subcommand;
    std::vector<uint8_t> data;
};
// Sequence that turns on buttons, sticks, sensors and rumble.
std::vector<Command> InitSequence(Bus bus);
// USB only: chooses the format of the input reports, 0x05 or 0x09.
Command SelectReport(uint8_t id);

// Rumble: 33 bytes = ID (0x02 on USB, 0x00 on Bluetooth) + left block + right block.
std::array<uint8_t, 33> BuildRumble(Bus bus, uint8_t sequence, uint8_t largeMotor,
                                    uint8_t smallMotor, float intensity);

// Bluetooth LE advertisement (manufacturer data 0x0553, without the company ID).
constexpr uint16_t kNintendoCompanyId = 0x0553;
struct Advertisement {
    uint16_t vendor = 0, product = 0;
    uint64_t host = 0; // 0 = pairing mode (SYNC)
};
std::optional<Advertisement> ParseAdvertisement(std::span<const uint8_t> data);

// Registers this PC on the controller (command 0x15). Keys in wire order.
using Key = std::array<uint8_t, 16>;
std::vector<uint8_t> PairingAddresses(uint64_t hostAddress);
// Expected reply to the challenge: AES-128-ECB with LTK = A1 xor B1. Key and challenge go in
// byte-reversed; the reply comes out in wire order.
std::optional<Key> PairingResponse(const Key& hostKey, const Key& deviceKey, const Key& challenge);

} // namespace s2
