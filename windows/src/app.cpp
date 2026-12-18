// PhoneMonitor GUI - dùng điện thoại Android làm màn hình rời qua USB-C
#include <winsock2.h>
#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <timeapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include "capture.h"
#include "engine.h"
#include "settings.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {
constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT ID_TRAY_OPEN = 1001, ID_TRAY_TOGGLE_MODE = 1002, ID_TRAY_STARTSTOP = 1003, ID_TRAY_EXIT = 1004;
UINT g_taskbarCreated = 0;

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
UINT g_resizeW = 0, g_resizeH = 0;

HWND g_hwnd = nullptr;
NOTIFYICONDATAW g_nid{};
HICON g_icon = nullptr;
bool g_visible = true;
bool g_quit = false;

Engine g_engine;
Settings g_set;
ImFont* g_fontBold = nullptr;
float g_scale = 1.f;

const ImVec4 ACCENT(0.30f, 0.56f, 1.00f, 1.0f);
const ImVec4 GOOD(0.30f, 0.85f, 0.50f, 1.0f);
const ImVec4 WARN(1.00f, 0.75f, 0.25f, 1.0f);
const ImVec4 BAD(1.00f, 0.38f, 0.38f, 1.0f);
const ImVec4 MUTED(0.58f, 0.62f, 0.70f, 1.0f);

// ---------------------------------------------------------------- D3D
void createRT() {
    ID3D11Texture2D* bb = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv);
    bb->Release();
}
void cleanupRT() { if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; } }

bool createDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    D3D_FEATURE_LEVEL fl;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
                                               &g_swap, &g_dev, &fl, &g_ctx);
    if (hr == DXGI_ERROR_UNSUPPORTED)
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap,
                                           &g_dev, &fl, &g_ctx);
    if (FAILED(hr)) return false;
    createRT();
    return true;
}

void cleanupDevice() {
    cleanupRT();
    if (g_swap) g_swap->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
}

// ---------------------------------------------------------------- icon + tray
HICON makeIcon() {
    const int S = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = S;
    bi.bV5Height = -S;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000; bi.bV5GreenMask = 0x0000FF00; bi.bV5BlueMask = 0x000000FF; bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    uint32_t* px = (uint32_t*)bits;
    auto inRound = [](int x, int y, int x0, int y0, int x1, int y1, int r) {
        if (x < x0 || x > x1 || y < y0 || y > y1) return false;
        int cx = std::clamp(x, x0 + r, x1 - r), cy = std::clamp(y, y0 + r, y1 - r);
        return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
    };
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            uint32_t c = 0;
            if (inRound(x, y, 1, 6, 30, 25, 5)) c = 0xFF4D8FFF;            // phone body (landscape)
            if (inRound(x, y, 5, 9, 26, 22, 2)) c = 0xFF0E1A33;            // screen
            if (inRound(x, y, 8, 12, 15, 19, 1)) c = 0xFF7FB2FF;           // window on screen
            if (inRound(x, y, 17, 12, 23, 15, 1)) c = 0xFF7FB2FF;
            px[y * S + x] = c;
        }
    HBITMAP mask = CreateBitmap(S, S, 1, 1, nullptr);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

void addTray() {
    g_nid = {};
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = g_icon;
    wcscpy_s(g_nid.szTip, L"PhoneMonitor");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void setTrayTip(const std::wstring& tip) {
    wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
    g_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void showWindow(bool show) {
    g_visible = show;
    if (show) {
        ShowWindow(g_hwnd, SW_SHOW);
        if (IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
        SetForegroundWindow(g_hwnd);
    } else {
        ShowWindow(g_hwnd, SW_HIDE);
    }
}

void applySettings() {
    g_engine.setSettings(g_set);
    saveSettings(g_set);
}

void trayMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_TRAY_OPEN, L"Mở PhoneMonitor");
    AppendMenuW(m, MF_STRING, ID_TRAY_TOGGLE_MODE, g_set.extend ? L"Chuyển sang Nhân bản" : L"Chuyển sang Mở rộng");
    AppendMenuW(m, MF_STRING, ID_TRAY_STARTSTOP, g_engine.running() ? L"Tạm dừng" : L"Bắt đầu");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_TRAY_EXIT, L"Thoát");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, p.x, p.y, 0, g_hwnd, nullptr);
    DestroyMenu(m);
}

