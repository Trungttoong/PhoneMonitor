#include "vdisplay.h"
#include <winioctl.h>
#include <setupapi.h>
#include <cstdio>
#include <vector>

namespace {
// --- SudoVDA IOCTL protocol (from SudoMaker/SudoVDA, protocol 0.2) ---
#define IOCTL_ADD_VIRTUAL_DISPLAY CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_REMOVE_VIRTUAL_DISPLAY CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_GET_WATCHDOG CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_DRIVER_PING CTL_CODE(FILE_DEVICE_UNKNOWN, 0x888, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_GET_PROTOCOL_VERSION CTL_CODE(FILE_DEVICE_UNKNOWN, 0x8FF, METHOD_BUFFERED, FILE_ANY_ACCESS)

const GUID SUVDA_INTERFACE_GUID = {0xe5bcc234, 0x1e0c, 0x418a, {0xa0, 0xd4, 0xef, 0x8b, 0x75, 0x01, 0x41, 0x4d}};
// Fixed GUID so Windows remembers position / scaling of the phone monitor.
const GUID PHONE_MONITOR_GUID = {0x7a1c55e2, 0x3b9d, 0x4f61, {0x9a, 0x0e, 0x50, 0x48, 0x4f, 0x4e, 0x45, 0x4d}};

struct ProtoVersion { uint8_t Major, Minor, Incremental; bool TestBuild; };
struct AddParams { UINT Width, Height, RefreshRate; GUID MonitorGuid; CHAR DeviceName[14]; CHAR SerialNumber[14]; };
struct AddOut { LUID AdapterLuid; UINT TargetId; };
struct RemoveParams { GUID MonitorGuid; };
struct WatchdogOut { UINT Timeout, Countdown; };

bool ioctl(HANDLE h, DWORD code, void* in, DWORD inLen, void* out, DWORD outLen) {
    DWORD ret = 0;
    return DeviceIoControl(h, code, in, inLen, out, outLen, &ret, nullptr) != 0;
}

bool gdiNameForTarget(const AddOut& o, std::wstring& name) {
    UINT32 pc = 0, mc = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pc, &mc) != ERROR_SUCCESS) return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pc);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mc);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pc, paths.data(), &mc, modes.data(), nullptr) != ERROR_SUCCESS) return false;
    for (UINT32 i = 0; i < pc; i++) {
        auto& p = paths[i];
        if (p.targetInfo.id != o.TargetId) continue;
        if (p.targetInfo.adapterId.LowPart != o.AdapterLuid.LowPart || p.targetInfo.adapterId.HighPart != o.AdapterLuid.HighPart) continue;
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sn{};
        sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sn.header.size = sizeof(sn);
        sn.header.adapterId = p.sourceInfo.adapterId;
        sn.header.id = p.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&sn.header) != ERROR_SUCCESS) return false;
        name = sn.viewGdiDeviceName;
        return true;
    }
    return false;
}
} // namespace

VirtualDisplay::~VirtualDisplay() {
    destroy();
    if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
}

bool VirtualDisplay::open() {
    if (h_ != INVALID_HANDLE_VALUE) return true;
    HDEVINFO set = SetupDiGetClassDevsW(&SUVDA_INTERFACE_GUID, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return false;
    SP_DEVICE_INTERFACE_DATA did{};
    did.cbSize = sizeof(did);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &SUVDA_INTERFACE_GUID, i, &did); i++) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &size, nullptr);
        std::vector<uint8_t> buf(size);
        auto* detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)buf.data();
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(set, &did, detail, size, &size, nullptr)) {
            HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) { h_ = h; break; }
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    if (h_ == INVALID_HANDLE_VALUE) return false;

    ProtoVersion v{};
    if (!ioctl(h_, IOCTL_GET_PROTOCOL_VERSION, nullptr, 0, &v, sizeof(v)) || v.Major != 0 || v.Minor < 2) {
        printf("[vdisplay] SudoVDA protocol %d.%d not supported\n", v.Major, v.Minor);
        CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
        return false;
    }
    return true;
}

