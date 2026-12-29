// Talks to the ViGEmBus device interface. Structures and codes follow ViGEmClient's
// km/BusShared.h, Copyright (c) 2016-2019 Nefarius Software Solutions e.U., MIT License.
#include "Gamepad.h"
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <cstring>
#include <vector>

namespace tv {
namespace {
constexpr GUID kBusInterface{0x96E42B22, 0xF5E9, 0x42F8, {0xB0, 0x43, 0xED, 0x0F, 0x93, 0x2F, 0x01, 0x4F}};
constexpr DWORD busIoctl(DWORD index) {
    return CTL_CODE(FILE_DEVICE_BUS_EXTENDER, index, METHOD_BUFFERED, FILE_WRITE_DATA);
}
constexpr DWORD kPlugin = busIoctl(0x801), kUnplug = busIoctl(0x802), kCheckVersion = busIoctl(0x803),
                kWaitReady = busIoctl(0x804), kSubmit = busIoctl(0xA02);
constexpr unsigned long kMaxSerial = 32;

struct PluginTarget { ULONG size, serial; LONG type; USHORT vendor, product; };
struct Header { ULONG size, value; }; // unplug and wait carry a serial, version check a version
struct Submit { ULONG size, serial; GamepadFrame::Report report; };
static_assert(sizeof(GamepadFrame::Report) == 12 && sizeof(PluginTarget) == 16 && sizeof(Submit) == 20);

bool control(HANDLE bus, DWORD code, void* data, DWORD size) {
    OVERLAPPED io{};
    io.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!io.hEvent) return false;
    DWORD got = 0;
    BOOL ok = DeviceIoControl(bus, code, data, size, nullptr, 0, &got, &io);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(io.hEvent, 1000) != WAIT_OBJECT_0) CancelIoEx(bus, &io);
        ok = GetOverlappedResult(bus, &io, &got, TRUE);
    }
    const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(io.hEvent);
    SetLastError(err);
    return ok != FALSE;
}

HANDLE openBus() {
    HDEVINFO set = SetupDiGetClassDevsW(&kBusInterface, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
    HANDLE bus = INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    for (DWORD i = 0; bus == INVALID_HANDLE_VALUE &&
                      SetupDiEnumDeviceInterfaces(set, nullptr, &kBusInterface, i, &iface); ++i) {
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &needed, nullptr);
        if (needed < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<BYTE> buf(needed);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, needed, nullptr, nullptr)) continue;
        bus = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
        if (bus == INVALID_HANDLE_VALUE) continue;
        Header version{sizeof(Header), 0x0001};
        if (!control(bus, kCheckVersion, &version, sizeof(version))) {
            CloseHandle(bus);
            bus = INVALID_HANDLE_VALUE;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return bus;
}

unsigned long plugIn(HANDLE bus) {
    for (unsigned long serial = 1; serial <= kMaxSerial; ++serial) {
        PluginTarget add{sizeof(PluginTarget), serial, 0 /* Xbox 360 wired */, 0x045E, 0x028E};
        if (!control(bus, kPlugin, &add, sizeof(add))) continue; // taken by another program
        Header ready{sizeof(Header), serial};
        control(bus, kWaitReady, &ready, sizeof(ready)); // older drivers do not know it
        return serial;
    }
    return 0;
}

int16_t s16(const uint8_t* p) { return static_cast<int16_t>(p[0] | (p[1] << 8)); }
} // namespace

bool decodeGamepadFrame(const uint8_t* data, size_t len, GamepadFrame& out) {
    if (!data || len != 15 || data[0] != 0x24 || data[1] > 3 || data[2] > 1) return false;
    out.pad = data[1];
    out.connected = data[2] != 0;
    out.report = {static_cast<uint16_t>(data[3] | (data[4] << 8)), data[5], data[6],
                  s16(data + 7), s16(data + 9), s16(data + 11), s16(data + 13)};
    return true;
}

Gamepads::~Gamepads() { releaseAll(); }

bool Gamepads::available() {
    HANDLE bus = openBus();
    if (bus == INVALID_HANDLE_VALUE) return false;
    CloseHandle(bus);
    return true;
}

void Gamepads::apply(const GamepadFrame& frame) {
    if (frame.pad > 3) return;
    unsigned long& serial = serial_[frame.pad];
    if (!frame.connected) {
        if (!serial) return;
        Header remove{sizeof(Header), serial};
        control(bus_, kUnplug, &remove, sizeof(remove));
        serial = 0;
        return;
    }
    if (!bus_) {
        HANDLE bus = openBus();
        if (bus == INVALID_HANDLE_VALUE) return;
        bus_ = bus;
    }
    if (!serial) serial = plugIn(bus_);
    if (!serial) return;
    Submit submit{sizeof(Submit), serial, frame.report};
    control(bus_, kSubmit, &submit, sizeof(submit));
}

void Gamepads::releaseAll() {
    if (bus_) CloseHandle(bus_); // the bus removes every pad of this handle
    bus_ = nullptr;
    std::memset(serial_, 0, sizeof(serial_));
}
} // namespace tv
