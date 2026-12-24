package org.dwmthor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.Locale;
import org.json.JSONArray;
import org.json.JSONObject;

// Updates from the port's GitHub releases (peepums-de/dqm-dwm-recomp). A release is tagged vMAJOR.MINOR or
// vMAJOR.MINOR.PATCH and carries the APK as an asset whose name ends in .apk. At launch the game looks at the latest
// release, at most once every 6 hours, and offers it when its version is newer than the app's; the
// panel's Menu tab (and DwmActivity.checkForUpdatesNow, for the game's own settings page) asks at once.
// "Later" skips that version until a newer one comes. The APK downloads to the cache with a progress
// bar; then, if Android doesn't let this app install apps yet, its "Install unknown apps" setting
// opens, and on coming back the system installer opens it (ApkProvider). The fresh test copy
// (org.dwmthor.fresh) never updates: the releases are the real package.
final class Updater {
    private Updater() {}

    static final String REPO = "peepums-de/dqm-dwm-recomp";
    static final String LATEST = "https://api.github.com/repos/" + REPO + "/releases/latest";
    static final String PACKAGE = "org.dwmthor";
    private static final long EVERY_MS = 6L * 60 * 60 * 1000;
    private static final String PREFS = "updates", LAST_CHECK = "last_check", SKIPPED = "skipped_tag";
    private static final int BODY_LINES = 8;

    private static final Handler main = new Handler(Looper.getMainLooper());
    private static boolean busy;            // a check or download is running (main thread only)
    private static File pendingApk;         // downloaded, waiting for the "install unknown apps" permission
    private static String pendingVersion = "";

    // what a manual check says (the panel's message line, or a toast on the top screen)
    interface Report { void say(String text); }

    static final class Release {
        String tag = "", body = "", apkName = "", apkUrl = "";
        long apkSize;
    }

    // --- the parts with no Android in them ---------------------------------------------------------

    // compares two versions part by part as numbers (a leading v and anything after a part's digits,
    // like "-beta", are ignored; a missing part is 0): <0, 0 or >0
    static int compare(String a, String b) {
        int[] x = parts(a), y = parts(b);
        for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
        return 0;
    }

    static int[] parts(String v) {
        int[] p = new int[3];
        if (v == null) return p;
        v = v.trim();
        if (v.startsWith("v") || v.startsWith("V")) v = v.substring(1);
        String[] s = v.split("\\.");
        for (int i = 0; i < 3 && i < s.length; i++) {
            int n = 0, j = 0;
            while (j < s[i].length() && Character.isDigit(s[i].charAt(j)) && n < 100000000)
                n = n * 10 + (s[i].charAt(j++) - '0');
            p[i] = n;
        }
        return p;
    }

    // the GitHub API's release JSON: its tag, notes and first .apk asset (null without one)
    static Release parse(String json) throws Exception {
        JSONObject o = new JSONObject(json);
        Release r = new Release();
        r.tag = o.optString("tag_name", "");
        r.body = o.isNull("body") ? "" : o.optString("body", "");
        JSONArray assets = o.optJSONArray("assets");
        if (r.tag.isEmpty() || assets == null) return null;
        for (int i = 0; i < assets.length(); i++) {
            JSONObject a = assets.getJSONObject(i);
            String name = a.optString("name", "");
            if (!name.toLowerCase(Locale.ROOT).endsWith(".apk")) continue;
            r.apkName = name;
            r.apkUrl = a.optString("browser_download_url", "");
            r.apkSize = a.optLong("size", 0);
            return r.apkUrl.startsWith("https://") ? r : null;
        }
        return null;
    }

    // the release notes cut to a few plain lines (markdown's headings and bullets taken off)
    static String shortBody(String body) {
        StringBuilder s = new StringBuilder();
        int n = 0;
        for (String l : body.replace("\r", "").split("\n")) {
            l = l.trim();
            if (l.isEmpty()) continue;
            while (l.startsWith("#")) l = l.substring(1).trim();
            if (l.startsWith("- ") || l.startsWith("* ")) l = "• " + l.substring(2).trim();
            l = l.replace("**", "").replace("`", "");
            if (l.length() > 140) l = l.substring(0, 137) + "...";
            if (n == BODY_LINES) { s.append("\n..."); break; }
            if (n > 0) s.append('\n');
            s.append(l);
            n++;
        }
        return s.toString();
    }

    // --- checking ----------------------------------------------------------------------------------

    static boolean enabled(Context c) { return PACKAGE.equals(c.getPackageName()); }

    static String currentVersion(Context c) {
        try {
            PackageInfo p = c.getPackageManager().getPackageInfo(c.getPackageName(), 0);
            return p.versionName != null ? p.versionName : "0";
        } catch (Exception e) {
            return "0";
        }
    }