LRESULT WINAPI wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    if (msg == g_taskbarCreated && g_taskbarCreated) { addTray(); return 0; }
    switch (msg) {
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) return 0;
        g_resizeW = LOWORD(lp);
        g_resizeH = HIWORD(lp);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize = {(LONG)(820 * g_scale), (LONG)(560 * g_scale)};
        return 0;
    }
    case WM_DPICHANGED: {
        const RECT* r = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CLOSE:
        if (g_set.minimizeToTray) showWindow(false);
        else { g_quit = true; DestroyWindow(hwnd); }
        return 0;
    case WM_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) showWindow(true);
        else if (LOWORD(lp) == WM_RBUTTONUP) trayMenu();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_TRAY_OPEN: showWindow(true); break;
        case ID_TRAY_TOGGLE_MODE: g_set.extend = !g_set.extend; applySettings(); break;
        case ID_TRAY_STARTSTOP: if (g_engine.running()) g_engine.stop(); else g_engine.start(); break;
        case ID_TRAY_EXIT: g_quit = true; DestroyWindow(hwnd); break;
        }
        return 0;
    case WM_APP + 2: // second instance asked us to show
        showWindow(true);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- UI helpers
void applyTheme() {
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 0;
    st.ChildRounding = 10;
    st.FrameRounding = 7;
    st.GrabRounding = 7;
    st.PopupRounding = 8;
    st.FramePadding = ImVec2(10, 7);
    st.ItemSpacing = ImVec2(10, 9);
    st.WindowPadding = ImVec2(16, 14);
    st.ChildBorderSize = 1;
    st.FrameBorderSize = 0;
    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.067f, 0.075f, 0.098f, 1);
    c[ImGuiCol_ChildBg] = ImVec4(0.098f, 0.110f, 0.141f, 1);
    c[ImGuiCol_PopupBg] = ImVec4(0.110f, 0.122f, 0.157f, 1);
    c[ImGuiCol_Border] = ImVec4(0.18f, 0.20f, 0.25f, 1);
    c[ImGuiCol_Text] = ImVec4(0.92f, 0.94f, 0.97f, 1);
    c[ImGuiCol_TextDisabled] = MUTED;
    c[ImGuiCol_FrameBg] = ImVec4(0.14f, 0.155f, 0.20f, 1);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.20f, 0.26f, 1);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.20f, 0.23f, 0.30f, 1);
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.155f, 0.20f, 1);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.20f, 0.23f, 0.30f, 1);
    c[ImGuiCol_ButtonActive] = ImVec4(0.24f, 0.28f, 0.37f, 1);
    c[ImGuiCol_SliderGrab] = ACCENT;
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.45f, 0.67f, 1, 1);
    c[ImGuiCol_CheckMark] = ACCENT;
    c[ImGuiCol_Header] = ImVec4(0.16f, 0.18f, 0.24f, 1);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.20f, 0.23f, 0.30f, 1);
    c[ImGuiCol_HeaderActive] = ImVec4(0.24f, 0.28f, 0.37f, 1);
    c[ImGuiCol_PlotLines] = ACCENT;
    c[ImGuiCol_PlotHistogram] = ACCENT;
    c[ImGuiCol_Separator] = ImVec4(0.18f, 0.20f, 0.25f, 1);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
}

void sectionTitle(const char* t) {
    ImGui::Dummy(ImVec2(0, 2));
    ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
    ImGui::PushFont(g_fontBold, 12.5f);
    ImGui::TextUnformatted(t);
    ImGui::PopFont();
    ImGui::PopStyleColor();
}

// Segmented control. Returns true when the selection changed.
bool segmented(const char* id, int* sel, const char* const* items, int n, const bool* disabled = nullptr) {
    bool changed = false;
    ImGui::PushID(id);
    float avail = ImGui::GetContentRegionAvail().x;
    float spacing = 4 * g_scale;
    float w = (avail - spacing * (n - 1)) / n;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing, 0));
    for (int i = 0; i < n; i++) {
        if (i) ImGui::SameLine();
        bool on = *sel == i;
        bool dis = disabled && disabled[i];
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ACCENT);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.40f, 0.64f, 1, 1));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ACCENT);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        }
        if (dis) ImGui::BeginDisabled();
        if (ImGui::Button(items[i], ImVec2(w, 0)) && !on) { *sel = i; changed = true; }
        if (dis) ImGui::EndDisabled();
        if (on) ImGui::PopStyleColor(4);
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

