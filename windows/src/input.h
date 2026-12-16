#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

struct TouchPoint {
    uint8_t id;
    uint8_t state; // proto::TOUCH_*
    uint16_t x, y; // 0..65535 within the video frame
};

// Injects touches from the phone into Windows on the target monitor.
class InputInjector {
public:
    enum class Mode { Touch, Mouse, None };
    ~InputInjector();
    bool init(Mode mode);
    void setTarget(const RECT& r);
    void onTouch(const TouchPoint* pts, int n);
    void stop();

private:
    static constexpr int MAX_CONTACTS = 10;
    POINT map(uint16_t x, uint16_t y) const;
    void injectTouch(const TouchPoint* pts, int n);
    void injectMouse(const TouchPoint* pts, int n);
    void mouseAt(POINT p, DWORD extraFlags);
    void keepAlive();

    Mode mode_ = Mode::None;
    RECT target_{};
    std::mutex m_;
    bool active_[MAX_CONTACTS]{};
    POINT last_[MAX_CONTACTS]{};
    DWORD lastInject_ = 0;
    int mouseId_ = -1;
    std::thread keep_;
    std::atomic<bool> stop_{false};
};
