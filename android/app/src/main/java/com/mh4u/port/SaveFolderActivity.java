package com.mh4u.port;

import android.Manifest;
import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

/**
 * Settings -> Save folder (and the start gate's "Choose folder"): where the save is kept. The change is not made here:
 * the game holds the save in memory and could write it at any moment, so the choice waits in
 * save_folder_pending.txt and the app restarts; SaveFolder.applyPending copies the saves before the game runs again.
 * gate() is the start gate GameFolderActivity runs before the game: the folder gone, the permission lost, an empty
 * folder that had a save, two versions left by a sync app, the save open elsewhere. The same screens and texts as MHGU
 * for Android's. An imported save (SaveActivity) is applied there too, with a notice of what came in.
 */
public class SaveFolderActivity extends Activity {
    static final String EXTRA_GATE = "gate";  // (opened by the start gate: the game isn't running, Cancel goes back to it)
    static final String EXTRA_KHORNE = "khorne";  // (1.2: the start's card said Yes without the permission: asked here)
    private static final int PICK = 1, ACCESS = 2;
    private static final int BROWSE = 1, KHORNE = 2;  // (what waits for the permission)

    private boolean es, committed, gate;
    private int waitingFor;
    private TextView status, now, khorneText;
    private Button choose, own, khorneUse;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        es = Look.es();
        gate = getIntent().getBooleanExtra(EXTRA_GATE, false);
        int pad = Look.dp(this, 14);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(pad * 2, Look.dp(this, 8), pad * 2, Look.dp(this, 6));

        TextView title = Look.text(this, es ? "CARPETA DE PARTIDAS" : "SAVE FOLDER", 20, Look.GOLD, true);
        title.setGravity(Gravity.CENTER);
        page.addView(title);
        // (an SD card only from Android 11: before, Android lets no app write on a removable card outside its own folder,
        // and the folder browser offers a card only when the game can write in it)
        boolean card = Build.VERSION.SDK_INT >= 30;
        TextView intro = Look.text(this, es
                ? (card ? "Guarda tu partida en la carpeta que elijas: en este dispositivo, en su tarjeta SD o en una que una app de "
                          + "sincronización comparta con tus otros dispositivos."
                        : "Guarda tu partida en la carpeta que elijas: en este dispositivo o en una que una app de sincronización "
                          + "comparta con tus otros dispositivos.")
                : (card ? "Keep your save in a folder of your choice: on this device, on its SD card, or in one a sync app shares "
                          + "with your other devices."
                        : "Keep your save in a folder of your choice: on this device, or in one a sync app shares with your other "
                          + "devices."), 14, Look.TEXT, false);
        intro.setGravity(Gravity.CENTER);
        intro.setPadding(0, Look.dp(this, 2), 0, Look.dp(this, 4));
        page.addView(intro);
        now = Look.text(this, "", 14, Look.GOLD, true);
        now.setGravity(Gravity.CENTER);
        now.setPadding(0, 0, 0, Look.dp(this, 8));
        page.addView(now);

        // (1.2) khorne-ports: one folder for every port's saves, for a sync app to carry
        LinearLayout kp = new LinearLayout(this);
        kp.setOrientation(LinearLayout.VERTICAL);
        kp.setBackground(Look.plate(this, Look.PANEL, 6));
        kp.setPadding(Look.dp(this, 14), Look.dp(this, 10), Look.dp(this, 14), Look.dp(this, 10));
        kp.addView(Look.text(this, es ? "SINCRONIZAR CON KHORNE-PORTS" : "SYNC WITH KHORNE-PORTS", 13, Look.GOLD, true));
        khorneText = Look.text(this, "", 13, Look.TEXT, false);
        khorneText.setPadding(0, Look.dp(this, 4), 0, Look.dp(this, 8));
        kp.addView(khorneText);
        LinearLayout kpRow = new LinearLayout(this);
        kpRow.setGravity(Gravity.CENTER);
        kpRow.setBaselineAligned(false);
        khorneUse = Look.button(this, es ? "Usar khorne-ports (sincronizar)" : "Use khorne-ports (sync)", true);
        khorneUse.setOnClickListener(v -> khorne());
        kpRow.addView(khorneUse, params(khorneUse, 1));
        Button help = Look.button(this, es ? "Sincronizar entre dispositivos" : "Sync between devices", false);
        help.setOnClickListener(v -> help(this));
        kpRow.addView(help, params(help, 1));
        kp.addView(kpRow);
        LinearLayout.LayoutParams kpAt = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        kpAt.setMargins(0, 0, 0, Look.dp(this, 10));
        page.addView(kp, kpAt);

