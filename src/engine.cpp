#include "engine.h"

#include <winrt/base.h>

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>

#include "dsu_server.h"
#include "link.h"
#include "vigem.h"

namespace s2 {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

std::mutex g_logMutex;
std::wstring g_logPath;

// Repete a vibração enquanto estiver ativa: o controle para sozinho sem quadros novos.
class RumbleSender {
public:
    void Start(Link& link) {
        Stop();
        {
            std::lock_guard lock(mutex_);
            large_ = small_ = 0;
            changed_ = false;
        }
        thread_ = std::jthread([this, &link](std::stop_token stop) { Run(stop, link); });
    }

    void Stop() {
        if (thread_.joinable()) {
            thread_.request_stop();
            thread_.join();
        }
    }

    void Set(uint8_t large, uint8_t small, float intensity) {
        std::lock_guard lock(mutex_);
        changed_ = changed_ || large != large_ || small != small_;
        large_ = large;
        small_ = small;
        intensity_ = intensity;
        wake_.notify_all();
    }

    void Pulse(float intensity) {
        std::lock_guard lock(mutex_);
        pulseUntil_ = Clock::now() + 400ms;
        intensity_ = intensity;
        changed_ = true;
        wake_.notify_all();
    }

private:
    void Run(std::stop_token stop, Link& link) {
        const auto interval = link.GetBus() == Bus::Usb ? 12ms : 15ms;
        uint8_t sequence = 0;
        bool running = false;
        std::unique_lock lock(mutex_);
        while (!stop.stop_requested()) {
            const bool pulse = Clock::now() < pulseUntil_;
            const uint8_t large = pulse ? 200 : large_;
            const uint8_t small = pulse ? 200 : small_;
            const bool active = large || small;
            if (!active && !running && !changed_) {
                wake_.wait(lock, stop, [&] { return changed_; });
                continue;
            }
            changed_ = false;
            running = active;
            const auto packet = BuildRumble(link.GetBus(), sequence++, large, small, intensity_);
            lock.unlock();
            link.WriteRumble(packet);
            std::this_thread::sleep_for(interval);
            lock.lock();
        }
        lock.unlock();
        if (running) {
            link.WriteRumble(BuildRumble(link.GetBus(), sequence, 0, 0, 0));
        }
    }

    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::jthread thread_;
    uint8_t large_ = 0, small_ = 0;
    float intensity_ = 0;
    bool changed_ = false;
    Clock::time_point pulseUntil_{};
};

struct GyroAverage {
    GyroCalibration state = GyroCalibration::Idle;
    Clock::time_point start;
    int count = 0;
    double sum[3] = {};
    float low[3] = {}, high[3] = {};
    Vec3 result;

    void Add(const Vec3& v) {
        const float values[3] = {v.x, v.y, v.z};
        for (int i = 0; i < 3; ++i) {
            low[i] = count ? std::min(low[i], values[i]) : values[i];
            high[i] = count ? std::max(high[i], values[i]) : values[i];
            sum[i] += values[i];
        }
        ++count;
        if (Clock::now() - start < 2s) {
            return;
        }
        bool still = count >= 20;
        for (int i = 0; i < 3; ++i) {
            // Parado, o ruído fica bem abaixo disso; um desvio enorme também é suspeito.
            still = still && high[i] - low[i] < 6.0f && std::fabs(sum[i] / count) < 20.0;
        }
        if (still) {
            result = {static_cast<float>(sum[0] / count), static_cast<float>(sum[1] / count),
                      static_cast<float>(sum[2] / count)};
        }
        state = still ? GyroCalibration::Done : GyroCalibration::Moved;
    }
};

} // namespace

void SetLogFile(const std::wstring& path) {
    std::lock_guard lock(g_logMutex);
    g_logPath = path;
    DeleteFileW(path.c_str()); // um registro por execução
}

void Log(const std::wstring& line) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t stamp[32];
    swprintf_s(stamp, L"%02u:%02u:%02u.%03u  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    const std::string text = winrt::to_string(stamp + line + L"\n");
    std::lock_guard lock(g_logMutex);
    if (!g_logPath.empty()) {
        std::ofstream(g_logPath, std::ios::app | std::ios::binary) << text;
    }
}

std::wstring ErrorText(unsigned long code) {
    wchar_t buffer[256] = {};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                   buffer, 256, nullptr);
    std::wstring text = buffer;
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' ')) {
        text.pop_back();
    }
    return text + L" (" + std::to_wstring(code) + L")";
}

