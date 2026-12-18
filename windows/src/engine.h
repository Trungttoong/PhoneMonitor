#pragma once
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "settings.h"

enum class EngineState { Stopped, WaitingDevice, Connecting, Streaming };

struct PhoneInfo {
    std::string model;
    int w = 0, h = 0, dpi = 0;
    float hz = 0;
};

struct EngineStats {
    float fps = 0, mbps = 0, encodeMs = 0, latencyMs = 0, latencyMaxMs = 0, decodeMs = 0;
    std::string encoder;
    bool gpuPath = false;
    int encW = 0, encH = 0;
    std::string display;
};

class Engine {
public:
    static constexpr int HISTORY = 120;
    ~Engine();
    void start();
    void stop();
    bool running() const { return thread_.joinable(); }

    void setSettings(const Settings& s);
    Settings settings();

    EngineState state() const { return state_; }
    PhoneInfo phone();
    EngineStats stats();
    void history(std::vector<float>& latency, std::vector<float>& fps);
    std::vector<std::string> logs();
    bool aoaDriverMissing() { std::lock_guard<std::mutex> lk(m_); return aoaDriverMissing_; }
    void retryAoa() { aoaRetry_ = true; }

private:
    void threadMain();
    void log(const char* fmt, ...);
    struct Session;
    friend struct Session;

    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> aoaRetry_{false};
    std::atomic<EngineState> state_{EngineState::Stopped};

    std::mutex m_;
    Settings settings_;
    std::atomic<uint32_t> settingsVersion_{1};
    PhoneInfo phone_;
    EngineStats stats_;
    std::deque<float> latHist_, fpsHist_;
    std::deque<std::string> logs_;
    bool aoaDriverMissing_ = false;
};
