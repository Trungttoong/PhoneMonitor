package com.phonemonitor;

import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.util.concurrent.LinkedBlockingQueue;

/**
 * Listens on the abstract unix socket "phonemonitor". The PC reaches it via
 * `adb forward tcp:27183 localabstract:phonemonitor` over the USB-C cable.
 * Process-wide singleton so the socket survives activity recreation.
 */
final class StreamServer implements VideoDecoder.Listener {
    private static final String TAG = "PM.Server";
    private static StreamServer instance;

    interface Ui {
        void onConnected(boolean connected);
        void onVideoSize(int w, int h, int orient, int rotation);
        void onStreaming();
        int[] displayInfo(); // w, h, refresh mHz, dpi
    }

    static synchronized StreamServer get() {
        if (instance == null) {
            instance = new StreamServer();
            instance.start();
        }
        return instance;
    }

    private final VideoDecoder decoder = new VideoDecoder(this);
    private final LinkedBlockingQueue<byte[]> sendQueue = new LinkedBlockingQueue<>();
    private volatile Ui ui;
    private volatile LocalSocket client;
    private volatile boolean connected;

    void setUi(Ui u) { ui = u; }
    VideoDecoder decoder() { return decoder; }
    boolean isConnected() { return connected; }

    private void start() {
        Thread t = new Thread(this::acceptLoop, "pm-accept");
        t.setDaemon(true);
        t.start();
        Thread s = new Thread(this::sendLoop, "pm-send");
        s.setDaemon(true);
        s.start();
    }

    private void acceptLoop() {
        LocalServerSocket server;
        try {
            server = new LocalServerSocket(Protocol.SOCKET_NAME);
        } catch (IOException e) {
            Log.e(TAG, "cannot bind socket", e);
            return;
        }
        while (true) {
            try {
                LocalSocket s = server.accept();
                handle(s);
            } catch (IOException e) {
                Log.w(TAG, "accept failed", e);
            }
        }
    }

    private void handle(LocalSocket s) {
        client = s;
        sendQueue.clear();
        Thread.currentThread().setPriority(Thread.MAX_PRIORITY);
        try {
            Ui u = ui;
            int[] d = u != null ? u.displayInfo() : new int[]{1920, 1080, 60000, 320};
            byte[] hello = new byte[5 + 18];
            hello[0] = Protocol.MSG_HELLO;
            putInt(hello, 1, 18);
            hello[5] = (byte) (Protocol.VERSION >> 8);
            hello[6] = (byte) Protocol.VERSION;
            putInt(hello, 7, d[0]);
            putInt(hello, 11, d[1]);
            putInt(hello, 15, d[2]);
            putInt(hello, 19, d[3]);
            OutputStream os = s.getOutputStream();
            os.write(hello);
            os.flush();
            connected = true;
            if (ui != null) ui.onConnected(true);

            DataInputStream in = new DataInputStream(new BufferedInputStream(s.getInputStream(), 1 << 20));
            byte[] buf = new byte[1 << 20];
            while (true) {
                int type = in.readUnsignedByte();
                int len = in.readInt();
                if (len < 0 || len > (64 << 20)) throw new IOException("bad length " + len);
                if (buf.length < len) buf = new byte[len + (len >> 2)];
                in.readFully(buf, 0, len);
                if (type == Protocol.MSG_VIDEO_CONFIG && len >= 9) {
                    boolean hevc = buf[0] == 1;
                    int w = getInt(buf, 1), h = getInt(buf, 5);
                    int orient = len >= 10 ? (buf[9] & 0xFF) : (h > w ? 1 : 0);
                    // PC display is rotated by rot*90 (Windows portrait); rotate back on the phone
                    int rot = len >= 11 ? (buf[10] & 3) * 90 : 0;
                    decoder.setConfig(hevc, w, h, rot);
                    Ui cu = ui;
                    if (cu != null) cu.onVideoSize(w, h, orient, rot);
                } else if (type == Protocol.MSG_VIDEO_FRAME && len > 9) {
                    long pts = ((long) getInt(buf, 0) << 32) | (getInt(buf, 4) & 0xFFFFFFFFL);
                    boolean key = (buf[8] & 1) != 0;
                    decoder.feed(buf, 9, len - 9, pts, key);
                }
            }
        } catch (IOException e) {
            Log.i(TAG, "client disconnected: " + e.getMessage());
        } finally {
            connected = false;
            client = null;
            decoder.release();
            try { s.close(); } catch (IOException ignored) { }
            Ui u = ui;
            if (u != null) u.onConnected(false);
        }
    }

    private void sendLoop() {
        while (true) {
            try {
                byte[] msg = sendQueue.take();
                LocalSocket c = client;
                if (c == null) continue;
                OutputStream os = c.getOutputStream();
                os.write(msg);
                os.flush();
            } catch (Exception e) {
                Log.w(TAG, "send failed", e);
            }
        }
    }

    void send(byte[] msg) {
        if (connected) sendQueue.offer(msg);
    }

    private long lastIdrRequest;

    @Override
    public void requestKeyFrame() {
        long now = android.os.SystemClock.uptimeMillis();
        if (now - lastIdrRequest < 250) return;
        lastIdrRequest = now;
        byte[] m = new byte[5];
        m[0] = Protocol.MSG_REQ_IDR;
        send(m);
    }

    @Override
    public void onFrameRendered(long ptsUs, int decodeUs) {
        byte[] m = new byte[17];
        m[0] = Protocol.MSG_FRAME_ACK;
        putInt(m, 1, 12);
        putInt(m, 5, (int) (ptsUs >>> 32));
        putInt(m, 9, (int) ptsUs);
        putInt(m, 13, decodeUs);
        send(m);
    }

    @Override
    public void onFirstFrame() {
        Ui u = ui;
        if (u != null) u.onStreaming();
    }

    static void putInt(byte[] b, int o, int v) {
        b[o] = (byte) (v >>> 24);
        b[o + 1] = (byte) (v >>> 16);
        b[o + 2] = (byte) (v >>> 8);
        b[o + 3] = (byte) v;
    }

    static int getInt(byte[] b, int o) {
        return ((b[o] & 0xFF) << 24) | ((b[o + 1] & 0xFF) << 16) | ((b[o + 2] & 0xFF) << 8) | (b[o + 3] & 0xFF);
    }
}