struct Engine::Impl {
    mutable std::mutex mutex; // protege settings, snapshot, calibration e gyro
    Settings settings;
    Snapshot snapshot;
    Calibration calibration;
    bool needsCenter = false;
    GyroAverage gyro;
    Clock::time_point rateStart;
    int rateCount = 0;

    // Só a thread da sessão conecta e desconecta; submit também acontece por ela ou pelos
    // callbacks do Bluetooth, que terminam antes de disconnected().
    VirtualXboxPad xbox;
    bool xboxPlugged = false;
    XboxReport lastXbox;
    DsuServer dsu;
    RumbleSender rumble;
    std::jthread thread;
    bool paused = false; // usado só pela thread da interface

    void StartSession() {
        paused = false;
        thread = std::jthread([this](std::stop_token stop) { Run(stop); });
    }

    void StopSession() {
        if (thread.joinable()) {
            thread.request_stop();
            thread.join();
        }
    }

    Settings CurrentSettings() const {
        std::lock_guard lock(mutex);
        return settings;
    }

    void SetStatus(const std::wstring& text) {
        std::lock_guard lock(mutex);
        if (snapshot.status != text) {
            snapshot.status = text;
            Log(text);
        }
    }

    void SetRumble(uint8_t large, uint8_t small) {
        float intensity;
        {
            std::lock_guard lock(mutex);
            snapshot.largeMotor = large;
            snapshot.smallMotor = small;
            intensity = settings.rumble;
        }
        rumble.Set(large, small, intensity);
    }

    void UpdateXbox(bool wanted) {
        if (wanted == xboxPlugged) {
            return;
        }
        std::wstring status;
        if (wanted) {
            std::wstring error;
            xboxPlugged = xbox.PlugIn(
                [this](uint8_t large, uint8_t small) { SetRumble(large, small); }, error);
            lastXbox = {};
            status = xboxPlugged ? L"Ativo" : error;
        } else {
            xbox.Unplug();
            xboxPlugged = false;
            SetRumble(0, 0);
        }
        if (!status.empty()) {
            Log(L"Xbox 360 virtual: " + status);
        }
        std::lock_guard lock(mutex);
        snapshot.xboxReady = xboxPlugged;
        snapshot.xboxStatus = status;
    }

    void StartDsu() {
        const Settings s = CurrentSettings();
        std::wstring status = L"Desligado";
        bool ready = false;
        dsu.Stop();
        if (s.dsuEnabled) {
            std::wstring error;
            ready = dsu.Start(s.dsuPort, error);
            status = ready ? L"127.0.0.1:" + std::to_wstring(s.dsuPort) : L"Indisponível: " + error;
            Log(L"DSU: " + status);
        }
        std::lock_guard lock(mutex);
        snapshot.dsuReady = ready;
        snapshot.dsuStatus = status;
    }

    void OnConnected(Link& link, const Calibration& c) {
        rumble.Start(link);
        dsu.SetPad({true, link.GetBus() == Bus::Bluetooth});
        {
            std::lock_guard lock(mutex);
            calibration = c;
            needsCenter = !c.sticksFromDevice;
            snapshot.connected = true;
            snapshot.note = link.Note();
            snapshot.bus = link.GetBus();
            snapshot.factoryCalibration = c.sticksFromDevice;
            snapshot.reportsPerSecond = 0;
            rateStart = Clock::now();
            rateCount = 0;
        }
        SetStatus(link.GetBus() == Bus::Usb ? L"Conectado por USB" : L"Conectado por Bluetooth");
        Log(c.sticksFromDevice ? L"Calibração dos analógicos lida do controle."
                               : L"Calibração do controle indisponível; usando valores padrão.");
        UpdateXbox(CurrentSettings().xboxEnabled);
    }

