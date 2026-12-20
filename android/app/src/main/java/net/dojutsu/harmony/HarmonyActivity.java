package net.dojutsu.harmony;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.RelativeLayout;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONObject;
import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

/**
 * Harmony of Despair game activity. SDLActivity owns the surface, input and
 * audio; this subclass names the native libraries, hands the launcher's
 * flags to the game and, for online games, shows the invite code and party
 * size from the engine's online-status snapshot.
 */
public class HarmonyActivity extends SDLActivity {
    private static java.lang.ref.WeakReference<HarmonyActivity> game =
            new java.lang.ref.WeakReference<>(null);
    private FramePacing pacing;
    static boolean hasLiveGame() {
        HarmonyActivity a=game.get();
        return a!=null && !a.isFinishing() && !a.isDestroyed();
    }

    // A resizable SDL window may request USER orientation after startup.
    @Override public void setRequestedOrientation(int ignored) {
        super.setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
    }

    private final Handler handler = new Handler(Looper.getMainLooper());
    private TextView onlineOverlay;
    private TouchControls touchControls;
    private String copiedCode;
    // Android Wi-Fi drops incoming broadcast packets unless a multicast lock is
    // held; same-house players find a hosted game through such broadcasts.
    private WifiManager.MulticastLock multicastLock;
    private final Runnable poll = new Runnable() {
        @Override public void run() {
            refreshOnlineOverlay();
            handler.postDelayed(this, 1000);
        }
    };

    @Override
    protected String[] getLibraries() {
        // Order matters: each library's dependencies must already be loaded.
        return new String[] {
            "c++_shared",
            "SDL3",
            "rexruntime",
            "main"
        };
    }

