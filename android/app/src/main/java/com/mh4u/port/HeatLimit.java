package com.mh4u.port;

import android.content.Context;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.util.Locale;

/**
 * The heat limit (v11, the suggestion "Extended heat limits": a gaming handheld with a fan; 1.2, No limit): heat_limit.txt
 * in the app's folder, "high", "none" or "normal" (none: normal, as the app comes). A file of its own because both sides
 * write it: the game's settings (Graphics: Heat limit, app_native app_settings.h app_heat_limit) and the builder's screen
 * (BuilderActivity).
 * High: the phone build keeps all its compilers while the device is only warm and pauses at a hotter battery
 * (BuilderService.heatState's `limit`), and the game keeps the frames before the heat (app_native perf_hint.c).
 * No limit (1.2, the owner: "the one who wants it turns it on, and the device's heat is their own business"): the build
 * never slows down nor pauses for the heat, and the game eases off for nothing of ours. What Android and the maker do on
 * their own when the device gets too hot still happens. The same class as MHGU for Android's.
 */
final class HeatLimit {
    static final int NORMAL = 0, HIGH = 1, NONE = 2;

    private HeatLimit() {}

    static File file(Context c) { return new File(AppHome.home(c), "heat_limit.txt"); }

    /** NORMAL, HIGH or NONE as the file says ("high", "none"; anything else, or no file: NORMAL). */
    static int level(Context c) {
        try (BufferedReader r = new BufferedReader(new FileReader(file(c)))) {
            String line = r.readLine();
            String word = line == null ? "" : line.trim().toLowerCase(Locale.ROOT);
            return word.equals("high") ? HIGH : word.equals("none") ? NONE : NORMAL;
        } catch (IOException e) {
            return NORMAL;
        }
    }

    static boolean set(Context c, int level) {
        try (FileWriter w = new FileWriter(file(c), false)) {
            w.write(level == HIGH ? "high\n" : level == NONE ? "none\n" : "normal\n");
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    /** The log's name of a level. */
    static String name(int level) { return level == HIGH ? "high" : level == NONE ? "none" : "normal"; }
}
