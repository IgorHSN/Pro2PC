// Ties everything together: connection -> parsing -> Xbox 360 / DSU, and rumble the other way.
#pragma once

#include <atomic>
#include <memory>
#include <string>

#include "mapping.h"
#include "protocol.h"

namespace s2 {

enum class Connection { Automatic, Usb, Bluetooth, Simulated };

struct Settings {
    Connection connection = Connection::Automatic;
    MappingOptions mapping;
    float rumble = 0.8f; // 0..1
    bool xboxEnabled = true;
    bool dsuEnabled = true;
    uint16_t dsuPort = 26760;
    bool registerHost = false;
    int theme = 0; // ThemeMode; only the UI uses it
    Vec3 gyroBias; // the user's adjustment, added to the factory one
};

Settings LoadSettings(const std::wstring& path);
bool SaveSettings(const std::wstring& path, const Settings& settings);

struct Snapshot {
    bool connected = false;
    Bus bus = Bus::Usb;
    std::wstring status;
    std::wstring note; // limitation of the current session, if any
    std::wstring xboxStatus;
    std::wstring dsuStatus;
    bool xboxReady = false;
    bool dsuReady = false;
    int dsuClients = 0;
    float reportsPerSecond = 0;
    bool factoryCalibration = false;
    int batteryPercent = -1; // in steps of 10; -1 while unknown
    bool charging = false;
    Gamepad pad;
    uint8_t largeMotor = 0, smallMotor = 0;
};

enum class GyroCalibration { Idle, Running, Done, Moved };

class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    void Start(const Settings& settings);
    void Stop();
    // Releases the controller and removes the virtual pad, app still open, until Resume().
    void Pause();
    void Resume();
    bool IsPaused() const;
    // Takes effect immediately, except the connection type, which restarts the session.
    void Apply(const Settings& settings);
    Snapshot GetSnapshot() const;

    void TestRumble();
    void StartGyroCalibration(); // the controller must stay still for 2 s
    // When it returns Done, bias holds the new adjustment; the state goes back to Idle once read.
    GyroCalibration PollGyroCalibration(Vec3& bias);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace s2
