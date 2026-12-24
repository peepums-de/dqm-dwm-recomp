package org.dwmthor;

import android.app.Presentation;
import android.content.Context;
import android.content.Intent;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.util.Log;
import android.view.Display;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import org.libsdl.app.SDLActivity;

// The game: SDL's activity runs the native side (src/app/app.c) on the top screen. On a handheld
// with a second display (the AYN Thor's lower screen) a Presentation there holds the panel
// (PanelPresentation): the party, farm, library, breeding planner, gate map, states, achievements
// and a menu. The gamepad stays with this activity;
// the panel's window never takes focus.
public class DwmActivity extends SDLActivity {
    private static final String TAG = "DwmThor";

    // the native side, in src/app/app.c
    static native byte[] nativeWram();          // $c000-$dfff as the game sees it, refreshed every frame
    static native byte[] nativeAvatar(int species);  // 6 frames of 24x24 RGBA (src/app/avatar.h)
    static native byte[] nativeUiTiles();       // the menus' font and window tiles (GameUi)
    static native int[] nativeUiPalette();      // the menus' colours, through the screen filter
    static native boolean nativeUiPaletteInto(int[] four);   // the same into the caller's array
    static native int nativeFloorKey();         // gate * 256 + floor, -1 off a floor, -2 while a map changes (or not up yet)
    static native int nativeFrame();            // counts frames, so the panel can tell when to redraw
    static native void nativeCommand(int cmd);  // a CMD_* from app.c, run on the game's thread
    static native boolean nativeSuspended();    // CMD_SUSPEND has run (onPause)
    // the lower screen's pages (src/app/panel_data.h): ask for one, then read it once the stamp moves
    static native void nativePanelRequest(int page, int arg);
    static native int nativePanelStamp();
    static native String nativePanelText();     // "page<TAB>arg" then the page's lines
    static final int PAGE_PARTY = 0, PAGE_FARM = 1, PAGE_LIBRARY = 2, PAGE_BREED = 3, PAGE_MAP = 4;
    static native int nativeRaStamp();          // changes when the achievement text changes
    static native String nativeRaText();        // see build_ra_text in app.c
    static native String nativeTakeToasts();    // pop-ups since the last call, one per line
    static native void nativeRaLogin(String user, String password);

    // app.c's commands
    static final int CMD_SAVE_STATE = 1, CMD_LOAD_STATE = 2, CMD_RESET = 3, CMD_FF_TOGGLE = 4,
            CMD_SCALE_TOGGLE = 5, CMD_SMOOTH_TOGGLE = 6, CMD_HOOKS_ON = 7, CMD_HOOKS_OFF = 8,
            CMD_RA_LOGOUT = 9, CMD_SAVE_NOW = 10, CMD_FPS_TOGGLE = 11, CMD_BORDER_TOGGLE = 12, CMD_FILTER_NEXT = 13,
            CMD_INSTANT_TEXT_TOGGLE = 14, CMD_SUSPEND = 15, CMD_RESUME = 16, CMD_RECORD_TOGGLE = 17,
            CMD_HD2D_TOGGLE = 18, CMD_FLAG = 19,
            CMD_CONTROLS = 20;     // the Controls page on the top screen
    // state slots: CMD_SLOT_SAVE + n (1-4); CMD_SLOT_LOAD + n, and + 0 for where you last left off
    static final int CMD_SLOT_SAVE = 100, CMD_SLOT_LOAD = 200, STATE_SLOTS = 4;
    // a setting to one value: CMD_SET + key * 100 + value; nativeSettings gives the current ones
    static final int CMD_SET = 1000, SET_FF = 0, SET_FF_SPEED = 1, SET_FILTER = 2, SET_SCALE = 3, SET_SMOOTH = 4,
            SET_BORDER = 5, SET_FPS = 6, SET_INSTANT = 7, SET_RECORD = 8, SET_HOOKS = 9, SET_HD2D = 10, SET_CARDS = 11,
            SET_MENUS = 12, SET_MENU_PARTY = 13, SET_ITEM_LIST = 14, /* 15 was the menu button, now on the Controls page */ SET_RUN = 16, SET_SEAMLESS = 17, SET_START_SCREEN = 18, SET_NIGHT_MENUS = 19, SET_MINIMAP = 20, SET_FF_BATTLE = 21;
    static native String nativeSettings();      // "key=value" lines: ff, ff_speed, filter, integer_scale, ...

