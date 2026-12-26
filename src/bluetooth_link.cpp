// Wireless connection. The controller uses its own GATT service, not HID, and rejects the standard
// Windows pairing, so everything is done here, without going through Settings.
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <windows.h>

#include <bcrypt.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <vector>

#include "link.h"

namespace s2 {
namespace {

using namespace std::chrono_literals;
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::Advertisement;
using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
using winrt::Windows::Storage::Streams::Buffer;
using winrt::Windows::Storage::Streams::IBuffer;
using Clock = std::chrono::steady_clock;

constexpr winrt::guid kService{0xab7de9be, 0x89fe, 0x49ad, {0x82, 0x8f, 0x11, 0x8f, 0x09, 0xdf, 0x7f, 0xd0}};
constexpr winrt::guid kInput05{0xab7de9be, 0x89fe, 0x49ad, {0x82, 0x8f, 0x11, 0x8f, 0x09, 0xdf, 0x7f, 0xd2}};
constexpr winrt::guid kInput09{0x7492866c, 0xec3e, 0x4619, {0x82, 0x58, 0x32, 0x75, 0x5f, 0xfc, 0xc0, 0xf8}};
constexpr winrt::guid kRumble{0xcc483f51, 0x9258, 0x427d, {0xa9, 0x39, 0x63, 0x0c, 0x31, 0xf7, 0x2b, 0x05}};
constexpr winrt::guid kCommand{0x649d4ac9, 0x8eb7, 0x4e6c, {0xaf, 0x44, 0x1e, 0xa5, 0x4f, 0xe5, 0xf0, 0x05}};
constexpr winrt::guid kReply{0xc765a961, 0xd9d8, 0x4d36, {0xa2, 0x0a, 0x53, 0x15, 0xb1, 0x11, 0x83, 0x6a}};

std::vector<uint8_t> ToBytes(const IBuffer& buffer) {
    return {buffer.data(), buffer.data() + buffer.Length()};
}

IBuffer ToBuffer(std::span<const uint8_t> bytes) {
    Buffer buffer(static_cast<uint32_t>(bytes.size()));
    buffer.Length(static_cast<uint32_t>(bytes.size()));
    std::copy(bytes.begin(), bytes.end(), buffer.data());
    return buffer;
}

// Waits for a WinRT operation with a timeout and cancellation. Throws hresult_error.
template <typename Operation>
auto Await(const Operation& operation, std::chrono::milliseconds timeout, std::stop_token stop) {
    auto done = std::make_shared<winrt::handle>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    operation.Completed([done](auto&&, auto&&) { SetEvent(done->get()); });
    const auto deadline = Clock::now() + timeout;
    while (WaitForSingleObject(done->get(), 50) != WAIT_OBJECT_0) {
        if (stop.stop_requested() || Clock::now() > deadline) {
            operation.Cancel();
            throw winrt::hresult_error(stop.stop_requested() ? E_ABORT
                                                             : HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        }
    }
    return operation.GetResults();
}

struct Candidate {
    uint64_t address = 0;
    BluetoothAddressType type{};
    bool pairingMode = false;
};

struct ScanState {
    std::mutex mutex;
    std::condition_variable changed;
    std::optional<Candidate> found;
    bool callingOtherHost = false;
    bool stopped = false;
};

// Shared with the WinRT callbacks, which may still fire during shutdown.
struct SessionState {
    std::mutex reportMutex;
    bool alive = true;
    Clock::time_point lastReport = Clock::now();

    std::mutex replyMutex;
    std::condition_variable replyReady;
    std::vector<uint8_t> reply;
    std::optional<InputReport> battery;

    std::atomic<bool> disconnected = false;
};

class BluetoothLink : public Link {
public:
    BluetoothLink(GattCharacteristic characteristic, std::stop_token stop)
        : characteristic_(std::move(characteristic)), stop_(std::move(stop)) {}

    Bus GetBus() const override { return Bus::Bluetooth; }

    bool WriteRumble(std::span<const uint8_t> report) override {
        try {
            return Await(characteristic_.WriteValueAsync(ToBuffer(report),
                                                         GattWriteOption::WriteWithoutResponse),
                         500ms, {}) == GattCommunicationStatus::Success;
        } catch (const winrt::hresult_error&) {
            return false;
        }
    }

private:
    GattCharacteristic characteristic_;
    std::stop_token stop_;
};

class Session {
public:
    Session(std::stop_token stop, const SessionEvents& events) : stop_(stop), events_(events) {}

    ~Session() { Close(); }

    void Open(const Candidate& candidate, bool registerHost, uint64_t hostAddress) {
        device_ = Await(BluetoothLEDevice::FromBluetoothAddressAsync(candidate.address,
                                                                     candidate.type),
                        10s, stop_);
        if (!device_) {
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED));
        }
        statusToken_ = device_.ConnectionStatusChanged(
            [state = state_](const BluetoothLEDevice& device, auto&&) {
                if (device.ConnectionStatus() == BluetoothConnectionStatus::Disconnected) {
                    state->disconnected = true;
                }
            });
        gatt_ = Await(GattSession::FromDeviceIdAsync(device_.BluetoothDeviceId()), 10s, stop_);
        gatt_.MaintainConnection(true);

        FindCharacteristics();
        RequestFastConnection();

        replyToken_ = Subscribe(reply_, [state = state_](std::vector<uint8_t> bytes) {
            std::lock_guard lock(state->replyMutex);
            state->reply = std::move(bytes);
            state->replyReady.notify_all();
        });

        if (candidate.pairingMode && registerHost && hostAddress != 0) {
            RegisterHost(hostAddress);
        }

        Calibration calibration;
        for (uint32_t address : {kFlashGyro, kFlashLeftStick, kFlashRightStick,
                                 kFlashUserLeftStick, kFlashUserRightStick}) {
            const auto block =
                ParseFlashReply(Exchange(BuildFlashRead(Bus::Bluetooth, address)), address);
            if (block) {
                ApplyCalibrationBlock(calibration, address, *block);
            } else {
                Log(L"Bluetooth: no reply while reading the calibration.");
            }
        }
        for (const Command& c : InitSequence(Bus::Bluetooth)) {
            if (Exchange(BuildCommand(Bus::Bluetooth, c.command, c.subcommand, c.data)).empty()) {
                wchar_t line[80];
                swprintf_s(line, L"Bluetooth: no reply to command %02X/%02X.", c.command,
                           c.subcommand);
                Log(line);
            }
        }

        link_ = std::make_unique<BluetoothLink>(rumble_, stop_);
        events_.connected(*link_, calibration);
        connected_ = true;
        inputToken_ = Subscribe(input_, [state = state_, this](std::vector<uint8_t> bytes) {
            std::lock_guard lock(state->reportMutex);
            const auto report = ParseInput05(bytes);
            if (report && state->alive) { // after Close(), "this" may no longer exist
                state->lastReport = Clock::now();
                events_.report(*report);
            }
        });
    }

