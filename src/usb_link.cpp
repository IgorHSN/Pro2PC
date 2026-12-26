// Wired connection. Interface 1 (WinUSB) takes the initialization commands; interface 0 (HID)
// delivers the reports and takes the rumble.
#include <windows.h>

#include <cfgmgr32.h>
#include <combaseapi.h>
#include <hidsdi.h>
#include <initguid.h>
#include <setupapi.h>
#include <winusb.h>

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "link.h"

namespace s2 {
namespace {

using namespace std::chrono_literals;

// GUID published by the controller itself; the one in the registry takes precedence.
DEFINE_GUID(kDefaultWinUsbGuid, 0x6F13725E, 0xEF0E, 0x4FD3, 0xAE, 0x5F, 0xB2, 0xDE, 0x98, 0x9E,
            0xC8, 0x25);

struct HandleCloser {
    void operator()(HANDLE h) const {
        if (h && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

UniqueHandle OpenDevice(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED, nullptr);
    return UniqueHandle(h == INVALID_HANDLE_VALUE ? nullptr : h);
}

UniqueHandle NewEvent() {
    return UniqueHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
}

std::wstring Lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return std::towlower(c); });
    return s;
}

std::vector<std::wstring> InterfacePaths(const GUID& guid, const wchar_t* instance) {
    ULONG size = 0;
    auto* id = const_cast<DEVINSTID_W>(instance);
    auto* g = const_cast<GUID*>(&guid);
    if (CM_Get_Device_Interface_List_SizeW(&size, g, id, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) !=
            CR_SUCCESS ||
        size < 2) {
        return {};
    }
    std::vector<wchar_t> buffer(size);
    if (CM_Get_Device_Interface_ListW(g, id, buffer.data(), size,
                                      CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) {
        return {};
    }
    std::vector<std::wstring> paths;
    for (const wchar_t* p = buffer.data(); *p; p += wcslen(p) + 1) {
        paths.emplace_back(p);
    }
    return paths;
}

struct UsbDevice {
    std::wstring hidPath;
    std::wstring commandPath;
    std::wstring commandInstance; // empty if interface 1 did not show up
    std::wstring commandService;
};

std::vector<GUID> RegisteredGuids(HDEVINFO set, SP_DEVINFO_DATA& info) {
    std::vector<GUID> guids;
    HKEY key = SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
    if (key != INVALID_HANDLE_VALUE) {
        for (const wchar_t* name : {L"DeviceInterfaceGUIDs", L"DeviceInterfaceGUID"}) {
            wchar_t text[512] = {};
            DWORD size = sizeof(text) - 2 * sizeof(wchar_t); // leaves room for the double terminator
            if (RegQueryValueExW(key, name, nullptr, nullptr, reinterpret_cast<BYTE*>(text),
                                 &size) == ERROR_SUCCESS) {
                for (const wchar_t* p = text; *p; p += wcslen(p) + 1) {
                    GUID g;
                    if (SUCCEEDED(CLSIDFromString(p, &g))) {
                        guids.push_back(g);
                    }
                }
            }
        }
        RegCloseKey(key);
    }
    guids.push_back(kDefaultWinUsbGuid);
    return guids;
}

UsbDevice FindUsbDevice() {
    UsbDevice device;
    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);
    for (const std::wstring& path : InterfacePaths(hidGuid, nullptr)) {
        if (Lower(path).find(L"hid#vid_057e&pid_2069") != std::wstring::npos) {
            device.hidPath = path;
            break;
        }
    }

    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr,
                                        DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) {
        return device;
    }
    SP_DEVINFO_DATA info{sizeof(info)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); ++i) {
        wchar_t instance[MAX_DEVICE_ID_LEN] = {};
        if (!SetupDiGetDeviceInstanceIdW(set, &info, instance, MAX_DEVICE_ID_LEN, nullptr) ||
            Lower(instance).find(L"vid_057e&pid_2069&mi_01") == std::wstring::npos) {
            continue;
        }
        device.commandInstance = instance;
        wchar_t service[64] = {};
        SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_SERVICE, nullptr,
                                          reinterpret_cast<BYTE*>(service),
                                          sizeof(service) - sizeof(wchar_t), nullptr);
        device.commandService = service;
        for (const GUID& guid : RegisteredGuids(set, info)) {
            const auto paths = InterfacePaths(guid, instance);
            if (!paths.empty()) {
                device.commandPath = paths.front();
                break;
            }
        }
        break;
    }
    SetupDiDestroyDeviceInfoList(set);
    return device;
}

