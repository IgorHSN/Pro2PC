// Converts the controller state to Xbox 360 (XInput) and to the DSU (Cemuhook) protocol.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "protocol.h"

namespace s2 {

// Same layout as XUSB_REPORT / XINPUT_GAMEPAD.
struct XboxReport {
    uint16_t buttons = 0;
    uint8_t leftTrigger = 0, rightTrigger = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    bool operator==(const XboxReport&) const = default;
};
static_assert(sizeof(XboxReport) == 12);

enum XboxButton : uint16_t {
    XbUp = 0x0001,
    XbDown = 0x0002,
    XbLeft = 0x0004,
    XbRight = 0x0008,
    XbStart = 0x0010,
    XbBack = 0x0020,
    XbLStick = 0x0040,
    XbRStick = 0x0080,
    XbLB = 0x0100,
    XbRB = 0x0200,
    XbGuide = 0x0400,
    XbA = 0x1000,
    XbB = 0x2000,
    XbX = 0x4000,
    XbY = 0x8000,
};

struct ExtraButtonTarget {
    const wchar_t* label;
    uint16_t mask;
};
// Targets for the buttons Xbox lacks (GL, GR, C and Capture). The index is the saved value.
std::span<const ExtraButtonTarget> ExtraButtonTargets();

struct MappingOptions {
    float deadzone = 0.05f;
    bool matchLetters = false; // false: by position (bottom B becomes A); true: A becomes A
    int gl = 0, gr = 0, c = 0, capture = 0; // indexes into ExtraButtonTargets()
};

struct Gamepad {
    uint32_t buttons = 0;
    StickValue left, right;
    bool hasMotion = false;
    Vec3 accelG, gyroDps; // controller axes, bias already removed
    uint16_t batteryMv = 0;
    int batteryLevel = -1;
    bool charging = false;
};

Gamepad ToGamepad(const InputReport& report, const Calibration& calibration, float deadzone,
                  const Vec3& extraGyroBias);
XboxReport ToXbox(const Gamepad& pad, const MappingOptions& options);

struct DsuMotion {
    Vec3 accel; // g
    float pitch = 0, yaw = 0, roll = 0; // degrees/s
};
// Sign convention checked against the DSU readers in Dolphin and Azahar: resting on a table,
// accel.y = -1.
DsuMotion ToDsuMotion(const Gamepad& pad);

uint32_t Crc32(std::span<const uint8_t> data);

struct DsuPadInfo {
    bool connected = false;
    bool bluetooth = false;
};
constexpr uint32_t kDsuVersion = 0x100000, kDsuPortInfo = 0x100001, kDsuPadData = 0x100002;

struct DsuRequest {
    uint32_t type = 0;
    std::vector<uint8_t> body;
};
// Checks the magic, version, length and CRC.
bool ParseDsuRequest(std::span<const uint8_t> packet, DsuRequest& request);
std::vector<uint8_t> BuildDsuVersion(uint32_t serverId);
std::vector<uint8_t> BuildDsuPortInfo(uint32_t serverId, uint8_t slot, const DsuPadInfo& info);
std::vector<uint8_t> BuildDsuPadData(uint32_t serverId, uint32_t packetNumber,
                                     const DsuPadInfo& info, const Gamepad& pad,
                                     uint64_t timestampUs);

} // namespace s2
