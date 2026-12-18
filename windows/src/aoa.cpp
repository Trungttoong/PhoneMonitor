#include "aoa.h"
#include "protocol.h"
#include <libusb.h>
#include <algorithm>
#include <cstring>

namespace {
constexpr uint16_t VID_GOOGLE = 0x18D1;
constexpr uint16_t AOA_PIDS[] = {0x2D00, 0x2D01, 0x2D04, 0x2D05};
constexpr uint16_t ANDROID_VIDS[] = {
    0x18D1, // Google / Pixel
    0x04E8, // Samsung
    0x2717, // Xiaomi
    0x12D1, // Huawei
    0x2A70, // OnePlus
    0x22D9, // Oppo / Realme
    0x2D95, // Vivo
    0x22B8, // Motorola
    0x0FCE, // Sony
    0x0B05, // Asus
    0x17EF, // Lenovo
    0x1004, // LG
    0x2970, // Nothing
    0x05C6, // Qualcomm
};

bool isAoaPid(uint16_t pid) {
    for (uint16_t p : AOA_PIDS) if (p == pid) return true;
    return false;
}

bool isAndroidVid(uint16_t vid) {
    for (uint16_t v : ANDROID_VIDS) if (v == vid) return true;
    return false;
}

bool sendAoaString(libusb_device_handle* h, uint16_t idx, const char* s) {
    int r = libusb_control_transfer(h, 0x40, 52, 0, idx, (unsigned char*)s, (uint16_t)(strlen(s) + 1), 1000);
    return r >= 0;
}

bool findBulkEndpoints(libusb_device* dev, int& ifaceOut, uint8_t& epIn, uint8_t& epOut) {
    libusb_config_descriptor* cfg = nullptr;
    if (libusb_get_active_config_descriptor(dev, &cfg) != 0 || !cfg) return false;
    bool found = false;
    for (int i = 0; i < cfg->bNumInterfaces && !found; i++) {
        const auto& alt = cfg->interface[i].altsetting[0];
        // AOA bulk interface is always vendor-specific (0xFF/0xFF/0x00) on interface 0
        if (alt.bInterfaceClass != 0xFF || alt.bInterfaceSubClass != 0xFF || alt.bInterfaceProtocol != 0x00) continue;
        uint8_t in = 0, out = 0;
        for (int e = 0; e < alt.bNumEndpoints; e++) {
            const auto& ep = alt.endpoint[e];
            if ((ep.bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) != LIBUSB_TRANSFER_TYPE_BULK) continue;
            if (ep.bEndpointAddress & LIBUSB_ENDPOINT_IN) in = ep.bEndpointAddress;
            else out = ep.bEndpointAddress;
        }
        if (in && out) {
            ifaceOut = alt.bInterfaceNumber;
            epIn = in;
            epOut = out;
            found = true;
        }
    }
    libusb_free_config_descriptor(cfg);
    return found;
}
} // namespace

AoaConnection::AoaConnection() {
    libusb_init(&ctx_);
}

AoaConnection::~AoaConnection() {
    close();
    if (ctx_) { libusb_exit(ctx_); ctx_ = nullptr; }
}

void AoaConnection::close() {
    closed_ = true;
    std::lock_guard<std::mutex> lk(sendMutex_);
    if (dev_) {
        if (iface_ >= 0) libusb_release_interface(dev_, iface_);
        libusb_close(dev_);
        dev_ = nullptr;
    }
    iface_ = -1;
    epIn_ = epOut_ = 0;
    rxBuf_.clear();
    rxPos_ = 0;
}

