package com.mh4u.port;

import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.os.Build;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.Method;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.regex.Pattern;

/**
 * The in-app update (1.2), the same class in MHGU, MHXX, MH4U and MH3U for Android (only NAME and the TAG differ; REPO
 * and OFFICIAL are Notices'). Only the official app has it: an APK signed with khorne-hub's key (official()); a fork or a
 * copy signed again keeps the plain notice that opens the release page.
 *
 *  - What is new: one GET of GitHub's latest release of this repository (api.github.com, as Notices' check): its tag, the
 *    APK's size and the release's text, nothing else read from it. The tag must be a plain version (v1.2, 1.2.0.1).
 *  - The download: the APK and its .sha256 only from https://github.com/khorne-hub/REPO/releases/download/<tag>/, the
 *    address built here from the tag and NAME (never one from the release's text), redirects followed by hand and only
 *    to GitHub's download hosts (HOSTS), over HTTPS, at most 5 of them.
 *  - Before installing, all of it: the file's SHA-256 is the .sha256's, the APK's signing certificate is khorne-hub's
 *    (getPackageArchiveInfo), its package is this app's, and its versionCode is higher than this one's. Anything else:
 *    not installed, and the reason said (verify).
 *  - The install: a PackageInstaller session that always asks the player (USER_ACTION_REQUIRED); its answer comes to
 *    UpdateReceiver. The save is backed up first (SaveBackup.beforeUpdate, UpdateActivity).
 *
 * Tests only: a class UpdaterTest in the package (android/app/src/updtest, compiled only into the updtest build type that
 * -PupdaterTest=1 makes, and refused for a release: app/build.gradle) points the addresses at a server on the PC. In
 * every other build that class doesn't exist, and nothing here can be pointed elsewhere.
 */
final class Updater {
    private static final String TAG = "MH4U";
    /** The release's files: NAME-<version>.apk and NAME-<version>.apk.sha256 */
    static final String NAME = "MH4U";
    static final long MAX_APK = 512L << 20;        // (the APKs are about 10 MB: anything this big isn't one)
    private static final int MAX_JSON = 1 << 20, MAX_SHA = 4 << 10, MAX_HOPS = 5;
    private static final Pattern VERSION = Pattern.compile("[0-9]{1,4}(\\.[0-9]{1,4}){0,4}");
    // GitHub's own hosts a release download goes through: github.com, then its download storage
    private static final String[] HOSTS = {"github.com", "objects.githubusercontent.com",
            "release-assets.githubusercontent.com", "github-releases.githubusercontent.com"};

    private Updater() {}

    // ---- the tests' hook (UpdaterTest exists only in the updtest build type)
    private static final Class<?> TEST = testHook();

    private static Class<?> testHook() {
        try {
            return Class.forName(Updater.class.getPackage().getName() + ".UpdaterTest");
        } catch (Throwable e) {
            return null;
        }
    }

    static boolean testing() { return TEST != null; }

    private static Object test(String method, Object... args) {
        try {
            for (Method m : TEST.getDeclaredMethods())
                if (m.getName().equals(method)) return m.invoke(null, args);
        } catch (Exception e) {
            Log.w(TAG, "updater test: " + e);
        }
        return null;
    }

    // ---- who may update
    /** Strictly the official app: signed with khorne-hub's key, every signer (an error or no signature: not official). */
    @SuppressWarnings("deprecation")
    static boolean official(Context c) {
        try {
            PackageInfo info = c.getPackageManager().getPackageInfo(c.getPackageName(), PackageManager.GET_SIGNING_CERTIFICATES);
            return info.signingInfo != null && signedOfficially(info.signingInfo.getApkContentsSigners());
        } catch (Exception e) {
            Log.w(TAG, "updater: the signature: " + e);
            return false;
        }
    }

    private static boolean signedOfficially(Signature[] signers) throws Exception {
        if (signers == null || signers.length == 0) return false;
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        for (Signature s : signers)
            if (!hex(sha.digest(s.toByteArray())).equalsIgnoreCase(Notices.OFFICIAL)) return false;
        return true;
    }

    // ---- the addresses, built here
    static String apiUrl() {
        if (TEST != null) return (String) test("api", Notices.REPO);
        return "https://api.github.com/repos/khorne-hub/" + Notices.REPO + "/releases/latest";
    }

    /** A file of the release `tag`: https://github.com/khorne-hub/REPO/releases/download/<tag>/<file>. */
    static String fileUrl(String tag, String file) {
        if (!plainTag(tag)) throw new IllegalArgumentException("tag " + tag);
        if (TEST != null) return (String) test("download", Notices.REPO, tag, file);
        return "https://github.com/khorne-hub/" + Notices.REPO + "/releases/download/" + tag + "/" + file;
    }

