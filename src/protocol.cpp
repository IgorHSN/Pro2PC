#include "protocol.h"

#include <windows.h>

#include <bcrypt.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace s2 {
namespace {

uint16_t U16(std::span<const uint8_t> d, size_t at) {
    return static_cast<uint16_t>(d[at] | (d[at + 1] << 8));
}

uint32_t U32(std::span<const uint8_t> d, size_t at) {
    return static_cast<uint32_t>(d[at]) | (static_cast<uint32_t>(d[at + 1]) << 8) |
           (static_cast<uint32_t>(d[at + 2]) << 16) | (static_cast<uint32_t>(d[at + 3]) << 24);
}

float F32(std::span<const uint8_t> d, size_t at) {
    float value;
    std::memcpy(&value, d.data() + at, sizeof(value));
    return value;
}

// Two 12-bit values in 3 bytes.
void Unpack12(std::span<const uint8_t> d, size_t at, uint16_t& first, uint16_t& second) {
    first = static_cast<uint16_t>(d[at] | ((d[at + 1] & 0x0F) << 8));
    second = static_cast<uint16_t>((d[at + 1] >> 4) | (d[at + 2] << 4));
}

Vec3 ReadVec3(std::span<const uint8_t> d, size_t at, float scale) {
    return {static_cast<int16_t>(U16(d, at)) * scale, static_cast<int16_t>(U16(d, at + 2)) * scale,
            static_cast<int16_t>(U16(d, at + 4)) * scale};
}

float NormalizeAxis(uint16_t raw, const AxisCalibration& c) {
    const float delta = static_cast<float>(raw) - static_cast<float>(c.neutral);
    const float range = static_cast<float>(delta < 0 ? c.min : c.max);
    return std::clamp(delta / range, -1.0f, 1.0f);
}

void EncodeRumbleFrame(uint16_t highFreq, uint16_t highAmp, uint16_t lowFreq, uint16_t lowAmp,
                       uint8_t* out) {
    out[0] = static_cast<uint8_t>(highFreq);
    out[1] = static_cast<uint8_t>(((highAmp >> 4) & 0xFC) | ((highFreq >> 8) & 0x03));
    out[2] = static_cast<uint8_t>((highAmp >> 12) | (lowFreq << 4));
    out[3] = static_cast<uint8_t>((lowAmp & 0xC0) | ((lowFreq >> 4) & 0x3F));
    out[4] = static_cast<uint8_t>(lowAmp >> 8);
}

} // namespace

std::optional<InputReport> ParseInput05(std::span<const uint8_t> d) {
    if (d.size() < 16) {
        return std::nullopt;
    }
    InputReport r;
    r.counter = U32(d, 0);
    r.buttons = U32(d, 4);
    Unpack12(d, 10, r.lx, r.ly);
    Unpack12(d, 13, r.rx, r.ry);
    if (d.size() >= 0x21) {
        r.batteryGauge = U16(d, 0x1F);
    }
    // The timestamp only leaves zero once the sensors are on.
    if (d.size() >= 0x3C && U32(d, 0x2A) != 0) {
        r.hasMotion = true;
        r.accelG = ReadVec3(d, 0x30, 8.0f / 32767.0f);
        r.gyroDps = ReadVec3(d, 0x36, 2000.0f / 32767.0f);
    }
    return r;
}

std::optional<InputReport> ParseInput09(std::span<const uint8_t> d) {
    if (d.size() < 11) {
        return std::nullopt;
    }
    // Same buttons as 0x05 in another order: array index = bit in the report.
    constexpr uint32_t bits[24] = {
        BtnB,    BtnA,     BtnY,    BtnX,   BtnR, BtnZR, BtnPlus,  BtnRStick,
        BtnDown, BtnRight, BtnLeft, BtnUp,  BtnL, BtnZL, BtnMinus, BtnLStick,
        BtnHome, BtnCapture, BtnGR, BtnGL,  BtnC, 0,     0,        0};
    InputReport r;
    r.counter = d[0];
    r.charging = (d[1] & 0x02) != 0;
    r.batteryLevel = (d[1] >> 2) & 0x0F;
    const uint32_t raw = d[2] | (d[3] << 8) | (d[4] << 16);
    for (int i = 0; i < 24; ++i) {
        r.buttons |= (raw >> i) & 1 ? bits[i] : 0;
    }
    Unpack12(d, 5, r.lx, r.ly);
    Unpack12(d, 8, r.rx, r.ry);
    return r;
}

int BatteryPercent(int level) {
    return level < 0 || level > 9 ? -1 : (level + 1) * 10;
}

