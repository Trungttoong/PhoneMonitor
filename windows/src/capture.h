#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <string>
#include <vector>

struct MonitorInfo {
    std::wstring gdiName;      // \\.\DISPLAY1
    std::wstring friendlyName; // monitor name from EDID
    std::wstring adapterName;
    RECT rect{};               // desktop coordinates (physical pixels)
    bool primary = false;
};

std::vector<MonitorInfo> listMonitors();

// DXGI Desktop Duplication of one output. The latest frame always stays on the GPU
// (gpuDesktop_); the CPU copy is only produced on demand for non-GPU encoders.
class DesktopCapture {
public:
    bool init(const std::wstring& gdiName); // keeps the D3D device if the adapter is unchanged
    void release();                         // duplication + textures (device kept)
    void releaseDevice();
    // 1 = frame or cursor changed, 0 = nothing new, -1 = access lost (call init again)
    int next(int timeoutMs);
    bool hasFrame() const { return haveDesktop_; }

    // GPU path: copy frame + cursor into dst[subresource] (same device). No CPU copy of the frame.
    void copyTo(ID3D11Texture2D* dst, UINT subresource);
    // CPU path: read back frame with cursor composited. Valid until next call.
    const uint8_t* readCpu();
    int pitch() const { return width * 4; }

    ID3D11Device* device() const { return dev_.Get(); }
    int width = 0, height = 0; // native (unrotated) frame size
    int rotation = 0;          // Windows display rotation of this output: 0/90/180/270
    RECT desktopRect{};        // desktop coordinates (rotated), used for touch mapping

private:
    POINT toNative(int x, int y) const; // output-relative desktop point -> native frame pixel
    void blendCursor(uint32_t* buf, int bufPitchPx, int originX, int originY, int w, int h) const;
    Microsoft::WRL::ComPtr<ID3D11Device> dev_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx_;
    LUID luid_{};
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> dup_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> gpuDesktop_;   // last desktop frame (GPU)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;      // full-frame readback (CPU path)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> cursorStaging_; // small readback for cursor area (GPU path)
    std::vector<uint8_t> cpu_, cursorBuf_;
    bool haveDesktop_ = false;
    std::vector<uint8_t> ptrShape_;
    DXGI_OUTDUPL_POINTER_SHAPE_INFO ptrInfo_{};
    bool ptrVisible_ = false;
    POINT ptrPos_{};
};
