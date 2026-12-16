#include "encoder.h"
#include <d3d11.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

Encoder::~Encoder() { close(); }

void Encoder::freeHw() {
    if (hwFrames_) av_buffer_unref(&hwFrames_);
    if (hwDevice_) av_buffer_unref(&hwDevice_);
}

void Encoder::close() {
    if (ctx_) avcodec_free_context(&ctx_);
    if (frame_) av_frame_free(&frame_);
    if (hwFrame_) av_frame_free(&hwFrame_);
    if (pkt_) av_packet_free(&pkt_);
    if (sws_) { sws_freeContext(sws_); sws_ = nullptr; }
    freeHw();
    name_.clear();
}

static bool supportsFmt(const AVCodecContext* ctx, const AVCodec* codec, AVPixelFormat f) {
    const void* cfgs = nullptr;
    int n = 0;
    if (avcodec_get_supported_config(ctx, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &cfgs, &n) < 0 || !cfgs) return false;
    const AVPixelFormat* fmts = (const AVPixelFormat*)cfgs;
    for (int i = 0; i < n; i++) if (fmts[i] == f) return true;
    return false;
}

bool Encoder::initHw(ID3D11Device* dev) {
    freeHw();
    hwDevice_ = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!hwDevice_) return false;
    auto* dc = (AVHWDeviceContext*)hwDevice_->data;
    auto* d3d = (AVD3D11VADeviceContext*)dc->hwctx;
    ID3D11DeviceContext* imm = nullptr;
    dev->GetImmediateContext(&imm); // AddRef'd, released by FFmpeg
    dev->AddRef();
    d3d->device = dev;
    d3d->device_context = imm;
    if (av_hwdevice_ctx_init(hwDevice_) < 0) { freeHw(); return false; }

    hwFrames_ = av_hwframe_ctx_alloc(hwDevice_);
    if (!hwFrames_) { freeHw(); return false; }
    auto* fc = (AVHWFramesContext*)hwFrames_->data;
    fc->format = AV_PIX_FMT_D3D11;
    fc->sw_format = AV_PIX_FMT_BGRA;
    fc->width = cfg_.dstW;
    fc->height = cfg_.dstH;
    fc->initial_pool_size = 8;
    auto* fh = (AVD3D11VAFramesContext*)fc->hwctx;
    fh->BindFlags = D3D11_BIND_RENDER_TARGET;
    if (av_hwframe_ctx_init(hwFrames_) < 0) { freeHw(); return false; }
    return true;
}

void Encoder::setupContext(AVCodecContext* c, const std::string& n) {
    const int64_t br = (int64_t)cfg_.bitrateKbps * 1000;
    c->width = cfg_.dstW;
    c->height = cfg_.dstH;
    c->time_base = AVRational{1, 1000000};
    c->framerate = AVRational{cfg_.fps, 1};
    c->bit_rate = br;
    c->rc_max_rate = br;
    // VBV size controls how much a single frame may exceed the average -> latency vs. sharpness on big changes
    const int64_t vbvDiv = cfg_.latencyMode == 0 ? std::max(1, cfg_.fps / 2) : cfg_.latencyMode == 1 ? 8 : 2;
    c->rc_buffer_size = (int)(br / vbvDiv);
    c->gop_size = cfg_.fps * 60; // IDR mostly on demand
    c->max_b_frames = 0;
    c->flags |= AV_CODEC_FLAG_LOW_DELAY;
    c->color_range = AVCOL_RANGE_MPEG;
    c->colorspace = AVCOL_SPC_BT709;
    c->color_primaries = AVCOL_PRI_BT709;
    c->color_trc = AVCOL_TRC_BT709;
    if (!cfg_.hevc) c->profile = AV_PROFILE_H264_HIGH;

    void* p = c->priv_data;
    if (n.find("nvenc") != std::string::npos) {
        av_opt_set(p, "preset", cfg_.latencyMode == 0 ? "p1" : cfg_.latencyMode == 1 ? "p3" : "p5", 0);
        av_opt_set(p, "tune", cfg_.latencyMode == 2 ? "ll" : "ull", 0);
        av_opt_set(p, "zerolatency", "1", 0);
        av_opt_set(p, "rc", "cbr", 0);
        av_opt_set(p, "delay", "0", 0);
        av_opt_set(p, "forced-idr", "1", 0);
        av_opt_set(p, "surfaces", "4", 0);
    } else if (n.find("amf") != std::string::npos) {
        av_opt_set(p, "usage", "ultralowlatency", 0);
        av_opt_set(p, "quality", cfg_.latencyMode == 2 ? "quality" : cfg_.latencyMode == 1 ? "balanced" : "speed", 0);
        av_opt_set(p, "rc", "cbr", 0);
        av_opt_set(p, "forced_idr", "1", 0);
    } else if (n.find("qsv") != std::string::npos) {
        av_opt_set(p, "preset", cfg_.latencyMode == 2 ? "medium" : "veryfast", 0);
        av_opt_set(p, "async_depth", "1", 0);
        av_opt_set(p, "look_ahead", "0", 0);
        av_opt_set(p, "forced_idr", "1", 0);
    } else if (n.find("_mf") != std::string::npos) {
        av_opt_set(p, "hw_encoding", "1", 0);
        av_opt_set(p, "scenario", "display_remoting", 0);
        av_opt_set(p, "rate_control", "cbr", 0);
    }
}

