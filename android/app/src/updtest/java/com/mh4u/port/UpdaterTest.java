package com.mh4u.port;

/**
 * TESTS ONLY (the updtest build type, -PupdaterTest=1; never in a release: app/build.gradle refuses it). Updater finds
 * this class by name and then asks it for its addresses instead of GitHub's: a server on the PC (the updater's test
 * server, reached through `adb reverse tcp:8765 tcp:8765`), which serves a made-up "latest release", its APK and
 * .sha256, and the redirects to check. Only http://127.0.0.1:8765 is allowed, as GitHub's hosts are in a real build.
 */
final class UpdaterTest {
    static final String BASE = "http://127.0.0.1:8765";

    private UpdaterTest() {}

    static String api(String repo) { return BASE + "/repos/khorne-hub/" + repo + "/releases/latest"; }

    static String download(String repo, String tag, String file) {
        return BASE + "/khorne-hub/" + repo + "/releases/download/" + tag + "/" + file;
    }

    static boolean allowed(String scheme, String host, int port, boolean first) {
        return "http".equals(scheme) && "127.0.0.1".equals(host) && port == 8765;
    }
}