    @Override
    protected String[] getLibraries() {
        return new String[] { "main" };
    }

    private Presentation panel;
    private DisplayManager.DisplayListener displayListener;

    // the fresh test copy only (org.dwmthor.fresh): a test run's command line, a word a line in files/args.txt
    @Override
    protected String[] getArguments() {
        if (getPackageName().endsWith(".fresh"))
            try (java.util.Scanner in = new java.util.Scanner(new java.io.File(getFilesDir(), "args.txt"), "UTF-8")) {
                java.util.ArrayList<String> a = new java.util.ArrayList<>();
                while (in.hasNextLine()) a.add(in.nextLine());
                return a.toArray(new String[0]);
            } catch (java.io.IOException none) { /* no test run */ }
        return super.getArguments();
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        final DisplayManager dm = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        if (dm == null) return;
        displayListener = new DisplayManager.DisplayListener() {
            @Override public void onDisplayAdded(int id) { showPanel(); }
            @Override public void onDisplayRemoved(int id) {
                if (panel != null && panel.getDisplay().getDisplayId() == id) hidePanel();
            }
            @Override public void onDisplayChanged(int id) { }
        };
        dm.registerDisplayListener(displayListener, null);
        showPanel();
        fastestRefresh();
        instance = this;
        Updater.checkOnLaunch(this);
    }

    // the game, for checkForUpdatesNow (set in onCreate, cleared in onDestroy)
    private static volatile DwmActivity instance;

    // A manual update check from any thread (the game's own SETTINGS page calls it over JNI): what it
    // finds shows on the top screen, as a short message or the update's own dialog.
    // The app's version (versionName) for the start screen, over JNI; "" before the game has started
    public static String appVersion() {
        final DwmActivity a = instance;
        return a == null ? "" : Updater.currentVersion(a);
    }

