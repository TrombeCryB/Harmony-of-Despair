package net.dojutsu.harmony;

import android.app.Activity;
import android.os.Build;
import android.view.*;
import android.util.Log;

/** Android display pulses wake the guest clock. Never run game code on the UI thread. */
final class FramePacing implements Choreographer.FrameCallback {
    private static native void nativePulse(long frameNs);
    private final Choreographer choreographer = Choreographer.getInstance();
    private boolean active;

    private void start() {
        if (active) return;
        active = true;
        choreographer.postFrameCallback(this);
    }
    private void stop() {
        active = false;
        choreographer.removeFrameCallback(this);
        nativePulse(0);
    }
    @Override public void doFrame(long frameNs) {
        if (!active) return;
        nativePulse(frameNs);
        choreographer.postFrameCallback(this);
    }

    static void apply(Activity activity, ViewGroup layout) {
        Window window = activity.getWindow();
        Display display = window.getWindowManager().getDefaultDisplay();
        Display.Mode current = display.getMode();
        WindowManager.LayoutParams attrs = window.getAttributes();
        // Prefer a double-rate panel to give a completed 60 Hz frame a second
        // opportunity to be scanned out. The simulation still runs at 60 Hz.
        float target = 60f;
        for (Display.Mode mode : display.getSupportedModes()) {
            if (mode.getPhysicalWidth() == current.getPhysicalWidth()
                    && mode.getPhysicalHeight() == current.getPhysicalHeight()
                    && (Math.abs(mode.getRefreshRate() - 120f) < 0.6f ||
                        Math.abs(mode.getRefreshRate() - 60f) < 0.6f)) {
                attrs.preferredDisplayModeId = mode.getModeId();
                target = mode.getRefreshRate();
                if (target > 100f) break;
            }
        }
        final float panel = target;
        attrs.preferredRefreshRate = panel;
        window.setAttributes(attrs);
        if (layout == null) return;
        for (int i = 0; i < layout.getChildCount(); ++i) {
            View view = layout.getChildAt(i);
            if (!(view instanceof SurfaceView)) continue;
            ViewGroup.LayoutParams params = view.getLayoutParams();
            params.width = params.height = ViewGroup.LayoutParams.MATCH_PARENT;
            view.setLayoutParams(params);
            SurfaceHolder holder = ((SurfaceView)view).getHolder();
            FramePacing clock = new FramePacing();
            holder.addCallback(new SurfaceHolder.Callback() {
                private NativeCanvas canvas;
                public void surfaceCreated(SurfaceHolder h) {
                    if (!new java.io.File(activity.getExternalFilesDir(null),"direct-vulkan").exists()) {
                        canvas = new NativeCanvas();
                        if (!canvas.connect(h.getSurface())) canvas = null;
                    }
                    clock.start();
                    if (Build.VERSION.SDK_INT >= 30) {
                        try {
                            h.getSurface().setFrameRate(panel, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
                        } catch (IllegalStateException | IllegalArgumentException e) {
                            Log.w("HarmonyFrame", "Surface rate unavailable", e);
                        }
                    }
                }
                public void surfaceChanged(SurfaceHolder h, int fmt, int w, int hgt) {
                }
                public void surfaceDestroyed(SurfaceHolder h) {
                    if (canvas != null) canvas.disconnect();
                    canvas = null;
                    clock.stop();
                }
            });
            if (holder.getSurface().isValid()) clock.start();
            view.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob) -> {
                int width = r-l, height = b-t;
                if (width <= 0 || height <= 0 || (width == or-ol && height == ob-ot)) return;
                if (width <= 1920) holder.setSizeFromLayout();
                else holder.setFixedSize(1920, 2 * Math.round(height * 960f / width));
            });
            break;
        }
    }
}
