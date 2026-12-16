package com.phonemonitor;

import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.os.Build;
import android.util.Log;
import android.view.Surface;

import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;

/** Low-latency hardware H.264/HEVC decoder rendering straight to a Surface. */
final class VideoDecoder {
    private static final String TAG = "PM.Decoder";

    interface Listener {
        void onFirstFrame();
        void requestKeyFrame();
        void onFrameRendered(long ptsUs, int decodeUs);
    }

    private final Listener listener;
    private Surface surface;
    private MediaCodec codec;
    private Thread outThread;
    private volatile boolean running;
    private boolean hevc;
    private int width, height, rotation;
    private boolean firstRendered;

    VideoDecoder(Listener l) { listener = l; }

    synchronized void setSurface(Surface s) {
        release();
        surface = s;
    }

    synchronized void setConfig(boolean hevc, int w, int h, int rotation) {
        if (codec != null && (hevc != this.hevc || w != width || h != height || rotation != this.rotation)) release();
        this.hevc = hevc;
        this.width = w;
        this.height = h;
        this.rotation = rotation;
    }

    /** Feeds one Annex-B access unit. */
    synchronized void feed(byte[] buf, int off, int len, long ptsUs, boolean key) {
        if (surface == null || width == 0) return;
        if (codec == null) {
            if (!key) { listener.requestKeyFrame(); return; }
            if (!start(buf, off, len)) return;
        }
        try {
            int idx = codec.dequeueInputBuffer(100_000);
            if (idx < 0) {
                // decoder is stuck/behind: dropping would corrupt the stream -> ask for IDR
                Log.w(TAG, "no input buffer, requesting keyframe");
                release();
                listener.requestKeyFrame();
                return;
            }
            ByteBuffer ib = codec.getInputBuffer(idx);
            ib.clear();
            if (ib.capacity() < len) {
                codec.queueInputBuffer(idx, 0, 0, ptsUs, 0);
                release();
                listener.requestKeyFrame();
                return;
            }
            ib.put(buf, off, len);
            synchronized (queuedAt) { queuedAt.put(ptsUs, System.nanoTime()); }
            codec.queueInputBuffer(idx, 0, len, ptsUs, 0);
        } catch (Exception e) {
            Log.e(TAG, "feed failed", e);
            release();
            listener.requestKeyFrame();
        }
    }

    private boolean start(byte[] buf, int off, int len) {
        String mime = hevc ? MediaFormat.MIMETYPE_VIDEO_HEVC : MediaFormat.MIMETYPE_VIDEO_AVC;
        try {
            codec = MediaCodec.createDecoderByType(mime);
            MediaFormat f = baseFormat(mime, buf, off, len);
            applyLowLatency(f, codec, mime);
            try {
                codec.configure(f, surface, null, 0);
            } catch (Exception e) {
                Log.w(TAG, "configure with low-latency keys failed, retrying plain", e);
                codec.release();
                codec = MediaCodec.createDecoderByType(mime);
                codec.configure(baseFormat(mime, buf, off, len), surface, null, 0);
            }
            codec.start();
            Log.i(TAG, "decoder " + codec.getName() + " " + width + "x" + height);
        } catch (Exception e) {
            Log.e(TAG, "cannot start decoder", e);
            if (codec != null) codec.release();
            codec = null;
            return false;
        }
        running = true;
        firstRendered = false;
        final MediaCodec c = codec;
        outThread = new Thread(() -> drain(c), "decoder-out");
        outThread.setPriority(Thread.MAX_PRIORITY);
        outThread.start();
        return true;
    }