    static String apkName(String version) { return NAME + "-" + version + ".apk"; }

    /** "v1.2" or "1.2.0.1": a version and nothing else (it goes into an address). */
    static boolean plainTag(String tag) {
        if (tag == null) return false;
        String v = tag.startsWith("v") ? tag.substring(1) : tag;
        return VERSION.matcher(v).matches();
    }

    static String versionOf(String tag) { return tag.startsWith("v") ? tag.substring(1) : tag; }

    /** Where a download may go: the first hop to github.com, the others to GitHub's download hosts; HTTPS only. */
    private static boolean allowed(URL u, boolean first) {
        if (u.getUserInfo() != null) return false;
        if (TEST != null) return Boolean.TRUE.equals(test("allowed", u.getProtocol(), u.getHost(), u.getPort(), first));
        if (!"https".equals(u.getProtocol()) || (u.getPort() != -1 && u.getPort() != 443)) return false;
        String host = u.getHost().toLowerCase(Locale.ROOT);
        if (first) return host.equals("github.com");
        for (String h : HOSTS) if (h.equals(host)) return true;
        return false;
    }

    // ---- what is new
    /** The latest release, as GitHub tells it. */
    static final class Release {
        final String tag, version, notes;
        final long size;  // the APK's, in bytes (0: the release has no APK of this name)

        Release(String tag, long size, String notes) {
            this.tag = tag;
            this.version = versionOf(tag);
            this.size = size;
            this.notes = notes;
        }
    }

    /** One GET of the latest release (no other data sent: the request names itself by the repository's name). */
    static Release latest() throws IOException {
        URL u = new URL(apiUrl());
        if (TEST == null && (!"https".equals(u.getProtocol()) || !"api.github.com".equals(u.getHost())))
            throw new IOException("not GitHub's API: " + u.getHost());
        HttpURLConnection http = (HttpURLConnection) u.openConnection();
        try {
            http.setInstanceFollowRedirects(false);
            http.setConnectTimeout(10000);
            http.setReadTimeout(15000);
            http.setRequestProperty("Accept", "application/vnd.github+json");
            http.setRequestProperty("User-Agent", Notices.REPO);
            int code = http.getResponseCode();
            if (code != 200) throw new IOException("GitHub answered " + code);
            String body;
            try (InputStream in = http.getInputStream()) {
                body = new String(readAll(in, MAX_JSON), StandardCharsets.UTF_8);
            }
            JSONObject json = new JSONObject(body);
            String tag = json.optString("tag_name", "");
            if (!plainTag(tag)) throw new IOException("the release's tag isn't a version: " + tag);
            long size = 0;
            JSONArray assets = json.optJSONArray("assets");
            String want = apkName(versionOf(tag));
            if (assets != null)
                for (int i = 0; i < assets.length(); i++) {
                    JSONObject a = assets.optJSONObject(i);
                    if (a != null && want.equals(a.optString("name"))) size = a.optLong("size", 0);
                }
            return new Release(tag, size, plainText(json.optString("body", "")));
        } catch (org.json.JSONException e) {
            throw new IOException("GitHub's answer: " + e.getMessage());
        } finally {
            http.disconnect();
        }
    }

    /** The release's text, as text: Markdown's marks taken off, at most 16 KB. */
    static String plainText(String md) {
        StringBuilder out = new StringBuilder();
        for (String line : md.replace("\r", "").split("\n")) {
            String t = line.replaceAll("^#{1,6}\\s*", "").replace("**", "").replace("__", "").replace("`", "");
            t = t.replaceAll("^(\\s*)[-*]\\s+", "$1• ");
            t = t.replaceAll("\\[([^\\]]*)\\]\\([^)]*\\)", "$1");  // ([text](link): the text)
            out.append(t).append('\n');
            if (out.length() > 16 << 10) {
                out.append("…");
                break;
            }
        }
        return out.toString().trim();
    }

    // ---- the download
    interface Progress {
        void at(long done, long total);
    }

    /** One download: cancel() stops it from any thread (the file is deleted). */
    static final class Download {
        final AtomicBoolean cancelled = new AtomicBoolean();
        private volatile HttpURLConnection http;

        void cancel() {
            cancelled.set(true);
            HttpURLConnection h = http;
            if (h != null) new Thread(h::disconnect, "update-cancel").start();  // (a blocked read ends)
        }

