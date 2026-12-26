// The driver interface (GUID, codes and structures) follows BusShared.h from the ViGEmClient project,
// published under the MIT license by Benjamin Höglinger-Stelzer.
#include "vigem.h"

#include <windows.h>

#include <cfgmgr32.h>
#include <initguid.h>
#include <winioctl.h>

#include <thread>
#include <vector>

#include "link.h"

namespace s2 {
namespace {

DEFINE_GUID(kViGEmBusGuid, 0x96E42B22, 0xF5E9, 0x42F8, 0xB0, 0x43, 0xED, 0x0F, 0x93, 0x2F, 0x01,
            0x4F);

constexpr DWORD Code(DWORD index, DWORD access) {
    return CTL_CODE(FILE_DEVICE_BUS_EXTENDER, 0x801 + index, METHOD_BUFFERED, access);
}
constexpr DWORD kPlugIn = Code(0x000, FILE_WRITE_DATA);
constexpr DWORD kUnplug = Code(0x001, FILE_WRITE_DATA);
constexpr DWORD kCheckVersion = Code(0x002, FILE_WRITE_DATA);
constexpr DWORD kWaitReady = Code(0x003, FILE_WRITE_DATA);
constexpr DWORD kNotification = Code(0x200, FILE_READ_DATA | FILE_WRITE_DATA);
constexpr DWORD kSubmit = Code(0x201, FILE_WRITE_DATA);

struct PlugInRequest {
    ULONG size = sizeof(PlugInRequest);
    ULONG serial = 0;
    ULONG type = 0; // 0 = wired Xbox 360
    USHORT vendor = 0x045E;
    USHORT product = 0x028E;
};
struct SerialRequest { // unplug and wait until ready
    ULONG size = sizeof(SerialRequest);
    ULONG serial = 0;
};
struct VersionRequest {
    ULONG size = sizeof(VersionRequest);
    ULONG version = 1;
};
struct SubmitRequest {
    ULONG size = sizeof(SubmitRequest);
    ULONG serial = 0;
    XboxReport report;
};
struct NotificationRequest {
    ULONG size = sizeof(NotificationRequest);
    ULONG serial = 0;
    UCHAR large = 0, small_ = 0, led = 0;
};
static_assert(sizeof(PlugInRequest) == 16 && sizeof(SubmitRequest) == 20 &&
              sizeof(NotificationRequest) == 12);

// Sends a request and waits; cancel (optional) interrupts the wait.
template <typename T>
bool Request(HANDLE bus, DWORD code, T& data, HANDLE event, DWORD timeoutMs,
             HANDLE cancel = nullptr) {
    OVERLAPPED io{};
    io.hEvent = event;
    ResetEvent(event);
    const bool output = code == kNotification;
    if (!DeviceIoControl(bus, code, &data, sizeof(T), output ? &data : nullptr,
                         output ? sizeof(T) : 0, nullptr, &io) &&
        GetLastError() != ERROR_IO_PENDING) {
        return false;
    }
    DWORD done = 0;
    const HANDLE handles[2] = {event, cancel};
    if (WaitForMultipleObjects(cancel ? 2 : 1, handles, FALSE, timeoutMs) != WAIT_OBJECT_0) {
        CancelIoEx(bus, &io);
        GetOverlappedResult(bus, &io, &done, TRUE); // the driver still uses data until this point
        SetLastError(ERROR_TIMEOUT);
        return false;
    }
    return GetOverlappedResult(bus, &io, &done, FALSE) != 0;
}

} // namespace

struct VirtualXboxPad::Impl {
    HANDLE bus = INVALID_HANDLE_VALUE;
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE cancel = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ULONG serial = 0;
    std::thread listener;

    ~Impl() {
        CloseHandle(event);
        CloseHandle(cancel);
    }

    bool OpenBus() {
        ULONG size = 0;
        GUID guid = kViGEmBusGuid;
        if (CM_Get_Device_Interface_List_SizeW(&size, &guid, nullptr,
                                               CM_GET_DEVICE_INTERFACE_LIST_PRESENT) !=
            CR_SUCCESS) {
            return false;
        }
        std::vector<wchar_t> list(size + 1);
        if (CM_Get_Device_Interface_ListW(&guid, nullptr, list.data(), size,
                                          CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) {
            return false;
        }
        for (const wchar_t* path = list.data(); *path; path += wcslen(path) + 1) {
            bus = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED, nullptr);
            if (bus == INVALID_HANDLE_VALUE) {
                continue;
            }
            VersionRequest version;
            if (Request(bus, kCheckVersion, version, event, 2000)) {
                return true;
            }
            CloseHandle(bus);
            bus = INVALID_HANDLE_VALUE;
        }
        return false;
    }
};

VirtualXboxPad::VirtualXboxPad() : impl_(std::make_unique<Impl>()) {}

VirtualXboxPad::~VirtualXboxPad() {
    Unplug();
}

bool VirtualXboxPad::PlugIn(RumbleHandler onRumble, std::wstring& error) {
    Unplug();
    Impl& d = *impl_;
    if (!d.OpenBus()) {
        error = L"The ViGEmBus driver was not found or did not respond.";
        return false;
    }
    // The driver rejects numbers already used by other programs; try the next one.
    for (ULONG serial = 1; serial <= 64 && !d.serial; ++serial) {
        PlugInRequest request;
        request.serial = serial;
        if (Request(d.bus, kPlugIn, request, d.event, 5000)) {
            d.serial = serial;
        }
    }
    if (!d.serial) {
        error = L"ViGEmBus refused to create the virtual controller: " + ErrorText(GetLastError());
        Unplug();
        return false;
    }
    SerialRequest ready;
    ready.serial = d.serial;
    if (!Request(d.bus, kWaitReady, ready, d.event, 5000)) {
        Log(L"ViGEm: the driver did not confirm that the virtual controller is ready.");
    }

    ResetEvent(d.cancel);
    d.listener = std::thread([&d, onRumble = std::move(onRumble)] {
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        while (WaitForSingleObject(d.cancel, 0) != WAIT_OBJECT_0) {
            NotificationRequest n;
            n.serial = d.serial;
            if (Request(d.bus, kNotification, n, event, INFINITE, d.cancel)) {
                onRumble(n.large, n.small_);
            } else if (WaitForSingleObject(d.cancel, 100) == WAIT_OBJECT_0) {
                break;
            }
        }
        CloseHandle(event);
    });
    return true;
}

void VirtualXboxPad::Unplug() {
    Impl& d = *impl_;
    if (d.listener.joinable()) {
        SetEvent(d.cancel);
        d.listener.join();
    }
    if (d.serial) {
        SerialRequest request;
        request.serial = d.serial;
        Request(d.bus, kUnplug, request, d.event, 2000);
        d.serial = 0;
    }
    if (d.bus != INVALID_HANDLE_VALUE) {
        CloseHandle(d.bus);
        d.bus = INVALID_HANDLE_VALUE;
    }
}

bool VirtualXboxPad::Submit(const XboxReport& report) {
    if (!impl_->serial) {
        return false;
    }
    SubmitRequest request;
    request.serial = impl_->serial;
    request.report = report;
    return Request(impl_->bus, kSubmit, request, impl_->event, 100);
}

} // namespace s2