    // Is there a second screen (the Thor's lower one)? The minimap starts on where there isn't (overlays.h, over JNI)
    public static boolean hasSecondScreen() {
        final DwmActivity a = instance;
        if (a == null) return false;
        DisplayManager dm = (DisplayManager) a.getSystemService(Context.DISPLAY_SERVICE);
        return dm != null && dm.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION).length > 0;
    }

    public static void checkForUpdatesNow() {
        final DwmActivity a = instance;
        if (a == null) return;
        a.runOnUiThread(() -> {
            if (!a.isFinishing())
                Updater.checkNow(a, text -> android.widget.Toast.makeText(a, text, android.widget.Toast.LENGTH_LONG).show());
        });
    }

    // The flag reports onto the clipboard from the game's own SETTINGS page (over JNI), for players
    // with no lower screen: the result shows on the top screen as a short message.
    public static void exportFlagsNow() {
        final DwmActivity a = instance;
        if (a == null) return;
        a.runOnUiThread(() -> {
            if (!a.isFinishing())
                android.widget.Toast.makeText(a, FlagExport.export(a), android.widget.Toast.LENGTH_LONG).show();
        });
    }

    // The top screen at its fastest refresh (the Thor's runs at 120 Hz): HD Enhanced draws a picture
    // between each two game frames there. The game itself keeps to its own 59.73 frames a second.
    private void fastestRefresh() {
        if (Build.VERSION.SDK_INT < 23) return;
        Display d = getWindowManager().getDefaultDisplay();
        Display.Mode cur = d.getMode(), best = cur;
        for (Display.Mode m : d.getSupportedModes())
            if (m.getPhysicalWidth() == cur.getPhysicalWidth() && m.getPhysicalHeight() == cur.getPhysicalHeight()
                    && m.getRefreshRate() > best.getRefreshRate())
                best = m;
        Log.i("DwmActivity", "refresh " + cur.getRefreshRate() + " Hz, asking for " + best.getRefreshRate() + " Hz");
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.preferredDisplayModeId = best.getModeId();
        getWindow().setAttributes(lp);
    }

    @Override
    protected void onResume() {
        super.onResume();
        showPanel();
        hideSystemBars();
        try { nativeCommand(CMD_RESUME); } catch (UnsatisfiedLinkError ignored) { }
        Updater.onResume(this);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemBars();
    }

    // The game fills the whole top screen. SDL asks for that with the old system-UI flags, but on a
    // cold start Android drops them and leaves the status and navigation bars over the top and
    // bottom of the picture. So hide the bars here too, and again whenever they come back for good
    // (a swipe from the edge still shows them for a moment).
    private boolean barsWatched;

    private void hideSystemBars() {
        if (Build.VERSION.SDK_INT < 30) return;
        final Window w = getWindow();
        if (w == null) return;
        w.setDecorFitsSystemWindows(false);
        WindowInsetsController c = w.getInsetsController();
        if (c == null) return;
        c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        c.hide(WindowInsets.Type.systemBars());
        if (barsWatched) return;
        barsWatched = true;
        final View decor = w.getDecorView();
        decor.setOnApplyWindowInsetsListener((v, insets) -> {
            if (insets.isVisible(WindowInsets.Type.statusBars())
                    || insets.isVisible(WindowInsets.Type.navigationBars())) {
                v.removeCallbacks(rehide);
                v.postDelayed(rehide, 1500);
            }
            return v.onApplyWindowInsets(insets);
        });
    }

    private final Runnable rehide = () -> { if (hasWindowFocus()) hideSystemBars(); };

    // While the panel shows on the lower screen this activity stays visible when you leave it, so
    // SDL doesn't pause the game or send its background event: save the resume point and hold the
    // game here instead.
    // The screen going off pauses SDL's thread (super.onPause), so wait here, up to 0.8 s, until the
    // game's thread has saved: otherwise the save waits for the next resume, and closing the app
    // from the recent apps meanwhile loses the play since the last one.
    @Override
    protected void onPause() {
        try {
            nativeCommand(CMD_SUSPEND);
            long until = SystemClock.uptimeMillis() + 800;
            while (!nativeSuspended() && SystemClock.uptimeMillis() < until) {
                try { Thread.sleep(5); } catch (InterruptedException e) { break; }
            }
        } catch (UnsatisfiedLinkError ignored) { }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        DisplayManager dm = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        if (dm != null && displayListener != null) dm.unregisterDisplayListener(displayListener);
        hidePanel();
        if (instance == this) instance = null;
        super.onDestroy();
    }

    // the panel's Files button: the game closes (app.c saves the cartridge and the resume point on
    // the way out) and the launcher opens to import or export a save or change the ROM
    void openFiles() {
        Intent i = new Intent(this, LauncherActivity.class);
        i.putExtra(LauncherActivity.EXTRA_MANAGE, true);
        startActivity(i);
        finish();
    }

    void openLogin() {
        startActivity(new Intent(this, LoginActivity.class));
    }

    private void showPanel() {
        if (panel != null || isFinishing()) return;
        DisplayManager dm = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        Display[] displays = dm == null ? new Display[0] : dm.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION);
        if (displays.length == 0) {
            Log.i(TAG, "one display");
            return;
        }
        Presentation p = new PanelPresentation(this, displays[0]);
        try {
            p.show();
            panel = p;
            Log.i(TAG, "panel on display " + displays[0].getDisplayId());
        } catch (WindowManager.InvalidDisplayException e) {
            Log.e(TAG, "second display unavailable", e);
        }
    }

    private void hidePanel() {
        if (panel == null) return;
        try { panel.dismiss(); } catch (RuntimeException ignored) { }
        panel = null;
    }
}
