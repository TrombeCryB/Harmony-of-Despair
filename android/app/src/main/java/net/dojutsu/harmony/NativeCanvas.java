package net.dojutsu.harmony;

import android.graphics.SurfaceTexture;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Process;
import android.util.Log;
import android.view.Surface;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** A SurfaceTexture transports the complete guest image including dialogs.
 * All EGL and consumer calls belong to the same render thread. */
final class NativeCanvas {
    static { System.loadLibrary("hodcanvas"); }
    private static native int open(Surface output);
    private static native boolean present(float[] transform);
    private static native boolean changeWindow(Surface output);
    private static native void close();
    private static native void trimCache();
    private static native void setProducer(Surface producer,long draw);
    private static native long scene(int mode);
    private final float[] transform = new float[16];
    private final HandlerThread thread = new HandlerThread("HoD GLES", Process.THREAD_PRIORITY_DISPLAY);
    private Handler handler;
    private SurfaceTexture texture;
    private Surface producer;
    private volatile boolean stopped;

    boolean connect(Surface screen,int mode) {
        thread.start();
        handler = new Handler(thread.getLooper());
        CountDownLatch ready = new CountDownLatch(1);
        handler.post(() -> {
            try {
                int id = open(screen);
                if (id == 0) return;
                texture = new SurfaceTexture(id);
                texture.setDefaultBufferSize(1920,1080);
                texture.setOnFrameAvailableListener(frame -> {
                    if (stopped || frame != texture) return;
                    try {
                        frame.updateTexImage();
                        frame.getTransformMatrix(transform);
                        if (!present(transform) && !stopped) Log.w("HoDCanvas","Output surface changed");
                    } catch (IllegalStateException e) {
                        if (!stopped) Log.w("HoDCanvas","Frame unavailable",e);
                    }
                },handler);
                producer = new Surface(texture);
            } catch (RuntimeException e) {
                Log.w("HoDCanvas","Unable to open GLES, using the original presenter",e);
            } finally { ready.countDown(); }
        });
        try {
            if (ready.await(2,TimeUnit.SECONDS) && producer != null) {
                setProducer(producer,scene(mode));
                return true;
            }
        } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
        disconnect();
        return false;
    }
    // Keep the producer, GL context, external texture and Vulkan target alive
    // across background/foreground. Only the screen EGLSurface is transient.
    private volatile int windowEpoch;

    void trim() {
        handler.post(() -> { if (!stopped) trimCache(); });
    }
    void attach(Surface output) {
        int epoch = ++windowEpoch;
        handler.post(() -> restore(output, epoch, 0));
    }
    private void restore(Surface output, int epoch, int attempt) {
        if (stopped || epoch != windowEpoch) return;
        if (output.isValid() && changeWindow(output)) return;
        if (attempt < 5) {
            handler.postDelayed(() -> restore(output, epoch, attempt + 1), 16L << attempt);
        } else {
            Log.e("HoDCanvas", "Cannot restore EGL window");
        }
    }
    void detach() {
        ++windowEpoch;
        CountDownLatch done=new CountDownLatch(1);
        handler.post(() -> {
            try { if (!stopped) changeWindow(null); }
            finally { done.countDown(); }
        });
        try { done.await(350,TimeUnit.MILLISECONDS); }
        catch (InterruptedException e) { Thread.currentThread().interrupt(); }
    }
    void disconnect() {
        if (stopped) return;
        stopped=true;
        setProducer(null,0);
        handler.post(() -> {
            if (producer != null) producer.release();
            if (texture != null) {
                texture.setOnFrameAvailableListener(null);
                texture.release();
            }
            close();
            thread.quitSafely();
        });
    }
}
