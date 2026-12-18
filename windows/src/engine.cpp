#include "engine.h"
#include <winsock2.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <memory>

#include "adb.h"
#include "aoa.h"
#include "capture.h"
#include "encoder.h"
#include "input.h"
#include "net.h"
#include "protocol.h"
#include "vdisplay.h"

static int64_t nowUs() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (int64_t)(c.QuadPart * 1000000 / f.QuadPart);
}

static std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static InputInjector::Mode toInjector(InputMode m) {
    return m == InputMode::Mouse ? InputInjector::Mode::Mouse : m == InputMode::None ? InputInjector::Mode::None : InputInjector::Mode::Touch;
}

// ---------------------------------------------------------------------------
Engine::~Engine() { stop(); }

void Engine::start() {
    if (thread_.joinable()) return;
    stop_ = false;
    thread_ = std::thread([this] { threadMain(); });
}

void Engine::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    state_ = EngineState::Stopped;
}

void Engine::setSettings(const Settings& s) {
    std::lock_guard<std::mutex> lk(m_);
    if (s == settings_) return;
    settings_ = s;
    settingsVersion_++;
}

Settings Engine::settings() { std::lock_guard<std::mutex> lk(m_); return settings_; }
PhoneInfo Engine::phone() { std::lock_guard<std::mutex> lk(m_); return phone_; }
EngineStats Engine::stats() { std::lock_guard<std::mutex> lk(m_); return stats_; }

void Engine::history(std::vector<float>& lat, std::vector<float>& fps) {
    std::lock_guard<std::mutex> lk(m_);
    lat.assign(latHist_.begin(), latHist_.end());
    fps.assign(fpsHist_.begin(), fpsHist_.end());
}

std::vector<std::string> Engine::logs() {
    std::lock_guard<std::mutex> lk(m_);
    return {logs_.begin(), logs_.end()};
}

void Engine::log(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[600];
    snprintf(line, sizeof(line), "%02d:%02d:%02d  %s", st.wHour, st.wMinute, st.wSecond, buf);
    std::lock_guard<std::mutex> lk(m_);
    logs_.push_back(line);
    while (logs_.size() > 300) logs_.pop_front();
    static FILE* f = [] {
        wchar_t p[MAX_PATH];
        if (!GetEnvironmentVariableW(L"APPDATA", p, MAX_PATH)) return (FILE*)nullptr;
        std::wstring dir = std::wstring(p) + L"\\PhoneMonitor";
        CreateDirectoryW(dir.c_str(), nullptr);
        return _wfopen((dir + L"\\log.txt").c_str(), L"w");
    }();
    if (f) { fprintf(f, "%s\n", line); fflush(f); }
}

// ---------------------------------------------------------------------------
// One connected phone. Rebuilds display / encoder in place when settings change,
// without dropping the USB connection.
struct Engine::Session {
    Engine& e;
    Transport& conn;
    int phoneW, phoneH, phoneHz;

    Settings s;
    uint32_t ver = 0;
    VirtualDisplay vd;
    int vdHz = 0;
    std::wstring gdi;
    DesktopCapture cap;
    Encoder enc;
    InputInjector input;

    std::atomic<bool> alive{true};
    std::atomic<bool> forceKey{true};
    std::atomic<uint64_t> sent{0}, acked{0};
    std::mutex latM;
    double latSum = 0, latMax = 0, decSum = 0;
    int latN = 0, decN = 0;

    Session(Engine& en, Transport& c, int w, int h, int hz) : e(en), conn(c), phoneW(w), phoneH(h), phoneHz(hz) {}

    void targetSize(int& w, int& h) const { resolveResolution(s, phoneW, phoneH, w, h); }