        LinearLayout columns = new LinearLayout(this);
        columns.setOrientation(LinearLayout.HORIZONTAL);
        columns.addView(column(es ? "CÓMO FUNCIONA" : "HOW IT WORKS", es
                ? "• Tu partida se copia a la carpeta antes de cambiar nada.\n"
                  + "• Si la carpeta ya tiene una partida, eliges cuál se queda; la otra queda guardada en una copia, en save_backups.\n"
                  + "• Las tarjetas de gremio, las misiones de evento y el Felyne van con ella.\n"
                  + "• El juego se reinicia para usar la carpeta: guarda antes."
                : "• Your save is copied to the folder before anything changes.\n"
                  + "• If the folder already has a save, you choose which one stays; the other is kept in a copy, in save_backups.\n"
                  + "• The guild cards, event quests and the Palico go with it.\n"
                  + "• The game restarts to use the folder: save first.", true),
                new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        columns.addView(column(es ? "EN DOS DISPOSITIVOS" : "ON TWO DEVICES", es
                ? "• Caza en uno a la vez.\n"
                  + "• Deja que la app de sincronización termine antes de abrir el juego en el otro.\n"
                  + "• Los dos comparten los mismos tres cazadores."
                : "• Hunt on one at a time.\n"
                  + "• Let the sync app finish before opening the game on the other.\n"
                  + "• Both share the same three hunters.", false),
                new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        page.addView(columns);

        ScrollView scroll = new ScrollView(this);
        scroll.setVerticalFadingEdgeEnabled(true);  // (1.2: a page taller than a 4:3 screen fades out above the buttons)
        scroll.setFadingEdgeLength(Look.dp(this, 28));
        scroll.addView(page);
        LinearLayout whole = new LinearLayout(this);
        whole.setOrientation(LinearLayout.VERTICAL);
        whole.setBackgroundColor(Look.PAGE);
        whole.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
        status = Look.text(this, "", 14, Look.GOLD, false);
        status.setGravity(Gravity.CENTER);
        status.setPadding(pad * 2, Look.dp(this, 4), pad * 2, Look.dp(this, 4));
        status.setVisibility(View.GONE);  // (no room to lose on a 4:3 screen until there is a message)
        whole.addView(status);

        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER);
        row.setBaselineAligned(false);
        row.setPadding(pad, Look.dp(this, 8), pad, Look.dp(this, 10));  // (1.2: a gap above: the page scrolls under it, it isn't cut by it)
        choose = Look.button(this, "", true);
        choose.setOnClickListener(v -> choose());
        row.addView(choose, params(choose, 1.3f));
        own = Look.button(this, es ? "Usar la carpeta propia del juego" : "Use the game's own folder", false);
        own.setOnClickListener(v -> backToOwn());
        row.addView(own, params(own, 1.3f));
        Button leave = Look.button(this, es ? "Cancelar" : "Cancel", false);
        leave.setOnClickListener(v -> { if (gate) backToGate(); else finish(); });
        row.addView(leave, params(leave, 0.8f));
        whole.addView(row);
        whole.setOnApplyWindowInsetsListener((v, insets) -> {  // (the buttons stay above the system's bar)
            v.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(), insets.getSystemWindowInsetRight(),
                    insets.getSystemWindowInsetBottom());
            return insets;
        });
        setContentView(whole);
        refresh();
        choose.requestFocus();  // (a console's pad: A presses it)
        if (getIntent().getBooleanExtra(EXTRA_KHORNE, false)) khorne();
    }

    /** (1.2) A button's place that grows with its label (Look.fit: on a 4:3 screen a label of two lines was cut). */
    private LinearLayout.LayoutParams params(Button b, float weight) {
        LinearLayout.LayoutParams lp = Look.fit(this, b, weight > 0 ? 0 : LinearLayout.LayoutParams.WRAP_CONTENT, weight, 46);
        lp.setMargins(Look.dp(this, 6), 0, Look.dp(this, 6), 0);
        return lp;
    }

    private LinearLayout column(String title, String body, boolean framed) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        if (framed) {
            c.setBackground(Look.plate(this, Look.PANEL, 6));
            c.setPadding(Look.dp(this, 14), Look.dp(this, 10), Look.dp(this, 14), Look.dp(this, 10));
        } else {
            c.setPadding(Look.dp(this, 18), 0, 0, 0);
        }
        c.addView(Look.text(this, title, 13, Look.GOLD, true));
        TextView t = Look.text(this, body, 13, Look.TEXT, false);
        t.setPadding(0, Look.dp(this, 4), 0, 0);
        t.setLineSpacing(Look.dp(this, 1), 1);
        c.addView(t);
        return c;
    }

    private void refresh() {
        File f = SaveFolder.chosen(this);
        now.setText(f == null ? (es ? "Ahora: la carpeta propia del juego" : "Now: the game's own folder")
                              : (es ? "Ahora: " : "Now: ") + shown(f));
        own.setVisibility(f == null ? View.GONE : View.VISIBLE);
        choose.setText(SaveFolder.hasAccess(this) ? (es ? "Elegir carpeta" : "Choose folder")
                                                  : (es ? "Dar permiso y elegir carpeta" : "Give permission and choose folder"));
        boolean uses = SaveFolder.usesKhorne(this);
        String mine = "khorne-ports/" + SaveFolder.KP_PORT;
        khorneText.setText(uses
                ? (es ? "Tu partida está en " + mine + ". Sincroniza la carpeta khorne-ports con una app para llevarla a tu PC y a tus "
                        + "otros teléfonos."
                      : "Your save is in " + mine + ". Sync the khorne-ports folder with an app to take it to your PC and your other phones.")
                : (es ? "Una carpeta para las partidas de todos los ports de KHORNE, con una carpeta por juego: " + mine + ". "
                        + "Sincronízala con una app y tu cacería sigue en tu PC y en tus otros teléfonos."
                      : "One folder for the saves of every KHORNE port, a folder for each game: " + mine + ". Sync it with an app "
                        + "and your hunt goes on on your PC and your other phones."));
        khorneUse.setVisibility(uses ? View.GONE : View.VISIBLE);
    }

    /** A folder as the player knows it: from the storage's root. */
    private String shown(File f) {
        String p = f.getAbsolutePath(), root = android.os.Environment.getExternalStorageDirectory().getAbsolutePath();
        return p.startsWith(root + "/") ? p.substring(root.length() + 1) : p;
    }

    private void say(String s, boolean bad) {
        status.setTextColor(bad ? Look.ALERT : Look.GOLD);
        status.setText(s);
        status.setVisibility(View.VISIBLE);
    }

    // ---- the folder
    private void choose() {
        if (SaveFolder.hasAccess(this)) { browse(); return; }
        askAccess(BROWSE);
    }

    private void askAccess(int then) {
        waitingFor = then;
        if (Build.VERSION.SDK_INT < 30) {
            requestPermissions(new String[] {Manifest.permission.READ_EXTERNAL_STORAGE, Manifest.permission.WRITE_EXTERNAL_STORAGE}, ACCESS);
            return;
        }
        say(es ? "Activa el acceso a todos los archivos y vuelve. El juego solo escribe en la carpeta de partidas que elijas."
               : "Turn on access to all files and come back. The game only writes in the save folder you choose.", false);
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName())));
        } catch (ActivityNotFoundException e) {
            startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    /** From the start gate: the app opens again, and the gate looks at the folder again. */
    private void backToGate() {
        Intent launch = getPackageManager().getLaunchIntentForPackage(getPackageName());
        if (launch != null) {
            launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
            startActivity(launch);
        }
        finish();
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (gate) backToGate();
        else super.onBackPressed();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refresh();
        // (the gate's "Give permission": once it is given and the folder is there, back to the game)
        File f = SaveFolder.chosen(this);
        if (gate && !committed && waitingFor != KHORNE && !getIntent().getBooleanExtra(EXTRA_KHORNE, false) && f != null
                && SaveFolder.hasAccess(this) && f.isDirectory() && f.canWrite()) {
            backToGate();
            return;
        }
        if (waitingFor != 0 && SaveFolder.hasAccess(this)) {
            status.setVisibility(View.GONE);
            afterAccess();
        }
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        refresh();
        if (code == ACCESS && SaveFolder.hasAccess(this)) afterAccess();
    }

    private void afterAccess() {
        int then = waitingFor;
        waitingFor = 0;
        if (then == KHORNE) khorne();
        else if (then == BROWSE) browse();
    }

    // ---- 1.2: khorne-ports
    private void khorne() {
        if (!SaveFolder.hasAccess(this)) { askAccess(KHORNE); return; }
        if (SaveFolder.usesKhorne(this)) {
            say(es ? "Tu partida ya está en khorne-ports." : "Your save is in khorne-ports already.", false);
            return;
        }
        khorneAsk(this, true, keep -> commit(SaveFolder.khorneFolder(this), keep), null);
    }

    /**
     * Use khorne-ports (the button, or the start's card): the folder made with its README, then what happens to the
     * saves, asked as Choose folder does (two saves: which one; the other in save_backups), and `use` with keepFolder.
     * restarts: the game runs (Settings), so it restarts to use the folder; else (the start gate) it starts after.
     */
    static void khorneAsk(Activity a, boolean restarts, java.util.function.Consumer<Boolean> use, Runnable cancel) {
        boolean es = Look.es();
        String where = "khorne-ports/" + SaveFolder.KP_PORT;
        if (!SaveFolder.makeKhorne(a)) {
            Look.notice(a, "KHORNE-PORTS", es ? "No se pudo crear " + SaveFolder.khorneFolder(a) + ". No se cambió nada."
                                              : "Couldn't make " + SaveFolder.khorneFolder(a) + ". Nothing was changed.",
                    new Look.Choice(es ? "Continuar" : "Continue", true, cancel));
            return;
        }
        File to = SaveFolder.khorneFolder(a), from = SaveFolder.active(a);
        SaveFolder.Info there = SaveFolder.describe(to), here = SaveFolder.describe(from);
        String restart = restarts ? "\n\n" + (es ? "El juego se reinicia: guarda antes lo que no quieras perder."
                                                 : "The game restarts: save first if you have progress to keep.") : "";
        if (there.valid && here.valid && SaveFolder.fingerprint(to) != SaveFolder.fingerprint(from)) {
            boolean folderNewer = there.time > here.time;
            String newer = es ? " (la más nueva)" : " (the newer)";
            Look.notice(a, es ? "KHORNE-PORTS YA TIENE UNA PARTIDA DE " + SaveFolder.KP_PORT : "KHORNE-PORTS ALREADY HAS AN " + SaveFolder.KP_PORT + " SAVE",
                    (es ? "En khorne-ports: " : "In khorne-ports: ") + SaveFolder.line(there, es) + (there.time > here.time ? newer : "") + "\n"
                    + (es ? "En este dispositivo: " : "On this device: ") + SaveFolder.line(here, es) + (here.time > there.time ? newer : "") + "\n\n"
                    + (es ? "Elige con cuál seguir. La otra queda guardada en una copia, en save_backups: no se pierde ninguna."
                          : "Choose the one to go on with. The other is kept in a copy, in save_backups: neither is lost.") + restart,
                    new Look.Choice(es ? "Usar la de khorne-ports" : "Use the one in khorne-ports", folderNewer, () -> use.accept(true)),
                    new Look.Choice(es ? "Usar la de este dispositivo" : "Use this device's", !folderNewer, () -> use.accept(false)),
                    new Look.Choice(es ? "Cancelar" : "Cancel", false, cancel));
            return;
        }
        String body = there.valid && here.valid
                ? (es ? where + " ya tiene esta misma partida (" + SaveFolder.line(there, es) + "): el juego la usa desde ahí."
                      : where + " has this same save already (" + SaveFolder.line(there, es) + "): the game uses it from there.")
                : there.valid
                ? (es ? where + " ya tiene una partida (" + SaveFolder.line(there, es) + "), quizá de otro dispositivo: el juego la usa desde ahí."
                      : where + " has a save already (" + SaveFolder.line(there, es) + "), maybe from another device: the game uses it from there.")
                : here.valid
                ? (es ? "Tu partida (" + SaveFolder.line(here, es) + ") se copia a " + where + ", se comprueba y queda además una copia "
                        + "en save_backups; después el juego la usa desde ahí."
                      : "Your save (" + SaveFolder.line(here, es) + ") is copied to " + where + ", checked, and kept in a copy in "
                        + "save_backups too; then the game uses it from there.")
                : (es ? "El juego guardará tu partida en " + where + "." : "The game will keep your save in " + where + ".");
        Look.notice(a, "KHORNE-PORTS", body + restart,
                new Look.Choice(restarts ? (es ? "Usar y reiniciar" : "Use it and restart") : (es ? "Usar" : "Use it"), true,
                        () -> use.accept(there.valid)),
                new Look.Choice(es ? "Cancelar" : "Cancel", false, cancel));
    }

    /** Sync between devices: how, in short (the games ask for no account and upload nothing: the player's sync app does). */
    static void help(Activity a) {
        boolean es = Look.es();
        Look.notice(a, es ? "SINCRONIZAR ENTRE DISPOSITIVOS" : "SYNC BETWEEN DEVICES", es
                ? "• PC: instala Google Drive para PC. En el juego, Carpeta de partidas, Usar khorne-ports: elige Google Drive "
                  + "(G:\\Mi unidad\\khorne-ports). En el Explorador, clic derecho en khorne-ports: Disponible sin conexión.\n"
                  + "• Android: con una app de sincronización de carpetas (por ejemplo Autosync for Google Drive o FolderSync), "
                  + "sincroniza /sdcard/khorne-ports en los dos sentidos con esa misma carpeta de tu nube.\n"
                  + "• Juega en un dispositivo a la vez, y espera a que la app suba la partida antes de abrir el juego en otro.\n\n"
                  + "El juego no pide cuentas ni sube nada: la sincronización la hace la app que elijas."
                : "• PC: install Google Drive for desktop. In the game, Save folder, Use khorne-ports: choose Google Drive "
                  + "(G:\\My Drive\\khorne-ports). In File Explorer, right click khorne-ports: Available offline.\n"
                  + "• Android: with a folder sync app (for example Autosync for Google Drive, or FolderSync), sync "
                  + "/sdcard/khorne-ports both ways with that same folder of your cloud.\n"
                  + "• Play on one device at a time, and wait until the app has uploaded the save before opening the game on another.\n\n"
                  + "The game asks for no account and uploads nothing: the sync app you choose does the syncing.",
                new Look.Choice(es ? "Entendido" : "OK", true, null));
    }

    private void browse() {
        File f = SaveFolder.chosen(this);
        File at = f != null ? (f.getName().equals(SaveFolder.SUB) ? f.getParentFile() : f) : null;
        FolderBrowser.open(this, at, es ? "ELIGE LA CARPETA DE PARTIDAS" : "CHOOSE THE SAVE FOLDER",
                SaveFolder::holdsSave,
                (dir, holds) -> holds ? (es ? "✓ Aquí hay una partida." : "✓ There is a save here.")
                                      : (es ? "Tu partida va en una carpeta llamada MH4U save, que se crea aquí."
                                            : "Your save goes in a folder named MH4U save, made here."),
                this::picked, this::systemPicker, true);
    }

    private void systemPicker() {
        try {
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK);
        } catch (ActivityNotFoundException e) {
            say(es ? "Este dispositivo no tiene selector de carpetas." : "This device has no folder picker.", true);
        }
    }

    @Override
    protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        if (code != PICK || result != RESULT_OK || data == null || data.getData() == null) return;
        File dir = FolderBrowser.pathOf(data.getData());
        if (dir == null) {
            say(es ? "Ese lugar no tiene una carpeta real detrás. Usa una carpeta que tu app de sincronización mantenga en el teléfono."
                   : "That place has no real folder behind it. Use a folder your sync app keeps on the phone.", true);
            return;
        }
        picked(dir);
    }

    private void picked(File dir) {
        String no = SaveFolder.refusal(this, dir, es);
        if (no != null) { say(no, true); return; }
        File to = SaveFolder.resolve(dir), from = SaveFolder.active(this);
        if (to.equals(SaveFolder.chosen(this))) {
            say(es ? "Esa ya es tu carpeta de partidas." : "That is your save folder already.", false);
            return;
        }
        SaveFolder.Info there = SaveFolder.describe(to), here = SaveFolder.describe(from);
        String where = shown(to);
        if (there.valid && here.valid) {
            Look.notice(this, es ? "ESTA CARPETA YA TIENE UNA PARTIDA" : "THIS FOLDER ALREADY HAS A SAVE",
                    (es ? "En la carpeta: " : "In the folder: ") + SaveFolder.line(there, es) + "\n"
                    + (es ? "En este dispositivo: " : "On this device: ") + SaveFolder.line(here, es) + "\n\n"
                    + (es ? "La que no elijas queda guardada en una copia." : "The one you don't choose is kept in a copy."),
                    new Look.Choice(es ? "Usar la de la carpeta" : "Use the folder's", true, () -> commit(to, true)),
                    new Look.Choice(es ? "Usar la de este dispositivo" : "Use this device's", false, () -> commit(to, false)),
                    new Look.Choice(es ? "Cancelar" : "Cancel", false, null));
            return;
        }
        String body = there.valid
                ? (es ? "Se usa la partida de " + where + ": " + SaveFolder.line(there, es) + "."
                      : "The save in " + where + " is used: " + SaveFolder.line(there, es) + ".")
                : here.valid
                ? (es ? "Tu partida (" + SaveFolder.line(here, es) + ") se copia a " + where + ", y el juego la usa desde ahí."
                      : "Your save (" + SaveFolder.line(here, es) + ") is copied to " + where + ", and the game uses it from there.")
                : (es ? "El juego guardará tu partida en " + where + "." : "The game will keep your save in " + where + ".");
        Look.notice(this, es ? "CARPETA DE PARTIDAS" : "SAVE FOLDER",
                body + "\n\n" + (es ? "El juego se reinicia: guarda antes lo que no quieras perder."
                                    : "The game restarts: save first if you have progress to keep."),
                new Look.Choice(es ? "Usar y reiniciar" : "Use it and restart", true, () -> commit(to, there.valid)),
                new Look.Choice(es ? "Cancelar" : "Cancel", false, null));
    }

    private void backToOwn() {
        File f = SaveFolder.chosen(this);
        if (f == null) return;
        SaveFolder.Info there = f.isDirectory() ? SaveFolder.describe(f) : new SaveFolder.Info();
        SaveFolder.Info here = SaveFolder.describe(SaveFolder.local(this));
        String title = es ? "USAR LA CARPETA PROPIA DEL JUEGO" : "USE THE GAME'S OWN FOLDER";
        String note = es ? "Los archivos de la carpeta de partidas quedan como están." : "The files in the save folder stay as they are.";
        if (there.valid && here.valid) {
            Look.notice(this, title,
                    (es ? "En la carpeta: " : "In the folder: ") + SaveFolder.line(there, es) + "\n"
                    + (es ? "En este dispositivo: " : "On this device: ") + SaveFolder.line(here, es) + "\n\n"
                    + (es ? "La que no elijas queda guardada en una copia. " : "The one you don't choose is kept in a copy. ") + note,
                    new Look.Choice(es ? "Usar la de la carpeta" : "Use the folder's", true, () -> commit(null, true)),
                    new Look.Choice(es ? "Usar la de este dispositivo" : "Use this device's", false, () -> commit(null, false)),
                    new Look.Choice(es ? "Cancelar" : "Cancel", false, null));
            return;
        }
        String body = there.valid
                ? (es ? "La partida de la carpeta (" + SaveFolder.line(there, es) + ") se copia a la carpeta propia del juego."
                      : "The folder's save (" + SaveFolder.line(there, es) + ") is copied to the game's own folder.")
                : (es ? "El juego vuelve a guardar en su propia carpeta." : "The game keeps its save in its own folder again.");
        Look.notice(this, title, body + " " + note + "\n\n" + (es ? "El juego se reinicia: guarda antes lo que no quieras perder."
                                                                 : "The game restarts: save first if you have progress to keep."),
                new Look.Choice(es ? "Usar y reiniciar" : "Use it and restart", true, () -> commit(null, there.valid)),
                new Look.Choice(es ? "Cancelar" : "Cancel", false, null));
    }

    /** The choice waits for the next start; the app restarts (the game must not save over what comes next). */
    private void commit(File folder, boolean keepFolder) {
        if (!SaveFolder.setPending(this, folder, keepFolder)) {
            say(es ? "No se pudo preparar el cambio. No se cambió nada." : "The change could not be prepared. Nothing was changed.", true);
            return;
        }
        committed = true;
        choose.setEnabled(false);
        own.setEnabled(false);
        say(es ? "Reiniciando..." : "Restarting...", false);
        restart(this);
    }

    /** The app opens again (PhoenixActivity waits for this process, which is killed: the game is paused behind it). */
    static void restart(Activity a) {
        Intent intent = new Intent(a, PhoenixActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        intent.putExtra(PhoenixActivity.EXTRA_PID, Process.myPid());
        a.startActivity(intent);
        new Handler(Looper.getMainLooper()).postDelayed(() -> Process.killProcess(Process.myPid()), 200);
    }

    // ================================================================== the start gate
    /**
     * Before the game starts (GameFolderActivity): a change chosen last time is applied, then the folder is checked;
     * each problem is shown in the game's style until there is none (or the player leaves), then `then` runs.
     */
    static void gate(Activity a, Runnable then) {
        boolean es = Look.es();
        String failed = SaveFolder.applyPending(a);
        if (failed != null) {
            Look.notice(a, es ? "NO SE CAMBIÓ LA CARPETA DE PARTIDAS" : "THE SAVE FOLDER WASN'T CHANGED",
                    (es ? "No se pudo cambiar: " : "It couldn't be changed: ") + failed + "\n\n"
                    + (es ? "No se cambió nada: tu partida sigue donde estaba." : "Nothing was changed: your save is where it was."),
                    new Look.Choice(es ? "Continuar" : "Continue", true, () -> gate(a, then)));
            return;
        }
        String[] imported = SaveActivity.applyPending(a);  // (Import save: before the game reads the save, once; what came in, or why not)
        if (imported != null) {
            Look.notice(a, imported[0], imported[1], new Look.Choice(es ? "Continuar" : "Continue", true, () -> gate(a, then)));
            return;
        }
        legacy(a, then, () -> offer(a, then, () -> check(a, then, false)));
    }

    /** 1.2 (GameActivity.onStart): what SaveFolder.back found, over the game. */
    static void backNotice(Activity a, int what) {
        boolean es = Look.es();
        if (what == SaveFolder.BACK_OPEN)
            Look.notice(a, es ? "LA PARTIDA ESTÁ ABIERTA EN OTRO DISPOSITIVO" : "THE SAVE IS OPEN ON ANOTHER DEVICE",
                    es ? SaveFolder.otherDevice + " la abrió mientras el juego estaba en segundo plano. Juega en un dispositivo a la vez: "
                         + "si guardas aquí y allá, se perderá una de las dos partidas."
                       : SaveFolder.otherDevice + " opened it while the game was in the background. Play on one device at a time: if you "
                         + "save here and there, one of the two saves will be lost.",
                    new Look.Choice(es ? "Entendido" : "OK", true, null));
        else if (what == SaveFolder.BACK_CHANGED)
            Look.notice(a, es ? "LA PARTIDA CAMBIÓ EN OTRO DISPOSITIVO" : "THE SAVE CHANGED ON ANOTHER DEVICE",
                    es ? "Mientras el juego estaba en segundo plano, otro dispositivo guardó la partida. Si guardas aquí, la pisarás: sal "
                         + "del juego sin guardar y ábrelo de nuevo para seguir con la nueva."
                       : "While the game was in the background, another device saved. If you save here you will overwrite that save: "
                         + "quit without saving and open the game again to go on with the new one.",
                    new Look.Choice(es ? "Entendido" : "OK", true, null));
    }

    /**
     * 1.2: khorne-ports/<PORT>/<SUB>, which 1.1 made in an empty khorne-ports/<PORT>: the save goes up to
     * khorne-ports/<PORT>, where the PC and the other devices look (as the button: copied, checked, backed up; two
     * different saves: asked). No save in it: nothing to lose, so done unasked. With one: asked once, and the answer kept
     * (SaveFolder.answerLift): Cancel doesn't ask again (the Save folder screen's "Use khorne-ports" still does it).
     */
    private static void legacy(Activity a, Runnable then, Runnable next) {
        if (!SaveFolder.legacyKhorne(a)) { next.run(); return; }
        android.util.Log.i("MH4U", "save folder: " + SaveFolder.chosen(a) + " is 1.1's, inside khorne-ports' own: up to it");
        if (!SaveFolder.describe(SaveFolder.chosen(a)).valid) {
            boolean keep = SaveFolder.describe(SaveFolder.khorneFolder(a)).valid;
            android.util.Log.i("MH4U", "save folder: no save in it: up by itself" + (keep ? " (khorne-ports' own save kept)" : ""));
            SaveFolder.answerLift(a, "auto");
            if (!SaveFolder.setPending(a, SaveFolder.khorneFolder(a), keep)) android.util.Log.e("MH4U", "save folder: the change couldn't be written");
            gate(a, then);
            return;
        }
        khorneAsk(a, false, keep -> {
            SaveFolder.answerLift(a, "yes");
            if (!SaveFolder.setPending(a, SaveFolder.khorneFolder(a), keep)) android.util.Log.e("MH4U", "save folder: the change couldn't be written");
            gate(a, then);
        }, () -> {
            SaveFolder.answerLift(a, "cancel");
            next.run();
        });
    }

    /**
     * 1.2, the start's card: khorne-ports is there with another port's saves and this port doesn't use it. Once, whatever
     * the answer (the Save folder screen's button stays for later). Yes: as the button, before the game (gate again applies
     * it).
     */
    private static void offer(Activity a, Runnable then, Runnable next) {
        if (!SaveFolder.offerDue(a)) { next.run(); return; }
        boolean es = Look.es();
        StringBuilder list = new StringBuilder();
        for (SaveFolder.Other o : SaveFolder.others(a)) {
            if (!o.installed && !o.used) continue;
            list.append("\n• ").append(o.port).append(o.installed ? (es ? " (instalado)" : " (installed)") : "").append(": ")
                .append(o.used ? (o.installed ? (es ? "con partidas ahí" : "has saves there")
                                              : (es ? "con partidas ahí, de otro dispositivo" : "has saves there, from another device"))
                               : (es ? "sin partidas ahí todavía" : "no saves there yet"));
        }
        Runnable again = () -> gate(a, then);
        Look.notice(a, "KHORNE-PORTS", (es ? "Encontré khorne-ports de tus otros ports: ¿guardar acá también las partidas de " + SaveFolder.KP_PORT + "?"
                                           : "I found khorne-ports from your other ports: keep " + SaveFolder.KP_PORT + "'s saves there too?")
                        + "\n" + list + "\n\n"
                        + (es ? "Tu partida se copia ahí antes de cambiar nada, y queda una copia en save_backups. Se pregunta "
                                + "una sola vez: después está en Carpeta de partidas."
                              : "Your save is copied there before anything changes, and a copy is kept in save_backups. Asked "
                                + "only once: later it is in Save folder."),
                new Look.Choice(es ? "Sí" : "Yes", true, () -> {
                    SaveFolder.answerOffer(a, "yes");
                    if (!SaveFolder.hasAccess(a)) {  // (the permission first, on the Save folder screen, which goes on from there)
                        a.startActivity(new Intent(a, SaveFolderActivity.class).putExtra(EXTRA_GATE, true).putExtra(EXTRA_KHORNE, true));
                        a.finish();
                        return;
                    }
                    khorneAsk(a, false, keep -> {
                        if (!SaveFolder.setPending(a, SaveFolder.khorneFolder(a), keep)) android.util.Log.e("MH4U", "save folder: the change couldn't be written");
                        again.run();
                    }, next);
                }),
                new Look.Choice("No", false, () -> { SaveFolder.answerOffer(a, "no"); next.run(); }));
    }

    private static void check(Activity a, Runnable then, boolean ignoreInUse) {
        boolean es = Look.es();
        SaveFolder.Problem p = SaveFolder.check(a, ignoreInUse);
        if (p == null) {
            // (1.2) before this device marks it: the save came from another device (a short notice over the game), and the
            // sync app's copies of the save's folders (told once each, never deleted)
            if (SaveFolder.updatedElsewhere(a)) {
                SaveFolder.Info i = SaveFolder.describe(SaveFolder.chosen(a));
                SaveFolder.inGame(a, "Save updated from another device (saved " + SaveFolder.when(i.time) + ").",
                        "Partida actualizada desde otro dispositivo (guardada el " + SaveFolder.when(i.time) + ").");
                android.util.Log.i("MH4U", "save folder: the save was updated from another device");
            }
            List<File> copies = SaveFolder.newSyncCopies(a);
            SaveFolder.started(a);
            SaveFolder.remember(a);
            if (copies.isEmpty()) {
                then.run();
                return;
            }
            StringBuilder names = new StringBuilder();
            String root = SaveFolder.chosen(a).getParent();
            for (int k = 0; k < copies.size() && k < 5; k++)
                names.append("\n• ").append(copies.get(k).getAbsolutePath().substring(root == null ? 0 : root.length() + 1));
            if (copies.size() > 5) names.append("\n• ...");
            Look.notice(a, es ? "COPIAS DE LA APP DE SINCRONIZACIÓN" : "THE SYNC APP'S COPIES",
                    (es ? "Tu app de sincronización dejó copias de conflicto en la carpeta de partidas:" : "Your sync app left conflict copies in the save folder:")
                    + names + "\n\n"
                    + (es ? "No se borró nada: el juego sigue con la partida de siempre. Si alguna copia es la buena, revísala con tu app de sincronización."
                          : "Nothing was deleted: the game goes on with the save as it is. If a copy is the right one, look at it with your sync app."),
                    new Look.Choice(es ? "Continuar" : "Continue", true, then));
            return;
        }
        Runnable again = () -> check(a, then, ignoreInUse);
        String path = p.folder.getAbsolutePath();
        String root = android.os.Environment.getExternalStorageDirectory().getAbsolutePath();
        if (path.startsWith(root + "/")) path = path.substring(root.length() + 1);
        SaveFolder.Info mine = SaveFolder.describe(SaveFolder.local(a));
        Look.Choice useMine = new Look.Choice(mine.valid ? (es ? "Usar la partida de este dispositivo (" + SaveFolder.when(mine.time) + ")"
                                                               : "Use this device's save (" + SaveFolder.when(mine.time) + ")")
                                                         : (es ? "Usar la carpeta propia del juego" : "Use the game's own folder"), false,
                () -> { SaveFolder.forget(a); check(a, then, ignoreInUse); });
        Look.Choice exit = new Look.Choice(es ? "Salir" : "Exit", false, a::finish);
        switch (p.kind) {
        case SaveFolder.NOT_FOUND:
            Look.notice(a, es ? "NO SE ENCUENTRA LA CARPETA DE PARTIDAS" : "SAVE FOLDER NOT FOUND",
                    es ? "El juego no llega a " + path + ": una tarjeta SD quitada, o una carpeta movida o renombrada. No se cambió nada."
                       : "The game can't reach " + path + ": an SD card taken out, or a folder moved or renamed. Nothing was changed.",
                    new Look.Choice(es ? "Reintentar" : "Try again", true, again),
                    new Look.Choice(es ? "Elegir carpeta" : "Choose folder", false, () -> {
                        a.startActivity(new Intent(a, SaveFolderActivity.class).putExtra(EXTRA_GATE, true));
                        a.finish();
                    }),
                    useMine, exit);
            break;
        case SaveFolder.NO_PERMISSION:
            Look.notice(a, es ? "EL JUEGO PERDIÓ EL PERMISO" : "THE GAME LOST ITS PERMISSION",
                    es ? "Para usar tu carpeta de partidas necesita de nuevo el acceso a todos los archivos."
                       : "To use your save folder it needs access to all files again.",
                    new Look.Choice(es ? "Dar permiso" : "Give permission", true, () -> {
                        a.startActivity(new Intent(a, SaveFolderActivity.class).putExtra(EXTRA_GATE, true));
                        a.finish();
                    }),
                    useMine, exit);
            break;
        case SaveFolder.EMPTY: {
            List<Look.Choice> c = new ArrayList<>();
            c.add(new Look.Choice(es ? "Reintentar" : "Try again", true, again));
            if (mine.valid)
                c.add(new Look.Choice(es ? "Poner ahí la partida de este dispositivo (" + SaveFolder.when(mine.time) + ")"
                                         : "Put this device's save there (" + SaveFolder.when(mine.time) + ")", false, () -> {
                    try {
                        SaveFolder.copySave(SaveFolder.local(a), p.folder);
                    } catch (IOException e) {
                        android.util.Log.e("MH4U", "save folder: " + e.getMessage());
                    }
                    again.run();
                }));
            c.add(exit);
            long had = 0;
            for (String l : AppHome.read(new File(SaveFolder.home(a), "save_folder_state.txt")).split("\n"))
                if (l.startsWith("time=")) try { had = Long.parseLong(l.substring(5).trim()); } catch (NumberFormatException ignored) {}
            String date = had > 0 ? SaveFolder.when(had) : "?";
            Look.notice(a, es ? "LA CARPETA DE PARTIDAS ESTÁ VACÍA" : "THE SAVE FOLDER IS EMPTY",
                    es ? "No hay ninguna partida en " + path + ", pero había una (" + date + "). Puede que tu app de sincronización "
                         + "todavía la esté trayendo: espera y vuelve a intentar."
                       : "There is no save in " + path + ", but there was one (" + date + "). Your sync app may still be bringing it: "
                         + "wait and try again.",
                    c.toArray(new Look.Choice[0]));
            break;
        }
        case SaveFolder.CONFLICT: {
            long[] t = SaveFolder.conflictTimes(p.folder);
            Look.notice(a, es ? "DOS PARTIDAS EN LA CARPETA" : "TWO SAVES IN THE FOLDER",
                    es ? "Tu app de sincronización guardó dos versiones de la partida. Elige con cuál cazar; la otra queda guardada en una copia."
                       : "Your sync app kept two versions of the save. Choose the one to hunt with; the other is kept in a copy.",
                    new Look.Choice((es ? "La partida como está (" : "The save as it is (") + SaveFolder.when(t[0]) + ")", true,
                            () -> conflict(a, p.folder, false, again)),
                    new Look.Choice((es ? "La otra versión (" : "The other version (") + SaveFolder.when(t[1]) + ")", false,
                            () -> conflict(a, p.folder, true, again)),
                    exit);
            break;
        }
        case SaveFolder.IN_USE:
            Look.notice(a, es ? "LA PARTIDA ESTÁ ABIERTA EN OTRO DISPOSITIVO" : "THE SAVE IS OPEN ON ANOTHER DEVICE",
                    es ? p.device + " la abrió a las " + SaveFolder.when(p.since).substring(11) + " y no la cerró. Cierra el juego ahí y "
                         + "deja que termine la sincronización, o se perderá una de las dos partidas."
                       : p.device + " opened it at " + SaveFolder.when(p.since).substring(11) + " and hasn't closed it. Close the game "
                         + "there and let the sync finish, or one of the two saves will be lost.",
                    new Look.Choice(es ? "Jugar igual" : "Play anyway", false, () -> check(a, then, true)),
                    exit);
            break;
        default:
            then.run();
        }
    }

    private static void conflict(Activity a, File folder, boolean other, Runnable again) {
        try {
            SaveFolder.settleConflict(a, folder, other);
        } catch (IOException e) {
            android.util.Log.e("MH4U", "save folder: " + e.getMessage());
        }
        again.run();
    }

}