// Command channel (interface 1).
class CommandPipe {
public:
    ~CommandPipe() {
        if (usb_) {
            WinUsb_Free(usb_);
        }
    }

    bool Open(const std::wstring& path) {
        file_ = OpenDevice(path);
        if (!file_ || !WinUsb_Initialize(file_.get(), &usb_)) {
            error_ = GetLastError();
            return false;
        }
        USB_INTERFACE_DESCRIPTOR descriptor{};
        WinUsb_QueryInterfaceSettings(usb_, 0, &descriptor);
        for (UCHAR i = 0; i < descriptor.bNumEndpoints; ++i) {
            WINUSB_PIPE_INFORMATION pipe{};
            if (WinUsb_QueryPipe(usb_, 0, i, &pipe) && pipe.PipeType == UsbdPipeTypeBulk) {
                (USB_ENDPOINT_DIRECTION_IN(pipe.PipeId) ? in_ : out_) = pipe.PipeId;
            }
        }
        if (!in_ || !out_) {
            error_ = ERROR_NOT_FOUND;
            return false;
        }
        ULONG timeout = 200;
        WinUsb_SetPipePolicy(usb_, in_, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);
        timeout = 1000;
        WinUsb_SetPipePolicy(usb_, out_, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);
        // Stale replies from another session would confuse the first read.
        WinUsb_FlushPipe(usb_, in_);
        return true;
    }

    // Sends and returns the matching reply (empty if there is none).
    std::vector<uint8_t> Exchange(std::vector<uint8_t> request) {
        ULONG done = 0;
        if (!WinUsb_WritePipe(usb_, out_, request.data(), static_cast<ULONG>(request.size()),
                              &done, nullptr)) {
            error_ = GetLastError();
            return {};
        }
        for (int attempt = 0; attempt < 4; ++attempt) {
            // A short packet (under 64) ends the transfer.
            std::vector<uint8_t> reply(256);
            if (!WinUsb_ReadPipe(usb_, in_, reply.data(), static_cast<ULONG>(reply.size()), &done,
                                 nullptr)) {
                error_ = GetLastError();
                return {};
            }
            reply.resize(done);
            if (IsReplyTo(reply, request[0], request[3])) {
                return reply;
            }
        }
        return {};
    }

    DWORD Error() const { return error_; }

private:
    UniqueHandle file_;
    WINUSB_INTERFACE_HANDLE usb_ = nullptr;
    UCHAR in_ = 0, out_ = 0;
    DWORD error_ = 0;
};

class UsbLink : public Link {
public:
    UsbLink(HANDLE file, size_t reportSize, bool shared)
        : file_(file), size_(reportSize), shared_(shared), event_(NewEvent()) {}

    std::wstring Note() const override {
        return shared_ ? L"Another app (Steam?) holds the controller: no gyro." : L"";
    }

    Bus GetBus() const override { return Bus::Usb; }