    bool buildDisplay() {
        enc.close(); // encoder may hold textures of the capture device
        cap.release();
        gdi.clear();
        auto mons = listMonitors();
        if (s.extend) {
            int w, h;
            targetSize(w, h);
            vdHz = std::max(s.fps, 60);
            if (vd.open()) {
                gdi = vd.create((uint32_t)w, (uint32_t)h, (uint32_t)vdHz);
                if (!gdi.empty()) e.log("Tạo màn hình ảo %s %dx%d @%dHz", narrow(gdi).c_str(), w, h, vdHz);
            }
            if (gdi.empty()) {
                e.log("Không tạo được màn hình ảo (thiếu driver SudoVDA) -> dùng màn phụ có sẵn");
                for (auto& m : mons) if (!m.primary) { gdi = m.gdiName; break; }
            }
        } else {
            vd.destroy();
            if (s.mirrorDisplay >= 0 && s.mirrorDisplay < (int)mons.size()) gdi = mons[s.mirrorDisplay].gdiName;
            else for (auto& m : mons) if (m.primary) { gdi = m.gdiName; break; }
            e.log("Nhân bản màn hình %s", narrow(gdi).c_str());
        }
        if (gdi.empty()) return false;
        for (int i = 0; i < 50 && alive && !e.stop_; i++) {
            if (cap.init(gdi)) {
                input.setTarget(cap.desktopRect);
                int tw, th;
                targetSize(tw, th);
                int cw = cap.width, ch = cap.height;
                if (cap.rotation == 90 || cap.rotation == 270) std::swap(cw, ch);
                if (s.extend && (cw != tw || ch != th))
                    e.log("Cảnh báo: Windows giữ %dx%d thay vì %dx%d", cw, ch, tw, th);
                if (cap.rotation) e.log("Màn hình xoay %d° (điện thoại tự xoay lại)", cap.rotation);
                return true;
            }
            Sleep(100);
        }
        e.log("Không capture được %s", narrow(gdi).c_str());
        return false;
    }

    bool openEncoder() {
        EncoderConfig ec;
        ec.srcW = cap.width; ec.srcH = cap.height;
        ec.dstW = cap.width; ec.dstH = cap.height;
        int tw, th;
        targetSize(tw, th);
        if (cap.rotation == 90 || cap.rotation == 270) std::swap(tw, th); // compare in native orientation
        double k = std::min((double)tw / cap.width, (double)th / cap.height);
        if (k < 1.0) { ec.dstW = (int)(cap.width * k); ec.dstH = (int)(cap.height * k); }
        ec.fps = s.fps;
        ec.bitrateKbps = s.bitrateMbps * 1000;
        ec.hevc = s.hevc;
        ec.latencyMode = (int)s.latency;
        if (!enc.open(ec, cap.device())) { e.log("Không mở được encoder nào!"); return false; }
        e.log("Encoder %s [%s] %dx%d->%dx%d %dfps %dMbps", enc.name().c_str(), enc.isGpu() ? "GPU zero-copy" : "CPU",
              ec.srcW, ec.srcH, enc.config().dstW, enc.config().dstH, s.fps, s.bitrateMbps);
        {
            std::lock_guard<std::mutex> lk(e.m_);
            e.stats_.encoder = enc.name();
            e.stats_.gpuPath = enc.isGpu();
            e.stats_.encW = enc.config().dstW;
            e.stats_.encH = enc.config().dstH;
            e.stats_.display = narrow(gdi);
        }
        return sendVideoConfig();
    }

    bool sendVideoConfig() {
        uint8_t cfg[11];
        cfg[0] = s.hevc ? 1 : 0;
        proto::put32(cfg + 1, (uint32_t)enc.config().dstW);
        proto::put32(cfg + 5, (uint32_t)enc.config().dstH);
        cfg[9] = (uint8_t)s.orientation;
        cfg[10] = (uint8_t)(cap.rotation / 90); // display rotation of the frames
        forceKey = true;
        sent = 0; acked = 0;
        return conn.send(proto::MSG_VIDEO_CONFIG, cfg, sizeof(cfg));
    }

    // Applies new settings. Returns false if the pipeline could not be rebuilt.
    bool applySettings(const Settings& n) {
        Settings o = s;
        s = n;
        bool first = ver == 0;
        if (!first && n.transport != o.transport) return false; // reconnect via new transport
        int ow = 0, oh = 0, nw = 0, nh = 0;
        { Settings t = s; s = o; targetSize(ow, oh); s = t; targetSize(nw, nh); }
        bool display = first || n.extend != o.extend || (!n.extend && n.mirrorDisplay != o.mirrorDisplay) ||
                       (n.extend && (nw != ow || nh != oh || n.fps > vdHz));
        bool encoder = display || n.fps != o.fps || n.bitrateMbps != o.bitrateMbps || n.hevc != o.hevc ||
                       n.latency != o.latency || nw != ow || nh != oh;
        if (first || n.input != o.input) {
            input.stop();
            input.init(toInjector(n.input));
            if (cap.width) input.setTarget(cap.desktopRect);
        }
        if (display && !buildDisplay()) return false;
        if (encoder) { if (!openEncoder()) return false; }
        else if (n.orientation != o.orientation) { if (!sendVideoConfig()) return false; }
        return true;
    }

