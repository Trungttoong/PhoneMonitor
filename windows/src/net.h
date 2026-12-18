#pragma once
#include <winsock2.h>
#include <cstdint>
#include <mutex>
#include <vector>

class Transport {
public:
    virtual ~Transport() = default;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    virtual void setRecvTimeout(int ms) = 0;
    // Thread-safe. Sends [u8 type][u32 len BE][a][b].
    virtual bool send(uint8_t type, const void* a, uint32_t alen, const void* b = nullptr, uint32_t blen = 0) = 0;
    // Blocking. Returns false on error / timeout / close.
    virtual bool recv(uint8_t& type, std::vector<uint8_t>& payload) = 0;
};

class Connection : public Transport {
public:
    Connection();
    ~Connection() override;
    bool connectTo(const char* host, uint16_t port);
    void close() override;
    bool isOpen() const override { return s_ != INVALID_SOCKET; }
    void setRecvTimeout(int ms) override;
    bool send(uint8_t type, const void* a, uint32_t alen, const void* b = nullptr, uint32_t blen = 0) override;
    bool recv(uint8_t& type, std::vector<uint8_t>& payload) override;

private:
    bool recvAll(void* buf, int len);
    SOCKET s_ = INVALID_SOCKET;
    std::mutex sendMutex_;
};
