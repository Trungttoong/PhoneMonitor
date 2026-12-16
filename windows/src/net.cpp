#include "net.h"
#include "protocol.h"
#include <ws2tcpip.h>

Connection::Connection() {
    static bool inited = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();
    (void)inited;
}

Connection::~Connection() { close(); }

bool Connection::connectTo(const char* host, uint16_t port) {
    close();
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, host, &addr.sin_addr);
    if (::connect(s, (sockaddr*)&addr, sizeof(addr)) != 0) {
        closesocket(s);
        return false;
    }
    BOOL nodelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));
    int sndbuf = 512 * 1024; // keep kernel queue short -> no bufferbloat latency
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char*)&sndbuf, sizeof(sndbuf));
    s_ = s;
    return true;
}

void Connection::close() {
    if (s_ != INVALID_SOCKET) {
        shutdown(s_, SD_BOTH);
        closesocket(s_);
        s_ = INVALID_SOCKET;
    }
}

void Connection::setRecvTimeout(int ms) {
    DWORD t = (DWORD)ms;
    setsockopt(s_, SOL_SOCKET, SO_RCVTIMEO, (const char*)&t, sizeof(t));
}

bool Connection::send(uint8_t type, const void* a, uint32_t alen, const void* b, uint32_t blen) {
    std::lock_guard<std::mutex> lk(sendMutex_);
    if (s_ == INVALID_SOCKET) return false;
    uint8_t hdr[5];
    hdr[0] = type;
    proto::put32(hdr + 1, alen + blen);
    WSABUF bufs[3];
    DWORD n = 0;
    bufs[n].buf = (CHAR*)hdr; bufs[n].len = 5; n++;
    if (alen) { bufs[n].buf = (CHAR*)a; bufs[n].len = alen; n++; }
    if (blen) { bufs[n].buf = (CHAR*)b; bufs[n].len = blen; n++; }
    // WSASend on a blocking socket may still send partially; loop until done.
    DWORD idx = 0;
    while (idx < n) {
        DWORD sent = 0;
        if (WSASend(s_, &bufs[idx], n - idx, &sent, 0, nullptr, nullptr) != 0) return false;
        while (idx < n && sent >= bufs[idx].len) { sent -= bufs[idx].len; idx++; }
        if (idx < n) { bufs[idx].buf += sent; bufs[idx].len -= sent; }
    }
    return true;
}

bool Connection::recvAll(void* buf, int len) {
    char* p = (char*)buf;
    while (len > 0) {
        int r = ::recv(s_, p, len, 0);
        if (r <= 0) return false;
        p += r;
        len -= r;
    }
    return true;
}

bool Connection::recv(uint8_t& type, std::vector<uint8_t>& payload) {
    if (s_ == INVALID_SOCKET) return false;
    uint8_t hdr[5];
    if (!recvAll(hdr, 5)) return false;
    type = hdr[0];
    uint32_t len = proto::get32(hdr + 1);
    if (len > (1u << 20)) return false;
    payload.resize(len);
    return len == 0 || recvAll(payload.data(), (int)len);
}