    bool WriteRumble(std::span<const uint8_t> report) override {
        std::vector<uint8_t> buffer(std::max(size_, report.size()), 0);
        std::copy(report.begin(), report.end(), buffer.begin());
        OVERLAPPED io{};
        io.hEvent = event_.get();
        ResetEvent(io.hEvent);
        DWORD done = 0;
        if (!WriteFile(file_, buffer.data(), static_cast<DWORD>(buffer.size()), nullptr, &io)) {
            if (GetLastError() != ERROR_IO_PENDING) {
                return false;
            }
            if (WaitForSingleObject(io.hEvent, 250) != WAIT_OBJECT_0) {
                CancelIoEx(file_, &io);
                GetOverlappedResult(file_, &io, &done, TRUE); // the buffer must outlive the I/O
                return false;
            }
        }
        return GetOverlappedResult(file_, &io, &done, FALSE) != 0;
    }

private:
    HANDLE file_;
    size_t size_;
    bool shared_;
    UniqueHandle event_;
};

bool Initialize(CommandPipe& pipe, Calibration& calibration) {
    for (uint32_t address : {kFlashGyro, kFlashLeftStick, kFlashRightStick, kFlashUserLeftStick,
                             kFlashUserRightStick}) {
        const auto block = ParseFlashReply(pipe.Exchange(BuildFlashRead(Bus::Usb, address)),
                                           address);
        if (block) {
            ApplyCalibrationBlock(calibration, address, *block);
        } else {
            Log(L"USB: no reply while reading the calibration.");
        }
    }
    bool started = false;
    for (const Command& c : InitSequence(Bus::Usb)) {
        const auto reply = pipe.Exchange(BuildCommand(Bus::Usb, c.command, c.subcommand, c.data));
        if (reply.empty()) {
            wchar_t line[96];
            swprintf_s(line, L"USB: no reply to command %02X/%02X (error %lu).", c.command,
                       c.subcommand, pipe.Error());
            Log(line);
        }
        started = !reply.empty(); // the last command is the one that starts streaming
    }
    return started;
}

} // namespace

bool IsUsbControllerPresent() {
    const UsbDevice d = FindUsbDevice();
    return !d.hidPath.empty() || !d.commandInstance.empty();
}