    private MediaFormat baseFormat(String mime, byte[] buf, int off, int len) {
        MediaFormat f = MediaFormat.createVideoFormat(mime, width, height);
        if (rotation != 0) f.setInteger(MediaFormat.KEY_ROTATION, rotation); // rotate on render (Surface output)
        extractCsd(f, buf, off, len);
        f.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, Math.max(width * height, 1 << 20));
        return f;
    }

    private static void applyLowLatency(MediaFormat f, MediaCodec c, String mime) {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                MediaCodecInfo.CodecCapabilities caps = c.getCodecInfo().getCapabilitiesForType(mime);
                if (caps.isFeatureSupported(MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency)) {
                    f.setInteger(MediaFormat.KEY_LOW_LATENCY, 1);
                }
            } catch (Exception ignored) { }
        }
        f.setInteger(MediaFormat.KEY_PRIORITY, 0); // realtime
        String n = c.getName().toLowerCase();
        // Vendor specific low-latency switches (same set Moonlight uses)
        if (n.startsWith("c2.qti") || n.startsWith("omx.qcom")) {
            f.setInteger("vendor.qti-ext-dec-picture-order.enable", 1);
            f.setInteger("vendor.qti-ext-dec-low-latency.enable", 1);
        } else if (n.startsWith("c2.exynos") || n.startsWith("omx.exynos")) {
            f.setInteger("vendor.rtc-ext-dec-low-latency.enable", 1);
        } else if (n.startsWith("omx.hisi") || n.startsWith("c2.hisi")) {
            f.setInteger("vendor.hisi-ext-low-latency-video-dec.video-scene-for-low-latency-req", 1);
            f.setInteger("vendor.hisi-ext-low-latency-video-dec.video-scene-for-low-latency-rdy", -1);
        } else if (n.startsWith("omx.amlogic") || n.startsWith("c2.amlogic")) {
            f.setInteger("vendor.low-latency.enable", 1);
        } else if (n.contains("mtk") || n.contains("mediatek")) {
            f.setInteger("vendor.mtk.vdec.lowlatency.mode", 1);
        }
    }

    /** Splits parameter sets out of the first keyframe into csd-0/csd-1. */
    private void extractCsd(MediaFormat f, byte[] b, int off, int len) {
        ByteArrayOutputStream sps = new ByteArrayOutputStream();
        ByteArrayOutputStream pps = new ByteArrayOutputStream();
        int end = off + len;
        int i = nextStart(b, off, end);
        while (i >= 0) {
            int scLen = (i + 3 < end && b[i + 2] == 0) ? 4 : 3;
            int nal = i + scLen;
            int next = nextStart(b, nal, end);
            int nalEnd = next < 0 ? end : next;
            if (nal >= end) break;
            int type = hevc ? (b[nal] >> 1) & 0x3F : b[nal] & 0x1F;
            if (!hevc) {
                if (type == 7) sps.write(b, i, nalEnd - i);
                else if (type == 8) pps.write(b, i, nalEnd - i);
                else if (type == 5 || type == 1) break;
            } else {
                if (type == 32 || type == 33 || type == 34) sps.write(b, i, nalEnd - i);
                else if (type < 32) break;
            }
            i = next;
        }
        if (sps.size() > 0) f.setByteBuffer("csd-0", ByteBuffer.wrap(sps.toByteArray()));
        if (pps.size() > 0) f.setByteBuffer("csd-1", ByteBuffer.wrap(pps.toByteArray()));
    }

    private static int nextStart(byte[] b, int from, int end) {
        for (int i = from; i + 2 < end; i++) {
            if (b[i] == 0 && b[i + 1] == 0) {
                if (b[i + 2] == 1) return i;
                if (b[i + 2] == 0 && i + 3 < end && b[i + 3] == 1) return i;
            }
        }
        return -1;
    }

    private final android.util.LongSparseArray<Long> queuedAt = new android.util.LongSparseArray<>();

    private int decodeTime(long pts) {
        synchronized (queuedAt) {
            Long t = queuedAt.get(pts);
            if (t == null) return 0;
            queuedAt.remove(pts);
            if (queuedAt.size() > 64) queuedAt.clear();
            return (int) ((System.nanoTime() - t) / 1000);
        }
    }

    private void drain(MediaCodec c) {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        MediaCodec.BufferInfo next = new MediaCodec.BufferInfo();
        while (running) {
            int idx;
            try {
                idx = c.dequeueOutputBuffer(info, 50_000);
                if (idx < 0) continue;
                // Only show the newest decoded frame: drop any older one that is already waiting,
                // so frames never pile up in the display queue (that is what makes latency creep up).
                int n;
                while ((n = c.dequeueOutputBuffer(next, 0)) >= 0) {
                    listener.onFrameRendered(info.presentationTimeUs, decodeTime(info.presentationTimeUs));
                    c.releaseOutputBuffer(idx, false);
                    idx = n;
                    MediaCodec.BufferInfo t = info; info = next; next = t;
                }
                listener.onFrameRendered(info.presentationTimeUs, decodeTime(info.presentationTimeUs));
                // explicit timestamp = "show now": SurfaceFlinger drops it if a newer one arrives before vsync
                c.releaseOutputBuffer(idx, System.nanoTime());
            } catch (Exception e) {
                break;
            }
            if (!firstRendered) {
                firstRendered = true;
                listener.onFirstFrame();
            }
        }
    }

    synchronized void release() {
        running = false;
        if (outThread != null) {
            try { outThread.join(500); } catch (InterruptedException ignored) { }
            outThread = null;
        }
        if (codec != null) {
            try { codec.stop(); } catch (Exception ignored) { }
            try { codec.release(); } catch (Exception ignored) { }
            codec = null;
        }
    }
}
