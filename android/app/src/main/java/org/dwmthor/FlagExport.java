package org.dwmthor;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.Build;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.regex.Pattern;

// The Diorama flag reports (files/diorama-reports, written by app.c's flag mode) for testers whose phones
// the developer can't reach: EXPORT FLAGS puts every report's text on the clipboard as one block for
// them to paste into any message, and the developer reads it back in with
// `python tools/tiles/flags.py import FILE`. The pictures stay on the phone (the developer renders
// them again). The block:
//
//   DWM-FLAGS 1
//   version: 1.2.0
//   device: MANUFACTURER MODEL (Android 13)
//   reports: N (M left out)
//   === BASE
//   the report's text
//   === BASE
//   ...
//   === END
//
// CLEAR FLAGS deletes the report files (BASE.txt, -3d.png, -flat.png) and nothing else.
final class FlagExport {
    private FlagExport() {}

    static final int LIMIT = 500 * 1024;   // bytes of text at most (the newest reports that fit)
    private static final Pattern NAME = Pattern.compile("^\\d{8}-\\d{6}-map[0-9a-f]{2}-.+$");
    private static final String[] PARTS = {".txt", "-3d.png", "-flat.png"};

    static File dir(Context c) {
        return new File(c.getFilesDir(), "diorama-reports");
    }

    // the reports' names (BASE), oldest first: the name starts with its date and time
    static List<String> bases(Context c) {
        List<String> out = new ArrayList<>();
        String[] names = dir(c).list();
        if (names == null) return out;
        for (String n : names) {
            if (!n.endsWith(".txt")) continue;
            String b = n.substring(0, n.length() - 4);
            if (NAME.matcher(b).matches()) out.add(b);
        }
        Collections.sort(out);
        return out;
    }

    private static String read(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = in.read(buf)) > 0; ) b.write(buf, 0, n);
            return b.toString("UTF-8");
        }
    }

    // Puts the reports on the clipboard; returns the message to show.
    static String export(Context c) {
        List<String> all = bases(c);
        if (all.isEmpty()) return "No flag reports yet.";
        List<String> texts = new ArrayList<>();
        List<String> names = new ArrayList<>();
        // newest first, so the ones that fit are the newest
        for (int i = all.size() - 1; i >= 0; i--) {
            try {
                String t = read(new File(dir(c), all.get(i) + ".txt")).replace("\r\n", "\n");
                if (!t.endsWith("\n")) t += "\n";
                names.add(all.get(i));
                texts.add(t);
            } catch (IOException ignored) { }
        }
        if (names.isEmpty()) return "Couldn't read the flag reports.";
        int limit = LIMIT;
        while (true) {
            int fit = 0, bytes = 0;
            for (int i = 0; i < names.size(); i++) {
                int n = names.get(i).length() + 5 + texts.get(i).getBytes(StandardCharsets.UTF_8).length;
                if (fit > 0 && bytes + n > limit) break;
                bytes += n;
                fit++;
            }
            String block = block(c, names, texts, fit);
            try {
                ClipboardManager cm = (ClipboardManager) c.getSystemService(Context.CLIPBOARD_SERVICE);
                if (cm == null) return "Couldn't reach the clipboard.";
                cm.setPrimaryClip(ClipData.newPlainText("DWM flag reports", block));
            } catch (RuntimeException e) {
                // too big for Android to carry: fewer reports
                if (fit <= 1) return "Couldn't copy the flag reports to the clipboard.";
                limit = bytes / 2;
                continue;
            }
            int left = names.size() - fit;
            String msg = "Copied " + fit + " flag report" + (fit == 1 ? "" : "s") + ". Paste them to the developer in any message.";
            if (left > 0) msg += " " + left + " older report" + (left == 1 ? " was" : "s were") + " left out (too much text for one paste): send these, CLEAR FLAGS, and flag again.";
            return msg;
        }
    }

    private static String block(Context c, List<String> names, List<String> texts, int fit) {
        StringBuilder s = new StringBuilder();
        s.append("DWM-FLAGS 1\n");
        s.append("version: ").append(Updater.currentVersion(c)).append('\n');
        s.append("device: ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL)
                .append(" (Android ").append(Build.VERSION.RELEASE).append(")\n");
        int left = names.size() - fit;
        s.append("reports: ").append(fit);
        if (left > 0) s.append(" (").append(left).append(" older left out)");
        s.append('\n');
        // oldest first in the block
        for (int i = fit - 1; i >= 0; i--) s.append("=== ").append(names.get(i)).append('\n').append(texts.get(i));
        s.append("=== END\n");
        return s.toString();
    }

    // Deletes every report's files; returns the message to show.
    static String clear(Context c) {
        int gone = 0;
        for (String b : bases(c)) {
            for (String p : PARTS) new File(dir(c), b + p).delete();
            gone++;
        }
        return gone == 0 ? "No flag reports to clear." : "Cleared " + gone + " flag report" + (gone == 1 ? "." : "s.");
    }
}