void label(const char* t, const char* hint = nullptr) {
    ImGui::TextUnformatted(t);
    if (hint) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
        ImGui::TextUnformatted(hint);
        ImGui::PopStyleColor();
    }
}

void statCard(const char* id, const char* title, const char* value, const char* unit, ImVec4 color, float w) {
    ImGui::BeginChild(id, ImVec2(w, 92 * g_scale), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::PushFont(g_fontBold, 32.f);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(value);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 14 * g_scale);
    ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
    ImGui::TextUnformatted(unit);
    ImGui::PopStyleColor();
    ImGui::EndChild();
}

ImVec4 latencyColor(float ms) { return ms <= 0 ? MUTED : ms < 35 ? GOOD : ms < 70 ? WARN : BAD; }

// ---------------------------------------------------------------- main UI
void drawSettings(const PhoneInfo& ph) {
    sectionTitle("KẾT NỐI");
    int tr = g_set.transport;
    const char* trs[] = {"ADB (USB-C)", "USB trực tiếp (AOA)"};
    if (segmented("transport", &tr, trs, 2)) { g_set.transport = tr; applySettings(); }
    if (tr == 1) {
        if (g_engine.aoaDriverMissing()) {
            ImGui::PushStyleColor(ImGuiCol_Text, WARN);
            ImGui::TextWrapped("Windows chưa có driver WinUSB cho chế độ AOA, đang tạm dùng ADB. Cài 1 lần bằng Zadig:");
            ImGui::PopStyleColor();
            ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
            ImGui::TextWrapped("1. Options -> List All Devices\n2. Chọn \"Android Accessory Interface (Interface 0)\"\n3. Chọn WinUSB -> Install Driver\n4. Bấm lại \"USB trực tiếp (AOA)\"");
            ImGui::PopStyleColor();
            if (ImGui::Button("Mở trang tải Zadig")) ShellExecuteW(nullptr, L"open", L"https://zadig.akeo.ie/", nullptr, nullptr, SW_SHOWNORMAL);
            ImGui::SameLine();
            if (ImGui::Button("Thử lại AOA")) g_engine.retryAoa();
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
            ImGui::TextWrapped("Truyền USB thô bỏ qua ADB. Lần đầu cần cài driver WinUSB (Zadig) và bấm \"Luôn mở\" trên điện thoại.");
            ImGui::PopStyleColor();
        }
    }

    sectionTitle("HIỂN THỊ");
    label("Chế độ");
    int mode = g_set.extend ? 0 : 1;
    const char* modes[] = {"Mở rộng (màn rời)", "Nhân bản"};
    if (segmented("mode", &mode, modes, 2)) { g_set.extend = mode == 0; applySettings(); }

    label("Hướng màn hình");
    int orient = g_set.orientation;
    const char* orients[] = {"Ngang", "Dọc", "Dọc 180°"};
    if (segmented("orient", &orient, orients, 3)) { g_set.orientation = orient; applySettings(); }

    if (!g_set.extend) {
        label("Màn hình nguồn");
        static std::vector<MonitorInfo> mons;
        static double lastEnum = -10;
        if (ImGui::GetTime() - lastEnum > 3) { mons = listMonitors(); lastEnum = ImGui::GetTime(); }
        std::string cur = "Màn hình chính";
        if (g_set.mirrorDisplay >= 0 && g_set.mirrorDisplay < (int)mons.size()) {
            char b[128];
            auto& m = mons[g_set.mirrorDisplay];
            snprintf(b, sizeof(b), "Màn %d  (%ldx%ld)", g_set.mirrorDisplay + 1, m.rect.right - m.rect.left, m.rect.bottom - m.rect.top);
            cur = b;
        }
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##src", cur.c_str())) {
            if (ImGui::Selectable("Màn hình chính", g_set.mirrorDisplay < 0)) { g_set.mirrorDisplay = -1; applySettings(); }
            for (int i = 0; i < (int)mons.size(); i++) {
                char b[160];
                auto& m = mons[i];
                snprintf(b, sizeof(b), "Màn %d  %ldx%ld%s", i + 1, m.rect.right - m.rect.left, m.rect.bottom - m.rect.top, m.primary ? "  (chính)" : "");
                if (ImGui::Selectable(b, g_set.mirrorDisplay == i)) { g_set.mirrorDisplay = i; applySettings(); }
            }
            ImGui::EndCombo();
        }
    }

    // resolution
    static const int heights[] = {0, 1440, 1080, 900, 720, -1};
    static const char* resNames[] = {"Gốc", "1440p", "1080p", "900p", "720p", "Tùy chỉnh"};
    int resSel = 2;
    for (int i = 0; i < 6; i++) if (heights[i] == g_set.resHeight) resSel = i;
    bool resDis[6] = {};
    for (int i = 1; i < 5; i++) resDis[i] = ph.h > 0 && heights[i] >= ph.h;
    char resHint[64] = "";
    if (ph.h > 0 || g_set.resHeight < 0) {
        int w, h;
        resolveResolution(g_set, ph.w > 0 ? ph.w : 1920, ph.h > 0 ? ph.h : 1080, w, h);
        snprintf(resHint, sizeof(resHint), "  %d x %d", w, h);
    }
    label("Độ phân giải", resHint);
    if (segmented("res", &resSel, resNames, 6, resDis)) { g_set.resHeight = heights[resSel]; applySettings(); }

    if (g_set.resHeight < 0) {
        // custom W x H (landscape basis), applied with a button so typing does not rebuild the display
        static int cw = 0, ch = 0;
        static bool keepAspect = true, init = false;
        if (!init) { cw = g_set.customW; ch = g_set.customH; init = true; }
        const double aspect = ph.h > 0 ? (double)ph.w / ph.h : 16.0 / 9.0;
        float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2 - ImGui::CalcTextSize("x").x) / 2;
        ImGui::SetNextItemWidth(half);
        if (ImGui::InputInt("##cw", &cw, 8, 64) && keepAspect) ch = (int)(cw / aspect + 0.5);
        ImGui::SameLine();
        ImGui::TextUnformatted("x");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(half);
        if (ImGui::InputInt("##ch", &ch, 2, 36) && keepAspect) cw = (int)(ch * aspect + 0.5);
        cw = std::clamp(cw, 640, 4096);
        ch = std::clamp(ch, 360, 4096);
        if (ImGui::Checkbox("Giữ tỉ lệ màn điện thoại", &keepAspect) && keepAspect) ch = (int)(cw / aspect + 0.5);
        ImGui::SameLine();
        bool dirty = cw != g_set.customW || ch != g_set.customH;
        if (!dirty) ImGui::BeginDisabled();
        float bw = 90 * g_scale;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - bw));
        if (ImGui::Button("Áp dụng", ImVec2(bw, 0))) {
            g_set.customW = cw;
            g_set.customH = ch;
            applySettings();
        }
        if (!dirty) ImGui::EndDisabled();
        ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
        ImGui::TextWrapped("Nhập theo chiều ngang (rộng x cao). Khác tỉ lệ điện thoại thì sẽ có viền đen.");
        ImGui::PopStyleColor();
    }

    // fps
    static const int fpsVals[] = {30, 60, 90, 120};
    static const char* fpsNames[] = {"30", "60", "90", "120"};
    int fpsSel = -1;
    for (int i = 0; i < 4; i++) if (fpsVals[i] == g_set.fps) fpsSel = i;
    char fpsHint[64] = "";
    if (ph.hz > 0 && g_set.fps > ph.hz + 1) snprintf(fpsHint, sizeof(fpsHint), "  (màn điện thoại chỉ %.0f Hz)", ph.hz);
    label("Khung hình / giây", fpsHint);
    if (segmented("fps", &fpsSel, fpsNames, 4)) { g_set.fps = fpsVals[fpsSel]; applySettings(); }

    sectionTitle("ĐỘ TRỄ & CHẤT LƯỢNG");
    label("Ưu tiên");
    int lat = (int)g_set.latency;
    const char* lats[] = {"Siêu thấp", "Cân bằng", "Chất lượng"};
    if (segmented("lat", &lat, lats, 3)) { g_set.latency = (LatencyMode)lat; applySettings(); }
    static const char* latDesc[] = {"Tối đa 3 khung trên đường truyền, encoder nhanh nhất",
                                    "Tối đa 4 khung, encoder cân bằng",
                                    "Tối đa 6 khung, encoder chất lượng cao, chữ nét hơn khi đổi cảnh"};
    ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
    ImGui::TextWrapped("%s", latDesc[lat]);
    ImGui::PopStyleColor();

    if (ImGui::Checkbox("Khóa FPS đều", &g_set.constantFps)) applySettings();
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
    ImGui::TextUnformatted(g_set.constantFps ? "gửi đều liên tục, mượt nhất" : "chỉ gửi khi màn hình đổi, tiết kiệm pin");
    ImGui::PopStyleColor();

    static int br = 30;
    static bool brEditing = false;
    if (!brEditing) br = g_set.bitrateMbps;
    label("Bitrate");
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderInt("##br", &br, 5, 100, "%d Mbps");
    brEditing = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) { g_set.bitrateMbps = br; applySettings(); }

    label("Codec");
    int codec = g_set.hevc ? 1 : 0;
    const char* codecs[] = {"H.264", "HEVC (H.265)"};
    if (segmented("codec", &codec, codecs, 2)) { g_set.hevc = codec == 1; applySettings(); }

    sectionTitle("ĐIỀU KHIỂN");
    label("Chạm trên điện thoại");
    int in = (int)g_set.input;
    const char* ins[] = {"Cảm ứng", "Chuột", "Tắt"};
    if (segmented("input", &in, ins, 3)) { g_set.input = (InputMode)in; applySettings(); }

    sectionTitle("ỨNG DỤNG");
    if (ImGui::Checkbox("Khởi động cùng Windows (chạy ngầm, cắm là lên hình)", &g_set.autostart)) {
        setAutostart(g_set.autostart);
        saveSettings(g_set);
    }
    if (ImGui::Checkbox("Bấm X thì thu nhỏ xuống khay hệ thống", &g_set.minimizeToTray)) saveSettings(g_set);
    if (ImGui::Button("Khôi phục mặc định")) {
        bool a = g_set.autostart;
        g_set = Settings{};
        g_set.autostart = a;
        applySettings();
    }
}

