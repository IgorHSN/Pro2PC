// Liga tudo: conexão -> interpretação -> Xbox 360 / DSU, e a vibração no caminho inverso.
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
    int theme = 0; // ThemeMode; só a interface usa
    Vec3 gyroBias; // ajuste feito pelo usuário, somado ao de fábrica
};

Settings LoadSettings(const std::wstring& path);
bool SaveSettings(const std::wstring& path, const Settings& settings);

struct Snapshot {
    bool connected = false;
    Bus bus = Bus::Usb;
    std::wstring status;
    std::wstring note; // limitação da sessão atual, se houver
    std::wstring xboxStatus;
    std::wstring dsuStatus;
    bool xboxReady = false;
    bool dsuReady = false;
    int dsuClients = 0;
    float reportsPerSecond = 0;
    bool factoryCalibration = false;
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
    // Solta o controle e remove o Xbox virtual, sem fechar o app. Fica assim até Resume().
    void Pause();
    void Resume();
    bool IsPaused() const;
    // Vale na hora, exceto o tipo de conexão, que reinicia a sessão.
    void Apply(const Settings& settings);
    Snapshot GetSnapshot() const;

    void TestRumble();
    void StartGyroCalibration(); // exige o controle parado por 2 s
    // Quando devolve Done, bias traz o novo ajuste; o estado volta a Idle depois de lido.
    GyroCalibration PollGyroCalibration(Vec3& bias);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace s2