bool Encoder::tryOpen(const char* name, ID3D11Device* gpu) {
    const AVCodec* codec = avcodec_find_encoder_by_name(name);
    if (!codec) return false;
    AVCodecContext* c = avcodec_alloc_context3(codec);
    if (!c) return false;
    std::string n = name;

    if (gpu) {
        if (!supportsFmt(c, codec, AV_PIX_FMT_D3D11) || !initHw(gpu)) { avcodec_free_context(&c); return false; }
        c->pix_fmt = AV_PIX_FMT_D3D11;
        c->hw_frames_ctx = av_buffer_ref(hwFrames_);
    } else {
        const bool scaling = cfg_.srcW != cfg_.dstW || cfg_.srcH != cfg_.dstH;
        AVPixelFormat fmt = AV_PIX_FMT_NONE;
        directRgb_ = false;
        if (!scaling && supportsFmt(c, codec, AV_PIX_FMT_BGR0)) { fmt = AV_PIX_FMT_BGR0; directRgb_ = true; }
        else if (!scaling && supportsFmt(c, codec, AV_PIX_FMT_BGRA)) { fmt = AV_PIX_FMT_BGRA; directRgb_ = true; }
        else if (supportsFmt(c, codec, AV_PIX_FMT_NV12)) fmt = AV_PIX_FMT_NV12;
        else if (supportsFmt(c, codec, AV_PIX_FMT_YUV420P)) fmt = AV_PIX_FMT_YUV420P;
        if (fmt == AV_PIX_FMT_NONE) { avcodec_free_context(&c); return false; }
        c->pix_fmt = fmt;
    }
    setupContext(c, n);

    int r = avcodec_open2(c, codec, nullptr);
    if (r < 0) {
        avcodec_free_context(&c);
        if (gpu) freeHw();
        return false;
    }
    ctx_ = c;
    name_ = name;
    return true;
}

bool Encoder::open(const EncoderConfig& cfg, ID3D11Device* gpuDevice) {
    close();
    cfg_ = cfg;
    cfg_.dstW &= ~1;
    cfg_.dstH &= ~1;
    av_log_set_level(AV_LOG_ERROR);
    const char* base = cfg.hevc ? "hevc" : "h264";
    const bool scaling = cfg_.srcW != cfg_.dstW || cfg_.srcH != cfg_.dstH;

    // 1) zero-copy GPU path
    if (gpuDevice && !scaling) {
        for (const char* hw : {"nvenc", "amf"}) {
            std::string n = std::string(base) + "_" + hw;
            if (!cfg.forceEncoder.empty() && cfg.forceEncoder != n) continue;
            if (tryOpen(n.c_str(), gpuDevice)) break;
        }
    }
    // 2) CPU upload path
    if (!ctx_) {
        std::vector<std::string> names;
        if (!cfg.forceEncoder.empty()) names.push_back(cfg.forceEncoder);
        for (const char* hw : {"nvenc", "amf", "qsv", "mf"}) names.push_back(std::string(base) + "_" + hw);
        for (auto& n : names)
            if (tryOpen(n.c_str(), nullptr)) break;
    }
    if (!ctx_) return false;

    pkt_ = av_packet_alloc();
    if (isGpu()) {
        hwFrame_ = av_frame_alloc();
        return true;
    }
    frame_ = av_frame_alloc();
    frame_->format = ctx_->pix_fmt;
    frame_->width = ctx_->width;
    frame_->height = ctx_->height;
    if (av_frame_get_buffer(frame_, 32) < 0) return false;
    if (!directRgb_) {
        int flags = scaling ? SWS_BICUBIC : SWS_POINT;
        sws_ = sws_getContext(cfg_.srcW, cfg_.srcH, AV_PIX_FMT_BGRA, cfg_.dstW, cfg_.dstH, ctx_->pix_fmt, flags, nullptr, nullptr, nullptr);
        if (!sws_) return false;
        sws_setColorspaceDetails(sws_, sws_getCoefficients(SWS_CS_ITU709), 1, sws_getCoefficients(SWS_CS_ITU709), 0, 0, 1 << 16, 1 << 16);
    }
    return true;
}