std::wstring VirtualDisplay::create(uint32_t w, uint32_t h, uint32_t hz) {
    if (!open()) return {};
    destroy();
    // The driver only exposes landscape modes. Portrait = landscape display + Windows rotation (like
    // "Display orientation: Portrait" in Settings). Separate monitor identity per orientation so Windows
    // does not re-apply a stored mode of the other orientation.
    const bool portrait = h > w;
    const uint32_t nw = portrait ? h : w, nh = portrait ? w : h; // native (landscape) mode
    GUID guids[2] = {PHONE_MONITOR_GUID, PHONE_MONITOR_GUID};
    guids[1].Data4[7] ^= 0x01;
    const GUID guid = guids[portrait ? 1 : 0];
    for (const GUID& g : guids) {
        RemoveParams rp{g};
        ioctl(h_, IOCTL_REMOVE_VIRTUAL_DISPLAY, &rp, sizeof(rp), nullptr, 0);
    }
    guid_ = guid;

    AddParams p{};
    p.Width = nw;
    p.Height = nh;
    p.RefreshRate = hz * 1000; // millihertz
    p.MonitorGuid = guid;
    strncpy_s(p.DeviceName, "PhoneMonitor", 13);
    strncpy_s(p.SerialNumber, "PM-0001", 13);
    AddOut out{};
    if (!ioctl(h_, IOCTL_ADD_VIRTUAL_DISPLAY, &p, sizeof(p), &out, sizeof(out))) {
        printf("[vdisplay] AddVirtualDisplay failed: %lu\n", GetLastError());
        return {};
    }
    created_ = true;

    // Watchdog: driver removes the display if we stop pinging.
    WatchdogOut wd{};
    if (ioctl(h_, IOCTL_GET_WATCHDOG, nullptr, 0, &wd, sizeof(wd)) && wd.Timeout) {
        DWORD interval = wd.Timeout * 1000 / 3;
        stopPing_ = false;
        ping_ = std::thread([this, interval] {
            while (!stopPing_) {
                ioctl(h_, IOCTL_DRIVER_PING, nullptr, 0, nullptr, 0);
                for (DWORD t = 0; t < interval && !stopPing_; t += 50) Sleep(50);
            }
        });
    }

    std::wstring name;
    for (int i = 0; i < 40 && !gdiNameForTarget(out, name); i++) Sleep(100);
    if (!name.empty()) {
        const DWORD orient = portrait ? DMDO_90 : DMDO_DEFAULT;
        DEVMODEW cur{};
        cur.dmSize = sizeof(cur);
        bool ok = EnumDisplaySettingsW(name.c_str(), ENUM_CURRENT_SETTINGS, &cur) && cur.dmPelsWidth == w &&
                  cur.dmPelsHeight == h && cur.dmDisplayOrientation == orient;
        if (!ok) {
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYORIENTATION | DM_DISPLAYFREQUENCY;
            dm.dmPelsWidth = w;  // rotated (desktop) size
            dm.dmPelsHeight = h;
            dm.dmDisplayOrientation = orient;
            dm.dmDisplayFrequency = hz;
            if (ChangeDisplaySettingsExW(name.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY, nullptr) != DISP_CHANGE_SUCCESSFUL) {
                dm.dmFields &= ~DM_DISPLAYFREQUENCY;
                ChangeDisplaySettingsExW(name.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY, nullptr);
            }
        }
    }
    return name;
}

void VirtualDisplay::destroy() {
    stopPing_ = true;
    if (ping_.joinable()) ping_.join();
    if (created_ && h_ != INVALID_HANDLE_VALUE) {
        RemoveParams rp{guid_};
        ioctl(h_, IOCTL_REMOVE_VIRTUAL_DISPLAY, &rp, sizeof(rp), nullptr, 0);
    }
    created_ = false;
}