    void run() {
        input.init(toInjector(InputMode::None));
        ver = 0;
        {
            Settings n = e.settings();
            uint32_t v = e.settingsVersion_;
            if (!applySettings(n)) return;
            ver = v;
        }

        std::thread rx([this] {
            uint8_t type;
            std::vector<uint8_t> p;
            std::vector<TouchPoint> pts;
            while (alive && conn.recv(type, p)) {
                if (type == proto::MSG_TOUCH && !p.empty()) {
                    int n = p[0];
                    if ((int)p.size() < 1 + n * 6) continue;
                    pts.resize(n);
                    for (int i = 0; i < n; i++) {
                        const uint8_t* q = &p[1 + i * 6];
                        pts[i] = {q[0], q[1], proto::get16(q + 2), proto::get16(q + 4)};
                    }
                    input.onTouch(pts.data(), n);
                } else if (type == proto::MSG_REQ_IDR) {
                    forceKey = true;
                } else if (type == proto::MSG_FRAME_ACK && p.size() >= 8) {
                    uint64_t pts = ((uint64_t)proto::get32(&p[0]) << 32) | proto::get32(&p[4]);
                    double lat = (nowUs() - (int64_t)pts) / 1000.0;
                    if (lat >= 0 && lat < 5000) {
                        std::lock_guard<std::mutex> lk(latM);
                        latSum += lat; latN++;
                        latMax = std::max(latMax, lat);
                        if (p.size() >= 12) {
                            uint32_t dec = proto::get32(&p[8]);
                            if (dec > 0 && dec < 2000000) { decSum += dec / 1000.0; decN++; }
                        }
                    }
                    acked++;
                }
            }
            alive = false;
        });

        int64_t lastEnc = 0, capT = nowUs(), statT = nowUs(), encSum = 0, blockedSince = 0;
        int lostCount = 0, statTick = 0;
        uint64_t statFrames = 0, statBytes = 0;
        bool pending = true;
        auto sendPacket = [&](const uint8_t* d, size_t n, int64_t pts, bool key) {
            static FILE* dump = [] {
                wchar_t v[8], p[MAX_PATH];
                if (!GetEnvironmentVariableW(L"PM_DUMP", v, 8) || !GetEnvironmentVariableW(L"APPDATA", p, MAX_PATH)) return (FILE*)nullptr;
                return _wfopen((std::wstring(p) + L"\\PhoneMonitor\\dump.h264").c_str(), L"wb");
            }();
            if (dump) { fwrite(d, 1, n, dump); fflush(dump); }
            uint8_t h[9];
            proto::put64(h, (uint64_t)pts);
            h[8] = key ? 1 : 0;
            statBytes += n;
            return conn.send(proto::MSG_VIDEO_FRAME, h, 9, d, (uint32_t)n);
        };

        while (alive && !e.stop_) {
            if (e.aoaRetry_) break; // user asked to retry AOA: drop the fallback ADB session
            // live settings
            uint32_t v = e.settingsVersion_;
            if (v != ver) {
                ver = v;
                if (!applySettings(e.settings())) break;
                pending = true;
            }
            const int64_t interval = 1000000 / std::max(1, s.fps);
            const uint64_t maxInflight = s.latency == LatencyMode::Ultra ? 3 : s.latency == LatencyMode::Balanced ? 4 : 6;

            int64_t now = nowUs();
            int timeout = (pending || s.constantFps) ? (int)std::max<int64_t>(0, (lastEnc + interval - now) / 1000) : 50;
            int r = cap.next(timeout);
            if (r < 0) {
                int ow = cap.width, oh = cap.height, orot = cap.rotation;
                ID3D11Device* oldDev = cap.device();
                if (++lostCount <= 3 || lostCount % 50 == 0) e.log("Mất capture (Windows đổi chế độ màn hình) x%d -> khởi tạo lại", lostCount);
                while (alive && !e.stop_ && !cap.init(gdi)) Sleep(200);
                if (!alive || e.stop_) break;
                input.setTarget(cap.desktopRect);
                bool devChanged = enc.isGpu() && cap.device() != oldDev;
                if ((cap.width != ow || cap.height != oh || devChanged) && !openEncoder()) break;
                if (cap.rotation != orot && !(cap.width != ow || cap.height != oh || devChanged) && !sendVideoConfig()) break;
                forceKey = true;
                pending = true;
                continue;
            }
            if (r == 1) { pending = true; capT = nowUs(); }
            now = nowUs();
            // constant FPS: re-send the last frame on schedule so the phone gets a steady cadence
            bool repeat = false;
            if (!pending && s.constantFps && cap.hasFrame() && now - lastEnc >= interval - 1000) { pending = true; repeat = true; }

            // flow control: never queue more than N frames between PC and phone screen
            bool blocked = sent - acked >= maxInflight;
            if (blocked) {
                if (!blockedSince) blockedSince = now;
                if (now - blockedSince > 250000) { acked.store(sent.load()); forceKey = true; blocked = false; }
            } else {
                blockedSince = 0;
            }

            bool key = forceKey.load();
            if ((pending || key) && cap.hasFrame() && !blocked && (key || now - lastEnc >= interval - 1000)) {
                forceKey = false;
                int64_t t0 = nowUs();
                int64_t pts = (pending && !repeat) ? capT : t0;
                bool ok = enc.isGpu()
                    ? enc.encodeGpu([this](ID3D11Texture2D* t, unsigned sub) { cap.copyTo(t, sub); }, pts, key, sendPacket)
                    : enc.encode(cap.readCpu(), cap.pitch(), pts, key, sendPacket);
                if (!ok) break;
                encSum += nowUs() - t0;
                sent++;
                lastEnc = now;
                pending = false;
                statFrames++;
            }

            if (now - statT >= 500000) {
                double sec = (now - statT) / 1e6;
                double lat = 0, lmax = 0, dec = 0;
                {
                    std::lock_guard<std::mutex> lk(latM);
                    if (latN) lat = latSum / latN;
                    if (decN) dec = decSum / decN;
                    lmax = latMax;
                    latSum = 0; latN = 0; latMax = 0; decSum = 0; decN = 0;
                }
                EngineStats snap;
                {
                    std::lock_guard<std::mutex> lk(e.m_);
                    e.stats_.fps = (float)(statFrames / sec);
                    e.stats_.mbps = (float)(statBytes * 8 / sec / 1e6);
                    e.stats_.encodeMs = statFrames ? (float)(encSum / 1000.0 / statFrames) : 0.f;
                    if (lat > 0) { e.stats_.latencyMs = (float)lat; e.stats_.latencyMaxMs = (float)lmax; }
                    if (dec > 0) e.stats_.decodeMs = (float)dec;
                    e.latHist_.push_back(e.stats_.latencyMs);
                    e.fpsHist_.push_back(e.stats_.fps);
                    while ((int)e.latHist_.size() > HISTORY) e.latHist_.pop_front();
                    while ((int)e.fpsHist_.size() > HISTORY) e.fpsHist_.pop_front();
                    snap = e.stats_;
                }
                statT = now; statFrames = 0; statBytes = 0; encSum = 0;
                if (++statTick % 20 == 0) // log() takes e.m_ itself -> must be outside the lock
                    e.log("[stats] %.0f fps, trễ %.0f ms (giải mã %.0f), %.1f Mbps, inflight %llu", snap.fps, snap.latencyMs,
                          snap.decodeMs, snap.mbps, (unsigned long long)(sent - acked));
            }
        }
        alive = false;
        conn.close();
        if (rx.joinable()) rx.join();
        input.stop();
        enc.close();
        cap.releaseDevice();
        vd.destroy();
    }
};

