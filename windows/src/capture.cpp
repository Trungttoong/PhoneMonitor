#include "capture.h"
#include <d3d10.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

using Microsoft::WRL::ComPtr;

static std::wstring friendlyNameFor(const std::wstring& gdiName) {
    UINT32 pc = 0, mc = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pc, &mc) != ERROR_SUCCESS) return L"";
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pc);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mc);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pc, paths.data(), &mc, modes.data(), nullptr) != ERROR_SUCCESS) return L"";
    for (UINT32 i = 0; i < pc; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sn{};
        sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sn.header.size = sizeof(sn);
        sn.header.adapterId = paths[i].sourceInfo.adapterId;
        sn.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&sn.header) != ERROR_SUCCESS || gdiName != sn.viewGdiDeviceName) continue;
        DISPLAYCONFIG_TARGET_DEVICE_NAME tn{};
        tn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        tn.header.size = sizeof(tn);
        tn.header.adapterId = paths[i].targetInfo.adapterId;
        tn.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&tn.header) == ERROR_SUCCESS) return tn.monitorFriendlyDeviceName;
    }
    return L"";
}

std::vector<MonitorInfo> listMonitors() {
    std::vector<MonitorInfo> res;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return res;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; SUCCEEDED(factory->EnumAdapters1(a, &adapter)); a++) {
        DXGI_ADAPTER_DESC1 ad{};
        adapter->GetDesc1(&ad);
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; SUCCEEDED(adapter->EnumOutputs(o, &output)); o++) {
            DXGI_OUTPUT_DESC od{};
            output->GetDesc(&od);
            if (!od.AttachedToDesktop) continue;
            MonitorInfo m;
            m.gdiName = od.DeviceName;
            m.adapterName = ad.Description;
            m.rect = od.DesktopCoordinates;
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(od.Monitor, &mi)) m.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            m.friendlyName = friendlyNameFor(m.gdiName);
            res.push_back(m);
        }
    }
    return res;
}

// ---------------------------------------------------------------------------
void DesktopCapture::release() {
    dup_.Reset();
    gpuDesktop_.Reset();
    staging_.Reset();
    cursorStaging_.Reset();
    haveDesktop_ = false;
}

void DesktopCapture::releaseDevice() {
    release();
    ctx_.Reset();
    dev_.Reset();
}

bool DesktopCapture::init(const std::wstring& gdiName) {
    release();
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    ComPtr<IDXGIAdapter1> adapter, foundAdapter;
    ComPtr<IDXGIOutput> output, foundOutput;
    for (UINT a = 0; !foundOutput && SUCCEEDED(factory->EnumAdapters1(a, &adapter)); a++) {
        for (UINT o = 0; SUCCEEDED(adapter->EnumOutputs(o, &output)); o++) {
            DXGI_OUTPUT_DESC od{};
            output->GetDesc(&od);
            if (gdiName == od.DeviceName) {
                foundAdapter = adapter;
                foundOutput = output;
                desktopRect = od.DesktopCoordinates;
                break;
            }
        }
    }
    if (!foundOutput) return false;

    DXGI_ADAPTER_DESC1 ad{};
    foundAdapter->GetDesc1(&ad);
    bool sameAdapter = dev_ && ad.AdapterLuid.LowPart == luid_.LowPart && ad.AdapterLuid.HighPart == luid_.HighPart;
    if (!sameAdapter) {
        ctx_.Reset();
        dev_.Reset();
        D3D_FEATURE_LEVEL fl;
        HRESULT hr = D3D11CreateDevice(foundAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
                                       D3D11_SDK_VERSION, &dev_, &fl, &ctx_);
        if (FAILED(hr))
            hr = D3D11CreateDevice(foundAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                   D3D11_SDK_VERSION, &dev_, &fl, &ctx_);
        if (FAILED(hr)) return false;
        luid_ = ad.AdapterLuid;
        // capture + FFmpeg/NVENC share this device
        ComPtr<ID3D10Multithread> mt;
        if (SUCCEEDED(ctx_.As(&mt))) mt->SetMultithreadProtected(TRUE);
    }

    ComPtr<IDXGIOutput1> out1;
    if (FAILED(foundOutput.As(&out1))) return false;
    if (FAILED(out1->DuplicateOutput(dev_.Get(), &dup_))) return false;
    DXGI_OUTDUPL_DESC dd{};
    dup_->GetDesc(&dd);
    // ModeDesc is the rotated (desktop) size, but the acquired texture is in native (unrotated) orientation;
    // keep width/height = native texture size. The phone rotates on display.
    rotation = dd.Rotation == DXGI_MODE_ROTATION_ROTATE90 ? 90 : dd.Rotation == DXGI_MODE_ROTATION_ROTATE180 ? 180
             : dd.Rotation == DXGI_MODE_ROTATION_ROTATE270 ? 270 : 0;
    width = (int)dd.ModeDesc.Width;
    height = (int)dd.ModeDesc.Height;
    if (rotation == 90 || rotation == 270) std::swap(width, height);

    D3D11_TEXTURE2D_DESC td{};
    td.Width = width;
    td.Height = height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, &gpuDesktop_))) return false;
    return true;
}

