package com.phonemonitor;

import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.ParcelFileDescriptor;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.Closeable;
import java.io.DataInputStream;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.concurrent.LinkedBlockingQueue;

/**
 * Accepts connections over either:
 *  - ADB localabstract socket ("phonemonitor"), or
 *  - USB Open Accessory (AOA) raw bulk stream (ParcelFileDescriptor).
 * Both speak the exact same wire protocol.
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
    private volatile OutputStream outStream;
    private volatile Closeable activeConn;
    private volatile ParcelFileDescriptor activeAoa;
    private volatile boolean connected;

    void setUi(Ui u) { ui = u; }
    VideoDecoder decoder() { return decoder; }
    boolean isConnected() { return connected; }
    boolean isAoaActive() { return activeAoa != null; }

    private void start() {
        Thread t = new Thread(this::acceptLoop, "pm-accept");
        t.setDaemon(true);
        t.start();
        Thread s = new Thread(this::sendLoop, "pm-send");
        s.setDaemon(true);
        s.start();
    }

    /** Android's f_accessory driver requires every read() to use a 16 KB buffer. */
    private static final class AoaInputStream extends InputStream {
        private final FileInputStream raw;
        private final byte[] buf = new byte[16384];
        private int pos, len;

        AoaInputStream(FileInputStream raw) { this.raw = raw; }

        private boolean refill() throws IOException {
            pos = 0;
            len = raw.read(buf, 0, buf.length);
            return len > 0;
        }

        @Override
        public int read() throws IOException {
            if (pos >= len && !refill()) return -1;
            return buf[pos++] & 0xFF;
        }

        @Override
        public int read(byte[] b, int off, int count) throws IOException {
            if (count == 0) return 0;
            if (pos >= len && !refill()) return -1;
            int n = Math.min(count, len - pos);
            System.arraycopy(buf, pos, b, off, n);
            pos += n;
            return n;
        }
    }

    synchronized void connectAoa(ParcelFileDescriptor pfd) {
        disconnectAoa();
        closeQuiet(activeConn);
        activeAoa = pfd;
        Thread t = new Thread(() -> {
            FileInputStream fis = new FileInputStream(pfd.getFileDescriptor());
            FileOutputStream fos = new FileOutputStream(pfd.getFileDescriptor());
            handleStream(new AoaInputStream(fis), fos, pfd, "AOA");
            if (activeAoa == pfd) activeAoa = null;
        }, "pm-aoa");
        t.setDaemon(true);
        t.start();
    }

    synchronized void disconnectAoa() {
        ParcelFileDescriptor p = activeAoa;
        activeAoa = null;
        closeQuiet(p);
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
                handleStream(new BufferedInputStream(s.getInputStream(), 1 << 20), s.getOutputStream(), s, "ADB");
            } catch (IOException e) {
                Log.w(TAG, "accept failed", e);
            }
        }
    }

    private void handleStream(InputStream rawIn, OutputStream os, Closeable closeable, String kind) {
        activeConn = closeable;
        outStream = os;
        sendQueue.clear();
        Thread.currentThread().setPriority(Thread.MAX_PRIORITY);
        Log.i(TAG, "connected via " + kind);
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
            synchronized (os) {
                os.write(hello);
                os.flush();
            }
            connected = true;
            if (ui != null) ui.onConnected(true);

            DataInputStream in = new DataInputStream(rawIn);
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
            Log.i(TAG, kind + " disconnected: " + e.getMessage());
        } finally {
            if (activeConn == closeable) {
                connected = false;
                outStream = null;
                activeConn = null;
                decoder.release();
                Ui u = ui;
                if (u != null) u.onConnected(false);
            }
            closeQuiet(closeable);
        }
    }

    private void sendLoop() {
        while (true) {
            try {
                byte[] msg = sendQueue.take();
                OutputStream os = outStream;
                if (os == null) continue;
                synchronized (os) {
                    os.write(msg);
                    os.flush();
                }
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

    private static void closeQuiet(Closeable c) {
        if (c != null) try { c.close(); } catch (IOException ignored) { }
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
