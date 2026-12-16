#pragma once
#include <cstdint>
#include <functional>
#include <string>

struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct AVBufferRef;
struct SwsContext;
struct ID3D11Device;
struct ID3D11Texture2D;

struct EncoderConfig {
    int srcW = 0, srcH = 0; // captured BGRA size
    int dstW = 0, dstH = 0; // encoded size (scaled if different)
    int fps = 60;
    int bitrateKbps = 30000;
    bool hevc = false;
    int latencyMode = 0;      // 0 ultra-low, 1 balanced, 2 quality
    std::string forceEncoder; // e.g. "h264_nvenc"
};

class Encoder {
public:
    ~Encoder();
    // gpuDevice: if set and no scaling is needed, try zero-copy D3D11 input (NVENC / AMF) first.
    bool open(const EncoderConfig& cfg, ID3D11Device* gpuDevice = nullptr);
    void close();
    // Called for every produced packet: (data, size, pts_us, keyframe). Return false to abort.
    using PacketCb = std::function<bool(const uint8_t*, size_t, int64_t, bool)>;
    using FillFn = std::function<void(ID3D11Texture2D*, unsigned)>;
    // CPU path
    bool encode(const uint8_t* bgra, int pitch, int64_t ptsUs, bool forceKey, const PacketCb& cb);
    // GPU path: fill() copies the frame into the encoder-owned texture slice
    bool encodeGpu(const FillFn& fill, int64_t ptsUs, bool forceKey, const PacketCb& cb);
    bool isGpu() const { return hwFrames_ != nullptr; }
    const std::string& name() const { return name_; }
    const EncoderConfig& config() const { return cfg_; }

private:
    bool tryOpen(const char* name, ID3D11Device* gpu);
    bool initHw(ID3D11Device* dev);
    void freeHw();
    void setupContext(AVCodecContext* c, const std::string& name);
    bool sendAndReceive(AVFrame* f, int64_t ptsUs, bool forceKey, const PacketCb& cb);
    EncoderConfig cfg_;
    std::string name_;
    AVCodecContext* ctx_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVFrame* hwFrame_ = nullptr;
    AVPacket* pkt_ = nullptr;
    SwsContext* sws_ = nullptr;
    AVBufferRef* hwDevice_ = nullptr;
    AVBufferRef* hwFrames_ = nullptr;
    bool directRgb_ = false;
};