void drawStats(const PhoneInfo& ph, EngineState state) {
    EngineStats s = g_engine.stats();
    bool live = state == EngineState::Streaming && s.encW > 0;

    // phone line
    ImGui::PushFont(g_fontBold, 17.f);
    ImGui::TextUnformatted(ph.model.empty() ? "Chưa có điện thoại" : ph.model.c_str());
    ImGui::PopFont();
    if (ph.w > 0) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
        ImGui::Text("  %d x %d  ·  %.0f Hz  ·  %d dpi", ph.w, ph.h, ph.hz, ph.dpi);
        ImGui::PopStyleColor();
    }

    float avail = ImGui::GetContentRegionAvail().x;
    float sp = ImGui::GetStyle().ItemSpacing.x;
    float cw = (avail - sp * 3) / 4;
    char v[32];
    snprintf(v, sizeof(v), live && s.latencyMs > 0 ? "%.0f" : "--", s.latencyMs);
    statCard("c1", "Độ trễ", v, "ms", live ? latencyColor(s.latencyMs) : MUTED, cw);
    ImGui::SameLine();
    snprintf(v, sizeof(v), live ? "%.0f" : "--", s.fps);
    statCard("c2", "FPS", v, live ? "" : "", live ? ImVec4(1, 1, 1, 1) : MUTED, cw);
    ImGui::SameLine();
    snprintf(v, sizeof(v), live ? "%.1f" : "--", s.mbps);
    statCard("c3", "Băng thông", v, "Mbps", live ? ImVec4(1, 1, 1, 1) : MUTED, cw);
    ImGui::SameLine();
    snprintf(v, sizeof(v), live ? "%.1f" : "--", s.encodeMs);
    statCard("c4", "Mã hóa", v, "ms", live ? ImVec4(1, 1, 1, 1) : MUTED, cw);

    if (live && s.latencyMs > 0) {
        // where does the time go?
        float net = std::max(0.f, s.latencyMs - s.encodeMs - s.decodeMs);
        ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
        ImGui::Text("Phân tích độ trễ:  mã hóa PC %.1f ms  +  truyền USB & chờ %.1f ms  +  giải mã điện thoại %.1f ms",
                    s.encodeMs, net, s.decodeMs);
        ImGui::PopStyleColor();
    }

    std::vector<float> lat, fps;
    g_engine.history(lat, fps);
    float maxLat = 50;
    for (float x : lat) maxLat = std::max(maxLat, x * 1.2f);
    char ov[64];
    snprintf(ov, sizeof(ov), "Độ trễ (60 giây)  đỉnh %.0f ms", live ? s.latencyMaxMs : 0.f);
    ImGui::PushStyleColor(ImGuiCol_PlotLines, live ? latencyColor(s.latencyMs) : MUTED);
    ImGui::PlotLines("##lat", lat.empty() ? nullptr : lat.data(), (int)lat.size(), 0, ov, 0, maxLat, ImVec2(-1, 90 * g_scale));
    ImGui::PopStyleColor();
    float maxFps = (float)std::max(60, g_set.fps) * 1.1f;
    ImGui::PlotLines("##fps", fps.empty() ? nullptr : fps.data(), (int)fps.size(), 0,
                     g_set.constantFps ? "FPS" : "FPS (chỉ gửi khi màn hình thay đổi)", 0, maxFps,
                     ImVec2(-1, 70 * g_scale));

    if (live) {
        ImGui::PushStyleColor(ImGuiCol_Text, s.gpuPath ? GOOD : WARN);
        ImGui::Text(s.gpuPath ? "● GPU zero-copy" : "● CPU (đang scale ở chế độ nhân bản hoặc GPU không hỗ trợ)");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
        ImGui::Text("Encoder: %s   ·   Truyền: %d x %d   ·   Nguồn: %s", s.encoder.c_str(), s.encW, s.encH, s.display.c_str());
        ImGui::PopStyleColor();
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
        ImGui::TextWrapped("Cắm điện thoại bằng cáp USB-C, bật Tùy chọn nhà phát triển -> Gỡ lỗi USB, bấm \"Cho phép\" trên điện thoại. "
                           "App sẽ tự cài và tự lên hình.");
        ImGui::PopStyleColor();
    }

    ImGui::Dummy(ImVec2(0, 4));
    sectionTitle("NHẬT KÝ");
    ImGui::BeginChild("log", ImVec2(-1, -1), ImGuiChildFlags_Borders);
    auto logs = g_engine.logs();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.75f, 0.78f, 0.84f, 1));
    for (auto& l : logs) ImGui::TextUnformatted(l.c_str());
    ImGui::PopStyleColor();
    static size_t lastCount = 0;
    if (logs.size() != lastCount) { ImGui::SetScrollHereY(1.0f); lastCount = logs.size(); }
    ImGui::EndChild();
}