        /** `url` into `to` (through to.part), at most `max` bytes. */
        void get(String url, File to, long max, Progress progress) throws IOException {
            File part = new File(to.getPath() + ".part");
            to.delete();
            part.delete();
            HttpURLConnection h = open(url);
            try {
                long total = h.getContentLengthLong();
                if (total > max) throw new IOException("too big: " + total + " bytes");
                long done = 0, shown = 0;
                try (InputStream in = h.getInputStream(); OutputStream out = new FileOutputStream(part)) {
                    byte[] buf = new byte[64 << 10];
                    for (int n; (n = in.read(buf)) > 0; ) {
                        if (cancelled.get()) throw new Cancelled();
                        out.write(buf, 0, n);
                        done += n;
                        if (done > max) throw new IOException("too big: over " + max + " bytes");
                        if (progress != null && (done - shown >= (128 << 10) || done == total)) {
                            shown = done;
                            progress.at(done, total);
                        }
                    }
                }
                if (cancelled.get()) throw new Cancelled();
                if (total > 0 && done != total) throw new IOException("the download stopped at " + done + " of " + total + " bytes");
                if (!part.renameTo(to)) throw new IOException("can't name " + to);
                if (progress != null) progress.at(done, total > 0 ? total : done);
            } catch (IOException e) {
                part.delete();
                if (cancelled.get() && !(e instanceof Cancelled)) throw new Cancelled();
                throw e;
            } finally {
                h.disconnect();
                http = null;
            }
        }

