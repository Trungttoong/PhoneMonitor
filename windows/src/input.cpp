#include "input.h"
#include "protocol.h"
#include <cstdio>
#include <vector>

InputInjector::~InputInjector() { stop(); }

bool InputInjector::init(Mode mode) {
    mode_ = mode;
    if (mode_ == Mode::Touch) {
        static bool touchReady = InitializeTouchInjection(MAX_CONTACTS, TOUCH_FEEDBACK_DEFAULT) != FALSE;
        if (!touchReady) {
            printf("[input] Touch injection unavailable (%lu), falling back to mouse\n", GetLastError());
            mode_ = Mode::Mouse;
        } else {
            stop_ = false;
            keep_ = std::thread([this] { keepAlive(); });
        }
    }
    return true;
}

void InputInjector::stop() {
    stop_ = true;
    if (keep_.joinable()) keep_.join();
    // release anything still pressed
    std::lock_guard<std::mutex> lk(m_);
    if (mode_ == Mode::Touch) {
        std::vector<POINTER_TOUCH_INFO> v;
        for (int i = 0; i < MAX_CONTACTS; i++) {
            if (!active_[i]) continue;
            POINTER_TOUCH_INFO t{};
            t.pointerInfo.pointerType = PT_TOUCH;
            t.pointerInfo.pointerId = i;
            t.pointerInfo.ptPixelLocation = last_[i];
            t.pointerInfo.pointerFlags = POINTER_FLAG_UP;
            v.push_back(t);
            active_[i] = false;
        }
        if (!v.empty()) InjectTouchInput((UINT32)v.size(), v.data());
    } else if (mode_ == Mode::Mouse && mouseId_ >= 0) {
        mouseAt(last_[0], MOUSEEVENTF_LEFTUP);
        mouseId_ = -1;
    }
}

void InputInjector::setTarget(const RECT& r) {
    std::lock_guard<std::mutex> lk(m_);
    target_ = r;
}

POINT InputInjector::map(uint16_t x, uint16_t y) const {
    LONG w = target_.right - target_.left, h = target_.bottom - target_.top;
    POINT p;
    p.x = target_.left + (LONG)((int64_t)x * (w - 1) / 65535);
    p.y = target_.top + (LONG)((int64_t)y * (h - 1) / 65535);
    return p;
}

void InputInjector::onTouch(const TouchPoint* pts, int n) {
    std::lock_guard<std::mutex> lk(m_);
    if (mode_ == Mode::Touch) injectTouch(pts, n);
    else if (mode_ == Mode::Mouse) injectMouse(pts, n);
}

void InputInjector::injectTouch(const TouchPoint* pts, int n) {
    std::vector<POINTER_TOUCH_INFO> v;
    std::vector<int> ups;
    for (int i = 0; i < n; i++) {
        int id = pts[i].id;
        if (id >= MAX_CONTACTS) continue;
        POINT p = map(pts[i].x, pts[i].y);
        POINTER_TOUCH_INFO t{};
        t.pointerInfo.pointerType = PT_TOUCH;
        t.pointerInfo.pointerId = id;
        t.pointerInfo.ptPixelLocation = p;
        t.touchFlags = TOUCH_FLAG_NONE;
        t.touchMask = TOUCH_MASK_CONTACTAREA;
        t.rcContact = {p.x - 2, p.y - 2, p.x + 2, p.y + 2};
        if (pts[i].state == proto::TOUCH_UP) {
            if (!active_[id]) continue;
            t.pointerInfo.pointerFlags = POINTER_FLAG_UP;
            t.pointerInfo.ptPixelLocation = last_[id];
            t.touchMask = TOUCH_MASK_NONE;
            ups.push_back(id);
        } else if (!active_[id]) {
            t.pointerInfo.pointerFlags = POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
            active_[id] = true;
            last_[id] = p;
        } else {
            t.pointerInfo.pointerFlags = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
            last_[id] = p;
        }
        v.push_back(t);
    }
    if (!v.empty() && !InjectTouchInput((UINT32)v.size(), v.data())) {
        // Windows rejected the frame (state mismatch). Reset everything.
        for (auto& a : active_) a = false;
    }
    for (int id : ups) active_[id] = false;
    lastInject_ = GetTickCount();
}

void InputInjector::keepAlive() {
    // Windows cancels injected contacts that are not updated for a while (long-press would break).
    while (!stop_) {
        Sleep(50);
        std::lock_guard<std::mutex> lk(m_);
        if (GetTickCount() - lastInject_ < 100) continue;
        std::vector<POINTER_TOUCH_INFO> v;
        for (int i = 0; i < MAX_CONTACTS; i++) {
            if (!active_[i]) continue;
            POINTER_TOUCH_INFO t{};
            t.pointerInfo.pointerType = PT_TOUCH;
            t.pointerInfo.pointerId = i;
            t.pointerInfo.ptPixelLocation = last_[i];
            t.pointerInfo.pointerFlags = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
            t.touchMask = TOUCH_MASK_CONTACTAREA;
            t.rcContact = {last_[i].x - 2, last_[i].y - 2, last_[i].x + 2, last_[i].y + 2};
            v.push_back(t);
        }
        if (!v.empty()) {
            if (!InjectTouchInput((UINT32)v.size(), v.data()))
                for (auto& a : active_) a = false;
            lastInject_ = GetTickCount();
        }
    }
}

void InputInjector::mouseAt(POINT p, DWORD extraFlags) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = (LONG)(((int64_t)(p.x - vx) * 65535) / (vw > 1 ? vw - 1 : 1));
    in.mi.dy = (LONG)(((int64_t)(p.y - vy) * 65535) / (vh > 1 ? vh - 1 : 1));
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | extraFlags;
    SendInput(1, &in, sizeof(in));
}

void InputInjector::injectMouse(const TouchPoint* pts, int n) {
    for (int i = 0; i < n; i++) {
        const auto& t = pts[i];
        POINT p = map(t.x, t.y);
        if (mouseId_ < 0 && t.state == proto::TOUCH_DOWN) {
            mouseId_ = t.id;
            last_[0] = p;
            mouseAt(p, MOUSEEVENTF_LEFTDOWN);
        } else if (t.id == mouseId_) {
            if (t.state == proto::TOUCH_UP) {
                mouseAt(last_[0], MOUSEEVENTF_LEFTUP);
                mouseId_ = -1;
            } else {
                last_[0] = p;
                mouseAt(p, 0);
            }
        }
    }
}
