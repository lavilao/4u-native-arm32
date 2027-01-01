package com.mh4u.port;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInstaller;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.net.Uri;
import android.os.Bundle;
import android.provider.Settings;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.util.Locale;

/**
 * The in-app update's screen (1.2), in the game's style; the same class in MHGU, MHXX, MH4U and MH3U for Android (the
 * colours below and the names differ). Only for the official app (Updater.official); the work is Updater's.
 *  - offer (EXTRA_MODE "offer", from the start's notices: Notices.updateThen): the new version that the day's check found,
 *    its size and "See changes", Update and Not now. Not now (or Back) goes on to the game (RESULT_CANCELED).
 *  - manual ("manual", Settings -> System -> Check now: GameActivity.showUpdater, over the game): GitHub asked now, then
 *    the same card, or "you have the latest".
 * Update: the APK and its .sha256 downloaded (a bar, Cancel), everything checked (Updater.verify), the permission to
 * install apps from this source asked for when missing (Android's own page for it), the save backed up
 * (SaveBackup.beforeUpdate), then Android's own install screen. Anything that fails: nothing installed, and why.
 */
public class UpdateActivity extends Activity {
    private static final String TAG = "MH4U";
    static final String EXTRA_MODE = "mode", EXTRA_IN_GAME = "in_game";
    // the app's colours (Look): the screen, the plate, its text
    private static final int SCREEN = Look.PANEL, BOX = Look.PAGE, INK = Look.TEXT, DIM = Look.DIM;

    private enum State { CHECKING, CHECK_FAILED, UP_TO_DATE, NOT_OFFICIAL, AVAILABLE, NO_APK, CHANGES, DOWNLOADING, VERIFYING,
                         PERMISSION, BACKUP, CONFIRM, FAILED }

    private static volatile UpdateActivity live;  // (the one up: UpdateReceiver's answers come to it)

    private boolean es, inGame, manual;
    private State state;
    private Updater.Release release;
    private Updater.Download download;
    private File apk;          // the APK downloaded and checked (kept for Try again after an install that didn't finish)
    private boolean backedUp;  // (the save's backup made: once for this screen)
    private volatile int session = -1;  // (the install's session while Android asks: CONFIRM)
    private String failure;    // FAILED's text
    private long done, total;  // DOWNLOADING's
    private TextView title, body, line;
    private Bar bar;
    private LinearLayout buttons;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        live = this;
        es = Look.es();
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        manual = "manual".equals(getIntent().getStringExtra(EXTRA_MODE));
        inGame = getIntent().getBooleanExtra(EXTRA_IN_GAME, false);
        build();
        if (!Updater.official(this)) {
            show(State.NOT_OFFICIAL);
        } else if (manual) {
            check();
        } else {
            release = Notices.cachedRelease(this);
            if (release == null) {
                check();
            } else {
                show(release.size > 0 ? State.AVAILABLE : State.NO_APK);
            }
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        live = this;
        // (back from Android's page for installing apps from this source: on, the install goes on by itself)
        if (state == State.PERMISSION && getPackageManager().canRequestPackageInstalls()) backupAndInstall();
    }

    @Override
    protected void onDestroy() {
        if (live == this) live = null;
        if (download != null) download.cancel();
        super.onDestroy();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int k = e.getKeyCode();
        if (k == KeyEvent.KEYCODE_BACK || k == KeyEvent.KEYCODE_BUTTON_B || k == KeyEvent.KEYCODE_ESCAPE) {
            if (e.getAction() == KeyEvent.ACTION_UP) back();
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    /** Back (or B): what the screen's last button does. */
    private void back() {
        switch (state) {
            case DOWNLOADING: cancelDownload(); break;
            case CHANGES: show(State.AVAILABLE); break;
            case VERIFYING: case BACKUP: break;  // (a moment: it ends by itself)
            case PERMISSION: show(State.AVAILABLE); break;
            case CONFIRM: dropSession(); leave(); break;
            default: leave();
        }
    }

    private void leave() {
        setResult(RESULT_CANCELED);
        finish();
        overridePendingTransition(0, 0);
    }

    // ---- the screen
    private int dp(int v) { return Look.dp(this, v); }

    private void build() {
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(SCREEN);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setBackground(Look.plate(this, BOX, 8));
        box.setPadding(dp(24), dp(14), dp(24), dp(16));
        title = Look.text(this, "", 18, Look.GOLD, true);
        title.setGravity(Gravity.CENTER);
        box.addView(title);
        View rule = new View(this);
        rule.setBackgroundColor(Look.EDGE);
        LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(1));
        rl.setMargins(0, dp(8), 0, dp(10));
        box.addView(rule, rl);
        body = Look.text(this, "", 15, INK, false);
        body.setLineSpacing(dp(2), 1);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(body);
        box.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
        bar = new Bar(this);
        LinearLayout.LayoutParams bl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(14));
        bl.setMargins(0, dp(12), 0, dp(4));
        box.addView(bar, bl);
        line = Look.text(this, "", 13, DIM, false);
        line.setGravity(Gravity.CENTER);
        box.addView(line);
        buttons = new LinearLayout(this);
        buttons.setBaselineAligned(false);
        buttons.setPadding(0, dp(12), 0, 0);
        box.addView(buttons);
        DisplayMetrics m = getResources().getDisplayMetrics();
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(Math.min(dp(620), (int) (m.widthPixels * .92f)),
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER);
        lp.setMargins(0, dp(12), 0, dp(12));
        root.addView(box, lp);
        setContentView(root);
    }

