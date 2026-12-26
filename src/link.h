// Contract shared by the connections (USB, Bluetooth, simulated) and the engine.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <stop_token>
#include <string>

#include "protocol.h"

namespace s2 {

// Output channel of an active session. Valid between connected() and disconnected().
class Link {
public:
    virtual ~Link() = default;
    virtual Bus GetBus() const = 0;
    virtual bool WriteRumble(std::span<const uint8_t> report) = 0;
    // Session limitation the user should know about; empty when there is none.
    virtual std::wstring Note() const { return {}; }
};

struct SessionEvents {
    std::function<void(const std::wstring&)> status;
    std::function<void(Link&, const Calibration&)> connected;
    std::function<void(const InputReport&)> report;
    // A 0x09 report fetched only for the battery; its buttons are not to be used.
    std::function<void(const InputReport&)> battery;
    std::function<void()> disconnected; // always called before the Link is destroyed
};

// Report 0x05 does not carry the battery level, so 0x09 is requested once in a while.
constexpr std::chrono::seconds kBatteryInterval{30};

enum class SessionEnd { NotFound, Failed, Disconnected };

bool IsUsbControllerPresent();
SessionEnd RunUsbSession(std::stop_token stop, const SessionEvents& events);

struct BluetoothOptions {
    bool registerHost = false; // saves this PC to the controller (replaces an existing bond)
    std::function<bool()> keepScanning; // false stops the search
};
SessionEnd RunBluetoothSession(std::stop_token stop, const SessionEvents& events,
                               const BluetoothOptions& options);

// Generates synthetic reports through the same path as real ones, to test without the controller.
SessionEnd RunSimulatedSession(std::stop_token stop, const SessionEvents& events);

// Text diagnostic of what Windows sees. Changes nothing.
std::wstring DescribeUsb();
std::wstring DescribeBluetooth();

void Log(const std::wstring& line);
void SetLogFile(const std::wstring& path);
std::wstring ErrorText(unsigned long code);

} // namespace s2