    private static SharedPreferences prefs(Context c) { return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE); }

    // at launch: quietly, at most once every 6 hours, and not for a version the player put off
    static void checkOnLaunch(Activity a) {
        if (!enabled(a) || busy) return;
        SharedPreferences p = prefs(a);
        long now = System.currentTimeMillis(), last = p.getLong(LAST_CHECK, 0);
        if (last <= now && now - last < EVERY_MS) return;
        p.edit().putLong(LAST_CHECK, now).apply();
        fetch(a, r -> {
            if (r == null || compare(r.tag, currentVersion(a)) <= 0) return;
            if (r.tag.equals(p.getString(SKIPPED, ""))) return;
            offer(a, r);
        });
    }

    // a manual check: at once, and it says what it found (main thread)
    static void checkNow(Activity a, Report report) {
        if (!enabled(a)) { report.say("This test copy doesn't update itself. Install the release to get updates."); return; }
        if (busy) { report.say("An update check or download is already running."); return; }
        if (pendingApk != null && pendingApk.isFile()) { askInstall(a); return; }
        report.say("Checking for updates...");
        prefs(a).edit().putLong(LAST_CHECK, System.currentTimeMillis()).apply();
        fetch(a, r -> {
            String cur = currentVersion(a);
            if (r == null) report.say("Couldn't check for updates. Is the device online?");
            else if (compare(r.tag, cur) <= 0) report.say("Up to date (version " + cur + ").");
            else {
                report.say("Version " + stripV(r.tag) + " is ready: see the top screen.");
                offer(a, r);
            }
        });
    }

    private interface Found { void on(Release r); }

    // the latest release on a thread of its own; `found` runs on the main thread (null on any failure)
    private static void fetch(Activity a, Found found) {
        busy = true;
        new Thread(() -> {
            Release r = null;
            try {
                Object[] res = DwmHttp.request("GET", LATEST,
                        "Accept: application/vnd.github+json\nUser-Agent: dwm-thor-updater", null);
                if ((Integer) res[0] == 200 && res[1] != null)
                    r = parse(new String((byte[]) res[1], "UTF-8"));
            } catch (Throwable ignored) { }
            final Release got = r;
            main.post(() -> {
                busy = false;
                if (!a.isFinishing()) found.on(got);
            });
        }, "dwm-update-check").start();
    }

    private static String stripV(String tag) {
        return tag.startsWith("v") || tag.startsWith("V") ? tag.substring(1) : tag;
    }

    private static String mb(long bytes) { return String.format(Locale.ROOT, "%.1f MB", bytes / 1048576.0); }

    // --- the offer, the download and the install ----------------------------------------------------

    private static AlertDialog.Builder dialog(Activity a) {
        return new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert);
    }

    private static void offer(Activity a, Release r) {
        StringBuilder m = new StringBuilder();
        m.append("Version ").append(stripV(r.tag)).append(" is ready. You have ").append(currentVersion(a)).append('.');
        if (r.apkSize > 0) m.append(" Download: ").append(mb(r.apkSize)).append('.');
        String notes = shortBody(r.body);
        if (!notes.isEmpty()) m.append("\n\n").append(notes);
        m.append("\n\nYour place in the game is saved before the installer opens.");
        dialog(a).setTitle("Update available")
                .setMessage(m)
                .setPositiveButton("Update", (d, w) -> download(a, r))
                .setNegativeButton("Later", (d, w) -> prefs(a).edit().putString(SKIPPED, r.tag).apply())
                .setCancelable(false)
                .show();
    }

    private static void download(Activity a, Release r) {
        if (busy) return;
        busy = true;
        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * a.getResources().getDisplayMetrics().density);
        box.setPadding(pad, pad / 2, pad, 0);
        ProgressBar bar = new ProgressBar(a, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        box.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView text = new TextView(a);
        text.setText("Starting...");
        box.addView(text);
        final boolean[] cancelled = {false};
        AlertDialog d = dialog(a).setTitle("Downloading version " + stripV(r.tag))
                .setView(box)
                .setNegativeButton("Cancel", (x, w) -> cancelled[0] = true)
                .setCancelable(false)
                .show();

        File dir = ApkProvider.dir(a);
        new Thread(() -> {
            String error = null;
            File apk = new File(dir, "dwm-update.apk");
            try {
                File[] old = dir.listFiles();
                if (old != null) for (File f : old) f.delete();
                if (!dir.isDirectory() && !dir.mkdirs()) throw new Exception("no room in the cache");
                fetchFile(r.apkUrl, apk, r.apkSize, cancelled, (got, total) -> main.post(() -> {
                    if (total > 0) {
                        bar.setProgress((int) (got * 1000 / total));
                        text.setText((got * 100 / total) + "%   " + mb(got) + " of " + mb(total));
                    } else {
                        bar.setIndeterminate(true);
                        text.setText(mb(got));
                    }
                }));
                if (cancelled[0]) error = "";
                else {
                    // the file must be this app: a wrong asset must not reach the installer
                    PackageInfo info = a.getPackageManager().getPackageArchiveInfo(apk.getPath(), 0);
                    if (info == null) error = "The download isn't a working APK.";
                    else if (!PACKAGE.equals(info.packageName)) error = "The download is a different app (" + info.packageName + ").";
                }
            } catch (Exception e) {
                error = cancelled[0] ? "" : "The download stopped: " + e.getMessage();
            }
            if (error != null) apk.delete();
            final String err = error;
            main.post(() -> {
                busy = false;
                try { d.dismiss(); } catch (RuntimeException ignored) { }
                if (a.isFinishing()) return;
                if (err != null) {
                    if (!err.isEmpty()) dialog(a).setTitle("Update").setMessage(err).setPositiveButton("OK", null).show();
                    return;
                }
                pendingApk = apk;
                pendingVersion = stripV(r.tag);
                // give the game its window back first: it saves your place when the installer covers it
                main.postDelayed(() -> install(a), 400);
            });
        }, "dwm-update-download").start();
    }

    private interface Progress { void at(long got, long total); }

    private static void fetchFile(String url, File dest, long size, boolean[] cancelled, Progress progress) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        try {
            c.setConnectTimeout(15000);
            c.setReadTimeout(30000);
            c.setRequestProperty("User-Agent", "dwm-thor-updater");
            c.setRequestProperty("Accept", "application/octet-stream");
            int status = c.getResponseCode();
            if (status != 200) throw new Exception("the server said " + status);
            long total = c.getContentLengthLong() > 0 ? c.getContentLengthLong() : size;
            long got = 0, shown = 0;
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(dest)) {
                byte[] buf = new byte[65536];
                for (int n; (n = in.read(buf)) > 0; ) {
                    if (cancelled[0]) return;
                    out.write(buf, 0, n);
                    got += n;
                    if (got - shown >= 128 * 1024) { shown = got; progress.at(got, total); }
                }
            }
            progress.at(got, total);
            if (size > 0 && got != size) throw new Exception("it ended early (" + mb(got) + " of " + mb(size) + ")");
        } finally {
            c.disconnect();
        }
    }

    private static boolean mayInstall(Activity a) {
        return Build.VERSION.SDK_INT < 26 || a.getPackageManager().canRequestPackageInstalls();
    }

    // the downloaded update to the system installer, once Android lets this app install apps; until
    // then its "Install unknown apps" setting first (onResume goes on from there)
    private static void install(Activity a) {
        File apk = pendingApk;
        if (apk == null || !apk.isFile()) { pendingApk = null; return; }
        if (!mayInstall(a)) {
            try {
                Toast.makeText(a, "Turn on \"Allow from this source\" to install the update, then come back.",
                        Toast.LENGTH_LONG).show();
                a.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                        Uri.parse("package:" + a.getPackageName())));
                waitingForPermission = true;
            } catch (RuntimeException e) {
                askInstall(a);
            }
            return;
        }
        Intent i = new Intent(Intent.ACTION_VIEW);
        i.setDataAndType(ApkProvider.uriFor(a, apk), ApkProvider.MIME);
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            a.startActivity(i);
        } catch (RuntimeException e) {
            Toast.makeText(a, "Couldn't open the installer.", Toast.LENGTH_LONG).show();
        }
    }

    private static boolean waitingForPermission;

    // the download is kept: offer to install it (again)
    private static void askInstall(Activity a) {
        String msg = mayInstall(a)
                ? "Version " + pendingVersion + " is downloaded and ready to install."
                : "Version " + pendingVersion + " is downloaded. To install it, allow this app to install apps.";
        dialog(a).setTitle("Install update")
                .setMessage(msg)
                .setPositiveButton("Install", (d, w) -> install(a))
                .setNegativeButton("Later", null)
                .setCancelable(false)
                .show();
    }

    // back in the game (DwmActivity.onResume): after the "Install unknown apps" setting, straight on to
    // the installer if it was allowed, else the offer to install again
    static void onResume(Activity a) {
        if (!waitingForPermission) return;
        waitingForPermission = false;
        if (pendingApk == null || !pendingApk.isFile()) return;
        if (mayInstall(a)) main.postDelayed(() -> install(a), 400);
        else main.postDelayed(() -> { if (!a.isFinishing()) askInstall(a); }, 400);
    }
}