void drawUI() {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus);
    EngineState state = g_engine.state();
    PhoneInfo ph = g_engine.phone();

    // header
    ImGui::PushFont(g_fontBold, 24.f);
    ImGui::TextUnformatted("PhoneMonitor");
    ImGui::PopFont();
    ImGui::SameLine();
    const char* st = "Đã dừng";
    ImVec4 sc = MUTED;
    switch (state) {
    case EngineState::WaitingDevice: st = "Đang chờ điện thoại"; sc = WARN; break;
    case EngineState::Connecting: st = "Đang kết nối..."; sc = WARN; break;
    case EngineState::Streaming: st = "Đang truyền hình"; sc = GOOD; break;
    default: break;
    }
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6 * g_scale);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float r = 5 * g_scale;
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + r + 4 * g_scale, p.y + ImGui::GetTextLineHeight() / 2), r, ImGui::GetColorU32(sc));
    ImGui::Dummy(ImVec2(r * 2 + 8 * g_scale, 0));
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, sc);
    ImGui::TextUnformatted(st);
    ImGui::PopStyleColor();

    const char* btn = g_engine.running() ? "Tạm dừng" : "Bắt đầu";
    float bw = 120 * g_scale;
    ImGui::SameLine(ImGui::GetWindowWidth() - bw - ImGui::GetStyle().WindowPadding.x);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 6 * g_scale);
    if (!g_engine.running()) {
        ImGui::PushStyleColor(ImGuiCol_Button, ACCENT);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.40f, 0.64f, 1, 1));
    }
    if (ImGui::Button(btn, ImVec2(bw, 0))) {
        if (g_engine.running()) g_engine.stop(); else g_engine.start();
    }
    if (!g_engine.running()) ImGui::PopStyleColor(2);
    ImGui::Dummy(ImVec2(0, 2));

    float leftW = std::max(380.f * g_scale, ImGui::GetContentRegionAvail().x * 0.42f);
    ImGui::BeginChild("settings", ImVec2(leftW, -1), ImGuiChildFlags_Borders);
    drawSettings(ph);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("stats", ImVec2(-1, -1), ImGuiChildFlags_Borders);
    drawStats(ph, state);
    ImGui::EndChild();
    ImGui::End();

    static double lastTip = 0;
    if (ImGui::GetTime() - lastTip > 1) {
        lastTip = ImGui::GetTime();
        std::wstring tip = L"PhoneMonitor - ";
        EngineStats s = g_engine.stats();
        wchar_t b[96];
        if (state == EngineState::Streaming) swprintf(b, 96, L"đang truyền, %.0f ms, %.0f fps", s.latencyMs, s.fps);
        else wcscpy_s(b, state == EngineState::Stopped ? L"đã dừng" : L"chờ điện thoại");
        setTrayTip(tip + b);
    }
}
} // namespace