    @Override
    protected String[] getArguments() {
        Intent intent = getIntent();
        String[] args = intent != null ? intent.getStringArrayExtra(LauncherActivity.EXTRA_ARGS) : null;
        return args != null ? args : new String[0];
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        if (GameFiles.useLocal(this)) {
            try {
                android.system.Os.setenv("HARMONY_GAME_ROOT", GameFiles.GAME_ROOT.getAbsolutePath(), true);
            } catch (android.system.ErrnoException e) {
                throw new IllegalStateException(e);
            }
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && !Environment.isExternalStorageManager()) {
            Toast.makeText(this, "Harmony needs 'All files access' to read the game data in /sdcard/HoD",
                    Toast.LENGTH_LONG).show();
            Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName()));
            startActivity(intent);
        }
        CrashReport.installJavaHandler(this);
        super.onCreate(savedInstanceState);
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
        game = new java.lang.ref.WeakReference<>(this);
        pacing = FramePacing.apply(this, mLayout);
        try {
            WifiManager wifi = (WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
            if (wifi != null) {
                multicastLock = wifi.createMulticastLock("harmony-lan");
                multicastLock.setReferenceCounted(false);
                multicastLock.acquire();
            }
        } catch (RuntimeException ignored) {
            multicastLock = null;
        }

        // Phones without a controller get on-screen buttons; they hide while one is connected.
        if (mLayout instanceof RelativeLayout) {
            Intent launch = getIntent();
            boolean haptics = launch == null || launch.getBooleanExtra(LauncherActivity.EXTRA_HAPTICS, true);
            touchControls = new TouchControls(this, haptics);
            mLayout.addView(touchControls, new RelativeLayout.LayoutParams(
                    RelativeLayout.LayoutParams.MATCH_PARENT, RelativeLayout.LayoutParams.MATCH_PARENT));
        }

        Intent intent = getIntent();
        boolean online = intent != null && intent.getBooleanExtra(LauncherActivity.EXTRA_ONLINE, false);
        if (online && mLayout instanceof RelativeLayout) {
            onlineOverlay = new TextView(this);
            onlineOverlay.setTextColor(Color.WHITE);
            onlineOverlay.setBackgroundColor(Color.argb(120, 0, 0, 0));
            onlineOverlay.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
            onlineOverlay.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
            int pad = Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 6, getResources().getDisplayMetrics()));
            onlineOverlay.setPadding(pad, pad / 2, pad, pad / 2);
            onlineOverlay.setGravity(Gravity.CENTER_HORIZONTAL);
            // Hidden until a lobby exists (hosting or joined); the title screen and single player stay clean.
            onlineOverlay.setVisibility(View.GONE);
            RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(
                    RelativeLayout.LayoutParams.WRAP_CONTENT, RelativeLayout.LayoutParams.WRAP_CONTENT);
            // On the open book of the team screen, just right of "Invite to Team" / "Finalize Team",
            // where no player card or menu text sits. Placed as a fraction of the screen so it
            // follows the game picture at any resolution.
            params.addRule(RelativeLayout.ALIGN_PARENT_TOP);
            params.addRule(RelativeLayout.ALIGN_PARENT_START);
            mLayout.addView(onlineOverlay, params);
            mLayout.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
                @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                    if (r - l == or - ol && b - t == ob - ot) return;
                    RelativeLayout.LayoutParams p = (RelativeLayout.LayoutParams) onlineOverlay.getLayoutParams();
                    p.leftMargin = Math.round((r - l) * 0.505f);
                    p.topMargin = Math.round((b - t) * 0.695f);
                    onlineOverlay.setLayoutParams(p);
                }
            });
            handler.postDelayed(poll, 1000);
        }
    }

    @Override
    protected void onPause() {
        if (touchControls != null) touchControls.releaseAll();
        handler.removeCallbacks(poll);
        if (pacing != null) pacing.background(true);
        super.onPause();
    }

    @Override protected void onResume() {
        super.onResume();
        if (pacing != null) pacing.background(false);
        if (onlineOverlay!=null) {
            handler.removeCallbacks(poll);
            handler.postDelayed(poll,1000);
        }
    }

    @Override public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (pacing != null && (level == TRIM_MEMORY_UI_HIDDEN || level >= TRIM_MEMORY_BACKGROUND
                || (level >= TRIM_MEMORY_RUNNING_LOW && level < TRIM_MEMORY_UI_HIDDEN))) {
            pacing.trim();
        }
    }

    @Override protected void onDestroy() {
        if (game.get()==this) game.clear();
        if (prompt != null) prompt.dismiss();
        if (waitingPrompt != null) waitingPrompt.countDown();
        if (pacing != null) pacing.close();
        if (multicastLock != null && multicastLock.isHeld()) multicastLock.release();
        handler.removeCallbacks(poll);
        if (touchControls != null) touchControls.release();
        super.onDestroy();
    }

    private android.app.AlertDialog prompt;
    private java.util.concurrent.CountDownLatch waitingPrompt;

    // XamShowMessageBoxUI. Only the requesting worker waits for the result.
    // Keep the guest button order and never accept a default on cancellation.
    public int showSystemPrompt(String title, String message, String[] labels, int focus) {
        if (Looper.myLooper() == Looper.getMainLooper()) return -2;
        java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
        int[] result = {-1};
        if (!handler.post(() -> {
            if (isFinishing() || isDestroyed() || prompt != null) {
                done.countDown();
                return;
            }
            try {
                if (touchControls != null) touchControls.releaseAll();
                String heading = title.isEmpty() ? "提示" : title;
                TextView description = new TextView(this);
                int pad = Math.round(20 * getResources().getDisplayMetrics().density);
                description.setPadding(pad, pad, pad, pad / 2);
                description.setTextColor(Color.WHITE);
                description.setTextSize(17);
                description.setText(message.isEmpty() ? heading : heading + "\n" + message);
                description.setMaxHeight(getResources().getDisplayMetrics().heightPixels / 3);
                description.setMovementMethod(android.text.method.ScrollingMovementMethod.getInstance());
                android.app.AlertDialog dialog = new android.app.AlertDialog.Builder(this,
                        android.R.style.Theme_Material_Dialog_Alert)
                        .setCustomTitle(description)
                        .setItems(labels, (d, which) -> result[0] = which)
                        .create();
                dialog.setCanceledOnTouchOutside(false);
                dialog.setOnDismissListener(d -> {
                    if (prompt == dialog) {
                        prompt = null;
                        waitingPrompt = null;
                    }
                    done.countDown();
                });
                dialog.setOnKeyListener((d, key, event) -> {
                    if (key != android.view.KeyEvent.KEYCODE_BUTTON_B) return false;
                    if (event.getAction() == android.view.KeyEvent.ACTION_UP) d.cancel();
                    return true;
                });
                dialog.show();
                prompt = dialog;
                waitingPrompt = done;
                dialog.getListView().requestFocus();
                dialog.getListView().setSelection(Math.max(0, Math.min(focus, labels.length - 1)));
                android.util.Log.i("HoDCanvas", "Android system prompt");
            } catch (RuntimeException e) {
                if (prompt != null) prompt.dismiss();
                result[0] = -2;
                done.countDown();
            }
        })) return -2;
        boolean interrupted = false;
        for (;;) {
            try { done.await(); break; }
            catch (InterruptedException e) { interrupted = true; }
        }
        if (interrupted) Thread.currentThread().interrupt();
        return result[0];
    }

    // Android TV remotes and virtual gamepads may produce keys without a device id.
    @Override public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        if (event.getDeviceId() < 0 && event.isFromSource(android.view.InputDevice.SOURCE_GAMEPAD)) {
            for (int id : android.view.InputDevice.getDeviceIds()) {
                android.view.InputDevice pad = android.view.InputDevice.getDevice(id);
                if (pad == null || !pad.supportsSource(android.view.InputDevice.SOURCE_GAMEPAD)) continue;
                if (event.getAction() == android.view.KeyEvent.ACTION_DOWN)
                    return org.libsdl.app.SDLControllerManager.onNativePadDown(id, event.getKeyCode());
                if (event.getAction() == android.view.KeyEvent.ACTION_UP)
                    return org.libsdl.app.SDLControllerManager.onNativePadUp(id, event.getKeyCode());
            }
        }
        return super.dispatchKeyEvent(event);
    }

    private File filesRoot() {
        File external = getExternalFilesDir(null);
        return external != null ? external : getFilesDir();
    }

    private void refreshOnlineOverlay() {
        if (onlineOverlay == null) return;
        File dir = new File(filesRoot(), LauncherActivity.ONLINE_STATUS_DIR);
        File[] files = dir.listFiles();
        JSONObject newest = null;
        long newestTime = 0;
        if (files != null) {
            for (File file : files) {
                if (!file.getName().startsWith("online-status-") || !file.getName().endsWith(".json")) continue;
                if (newest != null && file.lastModified() < newestTime) continue;
                JSONObject parsed = readJson(file);
                if (parsed != null) {
                    newest = parsed;
                    newestTime = file.lastModified();
                }
            }
        }
        if (newest == null) {
            onlineOverlay.setVisibility(View.GONE);
            return;
        }
        String mode = newest.optString("mode", "offline");
        String code = newest.optString("invite_code", "");
        String state = newest.optString("session_state", "lobby");
        int players = newest.optInt("player_count", 0);
        if (pacing!=null) pacing.setNetworkSession(players>1 || "hosting".equals(mode)
                || "joining".equals(mode) || "joined".equals(mode));
        int max = newest.optInt("max_players", 0);
        // Show the code only while the hosted lobby is still taking players. Finalizing the team
        // closes the free seats (max_players drops to the team size), which hides it; searching
        // for more players reopens them and it comes back.
        boolean recruiting = "hosting".equals(mode) && "lobby".equals(state) && players < max;
        if (recruiting && code.length() == 6) {
            onlineOverlay.setText("Invite code\n" + code);
            onlineOverlay.setVisibility(View.VISIBLE);
            if (!code.equals(copiedCode)) {
                copiedCode = code;
                ClipboardManager clipboard = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                if (clipboard != null) clipboard.setPrimaryClip(ClipData.newPlainText("Harmony invite code", code));
            }
        } else if (recruiting) {
            onlineOverlay.setText("Invite code\n...");
            onlineOverlay.setVisibility(View.VISIBLE);
        } else {
            onlineOverlay.setVisibility(View.GONE);
        }
    }

    private static JSONObject readJson(File file) {
        try (InputStream in = new FileInputStream(file)) {
            byte[] bytes = new byte[(int) Math.min(file.length(), 64 * 1024)];
            int total = 0;
            while (total < bytes.length) {
                int read = in.read(bytes, total, bytes.length - total);
                if (read <= 0) break;
                total += read;
            }
            return new JSONObject(new String(bytes, 0, total, StandardCharsets.UTF_8));
        } catch (Exception e) {
            return null;
        }
    }
}