std::optional<StickCalibration> ParseStickCalibration(std::span<const uint8_t> d) {
    if (d.size() < 9) {
        return std::nullopt;
    }
    StickCalibration c;
    Unpack12(d, 0, c.x.neutral, c.y.neutral);
    Unpack12(d, 3, c.x.max, c.y.max);
    Unpack12(d, 6, c.x.min, c.y.min);
    for (const AxisCalibration& a : {c.x, c.y}) {
        // Erased flash reads 4095; a very short range would make the stick hypersensitive.
        if (a.neutral < 1024 || a.neutral > 3072 || a.max < 500 || a.min < 500 || a.max > 2600 ||
            a.min > 2600) {
            return std::nullopt;
        }
    }
    return c;
}

void ApplyCalibrationBlock(Calibration& calibration, uint32_t address,
                           std::span<const uint8_t> block) {
    if (block.size() < 0x40) {
        return;
    }
    const auto setStick = [&](StickCalibration& target, size_t offset) {
        if (const auto parsed = ParseStickCalibration(block.subspan(offset, 9))) {
            target = *parsed;
            calibration.sticksFromDevice = true;
        }
    };
    // The calibration made by the user on the console only counts with the B2 A1 marker.
    const bool userValid = block[0] == 0xB2 && block[1] == 0xA1;
    switch (address) {
    case kFlashGyro: {
        constexpr float kRadToDeg = 57.29578f;
        const Vec3 bias{F32(block, 4), F32(block, 8), F32(block, 12)};
        // A real factory bias is a few degrees per second; NaN also lands here.
        const auto sane = [](float v) { return std::isfinite(v) && std::fabs(v) < 0.35f; };
        if (sane(bias.x) && sane(bias.y) && sane(bias.z)) {
            calibration.gyroBiasDps = {bias.x * kRadToDeg, bias.y * kRadToDeg, bias.z * kRadToDeg};
        }
        break;
    }
    case kFlashLeftStick:
        setStick(calibration.left, 0x28);
        break;
    case kFlashRightStick:
        setStick(calibration.right, 0x28);
        break;
    case kFlashUserLeftStick:
        if (userValid) {
            setStick(calibration.left, 2);
        }
        break;
    case kFlashUserRightStick:
        if (userValid) {
            setStick(calibration.right, 2);
        }
        break;
    }
}

void CenterSticks(Calibration& calibration, const InputReport& r) {
    const auto center = [](AxisCalibration& axis, uint16_t raw) {
        // Typical factory slack; more than this is the player holding the stick.
        if (raw > 2048 - 250 && raw < 2048 + 250) {
            axis.neutral = raw;
        }
    };
    center(calibration.left.x, r.lx);
    center(calibration.left.y, r.ly);
    center(calibration.right.x, r.rx);
    center(calibration.right.y, r.ry);
}

StickValue NormalizeStick(uint16_t rawX, uint16_t rawY, const StickCalibration& calibration,
                          float deadzone) {
    float x = NormalizeAxis(rawX, calibration.x);
    float y = NormalizeAxis(rawY, calibration.y);
    const float magnitude = std::sqrt(x * x + y * y);
    if (magnitude <= deadzone || magnitude == 0.0f) {
        return {};
    }
    // Radial deadzone: restarts from zero at the edge, with no step, and saturates on the circle.
    const float scaled = std::min((magnitude - deadzone) / (1.0f - deadzone), 1.0f);
    return {x / magnitude * scaled, y / magnitude * scaled};
}