int DesktopCapture::next(int timeoutMs) {
    if (!dup_) return -1;
    DXGI_OUTDUPL_FRAME_INFO fi{};
    ComPtr<IDXGIResource> res;
    HRESULT hr = dup_->AcquireNextFrame((UINT)timeoutMs, &fi, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return 0;
    if (FAILED(hr)) return -1;

    bool changed = false;
    if (fi.LastPresentTime.QuadPart != 0 && res) {
        ComPtr<ID3D11Texture2D> tex;
        if (SUCCEEDED(res.As(&tex))) {
            D3D11_TEXTURE2D_DESC d{};
            tex->GetDesc(&d);
            if ((int)d.Width == width && (int)d.Height == height) {
                ctx_->CopyResource(gpuDesktop_.Get(), tex.Get()); // GPU -> GPU, ~0.1 ms
                haveDesktop_ = true;
                changed = true;
            }
        }
    }
    if (fi.LastMouseUpdateTime.QuadPart != 0) {
        ptrVisible_ = fi.PointerPosition.Visible != 0;
        ptrPos_ = fi.PointerPosition.Position;
        changed = true;
    }
    if (fi.PointerShapeBufferSize > 0) {
        ptrShape_.resize(fi.PointerShapeBufferSize);
        UINT req = 0;
        if (FAILED(dup_->GetFramePointerShape(fi.PointerShapeBufferSize, ptrShape_.data(), &req, &ptrInfo_))) ptrShape_.clear();
        changed = true;
    }
    res.Reset();
    dup_->ReleaseFrame();
    return haveDesktop_ && changed ? 1 : 0;
}

POINT DesktopCapture::toNative(int x, int y) const {
    const int wr = desktopRect.right - desktopRect.left, hr = desktopRect.bottom - desktopRect.top;
    switch (rotation) {
    case 90: return {y, wr - 1 - x};
    case 180: return {wr - 1 - x, hr - 1 - y};
    case 270: return {hr - 1 - y, x};
    default: return {x, y};
    }
}

void DesktopCapture::copyTo(ID3D11Texture2D* dst, UINT sub) {
    ctx_->CopySubresourceRegion(dst, sub, 0, 0, 0, gpuDesktop_.Get(), 0, nullptr);
    if (!ptrVisible_ || ptrShape_.empty()) return;

    int pw = (int)ptrInfo_.Width, ph = (int)ptrInfo_.Height;
    if (ptrInfo_.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME) ph /= 2;
    // bounding box of the cursor in native frame coordinates
    POINT c[4] = {toNative(ptrPos_.x, ptrPos_.y), toNative(ptrPos_.x + pw - 1, ptrPos_.y),
                  toNative(ptrPos_.x, ptrPos_.y + ph - 1), toNative(ptrPos_.x + pw - 1, ptrPos_.y + ph - 1)};
    int x0 = c[0].x, x1 = c[0].x, y0 = c[0].y, y1 = c[0].y;
    for (auto& q : c) { x0 = std::min(x0, (int)q.x); x1 = std::max(x1, (int)q.x); y0 = std::min(y0, (int)q.y); y1 = std::max(y1, (int)q.y); }
    x0 = std::max(0, x0); y0 = std::max(0, y0);
    x1 = std::min(width, x1 + 1); y1 = std::min(height, y1 + 1);
    if (x1 <= x0 || y1 <= y0) return;
    int w = x1 - x0, h = y1 - y0;

    // Read back only the small area under the cursor, blend on CPU, write it into the encoder texture.
    D3D11_TEXTURE2D_DESC cd{};
    if (cursorStaging_) cursorStaging_->GetDesc(&cd);
    if (!cursorStaging_ || (int)cd.Width < w || (int)cd.Height < h) {
        cursorStaging_.Reset();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = std::max(w, 256);
        td.Height = std::max(h, 256);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, &cursorStaging_))) return;
    }
    D3D11_BOX box{(UINT)x0, (UINT)y0, 0, (UINT)x1, (UINT)y1, 1};
    ctx_->CopySubresourceRegion(cursorStaging_.Get(), 0, 0, 0, 0, gpuDesktop_.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx_->Map(cursorStaging_.Get(), 0, D3D11_MAP_READ, 0, &m))) return;
    cursorBuf_.resize((size_t)w * h * 4);
    for (int y = 0; y < h; y++) memcpy(&cursorBuf_[(size_t)y * w * 4], (uint8_t*)m.pData + (size_t)m.RowPitch * y, (size_t)w * 4);
    ctx_->Unmap(cursorStaging_.Get(), 0);
    blendCursor((uint32_t*)cursorBuf_.data(), w, x0, y0, w, h);
    ctx_->UpdateSubresource(dst, sub, &box, cursorBuf_.data(), (UINT)w * 4, 0);
}