        /** The address opened, its redirects followed by hand: each must be allowed(), at most MAX_HOPS. */
        private HttpURLConnection open(String url) throws IOException {
            URL u = new URL(url);
            for (int hop = 0; ; hop++) {
                if (!allowed(u, hop == 0)) throw new Refused("redirect", u.getProtocol() + "://" + u.getHost());
                if (cancelled.get()) throw new Cancelled();
                HttpURLConnection h = (HttpURLConnection) u.openConnection();
                http = h;
                h.setInstanceFollowRedirects(false);
                h.setConnectTimeout(15000);
                h.setReadTimeout(30000);
                h.setRequestProperty("User-Agent", Notices.REPO);
                int code = h.getResponseCode();
                if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
                    String where = h.getHeaderField("Location");
                    h.disconnect();
                    if (where == null || hop + 1 > MAX_HOPS) throw new IOException("too many redirects");
                    u = new URL(u, where);
                    continue;
                }
                if (code != 200) {
                    h.disconnect();
                    throw new IOException(code == 404 ? "the release has no such file (404)" : "GitHub answered " + code);
                }
                return h;
            }
        }
    }

    static final class Cancelled extends IOException {
        Cancelled() { super("cancelled"); }
    }

    /** A check that failed: `code` names it for the screen (UpdateActivity.reason). */
    static final class Refused extends IOException {
        final String code;

        Refused(String code, String detail) {
            super(detail);
            this.code = code;
        }
    }

    // ---- the checks
    static String sha256(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest sha = MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[64 << 10];
            for (int n; (n = in.read(buf)) > 0; ) sha.update(buf, 0, n);
            return hex(sha.digest());
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
    }

    /** The .sha256 the release publishes: "<64 hex> *<name>" (the name, when there, must be the APK's). */
    static String expectedSha(File shaFile, String name) throws IOException {
        String text;
        try (InputStream in = new FileInputStream(shaFile)) {
            text = new String(readAll(in, MAX_SHA), StandardCharsets.UTF_8).trim();
        }
        String[] parts = text.split("\\s+", 2);
        if (parts.length == 0 || !parts[0].matches("[0-9a-fA-F]{64}")) throw new Refused("sha_file", "the .sha256 file has no SHA-256");
        if (parts.length > 1) {
            String n = parts[1].trim();
            if (n.startsWith("*")) n = n.substring(1);
            if (!n.equals(name)) throw new Refused("sha_file", "the .sha256 file is for " + n);
        }
        return parts[0].toLowerCase(Locale.ROOT);
    }

    /**
     * Everything checked before the install: the SHA-256, then the APK's certificate, package and versionCode. Throws
     * Refused with what failed.
     */
    @SuppressWarnings("deprecation")
    static PackageInfo verify(Context c, File apk, String sha) throws IOException {
        String got = sha256(apk);
        if (!got.equalsIgnoreCase(sha)) throw new Refused("sha", "SHA-256 " + got + ", the release says " + sha);
        PackageManager pm = c.getPackageManager();
        PackageInfo info = Build.VERSION.SDK_INT >= 33
                ? pm.getPackageArchiveInfo(apk.getPath(), PackageManager.PackageInfoFlags.of(PackageManager.GET_SIGNING_CERTIFICATES))
                : pm.getPackageArchiveInfo(apk.getPath(), PackageManager.GET_SIGNING_CERTIFICATES);
        if (info == null) throw new Refused("not_apk", "Android can't read it as an APK");
        Signature[] signers = info.signingInfo != null ? info.signingInfo.getApkContentsSigners() : null;
        if (signers == null || signers.length == 0) {
            // (Android 13 left signingInfo out of an archive's info, an RG406V's: the same certificates through the older
            // flag, which reads the APK's signature the same way)
            PackageInfo old = pm.getPackageArchiveInfo(apk.getPath(), PackageManager.GET_SIGNATURES);
            signers = old != null ? old.signatures : null;
            Log.i(TAG, "updater: the archive's signers through GET_SIGNATURES: " + (signers == null ? 0 : signers.length));
        }
        try {
            if (!signedOfficially(signers)) {
                StringBuilder seen = new StringBuilder();
                MessageDigest md = MessageDigest.getInstance("SHA-256");
                if (signers != null) for (Signature x : signers) seen.append(' ').append(hex(md.digest(x.toByteArray())));
                throw new Refused("signature", "its signing certificate isn't khorne-hub's (" + (info.signingInfo == null ? "no signingInfo;" : "")
                                               + (seen.length() == 0 ? " none" : seen.toString()) + ")");
            }
        } catch (Refused e) {
            throw e;
        } catch (Exception e) {
            throw new Refused("signature", "its signature: " + e);
        }
        if (!c.getPackageName().equals(info.packageName)) throw new Refused("package", info.packageName);
        long mine;
        try {
            mine = pm.getPackageInfo(c.getPackageName(), 0).getLongVersionCode();
        } catch (PackageManager.NameNotFoundException e) {
            throw new IOException(e);
        }
        if (info.getLongVersionCode() <= mine)
            throw new Refused("version", info.getLongVersionCode() + "/" + mine);  // (its versionCode / this one's)
        return info;
    }

    // ---- the install
    static final String ACTION_STATUS = "com.mh4u.port.UPDATE_STATUS";

    /**
     * The APK into a PackageInstaller session, committed: Android asks the player, then UpdateReceiver hears. Returns the
     * session's id (abandon).
     */
    static int install(Context c, File apk) throws IOException {
        PackageInstaller pi = c.getPackageManager().getPackageInstaller();
        PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        p.setAppPackageName(c.getPackageName());
        p.setSize(apk.length());
        p.setInstallReason(PackageManager.INSTALL_REASON_USER);
        // (Android asks the player every time: never an update without their yes)
        if (Build.VERSION.SDK_INT >= 31) p.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_REQUIRED);
        int id = pi.createSession(p);
        try (PackageInstaller.Session s = pi.openSession(id)) {
            try (InputStream in = new FileInputStream(apk); OutputStream out = s.openWrite("base.apk", 0, apk.length())) {
                byte[] buf = new byte[256 << 10];
                for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
                s.fsync(out);
            }
            Intent i = new Intent(c, UpdateReceiver.class).setAction(ACTION_STATUS).setPackage(c.getPackageName());
            int flags = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);
            PendingIntent status = PendingIntent.getBroadcast(c, id, i, flags);
            s.commit(status.getIntentSender());
            Log.i(TAG, "updater: session " + id + " committed (" + apk.length() + " bytes)");
            return id;
        } catch (IOException | RuntimeException e) {
            try {
                pi.abandonSession(id);
            } catch (Exception ignored) {
            }
            throw e instanceof IOException ? (IOException) e : new IOException(e);
        }
    }

    /** A session of ours that hasn't finished, given up (a question of Android's or Play Protect's that never showed). */
    static void abandon(Context c, int id) {
        try {
            c.getPackageManager().getPackageInstaller().abandonSession(id);
            Log.i(TAG, "updater: session " + id + " abandoned");
        } catch (RuntimeException e) {  // (finished, or not ours any more)
            Log.i(TAG, "updater: session " + id + ": " + e.getMessage());
        }
    }

    // ---- small things
    static String hex(byte[] b) {
        StringBuilder s = new StringBuilder(b.length * 2);
        for (byte x : b) s.append(String.format(Locale.ROOT, "%02x", x));
        return s.toString();
    }

    private static byte[] readAll(InputStream in, int max) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[16 << 10];
        for (int n; (n = in.read(buf)) > 0; ) {
            out.write(buf, 0, n);
            if (out.size() > max) throw new IOException("the answer is too long");
        }
        return out.toByteArray();
    }

    /** The folder the downloads go to (the app's cache: nobody else can write there). */
    static File folder(Context c) {
        File d = new File(c.getCacheDir(), "update");
        d.mkdirs();
        return d;
    }

    /** What the last updates left, deleted (at each start: an APK is ~10 MB). */
    static void clean(Context c) {
        File[] kids = new File(c.getCacheDir(), "update").listFiles();
        if (kids != null) for (File k : kids) k.delete();
    }
}
