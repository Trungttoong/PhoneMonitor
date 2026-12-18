package com.phonemonitor;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ActivityInfo;
import android.graphics.Color;
import android.hardware.usb.UsbAccessory;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;

public class MainActivity extends Activity implements SurfaceHolder.Callback, StreamServer.Ui {
    private static final String ACTION_USB_PERMISSION = "com.phonemonitor.USB_PERMISSION";

    private FrameLayout root;
    private SurfaceView surfaceView;
    private TextView status;
    private StreamServer server;
    private UsbManager usbManager;
    private int videoW, videoH;

    private final BroadcastReceiver usbReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            String act = intent.getAction();
            if (ACTION_USB_PERMISSION.equals(act)) {
                UsbAccessory acc = getAccessoryFromIntent(intent);
                if (acc != null && intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)) {
                    openAccessory(acc);
                }
            } else if (UsbManager.ACTION_USB_ACCESSORY_DETACHED.equals(act)) {
                server.disconnectAoa();
            }
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                | WindowManager.LayoutParams.FLAG_FULLSCREEN);
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        if (Build.VERSION.SDK_INT >= 28) {
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        }
        lp.preferredDisplayModeId = bestModeId();
        getWindow().setAttributes(lp);

        root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        root.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or_, ob) -> {
            if ((r - l) != (or_ - ol) || (b - t) != (ob - ot)) layoutSurface();
        });
        surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(this);
        surfaceView.setOnTouchListener(this::onSurfaceTouch);
        root.addView(surfaceView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT, Gravity.CENTER));
        status = new TextView(this);
        status.setTextColor(Color.LTGRAY);
        status.setTextSize(18);
        status.setGravity(Gravity.CENTER);
        status.setPadding(48, 48, 48, 48);
        root.addView(status, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT, Gravity.CENTER));
        setContentView(root);

        server = StreamServer.get();
        server.setUi(this);
        onConnected(server.isConnected());

        usbManager = (UsbManager) getSystemService(Context.USB_SERVICE);
        IntentFilter filter = new IntentFilter(ACTION_USB_PERMISSION);
        filter.addAction(UsbManager.ACTION_USB_ACCESSORY_DETACHED);
        if (Build.VERSION.SDK_INT >= 33) {
            registerReceiver(usbReceiver, filter, Context.RECEIVER_EXPORTED);
        } else {
            registerReceiver(usbReceiver, filter);
        }
        checkAccessory(getIntent());
        server.setAoaReopener(() -> root.postDelayed(() -> checkAccessory(null), 300));
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        checkAccessory(intent);
    }

    @SuppressWarnings("deprecation")
    private static UsbAccessory getAccessoryFromIntent(Intent intent) {
        if (intent == null) return null;
        return intent.getParcelableExtra(UsbManager.EXTRA_ACCESSORY);
    }

    private void checkAccessory(Intent intent) {
        if (usbManager == null || server.isAoaActive()) return;
        UsbAccessory acc = getAccessoryFromIntent(intent);
        if (acc == null) {
            UsbAccessory[] list = usbManager.getAccessoryList();
            if (list != null && list.length > 0) acc = list[0];
        }
        if (acc == null || !"PhoneMonitor".equals(acc.getManufacturer())) return;
        if (usbManager.hasPermission(acc)) {
            openAccessory(acc);
        } else {
            Intent perm = new Intent(ACTION_USB_PERMISSION).setPackage(getPackageName());
            int flags = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);
            usbManager.requestPermission(acc, PendingIntent.getBroadcast(this, 0, perm, flags));
        }
    }

    private void openAccessory(UsbAccessory acc) {
        if (server.isAoaActive()) return;
        ParcelFileDescriptor pfd = usbManager.openAccessory(acc);
        if (pfd != null) server.connectAoa(pfd);
    }

    /** Highest refresh rate available at the current resolution (90/120Hz panels). */
    private int bestModeId() {
        Display d = getWindowManager().getDefaultDisplay();
        Display.Mode cur = d.getMode();
        Display.Mode best = cur;
        for (Display.Mode m : d.getSupportedModes()) {
            if (m.getPhysicalWidth() == cur.getPhysicalWidth() && m.getPhysicalHeight() == cur.getPhysicalHeight()
                    && m.getRefreshRate() > best.getRefreshRate()) best = m;
        }
        return best.getModeId();
    }

    @Override
    public int[] displayInfo() {
        Display d = getWindowManager().getDefaultDisplay();
        DisplayMetrics m = new DisplayMetrics();
        d.getRealMetrics(m);
        int w = Math.max(m.widthPixels, m.heightPixels);
        int h = Math.min(m.widthPixels, m.heightPixels);
        float hz = d.getRefreshRate();
        for (Display.Mode mode : d.getSupportedModes()) {
            if (mode.getModeId() == getWindow().getAttributes().preferredDisplayModeId) hz = mode.getRefreshRate();
        }
        return new int[]{w, h, Math.round(hz * 1000), m.densityDpi};
    }

    @Override
    protected void onResume() {
        super.onResume();
        hideSystemUi();
        checkAccessory(getIntent());
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemUi();
    }

    @SuppressWarnings("deprecation")
    private void hideSystemUi() {
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.systemBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }
    }

    // ---- Surface
    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        server.decoder().setSurface(holder.getSurface());
        server.requestKeyFrame();
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) { }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        server.decoder().setSurface(null);
    }

    // ---- Touch -> PC
    private boolean onSurfaceTouch(View v, MotionEvent e) {
        if (!server.isConnected()) return true;
        int n = Math.min(e.getPointerCount(), 10);
        int action = e.getActionMasked();
        int ai = e.getActionIndex();
        byte[] msg = new byte[5 + 1 + n * 6];
        msg[0] = Protocol.MSG_TOUCH;
        StreamServer.putInt(msg, 1, 1 + n * 6);
        msg[5] = (byte) n;
        float vw = Math.max(1, v.getWidth()), vh = Math.max(1, v.getHeight());
        for (int i = 0; i < n; i++) {
            int state = Protocol.TOUCH_MOVE;
            if ((action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) && i == ai) state = Protocol.TOUCH_DOWN;
            else if (((action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) && i == ai)
                    || action == MotionEvent.ACTION_CANCEL) state = Protocol.TOUCH_UP;
            int x = clamp((int) (e.getX(i) / vw * 65535f));
            int y = clamp((int) (e.getY(i) / vh * 65535f));
            int o = 6 + i * 6;
            msg[o] = (byte) e.getPointerId(i);
            msg[o + 1] = (byte) state;
            msg[o + 2] = (byte) (x >> 8);
            msg[o + 3] = (byte) x;
            msg[o + 4] = (byte) (y >> 8);
            msg[o + 5] = (byte) y;
        }
        server.send(msg);
        return true;
    }

    private static int clamp(int v) { return v < 0 ? 0 : Math.min(v, 65535); }

    // ---- StreamServer.Ui (called from background threads)
    @Override
    public void onConnected(boolean connected) {
        runOnUiThread(() -> {
            status.setVisibility(View.VISIBLE);
            status.setText(connected
                    ? "Đã kết nối PC, đang chờ hình ảnh..."
                    : "PhoneMonitor\n\nCắm cáp USB-C vào máy tính, bật USB debugging\nrồi chạy phonemonitor.exe trên Windows.");
        });
    }

    @Override
    public void onVideoSize(int w, int h, int orient, int rotation) {
        runOnUiThread(() -> {
            boolean swap = rotation == 90 || rotation == 270;
            videoW = swap ? h : w; // displayed size after rotation
            videoH = swap ? w : h;
            int want = orient == 2 ? ActivityInfo.SCREEN_ORIENTATION_REVERSE_PORTRAIT
                     : orient == 1 ? ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                                   : ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
            if (getRequestedOrientation() != want) setRequestedOrientation(want);
            layoutSurface();
        });
    }

    @Override
    public void onStreaming() {
        runOnUiThread(() -> status.setVisibility(View.GONE));
    }

    /** Letterbox the SurfaceView to the video aspect ratio so touch maps 1:1. */
    private void layoutSurface() {
        int rw = root.getWidth(), rh = root.getHeight();
        if (rw == 0 || rh == 0 || videoW == 0 || videoH == 0) {
            root.post(this::layoutSurface);
            return;
        }
        float s = Math.min((float) rw / videoW, (float) rh / videoH);
        int w = Math.round(videoW * s), h = Math.round(videoH * s);
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) surfaceView.getLayoutParams();
        if (lp.width != w || lp.height != h) {
            lp.width = w;
            lp.height = h;
            lp.gravity = Gravity.CENTER;
            surfaceView.setLayoutParams(lp);
        }
    }

    @Override
    protected void onDestroy() {
        try { unregisterReceiver(usbReceiver); } catch (Exception ignored) { }
        server.setUi(null);
        super.onDestroy();
    }
}