    private void choices(Look.Choice... cs) {
        buttons.removeAllViews();
        buttons.setOrientation(cs.length > 3 ? LinearLayout.VERTICAL : LinearLayout.HORIZONTAL);
        Button first = null;
        for (Look.Choice ch : cs) {
            Button b = Look.button(this, ch.label, ch.main);
            b.setOnClickListener(v -> ch.action.run());
            LinearLayout.LayoutParams lp = Look.fit(this, b, 0, 1, 46);
            lp.setMargins(dp(5), 0, dp(5), 0);
            buttons.addView(b, lp);
            if (first == null) first = b;
        }
        if (first != null) first.requestFocus();  // (a pad: A presses the first)
    }

    private String mb(long bytes) {
        String s = String.format(Locale.ROOT, "%.1f MB", bytes / 1048576.0);
        return es ? s.replace('.', ',') : s;
    }

    private String repoPage() { return "github.com/khorne-hub/" + Notices.REPO; }

    /**
     * Play Protect's question about an APK it hasn't seen ("Scan app recommended": Scan app / Don't install app, and under
     * More details the install itself), as its buttons are named on a moto g06 (Android 15) and an RG406V (Android 13);
     * other phones name the install "Install anyway".
     */
    private String playProtectLine() {
        return es ? "Si Play Protect pregunta, toca Más detalles y después Instalar sin analizar (o Instalar de todos modos, según "
                    + "el teléfono), o Analizar app si lo prefieres."
                  : "If Play Protect asks, tap More details, then Install without scanning (or Install anyway, depending on the "
                    + "phone), or Scan app if you prefer.";
    }

