#pragma once
#include <windows.h>
#include <atomic>
#include <string>
#include <thread>

// Controls the SudoMaker Virtual Display Adapter (SudoVDA, IddCx driver) to create
// a real extended monitor with the phone's exact resolution / refresh rate.
class VirtualDisplay {
public:
    ~VirtualDisplay();
    bool open();          // driver present + protocol compatible
    std::wstring create(uint32_t w, uint32_t h, uint32_t hz); // returns GDI name (\\.\DISPLAYn) or empty
    void destroy();
    bool isOpen() const { return h_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
    bool created_ = false;
    GUID guid_{};
    std::thread ping_;
    std::atomic<bool> stopPing_{false};
};