const uint8_t* DesktopCapture::readCpu() {
    if (!staging_) {
        D3D11_TEXTURE2D_DESC td{};
        gpuDesktop_->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        td.BindFlags = 0;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, &staging_))) return nullptr;
    }
    cpu_.resize((size_t)width * height * 4);
    ctx_->CopyResource(staging_.Get(), gpuDesktop_.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &m))) return nullptr;
    size_t row = (size_t)width * 4;
    if (m.RowPitch == row) memcpy(cpu_.data(), m.pData, row * height);
    else for (int y = 0; y < height; y++) memcpy(&cpu_[row * y], (uint8_t*)m.pData + (size_t)m.RowPitch * y, row);
    ctx_->Unmap(staging_.Get(), 0);
    if (ptrVisible_ && !ptrShape_.empty()) blendCursor((uint32_t*)cpu_.data(), width, 0, 0, width, height);
    return cpu_.data();
}

// buf covers the native frame rectangle [ox, ox+w) x [oy, oy+h)
void DesktopCapture::blendCursor(uint32_t* buf, int pitchPx, int ox, int oy, int w, int h) const {
    const int pw = (int)ptrInfo_.Width;
    int ph = (int)ptrInfo_.Height;
    if (ptrInfo_.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME) ph /= 2;
    for (int y = 0; y < ph; y++) {
        for (int x = 0; x < pw; x++) {
            POINT n = toNative(ptrPos_.x + x, ptrPos_.y + y);
            int dx = n.x - ox, dy = n.y - oy;
            if (dx < 0 || dx >= w || dy < 0 || dy >= h) continue;
            uint32_t& d = buf[(size_t)dy * pitchPx + dx];
            switch (ptrInfo_.Type) {
            case DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR: {
                uint32_t s = *(const uint32_t*)&ptrShape_[(size_t)y * ptrInfo_.Pitch + x * 4];
                uint32_t a = s >> 24;
                if (a == 255) d = s;
                else if (a) {
                    uint32_t r = (((s >> 16) & 255) * a + ((d >> 16) & 255) * (255 - a)) / 255;
                    uint32_t g = (((s >> 8) & 255) * a + ((d >> 8) & 255) * (255 - a)) / 255;
                    uint32_t b = ((s & 255) * a + (d & 255) * (255 - a)) / 255;
                    d = 0xFF000000 | (r << 16) | (g << 8) | b;
                }
                break;
            }
            case DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR: {
                uint32_t s = *(const uint32_t*)&ptrShape_[(size_t)y * ptrInfo_.Pitch + x * 4];
                if ((s >> 24) == 0) d = 0xFF000000 | (s & 0xFFFFFF);
                else d = 0xFF000000 | ((d ^ s) & 0xFFFFFF);
                break;
            }
            case DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME: {
                uint8_t bit = (uint8_t)(0x80 >> (x % 8));
                bool andM = (ptrShape_[(size_t)y * ptrInfo_.Pitch + x / 8] & bit) != 0;
                bool xorM = (ptrShape_[(size_t)(y + ph) * ptrInfo_.Pitch + x / 8] & bit) != 0;
                uint32_t v = (d & (andM ? 0xFFFFFFFF : 0xFF000000)) ^ (xorM ? 0x00FFFFFF : 0);
                d = v | 0xFF000000;
                break;
            }
            }
        }
    }
}