    void OnReport(const InputReport& report) {
        Gamepad pad;
        MappingOptions mapping;
        {
            std::lock_guard lock(mutex);
            mapping = settings.mapping;
            if (needsCenter) {
                needsCenter = false;
                CenterSticks(calibration, report);
            }
            pad = ToGamepad(report, calibration, mapping.deadzone, settings.gyroBias);
            snapshot.pad = pad;
            if (gyro.state == GyroCalibration::Running && pad.hasMotion) {
                // Mede só o que a calibração de fábrica não cobre.
                gyro.Add({pad.gyroDps.x + settings.gyroBias.x, pad.gyroDps.y + settings.gyroBias.y,
                          pad.gyroDps.z + settings.gyroBias.z});
            }
            ++rateCount;
            const std::chrono::duration<float> elapsed = Clock::now() - rateStart;
            if (elapsed.count() >= 1.0f) {
                snapshot.reportsPerSecond = rateCount / elapsed.count();
                rateStart = Clock::now();
                rateCount = 0;
            }
        }
        if (xboxPlugged) {
            const XboxReport x = ToXbox(pad, mapping);
            if (x != lastXbox && xbox.Submit(x)) {
                lastXbox = x;
            }
        }
        dsu.Publish(pad);
    }

    void OnDisconnected() {
        rumble.Stop();
        UpdateXbox(false);
        dsu.SetPad({});
        {
            std::lock_guard lock(mutex);
            snapshot.connected = false;
            snapshot.note.clear();
            snapshot.pad = {};
            snapshot.reportsPerSecond = 0;
            snapshot.largeMotor = snapshot.smallMotor = 0;
            if (gyro.state == GyroCalibration::Running) {
                gyro.state = GyroCalibration::Moved;
            }
        }
        SetStatus(L"Controle desconectado");
    }

    void Run(std::stop_token stop) {
        winrt::init_apartment();
        const SessionEvents events{
            [this](const std::wstring& text) { SetStatus(text); },
            [this](Link& link, const Calibration& c) { OnConnected(link, c); },
            [this](const InputReport& report) { OnReport(report); },
            [this] { OnDisconnected(); },
        };
        while (!stop.stop_requested()) {
            const Settings s = CurrentSettings();
            SessionEnd end = SessionEnd::NotFound;
            if (s.connection == Connection::Simulated) {
                end = RunSimulatedSession(stop, events);
            } else if (s.connection == Connection::Usb ||
                       (s.connection == Connection::Automatic && IsUsbControllerPresent())) {
                end = RunUsbSession(stop, events);
                if (end == SessionEnd::NotFound) {
                    SetStatus(L"Conecte o controle com um cabo USB-C de dados.");
                }
            } else {
                BluetoothOptions options;
                options.registerHost = s.registerHost;
                auto nextCheck = Clock::now();
                options.keepScanning = [&, automatic = s.connection == Connection::Automatic] {
                    if (!automatic || Clock::now() < nextCheck) {
                        return true;
                    }
                    nextCheck = Clock::now() + 1s;
                    return !IsUsbControllerPresent();
                };
                end = RunBluetoothSession(stop, events, options);
            }
            // Dá tempo de ler a mensagem e de o Windows remontar o dispositivo.
            const auto pause = end == SessionEnd::Failed ? 3000ms : 500ms;
            std::mutex m;
            std::unique_lock lock(m);
            std::condition_variable_any().wait_for(lock, stop, pause, [] { return false; });
        }
    }
};

Engine::Engine() : impl_(std::make_unique<Impl>()) {}

Engine::~Engine() {
    Stop();
}

void Engine::Start(const Settings& settings) {
    Stop();
    {
        std::lock_guard lock(impl_->mutex);
        impl_->settings = settings;
    }
    impl_->StartDsu();
    impl_->StartSession();
}

void Engine::Stop() {
    impl_->StopSession();
    impl_->dsu.Stop();
}

void Engine::Pause() {
    impl_->StopSession();
    impl_->paused = true;
    impl_->SetStatus(L"Desconectado. Clique em Conectar para usar o controle.");
}

void Engine::Resume() {
    if (impl_->paused) {
        impl_->StartSession();
    }
}

bool Engine::IsPaused() const {
    return impl_->paused;
}

void Engine::Apply(const Settings& settings) {
    const Settings old = impl_->CurrentSettings();
    const bool restart = old.connection != settings.connection ||
                         old.xboxEnabled != settings.xboxEnabled ||
                         old.registerHost != settings.registerHost;
    if (restart && !impl_->paused) { // pausado, as opções novas valem ao reconectar
        Start(settings);
        return;
    }
    {
        std::lock_guard lock(impl_->mutex);
        impl_->settings = settings;
    }
    if (old.dsuEnabled != settings.dsuEnabled || old.dsuPort != settings.dsuPort) {
        impl_->StartDsu();
    }
}