    void WaitUntilEnd() {
        auto nextBattery = Clock::now();
        while (!stop_.stop_requested() && !state_->disconnected) {
            if (Clock::now() >= nextBattery) {
                ReadBattery();
                nextBattery = Clock::now() + kBatteryInterval;
            }
            std::this_thread::sleep_for(50ms);
            std::lock_guard lock(state_->reportMutex);
            if (Clock::now() - state_->lastReport > 5s) {
                Log(L"Bluetooth: no data for 5 s; ending the session.");
                break;
            }
        }
    }

    bool WasConnected() const { return connected_; }

private:
    void FindCharacteristics() {
        GattDeviceService service{nullptr};
        GattCommunicationStatus status{};
        for (int attempt = 0; attempt < 3 && !service; ++attempt) {
            const auto result = Await(
                device_.GetGattServicesForUuidAsync(kService, BluetoothCacheMode::Uncached), 15s,
                stop_);
            status = result.Status();
            if (status == GattCommunicationStatus::Success && result.Services().Size() > 0) {
                service = result.Services().GetAt(0);
            } else {
                std::this_thread::sleep_for(300ms);
            }
        }
        if (!service) {
            Log(L"Bluetooth: controller service not found, status " +
                std::to_wstring(static_cast<int>(status)));
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED));
        }
        service_ = service;
        const auto list =
            Await(service.GetCharacteristicsAsync(BluetoothCacheMode::Uncached), 10s, stop_);
        for (const GattCharacteristic& c : list.Characteristics()) {
            const winrt::guid id = c.Uuid();
            if (id == kInput05) {
                input_ = c;
            } else if (id == kInput09) {
                battery_ = c;
            } else if (id == kRumble) {
                rumble_ = c;
            } else if (id == kCommand) {
                command_ = c;
            } else if (id == kReply) {
                reply_ = c;
            }
        }
        if (!input_ || !rumble_ || !command_ || !reply_) {
            Log(L"Bluetooth: expected characteristics are missing on the controller.");
            throw winrt::hresult_error(E_NOINTERFACE);
        }
    }

    void RequestFastConnection() {
        // Windows 11 only. Without it, the default interval makes input visibly laggy.
        if (!winrt::Windows::Foundation::Metadata::ApiInformation::IsMethodPresent(
                L"Windows.Devices.Bluetooth.BluetoothLEDevice",
                L"RequestPreferredConnectionParameters")) {
            Log(L"Bluetooth: this Windows version cannot request low latency.");
            return;
        }
        // The request lasts as long as the returned object exists.
        parameters_ = device_.RequestPreferredConnectionParameters(
            BluetoothLEPreferredConnectionParameters::ThroughputOptimized());
    }

    template <typename Handler>
    winrt::event_token Subscribe(const GattCharacteristic& characteristic, Handler handler) {
        const auto token = characteristic.ValueChanged(
            [handler](auto&&, const GattValueChangedEventArgs& args) mutable {
                handler(ToBytes(args.CharacteristicValue()));
            });
        const auto status =
            Await(characteristic.WriteClientCharacteristicConfigurationDescriptorAsync(
                      GattClientCharacteristicConfigurationDescriptorValue::Notify),
                  5s, stop_);
        if (status != GattCommunicationStatus::Success) {
            characteristic.ValueChanged(token);
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED));
        }
        return token;
    }

    std::vector<uint8_t> Exchange(const std::vector<uint8_t>& request) {
        {
            std::lock_guard lock(state_->replyMutex);
            state_->reply.clear();
        }
        Await(command_.WriteValueAsync(ToBuffer(request), GattWriteOption::WriteWithoutResponse),
              2s, stop_);
        std::unique_lock lock(state_->replyMutex);
        const bool ok = state_->replyReady.wait_for(lock, 1s, [&] {
            return IsReplyTo(state_->reply, request[0], request[3]);
        });
        return ok ? state_->reply : std::vector<uint8_t>{};
    }

    // Listens to report 0x09 just long enough to get the battery level. Never ends the session: the
    // controller works fine without it.
    void ReadBattery() {
        if (!battery_) {
            return;
        }
        std::optional<InputReport> report;
        winrt::event_token token{};
        try {
            {
                std::lock_guard lock(state_->replyMutex);
                state_->battery.reset();
            }
            token = Subscribe(battery_, [state = state_](std::vector<uint8_t> bytes) {
                std::lock_guard lock(state->replyMutex);
                state->battery = ParseInput09(bytes);
                state->replyReady.notify_all();
            });
            {
                std::unique_lock lock(state_->replyMutex);
                state_->replyReady.wait_for(lock, 1s, [&] { return state_->battery.has_value(); });
                report = state_->battery;
            }
            battery_.ValueChanged(token);
            Await(battery_.WriteClientCharacteristicConfigurationDescriptorAsync(
                      GattClientCharacteristicConfigurationDescriptorValue::None),
                  2s, stop_);
        } catch (const winrt::hresult_error& e) {
            if (!stop_.stop_requested() && !state_->disconnected) {
                Log(L"Bluetooth: error while reading the battery: " + std::wstring(e.message()));
            }
        }
        if (report) {
            batteryFailures_ = 0;
            events_.battery(*report);
        } else if (++batteryFailures_ == 3) {
            Log(L"Bluetooth: the controller does not tell the battery level; no longer asking.");
            battery_ = nullptr;
        }
    }

    void RegisterHost(uint64_t hostAddress) {
        const auto randomKey = [] {
            Key key{};
            if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, key.data(),
                                                static_cast<ULONG>(key.size()),
                                                BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
                throw winrt::hresult_error(E_FAIL);
            }
            return key;
        };
        const auto sendKey = [&](uint8_t subcommand, const Key& key) -> std::optional<Key> {
            std::vector<uint8_t> data{0x00};
            data.insert(data.end(), key.begin(), key.end());
            const auto reply = Exchange(BuildCommand(Bus::Bluetooth, 0x15, subcommand, data));
            if (reply.size() < 25) {
                return std::nullopt;
            }
            Key out;
            std::copy_n(reply.begin() + 9, out.size(), out.begin());
            return out;
        };

        events_.status(L"Saving this PC to the controller…");
        const Key hostKey = randomKey();
        const Key challenge = randomKey();
        const bool addressed =
            !Exchange(BuildCommand(Bus::Bluetooth, 0x15, 0x01, PairingAddresses(hostAddress)))
                 .empty();
        const auto deviceKey = addressed ? sendKey(0x04, hostKey) : std::nullopt;
        const auto answer = deviceKey ? sendKey(0x02, challenge) : std::nullopt;
        const auto expected =
            deviceKey ? PairingResponse(hostKey, *deviceKey, challenge) : std::nullopt;
        if (!answer || !expected || *answer != *expected) {
            // Without the final command nothing is saved: the previous bond still holds.
            Log(L"Bluetooth: registration not confirmed; nothing was saved to the controller.");
            return;
        }
        const uint8_t finish[1] = {0x00};
        const bool saved = !Exchange(BuildCommand(Bus::Bluetooth, 0x15, 0x03, finish)).empty();
        Log(saved ? L"Bluetooth: this PC was saved to the controller."
                  : L"Bluetooth: the controller did not confirm saving the registration.");
    }

    void Close() {
        {
            std::lock_guard lock(state_->reportMutex);
            state_->alive = false;
        }
        if (connected_) {
            events_.disconnected();
        }
        link_.reset();
        try {
            if (input_ && inputToken_) {
                input_.ValueChanged(inputToken_);
            }
            if (reply_ && replyToken_) {
                reply_.ValueChanged(replyToken_);
            }
            if (parameters_) {
                parameters_.Close();
            }
            // Windows only drops the link once the service, session and device are all closed.
            if (service_) {
                service_.Close();
            }
            if (gatt_) {
                gatt_.Close();
            }
            if (device_) {
                device_.ConnectionStatusChanged(statusToken_);
                device_.Close();
            }
        } catch (const winrt::hresult_error& e) {
            Log(L"Bluetooth: error while closing: " + std::wstring(e.message()));
        }
    }

    std::stop_token stop_;
    const SessionEvents& events_;
    std::shared_ptr<SessionState> state_ = std::make_shared<SessionState>();
    BluetoothLEDevice device_{nullptr};
    GattSession gatt_{nullptr};
    GattDeviceService service_{nullptr};
    GattCharacteristic input_{nullptr}, rumble_{nullptr}, command_{nullptr}, reply_{nullptr};
    GattCharacteristic battery_{nullptr}; // optional
    int batteryFailures_ = 0;
    BluetoothLEPreferredConnectionParametersRequest parameters_{nullptr};
    winrt::event_token statusToken_{}, inputToken_{}, replyToken_{};
    std::unique_ptr<BluetoothLink> link_;
    bool connected_ = false;
};