    private void show(State s) {
        state = s;
        String mine = Notices.version(this);
        bar.setVisibility(s == State.DOWNLOADING ? View.VISIBLE : View.GONE);
        line.setVisibility(View.GONE);
        switch (s) {
            case CHECKING:
                title.setText(es ? "BUSCANDO ACTUALIZACIONES" : "CHECKING FOR UPDATES");
                body.setText(es ? "Preguntando a GitHub cuál es la última versión (no se envía nada más)…"
                                : "Asking GitHub for the latest version (nothing else is sent)…");
                choices(new Look.Choice(es ? "Cancelar" : "Cancel", false, this::leave));
                break;
            case CHECK_FAILED:
                title.setText(es ? "NO SE PUDO BUSCAR" : "COULDN'T CHECK");
                body.setText(es ? "No se pudo preguntar a GitHub por la última versión (" + failure + "). Revisa la conexión y prueba otra vez."
                                : "GitHub couldn't be asked for the latest version (" + failure + "). Check the connection and try again.");
                choices(new Look.Choice(es ? "Reintentar" : "Try again", true, this::check),
                        new Look.Choice(es ? "Cerrar" : "Close", false, this::leave));
                break;
            case UP_TO_DATE:
                title.setText(es ? "ESTÁS AL DÍA" : "YOU'RE UP TO DATE");
                body.setText(es ? "Tienes la última versión, la " + mine + "." : "You have the latest version, " + mine + ".");
                choices(new Look.Choice(es ? "Cerrar" : "Close", true, this::leave));
                break;
            case NOT_OFFICIAL:
                title.setText(es ? "SIN ACTUALIZACIÓN DESDE LA APP" : "NO IN-APP UPDATE");
                body.setText(es ? "Esta copia no está firmada por khorne-hub, así que no es la app oficial y no se actualiza desde aquí. "
                                  + "Las versiones oficiales están solo en " + repoPage() + "."
                                : "This copy isn't signed by khorne-hub, so it isn't the official app and doesn't update from here. "
                                  + "The official versions are only at " + repoPage() + ".");
                choices(new Look.Choice(es ? "Cerrar" : "Close", true, this::leave));
                break;
            case AVAILABLE:
                title.setText(es ? "HAY UNA VERSIÓN NUEVA" : "A NEW VERSION IS OUT");
                body.setText(es ? "Versión " + release.version + " (tienes la " + mine + "). Descarga: " + mb(release.size) + ".\n\n"
                                  + "Actualizar la descarga de " + repoPage() + ", comprueba que sea la oficial y copia tu partida. "
                                  + "Después Android te pide confirmar la instalación. Tu partida, tus ajustes y el código del juego se quedan como están."
                                  + (inGame ? "\n\nInstalarla cierra el juego: guarda tu cacería antes." : "")
                                  + "\n\n" + playProtectLine()
                                : "Version " + release.version + " (you have " + mine + "). Download: " + mb(release.size) + ".\n\n"
                                  + "Update downloads it from " + repoPage() + ", checks that it is the official one and backs up your save. "
                                  + "Then Android asks you to confirm the install. Your save, your settings and the game code stay as they are."
                                  + (inGame ? "\n\nInstalling it closes the game: save your hunt first." : "")
                                  + "\n\n" + playProtectLine());
                choices(new Look.Choice(es ? "Actualizar" : "Update", true, this::startDownload),
                        new Look.Choice(es ? "Ver cambios" : "See changes", false, () -> show(State.CHANGES)),
                        new Look.Choice(es ? "Ahora no" : "Not now", false, this::leave));
                break;
            case NO_APK:
                title.setText(es ? "HAY UNA VERSIÓN NUEVA" : "A NEW VERSION IS OUT");
                body.setText(es ? "La versión " + release.version + " ya está publicada, pero todavía no trae el APK. Prueba más tarde, "
                                  + "o mírala en " + repoPage() + "."
                                : "Version " + release.version + " is out, but it doesn't have its APK yet. Try later, or see it at "
                                  + repoPage() + ".");
                choices(new Look.Choice(es ? "Ver la página" : "View the page", true, this::openPage),
                        new Look.Choice(es ? "Ahora no" : "Not now", false, this::leave));
                break;
            case CHANGES:
                title.setText(es ? "CAMBIOS DE LA " + release.version : "WHAT'S NEW IN " + release.version);
                body.setText(release.notes.isEmpty() ? (es ? "La versión no trae texto." : "The release has no text.") : release.notes);
                choices(new Look.Choice(es ? "Volver" : "Back", true, () -> show(State.AVAILABLE)));
                break;
            case DOWNLOADING:
                title.setText(es ? "DESCARGANDO LA " + release.version : "DOWNLOADING " + release.version);
                body.setText(es ? "Desde " + repoPage() + ". Puedes cancelar cuando quieras: no se instala nada hasta el final."
                                : "From " + repoPage() + ". You can cancel at any time: nothing is installed until the end.");
                progress();
                choices(new Look.Choice(es ? "Cancelar" : "Cancel", false, this::cancelDownload));
                break;
            case VERIFYING:
                title.setText(es ? "COMPROBANDO" : "CHECKING");
                body.setText(es ? "Se comprueba que la descarga esté entera (SHA-256), que esté firmada por khorne-hub, que sea esta app y que sea más nueva…"
                                : "Checking that the download is whole (SHA-256), signed by khorne-hub, this app, and newer…");
                choices();
                break;
            case PERMISSION:
                title.setText(es ? "FALTA UN PERMISO" : "ONE PERMISSION IS MISSING");
                body.setText(es ? "Para instalar la actualización, Android necesita que le permitas a esta app instalar apps. "
                                  + "Toca Abrir ajustes, activa \"Permitir de esta fuente\" (o \"Confiar en esta fuente\", según el teléfono) "
                                  + "y vuelve: la instalación sigue sola. "
                                  + "Solo se usa para instalar versiones oficiales de esta app."
                                : "To install the update, Android needs you to let this app install apps. Tap Open settings, "
                                  + "turn on \"Allow from this source\" (or \"Trust this source\", depending on the phone) and come "
                                  + "back: the install goes on by itself. It is only "
                                  + "used to install official versions of this app.");
                choices(new Look.Choice(es ? "Abrir ajustes" : "Open settings", true, this::openInstallSetting),
                        new Look.Choice(es ? "Cancelar" : "Cancel", false, () -> show(State.AVAILABLE)));
                break;
            case BACKUP:
                title.setText(es ? "COPIANDO TU PARTIDA" : "BACKING UP YOUR SAVE");
                body.setText(es ? "Antes de instalar se guarda una copia de tu partida…" : "Before installing, your save is copied…");
                choices();
                break;
            case CONFIRM:
                title.setText(es ? "CONFIRMA LA INSTALACIÓN" : "CONFIRM THE INSTALL");
                body.setText(es ? "Android te pide que confirmes la actualización a la " + release.version + ": toca Actualizar en su "
                                  + "pantalla. La app se cierra mientras se instala; después ábrela otra vez.\n\n" + playProtectLine()
                                  + "\n\nSi no aparece ninguna pantalla de Android, toca Reintentar (no se descarga otra vez)."
                                : "Android asks you to confirm the update to " + release.version + ": tap Update on its screen. "
                                  + "The app closes while it installs; then open it again.\n\n" + playProtectLine()
                                  + "\n\nIf no screen of Android's shows, tap Try again (nothing downloads again).");
                // (Android's question, or Play Protect's, that never showed: the session given up and asked again, the APK
                // already downloaded and checked; Close gives it up too, so nothing installs later by itself)
                choices(new Look.Choice(es ? "Reintentar" : "Try again", false, () -> { dropSession(); retry(); }),
                        new Look.Choice(es ? "Cerrar" : "Close", false, () -> { dropSession(); leave(); }));
                break;
            case FAILED:
                title.setText(es ? "NO SE INSTALÓ" : "NOT INSTALLED");
                body.setText(failure);
                choices(new Look.Choice(es ? "Reintentar" : "Try again", true, this::retry),
                        new Look.Choice(es ? "Cerrar" : "Close", false, this::leave));
                break;
        }
    }

