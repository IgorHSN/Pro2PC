// Ferramenta de linha de comando para diagnóstico.
#include <windows.h>

#include <winrt/base.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cwchar>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "engine.h"
#include "link.h"
#include "vigem.h"

namespace {

std::atomic<bool> g_quit = false;

BOOL WINAPI OnConsoleEvent(DWORD) {
    g_quit = true;
    return TRUE;
}

void Print(const std::wstring& text) {
    std::puts(winrt::to_string(text).c_str());
    std::fflush(stdout);
}

int Probe() {
    winrt::init_apartment();
    Print(s2::DescribeUsb());
    Print(s2::DescribeBluetooth());
    s2::VirtualXboxPad pad;
    std::wstring error;
    const bool ok = pad.PlugIn([](uint8_t, uint8_t) {}, error);
    Print(ok ? L"ViGEmBus: controle virtual criado e removido com sucesso."
             : L"ViGEmBus: " + error);
    return ok ? 0 : 1;
}

int Run(const s2::Settings& settings, int seconds, bool pulse) {
    SetConsoleCtrlHandler(OnConsoleEvent, TRUE);
    s2::Engine engine;
    engine.Start(settings);
    const auto start = std::chrono::steady_clock::now();
    std::wstring lastStatus, lastNote;
    bool everConnected = false, pulsed = false;
    for (int tick = 0; !g_quit; ++tick) {
        if (seconds > 0 && std::chrono::steady_clock::now() - start > std::chrono::seconds(seconds)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const s2::Snapshot s = engine.GetSnapshot();
        everConnected = everConnected || s.connected;
        if (s.status != lastStatus) {
            lastStatus = s.status;
            Print(s.status);
        }
        if (s.note != lastNote) {
            lastNote = s.note;
            Print(s.note);
        }
        if (s.connected && pulse && !pulsed) {
            pulsed = true;
            engine.TestRumble();
        }
        if (s.connected && tick % 10 == 0) {
            wchar_t line[400];
            swprintf_s(line,
                       L"%5.0f Hz  bot=%08X  E(%+.2f %+.2f) D(%+.2f %+.2f)  acel(%+.2f %+.2f %+.2f)"
                       L"  giro(%+7.1f %+7.1f %+7.1f)  vib(%u %u)  dsu=%d  bat=%d/9 %umV  calib=%s  xbox=%s",
                       s.reportsPerSecond, s.pad.buttons, s.pad.left.x, s.pad.left.y,
                       s.pad.right.x, s.pad.right.y, s.pad.accelG.x, s.pad.accelG.y,
                       s.pad.accelG.z, s.pad.gyroDps.x, s.pad.gyroDps.y, s.pad.gyroDps.z,
                       s.largeMotor, s.smallMotor, s.dsuClients, s.pad.batteryLevel, s.pad.batteryMv,
                       s.factoryCalibration ? L"controle" : L"padrao",
                       s.xboxReady ? L"sim" : L"nao");
            Print(line);
        }
    }
    engine.Stop();
    return everConnected ? 0 : 2;
}

// Acompanha o usuário até cada botão, direção e eixo de giro aparecer ao menos uma vez.
int Check(const s2::Settings& settings, int seconds) {
    struct Item {
        const wchar_t* name;
        bool seen = false;
    };
    constexpr std::pair<const wchar_t*, uint32_t> kButtons[] = {
        {L"A", s2::BtnA},         {L"B", s2::BtnB},          {L"X", s2::BtnX},
        {L"Y", s2::BtnY},         {L"L", s2::BtnL},          {L"R", s2::BtnR},
        {L"ZL", s2::BtnZL},       {L"ZR", s2::BtnZR},        {L"-", s2::BtnMinus},
        {L"+", s2::BtnPlus},      {L"Home", s2::BtnHome},    {L"Captura", s2::BtnCapture},
        {L"C", s2::BtnC},         {L"GL", s2::BtnGL},        {L"GR", s2::BtnGR},
        {L"clique esq.", s2::BtnLStick}, {L"clique dir.", s2::BtnRStick},
        {L"cima", s2::BtnUp},     {L"baixo", s2::BtnDown},   {L"esquerda", s2::BtnLeft},
        {L"direita", s2::BtnRight}};
    std::vector<Item> items;
    for (const auto& b : kButtons) {
        items.push_back({b.first});
    }
    const size_t axes = items.size();
    for (const wchar_t* name : {L"analógico esq. →", L"analógico esq. ←", L"analógico esq. ↑",
                                L"analógico esq. ↓", L"analógico dir. →", L"analógico dir. ←",
                                L"analógico dir. ↑", L"analógico dir. ↓", L"giro: frente sobe",
                                L"giro: frente desce", L"giro: vira à direita",
                                L"giro: vira à esquerda", L"giro: inclina à direita",
                                L"giro: inclina à esquerda"}) {
        items.push_back({name});
    }

    SetConsoleCtrlHandler(OnConsoleEvent, TRUE);
    s2::Engine engine;
    engine.Start(settings);
    const auto start = std::chrono::steady_clock::now();
    size_t missing = items.size();
    int pulses = 0;
    std::wstring lastStatus;
    std::chrono::steady_clock::time_point connectedAt{};
    float lastRate = 0, lowRate = 0, highRate = 0;
    while (!g_quit && missing) {
        const auto elapsed = std::chrono::steady_clock::now() - start;
        if (elapsed > std::chrono::seconds(seconds)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const s2::Snapshot s = engine.GetSnapshot();
        if (s.status != lastStatus) {
            lastStatus = s.status;
            Print(L"--  " + s.status);
        }
        if (!s.connected) {
            connectedAt = {};
            continue;
        }
        const auto now = std::chrono::steady_clock::now();
        if (connectedAt == std::chrono::steady_clock::time_point{}) {
            connectedAt = now;
        }
        if (pulses < 3 && now - connectedAt > std::chrono::seconds(2 + pulses)) {
            ++pulses;
            engine.TestRumble();
        }
        if (s.reportsPerSecond > 0 && s.reportsPerSecond != lastRate) {
            lastRate = s.reportsPerSecond;
            lowRate = lowRate > 0 ? std::min(lowRate, lastRate) : lastRate;
            highRate = std::max(highRate, lastRate);
        }
        const s2::DsuMotion m = s2::ToDsuMotion(s.pad);
        const float values[] = {s.pad.left.x,  -s.pad.left.x,  s.pad.left.y,  -s.pad.left.y,
                                s.pad.right.x, -s.pad.right.x, s.pad.right.y, -s.pad.right.y};
        const float spins[] = {m.pitch, -m.pitch, m.yaw, -m.yaw, m.roll, -m.roll};
        for (size_t i = 0; i < items.size(); ++i) {
            const bool hit = i < axes       ? (s.pad.buttons & kButtons[i].second) != 0
                             : i < axes + 8 ? values[i - axes] > 0.98f
                                            : spins[i - axes - 8] > 90.0f;
            if (hit && !items[i].seen) {
                items[i].seen = true;
                --missing;
                Print(std::wstring(L"ok  ") + items[i].name);
            }
        }
    }
    engine.Stop();
    wchar_t rates[80];
    swprintf_s(rates, L"Leituras/s: de %.0f a %.0f", lowRate, highRate);
    Print(rates);
    std::wstring left;
    for (const Item& item : items) {
        if (!item.seen) {
            left += (left.empty() ? L"" : L", ") + std::wstring(item.name);
        }
    }
    Print(left.empty() ? L"COMPLETO: tudo respondeu." : L"FALTOU: " + left);
    return left.empty() ? 0 : 3;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    const std::wstring command = argc > 1 ? argv[1] : L"";
    if (command == L"probe") {
        return Probe();
    }
    if (command == L"run" || command == L"check") {
        s2::Settings settings;
        int seconds = 0;
        bool pulse = false;
        for (int i = 2; i < argc; ++i) {
            const std::wstring a = argv[i];
            if (a == L"--usb") {
                settings.connection = s2::Connection::Usb;
            } else if (a == L"--bluetooth") {
                settings.connection = s2::Connection::Bluetooth;
            } else if (a == L"--simulate") {
                settings.connection = s2::Connection::Simulated;
            } else if (a == L"--no-xbox") {
                settings.xboxEnabled = false;
            } else if (a == L"--rumble") {
                pulse = true;
            } else if (a == L"--port" && i + 1 < argc) {
                settings.dsuPort = static_cast<uint16_t>(_wtoi(argv[++i]));
            } else if (a == L"--log" && i + 1 < argc) {
                s2::SetLogFile(argv[++i]);
            } else if (a == L"--seconds" && i + 1 < argc) {
                seconds = _wtoi(argv[++i]);
            } else {
                Print(L"Opção desconhecida: " + a);
                return 64;
            }
        }
        return command == L"check" ? Check(settings, seconds > 0 ? seconds : 180)
                                   : Run(settings, seconds, pulse);
    }
    Print(L"Uso:\n"
          L"  pro2pc-cli probe                 mostra o que o Windows enxerga (não altera nada)\n"
          L"  pro2pc-cli run [opções]          conecta e mostra os dados ao vivo (Ctrl+C encerra)\n"
          L"  pro2pc-cli check [opções]        confere cada botão, direção e giro, um a um\n"
          L"      --usb | --bluetooth | --simulate   (padrão: automático)\n"
          L"      --no-xbox  --rumble  --port N  --seconds N  --log ARQUIVO");
    return 64;
}