static bool hasParamSets(const uint8_t* d, size_t n, bool hevc) {
    for (size_t i = 0; i + 4 < n && i < 256; i++) {
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
            int t = hevc ? (d[i + 3] >> 1) & 0x3F : d[i + 3] & 0x1F;
            if (hevc ? (t == 32 || t == 33) : t == 7) return true;
        }
    }
    return false;
}

bool Encoder::sendAndReceive(AVFrame* f, int64_t ptsUs, bool forceKey, const PacketCb& cb) {
    f->pts = ptsUs;
    f->pict_type = forceKey ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
    if (forceKey) f->flags |= AV_FRAME_FLAG_KEY;
    else f->flags &= ~AV_FRAME_FLAG_KEY;
    if (avcodec_send_frame(ctx_, f) < 0) return false;
    std::vector<uint8_t> tmp;
    for (;;) {
        int r = avcodec_receive_packet(ctx_, pkt_);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
        if (r < 0) return false;
        bool key = (pkt_->flags & AV_PKT_FLAG_KEY) != 0;
        bool ok;
        if (key && ctx_->extradata_size > 0 && !hasParamSets(pkt_->data, pkt_->size, cfg_.hevc)) {
            tmp.assign(ctx_->extradata, ctx_->extradata + ctx_->extradata_size);
            tmp.insert(tmp.end(), pkt_->data, pkt_->data + pkt_->size);
            ok = cb(tmp.data(), tmp.size(), pkt_->pts, key);
        } else {
            ok = cb(pkt_->data, pkt_->size, pkt_->pts, key);
        }
        av_packet_unref(pkt_);
        if (!ok) return false;
    }
    return true;
}

bool Encoder::encode(const uint8_t* bgra, int pitch, int64_t ptsUs, bool forceKey, const PacketCb& cb) {
    if (!ctx_ || isGpu() || !bgra) return false;
    if (av_frame_make_writable(frame_) < 0) return false;
    if (directRgb_) {
        const size_t row = (size_t)cfg_.srcW * 4;
        for (int y = 0; y < cfg_.srcH; y++)
            memcpy(frame_->data[0] + (size_t)frame_->linesize[0] * y, bgra + (size_t)pitch * y, row);
    } else {
        const uint8_t* src[1] = {bgra};
        int srcStride[1] = {pitch};
        sws_scale(sws_, src, srcStride, 0, cfg_.srcH, frame_->data, frame_->linesize);
    }
    return sendAndReceive(frame_, ptsUs, forceKey, cb);
}

bool Encoder::encodeGpu(const FillFn& fill, int64_t ptsUs, bool forceKey, const PacketCb& cb) {
    if (!ctx_ || !isGpu()) return false;
    av_frame_unref(hwFrame_);
    if (av_hwframe_get_buffer(hwFrames_, hwFrame_, 0) < 0) return false;
    auto* tex = (ID3D11Texture2D*)hwFrame_->data[0];
    unsigned slice = (unsigned)(intptr_t)hwFrame_->data[1];
    fill(tex, slice); // MipLevels == 1 -> subresource index == array slice
    bool ok = sendAndReceive(hwFrame_, ptsUs, forceKey, cb);
    av_frame_unref(hwFrame_);
    return ok;
}