bool AoaConnection::connect(std::string& statusMsg, std::string& modelOut) {
    close();
    needDriver = false;
    if (!ctx_) { statusMsg = "Không khởi tạo được libusb"; return false; }

    libusb_device** list = nullptr;
    ssize_t cnt = libusb_get_device_list(ctx_, &list);
    if (cnt < 0 || !list) { statusMsg = "Không quét được thiết bị USB"; return false; }

    bool sawAoaNeedDriver = false;
    bool sawAoaBusy = false;
    bool sawAndroidNeedDriver = false;

    // Pass 1: already in AOA mode (VID 0x18D1, PID 0x2D00..0x2D05)
    for (ssize_t i = 0; i < cnt; i++) {
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(list[i], &d) != 0) continue;
        if (d.idVendor != VID_GOOGLE || !isAoaPid(d.idProduct)) continue;

        libusb_device_handle* h = nullptr;
        int r = libusb_open(list[i], &h);
        if (r != 0) {
            if (r == LIBUSB_ERROR_NOT_SUPPORTED) sawAoaNeedDriver = true;
            else sawAoaBusy = true; // ACCESS / BUSY: another program (adb, spacedesk) holds the device
            continue;
        }
        int iface = -1;
        uint8_t in = 0, out = 0;
        if (!findBulkEndpoints(list[i], iface, in, out)) {
            libusb_close(h);
            sawAoaNeedDriver = true;
            continue;
        }
        int cr = libusb_claim_interface(h, iface);
        if (cr != 0) {
            libusb_close(h);
            if (cr == LIBUSB_ERROR_NOT_SUPPORTED || cr == LIBUSB_ERROR_NOT_FOUND) sawAoaNeedDriver = true;
            else sawAoaBusy = true;
            continue;
        }
        if (d.iProduct) {
            unsigned char str[128]{};
            if (libusb_get_string_descriptor_ascii(h, d.iProduct, str, sizeof(str) - 1) > 0)
                modelOut = (const char*)str;
        }
        dev_ = h;
        iface_ = iface;
        epIn_ = in;
        epOut_ = out;
        closed_ = false;
        libusb_free_device_list(list, 1);
        return true;
    }

    // Pass 2: switch an attached Android phone into AOA mode (never re-switch a device already in AOA mode,
    // that would make the phone re-enumerate in a loop)
    bool switched = false;
    for (ssize_t i = 0; i < cnt && !sawAoaNeedDriver && !sawAoaBusy; i++) {
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(list[i], &d) != 0) continue;
        if (!isAndroidVid(d.idVendor)) continue;
        if (d.idVendor == VID_GOOGLE && isAoaPid(d.idProduct)) continue;

        libusb_device_handle* h = nullptr;
        int r = libusb_open(list[i], &h);
        if (r != 0) {
            if (r == LIBUSB_ERROR_NOT_SUPPORTED || r == LIBUSB_ERROR_ACCESS) sawAndroidNeedDriver = true;
            continue;
        }
        uint8_t ver[2]{};
        int gr = libusb_control_transfer(h, 0xC0, 51, 0, 0, ver, 2, 1000);
        uint16_t aoaVer = (gr == 2) ? (uint16_t)(ver[0] | (ver[1] << 8)) : 0;
        if (aoaVer >= 1) {
            sendAoaString(h, 0, "PhoneMonitor");
            sendAoaString(h, 1, "USBDisplay");
            sendAoaString(h, 2, "PhoneMonitor USB-C Display");
            sendAoaString(h, 3, "1.0");
            sendAoaString(h, 4, "https://github.com/Trungttoong/PhoneMonitor");
            sendAoaString(h, 5, "PM-AOA-1");
            if (libusb_control_transfer(h, 0x40, 53, 0, 0, nullptr, 0, 1000) >= 0) {
                switched = true;
            }
        }
        libusb_close(h);
        if (switched) break;
    }

    libusb_free_device_list(list, 1);
    if (sawAoaBusy) {
        statusMsg = "Cổng USB AOA đang bị chương trình khác giữ (adb / spacedesk), đang thử lại...";
    } else if (sawAoaNeedDriver) {
        needDriver = true;
        statusMsg = "Điện thoại đã ở chế độ AOA nhưng Windows chưa có driver WinUSB cho 'Android Accessory Interface' (cài 1 lần bằng Zadig)";
    } else if (switched) {
        statusMsg = "Đã chuyển điện thoại sang USB Accessory (AOA), đang chờ nhận lại...";
    } else if (sawAndroidNeedDriver) {
        statusMsg = "Thấy điện thoại nhưng không mở được qua libusb (thiếu driver WinUSB)";
    } else {
        statusMsg = "Chờ điện thoại cắm cáp USB-C (AOA)...";
    }
    return false;
}