SessionEnd RunUsbSession(std::stop_token stop, const SessionEvents& events) {
    const UsbDevice device = FindUsbDevice();
    if (device.hidPath.empty() && device.commandInstance.empty()) {
        return SessionEnd::NotFound;
    }
    events.status(L"Controller found on USB. Starting…");
    if (device.hidPath.empty() || device.commandPath.empty()) {
        events.status(device.commandPath.empty()
                          ? L"Windows did not bind the WinUSB driver to the controller. Reconnect the "
                            L"cable; if it persists, see \"Troubleshooting\" in the README."
                          : L"Windows is still setting up the controller…");
        return SessionEnd::Failed;
    }

    Calibration calibration;
    bool shared = false;
    // Stays open until the session ends: while it is ours, Steam cannot take over the controller
    // and switch the report format mid-game.
    std::optional<CommandPipe> pipe(std::in_place);
    if (!pipe->Open(device.commandPath)) {
        // The command channel takes one program at a time, but reading is shared: if the other
        // one already started streaming, the controller is still usable.
        shared = pipe->Error() == ERROR_ACCESS_DENIED;
        if (!shared) {
            events.status(L"Could not open the controller: " + ErrorText(pipe->Error()));
            return SessionEnd::Failed;
        }
        pipe.reset(); // otherwise it would get in the way of the channel-free check
        Log(L"USB: command channel held by another program; using shared mode.");
    } else if (!Initialize(*pipe, calibration)) {
        Log(L"USB: the final command was not confirmed; trying to read anyway.");
    }

    const UniqueHandle file = OpenDevice(device.hidPath);
    if (!file) {
        events.status(L"Could not read the controller: " + ErrorText(GetLastError()));
        return SessionEnd::Failed;
    }
    HIDP_CAPS caps{};
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (HidD_GetPreparsedData(file.get(), &preparsed)) {
        HidP_GetCaps(preparsed, &caps);
        HidD_FreePreparsedData(preparsed);
    }

    UsbLink link(file.get(), caps.OutputReportByteLength, shared);
    std::vector<uint8_t> buffer(std::max<size_t>(caps.InputReportByteLength, 64));
    const UniqueHandle event = NewEvent();
    bool connected = false;
    bool failed = false;
    auto lastReport = std::chrono::steady_clock::now();
    auto nextTakeover = lastReport + 3s;
    const auto select = [&](uint8_t id) {
        const Command c = SelectReport(id);
        return !pipe->Exchange(BuildCommand(Bus::Usb, c.command, c.subcommand, c.data)).empty();
    };
    auto nextBattery = lastReport;
    std::chrono::steady_clock::time_point lastSelect{};

    while (!stop.stop_requested() && !failed) {
        OVERLAPPED io{};
        io.hEvent = event.get();
        ResetEvent(io.hEvent);
        DWORD size = 0;
        if (!ReadFile(file.get(), buffer.data(), static_cast<DWORD>(buffer.size()), nullptr,
                      &io) &&
            GetLastError() != ERROR_IO_PENDING) {
            break;
        }
        while (WaitForSingleObject(io.hEvent, 100) != WAIT_OBJECT_0) {
            if (stop.stop_requested() || std::chrono::steady_clock::now() - lastReport > 3s) {
                CancelIoEx(file.get(), &io);
                failed = true;
                break;
            }
        }
        if (!GetOverlappedResult(file.get(), &io, &size, TRUE)) {
            break;
        }
        const auto payload = std::span(std::as_const(buffer)).subspan(1, size ? size - 1 : 0);
        std::optional<InputReport> report;
        if (buffer[0] == 0x05) {
            report = ParseInput05(payload);
        } else if (buffer[0] == 0x09 && shared) {
            report = ParseInput09(payload);
        }
        if (buffer[0] == 0x09 && !shared) {
            if (const auto full = ParseInput09(payload); full && connected) {
                events.battery(*full);
            }
            // One is enough. Reports already queued also land here, so do not insist right away.
            if (const auto now = std::chrono::steady_clock::now(); now - lastSelect > 500ms) {
                lastSelect = now;
                select(0x05);
            }
        }
        if (!report) {
            // A 0x09 report still queued from before the format switch. If nothing else comes, the
            // switch did not work and restarting the session is the better option.
            failed = std::chrono::steady_clock::now() - lastReport > 3s;
            continue;
        }
        lastReport = std::chrono::steady_clock::now();
        if (!connected) {
            connected = true;
            events.connected(link, calibration);
        }
        events.report(*report);
        if (!shared && lastReport > nextBattery) {
            nextBattery = lastReport + kBatteryInterval;
            lastSelect = {}; // the first 0x09 report switches back to 0x05
            select(0x09);
        }
        if (shared && lastReport > nextTakeover) {
            nextTakeover = lastReport + 3s;
            if (OpenDevice(device.commandPath)) {
                Log(L"USB: command channel released; restarting in full mode.");
                break;
            }
        }
    }

    if (connected) {
        events.disconnected();
        return SessionEnd::Disconnected;
    }
    if (!stop.stop_requested()) {
        events.status(shared ? L"Another program is using the controller. Close Steam or other controller "
                               L"apps."
                             : L"The controller sent no data. Reconnect the cable.");
    }
    return SessionEnd::Failed;
}

std::wstring DescribeUsb() {
    const UsbDevice d = FindUsbDevice();
    if (d.hidPath.empty() && d.commandInstance.empty()) {
        return L"USB: no Switch 2 Pro Controller (057E:2069) connected.";
    }
    std::wstring text = L"USB: Switch 2 Pro Controller found.";
    text += d.hidPath.empty() ? L"\n  Input (HID, interface 0): MISSING" :
                                L"\n  Input (HID, interface 0): ok";
    text += L"\n  Commands (interface 1): ";
    text += d.commandInstance.empty() ? L"MISSING" : L"present, driver ";
    if (!d.commandInstance.empty()) {
        text += d.commandService.empty() ? L"NONE" : d.commandService;
        text += d.commandPath.empty() ? L", NO access path" : L", accessible";
    }
    return text;
}

} // namespace s2