std::optional<Candidate> Scan(std::stop_token stop, const SessionEvents& events,
                              const BluetoothOptions& options, uint64_t hostAddress) {
    auto state = std::make_shared<ScanState>();
    BluetoothLEAdvertisementWatcher watcher;
    watcher.ScanningMode(BluetoothLEScanningMode::Active);
    watcher.Received([state, hostAddress](auto&&,
                                          const BluetoothLEAdvertisementReceivedEventArgs& args) {
        for (const auto& section : args.Advertisement().ManufacturerData()) {
            if (section.CompanyId() != kNintendoCompanyId) {
                continue;
            }
            const auto ad = ParseAdvertisement(ToBytes(section.Data()));
            if (!ad || ad->vendor != kVendorId || ad->product != kProductId) {
                continue;
            }
            std::lock_guard lock(state->mutex);
            if (ad->host == 0 || ad->host == hostAddress) {
                state->found =
                    Candidate{args.BluetoothAddress(), args.BluetoothAddressType(), ad->host == 0};
            } else {
                state->callingOtherHost = true;
            }
            state->changed.notify_all();
        }
    });
    watcher.Stopped([state](auto&&, auto&&) {
        std::lock_guard lock(state->mutex);
        state->stopped = true;
        state->changed.notify_all();
    });

    events.status(L"Searching… Hold SYNC on the controller for 3 s, until the lights sweep.");
    watcher.Start();
    std::optional<Candidate> found;
    {
        std::unique_lock lock(state->mutex);
        bool warned = false;
        while (!stop.stop_requested() && !state->found && !state->stopped &&
               options.keepScanning()) {
            state->changed.wait_for(lock, 250ms);
            if (state->callingOtherHost && !warned && !state->found) {
                warned = true;
                events.status(L"The controller is calling the console. Hold SYNC for 3 s, until the "
                              L"lights sweep.");
            }
        }
        found = state->found;
    }
    watcher.Stop();
    return found;
}

} // namespace

