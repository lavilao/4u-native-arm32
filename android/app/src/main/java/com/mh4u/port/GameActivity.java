package com.mh4u.port;

import android.app.Dialog;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * MH4U: the SDL activity that starts the native runtime (libmain.so, main in app_native/android_main.cpp).
 *
 * The player's files go in the app's external folder (Android/data/<package>/files):
 *   launch.txt   game=, code=, user= (GameFolderActivity writes it)
 *   user/        saves, extra data, mh4u.ini, load/mods
 *   log.txt      this session's log (Share log)
 */
public class GameActivity extends SDLActivity {
    private static final String TAG = "MH4U";

    /** GameFolderActivity, the entry, checked everything in this process and started the game (startGame). */
    static volatile boolean entered;

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        // (who started it: "com.android.shell" for adb's am start, the test runs' way with a launch.txt of their own)
        android.net.Uri referrer = getReferrer();
        String by = referrer != null ? referrer.getHost() : null;
        if (!entered && !"com.android.shell".equals(by)) {
            // A start that didn't come through the entry: Android bringing the game's task back after its process ended
            // (Recents), a controller's USB start, another app. The entry's checks must come first (the app's folder, the
            // save folder's start gate with its in-use warning, the notices, the game's files and library), and SDL is made
            // only once in a process: this one ends at once, before the game runs, and PhoenixActivity opens the entry
            super.onCreate(savedInstanceState);  // (Android wants it; with finish() here no surface comes, so no game)
            Log.i(TAG, "a start without the entry (" + getIntent().getAction() + ", by " + by + "): through the entry");
            Intent intent = new Intent(this, PhoenixActivity.class);
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            intent.putExtra(PhoenixActivity.EXTRA_PID, Process.myPid());
            startActivity(intent);
            overridePendingTransition(0, 0);
            finish();
            new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(() -> Process.killProcess(Process.myPid()), 200);
            return;
        }
        Diag.install(this);  // (1.0.1: the versions seen, a Java crash's stack for Share log)
        try {  // (1.2: the settings' Check now only in the official app, the one that can update itself: Updater)
            if (Updater.official(this)) android.system.Os.setenv("MH_UPDATER", "1", true);
        } catch (Exception e) {
            Log.w(TAG, "updater: " + e);
        }
        getExternalFilesDir(null);  // (makes the folder, so the native side and adb can find it)
        if (!entered) AppHome.ensure(this);  // (a test run started with adb: the app's folder checked, as the entry does)
        SaveFolder.applyPending(this);  // (Settings -> Save folder, before the game reads the save: done by the gate already)
        SaveActivity.applyPending(this);  // (an imported save, before the game reads it: done by the gate already)
        ExtraImportActivity.applyPending(this);  // (imported event quests, before the game reads its extra data)
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        drawUnderCutout();
        pickRefreshRate();
        Diag.logToGame(this);  // (the phone and the app into log.txt, off this thread)
        Diag.watch(this);      // (and what changes while the game runs: the network, the heat, power saving)
        watching = true;
        watchRefreshRate();
        second = new SecondScreen(this);  // (1.0.2: the touch screen on a second display, when the player picks it)
        second.watch();
    }

    private boolean watching;
    private SecondScreen second;

    @Override
    protected void onDestroy() {
        if (watching) Diag.unwatch(this);
        if (rateListener != null) ((DisplayManager) getSystemService(DISPLAY_SERVICE)).unregisterDisplayListener(rateListener);
        rateListener = null;
        if (second != null) second.stop();
        second = null;
        super.onDestroy();
    }

    // (1.0.2) the second display's window closes while the app is away, and opens again when it is back
    @Override
    protected void onStart() {
        super.onStart();
        if (second != null) second.setStarted(true);
        // (1.2) back from the background: this device's mark in the save folder again, with a word when another device saved
        // or opened the save meanwhile (onStop took it out: a phone closed from there leaves none)
        SaveFolder.IO.execute(() -> {
            int what = SaveFolder.back(this);
            if (what != SaveFolder.BACK_FINE) runOnUiThread(() -> { backPending = what; if (hasWindowFocus()) backShow(); });
        });
    }

    // (1.2) what SaveFolder.back found, shown once this window has the focus
    private int backPending;
    private void backShow() {
        int what = backPending;
        backPending = 0;
        if (what != 0) SaveFolderActivity.backNotice(this, what);
    }

    @Override
    protected void onStop() {
        if (second != null) second.setStarted(false);
        SaveFolder.IO.execute(() -> SaveFolder.away(this));  // (1.2: the save as it is, the mark out)
        super.onStop();
    }

    /**
     * Settings > Graphics & Audio > Screen and HUD > Layout > On the second screen (app_native/android_main.cpp, by JNI from
     * the SDL thread): the native main loop wants the touch screen on the second display (true) or not any more (false).
     */
    public static void setSecondScreen(boolean on) {
        SDLActivity activity = mSingleton;
        if (activity instanceof GameActivity) {
            activity.runOnUiThread(() -> {
                SecondScreen s = ((GameActivity) activity).second;
                if (s != null) s.setWanted(on);
            });
        }
    }

    // (1.0.1, diag) the system's memory warnings and the window's mode, as events in log.txt with the session's time.
    // (1.0.2, S9) Memory short while the game runs (RUNNING_LOW, RUNNING_CRITICAL) or the app in the background from
    // MODERATE on: the renderer lowers the HD packs' texture budget and lets go of what it doesn't use (mh4n MemoryLow);
    // never for UI_HIDDEN or BACKGROUND alone, which every trip to the home screen gives.
    @Override
    public void onTrimMemory(int level) {
        if (watching) Diag.event("the system trims memory: " + Diag.trimLevel(level));
        if (level == TRIM_MEMORY_RUNNING_LOW || level == TRIM_MEMORY_RUNNING_CRITICAL || level >= TRIM_MEMORY_MODERATE) {
            try {
                nativeMemoryLow(level);
            } catch (UnsatisfiedLinkError e) {
                // (libmain.so not loaded: nothing to trim)
            }
        }
        super.onTrimMemory(level);
    }

    private static native void nativeMemoryLow(int level);

    @Override
    public void onLowMemory() {
        if (watching) Diag.event("the system is out of memory (onLowMemory)");
        super.onLowMemory();
    }

    @Override
    public void onMultiWindowModeChanged(boolean on, android.content.res.Configuration config) {
        if (watching) Diag.event(on ? "split screen / a window of its own" : "full screen again");
        super.onMultiWindowModeChanged(on, config);
    }

    @Override
    public void onConfigurationChanged(android.content.res.Configuration config) {
        if (watching)
            Diag.event("the configuration changed: " + config.screenWidthDp + "x" + config.screenHeightDp + " dp, "
                       + (config.orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE ? "landscape" : "portrait")
                       + ", " + config.densityDpi + " dpi");
        super.onConfigurationChanged(config);
    }

    /**
     * The game fills the screen beside a notch or a punch hole too. SDL lets the window under the cutout only from Android 11
     * (LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS, when it goes full screen); on Android 9 and 10 the window stayed beside it, and
     * in landscape the cutout's side showed a black strip (4u-native #60, an Infinix Note 8 on Android 10: 1640x720, the
     * game 1600 wide). There SHORT_EDGES does the same: in landscape the cutout is on a short edge.
     */
    private void drawUnderCutout() {
        if (Build.VERSION.SDK_INT < 28) return;
        try {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            int mode = Build.VERSION.SDK_INT >= 30 ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                                                   : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            if (lp.layoutInDisplayCutoutMode == mode) return;
            lp.layoutInDisplayCutoutMode = mode;
            getWindow().setAttributes(lp);
        } catch (Exception e) {
            Log.w(TAG, "cutout: " + e);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        pickRefreshRate();
        barsHandler.removeCallbacks(barsCheck);
        barsHandler.postDelayed(barsCheck, BARS_CHECK_MS);
    }

    @Override
    protected void onPause() {
        barsHandler.removeCallbacks(barsCheck);
        SaveFolder.IO.execute(() -> SaveFolder.remember(this));  // (1.2: the save as this device leaves it)
        super.onPause();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        // (the notification shade, a dialog of the system's, a call's screen: back from it, the bars hidden again)
        if (hasFocus) barsHandler.postDelayed(() -> hideBarsIfShown("the focus back"), 300);
        if (hasFocus) backShow();  // (1.2: a word kept for the window's focus: the game's window may be made again on its way back)
    }

    // ---- (fix1208) the system bars hidden again after a notification
    /**
     * After a notification the status bar stayed over the game on some phones (an Infinix Note 30, XOS 13: a black band at
     * the top, MH3U; the player saw it in the other ports too): SDL hides the bars once, and again 2 s after the old
     * visibility listener says they came back, which those phones never call. Here they are hidden again when the window
     * gets its focus back, and every BARS_CHECK_MS while it has it if the window's insets say a bar shows: from Android 11
     * through the insets controller, a swipe from the edge showing them for a moment (BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE),
     * before with SDL's own immersive flags. Not in split screen or a window of its own (DeX, freeform): the bars belong to
     * the system there.
     */
    static final long BARS_CHECK_MS = 3000;
    private final android.os.Handler barsHandler = new android.os.Handler(android.os.Looper.getMainLooper());
    private int barsTold;
    private final Runnable barsCheck = new Runnable() {
        @Override
        public void run() {
            if (hasWindowFocus()) hideBarsIfShown("a check");
            barsHandler.postDelayed(this, BARS_CHECK_MS);
        }
    };

    private void hideBarsIfShown(String when) {
        try {
            if (!mFullscreenModeActive || isInMultiWindowMode() || !hasWindowFocus()) return;
            View decor = getWindow().getDecorView();
            boolean shown;
            if (Build.VERSION.SDK_INT >= 30) {
                android.view.WindowInsets in = decor.getRootWindowInsets();
                shown = in != null && (in.isVisible(android.view.WindowInsets.Type.statusBars())
                                       || in.isVisible(android.view.WindowInsets.Type.navigationBars()));
            } else {
                int want = View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION;
                shown = (decor.getSystemUiVisibility() & want) != want;
            }
            if (!shown) return;
            if (Build.VERSION.SDK_INT >= 30) {
                android.view.WindowInsetsController c = getWindow().getInsetsController();
                if (c != null) {
                    c.setSystemBarsBehavior(android.view.WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                    c.hide(android.view.WindowInsets.Type.systemBars());
                }
            }
            decor.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.INVISIBLE);
            if (barsTold < 5 && watching) {
                barsTold++;
                Diag.event("the system bars showed over the game (" + when + "): hidden again" + (barsTold == 5 ? " (no more of these lines)" : ""));
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "system bars: " + e);
        }
    }

    /**
     * "Guardar y reiniciar" del menú de opciones (runtime/ui.c restart_application, por JNI desde el hilo de SDL):
     * PhoenixActivity, en su propio proceso, espera a que este termine (el código nativo hace exit(0) al volver de acá,
     * y su atexit guarda la caché de pipelines) y lanza la app de nuevo. Si no se puede, una excepción: el menú dice
     * entonces que el reinicio falló y el juego sigue.
     */
    public static void restartApp() {
        SDLActivity activity = mSingleton;
        if (activity == null) throw new IllegalStateException("restartApp: no activity");
        Intent intent = new Intent(activity, PhoenixActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        intent.putExtra(PhoenixActivity.EXTRA_PID, Process.myPid());
        activity.startActivity(intent);
        Log.i(TAG, "restart: PhoenixActivity, pid " + Process.myPid());
    }

    /** Los carteles del programa (SDL_ShowMessageBox) con los colores de la app (Look: el violeta del ícono del MH4U). */
    @Override
    protected void messageboxCreateAndShow(Bundle args) {
        final int page = Look.PAGE, ink = Look.TEXT, gold = Look.GOLD, edge = Look.EDGE;
        final Dialog dialog = new Dialog(this);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setCancelable(false);
        dialog.setOnDismissListener(d -> {
            synchronized (messageboxSelection) {
                messageboxSelection.notify();
            }
        });

        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24), dp(16), dp(24), dp(18));
        GradientDrawable plate = new GradientDrawable();
        plate.setColor(page);
        plate.setStroke(dp(2), edge);
        plate.setCornerRadius(dp(6));
        box.setBackground(plate);

        TextView title = new TextView(this);
        title.setText(args.getString("title"));
        title.setTextColor(gold);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 19);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setGravity(Gravity.CENTER);
        box.addView(title);
        View rule = new View(this);
        rule.setBackgroundColor(edge);
        LinearLayout.LayoutParams ruleSize = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(1));
        ruleSize.setMargins(0, dp(10), 0, dp(14));
        box.addView(rule, ruleSize);
        TextView message = new TextView(this);
        message.setText(args.getString("message"));
        message.setTextColor(ink);
        message.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        message.setGravity(Gravity.CENTER);
        box.addView(message);

        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER);
        row.setPadding(0, dp(16), 0, 0);
        int[] ids = args.getIntArray("buttonIds");
        String[] texts = args.getStringArray("buttonTexts");
        Button first = null;
        for (int i = 0; i < texts.length; i++) {
            final int id = ids[i];
            Button button = new Button(this);
            button.setText(texts[i]);
            button.setAllCaps(false);
            button.setTextColor(ink);
            Look.dress(button, 6);
            button.setOnClickListener(v -> {
                messageboxSelection[0] = id;
                dialog.dismiss();
            });
            LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(dp(120), dp(44));
            size.setMargins(dp(6), 0, dp(6), 0);
            row.addView(button, size);
            if (first == null) first = button;
        }
        box.addView(row);
        final Button main = first;
        dialog.setOnKeyListener((d, key, event) -> {  // (un joystick: A o B)
            if (main == null || (key != KeyEvent.KEYCODE_BUTTON_A && key != KeyEvent.KEYCODE_BUTTON_B
                    && key != KeyEvent.KEYCODE_ENTER && key != KeyEvent.KEYCODE_ESCAPE)) return false;
            if (event.getAction() == KeyEvent.ACTION_UP) main.performClick();
            return true;
        });
        dialog.setContentView(box);
        Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setLayout((int) (getResources().getDisplayMetrics().widthPixels * .52f), WindowManager.LayoutParams.WRAP_CONTENT);
        }
        dialog.show();
    }

    private int dp(int v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    /** El informe de entrada del log (app_native/controls.cpp, por JNI desde el hilo de SDL), como el del port de MHGU:
     *  los dispositivos de entrada como los lista Android y las teclas de mando de los que no se leen como mando. "" si
     *  nada cambió. */
    public static String inputReport(boolean changed) {
        return org.libsdl.app.SDLControllerManager.inputReport(changed);
    }

    /** Teclado y mouse conectados (app_native/controls.cpp, por JNI desde el hilo de SDL), como en el port de MHGU: 1 un
     *  teclado físico con letras, 2 un mouse, los dos sumados. Con los dos, las opciones muestran las teclas y el mouse. */
    public static int keyboardMouse() {
        return org.libsdl.app.SDLControllerManager.keyboardMouse();
    }

    /** (1.0.2) The window's display cutout, for the screens' layout (app_native/android_main.cpp, by JNI from SDL's thread):
     *  {its safe inset at the left, at the right, the window's width}, in the window's pixels; null when there is none or
     *  it isn't known (before Android 9, no window yet). Only the cutout: not the system bars nor the gestures' edges, which
     *  SDL's safe area counts too. */
    public static int[] cutoutSides() {
        SDLActivity activity = mSingleton;
        if (activity == null || Build.VERSION.SDK_INT < 28) return null;
        try {
            View decor = activity.getWindow().getDecorView();
            android.view.WindowInsets insets = decor.getRootWindowInsets();
            android.view.DisplayCutout cut = insets != null ? insets.getDisplayCutout() : null;
            if (cut == null) return null;
            return new int[] {cut.getSafeInsetLeft(), cut.getSafeInsetRight(), decor.getWidth()};
        } catch (Exception e) {
            Log.w(TAG, "cutout sides: " + e);
            return null;
        }
    }

    /** (1.0.2) The phone's keyboard over the window, for the chat window while Say something is typed (app_native/settings_panel.cpp keyboard_top, by JNI from
     *  the SDL thread): {its height over the window's bottom, the window's width, its height}, in the window's pixels; null when it
     *  isn't known. */
    public static int[] imeInsets() {
        SDLActivity activity = mSingleton;
        if (activity == null) return null;
        try {
            View decor = activity.getWindow().getDecorView();
            int ime = 0;
            if (Build.VERSION.SDK_INT >= 30) {
                android.view.WindowInsets insets = decor.getRootWindowInsets();
                if (insets != null) ime = insets.getInsets(android.view.WindowInsets.Type.ime()).bottom;
            } else {
                android.graphics.Rect r = new android.graphics.Rect();
                decor.getWindowVisibleDisplayFrame(r);
                ime = Math.max(0, decor.getHeight() - r.bottom);
            }
            return new int[] {ime, decor.getWidth(), decor.getHeight()};
        } catch (Exception e) {
            return null;
        }
    }

    /** Ajustes -> Licencias (runtime/ui.c show_licenses, por JNI desde el hilo de SDL). */
    public static void showLicenses() {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, LicensesActivity.class));
    }

    /** Settings -> Import save. */
    public static void showSaveImport() {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, SaveActivity.class));
    }

    /** Settings -> Import DLC and event quests (S37). */
    public static void showExtraImport() {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, ExtraImportActivity.class));
    }

    /** Settings -> Shortcut with your image (S56). */
    public static void showShortcut() {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, ShortcutActivity.class));
    }

    /**
     * (1.2) Settings -> System -> Check now (only shown in the official app: MH_UPDATER, onCreate): UpdateActivity asks
     * GitHub now, over the game.
     */
    public static void showUpdater() {
        SDLActivity activity = mSingleton;
        if (activity != null)
            activity.startActivity(new Intent(activity, UpdateActivity.class).putExtra(UpdateActivity.EXTRA_MODE, "manual")
                                                                             .putExtra(UpdateActivity.EXTRA_IN_GAME, true));
    }

    /** Settings -> Save folder. */
    public static void showSaveFolder() {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, SaveFolderActivity.class));
    }

    /** Settings -> Export save. */
    public static void showSaveExport() {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, SaveActivity.class).putExtra(SaveActivity.EXTRA_EXPORT, true));
    }

    /** Settings -> Graphics & Audio -> Import a driver (app_native/gpu_driver.cpp): DriverActivity, over the game. */
    public static void showDriverImport() {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, DriverActivity.class));
    }

    /** Settings -> Cheats -> Import cheats (app_native/content.cpp): ImportActivity, over the game. */
    public static void showCheatImport() { showImport(ImportActivity.CHEATS); }

    /** The layout editor's Picture -> Add pictures (app_native/touch.cpp img_tap): the buttons' own pictures. */
    public static void importPictures() {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, PicturesActivity.class));
    }

    /** Ajustes -> Perfiles de controles -> un perfil -> Exportar / Importar (app_native/touch.cpp, 1.0.2): su .zip, afuera o adentro. */
    public static void exportProfile() { startProfileZip(false); }
    public static void importProfile() { startProfileZip(true); }
    private static void startProfileZip(boolean in) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, ProfileZipActivity.class).putExtra("import", in));
    }

    /** Settings -> Mods -> Add a mod (.zip / folder) (app_native/content.cpp): ImportActivity, over the game. */
    public static void showModImport() { showImport(ImportActivity.MOD_ZIP); }
    public static void showModFolderImport() { showImport(ImportActivity.MOD_FOLDER); }

    private static void showImport(int kind) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, ImportActivity.class).putExtra(ImportActivity.KIND, kind));
    }

    /** Ajustes -> Compartir registro. */
    public static void showShareLog() {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, LogShareActivity.class));
    }

    /** El juego se cierra por un error (runtime/platform/android.c): la pantalla para compartir el registro, en su proceso. */
    public static void crashReport() {
        SDLActivity activity = mSingleton;
        if (activity == null) throw new IllegalStateException("crashReport: no activity");
        Intent intent = new Intent(activity, LogShareActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        intent.putExtra(LogShareActivity.EXTRA_CRASH, true);
        activity.startActivity(intent);
    }

    /** LAN (runtime/net/ldn.c): sin este permiso, muchos teléfonos descartan por Wi-Fi los paquetes de búsqueda de sala. */
    public static void lanSearch(boolean on) {
        SDLActivity activity = mSingleton;
        if (activity == null) return;
        try {
            synchronized (GameActivity.class) {
                if (lanLock == null) {
                    android.net.wifi.WifiManager wifi = (android.net.wifi.WifiManager) activity.getApplicationContext().getSystemService(WIFI_SERVICE);
                    if (wifi == null) return;
                    lanLock = wifi.createMulticastLock("mh4u-lan");
                    lanLock.setReferenceCounted(false);
                }
                if (on) lanLock.acquire();
                else if (lanLock.isHeld()) lanLock.release();
                Diag.event("LAN: Wi-Fi broadcasts " + (on ? "on" : "off"));
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "LAN: " + e);
        }
    }
    private static android.net.wifi.WifiManager.MulticastLock lanLock;

    /** Settings -> Build the game code: the on-phone builder, over the game (which starts again to load what it made). */
    public static void showBuilder() {
        SDLActivity activity = mSingleton;
        if (activity != null)
            activity.startActivity(new Intent(activity, BuilderActivity.class).putExtra(BuilderActivity.EXTRA_FROM_GAME, true));
    }

    /** Ajustes -> Carpeta del juego. */
    public static void showGameFolder() {
        SDLActivity activity = mSingleton;
        if (activity != null) {
            Intent intent = new Intent(activity, GameFolderActivity.class);
            intent.putExtra(GameFolderActivity.EXTRA_CHANGE, true);
            activity.startActivity(intent);
        }
    }

    /**
     * Cuánto antes de un vsync hay que entregar un búfer para que se vea en él (Display.getPresentationDeadlineNanos):
     * el margen de los presents con hora (present_pacing.cpp). 0 si no se sabe.
     */
    public static long presentationDeadlineNs() {
        SDLActivity activity = mSingleton;
        if (activity == null) return 0;
        try {
            Display display = Build.VERSION.SDK_INT >= 30 ? activity.getDisplay() : activity.getWindowManager().getDefaultDisplay();
            return display != null ? display.getPresentationDeadlineNanos() : 0;
        } catch (Exception e) {
            return 0;
        }
    }

    private static volatile float frameCap;  // (el límite de FPS de los ajustes; 0: aún no se sabe, o sin límite)

    /** El límite de FPS cambió (runtime/ui.c): la pantalla lo sigue. */
    public static void setFrameCap(float fps) {
        frameCap = fps;
        SDLActivity activity = mSingleton;
        if (activity instanceof GameActivity) activity.runOnUiThread(((GameActivity) activity)::pickRefreshRate);
    }

    private static volatile boolean frameGen;  // ([Graphics] FrameGen: the refresh rate at twice the limit, pickRefreshRate)

    /** [Graphics] FrameGen se prendió o se apagó (android_main.cpp, settings_panel.cpp): la pantalla elige de nuevo su tasa de refresco. */
    public static void setFrameGen(boolean on) {
        if (frameGen == on) return;
        frameGen = on;
        SDLActivity activity = mSingleton;
        if (activity instanceof GameActivity) activity.runOnUiThread(((GameActivity) activity)::pickRefreshRate);
    }

    // (1.0.1) The screen's refresh rate as it changes, the system's own switches too (a Galaxy S25 Ultra's panel went
    // 60 -> 120 -> 60 Hz by itself 3 minutes into a 30 FPS run with frame generation): an event in log.txt, with the rate
    // pickRefreshRate asked for. At most 40 a session (a panel that changes its rate by itself all the time)
    private DisplayManager.DisplayListener rateListener;
    private volatile float rateAsked;
    private float rateSeen;
    private int rateEvents;

    private void watchRefreshRate() {
        try {
            final DisplayManager dm = (DisplayManager) getSystemService(DISPLAY_SERVICE);
            Display display = Build.VERSION.SDK_INT >= 30 ? getDisplay() : getWindowManager().getDefaultDisplay();
            if (dm == null || display == null) return;
            final int id = display.getDisplayId();
            rateSeen = display.getRefreshRate();
            rateListener = new DisplayManager.DisplayListener() {
                @Override public void onDisplayAdded(int displayId) {}
                @Override public void onDisplayRemoved(int displayId) {}
                @Override public void onDisplayChanged(int displayId) {
                    if (displayId != id || rateEvents >= 40) return;
                    Display d = dm.getDisplay(id);
                    if (d == null) return;
                    float rate = d.getRefreshRate();
                    if (Math.abs(rate - rateSeen) < .5f) return;
                    rateEvents++;
                    Diag.event("the screen's refresh rate is now " + rate + " Hz, " + rateSeen + " Hz before (asked for "
                               + rateAsked + " Hz)" + (rateEvents == 40 ? " (no more of these this session)" : ""));
                    rateSeen = rate;
                }
            };
            dm.registerDisplayListener(rateListener, null);  // (on this thread, the interface's)
        } catch (Exception e) {
            Log.w(TAG, "refresh rate listener: " + e);
        }
    }

    /**
     * La tasa de refresco más baja que alcanza para el límite de FPS, nunca menos de 60: una pantalla a 120 Hz con el juego
     * a 60 gasta batería y calienta el teléfono sin mostrar nada más. Sin límite conocido, la más alta.
     * Con la generación de cuadros ([Graphics] FrameGen, 1.0.1): la más baja que sea el doble del límite o más, si la
     * pantalla tiene una (límite 60: 120 Hz; 30: 60 Hz), porque la imagen hecha entre dos del juego necesita el límite a la
     * mitad de la tasa o menos; si no tiene, la de siempre. Sin FrameGen, exactamente la de antes.
     */
    private void pickRefreshRate() {
        try {
            Display display = Build.VERSION.SDK_INT >= 30 ? getDisplay() : getWindowManager().getDefaultDisplay();
            if (display == null) return;
            Display.Mode current = display.getMode(), best = null, fastest = current, doubled = null;
            float want = frameCap > 0 ? Math.max(frameCap, 60) - .5f : Float.MAX_VALUE;
            float twice = frameGen && frameCap > 0 ? 2 * frameCap - .5f : Float.MAX_VALUE;  // (FrameGen off: never)
            for (Display.Mode m : display.getSupportedModes()) {
                if (m.getPhysicalWidth() != current.getPhysicalWidth() || m.getPhysicalHeight() != current.getPhysicalHeight()) continue;
                if (m.getRefreshRate() > fastest.getRefreshRate()) fastest = m;
                if (m.getRefreshRate() >= want && (best == null || m.getRefreshRate() < best.getRefreshRate())) best = m;
                if (m.getRefreshRate() >= twice && (doubled == null || m.getRefreshRate() < doubled.getRefreshRate())) doubled = m;
            }
            if (best == null) best = fastest;
            if (doubled != null) best = doubled;
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.preferredDisplayModeId = best.getModeId();
            lp.preferredRefreshRate = best.getRefreshRate();
            getWindow().setAttributes(lp);
            rateAsked = best.getRefreshRate();
            String fg = !frameGen || frameCap <= 0 ? "" : doubled != null ? ", frame generation: twice the limit or more"
                                                                          : ", frame generation: no rate twice the limit";
            Diag.event("display mode " + best.getPhysicalWidth() + "x" + best.getPhysicalHeight() + " @ " + best.getRefreshRate() + " Hz"
                       + (fg.isEmpty() ? "" : " (the FPS limit " + frameCap + fg + ")"));
        } catch (Exception e) {
            Log.w(TAG, "refresh rate: " + e);
        }
    }
}