    private void progress() {
        bar.set(total > 0 ? (float) done / total : 0);
        line.setVisibility(View.VISIBLE);
        line.setText(total > 0 ? (es ? mb(done) + " de " + mb(total) : mb(done) + " of " + mb(total))
                                 + String.format(Locale.ROOT, " (%d %%)", (int) (done * 100 / total))
                               : mb(done));
    }

    private void openPage() {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/khorne-hub/" + Notices.REPO + "/releases/latest")));
        } catch (ActivityNotFoundException ignored) {
        }
        leave();
    }

    // ---- the work
    private void check() {
        show(State.CHECKING);
        new Thread(() -> {
            try {
                Updater.Release r = Updater.latest();
                Notices.keep(this, r);
                runOnUiThread(() -> {
                    release = r;
                    if (isFinishing()) return;
                    if (!Notices.newer(r.tag, Notices.version(this))) show(State.UP_TO_DATE);
                    else show(r.size > 0 ? State.AVAILABLE : State.NO_APK);
                });
            } catch (Exception e) {
                Log.i(TAG, "updater: the check: " + e);
                runOnUiThread(() -> {
                    failure = e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName();
                    if (!isFinishing()) show(State.CHECK_FAILED);
                });
            }
        }, "update-check").start();
    }

    private void startDownload() {
        if (release == null) return;
        done = 0;
        total = release.size;
        show(State.DOWNLOADING);
        final Updater.Download d = new Updater.Download();
        download = d;
        final String name = Updater.apkName(release.version), tag = release.tag;
        new Thread(() -> {
            try {
                File dir = Updater.folder(this);
                File got = new File(dir, name), sha = new File(dir, name + ".sha256");
                d.get(Updater.fileUrl(tag, name + ".sha256"), sha, 4 << 10, null);
                d.get(Updater.fileUrl(tag, name), got, Updater.MAX_APK, (n, t) -> runOnUiThread(() -> {
                    if (state != State.DOWNLOADING) return;
                    done = n;
                    if (t > 0) total = t;
                    progress();
                }));
                runOnUiThread(() -> show(State.VERIFYING));
                String want = Updater.expectedSha(sha, name);
                Updater.verify(this, got, want);
                Log.i(TAG, "updater: " + name + " checked (SHA-256 " + want + ", khorne-hub's certificate, a newer versionCode)");
                runOnUiThread(() -> {
                    apk = got;
                    download = null;
                    if (!isFinishing()) backupAndInstall();
                });
            } catch (Updater.Cancelled e) {
                Log.i(TAG, "updater: cancelled");
                runOnUiThread(() -> {
                    download = null;
                    if (!isFinishing()) show(State.AVAILABLE);
                });
            } catch (Exception e) {
                Log.w(TAG, "updater: " + e);
                String why = reason(e);
                runOnUiThread(() -> {
                    download = null;
                    failure = why;
                    if (!isFinishing()) show(State.FAILED);
                });
            }
        }, "update-download").start();
    }

    private void dropSession() {
        int id = session;
        session = -1;
        if (id != -1) Updater.abandon(this, id);
    }

    /** Try again: an APK already downloaded and checked goes on to the install; else the download again. */
    private void retry() {
        if (apk != null && apk.isFile()) backupAndInstall();
        else startDownload();
    }

    private void cancelDownload() {
        if (download != null) download.cancel();
    }

    /** The checks' failures in words the player can act on. */
    private String reason(Exception e) {
        String detail = e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName();
        String code = e instanceof Updater.Refused ? ((Updater.Refused) e).code : "";
        String nothing = es ? " No se instaló nada." : " Nothing was installed.";
        switch (code) {
            case "sha":
                return (es ? "La descarga no coincide con la suma SHA-256 que publica la versión: se dañó en el camino o no es el archivo de la versión."
                           : "The download doesn't match the SHA-256 the release publishes: it was damaged on the way, or it isn't the release's file.")
                       + nothing + (es ? " Prueba otra vez." : " Try again.");
            case "sha_file":
                return (es ? "El archivo .sha256 de la versión no se pudo leer (" + detail + ")."
                           : "The release's .sha256 file couldn't be read (" + detail + ").") + nothing;
            case "signature":
                return (es ? "El APK descargado no está firmado por khorne-hub, así que no es el oficial."
                           : "The downloaded APK isn't signed by khorne-hub, so it isn't the official one.") + nothing;
            case "package":
                return (es ? "El APK descargado es de otra app (" + detail + ")." : "The downloaded APK is another app's (" + detail + ").") + nothing;
            case "version": {
                String[] n = detail.split("/");
                String theirs = n[0], mine = n.length > 1 ? n[1] : "?";
                return (es ? "El APK descargado no es más nuevo que esta versión (su número interno es " + theirs + " y el de esta, " + mine + ")."
                           : "The downloaded APK isn't newer than this version (its internal number is " + theirs + ", this one's " + mine + ").") + nothing;
            }
            case "not_apk":
                return (es ? "Android no puede leer la descarga como un APK." : "Android can't read the download as an APK.") + nothing;
            case "redirect":
                return (es ? "La descarga quiso ir a una dirección que no es de GitHub (" + detail + ")."
                           : "The download tried to go to an address that isn't GitHub's (" + detail + ").") + nothing;
            case "backup":
                return (es ? "No se pudo copiar tu partida antes de instalar (" + detail + "). Libera espacio y prueba otra vez."
                           : "Your save couldn't be backed up before installing (" + detail + "). Free some space and try again.") + nothing;
            default:
                return (es ? "La descarga falló (" + detail + "). Revisa la conexión y prueba otra vez."
                           : "The download failed (" + detail + "). Check the connection and try again.") + nothing;
        }
    }

    private void openInstallSetting() {
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName())));
        } catch (ActivityNotFoundException e) {
            try {
                startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + getPackageName())));
            } catch (ActivityNotFoundException ignored) {
            }
        }
    }

    /** The permission, then the save's backup, then the install (Android's own screen asks the player). */
    private void backupAndInstall() {
        if (apk == null || !apk.isFile()) {
            startDownload();
            return;
        }
        if (!getPackageManager().canRequestPackageInstalls()) {
            show(State.PERMISSION);
            return;
        }
        show(State.BACKUP);
        final File file = apk;
        final String to = release.version;
        new Thread(() -> {
            String err = null;
            try {
                if (!backedUp) Log.i(TAG, "updater: save backup: " + SaveBackup.beforeUpdate(this, to));
                backedUp = true;
                Notices.updating(this, to);
                session = Updater.install(this, file);
            } catch (Exception e) {
                Log.w(TAG, "updater: " + e);
                err = e instanceof SaveBackup.Failed ? reason(new Updater.Refused("backup", e.getMessage())) : reason(e);
            }
            final String why = err;
            runOnUiThread(() -> {
                if (why != null) {
                    failure = why;
                    show(State.FAILED);
                } else {
                    show(State.CONFIRM);
                }
            });
        }, "update-install").start();
    }

    // ---- UpdateReceiver's answers
    /** Android's screen that asks the player, over this one when it is up. */
    static void askPlayer(Context c, Intent ask) {
        UpdateActivity a = live;
        try {
            if (a != null && !a.isFinishing()) {
                a.startActivity(ask);
            } else {
                ask.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                c.startActivity(ask);
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "updater: the confirmation screen: " + e);
            installEnded(c, PackageInstaller.STATUS_FAILURE, String.valueOf(e.getMessage()));
        }
    }

    /** The install didn't go through: cancelled by the player, or refused by Android. */
    static void installEnded(Context c, int status, String message) {
        Notices.updating(c, null);
        UpdateActivity a = live;
        if (a == null) return;
        a.session = -1;  // (it ended: nothing to give up)
        a.runOnUiThread(() -> {
            boolean es = a.es;
            String m = message == null || message.isEmpty() ? "" : " (" + message + ")";
            switch (status) {
                case PackageInstaller.STATUS_FAILURE_ABORTED:
                    // (the phone's app check, Play Protect, answered "don't install": INSTALL_FAILED_VERIFICATION_FAILURE)
                    if (message != null && message.contains("VERIFICATION"))
                        a.failure = es ? "La revisión de apps del teléfono (Play Protect) no dejó instalarla. Tu versión sigue como estaba.\n\n"
                                         + "Toca Reintentar (no se descarga otra vez): " + lower(a.playProtectLine()) + " También puedes "
                                         + "instalarla a mano desde github.com/khorne-hub/" + Notices.REPO + "."
                                       : "The phone's app check (Play Protect) didn't let it install. Your version is as it was.\n\n"
                                         + "Tap Try again (nothing downloads again): " + lower(a.playProtectLine()) + " You can also "
                                         + "install it by hand from github.com/khorne-hub/" + Notices.REPO + ".";
                    else
                        a.failure = es ? "Cancelaste la instalación. Tu versión sigue como estaba." : "You cancelled the install. Your version is as it was.";
                    break;
                case PackageInstaller.STATUS_FAILURE_STORAGE:
                    a.failure = es ? "No hay espacio para instalarla" + m + ". Libera espacio y prueba otra vez."
                                   : "There isn't room to install it" + m + ". Free some space and try again.";
                    break;
                case PackageInstaller.STATUS_FAILURE_BLOCKED:
                    a.failure = es ? "Android bloqueó la instalación" + m + "." : "Android blocked the install" + m + ".";
                    break;
                default:
                    a.failure = es ? "Android no instaló la actualización" + m + ". Tu versión sigue como estaba."
                                   : "Android didn't install the update" + m + ". Your version is as it was.";
            }
            a.show(State.FAILED);
        });
    }

    private static String lower(String s) { return s.isEmpty() ? s : Character.toLowerCase(s.charAt(0)) + s.substring(1); }

    /** The download's bar, in the plate's colours. */
    private static final class Bar extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF r = new RectF();
        private float fill;

        Bar(Context c) { super(c); }

        void set(float f) {
            fill = Math.max(0, Math.min(1, f));
            invalidate();
        }

        @Override
        protected void onDraw(Canvas c) {
            float h = getHeight(), w = getWidth(), round = h / 2;
            r.set(0, 0, w, h);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(SCREEN);
            c.drawRoundRect(r, round, round, paint);
            if (fill > 0) {
                r.set(0, 0, Math.max(h, w * fill), h);
                paint.setColor(Look.GOLD);
                c.drawRoundRect(r, round, round, paint);
            }
            r.set(1, 1, w - 1, h - 1);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(2);
            paint.setColor(Look.EDGE);
            c.drawRoundRect(r, round, round, paint);
        }
    }
}