bool AoaConnection::send(uint8_t type, const void* a, uint32_t alen, const void* b, uint32_t blen) {
    std::lock_guard<std::mutex> lk(sendMutex_);
    if (!dev_ || closed_) return false;
    const uint32_t total = 5 + alen + blen;
    sendBuf_.resize(total);
    sendBuf_[0] = type;
    proto::put32(sendBuf_.data() + 1, alen + blen);
    if (alen) memcpy(sendBuf_.data() + 5, a, alen);
    if (blen) memcpy(sendBuf_.data() + 5 + alen, b, blen);

    // Send in 16 KB chunks to match Android f_accessory kernel buffer size
    uint32_t off = 0;
    while (off < total) {
        int chunk = (int)std::min<uint32_t>(16384, total - off);
        int sent = 0;
        int r = libusb_bulk_transfer(dev_, epOut_, sendBuf_.data() + off, chunk, &sent, 1000);
        if (r != 0 || sent <= 0) return false;
        off += (uint32_t)sent;
    }
    return true;
}

void AoaConnection::resetDevice() {
    std::lock_guard<std::mutex> lk(sendMutex_);
    if (!dev_) return;
    if (iface_ >= 0) libusb_release_interface(dev_, iface_);
    libusb_reset_device(dev_);
    libusb_close(dev_);
    dev_ = nullptr;
    iface_ = -1;
    closed_ = true;
}

void AoaConnection::drainInput() {
    if (!dev_) return;
    std::vector<uint8_t> tmp(16384);
    for (int i = 0; i < 50; i++) {
        int got = 0;
        int r = libusb_bulk_transfer(dev_, epIn_, tmp.data(), (int)tmp.size(), &got, 30);
        if (r != 0 || got <= 0) break;
    }
    rxBuf_.clear();
    rxPos_ = 0;
}

bool AoaConnection::readBytes(uint8_t* dst, int len) {
    while (len > 0) {
        if (rxPos_ < rxBuf_.size()) {
            int avail = (int)(rxBuf_.size() - rxPos_);
            int take = std::min(avail, len);
            memcpy(dst, rxBuf_.data() + rxPos_, take);
            rxPos_ += take;
            dst += take;
            len -= take;
            continue;
        }
        if (!dev_ || closed_) return false;
        rxBuf_.resize(16384);
        rxPos_ = 0;
        int tmo = recvTimeoutMs_.load();
        int got = 0;
        // If no timeout set, poll in 500ms slices so close() exits cleanly
        int r = libusb_bulk_transfer(dev_, epIn_, rxBuf_.data(), 16384, &got, tmo > 0 ? tmo : 500);
        if (r == LIBUSB_ERROR_TIMEOUT) {
            rxBuf_.clear();
            if (tmo > 0 || closed_) return false;
            continue;
        }
        if (r != 0 || got <= 0) {
            rxBuf_.clear();
            return false;
        }
        rxBuf_.resize((size_t)got);
    }
    return true;
}

bool AoaConnection::recv(uint8_t& type, std::vector<uint8_t>& payload) {
    if (!dev_ || closed_) return false;
    uint8_t hdr[5];
    if (!readBytes(hdr, 5)) return false;
    type = hdr[0];
    uint32_t len = proto::get32(hdr + 1);
    if (len > (1u << 20)) return false;
    payload.resize(len);
    return len == 0 || readBytes(payload.data(), (int)len);
}