Snapshot Engine::GetSnapshot() const {
    const int clients = impl_->dsu.ClientCount();
    std::lock_guard lock(impl_->mutex);
    Snapshot copy = impl_->snapshot;
    copy.dsuClients = clients;
    return copy;
}

void Engine::TestRumble() {
    impl_->rumble.Pulse(impl_->CurrentSettings().rumble);
}

void Engine::StartGyroCalibration() {
    std::lock_guard lock(impl_->mutex);
    impl_->gyro = {};
    impl_->gyro.start = Clock::now();
    impl_->gyro.state = impl_->snapshot.connected && impl_->snapshot.pad.hasMotion
                            ? GyroCalibration::Running
                            : GyroCalibration::Moved;
}

GyroCalibration Engine::PollGyroCalibration(Vec3& bias) {
    std::lock_guard lock(impl_->mutex);
    const GyroCalibration state = impl_->gyro.state;
    if (state == GyroCalibration::Done) {
        bias = impl_->gyro.result;
    }
    if (state != GyroCalibration::Running) {
        impl_->gyro.state = GyroCalibration::Idle;
    }
    return state;
}

// Configurações em um .ini ao lado do executável: fácil de copiar, editar ou apagar.

namespace {
constexpr wchar_t kSection[] = L"Pro2PC";
}

Settings LoadSettings(const std::wstring& path) {
    const auto number = [&](const wchar_t* key, int fallback, int low, int high) {
        const int v = static_cast<int>(
            GetPrivateProfileIntW(kSection, key, fallback, path.c_str()));
        return v < low || v > high ? fallback : v;
    };
    const int targets = static_cast<int>(ExtraButtonTargets().size()) - 1;
    Settings s;
    s.connection = static_cast<Connection>(number(L"Conexao", 0, 0, 2));
    s.mapping.deadzone = number(L"ZonaMorta", 5, 0, 30) / 100.0f;
    s.mapping.matchLetters = number(L"UsarLetras", 0, 0, 1) != 0;
    s.mapping.gl = number(L"GL", 0, 0, targets);
    s.mapping.gr = number(L"GR", 0, 0, targets);
    s.mapping.c = number(L"C", 0, 0, targets);
    s.mapping.capture = number(L"Captura", 0, 0, targets);
    s.rumble = number(L"Vibracao", 80, 0, 100) / 100.0f;
    s.xboxEnabled = number(L"Xbox360", 1, 0, 1) != 0;
    s.dsuEnabled = number(L"DSU", 1, 0, 1) != 0;
    s.dsuPort = static_cast<uint16_t>(number(L"PortaDSU", 26760, 1024, 65535));
    s.registerHost = number(L"RegistrarPC", 0, 0, 1) != 0;
    s.theme = number(L"Tema", 0, 0, 2);
    // Milésimos de grau por segundo.
    s.gyroBias = {number(L"GiroX", 0, -20000, 20000) / 1000.0f,
                  number(L"GiroY", 0, -20000, 20000) / 1000.0f,
                  number(L"GiroZ", 0, -20000, 20000) / 1000.0f};
    return s;
}

bool SaveSettings(const std::wstring& path, const Settings& s) {
    const auto write = [&](const wchar_t* key, long value) {
        return WritePrivateProfileStringW(kSection, key, std::to_wstring(value).c_str(),
                                          path.c_str()) != 0;
    };
    bool ok = write(L"Conexao", static_cast<long>(s.connection));
    ok &= write(L"ZonaMorta", std::lround(s.mapping.deadzone * 100));
    ok &= write(L"UsarLetras", s.mapping.matchLetters);
    ok &= write(L"GL", s.mapping.gl);
    ok &= write(L"GR", s.mapping.gr);
    ok &= write(L"C", s.mapping.c);
    ok &= write(L"Captura", s.mapping.capture);
    ok &= write(L"Vibracao", std::lround(s.rumble * 100));
    ok &= write(L"Xbox360", s.xboxEnabled);
    ok &= write(L"DSU", s.dsuEnabled);
    ok &= write(L"PortaDSU", s.dsuPort);
    ok &= write(L"RegistrarPC", s.registerHost);
    ok &= write(L"Tema", s.theme);
    ok &= write(L"GiroX", std::lround(s.gyroBias.x * 1000));
    ok &= write(L"GiroY", std::lround(s.gyroBias.y * 1000));
    ok &= write(L"GiroZ", std::lround(s.gyroBias.z * 1000));
    return ok;
}

} // namespace s2
