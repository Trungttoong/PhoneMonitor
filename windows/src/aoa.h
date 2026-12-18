#pragma once
#include "net.h"
#include <atomic>
#include <string>

struct libusb_context;
struct libusb_device_handle;

// Raw USB bulk transport using Android Open Accessory (AOA 1.0/2.0) via libusb-1.0.
// Bypasses ADB completely.
class AoaConnection : public Transport {
public:
    AoaConnection();
    ~AoaConnection() override;

    // Scans for an Android device in AOA mode (or switches one into AOA mode).
    // Returns true when bulk endpoints are open and ready.
    // On false, statusMsg explains why (e.g. waiting, switched to AOA, missing WinUSB).
    bool connect(std::string& statusMsg, std::string& modelOut);
    bool needDriver = false; // last connect() failed because the AOA interface has no WinUSB driver

    void close() override;
    bool isOpen() const override { return dev_ != nullptr && !closed_; }
    void setRecvTimeout(int ms) override { recvTimeoutMs_ = ms; }
    bool send(uint8_t type, const void* a, uint32_t alen, const void* b = nullptr, uint32_t blen = 0) override;
    bool recv(uint8_t& type, std::vector<uint8_t>& payload) override;
    void drainInput(); // discard stale bytes left from a previous PC session
    void resetDevice(); // force USB re-enumeration (phone re-launches the app via ACCESSORY_ATTACHED)

private:
    bool readBytes(uint8_t* dst, int len);
    libusb_context* ctx_ = nullptr;
    libusb_device_handle* dev_ = nullptr;
    int iface_ = -1;
    uint8_t epIn_ = 0, epOut_ = 0;
    std::atomic<int> recvTimeoutMs_{0};
    std::atomic<bool> closed_{true};
    std::mutex sendMutex_;
    std::vector<uint8_t> sendBuf_;
    std::vector<uint8_t> rxBuf_;
    size_t rxPos_ = 0;
};