std::vector<uint8_t> BuildCommand(Bus bus, uint8_t command, uint8_t subcommand,
                                  std::span<const uint8_t> data) {
    std::vector<uint8_t> out{command,
                             0x91,
                             static_cast<uint8_t>(bus),
                             subcommand,
                             0x00,
                             static_cast<uint8_t>(data.size()),
                             0x00,
                             0x00};
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

bool IsReplyTo(std::span<const uint8_t> reply, uint8_t command, uint8_t subcommand) {
    return reply.size() >= 8 && reply[0] == command && reply[1] == 0x01 && reply[3] == subcommand;
}

std::vector<uint8_t> BuildFlashRead(Bus bus, uint32_t address) {
    const uint8_t data[8] = {0x40,
                             0x7E,
                             0x00,
                             0x00,
                             static_cast<uint8_t>(address),
                             static_cast<uint8_t>(address >> 8),
                             static_cast<uint8_t>(address >> 16),
                             static_cast<uint8_t>(address >> 24)};
    return BuildCommand(bus, 0x02, 0x04, data);
}

std::optional<std::array<uint8_t, 0x40>> ParseFlashReply(std::span<const uint8_t> reply,
                                                         uint32_t address) {
    if (!IsReplyTo(reply, 0x02, 0x04) || reply.size() < 0x50 || U32(reply, 12) != address) {
        return std::nullopt;
    }
    std::array<uint8_t, 0x40> block;
    std::copy_n(reply.begin() + 0x10, block.size(), block.begin());
    return block;
}

Command SelectReport(uint8_t id) {
    return {0x03, 0x0A, {id, 0x00, 0x00, 0x00}};
}

std::vector<Command> InitSequence(Bus bus) {
    // Features: buttons (01) + sticks (02) + sensors (04) + rumble (20).
    const std::vector<uint8_t> features{0x27, 0x00, 0x00, 0x00};
    std::vector<Command> sequence{
        {0x0C, 0x02, features},
        {0x0A, 0x08, {0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x35,
                      0x00, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
        {0x0C, 0x04, features},
        {0x01, 0x0C, {}},
        {0x01, 0x01, {}},
        {0x09, 0x07, {0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}}, // player 1 LED
    };
    if (bus == Bus::Usb) {
        // USB must select report 0x05 and turn streaming on. Over Bluetooth this is done
        // by subscribing to the matching characteristic.
        sequence.push_back(SelectReport(0x05));
        sequence.push_back({0x03, 0x0D, {0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}});
    }
    return sequence;
}

std::array<uint8_t, 33> BuildRumble(Bus bus, uint8_t sequence, uint8_t largeMotor,
                                    uint8_t smallMotor, float intensity) {
    // Same ceiling SDL uses to avoid straining the actuators.
    constexpr float kMaxAmplitude = 29000.0f;
    const float scale = std::clamp(intensity, 0.0f, 1.0f) * kMaxAmplitude / 255.0f;
    const auto low = static_cast<uint16_t>(std::lround(largeMotor * scale));
    const auto high = static_cast<uint16_t>(std::lround(smallMotor * scale));

    std::array<uint8_t, 33> out{};
    out[0] = bus == Bus::Usb ? 0x02 : 0x00;
    out[1] = static_cast<uint8_t>(0x50 | (sequence & 0x0F));
    for (size_t frame = 0; frame < 3; ++frame) {
        EncodeRumbleFrame(0x187, high, 0x112, low, &out[2 + frame * 5]);
    }
    std::copy_n(out.begin() + 1, 16, out.begin() + 17);
    return out;
}

std::optional<Advertisement> ParseAdvertisement(std::span<const uint8_t> d) {
    if (d.size() < 16) {
        return std::nullopt;
    }
    Advertisement ad;
    ad.vendor = U16(d, 3);
    ad.product = U16(d, 5);
    for (int i = 5; i >= 0; --i) {
        ad.host = (ad.host << 8) | d[10 + i];
    }
    return ad;
}

std::vector<uint8_t> PairingAddresses(uint64_t hostAddress) {
    std::vector<uint8_t> data{0x00, 0x02};
    for (int copy = 0; copy < 2; ++copy) {
        for (int i = 0; i < 6; ++i) {
            data.push_back(static_cast<uint8_t>(hostAddress >> (8 * i)));
        }
    }
    return data;
}

std::optional<Key> PairingResponse(const Key& hostKey, const Key& deviceKey,
                                   const Key& challenge) {
    Key ltk, input, output;
    for (size_t i = 0; i < ltk.size(); ++i) {
        ltk[15 - i] = hostKey[i] ^ deviceKey[i];
        input[15 - i] = challenge[i];
    }

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    ULONG written = 0;
    bool ok = BCRYPT_SUCCESS(
        BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0));
    ok = ok && BCRYPT_SUCCESS(BCryptSetProperty(
                   algorithm, BCRYPT_CHAINING_MODE,
                   reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_ECB)),
                   sizeof(BCRYPT_CHAIN_MODE_ECB), 0));
    ok = ok && BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(algorithm, &key, nullptr, 0, ltk.data(),
                                                         static_cast<ULONG>(ltk.size()), 0));
    ok = ok && BCRYPT_SUCCESS(BCryptEncrypt(key, input.data(), static_cast<ULONG>(input.size()),
                                            nullptr, nullptr, 0, output.data(),
                                            static_cast<ULONG>(output.size()), &written, 0));
    if (key) {
        BCryptDestroyKey(key);
    }
    if (algorithm) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    if (!ok || written != output.size()) {
        return std::nullopt;
    }
    return output;
}

} // namespace s2