SessionEnd RunBluetoothSession(std::stop_token stop, const SessionEvents& events,
                               const BluetoothOptions& options) {
    try {
        const auto adapter = Await(BluetoothAdapter::GetDefaultAsync(), 5s, stop);
        if (!adapter || !adapter.IsLowEnergySupported()) {
            events.status(L"Bluetooth LE is not available on this PC. Use the USB cable.");
            return SessionEnd::Failed;
        }
        const auto radio = Await(adapter.GetRadioAsync(), 5s, stop);
        if (radio && radio.State() != winrt::Windows::Devices::Radios::RadioState::On) {
            events.status(L"Bluetooth is off on this PC. Turn it on or use the USB cable.");
            return SessionEnd::Failed;
        }

        const auto candidate = Scan(stop, events, options, adapter.BluetoothAddress());
        if (!candidate) {
            return SessionEnd::NotFound;
        }
        events.status(L"Controller found. Connecting over Bluetooth…");
        Session session(stop, events);
        session.Open(*candidate, options.registerHost, adapter.BluetoothAddress());
        session.WaitUntilEnd();
        return SessionEnd::Disconnected;
    } catch (const winrt::hresult_error& e) {
        if (!stop.stop_requested()) {
            Log(L"Bluetooth: " + std::wstring(e.message()));
            events.status(L"The Bluetooth connection failed. Hold SYNC again until the lights sweep.");
        }
        return SessionEnd::Failed;
    }
}

std::wstring DescribeBluetooth() {
    try {
        const auto adapter = Await(BluetoothAdapter::GetDefaultAsync(), 5s, {});
        if (!adapter) {
            return L"Bluetooth: no adapter.";
        }
        const auto radio = Await(adapter.GetRadioAsync(), 5s, {});
        std::wstring text = L"Bluetooth: LE ";
        text += adapter.IsLowEnergySupported() ? L"supported" : L"NOT supported";
        text += radio && radio.State() == winrt::Windows::Devices::Radios::RadioState::On
                    ? L", radio on"
                    : L", radio OFF";
        return text;
    } catch (const winrt::hresult_error& e) {
        return L"Bluetooth: query error: " + std::wstring(e.message());
    }
}

} // namespace s2
