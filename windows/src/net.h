#pragma once
#include <winsock2.h>
#include <cstdint>
#include <mutex>
#include <vector>

class Connection {
public:
    Connection();
    ~Connection();
    bool connectTo(const char* host, uint16_t port);
    void close();
    bool isOpen() const { return s_ != INVALID_SOCKET; }
    void setRecvTimeout(int ms);
    // Thread-safe. Sends header + optional two payload parts without extra copies.
    bool send(uint8_t type, const void* a, uint32_t alen, const void* b = nullptr, uint32_t blen = 0);
    // Blocking. Returns false on error / timeout / close.
    bool recv(uint8_t& type, std::vector<uint8_t>& payload);

private:
    bool recvAll(void* buf, int len);
    SOCKET s_ = INVALID_SOCKET;
    std::mutex sendMutex_;
};