// ---------------------------------------------------------------------------
void Engine::threadMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    log("Khởi động engine");
    Adb adb;
    bool adbInited = false;
    const uint16_t port = proto::LOCAL_PORT;
    bool deviceReady = false, forceInstall = false, waitedMsg = false, versionMismatch = false;
    int mismatchCount = 0;
    int failures = 0;
    std::string lastAoaMsg;
    int lastTransport = -1;
    int aoaDriverMisses = 0;
    int aoaHelloFails = 0;
    bool aoaFallback = false; // AOA chosen but driver missing -> stream over ADB meanwhile

    auto setupDevice = [&]() -> bool {
        if (!adbInited) {
            adbInited = adb.init(L"", L"");
            if (!adbInited) { log("Không tìm thấy adb.exe (đặt cạnh PhoneMonitor.exe)"); return false; }
        }
        std::string out;
        adb.run(L"get-state", &out, 5000);
        if (out.rfind("device", 0) != 0) return false;
        adb.run(L"shell pm path com.phonemonitor", &out, 10000);
        if (forceInstall || out.find("package:") == std::string::npos) {
            log("Cài app lên điện thoại...");
            if (adb.run(L"install -r \"" + exeDir() + L"\\PhoneMonitor.apk\"", &out, 120000) != 0) {
                // different signing key (e.g. app built on another PC) -> uninstall and retry
                if (out.find("INSTALL_FAILED_UPDATE_INCOMPATIBLE") != std::string::npos ||
                    out.find("signatures do not match") != std::string::npos) {
                    log("Chữ ký app cũ khác -> gỡ và cài lại");
                    adb.run(L"uninstall com.phonemonitor", nullptr, 60000);
                    if (adb.run(L"install \"" + exeDir() + L"\\PhoneMonitor.apk\"", &out, 120000) != 0) {
                        log("Cài APK thất bại: %s", out.c_str());
                        return false;
                    }
                } else {
                    log("Cài APK thất bại: %s", out.c_str());
                    return false;
                }
            }
            forceInstall = false;
        }
        wchar_t fwd[128];
        swprintf(fwd, 128, L"forward tcp:%u localabstract:phonemonitor", port);
        if (adb.run(fwd, &out, 10000) != 0) return false;
        adb.run(L"shell am start -n com.phonemonitor/.MainActivity", &out, 10000);
        adb.run(L"shell getprop ro.product.model", &out, 5000);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        std::lock_guard<std::mutex> lk(m_);
        phone_.model = out;
        return true;
    };

    while (!stop_) {
        const int wanted = settings().transport;
        if (wanted != lastTransport) {
            lastTransport = wanted;
            aoaFallback = false;
            aoaDriverMisses = 0;
            deviceReady = false;
            waitedMsg = false;
            lastAoaMsg.clear();
            log(wanted == 1 ? "Chế độ kết nối: USB trực tiếp (AOA)" : "Chế độ kết nối: ADB (USB-C)");
            if (wanted == 1) {
                // Release Windows WinUSB handle if adb.exe is holding the phone
                if (!adbInited) adbInited = adb.init(L"", L"");
                if (adbInited) { adb.run(L"kill-server", nullptr, 5000); adbInited = false; }
            }
        }
        if (aoaRetry_.exchange(false)) { aoaFallback = false; aoaDriverMisses = 0; lastAoaMsg.clear(); log("Thử lại AOA..."); }
        const int tr = (wanted == 1 && !aoaFallback) ? 1 : 0;
        {
            std::lock_guard<std::mutex> lk(m_);
            aoaDriverMissing_ = aoaFallback;
        }

        std::unique_ptr<Transport> conn;
        if (tr == 1) {
            state_ = EngineState::WaitingDevice;
            auto aoa = std::make_unique<AoaConnection>();
            std::string msg, model;
            if (!aoa->connect(msg, model)) {
                if (msg != lastAoaMsg) { log("%s", msg.c_str()); lastAoaMsg = msg; }
                if (aoa->needDriver && ++aoaDriverMisses >= 3) {
                    aoaFallback = true;
                    log("Tạm dùng ADB để vẫn lên hình. Cài driver WinUSB rồi bấm lại 'USB trực tiếp (AOA)'.");
                    continue;
                }
                for (int i = 0; i < 8 && !stop_ && settings().transport == 1; i++) Sleep(100);
                continue;
            }
            aoaDriverMisses = 0;
            lastAoaMsg.clear();
            if (!model.empty()) { std::lock_guard<std::mutex> lk(m_); phone_.model = model; }
            log("Đã mở USB Accessory (AOA): %s", model.empty() ? "Android" : model.c_str());
            aoa->drainInput();
            aoa->send(proto::MSG_PC_HELLO, nullptr, 0);
            state_ = EngineState::Connecting;
            conn = std::move(aoa);
        } else {
            if (!deviceReady) {
                state_ = EngineState::WaitingDevice;
                deviceReady = setupDevice();
                if (!deviceReady) {
                    if (!waitedMsg) log("Chờ điện thoại: cắm USB-C, bật USB debugging");
                    waitedMsg = true;
                    for (int i = 0; i < 10 && !stop_ && settings().transport == wanted; i++) Sleep(100);
                    continue;
                }
                log("Đã thấy điện thoại %s", phone().model.c_str());
                failures = 0;
            }
            state_ = EngineState::Connecting;
            auto tcp = std::make_unique<Connection>();
            if (!tcp->connectTo("127.0.0.1", port)) {
                if (++failures % 10 == 0) deviceReady = false;
                for (int i = 0; i < 3 && !stop_; i++) Sleep(100);
                continue;
            }
            conn = std::move(tcp);
        }

        int w = 0, h = 0, hz = 60;
        conn->setRecvTimeout(tr == 1 ? 4000 : 2000);
        uint8_t type = 0;
        std::vector<uint8_t> p;
        bool ok = conn->recv(type, p) && type == proto::MSG_HELLO && p.size() >= 18;
        if (ok) {
            uint16_t ver = proto::get16(&p[0]);
            w = (int)proto::get32(&p[2]);
            h = (int)proto::get32(&p[6]);
            uint32_t mhz = proto::get32(&p[10]);
            hz = (int)((mhz + 500) / 1000);
            std::lock_guard<std::mutex> lk(m_);
            phone_.w = w; phone_.h = h; phone_.hz = mhz / 1000.f; phone_.dpi = (int)proto::get32(&p[14]);
            if (ver != proto::VERSION) {
                ok = false;
                versionMismatch = true;
            }
        }
        if (versionMismatch) {
            versionMismatch = false;
            if (tr == 1) {
                log("App trên điện thoại khác phiên bản -> hãy chuyển tạm sang ADB để tự cập nhật APK hoặc cài PhoneMonitor.apk mới.");
                for (int i = 0; i < 50 && !stop_; i++) Sleep(100);
            } else {
                if (++mismatchCount <= 1) {
                    log("App trên điện thoại khác phiên bản -> cài lại");
                    forceInstall = true;
                    deviceReady = false;
                } else if (mismatchCount == 2) {
                    log("Lỗi: PhoneMonitor.apk đi kèm không khớp phiên bản app Windows. Hãy dùng đúng bộ file của cùng bản phát hành.");
                }
                if (mismatchCount >= 2) for (int i = 0; i < 100 && !stop_; i++) Sleep(100);
            }
        }
        if (!ok) {
            if (tr == 1 && ++aoaHelloFails >= 2) {
                aoaHelloFails = 0;
                conn->close();
                // App not running on the phone (e.g. just reinstalled). AOA mode still exposes ADB if
                // USB debugging is on, so use it only to launch the app; otherwise ask the user.
                std::string out;
                if (!adbInited) adbInited = adb.init(L"", L"");
                if (adbInited && adb.run(L"get-state", &out, 5000) == 0 && out.rfind("device", 0) == 0) {
                    log("App trên điện thoại chưa chạy -> mở app qua ADB");
                    adb.run(L"shell am start -n com.phonemonitor/.MainActivity", nullptr, 10000);
                    Sleep(1500);
                    adb.run(L"kill-server", nullptr, 5000); // release the device for libusb
                    adbInited = false;
                } else {
                    log("App trên điện thoại chưa chạy -> hãy mở app PhoneMonitor trên điện thoại (bấm OK nếu hỏi quyền USB)");
                }
                for (int i = 0; i < 20 && !stop_; i++) Sleep(100);
                continue;
            }
            conn->close();
            if (tr == 0 && ++failures % 10 == 0) deviceReady = false;
            for (int i = 0; i < 3 && !stop_; i++) Sleep(100);
            continue;
        }
        conn->setRecvTimeout(0);
        failures = 0;
        aoaHelloFails = 0;
        mismatchCount = 0;
        log("Đã kết nối (%s): %dx%d @%dHz", tr == 1 ? "AOA" : "ADB", w, h, hz);
        state_ = EngineState::Streaming;
        {
            Session sess(*this, *conn, w, h, hz);
            sess.run();
        }
        {
            std::lock_guard<std::mutex> lk(m_);
            stats_ = EngineStats{};
        }
        log("Mất kết nối");
        deviceReady = false;
        waitedMsg = false;
        for (int i = 0; i < 5 && !stop_; i++) Sleep(100);
    }
    if (adbInited) {
        wchar_t fwd[64];
        swprintf(fwd, 64, L"forward --remove tcp:%u", port);
        adb.run(fwd, nullptr, 5000);
    }
    state_ = EngineState::Stopped;
    log("Đã dừng");
}