// ---------------------------------------------------------------- entry
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool startHidden = cmdLine && wcsstr(cmdLine, L"--minimized");

    HANDLE single = CreateMutexW(nullptr, TRUE, L"PhoneMonitor.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(L"PhoneMonitorWnd", nullptr);
        if (other) PostMessageW(other, WM_APP + 2, 0, 0);
        return 0;
    }
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    timeBeginPeriod(1);

    g_set = loadSettings();
    g_engine.setSettings(g_set);
    g_icon = makeIcon();
    g_scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, wndProc, 0, 0, inst, g_icon, LoadCursor(nullptr, IDC_ARROW), nullptr, nullptr, L"PhoneMonitorWnd", g_icon};
    RegisterClassExW(&wc);
    int ww = (int)(1080 * g_scale), wh = (int)(720 * g_scale);
    g_hwnd = CreateWindowW(wc.lpszClassName, L"PhoneMonitor", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, ww, wh, nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

    if (!createDevice(g_hwnd)) {
        MessageBoxW(nullptr, L"Không khởi tạo được Direct3D 11", L"PhoneMonitor", MB_ICONERROR);
        return 1;
    }
    addTray();
    if (startHidden) g_visible = false;
    else { ShowWindow(g_hwnd, SW_SHOWDEFAULT); UpdateWindow(g_hwnd); }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGuiStyle& style = ImGui::GetStyle();
    applyTheme();
    style.FontSizeBase = 15.0f;
    style.ScaleAllSizes(g_scale);
    style.FontScaleDpi = g_scale;
    ImFont* regular = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf");
    if (!regular) io.Fonts->AddFontDefault();
    g_fontBold = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeuib.ttf");
    if (!g_fontBold) g_fontBold = regular ? regular : io.Fonts->Fonts[0];

    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    g_engine.start();

    const float clear[4] = {0.067f, 0.075f, 0.098f, 1};
    while (!g_quit) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) g_quit = true;
        }
        if (g_quit) break;
        if (!g_visible || IsIconic(g_hwnd)) {
            // hidden: keep the tray tooltip fresh, use ~no CPU
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 250, QS_ALLINPUT);
            static DWORD lastTip = 0;
            if (GetTickCount() - lastTip > 2000) {
                lastTip = GetTickCount();
                EngineStats s = g_engine.stats();
                wchar_t b[128];
                if (g_engine.state() == EngineState::Streaming) swprintf(b, 128, L"PhoneMonitor - đang truyền, %.0f ms, %.0f fps", s.latencyMs, s.fps);
                else wcscpy_s(b, L"PhoneMonitor - chờ điện thoại");
                setTrayTip(b);
            }
            continue;
        }
        if (g_resizeW) {
            cleanupRT();
            g_swap->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeW = g_resizeH = 0;
            createRT();
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        drawUI();
        ImGui::Render();
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swap->Present(1, 0);
        // UI does not need more than ~30 fps; keep GPU free for capture/encode
        Sleep(16);
    }

    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    g_engine.stop(); // removes virtual display
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    cleanupDevice();
    if (g_hwnd && IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
    timeEndPeriod(1);
    ReleaseMutex(single);
    return 0;
}
